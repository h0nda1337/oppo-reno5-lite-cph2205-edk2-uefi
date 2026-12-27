#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Inspect local PE43 INF text for platform mentions. This does not establish driver binding."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

TERMS = {
    'platform': r'(?:MT6779|MTK6779|CPH2205|MSDC[0-9]?)\b',
    'vendor': r'(?:MediaTek|ACPI\\(?:VEN_)?MTK[A-F0-9]{4}|PCI\\VEN_14C3)',
    'usb': r'ACPI\\PNP0D10\b',
    'sd': r'ACPI\\PNP0D40\b',
}


def text_hits(payload):
    encoding = 'utf-16' if payload.startswith((b'\xff\xfe', b'\xfe\xff')) else 'latin1'
    text = payload.decode(encoding)
    return [label for label, pattern in TERMS.items() if re.search(pattern, text, re.IGNORECASE)]


def inf_paths(listing):
    names = re.findall(r'^Full Path\s+= "(.*)"$', listing, re.M)
    paths = [p for p in names if p.lower().endswith('.inf')]
    if not paths or len(paths) != len(set(paths)) or any(
            not p.startswith('/Windows/') or not re.fullmatch(r'/[\w./+()-]+', p) or
            '..' in Path(p).parts for p in paths):
        raise ValueError('Unexpected INF list')
    return paths


def scan(root, tool):
    report = json.loads((root / 'prepared.json').read_text())
    wim = root / 'Media/sources/boot.wim'
    with wim.open('rb') as source:
        digest = hashlib.file_digest(source, 'sha256').hexdigest()
    if digest != report['trial_wim']:
        raise ValueError('Prepared WIM changed')
    listing = subprocess.check_output([tool, 'dir', wim, '1', '--detailed'], text=True, timeout=120)
    paths = inf_paths(listing)
    hits = {label: set() for label in TERMS}
    with tempfile.TemporaryDirectory(prefix='inf-') as dest:
        subprocess.run([tool, 'extract', wim, '1', *paths, '--preserve-dir-structure', '--no-globs',
                        '--no-attributes', '--no-acls', '--dest-dir=' + dest], stdout=subprocess.DEVNULL,
                       timeout=180, check=True)
        for name in paths:
            entry = Path(dest, name[1:])
            if not entry.resolve().is_relative_to(dest):
                raise ValueError('Unexpected INF location')
            for label in text_hits(entry.read_bytes()):
                hits[label].add(entry.name)
    return dict(wim_sha256=digest, paths=len(paths), terms=TERMS,
                matching_inf={k: sorted(v) for k, v in hits.items()})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('prepared', type=Path, help='Private output directory of prepare.py')
    parser.add_argument('--tool', default='wimlib-imagex')
    args = parser.parse_args()
    print(json.dumps(scan(args.prepared.resolve(), args.tool), indent=2))
