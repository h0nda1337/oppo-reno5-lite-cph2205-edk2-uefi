// SPDX-License-Identifier: BSD-2-Clause
// Host test. Supply a synthetic fixture, optionally a private captured DTB.
#include <Library/OppoHandoffLib.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
  assert(argc == 2 || argc == 3);
  FILE *f = fopen(argv[1], "rb");
  assert(f && !fseek(f, 0, SEEK_END));
  long size = ftell(f);
  assert(size >= 40 && size <= 2 * 1024 * 1024 && !fseek(f, 0, SEEK_SET));
  UINT8 *bytes = malloc(size);
  assert(bytes && fread(bytes, 1, size, f) == (size_t)size);
  fclose(f);
  OPPO_FDT_VIEW v;
  assert(OppoFdtOpen(bytes, size, &v));
  assert(OppoSdPowerEnableProfileMatches(&v));
  if (argc == 3) {
    assert(!strcmp(argv[2], "--deny") && !OppoTouchProfileMatches(&v));
    free(bytes);
    return 0;
  }
  assert(!OppoTouchProfileMatches(NULL) && OppoTouchProfileMatches(&v));
  const char *paths[] = {"/soc/i2c0@11007000", "/soc/i2c0@11007000/Focaltech@38",
                         "/soc/pinctrl@10005000/i2cmode_default/pins_cmd_dat"};
  const char *names[3][14] = {
    {"id","compatible","reg","scl-gpio-id","sda-gpio-id","clock-div","clock-frequency",
     "clocks","pinctrl-5","status","#address-cells","#size-cells",NULL},
    {"reg","enable2v8_gpio","reset-gpio","irq-gpio","touchpanel,panel-coords",
     "touchpanel,display-coords","touchpanel,max-num-support","compatible","chip-name",NULL},
    {"pinmux",NULL}
  };
  unsigned cases = 0;
  for (unsigned k = 0; k < 3; ++k) {
    for (unsigned j = 0; names[k][j]; ++j) {
      const void *data;
      UINT32 n;
      assert(OppoFdtProperty(&v,paths[k],names[k][j],&data,&n) == EFI_SUCCESS && n);
      // Change the first compatible byte only when the field is a string list.
      if (!strcmp(names[k][j],"compatible")) n = 1;
      for (UINT32 i = 0; i < n; ++i) {
        UINT8 *p = (UINT8 *)data + i;
        *p ^= 1;
        assert(!OppoTouchProfileMatches(&v));
        *p ^= 1;
        ++cases;
      }
    }
  }
  assert(OppoTouchProfileMatches(&v));
  printf("Touch FDT, correct parent and %u rejected byte changes\n", cases);
  free(bytes);
  return 0;
}
