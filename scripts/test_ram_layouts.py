# SPDX-License-Identifier: BSD-2-Clause
"""Keep the private virtual media generator reproducible without a physical image."""
import json
import struct
import unittest

import run_ram_layouts as run
from run_ram_layouts import media

FILES = {'LINUX.EFI': b'A'*1025, 'INITRD.GZ': b'B'*767}
HASHES = {k: media.digest(v) for k, v in FILES.items()}


def example(bits, first):
    data = bytearray(media.VOLUME)
    if first:
        data[:512] = media.mbr(first, bits)
    fat32 = bits == 32
    width, spc = bits // 8, 1 if fat32 else 2
    reserved = 32 if fat32 else 1
    sectors = {(32, 0): 1009, (32, 2048): 993, (16, 0): 255, (16, 2048): 251}[bits, first]
    boot = bytearray(512)
    boot[510:] = b'\x55\xaa'
    struct.pack_into('<HBHBHHBH', boot, 11, 512, spc, reserved, 2, 0 if fat32 else 512, 0, 248,
                     0 if fat32 else sectors)
    struct.pack_into('<II', boot, 28, first, len(data)//512 - first)
    if fat32:
        boot[71:90] = b'QEMURAM    FAT32   '
        struct.pack_into('<IHHIHH', boot, 36, sectors, 0, 0, 2, 1, 6)
        data[(first+6)*512:(first+7)*512] = boot
    else:
        boot[43:62] = b'QEMURAM    FAT16   '
    data[first*512:(first+1)*512] = boot
    fat = (first + reserved) * 512
    table = bytearray(sectors * 512)
    root = fat + 2 * len(table)
    initial = root if fat32 else root + 32*512
    cluster = 3 if fat32 else 2

    def link(i, value):
        table[i*width:(i+1)*width] = value.to_bytes(width, 'little')

    end = (1 << width*8) - 1
    if fat32:
        link(2, end)
    offset = root
    for directory in ('EFI', 'OPPO', 'AUDIT'):
        struct.pack_into('<11sB14xHI', data, offset, directory.ljust(11).encode(), 16, cluster, 0)
        link(cluster, end)
        offset = initial + (cluster-2)*spc*512
        cluster += 1
    for name, blob in FILES.items():
        stem, ext = name.split('.')
        struct.pack_into('<11sB14xHI', data, offset, f'{stem:8}{ext:3}'.encode(), 32, cluster, len(blob))
        start = initial + (cluster-2)*spc*512
        data[start:start+len(blob)] = blob
        offset += 32
        last = cluster + (len(blob)-1)//(spc*512)
        while cluster <= last:
            link(cluster, cluster+1 if cluster < last else end)
            cluster += 1
    data[fat:root] = table * 2
    return data, fat, root


class VirtualLayouts(unittest.TestCase):
    def test_readback(self):
        for bits, first in run.PROFILES:
            with self.subTest(bits=bits, lba=first):
                disk, fat, root = example(bits, first)
                sectors = media.layout(disk, HASHES, first, bits)
                self.assertEqual([len(sectors[f]) for f in media.NAMES], [3, 2])
                self.assertTrue({0, first} <= sectors['metadata'])
                for pos in (0 if first else 11, fat + 8, root, min(sectors['INITRD.GZ']) * 512):
                    disk[pos] ^= 1
                    with self.assertRaises(ValueError):
                        media.layout(disk, HASHES, first, bits)
                    disk[pos] ^= 1
                # Both tables can agree and still contain a cyclic directory.
                width = bits // 8
                for copy in (fat, (fat+root)//2):
                    disk[copy + 2*width:copy + 3*width] = (2).to_bytes(width, 'little')
                with self.assertRaises(ValueError):
                    media.layout(disk, HASHES, first, bits)
                del disk

    def test_published(self):
        original = json.loads(run.CONTROL.read_text())
        doc = json.loads(run.CONTROL.with_name('ram-layouts-2026-12-25.json').read_text())
        self.assertEqual(doc['sha256'], original['sha256'])
        self.assertEqual(doc['identical_screen'], original['accepted']['screen'])
        self.assertEqual(doc['guest_resets'], 4)
        self.assertEqual([(c['fat'], c['first_lba']) for c in doc['boots']], list(run.PROFILES))
        self.assertEqual([c['volume']['distinct'] for c in doc['boots']], [74689, 74695, 75138, 75144])
        for c in doc['boots']:
            self.assertEqual(c['volume']['observed'], c['volume']['required'])
            self.assertEqual(c['MSDC']['done'], 74969 if c['fat'] == 16 else 75162)
            self.assertEqual(c['shutdown'], 'guest-reset')


if __name__ == '__main__':
    unittest.main()
