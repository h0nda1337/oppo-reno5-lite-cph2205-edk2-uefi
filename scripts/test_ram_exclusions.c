/* SPDX-License-Identifier: BSD-2-Clause */
/* Model addresses only. The sole memory read by the callbacks is test data. */
#include "RamExclusions.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// Independent, exclusive ends for fixed SSPM, the withheld band and SSMR.
static const struct {
  UINT64 start, end;
  EFI_GCD_MEMORY_TYPE type;
} zones[] = {
  {0x7fac0000, 0x7fbc0000, EfiGcdMemoryTypeReserved},
  {0x80000000, 0xa0000000, EfiGcdMemoryTypeNonExistent},
  {0x1a6000000ULL, 0x1bf000000ULL, EfiGcdMemoryTypeReserved},
#ifdef OPPO_LINUX_EDGE_LAB
  {0x1bffff000ULL, 0x1c0000000ULL, EfiGcdMemoryTypeReserved},
#ifdef OPPO_LINUX_SLOT_LAB
  {0x42c80000, 0x43000000, EfiGcdMemoryTypeNonExistent},
  {0x47000000, 0x47c80000, EfiGcdMemoryTypeNonExistent},
#endif
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
#define GUARD(I) {0xa0000000ULL+(I)*SIZE_16MB,0xa0010000ULL+(I)*SIZE_16MB,EfiGcdMemoryTypeNonExistent}
  GUARD(0),GUARD(1),GUARD(2),GUARD(3),GUARD(4),GUARD(5),GUARD(6),GUARD(7),GUARD(8),GUARD(9),
  GUARD(10),GUARD(11),GUARD(12),GUARD(13),GUARD(14),GUARD(15),GUARD(16),GUARD(17),GUARD(18),GUARD(19),
  GUARD(20),GUARD(21),GUARD(22),GUARD(23),GUARD(24),GUARD(25),GUARD(26),GUARD(27),GUARD(28),GUARD(29),
  {0xbe000000,0xbe600000,EfiGcdMemoryTypeNonExistent},
  {0xbf000000,0xbf600000,EfiGcdMemoryTypeNonExistent},
#undef GUARD
#endif
};

typedef struct {
  EFI_HOB_HANDOFF_INFO_TABLE phit;
  EFI_HOB_RESOURCE_DESCRIPTOR fixed, high, other;
#ifdef OPPO_LINUX_EDGE_LAB
  EFI_HOB_RESOURCE_DESCRIPTOR dramc;
#endif
  EFI_HOB_MEMORY_ALLOCATION allocation;
  EFI_HOB_GENERIC_HEADER end;
} HOBS;

static HOBS hobs;
static UINT64 limit, last, badPage, badPar;
static UINTN parCalls, gcdCalls;
static BOOLEAN split, allowPar;
static UINT8 seen[ARRAY_SIZE(zones)][SIZE_512MB / EFI_PAGE_SIZE];
static UINT64 badGcd;
static enum { Good, Missing, WrongType, Future, Empty, Stale, Runtime, Overflow } fault;

static EFI_HOB_RESOURCE_DESCRIPTOR resource(UINT64 start, UINT64 end)
{
  return (EFI_HOB_RESOURCE_DESCRIPTOR){
    .Header = {EFI_HOB_TYPE_RESOURCE_DESCRIPTOR, sizeof(EFI_HOB_RESOURCE_DESCRIPTOR), 0},
    .ResourceType = EFI_RESOURCE_MEMORY_RESERVED,
    .PhysicalStart = start, .ResourceLength = end - start
  };
}

static void reset_hobs(void)
{
  hobs = (HOBS){
    .phit = {.Header = {EFI_HOB_TYPE_HANDOFF, sizeof(hobs.phit), 0},
             .Version = EFI_HOB_HANDOFF_TABLE_VERSION, .EfiEndOfHobList = (UINTN)&hobs.end},
    .fixed = resource(zones[0].start, zones[0].end),
    .high = resource(zones[2].start, zones[2].end),
#ifdef OPPO_LINUX_EDGE_LAB
    .dramc = resource(zones[3].start, zones[3].end),
#endif
    .other = resource(0x43000000, 0x47000000),
    .allocation = {.Header = {EFI_HOB_TYPE_MEMORY_ALLOCATION, sizeof(hobs.allocation), 0},
                   .AllocDescriptor = {.MemoryBaseAddress = 0x43000000, .MemoryLength = EFI_PAGE_SIZE,
                                       .MemoryType = EfiBootServicesData}},
    .end = {EFI_HOB_TYPE_END_OF_HOB_LIST, sizeof(hobs.end), 0}
  };
  hobs.other.ResourceType = EFI_RESOURCE_SYSTEM_MEMORY;
  limit = (UINTN)(&hobs.end + 1);
}

static UINTN zone_at(UINT64 address)
{
  for (UINTN i = 0; i < ARRAY_SIZE(zones); ++i)
    if (address >= zones[i].start && address < zones[i].end) return i;
  assert(0 && "query outside the exclusions");
  return 0;
}

// Return a descriptor larger than the zone or a pair split at its last
// page. The second descriptor must be checked even after a valid prefix.
static EFI_STATUS EFIAPI gcd(EFI_PHYSICAL_ADDRESS address, EFI_GCD_MEMORY_SPACE_DESCRIPTOR *out)
{
  UINTN i = zone_at(address);
  UINT64 start = zones[i].start - EFI_PAGE_SIZE, end = zones[i].end + EFI_PAGE_SIZE;
  if (split) {
    UINT64 cut = zones[i].end - EFI_PAGE_SIZE;
    if (address < cut) end = cut;
    else start = cut;
  }
  assert(!parCalls && ++gcdCalls <= 2 * ARRAY_SIZE(zones));
  *out = (EFI_GCD_MEMORY_SPACE_DESCRIPTOR){
    .BaseAddress = start, .Length = end - start, .GcdMemoryType = zones[i].type,
    .Capabilities = EFI_MEMORY_RUNTIME // Not an active attribute.
  };
  if (address == badGcd) {
    switch (fault) {
      case Good: break;
      case Missing: return EFI_NOT_FOUND;
      case WrongType:
        out->GcdMemoryType = i == 1 ? EfiGcdMemoryTypeReserved : EfiGcdMemoryTypeSystemMemory;
        break;
      case Future: out->BaseAddress = address + 1; break;
      case Empty: out->Length = 0; break;
      case Stale: out->BaseAddress = address - 1; out->Length = 1; break;
      case Runtime: out->Attributes = EFI_MEMORY_RUNTIME; break;
      case Overflow: out->Length = MAX_UINT64; break;
    }
  }
  return EFI_SUCCESS;
}

static EFI_DXE_SERVICES dxe = {.GetMemorySpaceDescriptor = gcd};

static UINT64 read_par(UINT64 page)
{
  // A one-page DRAMC region does not admit an internal page split.
  UINTN expected = ARRAY_SIZE(zones);
  if (split) {
    for (UINTN i = 0; i < ARRAY_SIZE(zones); ++i)
      if (zones[i].end - zones[i].start > EFI_PAGE_SIZE) ++expected;
  }
  assert(allowPar && gcdCalls == expected);
  assert(!(page & EFI_PAGE_MASK));
  UINTN i = zone_at(page), index = (page - zones[i].start) >> EFI_PAGE_SHIFT;
  assert(!seen[i][index]);
  seen[i][index] = 1;
  parCalls++;
  // Rotate through translation faults at levels 0..3.
  return page == badPage ? badPar : 1 | ((4 + index % 4) << 1);
}

static const CHAR8 *check(BOOLEAN allow)
{
  gcdCalls = parCalls = 0;
  allowPar = allow;
  if (allow) memset(seen, 0, sizeof seen);
  return OppoCheckRamExclusions(&hobs.phit.Header, limit, &dxe, read_par, &last);
}

static void accepted(void)
{
  assert(!check(TRUE) && !last);
  // Every page once, including the last page on each side of 4 GiB.
  UINTN pages = (1 + 512 + 400) * 256;
#ifdef OPPO_LINUX_EDGE_LAB
  ++pages;
#ifdef OPPO_LINUX_SLOT_LAB
  pages += 16 * 256;
#endif
#endif
#ifdef OPPO_LINUX_PREFIX_LAB
  pages += 30 * 16 + 2 * 6 * 256;
#endif
  assert(parCalls == pages);
}

static void reject_hobs(void)
{
  const CHAR8 *error = check(FALSE);
  assert(error && !strcmp(error, "excluded HOB") && !gcdCalls && !parCalls);
  reset_hobs();
}

static void test_hobs(void)
{
  reset_hobs();
  const EFI_HOB_GENERIC_HEADER *head = &hobs.phit.Header;
  EFI_DXE_SERVICES empty = {0};
  assert(OppoCheckRamExclusions(NULL, limit, &dxe, read_par, &last));
  assert(OppoCheckRamExclusions(head, limit, NULL, read_par, &last));
  assert(OppoCheckRamExclusions(head, limit, &empty, read_par, &last));
  assert(OppoCheckRamExclusions(head, limit, &dxe, NULL, &last));
  assert(OppoCheckRamExclusions(head, limit, &dxe, read_par, NULL));
  assert(OppoCheckRamExclusions((const VOID *)((UINTN)head + 1), limit, &dxe, read_par, &last));
  assert(!gcdCalls && !parCalls);
  limit = (UINTN)head; reject_hobs();
  limit = (UINTN)head + sizeof(hobs.phit) - 1; reject_hobs();
  limit--; reject_hobs();
  hobs.end.HobType = EFI_HOB_TYPE_UNUSED; reject_hobs();
  hobs.end.HobLength = 0; reject_hobs();
  hobs.phit.Header.HobType = EFI_HOB_TYPE_UNUSED; reject_hobs();
  hobs.phit.Header.HobLength -= 8; reject_hobs();
  hobs.fixed.Header.HobLength--; reject_hobs();
  hobs.high.Header.HobLength -= 8; reject_hobs();
  hobs.allocation.Header.HobLength -= 8; reject_hobs();
  hobs.other.ResourceLength = MAX_UINT64; reject_hobs();
  hobs.allocation.AllocDescriptor.MemoryLength = MAX_UINT64; reject_hobs();

  for (UINTN i = 0; i < ARRAY_SIZE(zones); ++i) {
    UINT64 start = zones[i].start, end = zones[i].end;
    EFI_HOB_MEMORY_ALLOCATION_HEADER *a = &hobs.allocation.AllocDescriptor;
    // Touching from outside is allowed. One byte past either boundary is not.
    hobs.other = resource(end, end + EFI_PAGE_SIZE);
    a->MemoryBaseAddress = start - EFI_PAGE_SIZE;
    // In PREFIX the 512 MiB band and the first guard are adjacent.
#ifdef OPPO_LINUX_PREFIX_LAB
    if (i == 1 || i == 3) { reject_hobs(); }
    else
#endif
    {
      accepted();
      a->MemoryLength++; reject_hobs();
    }
    a->MemoryBaseAddress = end - 1;
    a->MemoryType = EfiConventionalMemory; reject_hobs();
    hobs.other = resource(start - EFI_PAGE_SIZE, start + 1); reject_hobs();
    hobs.other = resource(end - 1, end + EFI_PAGE_SIZE);
    hobs.other.ResourceType = EFI_RESOURCE_SYSTEM_MEMORY; reject_hobs();
    hobs.other = resource(start, end); reject_hobs(); // Duplicate or forbidden band.
    if (zones[i].type == EfiGcdMemoryTypeNonExistent) continue;
    EFI_HOB_RESOURCE_DESCRIPTOR *r = i == 0 ? &hobs.fixed : &hobs.high;
#ifdef OPPO_LINUX_EDGE_LAB
    if (i == 3) r = &hobs.dramc;
#endif
    r->Header.HobType = EFI_HOB_TYPE_UNUSED; reject_hobs();
    r->ResourceType = EFI_RESOURCE_SYSTEM_MEMORY; reject_hobs();
    r->ResourceLength--; reject_hobs();
    r->ResourceLength++; reject_hobs();
    r->PhysicalStart++; reject_hobs();
    if (end - start == EFI_PAGE_SIZE) continue;
    r->ResourceLength -= EFI_PAGE_SIZE;
    hobs.other = resource(end - EFI_PAGE_SIZE, end); reject_hobs();
  }
}

static void test_gcd(void)
{
  split = TRUE;
  accepted();
  for (UINTN i = 0; i < ARRAY_SIZE(zones); ++i) {
    badGcd = zones[i].end - EFI_PAGE_SIZE;
    for (fault = Missing; fault <= Overflow; ++fault) {
      const CHAR8 *error = check(FALSE);
      assert(error && !strcmp(error, "excluded GCD") && last == badGcd && !parCalls);
    }
  }
  fault = Good;
}

static void test_translation(void)
{
  for (UINTN par = 0; par < 1024; ++par) {
    UINTN fst = (par >> 1) & 63;
    assert(OppoTranslationAbsent(par) == ((par & 1) && !(par & 0x300) && fst >= 4 && fst <= 7));
  }
  for (UINTN i = 0; i < ARRAY_SIZE(zones); ++i) {
    UINT64 pages[] = {zones[i].start, (zones[i].start + zones[i].end) / 2, zones[i].end - EFI_PAGE_SIZE};
    for (UINTN p = 0; p < ARRAY_SIZE(pages); ++p) {
      badPage = pages[p] & ~(UINT64)EFI_PAGE_MASK;
      UINT64 invalid[] = {0xff00000000000000ULL | badPage, 0, 1, 1 | (13 << 1),
                          1 | (5 << 1) | BIT8, 1 | (5 << 1) | BIT9};
      for (UINTN j = 0; j < ARRAY_SIZE(invalid); ++j) {
        badPar = invalid[j];
        const CHAR8 *error = check(TRUE);
        assert(error && !strcmp(error, "excluded MMU") && last == badPage && parCalls);
      }
    }
  }
}

int main(void)
{
  test_hobs();
  test_gcd();
  test_translation();
#if defined(OPPO_LINUX_SLOT_LAB)
  puts("RAM exclusions passed including both image guards, 237825 simulated pages.");
#elif defined(OPPO_LINUX_EDGE_LAB)
  puts("RAM exclusions passed including the final DRAMC page, 233729 simulated pages.");
#elif defined(OPPO_LINUX_PREFIX_LAB)
  puts("RAM exclusions passed: 35 exclusions, 237280 simulated pages.");
#else
  puts("RAM exclusions passed: fixed SSPM, withheld band and high SSMR, 233728 simulated pages.");
#endif
  return 0;
}
