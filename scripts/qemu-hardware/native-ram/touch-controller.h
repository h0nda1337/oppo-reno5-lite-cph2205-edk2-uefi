/* SPDX-License-Identifier: BSD-2-Clause */
/* Independent test model for one FT3518 on the synthetic CPH2205.
 * Guest-visible traffic is exclusively I2C0, GPIO and clock MMIO.
 * A fixed opt-in stroke only exists in this PC build. No host input devices.
 */
#ifndef OPPO_FIXTURE_TOUCH_H
#define OPPO_FIXTURE_TOUCH_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t direction[2], data[2], gate, mux;
    uint16_t ctr[20];
    uint8_t frame[63], fifo[8], index, count, sent, pos;
    unsigned ids, scans, motion, strokes, step, started, gap;
    bool bad_id, nack, timeout, locked, ignore_divider, no_gate, gesture;
} FixtureTouch;

static void fixture_touch_init(FixtureTouch *s)
{
    memset(s, 0, sizeof(*s));
    s->ctr[0x30/4] = 0x8000;
    s->gate = 0x800;
    /* Neighbour bits must survive every operation. */
    s->direction[0] = 0x00400004;
    s->direction[1] = 0x00800000;
    s->data[0] = 0x40000000;
    s->data[1] = 0x00000002;
    s->mux = 0x10000001;
}

/* Two optional strokes, both confined to the country list of the lab image.
 * No motion until the observer explicitly arms a stroke on this PC. */
static void fixture_touch_scan(FixtureTouch *s)
{
    uint8_t *p = s->frame;
    ++s->scans;
    memset(p, 0xff, sizeof(s->frame));
    p[2] = 0;
    if (!s->step && s->gesture && !(s->scans % 8) && s->strokes < 2 &&
        FIXTURE_TOUCH_ARMED(s->strokes)) {
        s->step = 1;
    }
    if (s->step) {
        unsigned t = s->step - 1;
        unsigned x = 440;
        unsigned y = s->strokes ? 1220 + 18 * t : 1652 - 18 * t;

        /* One then two FF markers inside the return stroke. The real
         * panel can report this between two samples of the same drag. */
        if (s->strokes && (t == 8 || t == 16) && s->gap < t / 8) {
            ++s->gap;
            p[2] = 0xff;
            return;
        }
        s->gap = 0;
        /* 1 is gesture ID, 2 is contact count, 3..8 is contact slot zero. */
        p[1] = 0;
        p[2] = 1;
        p[3] = (t ? 0x80 : 0) | (x >> 8);
        p[4] = x;
        p[5] = y >> 8;
        p[6] = y;
        p[7] = 5;
        p[8] = 0x30;
        ++s->motion;
        if (++s->step == 26) {
            ++s->strokes;
            s->step = 0;
        }
    }
}

static bool fixture_touch_go(FixtureTouch *s)
{
    unsigned first = s->index;
    unsigned n = s->ctr[0x44/4];

    if (s->sent != 1 || s->count || !n || n > 8 ||
        s->ctr[0x04/4] != 0x70 || s->ctr[0x10/4] != 0x3a ||
        s->ctr[0x14/4] != 1 || s->ctr[0x18/4] != 2 ||
        s->ctr[0x1c/4] != 10 || s->ctr[0x20/4] != 0x3f ||
        s->ctr[0x28/4] != 0x1801 || s->ctr[0x2c/4] != 0x3f ||
        s->ctr[0x30/4] != 0x8000 || s->ctr[0x34/4] != 3 ||
        s->ctr[0x48/4] != 0x404 || s->ctr[0x4c/4] != 65535 ||
        s->mux != 0x10011001 || !(s->direction[0] & 16) ||
        !(s->direction[1] & (1u << 26)) || !(s->data[0] & 16) ||
        !(s->data[1] & (1u << 26))) {
        return false;
    }
    ++s->started;
    s->sent = 0;
    if (s->nack || s->timeout) {
        s->ctr[3] = s->nack ? 2 : 0;
        return true;
    }
    if (n == 1 && (first == 0xa3 || first == 0x9f)) {
        ++s->ids;
        s->fifo[0] = first == 0xa3 ? 0x54 : (s->bad_id ? 0x53 : 0x52);
    } else if (first && first + n <= sizeof(s->frame) && s->ids >= 2) {
        if (first == 1) {
            fixture_touch_scan(s);
        }
        memcpy(s->fifo, &s->frame[first], n);
    } else {
        return false;
    }
    s->count = n;
    s->pos = 0;
    s->ctr[3] = 1;
    return true;
}

static bool fixture_touch_bus(FixtureTouch *s, bool wr, unsigned off, unsigned n, uint32_t *v)
{
    if (s->gate || off > 0x4c || (off & 3) || n != (off ? 2u : 1u)) {
        return false;
    }
    if (!off) {
        if (wr) {
            if (s->sent || s->count) {
                return false;
            }
            s->sent = 1;
            s->index = *v;
        } else {
            if (s->pos >= s->count) {
                return false;
            }
            *v = s->fifo[s->pos++];
            if (s->pos == s->count) {
                s->count = s->pos = 0;
            }
        }
        return true;
    }
    if (!wr) {
        *v = s->ctr[off/4];
        return true;
    }
    switch (off) {
    case 0x0c:
        s->ctr[3] &= ~*v;
        return true;
    case 0x38:
        s->count = s->sent = s->pos = 0;
        return *v == 1;
    case 0x24:
        return *v == 1 && fixture_touch_go(s);
    case 0x10:
        if (*v & 0x104) {
            return false;
        }
        break;
    case 0x48:
        if (s->ignore_divider) {
            return true;
        }
        break;
    case 4: case 0x14: case 0x18: case 0x1c: case 0x20:
    case 0x28: case 0x2c: case 0x34: case 0x44: case 0x4c:
        break;
    default:
        return false;
    }
    s->ctr[off/4] = *v;
    return true;
}

static bool fixture_touch_board(FixtureTouch *s, bool wr, unsigned addr, unsigned n, uint32_t *v)
{
    if (n != 4 || (addr & 3)) {
        return false;
    }
    if (addr == 0x10001090 && !wr) {
        *v = 0x80000000 | s->gate;
        return true;
    }
    if ((addr == 0x10001080 || addr == 0x10001084) && wr && *v == 0x800) {
        if (!s->no_gate) {
            s->gate = addr == 0x10001084 ? 0 : 0x800;
        }
        return true;
    }
    if ((addr == 0x10005300 || addr == 0x10005370) && !wr) {
        *v = s->locked ? 0x10100 : 0;
        return true;
    }
    if (addr == 0x10005360) {
        if (wr) {
            if (*v != 0x10011001 && *v != 0x10000001) {
                return false;
            }
            s->mux = *v;
        } else {
            *v = s->mux;
        }
        return true;
    }
    unsigned off = addr - 0x10005000;
    if ((off & ~0x11cu) == 0) {
        unsigned i = (off >> 4) & 1;
        uint32_t *p = (off & 0x100) ? &s->data[i] : &s->direction[i];
        if (!wr && !(off & 15)) {
            *v = *p;
            return true;
        }
        if (wr && *v == (i ? 1u << 26 : 16)) {
            if ((off & 15) == 4) {
                *p |= *v;
                return true;
            }
            if ((off & 15) == 8) {
                *p &= ~*v;
                return true;
            }
        }
    }
    return false;
}
#endif
