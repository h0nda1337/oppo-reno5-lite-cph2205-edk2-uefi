/* SPDX-License-Identifier: BSD-2-Clause */
#include <Library/OppoMemoryPlanLib.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const OPPO_MEMORY_RANGE image = {0x40080000, 0x800000};
static const OPPO_MEMORY_RANGE pool = {0x43000000, 0x4000000};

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
    puts("Captured FDT: 6 GiB installed; 14 free records, 23 owners; high bytes after fixed exclusions = 0xbffff000.");
  } else {
    synthetic(raw, (UINTN)bytes, &view, &handoff, &early);
    puts("Synthetic LK v2: page boundaries, reservations, split/overlapping banks and rejected corruptions passed.");
  }
  free(raw);
}

int main(int argc, char **argv)
{
  assert(argc == 2 || argc == 3);
  run(argv[1], 0);
  if (argc == 3) run(argv[2], 1);
  return 0;
}
