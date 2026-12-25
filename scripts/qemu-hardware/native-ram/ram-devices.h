/* SPDX-License-Identifier: BSD-2-Clause */
/* Isolated register fixtures for a single boot of sd-linux-audit-lab.
 * Every address below is a guest address. No access to host devices. */
#ifndef OPPO_RAM_FIXTURE_DEVICES_H
#define OPPO_RAM_FIXTURE_DEVICES_H
#include "rails.h"
#include "sd-reader.h"

typedef struct {
    FixturePower power;
    FixtureSd sd;
    unsigned reads, writes, pads, clocks;
    bool wdt_off, plane_changed, bad_pinmux;
} RamFixture;

static void fixture_setup(RamFixture *m, const uint8_t *fat)
{
    memset(m, 0, sizeof(*m));
    m->power.ctl[12] = 0x8000;
    m->power.ldo[5] = m->power.ldo[9] = m->power.ldo[11] = 0x80;
    m->power.ldo[15] = 0x25;
    m->sd.image = fat;
}

static bool fixture_display(RamFixture *m, bool wr, uint32_t addr, uint32_t *v)
{
    if (wr) {
        if (addr != 0x1400802c || *v != 0x10 || m->plane_changed) {
            return false;
        }
        m->plane_changed = true;
        return true;
    }
    switch (addr) {
    case 0x14000100: *v = 0x334fffe0; break;
    case 0x1400800c: case 0x1400900c: case 0x1400902c: *v = 1; break;
    case 0x1400802c: *v = m->plane_changed ? 0x10 : 0x12; break;
    case 0x14008324: case 0x14009324: case 0x1400805c: case 0x1400903c:
        *v = 0; break;
    case 0x14008024: case 0x14009024: *v = 0x07000001; break;
    case 0x14008020: case 0x14009020: case 0x14008058: case 0x14009038:
        *v = 0x09600438; break;
    case 0x14008050: *v = 0x21ff; break;
    case 0x14008f60: *v = 0x76f16000; break;
    case 0x14008064: *v = 0x21ff10e0; break;
    case 0x14009030: *v = 0x31ff; break;
    case 0x14009f40: *v = 0x76520000; break;
    case 0x14009044: *v = 0x21ff1100; break;
    default: return false;
    }
    return true;
}

static bool fixture_pads(RamFixture *m, bool wr, uint32_t addr, uint32_t *v)
{
    static const struct {
        uint32_t addr, value;
    } pads[] = {
        { 0x11c20030, 0x01ffffff }, { 0x11c200c0, 0x069f },
        { 0x11c20060, 0x0b41 }, { 0x11c20080, 0x0480 }, { 0x11c20090, 0x3f }
    };
    for (unsigned i = 0; i < sizeof(pads) / sizeof(*pads); i++) {
        if (addr == pads[i].addr) {
            if (wr) {
                if (*v != pads[i].value) {
                    return false;
                }
                m->pads |= 1u << i;
            } else {
                *v = pads[i].value;
            }
            return true;
        }
    }
    return false;
}

static bool fixture_access(RamFixture *m, bool wr, uint32_t addr, unsigned n, uint32_t *v)
{
    if (wr) {
        m->writes++;
    } else {
        m->reads++;
    }
    if (addr >= 0x11016000 && addr < 0x11016100) {
        return fixture_i2c(&m->power, wr, addr - 0x11016000, n, v);
    }
    if (n != 4 || (addr & 3)) {
        return false;
    }
    if (addr >= 0x14000000 && addr < 0x14010000) {
        return fixture_display(m, wr, addr, v);
    }
    if (addr >= 0x11c20000 && addr < 0x11c21000) {
        return fixture_pads(m, wr, addr, v);
    }
    if (addr >= 0x11240000 && addr < 0x11241000) {
        return m->pads == 31 && m->clocks == 3 && fixture_vmc(&m->power) &&
               fixture_i2c_restored(&m->power) && sd_access(&m->sd, wr, addr - 0x11240000, v);
    }
    if (wr) {
        if (addr == 0x10007000 && *v == 0x22000000 && !m->wdt_off) {
            m->wdt_off = true;
            return true;
        }
        if ((addr == 0x10000088 && *v == 0x87 && !m->clocks) ||
            (addr == 0x10000004 && *v == 1u << 24 && m->clocks == 1) ||
            (addr == 0x1000108c && *v == 0x10010 && m->clocks == 2)) {
            m->clocks++;
            return true;
        }
        return false;
    }
    switch (addr) {
    case 0x10007000: *v = m->wdt_off ? 0 : 1; break;
    case 0x100000b0: *v = 0x03030302; break;
    case 0x100010ac: case 0x10000080: case 0x10001094: *v = 0; break;
    case 0x10005330: *v = 0x00111010; break;
    case 0x10005600: *v = 2; break;
    case 0x10005400: *v = m->bad_pinmux ? 0 : 0x11111111; break;
    case 0x10005410: *v = 0x11111111; break;
    case 0x10005310: *v = 0x40000; break;
    default: return false;
    }
    return true;
}
#endif
