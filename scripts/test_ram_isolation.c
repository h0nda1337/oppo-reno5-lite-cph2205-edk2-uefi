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
  const OPPO_RAM_ISOLATION baseline = result;
  assert(!OppoRamIsolationFaults(&baseline) && !OppoRamIsolationChanges(&result,&baseline));
  for (unsigned pass = 0; pass < 3; ++pass) {
    for (unsigned i = 0; i < 8; ++i) {
      for (unsigned bit = 0; bit < 32; ++bit) {
        prepare();
        inputs[pass*8 + i] ^= 1U << bit;
        assert(!OppoConfirmRamIsolation(&result));
        OPPO_RAM_ISOLATION altered;
        memcpy(&altered, inputs + pass * 8, sizeof altered);
        assert(OppoRamIsolationChanges(&baseline, &altered) == (1U << i));
        assert(OppoRamIsolationFaults(&altered) == ((unsafe[i] & (1U << bit)) ? (1U << i) : 0));
        assert(!memcmp(&result, &inputs[position - 8], sizeof result));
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
  // Missing CONN requests are still failures even with all ACK bits set.
  inputs[4] = 0x98;
  inputs[6] = 0x40;
  assert(!OppoConfirmRamIsolation(&result) && position == 8);
  assert(OppoRamIsolationFaults(&result) == (BIT4 | BIT6));
  prepare();
  // Replay the stable bus values from the five-sample CPH2205 SEC report.
  const UINT32 observed[] = {
    0x0080434c, 0x0080004c, 8, 0x12, 0x98, 0x061c1098, 0x40, 0xd1dc0440
  };
  for (unsigned rep = 0; rep < 3; ++rep) memcpy(&inputs[rep * 8], observed, sizeof observed);
  assert(!OppoConfirmRamIsolation(&result) && position == 8);
  assert(OppoRamIsolationFaults(&result) == 0x70);
  prepare();
  memset(inputs, 0, sizeof(inputs));
  assert(!OppoConfirmRamIsolation(&result) && position == 8);
  printf("PASS read-only isolation: %u single-bit transitions, unsafe steady states and exact read order\n", changes);
  return 0;
}
