// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

/*
 * Host tests for THE TRICK's maths and address memory. From the_poom/:
 *   cc -Wall -Wextra -Iapplications/poom_app_pack/include tests/host/test_trick_core.c \
 *      applications/poom_app_pack/src/trick_core.c -lm -o /tmp/test_trick_core && /tmp/test_trick_core
 */

#include "trick_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_failed;

#define CHECK(cond)                                                        \
    do                                                                     \
    {                                                                      \
        if(!(cond))                                                        \
        {                                                                  \
            ++s_failed;                                                    \
            printf("FAIL %s:%d: %s\n", __func__, __LINE__, #cond);         \
        }                                                                  \
    } while(0)

static float angle_error_(float a, float b)
{
    const float d = fabsf(trick_wrap360(a - b));
    return (d > 180.0f) ? 360.0f - d : d;
}

static float noise_(float amplitude)
{
    return amplitude * ((2.0f * (float)rand() / (float)RAND_MAX) - 1.0f);
}

/* Turn on the spot from start to start+sweep with a transmitter at target. */
static void turn_(trick_bearing_t *b, float target, float swing, float noise, float start, float sweep)
{
    (void)memset(b, 0, sizeof(*b));
    for(float h = start; h < start + sweep; h += 5.0f)
    {
        const float rad = (h - target) * 3.14159265f / 180.0f;
        trick_bearing_add(b, h, -65.0f + (swing * cosf(rad)) + noise_(noise), 10U);
    }
}

static void test_bearing_(void)
{
    trick_bearing_t b;
    float deg = 0.0f;

    for(float target = 0.0f; target < 360.0f; target += 15.0f)
    {
        turn_(&b, target, 6.0f, 2.0f, 200.0f, 360.0f);
        CHECK(trick_bearing_fit(&b, 11U, &deg));
        CHECK(angle_error_(deg, target) < 20.0f);
    }

    turn_(&b, 90.0f, 6.0f, 0.0f, 0.0f, 180.0f); /* Half a turn. */
    CHECK(!trick_bearing_fit(&b, 11U, &deg));
    turn_(&b, 90.0f, 0.0f, 0.0f, 0.0f, 360.0f); /* Same strength everywhere. */
    CHECK(!trick_bearing_fit(&b, 11U, &deg));

    turn_(&b, 90.0f, 6.0f, 0.0f, -720.0f, 360.0f); /* Headings outside 0..360. */
    CHECK(trick_bearing_coverage(&b, 11U) == TRICK_BEARING_BINS);
    CHECK(trick_bearing_fit(&b, 11U, &deg));
    CHECK(!trick_bearing_fit(&b, 11U + TRICK_BEARING_AGE_S, &deg)); /* Readings expire. */
    CHECK(trick_bearing_coverage(&b, 11U + TRICK_BEARING_AGE_S) == 0U);
}

static void test_distance_(void)
{
    CHECK(fabsf(trick_distance_m(TRICK_KIND_WIFI, 6U, -40.0f) - 1.0f) < 0.01f);
    CHECK(fabsf(trick_distance_m(TRICK_KIND_BLE, 0U, -59.0f) - 1.0f) < 0.01f);
    CHECK(trick_distance_m(TRICK_KIND_WIFI, 6U, -70.0f) > trick_distance_m(TRICK_KIND_WIFI, 6U, -60.0f));
    CHECK(trick_distance_m(TRICK_KIND_WIFI, 6U, 0.0f) >= 0.3f);
    CHECK(trick_distance_m(TRICK_KIND_WIFI, 6U, -127.0f) <= 150.0f);
}

static void test_seen_(void)
{
    trick_seen_entry_t entries[3] = {0};
    trick_seen_table_t t = {.entries = entries, .cap = 3U, .session = 1U};
    const uint8_t a[6] = {2, 0, 0, 0, 0, 1}, b[6] = {2, 0, 0, 0, 0, 2};
    const uint8_t c[6] = {2, 0, 0, 0, 0, 3}, d[6] = {2, 0, 0, 0, 0, 4};
    uint16_t earlier = 9U;

    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, a, "home", &earlier));
    CHECK((earlier == 0U) && t.dirty && (t.count == 1U));
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, a, "home", &earlier)); /* Same session. */
    CHECK(earlier == 0U);

    t.session = 2U;
    CHECK(trick_seen_table_note(&t, TRICK_KIND_WIFI, a, "home", &earlier));
    CHECK(earlier == 1U);
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, a, "home", &earlier)); /* One alert a session. */
    CHECK(earlier == 1U);
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_BLE, a, "", &earlier)); /* Other radio, new entry. */
    CHECK((earlier == 0U) && (t.count == 2U));

    t.session = 3U;
    entries[0].flags = TRICK_SEEN_IGNORED;
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, a, "home", &earlier));
    CHECK(earlier == 2U);

    /* Full table: the oldest entry goes, an ignored one stays. */
    t.session = 4U;
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, b, "", &earlier));
    t.session = 5U;
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, c, "", &earlier));
    CHECK(t.count == 3U);
    CHECK(memcmp(entries[0].addr, a, 6U) == 0);
    CHECK((entries[1].kind == TRICK_KIND_WIFI) && (memcmp(entries[1].addr, c, 6U) == 0));
    entries[1].flags = entries[2].flags = TRICK_SEEN_IGNORED;
    CHECK(!trick_seen_table_note(&t, TRICK_KIND_WIFI, d, "", &earlier)); /* Nothing may be evicted. */
    CHECK(t.count == 3U);
}

static void test_text_and_addresses_(void)
{
    char out[8];
    const uint8_t fixed[6] = {0xC1, 0, 0, 0, 0, 0}, rotating[6] = {0x41, 0, 0, 0, 0, 0};

    trick_clean_name(out, sizeof(out), "a,\"\n\xC3z", 6U);
    CHECK(strcmp(out, "a____z") == 0);
    trick_clean_name(out, sizeof(out), "0123456789", 10U);
    CHECK(strcmp(out, "0123456") == 0);

    CHECK(trick_ble_addr_rotates(true, rotating));
    CHECK(!trick_ble_addr_rotates(true, fixed));
    CHECK(!trick_ble_addr_rotates(false, rotating));
}

static void test_zones_(void)
{
    const uint8_t clear[3] = {10U, 80U, 50U}, close[3] = {10U, 80U, 60U}, full[2] = {100U, 100U}, zero[2] = {0U, 0U};
    const bool one[3] = {false, true, false}, none[3] = {false, false, false}, both[2] = {true, true};
    const uint8_t a[6] = {0x10, 1, 2, 3, 4, 5}, a2[6] = {0x12, 1, 2, 3, 4, 9}, b[6] = {0x10, 1, 2, 3, 5, 5};

    CHECK(trick_zone_pick(clear, one, 3) == 1);
    CHECK(trick_zone_pick(clear, none, 3) == TRICK_ZONE_NONE);
    CHECK(trick_zone_pick(close, one, 3) == TRICK_ZONE_SEVERAL); /* No clear lead. */
    CHECK(trick_zone_pick(full, both, 2) == TRICK_ZONE_SEVERAL); /* Both at the limit. */
    CHECK(trick_zone_pick(&clear[1], &one[1], 1) == 0);
    CHECK(trick_zone_pick(zero, one, 1) == TRICK_ZONE_NONE);
    CHECK(trick_zone_pick(clear, one, 0) == TRICK_ZONE_NONE);

    CHECK(trick_same_router(a, a2));
    CHECK(!trick_same_router(a, b));
}

static void test_meter_(void)
{
    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -110.0f, 9U, 0U) == 1U); /* Heard at all: one LED. */
    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -30.0f, 9U, 0U) == 9U);
    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -41.0f, 9U, 0U) == 8U);
    CHECK(trick_signal_leds(TRICK_KIND_BLE, -49.0f, 9U, 0U) == 9U);

    uint8_t last = 1U;
    for(float dbm = -100.0f; dbm <= -30.0f; dbm += 1.0f)
    {
        const uint8_t lit = trick_signal_leds(TRICK_KIND_WIFI, dbm, 9U, last);
        CHECK((lit == last) || (lit == last + 1U));
        last = lit;
    }
    CHECK(last == 9U);

    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -41.0f, 9U, 9U) == 9U); /* A small dip does not flicker. */
    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -42.0f, 9U, 9U) == 8U);
    CHECK(trick_signal_leds(TRICK_KIND_WIFI, -95.0f, 9U, 9U) == 1U);
}

int main(void)
{
    srand(1);
    test_bearing_();
    test_distance_();
    test_seen_();
    test_meter_();
    test_text_and_addresses_();
    test_zones_();
    printf(s_failed ? "%d checks failed\n" : "trick_core: all checks passed\n", s_failed);
    return (s_failed != 0) ? 1 : 0;
}
