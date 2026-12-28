#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Observe a privately prepared desktop image on the CPH2205 model.

Only regular input files. Build a disposable FAT card, then capture the
display via the local monitor. Do not expose any host disk, additional guest
storage or network to Windows. A screenshot needs human interpretation.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

from inspect_native_firmware import require_native_lab
import pack_windows_sd as sd
import pack_windows_update as patch
import pack_windows_blocks as blocks
from ram_virt_checks import require
import run_windows_lab as board

machine = board.stream.machine
STRIDE = machine.virt.STRIDE
ROOT = Path(__file__).resolve().parents[1]


def verified_sources(base, old_receipt, update, new_receipt, touch=False):
    first = sd.check_copy(old_receipt, base)
    with sd.regular(new_receipt) as log:
        require(os.fstat(log.fileno()).st_size <= 65536, 'Excessive manifest length')
        expected = json.loads(log.read(65537))
    other = blocks.build(base, update, True) if touch else patch.receipt(base, update)
    require(other == expected and
            other['base_index_sha256'] == first['files']['INDEX.BIN']['sha256'],
            'Unexpected parent or update')
    return first, other


def layout(alternate):
    if alternate:
        return dict(first_lba=8192, cluster_sectors=32, part_type=11)
    return dict(first_lba=2048, cluster_sectors=64, part_type=12)


def verify_card(card, first, other, geometry):
    """Read each file as a file on FAT, including the final byte of each part."""
    require(card.is_file() and not card.is_symlink() and card.stat().st_size == board.SECTORS * 512,
            'Unexpected FAT container')
    require(geometry in (layout(False), layout(True)), 'Unexpected test geometry')
    start = geometry['first_lba']
    with sd.regular(card) as f:
        mbr = f.read(512)
        f.seek(start * 512)
        boot = f.read(512)
    require(len(mbr) == len(boot) == 512 and mbr[510:] == boot[510:] == b'\x55\xaa' and
            mbr[450] == geometry['part_type'] and int.from_bytes(mbr[454:458], 'little') == start and
            int.from_bytes(mbr[458:462], 'little') == board.SECTORS - start and
            boot[11:13] == b'\x00\x02' and boot[13] == geometry['cluster_sectors'] and
            int.from_bytes(boot[28:32], 'little') == start, 'Unexpected temporary partition')
    part = str(card) + '@@' + str(start * 512)
    increment = 'W11LAB48' if other.get('schema') == 3 else 'W11LAB47'
    for name, record in (('W11LAB46', first), (increment, other)):
        for filename, details in record['files'].items():
            cmd = ['mtype', '-i', part, '::/EFI/OPPO/' + name + '/' + filename]
            with subprocess.Popen(cmd, stdout=subprocess.PIPE) as p:
                digest = hashlib.sha256()
                count = 0
                while chunk := p.stdout.read(1 << 20):
                    digest.update(chunk)
                    count += len(chunk)
                require(p.wait(timeout=60) == 0 and count == details['bytes'] and
                        digest.hexdigest() == details['sha256'], 'FAT verification failed for ' + filename)


def arguments(cpu):
    require(cpu in ('a55', 'a76'), 'Unexpected CPU')
    opts = list(machine.OPTIONS)
    require(opts[0] == '-cpu' and '-nodefaults' in opts and '-no-reboot' in opts and
            opts[opts.index('-nic') + 1] == 'none' and '-drive' not in opts, 'Check model defaults')
    opts[1] = 'cortex-' + cpu + ',cntfrq=13000000'
    return ['-machine', machine.MACHINE, *opts, '-kernel', 'native.fd', *machine.entry(1),
            '-S', '-d', 'guest_errors,unimp', '-qmp', 'unix:qmp,server=on,wait=off']


def card_status(log, touch=False, armed=0):
    """Check platform evidence independently of whatever Windows displayed."""
    report, used = board.read_report(log, touch)
    if touch:
        tp = report['FT3518']
        require(not tp['gate'] and tp['started'] >= tp['ids'] + tp['scans'] and tp['ids'] >= 2 and
                tp['motion'] <= tp['scans'] and 0 <= tp['strokes'] <= armed <= 2 and
                25 * tp['strokes'] <= tp['motion'] < 25 * (tp['strokes'] + 1) and
                tp['motion'] <= 25 * armed, 'Unexpected FT3518 activity')
    require(report['CARD']['sectors'] == board.SECTORS and 0 < used <= board.SECTORS,
            'Unexpected SD capacity or coverage')
    dma = report['DMA']
    transfer = report['STREAM']
    require(dma['sample'] == 1 and dma['starts'] == dma['stops'] == dma['restored'] and
            dma['starts'] >= 33 and not dma['active'] and not dma['programmed'] and
            transfer['batches'] == transfer['stops'] == transfer['checks'] and not transfer['pending'],
            'Unfinished firmware transfer')
    require(report['MSDC']['width'] == 4 and not report['MSDC']['crc'] and
            not report['MSDC']['beyond'] and not report['BURST']['altered'] and
            report['BLEND']['constant'] == 1 and report['BLEND']['writes'] == 1,
            'Unexpected card or display state')
    return report


def arm_stroke(out, work, armed):
    """Forward at most one explicit request to the private QEMU working directory."""
    require(0 <= armed <= 2, 'Unexpected gesture number')
    if armed == 2:
        return armed
    key = ('touch-scroll', 'touch-return')[armed]
    marker = out / key
    if not marker.exists():
        return armed
    require(marker.is_file() and not marker.is_symlink() and marker.stat().st_size == 0,
            'Use an empty, regular gesture request file')
    if not armed:
        require(not (out / 'touch-return').exists(), 'Arm the second stroke after observing the first')
    (work / key).touch(exist_ok=False)
    return armed + 1


def save_transition(seen, last, key, armed):
    """Keep a return to the initial list even if its original pixels match exactly."""
    if key == last or (not armed and key in seen):
        return False
    seen.add(key)
    return True


def observe(program, cpu, work, out, seconds, touch=False):
    from PIL import Image

    out.mkdir(mode=0o700)
    glyphs = machine.font()
    qmp = machine.virt.qmp_command
    seen = set()
    last = None
    triggers = []
    burst_until = 0
    fb = work / 'frame.bin'
    begin = time.monotonic()
    started = False
    reason = 'time limit'
    count = 0
    command = [program, *arguments(cpu)]
    tag = 'W48' if touch else 'W47'
    env = machine.environment('ok')
    env.pop('CPH2205_TOUCH_MODEL', None)
    if touch:
        env['CPH2205_TOUCH_MODEL'] = 'gesture'
    armed = 0
    with (out / 'frames.log').open('x') as log, (out / 'board.log').open('xb') as err, \
            subprocess.Popen(command, cwd=work, env=env, stdout=err, stderr=err) as vm:
        try:
            with socket.socket(socket.AF_UNIX) as sock, machine.connect(vm, work, sock) as stream:
                sock.settimeout(180)
                cpus = qmp(stream, 'query-cpus-fast')['return']
                require(len(cpus) == 8 and all(x['target'] == 'aarch64' for x in cpus), 'Wrong CPU')
                require('return' in qmp(stream, 'cont'), 'Start failed')
                while time.monotonic() - begin < seconds:
                    if vm.poll() is not None:
                        reason = 'guest exit'
                        break
                    if (out / 'stop-host-vm').is_file():
                        reason = 'observer stop'
                        break
                    try:
                        response = qmp(stream, 'pmemsave', val=machine.BASE, size=STRIDE * 2400,
                                       filename=str(fb))
                    except (EOFError, BrokenPipeError, ConnectionResetError):
                        reason = 'monitor closed'
                        break
                    require('return' in response, 'Screen unavailable')
                    data = fb.read_bytes()
                    require(len(data) == STRIDE * 2400, 'Short frame')
                    if not started:
                        rows = machine.log_text(data[STRIDE * 320:], glyphs)
                        if any(r.startswith(tag + ' BOOT STOPPED') for r in rows):
                            (out / 'firmware.txt').write_text('\n'.join(rows) + '\n')
                            reason = 'firmware rejection'
                            break
                        if board.START.replace('W46', tag) in rows:
                            if touch:
                                require('W48 FT3518 STAGE 9 ID 5452 ACTIVE 1 RESTORED 0' in rows,
                                        'The emulated touch controller was not handed off')
                            (out / 'firmware.txt').write_text('\n'.join(rows) + '\n')
                            started = True
                    key = hashlib.sha256(data).hexdigest()
                    if started and save_transition(seen, last, key, armed):
                        count += 1
                        if count > 900:
                            reason = 'frame limit'
                            break
                        filename = f'frame{count:04d}.png'
                        Image.frombytes('RGB', (1080, 2400), data, 'raw', 'BGRX', STRIDE, 1).save(out / filename)
                        print(round(time.monotonic() - begin, 2), filename, key, file=log, flush=True)
                    if started:
                        last = key
                        if touch and armed < 2:
                            issued = arm_stroke(out, work, armed)
                            if issued > armed:
                                # This timestamps a board request, never an inferred OS response.
                                triggered = time.monotonic()
                                burst_until = triggered + 10
                                triggers.append(dict(stroke=issued, seconds=round(triggered - begin, 2),
                                                     before=key))
                                armed = issued
                    try:
                        now = time.monotonic()
                        vm.wait(timeout=0.06 if now < burst_until else 1 if not started or armed else
                                3 if now - begin < 120 else 15)
                    except subprocess.TimeoutExpired:
                        continue
                if vm.poll() is None:
                    try:
                        qmp(stream, 'quit')
                    except (OSError, EOFError, RuntimeError):
                        pass
                vm.wait(timeout=25)
        finally:
            if vm.poll() is None:
                vm.terminate()
                vm.wait(timeout=20)
    stats = None
    if started and vm.returncode == 0:
        stats = card_status((out / 'board.log').read_text(), touch, armed)
    return dict(cpu=cpu, seconds=round(time.monotonic() - begin, 1), reason=reason, metrics=stats,
                status=vm.returncode, start_line=started, frames=min(900, count), armed=armed,
                requests=triggers)


def run(args):
    program = args.program.resolve(strict=True)
    require(program.is_file() and 60 <= args.seconds <= 32400, 'Check QEMU or duration')
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU')
    with sd.regular(args.native) as f:
        firmware = f.read((8 << 20) + 1)
    config = require_native_lab(firmware)
    require(config['sd_windows_port_lab'] and config['sd_winpe_opaque_lab'] and
            config['sd_windows_touch_lab'] == args.touch, 'Expected the selected W47/W48 firmware')
    out = args.output.resolve()
    require(ROOT != out and ROOT not in out.parents and not out.exists(), 'Choose a new private output directory')
    require(all(path.resolve() not in out.parents for path in (args.base, args.update)),
            'Keep output separate from both input trees')
    require(len(set(args.cpus)) == len(args.cpus), 'Repeated CPU')
    first, other = verified_sources(args.base, args.base_receipt, args.update,
                                    args.update_receipt, args.touch)
    out.mkdir(mode=0o700)
    geometry = layout(args.alternate_layout)
    result = dict(version=version, qemu_sha256=hashlib.sha256(program.read_bytes()).hexdigest(),
                  firmware=config['fd_sha256'], base=other['base_index_sha256'],
                  update=other['files']['INDEX.BIN']['sha256'], geometry=geometry, trials=[],
                  touch=args.touch, verified_after=False)
    with tempfile.TemporaryDirectory(prefix='client48-' if args.touch else 'client47-') as tmp:
        root = Path(tmp)
        require(shutil.disk_usage(root).free > first['packed_bytes'] + other['update_bytes'] + (1 << 30),
                'Check TMPDIR free space')
        image = board.card(root, args.base.resolve(), args.update.resolve(), **geometry)
        if args.touch:
            board.touch_directory(image, geometry['first_lba'])
        image.chmod(0o400)
        verify_card(image, first, other, geometry)
        for cpu in args.cpus:
            work = root / cpu
            work.mkdir()
            os.link(image, work / 'linux.fat')
            (work / 'native.fd').write_bytes(firmware)
            machine.build.verified(work / 'native.fd', config['fd_sha256'])
            (board.touch_tree if args.touch else board.stream.rate_tree)(work)
            machine.tables.build_entry(work)
            trial = observe(program, cpu, work, out / cpu, args.seconds, args.touch)
            result['trials'].append(trial)
            (out / 'summary.json').write_text(json.dumps(result, indent=2) + '\n')
            print(trial, flush=True)
            require(trial['status'] == 0 and trial['start_line'], 'Client firmware did not reach StartImage')
        verify_card(image, first, other, geometry)
        result['verified_after'] = True
        (out / 'summary.json').write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('program', 'native', 'base', 'base-receipt', 'update', 'update-receipt', 'output'):
        parser.add_argument('--' + option, type=Path, required=True)
    parser.add_argument('--cpus', nargs='+', choices=('a55', 'a76'), default=['a55', 'a76'])
    parser.add_argument('--seconds', type=int, default=10800, help='Observation limit per CPU profile')
    parser.add_argument('--touch', action='store_true',
                        help='Use W48 and allow two manually requested FT3518 test strokes in QEMU')
    parser.add_argument('--alternate-layout', action='store_true',
                        help='Build a second FAT32 layout (MBR 0x0B, LBA 8192, 16 KiB clusters)')
    run(parser.parse_args())
