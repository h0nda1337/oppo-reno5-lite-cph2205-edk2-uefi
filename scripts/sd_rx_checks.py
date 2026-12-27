# SPDX-License-Identifier: BSD-2-Clause
"""Cross-check guest receive counters against the separate synthetic MSDC1 model."""
import re

from ram_virt_checks import require

# Expected status, BURST stage, last failed command, interrupt.
FAILURES = {
    'alt': ('UNSUPPORTED', 9, 0, 0),
    'msdc400': ('UNSUPPORTED', 9, 0, 0),
    'rx-busy': ('DEVICE ERROR', 9, 0, 0),
    'rx-high': ('UNSUPPORTED', 9, 13, 0x100),
    'rx-address': ('DEVICE ERROR', 9, 13, 0x100),
    'rx-stale': ('DEVICE ERROR', 9, 18, 0x1000),
    'rx-sample': ('COMPROMISED DATA', 9, 0, 0),
    'rx-guard': ('COMPROMISED DATA', 9, 13, 0x100),
    'rx-crc': ('CRC ERROR', 12, 18, 0xb000),
    'rx-stall': ('TIME OUT', 9, 18, 0),
    'rx-stop': ('DEVICE ERROR', 9, 18, 0x3000),
    'rx-data': ('COMPROMISED DATA', 10, 0, 0),
    'rx-axi': ('DEVICE ERROR', 9, 18, 0x803000),
}
HELD = ('rx-busy', 'rx-stop')
CASES = ('ok', *FAILURES, 'no-hs', 'one-bit', 'burst-sample', 'burst-fifo', 'restore-stuck')
COLUMNS = 'sample starts stops restored blocks active programmed'


def check(rows, case, report):
    """An unconfirmed stop leaves the model pending until guest reset."""
    model = report['DMA']
    stream = report['STREAM']
    require(case in CASES, 'Wrong receive scenario')
    lines = [r for r in rows if r.startswith('DMA ')]
    if case == 'one-bit':
        require(not lines and not any(model.values()), 'Receive on one-bit media')
        return
    require(len(lines) == 2, 'Missing or ambiguous receive result')
    pilot = re.fullmatch(r'DMA PILOT ([01]) STEP ([0-7]) HOLD ([01]) EVENT ([0-9A-F]{8}) SECTORS (\d+)', lines[0])
    counts = re.fullmatch(r'DMA START (\d+) DONE (\d+) GUARD (\d+) WAIT US (\d+) COPY US (\d+)', lines[1])
    require(pilot and counts, 'Malformed receive result')
    verified, step, hold, event, sectors = pilot.groups()
    started, done, guards, wait, copy = map(int, counts.groups())
    full = case in ('ok', 'restore-stuck')
    accepted = full or case in ('rx-crc', 'rx-data')
    step_id = {'rx-high': 1, 'rx-address': 2, 'rx-stale': 4,
               'rx-crc': 5, 'rx-axi': 5, 'rx-stall': 5, 'rx-stop': 5, 'rx-guard': 6}.get(
                   case, 7 if accepted or case == 'rx-sample' else 0)
    target_event = {'rx-stale': 0x1000, 'rx-crc': 0xb000, 'rx-axi': 0x803000,
                    'rx-stall': 0}.get(case, 0x3000 if step_id >= 5 else 0)
    require((int(verified), int(step), int(hold), int(event, 16)) ==
            (int(accepted), step_id, int(case in HELD), target_event), 'Unexpected receive phase or event')
    live = int(case == 'rx-stop')
    expected = (1 + 1280 + 3200 if full else 258 if case == 'rx-crc' else
                257 if case == 'rx-data' else int(step_id >= 5))
    complete = expected - int(step_id == 5)
    intact = complete - int(step_id == 6)
    accepted_blocks = (4 + (1280 * 128 + 3200 * 1024 if full else 256 * 128)
                       if accepted else 4 if case == 'rx-sample' else 0)
    require((started, done, guards, int(sectors)) == (expected, complete, intact, accepted_blocks),
            'Receive completion or guard count differs from workload')
    require((done > 0) == (wait > 0) and (guards > 0) == (copy > 0), 'Missing receive timing')
    moved = (accepted_blocks + 1024 if case == 'rx-crc' else accepted_blocks if accepted else
             4 if started and case != 'rx-stall' else 0)
    restores = expected - live + int(case in ('rx-address', 'rx-stale'))
    require(model == dict(sample=int(step_id > 0), starts=expected, stops=expected, restored=restores,
                          blocks=moved, active=live, programmed=live), 'Receive model mismatch')
    require(stream['pending'] == live and stream['batches'] - stream['stops'] == live,
            'Unexpected card stop after RX fault')
    if case in FAILURES:
        hs = report['PACE']['hs_batches']
        if case == 'rx-crc':
            require(hs >= 773 + 256 + 512 + 1, 'Long transfer before control passes')
        else:
            require(hs == 771 + int(step_id > 0) + int(step_id >= 4) + (256 if case == 'rx-data' else 0),
                    'Reads continued past the first failing check')
