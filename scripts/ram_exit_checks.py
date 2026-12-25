# SPDX-License-Identifier: BSD-2-Clause
"""Reconcile the pinned EFI call sequence, payload and loads recorded by QEMU."""
from hashlib import sha256
import re

import ram_exit_efi as e
import ram_virt_checks as rv
from ram_virt_checks import require

SMALL = (1 << 63) | 5


class Trace:
    def __init__(self, text, archive_size=345594):
        self.archive_size = archive_size
        require(0 < len(text) < (1 << 20) and text.endswith('\n'), 'Invalid handoff trace')
        self.rows = iter(text.splitlines())

    def line(self, prefix):
        line = next(self.rows, '')
        require(line.startswith(prefix + ' '), f'Expected {prefix}')
        return line[len(prefix)+1:]

    def numbers(self, prefix, bases):
        items = self.line(prefix).split(' ')
        require(len(items) == len(bases), f'Unexpected field count in {prefix}')
        values = []
        for item, kind in zip(items, bases, strict=True):
            pattern = r'(0|[1-9a-f][0-9a-f]{0,15})' if kind == 'x' else r'(0|[1-9][0-9]{0,19})'
            require(re.fullmatch(pattern, item), 'Unexpected unsigned value')
            values.append(int(item, 16 if kind == 'x' else 10))
        return tuple(values)

    def block(self, label):
        m = re.fullmatch(r'([1-9a-f][0-9a-f]{0,15}) ([1-9][0-9]{0,4}) ([a-f0-9]+)', self.line('block ' + label))
        require(m and len(m[3]) == 2 * int(m[2]) <= 32768, 'Bad RAM block')
        return int(m[1], 16), bytes.fromhex(m[3])

    def tables(self, pos, archive):
        keys = ('st', 'rs') + (('bs',) if pos < 2 else ()) + ('cfg', 'mat')
        state = {name: self.block(name) for name in keys}
        if pos:
            m = re.fullmatch(r'([a-f0-9]{1,16}) ([a-f0-9]{1,16}) ([0-9]{1,7}) ([a-f0-9]{64})', self.line('archive'))
            require(m and m[4] == archive and int(m[3]) == self.archive_size, 'Guest archive changed')
            state['initrd'] = (int(m[1], 16), int(m[2], 16), int(m[3]))
        return state

    def query(self, level, target, start, previous):
        call, el, ret, length, buf, key_pa, step_pa, version_pa = self.numbers('call', 'xdxxxxxx')
        require(call == target and el == level and not ret % 4, 'Unexpected GetMemoryMap call')
        e.within(start, 1, ret, 4)
        capacity, = self.numbers('capacity', 'd')
        pc, status = self.numbers('result', 'xx')
        size, key, stride, version = self.numbers('output', 'dddd')
        require(pc == ret and size and not size % 48 and stride == 48 and version == 1,
                'Invalid GetMemoryMap return or descriptor format')
        if not previous:
            require(not buf and not capacity and status == SMALL and not key, 'Bad size query')
            for field in (length, key_pa, step_pa, version_pa):
                e.within(start, 4, field, 8)
            return size
        require(not status and key and capacity == previous + 32 * stride and size <= capacity and
                (buf, key_pa, step_pa, version_pa) == (length + 40, length + 24, length + 8, length + 16),
                'Invalid map storage or output parameters')
        base, raw = self.block('map')
        require(base == length and len(raw) == size + 40 and
                e.META.unpack_from(raw) == (size, stride, version, key, capacity), 'Wrong map header')
        return base, raw, capacity, key


def loads(text, fields):
    require(len(text) == sum(n for n, _ in fields) and not set(text) - {'0', '5'},
            'Unexpected CPU write or bad byte count')
    offset = 0
    for length, required in fields:
        if required:
            require(text[offset:offset+length] == '5' * length, 'Missing required loads')
        offset += length
    return text.count('5')


def consumption(t, rows, *, native=False):
    fields = []
    for _, n, _, _ in rows:
        fields.extend([(4, True), (4, False), (8, True), (8, n in (5, 6)), (16, True), (8, False)])
    physical = loads(t.line('usage map'), fields)
    mat = loads(t.line('usage mat'), [(16, True)] + [(40, True), (8, False)] * (21 if native else 20))
    system = loads(t.line('usage st'), [(12, True), (12, False), (8, True), (56, False),
                                        (8, True), (8, False), (16, True)])
    require(t.line('done') == '1 5 1 1 0' and next(t.rows, None) is None, 'Incomplete EFI handoff')
    return dict(descriptor_bytes_read=physical, mat_bytes_read=mat, system_table_bytes_read=system,
                descriptors_read=len(rows), runtime_virtual_fields_read=sum(row[1] in (5, 6) for row in rows),
                writes_to_observed_objects=0)


def read_handoff(text, uart, level, ref, header, *, archive_size=345594):
    require(level in (1, 2) and rv.check_trace(uart, 'slot') == ref['trace'], 'Unexpected pre-start checkpoints')
    _, stages = rv.decode(uart)
    return handoff(text, stages[5], level, ref, header, archive_size=archive_size)


def handoff(text, start, level, ref, header, *, archive_size=345594, native=False):
    """Check the service calls against the last independent BDS checkpoint."""
    require(level in ((1,) if native else (1, 2)), 'Unexpected execution level')
    t = Trace(text, archive_size)
    stub, el, ctl, handle, st = t.numbers('stub', 'xdxxx')
    require(el == level and ctl & 0x1005 == 0x1005, 'Unexpected EFI entry')
    e.within(start, 4, handle, 8)
    entry = t.tables(0, ref['sha256']['INITRD.GZ'])
    require(len(entry['bs'][1]) == 376, 'Missing service table')
    service, exit_pc = (e.u64(entry['bs'][1], offset) for offset in (56, 232))
    samples, required = [], []
    for _ in range(2):
        need = t.query(level, service, start, 0)
        samples.append(t.query(level, service, start, need))
        required.append(need)
    initial, first, first_capacity, prior_key = samples[0]
    block, raw, cap, last_key = samples[1]
    require(last_key != prior_key, 'Reused map key')
    address, el, ret, image, key = t.numbers('call', 'xdxxx')
    require(address == exit_pc and el == level and image == handle and key == last_key and not ret % 4,
            'ExitBootServices identity or map key mismatch')
    e.within(start, 1, ret, 4)
    before = t.tables(1, ref['sha256']['INITRD.GZ'])
    accepted = t.block('map')
    require(accepted == (block, raw[:40] + e.normalized(raw[40:], native=native)), 'Map changed before exit')
    require(t.numbers('result', 'xx') == (ret, 0), 'ExitBootServices failed')
    after = t.tables(2, ref['sha256']['INITRD.GZ'])
    require(accepted == t.block('map'), 'Map changed on return')
    pc, el, state, dtb, x1, x2, x3 = t.numbers('kernel', 'xdxxxxx')
    require(el == level and not (x1 or x2 or x3) and state == ctl, 'Wrong primary entry state')
    kernel = t.tables(3, ref['sha256']['INITRD.GZ'])
    require(accepted == t.block('map'), 'Map changed at kernel entry')
    fdt, data = t.block('fdt')
    require(fdt == dtb and dtb % 8 == 0 and dtb, 'Wrong x0')
    e.chosen(data, st, block + 40, len(raw) - 40)
    snapshots = [entry, before, after, kernel]
    cfg = e.verify_tables(snapshots, start, st, (service, exit_pc))
    require(before['initrd'] == kernel['initrd'] and before['initrd'][0] == cfg[e.INITRD], 'Archive pointer drift')
    summary, rows = e.reconcile(start, first[40:], raw[40:], block, cfg, fdt, before['initrd'][1:],
                                ref['linux'], native=native)
    e.within(e.entries(first[40:]), 2, initial, first_capacity + 40)
    e.within(rows, 9, block, cap + 40)
    copies = e.check_image(header, start, rows, stub, pc, native=native)
    mat = e.check_mat(kernel['mat'][1], kernel['rs'][1], rows, native=native)
    read = consumption(t, rows, native=native)
    result = dict(el=level, sizing_bytes=required, capacities=[first_capacity, cap],
                  successful_map_bytes=[len(first)-40, len(raw)-40], last_key_matched=True, exit_status=0,
                  accepted_map_sha256=sha256(accepted[1][40:]).hexdigest(),
                  stable_through_primary=True, identity_virtual_fields=9 if native else 7,
                  matched_archive_bytes=before['initrd'][2],
                  linux_fdt_bytes=len(data), mat=mat, after_primary=read, **copies, **summary)
    if native:
        result.update(linux_pc=hex(pc), linux_fdt_x0=hex(dtb), stub_pc=hex(stub))
    return result, dict(rows=rows, map_address=block + 40, fdt=fdt, archive=before['initrd'][1:],
                        system=entry['st'], acpi=cfg[e.ACPI])


def analyze(text, uart, level, ref, header):
    return read_handoff(text, uart, level, ref, header)[0]
