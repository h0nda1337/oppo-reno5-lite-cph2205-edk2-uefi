/* SPDX-License-Identifier: BSD-2-Clause */
#include <OppoSpmObservation.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const UINTN addresses[] = {
  0x10006160, 0x10006164, 0x10006318, 0x10006320,
  0x10001220, 0x10001228, 0x10001250, 0x10001258,
  0x10006110, 0x10006114, 0x10006118, 0x1000611c, 0x10006120
};
static UINT32 regs[] = {0x4308, 0x4308, 2, 18, 0x46098, 0x46098, 0x440, 0x440, 0, 0, 0, 0, 0};
static unsigned pos;

UINT32 EFIAPI MmioRead32 (UINTN address)
{
  assert(address == addresses[pos % 13]);
  ++pos;
  return regs[(pos - 1) % 13];
}

int main(void)
{
  const UINT32 masks[] = {0x8144e8d0U, 0xfffff, 0xfff, 0xf0000, 0x1000000};
  OppoSampleSpm(NULL);
  assert(!pos);
  for (unsigned word = 0; word < 5; ++word) {
    for (unsigned b = 0; b < 32; ++b) {
      OPPO_SPM_OBSERVATION o = {0};
      UINT32 v = 1U << b;
      regs[word + 8] = v;
      OppoSampleSpm(&o);
      assert(o.Samples == 1 && !o.Changes && !o.Invalid);
      assert(o.Any[word] == (masks[word] & v) && o.Any[word] == o.All[word]);
      assert(o.Clock == (word == 0 && b == 6) && o.Apsrc == (word == 0 && b == 7));
      assert(o.State == (word == 0 && b == 11));
      assert(o.Modem == (word == 1 && b < 14) && o.Conn == (word == 1 && b >= 14 && b < 20));
      assert(o.Scp == (word == 2 && b < 6) && o.Dsp == (word == 2 && b >= 6 && b < 12));
      assert(o.Wake == (word == 3 && b >= 16 && b < 20) && o.Mailbox == (word == 4 && b == 24));
      regs[word + 8] = 0;
      OppoSampleSpm(&o);
      assert(o.Samples == 2 && o.Changes == !!(v & masks[word]) && !o.All[word] && o.Invalid == 1);
      regs[word + 8] = MAX_UINT32;
      OppoSampleSpm(&o);
      assert(o.Invalid == 2 && o.Any[word] == masks[word] && !o.All[word]);
      regs[word + 8] = 0;
    }
  }
  assert(pos == 160*3*13);
  OPPO_SPM_OBSERVATION o = {0};
  pos = 0;
  for (unsigned i = 0; i < 257; ++i) {
    regs[8] = i & 1 ? 0x840 : 0x80;
    regs[11] = i == 117 ? 0xf0000 : 0;
    regs[4] = i == 189 ? 0x46018 : 0x46098;
    OppoSampleSpm(&o);
  }
  assert(o.Clock == 128 && o.State == 128 && o.Apsrc == 129 && o.Wake == 1);
  assert(!o.Invalid && o.Changes == 256 && o.Any[0] == 0x8c0 && !o.All[0]);
  assert(o.FaultAny == BIT4 && !o.FaultAll && o.IsolationChanges == BIT4);
  assert(o.Samples == 257 && pos == 3341);
  OPPO_SPM_OBSERVATION done = o;
  OppoSampleSpm(&o);
  assert(pos == 3341 && !memcmp(&o, &done, sizeof(o)));
  puts("SPM fixture passed 160 bit positions, 257 samples, 3341 reads and the hard limit.");
  return 0;
}
