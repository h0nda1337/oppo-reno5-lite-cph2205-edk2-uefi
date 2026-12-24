#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Rebuild or check the compact record of the synthetic firmware vendor regression."""
import argparse
import hashlib
import json
from pathlib import Path
import re

from ram_virt_checks import require


DIR = Path(__file__).resolve().parents[1] / 'evidence'
PUBLIC = DIR / 'ram-replays-v2-2026-12-24.json'
REPORTS = ('linux-ram-virt', 'linux-ram-pages', 'linux-ram-audit', 'ram-watch', 'ram-late')
KEY = 'qemu_only_fd'
DATE = '-2026-12-24.json'


def load(path):
    def unique(items):
        obj = dict(items)
        require(len(obj) == len(items), 'Duplicate report field')
        return obj
    return json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique)


def canonical(obj):
    return json.dumps(obj, allow_nan=False, sort_keys=True, separators=(',', ':')).encode('ascii')


def replace(doc, pairs):
    """Change only named FD fields. No other input or measurement may be different."""
    if isinstance(doc, dict):
        if KEY in doc:
            require(set(doc) == {KEY, 'LINUX.EFI', 'INITRD.GZ', 'synthetic_fdt'},
                    'Incomplete input digests')
            return {**doc, KEY: pairs[doc[KEY]]}
        return {k: replace(v, pairs) for k, v in doc.items()}
    if isinstance(doc, list):
        return [replace(v, pairs) for v in doc]
    return doc


def summarize(actual=None, *, pairs=None):
    if actual is not None:
        require(len(actual) == 2 and pairs is None, 'Supply two fresh results or a digest mapping')
    else:
        require(isinstance(pairs, dict), 'Missing compact record')
    changed, summaries = {}, {}
    for i, name in enumerate(REPORTS):
        original = load(DIR / (name + DATE))
        if i < 2:
            current = actual[i] if actual is not None else replace(original, pairs)
        else:
            current = load(DIR / (name + '-v2' + DATE))

        def fields(obj):
            if i == 0:
                return [r['sha256'][KEY] for r in obj['runs']]
            if i == 1:
                return [r['sha256'][KEY] for r in obj['runs']] + [
                    obj['trace'][mode]['sha256'][KEY] for mode in ('edge', 'slot')]
            return [obj['sha256' if i == 2 else 'inputs'][KEY]]

        previous, latest = fields(original), fields(current)
        require(len(previous) == (3, 5, 1, 1, 1)[i], 'Wrong number of FD records')
        for before, after in zip(previous, latest, strict=True):
            require(all(re.fullmatch('[0-9a-f]{64}', h) for h in (before, after))
                    and before != after and changed.setdefault(before, after) == after,
                    'Expected consistent FD revisions')
        expected = replace(original, changed)
        require(canonical(expected) == canonical(current), f'Unexpected regression in {name}')
        resets = current.get('guest_resets', len(previous))
        require(resets == (3, 5, 1, 129, 11)[i], 'Incomplete run count')
        summaries[name] = dict(boots=resets, fd_fields=len(previous),
                               canonical_sha256=hashlib.sha256(canonical(current)).hexdigest())
    require(len(changed) == len(set(changed.values())) == 6 and not changed.keys() & set(changed.values()),
            'Expected six independent FD pairs')
    return dict(scope='QEMU only. Compared all recorded fields after replacing only the synthetic FD digests.',
                boots=sum(r['boots'] for r in summaries.values()), other_field_changes=0,
                old_to_new_fd_sha256=changed, reports=summaries)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--verify', action='store_true', help='reconstruct the two reports from the public changes')
    p.add_argument('--virt', type=Path, help='complete EDGE, SLOT and TYPES replay')
    p.add_argument('--pages', type=Path, help='page report including both traces')
    args = p.parse_args()
    if args.verify and not args.virt and not args.pages:
        ref = load(PUBLIC)
        result = summarize(pairs=ref['old_to_new_fd_sha256'])
        require(canonical(ref) == canonical(result), 'Changed reconstruction')
    elif not args.verify and args.virt and args.pages:
        result = summarize([load(args.virt), load(args.pages)])
    else:
        p.error('Pass --verify alone, or both --virt and --pages')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
