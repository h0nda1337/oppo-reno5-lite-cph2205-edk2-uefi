#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Compare photographed QD1 series with the CPH2205 ColorOS direct read trials."""
import argparse
import json
from pathlib import Path
import statistics

REFERENCE = Path(__file__).resolve().parents[1] / 'evidence' / 'msdc1-coloros-f72-2026-12-26.json'
# Patterns use KiB, in the same order as the firmware's final table.
LOADS = (
    ('S5', 'prefix', 0, 16384, 64, 256, 'seq'),
    ('R5', 'random', 81920, 131072, 4, 512, 'rand'),
    ('W5', 'sequential', 212992, 65536, 1024, 64, 'seq'),
    ('L5', 'sustained', 0, 262144, 1024, 256, 'seq'),
)


def require(valid, detail):
    if not valid:
        raise ValueError(detail)


def direct_rates(ref, block, count):
    trials = ref['trials']
    require(len(trials) == 5 and all(t['read_bytes'] == block * count * 1024 and
            0 < t['read_ns'] <= t['wall_ns'] for t in trials), 'direct I/O coverage')
    for name, key in (('read_ns', 'median_read_kib_s'), ('wall_ns', 'median_with_fnv_kib_s')):
        median = statistics.median(block * count * 10**9 / t[name] for t in trials)
        require(round(median, 3) == ref[key], 'reference median')
    return [round(block * count * 10**12 / t['read_ns']) for t in trials]


def check_phases(test, block, index, row):
    """Check independent rounded means against elapsed time over all requests."""
    key = row['coloros_workload']
    phases = test['phase_us'][index]
    require(phases['coloros_workload'] == key, key + ' phase order')

    def validate(parts, limit):
        # Four durations rounded independently to the nearest microsecond.
        # Reader bookkeeping between transfers can be outside these phases.
        require(isinstance(parts, dict) and set(parts) == {'first', 'data', 'stop', 'file'} and
                all(type(v) is int and v >= 0 for v in parts.values()) and
                parts['first'] > 0 and parts['data'] > 0 and sum(parts.values()) <= limit + 2,
                key + ' phase timing')

    if index < 2:
        ctrl = test['readings'][4 + index]
        require(ctrl['coloros_workload'] == key and ctrl['label'] ==
                row['label'][0] + str(test['clock_hz'] // 1000) and
                ctrl['fnv64'] == row['fnv64'] and ctrl['calls'] * 5 == row['requests'] and
                ctrl['read_kib_s'] > 0, key + ' control workload')
        # Controls report truncated integer KiB/s, so this bounds the mean from above.
        validate(phases['control'], block * 10**6 / ctrl['read_kib_s'])
        require(ctrl['outside_reader_mean_us'] == phases['control']['file'], key + ' file timing')
    # Equal request counts per pass. Rates are rounded in milli-KiB/s.
    rates = row['trials_read_millikib_s']
    validate(phases['grouped'], statistics.mean(block * 10**9 / (v - 0.5) for v in rates))
    return round(statistics.mean(block * 10**9 / v for v in rates), 3)


def check_dma(test):
    """Constrain a completed physical CPH2205 run, including the private 2 KiB pilot."""
    dma = test['dma']
    cmd = test['command_counts']
    pilot = 4
    # S uses 64 KiB per CMD18. Each MiB of W/L is split into two commands.
    transfers = (5 * 256, 0, 5 * 64 * 2, 5 * 256 * 2)
    blocks = (128, 0, 1024, 1024)
    expected = 1 + sum(transfers)
    sectors = pilot + sum(a * b for a, b in zip(transfers, blocks))
    require(test['stage'] == 30 and test['clock_hz'] == 48000000 and test['selector']['source'] == 4 and
            test['selector']['input_hz'] == 192000000 and test['pio'] is False and
            dma['pio_4k'] is True and dma['pilot_verified'] is True and dma['held'] is False and
            dma['step'] == 7 and dma['sectors'] == sectors and
            dma['starts'] == dma['done'] == dma['guards'] == expected, 'receive pilot, clock or counts')
    event = dma['event']
    require(type(event) is int and event >= 0 and event & 0x1000 and not event & ~0x3040,
            'unexpected receive interrupt')
    require(cmd['cmd18'] >= sum(transfers) + 5 * 512 + 3 * (256 + 512) + 4 and
            test['long_reads'] == 3200 and
            test['grouped_words'] >= (12 + sum(r['sectors'] for r in test['series'])) * 128,
            'incomplete DMA or PIO coverage')
    # One pre-series pilot is outside the measured workloads. Both hardware
    # waits and the guarded copy are included in the long/prefix data phase.
    waits = dma['mean_wait_us']
    copies = dma['mean_copy_us']
    included = sum((phase['grouped']['data'] + .5) * row['requests']
                   for phase, row, n in zip(test['phase_us'], test['series'], transfers) if n)
    require(all(type(t) is int and t > 0 for t in (waits, copies)) and
            (waits + copies - 1) * expected <= included + 200000, 'receive phase timing')


def compare(test, baseline):
    require(test['coloros_reference'] == REFERENCE.name and baseline['sha256_repeat_equal'] and
            test['sha256_equal_before_after'] and all(test[k] == baseline[k]
            for k in ('test_file', 'bytes', 'sha256')), 'different source files')
    require(test['outcome'] == test['back'] == 'SUCCESS' and test['selector']['verified'] and
            test['selector']['restore'] == 'SUCCESS' and test['cmd6']['high_verified'] and
            test['fault'] == {'command': 0, 'interrupt': 0}, 'incomplete trial or failed return')
    cmd = test['command_counts']
    require(cmd['cmd18'] == cmd['stop'] == cmd['check'] and cmd['cmd18'] > 0, 'incomplete commands')
    require(test['bus_width'] == 4 and 0 < test['clock_hz'] <= 50000000 and
            test['timer_hz'] == 13000000, 'unexpected bus or counter')
    require(len(test['series']) == len(LOADS), 'missing workloads')
    version = test.get('receive_version', 1)
    require(type(version) is int and version in (1, 2, 3), 'unknown receive version')
    require(('dma' in test) == (version == 3) and (version == 3 or test['pio'] is True),
            'receive mode mismatch')
    if version >= 2:
        require(len(test['phase_us']) == len(LOADS) and len(test['readings']) == 6 and
                test['largest_blocks'] == 1024 and test['long_reads'] >= 3200 and
                cmd['cmd18'] >= test['long_reads'] + 6144 and
                test['grouped_words'] >= 512 + 128 * sum(r['sectors'] for r in test['series']),
                'incomplete grouped counts')
    result = {}
    for index, (row, (label, key, start, span, block, count, pattern)) in enumerate(zip(test['series'], LOADS)):
        ref = baseline['direct_qd1'][key]
        require((ref['start_kib'], ref['span_kib'], ref['block_kib'], ref['count'],
                 ref['pattern'], ref['mode']) == (start, span, block, count, pattern, 'direct') and
                ref['size'] == baseline['bytes'], key + ' reference')
        require(row['label'] == label and row['coloros_workload'] == key and
                row['fnv64'] == ref['fnv64'] and row['requests'] == ref['requests'] == 5 * count and
                0 <= row['sectors'] - 10 * block * count <= 5 * 4096, key + ' data')
        rates = row['trials_read_millikib_s']
        raw = row['median_read_millikib_s']
        total = row['median_with_fnv_millikib_s']
        visible = sorted(v for v in rates if v is not None)
        require(len(rates) == 5 and all(type(v) is int and 0 < v * 8192 <=
                test['clock_hz'] * test['bus_width'] * 1000 for v in visible) and
                0 < total <= raw, key + ' rates')
        # LK covered two digits on the first L run of the original BURST trial.
        # Keep the displayed L5 median. Check compatibility with the visible
        # digits without imputing the missing value or treating it as zero.
        if len(visible) == 5:
            require(raw == statistics.median(rates), key + ' median')
        else:
            require(version == 1 and label == 'L5' and len(visible) == 4 and rates[0] is None and
                    row.get('first_rate_visible_suffix') == '803629' and test.get('obscured') and
                    any(statistics.median(visible + [v]) == raw
                        for v in range(803629, test['clock_hz'] * test['bus_width'] * 1000 // 8192 + 1,
                                       1000000)), key + ' incomplete trial')
        quantiles = [row[k] for k in ('p50_ns', 'p95_ns', 'p99_ns', 'max_ns')]
        hz = test['timer_hz']
        require(quantiles[0] > 0 and sorted(quantiles) == quantiles and
                all(round(round(t * hz / 10**9) * 10**9 / hz) == t for t in quantiles),
                key + ' counter rounding')
        other = direct_rates(ref, block, count)
        target = statistics.median(other)
        result[key] = {
            'mib_s': round(raw / 1024000, 6),
            'target_mib_s': round(target / 1024000, 6),
            'percent_of_target': round(100 * raw / target, 3),
            'rate_met': raw >= target,
            'median_recomputed': len(visible) == 5,
            'visible_rates': len(visible),
            'visible_rates_at_or_above_target': sum(v >= target for v in visible),
            'with_fnv_mib_s': round(total / 1024000, 6),
            'with_fnv_target_mib_s': round(ref['median_with_fnv_kib_s'] / 1024, 6),
            'extra_sectors': row['sectors'] - 10 * block * count,
            'latency_delta_ns': {p: v - ref['p' + p + '_ns']
                                 for p, v in zip(('50', '95', '99', '100'), quantiles)},
        }
        if version >= 2:
            result[key]['mean_request_us'] = check_phases(test, block, index, row)
    if version == 3:
        check_dma(test)
    return result


def table(result, baseline):
    """Render only verified comparisons. The first value of each pair is EDK2."""
    lines = ['Cada par muestra EDK2 / ColorOS F.72.',
             '', '| Lectura | MiB/s | p50 (ms) | p95 (ms) | p99 (ms) | Máximo (ms) |',
             '|---|---:|---:|---:|---:|---:|']

    def pair(a, b):
        return f'{a:.3f} / {b:.3f}'.replace('.', ',')

    for label, key in (('Inicio de 16 MiB', 'prefix'), ('Aleatoria de 4 KiB', 'random'),
                       ('Ventana de 64 MiB', 'sequential'), ('Sostenida de 256 MiB', 'sustained')):
        row = result[key]
        ref = baseline['direct_qd1'][key]
        columns = [label, pair(row['mib_s'], row['target_mib_s'])]
        for q in ('50', '95', '99', '100'):
            target = ref['p' + q + '_ns']
            columns.append(pair((target + row['latency_delta_ns'][q]) / 1e6, target / 1e6))
        lines.append('| ' + ' | '.join(columns) + ' |')
    return '\n'.join(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('evidence', type=Path)
    p.add_argument('--table', action='store_true', help='Show paired EDK2 and ColorOS rates and latencies')
    args = p.parse_args()
    try:
        baseline = json.loads(REFERENCE.read_bytes())
        result = compare(json.loads(args.evidence.read_bytes()), baseline)
    except (OSError, ValueError, KeyError, TypeError, ArithmeticError) as exc:
        p.error(str(exc))
    print(table(result, baseline) if args.table else json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
