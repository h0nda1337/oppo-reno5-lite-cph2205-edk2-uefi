/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the AAVMF fixture against synthetic maps, without backing pages. */
#define TEST_RESERVE_MIB 400
#define TEST_FENCE_CANDIDATES 1
#define TEST_RESERVE_FIRST_TAIL 0
#define TEST_SPLIT_BAND 1
#define TEST_PREFIX_MIB 1
#define TEST_HIGH_CHECKS 1
#include "qemu-hardware/ssmr-reservation.c"
#include <assert.h>
#include <stdio.h>

static CHAR16 mode[] = L"0";
static CHAR16 *argv[] = {L"RESERVE.EFI", mode};
static EFI_SHELL_PARAMETERS_PROTOCOL parameters = {.Argv = argv, .Argc = 2};
static EFI_MEMORY_DESCRIPTOR entries[200];
static UINTN count, prefix_row, prefix_count;
static UINT64 cursor, move_guard;
static BOOLEAN prefixes, high;
static enum { Normal, Duplicate, Missing, BadCache, Runtime, Specific, Persistent, Overflow,
              RuntimeFixed, RuntimeGuard, MissingFixed, WrongFixed, Reverse, Merge, Split,
              WrongGuard, RuntimePrefix, MissingPrefix, MissingTail, RuntimeTail, UncachedTail,
              ProtectedTail, SpecificTail, PersistentTail, BeforeLast, Last, WrongLast,
              MissingHigh, WrongHigh, RuntimeHigh } mutation;

static EFI_STATUS EFIAPI get_args(EFI_HANDLE image, EFI_GUID *guid, VOID **args)
{
  (void)image;
  (void)guid;
  *args = &parameters;
  return EFI_SUCCESS;
}

static void append(UINT64 end, EFI_MEMORY_TYPE type)
{
  assert(count < ARRAY_SIZE(entries) && cursor < end && !(end & EFI_PAGE_MASK));
  entries[count++] = (EFI_MEMORY_DESCRIPTOR){
    .Type = type, .PhysicalStart = cursor, .NumberOfPages = (end - cursor) / EFI_PAGE_SIZE,
    .Attribute = EFI_MEMORY_WB
  };
  cursor = end;
}

static EFI_STATUS EFIAPI allocate(EFI_ALLOCATE_TYPE where, EFI_MEMORY_TYPE type, UINTN pages,
                                 EFI_PHYSICAL_ADDRESS *address)
{
  UINT64 base = *address;
  if (base == OPPO_SSMR_BASE) {
    assert(prefixes && !high && !count && where == AllocateAddress && type == EfiReservedMemoryType &&
           pages == 400 * SIZE_1MB / EFI_PAGE_SIZE);
    high = TRUE;
    return EFI_SUCCESS;
  }
  if (base == 0x7fac0000) {
    assert(!count && pages == SIZE_1MB / EFI_PAGE_SIZE && type == EfiReservedMemoryType);
    return EFI_SUCCESS;
  }
  assert(where == AllocateAddress && cursor <= base && pages);
  if (base >= 0xa0000000) {
    if (!prefix_count) prefix_row = count;
    assert(prefixes && type == EfiReservedMemoryType && prefix_count < 32);
    assert(base == 0xa0000000ULL + prefix_count * SIZE_16MB);
    assert(pages == (mode[0] == '0' || prefix_count >= 30 ? 1536 : 16));
    ++prefix_count;
  }
  if (base == move_guard) base += EFI_PAGE_SIZE;
  if (cursor < base) append(base, EfiConventionalMemory);
  append(base + pages * EFI_PAGE_SIZE, type);
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI get_map(UINTN *bytes, EFI_MEMORY_DESCRIPTOR *map, UINTN *key,
                               UINTN *stride, UINT32 *version)
{
  assert(cursor == (prefixes ? 0xbf600000 : 0xa0000000));
  assert(count + 3 <= ARRAY_SIZE(entries) && (count + 3) * sizeof(*map) <= *bytes);
  assert(high == prefixes && prefix_count == (prefixes ? 32 : 0));
  if (prefixes && mutation != MissingHigh)
    entries[count++] = (EFI_MEMORY_DESCRIPTOR){.Type = mutation == WrongHigh ? EfiLoaderData : EfiReservedMemoryType,
      .PhysicalStart = OPPO_SSMR_BASE, .NumberOfPages = 400 * SIZE_1MB / EFI_PAGE_SIZE,
      .Attribute = mutation == RuntimeHigh ? EFI_MEMORY_RUNTIME : 0};
  if (mutation != MissingFixed)
    entries[count++] = (EFI_MEMORY_DESCRIPTOR){.Type = mutation == WrongFixed ? EfiLoaderData : EfiReservedMemoryType,
      .PhysicalStart = 0x7fac0000, .NumberOfPages = SIZE_1MB / EFI_PAGE_SIZE};
  *key = 1;
  *stride = sizeof(*map);
  *version = EFI_MEMORY_DESCRIPTOR_VERSION;
  *bytes = count * *stride;
  for (UINTN i = 0; i < count; i++) map[i] = entries[mutation == Reverse ? count - 1 - i : i];
  if (mutation == Duplicate) map[4] = map[0]; // Equal size and type, one gap and one overlap.
  if (mutation == Missing) map[0].NumberOfPages--; // One page absent inside the low band.
  if (mutation == BadCache) map[1].Attribute = EFI_MEMORY_UC;
  if (mutation == Runtime) map[1].Attribute |= EFI_MEMORY_RUNTIME;
  if (mutation == RuntimeFixed) map[count-1].Attribute |= EFI_MEMORY_RUNTIME;
  if (mutation == RuntimeGuard) map[0].Attribute |= EFI_MEMORY_RUNTIME;
  if (mutation == Specific) map[1].Attribute |= EFI_MEMORY_SP;
  if (mutation == Persistent) map[1].Attribute |= EFI_MEMORY_NV;
  if (mutation == Overflow) map[2].NumberOfPages = MAX_UINT64;
  if (prefixes) {
    EFI_MEMORY_DESCRIPTOR *first = map + prefix_row, *tail = first + 1;
    EFI_MEMORY_DESCRIPTOR *penultimate = first + 60, *last = first + 62;
    if (mutation == Merge) {
      // Simulate a single Reserved entry crossing 0xa0000000.
      assert(mode[0] != '2' && first[-1].Type == EfiReservedMemoryType);
      first[-1].NumberOfPages += first->NumberOfPages;
      *first = map[count - 1];
      *bytes -= *stride;
    }
    if (mutation == Split) {
      map[count] = *tail;
      map[count].NumberOfPages--;
      map[count].PhysicalStart += EFI_PAGE_SIZE;
      tail->NumberOfPages = 1;
      *bytes += *stride;
    }
    if (mutation == WrongGuard) first->Type = EfiUnusableMemory;
    if (mutation == RuntimePrefix) first->Attribute |= EFI_MEMORY_RUNTIME;
    if (mutation == MissingPrefix) first->NumberOfPages--;
    if (mutation == MissingTail) tail->NumberOfPages--;
    if (mutation == RuntimeTail) tail->Attribute |= EFI_MEMORY_RUNTIME;
    if (mutation == UncachedTail) tail->Attribute = EFI_MEMORY_UC;
    if (mutation == ProtectedTail) tail->Type = EfiReservedMemoryType;
    if (mutation == SpecificTail) tail->Attribute |= EFI_MEMORY_SP;
    if (mutation == PersistentTail) tail->Attribute |= EFI_MEMORY_NV;
    if (mutation == BeforeLast) penultimate->NumberOfPages--;
    if (mutation == Last) last->NumberOfPages--;
    if (mutation == WrongLast) last->Type = EfiConventionalMemory;
  }
  return EFI_SUCCESS;
}

static EFI_STATUS simulate(BOOLEAN test_prefixes)
{
  EFI_BOOT_SERVICES boot = {.HandleProtocol = get_args, .AllocatePages = allocate, .GetMemoryMap = get_map};
  EFI_SYSTEM_TABLE system = {.BootServices = &boot};
  count = prefix_count = prefix_row = 0;
  prefixes = test_prefixes;
  high = FALSE;
  cursor = 0x80000000;
  return prefixes ? ReserveMain(NULL, &system) : SplitBand(NULL, &boot, FALSE);
}

static void check_high_gap(void)
{
  const UINT64 base = 0x1a0000000ULL, keep = 48 * SIZE_1MB, cut = base + keep;
  UINT64 covered = 0;
  EFI_MEMORY_DESCRIPTOR d = {.PhysicalStart = base - EFI_PAGE_SIZE,
                             .Type = EfiConventionalMemory, .Attribute = EFI_MEMORY_WB};
  assert(!CheckHighGap(&d, cut + EFI_PAGE_SIZE, keep, &covered));
  assert(!CheckHighGap(&d, cut, 0, &covered));
  const UINT64 masks[] = {EFI_MEMORY_SP, EFI_MEMORY_NV, EFI_MEMORY_RUNTIME};
  for (UINTN i = 0; i < ARRAY_SIZE(masks); ++i) {
    d.Attribute = EFI_MEMORY_WB | masks[i];
    assert(!CheckHighGap(&d, cut, keep, &covered));
  }
  d.Attribute = EFI_MEMORY_UC;
  assert(!CheckHighGap(&d, cut, keep, &covered));
  d.Attribute = EFI_MEMORY_WB;
  assert(CheckHighGap(&d, cut, keep, &covered) && covered == keep);
  d.PhysicalStart = cut;
  assert(!CheckHighGap(&d, OPPO_SSMR_BASE, keep, &covered));
  d.Type = EfiReservedMemoryType;
  d.Attribute |= EFI_MEMORY_RUNTIME;
  assert(!CheckHighGap(&d, OPPO_SSMR_BASE, keep, &covered));
  d.Attribute = EFI_MEMORY_WB;
  assert(CheckHighGap(&d, OPPO_SSMR_BASE + OPPO_SSMR_SIZE, keep, &covered));
  assert(covered == 96 * SIZE_1MB);
}

int main(void)
{
  check_high_gap();
  for (int i = 0; i <= 2; i++) {
    mode[0] = '0' + i;
    mutation = Normal;
    assert(simulate(FALSE) == EFI_SUCCESS && simulate(TRUE) == EFI_SUCCESS);
    mutation = Reverse;
    assert(simulate(FALSE) == EFI_SUCCESS && simulate(TRUE) == EFI_SUCCESS);
    mutation = Split;
    assert(simulate(TRUE) == EFI_SUCCESS);
    if (i != 2) {
      mutation = Merge;
      assert(simulate(TRUE) == EFI_SUCCESS);
    }
    for (mutation = WrongGuard; mutation <= RuntimeHigh; mutation++)
      assert(simulate(TRUE) == EFI_COMPROMISED_DATA);
    mutation = Normal;
    // Move each guard by one page without changing the reserved total.
    for (UINTN j = 0; j < 31; j++) {
      move_guard = 0xa0000000ULL + j * SIZE_16MB;
      assert(simulate(TRUE) == EFI_COMPROMISED_DATA);
    }
    move_guard = 0;
  }
  for (mutation = Duplicate; mutation <= WrongFixed; mutation++)
    assert(simulate(FALSE) == EFI_COMPROMISED_DATA && simulate(TRUE) == EFI_COMPROMISED_DATA);
  mutation = Normal;
  for (UINTN i = 0; i < 31; i++) {
    move_guard = 0x80b00000ULL + i * SIZE_16MB;
    assert(simulate(FALSE) == EFI_COMPROMISED_DATA && simulate(TRUE) == EFI_COMPROMISED_DATA);
  }
  mode[0] = '3';
  assert(simulate(FALSE) == EFI_INVALID_PARAMETER && simulate(TRUE) == EFI_INVALID_PARAMETER);
  puts("AAVMF split-band and prefix fixtures: six maps, moved guards, historical exclusions and SSMR checked.");
  return 0;
}
