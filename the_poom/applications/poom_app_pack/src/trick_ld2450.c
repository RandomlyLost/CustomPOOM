// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_ld2450.h"

#include <string.h>

static const uint8_t s_head[4] = {0xAA, 0xFF, 0x03, 0x00};

/* Little-endian magnitude; the top bit is set for POSITIVE values. */
static int16_t value_(const uint8_t *b)
{
    const int16_t v = (int16_t)(((uint16_t)(b[1] & 0x7FU) << 8) | b[0]);
    return ((b[1] & 0x80U) != 0U) ? v : (int16_t)-v;
}

static bool prefix_ok_(const trick_ld2450_parser_t *p)
{
    const size_t n = (p->len < sizeof(s_head)) ? p->len : sizeof(s_head);
    return memcmp(p->buf, s_head, n) == 0;
}

/* Drops bytes from the front until the rest could be the start of a frame. */
static void resync_(trick_ld2450_parser_t *p)
{
    do
    {
        --p->len;
        (void)memmove(p->buf, &p->buf[1], p->len);
    } while((p->len > 0U) && !prefix_ok_(p));
}

bool trick_ld2450_feed(trick_ld2450_parser_t *p, uint8_t byte, trick_ld2450_scan_t *out)
{
    p->buf[p->len++] = byte;
    if(!prefix_ok_(p)) resync_(p);
    if(p->len < TRICK_LD2450_FRAME_LEN) return false;
    if((p->buf[28] != 0x55U) || (p->buf[29] != 0xCCU))
    {
        resync_(p);
        return false;
    }

    out->count = 0U;
    for(uint32_t i = 0U; i < TRICK_LD2450_TARGETS; ++i)
    {
        const uint8_t *b = &p->buf[4U + (8U * i)];
        const trick_ld2450_target_t t = {.x_mm = value_(b), .y_mm = value_(&b[2]), .speed_cms = value_(&b[4])};
        /* Unused slots are all zero. */
        if(t.y_mm > 0) out->target[out->count++] = t;
    }
    p->len = 0U;
    return true;
}
