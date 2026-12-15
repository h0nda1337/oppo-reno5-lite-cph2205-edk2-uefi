/** @file Removable-media paths and command line for the diskless Linux RAM test.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_LINUX_RAM_BOOT_H
#define OPPO_LINUX_RAM_BOOT_H
#define OPPO_LINUX_RAM_PATH L"\\EFI\\OPPO\\RAMLAB\\LINUX.EFI"
#define OPPO_LINUX_RAM_OPTIONS L"initrd=\\EFI\\OPPO\\RAMLAB\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-map"
#define OPPO_LINUX_TAIL_PATH L"\\EFI\\OPPO\\TAILS\\LINUX.EFI"
#define OPPO_LINUX_TAIL_OPTIONS L"initrd=\\EFI\\OPPO\\TAILS\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-tails"
#endif
