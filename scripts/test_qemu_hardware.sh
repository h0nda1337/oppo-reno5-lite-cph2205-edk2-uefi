#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
# Only disposable regular files in a fresh project build directory are attached.
set -euo pipefail
cd "$(dirname "$0")/.."
root="$PWD"
mkdir -p .build/hardware
work=$(mktemp -d "$PWD/.build/hardware/virt.XXXXXXXX")
edk2=$(realpath "${EDK2_HEADERS:-third_party/edk2}")
src="$root/scripts/qemu-hardware"
cd "$work"
cc=(clang --target=aarch64-w64-windows-gnu -std=gnu11 -ffreestanding -fno-stack-protector -DOPPO_QEMU_HIGH_SWEEP
    -mgeneral-regs-only -fshort-wchar -Wall -Wextra -Werror -O2
    -I"$root/OppoReno5LitePkg/Include" -I"$edk2/MdePkg/Include" -I"$edk2/MdePkg/Include/AArch64")
case "${QEMU_RANK_SWEEP:-0}" in
  0) ;;
  1) cc+=(-DOPPO_QEMU_RANK_SWEEP) ;;
  *) echo 'QEMU_RANK_SWEEP must be 0 or 1' >&2; exit 1 ;;
esac
case "${QEMU_PREFIX_SWEEP:-0}" in
  0) ;;
  1) [[ "${QEMU_RANK_SWEEP:-0}" == 1 ]] || { echo 'Enable rank before prefix' >&2; exit 1; }
     cc+=(-DOPPO_QEMU_PREFIX_SWEEP) ;;
  *) echo 'QEMU_PREFIX_SWEEP must be 0 or 1' >&2; exit 1 ;;
esac
case "${QEMU_EDGE_SWEEP:-0}:${QEMU_RANK_SWEEP:-0}:${QEMU_PREFIX_SWEEP:-0}" in
  0:*) ;;
  1:1:0) cc+=(-DOPPO_QEMU_EDGE_SWEEP) ;;
  *) echo 'The edge sweep requires rank, no prefixes and a 0 or 1 flag' >&2; exit 1 ;;
esac
case "${QEMU_SLOT_SWEEP:-0}:${QEMU_EDGE_SWEEP:-0}" in
  0:*) ;;
  1:1) cc+=(-DOPPO_QEMU_SLOT_SWEEP) ;;
  *) echo 'The kernel workspace sweep requires both edges and a 0 or 1 flag' >&2; exit 1 ;;
esac
smp="$root/OppoReno5LitePkg/Drivers/OppoBdsDxe"
"${cc[@]}" -DOPPO_QEMU_SSPM_SWEEP -I"$smp" -c "$src/probe.c" -o probe.obj
"${cc[@]}" -c "$smp/AArch64/SecondaryEntry.S" -o secondary.obj
"${cc[@]}" -c "$smp/CpuStart.c" -o start.obj
"${cc[@]}" -DOPPO_QEMU_SSPM_SWEEP -c "$smp/RamPageLab.c" -o memory.obj
"${cc[@]}" -c "$smp/RamExclusions.c" -o excluded.obj
"${cc[@]}" -c "$root/OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c" -o osmap.obj
"${cc[@]}" -c "$src/ufs.c" -o ufs.obj
"${cc[@]}" -c "$root/OppoReno5LitePkg/Library/OppoUfsReadLib/OppoUfsReadLib.c" -o transport.obj
"${cc[@]}" -c "$src/child.c" -o child.obj
lld-link /machine:arm64 /entry:ChildMain /subsystem:efi_application /nodefaultlib /out:TEST.EFI child.obj
lld-link /machine:arm64 /entry:ProbeMain /subsystem:efi_application /nodefaultlib \
  /out:BOOTAA64.EFI probe.obj memory.obj excluded.obj osmap.obj secondary.obj start.obj ufs.obj transport.obj
truncate -s 64M esp.fat
mkfs.fat -F 16 esp.fat >/dev/null
mmd -i esp.fat ::EFI ::EFI/BOOT
mcopy -i esp.fat BOOTAA64.EFI ::EFI/BOOT/PROBE.EFI
printf 'fs0:\\EFI\\BOOT\\PROBE.EFI\r\n' > go.nsh
mcopy -i esp.fat go.nsh ::/
truncate -s 68M usb.img
printf 'label: gpt\nstart=2048, size=131072, type=U\n' | sfdisk usb.img >/dev/null
dd if=esp.fat of=usb.img bs=1M seek=1 conv=notrunc status=none
truncate -s 64M ufs.fat
mkfs.fat -F 16 -S 4096 -s 1 ufs.fat >/dev/null
mcopy -i ufs.fat TEST.EFI ::/
truncate -s 68M lu0.img
printf 'label: gpt\nstart=256, size=16384, type=U\n' | sfdisk --sector-size 4096 lu0.img >/dev/null
dd if=ufs.fat of=lu0.img bs=1M seek=1 conv=notrunc status=none
truncate -s 1M lu1.img
printf '\245' | dd of=lu1.img conv=notrunc status=none
machine=virt,gic-version=3,virtualization=on
# At exactly 6 GiB AAVMF occupies the board's last 272 KiB test interval.
# Shift the top of guest RAM in the second layout to exercise that interval.
case "${QEMU_RAM_GAP_RELOCATE:-0}" in
  0) memory=6144M ;;
  1) memory=6208M ;;
  *) echo 'QEMU_RAM_GAP_RELOCATE must be 0 or 1' >&2; exit 1 ;;
esac
# Both edge layouts need AAVMF's own pool clear of the last test page.
if [[ "${QEMU_EDGE_SWEEP:-0}" == 1 ]]; then
  if [[ "$memory" == 6144M ]]; then memory=6400M; else memory=7168M; fi
fi
args=(-cpu cortex-a76 -smp 8 -m "$memory" -accel tcg -display none -nic none)
qemu-system-aarch64 -machine "$machine,dumpdtb=virt.dtb" "${args[@]}"
test "$(fdtget -t s virt.dtb /psci method)" = smc
for i in {0..7}; do test "$(fdtget -t u virt.dtb /cpus/cpu@$i reg | awk '{print $NF}')" = "$i"; done
python3 "$src/run.py" qemu-system-aarch64 -machine "$machine" "${args[@]}" \
  -bios "${AAVMF_CODE:-/usr/share/AAVMF/AAVMF_CODE.fd}" -serial file:uefi.log \
  -monitor none -no-reboot -semihosting-config enable=on,target=native \
  -device ufs,id=ufs \
  -drive if=none,id=lu0,format=raw,file=lu0.img,readonly=on -device ufs-lu,bus=ufs,lun=0,drive=lu0 \
  -drive if=none,id=lu1,format=raw,file=lu1.img,readonly=on -device ufs-lu,bus=ufs,lun=1,drive=lu1 \
  -device qemu-xhci,id=xhci -device usb-hub,bus=xhci.0,port=1 \
  -device usb-kbd,bus=xhci.0,port=1.1 -device usb-mouse,bus=xhci.0,port=2 \
  -drive if=none,id=media,format=raw,file=usb.img,readonly=on \
  -device usb-storage,bus=xhci.0,port=1.3,drive=media,bootindex=1
grep -Eq '^PASS RAM tails: .* KiB: 317436$' result.txt
if [[ "${QEMU_EDGE_SWEEP:-0}" == 1 ]]; then
  if [[ "${QEMU_SLOT_SWEEP:-0}" == 1 ]]; then
    grep -Fq 'PASS slot pins: 616488 low + 114412 high KiB, five pins and reallocation' result.txt
  else
    grep -Fq 'PASS edge pins: 579624 low + 114412 high KiB, four pins and reallocation' result.txt
  fi
  grep -Fq 'PASS edge faults: owner, size, ACPI, held word, stale proof and final page rejected' result.txt
  grep -Fq 'PASS rank faults: owner, size, ACPI, held word and stale proof rejected' result.txt
elif [[ "${QEMU_PREFIX_SWEEP:-0}" == 1 ]]; then
  grep -Fq 'PASS prefix pins: 761984 low + 98304 high KiB, 32 pins and reallocation' result.txt
  grep -Fq 'PASS prefix faults: owner, size, ACPI, held word and stale proof rejected' result.txt
  grep -Fq 'PASS rank faults: owner, size, ACPI, held word and stale proof rejected' result.txt
elif [[ "${QEMU_RANK_SWEEP:-0}" == 1 ]]; then
  grep -Fq 'PASS rank pin: 579584 low + 98304 high KiB, dual pin and reallocation' result.txt
  grep -Fq 'PASS rank faults: owner, size, ACPI, held word and stale proof rejected' result.txt
else
  grep -Fq 'PASS high pin: 4 invalid HOBs rejected, 317440 low + 98304 high KiB, two patterns and reallocation' result.txt
fi
grep -Fq 'PASS high release: ACPI page excluded, changed HOB and stale proof rejected, one release' result.txt
grep -Fq 'PASS stage-one translation: mapped RAM and unmapped guest address' result.txt
grep -Eq '^PASS simulated SSPM: .* KiB: 322368$' result.txt
if [[ "$memory" != 6144M ]]; then
  grep -Fxq 'RAM gaps low/high/occupied KiB: 9972/272/4' result.txt
fi
