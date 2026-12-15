/** @file
  Read-only inventory of the original MT6779 LK v2 memory handoff.
  SPDX-License-Identifier: BSD-2-Clause
**/
#include <Library/OppoMemoryPlanLib.h>

#define LK_MAX_BLOCKS 128U
#define LK_FREE_OFFSET 8U
#define LK_FREE_STRIDE 24U
#define LK_HEADER_OFFSET (LK_FREE_OFFSET + LK_MAX_BLOCKS * LK_FREE_STRIDE)
#define LK_OWNER_OFFSET (LK_HEADER_OFFSET + 16U)
#define LK_OWNER_STRIDE 152U
#define LK_TABLE_BYTES (LK_OWNER_OFFSET + LK_MAX_BLOCKS * LK_OWNER_STRIDE)
#define HIGH_BASE 0x100000000ULL

STATIC UINT64 Little (CONST UINT8 *Bytes, UINTN Count)
{
  UINT64 Value = 0;
  for (UINTN I = 0; I < Count; I++) Value |= (UINT64)Bytes[I] << (I * 8);
  return Value;
}

STATIC OPPO_MEMORY_RANGE LkRange (CONST UINT8 *Bytes)
{
  return (OPPO_MEMORY_RANGE){Little (Bytes, 8), Little (Bytes + 8, 8)};
}

STATIC BOOLEAN Valid (OPPO_MEMORY_RANGE R)
{
  return R.Length != 0 && R.Base <= MAX_UINT64 - R.Length;
}

STATIC BOOLEAN Overlaps (OPPO_MEMORY_RANGE A, OPPO_MEMORY_RANGE B)
{
  return A.Base < B.Base + B.Length && B.Base < A.Base + A.Length;
}

// Both sets may describe contiguous ranks using different splits and ordering.
STATIC BOOLEAN Covered (OPPO_MEMORY_RANGE R, CONST OPPO_MEMORY_RANGE *Set, UINTN Count)
{
  UINT64 Cursor = R.Base;
  while (Cursor < R.Base + R.Length) {
    UINTN I;
    for (I = 0; I < Count; I++) {
      if (Set[I].Base <= Cursor && Cursor < Set[I].Base + Set[I].Length) {
        Cursor = Set[I].Base + Set[I].Length;
        break;
      }
    }
    if (I == Count) return FALSE;
  }
  return TRUE;
}

STATIC EFI_STATUS ExactProperty (CONST OPPO_FDT_VIEW *View, CONST CHAR8 *Name,
                                 UINT32 Expected, CONST UINT8 **Value)
{
  CONST VOID *Data;
  UINT32 Bytes;
  EFI_STATUS Status = OppoFdtProperty (View, "/memory", Name, &Data, &Bytes);
  if (Status != EFI_SUCCESS) return Status;
  if (Bytes != Expected) return EFI_COMPROMISED_DATA;
  *Value = Data;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS VisitPages (OPPO_MEMORY_RANGE Block, CONST OPPO_MEMORY_RANGE *Excluded,
                              UINTN Count, OPPO_LK_PAGE_VISITOR Visitor, VOID *Context,
                              OPPO_LK_MEMORY_INVENTORY *Result)
{
  UINT64 Cursor = Block.Base;
  UINT64 End = Block.Base + Block.Length;
  while (Cursor < End) {
    UINT64 Next = End;
    UINT64 Skip = Cursor;
    for (UINTN I = 0; I < Count; I++) {
      UINT64 Start = Excluded[I].Base;
      UINT64 Limit = Start + Excluded[I].Length;
      if (Start <= Cursor) Skip = MAX (Skip, Limit);
      else Next = MIN (Next, Start);
    }
    if (Skip > Cursor) {
      Cursor = Skip;
    } else {
      UINT64 Tail = Next & ~4095ULL;
      if (Cursor < Tail) {
        UINT64 Size = (Tail - Cursor) & ~4095ULL;
        UINT64 Start = Tail - Size;
        if (Size != 0 && Visitor != NULL) {
          EFI_STATUS Status = Visitor ((OPPO_MEMORY_RANGE){Start, Size}, Context);
          if (Status != EFI_SUCCESS) return Status;
        }
        Start = MAX (Start, HIGH_BASE);
        if (Tail > Start) {
          Result->HighBytesAfterFixed += Tail - Start;
          if (Tail - Start > Result->LargestHighExtent.Length)
            Result->LargestHighExtent = (OPPO_MEMORY_RANGE){Start, Tail - Start};
        }
      }
      Cursor = Next;
    }
  }
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoVisitLkFreePages (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, IN OPPO_LK_PAGE_VISITOR Visitor OPTIONAL,
  IN OUT VOID *Context OPTIONAL, OUT OPPO_LK_MEMORY_INVENTORY *Inventory
  )
{
  OPPO_LK_MEMORY_INVENTORY Result = {0};
  OPPO_MEMORY_RANGE Excluded[ARRAY_SIZE (Early->Protected) + 3];
  CONST UINT8 *Ranks, *Blocks, *Data;
  CONST CHAR8 *Special[] = {"tee_reserved_mem", "lca_reserved_mem"};
  UINTN ExcludedCount = 0;
  if (View == NULL || Handoff == NULL || Early == NULL || Inventory == NULL)
    return EFI_INVALID_PARAMETER;
  if (Handoff->RamCount == 0 || Handoff->RamCount > ARRAY_SIZE (Handoff->Ram) ||
      Early->ProtectedCount > ARRAY_SIZE (Early->Protected) || !Valid (Early->Pool) ||
      Handoff->UnresolvedReservationCount != 0) return EFI_COMPROMISED_DATA;

  EFI_STATUS Status = ExactProperty (View, "orig_dram_info", 72, &Ranks);
  if (Status != EFI_SUCCESS) return Status;
  Status = ExactProperty (View, "mblock_info", LK_TABLE_BYTES, &Blocks);
  if (Status != EFI_SUCCESS) return Status;
  if (Little (Blocks + LK_HEADER_OFFSET, 4) != 0x99999999 ||
      Little (Blocks + LK_HEADER_OFFSET + 4, 4) != 2) return EFI_UNSUPPORTED;
  Result.RankCount = (UINT32)Little (Ranks, 4);
  Result.FreeCount = (UINT32)Little (Blocks, 4);
  Result.OwnerCount = (UINT32)Little (Blocks + LK_HEADER_OFFSET + 8, 4);
  if (!Result.RankCount || Result.RankCount > ARRAY_SIZE (Result.Ranks) ||
      !Result.FreeCount || Result.FreeCount > LK_MAX_BLOCKS ||
      Result.OwnerCount > LK_MAX_BLOCKS) return EFI_COMPROMISED_DATA;

  for (UINTN I = 0; I < Handoff->RamCount; I++) {
    if (!Valid (Handoff->Ram[I])) return EFI_COMPROMISED_DATA;
    for (UINTN J = 0; J < I; J++)
      if (Overlaps (Handoff->Ram[I], Handoff->Ram[J])) return EFI_COMPROMISED_DATA;
  }
  for (UINTN I = 0; I < Result.RankCount; I++) {
    OPPO_MEMORY_RANGE R = LkRange (Ranks + 8 + 16 * I);
    if (!Valid (R) || !Covered (R, Handoff->Ram, Handoff->RamCount)) return EFI_COMPROMISED_DATA;
    for (UINTN J = 0; J < I; J++)
      if (Overlaps (R, Result.Ranks[J])) return EFI_COMPROMISED_DATA;
    Result.Ranks[I] = R;
    Result.InstalledBytes += R.Length;
  }
  for (UINTN I = 0; I < Handoff->RamCount; I++)
    if (!Covered (Handoff->Ram[I], Result.Ranks, Result.RankCount)) return EFI_COMPROMISED_DATA;

  for (UINTN I = 0; I < Early->ProtectedCount; I++) {
    if (!Valid (Early->Protected[I])) return EFI_COMPROMISED_DATA;
    Excluded[ExcludedCount++] = Early->Protected[I];
  }
  Excluded[ExcludedCount++] = Early->Pool; // Early->Protected already includes the image.
  for (UINTN I = 0; I < ARRAY_SIZE (Special); I++) {
    Status = ExactProperty (View, Special[I], 16, &Data);
    if (Status != EFI_SUCCESS) return Status;
    OPPO_MEMORY_RANGE R = LkRange (Data);
    if (R.Length == 0) continue;
    if (!Valid (R) || !Covered (R, Result.Ranks, Result.RankCount)) return EFI_COMPROMISED_DATA;
    Excluded[ExcludedCount++] = R;
  }

  CONST UINT8 *Owners = Blocks + LK_OWNER_OFFSET;
  CONST UINT8 *Free = Blocks + LK_FREE_OFFSET;
  for (UINTN I = 0; I < Result.OwnerCount; I++) {
    CONST UINT8 *Entry = Owners + I * LK_OWNER_STRIDE;
    OPPO_MEMORY_RANGE R = LkRange (Entry);
    // The 128-byte name follows the two u64 bounds and the mapping flag.
    STATIC CONST CHAR8 LogoName[] = "logo_db_addr_pa";
    UINTN J = 0;
    while (J < sizeof (LogoName) && Entry[20 + J] == (UINT8)LogoName[J]) J++;
    if (J == sizeof (LogoName)) {
      Result.LogoBufferCount++;
      Result.LogoBuffer = R;
    }
    STATIC CONST CHAR8 SspmName[] = "SSPM-reserved";
    J = 0;
    while (J < sizeof (SspmName) && Entry[20 + J] == (UINT8)SspmName[J]) J++;
    if (J == sizeof (SspmName)) {
      Result.SspmOwnerCount++;
      Result.SspmFirmware = R;
      Result.SspmOwnerMapped = (UINT32)Little (Entry + 16, 4);
    }
    if (!Valid (R) || !Covered (R, Result.Ranks, Result.RankCount)) return EFI_COMPROMISED_DATA;
    for (UINTN J = 0; J < I; J++)
      if (Overlaps (R, LkRange (Owners + J * LK_OWNER_STRIDE))) return EFI_COMPROMISED_DATA;
  }
  for (UINTN I = 0; I < Result.FreeCount; I++) {
    CONST UINT8 *Entry = Free + I * LK_FREE_STRIDE;
    OPPO_MEMORY_RANGE R = LkRange (Entry);
    UINTN Rank = (UINTN)Little (Entry + 16, 4);
    if (Rank == 1 && R.Base == OPPO_RANK_WINDOW_BASE && R.Length == OPPO_RANK_WINDOW_SIZE)
      Result.RankWindowCount++;
    if (!Valid (R) || Rank >= Result.RankCount || !Covered (R, &Result.Ranks[Rank], 1))
      return EFI_COMPROMISED_DATA;
    for (UINTN J = 0; J < I; J++)
      if (Overlaps (R, LkRange (Free + J * LK_FREE_STRIDE))) return EFI_COMPROMISED_DATA;
    for (UINTN J = 0; J < Result.OwnerCount; J++)
      if (Overlaps (R, LkRange (Owners + J * LK_OWNER_STRIDE))) return EFI_COMPROMISED_DATA;
  }
  // Finish validating the complete LK partition before running a visitor.
  for (UINTN I = 0; I < Result.FreeCount; I++) {
    OPPO_MEMORY_RANGE R = LkRange (Free + I * LK_FREE_STRIDE);
    Status = VisitPages (R, Excluded, ExcludedCount, Visitor, Context, &Result);
    if (Status != EFI_SUCCESS) return Status;
  }
  *Inventory = Result;
  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI OppoInspectLkMemory (
  IN CONST OPPO_FDT_VIEW *View, IN CONST OPPO_BOOT_HANDOFF *Handoff,
  IN CONST OPPO_EARLY_MEMORY_PLAN *Early, OUT OPPO_LK_MEMORY_INVENTORY *Inventory
  )
{
  return OppoVisitLkFreePages (View, Handoff, Early, NULL, NULL, Inventory);
}
