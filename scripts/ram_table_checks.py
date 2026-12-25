# SPDX-License-Identifier: BSD-2-Clause
"""Walk the active 4 KiB translation tables in the two pinned QEMU AUDIT boots."""
from collections import Counter
import hashlib
import re
import struct

import ram_virt_checks as rv
from ram_virt_checks import require

NAMES = ('pc', 'cpsr', 'SCTLR', 'TTBR0_EL1', 'TTBR1_EL1', 'TCR_EL1', 'MAIR_EL1',
         'HCR_EL2', 'SCTLR_EL2', 'TTBR0_EL2', 'TCR_EL2', 'VTTBR_EL2', 'MAIR_EL2', 'ID_AA64MMFR0_EL1')
MMIO = [(0x08000000, 0x08010000), (0x080a0000, 0x082a0000), (0x09000000, 0x09001000)]
PAGE = 4096
MASK = 0xfffffffff000
WORDS = struct.Struct('<512Q')
WB, NC, DEVICE = 255, 68, 0


def records(report):
    require(report.endswith('\n') and len(report) < 24 << 20, 'Bad table report size')
    it = iter(report.splitlines())
    snapshots = []
    for i in range(1, 11):
        require(next(it, '') == f'snap {i}', 'Missing translation snapshot')
        regs = {}
        for key in NAMES:
            m = re.fullmatch(key + r' ([a-f0-9]{16})', next(it, ''))
            require(m, 'Invalid register record')
            regs[key] = int(m[1], 16)
        frames = {}
        for line in it:
            if line.startswith('total '):
                break
            m = re.fullmatch(r'frame ([0-3]) ([a-f0-9]{16}) ([a-f0-9]{8192})', line)
            require(m and len(frames) < 256, 'Malformed or excessive table records')
            pa = int(m[2], 16)
            require(pa not in frames and rv.b.DRAM[0] <= pa < rv.b.DRAM[1] and not pa % PAGE,
                    'Invalid or duplicate page table frame')
            frames[pa] = (int(m[1]), tuple(int(m[3][j:j+16], 16) for j in range(0, 8192, 16)))
        else:
            raise ValueError('Truncated frame set')
        require(frames and line == f'total {len(frames)}', 'Incomplete frame set')
        snapshots.append((regs, frames))
    m = re.fullmatch(r'done 10 0 ([1-9]\d{0,14}) 0', next(it, ''))
    require(m and next(it, None) is None, 'Incomplete trace, callback error or write to a live table')
    shape = rv.Geometry('slot')
    stores = int(m[1])
    require(stores >= (shape.low_sweep + shape.high_sweep) * 128 * 2, 'Insufficient store activity')
    return snapshots, stores


def regime(regs, level):
    """Fail closed outside this CPU, translation regime and known firmware configuration."""
    require(level in (1, 2) and (regs['cpsr'] & 31) == ((level << 2) | 1) and
            regs['ID_AA64MMFR0_EL1'] == 0x101122, 'Unexpected CPU or exception level')
    # The fixture never sets HCR.VM or E2H. At EL1 EPD1 disables the upper walk.
    require(regs['HCR_EL2'] == (0x80000000 if level == 1 else 0x88000000) and
            not regs['VTTBR_EL2'] and not regs['TTBR1_EL1'], 'Unexpected second address space')
    suffix = f'_EL{level}'
    ctl = regs['SCTLR' if level == 1 else 'SCTLR_EL2']
    tcr = regs['TCR' + suffix]
    mair = regs['MAIR' + suffix]
    root = regs['TTBR0' + suffix]
    require(ctl == (0x30c5183d if level == 1 else 0x100d) and mair == 0xffbb4400 and
            tcr == (0x280803518 if level == 1 else 0x80823518), 'Unknown translation controls')
    bits = 64 - (tcr & 63)
    size = (tcr >> (32 if level == 1 else 16)) & 7
    require(bits == 40 and size == 2 and not (tcr & 0xc080) and
            (level != 1 or tcr & (1 << 23)), 'Expected a single 40-bit, 4 KiB regime')
    require(root and not root % PAGE and root < 1 << bits, 'Invalid TTBR0')
    return root, bits, mair


def walk(regs, frames, level):
    root, bits, mair = regime(regs, level)
    seen = set()
    leaves = []
    counts = Counter()
    digest = hashlib.sha256()
    xn_mask = (3 if level == 1 else 2) << 53

    def descend(pa, start, depth):
        require(pa in frames and pa not in seen, 'Unobserved, shared or cyclic table')
        seen.add(pa)
        actual, entries = frames[pa]
        require(actual == depth and len(entries) == 512, 'Wrong depth or truncated table')
        digest.update(struct.pack('<QB', pa, depth))
        digest.update(WORDS.pack(*entries))
        shift = 39 - 9 * depth
        size = 1 << shift
        width = (1 << (bits - shift)) if depth == 0 else 512
        require(not any(entries[width:]), 'Unexpected data past shortened root')
        for i, entry in enumerate(entries[:width]):
            if not entry:
                continue
            va = start + i * size
            target = entry & MASK
            kind = entry & 3
            flags = entry ^ target
            if depth < 3 and kind == 3:
                require(flags == 3, 'Unexpected table restriction or metadata')
                descend(target, va, depth + 1)
                continue
            require(depth > 0 and kind == (3 if depth == 3 else 1), 'Bad block or page descriptor')
            require(target == va and target < 1 << bits, 'Alias, misalignment or out-of-range output')
            # Accept only the attributes emitted by the frozen fixture. This
            # also rejects reserved bits, contiguous hints and missing AF.
            attr = (mair >> (8 * ((entry >> 2) & 7))) & 255
            rw = not (flags & 128)
            xn = bool(flags & xn_mask)
            allowed = {WB: (0x70c, 0x78c, 0x70c | xn_mask), NC: (0x404,), DEVICE: (0x400 | xn_mask,)}
            require(attr in allowed and (flags ^ kind) in allowed[attr], 'Unknown leaf attributes')
            leaves.append((va, va + size, attr, rw, xn))
            counts[depth] += 1

    descend(root, 0, 0)
    require(seen == set(frames), 'Unreachable table page')
    return leaves, dict(table_sha256=digest.hexdigest(), root=hex(root), va_bits=bits,
                        tables_by_level=[sum(d == i for d, _ in frames.values()) for i in range(4)],
                        leaves_by_level=[counts[i] for i in range(4)])


def ranges(leaves, attribute=None, writable=None, xn=None):
    return rv.lk.merge_ranges([(a, z) for a, z, attr, rw, nx in leaves
                               if (attribute is None or attr == attribute)
                               and (writable is None or writable == rw) and (xn is None or xn == nx)])


def reconcile(regs, frames, leaves, rows, post_sweep, shape, *, mmio=MMIO, virtual_disk=True):
    """Compare the full VA tree to EFI, the planned intervals and the separate AT observation."""
    wb = ranges(leaves, WB)
    nc = ranges(leaves, NC)
    devices = ranges(leaves, DEVICE)
    absent = rv.lk.subtract(rv.DRAM, wb + nc)
    result = dict(wb_kib=rv.same(wb, shape.system + rv.LOGS, 'WB leaves'),
                  framebuffer_kib=rv.same(nc, rv.FRAMEBUFFER, 'NC leaves'),
                  mmio_kib=rv.same(devices, mmio, 'device leaves'),
                  unmapped_kib=rv.same(absent, shape.absent, 'unmapped DRAM'))
    for kind, spans in ((WB, wb), (NC, nc), (256, absent)):
        rv.same(spans, rv.select(post_sweep, 'M', ids=[kind]), 'AT versus descriptor')
    table_pages = [(pa, pa + PAGE) for pa in frames]
    low = rv.lk.intersect(table_pages, [rv.b.LOW])
    high = rv.lk.intersect(table_pages, [rv.b.HIGH])
    for required in (rv.select(rows, 'E', ids=[4], flags=9), rv.select(post_sweep, 'H', ids=[0]),
                     rv.select(post_sweep, 'G', ids=[2], mask=8), ranges(leaves, WB, True)):
        require(not rv.lk.subtract(table_pages, required), 'Unowned or unwritable table')
    alloc = rv.select(post_sweep, 'A')
    require(not rv.lk.subtract(low, rv.select(post_sweep, 'A', ids=[4])) and
            not rv.lk.subtract(low, [rv.b.INITIAL[1]]) and not rv.lk.intersect(high, alloc) and
            not rv.lk.intersect(table_pages, shape.pins + rv.b.TAILS + ([rv.DISK] if virtual_disk else [])),
            'Overlapping or misplaced translation page')
    pc = regs['pc'] & -PAGE
    require(not rv.lk.subtract([(pc, pc + PAGE)], ranges(leaves, WB, False, False)) and
            not rv.lk.subtract([(pc, pc + PAGE)], rv.select(rows, 'E', ids=[3])),
            'Checkpoint code outside expected boot code')
    require(not rv.lk.subtract(shape.pins + rv.b.TAILS, ranges(leaves, WB, True)),
            'Missing writable test pages')
    result.update(low_table_pages=rv.b.KIB(low) // 4, high_table_pages=rv.b.KIB(high) // 4,
                  wb_readonly_kib=rv.b.KIB(ranges(leaves, WB, False)),
                  wb_xn_kib=rv.b.KIB(ranges(leaves, WB, xn=True)))
    return result


def inspect(report, uart, level):
    rv.check_trace(uart, 'slot')
    _, stages = rv.decode(uart)
    shape = rv.Geometry('slot')
    records_in, stores = records(report)
    first_regs, first_frames = records_in[0]
    for i, (regs, frames) in enumerate(records_in):
        require(all(regs[k] == first_regs[k] for k in NAMES if k != 'cpsr') and frames == first_frames,
                'Table or register drift across checkpoints')
        leaves, decoded = walk(regs, frames, level)
        values = reconcile(regs, frames, leaves, stages[i // 2 + 1], stages[2], shape)
        if i == 0:
            initial = values
        require(values == initial, 'Translation accounting drift')
    return dict(el=level, snapshots=len(records_in), cpu_stores=stores, cpu_table_stores=0,
                **decoded, **values), leaves, tuple(sorted(first_frames))


def analyze(report, uart, level):
    return inspect(report, uart, level)[:2]
