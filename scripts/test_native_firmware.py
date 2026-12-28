# SPDX-License-Identifier: BSD-2-Clause
"""Synthetic container corruption checks; fixtures are not executable firmware."""
import struct
import unittest
from uuid import UUID

from inspect_native_firmware import (WINPE_SEC, WINPE_BDS, WINPE_DRIVER, WINPE_PATH, WINPE_WIM, WINPE_OPAQUE,
                                     WINDOWS_BDS, WINDOWS_PATHS, WINDOWS_PORT, PORT_PATHS, PORT_AML,
                                     TOUCH_SEC, WINDOWS_TOUCH, SLICE_AML, TOUCH_AML, TOUCH_PATHS,
                                    SD_RX_SEC, SD_RX_DRIVER, SD_RX_BDS,
                                    DISPLAY_HANDOFF, SD_BURST_DRIVER_V2, SD_BURST_BDS, SD_BURST_DRIVER, SD_BURST_TEST,
                                     SD_PACE_BDS, SD_PACE_DRIVER, SD_SEEK_FAT,
                                    SD_STREAM_BDS, SD_STREAM_DRIVER, SD_SMALL_FAT,
                                    SD_RATE_BDS, SD_RATE_SEC, SD_RATE_DRIVER, FD_BASE, FD_SIZE, FV_START, REQUIRED, inspect,
    ENTRY_PROBE_MARKER, MMU_PROBE_MARKER, NATIVE_LAB_MARKER, NATIVE_MEMORY_LAB_MARKER, ACPI_PROFILE_LAB_MARKER, ACPI_INSTALL_LAB_MARKER, CPU_PROFILE_LAB_MARKER, CPU_START_LAB_MARKER, PCD_DRIVER_GUID,
    LINUX_RAM_BDS_MARKER, RAM_HANDOFF_APP_GUID, RAM_HANDOFF_BDS_MARKER, OS_RAM_SEC_MARKER, RAM_PAGE_SEC_MARKER, RAM_PAGE_BDS_MARKER, RAM_SWEEP_SEC_MARKER, RAM_SWEEP_BDS_MARKER,
    RAM_GAP_SEC_MARKER, RAM_GAP_BDS_MARKER, RAM_TAIL_SEC_MARKER, RAM_TAIL_BDS_MARKER,
    LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER,
    LINUX_HIGH_SEC_MARKER, LINUX_HIGH_BDS_MARKER, LINUX_HIGH_PATH, LINUX_HIGH_OPTIONS,
    LINUX_RANK_SEC_MARKER, LINUX_RANK_BDS_MARKER, LINUX_RANK_PATH, LINUX_RANK_OPTIONS,
    LINUX_PREFIX_SEC_MARKER, LINUX_PREFIX_BDS_MARKER, LINUX_PREFIX_PATH, LINUX_PREFIX_OPTIONS,
    LINUX_SLOT_SEC_MARKER, LINUX_SLOT_BDS_MARKER, LINUX_SLOT_PATH, LINUX_SLOT_OPTIONS,
    LINUX_GRAIN_SEC_MARKER, LINUX_GRAIN_BDS_MARKER, LINUX_GRAIN_PATH, LINUX_GRAIN_OPTIONS,
    LINUX_AUDIT_BDS_MARKER, LINUX_AUDIT_PATH, LINUX_AUDIT_OPTIONS, LINUX_AUDIT_VENDOR,
    LINUX_EDGE_SEC_MARKER, LINUX_EDGE_BDS_MARKER, LINUX_EDGE_PATH, LINUX_EDGE_OPTIONS,
    require_entry_probe, require_native_lab, SD_ACPI_BOOT_LAB_MARKER, DISPLAY_PROBE_MARKER, LK_MEMORY_PROBE_MARKER, ISOLATION_PROBE_MARKER, SPM_PROBE_MARKER)


def pe_fixture():
    data = bytearray(128)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 60, 64)
    data[64:68] = b'PE\0\0'
    struct.pack_into('<H', data, 68, 0xaa64)
    return data


def file_fixture(identifier, kind, section_type, payload, depex=None):
    section = (len(payload) + 4).to_bytes(3, 'little') + bytes([section_type]) + payload
    if depex is not None:
        section += b'\0' * (-len(section) % 4)
        section += (len(depex) + 4).to_bytes(3, 'little') + b'\x13' + depex
    header = bytearray(24)
    header[:16] = UUID(identifier).bytes_le
    header[17], header[18], header[23] = 0xaa, kind, 0xf8
    header[20:23] = (len(section) + 24).to_bytes(3, 'little')
    header[16] = (-(sum(header) - header[17] - header[23])) & 0xff
    return header + section


def fixture(probe=False, mmu=False, lab=False, pcd_depex=b'\x06\x08', pcd_present=True,
            lab_marker=NATIVE_LAB_MARKER, sd=False, display=False, memory=False, ram_sec=b'', app_type=None, subsystem=10, sd_marker=b'',
            fat_marker=b''):
    raw = bytearray(b'\xff' * FD_SIZE)
    raw[:64] = b'\0' * 64
    struct.pack_into('<IIQQ', raw, 0, 0x14000400, 0xd503201f, 0x80000, FD_SIZE)
    raw[56:60] = b'ARM\x64'
    header = bytearray(72)
    header[16:32] = UUID('8c8ce578-8a3d-4f1c-9935-896185c32dd3').bytes_le
    struct.pack_into('<Q', header, 32, FD_SIZE - FV_START)
    header[40:44] = b'_FVH'
    struct.pack_into('<H', header, 48, len(header))
    header[55] = 2
    struct.pack_into('<II', header, 56, (FD_SIZE - FV_START) // 4096, 4096)
    position = FV_START + len(header)
    te_at = position + 24 + 4
    te = bytearray(48) + (ENTRY_PROBE_MARKER if probe else b'') + (MMU_PROBE_MARKER if mmu else b'') + (DISPLAY_PROBE_MARKER if display else b'')
    te.extend(ram_sec)
    if memory:
        te.extend(LK_MEMORY_PROBE_MARKER)
    struct.pack_into('<HHBBHIIQ', te, 0, 0x5a56, 0xaa64, 0, 10, 40, 40, 40, FD_BASE + te_at)
    struct.pack_into('<II', te, 40, 0xd5034fdf, 0xaa0003f4)
    sec_entry = te_at + 40
    struct.pack_into('<I', header, 0, 0x14000000 | ((sec_entry - FV_START) // 4))
    checksum = (-sum(struct.unpack('<36H', header))) & 0xffff
    struct.pack_into('<H', header, 50, checksum)
    raw[FV_START:FV_START + len(header)] = header
    for identifier, (_, kind) in REQUIRED.items():
        pe = pe_fixture() + (lab_marker if lab and REQUIRED[identifier][0]=='original-bds' else b'')
        data = file_fixture(identifier, kind, 0x12 if kind == 3 else 0x10,
                            te if kind == 3 else pe)
        raw[position:position + len(data)] = data
        position = (position + len(data) + 7) & ~7
    data = file_fixture('d6a2cb7f-6a18-4e2f-b43b-9920a733700a', 5, 0x10, pe_fixture())
    raw[position:position + len(data)] = data
    position = (position + len(data) + 7) & ~7
    if pcd_present:
        data = file_fixture(PCD_DRIVER_GUID, 7, 0x10, pe_fixture(), pcd_depex)
        raw[position:position + len(data)] = data
        position = (position + len(data) + 7) & ~7
    if app_type is not None:
        pe = pe_fixture() + bytearray(72)
        struct.pack_into('<H', pe, 64 + 20, 112)
        struct.pack_into('<H', pe, 64 + 24, 0x20b)
        struct.pack_into('<H', pe, 64 + 92, subsystem)
        data = file_fixture(RAM_HANDOFF_APP_GUID, app_type, 0x10, pe)
        raw[position:position + len(data)] = data
        position = (position + len(data) + 7) & ~7
    if sd:
        data = file_fixture('056d7218-2168-44b9-9784-a28349858cc2', 7, 0x10, pe_fixture() + sd_marker)
        raw[position:position + len(data)] = data
        position = (position + len(data) + 7) & ~7
    if fat_marker:
        data = file_fixture('961578fe-b6b7-44c3-af35-6bc705cd2b1f', 7, 0x10, pe_fixture() + fat_marker)
        raw[position:position + len(data)] = data
    return raw


def linux_tail_fixture(high=False, rank=False, prefix=False, edge=False, slot=False, audit=False, grain=False, **overrides):
    path = '\\EFI\\OPPO\\TAILS\\LINUX.EFI\0'.encode('utf-16le')
    options = 'initrd=\\EFI\\OPPO\\TAILS\\INITRD.GZ acpi=force -- ram-tails\0'.encode('utf-16le')
    params = dict(lab=True, sd=True, ram_sec=OS_RAM_SEC_MARKER + LINUX_TAIL_SEC_MARKER,
                  lab_marker=NATIVE_MEMORY_LAB_MARKER + SD_ACPI_BOOT_LAB_MARKER +
                             LINUX_RAM_BDS_MARKER + LINUX_TAIL_BDS_MARKER + path + options)
    if rank:
        params['ram_sec'] += LINUX_RANK_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(path + options) +
                                LINUX_RANK_BDS_MARKER + LINUX_RANK_PATH + LINUX_RANK_OPTIONS)
    if audit or grain:
        slot = True
    if slot:
        params['ram_sec'] += LINUX_SLOT_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(path + options) +
                                LINUX_SLOT_BDS_MARKER + (LINUX_AUDIT_BDS_MARKER + LINUX_AUDIT_VENDOR + LINUX_AUDIT_PATH +
                                                         LINUX_AUDIT_OPTIONS if audit else
                                                         LINUX_SLOT_PATH + LINUX_SLOT_OPTIONS))
    if grain:
        params['ram_sec'] += LINUX_GRAIN_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(LINUX_SLOT_PATH + LINUX_SLOT_OPTIONS) +
                                LINUX_GRAIN_BDS_MARKER + LINUX_GRAIN_PATH + LINUX_GRAIN_OPTIONS)
    if edge:
        params['ram_sec'] += LINUX_EDGE_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(path + options) +
                                LINUX_EDGE_BDS_MARKER + LINUX_EDGE_PATH + LINUX_EDGE_OPTIONS)
    if prefix:
        params['ram_sec'] += LINUX_PREFIX_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(path + options) +
                                LINUX_PREFIX_BDS_MARKER + LINUX_PREFIX_PATH + LINUX_PREFIX_OPTIONS)
    if high:
        params['ram_sec'] += LINUX_HIGH_SEC_MARKER
        params['lab_marker'] = (params['lab_marker'].removesuffix(path + options) +
                                LINUX_HIGH_BDS_MARKER + LINUX_HIGH_PATH + LINUX_HIGH_OPTIONS)
    raw = fixture(**(params | overrides))
    if slot:
        struct.pack_into('<Q', raw, 16, 0x2c00000)
    return raw


class NativeFirmwareTests(unittest.TestCase):
    def test_winpe_pairs_grain_and_dma_without_implicit_payloads(self):
        parts = dict(ram_sec=(WINPE_SEC, OS_RAM_SEC_MARKER, LINUX_TAIL_SEC_MARKER, LINUX_SLOT_SEC_MARKER,
                              LINUX_GRAIN_SEC_MARKER, SD_RATE_SEC, SD_RX_SEC, DISPLAY_HANDOFF),
                     lab_marker=(WINPE_BDS, NATIVE_MEMORY_LAB_MARKER, SD_ACPI_BOOT_LAB_MARKER,
                                 LINUX_TAIL_BDS_MARKER, LINUX_SLOT_BDS_MARKER, LINUX_GRAIN_BDS_MARKER,
                                 WINPE_PATH, WINPE_WIM),
                     sd_marker=(WINPE_DRIVER, SD_STREAM_DRIVER, SD_RATE_DRIVER, SD_PACE_DRIVER,
                                SD_BURST_DRIVER_V2, SD_RX_DRIVER),
                     fat_marker=(SD_SMALL_FAT, SD_SEEK_FAT))
        base = dict(lab=True, sd=True, **{k: b''.join(v) for k, v in parts.items()})
        report = require_native_lab(linux_tail_fixture(slot=True, **base))
        self.assertEqual(report['reset_request_after_seconds'], 1800)
        flags = {k for k, v in report.items() if k.endswith('_lab') and v}
        self.assertEqual(flags, {'sd_winpe_lab', 'os_lk_ram_lab', 'sd_acpi_boot_lab'})
        self.assertTrue(report['display_handoff'])
        self.assertFalse(report['sd_winpe_opaque_lab'])
        opaque = base | dict(ram_sec=base['ram_sec'] + WINPE_OPAQUE)
        self.assertTrue(require_native_lab(linux_tail_fixture(slot=True, **opaque))['sd_winpe_opaque_lab'])
        loader = b''.join((*parts['lab_marker'][:-2], WINDOWS_BDS, *WINDOWS_PATHS))
        desktop = opaque | dict(lab_marker=loader)
        self.assertTrue(require_native_lab(linux_tail_fixture(slot=True, **desktop))['sd_windows_lab'])
        paired = b''.join((*parts['lab_marker'][:-2], WINDOWS_BDS, *WINDOWS_PATHS[:2],
                           WINDOWS_PORT, *PORT_PATHS, PORT_AML, PORT_AML))
        valid = opaque | dict(lab_marker=paired)
        self.assertTrue(require_native_lab(linux_tail_fixture(slot=True, **valid))['sd_windows_port_lab'])
        touch = b''.join((*parts['lab_marker'][:-2], WINDOWS_BDS, *WINDOWS_PATHS[:2],
                          WINDOWS_PORT, WINDOWS_TOUCH, *TOUCH_PATHS, SLICE_AML, TOUCH_AML))
        profile = opaque | dict(lab_marker=touch, ram_sec=opaque['ram_sec'] + TOUCH_SEC)
        self.assertTrue(require_native_lab(linux_tail_fixture(slot=True, **profile))['sd_windows_touch_lab'])
        for payload in (touch + PORT_AML, touch + PORT_PATHS[0], touch + WINDOWS_PATHS[2],
                        touch[:-1] + b'X', touch + TOUCH_SEC,
                        *(touch.replace(x, b'') for x in (WINDOWS_BDS, WINDOWS_PORT, WINDOWS_TOUCH,
                                                          *TOUCH_PATHS, SLICE_AML, TOUCH_AML))):
            with self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **(profile | dict(lab_marker=payload))))
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(slot=True, **(opaque | dict(lab_marker=touch))))
        for token in (WINDOWS_BDS, *WINDOWS_PATHS[:2], WINDOWS_PORT, *PORT_PATHS, PORT_AML):
            with self.assertRaises(ValueError):
                invalid = valid | dict(lab_marker=paired.replace(token, b''))
                require_native_lab(linux_tail_fixture(slot=True, **invalid))
        for payload in (paired + WINDOWS_PATHS[2], loader + PORT_AML, paired[:-1] + b'X',
                        loader + PORT_PATHS[0], paired + WINPE_WIM):
            with self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **(valid | dict(lab_marker=payload))))
        for invalid in (base | dict(lab_marker=loader), opaque | dict(sd_marker=base['sd_marker'] + WINDOWS_BDS),
                        *(desktop | dict(lab_marker=loader + extra) for extra in (WINPE_PATH, WINPE_WIM, WINDOWS_BDS)),
                        *(desktop | dict(lab_marker=loader.replace(x, b'')) for x in (WINDOWS_BDS, *WINDOWS_PATHS))):
            with self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **invalid))
        for key in parts:
            invalid = (opaque if key == 'ram_sec' else base).copy()
            invalid[key] += WINPE_OPAQUE
            with self.subTest(where=key), self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **invalid))
        with self.assertRaises(ValueError):
            require_native_lab(fixture(lab=True, ram_sec=WINPE_OPAQUE))
        for key, markers in parts.items():
            for marker in markers:
                wrong = 'sd_marker' if key == 'fat_marker' else 'fat_marker'
                moved = {key: base[key].replace(marker, b''), wrong: base[wrong] + marker}
                with self.subTest(marker=marker), self.assertRaises(ValueError):
                    require_native_lab(linux_tail_fixture(slot=True, **(base | moved)))
        for extra in (LINUX_RAM_BDS_MARKER, LINUX_GRAIN_OPTIONS, LINUX_GRAIN_PATH, SD_STREAM_BDS, SD_RATE_BDS,
                      SD_PACE_BDS, SD_BURST_TEST, SD_RX_BDS, SD_BURST_DRIVER, WINPE_DRIVER):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **(base | dict(lab_marker=base['lab_marker'] + extra))))

    def test_stream_is_opt_in_and_requires_controller_and_bds(self):
        args = dict(lab=True, sd=True, sd_marker=SD_STREAM_DRIVER,
                    lab_marker=NATIVE_LAB_MARKER + SD_STREAM_BDS)
        self.assertTrue(require_native_lab(fixture(**args))['sd_stream_read_only_lab'])
        self.assertFalse(require_native_lab(fixture(lab=True, sd=True))['sd_stream_read_only_lab'])
        self.assertFalse(require_native_lab(fixture(**args))['sd_stream_small_fat'])
        self.assertTrue(require_native_lab(fixture(**args, fat_marker=SD_SMALL_FAT))['sd_stream_small_fat'])
        with self.assertRaises(ValueError):
            require_native_lab(fixture(lab=True, sd=True, fat_marker=SD_SMALL_FAT))
        for changed in (dict(fat_marker=SD_SMALL_FAT * 2), dict(sd_marker=SD_STREAM_DRIVER + SD_SMALL_FAT),
                        dict(sd=False), dict(sd_marker=b''), dict(sd_marker=SD_STREAM_DRIVER * 2),
                        dict(lab_marker=NATIVE_LAB_MARKER), dict(lab_marker=SD_STREAM_BDS + NATIVE_MEMORY_LAB_MARKER),
                        dict(ram_sec=OS_RAM_SEC_MARKER), dict(lab_marker=NATIVE_LAB_MARKER + SD_STREAM_BDS * 2)):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                require_native_lab(fixture(**(args | changed)))

    def test_display_handoff_and_v2_are_bound_to_their_executables(self):
        driver = SD_STREAM_DRIVER + SD_RATE_DRIVER + SD_PACE_DRIVER
        bds = SD_BURST_BDS + SD_STREAM_BDS + SD_RATE_BDS + SD_PACE_BDS + SD_BURST_TEST
        base = dict(lab=True, sd=True, ram_sec=SD_RATE_SEC + DISPLAY_HANDOFF,
                    sd_marker=driver + SD_BURST_DRIVER_V2, lab_marker=bds,
                    fat_marker=SD_SMALL_FAT + SD_SEEK_FAT)
        report = require_native_lab(fixture(**base))
        self.assertTrue(report['sd_burst_receive_v2'] and report['display_handoff'])
        self.assertTrue(require_native_lab(fixture(lab=True, ram_sec=DISPLAY_HANDOFF))['display_handoff'])
        for change in (dict(ram_sec=SD_RATE_SEC), dict(sd_marker=driver + 2 * SD_BURST_DRIVER_V2),
                       dict(sd_marker=driver + SD_BURST_DRIVER + SD_BURST_DRIVER_V2),
                       dict(ram_sec=SD_RATE_SEC, lab_marker=bds + DISPLAY_HANDOFF),
                       dict(ram_sec=SD_RATE_SEC + 2 * DISPLAY_HANDOFF),
                       dict(sd_marker=driver, lab_marker=bds + SD_BURST_DRIVER_V2)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                require_native_lab(fixture(**(base | change)))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(display=True, ram_sec=DISPLAY_HANDOFF), 'display')
        with self.assertRaises(ValueError):
            require_native_lab(fixture(lab=True, ram_sec=DISPLAY_HANDOFF,
                                       lab_marker=NATIVE_LAB_MARKER + ACPI_PROFILE_LAB_MARKER))

    def test_dma_requires_three_distinct_executables_and_burst_v2(self):
        base = dict(lab=True, sd=True, ram_sec=SD_RATE_SEC + DISPLAY_HANDOFF,
                    sd_marker=SD_STREAM_DRIVER + SD_RATE_DRIVER + SD_PACE_DRIVER + SD_BURST_DRIVER_V2,
                    lab_marker=SD_BURST_BDS + SD_STREAM_BDS + SD_RATE_BDS + SD_PACE_BDS + SD_BURST_TEST,
                    fat_marker=SD_SMALL_FAT + SD_SEEK_FAT)
        self.assertFalse(require_native_lab(fixture(**base))['sd_burst_dma_lab'])
        tags = dict(ram_sec=SD_RX_SEC, sd_marker=SD_RX_DRIVER, lab_marker=SD_RX_BDS)
        rx = base | {key: base[key] + tag for key, tag in tags.items()}
        report = require_native_lab(fixture(**rx))
        self.assertTrue(report['sd_burst_dma_lab'] and report['sd_burst_receive_v2'])
        self.assertEqual(report['reset_request_after_seconds'], 210)
        for key, tag in tags.items():
            for change in ({key: base[key]}, {key: rx[key] + tag},
                           {key: base[key], 'fat_marker': base['fat_marker'] + tag}):
                with self.subTest(key=key, change=change), self.assertRaises(ValueError):
                    require_native_lab(fixture(**(rx | change)))
        rx['sd_marker'] = rx['sd_marker'].replace(SD_BURST_DRIVER_V2, SD_BURST_DRIVER)
        with self.assertRaises(ValueError):
            require_native_lab(fixture(**rx))

    def test_burst_ties_deadline_to_verified_pace_profile(self):
        bds = SD_STREAM_BDS + SD_RATE_BDS + SD_PACE_BDS
        driver = SD_STREAM_DRIVER + SD_RATE_DRIVER + SD_PACE_DRIVER
        base = dict(lab=True, sd=True, sd_marker=driver + SD_BURST_DRIVER, ram_sec=SD_RATE_SEC,
                    lab_marker=SD_BURST_BDS + bds + SD_BURST_TEST, fat_marker=SD_SMALL_FAT + SD_SEEK_FAT)
        report = require_native_lab(fixture(**base))
        self.assertEqual(report['reset_request_after_seconds'], 210)
        self.assertTrue(report['sd_pace_lab'] and report['sd_burst_lab'])
        for changes in (dict(sd_marker=driver), dict(sd_marker=base['sd_marker'] + SD_BURST_DRIVER),
                        dict(lab_marker=NATIVE_LAB_MARKER + bds + SD_BURST_TEST),
                        dict(lab_marker=SD_BURST_BDS + bds),
                        dict(lab_marker=base['lab_marker'] + NATIVE_LAB_MARKER),
                        dict(lab_marker=SD_BURST_BDS + bds + SD_BURST_DRIVER,
                             sd_marker=driver + SD_BURST_TEST),
                        dict(fat_marker=SD_SMALL_FAT), dict(ram_sec=b'')):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(fixture(**{**base, **changes}))

    def test_pace_requires_rate_implementation_and_three_distinct_modules(self):
        args = dict(lab=True, sd=True, sd_marker=SD_STREAM_DRIVER + SD_RATE_DRIVER, ram_sec=SD_RATE_SEC,
                    lab_marker=NATIVE_LAB_MARKER + SD_STREAM_BDS + SD_RATE_BDS, fat_marker=SD_SMALL_FAT)
        self.assertFalse(require_native_lab(fixture(**args))['sd_pace_lab'])
        markers = dict(sd_marker=SD_PACE_DRIVER, lab_marker=SD_PACE_BDS, fat_marker=SD_SEEK_FAT)
        base = {k: v + markers[k] if k in markers else v for k, v in args.items()}
        self.assertTrue(require_native_lab(fixture(**base))['sd_pace_lab'])
        for field, marker in markers.items():
            for value in (args[field], base[field] + marker):
                with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                    require_native_lab(fixture(**{**base, field: value}))
        for changes in (dict(ram_sec=b''), dict(fat_marker=args['fat_marker'] + SD_PACE_DRIVER,
                                               sd_marker=args['sd_marker'] + SD_SEEK_FAT),
                        dict(lab_marker=args['lab_marker'] + SD_SEEK_FAT,
                             fat_marker=args['fat_marker'] + SD_PACE_BDS)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(fixture(**{**base, **changes}))

    def test_rate_lab_needs_driver_board_and_bds_with_small_fat(self):
        args = dict(lab=True, sd=True, sd_marker=SD_STREAM_DRIVER + SD_RATE_DRIVER, ram_sec=SD_RATE_SEC,
                    lab_marker=NATIVE_LAB_MARKER + SD_STREAM_BDS + SD_RATE_BDS, fat_marker=SD_SMALL_FAT)
        self.assertTrue(require_native_lab(fixture(**args))['sd_rate_lab'])
        for changes in (dict(ram_sec=b''), dict(ram_sec=SD_RATE_SEC * 2),
                        dict(sd_marker=SD_STREAM_DRIVER), dict(fat_marker=b''),
                        dict(lab_marker=NATIVE_LAB_MARKER + SD_STREAM_BDS),
                        dict(ram_sec=SD_RATE_DRIVER, sd_marker=SD_STREAM_DRIVER + SD_RATE_SEC)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(fixture(**(args | changes)))

    def test_rank_requires_dedicated_sec_bds_options_and_media(self):
        raw = linux_tail_fixture(rank=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_rank_lab'] and report['sd_linux_tail_lab'])
        self.assertFalse(report['sd_linux_high_lab'])
        self.assertFalse(require_native_lab(linux_tail_fixture(high=True))['sd_linux_rank_lab'])
        for marker in (LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER, LINUX_RANK_SEC_MARKER,
                       LINUX_RANK_BDS_MARKER, LINUX_RANK_PATH, 'RANK\\INITRD.GZ'.encode('utf-16le'),
                       'ram-rank'.encode('utf-16le'), 'efi=debug'.encode('utf-16le'),
                       'maxcpus=1'.encode('utf-16le'), 'noresume'.encode('utf-16le')):
            self.assertEqual(raw.count(marker), 1)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(rank=True, high=True))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_RANK_PATH, LINUX_HIGH_PATH))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_RANK_BDS_MARKER, LINUX_HIGH_BDS_MARKER))

    def test_virtual_or_modified_entry_is_not_native(self):
        for first, second in ((0xd28a2ac9, 0xeb09003f), (0xd5034fdf, 0xeb09003f), (0xd28a2ac9, 0xaa0003f4)):
            raw = linux_tail_fixture(audit=True)
            start = int(inspect(raw)['sec_entry_physical_address'], 16) - FD_BASE
            struct.pack_into('<II', raw, start, first, second)
            with self.subTest(first=first, second=second), self.assertRaisesRegex(ValueError, 'native SEC entry'):
                require_native_lab(raw)

    def test_audit_requires_slot_and_separate_media(self):
        raw = linux_tail_fixture(audit=True)
        result = require_native_lab(raw)
        self.assertTrue(result['sd_linux_audit_lab'] and result['sd_linux_tail_lab'])
        self.assertFalse(result['sd_linux_slot_lab'])
        for marker in (LINUX_SLOT_SEC_MARKER, LINUX_SLOT_BDS_MARKER, LINUX_AUDIT_BDS_MARKER,
                       LINUX_AUDIT_PATH, 'AUDIT\\INITRD.GZ'.encode('utf-16le'),
                       'ram-audit'.encode('utf-16le'), 'maxcpus=1'.encode('utf-16le')):
            self.assertIn(marker, raw)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, b'x' * len(marker), 1))

    def test_audit_v2_requires_vendor_and_no_legacy_marker(self):
        raw = linux_tail_fixture(audit=True)
        old = b'OPPO_BDS_LINUX_AUDIT_V1\0'
        self.assertIn(b'OPPO_BDS_LINUX_AUDIT_V2\0', raw)
        for change in (raw.replace(LINUX_AUDIT_BDS_MARKER, old),
                       raw.replace(LINUX_AUDIT_VENDOR, b'x' * len(LINUX_AUDIT_VENDOR)),
                       raw.replace(LINUX_AUDIT_VENDOR, old.ljust(len(LINUX_AUDIT_VENDOR), b'\0'))):
            with self.assertRaisesRegex(ValueError, 'AUDIT v2'):
                require_native_lab(change)

    def test_grain_requires_its_own_sec_bds_pair_and_command_line(self):
        raw = linux_tail_fixture(grain=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_grain_lab'] and report['sd_linux_tail_lab'])
        self.assertFalse(report['sd_linux_slot_lab'] or report['sd_linux_audit_lab'])
        for marker in (LINUX_GRAIN_SEC_MARKER, LINUX_SLOT_SEC_MARKER, LINUX_SLOT_BDS_MARKER,
                       LINUX_GRAIN_BDS_MARKER, LINUX_GRAIN_PATH, 'ram-grain'.encode('utf-16le'),
                       'ihash_entries=8192'.encode('utf-16le'), 'maxcpus=1'.encode('utf-16le')):
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, b'x' * len(marker)))
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(grain=True, audit=True))

    def test_slot_header_and_pins_are_indivisible(self):
        raw = linux_tail_fixture(slot=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_slot_lab'] and report['sd_linux_tail_lab'])
        self.assertEqual((report['fd_size'], report['effective_image_bytes']), (8 << 20, 44 << 20))
        for mode in ('high', 'rank', 'prefix', 'edge'):
            self.assertFalse(report[f'sd_linux_{mode}_lab'])
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(slot=True, **{mode: True}))
        for marker in (LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER, LINUX_SLOT_SEC_MARKER,
                       LINUX_SLOT_BDS_MARKER, LINUX_SLOT_PATH, 'SLOT\\INITRD.GZ'.encode('utf-16le'),
                       'ram-slot'.encode('utf-16le'), 'maxcpus=1'.encode('utf-16le'), 'noresume'.encode('utf-16le')):
            self.assertEqual(raw.count(marker), 1)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        for index in (4, 8, 16, 24, 32, 40, 48, 56, 60):
            bad = raw.copy()
            bad[index] ^= 1
            with self.subTest(index=index), self.assertRaises(ValueError):
                inspect(bad)
        edge = linux_tail_fixture(edge=True)
        edge[:64], raw[:64] = raw[:64], edge[:64]
        for bad in (edge, raw):
            with self.assertRaises(ValueError):
                inspect(bad)

    def test_edge_profile_keeps_both_pins_and_its_own_command_line(self):
        raw = linux_tail_fixture(edge=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_edge_lab'] and report['sd_linux_tail_lab'])
        for mode in ('high', 'rank', 'prefix'):
            self.assertFalse(report[f'sd_linux_{mode}_lab'])
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(edge=True, **{mode: True}))
        for marker in (LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER, LINUX_EDGE_SEC_MARKER,
                       LINUX_EDGE_BDS_MARKER, LINUX_EDGE_PATH, 'EDGE\\INITRD.GZ'.encode('utf-16le'),
                       'ram-edge'.encode('utf-16le'), 'maxcpus=1'.encode('utf-16le'), 'noresume'.encode('utf-16le')):
            self.assertEqual(raw.count(marker), 1)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_EDGE_OPTIONS, LINUX_RANK_OPTIONS))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=LINUX_EDGE_SEC_MARKER), 'memory')

    def test_prefix_requires_dedicated_sec_bds_options_and_media(self):
        raw = linux_tail_fixture(prefix=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_prefix_lab'] and report['sd_linux_tail_lab'])
        self.assertFalse(report['sd_linux_high_lab'])
        self.assertFalse(require_native_lab(linux_tail_fixture(high=True))['sd_linux_prefix_lab'])
        for marker in (LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER, LINUX_PREFIX_SEC_MARKER,
                       LINUX_PREFIX_BDS_MARKER, LINUX_PREFIX_PATH, 'PREFIX\\INITRD.GZ'.encode('utf-16le'),
                       'ram-prefix'.encode('utf-16le'), 'efi=debug'.encode('utf-16le'),
                       'maxcpus=1'.encode('utf-16le'), 'noresume'.encode('utf-16le')):
            self.assertEqual(raw.count(marker), 1)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(prefix=True, high=True))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_PREFIX_PATH, LINUX_HIGH_PATH))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_PREFIX_BDS_MARKER, LINUX_HIGH_BDS_MARKER))
        self.assertFalse(report['sd_linux_rank_lab'])
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(prefix=True, rank=True))
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_PREFIX_OPTIONS, LINUX_RANK_OPTIONS))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=LINUX_PREFIX_SEC_MARKER), 'memory')

    def test_pinned_high_requires_control_and_distinct_media(self):
        raw = linux_tail_fixture(high=True)
        report = require_native_lab(raw)
        self.assertTrue(report['sd_linux_high_lab'] and report['sd_linux_tail_lab'])
        self.assertFalse(require_native_lab(linux_tail_fixture())['sd_linux_high_lab'])
        with self.assertRaises(ValueError):
            require_native_lab(raw.replace(LINUX_HIGH_BDS_MARKER, b'OPPO_BDS_LINUX_HIGH_PIN_V1\0'))
        for marker in (LINUX_TAIL_SEC_MARKER, LINUX_TAIL_BDS_MARKER,
                       LINUX_HIGH_SEC_MARKER, LINUX_HIGH_BDS_MARKER, LINUX_HIGH_PATH,
                       'HIGH\\INITRD.GZ'.encode('utf-16le'), 'ram-high'.encode('utf-16le'),
                       'maxcpus=1'.encode('utf-16le'), 'noresume'.encode('utf-16le')):
            self.assertEqual(raw.count(marker), 1)
            with self.subTest(marker=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        with self.assertRaises(ValueError):
            require_native_lab(linux_tail_fixture(ram_sec=OS_RAM_SEC_MARKER + LINUX_TAIL_SEC_MARKER +
                                                  LINUX_HIGH_SEC_MARKER))

    def test_linux_tail_rejects_pre_exclusion_builds_and_mixed_pairs(self):
        sec, bds = b'OPPO_SEC_LINUX_TAILS_V2\0', b'OPPO_BDS_LINUX_TAILS_V2\0'
        raw = linux_tail_fixture()
        for stale in ((sec,), (bds,), (sec, bds)):
            candidate = raw
            for marker in stale:
                self.assertEqual(candidate.count(marker), 1)
                candidate = candidate.replace(marker, marker.replace(b'_V2', b'_V1'))
            with self.subTest(stale=stale), self.assertRaises(ValueError):
                require_native_lab(candidate)

    def test_linux_tail_requires_complete_profile_and_matching_markers(self):
        raw = linux_tail_fixture()
        report = require_native_lab(raw)
        for mode in ('sd_linux_tail_lab', 'sd_linux_ram_lab', 'os_lk_ram_lab', 'sd_acpi_boot_lab'):
            self.assertTrue(report[mode])
        self.assertFalse(report['ram_tail_no_os_lab'])
        self.assertEqual(report['reset_request_after_seconds'], 1800)
        for marker in (OS_RAM_SEC_MARKER, LINUX_TAIL_SEC_MARKER, NATIVE_MEMORY_LAB_MARKER,
                       SD_ACPI_BOOT_LAB_MARKER, LINUX_RAM_BDS_MARKER, LINUX_TAIL_BDS_MARKER,
                       'LINUX.EFI'.encode('utf-16le'), 'INITRD.GZ'.encode('utf-16le'),
                       'ram-tails'.encode('utf-16le'), 'acpi=force'.encode('utf-16le')):
            with self.subTest(missing=marker), self.assertRaises(ValueError):
                require_native_lab(raw.replace(marker, bytes(len(marker))))
        for changes in (dict(sd=False), dict(memory=True), dict(app_type=9),
                        dict(ram_sec=OS_RAM_SEC_MARKER + LINUX_TAIL_SEC_MARKER * 2),
                        dict(ram_sec=OS_RAM_SEC_MARKER + LINUX_TAIL_SEC_MARKER + RAM_TAIL_SEC_MARKER)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(linux_tail_fixture(**changes))
        ordinary = raw.replace(LINUX_TAIL_SEC_MARKER, bytes(len(LINUX_TAIL_SEC_MARKER)))
        ordinary = ordinary.replace(LINUX_TAIL_BDS_MARKER, bytes(len(LINUX_TAIL_BDS_MARKER)))
        with self.assertRaises(ValueError):
            require_native_lab(ordinary)
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=LINUX_TAIL_SEC_MARKER), 'memory')
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, lab=True, lab_marker=LINUX_TAIL_BDS_MARKER), 'memory')

    def test_embedded_ram_handoff_requires_its_app_and_no_storage(self):
        params = dict(lab=True, ram_sec=OS_RAM_SEC_MARKER, lab_marker=RAM_HANDOFF_BDS_MARKER, app_type=9)
        report = require_native_lab(fixture(**params))
        self.assertTrue(report['ram_handoff_lab'] and report['os_lk_ram_lab'])
        self.assertEqual(report['reset_request_after_seconds'], 90)
        for changes in [dict(app_type=None), dict(app_type=7), dict(sd=True), dict(ram_sec=b''),
                        dict(lab_marker=NATIVE_LAB_MARKER), dict(subsystem=11)]:
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(fixture(**(params | changes)))

    def test_linux_measurement_requires_the_combined_profile(self):
        markers = NATIVE_MEMORY_LAB_MARKER + LINUX_RAM_BDS_MARKER
        for acpi, ram in ((True, True), (True, False), (False, True)):
            raw = fixture(lab=True, sd=True, ram_sec=OS_RAM_SEC_MARKER if ram else b'',
                          lab_marker=markers + (SD_ACPI_BOOT_LAB_MARKER if acpi else b''))
            if acpi and ram:
                self.assertTrue(require_native_lab(raw)['sd_linux_ram_lab'])
            else:
                with self.assertRaises(ValueError):
                    require_native_lab(raw)

    def test_os_ram_requires_sd_and_long_deadline(self):
        for marker in (NATIVE_MEMORY_LAB_MARKER, NATIVE_MEMORY_LAB_MARKER + SD_ACPI_BOOT_LAB_MARKER):
            raw = fixture(lab=True, ram_sec=OS_RAM_SEC_MARKER, lab_marker=marker, sd=True)
            self.assertTrue(require_native_lab(raw)['os_lk_ram_lab'])
        for sec, marker, sd in [(OS_RAM_SEC_MARKER, NATIVE_LAB_MARKER, True),
                                (OS_RAM_SEC_MARKER, NATIVE_MEMORY_LAB_MARKER, False),
                                (OS_RAM_SEC_MARKER * 2, NATIVE_MEMORY_LAB_MARKER, True)]:
            with self.assertRaises(ValueError):
                require_native_lab(fixture(lab=True, ram_sec=sec, lab_marker=marker, sd=sd))

    def test_tail_sweep_requires_its_own_sec_bds_pair_without_os_or_storage(self):
        sec, bds = RAM_TAIL_SEC_MARKER, RAM_TAIL_BDS_MARKER
        params = dict(lab=True, ram_sec=sec, lab_marker=bds)
        report = require_native_lab(fixture(**params))
        self.assertTrue(report['ram_tail_no_os_lab'])
        self.assertFalse(report['ram_sweep_no_os_lab'] or report['ram_gap_no_os_lab'] or report['os_lk_ram_lab'])
        self.assertEqual(report['reset_request_after_seconds'], 300)
        for changes in (dict(sd=True), dict(memory=True), dict(app_type=9),
                        dict(ram_sec=b''), dict(ram_sec=sec * 2), dict(lab_marker=bds * 2),
                        dict(ram_sec=sec + OS_RAM_SEC_MARKER), dict(lab_marker=bds + SD_ACPI_BOOT_LAB_MARKER),
                        dict(lab_marker=bds + LINUX_RAM_BDS_MARKER), dict(lab_marker=bds + ACPI_PROFILE_LAB_MARKER),
                        dict(lab_marker=bds + RAM_PAGE_BDS_MARKER), dict(lab_marker=NATIVE_LAB_MARKER)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_native_lab(fixture(**(params | changes)))
        for other_sec, other_bds in ((RAM_GAP_SEC_MARKER, RAM_GAP_BDS_MARKER),
                                     (RAM_SWEEP_SEC_MARKER, RAM_SWEEP_BDS_MARKER)):
            for a, b in ((other_sec, bds), (sec, other_bds), (sec + other_sec, bds), (sec, bds + other_bds)):
                with self.subTest(sec=a, bds=b), self.assertRaises(ValueError):
                    require_native_lab(fixture(lab=True, ram_sec=a, lab_marker=b))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=sec), 'memory')
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, lab=True, lab_marker=bds), 'memory')

    def test_gap_profile_rejects_sweep_swaps(self):
        sec, bds = RAM_GAP_SEC_MARKER, RAM_GAP_BDS_MARKER
        report = require_native_lab(fixture(lab=True, ram_sec=sec, lab_marker=bds))
        self.assertTrue(report['ram_gap_no_os_lab'])
        self.assertFalse(report['ram_sweep_no_os_lab'])
        for a, b, sd in [(sec, RAM_SWEEP_BDS_MARKER, False), (RAM_SWEEP_SEC_MARKER, bds, False),
                         (sec, bds, True), (sec + RAM_SWEEP_SEC_MARKER, bds, False), (sec * 2, bds, False)]:
            with self.subTest(sec=a, bds=b, sd=sd), self.assertRaises(ValueError):
                require_native_lab(fixture(lab=True, ram_sec=a, lab_marker=b, sd=sd))

    def test_sweep_identity_requires_matching_sec_and_isolated_bds(self):
        sec, bds = RAM_SWEEP_SEC_MARKER, RAM_SWEEP_BDS_MARKER
        report = require_native_lab(fixture(lab=True, ram_sec=sec, lab_marker=bds))
        self.assertTrue(report['ram_sweep_no_os_lab'])
        self.assertFalse(report['ram_page_no_os_lab'])
        self.assertEqual(report['reset_request_after_seconds'], 300)
        for a, b, sd in [(b'', bds, False), (sec, NATIVE_LAB_MARKER, False),
                         (sec * 2, bds, False), (sec, bds * 2, False), (sec, bds, True),
                         (sec, bds + RAM_PAGE_BDS_MARKER, False),
                         (sec, bds + ACPI_PROFILE_LAB_MARKER, False)]:
            with self.subTest(sec=a, bds=b, sd=sd), self.assertRaises(ValueError):
                require_native_lab(fixture(lab=True, ram_sec=a, lab_marker=b, sd=sd))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=sec), 'memory')

    def test_ram_page_lab_requires_both_executables_and_isolation(self):
        marker = NATIVE_LAB_MARKER + RAM_PAGE_BDS_MARKER
        good = fixture(lab=True, ram_sec=RAM_PAGE_SEC_MARKER, lab_marker=marker)
        self.assertTrue(require_native_lab(good)['ram_page_no_os_lab'])
        for sec, bds, sd in ((b'', marker, False), (RAM_PAGE_SEC_MARKER, NATIVE_LAB_MARKER, False),
                             (RAM_PAGE_SEC_MARKER * 2, marker, False), (RAM_PAGE_SEC_MARKER, marker, True),
                             (RAM_PAGE_SEC_MARKER, NATIVE_MEMORY_LAB_MARKER + RAM_PAGE_BDS_MARKER, False),
                             (RAM_PAGE_SEC_MARKER, marker + ACPI_PROFILE_LAB_MARKER, False)):
            with self.assertRaises(ValueError):
                require_native_lab(fixture(lab=True, ram_sec=sec, lab_marker=bds, sd=sd))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(memory=True, ram_sec=RAM_PAGE_SEC_MARKER), 'memory')

    def test_spm_uses_its_own_isolated_entry(self):
        target = fixture(ram_sec=SPM_PROBE_MARKER)
        require_entry_probe(target, 'spm')
        for name in ('memory', 'display', 'isolation', 'mmu', 'handoff'):
            with self.assertRaises(ValueError):
                require_entry_probe(target, name)
        for other in ({'probe': True}, {'memory': True}, {'mmu': True}, {'display': True}, {'sd': True}):
            with self.assertRaises(ValueError):
                require_entry_probe(fixture(ram_sec=SPM_PROBE_MARKER, **other), 'spm')
        for marker in (ISOLATION_PROBE_MARKER, SPM_PROBE_MARKER, LK_MEMORY_PROBE_MARKER):
            with self.assertRaises(ValueError):
                require_entry_probe(fixture(ram_sec=SPM_PROBE_MARKER + marker), 'spm')

    def test_isolation_probe_only_reads_the_inventory(self):
        isolated = dict(ram_sec=ISOLATION_PROBE_MARKER)
        require_entry_probe(fixture(**isolated), 'isolation')
        for other in ({'probe': True}, {'memory': True}, {'mmu': True}, {'display': True}, {'sd': True}):
            with self.assertRaises(ValueError):
                require_entry_probe(fixture(**isolated, **other), 'isolation')
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(**isolated), 'memory')
        with self.assertRaises(ValueError):
            require_native_lab(fixture(**isolated, lab=True))

    def test_lk_memory_probe_is_separate(self):
        require_entry_probe(fixture(memory=True), 'memory')
        for other in ({'probe': True}, {'mmu': True}, {'display': True}, {'sd': True}):
            with self.assertRaises(ValueError):
                require_entry_probe(fixture(memory=True, **other), 'memory')
        with self.assertRaises(ValueError):
            require_native_lab(fixture(memory=True, lab=True))
        with self.assertRaises(ValueError):
            require_entry_probe(fixture(display=True), 'memory')

    def test_display_probe_is_isolated_and_not_a_DXE_lab(self):
        require_entry_probe(fixture(display=True), 'display')
        for raw in [fixture(display=True,probe=True), fixture(display=True,mmu=True),
                    fixture(display=True,sd=True), fixture(probe=True), fixture(lab=True)]:
            with self.assertRaises(ValueError): require_entry_probe(raw, 'display')
        with self.assertRaises(ValueError): require_native_lab(fixture(display=True,lab=True))

    def test_full_integration_firmware_cannot_pass_short_probe_guard(self):
        with self.assertRaises(ValueError):
            require_entry_probe(fixture())
        self.assertFalse(require_entry_probe(fixture(probe=True))['uefi_execution_observed'])

    def test_handoff_and_mmu_probe_markers_are_not_interchangeable(self):
        require_entry_probe(fixture(mmu=True), 'mmu')
        for raw,phase in [(fixture(probe=True),'mmu'), (fixture(mmu=True),'handoff'),
                          (fixture(probe=True,mmu=True),'handoff'), (fixture(probe=True,mmu=True),'mmu'),
                          (fixture(),'mmu'), (fixture(mmu=True),'unknown')]:
            with self.assertRaises(ValueError): require_entry_probe(raw,phase)

    def test_dxe_lab_requires_its_bds_marker_and_rejects_sec_probes(self):
        self.assertFalse(require_native_lab(fixture(lab=True))['uefi_execution_observed'])
        for raw in [fixture(),fixture(probe=True,lab=True),fixture(mmu=True,lab=True)]:
            with self.assertRaises(ValueError): require_native_lab(raw)
        for phase in ['handoff','mmu']:
            with self.assertRaises(ValueError): require_entry_probe(fixture(lab=True),phase)

    def test_direct_entry_and_required_roles(self):
        result = inspect(fixture())
        self.assertTrue(result['direct_header_fv_sec_branch_verified'])
        self.assertEqual(len(result['files']), 7)
        self.assertFalse(result['uefi_execution_observed'])
        self.assertFalse(result['bootshim_used'])

    def test_exactly_one_deadline_is_extracted_from_bds(self):
        for marker, seconds in [(NATIVE_LAB_MARKER,90),(NATIVE_MEMORY_LAB_MARKER,1800)]:
            self.assertEqual(require_native_lab(fixture(lab=True,lab_marker=marker))['reset_request_after_seconds'],seconds)
        for marker in [NATIVE_LAB_MARKER+NATIVE_MEMORY_LAB_MARKER,NATIVE_MEMORY_LAB_MARKER*2,b'unknown']:
            with self.assertRaises(ValueError): require_native_lab(fixture(lab=True,lab_marker=marker))

    def test_acpi_profile_marker_excludes_storage_and_long_deadlines(self):
        marker = NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER
        self.assertTrue(require_native_lab(fixture(lab=True,lab_marker=marker))['acpi_profile_read_only_lab'])
        self.assertFalse(require_native_lab(fixture(lab=True))['acpi_profile_read_only_lab'])
        for raw in (fixture(lab=True,lab_marker=marker,sd=True),
                    fixture(lab=True,lab_marker=NATIVE_MEMORY_LAB_MARKER+ACPI_PROFILE_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker+ACPI_PROFILE_LAB_MARKER)):
            with self.assertRaises(ValueError): require_native_lab(raw)

    def test_acpi_installation_needs_profile_without_storage(self):
        marker=NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER+ACPI_INSTALL_LAB_MARKER
        r=require_native_lab(fixture(lab=True,lab_marker=marker))
        self.assertTrue(r['acpi_install_no_os_lab'])
        self.assertFalse(r['acpi_profile_read_only_lab'])
        for raw in (fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+ACPI_INSTALL_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker+ACPI_INSTALL_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker,sd=True)):
            with self.assertRaises(ValueError):require_native_lab(raw)

    def test_cpu_observation_is_separate_and_excludes_storage(self):
        marker=NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER+CPU_PROFILE_LAB_MARKER
        r=require_native_lab(fixture(lab=True,lab_marker=marker))
        self.assertTrue(r['cpu_profile_read_only_lab'])
        self.assertFalse(r['acpi_profile_read_only_lab'] or r['acpi_install_no_os_lab'])
        for raw in (fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+CPU_PROFILE_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker+CPU_PROFILE_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker+ACPI_INSTALL_LAB_MARKER),
                    fixture(lab=True,lab_marker=marker,sd=True)):
            with self.assertRaises(ValueError):require_native_lab(raw)

    def test_cpu_start_is_distinct_from_observation(self):
        marker = NATIVE_LAB_MARKER + ACPI_PROFILE_LAB_MARKER + CPU_START_LAB_MARKER
        report = require_native_lab(fixture(lab=True, lab_marker=marker))
        self.assertTrue(report['cpu_start_no_os_lab'])
        self.assertFalse(report['cpu_profile_read_only_lab'] or report['acpi_profile_read_only_lab'])
        for extra in (CPU_START_LAB_MARKER, CPU_PROFILE_LAB_MARKER, ACPI_INSTALL_LAB_MARKER):
            with self.assertRaises(ValueError):
                require_native_lab(fixture(lab=True, lab_marker=marker + extra))
        with self.assertRaises(ValueError):
            require_native_lab(fixture(lab=True, lab_marker=marker, sd=True))

    def test_combined_acpi_boot_requires_storage_and_long_deadline(self):
        marker=NATIVE_MEMORY_LAB_MARKER+SD_ACPI_BOOT_LAB_MARKER
        r=require_native_lab(fixture(lab=True,lab_marker=marker,sd=True))
        self.assertTrue(r['sd_acpi_boot_lab'])
        self.assertFalse(r['acpi_install_no_os_lab'] or r['cpu_profile_read_only_lab'] or r['acpi_profile_read_only_lab'])
        for raw in (fixture(lab=True,lab_marker=marker),
                    fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+SD_ACPI_BOOT_LAB_MARKER,sd=True),
                    fixture(lab=True,lab_marker=marker+SD_ACPI_BOOT_LAB_MARKER,sd=True),
                    fixture(lab=True,lab_marker=marker+ACPI_PROFILE_LAB_MARKER,sd=True),
                    fixture(lab=True,lab_marker=marker+CPU_PROFILE_LAB_MARKER,sd=True),
                    fixture(lab=True,lab_marker=marker+ACPI_INSTALL_LAB_MARKER,sd=True)):
            with self.assertRaises(ValueError):require_native_lab(raw)

    def test_lab_rejects_pcd_self_dependency_and_missing_bootstrap(self):
        circular = b'\x02' + UUID('13a3f0f6-264a-3ef0-f2e0-dec512342f34').bytes_le + b'\x08'
        for expression in (circular, b'\x07\x08', b'\x06', b'\x06\x08\x00', None):
            with self.subTest(expression=expression):
                with self.assertRaises(ValueError):
                    require_native_lab(fixture(lab=True, pcd_depex=expression))
        with self.assertRaises(ValueError):
            require_native_lab(fixture(lab=True, pcd_present=False))
        self.assertTrue(require_native_lab(fixture(lab=True))['pcd_bootstrap_unconditional_depex_verified'])

    def test_corrupt_header_checksum_file_bounds_and_sec_entry_are_rejected(self):
        original = fixture()
        reference = inspect(original)
        sec = next(item for item in reference['files'] if item.get('role') == 'original-sec')
        te = sec['sections'][0]['offset']
        for offset, data in ((0, b'\0' * 4), (FV_START + 56, b'\0'),
                             (sec['offset'] + 20, b'\xfe\xff\xff'),
                             (te + 8, struct.pack('<I', 0xffffffff))):
            with self.subTest(offset=offset):
                raw = original.copy()
                raw[offset:offset + len(data)] = data
                with self.assertRaises(ValueError):
                    inspect(raw)

    def test_truncated_container_rejected(self):
        with self.assertRaises(ValueError):
            inspect(fixture()[:-1])


if __name__ == '__main__':
    unittest.main()
