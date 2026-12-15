/* SPDX-License-Identifier: BSD-2-Clause */
#include <Library/OppoMemoryPlanLib.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "qemu-hardware/linux-cma-geometry.h"

static const OPPO_MEMORY_RANGE image = {0x40080000, 0x800000};
static const OPPO_MEMORY_RANGE pool = {0x43000000, 0x4000000};

static EFI_MEMORY_DESCRIPTOR descriptor(UINT32 type, OPPO_MEMORY_RANGE r)
{
  assert((r.Base & EFI_PAGE_MASK) == 0 && (r.Length & EFI_PAGE_MASK) == 0);
  return (EFI_MEMORY_DESCRIPTOR){.Type = type, .PhysicalStart = r.Base,
                                .NumberOfPages = r.Length / EFI_PAGE_SIZE};
}

static void check_candidate_geometry(void)
{
  EFI_MEMORY_DESCRIPTOR map[26];
  struct linux_efi_kib report = {0};
  for (unsigned i = 0; i < 25; ++i)
    map[i] = descriptor(EfiConventionalMemory, (OPPO_MEMORY_RANGE){0xa0000000ULL + i * SIZE_16MB, 6 * SIZE_1MB});
  project_candidates(map, 24, &report);
  assert(report.candidate_absent == 317440 && report.candidate_reachable == 0);
  project_candidates(map, 25, &report);
  assert(report.candidate_absent == 317440 && report.candidate_reachable == 256000);
  // Explicitly reserved pages in the proposed tail stay reserved. A single
  // page breaks the only 25-block run, regardless of descriptor ordering.
  map[25] = descriptor(EfiReservedMemoryType, (OPPO_MEMORY_RANGE){0xa0600000, EFI_PAGE_SIZE});
  project_candidates(map, 26, &report);
  assert(report.candidate_absent == 317436 && report.candidate_reachable == 0);
  map[25].Type = EfiRuntimeServicesData; // non-reserved types overestimate possible CMA
  project_candidates(map, 26, &report);
  assert(report.candidate_absent == 317436 && report.candidate_reachable == 256000);
  // A pool can reach a single tail from beyond either end of the group.
  const UINT64 starts[] = {0x88000000, 0xbe000000};
  for (unsigned i = 0; i < 2; ++i) {
    map[0] = descriptor(EfiConventionalMemory, (OPPO_MEMORY_RANGE){starts[i], OPPO_SSMR_SIZE});
    project_candidates(map, 1, &report);
    assert(report.candidate_absent == 307200 && report.candidate_reachable == 10240);
  }
}

static void rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                     const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_MEMORY_INVENTORY actual, original;
  memset(&original, 0xa5, sizeof original);
  memcpy(&actual, &original, sizeof actual);
  assert(OppoInspectLkMemory(view, handoff, early, &actual) != EFI_SUCCESS);
  assert(memcmp(&actual, &original, sizeof actual) == 0);
}

static size_t property_offset(const OPPO_FDT_VIEW *view, const char *name)
{
  const void *value;
  UINT32 size;
  assert(OppoFdtProperty(view, "/memory", name, &value, &size) == EFI_SUCCESS);
  return (const UINT8 *)value - view->Data;
}

static void synthetic(UINT8 *raw, UINTN bytes, OPPO_FDT_VIEW *view,
                      OPPO_BOOT_HANDOFF *handoff, OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_MEMORY_INVENTORY result;
  assert(OppoInspectLkMemory(view, handoff, early, &result) == EFI_SUCCESS);
  assert(result.FreeCount == 2 && result.OwnerCount == 1 && result.RankCount == 2);
  assert(result.InstalledBytes == 6ULL << 30);
  // Eight high pages, minus the one intersecting a one-byte TEE reservation.
  assert(result.HighBytesAfterFixed == 0x7000);
  assert(result.LargestHighExtent.Base == 0x120003000 && result.LargestHighExtent.Length == 0x5000);

  size_t blocks = property_offset(view, "mblock_info");
  size_t ranks = property_offset(view, "orig_dram_info");
  size_t tee = property_offset(view, "tee_reserved_mem");
  struct change { size_t offset; UINT64 value; size_t size; };
  const struct change cases[] = {
    {blocks, 129, 4}, {blocks + 3080, 0, 4}, {blocks + 3084, 1, 4},
    {blocks + 3088, 129, 4}, {blocks + 48, 0, 4}, {blocks + 3096, 0x120000000, 8},
    {blocks + 32, MAX_UINT64 - 5, 8}, {blocks + 8, 0x120000001, 8},
    {ranks, 0, 4}, {ranks + 24, 0x50000000, 8}, {ranks + 32, 0xff000000, 8},
    {tee, MAX_UINT64, 8}
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    const struct change *c = &cases[i];
    UINT8 saved[8];
    memcpy(saved, raw + c->offset, c->size);
    for (size_t j = 0; j < c->size; j++) raw[c->offset + j] = (UINT8)(c->value >> (8*j));
    assert(OppoFdtOpen(raw, bytes, view));
    rejected(view, handoff, early);
    memcpy(raw + c->offset, saved, c->size);
  }
  assert(OppoFdtOpen(raw, bytes, view));
  // Unsorted FDT banks split one LK rank. Introducing a hole must be detected.
  handoff->RamCount = 3;
  handoff->Ram[0] = (OPPO_MEMORY_RANGE){0x100000000, 0xc0000000};
  handoff->Ram[1] = (OPPO_MEMORY_RANGE){0x40000000, 0x80000000};
  handoff->Ram[2] = (OPPO_MEMORY_RANGE){0xc0000000, 0x40000000};
  assert(OppoInspectLkMemory(view, handoff, early, &result) == EFI_SUCCESS);
  handoff->Ram[0].Base++;
  rejected(view, handoff, early);
  handoff->Ram[0].Base -= 2;
  rejected(view, handoff, early);
}

static void write_le(UINT8 *p, UINT64 value, UINTN bytes)
{
  for (UINTN i = 0; i < bytes; i++) p[i] = (UINT8)(value >> (8*i));
}

static void lab_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                         const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN actual, original;
  memset(&original, 0xa5, sizeof original);
  memcpy(&actual, &original, sizeof actual);
  assert(OppoPlanLkDiagnosticMemory(view, handoff, early, &actual) != EFI_SUCCESS);
  assert(memcmp(&actual, &original, sizeof actual) == 0);
  assert(OppoPlanLkOsMemory(view, handoff, early, &actual) != EFI_SUCCESS);
  assert(memcmp(&actual, &original, sizeof actual) == 0);
}

static void check_os_plan(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early, const OPPO_ADDITIONAL_MEMORY_PLAN *gaps)
{
  OPPO_ADDITIONAL_MEMORY_PLAN windows, combined;
  assert(OppoPlanLkDiagnosticMemory(view, handoff, early, &windows) == EFI_SUCCESS);
  assert(OppoPlanLkOsMemory(view, handoff, early, &combined) == EFI_SUCCESS);
  assert(combined.TotalBytes == windows.TotalBytes + gaps->TotalBytes);
  assert(combined.Count == windows.Count + gaps->Count);
  UINTN w = 0, g = 0;
  for (UINTN i = 0; i < combined.Count; i++) {
    OPPO_MEMORY_RANGE expected;
    if (g == gaps->Count || (w < windows.Count && windows.Free[w].Base < gaps->Free[g].Base)) {
      expected = windows.Free[w++];
    } else {
      expected = gaps->Free[g++];
    }
    assert(combined.Free[i].Base == expected.Base && combined.Free[i].Length == expected.Length);
    if (i) assert(combined.Free[i-1].Base + combined.Free[i-1].Length <= expected.Base);
  }
}

static void check_tail_plan(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                            const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_RESERVATION_REVIEW review;
  OPPO_ADDITIONAL_MEMORY_PLAN plan;
  assert(OppoReviewLkReservations(view, handoff, early, &review) == EFI_SUCCESS);
  assert(review.CompleteTailMask == 0x7fffffff && review.FreeTailBytes == 317440ULL * 1024);
  assert(OppoPlanLkTailMemory(view, handoff, early, &plan) == EFI_SUCCESS);
  assert(plan.Count == 31 && plan.TotalBytes == review.FreeTailBytes);
  for (UINTN i = 0; i < plan.Count; i++) {
    assert(plan.Free[i].Base == 0xa0600000ULL + i * SIZE_16MB);
    assert(plan.Free[i].Length == 10 * SIZE_1MB);
  }
}

static void tail_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN actual, original;
  memset(&original, 0xa5, sizeof original);
  memcpy(&actual, &original, sizeof actual);
  assert(OppoPlanLkTailMemory(view, handoff, early, &actual) != EFI_SUCCESS);
  assert(memcmp(&actual, &original, sizeof actual) == 0);
}

static void tail_profile_tests(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                               const OPPO_EARLY_MEMORY_PLAN *early)
{
  const char *cma = "/reserved-memory/ssmr-reserved-cma_memory";
  const char *consys = "/reserved-memory/consys-reserve-memory";
  const void *value, *other;
  UINT32 size;
  assert(OppoFdtUniquePhandle(view, 0x1234)); // Both aliases on the same node.
  assert(!OppoFdtUniquePhandle(view, 0) && !OppoFdtUniquePhandle(view, MAX_UINT32));
  assert(!OppoFdtUniquePhandle(view, 0x5678));
  // Create a conflicting alias on CMA, then a duplicate owner outside CMA.
  for (unsigned i = 0; i < 2; i++) {
    assert(OppoFdtProperty(view, i ? "/psci" : cma, i ? "phandle" : "linux,phandle",
                           &value, &size) == EFI_SUCCESS && size == 4);
    UINT8 *handle = raw + ((const UINT8 *)value - view->Data);
    handle[3] ^= 1;
    assert(!OppoFdtUniquePhandle(view, 0x1234));
    tail_rejected(view, handoff, early);
    handle[3] ^= 1;
  }
  // Retarget the placeholder's FDT name offset to the other node's flag.
  // This tests the planner directly even if the initial parser is bypassed.
  for (unsigned i = 0; i < 2; i++) {
    assert(OppoFdtProperty(view, i ? consys : cma, "test-flag", &value, &size) == EFI_SUCCESS && !size);
    assert(OppoFdtProperty(view, i ? cma : consys, i ? "reusable" : "no-map", &other, &size) == EFI_SUCCESS && !size);
    UINT8 saved[4], *offset = raw + ((const UINT8 *)value - view->Data) - 4;
    memcpy(saved, offset, 4);
    memcpy(offset, (const UINT8 *)other - 4, 4);
    tail_rejected(view, handoff, early);
    memcpy(offset, saved, 4);
  }
}

static void tail_synthetic(UINT8 *raw, UINTN bytes, OPPO_FDT_VIEW *view)
{
  OPPO_BOOT_HANDOFF handoff;
  OPPO_EARLY_MEMORY_PLAN early;
  OPPO_LK_RESERVATION_REVIEW review;
  OPPO_ADDITIONAL_MEMORY_PLAN os;
  UINT8 *blocks = raw + property_offset(view, "mblock_info");
  UINT8 *tee = raw + property_offset(view, "tee_reserved_mem");
  // Keep the high and main low rows from lab_synthetic. Split the first tail
  // across two adjacent, out-of-order records in the first rank.
  const UINT64 split = 0xa0b00000, lower = 0x80000000;
  write_le(blocks, 4, 4);
  write_le(blocks + 32, split, 8);
  write_le(blocks + 40, 0xbffff000 - split, 8);
  write_le(blocks + 80, lower, 8);
  write_le(blocks + 88, split - lower, 8);
  write_le(blocks + 96, 0, 4);
  write_le(blocks + 3096, 0x7e800000, 8);
  write_le(blocks + 3104, SIZE_16MB, 8);
  memcpy(blocks + 3116, "logo_db_addr_pa", sizeof("logo_db_addr_pa"));
  assert(OppoFdtOpen(raw, bytes, view));
  assert(OppoInspectHandoff(raw, bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, FALSE, &early) == EFI_SUCCESS);
  check_tail_plan(view, &handoff, &early);
  tail_profile_tests(raw, view, &handoff, &early);
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &os) == EFI_SUCCESS);
  for (UINTN i = 0; i < os.Count; i++)
    assert(os.Free[i].Base >= 0xbf000000 || os.Free[i].Base + os.Free[i].Length <= 0xa0600000);

  // A page missing, or even a one-byte hole, disqualifies the entire plan.
  const UINT64 holes[] = {EFI_PAGE_SIZE, 1};
  for (UINTN i = 0; i < ARRAY_SIZE(holes); i++) {
    write_le(blocks + 88, split - lower - holes[i], 8);
    assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_SUCCESS);
    assert(review.CompleteTailMask == 0x7ffffffe && review.FreeTailBytes == 317436ULL * 1024);
    tail_rejected(view, &handoff, &early);
  }
  write_le(blocks + 88, split - lower + 1, 8); // Overlapping rows must not double-count.
  tail_rejected(view, &handoff, &early);
  write_le(blocks + 88, split - lower, 8);
  write_le(tee, 0xbe600001, 8); // One byte inside the last tail.
  assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_SUCCESS);
  assert(review.CompleteTailMask == 0x3fffffff && review.FreeTailBytes == 317436ULL * 1024);
  tail_rejected(view, &handoff, &early);
  write_le(tee, 0x120002001ULL, 8);

  OPPO_BOOT_HANDOFF changed = handoff;
  OPPO_EARLY_MEMORY_PLAN protected;
  changed.Reserved[changed.ReservedCount] = (OPPO_MEMORY_RANGE){0xb0600001, 1};
  changed.ReservedFlags[changed.ReservedCount++] = OPPO_RESERVATION_NO_MAP;
  tail_rejected(view, &changed, &early); // A stale Early would hide the new reservation.
  assert(OppoPlanEarlyMemory(&changed, image, pool, FALSE, &protected) == EFI_SUCCESS);
  assert(OppoReviewLkReservations(view, &changed, &protected, &review) == EFI_SUCCESS);
  assert(review.CompleteTailMask == 0x7ffeffff && review.FreeTailBytes == 317436ULL * 1024);
  tail_rejected(view, &changed, &protected);

  // Complete coverage also requires all the other historical evidence.
  blocks[3116] ^= 1;
  tail_rejected(view, &handoff, &early);
  blocks[3116] ^= 1;
  write_le(blocks + 16, 0xbefff000, 8);
  assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_SUCCESS);
  assert(review.CompleteTailMask == 0x7fffffff && review.CompleteFreeClaims == 4);
  tail_rejected(view, &handoff, &early);
  write_le(blocks + 16, 0xc0000000, 8);
  const void *value;
  UINT32 size;
  assert(OppoFdtProperty(view, "/reserved-memory/wifi-reserve-memory", "size", &value, &size) == EFI_SUCCESS);
  assert(size == 8);
  UINT8 *wifi = raw + ((const UINT8 *)value - view->Data);
  wifi[7] ^= 1; // Extends the 6 MiB request into the first byte of a tail.
  tail_rejected(view, &handoff, &early);
  wifi[7] ^= 1;
  changed = handoff;
  changed.ReservedCount = ARRAY_SIZE(changed.Reserved) + 1;
  tail_rejected(view, &changed, &early);
  changed = handoff;
  changed.Reserved[0] = (OPPO_MEMORY_RANGE){MAX_UINT64, 1};
  tail_rejected(view, &changed, &early);
  tail_rejected(NULL, &handoff, &early);
  tail_rejected(view, NULL, &early);
  tail_rejected(view, &handoff, NULL);
  assert(OppoPlanLkTailMemory(view, &handoff, &early, NULL) == EFI_INVALID_PARAMETER);
  check_tail_plan(view, &handoff, &early);
}

static void lab_synthetic(UINT8 *raw, UINTN bytes, OPPO_FDT_VIEW *view)
{
  OPPO_BOOT_HANDOFF handoff;
  OPPO_EARLY_MEMORY_PLAN early;
  OPPO_ADDITIONAL_MEMORY_PLAN plan;
  UINT8 *blocks = raw + property_offset(view, "mblock_info");
  // Unsorted LK records. One byte of TEE memory splits the high window.
  write_le(blocks + 8, 0x100000000ULL, 8);
  write_le(blocks + 16, 0xc0000000, 8);
  write_le(blocks + 24, 1, 4);
  write_le(blocks + 32, 0xd0000000, 8);
  write_le(blocks + 40, 0x30000000, 8);
  write_le(blocks + 48, 1, 4);
  write_le(blocks + 3096, 0x50000000, 8);
  assert(OppoFdtOpen(raw, bytes, view));
  assert(OppoInspectHandoff(raw, bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, FALSE, &early) == EFI_SUCCESS);
  assert(OppoPlanLkDiagnosticMemory(view, &handoff, &early, &plan) == EFI_SUCCESS);
  assert(plan.Count == 3 && plan.TotalBytes == 0xcfff5000ULL);
  assert(plan.Free[0].Base == 0xd0000000 && plan.Free[0].Length == 0x2fff6000);
  assert(plan.Free[1].Base == 0x100000000ULL && plan.Free[1].Length == 0x20002000);
  assert(plan.Free[2].Base == 0x120003000ULL && plan.Free[2].Length == 0x7fffd000);

  // Cut one page off the coverage required for the historical CMA placement.
  write_le(blocks + 16, 0xbefff000, 8);
  lab_rejected(view, &handoff, &early);
  write_le(blocks + 16, 0xc0000000, 8);
  struct field { const char *path, *name; };
  const struct field cases[] = {
    {"/reserved-memory/reserve-memory-sspm_share", "status"},
    {"/reserved-memory/consys-reserve-memory", "alloc-ranges"},
    {"/reserved-memory/wifi-reserve-memory", "size"},
    {"/reserved-memory/ssmr-reserved-cma_memory", "alignment"},
    {"/reserved-memory/ssmr-reserved-cma_memory", "alloc-range"},
    {"/ssmr", "memory-region"},
    {"/ssmr", "status"}
  };
  for (UINTN i = 0; i < ARRAY_SIZE(cases); i++) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, cases[i].path, cases[i].name, &value, &size) == EFI_SUCCESS && size);
    UINT8 *first = raw + ((const UINT8 *)value - view->Data);
    *first ^= 1;
    lab_rejected(view, &handoff, &early);
    *first ^= 1;
  }
  handoff.DynamicReservationCount++;
  lab_rejected(view, &handoff, &early);
  handoff.DynamicReservationCount--;

  // Synthetic free extents and active no-map barriers exercise the same
  // planner as the phone, without storing the private FDT in the repository.
  write_le(blocks + 32, 0x7e000000, 8);
  write_le(blocks + 40, 0x41fff000, 8);
  write_le(blocks + 48, 0, 4);
  assert(OppoFdtOpen(raw, bytes, view));
  assert(OppoInspectHandoff(raw, bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, FALSE, &early) == EFI_SUCCESS);
  assert(OppoPlanLkGapMemory(view, &handoff, &early, &plan) == EFI_SUCCESS);
  assert(plan.Count == 5 && plan.TotalBytes == 10493952);
  // Low gaps are free, but the main low window has no LK record yet.
  OPPO_ADDITIONAL_MEMORY_PLAN combined;
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &combined) == EFI_ACCESS_DENIED);
  write_le(blocks, 3, 4);
  write_le(blocks + 56, 0xd0000000, 8);
  write_le(blocks + 64, 0x30000000, 8);
  write_le(blocks + 72, 1, 4);
  check_os_plan(view, &handoff, &early, &plan);
  OPPO_LK_RESERVATION_REVIEW review;
  assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_SUCCESS);
  assert(review.CompleteFreeClaims == 5 && !review.LogoMatchesAdsp);
  OPPO_LK_RESERVATION_REVIEW before = review;
  // Remove one complete page from CMA and all of the trailing 272 KiB candidate.
  write_le(blocks + 16, 0xbefff000, 8);
  assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_SUCCESS);
  assert(review.CompleteFreeClaims == 4 && review.CandidateLowBytes == before.CandidateLowBytes);
  assert(review.CandidateHighBytes + 272 * 1024 == before.CandidateHighBytes);
  write_le(blocks + 16, 0xc0000000, 8);
  before = review;
  handoff.DynamicReservationCount++;
  assert(OppoReviewLkReservations(view, &handoff, &early, &review) == EFI_UNSUPPORTED);
  assert(memcmp(&review, &before, sizeof review) == 0);
  handoff.DynamicReservationCount--;
  const UINT64 barriers[] = {0x7f800000, 0x7fac0000, 0xbffff000, 0x1bffff000ULL};
  for (UINTN j = 0; j < sizeof barriers / sizeof barriers[0]; j++) {
    UINTN i = 0;
    while (i < handoff.ReservedCount && handoff.Reserved[i].Base != barriers[j]) i++;
    assert(i < handoff.ReservedCount);
    OPPO_ADDITIONAL_MEMORY_PLAN saved = plan;
    handoff.ReservedFlags[i] = OPPO_RESERVATION_BOOT_DATA;
    assert(OppoPlanLkGapMemory(view, &handoff, &early, &plan) == EFI_ACCESS_DENIED);
    assert(memcmp(&saved, &plan, sizeof plan) == 0);
    assert(OppoPlanLkOsMemory(view, &handoff, &early, &plan) == EFI_ACCESS_DENIED);
    assert(memcmp(&saved, &plan, sizeof plan) == 0);
    handoff.ReservedFlags[i] = OPPO_RESERVATION_NO_MAP;
  }
  tail_synthetic(raw, bytes, view);
}

static void run(const char *path, int capture)
{
  FILE *f = fopen(path, "rb");
  assert(f && fseek(f, 0, SEEK_END) == 0);
  long bytes = ftell(f);
  assert(bytes >= 40 && bytes <= 2*1024*1024 && fseek(f, 0, SEEK_SET) == 0);
  UINT8 *raw = malloc((size_t)bytes);
  assert(raw && fread(raw, 1, (size_t)bytes, f) == (size_t)bytes);
  fclose(f);
  OPPO_FDT_VIEW view;
  OPPO_BOOT_HANDOFF handoff;
  OPPO_EARLY_MEMORY_PLAN early;
  assert(OppoFdtOpen(raw, (UINTN)bytes, &view));
  assert(OppoInspectHandoff(raw, (UINTN)bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, FALSE, &early) == EFI_SUCCESS);
  if (capture) {
    OPPO_LK_MEMORY_INVENTORY result;
    assert(OppoInspectLkMemory(&view, &handoff, &early, &result) == EFI_SUCCESS);
    assert(result.RankCount == 2 && result.FreeCount == 14 && result.OwnerCount == 23);
    assert(result.InstalledBytes == 6ULL << 30 && result.HighBytesAfterFixed == 0xbffff000);
    assert(result.LargestHighExtent.Base == 0x100000000 && result.LargestHighExtent.Length == 0xbffff000);
    OPPO_ADDITIONAL_MEMORY_PLAN plan;
    assert(OppoPlanLkDiagnosticMemory(&view, &handoff, &early, &plan) == EFI_SUCCESS);
    assert(plan.Count == 2 && plan.TotalBytes == 0xcfff6000ULL);
    assert(plan.Free[0].Base == 0xd0000000 && plan.Free[0].Length == 0x2fff6000);
    assert(plan.Free[1].Base == 0x100000000ULL && plan.Free[1].Length == 0xa0000000);
    assert(OppoPlanLkGapMemory(&view, &handoff, &early, &plan) == EFI_SUCCESS);
    assert(plan.Count == 5 && plan.TotalBytes == 10493952);
    const UINT64 gap_bases[] = {0x7fa41000, 0xbf600000, 0xbff40000, 0xbfff0000, 0x1bf000000ULL};
    const UINT64 gap_sizes[] = {0x7f000, 0x900000, 0x30000, 0xf000, 0x44000};
    for (UINTN i = 0; i < plan.Count; i++) {
      assert(plan.Free[i].Base == gap_bases[i] && plan.Free[i].Length == gap_sizes[i]);
    }
    // Use the same static-reservation ownership policy as the native OS profile.
    assert(OppoPlanEarlyMemory(&handoff, image, pool, TRUE, &early) == EFI_SUCCESS);
    check_os_plan(&view, &handoff, &early, &plan);
    OPPO_ADDITIONAL_MEMORY_PLAN os;
    assert(OppoPlanLkOsMemory(&view, &handoff, &early, &os) == EFI_SUCCESS);
    UINT64 low = 0, high = 0;
    for (UINTN j = 0; j < os.Count; j++) {
      OPPO_MEMORY_RANGE part = os.Free[j];
      if (part.Base >= (1ULL << 32)) high += part.Length;
      else {
        assert(part.Base + part.Length <= (1ULL << 32));
        low += part.Length;
      }
    }
    assert(os.Count == 7 && low / 1024 == 796368 && high / 1024 == 2621712);
    // Model the reviewed OS RAM extents from this FDT, plus image and pool.
    // The Linux diagnostic makes its own measurement against the final EFI map.
    EFI_MEMORY_DESCRIPTOR modeled[9];
    for (UINTN j = 0; j < os.Count; j++) modeled[j] = descriptor(EfiConventionalMemory, os.Free[j]);
    modeled[7] = descriptor(EfiBootServicesCode, image);
    modeled[8] = descriptor(EfiConventionalMemory, pool);
    struct linux_efi_kib geometry = {0};
    project_candidates(modeled, ARRAY_SIZE(modeled), &geometry);
    assert(geometry.candidate_absent == 317440 && geometry.candidate_reachable == 0);
    puts("Captured plan model: 317440 KiB of proposed tails absent; projected CMA reach 0 KiB.");
    printf("Captured FDT: OS plan %zu extents, %llu low + %llu high = %llu KiB additional RAM.\n",
           (size_t)os.Count, (unsigned long long)(low / 1024), (unsigned long long)(high / 1024),
           (unsigned long long)(os.TotalBytes / 1024));
    OPPO_LK_RESERVATION_REVIEW review;
    assert(OppoReviewLkReservations(&view, &handoff, &early, &review) == EFI_SUCCESS);
    assert(review.CompleteFreeClaims == 5 && review.LogoMatchesAdsp);
    assert(review.CandidateLowBytes == 2703966208ULL && review.CandidateHighBytes == 2684633088ULL);
    check_tail_plan(&view, &handoff, &early);
    puts("Captured FDT: isolated plan covers all 31 tails, 317440 KiB, mask 0x7fffffff.");
    printf("Captured FDT: %u free claims, ADSP overlaps LK logo; low %llu / high %llu candidate bytes.\n",
           review.CompleteFreeClaims, (unsigned long long)review.CandidateLowBytes,
           (unsigned long long)review.CandidateHighBytes);
    // No permanent barrier at the end of rank 1: relocated CMA can cover the high gap.
    OPPO_ADDITIONAL_MEMORY_PLAN original = plan;
    UINTN i = 0;
    while (i < handoff.ReservedCount && handoff.Reserved[i].Base != 0x1bffff000ULL) i++;
    assert(i < handoff.ReservedCount);
    handoff.ReservedFlags[i] = OPPO_RESERVATION_BOOT_DATA;
    assert(OppoPlanLkGapMemory(&view, &handoff, &early, &plan) == EFI_ACCESS_DENIED);
    assert(memcmp(&original, &plan, sizeof plan) == 0);
    assert(OppoPlanLkOsMemory(&view, &handoff, &early, &plan) == EFI_ACCESS_DENIED);
    assert(memcmp(&original, &plan, sizeof plan) == 0);
    puts("Captured FDT: five independent gaps, 10248 KiB; movable CMA included in proof.");
    puts("Captured FDT: diagnostic plan = 0x2fff6000 low bytes and 0xa0000000 high bytes.");
    puts("Captured FDT: 6 GiB installed; 14 free records, 23 owners; high bytes after fixed exclusions = 0xbffff000.");
  } else {
    synthetic(raw, (UINTN)bytes, &view, &handoff, &early);
    lab_synthetic(raw, (UINTN)bytes, &view);
    puts("Synthetic LK v2: page boundaries, reservations, split/overlapping banks and rejected corruptions passed.");
  }
  free(raw);
}

int main(int argc, char **argv)
{
  assert(argc == 2 || argc == 3);
  check_candidate_geometry();
  run(argv[1], 0);
  if (argc == 3) run(argv[2], 1);
  return 0;
}
