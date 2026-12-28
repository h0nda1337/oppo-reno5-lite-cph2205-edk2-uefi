#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Boot the unmodified read-only SD firmware in a private synthetic CPH2205."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

from inspect_native_firmware import require_native_lab
import run_ram_machine as machine
import sd_rx_checks as rx
from ram_virt_checks import require

IMAGE = 384 << 20
CASES = ('ok', 'stream-crc', 'bad-sample', 'stop-crc', 'one-bit')
END = 'SD STREAM END'
RATE_END = 'SD RATE END'
PACE_END = 'SD PACE END'
BURST_END = 'SD BURST END'
PACE_CASES = ('ok', 'alt', 'msdc400', 'no-hs', 'hs-refused', 'hs-corrupt', 'hs-crc', 'restore-stuck',
              'one-bit', 'pll-off', 'query-invalid', 'rate-corrupt')
BURST_CASES = PACE_CASES + ('burst-sample', 'burst-data', 'burst-crc', 'burst-fifo')
RATE_CASES = ('ok', 'alt', 'pll-off', 'query-invalid', 'rate-corrupt', 'restore-stuck', 'one-bit')


def rate_tree(work):
    """Verify the original layout, then add only the clock bindings for RATE."""
    machine.board_tree(work)
    with (work / 'handoff.dts').open('a') as stream:
        stream.write((machine.build.TEMPLATE.parent / 'sd-rate.dtsi').read_text())
    subprocess.run(['dtc', '-Wno-unique_unit_address', '-Wno-unit_address_vs_reg',
                    '-Wno-unit_address_format', '-Wno-status_is_string', '-Wno-simple_bus_reg',
                    '-S', str(machine.fixture.FDT_BYTES), '-I', 'dts', '-O', 'dtb', 'handoff.dts',
                    '-o', 'board-lk.dtb'], cwd=work, check=True, timeout=30)
    data = (work / 'board-lk.dtb').read_bytes()
    require(machine.virt.digest(data) == '082725637a6199acd7b2932f992195c41813bc8f38b86259affdddc5ae7b2bc5'
            and len(data) == machine.fixture.FDT_BYTES and
            machine.types.check_layout(data)['fdt_rounded_kib'] == 236, 'Invalid clock lab tree')


def reject_display_tree(work):
    """Change exactly one binding on the verified, temporary QEMU fixture."""
    path = work / 'board-lk.dtb'
    data = path.read_bytes()
    key = b'mediatek,mt6779-disp_ovl0\0'
    require(data.count(key) == 1, 'Ambiguous synthetic OVL0 binding')
    path.write_bytes(data.replace(key, key.replace(b'ovl0', b'ovl9')))


def positions():
    state = 0x22056779

    def step():
        nonlocal state
        state ^= (state << 13) & 0xffffffff
        state ^= state >> 17
        state ^= (state << 5) & 0xffffffff
        return state

    pages = [80 * 256 + i * 64 + step() % 64 for i in range(512)]
    for i in range(511, 0, -1):
        j = step() % (i + 1)
        pages[i], pages[j] = pages[j], pages[i]
    return pages


def page(number):
    return struct.pack('<Q', number) * 512


def digest(pages):
    value = 0xcbf29ce484222325
    for number in pages:
        for byte in page(number):
            value = ((value ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    return f'{value:016X}'


def disk(work):
    # Deliberately incomplete PE header, no executable code or OS content.
    prefix = bytearray(4096)
    prefix[:2] = b'MZ'
    struct.pack_into('<I', prefix, 60, 64)
    struct.pack_into('<IH', prefix, 64, 0x4550, 0xaa64)
    struct.pack_into('<H', prefix, 88, 0x20b)
    struct.pack_into('<H', prefix, 156, 10)
    (work / 'boot.bin').write_bytes(prefix)
    with (work / 'payload').open('xb') as f:
        for n in range(272 * 256):
            f.write(page(n))
    image = work / 'linux.fat'
    with image.open('xb') as f:
        f.truncate(IMAGE)
        f.seek(446)
        f.write(struct.pack('<B3sB3sII', 0, bytes(3), 12, b'\xfe\xff\xff',
                            2048, IMAGE // 512 - 2048))
        f.seek(510)
        f.write(b'\x55\xaa')
    part = str(image) + '@@1048576'
    for cmd in (['mkfs.fat', '--invariant', '--offset=2048', '-h', '2048', '-s', '4', '-F', '32', image],
                ['mmd', '-i', part, '::/EFI', '::/EFI/BOOT', '::/sources'],
                ['mcopy', '-i', part, 'boot.bin', '::/EFI/BOOT/BOOTAA64.EFI'],
                ['mcopy', '-i', part, 'payload', '::/sources/boot.wim']):
        subprocess.run(cmd, cwd=work, check=True, stdout=subprocess.PIPE, timeout=70)


def boot(program, work, case, burst=False, *, winpe=False, desktop=False, paired=False, touch=None):
    require(not (winpe and desktop) and (not paired or desktop), 'Select only one Windows fixture')
    require(not touch or paired, 'Touch requires the paired Windows disk')
    label = 'W48' if touch else 'W47' if paired else 'W46' if desktop else 'PE43'
    env = machine.environment('ok')
    if touch and touch != 'ok':
        env['CPH2205_TOUCH_MODEL'] = touch
    if case != 'ok':
        env['RAM_LAB_FAULT'] = case
    glyphs = machine.font()
    with tempfile.TemporaryDirectory(dir=work) as name:
        here = Path(name)
        for f in ('linux.fat', 'board-lk.dtb', 'native.fd', 'el1.bin'):
            os.link(work / f, here / f)
        cmd = [program, '-machine', machine.MACHINE, *machine.OPTIONS, '-kernel', 'native.fd',
               *machine.entry(1), '-S', '-d', 'guest_errors,unimp', '-qmp',
               f'unix:{here}/qmp,server=on,wait=off']
        rows = []
        with (here / 'summary').open('xb') as log, subprocess.Popen(
                cmd, cwd=here, env=env, stdout=log, stderr=log) as guest:
            try:
                with socket.socket(socket.AF_UNIX) as sock, machine.connect(guest, here, sock) as stream:
                    # A 9 MiB screen dump can queue behind the longest FIFO
                    # workload on a busy host. This is only the QMP socket
                    # timeout. The guest deadline and reset checks stay fixed.
                    if burst:
                        sock.settimeout(90)
                    qmp = machine.virt.qmp_command
                    cpus = qmp(stream, 'query-cpus-fast')['return']
                    require(len(cpus) == 8 and all(c['target'] == 'aarch64' for c in cpus), 'Wrong CPU')
                    require('return' in qmp(stream, 'cont'), 'Start failed')
                    deadline = time.monotonic() + (235 if burst else 110)
                    while time.monotonic() < deadline:
                        rows = machine.log_text(machine.capture(stream, here), glyphs)
                        if (winpe or desktop) and any(r.startswith((label + ' START ', label + ' BOOT STOPPED '))
                                                       for r in rows):
                            break
                        if (any(end in rows for end in (END, RATE_END, PACE_END, BURST_END)) or
                                any('BDS IRQ=' in r for r in rows)):
                            break
                        time.sleep(1.5 if burst else .45)
                    # The disposable loader resets only after ExitBootServices.
                    # A return to BDS takes at least another 60s and must fail.
                    exiting = (winpe or desktop) and any(r.startswith(label + ' START ') for r in rows)
                    reason = machine.await_reset(stream, sock, 45 if exiting else 235 if burst else 105)
                require(guest.wait(timeout=30) == 0, 'Guest failed')
            except Exception:
                print(rows[-10:], (here / 'summary').read_text()[:420], flush=True)
                raise
            finally:
                if guest.poll() is None:
                    guest.kill()
        log = (here / 'summary').read_text()
        return rows, reason, log


def check_rate(rows, case, report):
    """Cross-check every mux transition against the model and the guest."""
    planned = {'ok': (4, 25000), 'alt': (2, 22750), 'rate-corrupt': (4, 25000),
               'restore-stuck': (4, 25000), 'pll-off': (0, 0), 'query-invalid': (0, 0),
               'one-bit': (0, 0)}
    peak, khz = planned[case]
    clock = report['RATE']
    stuck = case == 'restore-stuck'
    require(clock['queries'] == int(case != 'one-bit') and clock['latches'] == (2 if peak else 0)
            and clock['peak'] == peak and clock['mux'] == (peak if stuck else 0), 'Unexpected mux state')
    high = clock['high_batches']
    if case == 'one-bit':
        require(not high and RATE_END not in rows, 'Unexpected one-bit acceleration')
        return ()
    valid = case in ('ok', 'alt', 'restore-stuck')
    restore = 'DEVICE ERROR' if stuck else 'SUCCESS' if peak else 'NOT STARTED'
    require(f'MUX {peak} INPUT {khz*8000} SD {khz*1000} VERIFY {int(valid)} RESTORE {restore}' in rows,
            'Guest disagrees about selected clock')
    query = 'COMPROMISED DATA' if case == 'query-invalid' else 'SUCCESS'
    require(f'QUERY {query} MODES 03 SEL {int(case == "query-invalid")} VER 1 BUSY 00' in rows,
            'Unexpected query or function change')
    outcome = {'pll-off': 'UNSUPPORTED', 'query-invalid': 'COMPROMISED DATA',
               'rate-corrupt': 'COMPROMISED DATA', 'restore-stuck': 'DEVICE ERROR'}.get(case, 'SUCCESS')
    back = 'DEVICE ERROR' if stuck else 'SUCCESS'
    require(f'SD RATE {outcome} STAGE {5 if valid else 3} BACK {back} HZ 13000000' in rows,
            'Wrong transition or recovery result')
    require(high == (769 if valid else int(bool(peak))) and
            report['STREAM']['checks'] == report['STREAM']['batches'] >= 770 + high,
            'Unexpected number of reads at the new clock')
    if not stuck:
        require(report['MSDC']['cfg'] == 0x8b and report['MSDC']['last'] == 17, 'No legacy profile')
    else:
        require(report['MSDC']['cfg'] == 0x28b and report['MSDC']['last'] == 13,
                'Commands after rollback failure')
    if not valid:
        require(all(r.split()[1:] == ['0'] * 8 for r in rows
                    if re.match(r'^[SR](?!13000 )\d+ ', r)), 'Benchmark ran after a failed check')
    return (13000, khz) if valid else (13000,)


def check_pace(rows, case, report, burst=False):
    """Require ordered transitions, a bounded data check and an independent return to CMD17."""
    clock, pace, reads, bus = (report[key] for key in ('RATE', 'PACE', 'STREAM', 'MSDC'))
    if case == 'one-bit':
        require(not any(clock.values()) and not any(pace.values()), 'One-bit media must stay slow')
        return ()
    dma = 'DMA' in report
    held = dma and case in rx.HELD
    stuck = case == 'restore-stuck'
    selected = case not in ('pll-off', 'query-invalid')
    normal = selected and case != 'rate-corrupt'
    attempted = normal and case != 'no-hs'
    raised = attempted and case != 'hs-refused'
    verified = raised and case != 'hs-corrupt'
    done = verified and case != 'hs-crc'
    selector = 2 if case == 'alt' else 4 if selected else 0
    khz = 22750 if selector == 2 else 25000 if case == 'msdc400' else 24000 if selector else 0
    restore = 'DEVICE ERROR' if stuck else 'SUCCESS' if selected else 'NOT STARTED'
    back = 'DEVICE ERROR' if stuck else 'SUCCESS'
    outcome = {'pll-off': 'UNSUPPORTED', 'query-invalid': 'COMPROMISED DATA',
               'rate-corrupt': 'COMPROMISED DATA', 'no-hs': 'UNSUPPORTED', 'hs-refused': 'UNSUPPORTED',
               'hs-crc': 'CRC ERROR', 'hs-corrupt': 'COMPROMISED DATA',
               'restore-stuck': 'DEVICE ERROR'}.get(case, 'SUCCESS')
    stage = 8 if done else 7 if verified else 6 if normal else 3
    mode = 'BURST' if burst else 'PACE'
    if burst and done:
        outcome, stage = {'burst-sample': ('COMPROMISED DATA', 9), 'burst-data': ('COMPROMISED DATA', 10),
                          'burst-fifo': ('DEVICE ERROR', 9), 'burst-crc': ('CRC ERROR', 12)}.get(case, (outcome, 30))
    if dma and case in rx.FAILURES:
        outcome, stage, _, _ = rx.FAILURES[case]
        if held:
            back, restore = 'DEVICE ERROR', 'NOT STARTED'
    require(f'SD {mode} {outcome} STAGE {stage} BACK {back} HZ 13000000' in rows,
            'Wrong transition or recovery result')
    require(clock['queries'] == 1 and clock['latches'] == 2 * selected - held and clock['peak'] == selector
            and clock['mux'] == (selector if stuck or held else 0), 'Unexpected mux state')
    require(f'MUX {selector} INPUT {khz*8000} SD {khz*1000} VERIFY {int(normal)} RESTORE {restore}' in rows,
            'Guest disagrees about the default clock')
    query = 'COMPROMISED DATA' if case == 'query-invalid' else 'SUCCESS'
    modes = '01' if case == 'no-hs' else '03'
    require(f'QUERY {query} MODES {modes} SEL {int(case == "query-invalid")} VER 0 BUSY 00' in rows,
            'Invalid support or function query')
    switch = 'SUCCESS' if raised else 'UNSUPPORTED' if attempted else 'NOT STARTED'
    result = 1 if raised else 15 if attempted else 0
    require(f'HIGH {switch} SEL {result} HZ {khz*2000 if raised else 0} VERIFY {int(verified)}' in rows,
            'Unexpected High Speed negotiation')
    hs = 769 if done else 2 if verified else int(raised)
    if burst and done:
        hs = pace['hs_batches']
        if case in ('burst-sample', 'burst-fifo'):
            require(hs == 771, 'Read beyond four-block comparison')
        elif case == 'burst-data':
            require(hs == 771 + 256, 'Read beyond corrupted prefix')
        elif not (dma and case in rx.FAILURES):
            require(hs >= 771 + 768, 'Missing prefix or random reads')
    require(pace == dict(switches=int(attempted), raised=int(raised), hs_batches=hs, high_mode=int(stuck or held)),
            'Unexpected High Speed model state')
    batches = (769 if normal else int(selected)) + int(attempted) + hs
    require(clock['high_batches'] == batches and
            reads['checks'] + int(case == 'rx-stop') == reads['batches'] >= 770 + batches,
            'Unexpected accelerated reads')
    if held:
        require((bus['cfg'], bus['last']) == ((0x183, 18) if case == 'rx-stop' else (0x18b, 13)),
                'Transfer or reconfiguration after RX hold')
    elif stuck:
        require(bus['cfg'] == 0x18b and bus['last'] == 13, 'Command after failed rollback')
    else:
        require(bus['cfg'] == 0x8b and bus['last'] == 17, 'Missing return to original SD mode')
    controls = rows
    if burst:
        headings = [i for i, row in enumerate(rows) if row.startswith('FIVE PASSES ')]
        require(len(headings) == 1, 'Missing control boundary')
        controls = rows[:headings[0]]
    lines = [r for r in controls if re.match(r'^[SR]\d+ ', r)]
    require(len(lines) == 6 and [r.split()[0] for r in lines] ==
            [op + str(freq) for freq in (13000, khz, khz * 2 if raised else 0) for op in 'SR'],
            'Wrong number or order of PACE rows')
    use = 3 if done else 2 if normal else 1
    require(all(r.split()[1:] == ['0'] * 8 for r in lines[2 * use:]), 'Read after failed check')
    files = [r.split()[2:] for r in rows if r.startswith('FILE US ')]
    require(len(files) == 1 and len(files[0]) == 6 and all(x.isdecimal() for x in files[0]) and
            all(x == '0' for x in files[0][2 * use:]), 'Invalid filesystem counters')
    # The diagnostic freezes the last command and its raw interrupt, even
    # for a host-side refusal after a successful mode-0 CMD6 data phase.
    last = ('18 INT 00009000' if case == 'burst-crc' else
            '18 INT 00008000' if case == 'hs-crc' else
            '18 INT 00000000' if case == 'burst-fifo' else
            '6 INT 00001000' if case in ('hs-refused', 'pll-off', 'query-invalid') else
            '13 INT 00000100' if case in ('rate-corrupt', 'hs-corrupt', 'burst-sample') else '0 INT 00000000')
    if dma and case in rx.FAILURES:
        _, _, command, event = rx.FAILURES[case]
        last = f'{command} INT {event:08X}'
    require(f'FAULT CMD {last}' in rows and bus['crc'] == int(case in ('hs-crc', 'burst-crc', 'rx-crc')),
            'Unexpected controller status at exit')
    return (13000, khz, khz * 2)[:use]


def check_burst(rows, case, report, expected):
    """Compare the grouped runs against the file generator and the independent MMIO log."""
    model, stream, hs = (report[k] for k in ('BURST', 'STREAM', 'PACE'))
    require(len(expected) == 4, 'Missing synthetic file digests')
    progress = [r for r in rows if r.startswith('BURST ') and ' PASS ' in r]
    rows = rows[next(i for i, row in enumerate(rows) if row.startswith('FIVE PASSES ')):]
    dma = 'DMA' in report
    complete = case in ('ok', 'restore-stuck') or (not dma and case in ('alt', 'msdc400'))
    window = case in ('burst-crc', 'rx-crc')
    scans = (5, 5, 5, 5) if complete else (1, 1, 0, 0) if window else (0, 0, 0, 0)
    groups = [r for r in rows if re.fullmatch(r'GROUP WORDS \d+ LONG \d+ LARGEST \d+', r)]
    require(len(groups) == 1, 'Missing FIFO counters')
    words, long_reads, largest = map(int, groups[0].split()[2::2])
    require(largest == (128 if window else stream['largest']) and
            model['long_reads'] == long_reads + int(window) and
            model['altered'] == int(case in ('burst-sample', 'burst-data', 'rx-sample', 'rx-guard', 'rx-data')), 'Unverified grouped transfer')
    require(len([r for r in rows if re.match(r'^[SRWL][0-5] ', r)]) == 4 and
            len([r for r in rows if r.startswith('RUN ')]) == 4, 'Ambiguous series')
    report['series'] = {}
    data_sectors = 0
    for kind, n, digest64, calls, sectors in zip('SRWL', scans, expected, (256, 512, 64, 256),
                                                (32768, 4096, 131072, 524288), strict=True):
        result = [r.split()[1:] for r in rows if r.startswith(f'{kind}{n} ')]
        runs = [r.split()[2:] for r in rows if r.startswith(f'RUN {kind} ')]
        require(len(result) == 1 and len(result[0]) == 8 and len(runs) == 1 and len(runs[0]) == 7,
                'Missing series or per-pass rates')
        require(runs[0][-2:] == ['FNV', digest64 if n else '0' * 16], 'Wrong peer digest')
        rates = list(map(int, runs[0][:5]))
        rate, wall, p50, p95, p99, maximum, actual, count = map(int, result[0])
        require(all(x > 0 for x in rates[:n]) and not any(rates[n:]) and count == n * calls and
                n * sectors <= actual <= n * (sectors + 4096), 'Incomplete pass or impossible I/O')
        if complete:
            require(rate == sorted(rates)[2] and 0 < wall <= rate and 0 < p50 <= p95 <= p99 <= maximum,
                    'Incorrect throughput median or pooled percentiles')
        else:
            require(not any((rate, wall, p50, p95, p99, maximum)), 'Aggregate on a failed pass')
        report['series'][kind] = dict(passes=n, sectors=actual, requests=count)
        data_sectors += actual
    if complete:
        if dma:
            # Each synthetic FAT miss uses 64 sectors of PIO. Open and
            # initial positioning precede the per-series sector snapshot.
            # Count *all* such reads from the independent host CMD18 total.
            incoming = report['DMA']
            extra = hs['hs_batches'] - (772 + incoming['starts'] + 5 * 512)
            payload = incoming['blocks'] + 5 * 4096  # RX includes the four-sector pilot
            require(0 <= extra <= 5 * 64 and payload - 4 <= data_sectors <= payload - 4 + 64 * extra and
                    words == 128 * (8 + payload + 64 * extra), 'Unaccounted PIO or DMA bytes')
        require(words >= 512 + data_sectors * 128 and largest == 1024 and
                model['long_blocks'] >= 3200 * 1024 and long_reads >= 3200 and
                hs['hs_batches'] >= 771 + 5 * (256 + 512) + long_reads, 'Missing sustained I/O')
        require(report['MSDC']['words'] >= words + 3 * 36864 * 128, 'Insufficient FIFO reads')
        require(progress ==
                [f'BURST {mode} PASS {i} OF 5' for mode in ('WINDOW', 'LONG') for i in range(1, 6)],
                'Missing progress or wrong pass order')
    elif window:
        require(model['long_reads'] == 1 and model['long_blocks'] == 1024 and
                words >= 512 + data_sectors * 128, 'Unexpected failing long read')
    else:
        require(not model['long_reads'] and not model['long_blocks'], 'Long read after failed guard')
        if dma:
            prefix = 512 if case in ('alt', 'msdc400', 'burst-sample', 'rx-busy') else 0
            if report['DMA']['sample']:
                prefix = 1024 + (512 if case in ('rx-sample', 'rx-data') else 0)
            require(words == prefix + (32768 * 128 if case == 'rx-data' else 0),
                    'Unexpected receive after refusal')
        elif case == 'burst-data':
            require(words >= 512 + 32768 * 128, 'Missing altered prefix')
        else:
            require(words == (512 if case == 'burst-sample' else 0), 'Unexpected grouped reads')


def check_display(rows, mmio, handoff, reject_display=False, *, gop_control=0x31ff):
    """The synthetic two-plane profile must agree with SEC even after log reset."""
    require(not reject_display or handoff, 'No handoff to reject')
    require(mmio['plane'] == int(handoff and not reject_display), 'Unexpected display source write')
    expected = ['DISPLAY HANDOFF SUCCESS WRITE 1 SRC 12 TO 10 STABLE 1',
                f'GOP CTRL {gop_control:08X} PITCH 21FF1100'] if handoff else []
    if reject_display:
        expected = ['DISPLAY HANDOFF UNSUPPORTED WRITE 0 SRC 00 TO 00 STABLE 0',
                    'GOP CTRL 00000000 PITCH 00000000']
    require([r for r in rows if r.startswith(('DISPLAY HANDOFF ', 'GOP CTRL '))] == expected,
            'Missing or ambiguous SEC display result')


def read_metrics(log, columns):
    report = {}
    coverage = None
    for line in log.splitlines():
        if line == machine.media.TYPER2:
            continue
        if line.startswith('RX-VOLUME '):
            bitmap = bytes.fromhex(line[10:])
            require(coverage is None and len(bitmap) == IMAGE // 4096, 'Invalid sector bitmap')
            coverage = sum(x.bit_count() for x in bitmap)
            continue
        tag, *values = line.split()
        name = tag[3:]
        require(tag.startswith('RX-') and name in columns and name not in report and
                all(re.fullmatch(r'0|[1-9]\d{0,9}', x) for x in values), 'Unknown QEMU event')
        report[name] = dict(zip(columns[name].split(), map(int, values), strict=True))
    if 'CARD' in columns:
        require(coverage is None, 'Two different types of coverage')
        coverage = report.get('CARD', {}).get('used')
    require(report.keys() == columns.keys() and coverage is not None, 'Incomplete report')
    return report, coverage


def check(rows, reason, log, case, expected, small, rate_lab=False, pace_lab=False, burst_lab=False,
          display_handoff=False, receive_v2=False, reject_display=False, dma=False):
    require(reason == 'guest-reset', 'Missing guest reset')
    require(not any('STARTIMAGE' in r or 'READYTOBOOT' in r for r in rows), 'Unexpected OS launch')
    columns = dict(machine.media.COLUMNS, STREAM='batches stops checks largest pending')
    end = BURST_END if burst_lab else PACE_END if pace_lab else RATE_END if rate_lab else END
    if burst_lab:
        require(pace_lab, 'Grouped FIFO without High Speed')
        columns['BURST'] = 'long_reads long_blocks altered'
    if pace_lab:
        require(rate_lab and small, 'Unqualified High Speed profile')
        columns['PACE'] = 'switches raised hs_batches high_mode'
    if rate_lab:
        columns['RATE'] = 'queries latches peak mux high_batches'
    if dma:
        require(burst_lab and display_handoff and receive_v2, 'Missing receive prerequisites')
        columns['DMA'] = rx.COLUMNS
    report, coverage = read_metrics(log, columns)
    check_display(rows, report['MMIO'], display_handoff, reject_display)
    if dma:
        rx.check(rows, case, report)
    if receive_v2:
        require(burst_lab and display_handoff, 'Wrong receive profile')
        if case != 'one-bit':
            for key in 'WL':
                times = [r.split()[2:] for r in rows if r.startswith(key + ' GROUP ')]
                require(len(times) == 1 and len(times[0]) == 4 and all(t.isdecimal() for t in times[0]),
                        'Missing receive timings')
                done = case in ('ok', 'restore-stuck') or (not dma and case in ('alt', 'msdc400'))
                require((int(times[0][1]) > 0) == done, 'Unexpected long transfer timing')
    s = report['STREAM']
    pending = int(dma and case == 'rx-stop')
    require(s['pending'] == pending and s['batches'] == s['stops'] + pending and
            s['largest'] <= (1024 if burst_lab else 128),
            'Unterminated or oversized transfer')
    labels = (check_pace(rows, case, report, burst_lab) if pace_lab else
              check_rate(rows, case, report) if rate_lab else (17, 18))
    if case == 'one-bit':
        if burst_lab:
            require(not any(report['BURST'].values()), 'Grouped I/O on one-bit media')
        require(not s['batches'] and not s['checks'] and end not in rows and
                report['MSDC']['width'] == 1 and report['MSDC']['last'] == 51 and
                not report['MSDC']['wide'] and (not small or all(
                    r in rows for r in machine.media.CLOSED[case])), 'Unexpected single-bit result')
    else:
        require(end in rows and any(r.startswith('SD FAST=SUCCESS WIDTH=4 CLOCK=13000000 ') for r in rows),
                'Missing verified legacy profile or report')
        if case == 'ok' or rate_lab:
            if not rate_lab:
                require('SD STREAM SUCCESS STAGE 5 BACK SUCCESS HZ 13000000' in rows,
                        'Stream did not complete')
            if not pace_lab and (not rate_lab or len(labels) == 2):
                require('FAULT CMD 0 INT 00000000' in rows, 'Unexpected data failure')
            report['reads'] = {}
            if burst_lab:
                check_burst(rows, case, report, expected)
                expected = expected[:2]
            for kind, value in zip('SR', expected, strict=True):
                values = [value] * len(labels) + ['0' * 16] * ((3 if pace_lab else 2) - len(labels))
                if case == 'hs-crc' and kind == 'S':
                    values[-1] = 'CBF29CE484222325'  # Initial hash, no complete high-speed read.
                require(f'FNV {kind} ' + ' '.join(values) in rows, f'Unexpected {kind} data')
                for op in labels:
                    matches = [r.split()[1:] for r in rows if r.startswith(f'{kind}{op} ')]
                    require(len(matches) == 1 and len(matches[0]) == 8, 'Invalid measurement')
                    rate, wall, p50, p95, p99, maximum, sectors, calls = map(int, matches[0])
                    require(rate >= wall > 0 and 0 < p50 <= p95 <= p99 <= maximum and
                            calls == (256 if kind == 'S' else 512) and
                            sectors >= (32768 if kind == 'S' else 4096), 'Timing or coverage mismatch')
                    report['reads'][f'{kind}{op}'] = dict(calls=calls, sectors=sectors)
                    if small and kind == 'R':
                        # Data plus, at most, another 2 MiB for FAT lookups.
                        require(sectors <= 8192, 'Excessive 4 KiB read amplification')
            long_io = burst_lab and (case in ('ok', 'restore-stuck', 'burst-crc', 'rx-crc') or
                                     (not dma and case in ('alt', 'msdc400')))
            if long_io and case not in ('burst-crc', 'rx-crc'):
                require(coverage >= 272 * 2048, 'Missing distinct sectors for sustained file')
            require(s['checks'] + pending == s['batches'] >= 769 and s['largest'] == (1024 if long_io else 128) and
                    coverage >= 32768 + 4096 and report['MSDC']['words'] >= len(labels) * 36864 * 128,
                    'Missing sequential or random reads')
            require(f"CMD18 {s['batches']} STOP {s['stops']} CHECK {s['checks']}" in ' '.join(rows),
                    'Host/guest command count mismatch')
        else:
            need = {'bad-sample': ('COMPROMISED DATA', 3, 1, 1),
                    'stop-crc': ('CRC ERROR', 3, 1, 0),
                    'stream-crc': ('CRC ERROR', 4, 2, 2)}
            error, stage, batches, checks = need[case]
            require(f'SD STREAM {error} STAGE {stage} BACK SUCCESS HZ 13000000' in rows and
                    s['batches'] == batches and s['checks'] == checks, 'Wrong failure or recovery')
    return dict(case=case, reset=reason, distinct_sectors=coverage, **report)


def run(program, native, cases=None, jobs=1, reject_display=False):
    firmware = native.read_bytes()
    report = require_native_lab(firmware)
    require(report['sd_stream_read_only_lab'], 'Expected the isolated stream variant')
    require(not reject_display or report['display_handoff'], 'Expected the SEC handoff profile')
    small = report['sd_stream_small_fat']
    rate_lab = report['sd_rate_lab']
    pace_lab = report['sd_pace_lab']
    burst_lab = report['sd_burst_lab']
    allowed = BURST_CASES if burst_lab else PACE_CASES if pace_lab else RATE_CASES if rate_lab else CASES
    dma = report['sd_burst_dma_lab']
    if dma:
        allowed = rx.CASES
    cases = allowed if cases is None else tuple(cases)
    require(cases and set(cases) <= set(allowed) and len(cases) == len(set(cases)),
            'Wrong fault scenario for this firmware')
    version = subprocess.check_output([program, '--version'], text=True).splitlines()[0]
    require(version.split()[:4] == ['QEMU', 'emulator', 'version', '10.0.13'], 'Unexpected QEMU version')
    with tempfile.TemporaryDirectory(prefix='sd-test-') as tmp:
        work = Path(tmp)
        require(shutil.disk_usage(work).free > 800 << 20, 'Insufficient space for synthetic FAT')
        (work / 'native.fd').write_bytes(firmware)
        machine.build.verified(work / 'native.fd', report['fd_sha256'])
        (rate_tree if rate_lab else machine.board_tree)(work)
        if reject_display:
            reject_display_tree(work)
        machine.tables.build_entry(work)
        disk(work)
        expected = [digest(range(4096)), digest(positions())]
        if burst_lab:
            expected.extend([digest(range(208 * 256, 272 * 256)), digest(range(256 * 256))])

        def one(case):
            rows, reason, log = boot(program, work, case, burst_lab)
            return check(rows, reason, log, case, expected, small, rate_lab, pace_lab, burst_lab,
                         report['display_handoff'], report['sd_burst_receive_v2'], reject_display, dma)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(one, cases))
        return dict(version=version, fd_sha256=report['fd_sha256'], small_fat=small,
                    display_handoff=report['display_handoff'], reject_display=reject_display,
                    receive_v2=report['sd_burst_receive_v2'], dma=dma,
                    expected_fnv=expected, runs=results, rate_lab=rate_lab, pace_lab=pace_lab, burst_lab=burst_lab)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('qemu', type=Path)
    p.add_argument('fd', type=Path)
    p.add_argument('--case', action='append', choices=sorted(set(CASES + RATE_CASES + BURST_CASES + rx.CASES)))
    p.add_argument('--jobs', type=int, default=1, choices=range(1, 8))
    p.add_argument('--reject-display', action='store_true',
                   help='Use an incompatible synthetic OVL0 binding and require zero source writes')
    args = p.parse_args()
    print(json.dumps(run(args.qemu.resolve(), args.fd.resolve(), args.case, args.jobs, args.reject_display), indent=2))
