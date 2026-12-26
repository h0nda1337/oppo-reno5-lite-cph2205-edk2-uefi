# SPDX-License-Identifier: BSD-2-Clause
"""Accept RAM counts only with the requested policy and full memblock/PFN agreement."""
import re

from inspect_lk_memory import disjoint, intersect, subtract
import inspect_ram_budget as b
import ram_budget_shapes as model
import ram_page_accounting as p
from ram_virt_checks import require, same
from ram_virt_direct import IMAGE, IMAGE_BYTES, INITRD, bootargs


def cma_log(serial, shape):
    """Explicit negative control. A kernel ignoring a request must never earn RAM credit."""
    reported = re.findall(r'cma: Reserved (\d+) MiB at (0x[\da-f]+) on node -1$', serial, re.M)
    created = re.findall(r'Reserved memory: created CMA memory pool at (0x[\da-f]+), size (\d+) MiB$',
                         serial, re.M)
    spans = [(int(a, 16), int(a, 16) + int(n) * b.MIB)
             for a, n in [(a, n) for n, a in reported] + created]
    expected = {'low': (1, 0), 'separate': (1, 1), 'rejected': (0, 0)}
    require((len(reported), len(created)) == expected[shape.policy] and
            serial.count('cma: Reserved') == len(reported) and
            serial.count('created CMA memory pool') == len(created), 'Unexpected pool source')
    same(spans, shape.pools, 'CMA placement')
    failed = int(shape.policy == 'rejected')
    require(serial.count('cma: Failed') == serial.count('cma: Failed to reserve 400 MiB on node -1') ==
            serial.count('cma: Size (0x0000000019000000) of region at 0x00000001a6000000 '
                         'exceeds limit (0x0000000100000000)') == failed, 'Wrong CMA rejection')
    return spans


def cache_sizes(serial):
    total = 0
    for label in ('Dentry cache', 'Inode-cache'):
        entries, order, size = map(int, p.once(
            label + r' hash table entries: (\d+) \(order: (\d+), (\d+) bytes, linear\)$', serial))
        require(order < 24 and size == p.PAGE << order == entries * 8, 'Unbalanced VFS hash size')
        total += size
    return total // 1024


def page_state(shape, mem, rsv, pfn, counts, pools, length):
    memory = p.blocks(mem)
    normal, nomap = memory['NONE'], memory['NOMAP']
    same(normal, shape.normal, 'direct-map memory')
    same(nomap, model.NOMAP, 'NOMAP memory')
    same(normal + nomap, shape.memory, 'present memory')
    require(shape.present == counts['present_kib'], 'Unbalanced present count')
    reserved = p.round_out(p.blocks(rsv, reservations=True)['NONE'])
    require(not subtract(reserved, normal), 'Reservation outside normal memory')
    pages = p.page_runs(pfn)
    managed, kept, absent = pages[0], pages[p.RESERVED], pages[p.NOPAGE]
    same(intersect(kept, nomap), nomap, 'NOMAP held')
    outside = subtract([b.DRAM], shape.memory)
    same(absent + intersect(kept, outside), outside, 'non-present PFNs')
    held = intersect(kept, normal)
    same(held + managed, normal, 'normal pages')
    require(b.KIB(managed) == counts['memtotal_kib'], 'Mismatch in managed PFNs')
    same(subtract(reserved, held), pools, 'managed pools')
    require(not subtract(pools, managed), 'Unmanaged pool frames')
    orphan = [(INITRD + length // p.PAGE * p.PAGE, INITRD + (length // p.PAGE + 1) * p.PAGE)]
    same(subtract(held, reserved), orphan if length % p.PAGE else [], 'last initrd page')
    same(intersect(held, model.RETAINED), model.RETAINED, 'proxy table cost')
    return managed, held


def pool_profile(request_mib):
    """Linux 6.12.117 on this eight-possible-CPU guest. None keeps the command line unchanged."""
    if request_mib is None:
        return b'', 64
    require(type(request_mib) is int and 1 <= request_mib <= 64, 'Invalid SWIOTLB size')
    # The parameter is a count of 2 KiB slots. Each of the eight areas needs
    # 128 slots. This kernel then rounds the count to a power of two.
    slots = request_mib * 512
    actual_slots = 1 << (max(8 * 128, slots) - 1).bit_length()
    return f' swiotlb={slots}'.encode('ascii'), actual_slots // 512


def check_pool(first, log, request_mib):
    _, size = pool_profile(request_mib)
    messages = re.findall(r'software IO TLB: (.+)$', first, re.M)
    expected = ['area num 8.']
    if request_mib is not None and size != request_mib:
        expected.append(f'SWIOTLB bounce buffer size roundup to {size}MB')
    mapping = p.once(r'software IO TLB: (mapped .+)$', log)
    require(messages == expected + [mapping], 'Unexpected SWIOTLB allocation or adjustment')
    match = re.fullmatch(r'mapped \[mem (0x[\da-f]+)-(0x[\da-f]+)\] \((\d+)MB\)', mapping)
    require(match and int(match[3]) == size, 'Unexpected SWIOTLB report')
    start, end = int(match[1], 16), int(match[2], 16)
    require(end - start == size * b.MIB and not start % p.PAGE and
            not subtract([(start, end)], [b.LOW]), 'Bad SWIOTLB span')
    return [(start, end)]


def analyze(serial, shape, length, digest, *, request_mib=None):
    extra, _ = pool_profile(request_mib)
    require(serial.count('VIRT BUDGET\n') == serial.count('END ') == serial.count('END 0\n') == 1,
            'Missing or duplicate direct report')
    first, report = serial.split('VIRT BUDGET\n')
    body, after = report.split('END 0\n')
    require('reboot: Restarting system' in after and 'efi: UEFI not found.' in first and
            'Machine model: linux,dummy-virt' in first and 'SMP: Total of 1 processors activated.' in first and
            p.once(r'Kernel command line: (.+)$', first) == (bootargs(shape)[:-1] + extra).decode('ascii'),
            'Unexpected machine or command line')
    pools = cma_log(first, shape)
    log, info, iomem, mem, rsv, pfn = p.split_report(body + 'END 0\n')
    counts = p.linux_counts(log, info, length, expected_cma=b.KIB(pools))
    require('efi: UEFI not found.' in log and counts['init_freed_kib'] == 3136, 'Unexpected Linux entry')
    managed, held = page_state(shape, mem, rsv, pfn, counts, pools, length)
    code, data = p.category('code', iomem), p.category('data', iomem)
    require(code[0][0] == IMAGE and data[0][1] == IMAGE + IMAGE_BYTES, 'Kernel placement')
    sw = check_pool(first, log, request_mib)
    require(not subtract(disjoint(sw + code + data), held), 'Kernel or SWIOTLB frames')
    return dict(**counts, policy=shape.policy, negative_control=shape.policy == 'rejected',
                dtb_sha256=digest, vfs_hash_kib=cache_sizes(first),
                upper_edge_held_kib=b.KIB(intersect(held, b.BOUNDARIES[1:])),
                low_managed_kib=b.KIB(intersect(managed, [b.LOW])),
                high_managed_kib=b.KIB(intersect(managed, [b.HIGH])))


def summarize(rows):
    """Keep raw results. Compare deltas against hardware only for the five measured layouts."""
    shapes = model.scenarios()
    require(set(shapes) == set(rows), 'Incomplete budget matrix')
    for name, shape in shapes.items():
        r = rows[name]
        require(r['policy'] == shape.policy and r['negative_control'] is (shape.policy == 'rejected') and
                r['present_kib'] == shape.present and r['cma_kib'] == b.KIB(shape.pools) and
                r['memtotal_kib'] == r['low_managed_kib'] + r['high_managed_kib'] ==
                shape.present - r['boot_reserved_kib'] + r['initrd_freed_kib'] + r['init_freed_kib'] and
                re.fullmatch('[0-9a-f]{64}', r['dtb_sha256']), 'Unexpected budget result ' + name)
    require(len({r['dtb_sha256'] for r in rows.values()}) == len(rows), 'Duplicate test tree')
    offsets = {}
    observations = model.observations()
    for key, physical in observations.items():
        row = rows[key]
        require(row['present_kib'] == physical['present_kib'], 'Different physical present count')
        offsets[key] = physical['memtotal_kib'] - row['memtotal_kib']
    require(len(set(offsets.values())) == 1, 'Gains do not match all five physical observations')
    for root in model.PAIRS:
        valid, rejected = rows[root + '_separate'], rows[root + '_rejected']
        # The last partial-page allocations can cross one additional PFN at
        # the top edge. Account for the actual measured boundary in both runs.
        edge = rejected['upper_edge_held_kib'] - valid['upper_edge_held_kib']
        require(abs(edge) <= 4 and valid['memtotal_kib'] - rejected['memtotal_kib'] ==
                rejected['vfs_hash_kib'] - valid['vfs_hash_kib'] + edge,
                'Unexplained difference in paired boots')
    ref = rows['slot']['memtotal_kib']
    gains = {k: r['memtotal_kib'] - ref for k, r in rows.items() if not r['negative_control']}
    return dict(board_minus_direct_kib=offsets, direct_gain_over_slot_kib=gains,
                target_reference_kib=b.TARGET, slot_measured_kib=observations['slot']['memtotal_kib'])
