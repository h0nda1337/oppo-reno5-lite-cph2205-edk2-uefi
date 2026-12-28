/* SPDX-License-Identifier: BSD-2-Clause */
/* Original role-aware profile inspection; never accesses physical hardware. */
#include <Library/OppoHandoffLib.h>
#include <OppoNativeProfile.h>

STATIC BOOLEAN Equals (CONST UINT8 *P, UINTN Bytes, CONST CHAR8 *S)
{
  UINTN I = 0;
  while (S[I] != 0) { if (I >= Bytes || P[I] != (UINT8)S[I]) return FALSE; I++; }
  return I == Bytes;
}
STATIC BOOLEAN Compatible (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Path, CONST CHAR8 *Name)
{
  CONST VOID *Value; UINT32 Bytes;
  BOOLEAN Found = FALSE;
  if (OppoFdtProperty (V, Path, "compatible", &Value, &Bytes) != EFI_SUCCESS) return FALSE;
  CONST UINT8 *P = Value;
  for (UINTN Start = 0; Start < Bytes;) {
    UINTN End = Start;
    while (End < Bytes && P[End] != 0) End++;
    if (End == Bytes || End == Start) return FALSE;
    if (Equals (P + Start, End - Start, Name)) Found = TRUE;
    Start = End + 1;
  }
  return Found;
}
STATIC UINT64 Big (CONST UINT8 *P)
{
  UINT64 N = 0;
  for (UINTN I = 0; I < 8; I++) N = (N << 8) | P[I];
  return N;
}
STATIC BOOLEAN Region (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Path,
                       CONST CHAR8 *Role, UINT64 Base, UINT64 Minimum, UINTN Offset)
{
  CONST VOID *Value; UINT32 Bytes;
  if (!Compatible (V, Path, Role) ||
      OppoFdtProperty (V, Path, "reg", &Value, &Bytes) != EFI_SUCCESS ||
      Offset > Bytes || Bytes - Offset < 16) return FALSE;
  CONST UINT8 *P = (CONST UINT8 *)Value + Offset;
  return Big (P) == Base && Big (P + 8) >= Minimum;
}
STATIC BOOLEAN Scalar (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Path,
                       CONST CHAR8 *Key, UINT32 Expected, UINT32 Width, BOOLEAN Optional)
{
  CONST VOID *Value; UINT32 Bytes, Number = 0;
  EFI_STATUS Status = OppoFdtProperty (V, Path, Key, &Value, &Bytes);
  if (Status == EFI_NOT_FOUND) return Optional;
  if (Status != EFI_SUCCESS || Bytes != Width) return FALSE;
  for (UINT32 I = 0; I < Bytes; I++) Number = (Number << 8) | ((CONST UINT8 *)Value)[I];
  return Number == Expected;
}
#ifdef OPPO_SD_DMA_LAB
// A direct bus address is valid only on this board with no translation
// advertised by the controller or any ancestor. Verify again at each boot.
STATIC BOOLEAN DirectSdBus (CONST OPPO_FDT_VIEW *V)
{
  STATIC CONST volatile CHAR8 Identity[] = "OPPO_MSDC_RX_SEC_V1";
  STATIC CONST CHAR8 *CONST Path[] = {"/", "/soc", "/soc/msdc@11240000"};
  STATIC CONST CHAR8 *CONST Other[] = {
    "dma-ranges", "dma-coherent", "iommus", "iommu-map", "iommu-map-mask", "memory-region"
  };
  CONST VOID *Value;
  UINT32 Size;
  if (Identity[0] != 'O' ||
      OppoFdtProperty (V, Path[1], "ranges", &Value, &Size) != EFI_SUCCESS || Size != 0 ||
      OppoFdtProperty (V, Path[2], "reg", &Value, &Size) != EFI_SUCCESS || Size != 16 ||
      Big (Value) != 0x11240000 || Big ((CONST UINT8 *)Value + 8) != 0x10000) return FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (Path); ++I) {
    if (I < 2 && (!Scalar (V, Path[I], "#address-cells", 2, 4, FALSE) ||
                  !Scalar (V, Path[I], "#size-cells", 2, 4, FALSE))) return FALSE;
    for (UINTN J = 0; J < ARRAY_SIZE (Other); ++J) {
      if (OppoFdtProperty (V, Path[I], Other[J], &Value, &Size) != EFI_NOT_FOUND) return FALSE;
    }
  }
  return TRUE;
}
#endif
BOOLEAN EFIAPI OppoSdProfileMatches (CONST OPPO_FDT_VIEW *V)
{
  CONST VOID *Value; UINT32 Bytes;
  if (V == NULL || !Compatible (V, "/", "mediatek,MT6779") ||
      !Region (V, "/soc/msdc@11240000", "mediatek,msdc", 0x11240000, 0x10000, 0) ||
      !Region (V, "/soc/clock-controller@10000000", "mediatek,mt6779-topckgen", 0x10000000, 0x1000, 0) ||
      !Region (V, "/soc/clock-reset-controller@10001000", "mediatek,mt6779-infracfg_ao", 0x10001000, 0x1000, 0) ||
      !Region (V, "/soc/pinctrl@10005000", "mediatek,mt6779-pinctrl", 0x10005000, 0x1000, 0) ||
      !Region (V, "/soc/pinctrl@10005000", "mediatek,mt6779-pinctrl", OPPO_NATIVE_SD_PAD_BASE, 0x1000, 16) ||
      !Region (V, OPPO_NATIVE_SD_PAD_PATH, "mediatek,iocfg_rm", OPPO_NATIVE_SD_PAD_BASE, 0x1000, 0)) return FALSE;
#ifdef OPPO_SD_DMA_LAB
  if (!DirectSdBus (V)) return FALSE;
#endif
#ifdef OPPO_SD_RATE_LAB
  // The saved CPH2205 FDT selects msdcpll_d2. Require the clock role and
  // the complete board contract before SEC maps the PLL status page.
  STATIC CONST volatile CHAR8 Profile[] = "OPPO_SD_RATE_SEC_V1";
  if (Profile[0] != 'O' ||
      !Region (V, "/soc/clock-controller@1000c000", "mediatek,mt6779-apmixed", 0x1000c000, 0xe00, 0) ||
      !Scalar (V, "/soc/msdc@11240000", "clk_src", 4, 1, FALSE) ||
      !Scalar (V, "/soc/msdc@11240000", "max-frequency", 200000000, 4, FALSE) ||
      OppoFdtProperty (V, "/soc/msdc@11240000", "cap-sd-highspeed", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != 0) return FALSE;
#endif
  if (OppoFdtProperty (V, "/soc/msdc@11240000", "host_function", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != 1 || *(CONST UINT8 *)Value != 1) return FALSE;
  if (OppoFdtProperty (V, "/soc/msdc@11240000", "bus-width", &Value, &Bytes) != EFI_SUCCESS ||
      Bytes != 4) return FALSE;
  CONST UINT8 *P = Value;
  if (P[0] || P[1] || P[2] || P[3] != 4) return FALSE;
  if (OppoFdtProperty (V, "/soc/msdc@11240000", "status", &Value, &Bytes) != EFI_SUCCESS) return FALSE;
  P = Value;
  return (Bytes == 5 && P[4] == 0 && Equals (P, 4, "okay")) ||
         (Bytes == 3 && P[2] == 0 && Equals (P, 2, "ok"));
}

STATIC BOOLEAN Supply (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Key, CONST CHAR8 *Ldo)
{
  CONST VOID *A, *B; UINT32 Na, Nb;
  if (OppoFdtProperty (V, "/soc/msdc@11240000", Key, &A, &Na) != EFI_SUCCESS || Na != 4 ||
      OppoFdtProperty (V, Ldo, "phandle", &B, &Nb) != EFI_SUCCESS || Nb != 4) return FALSE;
  for (UINT32 I = 0; I < 4; I++) if (((CONST UINT8 *)A)[I] != ((CONST UINT8 *)B)[I]) return FALSE;
  return ((CONST UINT8 *)A)[0] || ((CONST UINT8 *)A)[1] || ((CONST UINT8 *)A)[2] || ((CONST UINT8 *)A)[3];
}
BOOLEAN EFIAPI OppoSdPowerProfileMatches (CONST OPPO_FDT_VIEW *V)
{
  CONST CHAR8 *Bus = "/soc/i2c5@11016000";
  CONST CHAR8 *Common = "/soc/i2c_common";
  CONST CHAR8 *Ldo = "/soc/i2c5@11016000/subpmic_ldo@64";
  CONST VOID *Value; UINT32 Bytes;
  if (!OppoSdProfileMatches (V) ||
      !Region (V, Bus, "mediatek,i2c", 0x11016000, 0x1000, 0) ||
      !Compatible (V, Common, "mediatek,i2c_common") ||
      !Compatible (V, Ldo, "mediatek,subpmic_ldo") ||
      !Scalar (V, Bus, "id", 5, 4, FALSE) ||
      !Scalar (V, Bus, "clock-div", 5, 4, FALSE) ||
      !Scalar (V, Bus, "scl-gpio-id", 28, 4, FALSE) ||
      !Scalar (V, Bus, "sda-gpio-id", 29, 4, FALSE) ||
      !Scalar (V, Bus, "mediatek,use-push-pull", 0, 0, FALSE) ||
      !Scalar (V, Common, "ver", 2, 1, FALSE) ||
      !Scalar (V, Common, "set_dt_div", 1, 1, FALSE) ||
      !Scalar (V, Common, "set_ltiming", 1, 1, FALSE) ||
      !Scalar (V, Common, "cnt_constraint", 1, 1, FALSE) ||
      !Scalar (V, Common, "fifo_support", 0, 1, TRUE) ||
      !Scalar (V, Common, "control_irq_sel", 0, 1, TRUE) ||
      !Scalar (V, Ldo, "reg", 0x64, 4, FALSE) ||
      !Supply (V, "vmmc-supply", "/soc/i2c5@11016000/subpmic_ldo@64/ldo5") ||
      !Supply (V, "vqmmc-supply", "/soc/i2c5@11016000/subpmic_ldo@64/ldo3")) return FALSE;
  // An explicit disabled bus must not become a firmware diagnostic target.
  EFI_STATUS Status = OppoFdtProperty (V, Bus, "status", &Value, &Bytes);
  return Status == EFI_NOT_FOUND || (Status == EFI_SUCCESS &&
    ((Bytes == 5 && ((CONST UINT8 *)Value)[4] == 0 && Equals (Value, 4, "okay")) ||
     (Bytes == 3 && ((CONST UINT8 *)Value)[2] == 0 && Equals (Value, 2, "ok"))));
}

BOOLEAN EFIAPI OppoSdPowerEnableProfileMatches (CONST OPPO_FDT_VIEW *V)
{
  CONST CHAR8 *Vmc = "/soc/i2c5@11016000/subpmic_ldo@64/ldo3";
  CONST CHAR8 *Vmch = "/soc/i2c5@11016000/subpmic_ldo@64/ldo5";
  return OppoSdPowerProfileMatches (V) &&
    Scalar (V, Vmc, "regulator-min-microvolt", 1200000, 4, FALSE) &&
    Scalar (V, Vmc, "regulator-max-microvolt", 3600000, 4, FALSE) &&
    Scalar (V, Vmch, "regulator-min-microvolt", 2700000, 4, FALSE) &&
    Scalar (V, Vmch, "regulator-max-microvolt", 3600000, 4, FALSE);
}

#ifdef OPPO_WINDOWS_TOUCH_LAB
// The stock F.72 tree contains more than one possible touch chip. These
// properties authorize only the FT3518 wiring. Identification is still
// required in DXE. Compare phandles by reference, never by saved number.
STATIC BOOLEAN TouchCells (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Path, CONST CHAR8 *Key,
                           CONST UINT32 *Expected, UINTN Count)
{
  CONST VOID *Data;
  UINT32 Bytes;
  if (OppoFdtProperty (V, Path, Key, &Data, &Bytes) != EFI_SUCCESS || Bytes != 4U * Count)
    return FALSE;
  CONST UINT8 *P = Data;
  for (UINTN I = 0; I < Count; ++I, P += 4) {
    UINT32 Word = ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
    if (Word != Expected[I]) return FALSE;
  }
  return TRUE;
}
STATIC UINT32 TouchReference (CONST OPPO_FDT_VIEW *V, CONST CHAR8 *Path)
{
  CONST VOID *Data;
  UINT32 Bytes;
  if (OppoFdtProperty (V, Path, "phandle", &Data, &Bytes) != EFI_SUCCESS || Bytes != 4)
    return 0;
  CONST UINT8 *P = Data;
  UINT32 Value = ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
  return Value == MAX_UINT32 ? 0 : Value;
}
BOOLEAN EFIAPI OppoTouchProfileMatches (CONST OPPO_FDT_VIEW *V)
{
  CONST CHAR8 *Bus = "/soc/i2c0@11007000";
  CONST CHAR8 *Tp = "/soc/i2c0@11007000/Focaltech@38";
  CONST CHAR8 *Pins = "/soc/pinctrl@10005000";
  CONST CHAR8 *Mode = "/soc/pinctrl@10005000/i2cmode_default";
  CONST CHAR8 *Clk = "/soc/clock-reset-controller@10001000";
  CONST VOID *Data;
  UINT32 Bytes;
  STATIC CONST volatile CHAR8 Mark[] = "OPPO_SEC_FT3518_BUS0_V1";
  if (Mark[0] != 'O' || !OppoSdPowerProfileMatches (V) ||
      !Compatible (V, Bus, "mediatek,i2c") || !Compatible (V, Tp, "focaltech,fts") ||
      !Scalar (V, Bus, "#address-cells", 1, 4, FALSE) ||
      !Scalar (V, Bus, "#size-cells", 0, 4, FALSE) ||
      !Scalar (V, Bus, "id", 0, 4, FALSE) ||
      !Scalar (V, Bus, "scl-gpio-id", 51, 4, FALSE) ||
      !Scalar (V, Bus, "sda-gpio-id", 52, 4, FALSE) ||
      !Scalar (V, Bus, "clock-div", 5, 4, FALSE) ||
      !Scalar (V, Bus, "clock-frequency", 400000, 4, FALSE) ||
      !Scalar (V, Bus, "mediatek,use-open-drain", 0, 0, FALSE) ||
      OppoFdtProperty (V, Bus, "mediatek,use-push-pull", &Data, &Bytes) != EFI_NOT_FOUND ||
      !Scalar (V, Tp, "reg", 0x38, 4, FALSE) ||
      !Scalar (V, Tp, "touchpanel,max-num-support", 10, 4, FALSE) ||
      !Scalar (V, Tp, "high_resolution_support", 0, 0, FALSE) ||
      !Scalar (V, Pins, "gpio-controller", 0, 0, FALSE) ||
      !Scalar (V, Pins, "#gpio-cells", 2, 4, FALSE) ||
      !Scalar (V, Clk, "#clock-cells", 1, 4, FALSE) ||
      OppoFdtProperty (V, Tp, "chip-name", &Data, &Bytes) != EFI_SUCCESS ||
      Bytes != 7 || ((CONST UINT8 *)Data)[6] || !Equals (Data, 6, "FT3518") ||
      OppoFdtProperty (V, Bus, "status", &Data, &Bytes) != EFI_SUCCESS ||
      Bytes != 5 || ((CONST UINT8 *)Data)[4] || !Equals (Data, 4, "okay")) return FALSE;
  EFI_STATUS Status = OppoFdtProperty (V, Tp, "status", &Data, &Bytes);
  if (Status != EFI_NOT_FOUND && (Status != EFI_SUCCESS || Bytes != 5 ||
      ((CONST UINT8 *)Data)[4] || !Equals (Data, 4, "okay"))) return FALSE;
  UINT32 G = TouchReference (V, Pins), C = TouchReference (V, Clk), M = TouchReference (V, Mode);
  if (!G || !C || !M || G == C || G == M || M == C) return FALSE;
  return TouchCells (V, Bus, "reg", (UINT32[]){0,0x11007000,0,0x1000,0,0x11000080,0,0x80}, 8) &&
         TouchCells (V, Bus, "clocks", (UINT32[]){C,11,C,43}, 4) &&
         Scalar (V, Bus, "pinctrl-5", M, 4, FALSE) &&
         TouchCells (V, "/soc/pinctrl@10005000/i2cmode_default/pins_cmd_dat", "pinmux",
                     (UINT32[]){0x3301,0x3401}, 2) &&
         TouchCells (V, Tp, "enable2v8_gpio", (UINT32[]){G,4,1}, 3) &&
         TouchCells (V, Tp, "reset-gpio", (UINT32[]){G,58,0}, 3) &&
         TouchCells (V, Tp, "irq-gpio", (UINT32[]){G,1,0x2002}, 3) &&
         TouchCells (V, Tp, "touchpanel,panel-coords", (UINT32[]){4320,9600}, 2) &&
         TouchCells (V, Tp, "touchpanel,display-coords", (UINT32[]){1080,2400}, 2);
}
#endif
