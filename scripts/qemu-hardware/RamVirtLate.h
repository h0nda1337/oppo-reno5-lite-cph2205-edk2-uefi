// SPDX-License-Identifier: BSD-2-Clause
// Included only in the disposable QEMU late-write overlay.
#if !defined(OPPO_VIRT_REPLAY) || !defined(OPPO_LINUX_AUDIT_LAB)
#error This test requires the virtual AUDIT profile
#endif
#include <Library/OppoMemoryPlanLib.h>

// The host prepares a selector inside the disposable virtual medium.
// Neither the selector nor the caller supplies an address.
VOID VirtLateStore (VOID)
{
  UINT32 Selector = *(volatile CONST UINT32 *)(UINTN)(VDISK_BASE + VDISK_BYTES - 4);
  UINT64 At = 0;
  CHAR8 Record[80];
  if (Selector < 0x51560000 || Selector > 0x5156000a) {
    VirtUart ("FAIL SELECTOR\n");
    gRT->ResetSystem (EfiResetCold, EFI_ABORTED, 0, NULL);
    for (;;) { }
  }
  if (Selector == 0x51560000) return;
  Selector -= 0x51560001;
  STATIC CONST OPPO_MEMORY_RANGE Pins[] = {
    {OPPO_RANK_WINDOW_BASE, OPPO_RANK_WINDOW_SIZE},
    {OPPO_HIGH_GAP_BASE, OPPO_HIGH_GAP_SIZE},
    OPPO_EDGE_LOW_RANGE, OPPO_EDGE_HIGH_RANGE, OPPO_SLOT_RANGE
  };
  OPPO_MEMORY_RANGE R = Pins[Selector / 2];
  At = R.Base + ((Selector & 1) ? R.Length - sizeof (UINT64) : 0);
  *(volatile UINT64 *)(UINTN)At = ((At * 0x100000001ULL) ^ 0x5aa55aa55aa55aa5ULL) ^ 1;
  AsciiSPrint (Record, sizeof Record, "LATE %u %Lx\n", Selector + 1, At);
  VirtUart (Record);
}

VOID VirtLateReject (CONST CHAR8 *Failure, EFI_STATUS Cleanup)
{
  CHAR8 Record[96];
  AsciiSPrint (Record, sizeof Record, "REJECT %a UNLOAD %r\n", Failure, Cleanup);
  VirtUart (Record);
  VirtDump (5);
}
