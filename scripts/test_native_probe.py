# SPDX-License-Identifier: BSD-2-Clause
import gzip
import hashlib
import struct
import unittest
from unittest.mock import patch

from prepare_native_probe import FD_SIZE, inflate_native_kernel, probe_ramdisk, repack
from recovery_image import AndroidV2, align, parse_newc
from recovery_diagnostic_session import require_native_probe, require_minimal_readout
from prepare_native_lab import require_lab_manifest, validate_candidate as validate_lab
from inspect_native_firmware import RAM_TAIL_SEC_MARKER, RAM_TAIL_BDS_MARKER
from test_native_firmware import linux_tail_fixture
from test_native_firmware import fixture as lab_fixture, NATIVE_MEMORY_LAB_MARKER, NATIVE_LAB_MARKER, ACPI_PROFILE_LAB_MARKER, ACPI_INSTALL_LAB_MARKER, CPU_PROFILE_LAB_MARKER, SD_ACPI_BOOT_LAB_MARKER


def stock_fixture():
    raw = bytearray(2048)
    raw[:8] = b'ANDROID!'
    for offset, value in [(36,2048),(40,2),(1644,1660)]:
        struct.pack_into('<I',raw,offset,value)
    for name,field,data in [('kernel',8,b'old-kernel'),('ramdisk',16,b'old-oem-ramdisk'),
                            ('second',24,b'second'),('recovery_dtbo',1632,b'dtbo'),('dtb',1648,b'dtb')]:
        struct.pack_into('<I',raw,field,len(data))
        if name=='recovery_dtbo':struct.pack_into('<Q',raw,1636,len(raw))
        raw.extend(data)
        raw.extend(bytes(align(len(raw),2048)-len(raw)))
    return bytes(raw)


class NativeProbeTests(unittest.TestCase):
    def test_linux_tail_manifest_requires_complete_linux_profile_and_opt_in(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                        os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True)
        for changes in (dict(sd_linux_tail_lab=1), dict(sd_linux_ram_lab=False), dict(sd_acpi_boot_lab=False),
                        dict(os_lk_ram_lab=False), dict(ram_tail_no_os_lab=True), dict(reset_request_after_seconds=300)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_lab_manifest(manifest | changes, True, True)
        raw = linux_tail_fixture()
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            with self.assertRaises(ValueError):
                validate_lab(b'', b'', dict(manifest, sd_linux_tail_lab=False))
            with self.assertRaises(ValueError):
                validate_lab(b'', b'', dict(manifest, sd_linux_high_lab=True))
        high = linux_tail_fixture(high=True)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(high)):
            validate_lab(b'', b'', dict(manifest, sd_linux_high_lab=True))
            for bad in (manifest, dict(manifest, sd_linux_high_lab=1),
                        dict(manifest, sd_linux_high_lab=True, sd_linux_tail_lab=False)):
                with self.assertRaises(ValueError):
                    validate_lab(b'', b'', bad)

    def test_only_audit_manifest_matches_audit_image(self):
        base = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                    bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                    os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True)
        audit = dict(base, sd_linux_audit_lab=True)
        slot = dict(base, sd_linux_slot_lab=True)
        for raw, expected, other in ((linux_tail_fixture(audit=True), audit, slot),
                                     (linux_tail_fixture(slot=True), slot, audit)):
            with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
                validate_lab(b'', b'', expected)
                for bad in (base, other, audit | slot, dict(audit, sd_linux_audit_lab=1),
                            dict(audit, sd_linux_tail_lab=False), dict(audit, reset_request_after_seconds=90)):
                    with self.subTest(bad=bad), self.assertRaises(ValueError):
                        validate_lab(b'', b'', bad)

    def test_slot_manifest_does_not_accept_a_different_recovery(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                        os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True, sd_linux_slot_lab=True)
        raw = linux_tail_fixture(slot=True)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            for key, value in (('sd_linux_slot_lab', False), ('sd_linux_slot_lab', 1),
                               ('sd_linux_tail_lab', False), ('sd_linux_rank_lab', True),
                               ('sd_linux_high_lab', True), ('sd_linux_edge_lab', True), ('sd_linux_prefix_lab', True)):
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest | {key: value})
            for raw in (linux_tail_fixture(), linux_tail_fixture(edge=True), linux_tail_fixture(high=True),
                        linux_tail_fixture(rank=True), linux_tail_fixture(prefix=True)):
                with self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest)

    def test_edge_manifest_does_not_accept_a_different_recovery(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                        os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True, sd_linux_edge_lab=True)
        raw = linux_tail_fixture(edge=True)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            for key, value in (('sd_linux_edge_lab', False), ('sd_linux_edge_lab', 1),
                               ('sd_linux_tail_lab', False), ('sd_linux_rank_lab', True),
                               ('sd_linux_high_lab', True), ('sd_linux_prefix_lab', True)):
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest | {key: value})
            for raw in (linux_tail_fixture(), linux_tail_fixture(high=True),
                        linux_tail_fixture(rank=True), linux_tail_fixture(prefix=True)):
                with self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest)

    def test_prefix_manifest_requires_only_the_prefix_profile(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                        os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True,
                        sd_linux_high_lab=False, sd_linux_rank_lab=False, sd_linux_prefix_lab=True)
        raw = linux_tail_fixture(prefix=True)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            for key, value in (('sd_linux_prefix_lab', False), ('sd_linux_prefix_lab', 1),
                               ('sd_linux_tail_lab', False), ('sd_linux_rank_lab', True),
                               ('sd_linux_high_lab', True), ('reset_request_after_seconds', 300)):
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest | {key: value})
            for raw in (linux_tail_fixture(), linux_tail_fixture(high=True), linux_tail_fixture(rank=True)):
                with self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest)

    def test_rank_manifest_requires_its_own_profile_and_binding(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, reset_request_after_seconds=1800, sd_acpi_boot_lab=True,
                        os_lk_ram_lab=True, sd_linux_ram_lab=True, sd_linux_tail_lab=True,
                        sd_linux_high_lab=False, sd_linux_rank_lab=True)
        raw = linux_tail_fixture(rank=True)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            for key, value in (('sd_linux_rank_lab', False), ('sd_linux_rank_lab', 1),
                               ('sd_linux_tail_lab', False), ('sd_linux_high_lab', True)):
                with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest | {key: value})
        for high in (True, False):
            raw = linux_tail_fixture(high=high)
            with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
                with self.assertRaises(ValueError):
                    validate_lab(b'', b'', manifest)

    def test_only_kernel_ramdisk_sizes_id_and_dtbo_offset_change(self):
        stock = stock_fixture()
        fd = (b'native-fd' * 1024).ljust(FD_SIZE, b'\xff')
        output = repack(stock,fd)
        original, changed = AndroidV2(stock), AndroidV2(output)
        self.assertEqual(inflate_native_kernel(changed.components['kernel']),fd)
        self.assertEqual(changed.components['kernel'],gzip.compress(fd,compresslevel=9,mtime=0))
        self.assertEqual(struct.unpack_from('<I',output,8)[0],len(changed.components['kernel']))
        self.assertEqual(changed.components['ramdisk'],probe_ramdisk())
        for name in ['second','recovery_dtbo','dtb']:
            self.assertEqual(original.components[name],changed.components[name])
        old_header,new_header=bytearray(original.header),bytearray(changed.header)
        for start,end in [(8,12),(16,20),(576,608),(1636,1644)]:
            old_header[start:end]=new_header[start:end]=bytes(end-start)
        self.assertEqual(old_header,new_header)
        digest=hashlib.sha1()
        for name in ['kernel','ramdisk','second','recovery_dtbo','dtb']:
            data=changed.components[name]
            digest.update(data);digest.update(struct.pack('<I',len(data)))
        self.assertEqual(output[576:608],digest.digest()+bytes(12))

    def test_empty_archive_contains_no_oem_program(self):
        self.assertEqual(parse_newc(gzip.decompress(probe_ramdisk())),[])

    def test_gzip_transport_rejects_raw_truncated_corrupt_or_trailing_data(self):
        packed = gzip.compress(bytes(FD_SIZE), mtime=0)
        corrupt = packed[:-8] + bytes([packed[-8] ^ 1]) + packed[-7:]
        for kernel in [bytes(FD_SIZE), packed[:-1], corrupt, packed+b'\0',
                       packed+gzip.compress(b'extra',mtime=0)]:
            with self.subTest(size=len(kernel)):
                with self.assertRaises(ValueError):inflate_native_kernel(kernel)

    def test_native_gzip_has_exact_decompressed_size_and_a_bounded_output(self):
        for size in [FD_SIZE-1,FD_SIZE+1,FD_SIZE*2]:
            with self.subTest(size=size):
                with self.assertRaises(ValueError):
                    inflate_native_kernel(gzip.compress(bytes(size),mtime=0))

    def test_native_and_linux_execution_guards_remain_separate(self):
        manifest={'purpose':'native-sec-entry-probe','probe_only':True,'reset_request_after_seconds':10,'probe_stage':'handoff'}
        require_native_probe(manifest,True,True)
        require_native_probe(dict(manifest,probe_stage='mmu'),True,True)
        require_native_probe(dict(manifest,probe_stage='display'),True,True)
        isolated = dict(manifest, probe_stage='isolation', reset_request_after_seconds=60)
        require_native_probe(isolated, True, True)
        spm = dict(isolated, probe_stage='spm')
        require_native_probe(spm, True, True)
        for explicit, direct, seconds in [(False, True, 60), (True, False, 60), (True, True, 10)]:
            with self.assertRaises(ValueError):
                require_native_probe(dict(spm, reset_request_after_seconds=seconds), explicit, direct)
        for invalid in [dict(isolated, reset_request_after_seconds=10), dict(isolated, probe_stage='memory')]:
            with self.assertRaises(ValueError):
                require_native_probe(invalid, True, True)
        for explicit,direct in [(False,True),(True,False),(False,False)]:
            with self.assertRaises(ValueError):require_native_probe(manifest,explicit,direct)
        for altered in [dict(manifest,probe_only=False),dict(manifest,reset_request_after_seconds=90),
                        dict(manifest,probe_stage='dxe'),dict(manifest,probe_stage=None),
                        {'purpose':'minimal-linux-readout'}]:
            with self.assertRaises(ValueError):require_native_probe(altered,True,True)
        with self.assertRaises(ValueError):require_minimal_readout(manifest,True,True)

    def test_dxe_shell_lab_requires_a_separate_explicit_mode(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':90,
                  'kernel_transport':'gzip','bootshim_used':False}
        require_lab_manifest(manifest,True,True)
        require_lab_manifest(dict(manifest,reset_request_after_seconds=1800),True,True)
        for explicit,direct in [(False,True),(True,False),(False,False)]:
            with self.assertRaises(ValueError):require_lab_manifest(manifest,explicit,direct)
        for changed in [dict(manifest,probe_only=True),dict(manifest,reset_request_after_seconds=10),
                        dict(manifest,kernel_transport='raw'),dict(manifest,bootshim_used=True)]:
            with self.assertRaises(ValueError):require_lab_manifest(changed,True,True)
        with self.assertRaises(ValueError):require_native_probe(manifest,True,True)
        with self.assertRaises(ValueError):require_minimal_readout(manifest,True,True)

    def test_sweep_manifest_is_exclusive_and_tied_to_deadline(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, ram_sweep_no_os_lab=True, reset_request_after_seconds=300)
        require_lab_manifest(manifest, True, True)
        gaps = dict(manifest, ram_sweep_no_os_lab=False, ram_gap_no_os_lab=True)
        require_lab_manifest(gaps, True, True)
        for invalid in (dict(gaps, ram_sweep_no_os_lab=True), dict(gaps, reset_request_after_seconds=90)):
            with self.assertRaises(ValueError):
                require_lab_manifest(invalid, True, True)
        for change in [dict(ram_sweep_no_os_lab=False), dict(ram_sweep_no_os_lab=1),
                       dict(reset_request_after_seconds=90), dict(ram_page_no_os_lab=True)]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                require_lab_manifest(dict(manifest, **change), True, True)

    def test_tail_manifest_cannot_be_swapped_with_another_300_second_sweep(self):
        manifest = dict(purpose='native-dxe-shell-lab', probe_only=False, kernel_transport='gzip',
                        bootshim_used=False, ram_tail_no_os_lab=True, reset_request_after_seconds=300)
        require_lab_manifest(manifest, True, True)
        for changes in (dict(ram_tail_no_os_lab=1), dict(ram_sweep_no_os_lab=True), dict(ram_gap_no_os_lab=True),
                        dict(reset_request_after_seconds=1800), dict(reset_request_after_seconds=90),
                        dict(os_lk_ram_lab=True), dict(sd_acpi_boot_lab=True), dict(sd_linux_ram_lab=True)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                require_lab_manifest(manifest | changes, True, True)
        raw = lab_fixture(lab=True, ram_sec=RAM_TAIL_SEC_MARKER, lab_marker=RAM_TAIL_BDS_MARKER)
        with patch('prepare_native_lab.validate_transport', side_effect=lambda s, c, m, v: v(raw)):
            validate_lab(b'', b'', manifest)
            for other in ('ram_gap_no_os_lab', 'ram_sweep_no_os_lab'):
                swapped = dict(manifest, ram_tail_no_os_lab=False, **{other: True})
                with self.subTest(other=other), self.assertRaises(ValueError):
                    validate_lab(b'', b'', swapped)

    def test_lab_manifest_deadline_must_match_the_executable(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':90,
                  'kernel_transport':'gzip','bootshim_used':False}
        raw=lab_fixture(lab=True,lab_marker=NATIVE_MEMORY_LAB_MARKER)
        def transport(stock,candidate,declared,validator):
            validator(raw)
        with patch('prepare_native_lab.validate_transport',side_effect=transport):
            with self.assertRaises(ValueError):validate_lab(b'',b'',manifest)
            validate_lab(b'',b'',dict(manifest,reset_request_after_seconds=1800))

    def test_acpi_profile_mode_must_match_the_executable(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':90,
                  'kernel_transport':'gzip','bootshim_used':False,'acpi_profile_read_only_lab':True}
        require_lab_manifest(manifest,True,True)
        for changed in (dict(manifest,reset_request_after_seconds=1800),dict(manifest,acpi_profile_read_only_lab=1)):
            with self.assertRaises(ValueError):require_lab_manifest(changed,True,True)
        raw=lab_fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER)
        with patch('prepare_native_lab.validate_transport',side_effect=lambda s,c,m,v:v(raw)):
            validate_lab(b'',b'',manifest)
            with self.assertRaises(ValueError):validate_lab(b'',b'',dict(manifest,acpi_profile_read_only_lab=False))

    def test_acpi_install_mode_is_explicit_and_separate(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':90,
                  'kernel_transport':'gzip','bootshim_used':False,'acpi_install_no_os_lab':True}
        require_lab_manifest(manifest,True,True)
        for change in (dict(acpi_profile_read_only_lab=True),dict(reset_request_after_seconds=1800),
                       dict(acpi_install_no_os_lab=1)):
            with self.assertRaises(ValueError):require_lab_manifest(dict(manifest,**change),True,True)
        raw=lab_fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER+ACPI_INSTALL_LAB_MARKER)
        with patch('prepare_native_lab.validate_transport',side_effect=lambda s,c,m,v:v(raw)):
            validate_lab(b'',b'',manifest)
            with self.assertRaises(ValueError):validate_lab(b'',b'',dict(manifest,acpi_install_no_os_lab=False))

    def test_cpu_mode_is_explicit_and_separate(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':90,
                  'kernel_transport':'gzip','bootshim_used':False,'cpu_profile_read_only_lab':True}
        require_lab_manifest(manifest,True,True)
        for change in (dict(acpi_profile_read_only_lab=True),dict(acpi_install_no_os_lab=True),
                       dict(reset_request_after_seconds=1800),dict(cpu_profile_read_only_lab=1)):
            with self.assertRaises(ValueError):require_lab_manifest(dict(manifest,**change),True,True)
        raw=lab_fixture(lab=True,lab_marker=NATIVE_LAB_MARKER+ACPI_PROFILE_LAB_MARKER+CPU_PROFILE_LAB_MARKER)
        with patch('prepare_native_lab.validate_transport',side_effect=lambda s,c,m,v:v(raw)):
            validate_lab(b'',b'',manifest)
            with self.assertRaises(ValueError):validate_lab(b'',b'',dict(manifest,cpu_profile_read_only_lab=False))


    def test_acpi_sd_boot_manifest_is_explicit_and_separate(self):
        manifest={'purpose':'native-dxe-shell-lab','probe_only':False,'reset_request_after_seconds':1800,
                  'kernel_transport':'gzip','bootshim_used':False,'sd_acpi_boot_lab':True}
        require_lab_manifest(manifest,True,True)
        require_lab_manifest(dict(manifest, os_lk_ram_lab=True), True, True)
        for change in (dict(acpi_profile_read_only_lab=True),dict(acpi_install_no_os_lab=True),
                       dict(cpu_profile_read_only_lab=True),dict(reset_request_after_seconds=90),
                       dict(sd_acpi_boot_lab=1), dict(os_lk_ram_lab=1)):
            with self.assertRaises(ValueError):require_lab_manifest(dict(manifest,**change),True,True)
        raw=lab_fixture(lab=True,lab_marker=NATIVE_MEMORY_LAB_MARKER+SD_ACPI_BOOT_LAB_MARKER,sd=True)
        with patch('prepare_native_lab.validate_transport',side_effect=lambda s,c,m,v:v(raw)):
            validate_lab(b'',b'',manifest)
            with self.assertRaises(ValueError):validate_lab(b'',b'',dict(manifest,sd_acpi_boot_lab=False))
            with self.assertRaises(ValueError):validate_lab(b'',b'',dict(manifest,os_lk_ram_lab=True))


if __name__=='__main__':unittest.main()
