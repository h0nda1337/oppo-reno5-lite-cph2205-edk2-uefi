#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Stage a build-only copy of the pinned EDK2 FAT component for read-only SD."""
import argparse
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile

TREE = '3ca838df797586e83207df8ddbc1eb2b72353781'
MODULE = 'OppoStreamFat'
ANCHOR = '  DiskCache[CacheData].GroupMask    = FAT_DATACACHE_GROUP_COUNT - 1;'
POLICY = '''  // CPH2205 read-only SD lab. Bound data fills without changing the FAT
  // metadata cache, dirty tags, write support or any writable volume.
  STATIC CONST volatile CHAR8 SdPolicy[] = "OPPO_RO_FAT_CLUSTER_V1";
  if (SdPolicy[0] == 'O' && Volume->ReadOnly &&
      Volume->BlockIo->Media->BlockSize == 512 && Volume->FatType == Fat32 &&
      Volume->ClusterAlignment >= 9) {
    DiskCache[CacheData].PageAlignment = MIN (12U, Volume->ClusterAlignment);
  }

'''


def adapt(raw):
    text = raw.decode().replace('\r\n', '\n')
    if text.count(ANCHOR) != 1 or 'OPPO_RO_FAT_CLUSTER' in text:
        raise ValueError('Unexpected FAT cache layout')
    return text.replace(ANCHOR, POLICY + ANCHOR).encode()


def sources(edk2):
    def git(*args):
        return subprocess.check_output(['git', '-C', edk2, *args], timeout=30)
    if git('rev-parse', 'HEAD:FatPkg/EnhancedFatDxe').decode().strip() != TREE:
        raise ValueError('Review the EDK2 FAT component before using this profile')
    result = {}
    with tarfile.open(fileobj=io.BytesIO(git('archive', '--format=tar', TREE))) as archive:
        for item in archive:
            name = item.name
            if not item.isfile() or Path(name).name != name or name in result:
                raise ValueError('Unexpected FAT component member')
            result[name] = archive.extractfile(item).read()
    result['DiskCache.c'] = adapt(result['DiskCache.c'])
    return result


def stage(edk2, base, *, seek=False):
    files = sources(edk2)
    if seek:
        from stage_sd_seek import indexed
        files = indexed(files)
    base.mkdir(parents=True, exist_ok=True)
    target = base / MODULE
    if not target.exists():
        with tempfile.TemporaryDirectory(dir=base) as directory:
            package = Path(directory) / MODULE
            package.mkdir()
            for name, data in files.items():
                (package / name).write_bytes(data)
            package.rename(target)
    if (target.is_symlink() or not target.is_dir() or
            {p.name for p in target.iterdir()} != files.keys() or
            any((target / name).is_symlink() or not (target / name).is_file() or
                (target / name).read_bytes() != data for name, data in files.items())):
        raise ValueError('The staged FAT module differs from the reviewed inputs')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('edk2', type=Path)
    parser.add_argument('base', type=Path)
    parser.add_argument('--seek', action='store_true', help='index verified FAT32 links per open file')
    args = parser.parse_args()
    stage(args.edk2, args.base, seek=args.seek)
