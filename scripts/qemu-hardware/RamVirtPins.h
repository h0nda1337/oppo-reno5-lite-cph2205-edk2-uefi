/** @file
  QEMU-only sweep of the full low-window plan, held from SEC to StartImage.
  SPDX-License-Identifier: BSD-2-Clause
**/
#if !defined (OPPO_VIRT_REPLAY) || !defined (OPPO_LINUX_SLOT_LAB) || defined (OPPO_LINUX_AUDIT_LAB)
#error Guarded pins require virtual SLOT
#endif

// Hold all 31 old tails with the original five pins and all new pieces.
// Match their original plan before calling the same HOB, EFI, GCD, MMU and
// pattern checks. The normal pre-StartImage check and release still run.
STATIC CONST CHAR8 *VirtVerifyPinnedRam (
  EFI_SYSTEM_TABLE *St, CONST OPPO_ADDITIONAL_MEMORY_PLAN *Plan, OPPO_RAM_SWEEP_RESULT *Result
  )
{
#ifdef OPPO_VIRT_PLAN_LIMIT
  STATIC_ASSERT (ARRAY_SIZE (mPins) == 5 + 58 + OPPO_RAM_TAIL_COUNT, "Incomplete virtual pins");
  CONST UINT64 ExpectedLow = 913332ULL * 1024;
#else
  STATIC_ASSERT (ARRAY_SIZE (mPins) == 5 + 36 + OPPO_RAM_TAIL_COUNT, "Incomplete virtual pins");
  CONST UINT64 ExpectedLow = 800736ULL * 1024;
#endif
  EFI_CPU_ARCH_PROTOCOL *Cpu;
  *Result = (OPPO_RAM_SWEEP_RESULT){0};
  if (!Plan || Plan->Count != OPPO_RAM_TAIL_COUNT ||
      Plan->TotalBytes != OPPO_RAM_TAIL_COUNT * OPPO_RAM_TAIL_BYTES ||
      EFI_ERROR (St->BootServices->LocateProtocol (&mCpuGuid, NULL, (VOID **)&Cpu)))
    return "virtual plan/CPU";
  if (!RefreshMap (St->BootServices, &Result->ConventionalBytes) || !DisjointMap ())
    return "virtual initial map";
  for (UINTN I = 0; I < Plan->Count; ++I) {
    OPPO_MEMORY_RANGE R = Plan->Free[I];
    OPPO_MEMORY_RANGE Pin = mPins[ARRAY_SIZE (mPins) - OPPO_RAM_TAIL_COUNT + I];
    if (!InSweepWindow (R, SweepTails, I) || R.Base != Pin.Base || R.Length != Pin.Length)
      return "virtual tail extent";
  }
  STATIC_ASSERT (ARRAY_SIZE (mPins) <= ARRAY_SIZE (mSweepRuns), "Too many virtual pins");
  UINT64 Low = 0, High = 0;
  for (UINTN I = 0; I < ARRAY_SIZE (mPins); ++I) {
    OPPO_MEMORY_RANGE R = mPins[I];
    if (!R.Length || ((R.Base | R.Length) & EFI_PAGE_MASK) || R.Base > MAX_UINT64 - R.Length)
      return "invalid virtual pin";
    if (R.Base < OPPO_RAM_LAB_HIGH) Low += R.Length;
    else High += R.Length;
    for (UINTN J = 0; J < I; ++J) {
      if (R.Base < mPins[J].Base + mPins[J].Length && mPins[J].Base < R.Base + R.Length)
        return "overlapping virtual pins";
    }
    mSweepRuns[I] = R;
  }
  if (Low != ExpectedLow || High != 114412ULL * 1024) return "virtual total";
  CONST CHAR8 *Failure = VerifySweepMappings (St, ARRAY_SIZE (mPins), &gOppoRamSweepPlanGuid, Result);
  if (!Failure) Failure = SweepPatterns (Cpu, ARRAY_SIZE (mPins), Result);
  if (!Failure && (Result->VerifiedLowBytes != Low || Result->VerifiedHighBytes != High ||
                   !RefreshMap (St->BootServices, NULL) || !DisjointMap ()))
    return "virtual post-sweep map";
  if (!Failure) Failure = VerifySweepMappings (St, ARRAY_SIZE (mPins), &gOppoRamSweepPlanGuid, Result);
  return Failure;
}
