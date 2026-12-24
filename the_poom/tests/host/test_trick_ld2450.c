// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * Host tests for the LD2450 decoder. From the_poom/:
 *   cc -Wall -Wextra -Iapplications/poom_app_pack/include tests/host/test_trick_ld2450.c \
 *      applications/poom_app_pack/src/trick_ld2450.c -o /tmp/test_trick_ld2450 && /tmp/test_trick_ld2450
 */

#include "trick_ld2450.h"

#include <stdio.h>
#include <string.h>

static int s_failed;

#define CHECK(cond)                                                \
    do                                                             \
    {                                                              \
        if(!(cond))                                                \
        {                                                          \
            ++s_failed;                                            \
            printf("FAIL %s:%d: %s\n", __func__, __LINE__, #cond); \
        }                                                          \
    } while(0)

/* The worked example in the manufacturer's manual: one target at -782, 1713 mm, -16 cm/s. */
static const uint8_t s_example[TRICK_LD2450_FRAME_LEN] = {
    0xAA, 0xFF, 0x03, 0x00, 0x0E, 0x03, 0xB1, 0x86, 0x10, 0x00, 0x40, 0x01, 0, 0, 0,
    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0, 0x55, 0xCC,
};

static int feed_(trick_ld2450_parser_t *p, const uint8_t *data, size_t len, trick_ld2450_scan_t *out)
{
    int frames = 0;
    for(size_t i = 0U; i < len; ++i) frames += trick_ld2450_feed(p, data[i], out) ? 1 : 0;
    return frames;
}

static void check_example_(const trick_ld2450_scan_t *s)
{
    CHECK(s->count == 1U);
    CHECK((s->target[0].x_mm == -782) && (s->target[0].y_mm == 1713) && (s->target[0].speed_cms == -16));
}

static void test_frames_(void)
{
    trick_ld2450_parser_t p = {0};
    trick_ld2450_scan_t s = {0};
    uint8_t frame[TRICK_LD2450_FRAME_LEN];

    CHECK(feed_(&p, s_example, sizeof(s_example), &s) == 1);
    check_example_(&s);

    /* Split anywhere, as Bluetooth packets may be. */
    for(size_t cut = 1U; cut < sizeof(s_example); ++cut)
    {
        CHECK(feed_(&p, s_example, cut, &s) == 0);
        CHECK(feed_(&p, &s_example[cut], sizeof(s_example) - cut, &s) == 1);
        check_example_(&s);
    }

    /* Third slot only, on the right. */
    (void)memset(frame, 0, sizeof(frame));
    (void)memcpy(frame, s_example, 4U);
    frame[20] = 0xE8; frame[21] = 0x83; /* +1000 */
    frame[22] = 0xD0; frame[23] = 0x87; /* +2000 */
    frame[28] = 0x55; frame[29] = 0xCC;
    CHECK(feed_(&p, frame, sizeof(frame), &s) == 1);
    CHECK((s.count == 1U) && (s.target[0].x_mm == 1000) && (s.target[0].y_mm == 2000));

    (void)memset(&frame[4], 0, 24U); /* Nobody. */
    CHECK(feed_(&p, frame, sizeof(frame), &s) == 1);
    CHECK(s.count == 0U);
}

static void test_noise_(void)
{
    trick_ld2450_parser_t p = {0};
    trick_ld2450_scan_t s = {0};
    const uint8_t noise[] = {0x00, 0xAA, 0xAA, 0xFF, 0x03, 0xAA};
    uint8_t bad[TRICK_LD2450_FRAME_LEN];

    CHECK(feed_(&p, noise, sizeof(noise), &s) == 0);
    CHECK(feed_(&p, s_example, sizeof(s_example), &s) == 1);
    check_example_(&s);

    /* A frame cut short must not swallow the whole frame after it. */
    CHECK(feed_(&p, s_example, 17U, &s) == 0);
    CHECK(feed_(&p, s_example, sizeof(s_example), &s) == 1);
    check_example_(&s);

    (void)memcpy(bad, s_example, sizeof(bad));
    bad[28] = 0U;
    CHECK(feed_(&p, bad, sizeof(bad), &s) == 0);
    CHECK(feed_(&p, s_example, sizeof(s_example), &s) == 1);
    check_example_(&s);
}

int main(void)
{
    test_frames_();
    test_noise_();
    printf(s_failed ? "%d checks failed\n" : "trick_ld2450: all checks passed\n", s_failed);
    return (s_failed != 0) ? 1 : 0;
}
