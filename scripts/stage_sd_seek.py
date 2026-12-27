# SPDX-License-Identifier: BSD-2-Clause
"""Add per-open-file checkpoints to a private copy of the pinned FAT reader."""
from pathlib import Path


def replace(data, before, after):
    data = data.replace(b'\r\n', b'\n')
    if data.count(before) != 1:
        raise ValueError('Review the pinned FAT reader before enabling seek checkpoints')
    return data.replace(before, after)


def indexed(files):
    if 'SdSeek.h' in files or b'OPPO_RO_FAT_CLUSTER_V1' not in files['DiskCache.c']:
        raise ValueError('Expected the unindexed read-only cluster profile')
    zero = b'AllocateZeroPool (sizeof (FAT_OFILE))'
    if files['DirectoryManage.c'].count(zero) != 1:
        raise ValueError('Open files require zeroed checkpoint storage')
    out = dict(files)
    link = b'  UINTN         FileLastCluster;'
    out['Fat.h'] = replace(files['Fat.h'], link, link + b"""
  UINT32        SdFirst, SdBytes, SdMedia, SdLast;
  UINT32        SdIndex[256];""")
    out['SdSeek.h'] = Path(__file__).with_name('sd_seek.h').read_bytes().replace(b'\r\n', b'\n')
    out['Fat.inf'] = replace(files['Fat.inf'], b'  FileSpace.c\n', b'  FileSpace.c\n  SdSeek.h\n')
    data = replace(files['FileSpace.c'], b'#include "Fat.h"', b'#include "Fat.h"\n#include "SdSeek.h"')
    start = b'    while (StartPos + ClusterSize <= Position) {'
    data = replace(data, start, b'    UINTN SdShift = SdResume (OFile, Position, &StartPos, &Cluster);\n' + start)
    entry = b'      Cluster = FatGetFatEntry (Volume, Cluster);\n    }\n\n    if ((Cluster < FAT_MIN_CLUSTER)'
    out['FileSpace.c'] = replace(data, entry, b"""      Cluster = FatGetFatEntry (Volume, Cluster);
      SdRemember (OFile, SdShift, StartPos, Cluster);
    }

    if ((Cluster < FAT_MIN_CLUSTER)""")
    return out
