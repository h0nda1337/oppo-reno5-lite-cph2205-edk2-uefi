#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
cd "$(dirname "$0")/.."
out=.build/lk-inventory
mkdir -p "$out"
python3 - "$out" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, "scripts")
from test_lk_memory import fixture
for name, data in fixture().items():
    (Path(sys.argv[1]) / name).write_bytes(data)
PY
cat > "$out/synthetic.dts" <<'DTS'
/dts-v1/;
/ {
  compatible = "mediatek,MT6779";
  #address-cells = <2>;
  #size-cells = <2>;
  memory {
    device_type = "memory";
    reg = <0 0x40000000 1 0x80000000>;
    orig_dram_info = /incbin/("orig_dram_info");
    mblock_info = /incbin/("mblock_info");
    tee_reserved_mem = [01 20 00 20 01 00 00 00 01 00 00 00 00 00 00 00];
    lca_reserved_mem = /bits/ 64 <0 0>;
  };
  chosen {
    atag,boot = [03 00 00 00 02 08 00 41 02 00 00 00 02 00 00 00];
    atag,mdinfo = [03 00 00 00 06 08 00 41 00 00 00 00];
    ccci,modem_info_v2 = <0 0 0 0 0 0 0 0 0 0 0 0>;
  };
  mddriver { ccci,modem_info_v2 = <0 0 0 0 0 0 0 0 0 0 0 0>; };
  unused@0 { };
  observer { memory-region = <0x7788 0x1233>; };
  soc {
    #address-cells = <2>;
    #size-cells = <2>;
    ranges;
    scp@10500000 {
      compatible = "mediatek,scp"; reg = <0 0x10500000 0 0x80000>;
      status = [64 69 73 61 62 6c 65 64]; core_1 = "enable";
      scp_mem_key = "mediatek,reserve-memory-scp_share";
    };
    adsp@10600000 {
      compatible = "mediatek,audio_dsp"; reg = <0 0x10600000 0 0x10000>;
      status = [64 69 73 61 62 6c 65 64];
    };
    wifi@18000000 {
      compatible = "mediatek,wifi"; memory-region = <&wifi_pool>;
    };
    consys@18002000 {
      compatible = "mediatek,mt6779-consys"; status = "okay"; memory-region = <&consys_pool>;
    };
  };
/* SPDX-License-Identifier: BSD-2-Clause */
/* Synthetic DT fragment for the CPH2205 diagnostic policy tests. */
reserved-memory {
  #address-cells = <2>;
  #size-cells = <2>;
  ranges;
  barrier-a { no-map; reg = <0 0x7f800000 0 0x200000>; };
  mblock-11-SSPM-reserved {
    compatible = "mediatek,SSPM-reserved"; no-map; reg = <0 0x7fac0000 0 0x100000>;
  };
  rank0-end { no-map; reg = <0 0xbffff000 0 0x1000>; };
  rank1-end { no-map; reg = <1 0xbffff000 0 0x1000>; };
  reserve-memory-sspm_share {
    compatible = "mediatek,reserve-memory-sspm_share";
    no-map; status = "okay"; size = <0 0x510000>; alignment = <0 0x10000>;
    alloc-ranges = <0 0x40000000 0 0x60000000>;
  };
  consys_pool: consys-reserve-memory {
    compatible = "mediatek,consys-reserve-memory";
    no-map; test-flag; size = <0 0x400000>; alignment = <0 0x1000000>;
    alloc-ranges = <0 0x40000000 0 0x80000000>;
  };
  reserve-memory-adsp_share {
    compatible = "mediatek,reserve-memory-adsp_share";
    no-map; size = <0 0x1000000>; alignment = <0 0x10000>;
    alloc-ranges = <0 0x40000000 0 0x40000000>;
  };
  reserve-memory-scp_share {
    compatible = "mediatek,reserve-memory-scp_share";
    no-map; size = <0 0x380000>; alignment = <0 0x1000000>;
    alloc-ranges = <0 0x40000000 0 0x50000000>;
  };
  wifi_pool: wifi-reserve-memory {
    compatible = "shared-dma-pool";
    no-map; size = <0 0x600000>; alignment = <0 0x1000000>;
    alloc-ranges = <0 0x40000000 0 0x80000000>;
  };
  cma: ssmr-reserved-cma_memory {
    compatible = "shared-dma-pool"; reusable; test-flag;
    phandle = <0x1234>; linux,phandle = <0x1234>;
    size = <0 0x19000000>; alignment = <0 0x1000000>;
    alloc-range = <0 0xc0000000 0 0x10000000>;
  };
};
ssmr {
  compatible = "mediatek,trusted_mem";
  status = "okay";
  memory-region = <&cma>;
};
  psci { compatible = "arm,psci-1.0"; method = "smc"; phandle = <0x1235>; };
};
DTS
# LK writes the two disabled DSP statuses as eight raw bytes without a NUL.
dtc -Wno-unit_address_vs_reg -Wno-status_is_string -I dts -O dtb "$out/synthetic.dts" -o "$out/synthetic.dtb"
edk2="${EDK2_HEADERS:?Set EDK2_HEADERS to reviewed EDK2 sources}"
flags=(-std=c11 -Wall -Wextra -Werror -fshort-wchar -DOPPO_HOST_SSPM_PROJECTION -DOPPO_LK_CONSUMER_INVENTORY
  -I"$edk2/MdePkg/Include" -IOppoReno5LitePkg/Include)
libs=OppoReno5LitePkg/Library
sources=("$libs/OppoMemoryPlanLib/LkMemoryLab.c" "$libs/OppoMemoryPlanLib/LkInventory.c" "$libs/OppoMemoryPlanLib/OppoMemoryPlanLib.c"
  "$libs/OppoHandoffLib/OppoHandoffLib.c" "$libs/OppoFdtLib/OppoFdtLib.c"
  "$libs/OppoPlatformLib/OppoPlatformLib.c" scripts/test_lk_inventory.c)
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer "${sources[@]}" -o "$out/host"
"$out/host" "$out/synthetic.dtb" "$@"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -DNO_MSABI_VA_FUNCS -g -O1 -fsanitize=address,undefined \
  -fno-omit-frame-pointer scripts/test_split_band_map.c -o "$out/split-band"
"$out/split-band"
gcc "${flags[@]}" -I"$edk2/MdePkg/Include/X64" -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
  scripts/test_linux_efi_map.c "$libs/OppoMemoryPlanLib/OsMemoryMap.c" -o "$out/linux-efi-map"
"$out/linux-efi-map"
aarch64-linux-gnu-gcc "${flags[@]}" -I"$edk2/MdePkg/Include/AArch64" -O2 -mstrict-align \
  -static "${sources[@]}" -o "$out/arm64"
qemu-aarch64 "$out/arm64" "$out/synthetic.dtb" "$@"
