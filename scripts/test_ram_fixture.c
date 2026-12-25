/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the host fixtures with the same read libraries as the firmware. */
#include <Uefi.h>
#include <Library/OppoMsdcLib.h>
#include <Library/OppoSdPowerLib.h>
#include <assert.h>
#include <stdio.h>
#include "ram-devices.h"

static RamFixture machine;
static uint8_t fat[SD_IMAGE_BYTES];

static uint32_t exchange(void *ctx, bool wr, uint32_t addr, unsigned bytes, uint32_t v)
{
    assert(ctx == &machine);
    if (!fixture_access(ctx, wr, addr, bytes, &v)) {
        fprintf(stderr, "Unexpected %c %08x %u %08x\n", wr ? 'W' : 'R', addr, bytes, v);
        assert(0);
    }
    return v;
}

static UINT32 read_power(void *ctx, UINT32 reg)
{
    return exchange(ctx, false, 0x11016000 + reg, reg ? 2 : 1, 0);
}

static void write_power(void *ctx, UINT32 reg, UINT32 v)
{
    exchange(ctx, true, 0x11016000 + reg, reg ? 2 : 1, v);
}

static UINT32 read_sd(void *ctx, UINT32 reg)
{
    return exchange(ctx, false, 0x11240000 + reg, 4, 0);
}

static void write_sd(void *ctx, UINT32 reg, UINT32 v)
{
    exchange(ctx, true, 0x11240000 + reg, 4, v);
}

static void fake_delay(void *ctx, UINT32 us)
{
    assert(ctx == &machine && us && us <= 20000);
}

static void check_registers(void)
{
    RamFixture *m = &machine;
    uint32_t v = 0;
    fixture_setup(m, fat);
    assert(!fixture_access(m, true, 0x10007000, 4, &v));
    assert(!fixture_access(m, false, 0x10007000, 8, &v));
    assert(!fixture_access(m, true, 0x10007004, 4, &v));
    assert(!fixture_access(m, false, 0x11016000, 2, &v));
    assert(!fixture_access(m, true, 0x11016030, 2, &v));
    assert(!fixture_access(m, true, 0x11016050, 2, &v));
    assert(!fixture_access(m, false, 0x11016000, 1, &v));
    assert(!fixture_access(m, true, 0x11016024, 2, &v));
    assert(!fixture_access(m, true, 0x11c20030, 4, &v));
    assert(!fixture_access(m, true, 0x11240000, 4, &v));
    assert(!fixture_access(m, false, 0x1400a000, 4, &v));
    assert(!fixture_access(m, true, 0x1400902c, 4, &v));
    assert(!fixture_ldo_write(&m->power, 2, 0));
    assert(!fixture_ldo_write(&m->power, 9, 0xca));
    assert(!fixture_ldo_write(&m->power, 5, 0xc0));
    assert(exchange(m, false, 0x10007000, 4, 0) == 1);
    exchange(m, true, 0x10007000, 4, 0x22000000);
    assert(exchange(m, false, 0x10007000, 4, 0) == 0);
    assert(exchange(m, false, 0x1400802c, 4, 0) == 0x12);
    exchange(m, true, 0x1400802c, 4, 0x10);
    assert(exchange(m, false, 0x1400802c, 4, 0) == 0x10);
    m->bad_pinmux = true;
    assert(exchange(m, false, 0x10005400, 4, 0) == 0);
}

static void check_card(unsigned scenario)
{
    OPPO_SD_POWER p = {0};
    OPPO_MSDC card = {0};
    OPPO_I2C_IO i2c = {&machine, read_power, write_power, fake_delay};
    OPPO_MSDC_IO io = {&machine, read_sd, write_sd, fake_delay};
    RamFixture *m = &machine;
    static const uint32_t pads[] = {0x30, 0xc0, 0x60, 0x80, 0x90};
    uint8_t data[1024];
    uint32_t v = 0;

    fixture_setup(m, fat);
    m->power.no_power_good = scenario == 1;
    m->power.corrupt_crc = scenario == 2;
    m->sd.slow_only = scenario == 3;
    m->sd.inject_data_crc = scenario == 4;
    EFI_STATUS status = OppoSdPowerEnable(&i2c, &p);
    assert(fixture_i2c_restored(&m->power) && p.Restore == EFI_SUCCESS);
    if (scenario == 1 || scenario == 2) {
        assert(EFI_ERROR(status) && m->sd.commands == 0 && !fixture_vmc(&m->power));
        assert(m->power.ldo[5] == 0x80 && m->power.ldo[9] == 0x80 &&
               m->power.ldo[11] == 0x80 && !m->power.ldo[12] && m->power.ldo[15] == 0x25);
        if (scenario == 1) {
            assert(p.Rollback == EFI_SUCCESS && m->power.updates == 10);
        } else {
            assert(status == EFI_CRC_ERROR && !m->power.updates);
        }
        return;
    }
    assert(status == EFI_SUCCESS && m->power.updates == 5 && fixture_vmc(&m->power));
    assert(!fixture_ldo_write(&m->power, 15, 0x25));
    assert(!fixture_ldo_write(&m->power, 9, 0x80));
    for (unsigned i = 0; i < 5; i++) {
        uint32_t addr = 0x11c20000 + pads[i];
        exchange(m, true, addr, 4, exchange(m, false, addr, 4, 0));
    }
    exchange(m, true, 0x10000088, 4, 0x87);
    exchange(m, true, 0x10000004, 4, 1u << 24);
    exchange(m, true, 0x1000108c, 4, 0x10010);
    assert(OppoMsdcInitialize(&card, &io) == EFI_SUCCESS);
    assert(card.Blocks == SD_BLOCKS && card.BusWidth == 1 && card.ClockHz == 6500000);
    assert(OppoMsdcRead(&card, card.Blocks, 1, data) == EFI_INVALID_PARAMETER);
    status = OppoMsdcEnableFastRead(&card);
    assert(m->sd.slow == 4);
    if (scenario == 3 || scenario == 4) {
        assert(!card.Ready && status == (scenario == 3 ? EFI_UNSUPPORTED : EFI_CRC_ERROR));
        assert(m->sd.fast == (scenario == 4) && m->sd.crc_fault == (scenario == 4));
        return;
    }
    assert(status == EFI_SUCCESS && card.ClockHz == 13000000 && card.BusWidth == 4);
    assert(m->sd.fast == 4 && m->sd.high == 4);
    fat[512 * 8193 - 1] = 0xfe;
    fat[SD_IMAGE_BYTES - 1] = 0xec;
    assert(OppoMsdcRead(&card, 8192, 1, data) == EFI_SUCCESS && data[511] == 0xfe);
    assert(OppoMsdcRead(&card, SD_IMAGE_BYTES / 512 - 1, 2, data) == EFI_SUCCESS);
    assert(data[511] == 0xec && data[512] == 0 && data[1023] == 0);
    assert(m->sd.words == 128 * 11 && m->sd.finished == 11);
    assert(m->sd.covered[0] == 3 && m->sd.covered[1024] == 1 &&
           m->sd.covered[sizeof(m->sd.covered) - 1] == 0x80);
    assert(!fixture_access(m, true, 0x11240018, 4, &v)); /* TX */
    assert(!fixture_access(m, true, 0x11240098, 4, &v)); /* DMA */
    assert(!fixture_access(m, false, 0x1124001c, 4, &v)); /* empty */
    assert(!sd_command(&m->sd, 24 | (1u << 7) | (1u << 13)));
    assert(!sd_command(&m->sd, 18 | (1u << 7)));
    assert(!sd_command(&m->sd, 24 | (1u << 7)));
}

int main(void)
{
    check_registers();
    for (unsigned i = 0; i < 5; i++) {
        check_card(i);
    }
    puts("RAM machine fixtures passed register checks, native SD libraries and four error paths");
    return 0;
}
