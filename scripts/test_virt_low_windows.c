/* SPDX-License-Identifier: BSD-2-Clause */
#include "qemu-hardware/RamVirtLow.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static OPPO_FDT_VIEW view;
static OPPO_BOOT_HANDOFF handoff;
static OPPO_EARLY_MEMORY_PLAN early;

static void denied(OPPO_ADDITIONAL_MEMORY_PLAN p)
{
  OPPO_ADDITIONAL_MEMORY_PLAN before = p;
  assert(VirtLowWindows(&view, &handoff, &early, &p) == EFI_ACCESS_DENIED);
  assert(!memcmp(&before, &p, sizeof p));
}

static void test_fixture(const char *path, int tagged)
{
  FILE *f = fopen(path, "rb");
  assert(f && !fseek(f, 0, SEEK_END));
  long bytes = ftell(f);
  assert(bytes > 40 && bytes <= 1024 * 1024 && !fseek(f, 0, SEEK_SET));
  UINT8 *raw = malloc((size_t)bytes);
  assert(raw && fread(raw, 1, (size_t)bytes, f) == (size_t)bytes);
  fclose(f);
  assert(OppoFdtOpen(raw, (UINTN)bytes, &view));
  assert(OppoInspectHandoff(raw, (UINTN)bytes, 0x57300000, &handoff) == EFI_SUCCESS);
  OPPO_MEMORY_RANGE image = {0x40080000, 0x800000}, pool = {0x43000000, 0x4000000};
  assert(OppoPlanEarlyMemory(&handoff, image, pool, TRUE, &early) == EFI_SUCCESS);
  UINT64 header[8] = {0xd503201f14000400ULL, 0x80000, 0x2c00000, 0, 0, 0, 0, 0x644d5241};
  OPPO_ADDITIONAL_MEMORY_PLAN base = {0}, tails, p;
  assert(OppoPlanLkLinuxSlotMemory(&view, &handoff, &early, (const UINT8 *)header,
                                   sizeof header, &base, &tails) == EFI_SUCCESS);
  assert(base.Count == 43 && base.TotalBytes == 4148980ULL * 1024);
  if (!tagged) {
    denied(base);
    free(raw);
    return;
  }
  const VOID *data;
  UINT32 size;
  assert(OppoFdtProperty(&view, "/chosen", "oppo-lab,virt-low-windows", &data, &size) == EFI_SUCCESS);
  assert(size == 6);
  UINT8 *tag = raw + ((const UINT8 *)data - view.Data);
  unsigned accepted = 0;
#ifdef OPPO_VIRT_LOW_GUARD
#ifdef OPPO_VIRT_PLAN_LIMIT
  const unsigned valid_first = 1, valid_count = 29, entries = 101, kib = 296844;
  const UINT64 origin = 0x58600000ULL;
#else
  const unsigned valid_first = 9, valid_count = 18, entries = 79, kib = 184248;
  const UINT64 origin = 0x60600000ULL;
#endif
  for (unsigned count = 0; count <= 32; ++count) {
    for (unsigned first = 0; first <= 32; ++first) {
      tag[4] = first;
      tag[5] = count;
      if (first != valid_first || count != valid_count) {
        denied(base);
        continue;
      }
      p = base;
      assert(VirtLowWindows(&view, &handoff, &early, &p) == EFI_SUCCESS);
      assert(p.Count == entries && p.TotalBytes == base.TotalBytes + kib * 1024ULL);
      assert(!memcmp(p.Free, base.Free, base.Count * sizeof *base.Free));
      for (unsigned i = 0; i < count; ++i) {
        UINT64 start = origin + i * SIZE_16MB;
        OPPO_MEMORY_RANGE left = p.Free[base.Count + 2 * i], right = p.Free[base.Count + 2 * i + 1];
        assert(left.Base == start && left.Length == 5 * SIZE_1MB);
        assert(right.Base == left.Base + left.Length + 4096 && right.Length == 5 * SIZE_1MB - 4096);
        assert(right.Base + right.Length == start + 10 * SIZE_1MB);
      }
      ++accepted;
    }
  }
  assert(accepted == 1);
  tag[4] = valid_first;
  tag[5] = valid_count;
  p = base;
  p.Count--;
  denied(p);
  p = base;
  p.TotalBytes -= 4096;
  denied(p);
#else
  for (unsigned count = 0; count <= 32; ++count) {
    for (unsigned first = 0; first <= 32; ++first) {
      tag[4] = first;
      tag[5] = count;
      if (!(count == 0 && first == 0) && !(count == 17 && first <= 14) &&
          !(count == 18 && first <= 13) && !(count == 31 && first == 0)) {
        denied(base);
        continue;
      }
      p = base;
      assert(VirtLowWindows(&view, &handoff, &early, &p) == EFI_SUCCESS);
      assert(p.Count == base.Count + count && p.TotalBytes == base.TotalBytes + count * 10 * SIZE_1MB);
      assert(!memcmp(p.Free, base.Free, base.Count * sizeof *base.Free));
      for (unsigned i = 0; i < count; ++i) {
        OPPO_MEMORY_RANGE r = p.Free[base.Count + i];
        assert(r.Base == 0x57600000ULL + (first + i) * SIZE_16MB && r.Length == 10 * SIZE_1MB);
        assert(r.Base >= 0x57380000 && r.Base + r.Length <= 0x76520000);
      }
      ++accepted;
    }
  }
  assert(accepted == 31);
  tag[4] = 255;
  tag[5] = 17;
  denied(base);
  tag[4] = 0;
#endif
  for (unsigned i = 0; i < 4; ++i) {
    tag[i] ^= 1;
    denied(base);
    tag[i] ^= 1;
  }
  p = base;
  p.Count = ARRAY_SIZE(p.Free) - 16;
  denied(p);
  p = base;
  p.TotalBytes = MAX_UINT64 - 4095;
  denied(p);
  p = base;
  p.Free[0].Base = 0x5737f000;
  denied(p);
  p.Free[0].Base = MAX_UINT64 - 4095;
  denied(p);
  assert(OppoFdtProperty(&view, "/memory", "mblock_info", &data, &size) == EFI_SUCCESS && size == 22552);
  UINT8 *blocks = raw + ((const UINT8 *)data - view.Data);
  unsigned altered = 0;
  for (unsigned i = 0; i < 14; ++i) {
    UINT64 start;
    memcpy(&start, blocks + 8 + i * 24, sizeof start);
    if (start == 0x57380000) {
      blocks[17 + i * 24] ^= 0x10;
      ++altered;
    }
  }
  assert(altered == 1);
  denied(base);
  free(raw);
}

int main(int argc, char **argv)
{
  assert(argc == 5);
  test_fixture(argv[1], 0);
  test_fixture(argv[2], 1);
  test_fixture(argv[3], 0);
  test_fixture(argv[4], 0);
#if defined(OPPO_VIRT_PLAN_LIMIT)
  puts("Virtual low memory v3 passed with all 101 entries, 58 fragments and 29 gaps.");
#elif defined(OPPO_VIRT_LOW_GUARD)
  puts("Virtual low memory v2 passed with 36 fragments and 18 gaps.");
#else
  puts("Virtual low memory v1 passed with 31 selectors.");
#endif
  return 0;
}
