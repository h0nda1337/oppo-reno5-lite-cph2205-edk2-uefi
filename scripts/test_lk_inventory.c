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

static void linux_tail_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                                const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, before, saved;
  memset(&before, 0xa5, sizeof before);
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&plan, &before, sizeof plan);
  memcpy(&tails, &saved, sizeof tails);
  assert(OppoPlanLkLinuxTailMemory(view, handoff, early, &plan, &tails) != EFI_SUCCESS);
  assert(memcmp(&plan, &before, sizeof plan) == 0 && memcmp(&tails, &saved, sizeof tails) == 0);
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &plan, &tails) != EFI_SUCCESS);
  assert(memcmp(&plan, &before, sizeof plan) == 0 && memcmp(&tails, &saved, sizeof tails) == 0);
}

static void projection_rejected(const OPPO_ADDITIONAL_MEMORY_PLAN *control)
{
  OPPO_ADDITIONAL_MEMORY_PLAN output, saved;
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&output, &saved, sizeof output);
  for (unsigned pilot = 0; pilot < 2; pilot++) {
    assert(OppoProjectSspmMemory(control, (BOOLEAN)pilot, &output) != EFI_SUCCESS);
    assert(memcmp(&output, &saved, sizeof output) == 0);
  }
}

// PC model only. Passing a plan into this calculation does not demonstrate
// ownership of the proposed addresses or authorize mapping their contents.
static void check_sspm_projection(const OPPO_ADDITIONAL_MEMORY_PLAN *control)
{
  OPPO_ADDITIONAL_MEMORY_PLAN output, changed, before;
  memcpy(&before, control, sizeof before);
  assert(OPPO_SSPM_PIECE_COUNT == 63 && OPPO_SSPM_PILOT_FIRST == 34 && OPPO_SSPM_PILOT_COUNT == 28);
  assert(OPPO_MAX_ADDITIONAL_RANGES == ARRAY_SIZE(output.Free) && ARRAY_SIZE(output.Free) == 101);
  for (UINTN i = 0; i < 63; i++) {
    OPPO_MEMORY_RANGE piece = OppoSspmPiece(i);
    UINT64 start = 0x80600000ULL + (i / 2) * SIZE_16MB;
    assert(piece.Base == start + (i % 2 ? 0x501000 : 0));
    assert(piece.Length == (i == 62 ? 0x4f0000 : i % 2 ? 0x4ff000 : 0x500000));
  }
  const UINTN invalid[] = {63, 64, MAX_UINTN};
  for (UINTN i = 0; i < ARRAY_SIZE(invalid); i++) {
    OPPO_MEMORY_RANGE piece = OppoSspmPiece(invalid[i]);
    assert(!piece.Base && !piece.Length);
  }
  for (unsigned pilot = 0; pilot < 2; pilot++) {
    UINTN first = pilot ? 34 : 0, count = pilot ? 28 : 63;
    assert(OppoProjectSspmMemory(control, (BOOLEAN)pilot, &output) == EFI_SUCCESS);
    assert(memcmp(control, &before, sizeof before) == 0);
    assert(output.Count == (pilot ? 66U : 101U));
    assert(output.TotalBytes == (pilot ? 3878824ULL : 4057892ULL) * 1024);
    UINT64 end = 0, sum = 0;
    for (UINTN i = 0; i < output.Count; i++) {
      OPPO_MEMORY_RANGE r = output.Free[i];
      OPPO_MEMORY_RANGE expected = i == 0 ? control->Free[0] :
        i <= count ? OppoSspmPiece(first + i - 1) : control->Free[i - count];
      assert(r.Base == expected.Base && r.Length == expected.Length);
      assert(r.Base >= end && r.Length && r.Length <= MAX_UINT64 - r.Base);
      end = r.Base + r.Length;
      sum += r.Length;
    }
    assert(sum == output.TotalBytes);
    projection_rejected(&output); // No second expansion of a projected map.
  }

  projection_rejected(NULL);
  assert(OppoProjectSspmMemory(control, FALSE, NULL) != EFI_SUCCESS);
  memset(&output, 0x5a, sizeof output);
  memcpy(&changed, &output, sizeof changed);
  assert(OppoProjectSspmMemory(control, (BOOLEAN)2, &output) == EFI_INVALID_PARAMETER);
  assert(memcmp(&output, &changed, sizeof output) == 0);
  // Moving even one control range, with count, order and total preserved,
  // must be rejected just like an explicit overlap or a missing page.
  for (UINTN i = 0; i < control->Count; i++) {
    changed = *control;
    changed.Free[i].Base += EFI_PAGE_SIZE;
    projection_rejected(&changed);
  }
  changed = *control;
  changed.Count--;
  projection_rejected(&changed);
  changed.Count = MAX_UINTN;
  projection_rejected(&changed);
  changed = *control;
  changed.TotalBytes += EFI_PAGE_SIZE;
  projection_rejected(&changed);
  changed = *control;
  changed.Free[1].Length -= EFI_PAGE_SIZE;
  changed.TotalBytes -= EFI_PAGE_SIZE;
  projection_rejected(&changed);
  changed.Free[2].Length += EFI_PAGE_SIZE;
  changed.TotalBytes += EFI_PAGE_SIZE;
  projection_rejected(&changed); // Different spans with the original total.
  changed = *control;
  changed.Free[1].Base = 0x91600000;
  projection_rejected(&changed);
  changed = *control;
  changed.Free[1] = control->Free[2];
  projection_rejected(&changed);
  changed.Free[2] = control->Free[1];
  projection_rejected(&changed);

  // Test both partial overlap directions with an otherwise valid control.
  _Alignas(OPPO_ADDITIONAL_MEMORY_PLAN) UINT8 storage[sizeof before + sizeof(UINT64)];
  for (unsigned i = 0; i < 3; i++) {
    void *src = storage + (i == 1 ? sizeof(UINT64) : 0);
    void *dst = storage + (i == 2 ? sizeof(UINT64) : 0);
    UINT8 saved[sizeof storage];
    memset(storage, 0xa5, sizeof storage);
    memcpy(src, control, sizeof before);
    memcpy(saved, storage, sizeof saved);
    for (unsigned pilot = 0; pilot < 2; pilot++) {
      assert(OppoProjectSspmMemory(src, (BOOLEAN)pilot, dst) != EFI_SUCCESS);
      assert(memcmp(storage, saved, sizeof saved) == 0);
    }
  }
}

static void check_linux_tail_plan(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                                  const OPPO_EARLY_MEMORY_PLAN *early)
{
  static const OPPO_MEMORY_RANGE original[] = {
    {0x7fa41000, 0x7f000}, {0xbf600000, 0x900000}, {0xbff40000, 0x30000},
    {0xbfff0000, 0xf000}, {0xd0000000, 0x2fff6000}, {0x100000000ULL, 0xa0000000},
    {0x1bf000000ULL, 0x44000}
  };
  OPPO_ADDITIONAL_MEMORY_PLAN combined, tails, control;
  assert(OppoPlanLkOsMemory(view, handoff, early, &control) == EFI_SUCCESS);
  assert(OppoPlanLkLinuxTailMemory(view, handoff, early, &combined, &tails) == EFI_SUCCESS);
  assert(control.Count == ARRAY_SIZE(original) && control.TotalBytes == 3418080ULL * 1024);
  for (UINTN i = 0; i < control.Count; i++)
    assert(control.Free[i].Base == original[i].Base && control.Free[i].Length == original[i].Length);
  assert(tails.Count == 31 && tails.TotalBytes == 317440ULL * 1024);
  assert(combined.Count == 38 && combined.TotalBytes == 3735520ULL * 1024);
  UINT64 end = 0, total = 0;
  UINTN c = 0, t = 0;
  for (UINTN i = 0; i < combined.Count; i++) {
    OPPO_MEMORY_RANGE r = combined.Free[i];
    assert(r.Base >= end && r.Length && r.Length <= MAX_UINT64 - r.Base);
    end = r.Base + r.Length;
    assert(end <= OPPO_SSMR_BASE || r.Base >= OPPO_SSMR_BASE + OPPO_SSMR_SIZE);
    total += r.Length;
    if (c < control.Count && r.Base == control.Free[c].Base) {
      assert(r.Length == control.Free[c].Length);
      c++;
    } else {
      assert(t < tails.Count && r.Base == 0xa0600000ULL + t * SIZE_16MB && r.Length == 10 * SIZE_1MB);
      assert(r.Base == tails.Free[t].Base && r.Length == tails.Free[t].Length);
      t++;
    }
  }
  assert(total == combined.TotalBytes && c == control.Count && t == tails.Count);
  OPPO_ADDITIONAL_MEMORY_PLAN high, low;
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &high, &low) == EFI_SUCCESS);
  assert(high.Count == 39 && high.TotalBytes == 3833824ULL * 1024);
  assert(high.Free[37].Base == 0x1a0000000ULL && high.Free[37].Length == 96 * SIZE_1MB);
  for (UINTN i = 0; i < combined.Count; i++) {
    OPPO_MEMORY_RANGE r = high.Free[i < 37 ? i : i+1];
    assert(r.Base == combined.Free[i].Base && r.Length == combined.Free[i].Length);
  }
  assert(low.Count == tails.Count && low.TotalBytes == tails.TotalBytes &&
         memcmp(low.Free, tails.Free, low.Count * sizeof(low.Free[0])) == 0);
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, NULL, &low) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &high, NULL) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &high, &high) == EFI_INVALID_PARAMETER);
  puts("High lab plan: 39 ranges, 3833824 KiB, only 98304 KiB added to control, SSMR unchanged.");
  check_sspm_projection(&combined);
}

static void sspm_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_SSPM_REVIEW result, saved;
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&result, &saved, sizeof result);
  assert(OppoReviewLkSspm(view, handoff, early, &result) != EFI_SUCCESS);
  assert(memcmp(&saved, &result, sizeof result) == 0);
  linux_tail_rejected(view, handoff, early);
}

static void sspm_capture(UINT8 *raw, const OPPO_FDT_VIEW *view,
                         const OPPO_BOOT_HANDOFF *handoff, const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_SSPM_REVIEW result;
  assert(OppoReviewLkSspm(view, handoff, early, &result) == EFI_SUCCESS);
  assert(result.FreeBandBytes == 0x20000000ULL);
  assert(result.PilotBytes == 143304ULL * 1024 && result.FullBytes == 322372ULL * 1024);
  sspm_rejected(NULL, handoff, early);
  sspm_rejected(view, NULL, early);
  sspm_rejected(view, handoff, NULL);
  assert(OppoReviewLkSspm(view, handoff, early, NULL) == EFI_INVALID_PARAMETER);

  // Require the whole band, including the first prefix, a prospective
  // guard page, the last short piece and the historical SSPM placement.
  UINT8 *lca = raw + property_offset(view, "lca_reserved_mem");
  UINT8 saved[16];
  memcpy(saved, lca, sizeof saved);
  const UINT64 holes[] = {0x80000000, 0x91b00001, 0x9f600001, 0x9fffffff};
  write_le(lca + 8, 1, 8);
  for (UINTN i = 0; i < ARRAY_SIZE(holes); i++) {
    write_le(lca, holes[i], 8);
    sspm_rejected(view, handoff, early);
  }
  memcpy(lca, saved, sizeof saved);

  // LK owner 11 must be the unmapped, fixed SSPM interval. Shrinking it
  // by one byte is still a valid LK partition but disagrees with its node.
  UINT8 *owner = raw + property_offset(view, "mblock_info") + 3096 + 10 * 152;
  assert(!memcmp(owner + 20, "SSPM-reserved", sizeof("SSPM-reserved")) && owner[16] == 0);
  owner[16] = 1;
  sspm_rejected(view, handoff, early);
  owner[16] = 0;
  owner[20] ^= 1;
  sspm_rejected(view, handoff, early);
  owner[20] ^= 1;
  write_le(owner + 8, SIZE_1MB - 1, 8);
  sspm_rejected(view, handoff, early);
  write_le(owner + 8, SIZE_1MB, 8);

  const char *fixed = "/reserved-memory/mblock-11-SSPM-reserved";
  const char *dynamic = "/reserved-memory/reserve-memory-sspm_share";
  const struct { const char *path, *name; UINT32 offset; } changes[] = {
    {"/chosen", "atag,boot", 8}, {"/chosen", "ccci,modem_info_v2", 0},
    {"/mddriver", "ccci,modem_info_v2", 47}, {fixed, "compatible", 0}, {fixed, "reg", 7},
    {dynamic, "compatible", 0}, {dynamic, "size", 7}, {dynamic, "alignment", 7},
    {dynamic, "alloc-ranges", 15}
  };
  for (UINTN i = 0; i < ARRAY_SIZE(changes); i++) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, changes[i].path, changes[i].name, &value, &size) == EFI_SUCCESS);
    assert(changes[i].offset < size);
    UINT8 *p = raw + ((const UINT8 *)value - view->Data) + changes[i].offset;
    *p ^= 1;
    sspm_rejected(view, handoff, early);
    *p ^= 1;
  }
  assert(OppoReviewLkSspm(view, handoff, early, &result) == EFI_SUCCESS);
  puts("Full FDT: SSPM review only, 512 MiB LK band, 143304 KiB pilot and 322372 KiB full projection.");
}

static void low_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                         const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_LOW_REVIEW low, saved;
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&low, &saved, sizeof low);
  assert(OppoReviewLkLow(view, handoff, early, &low) != EFI_SUCCESS);
  assert(!memcmp(&low, &saved, sizeof low));
}

static void consumers_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                               const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_CONSUMER_REVIEW result, saved;
  memset(&saved, 0xa5, sizeof saved);
  memcpy(&result, &saved, sizeof result);
  low_rejected(view, handoff, early);
  assert(OppoReviewLkConsumers(view, handoff, early, &result) != EFI_SUCCESS);
  assert(memcmp(&result, &saved, sizeof result) == 0);
  OPPO_ADDITIONAL_MEMORY_PLAN combined, tails, before;
  memset(&before, 0x5a, sizeof before);
  combined = tails = before;
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &combined, &tails) != EFI_SUCCESS);
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &combined, &tails) != EFI_SUCCESS);
  assert(memcmp(&combined, &before, sizeof before) == 0 && memcmp(&tails, &before, sizeof before) == 0);
}

static void check_consumers(UINT8 *raw, const OPPO_FDT_VIEW *view,
                              const OPPO_BOOT_HANDOFF *handoff, const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_LK_CONSUMER_REVIEW result;
  assert(OppoReviewLkConsumers(view, handoff, early, &result) == EFI_SUCCESS);
  assert(result.BandBytes == 514048ULL * 1024 && result.PrefixBytes == 182400ULL * 1024);
  assert(result.GuardBytes == 1920ULL * 1024 && result.HistoricalBytes == 12288ULL * 1024);
  assert(result.ScpBytes == 3584ULL * 1024);
  assert(result.HighGapBytes == 98304ULL * 1024 && result.SsmrBytes == 409600ULL * 1024);
  assert(result.BandBytes == result.PrefixBytes + result.GuardBytes + result.HistoricalBytes + 317440ULL * 1024);
  consumers_rejected(NULL, handoff, early);
  consumers_rejected(view, NULL, early);
  consumers_rejected(view, handoff, NULL);
  assert(OppoReviewLkConsumers(view, handoff, early, NULL) == EFI_INVALID_PARAMETER);

  // Check both ends of SCP, the guards, added prefixes, existing tails
  // and both full historical exclusions, including their last bytes.
  const UINT64 holes[] = {
    0x8f000000, 0x8f37ffff, 0xa0000000, 0xa000ffff, 0xa0010000, 0xa05fffff,
    0xa0600000, 0xbd00ffff, 0xbd5fffff, 0xbe000000, 0xbe5fffff, 0xbe600000,
    0xbeffffff, 0xbf000000, 0xbf5fffff,
    0x1a0000000ULL, 0x1a5ffffffULL, 0x1a6000000ULL, 0x1beffffffULL
  };
  UINT8 *lca = raw + property_offset(view, "lca_reserved_mem");
  UINT8 saved[16];
  memcpy(saved, lca, sizeof saved);
  write_le(lca + 8, 1, 8);
  for (UINTN i = 0; i < ARRAY_SIZE(holes); i++) {
    write_le(lca, holes[i], 8);
    consumers_rejected(view, handoff, early);
  }
  memcpy(lca, saved, sizeof saved);

  const char *scp = "/soc/scp@10500000", *adsp = "/soc/adsp@10600000";
  const char *wifi = "/soc/wifi@18000000", *consys = "/soc/consys@18002000";
  const char *wifi_pool = "/reserved-memory/wifi-reserve-memory";
  const char *consys_pool = "/reserved-memory/consys-reserve-memory";
  const char *scp_pool = "/reserved-memory/reserve-memory-scp_share";
  const char *adsp_pool = "/reserved-memory/reserve-memory-adsp_share";
  const struct { const char *path, *name; UINT32 offset; } changes[] = {
    {"/chosen", "atag,boot", 8}, {"/chosen", "atag,boot", 12}, {"/chosen", "atag,mdinfo", 8},
    {"/chosen", "ccci,modem_info_v2", 0}, {"/mddriver", "ccci,modem_info_v2", 47},
    {scp, "compatible", 0}, {scp, "status", 0}, {scp, "scp_mem_key", 0}, {scp, "core_1", 0},
    {scp, "reg", 7}, {scp, "reg", 15},
    {adsp, "compatible", 0}, {adsp, "status", 0}, {adsp, "reg", 7}, {adsp, "reg", 15},
    {wifi, "compatible", 0}, {wifi, "memory-region", 3}, {wifi_pool, "phandle", 3},
    {consys, "compatible", 0}, {consys, "status", 0}, {consys, "memory-region", 3}, {consys_pool, "phandle", 3},
    {wifi_pool, "compatible", 0}, {wifi_pool, "size", 7}, {wifi_pool, "alignment", 7},
    {wifi_pool, "alloc-ranges", 7}, {wifi_pool, "alloc-ranges", 15},
    {consys_pool, "compatible", 0}, {consys_pool, "size", 7}, {consys_pool, "alignment", 7},
    {consys_pool, "alloc-ranges", 7}, {consys_pool, "alloc-ranges", 15},
    {scp_pool, "compatible", 0}, {scp_pool, "size", 7}, {scp_pool, "alignment", 7},
    {scp_pool, "alloc-ranges", 7}, {scp_pool, "alloc-ranges", 15},
    {adsp_pool, "compatible", 0}, {adsp_pool, "size", 7}, {adsp_pool, "alignment", 7},
    {adsp_pool, "alloc-ranges", 7}, {adsp_pool, "alloc-ranges", 15}
  };
  for (UINTN i = 0; i < ARRAY_SIZE(changes); i++) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, changes[i].path, changes[i].name, &value, &size) == EFI_SUCCESS);
    assert(changes[i].offset < size);
    UINT8 *p = raw + ((const UINT8 *)value - view->Data) + changes[i].offset;
    *p ^= 1;
    consumers_rejected(view, handoff, early);
    *p ^= 1;
  }
  assert(OppoReviewLkConsumers(view, handoff, early, &result) == EFI_SUCCESS);
  puts("Consumer inventory only: 182400 KiB of prefixes, 1920 KiB of guards and 3584 KiB SCP.");
}

static void modem_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                           const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, saved;
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&plan, &saved, sizeof plan);
  assert(OppoPlanLkGapMemory(view, handoff, early, &plan) == EFI_ACCESS_DENIED);
  assert(OppoPlanLkOsMemory(view, handoff, early, &plan) == EFI_ACCESS_DENIED);
  assert(!memcmp(&plan, &saved, sizeof saved));
  tail_rejected(view, handoff, early);
  linux_tail_rejected(view, handoff, early);
}

static void recovery_synthetic(UINT8 *raw, const OPPO_FDT_VIEW *view,
                               const OPPO_BOOT_HANDOFF *handoff, const OPPO_EARLY_MEMORY_PLAN *early)
{
  const struct { const char *path, *name; UINT32 size, offset; UINT8 change; } cases[] = {
    {"/chosen", "atag,boot", 16, 8, 2},  // normal boot
    {"/chosen", "atag,boot", 16, 12, 1},
    {"/chosen", "atag,mdinfo", 12, 8, 1},
    {"/chosen", "ccci,modem_info_v2", 48, 0, 1},
    {"/mddriver", "ccci,modem_info_v2", 48, 47, 1}
  };
  for (UINTN i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, cases[i].path, cases[i].name, &value, &size) == EFI_SUCCESS);
    assert(size == cases[i].size);
    UINT8 *data = raw + ((const UINT8 *)value - view->Data);
    data[cases[i].offset] ^= cases[i].change;
    modem_rejected(view, handoff, early);
    data[cases[i].offset] ^= cases[i].change;
    data[-5]--; // Truncate the value without changing the padded FDT structure.
    modem_rejected(view, handoff, early);
    data[-5]++;
  }
  size_t i;
  for (i = 0; i + sizeof("unused@0") <= view->TotalBytes; ++i)
    if (!memcmp(raw + i, "unused@0", sizeof("unused@0"))) break;
  assert(i + sizeof("unused@0") <= view->TotalBytes);
  memcpy(raw + i, "chosen@0", sizeof("chosen@0"));
  modem_rejected(view, handoff, early);
  memcpy(raw + i, "unused@0", sizeof("unused@0"));
  puts("Recovery-only plans rejected non-recovery and conflicting or truncated modem tags.");
}

static void prefix_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                            const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, before;
  memset(&before, 0x5a, sizeof before);
  plan = tails = before;
  assert(OppoPlanLkLinuxPrefixMemory(view, handoff, early, &plan, &tails) != EFI_SUCCESS);
  assert(!memcmp(&plan, &before, sizeof before) && !memcmp(&tails, &before, sizeof before));
}

static void prefix_plan(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                        const OPPO_EARLY_MEMORY_PLAN *early, const OPPO_ADDITIONAL_MEMORY_PLAN *rank)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails;
  assert(OppoPlanLkLinuxPrefixMemory(view, handoff, early, &plan, &tails) == EFI_SUCCESS);
  assert(plan.Count == 70 && plan.TotalBytes == 4278368ULL * 1024);
  assert(tails.Count == 31 && tails.TotalBytes == 317440ULL * 1024);
  UINT64 end = 0, added = 0;
  unsigned control = 0;
  for (UINTN i = 0; i < plan.Count; ++i) {
    OPPO_MEMORY_RANGE r = plan.Free[i];
    assert(r.Base >= end && r.Length);
    end = r.Base + r.Length;
    if (i < 61 && i % 2) {
      assert(r.Base == 0xa0010000ULL + (i / 2) * SIZE_16MB && r.Length == 6080ULL * 1024);
      added += r.Length;
    } else {
      assert(control < rank->Count && !memcmp(&r, &rank->Free[control++], sizeof r));
    }
  }
  assert(control == 40 && added == 182400ULL * 1024);
  assert(OppoPlanLkLinuxPrefixMemory(view, handoff, early, &plan, &plan) == EFI_INVALID_PARAMETER);
  const char *power = "/soc/scpsys@10006000", *spm = "/soc/spm@10006000";
  const char *infra = "/soc/clock-reset-controller@10001000", *radio = "/soc/consys@18002000";
  struct { const char *path, *prop; unsigned offset; } cases[] = {
    {power,"compatible",2}, {power,"#clock-cells",3}, {power,"#power-domain-cells",3}, {power,"phandle",3},
    {power,"reg",7}, {power,"reg",15}, {power,"reg",23}, {power,"reg",31},
    {spm,"reg",7}, {spm,"reg",15}, {spm,"compatible",1},
    {infra,"reg",7}, {infra,"reg",15}, {infra,"compatible",0}, {infra,"#clock-cells",3}, {infra,"phandle",3},
    {radio,"reg",39}, {radio,"reg",47}, {radio,"reg",55}, {radio,"reg",63},
    {radio,"clock-names",0}, {radio,"clocks",3}, {radio,"clocks",7}, {radio,"clocks",11}, {radio,"clocks",15}
  };
  for (UINTN i = 0; i < ARRAY_SIZE(cases); ++i) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, cases[i].path, cases[i].prop, &value, &size) == EFI_SUCCESS);
    assert(size > cases[i].offset);
    UINT8 *p = raw + ((const UINT8 *)value - view->Data) + cases[i].offset;
    *p ^= 1;
    prefix_rejected(view, handoff, early);
    low_rejected(view, handoff, early);
    *p ^= 1;
  }
  UINT8 *lca = raw + property_offset(view, "lca_reserved_mem");
  UINT8 saved[16];
  memcpy(saved, lca, sizeof saved);
  write_le(lca + 8, 1, 8);
  for (UINTN i = 0; i < 30; ++i) {
    for (UINTN j = 0; j < 2; ++j) {
      write_le(lca, (j ? 0xa05fffffULL : 0xa0010000ULL) + i * SIZE_16MB, 8);
      prefix_rejected(view, handoff, early);
    }
  }
  memcpy(lca, saved, sizeof saved);
  assert(OppoPlanLkLinuxPrefixMemory(view, handoff, early, &plan, &tails) == EFI_SUCCESS);
  puts("Prefix plan: 70 ranges, 4278368 KiB, 25 bindings and 60 conflicting locations rejected.");
}

#ifdef OPPO_LINUX_SLOT_LAB
static void slot_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early, const UINT8 *header)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, before;
  memset(&before, 0x36, sizeof before);
  plan = tails = before;
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 64, &plan, &tails) != EFI_SUCCESS);
  assert(!memcmp(&plan, &before, sizeof plan) && !memcmp(&tails, &before, sizeof tails));
}

// Exercise full synthetic and archived FDTs in memory. The three fields
// below come from the historical AP tag mapping, not from a full tag dump.
static void check_modem_headers(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                                const OPPO_EARLY_MEMORY_PLAN *early, const UINT8 *header)
{
  const char *paths[] = {"/chosen", "/mddriver"};
  UINT8 *tags[2], fields[48] = {0};
  write_le(fields, 0xbff60000, 8);
  write_le(fields + 8, 0xb38, 4);
  write_le(fields + 20, 22, 4);
  for (size_t i = 0; i < ARRAY_SIZE(paths); ++i) {
    const void *value;
    UINT32 size;
    assert(OppoFdtProperty(view, paths[i], "ccci,modem_info_v2", &value, &size) == EFI_SUCCESS);
    assert(size == sizeof fields);
    tags[i] = raw + ((const UINT8 *)value - view->Data);
    for (size_t j = 0; j < size; ++j) {
      assert(tags[i][j] == 0);
      tags[i][j] = 1;
      slot_rejected(view, handoff, early, header);
      tags[i][j] = 0;
    }
  }
  assert(tags[0] != tags[1]);
  for (unsigned mask = 1; mask <= 3; ++mask) {
    for (unsigned i = 0; i < ARRAY_SIZE(tags); ++i)
      if (mask & (1U << i)) memcpy(tags[i], fields, sizeof fields);
    modem_rejected(view, handoff, early);
    consumers_rejected(view, handoff, early);
    prefix_rejected(view, handoff, early);
    slot_rejected(view, handoff, early, header);
    for (size_t i = 0; i < ARRAY_SIZE(tags); ++i) memset(tags[i], 0, sizeof fields);
  }
  puts("SLOT rejected 96 single-byte changes and three CCCI combinations before publishing any plan.");
}

static void slot_plan(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                      const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, edges, tails, reference;
  UINT8 header[64] = {0};
  write_le(header, 0xd503201f14000400ULL, 8);
  write_le(header+8, 0x80000, 8);
  write_le(header+16, 0x2c00000, 8);
  write_le(header+56, 0x644d5241, 8);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &edges, &reference) == EFI_SUCCESS);
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 64, &plan, &tails) == EFI_SUCCESS);
  assert(plan.Count == 43 && plan.TotalBytes == 4148980ULL * 1024);
  check_modem_headers(raw, view, handoff, early, header);
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 64, &plan, &tails) == EFI_SUCCESS);
  assert(plan.Free[0].Base == 0x40880000 && plan.Free[0].Length == 36 * SIZE_1MB);
  assert(plan.Free[0].Base + plan.Free[0].Length == 0x42c80000);
  assert(plan.Free[1].Base > pool.Base + pool.Length);
  assert(plan.Count == edges.Count + 1 && !memcmp(plan.Free+1, edges.Free, edges.Count * sizeof(plan.Free[0])));
  assert(!memcmp(&tails, &reference, sizeof tails));
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 63, &plan, &tails) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 64, &plan, &plan) == EFI_INVALID_PARAMETER);
  slot_rejected(view, handoff, early, NULL);
  slot_rejected(NULL, handoff, early, header);
  slot_rejected(view, NULL, early, header);
  slot_rejected(view, handoff, NULL, header);
  for (size_t i = 0; i < sizeof header; ++i) {
    header[i] ^= 1;
    slot_rejected(view, handoff, early, header);
    header[i] ^= 1;
  }
  UINT8 *blocks = raw + property_offset(view, "mblock_info");
  UINT8 *owner = blocks + 3096 + 21 * 152;
  assert(!strcmp((const char *)owner+20, "kernel_addr_mb"));
  for (size_t i = 0; i < 20 + sizeof("kernel_addr_mb"); ++i) {
    owner[i] ^= 1;
    slot_rejected(view, handoff, early, header);
    owner[i] ^= 1;
  }
  UINT8 *other = blocks + 3096 + 20;
  UINT8 saved[sizeof("kernel_addr_mb")];
  memcpy(saved, other, sizeof saved);
  memcpy(other, owner+20, sizeof saved);
  slot_rejected(view, handoff, early, header);
  memcpy(other, saved, sizeof saved);
  const UINT64 holes[] = {0x40080000, 0x4087ffff, 0x40880000, 0x42100000, 0x42c7ffff, 0x47c7ffff};
  for (size_t k = 0; k < 2; ++k) {
    UINT8 *special = raw + property_offset(view, k ? "tee_reserved_mem" : "lca_reserved_mem");
    UINT8 keep[16];
    memcpy(keep, special, sizeof keep);
    for (size_t i = 0; i < ARRAY_SIZE(holes); ++i) {
      write_le(special, holes[i], 8);
      write_le(special+8, 1, 8);
      slot_rejected(view, handoff, early, header);
    }
    memcpy(special, keep, sizeof keep);
  }
  OPPO_BOOT_HANDOFF bad = *handoff;
  OPPO_EARLY_MEMORY_PLAN changed = *early;
  changed.Image.Length -= EFI_PAGE_SIZE;
  slot_rejected(view, handoff, &changed, header);
  changed = *early;
  changed.Pool.Base += EFI_PAGE_SIZE;
  slot_rejected(view, handoff, &changed, header);
  bad.DynamicReservationCount--;
  slot_rejected(view, &bad, early, header);
  for (UINT32 flag = 0; flag <= OPPO_RESERVATION_BOOT_DATA; flag = flag ? flag << 1 : 1) {
    bad = *handoff;
    assert(bad.ReservedCount < OPPO_MAX_BOOT_RESERVATIONS);
    bad.ReservedFlags[bad.ReservedCount] = flag;
    bad.Reserved[bad.ReservedCount++] = (OPPO_MEMORY_RANGE){0x42c7ffff, 1};
    assert(OppoPlanEarlyMemory(&bad, image, pool, TRUE, &changed) == EFI_SUCCESS);
    slot_rejected(view, &bad, &changed, header);
  }
  assert(OppoPlanLkLinuxSlotMemory(view, handoff, early, header, 64, &plan, &tails) == EFI_SUCCESS);
  puts("Slot lab plan: 43 ranges, 4148980 KiB, effective header, owner and late conflicts checked.");
}
#endif

static void edge_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, before;
  memset(&before, 0x6a, sizeof before);
  plan = tails = before;
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &plan, &tails) != EFI_SUCCESS);
  assert(!memcmp(&plan, &before, sizeof before) && !memcmp(&tails, &before, sizeof before));
}

static void edge_plan(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                      const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, rank, original;
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &rank, &original) == EFI_SUCCESS);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &plan, &tails) == EFI_SUCCESS);
  assert(plan.Count == 42 && plan.TotalBytes == 4112116ULL * 1024);
  assert(tails.Count == original.Count && tails.TotalBytes == original.TotalBytes &&
         !memcmp(tails.Free, original.Free, tails.Count * sizeof(tails.Free[0])));
  assert(plan.Free[37].Base == 0xffff6000 && plan.Free[37].Length == 40960);
  assert(plan.Free[41].Base == 0x1bf044000ULL && plan.Free[41].Length == 16108 * 1024);
  UINT64 total = 0, end = 0;
  for (UINTN i = 0; i < plan.Count; ++i) {
    const OPPO_MEMORY_RANGE r = plan.Free[i];
    assert(r.Base >= end && r.Length && !((r.Base | r.Length) & EFI_PAGE_MASK));
    end = r.Base + r.Length;
    total += r.Length;
    if (i != 37 && i != 41) {
      OPPO_MEMORY_RANGE expected = rank.Free[i < 37 ? i : i-1];
      assert(r.Base == expected.Base && r.Length == expected.Length);
    }
  }
  assert(total == plan.TotalBytes && end == 0x1bffff000ULL);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &plan, &plan) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &plan, NULL) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, NULL, &tails) == EFI_INVALID_PARAMETER);
  _Alignas(OPPO_ADDITIONAL_MEMORY_PLAN) UINT8 overlap[sizeof plan + sizeof(UINT64)];
  memset(overlap, 0xa5, sizeof overlap);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, (void *)overlap,
                                   (void *)(overlap + sizeof(UINT64))) == EFI_INVALID_PARAMETER);
  for (UINTN j = 0; j < sizeof overlap; ++j) assert(overlap[j] == 0xa5);
  UINT8 *lca = raw + property_offset(view, "lca_reserved_mem");
  UINT8 saved[16];
  memcpy(saved, lca, sizeof saved);
  write_le(lca + 8, 1, 8);
  const UINT64 holes[] = {0xffff6000, 0xfffff000, 0xffffffff, 0x1bf044000ULL, 0x1bf804123ULL, 0x1bfffefffULL};
  for (UINTN i = 0; i < ARRAY_SIZE(holes); ++i) {
    write_le(lca, holes[i], 8);
    edge_rejected(view, handoff, early);
    assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &rank, &original) == EFI_SUCCESS);
  }
  memcpy(lca, saved, sizeof saved);
  const void *value;
  UINT32 length;
  const char *last = "/reserved-memory/mblock-2-dramc-rk1";
  assert(OppoFdtProperty(view, last, "reg", &value, &length) == EFI_SUCCESS && length == 16);
  UINT8 *reg = raw + ((const UINT8 *)value - view->Data);
  reg[6] ^= 0x10;
  edge_rejected(view, handoff, early);
  reg[6] ^= 0x10;
  assert(OppoFdtProperty(view, last, "no-map", &value, &length) == EFI_SUCCESS && !length);
  UINT8 *token = raw + ((const UINT8 *)value - view->Data) - 12;
  memcpy(saved, token, 12);
  memset(token, 0, 12);
  token[3] = token[7] = token[11] = 4; // FDT_NOP
  edge_rejected(view, handoff, early);
  memcpy(token, saved, 12);
  OPPO_BOOT_HANDOFF bad = *handoff;
  bad.ReservedCount = ARRAY_SIZE(bad.Reserved) + 1;
  edge_rejected(view, &bad, early);
  bad = *handoff;
  UINTN j = 0;
  while (j < bad.ReservedCount && bad.Reserved[j].Base != 0x1bffff000ULL) ++j;
  assert(j < bad.ReservedCount);
  bad.ReservedFlags[j] = OPPO_RESERVATION_BOOT_DATA;
  edge_rejected(view, &bad, early);
  assert(OppoPlanLkLinuxEdgeMemory(view, handoff, early, &plan, &tails) == EFI_SUCCESS);
  puts("Edge lab plan: 42 ranges, 4112116 KiB, both boundaries and the last no-map page checked.");
}

static void rank_rejected(const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                          const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN plan, tails, before;
  memset(&before, 0x5a, sizeof before);
  plan = tails = before;
  prefix_rejected(view, handoff, early);
  edge_rejected(view, handoff, early);
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &plan, &tails) != EFI_SUCCESS);
  assert(!memcmp(&plan, &before, sizeof before) && !memcmp(&tails, &before, sizeof before));
}

static void rank_plan(UINT8 *raw, const OPPO_FDT_VIEW *view, const OPPO_BOOT_HANDOFF *handoff,
                      const OPPO_EARLY_MEMORY_PLAN *early)
{
  OPPO_ADDITIONAL_MEMORY_PLAN high, rank, low, tails;
  assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &high, &low) == EFI_SUCCESS);
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &rank, &tails) == EFI_SUCCESS);
  prefix_plan(raw, view, handoff, early, &rank);
  assert(rank.Count == 40 && rank.TotalBytes == 4095968ULL * 1024);
  assert(rank.Free[35].Base == 0xc0000000 && rank.Free[35].Length == 256 * SIZE_1MB);
  for (UINTN i = 0; i < high.Count; ++i) {
    OPPO_MEMORY_RANGE r = rank.Free[i < 35 ? i : i + 1];
    assert(r.Base == high.Free[i].Base && r.Length == high.Free[i].Length);
  }
  assert(low.Count == tails.Count && low.TotalBytes == tails.TotalBytes &&
         !memcmp(low.Free, tails.Free, low.Count * sizeof(low.Free[0])));
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &rank, &rank) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxRankMemory(view, handoff, early, &rank, NULL) == EFI_INVALID_PARAMETER);
  rank_rejected(NULL, handoff, early);
  rank_rejected(view, NULL, early);
  rank_rejected(view, handoff, NULL);

  UINT8 *lca = raw + property_offset(view, "lca_reserved_mem");
  UINT8 saved[16];
  memcpy(saved, lca, sizeof saved);
  write_le(lca + 8, 1, 8);
  const UINT64 holes[] = {0xc0000000, 0xc0000fff, 0xc8123456, 0xcfffffff};
  for (UINTN i = 0; i < ARRAY_SIZE(holes); i++) {
    write_le(lca, holes[i], 8);
    rank_rejected(view, handoff, early);
    assert(OppoPlanLkLinuxHighMemory(view, handoff, early, &high, &low) == EFI_SUCCESS);
  }
  memcpy(lca, saved, sizeof saved);
  puts("Rank lab plan: 40 ranges, 4095968 KiB, only 262144 KiB added to high control.");
}

static void rank_synthetic(const UINT8 *input, UINTN bytes)
{
  UINT8 *raw = malloc(bytes);
  assert(raw);
  memcpy(raw, input, bytes);
  OPPO_FDT_VIEW view;
  OPPO_BOOT_HANDOFF handoff;
  OPPO_EARLY_MEMORY_PLAN early;
  assert(OppoFdtOpen(raw, bytes, &view));
  const char *cma = "/reserved-memory/ssmr-reserved-cma_memory";
  const void *value;
  UINT32 length;
  // The common fixture includes three optional properties for other tests.
  // Replace their complete tokens with FDT_NOP, preserving all offsets.
  const char *extras[] = {"linux,phandle", "test-flag", "status"};
  for (unsigned i = 0; i < ARRAY_SIZE(extras); ++i) {
    assert(OppoFdtProperty(&view, i == 2 ? "/ssmr" : cma, extras[i], &value, &length) == EFI_SUCCESS);
    UINT8 *start = raw + ((const UINT8 *)value - view.Data) - 12;
    for (unsigned j = 0; j < 12 + length; j += 4) {
      start[j] = start[j+1] = start[j+2] = 0;
      start[j+3] = 4;
    }
  }
  assert(OppoFdtOpen(raw, bytes, &view));
  UINT8 *blocks = raw + property_offset(&view, "mblock_info");
  assert(OppoInspectHandoff(raw, bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, TRUE, &early) == EFI_SUCCESS);
  rank_rejected(&view, &handoff, &early); // Missing row.
  write_le(blocks, 6, 4);
  write_le(blocks + 128, 0xc0000000, 8);
  write_le(blocks + 136, 0x10000000, 8);
  write_le(blocks + 144, 1, 4);
  rank_plan(raw, &view, &handoff, &early);
  // An unrelated synthetic reservation intersects only the upper edge.
  edge_rejected(&view, &handoff, &early);
  UINT8 *tee = raw + property_offset(&view, "tee_reserved_mem");
  write_le(tee, 0x40020001, 8);
  edge_plan(raw, &view, &handoff, &early);
  write_le(tee, 0x1bff80001ULL, 8);
  assert(OppoFdtProperty(&view, "/observer", "memory-region", &value, &length) == EFI_SUCCESS && length == 8);
  UINT8 *peer = raw + ((const UINT8 *)value - view.Data);
  const char *consumers[] = {"/soc/wifi@18000000", "/soc/consys@18002000"};
  UINT8 saved[4];
  memcpy(saved, peer + 4, 4);
  for (unsigned i = 0; i < ARRAY_SIZE(consumers); ++i) {
    assert(OppoFdtProperty(&view, consumers[i], "memory-region", &value, &length) == EFI_SUCCESS && length == 4);
    memcpy(peer + 4, value, 4);
    prefix_rejected(&view, &handoff, &early);
    low_rejected(&view, &handoff, &early);
    memcpy(peer + 4, saved, 4);
  }
  peer[7] = 0x34; // SSMR handle in the second cell of an unrelated consumer.
  rank_rejected(&view, &handoff, &early);
  peer[7] = 0x33;
  write_le(blocks + 144, 0, 4);
  rank_rejected(&view, &handoff, &early); // Wrong rank.
  write_le(blocks + 144, 1, 4);
  write_le(blocks + 136, 0x0fffffff, 8);
  rank_rejected(&view, &handoff, &early); // Short row.
  write_le(blocks + 136, 0x08000000, 8);
  write_le(blocks, 7, 4);
  write_le(blocks + 152, 0xc8000000, 8);
  write_le(blocks + 160, 0x08000000, 8);
  write_le(blocks + 168, 1, 4);
  rank_rejected(&view, &handoff, &early); // Correct sum but a different LK table.
  free(raw);
}

static void linux_tail_synthetic(UINT8 *raw, UINTN bytes, OPPO_FDT_VIEW *view)
{
  OPPO_BOOT_HANDOFF handoff;
  OPPO_EARLY_MEMORY_PLAN early;
  OPPO_ADDITIONAL_MEMORY_PLAN plan, saved;
  UINT8 *blocks = raw + property_offset(view, "mblock_info");
  UINT8 *tee = raw + property_offset(view, "tee_reserved_mem");
  // Supply the missing low gap and move the synthetic TEE byte outside
  // the control ranges. The unsorted split within tail zero remains.
  write_le(blocks, 5, 4);
  write_le(blocks + 104, 0x7fa41000, 8);
  write_le(blocks + 112, 0x7f000, 8);
  write_le(blocks + 120, 0, 4);
  write_le(tee, 0x1bff80001ULL, 8);
  assert(OppoFdtOpen(raw, bytes, view));
  assert(OppoInspectHandoff(raw, bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  assert(OppoPlanEarlyMemory(&handoff, image, pool, TRUE, &early) == EFI_SUCCESS);
  recovery_synthetic(raw, view, &handoff, &early);
  // Absence of a matching LK owner must block the Linux profile even
  // with a valid no-map FDT reservation and 31 complete tails.
  sspm_rejected(view, &handoff, &early);
  UINT8 *owner = blocks + 3096 + 152;
  write_le(blocks + 3088, 2, 4);
  memset(owner, 0, 152);
  write_le(owner, 0x7fac0000, 8);
  write_le(owner + 8, SIZE_1MB, 8);
  memcpy(owner + 20, "SSPM-reserved", sizeof("SSPM-reserved"));
  check_linux_tail_plan(view, &handoff, &early);
  check_consumers(raw, view, &handoff, &early);
  rank_synthetic(raw, bytes);
  owner[16] = 1;
  sspm_rejected(view, &handoff, &early);
  owner[16] = 0;
  write_le(tee, 0x91600001, 8);
  sspm_rejected(view, &handoff, &early);
  write_le(tee, 0x1bff80001ULL, 8);
  linux_tail_rejected(NULL, &handoff, &early);
  linux_tail_rejected(view, NULL, &early);
  linux_tail_rejected(view, &handoff, NULL);
  memset(&saved, 0x5a, sizeof saved);
  memcpy(&plan, &saved, sizeof plan);
  assert(OppoPlanLkLinuxTailMemory(view, &handoff, &early, NULL, &plan) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxTailMemory(view, &handoff, &early, &plan, NULL) == EFI_INVALID_PARAMETER);
  assert(OppoPlanLkLinuxTailMemory(view, &handoff, &early, &plan, &plan) == EFI_INVALID_PARAMETER);
  assert(memcmp(&plan, &saved, sizeof plan) == 0);
  _Alignas(OPPO_ADDITIONAL_MEMORY_PLAN) UINT8 overlap[sizeof plan + sizeof(UINT64)];
  memset(overlap, 0xa5, sizeof overlap);
  assert(OppoPlanLkLinuxTailMemory(view, &handoff, &early, (void *)(overlap + sizeof(UINT64)),
                                    (void *)overlap) == EFI_INVALID_PARAMETER);
  for (UINTN i = 0; i < sizeof overlap; i++) assert(overlap[i] == 0xa5);

  OPPO_EARLY_MEMORY_PLAN stale = early;
  stale.ProtectedType[0] = EfiConventionalMemory;
  linux_tail_rejected(view, &handoff, &stale);
  stale = early;
  stale.ProtectedWriteBack[0] ^= 1;
  linux_tail_rejected(view, &handoff, &stale);
  write_le(tee, OPPO_SSMR_BASE + 1, 8); // Historical high reservation is no longer intact.
  linux_tail_rejected(view, &handoff, &early);
  write_le(tee, 0xa0600001, 8); // One tail is clipped, but all control ranges survive.
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &plan) == EFI_SUCCESS && plan.Count == 7);
  linux_tail_rejected(view, &handoff, &early);
  write_le(tee, 0x1bff80001ULL, 8);
  write_le(blocks + 112, 0x7e000, 8); // Seven ranges still present, one page short.
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &plan) == EFI_SUCCESS && plan.Count == 7);
  check_tail_plan(view, &handoff, &early);
  linux_tail_rejected(view, &handoff, &early);
  write_le(blocks + 112, 0x7f000, 8);
  // Split the low control window until the plan is exactly full. One
  // additional LK row must fail without overwriting that successful plan.
  const UINTN extra = ARRAY_SIZE(plan.Free) - 7;
  assert(5 + extra + 1 <= 128);
  for (UINTN i = 0; i <= extra; i++) {
    UINT8 *row = blocks + 8 + (5 + i) * 24;
    write_le(row, 0xd0000000ULL + i * EFI_PAGE_SIZE, 8);
    write_le(row + 8, EFI_PAGE_SIZE, 8);
    write_le(row + 16, 1, 4);
  }
  write_le(blocks, 5 + extra, 4);
  write_le(blocks + 56, 0xd0000000ULL + extra * EFI_PAGE_SIZE, 8);
  write_le(blocks + 64, 0x30000000 - extra * EFI_PAGE_SIZE, 8);
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &plan) == EFI_SUCCESS);
  assert(plan.Count == ARRAY_SIZE(plan.Free) && plan.TotalBytes == 3418080ULL * 1024);
  memcpy(&saved, &plan, sizeof saved);
  write_le(blocks, 5 + extra + 1, 4);
  write_le(blocks + 56, 0xd0000000ULL + (extra + 1) * EFI_PAGE_SIZE, 8);
  write_le(blocks + 64, 0x30000000 - (extra + 1) * EFI_PAGE_SIZE, 8);
  assert(OppoPlanLkOsMemory(view, &handoff, &early, &plan) == EFI_OUT_OF_RESOURCES);
  assert(memcmp(&plan, &saved, sizeof saved) == 0);
  linux_tail_rejected(view, &handoff, &early);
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
  linux_tail_synthetic(raw, bytes, view);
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
    OPPO_LK_LOW_REVIEW seen;
    const UINT64 expected[] = {512, 320, 192, 6144, 16384, 23552, 509568, 8128};
    assert(OppoReviewLkLow(&view, &handoff, &early, &seen) == EFI_SUCCESS);
    assert(OppoReviewLkLow(&view, &handoff, &early, NULL) == EFI_INVALID_PARAMETER);
    assert(ARRAY_SIZE(expected) == ARRAY_SIZE(seen.Low));
    for (UINTN k = 0; k < ARRAY_SIZE(expected); k++) assert(seen.Low[k] == expected[k] * 1024);
    assert(seen.Edge[0] == 40 * 1024 && seen.Edge[1] == 16108 * 1024);
    puts("Low inventory: 8 windows, 564800 KiB; rank edges 40 and 16108 KiB.");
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
    puts("Full plan model: 317440 KiB of proposed tails absent; projected CMA reach 0 KiB.");
    printf("Full FDT: OS plan %zu extents, %llu low + %llu high = %llu KiB additional RAM.\n",
           (size_t)os.Count, (unsigned long long)(low / 1024), (unsigned long long)(high / 1024),
           (unsigned long long)(os.TotalBytes / 1024));
    OPPO_LK_RESERVATION_REVIEW review;
    assert(OppoReviewLkReservations(&view, &handoff, &early, &review) == EFI_SUCCESS);
    assert(review.CompleteFreeClaims == 5 && review.LogoMatchesAdsp);
    assert(review.CandidateLowBytes == 2703966208ULL && review.CandidateHighBytes == 2684633088ULL);
    check_tail_plan(&view, &handoff, &early);
    puts("Full FDT: isolated plan covers all 31 tails, 317440 KiB, mask 0x7fffffff.");
    check_linux_tail_plan(&view, &handoff, &early);
    rank_plan(raw, &view, &handoff, &early);
    edge_plan(raw, &view, &handoff, &early);
#ifdef OPPO_LINUX_SLOT_LAB
    slot_plan(raw, &view, &handoff, &early);
#endif
    puts("Full FDT model only: 66 pilot / 101 full ranges, 3878824 / 4057892 KiB additional RAM.");
    sspm_capture(raw, &view, &handoff, &early);
    check_consumers(raw, &view, &handoff, &early);
    puts("Full FDT: guarded Linux plan = 38 sorted extents, 3735520 KiB, excluding high SSMR.");
    printf("Full FDT: %u free claims, ADSP overlaps LK logo; low %llu / high %llu candidate bytes.\n",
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
    puts("Full FDT: five independent gaps, 10248 KiB; movable CMA included in proof.");
    puts("Full FDT: diagnostic plan = 0x2fff6000 low bytes and 0xa0000000 high bytes.");
    puts("Full FDT: 6 GiB installed; 14 free records, 23 owners; high bytes after fixed exclusions = 0xbffff000.");
  } else {
    synthetic(raw, (UINTN)bytes, &view, &handoff, &early);
    lab_synthetic(raw, (UINTN)bytes, &view);
    puts("Synthetic LK v2: page boundaries, reservations, split/overlapping banks and rejected corruptions passed.");
  }
  free(raw);
}

int main(int argc, char **argv)
{
  assert(argc >= 2 && argc <= 4);
  check_candidate_geometry();
  run(argv[1], 0);
  for (int i = 2; i < argc; ++i) {
    puts(i == 2 ? "Synthetic six-GiB profile." : "Optional saved FDT profile.");
    run(argv[i], 1);
  }
  return 0;
}
