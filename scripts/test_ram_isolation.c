/* SPDX-License-Identifier: BSD-2-Clause */
#include <OppoRamIsolation.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>

// Synthetic data only. The stubs have no backing MMIO pages or write API.
static const UINTN addresses[] = {
  0x10006160, 0x10006164, 0x10006318, 0x10006320,
  0x10001220, 0x10001228, 0x10001250, 0x10001258
};
static const UINT32 cold[] = {0x4308, 0x4308, 2, 18, 0x46098, 0x46098, 0x440, 0x440};
static UINT32 inputs[24];
static unsigned position;

UINT32 EFIAPI MmioRead32 (UINTN address)
{
  assert(position < 24 && address == addresses[position % 8]);
  return inputs[position++];
}

static void prepare(void)
{
  for (unsigned i = 0; i < 3; ++i) memcpy(&inputs[8*i], cold, sizeof(cold));
  position = 0;
}

int main(void)
{
  OPPO_RAM_ISOLATION result;
  const UINT32 unsafe[] = {11, 11, 4, 12, 0x46098, 0x46098, 0x440, 0x440};
  unsigned changes = 0;
  prepare();
  assert(!OppoConfirmRamIsolation(NULL) && position == 0);
  assert(OppoConfirmRamIsolation(&result) && position == 24);
  assert(sizeof(result) == sizeof(cold) && !memcmp(&result, cold, sizeof(cold)));
  for (unsigned pass = 0; pass < 3; ++pass) {
    for (unsigned i = 0; i < 8; ++i) {
      for (unsigned bit = 0; bit < 32; ++bit) {
        prepare();
        inputs[pass*8 + i] ^= 1U << bit;
        assert(!OppoConfirmRamIsolation(&result));
        assert(position == 8*(pass ? pass+1 : (unsafe[i] & (1U << bit)) ? 1 : 2));
        ++changes;
        if (unsafe[i] & (1U << bit)) {
          prepare();
          for (unsigned rep = 0; rep < 3; ++rep) inputs[rep*8 + i] ^= 1U << bit;
          assert(!OppoConfirmRamIsolation(&result) && position == 8);
        }
      }
      prepare();
      for (unsigned rep = 0; rep < 3; ++rep) inputs[rep*8 + i] = MAX_UINT32;
      assert(!OppoConfirmRamIsolation(&result) && position == 8);
    }
  }
  prepare();
  memset(inputs, 0, sizeof(inputs));
  assert(!OppoConfirmRamIsolation(&result) && position == 8);
  printf("PASS read-only isolation: %u single-bit transitions, unsafe steady states and exact read order\n", changes);
  return 0;
}
