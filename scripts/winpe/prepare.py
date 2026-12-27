#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Build a private, verified copy of the PE42 test medium. Never open a phone."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

WIM = 'sources/boot.wim'
BASE = '3374274e84879a8bf68c9b62ff61283ee55be94e30519f9d24c4e387ed719545'
MEDIA = 'f2c28de1d14263dffedabd16365c42309758bce4abeaa2934a58c96a065c0ac5'
START = '/Windows/System32/startnet.cmd'
PROBE = '/Windows/System32/OppoPe43.exe'
PIXELS = '/Windows/System32/OppoPe44.exe'


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def console_image(data):
    require(data[:2] == b'MZ' and 128 <= len(data) < 1024 * 1024, 'unexpected probe length or header')
    off, = struct.unpack_from('<I', data, 60)
    require(64 <= off <= len(data) - 96 and data[off:off+6] == b'PE\0\0\x64\xaa'
            and struct.unpack_from('<H', data, off + 24)[0] == 0x20b
            and struct.unpack_from('<H', data, off + 92)[0] == 3, 'expected ARM64 console application')


def manifest(root):
    paths = sorted(root.rglob('*'))
    require(all(not item.is_symlink() for item in paths), 'symlink in test medium')
    return [dict(path=item.relative_to(root).as_posix(), bytes=item.stat().st_size, sha256=digest(item))
            for item in paths if item.is_file()]


def media_digest(files):
    data = json.dumps(sorted(files, key=lambda item: item['path']), sort_keys=True, separators=(',', ':'))
    return hashlib.sha256(data.encode('ascii')).hexdigest()


def inventory(path):
    result = {}
    groups = {}
    for section in path.read_text().split('-' * 76):
        match = re.search(r'^Full Path\s+= "(.*)"$', section, re.M)
        if not match:
            continue
        name = match[1]
        require(name not in result, 'duplicate WIM path')
        def field(label):
            return re.findall('^' + label + r'\s+= (.*)$', section, re.M)
        count = int(field('Link Count')[0])
        if count > 1:
            groups.setdefault(field('Link Group ID')[0], set()).add(name)
        result[name] = dict(hash=field('Hash'), size=field('Uncompressed size'), links=count,
                            acl=field('Security Descriptor'), attributes=field('Attributes'))
    require(len(result) > 1000, 'incomplete WIM listing')
    return result, {tuple(sorted(group)) for group in groups.values()}


def audit(before, after, probe=PROBE):
    a, links = inventory(before)
    b, updated = inventory(after)
    require(len(a) == 17533 and set(b) == set(a) | {probe} and probe not in a and probe in (PROBE, PIXELS), 'WIM paths')
    require(links == updated and b[probe]['links'] == b[START]['links'] == 1, 'hard links')
    require({n for n in a if a[n] != b[n]} == {START}, 'unexpected WIM file change')
    require(a[START]['hash'] != b[START]['hash'] and a[START]['acl'] == b[START]['acl'], 'startup file')
    return len(a), len(b)


def panel(data, pixels):
    console_image(data)
    probe = PIXELS if pixels else PROBE
    for name in (PROBE, PIXELS):
        marker = (Path(name).stem + '\0').encode('utf-16le')
        require((marker in data) == (name == probe), 'probe build and selected panel differ')
    batch = Path(__file__).with_name('startnet.cmd').read_text(encoding='ascii')
    if pixels:
        batch = batch.replace('PE43', 'PE44').replace('OppoPe43.exe', 'OppoPe44.exe')
        require(batch.count('OppoPe44.exe') == 1 and 'PE43' not in batch, 'startup panel')
    return probe, batch


def prepare(source, exe, out, tool, pixels=False):
    require(not out.exists() and not out.is_relative_to(source) and '"' not in str(out)
            and '\n' not in str(out) and '\r' not in str(out), 'output must be a new separate directory')
    baseline = manifest(source)
    require(len(baseline) == 89 and media_digest(baseline) == MEDIA and digest(source / WIM) == BASE,
            'expected the verified PE42 medium')
    probe, batch = panel(exe.read_bytes(), pixels)
    out.mkdir(parents=True)
    startup = out / 'startnet.cmd'
    startup.write_bytes(batch.replace('\n', '\r\n').encode('ascii'))
    app = out / Path(probe).name
    shutil.copyfile(exe, app)
    media = out / 'Media'
    shutil.copytree(source, media)
    copy = media / WIM
    require(manifest(media) == baseline, 'copy mismatch')

    def run(name, *args, commands=None):
        dest = out / (name + '.txt')
        with dest.open('xb') as stdout, (out / (name + '.err')).open('xb') as stderr:
            subprocess.run([tool, *args], stdout=stdout, stderr=stderr, check=True,
                           timeout=600, input=commands)
        return dest

    run('verify-source', 'verify', source / WIM)
    before = run('before', 'dir', source / WIM, '1', '--detailed')
    changes = f'add "{startup}" "{START}"\nadd "{app}" "{probe}"\n'
    run('update', 'update', copy, '1', '--check', commands=changes.encode())
    run('verify-copy', 'verify', copy)
    after = run('after', 'dir', copy, '1', '--detailed')
    old_count, new_count = audit(before, after, probe)
    for filename, local in ((START, startup), (probe, app)):
        check = run(local.stem, 'extract', copy, '1', filename, '--to-stdout')
        require(check.read_bytes() == local.read_bytes(), 'embedded file mismatch')
    active = manifest(media)
    require(len(active) == len(baseline) and [a['path'] for a, b in zip(active, baseline)
            if a != b] == [WIM] and digest(source / WIM) == BASE, 'media comparison')
    record = dict(source_wim=BASE, trial_wim=digest(copy), trial_bytes=copy.stat().st_size,
                  startup_sha256=digest(startup), probe_sha256=digest(app), files=len(active),
                  old_paths=old_count, new_paths=new_count, changed=[START], added=[probe])
    (out / 'manifest.json').write_text(json.dumps(active, indent=2) + '\n')
    (out / 'prepared.json').write_text(json.dumps(record, indent=2) + '\n')
    return record


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='private Media directory of attempt 42')
    parser.add_argument('exe', type=Path)
    parser.add_argument('out', type=Path)
    parser.add_argument('--tool', default='wimlib-imagex')
    parser.add_argument('--pixels', action='store_true', help='Use the rectangle-only PE44 build')
    args = parser.parse_args()
    print(json.dumps(prepare(args.source.resolve(), args.exe.resolve(), args.out.resolve(), args.tool, args.pixels)))
