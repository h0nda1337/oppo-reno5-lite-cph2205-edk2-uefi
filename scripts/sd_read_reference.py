#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Summarize matching QD1 trials from sd_coloros_read.c without exporting paths."""
import argparse
import json
import re
import statistics
from pathlib import Path


def validate(data):
    for key in ('size', 'start_kib', 'span_kib', 'block_kib', 'count',
                'advice_errno', 'evict_errno', 'read_bytes', 'wall_ns'):
        if type(data.get(key)) is not int:
            raise ValueError(f'invalid {key}')
    span, block, count = data['span_kib'], data['block_kib'], data['count']
    start = data['start_kib']
    if (not 0 < count <= 16384 or not 0 < block <= 1024 or block % 4
            or not 0 <= start <= 1048576 or start % 4
            or not 0 < span <= 1048576 or span % (block * count)
            or (start + span) * 1024 > data['size']
            or data.get('pattern') not in ('seq', 'rand')
            or (data['pattern'] == 'seq' and span != block * count)
            or data.get('mode') not in ('buffered', 'direct', 'evict')):
        raise ValueError('invalid workload')
    samples = data.get('request_ns')
    if (not isinstance(samples, list) or len(samples) != count
            or any(type(ns) is not int or ns <= 0 for ns in samples)
            or sum(samples) > data['wall_ns']):
        raise ValueError('invalid sample count or time')
    if not isinstance(data.get('fnv64'), str) or not re.fullmatch('[0-9a-f]{16}', data['fnv64']):
        raise ValueError('missing FNV-1a')
    if data['advice_errno'] or data['evict_errno']:
        raise ValueError('unsuccessful file advice')
    if data['mode'] == 'direct' and data['read_bytes'] != count * block * 1024:
        raise ValueError('direct read accounting mismatch')


def percentiles(times):
    times = sorted(times)
    return {f'p{p}_ns': times[(p * len(times) + 99) // 100 - 1]
            for p in (50, 95, 99, 100)}


def summarize(rows):
    if not rows:
        raise ValueError('no trials')
    keys = ('size', 'start_kib', 'span_kib', 'block_kib', 'count',
            'pattern', 'mode', 'fnv64')
    trials, samples = [], []
    for data in rows:
        validate(data)
        if any(rows[0][k] != data[k] for k in keys):
            raise ValueError('different workload, file size or digest')
        times = data['request_ns']
        samples.extend(times)
        trials.append({'read_bytes': data['read_bytes'], 'read_ns': sum(times),
                       'wall_ns': data['wall_ns'], **percentiles(times)})
    workload = {k: rows[0][k] for k in keys}
    kib = workload['count'] * workload['block_kib']
    rates = {k: statistics.median(kib * 10**9 / t[k] for t in trials)
             for k in ('read_ns', 'wall_ns')}
    return {**workload, 'trials': trials, 'requests': len(samples),
            'median_read_kib_s': round(rates['read_ns'], 3),
            'median_with_fnv_kib_s': round(rates['wall_ns'], 3),
            **percentiles(samples)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trial', nargs='+', type=Path)
    paths = parser.parse_args().trial
    print(json.dumps(summarize([json.loads(p.read_bytes()) for p in paths]), indent=2))


if __name__ == '__main__':
    main()
