# SPDX-License-Identifier: BSD-2-Clause
"""Diskless QEMU virt direct Linux entry for simulated RAM layouts. Never boots a phone."""
from copy import deepcopy
import os
from pathlib import Path
import struct
import subprocess
import tempfile

import inspect_lk_memory as lk
from ram_budget_shapes import NOMAP, RETAINED, HIGH_POOL
from ram_virt_checks import require
import run_ram_virt as v
from run_ram_watch import wait_rejection as wait_reset

SOURCE = Path(__file__).resolve().parent / 'qemu-hardware'
COMMAND = [v.QEMU, '-machine', v.MACHINE + ',dtb-randomness=off', *v.ARGS]
STUB, TREE, INITRD, IMAGE = 0x100000000, 0x140000000, 0x150000000, 0x160000000
IMAGE_BYTES = 0x02500000
ENTRY_SHA = '974ecddf6a00aa9edd5b78cac6e34b152b9f3c937aefb9e54c2fc75cebde79ae'
MEMORY = '/memory@40000000'
TOP = '/reserved-memory'
POOL = TOP + '/simulated-pool@1a6000000'


def base_inputs(work, kernel):
    """Pin the Image, entry and virtual board. All large files stay under the build directory."""
    require(kernel.is_file() and v.ROOT in work.resolve().parents, 'Expected a local kernel and virtual workspace')
    data = kernel.read_bytes()
    require(v.digest(data) == v.reference('slot')[1]['LINUX.EFI'] and
            data[56:60] == b'ARM\x64' and struct.unpack_from('<QQ', data, 8) == (0, IMAGE_BYTES) and
            len(data) <= IMAGE_BYTES, 'Kernel does not match the public SLOT measurement')
    (work / 'Image').write_bytes(data)
    subprocess.run(['aarch64-linux-gnu-as', SOURCE / 'virt-budget.S', '-o', 'start.o'],
                   cwd=work, check=True)
    subprocess.run(['aarch64-linux-gnu-objcopy', '-j', '.text', '-O', 'binary', 'start.o', 'start.bin'],
                   cwd=work, check=True)
    code = (work / 'start.bin').read_bytes()
    require(v.digest(code) == ENTRY_SHA and struct.unpack_from('<QQ', code, 32) == (TREE, IMAGE),
            'Unexpected direct entry')
    dump = COMMAND.copy()
    dump[2] += ',dumpdtb=base.dtb'
    subprocess.run(dump, cwd=work, check=True, timeout=30)
    tree = (work / 'base.dtb').read_bytes()
    nodes = lk.parse_fdt(tree)
    v.check_machine(nodes)
    require(nodes['/']['compatible'] == b'linux,dummy-virt\0' and TOP not in nodes,
            'Expected the unmodified QEMU virt FDT')
    return dict(qemu=subprocess.check_output([v.QEMU, '--version'], text=True).splitlines()[0],
                image_sha256=v.digest(data), entry_sha256=ENTRY_SHA, original_dtb_sha256=v.digest(tree))


def reg(ranges):
    return b''.join(struct.pack('>QQ', a, end - a) for a, end in ranges)


def bootargs(shape):
    cma = '400M@0x1a6000000' if shape.policy == 'rejected' else '64M'
    return ('console=ttyAMA0,115200 earlycon=pl011,0x09000000 maxcpus=1 '
            f'cma={cma} nokaslr loglevel=7 rdinit=/init panic=2').encode('ascii') + b'\0'


def properties(shape, length):
    props = {
        MEMORY: {'reg': reg(shape.memory)},
        '/chosen': {'bootargs': bootargs(shape), 'oppo-lab,model': b'VIRT ONLY 6144\0',
                    'linux,initrd-start': struct.pack('>Q', INITRD),
                    'linux,initrd-end': struct.pack('>Q', INITRD + length)},
        TOP: {'#address-cells': struct.pack('>I', 2), '#size-cells': struct.pack('>I', 2), 'ranges': b''},
    }
    for span in NOMAP + RETAINED:
        attrs = {'reg': reg([span])}
        if span in NOMAP:
            attrs['no-map'] = b''
        props[f'{TOP}/retained@{span[0]:x}'] = attrs
    if shape.policy == 'separate':
        props[POOL] = {'reg': reg([HIGH_POOL]), 'compatible': b'shared-dma-pool\0', 'reusable': b''}
    return props


def guest_tree(original, output, props):
    """Apply an explicit set of properties and check every node after serialization."""
    expected = deepcopy(lk.parse_fdt(original))
    output.write_bytes(original)
    for name, pairs in props.items():
        if name not in (MEMORY, '/chosen'):
            require(name not in expected, 'Virtual node collision')
            subprocess.run(['fdtput', '-c', output, name], check=True)
            expected[name] = {}
        for key, value in pairs.items():
            subprocess.run(['fdtput', '-t', 'bx', output, name, key, *(f'{n:x}' for n in value)],
                           check=True)
            expected[name][key] = value
    result = output.read_bytes()
    require(lk.parse_fdt(result) == expected and len(result) <= (2 << 20),
            'Unexpected edit to the virtual board')
    return result


def loader(file, addr):
    return ['-device', f'loader,file={file},addr={addr:#x},force-raw=on' +
            (',cpu-num=0' if addr == STUB else '')]


def boot(work, shape, archive, *, prepare=properties, timeout=90, migration_trace=None):
    """Only the fixed, unprivileged TCG machine is used. Never pass a host block device."""
    length = archive.stat().st_size
    require(0 < length < IMAGE - INITRD, 'Invalid guest initrd length')
    with tempfile.TemporaryDirectory(dir='/tmp', prefix='virt-dtb-') as directory:
        local = Path(directory)
        tree = guest_tree((work / 'base.dtb').read_bytes(), local / 'virt.dtb', prepare(shape, length))
        files = [(STUB, STUB + 48), (TREE, TREE + len(tree)), (INITRD, INITRD + length),
                 (IMAGE, IMAGE + IMAGE_BYTES)]
        require(not lk.subtract(lk.disjoint(files), lk.subtract(shape.normal, shape.pools + RETAINED)),
                'Loader does not fit in the model')
        for name, src in [('Image', work / 'Image'), ('initrd', archive), ('start.bin', work / 'start.bin')]:
            os.symlink(src.resolve(), local / name)
        args = (COMMAND + ['-S', '-qmp', 'unix:qmp,server=on,wait=off', '-serial', 'file:serial'] +
                loader('virt.dtb', TREE) + loader('Image', IMAGE) +
                loader('initrd', INITRD) + loader('start.bin', STUB))
        if migration_trace is not None:
            require(shape.name == 'slot_separate', 'Wrong guest for migration observation')
            os.symlink((work / 'observer.so').resolve(), local / 'observer.so')
            tcg = args.index('-accel') + 1
            require(args[tcg] == 'tcg', 'Migration test requires TCG')
            args[tcg] = 'tcg,thread=single'
            args += ['-plugin', 'file=./observer.so,fixture=migrate']
        with subprocess.Popen(args, cwd=local, stdin=subprocess.DEVNULL) as guest:
            try:
                wait_reset(guest, local, timeout=timeout)
                require(guest.wait(timeout=10) == 0, 'Guest process failed')
            finally:
                if guest.poll() is None:
                    guest.kill()
        serial = (local / 'serial').read_text(encoding='ascii')
        if migration_trace is not None:
            migration_trace.write((local / 'migrate.tsv').read_text(encoding='ascii'))
    require(serial.count('reboot: Restarting system') == 1 and not any(
        bad in serial for bad in ('Kernel panic', 'Internal error:', 'BUG:', 'WARNING:', 'Oops:',
                                  'Out of memory:', 'Call trace:')), 'Unclean virtual boot')
    return serial, v.digest(tree)
