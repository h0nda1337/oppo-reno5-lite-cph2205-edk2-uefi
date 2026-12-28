#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Inspect the original integration FD without executing it or using a phone.

Checks ARM64 handoff metadata, root FV/FFS bounds and direct SEC entry. A valid
container is not evidence that DXE, GOP, PSCI or the Shell works on hardware.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from uuid import UUID

FD_BASE = 0x40080000
FD_SIZE = 0x800000
FV_START = 0x1000
ENTRY_PROBE_MARKER = b'OPPO_SEC_PROBE_ONLY_V1\0'
MMU_PROBE_MARKER = b'OPPO_SEC_MMU_PROBE_ONLY_V1\0'
DISPLAY_PROBE_MARKER = b'OPPO_SEC_DISPLAY_READ_ONLY_PROBE_V1\0'
LK_MEMORY_PROBE_MARKER = b'OPPO_SEC_LK_MEMORY_INVENTORY_V1\0'
ISOLATION_PROBE_MARKER = b'OPPO_SEC_LK_ISOLATION_RO_60S_V1\0'
SPM_PROBE_MARKER = b'OPPO_SEC_LK_SPM_RO_60S_V1\0'
PROBE_MARKERS = {'spm': SPM_PROBE_MARKER, 'isolation': ISOLATION_PROBE_MARKER, 'memory': LK_MEMORY_PROBE_MARKER,
                 'handoff': ENTRY_PROBE_MARKER, 'mmu': MMU_PROBE_MARKER, 'display': DISPLAY_PROBE_MARKER}
SD_STREAM_BDS = b'OPPO_BDS_SD_STREAM_V1\0'
SD_STREAM_DRIVER = b'OPPO_MSDC_STREAM_128_V1\0'
SD_RATE_SEC = b'OPPO_SD_RATE_SEC_V1\0'
SD_RATE_BDS = b'OPPO_BDS_RATE_V1\0'
SD_RATE_DRIVER = b'OPPO_MSDC_RATE_V1\0'
SD_PACE_BDS = b'OPPO_BDS_PACE_V1\0'
SD_PACE_DRIVER = b'OPPO_MSDC_PACE_V1\0'
SD_SEEK_FAT = b'OPPO_RO_FAT_SEEK_V1\0'
SD_BURST_BDS = b'OPPO_BDS_SD_BURST_210S_V1\0'
SD_BURST_DRIVER = b'OPPO_MSDC_BURST_V1\0'
SD_BURST_DRIVER_V2 = b'OPPO_MSDC_BURST_V2\0'
DISPLAY_HANDOFF = b'OPPO_SEC_DISPLAY_HANDOFF_V1\0'
SD_BURST_TEST = b'OPPO_BURST_QD1_V1\0'
BURST_MARKERS = (SD_BURST_BDS, SD_BURST_DRIVER, SD_BURST_TEST)
SD_RX_SEC = b'OPPO_MSDC_RX_SEC_V1\0'
SD_RX_DRIVER = b'OPPO_MSDC_RX_DMA_V1\0'
SD_RX_BDS = b'OPPO_RX_QD1_V1\0'
WINPE_SEC = b'OPPO_SEC_WINPE_GRAIN_RX_V1\0'
WINPE_BDS = b'OPPO_BDS_WINPE_GRAIN_RX_V1\0'
WINPE_DRIVER = b'OPPO_MSDC_WINPE_EXIT_V1\0'
WINPE_OPAQUE = b'OPPO_SEC_WINPE_OPAQUE_V1\0'
WINDOWS_BDS = b'OPPO_BDS_WINDOWS_DISK_V1\0'
WINDOWS_PATHS = tuple(p.encode('utf-16le') for p in (
    '\\EFI\\Microsoft\\Boot\\bootmgfw.efi\0', '\\EFI\\OPPO\\W11LAB46\\INDEX.BIN\0',
    '\\EFI\\OPPO\\W11LAB46\\PART00.BIN\0'))
WINDOWS_PORT = b'OPPO_BDS_WINDOWS_PORT_V1\0'
PORT_PATHS = tuple(p.encode('utf-16le') for p in (
    '\\EFI\\OPPO\\W11LAB47\\INDEX.BIN\0', '\\EFI\\OPPO\\W11LAB47\\PART00.BIN\0'))
# Exact AML for the device exposed in this profile, also checked on ACPI publication.
PORT_AML = (b'\x5b\x82\x3eSD47\x08_HID\x0dOELB0047\0\x08_UID\0\x08_STA\x0a\x0f\x08_CCA\0'
            b'\x08_CRS\x11\x11\x0a\x0e\x86\x09\x00\x01\x00\x00\x24\x11\x00\x00\x01\x00\x79\x00')
PORT_HID = b'OELB0047\0'
WINDOWS_TOUCH = b'OPPO_BDS_WINDOWS_TOUCH_V1\0'
TOUCH_SEC = b'OPPO_SEC_FT3518_BUS0_V1\0'
TOUCH_PATHS = tuple(p.replace('W11LAB47'.encode('utf-16le'), 'W11LAB48'.encode('utf-16le'))
                    for p in PORT_PATHS)
SLICE_HID, TOUCH_HID = b'OELB0148\0', b'OELB0048\0'
SLICE_AML = PORT_AML.replace(b'SD47', b'SD48').replace(PORT_HID, SLICE_HID)
TOUCH_AML = (b'\x5b\x82\x3eTP48\x08_HID\x0dOELB0048\0\x08_UID\0\x08_STA\x0a\0\x08_CCA\0'
             b'\x08_CRS\x11\x11\x0a\x0e\x86\x09\x00\x01\x00\x70\x00\x11\x00\x10\x00\x00\x79\x00')
TOUCH_MARKERS = (WINDOWS_TOUCH, TOUCH_SEC, *TOUCH_PATHS, SLICE_HID, TOUCH_HID)
WINPE_MARKERS = (WINPE_SEC, WINPE_BDS, WINPE_DRIVER, WINPE_OPAQUE, WINDOWS_BDS, *WINDOWS_PATHS,
                 WINDOWS_PORT, *PORT_PATHS, PORT_HID, *TOUCH_MARKERS)
WINPE_PATH = '\\EFI\\BOOT\\BOOTAA64.EFI\0'.encode('utf-16le')
WINPE_WIM = '\\sources\\boot.wim\0'.encode('utf-16le')
RX_MARKERS = (SD_RX_SEC, SD_RX_DRIVER, SD_RX_BDS)
PACE_MARKERS = (SD_PACE_BDS, SD_PACE_DRIVER, SD_SEEK_FAT)
SD_SMALL_FAT = b'OPPO_RO_FAT_CLUSTER_V1\0'
SD_FAT_GUID = '961578fe-b6b7-44c3-af35-6bc705cd2b1f'
SD_DRIVER_GUID = '056d7218-2168-44b9-9784-a28349858cc2'
NATIVE_LAB_MARKER = b'OPPO_NATIVE_DXE_SHELL_LAB_90S_V1\0'
NATIVE_MEMORY_LAB_MARKER = b'OPPO_NATIVE_DXE_SHELL_LAB_1800S_V1\0'
ACPI_PROFILE_LAB_MARKER = b'OPPO_ACPI_GIC_PROFILE_READ_ONLY_LAB_V1\0'
ACPI_INSTALL_LAB_MARKER = b'OPPO_ACPI_INSTALL_NO_OS_LAB_V1\0'
CPU_PROFILE_LAB_MARKER = b'OPPO_CPU_PSCI_READ_ONLY_NO_OS_LAB_V1\0'
CPU_START_LAB_MARKER = b'OPPO_CPU_PSCI_START_OFF_NO_OS_LAB_V1\0'
SD_ACPI_BOOT_LAB_MARKER = b'OPPO_SD_ACPI_BOOT_LAB_V1\0'
RAM_PAGE_SEC_MARKER = b'OPPO_SEC_LK_TWO_WINDOWS_V1\0'
RAM_PAGE_BDS_MARKER = b'OPPO_BDS_LK_TWO_PAGES_V1\0'
RAM_SWEEP_SEC_MARKER = b'OPPO_SEC_LK_VERIFIED_EXTENTS_V1\0'
RAM_SWEEP_BDS_MARKER = b'OPPO_BDS_RAM_SWEEP_300S_V1\0'
OS_RAM_SEC_MARKER = b'OPPO_SEC_OS_LK_RAM_V1\0'
RAM_GAP_SEC_MARKER = b'OPPO_SEC_LK_DYNAMIC_GAPS_V1\0'
RAM_GAP_BDS_MARKER = b'OPPO_BDS_RAM_GAPS_300S_V1\0'
RAM_TAIL_SEC_MARKER = b'OPPO_SEC_LK_TAILS_V1\0'
RAM_TAIL_BDS_MARKER = b'OPPO_BDS_RAM_TAILS_300S_V1\0'
SWEEP_MODES = {
    'ram_sweep_no_os_lab': (RAM_SWEEP_SEC_MARKER, RAM_SWEEP_BDS_MARKER),
    'ram_gap_no_os_lab': (RAM_GAP_SEC_MARKER, RAM_GAP_BDS_MARKER),
    'ram_tail_no_os_lab': (RAM_TAIL_SEC_MARKER, RAM_TAIL_BDS_MARKER),
}
LINUX_RAM_BDS_MARKER = b'OPPO_SD_LINUX_MEMTOTAL_V1\0'
LINUX_TAIL_SEC_MARKER = b'OPPO_SEC_LINUX_TAILS_V2\0'
LINUX_TAIL_BDS_MARKER = b'OPPO_BDS_LINUX_TAILS_V2\0'
LINUX_TAIL_PATH = '\\EFI\\OPPO\\TAILS\\LINUX.EFI\0'.encode('utf-16le')
LINUX_TAIL_INITRD = 'initrd=\\EFI\\OPPO\\TAILS\\INITRD.GZ '.encode('utf-16le')
LINUX_TAIL_OPTION = ' -- ram-tails\0'.encode('utf-16le')
LINUX_HIGH_SEC_MARKER = b'OPPO_SEC_LINUX_HIGH_PIN_V1\0'
LINUX_HIGH_BDS_MARKER = b'OPPO_BDS_LINUX_HIGH_PIN_V2\0'
LINUX_HIGH_PATH = '\\EFI\\OPPO\\HIGH\\LINUX.EFI\0'.encode('utf-16le')
LINUX_HIGH_INITRD = 'initrd=\\EFI\\OPPO\\HIGH\\INITRD.GZ '.encode('utf-16le')
LINUX_HIGH_OPTION = ' -- ram-high\0'.encode('utf-16le')
LINUX_HIGH_OPTIONS = (LINUX_HIGH_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                      .encode('utf-16le') + LINUX_HIGH_OPTION)
LINUX_RANK_SEC_MARKER = b'OPPO_SEC_LINUX_RANK_PIN_V1\0'
LINUX_RANK_BDS_MARKER = b'OPPO_BDS_LINUX_RANK_PIN_V1\0'
LINUX_RANK_PATH = '\\EFI\\OPPO\\RANK\\LINUX.EFI\0'.encode('utf-16le')
LINUX_RANK_INITRD = 'initrd=\\EFI\\OPPO\\RANK\\INITRD.GZ '.encode('utf-16le')
LINUX_RANK_OPTION = ' -- ram-rank\0'.encode('utf-16le')
LINUX_RANK_OPTIONS = (LINUX_RANK_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                      .encode('utf-16le') + LINUX_RANK_OPTION)
LINUX_SLOT_SEC_MARKER = b'OPPO_SEC_LINUX_SLOT_PIN_V1\0'
LINUX_SLOT_BDS_MARKER = b'OPPO_BDS_LINUX_SLOT_PIN_V1\0'
LINUX_SLOT_PATH = '\\EFI\\OPPO\\SLOT\\LINUX.EFI\0'.encode('utf-16le')
LINUX_SLOT_INITRD = 'initrd=\\EFI\\OPPO\\SLOT\\INITRD.GZ '.encode('utf-16le')
LINUX_SLOT_OPTION = ' -- ram-slot\0'.encode('utf-16le')
LINUX_SLOT_OPTIONS = (LINUX_SLOT_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                      .encode('utf-16le') + LINUX_SLOT_OPTION)
LINUX_GRAIN_SEC_MARKER = b'OPPO_SEC_LINUX_GRAIN_V1\0'
LINUX_GRAIN_BDS_MARKER = b'OPPO_BDS_LINUX_GRAIN_V1\0'
LINUX_GRAIN_PATH = '\\EFI\\OPPO\\GRAIN\\LINUX.EFI\0'.encode('utf-16le')
LINUX_GRAIN_INITRD = 'initrd=\\EFI\\OPPO\\GRAIN\\INITRD.GZ '.encode('utf-16le')
LINUX_GRAIN_OPTION = ' -- ram-grain\0'.encode('utf-16le')
LINUX_GRAIN_OPTIONS = (LINUX_GRAIN_INITRD +
                       'acpi=force efi=debug maxcpus=1 rdinit=/init ro console=tty0 quiet panic=15 '
                       'dhash_entries=16384 ihash_entries=8192'.encode('utf-16le') + LINUX_GRAIN_OPTION)
LINUX_AUDIT_ID = b'OPPO_BDS_LINUX_AUDIT_'
LINUX_AUDIT_VENDOR = 'CPH2205 EDK2 Project\0'.encode('utf-16le')
LINUX_AUDIT_BDS_MARKER = b'OPPO_BDS_LINUX_AUDIT_V2\0'
LINUX_AUDIT_PATH = '\\EFI\\OPPO\\AUDIT\\LINUX.EFI\0'.encode('utf-16le')
LINUX_AUDIT_INITRD = 'initrd=\\EFI\\OPPO\\AUDIT\\INITRD.GZ '.encode('utf-16le')
LINUX_AUDIT_OPTION = ' -- ram-audit\0'.encode('utf-16le')
LINUX_AUDIT_OPTIONS = (LINUX_AUDIT_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                      .encode('utf-16le') + LINUX_AUDIT_OPTION)
LINUX_EDGE_SEC_MARKER = b'OPPO_SEC_LINUX_EDGE_PIN_V1\0'
LINUX_EDGE_BDS_MARKER = b'OPPO_BDS_LINUX_EDGE_PIN_V1\0'
LINUX_EDGE_PATH = '\\EFI\\OPPO\\EDGE\\LINUX.EFI\0'.encode('utf-16le')
LINUX_EDGE_INITRD = 'initrd=\\EFI\\OPPO\\EDGE\\INITRD.GZ '.encode('utf-16le')
LINUX_EDGE_OPTION = ' -- ram-edge\0'.encode('utf-16le')
LINUX_EDGE_OPTIONS = (LINUX_EDGE_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                        .encode('utf-16le') + LINUX_EDGE_OPTION)
LINUX_PREFIX_SEC_MARKER = b'OPPO_SEC_LINUX_PREFIX_PIN_V1\0'
LINUX_PREFIX_BDS_MARKER = b'OPPO_BDS_LINUX_PREFIX_PIN_V1\0'
LINUX_PREFIX_PATH = '\\EFI\\OPPO\\PREFIX\\LINUX.EFI\0'.encode('utf-16le')
LINUX_PREFIX_INITRD = 'initrd=\\EFI\\OPPO\\PREFIX\\INITRD.GZ '.encode('utf-16le')
LINUX_PREFIX_OPTION = ' -- ram-prefix\0'.encode('utf-16le')
LINUX_PREFIX_OPTIONS = (LINUX_PREFIX_INITRD +
                      'acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15'
                        .encode('utf-16le') + LINUX_PREFIX_OPTION)
RAM_HANDOFF_APP_GUID = '0bc9ff81-016b-41be-984a-fe88a0018d14'
RAM_HANDOFF_BDS_MARKER = b'OPPO_BDS_EFI_RAM_HANDOFF_90S_V1\0'
LAB_DEADLINES = {SD_BURST_BDS: 210, RAM_HANDOFF_BDS_MARKER: 90, NATIVE_LAB_MARKER: 90, NATIVE_MEMORY_LAB_MARKER: 1800,
                 **{bds: 300 for _, bds in SWEEP_MODES.values()}}
PCD_DRIVER_GUID = '80cf7257-87ab-47f9-a3fe-d50b76d89541'
REQUIRED = {
    '2bf0a605-3974-4d50-b19b-e0b1a6a4667e': ('original-sec', 3),
    'a9b2bfc1-6e2f-4f4c-9589-c6aa3f851d67': ('original-gop', 7),
    '799bc15f-c3a6-4d88-94bc-809f07c356ab': ('original-runtime', 7),
    '1d4ea2cd-6d78-44ad-8c78-aa6b3d286273': ('original-bds', 7),
    '7c04a583-9e3e-4f1c-ad65-e05268d0b4d1': ('edk2-shell', 9),
}


def branch_target(raw, position):
    word = struct.unpack_from('<I', raw, position)[0]
    if word & 0xfc000000 != 0x14000000:
        raise ValueError('Expected a direct AArch64 branch')
    immediate = word & 0x3ffffff
    if immediate & 0x2000000:
        immediate -= 0x4000000
    target = position + immediate * 4
    if not 0 <= target < len(raw) or target % 4:
        raise ValueError('Branch target outside image or unaligned')
    return target


def sections(raw, start, end):
    result = []
    while start < end:
        if end - start < 4:
            if any(raw[start:end]):
                raise ValueError('Unexpected section tail')
            break
        size, kind = int.from_bytes(raw[start:start + 3], 'little'), raw[start + 3]
        header = 4
        if size == 0xffffff:
            if end - start < 8:
                raise ValueError('Truncated extended section')
            size, header = struct.unpack_from('<I', raw, start + 4)[0], 8
        if size < header or size > end - start:
            raise ValueError('Section exceeds its FFS file')
        result.append({'type': kind, 'offset': start + header, 'size': size - header})
        start = (start + size + 3) & ~3
    return result


def inspect(raw):
    if len(raw) != FD_SIZE or raw[56:60] != b'ARM\x64':
        raise ValueError('Native FD size or ARM64 header mismatch')
    offset, effective = struct.unpack_from('<QQ', raw, 8)
    if offset != 0x80000 or effective not in (FD_SIZE, 0x2c00000):
        raise ValueError('Unexpected ARM64 text offset/image size')
    if branch_target(raw, 0) != FV_START:
        raise ValueError('Image header does not branch directly into root FV')
    if raw[FV_START + 40:FV_START + 44] != b'_FVH':
        raise ValueError('Missing firmware volume header')
    length = struct.unpack_from('<Q', raw, FV_START + 32)[0]
    header = struct.unpack_from('<H', raw, FV_START + 48)[0]
    if length != len(raw) - FV_START or not 56 <= header <= length or header % 2:
        raise ValueError('Invalid firmware volume/header bounds')
    words = struct.unpack_from('<' + 'H' * (header // 2), raw, FV_START)
    if sum(words) & 0xffff:
        raise ValueError('Firmware volume header checksum failed')
    sec_target = branch_target(raw, FV_START)
    files, position, end = [], (FV_START + header + 7) & ~7, len(raw)
    while position + 24 <= end:
        if raw[position:position + 24] == b'\xff' * 24:
            if raw[position:] != b'\xff' * (end - position):
                raise ValueError('Unexpected data after free firmware space')
            break
        kind, attributes = raw[position + 18:position + 20]
        size, file_header = int.from_bytes(raw[position + 20:position + 23], 'little'), 24
        if size == 0xffffff:
            if end - position < 32 or not attributes & 1:
                raise ValueError('Invalid extended FFS header')
            size, file_header = struct.unpack_from('<Q', raw, position + 24)[0], 32
        if size < file_header or size > end - position:
            raise ValueError('FFS file exceeds the root firmware volume')
        # Header checksum excludes its state and file-checksum bytes.
        if (sum(raw[position:position + file_header]) - raw[position + 17] - raw[position + 23]) & 0xff:
            raise ValueError('FFS header checksum failed')
        if attributes & 0x40 and (sum(raw[position + file_header:position + size]) + raw[position + 17]) & 0xff:
            raise ValueError('FFS data checksum failed')
        if kind != 0xf0:
            identifier = str(UUID(bytes_le=bytes(raw[position:position + 16])))
            entry = {'guid': identifier, 'type': kind, 'offset': position, 'size': size,
                     'sections': sections(raw, position + file_header, position + size)}
            if identifier in REQUIRED:
                name, expected_type = REQUIRED[identifier]
                if kind != expected_type:
                    raise ValueError('Required module has an unexpected FFS type')
                entry['role'] = name
            files.append(entry)
        position = (position + size + 7) & ~7
    seen = [item['guid'] for item in files]
    if len(seen) != len(set(seen)) or not set(REQUIRED).issubset(seen):
        raise ValueError('Duplicate or missing required firmware files')
    if sum(item['type'] == 5 for item in files) != 1:
        raise ValueError('Expected one DXE core')
    sec = next(item for item in files if item.get('role') == 'original-sec')
    te = [item for item in sec['sections'] if item['type'] == 0x12]
    if len(te) != 1 or te[0]['size'] < 40:
        raise ValueError('Expected one SEC TE section')
    te_offset = te[0]['offset']
    if raw[te_offset:te_offset + 2] != b'VZ' or struct.unpack_from('<H', raw, te_offset + 2)[0] != 0xaa64:
        raise ValueError('SEC is not an AArch64 TE image')
    stripped = struct.unpack_from('<H', raw, te_offset + 6)[0]
    entry_rva = struct.unpack_from('<I', raw, te_offset + 8)[0]
    image_base = struct.unpack_from('<Q', raw, te_offset + 16)[0]
    entry_offset = te_offset + 40 - stripped + entry_rva
    slot = raw[te_offset:te_offset + te[0]['size']].count(LINUX_SLOT_SEC_MARKER)
    if slot != int(effective == 0x2c00000) or (slot and raw[:64] != struct.pack(
            '<II6Q4sI', 0x14000400, 0xd503201f, 0x80000, 0x2c00000, 0, 0, 0, 0, b'ARM\x64', 0)):
        raise ValueError('ARM64 workspace header and SEC ownership marker disagree')
    if not te_offset + 40 <= entry_offset < te_offset + te[0]['size'] or entry_offset != sec_target:
        raise ValueError('Root FV branch does not enter the SEC image directly')
    # The native entry masks exceptions and preserves LK's FDT pointer first.
    # The virtual replay branches to an x1 marker check instead. Require the
    # original pair even if all the expected profile strings are present.
    if (entry_offset + 8 > te_offset + te[0]['size'] or
            struct.unpack_from('<II', raw, entry_offset) != (0xd5034fdf, 0xaa0003f4)):
        raise ValueError('Expected native SEC entry, not a virtual or unknown preamble')
    if image_base + entry_rva != FD_BASE + entry_offset:
        raise ValueError('SEC image base/entry rebasing mismatch')
    for module in files:
        for section in module['sections']:
            if section['type'] == 0x10:
                data = raw[section['offset']:section['offset'] + section['size']]
                if len(data) < 64 or data[:2] != b'MZ':
                    raise ValueError('Invalid module PE header')
                pe = struct.unpack_from('<I', data, 60)[0]
                if pe > len(data) - 24 or data[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', data, pe + 4)[0] != 0xaa64:
                    raise ValueError('Module PE bounds or architecture mismatch')
    return {'schema_version': 1, 'scope': 'native integration prototype host inspection',
            'fd_size': len(raw), 'fd_sha256': hashlib.sha256(raw).hexdigest(),
            'effective_image_bytes': effective,
            'fd_base': hex(FD_BASE), 'root_fv_offset': FV_START,
            'root_fv_checksum_valid': True, 'direct_header_fv_sec_branch_verified': True,
            'sec_entry_physical_address': hex(FD_BASE + entry_offset),
            'files': files, 'bootshim_used': False,
            'uefi_execution_observed': False, 'phone_operations_performed': False}


def probe_seconds(phase):
    return 60 if phase in ('isolation', 'spm') else 10


def require_entry_probe(raw, phase='handoff'):
    if phase not in PROBE_MARKERS:
        raise ValueError('Unknown native probe phase')
    report = inspect(raw)
    sec = next(item for item in report['files'] if item.get('role') == 'original-sec')
    te = next(item for item in sec['sections'] if item['type'] == 0x12)
    payload = raw[te['offset']:te['offset'] + te['size']]
    if (DISPLAY_HANDOFF in raw or SD_BURST_DRIVER_V2 in raw or
            RAM_PAGE_SEC_MARKER in payload or OS_RAM_SEC_MARKER in payload or LINUX_TAIL_SEC_MARKER in payload or
            LINUX_HIGH_SEC_MARKER in payload or LINUX_RANK_SEC_MARKER in payload or
            LINUX_GRAIN_SEC_MARKER in payload or LINUX_SLOT_SEC_MARKER in payload or LINUX_EDGE_SEC_MARKER in payload or
            LINUX_PREFIX_SEC_MARKER in payload or
            any(marker in payload for marker, _ in SWEEP_MODES.values()) or
            payload.count(PROBE_MARKERS[phase]) != 1 or
            any(marker in payload for name, marker in PROBE_MARKERS.items() if name != phase)):
        raise ValueError('Expected only the selected short SEC probe, not another mode')
    if phase in ('memory', 'display', 'isolation', 'spm') and any(item['guid'] == '056d7218-2168-44b9-9784-a28349858cc2' for item in report['files']):
        raise ValueError('Read-only SEC observation must exclude the SD driver')
    bds = next(item for item in report['files'] if item.get('role') == 'original-bds')
    payload = raw[bds['offset']:bds['offset'] + bds['size']]
    if (SD_STREAM_BDS in payload or SD_STREAM_DRIVER in raw or any(x in raw for x in PACE_MARKERS + BURST_MARKERS + RX_MARKERS + WINPE_MARKERS) or
            LINUX_TAIL_BDS_MARKER in payload or LINUX_HIGH_BDS_MARKER in payload or LINUX_RANK_BDS_MARKER in payload or
            LINUX_GRAIN_BDS_MARKER in payload or LINUX_AUDIT_ID in payload or
            LINUX_SLOT_BDS_MARKER in payload or LINUX_EDGE_BDS_MARKER in payload or
            LINUX_PREFIX_BDS_MARKER in payload or
            any(marker in payload for _, marker in SWEEP_MODES.values())):
        raise ValueError('Short SEC probes cannot include a RAM sweep or Linux tail BDS')
    return report


def _require_winpe(raw, report, sec, bds):
    """Bind each shared component to its executable, independent of file order."""
    def executable(guid):
        files = [x for x in report['files'] if x['guid'] == guid]
        if len(files) != 1:
            raise ValueError('Expected one WinPE SD and one FAT driver')
        sections = [x for x in files[0]['sections'] if x['type'] == 0x10]
        if len(sections) != 1:
            raise ValueError('Expected one WinPE driver executable')
        image = sections[0]
        return raw[image['offset']:image['offset'] + image['size']]

    for image, markers in (
        (sec, (WINPE_SEC, DISPLAY_HANDOFF, OS_RAM_SEC_MARKER, SD_RATE_SEC, SD_RX_SEC,
               LINUX_TAIL_SEC_MARKER, LINUX_SLOT_SEC_MARKER, LINUX_GRAIN_SEC_MARKER)),
        (bds, (WINPE_BDS, NATIVE_MEMORY_LAB_MARKER, SD_ACPI_BOOT_LAB_MARKER,
               LINUX_TAIL_BDS_MARKER, LINUX_SLOT_BDS_MARKER, LINUX_GRAIN_BDS_MARKER)),
        (executable(SD_DRIVER_GUID), (WINPE_DRIVER, SD_STREAM_DRIVER, SD_RATE_DRIVER,
                                     SD_PACE_DRIVER, SD_BURST_DRIVER_V2, SD_RX_DRIVER)),
        (executable(SD_FAT_GUID), (SD_SMALL_FAT, SD_SEEK_FAT)),
    ):
        if any(raw.count(m) != 1 or m not in image for m in markers):
            raise ValueError('Incomplete or misplaced WinPE boot profile')
    paths = WINDOWS_PATHS
    touch = report['sd_windows_touch_lab']
    if not touch and any(m in raw for m in TOUCH_MARKERS):
        raise ValueError('Unexpected touch or sliced disk profile')
    if touch:
        if (not report['sd_windows_port_lab'] or not report['sd_windows_lab'] or
                any(m in raw for m in (WINDOWS_PATHS[2], *PORT_PATHS, PORT_HID)) or
                raw.count(TOUCH_SEC) != 1 or TOUCH_SEC not in sec or
                not bds.count(SLICE_AML) or raw.count(SLICE_HID) != bds.count(SLICE_AML) or
                not bds.count(TOUCH_AML) or raw.count(TOUCH_HID) != bds.count(TOUCH_AML)):
            raise ValueError('Expected matched FT3518 and external disk firmware')
        paths = (*WINDOWS_PATHS[:2], WINDOWS_PORT, WINDOWS_TOUCH, *TOUCH_PATHS)
    elif report['sd_windows_port_lab']:
        if (not report['sd_windows_lab'] or WINDOWS_PATHS[2] in raw or
                not bds.count(PORT_AML) or raw.count(PORT_HID) != bds.count(PORT_AML)):
            raise ValueError('Expected external storage AML and the paired desktop disk')
        paths = (*WINDOWS_PATHS[:2], WINDOWS_PORT, *PORT_PATHS)
    elif any(m in raw for m in (*PORT_PATHS, PORT_HID)):
        raise ValueError('Unexpected SD47 device or update directory')
    if report['sd_windows_lab']:
        if (not report['sd_winpe_opaque_lab'] or WINPE_PATH in bds or WINPE_WIM in bds or
                any(raw.count(m) != 1 or m not in bds for m in (WINDOWS_BDS, *paths))):
            raise ValueError('Expected only the read-only desktop disk on the opaque profile')
    elif WINPE_PATH not in bds or WINPE_WIM not in bds or any(m in raw for m in WINDOWS_PATHS):
        raise ValueError('Expected the WinPE BOOTAA64 and WIM paths')
    if (any(m in raw for m in (SD_STREAM_BDS, SD_RATE_BDS, SD_PACE_BDS, SD_RX_BDS,
                                   *BURST_MARKERS, LINUX_RAM_BDS_MARKER,
                                   'LINUX.EFI\0'.encode('utf-16le'), 'initrd='.encode('utf-16le')))):
        raise ValueError('Windows profile mixed with a benchmark or Linux payload')


def require_native_lab(raw):
    report = inspect(raw)
    sec = next(item for item in report['files'] if item.get('role') == 'original-sec')
    te = next(item for item in sec['sections'] if item['type'] == 0x12)
    payload = raw[te['offset']:te['offset'] + te['size']]
    sec_payload = payload
    handoff_count = raw.count(DISPLAY_HANDOFF)
    if handoff_count > 1 or handoff_count != payload.count(DISPLAY_HANDOFF):
        raise ValueError('Expected display handoff only in SEC')
    report['display_handoff'] = bool(handoff_count)
    rx_sec = payload.count(SD_RX_SEC)
    rate_sec = payload.count(SD_RATE_SEC)
    ram_sec = payload.count(RAM_PAGE_SEC_MARKER)
    sweep_sec = {mode: payload.count(marker) for mode, (marker, _) in SWEEP_MODES.items()}
    os_ram = payload.count(OS_RAM_SEC_MARKER)
    linux_tail = payload.count(LINUX_TAIL_SEC_MARKER)
    linux_high = payload.count(LINUX_HIGH_SEC_MARKER)
    linux_rank = payload.count(LINUX_RANK_SEC_MARKER)
    linux_slot = payload.count(LINUX_SLOT_SEC_MARKER)
    grain = payload.count(LINUX_GRAIN_SEC_MARKER)
    linux_edge = payload.count(LINUX_EDGE_SEC_MARKER)
    linux_prefix = payload.count(LINUX_PREFIX_SEC_MARKER)
    if any(marker in payload for marker in PROBE_MARKERS.values()):
        raise ValueError('Short SEC probes cannot run as the DXE/Shell lab')
    bds = next(item for item in report['files'] if item.get('role') == 'original-bds')
    executables = [item for item in bds['sections'] if item['type'] == 0x10]
    if len(executables) != 1:
        raise ValueError('Expected one BDS executable')
    pe = executables[0]
    payload = raw[pe['offset']:pe['offset'] + pe['size']]
    present = [marker for marker in LAB_DEADLINES if marker in payload]
    if len(present) != 1 or payload.count(present[0]) != 1:
        raise ValueError('Expected exactly one reviewed laboratory BDS deadline marker')
    report['reset_request_after_seconds'] = LAB_DEADLINES[present[0]]
    acpi = payload.count(ACPI_PROFILE_LAB_MARKER)
    if acpi > 1 or (acpi and (report['reset_request_after_seconds'] != 90 or
            any(item['guid'] == '056d7218-2168-44b9-9784-a28349858cc2' for item in report['files']))):
        raise ValueError('Read-only ACPI profile lab must be unique,90 seconds and exclude the SD driver')
    install = payload.count(ACPI_INSTALL_LAB_MARKER)
    if install > 1 or (install and not acpi):
        raise ValueError('ACPI installation requires exactly one isolated profile marker')
    cpu = payload.count(CPU_PROFILE_LAB_MARKER)
    if cpu > 1 or (cpu and (not acpi or install)):
        raise ValueError('CPU observation requires isolated profile mode without ACPI installation')
    start = payload.count(CPU_START_LAB_MARKER)
    if start > 1 or (start and (not acpi or install or cpu)):
        raise ValueError('CPU start/off requires a separate isolated profile')
    report['cpu_start_no_os_lab'] = bool(start)
    combined = payload.count(SD_ACPI_BOOT_LAB_MARKER)
    drivers = [item for item in report['files'] if item['guid'] == SD_DRIVER_GUID]
    sd_present = bool(drivers)
    winpe = any(m in raw for m in WINPE_MARKERS)
    report['sd_winpe_lab'] = winpe
    opaque = raw.count(WINPE_OPAQUE)
    if opaque > 1 or opaque != sec_payload.count(WINPE_OPAQUE):
        raise ValueError('Expected a single constant blend marker in WinPE SEC')
    report['sd_winpe_opaque_lab'] = bool(opaque)
    report['sd_windows_lab'] = WINDOWS_BDS in raw
    report['sd_windows_port_lab'] = WINDOWS_PORT in raw
    report['sd_windows_touch_lab'] = WINDOWS_TOUCH in raw
    if winpe:
        _require_winpe(raw, report, sec_payload, payload)
        # These flags identify isolated no-OS variants in the manifest.
        for key in ('sd_stream_read_only_lab', 'sd_stream_small_fat', 'sd_rate_lab',
                    'sd_pace_lab', 'sd_burst_lab', 'sd_burst_receive_v2', 'sd_burst_dma_lab'):
            report[key] = False
    else:
        stream = payload.count(SD_STREAM_BDS)
        if stream or SD_STREAM_DRIVER in raw:
            if (len(drivers) != 1 or stream != 1 or raw.count(SD_STREAM_DRIVER) != 1 or
                    present[0] not in (NATIVE_LAB_MARKER, SD_BURST_BDS) or combined or os_ram or acpi or ram_sec):
                raise ValueError('Read-only SD stream requires a unique isolated driver and BDS')
            images = [x for x in drivers[0]['sections'] if x['type'] == 0x10]
            if len(images) != 1 or SD_STREAM_DRIVER not in raw[
                    images[0]['offset']:images[0]['offset'] + images[0]['size']]:
                raise ValueError('Missing multiblock identity in SD executable')
        report['sd_stream_read_only_lab'] = bool(stream)
        fat = raw.count(SD_SMALL_FAT)
        if fat:
            modules = [item for item in report['files'] if item['guid'] == SD_FAT_GUID]
            if not stream or fat != 1 or len(modules) != 1:
                raise ValueError('Read-only SD cache requires an isolated stream lab and one FAT driver')
            images = [x for x in modules[0]['sections'] if x['type'] == 0x10]
            if len(images) != 1 or SD_SMALL_FAT not in raw[
                    images[0]['offset']:images[0]['offset'] + images[0]['size']]:
                raise ValueError('Missing read-only cache identity in FAT executable')
        report['sd_stream_small_fat'] = bool(fat)
        rate_markers = [raw.count(x) for x in (SD_RATE_SEC, SD_RATE_BDS, SD_RATE_DRIVER)]
        if any(rate_markers):
            if (not fat or rate_markers != [1, 1, 1] or rate_sec != 1 or SD_RATE_BDS not in payload):
                raise ValueError('Clock lab requires the isolated cache profile and three rate markers')
            driver = next(x for x in drivers[0]['sections'] if x['type'] == 0x10)
            if SD_RATE_DRIVER not in raw[driver['offset']:driver['offset'] + driver['size']]:
                raise ValueError('Missing clock profile in SD executable')
        report['sd_rate_lab'] = bool(rate_sec)
        pace = [raw.count(x) for x in PACE_MARKERS]
        if any(pace):
            if (not rate_sec or pace != [1, 1, 1] or SD_PACE_BDS not in payload or
                    SD_PACE_DRIVER not in raw[driver['offset']:driver['offset'] + driver['size']] or
                    SD_SEEK_FAT not in raw[images[0]['offset']:images[0]['offset'] + images[0]['size']]):
                raise ValueError('High Speed requires the clock lab, matching BDS, driver and indexed FAT')
        report['sd_pace_lab'] = bool(pace[0])
        v2 = raw.count(SD_BURST_DRIVER_V2)
        if v2 and (not handoff_count or v2 != 1 or SD_BURST_DRIVER in raw):
            raise ValueError('New FIFO path requires SEC display handoff and one driver version')
        driver_id = SD_BURST_DRIVER_V2 if v2 else SD_BURST_DRIVER
        burst = [raw.count(x) for x in (SD_BURST_BDS, driver_id, SD_BURST_TEST)]
        if any(burst):
            if (not pace[0] or burst != [1, 1, 1] or present[0] != SD_BURST_BDS or
                    SD_BURST_TEST not in payload or
                    driver_id not in raw[driver['offset']:driver['offset'] + driver['size']]):
                raise ValueError('Grouped FIFO reads require the isolated 210 second High Speed lab')
        report['sd_burst_lab'] = bool(burst[0])
        report['sd_burst_receive_v2'] = bool(v2)
        rx = [raw.count(x) for x in RX_MARKERS]
        if any(rx):
            if (not v2 or rx != [1, 1, 1] or not rx_sec or SD_RX_BDS not in payload or
                    SD_RX_DRIVER not in raw[driver['offset']:driver['offset'] + driver['size']]):
                raise ValueError('Receive DMA requires matching SEC, driver and BDS in the isolated BURST v2 lab')
        report['sd_burst_dma_lab'] = bool(rx[0])
    ram_bds = payload.count(RAM_PAGE_BDS_MARKER)
    if (ram_sec != ram_bds or ram_sec > 1 or
            (ram_sec and (sd_present or acpi or install or cpu or start or combined or
                          report['reset_request_after_seconds'] != 90))):
        raise ValueError('RAM page lab requires matching isolated SEC and BDS markers')
    report['ram_page_no_os_lab'] = bool(ram_sec)
    # Only one deadline marker is present in BDS. Require its exact SEC
    # counterpart even when the other sweep modes share the same timer.
    for mode, (_, marker) in SWEEP_MODES.items():
        if sweep_sec[mode] != int(present[0] == marker):
            raise ValueError(f'{mode} requires matching SEC and BDS markers')
        report[mode] = bool(sweep_sec[mode])
    sweep = any(sweep_sec.values())
    if sweep and (sd_present or acpi or install or cpu or start or combined or ram_sec or os_ram):
        raise ValueError('RAM sweep must run in isolation')
    handoff = present[0] == RAM_HANDOFF_BDS_MARKER
    app = next((item for item in report['files'] if item['guid'] == RAM_HANDOFF_APP_GUID), None)
    if handoff != (app is not None):
        raise ValueError('Embedded handoff app and BDS mode must match')
    if handoff:
        if (os_ram != 1 or sd_present or combined or acpi or install or cpu or start or
                ram_sec or sweep or app['type'] != 9):
            raise ValueError('Embedded RAM handoff requires the isolated LK memory profile')
        sections = [section for section in app['sections'] if section['type'] == 0x10]
        if len(sections) != 1:
            raise ValueError('Expected one executable in the handoff app')
        section = sections[0]
        data = raw[section['offset']:section['offset'] + section['size']]
        pe = struct.unpack_from('<I', data, 60)[0]
        if (len(data) < pe + 94 or struct.unpack_from('<H', data, pe + 20)[0] < 70 or
                struct.unpack_from('<H', data, pe + 24)[0] != 0x20b or
                struct.unpack_from('<H', data, pe + 92)[0] != 10):
            raise ValueError('Expected a PE32+ EFI application')
    elif os_ram and (os_ram != 1 or ram_sec or sweep or not sd_present or
                     report['reset_request_after_seconds'] != 1800):
        raise ValueError('LK OS memory requires SD boot and the extended memory profile')
    if handoff_count and (acpi or ram_sec or handoff):
        raise ValueError('Unexpected display handoff during an isolated probe')
    report['ram_handoff_lab'] = handoff
    report['os_lk_ram_lab'] = bool(os_ram)
    if combined > 1 or (combined and (acpi or install or cpu or not sd_present or
                                    report['reset_request_after_seconds'] != 1800)):
        raise ValueError('Combined ACPI SD boot must be unique,1800 seconds and include SD without isolated modes')
    report['acpi_profile_read_only_lab'] = bool(acpi and not install and not cpu and not start)
    report['acpi_install_no_os_lab'] = bool(install)
    report['cpu_profile_read_only_lab'] = bool(cpu)
    linux_ram = payload.count(LINUX_RAM_BDS_MARKER)
    if linux_ram and (linux_ram != 1 or not combined or not os_ram or handoff):
        raise ValueError('Linux RAM measurement requires the ACPI SD boot and LK OS memory profiles')
    audit = payload.count(LINUX_AUDIT_BDS_MARKER)
    if payload.count(LINUX_AUDIT_ID) != audit or (audit and payload.count(LINUX_AUDIT_VENDOR) != 1):
        raise ValueError('Require AUDIT v2 and its firmware vendor string')
    if (linux_slot > 1 or linux_slot + linux_edge + linux_prefix + linux_rank + linux_high > linux_tail or
            payload.count(LINUX_SLOT_BDS_MARKER) != linux_slot or audit + grain > linux_slot or
            payload.count(LINUX_GRAIN_BDS_MARKER) != grain or
            any(payload.count(marker) != grain - int(winpe) for marker in
                (LINUX_GRAIN_PATH, LINUX_GRAIN_INITRD, LINUX_GRAIN_OPTION, LINUX_GRAIN_OPTIONS)) or
            any(payload.count(marker) != linux_slot - audit - grain for marker in
                (LINUX_SLOT_PATH, LINUX_SLOT_INITRD, LINUX_SLOT_OPTION, LINUX_SLOT_OPTIONS)) or
            any(payload.count(marker) != audit for marker in
                (LINUX_AUDIT_PATH, LINUX_AUDIT_INITRD, LINUX_AUDIT_OPTION, LINUX_AUDIT_OPTIONS))):
        raise ValueError('Slot measurement requires the pinned SEC/BDS pair and dedicated command line')
    if (linux_edge > 1 or linux_edge + linux_prefix + linux_rank + linux_high > linux_tail or
            any(payload.count(marker) != linux_edge for marker in
                (LINUX_EDGE_BDS_MARKER, LINUX_EDGE_PATH, LINUX_EDGE_INITRD,
                 LINUX_EDGE_OPTION, LINUX_EDGE_OPTIONS))):
        raise ValueError('Edge measurement requires the pinned SEC/BDS pair and dedicated command line')
    if (linux_prefix > 1 or linux_prefix + linux_rank + linux_high > linux_tail or
            any(payload.count(marker) != linux_prefix for marker in
                (LINUX_PREFIX_BDS_MARKER, LINUX_PREFIX_PATH, LINUX_PREFIX_INITRD,
                 LINUX_PREFIX_OPTION, LINUX_PREFIX_OPTIONS))):
        raise ValueError('Prefix measurement requires the pinned SEC/BDS pair and dedicated command line')
    if (linux_rank > 1 or linux_rank + linux_high > linux_tail or
            any(payload.count(marker) != linux_rank for marker in
                (LINUX_RANK_BDS_MARKER, LINUX_RANK_PATH, LINUX_RANK_INITRD, LINUX_RANK_OPTION, LINUX_RANK_OPTIONS))):
        raise ValueError('Rank measurement requires the pinned SEC/BDS pair and dedicated command line')
    if (linux_high > 1 or linux_high > linux_tail or
            any(payload.count(marker) != linux_high for marker in
                (LINUX_HIGH_BDS_MARKER, LINUX_HIGH_PATH, LINUX_HIGH_INITRD, LINUX_HIGH_OPTION, LINUX_HIGH_OPTIONS))):
        raise ValueError('Linux high measurement requires the pinned SEC/BDS pair and exact command line')
    if (linux_tail > 1 or (linux_tail and not (linux_ram or winpe)) or payload.count(LINUX_TAIL_BDS_MARKER) != linux_tail or
            any(payload.count(marker) != linux_tail - linux_high - linux_rank - linux_prefix - linux_edge - linux_slot for marker in
                (LINUX_TAIL_PATH, LINUX_TAIL_INITRD, LINUX_TAIL_OPTION))):
        raise ValueError('Linux tail measurement requires paired markers and its dedicated SD paths and options')
    if linux_tail and not (linux_high or linux_rank or linux_prefix or linux_edge or linux_slot):
        # The initrd and diagnostic selector must belong to the same CHAR16 string.
        initrd = payload.index(LINUX_TAIL_INITRD)
        selector = payload.index(LINUX_TAIL_OPTION)
        if selector < initrd or '\0' in payload[initrd:selector].decode('utf-16le'):
            raise ValueError('Linux tail initrd and selector must be in one command line')
    report['sd_linux_ram_lab'] = bool(linux_ram)
    report['sd_linux_tail_lab'] = bool(linux_tail and not winpe)
    report['sd_linux_high_lab'] = bool(linux_high)
    report['sd_linux_rank_lab'] = bool(linux_rank)
    report['sd_linux_slot_lab'] = bool(linux_slot and not audit and not grain)
    report['sd_linux_grain_lab'] = bool(grain and not winpe)
    report['sd_linux_audit_lab'] = bool(audit)
    report['sd_linux_edge_lab'] = bool(linux_edge)
    report['sd_linux_prefix_lab'] = bool(linux_prefix)
    report['sd_acpi_boot_lab'] = bool(combined)
    # Check the emitted FFS bytecode, not only the DSC source: the producer
    # must bootstrap without the protocol that its consumers wait for.
    producers = [item for item in report['files'] if item['guid'] == PCD_DRIVER_GUID]
    if len(producers) != 1 or producers[0]['type'] != 7:
        raise ValueError('Expected one PCD protocol producer')
    dependencies = [section for section in producers[0]['sections'] if section['type'] == 0x13]
    if len(dependencies) != 1:
        raise ValueError('Expected one explicit PCD bootstrap DEPEX')
    dependency = dependencies[0]
    if raw[dependency['offset']:dependency['offset'] + dependency['size']] != b'\x06\x08':
        raise ValueError('PCD bootstrap must have unconditional TRUE/END DEPEX')
    report['pcd_bootstrap_unconditional_depex_verified'] = True
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('private_fd', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.private_fd.resolve() == args.output.resolve():
        parser.error('Output must not overwrite the firmware')
    report = inspect(args.private_fd.read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print('Native image metadata, modules and direct SEC entry verified on host; no execution proved.')


if __name__ == '__main__':
    main()
