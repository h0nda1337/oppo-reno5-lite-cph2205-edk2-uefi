/* SPDX-License-Identifier: BSD-2-Clause */
/* Synthetic read-only CSD v2 card for the CPH2205 RAM acceptance test.
 * 8 GiB of logical sectors backed by a 64 MiB FAT volume and zero fill.
 * No DMA, writes, multiblock, tuning, alternate clocks or physical media.
 */
#ifndef OPPO_RAM_FIXTURE_SD_H
#define OPPO_RAM_FIXTURE_SD_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SD_IMAGE_BYTES (64u << 20)
#define SD_BLOCKS (1u << 24)
#define SD_RCA 0x12340000u

typedef struct {
    const uint8_t *image;
    uint8_t covered[SD_IMAGE_BYTES / 512 / 8];
    uint32_t cfg, iocon, ps, config, irq, argument, response[4];
    uint32_t last, attempts, offset, length, sector, width;
    uint32_t commands, slow, fast, finished, high, words;
    bool selected, block, crc_fault, slow_only, inject_data_crc;
} FixtureSd;

static bool sd_command(FixtureSd *s, uint32_t raw)
{
    uint32_t op = raw & 63, prev = s->last, arg = s->argument;
    uint32_t len = op == 17 ? 512 : op == 51 ? 8 : 0;
    uint32_t type = op == 0 ? 0 : op == 41 ? 3 :
                    op == 7 ? 7 : (op == 2 || op == 9) ? 2 : 1;
    uint32_t div = (s->cfg >> 8) & 0x7fff;

    if (raw != (op | (type << 7) | (len ? (1u << 11) | (len << 16) : 0)) ||
        (s->cfg & 0x0f) != 11 || (len && !s->block) ||
        (s->offset != s->length && op != 0)) {
        return false;
    }
    s->commands++;
    s->last = op;
    s->length = len;
    s->offset = 0;
    s->block = false;
    memset(s->response, 0, sizeof(s->response));
    s->irq |= 1u << 8;
    switch (op) {
    case 0:
        s->width = 1;
        s->attempts = 0;
        s->selected = false;
        return arg == 0 && div == 17;
    case 8:
        s->response[0] = 0x1aa;
        return prev == 0 && arg == 0x1aa;
    case 55:
        s->response[0] = 1u << 5;
        return arg == (s->selected ? SD_RCA : 0);
    case 41:
        s->response[0] = ++s->attempts < 2 ? 0xff8000 : 0xc0ff8000;
        return prev == 55 && !s->selected && arg == 0x40ff8000;
    case 2:
        for (unsigned i = 0; i < 4; i++) {
            s->response[i] = 0x10203040 + i;
        }
        return prev == 41 && s->attempts >= 2 && !arg;
    case 3:
        s->response[0] = SD_RCA;
        return prev == 2 && !arg;
    case 9:
        s->response[3] = (1u << 30) | 0x32; /* 25 MHz */
        s->response[2] = 9u << 16;
        s->response[1] = (SD_BLOCKS / 1024 - 1) << 16;
        return prev == 3 && arg == SD_RCA;
    case 7:
        s->selected = true;
        return prev == 9 && arg == SD_RCA;
    case 51:
        return prev == 55 && s->selected && !arg && s->width == 1 && div == 1;
    case 6:
        if (prev != 55 || !s->selected || arg != 2 || s->width != 1 || div != 1) {
            return false;
        }
        s->width = 4;
        return true;
    case 17:
        if (!s->selected || arg >= SD_BLOCKS ||
            ((s->config >> 16) & 3) != (s->width == 4) ||
            div != (s->width == 1)) {
            return false;
        }
        s->sector = arg;
        if (s->width == 4) {
            s->fast++;
        } else {
            s->slow++;
        }
        if (arg >= SD_IMAGE_BYTES / 512) {
            s->high++;
        }
        return true;
    default:
        return false;
    }
}

static bool sd_fifo(FixtureSd *s, uint32_t *word)
{
    uint32_t v = 0;
    if (s->offset >= s->length || (s->offset & 3)) {
        return false;
    }
    if (s->last == 51) {
        if (!s->offset) {
            v = s->slow_only ? 0x0102 : 0x0502;
        }
    } else if (s->last == 17 && s->length == 512 && s->sector < SD_BLOCKS) {
        if (s->sector < SD_IMAGE_BYTES / 512) {
            const uint8_t *p = s->image + s->sector * 512 + s->offset;
            v = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        }
        s->words++;
    } else {
        return false;
    }
    *word = v;
    s->offset += 4;
    if (s->offset == s->length) {
        s->irq |= 1u << 12;
        if (s->last == 17) {
            s->finished++;
            if (s->sector < SD_IMAGE_BYTES / 512) {
                s->covered[s->sector / 8] |= 1u << (s->sector % 8);
            }
            if (s->inject_data_crc && s->width == 4 && !s->crc_fault) {
                s->crc_fault = true;
                s->irq |= 1u << 15;
            }
        }
    }
    return true;
}

static bool sd_access(FixtureSd *s, bool wr, uint32_t reg, uint32_t *v)
{
    if (!wr) {
        uint32_t left = s->length - s->offset;
        switch (reg) {
        case 0: *v = s->cfg; break;
        case 4: *v = s->iocon; break;
        case 8: *v = s->ps | (1u << 16); break;
        case 0x0c: *v = s->irq; break;
        case 0x14: *v = left > 64 ? 64 : left; break;
        case 0x1c: return sd_fifo(s, v);
        case 0x30: *v = s->config; break;
        case 0x3c: case 0xf0: *v = 0; break;
        case 0x40: case 0x44: case 0x48: case 0x4c:
            *v = s->response[(reg - 0x40) / 4]; break;
        default: return false;
        }
        return true;
    }
    switch (reg) {
    case 0:
        if (*v != (s->cfg | 4u) && *v != 0x118b && *v != 0x18b && *v != 0x8b) {
            return false;
        }
        s->cfg = (*v & ~4u) | 0x80;
        break;
    case 4: s->iocon = *v; break;
    case 8: s->ps = *v; break;
    case 0x0c: s->irq &= ~*v; break;
    case 0x10: return !*v;
    case 0x14: return *v == (1u << 31);
    case 0x30:
        if (((*v >> 16) & 3) > 1) {
            return false;
        }
        s->config = *v;
        break;
    case 0x34: return sd_command(s, *v);
    case 0x38: s->argument = *v; break;
    case 0x50: s->block = *v == 1; return s->block;
    default: return false;
    }
    return true;
}
#endif
