#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Build only. No recovery packaging, ADB, Fastboot, device writes or publication.
set -euo pipefail
root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
edk2="$(cd -- "${EDK2_SOURCE:?Set EDK2_SOURCE to reviewed EDK2 sources}" && pwd)"
mkdir -p "$root/.build/native"
log="$root/.build/native/build.log"
cpus="$(getconf _NPROCESSORS_ONLN)"
default_modules=$((cpus < 8 ? cpus : 8))
modules="${NATIVE_MODULE_JOBS:-$default_modules}"
if [[ ! "$modules" =~ ^[1-9][0-9]{0,3}$ ]] || ((modules > cpus)); then
  printf '%s\n' 'NATIVE_MODULE_JOBS must be a positive integer no greater than the available CPUs' >&2
  exit 1
fi
default_objects=$((cpus / modules))
((default_objects <= 4)) || default_objects=4
objects="${NATIVE_OBJECT_JOBS:-$default_objects}"
if [[ ! "$objects" =~ ^[1-9][0-9]{0,3}$ ]] || ((objects > cpus || modules * objects > cpus)); then
  printf '%s\n' 'NATIVE_MODULE_JOBS times NATIVE_OBJECT_JOBS must not exceed the available CPUs' >&2
  exit 1
fi
# EDK2 schedules independent modules; GNU make parallelizes their object files.
# Scope this budget to the build instead of changing global host configuration.
export MAKEFLAGS="-j$objects"
extra=()
case "${NATIVE_ENTRY_PROBE:-0}:${NATIVE_MMU_PROBE:-0}" in
  0:0) mode=integration ;;
  1:0) mode=entry-probe; extra=(-D OPPO_ENTRY_PROBE=TRUE) ;;
  0:1) mode=mmu-probe; extra=(-D OPPO_MMU_PROBE=TRUE) ;;
  *) printf '%s\n' 'Select at most one probe; NATIVE_ENTRY_PROBE and NATIVE_MMU_PROBE must be 0 or 1' >&2; exit 1 ;;
esac
case "${NATIVE_DISPLAY_PROBE:-0}:$mode" in
  0:*) ;;
  1:integration) mode=display-probe; extra=(-D OPPO_DISPLAY_PROBE=TRUE) ;;
  *) printf '%s\n' 'Display observation must be isolated from SEC entry/MMU probes and use a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LK_MEMORY_PROBE:-0}:$mode" in
  0:*) ;;
  1:integration) mode=lk-memory-probe; extra=(-D OPPO_LK_MEMORY_PROBE=TRUE) ;;
  *) echo 'LK memory inventory requires an isolated SEC build' >&2; exit 1 ;;
esac
case "${NATIVE_ISOLATION_PROBE:-0}:$mode" in
  0:*) ;;
  1:lk-memory-probe) mode=lk-isolation-probe; extra+=(-D OPPO_ISOLATION_PROBE=TRUE) ;;
  *) echo 'Read-only isolation observation requires only the LK memory probe' >&2; exit 1 ;;
esac
case "${NATIVE_SPM_PROBE:-0}:$mode" in
  0:*) ;;
  1:lk-memory-probe) mode=lk-spm-probe; extra+=(-D OPPO_ISOLATION_PROBE=TRUE -D OPPO_SPM_PROBE=TRUE) ;;
  *) echo 'SPM observation requires only the LK memory probe' >&2; exit 1 ;;
esac
case "${NATIVE_RAM_PAGE_LAB:-0}:${NATIVE_RAM_SWEEP_LAB:-0}:$mode" in
  0:0:*) ;;
  0:3:integration) mode=ram-tail-lab; extra=(-D OPPO_RAM_PAGE_LAB=TRUE -D OPPO_RAM_SWEEP_LAB=TRUE -D OPPO_RAM_TAIL_LAB=TRUE) ;;
  0:2:integration) mode=ram-gap-lab; extra=(-D OPPO_RAM_PAGE_LAB=TRUE -D OPPO_RAM_SWEEP_LAB=TRUE -D OPPO_RAM_GAP_LAB=TRUE) ;;
  0:1:integration) mode=ram-sweep-lab; extra=(-D OPPO_RAM_PAGE_LAB=TRUE -D OPPO_RAM_SWEEP_LAB=TRUE) ;;
  1:0:integration) mode=ram-page-lab; extra=(-D OPPO_RAM_PAGE_LAB=TRUE) ;;
  *) echo 'RAM page lab requires an isolated firmware build' >&2; exit 1 ;;
esac
case "${NATIVE_SD_READ_LAB:-0}:${NATIVE_SD_BOOT_LAB:-0}:$mode" in
  0:0:*) ;;
  1:0:integration) mode=sd-read-lab; extra=(-D OPPO_SD_READ_LAB=TRUE) ;;
  0:1:integration|1:1:integration)
    mode=sd-boot-lab; extra=(-D OPPO_SD_READ_LAB=TRUE -D OPPO_SD_BOOT_LAB=TRUE) ;;
  *) printf '%s\n' 'SD lab flags must be 0 or 1 and cannot combine with SEC probes' >&2; exit 1 ;;
esac
case "${NATIVE_SD_POWER_LAB:-0}:$mode" in
  0:*) ;;
  1:integration) mode=sd-power-lab; extra=(-D OPPO_SD_READ_LAB=TRUE -D OPPO_SD_POWER_LAB=TRUE) ;;
  1:sd-read-lab) mode=sd-power-lab; extra+=(-D OPPO_SD_POWER_LAB=TRUE) ;;
  1:sd-boot-lab) extra+=(-D OPPO_SD_POWER_LAB=TRUE) ;;
  *) printf '%s\n' 'SD power lab must be 0 or 1 and cannot combine with SEC probes' >&2; exit 1 ;;
esac
case "${NATIVE_EXTRA_MEMORY_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-boot-lab) extra+=(-D OPPO_EXTRA_MEMORY_LAB=TRUE) ;;
  *) printf '%s\n' 'Extra memory lab requires SD boot lab and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_SD_FAST_READ_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-read-lab|1:sd-power-lab|1:sd-boot-lab) extra+=(-D OPPO_SD_FAST_READ_LAB=TRUE) ;;
  *) printf '%s\n' 'Fast SD reading requires an SD lab and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_ACPI_PROFILE_LAB:-0}:$mode" in
  0:*) ;;
  1:integration) mode=acpi-profile-lab; extra=(-D OPPO_ACPI_PROFILE_LAB=TRUE) ;;
  *) printf '%s\n' 'ACPI profile lab must be 0 or 1 and cannot combine with SD or SEC probes' >&2; exit 1 ;;
esac
case "${NATIVE_ACPI_INSTALL_LAB:-0}:$mode" in
  0:*) ;;
  1:acpi-profile-lab) mode=acpi-install-lab; extra+=(-D OPPO_ACPI_INSTALL_LAB=TRUE) ;;
  *) printf '%s\n' 'ACPI installation requires the isolated ACPI profile lab and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_CPU_PROFILE_LAB:-0}:$mode" in
  0:*) ;;
  1:acpi-profile-lab) mode=cpu-profile-lab; extra+=(-D OPPO_CPU_PROFILE_LAB=TRUE) ;;
  *) printf '%s\n' 'CPU observation requires the isolated ACPI profile lab and cannot install tables' >&2; exit 1 ;;
esac
case "${NATIVE_SD_ACPI_BOOT_LAB:-0}:$mode:${NATIVE_EXTRA_MEMORY_LAB:-0}:${NATIVE_SD_FAST_READ_LAB:-0}:${NATIVE_SD_POWER_LAB:-0}" in
  0:*) ;;
  1:sd-boot-lab:1:1:1) mode=sd-acpi-boot-lab; extra+=(-D OPPO_SD_ACPI_BOOT_LAB=TRUE) ;;
  *) printf '%s\n' 'ACPI SD boot requires the SD boot, power, fast and extra memory labs without isolated ACPI/CPU modes' >&2; exit 1 ;;
esac
case "${NATIVE_CPU_START_LAB:-0}:$mode" in
  0:*) ;;
  1:cpu-profile-lab) mode=cpu-start-lab; extra+=(-D OPPO_CPU_START_LAB=TRUE) ;;
  *) echo 'CPU start requires the isolated CPU/ACPI profile lab' >&2; exit 1 ;;
esac
case "${NATIVE_OS_RAM_LAB:-0}:$mode:${NATIVE_EXTRA_MEMORY_LAB:-0}" in
  0:*) ;;
  1:sd-boot-lab:1|1:sd-acpi-boot-lab:1)
    mode="${mode%-lab}-os-ram-lab"; extra+=(-D OPPO_OS_RAM_LAB=TRUE) ;;
  *) echo 'OS RAM requires an SD boot build with additional memory enabled' >&2; exit 1 ;;
esac
case "${NATIVE_RAM_HANDOFF_LAB:-0}:$mode" in
  0:*) ;;
  1:integration) mode=ram-handoff-lab; extra=(-D OPPO_OS_RAM_LAB=TRUE -D OPPO_RAM_HANDOFF_LAB=TRUE) ;;
  *) echo 'RAM handoff requires the isolated firmware-volume profile' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_RAM_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-acpi-boot-os-ram-lab) mode=sd-linux-ram-lab; extra+=(-D OPPO_LINUX_RAM_LAB=TRUE) ;;
  *) echo 'Linux RAM measurement requires the ACPI SD boot and LK OS memory profiles' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_TAIL_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-ram-lab) mode=sd-linux-tail-lab; extra+=(-D OPPO_LINUX_TAIL_LAB=TRUE) ;;
  *) echo 'Linux tail measurement requires the Linux RAM lab and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_HIGH_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-tail-lab) mode=sd-linux-high-lab; extra+=(-D OPPO_LINUX_HIGH_LAB=TRUE) ;;
  *) echo 'The high RAM test requires the Linux tails profile and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_RANK_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-high-lab) mode=sd-linux-rank-lab; extra+=(-D OPPO_LINUX_RANK_LAB=TRUE) ;;
  *) echo 'The rank RAM test requires the high profile and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_PREFIX_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-rank-lab) mode=sd-linux-prefix-lab; extra+=(-D OPPO_LINUX_PREFIX_LAB=TRUE) ;;
  *) echo 'The prefix RAM test requires the rank profile and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_EDGE_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-rank-lab) mode=sd-linux-edge-lab; extra+=(-D OPPO_LINUX_EDGE_LAB=TRUE) ;;
  *) echo 'The edge RAM test requires the rank profile without the prefix lab and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_SLOT_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-edge-lab) mode=sd-linux-slot-lab; extra+=(-D OPPO_LINUX_SLOT_LAB=TRUE) ;;
  *) echo 'The kernel slot requires the Linux edge profile and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_AUDIT_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-slot-lab) mode=sd-linux-audit-lab; extra+=(-D OPPO_LINUX_AUDIT_LAB=TRUE) ;;
  *) echo 'The RAM audit requires the Linux SLOT profile and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_LINUX_GRAIN_LAB:-0}:$mode" in
  0:*) ;;
  1:sd-linux-slot-lab) mode=sd-linux-grain-lab; extra+=(-D OPPO_LINUX_GRAIN_LAB=TRUE) ;;
  *) echo 'GRAIN requires the SLOT profile without AUDIT and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${NATIVE_SD_STREAM_LAB:-0}:$mode:${NATIVE_SD_FAST_READ_LAB:-0}" in
  0:*) ;;
  1:sd-power-lab:1) mode=sd-stream-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE) ;;
  2:sd-power-lab:1) mode=sd-stream-fat-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE -D OPPO_SD_SMALL_FAT=TRUE) ;;
  3:sd-power-lab:1) mode=sd-rate-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE -D OPPO_SD_SMALL_FAT=TRUE -D OPPO_SD_RATE_LAB=TRUE) ;;
  4:sd-power-lab:1) mode=sd-pace-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE -D OPPO_SD_SMALL_FAT=TRUE -D OPPO_SD_RATE_LAB=TRUE -D OPPO_SD_PACE_LAB=TRUE) ;;
  5:sd-power-lab:1) mode=sd-burst-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE -D OPPO_SD_SMALL_FAT=TRUE -D OPPO_SD_RATE_LAB=TRUE -D OPPO_SD_PACE_LAB=TRUE -D OPPO_SD_BURST_LAB=TRUE) ;;
  6:sd-power-lab:1) mode=sd-dma-lab; extra+=(-D OPPO_SD_STREAM_LAB=TRUE -D OPPO_SD_SMALL_FAT=TRUE -D OPPO_SD_RATE_LAB=TRUE -D OPPO_SD_PACE_LAB=TRUE -D OPPO_SD_BURST_LAB=TRUE -D OPPO_SD_DMA_LAB=TRUE) ;;
  *) echo 'SD stream requires the power and fast-read labs without boot or extra RAM' >&2; exit 1 ;;
esac
case "${NATIVE_WINDOWS_LAB:-0}:${NATIVE_WINPE_LAB:-0}" in
  0:*) ;;
  [123]:0) NATIVE_WINPE_LAB=2 ;;
  *) echo 'Select exactly one Windows lab' >&2; exit 1 ;;
esac
case "${NATIVE_WINPE_LAB:-0}:$mode" in
  0:*) ;;
  [12]:sd-acpi-boot-os-ram-lab)
    mode=sd-winpe-lab
    if [[ $NATIVE_WINPE_LAB == 2 ]]; then
      mode=sd-winpe-opaque-lab
      extra+=(-D OPPO_WINPE_OPAQUE=TRUE)
      if [[ ${NATIVE_WINDOWS_LAB:-0} != 0 ]]; then
        mode=sd-windows-lab
        extra+=(-D OPPO_WINDOWS_LAB=TRUE)
        if [[ $NATIVE_WINDOWS_LAB == [23] ]]; then
          mode=sd-windows-port-lab
          extra+=(-D OPPO_WINDOWS_PORT_LAB=TRUE)
          if [[ $NATIVE_WINDOWS_LAB == 3 ]]; then
            mode=sd-windows-touch-lab
            extra+=(-D OPPO_WINDOWS_TOUCH_LAB=TRUE)
          fi
        fi
      fi
    fi
    # Preserve the reviewed GRAIN exclusions, power and DMA tests, but
    # select a Microsoft loader from the chosen read-only boot volume.
    extra+=(-D OPPO_WINPE_LAB=TRUE -D OPPO_LINUX_TAIL_LAB=TRUE
      -D OPPO_LINUX_HIGH_LAB=TRUE -D OPPO_LINUX_RANK_LAB=TRUE -D OPPO_LINUX_EDGE_LAB=TRUE
      -D OPPO_LINUX_SLOT_LAB=TRUE -D OPPO_LINUX_GRAIN_LAB=TRUE -D OPPO_SD_STREAM_LAB=TRUE
      -D OPPO_SD_SMALL_FAT=TRUE -D OPPO_SD_RATE_LAB=TRUE -D OPPO_SD_PACE_LAB=TRUE
      -D OPPO_SD_BURST_LAB=TRUE -D OPPO_SD_DMA_LAB=TRUE) ;;
  *) echo 'WinPE requires the ACPI SD boot and OS RAM profile without a diagnostic payload' >&2; exit 1 ;;
esac
export WORKSPACE="$edk2" PACKAGES_PATH="$root"
if [[ $mode == sd-pace-lab || $mode == sd-burst-lab || $mode == sd-dma-lab || $mode == sd-winpe-lab || $mode == sd-winpe-opaque-lab || $mode == sd-windows-lab || $mode == sd-windows-port-lab || $mode == sd-windows-touch-lab ]]; then
  dep="$root/.build/native/pace-fat"
  python3 -B "$root/scripts/stage_sd_fat.py" --seek "$edk2" "$dep"
  export PACKAGES_PATH="$dep:$root"
elif [[ $mode == sd-stream-fat-lab || $mode == sd-rate-lab ]]; then
  dep="$root/.build/native/stream-fat"
  python3 -B "$root/scripts/stage_sd_fat.py" "$edk2" "$dep"
  export PACKAGES_PATH="$dep:$root"
fi
export GCC_AARCH64_PREFIX="${GCC_AARCH64_PREFIX:-aarch64-linux-gnu-}"
export SOURCE_DATE_EPOCH="$(git -C "$edk2" show -s --format=%ct HEAD)"
cd "$edk2"
set +u
source edksetup.sh BaseTools > /dev/null
set -u
printf 'Native build: %s CPUs, %s module jobs x %s object jobs (maximum %s).\n' \
  "$cpus" "$modules" "$objects" "$((modules * objects))"
if ! build -n "$modules" -a AARCH64 -t GCC -b RELEASE -p OppoReno5LitePkg/OppoNative.dsc "${extra[@]}" > "$log" 2>&1; then
  tail -n 24 "$log"
  exit 1
fi
if ! grep -q '^- Done -' "$log"; then
  tail -n 24 "$log"
  exit 1
fi
test -s "$edk2/.build/OppoNative/RELEASE_GCC/FV/OPPONATIVE.fd"
mkdir -p "$root/.build/native/$mode"
cp -- "$edk2/.build/OppoNative/RELEASE_GCC/FV/OPPONATIVE.fd" "$root/.build/native/$mode/OPPONATIVE.fd"
cp -- "$log" "$root/.build/native/$mode/build.log"
printf '%s\n' "Native $mode prototype built on PC. No phone execution is implied."
