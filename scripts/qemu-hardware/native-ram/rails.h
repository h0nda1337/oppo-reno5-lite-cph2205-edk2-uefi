/* SPDX-License-Identifier: BSD-2-Clause */
/* Legacy I2C5 packet and synthetic SD supply state. Synchronous transfers.
 * This models the register dialogue, not voltage, timing or load. */
#ifndef OPPO_RAM_FIXTURE_RAILS_H
#define OPPO_RAM_FIXTURE_RAILS_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t ctl[20];
    uint8_t ldo[16], tx[4], rx[2], sent, got, count;
    unsigned transfers, updates;
    bool no_power_good, corrupt_crc;
} FixturePower;

static uint8_t fixture_crc8(uint8_t address, uint8_t index, uint8_t value)
{
    const uint8_t bytes[3] = { address, index, value };
    uint8_t c = 0;
    for (unsigned i = 0; i < 3; i++) {
        c ^= bytes[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            c = (c << 1) ^ ((c >> 7) * 7);
        }
    }
    return c;
}

static bool fixture_vmch(const FixturePower *p)
{
    return p->ldo[11] == 0xc0 && p->ldo[12] == 0x40 && p->ldo[15] == 0x2a;
}

static bool fixture_vmc(const FixturePower *p)
{
    return fixture_vmch(p) && p->ldo[5] == 0xc0 && p->ldo[9] == 0xaa && !p->no_power_good;
}

static bool fixture_ldo_write(FixturePower *p, uint8_t r, uint8_t value)
{
    switch (r) {
    case 5:
        value &= ~4u;
        if (value != 0x80 && !(value == 0xc0 && fixture_vmch(p) && p->ldo[9] == 0xaa)) {
            return false;
        }
        break;
    case 9:
        if (p->ldo[5] != 0x80 || (value != 0xaa && value != 0x80)) {
            return false;
        }
        break;
    case 11:
        value &= ~4u;
        if (p->ldo[5] != 0x80 ||
            (value != 0x80 && !(value == 0xc0 && p->ldo[15] == 0x2a))) {
            return false;
        }
        break;
    case 12:
        if (p->ldo[5] != 0x80 || (value && value != 0x40)) {
            return false;
        }
        break;
    case 15:
        if (p->ldo[11] != 0x80 || (value != 0x2a && value != 0x25)) {
            return false;
        }
        break;
    default:
        return false;
    }
    p->ldo[r] = value;
    p->updates++;
    return true;
}

static bool fixture_transfer(FixturePower *p)
{
    const uint16_t *c = p->ctl;
    uint8_t reg = p->tx[0];
    if (c[2] || c[3] || c[12] != 0x8000 || c[18] != 0x0404 || p->got || p->count) {
        return false;
    }
    p->transfers++;
    p->ctl[3] = 1;
    if (c[6] == 1 && c[5] == 4 && c[4] == 0x28 && c[1] == 0xc8 && !c[17]) {
        return p->sent == 4 && !p->tx[3] &&
               p->tx[2] == fixture_crc8(0xc8, reg, p->tx[1]) &&
               fixture_ldo_write(p, reg, p->tx[1]);
    }
    if (c[6] != 2 || c[5] != 1 || c[4] != 0x3a || p->sent != 1) {
        return false;
    }
    if (c[1] == 0x68 && c[17] == 1 && reg == 0) {
        p->rx[0] = 0x53;
        p->count = 1;
        return true;
    }
    if (c[1] != 0xc8 || c[17] != 2 || reg >= 16 || !(0x9e30u & (1u << reg))) {
        return false;
    }
    p->count = 2;
    p->rx[0] = p->ldo[reg];
    if ((reg == 11 && fixture_vmch(p)) || (reg == 5 && fixture_vmc(p))) {
        p->rx[0] |= 4;
    }
    p->rx[1] = fixture_crc8(0xc9, reg, p->rx[0]) ^ (p->corrupt_crc && reg == 4);
    return true;
}

static bool fixture_i2c(FixturePower *p, bool wr, unsigned reg, unsigned n, uint32_t *v)
{
    if (reg / 4 >= sizeof(p->ctl) / sizeof(p->ctl[0]) || (reg & 3) || n != (reg ? 2u : 1u)) {
        return false;
    }
    if (reg == 0) {
        if (wr && p->sent < sizeof(p->tx)) {
            p->tx[p->sent++] = *v;
        } else if (!wr && p->got < p->count) {
            *v = p->rx[p->got++];
        } else {
            return false;
        }
        return true;
    }
    if (!wr) {
        *v = p->ctl[reg / 4];
        return true;
    }
    switch (reg) {
    case 0x0c:
        p->ctl[3] &= ~*v;
        return true;
    case 0x24:
        return *v == 1 && fixture_transfer(p);
    case 0x38:
        p->sent = p->got = p->count = 0;
        return *v == 1;
    case 0x04: case 0x08: case 0x10: case 0x14: case 0x18: case 0x1c:
    case 0x20: case 0x28: case 0x2c: case 0x34: case 0x44: case 0x48: case 0x4c:
        p->ctl[reg / 4] = *v;
        return true;
    default:
        return false;
    }
}

static bool fixture_i2c_restored(const FixturePower *p)
{
    for (unsigned i = 0; i < 20; i++) {
        if (p->ctl[i] != (i == 12 ? 0x8000 : 0)) {
            return false;
        }
    }
    return !p->sent && !p->got && !p->count;
}
#endif
