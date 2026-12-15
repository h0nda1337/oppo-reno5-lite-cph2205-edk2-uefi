/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the AAVMF fixture against synthetic maps, without backing pages. */
#define TEST_RESERVE_MIB 400
#define TEST_FENCE_CANDIDATES 1
#define TEST_RESERVE_FIRST_TAIL 0
#define TEST_SPLIT_BAND 1
#include "qemu-hardware/ssmr-reservation.c"
#include <assert.h>
#include <stdio.h>

static CHAR16 mode[] = L"0";
static CHAR16 *argv[] = {L"RESERVE.EFI", mode};
static EFI_SHELL_PARAMETERS_PROTOCOL parameters = {.Argv = argv, .Argc = 2};
static EFI_MEMORY_DESCRIPTOR entries[129];
static UINTN count;
static UINT64 cursor, move_guard;
static enum { Normal, Duplicate, Missing, BadCache, Runtime, Specific, Persistent, Overflow,
              RuntimeFixed, RuntimeGuard, MissingFixed, WrongFixed, Reverse } mutation;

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
  if (base == 0x7fac0000) {
    assert(!count && pages == SIZE_1MB / EFI_PAGE_SIZE && type == EfiReservedMemoryType);
    return EFI_SUCCESS;
  }
  assert(where == AllocateAddress && cursor <= base && pages);
  if (base == move_guard) base += EFI_PAGE_SIZE;
  if (cursor < base) append(base, EfiConventionalMemory);
  append(base + pages * EFI_PAGE_SIZE, type);
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI get_map(UINTN *bytes, EFI_MEMORY_DESCRIPTOR *map, UINTN *key,
                               UINTN *stride, UINT32 *version)
{
  assert(cursor == 0xa0000000 && count < ARRAY_SIZE(entries) && (count + 1) * sizeof(*map) <= *bytes);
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
  return EFI_SUCCESS;
}

static EFI_STATUS simulate(void)
{
  EFI_BOOT_SERVICES boot = {.HandleProtocol = get_args, .AllocatePages = allocate, .GetMemoryMap = get_map};
  count = 0;
  cursor = 0x80000000;
  return SplitBand(NULL, &boot);
}

int main(void)
{
  for (int i = 0; i <= 2; i++) {
    mode[0] = '0' + i;
    mutation = Normal;
    assert(simulate() == EFI_SUCCESS);
    mutation = Reverse;
    assert(simulate() == EFI_SUCCESS);
  }
  for (mutation = Duplicate; mutation <= WrongFixed; mutation++)
    assert(simulate() == EFI_COMPROMISED_DATA);
  mutation = Normal;
  for (UINTN i = 0; i < 31; i++) {
    move_guard = 0x80b00000ULL + i * SIZE_16MB;
    assert(simulate() == EFI_COMPROMISED_DATA);
  }
  mode[0] = '3';
  assert(simulate() == EFI_INVALID_PARAMETER);
  puts("AAVMF split-band fixture: three maps in both orders, 31 moved guards and malformed maps checked.");
  return 0;
}
