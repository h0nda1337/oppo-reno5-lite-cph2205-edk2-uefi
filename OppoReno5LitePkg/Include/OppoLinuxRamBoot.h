/** @file Removable-media paths and command line for the diskless Linux RAM test.
  SPDX-License-Identifier: BSD-2-Clause
**/
#ifndef OPPO_LINUX_RAM_BOOT_H
#define OPPO_LINUX_RAM_BOOT_H
#define OPPO_LINUX_RAM_PATH L"\\EFI\\OPPO\\RAMLAB\\LINUX.EFI"
#define OPPO_LINUX_RAM_OPTIONS L"initrd=\\EFI\\OPPO\\RAMLAB\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-map"
#define OPPO_LINUX_HIGH_PATH L"\\EFI\\OPPO\\HIGH\\LINUX.EFI"
#define OPPO_LINUX_HIGH_OPTIONS L"initrd=\\EFI\\OPPO\\HIGH\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-high"
#define OPPO_LINUX_RANK_PATH L"\\EFI\\OPPO\\RANK\\LINUX.EFI"
#define OPPO_LINUX_RANK_OPTIONS L"initrd=\\EFI\\OPPO\\RANK\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-rank"
#define OPPO_LINUX_EDGE_PATH L"\\EFI\\OPPO\\EDGE\\LINUX.EFI"
#define OPPO_LINUX_EDGE_OPTIONS L"initrd=\\EFI\\OPPO\\EDGE\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-edge"
#define OPPO_LINUX_SLOT_PATH L"\\EFI\\OPPO\\SLOT\\LINUX.EFI"
#define OPPO_LINUX_SLOT_OPTIONS L"initrd=\\EFI\\OPPO\\SLOT\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-slot"
#define OPPO_LINUX_GRAIN_PATH L"\\EFI\\OPPO\\GRAIN\\LINUX.EFI"
#define OPPO_LINUX_GRAIN_OPTIONS L"initrd=\\EFI\\OPPO\\GRAIN\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro console=tty0 quiet panic=15 dhash_entries=16384 ihash_entries=8192 -- ram-grain"
#define OPPO_LINUX_AUDIT_PATH L"\\EFI\\OPPO\\AUDIT\\LINUX.EFI"
#define OPPO_LINUX_AUDIT_OPTIONS L"initrd=\\EFI\\OPPO\\AUDIT\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-audit"
#define OPPO_LINUX_PREFIX_PATH L"\\EFI\\OPPO\\PREFIX\\LINUX.EFI"
#define OPPO_LINUX_PREFIX_OPTIONS L"initrd=\\EFI\\OPPO\\PREFIX\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-prefix"
#if defined (OPPO_LINUX_SLOT_LAB) && !defined (OPPO_LINUX_EDGE_LAB)
#error "The kernel slot requires both rank edges"
#endif
#if defined (OPPO_LINUX_EDGE_LAB)
#if defined (OPPO_LINUX_PREFIX_LAB) || !defined (OPPO_LINUX_RANK_LAB) || !defined (OPPO_LINUX_HIGH_LAB)
#error "The edge lab requires the rank lab without the prefix lab"
#endif
#if defined (OPPO_LINUX_GRAIN_LAB)
#if !defined (OPPO_LINUX_SLOT_LAB) || defined (OPPO_LINUX_AUDIT_LAB)
#error "GRAIN requires SLOT without AUDIT"
#endif
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_GRAIN_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_GRAIN_OPTIONS
#elif defined (OPPO_LINUX_AUDIT_LAB)
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_AUDIT_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_AUDIT_OPTIONS
#elif defined (OPPO_LINUX_SLOT_LAB)
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_SLOT_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_SLOT_OPTIONS
#else
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_EDGE_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_EDGE_OPTIONS
#endif
#elif defined (OPPO_LINUX_PREFIX_LAB)
#if !defined (OPPO_LINUX_RANK_LAB) || !defined (OPPO_LINUX_HIGH_LAB)
#error "The prefix lab extends the rank lab"
#endif
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_PREFIX_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_PREFIX_OPTIONS
#elif defined (OPPO_LINUX_RANK_LAB)
#ifndef OPPO_LINUX_HIGH_LAB
#error "The rank lab extends the high lab"
#endif
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_RANK_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_RANK_OPTIONS
#elif defined (OPPO_LINUX_HIGH_LAB)
#define OPPO_LINUX_TAIL_PATH OPPO_LINUX_HIGH_PATH
#define OPPO_LINUX_TAIL_OPTIONS OPPO_LINUX_HIGH_OPTIONS
#else
#define OPPO_LINUX_TAIL_PATH L"\\EFI\\OPPO\\TAILS\\LINUX.EFI"
#define OPPO_LINUX_TAIL_OPTIONS L"initrd=\\EFI\\OPPO\\TAILS\\INITRD.GZ acpi=force efi=debug maxcpus=1 rdinit=/init ro noresume console=tty0 quiet panic=15 -- ram-tails"
#endif
#endif
