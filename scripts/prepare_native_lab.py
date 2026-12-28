#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Package the reviewed DXE/Shell laboratory FD privately; no phone operation.

Separate from the short SEC probes. The BDS timer is an unverified reset request,
not a guaranteed escape from an early exception or an interrupt failure.
"""
import argparse
import json
from pathlib import Path

from inspect_native_firmware import SWEEP_MODES, require_native_lab
from prepare_native_probe import digest, repack, source_hashes, validate_transport
from prepare_recovery_diagnostic import PARTITION_SIZE, STOCK_SHA256
from recovery_avb import add_footer
from recovery_image import AndroidV2


ISOLATED_MODES = ('sd_stream_read_only_lab', 'acpi_profile_read_only_lab', 'acpi_install_no_os_lab',
                  'cpu_profile_read_only_lab', 'cpu_start_no_os_lab', 'ram_page_no_os_lab')
EXCLUSIVE_MODES = (*ISOLATED_MODES, 'sd_acpi_boot_lab', *SWEEP_MODES, 'ram_handoff_lab')
PINNED_MODES = ('sd_linux_high_lab', 'sd_linux_rank_lab', 'sd_linux_prefix_lab',
                'sd_linux_edge_lab', 'sd_linux_slot_lab', 'sd_linux_audit_lab', 'sd_linux_grain_lab')
LAB_MODES = (*EXCLUSIVE_MODES, 'sd_stream_small_fat', 'sd_rate_lab', 'sd_pace_lab', 'sd_burst_lab',
             'display_handoff', 'sd_burst_receive_v2', 'sd_burst_dma_lab',
             'sd_winpe_lab', 'sd_winpe_opaque_lab', 'sd_windows_lab', 'sd_windows_port_lab',
             'sd_windows_touch_lab',
             'os_lk_ram_lab', 'sd_linux_ram_lab', 'sd_linux_tail_lab', *PINNED_MODES)


def require_lab_manifest(manifest, explicit_lab, direct_entry):
    if (not explicit_lab or not direct_entry or
            manifest.get('purpose') != 'native-dxe-shell-lab' or
            manifest.get('probe_only') is not False or
            manifest.get('reset_request_after_seconds') not in (90, 210, 300, 1800) or
            (bool(manifest.get('sd_burst_lab')) != (manifest['reset_request_after_seconds'] == 210)) or
            (manifest.get('sd_burst_lab') and not manifest.get('sd_pace_lab')) or
            (manifest.get('sd_burst_dma_lab') and not manifest.get('sd_burst_receive_v2')) or
            (manifest.get('sd_burst_receive_v2') and
             not (manifest.get('display_handoff') and manifest.get('sd_burst_lab'))) or
            (manifest.get('display_handoff') and any(manifest.get(mode) for mode in
                (*ISOLATED_MODES[1:], *SWEEP_MODES, 'ram_handoff_lab'))) or
            (any(manifest.get(mode) for mode in SWEEP_MODES) !=
             (manifest['reset_request_after_seconds'] == 300)) or
            manifest.get('kernel_transport') != 'gzip' or
            any(type(manifest.get(mode, False)) is not bool for mode in LAB_MODES) or
            (manifest.get('sd_windows_touch_lab') and not manifest.get('sd_windows_port_lab')) or
            (manifest.get('sd_windows_port_lab') and not manifest.get('sd_windows_lab')) or
            (manifest.get('sd_windows_lab') and not manifest.get('sd_winpe_opaque_lab')) or
            (manifest.get('sd_winpe_opaque_lab') and not manifest.get('sd_winpe_lab')) or
            (manifest.get('sd_winpe_lab') and
             not (manifest.get('display_handoff') and manifest.get('os_lk_ram_lab') and
                  manifest.get('sd_acpi_boot_lab') and not manifest.get('sd_linux_ram_lab'))) or
            (manifest.get('sd_pace_lab') and not manifest.get('sd_rate_lab')) or
            (manifest.get('sd_rate_lab') and not manifest.get('sd_stream_small_fat')) or
            (manifest.get('sd_stream_small_fat') and not manifest.get('sd_stream_read_only_lab')) or
            sum(bool(manifest.get(mode)) for mode in EXCLUSIVE_MODES) > 1 or
            (any(manifest.get(mode) for mode in ISOLATED_MODES) and
             manifest['reset_request_after_seconds'] != (210 if manifest.get('sd_burst_lab') else 90)) or
            sum(bool(manifest.get(mode)) for mode in PINNED_MODES) > 1 or
            (any(manifest.get(mode) for mode in PINNED_MODES) and not manifest.get('sd_linux_tail_lab')) or
            (manifest.get('sd_linux_tail_lab') and not manifest.get('sd_linux_ram_lab')) or
            (manifest.get('sd_linux_ram_lab') and
             not (manifest.get('sd_acpi_boot_lab') and manifest.get('os_lk_ram_lab'))) or
            (manifest.get('ram_handoff_lab') and
             (not manifest.get('os_lk_ram_lab') or manifest['reset_request_after_seconds'] != 90)) or
            ((manifest.get('sd_acpi_boot_lab') or
              (manifest.get('os_lk_ram_lab') and not manifest.get('ram_handoff_lab'))) and
             manifest['reset_request_after_seconds'] != 1800) or
            manifest.get('bootshim_used') is not False):
        raise ValueError('Expected an explicit reviewed DXE/Shell laboratory image')


def validate_candidate(stock, candidate, manifest):
    require_lab_manifest(manifest, True, True)
    def validate_deadline(fd):
        report = require_native_lab(fd)
        if report['reset_request_after_seconds'] != manifest['reset_request_after_seconds']:
            raise ValueError('Laboratory deadline differs between the BDS executable and manifest')
        for mode in LAB_MODES:
            if report[mode] != manifest.get(mode, False):
                raise ValueError(f'{mode} differs between the firmware and manifest')
    validate_transport(stock, candidate, manifest, validate_deadline)


def prepare(stock_path, fd_path, output, avbtool):
    repo = Path(__file__).resolve().parents[1]
    if output.exists() or output.resolve().is_relative_to(repo):
        raise ValueError('Choose a fresh private directory outside the public repository')
    stock, fd = stock_path.read_bytes(), fd_path.read_bytes()
    if len(stock) != PARTITION_SIZE or digest(stock) != STOCK_SHA256:
        raise ValueError('Original recovery backup mismatch')
    inspected = require_native_lab(fd)
    output.mkdir(parents=True)
    image = output/'recovery.img'
    image.write_bytes(repack(stock, fd))
    retained = add_footer(image, stock, avbtool, PARTITION_SIZE)
    candidate = image.read_bytes()
    manifest = {
        'schema_version': 1, 'purpose': 'native-dxe-shell-lab', 'probe_only': False,
        'stock_sha256': STOCK_SHA256, 'candidate_sha256': digest(candidate),
        'native_fd_sha256': inspected['fd_sha256'], 'kernel_transport': 'gzip',
        'compressed_kernel_sha256': digest(AndroidV2(candidate).components['kernel']),
        'reset_request_after_seconds': inspected['reset_request_after_seconds'], 'reset_return_path_verified': False,
        'reset_timer_execution_verified_on_phone': False,
        **{mode: inspected[mode] for mode in LAB_MODES},
        'bootshim_used': False, 'linux_kernel_retained': False,
        'oem_ramdisk_retained': False, 'ramdisk_paths': [],
        'avb_algorithm': 'NONE', 'oem_signature_valid': False,
        'stock_avb_properties_preserved': retained,
        'source_sha256': source_hashes(repo),
        'phone_operations_performed': False, 'physical_execution_verified': False,
    }
    validate_candidate(stock, candidate, manifest)
    (output/'build.json').write_text(json.dumps(manifest, indent=2)+'\n',
                                     encoding='utf-8', newline='\n')
    print('DXE/Shell lab packaged privately and checked; no phone operation performed.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stock-recovery', type=Path, required=True)
    parser.add_argument('--native-lab-fd', type=Path, required=True)
    parser.add_argument('--private-output-dir', type=Path, required=True)
    parser.add_argument('--avbtool', type=Path, required=True)
    args = parser.parse_args()
    prepare(args.stock_recovery, args.native_lab_fd, args.private_output_dir, args.avbtool)


if __name__ == '__main__':
    main()
