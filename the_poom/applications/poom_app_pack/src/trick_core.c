// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_core.h"

#include <math.h>
#include <string.h>

#define TRICK_PI_F             (3.14159265f)
#define TRICK_BIN_DEG          (360.0f / (float)TRICK_BEARING_BINS)
/* A fit needs readings from most of the circle and no large unseen gap. */
#define TRICK_FIT_MIN_BINS     (10U)
#define TRICK_FIT_MAX_GAP      (4U)
/* Peak-to-mean swing (dB) that body shadowing must produce, and how far it must exceed noise. */
#define TRICK_FIT_MIN_SWING_DB (1.5f)
#define TRICK_FIT_MIN_SIGMA    (3.0f)

/* Signal meter: the weakest useful signal, and the strength that lights every LED. */
#define TRICK_METER_FLOOR_DBM     (-95.0f)
#define TRICK_METER_FULL_WIFI_DBM (-40.0f)
#define TRICK_METER_FULL_BLE_DBM  (-50.0f)
#define TRICK_METER_HOLD_DB       (1.5f)

float trick_distance_m(trick_kind_t kind, uint8_t channel, float rssi_dbm)
{
    /* Typical signal at 1 m and indoor path-loss exponent 2.7. Walls and transmit power shift
     * the result by a factor of two or more, so callers must label it as an estimate. */
    const float at_1m = (kind == TRICK_KIND_BLE) ? -59.0f : (channel > 14U) ? -46.0f : -40.0f;
    const float d = powf(10.0f, (at_1m - rssi_dbm) / 27.0f);
    return (d < 0.3f) ? 0.3f : (d > 150.0f) ? 150.0f : d;
}

float trick_wrap360(float deg)
{
    deg = fmodf(deg, 360.0f);
    if(deg < 0.0f) deg += 360.0f;
    return (deg >= 360.0f) ? 0.0f : deg;
}

/* cos() of each bin's direction. The radar fits every visible device on each redraw and the C5 has
 * no floating point unit, so the values are not recomputed. */
static const float s_cos[TRICK_BEARING_BINS] = {
    1.0f, 0.92387953f, 0.70710678f, 0.38268343f, 0.0f, -0.38268343f, -0.70710678f, -0.92387953f,
    -1.0f, -0.92387953f, -0.70710678f, -0.38268343f, 0.0f, 0.38268343f, 0.70710678f, 0.92387953f,
};

static float bin_cos_(uint32_t i)
{
    return s_cos[i % TRICK_BEARING_BINS];
}

static float bin_sin_(uint32_t i)
{
    return s_cos[(i + (3U * TRICK_BEARING_BINS / 4U)) % TRICK_BEARING_BINS];
}

static bool bin_live_(const trick_bearing_t *b, uint32_t i, uint32_t now_s)
{
    return (b->stamp_s[i] != 0U) && ((now_s - b->stamp_s[i]) <= TRICK_BEARING_AGE_S);
}

void trick_bearing_add(trick_bearing_t *b, float heading_deg, float rssi_dbm, uint32_t now_s)
{
    const uint32_t i = (uint32_t)((trick_wrap360(heading_deg) / TRICK_BIN_DEG) + 0.5f) % TRICK_BEARING_BINS;
    const int16_t v = (int16_t)lroundf(rssi_dbm * 16.0f);

    b->rssi_x16[i] = bin_live_(b, i, now_s) ? (int16_t)((((int32_t)b->rssi_x16[i] * 3) + v) / 4) : v;
    b->stamp_s[i] = now_s;
}

uint8_t trick_bearing_coverage(const trick_bearing_t *b, uint32_t now_s)
{
    uint8_t n = 0U;
    for(uint32_t i = 0U; i < TRICK_BEARING_BINS; ++i) n = (uint8_t)(n + (bin_live_(b, i, now_s) ? 1U : 0U));
    return n;
}

bool trick_bearing_fit(const trick_bearing_t *b, uint32_t now_s, float *out_deg)
{
    /* Least squares for rssi = m + a*cos(heading) + b*sin(heading). */
    float n = 0.0f, c = 0.0f, s = 0.0f, cc = 0.0f, cs = 0.0f, ss = 0.0f;
    float r = 0.0f, rc = 0.0f, rs = 0.0f, err = 0.0f;
    uint32_t gap = 0U;

    if(trick_bearing_coverage(b, now_s) < TRICK_FIT_MIN_BINS) return false;
    for(uint32_t i = 0U; i < 2U * TRICK_BEARING_BINS; ++i)
    {
        gap = bin_live_(b, i % TRICK_BEARING_BINS, now_s) ? 0U : gap + 1U;
        if(gap > TRICK_FIT_MAX_GAP) return false;
    }

    for(uint32_t i = 0U; i < TRICK_BEARING_BINS; ++i)
    {
        if(!bin_live_(b, i, now_s)) continue;
        const float x = bin_cos_(i), y = bin_sin_(i), v = (float)b->rssi_x16[i] / 16.0f;
        n += 1.0f; c += x; s += y; cc += x * x; cs += x * y; ss += y * y;
        r += v; rc += v * x; rs += v * y;
    }
    /* Remove the mean, then solve the remaining 2x2 system. */
    cc -= c * c / n; ss -= s * s / n; cs -= c * s / n;
    rc -= r * c / n; rs -= r * s / n;
    const float det = (cc * ss) - (cs * cs);
    if(det < 1.0f) return false;
    const float ka = ((rc * ss) - (rs * cs)) / det;
    const float kb = ((rs * cc) - (rc * cs)) / det;
    const float mean = (r - (ka * c) - (kb * s)) / n;
    const float swing = sqrtf((ka * ka) + (kb * kb));

    for(uint32_t i = 0U; i < TRICK_BEARING_BINS; ++i)
    {
        if(!bin_live_(b, i, now_s)) continue;
        const float e = ((float)b->rssi_x16[i] / 16.0f) - mean - (ka * bin_cos_(i)) - (kb * bin_sin_(i));
        err += e * e;
    }
    const float sigma = sqrtf((err / (n - 3.0f)) * (2.0f / n));
    if((swing < TRICK_FIT_MIN_SWING_DB) || (swing < (TRICK_FIT_MIN_SIGMA * sigma))) return false;

    *out_deg = trick_wrap360(atan2f(kb, ka) * 180.0f / TRICK_PI_F);
    return true;
}

uint8_t trick_signal_leds(trick_kind_t kind, float rssi_dbm, uint8_t leds, uint8_t shown)
{
    /* Bluetooth devices transmit more weakly, so they read lower at the same distance. */
    const float full = (kind == TRICK_KIND_BLE) ? TRICK_METER_FULL_BLE_DBM : TRICK_METER_FULL_WIFI_DBM;
    uint8_t lit = 1U;

    if(leds < 2U) return leds;
    const float step = (full - TRICK_METER_FLOOR_DBM) / (float)(leds - 1U);
    for(uint8_t i = 1U; i < leds; ++i)
    {
        const float hold = (i < shown) ? TRICK_METER_HOLD_DB : 0.0f;
        if(rssi_dbm < (TRICK_METER_FLOOR_DBM + ((float)i * step) - hold)) break;
        ++lit;
    }
    return lit;
}

bool trick_ble_addr_rotates(bool is_random, const uint8_t addr[6])
{
    /* Top two bits: 11 = static random (stable), 01/00 = private (rotates). */
    return is_random && ((addr[0] & 0xC0U) != 0xC0U);
}

void trick_clean_name(char *dst, size_t dst_len, const char *src, size_t src_len)
{
    size_t n = 0U;
    if(dst_len == 0U) return;
    for(size_t i = 0U; (i < src_len) && (src[i] != '\0') && ((n + 1U) < dst_len); ++i)
    {
        const char ch = src[i];
        dst[n++] = ((ch < 0x20) || (ch > 0x7E) || (ch == ',') || (ch == '"')) ? '_' : ch;
    }
    dst[n] = '\0';
}

bool trick_seen_table_note(trick_seen_table_t *t, trick_kind_t kind, const uint8_t addr[6],
                           const char *name, uint16_t *earlier)
{
    trick_seen_entry_t *e = NULL;
    trick_seen_entry_t *oldest = NULL;

    *earlier = 0U;
    if((t->entries == NULL) || (t->cap == 0U)) return false;

    for(uint16_t i = 0U; i < t->count; ++i)
    {
        trick_seen_entry_t *it = &t->entries[i];
        if((it->kind == (uint8_t)kind) && (memcmp(it->addr, addr, 6U) == 0))
        {
            e = it;
            break;
        }
        /* Ignored entries are the user's choice: keep them when space runs out. */
        if(((it->flags & TRICK_SEEN_IGNORED) == 0U) &&
           ((oldest == NULL) || (it->last_session < oldest->last_session)))
        {
            oldest = it;
        }
    }

    if(e == NULL)
    {
        e = (t->count < t->cap) ? &t->entries[t->count++] : oldest;
        if(e == NULL) return false;
        (void)memset(e, 0, sizeof(*e));
        (void)memcpy(e->addr, addr, 6U);
        e->kind = (uint8_t)kind;
        e->visits = 1U;
        e->last_session = t->session;
        trick_clean_name(e->name, sizeof(e->name), (name != NULL) ? name : "", sizeof(e->name));
        t->dirty = true;
        return false;
    }

    if((e->name[0] == '\0') && (name != NULL) && (name[0] != '\0'))
    {
        trick_clean_name(e->name, sizeof(e->name), name, sizeof(e->name));
        t->dirty = true;
    }
    if(e->last_session == t->session)
    {
        *earlier = (uint16_t)(e->visits - 1U);
        return false;
    }
    *earlier = e->visits;
    if(e->visits < UINT16_MAX) ++e->visits;
    e->last_session = t->session;
    t->dirty = true;
    return (e->flags & TRICK_SEEN_IGNORED) == 0U;
}

int trick_zone_pick(const uint8_t *score, const bool *moving, int count)
{
    int best = TRICK_ZONE_NONE, second = 0;
    for(int i = 0; i < count; ++i)
    {
        if(moving[i] && ((best < 0) || (score[i] > score[best]))) best = i;
    }
    if(best < 0) return TRICK_ZONE_NONE;
    for(int i = 0; i < count; ++i)
    {
        if((i != best) && (score[i] > second)) second = score[i];
    }
    return ((2 * (int)score[best]) >= (3 * second)) ? best : TRICK_ZONE_SEVERAL;
}

bool trick_same_router(const uint8_t a[6], const uint8_t b[6])
{
    /* One router's networks usually differ only in the first or the last byte. */
    return memcmp(&a[1], &b[1], 4U) == 0;
}
