/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef OPPO_SD_BOOT_AML_H
#define OPPO_SD_BOOT_AML_H
#ifdef OPPO_WINDOWS_PORT_LAB
// Private lab HID for the CPH2205 external card controller. Poll only.
// _CRS covers MSDC1 (see OppoHandoffLib/SdProfile.c). No IRQ or DMA.
STATIC CONST UINT8 mSdBootAml[] = {
#ifdef OPPO_WINDOWS_TOUCH_LAB
  0x5b, 0x82, 0x3e, 'S', 'D', '4', '8',
  0x08, '_', 'H', 'I', 'D', 0x0d, 'O','E','L','B','0','1','4','8',0,
#else
  0x5b, 0x82, 0x3e, 'S', 'D', '4', '7',
  0x08, '_', 'H', 'I', 'D', 0x0d, 'O','E','L','B','0','0','4','7',0,
#endif
  0x08, '_', 'U', 'I', 'D', 0,
  0x08, '_', 'S', 'T', 'A', 0x0a, 0x0f,
  0x08, '_', 'C', 'C', 'A', 0,
  0x08, '_', 'C', 'R', 'S', 0x11, 0x11, 0x0a, 0x0e,
  0x86, 9, 0, 1, 0, 0, 0x24, 0x11, 0, 0, 1, 0, 0x79, 0
};
STATIC_ASSERT (sizeof (mSdBootAml) == 64U, "External disk AML length");
#ifdef OPPO_WINDOWS_TOUCH_LAB
// Only the 4 KiB I2C0 port. Static _STA defaults to absent. The firmware
// sets this single byte only on a successful board and controller probe.
STATIC CONST UINT8 mTouchBootAml[] = {
  0x5b, 0x82, 0x3e, 'T', 'P', '4', '8',
  0x08, '_', 'H', 'I', 'D', 0x0d, 'O','E','L','B','0','0','4','8',0,
  0x08, '_', 'U', 'I', 'D', 0,
  0x08, '_', 'S', 'T', 'A', 0x0a, 0,
  0x08, '_', 'C', 'C', 'A', 0,
  0x08, '_', 'C', 'R', 'S', 0x11, 0x11, 0x0a, 0x0e,
  0x86, 9, 0, 1, 0, 0x70, 0, 0x11, 0, 0x10, 0, 0, 0x79, 0
};
STATIC_ASSERT (sizeof (mTouchBootAml) == 64U, "FT3518 AML length");
#define OPPO_TOUCH_STA_OFFSET 34U
#define OPPO_SD_BOOT_AML_BYTES 128U
#else
#define OPPO_SD_BOOT_AML_BYTES 64U
#endif
#else
#define OPPO_SD_BOOT_AML_BYTES 0U
#endif
#endif
