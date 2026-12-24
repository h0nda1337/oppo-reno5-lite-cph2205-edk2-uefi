/* SPDX-License-Identifier: BSD-2-Clause */
/* Validate AAVMF boundaries without any allocation or access to physical RAM. */
#define TEST_RESERVE_MIB 400
#define TEST_FENCE_CANDIDATES 1
#define TEST_RESERVE_FIRST_TAIL 0
#define TEST_SPLIT_BAND 1
#define TEST_PREFIX_MIB 1
#define TEST_HIGH_GAP 1
#define TEST_RANK 1
#define TEST_RANK_EDGES 1
#include "qemu-hardware/ssmr-reservation.c"
#include <assert.h>
#include <stdio.h>

static void verify(UINT64 start, UINT64 end, UINTN release)
{
  const UINT64 forbidden[] = { EFI_MEMORY_RUNTIME, EFI_MEMORY_NV, EFI_MEMORY_SP,
                               EFI_MEMORY_WP, EFI_MEMORY_RO, EFI_MEMORY_RP };
  for (UINTN mode = 0; mode < 3; ++mode) {
    EDGE_WINDOW edge = {start, end, release, 0};
    EFI_MEMORY_DESCRIPTOR d = { .PhysicalStart = start - EFI_PAGE_SIZE,
      .Type = mode >= release ? EfiConventionalMemory : EfiUnusableMemory,
      .Attribute = EFI_MEMORY_WB };
    assert(CheckEdge(&d, start, mode, &edge) && !edge.Covered);
    assert(CheckEdge(&d, start + EFI_PAGE_SIZE, mode, &edge));
    d.PhysicalStart = start + EFI_PAGE_SIZE;
    assert(CheckEdge(&d, end + EFI_PAGE_SIZE, mode, &edge));
    assert(edge.Covered == end - start);
    d.PhysicalStart = start;
    for (UINTN i = 0; i < ARRAY_SIZE(forbidden); ++i) {
      if (mode < release && i >= 3) continue;
      d.Attribute = EFI_MEMORY_WB | forbidden[i];
      assert(!CheckEdge(&d, end, mode, &edge));
    }
    if (mode >= release) {
      d.Attribute = EFI_MEMORY_UC;
      assert(!CheckEdge(&d, end, mode, &edge));
    }
    d.Attribute = EFI_MEMORY_WB;
    d.Type = mode < release ? EfiConventionalMemory : EfiUnusableMemory;
    assert(!CheckEdge(&d, end, mode, &edge));
    assert(edge.Covered == end - start);
  }
}

int main(void)
{
  verify(0x40880000ULL, 0x42080000ULL, 1);
  verify(0x42080000ULL, 0x42c80000ULL, 2);
  verify(0xffff6000ULL, 0x100000000ULL, 2);
  verify(0x1bf044000ULL, 0x1bffff000ULL, 1);
  verify(0x1bffff000ULL, 0x1c0000000ULL, 3);
  puts("PASS AAVMF edge clipping, access attributes and permanent DRAMC exclusion");
  return 0;
}
