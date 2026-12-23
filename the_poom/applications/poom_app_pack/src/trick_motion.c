// SPDX-License-Identifier: MIT
// Copyright (c) 2026 THE POOM

#include "trick_motion.h"

#include <math.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "poom_imu_stream.h"
#include "trick_core.h"

#define MOTION_STACK        (3072U)
#define MOTION_PRIO         (5U)
#define MOTION_TICK_MS      (10U)
#define MOTION_STEP_POLL_MS (250U)
#define MOTION_STILL_N      (64U)   /* about 0.7 s at 104 Hz */
#define MOTION_STILL_DPS    (2.5f)  /* peak-to-peak gyro reading while held still */
#define MOTION_STILL_MG     (60.0f)
#define MOTION_BIAS_MAX     (12.0f) /* larger offsets are a slow turn, not sensor bias */
#define MOTION_MOVING_DPS   (10.0f) /* above the tremor of a steady hand */
#define MOTION_MOVING_MS    (700U)
#define MOTION_REBIAS_MAX   (1.0f)

static TaskHandle_t s_task;
static volatile bool s_run;
static volatile trick_motion_state_t s_state;
static volatile float s_heading;
static volatile uint32_t s_steps;
static volatile uint32_t s_moved_ms;

typedef struct
{
    float lo[6], hi[6], sum[3];
    uint32_t n;
} still_t;

/* Learns the gyro's zero offset whenever the POOM rests. Returns true when a window was still. */
static bool still_update_(still_t *w, const float v[6], float bias[3])
{
    bool still = false;
    for(int i = 0; i < 6; ++i)
    {
        if((w->n == 0U) || (v[i] < w->lo[i])) w->lo[i] = v[i];
        if((w->n == 0U) || (v[i] > w->hi[i])) w->hi[i] = v[i];
        if((w->hi[i] - w->lo[i]) > ((i < 3) ? MOTION_STILL_DPS : MOTION_STILL_MG))
        {
            (void)memset(w, 0, sizeof(*w));
            return false;
        }
    }
    for(int i = 0; i < 3; ++i) w->sum[i] += v[i];
    if(++w->n >= MOTION_STILL_N)
    {
        const float limit = (s_state == TRICK_MOTION_READY) ? MOTION_REBIAS_MAX : MOTION_BIAS_MAX;
        still = true;
        for(int i = 0; i < 3; ++i)
        {
            const float ref = (s_state == TRICK_MOTION_READY) ? bias[i] : 0.0f;
            if(fabsf((w->sum[i] / (float)w->n) - ref) > limit) still = false;
        }
        if(still)
        {
            for(int i = 0; i < 3; ++i) bias[i] = w->sum[i] / (float)w->n;
        }
        (void)memset(w, 0, sizeof(*w));
    }
    return still;
}

static void motion_task_(void *arg)
{
    still_t window = {0};
    float bias[3] = {0}, up[3] = {0}, last_rate = 0.0f, acc[3] = {0};
    bool have_acc = false;
    int64_t last_us = 0, last_step_us = 0;
    uint16_t last_steps = 0U;
    (void)arg;

    while(s_run)
    {
        poom_imu_data_t d;
        const int64_t now = esp_timer_get_time();

        if(poom_imu_stream_read_data(&d))
        {
            if(d.acceleration_fresh)
            {
                for(int i = 0; i < 3; ++i)
                {
                    acc[i] = d.acceleration_mg[i];
                    up[i] = have_acc ? (up[i] + (0.05f * (acc[i] - up[i]))) : acc[i];
                }
                have_acc = true;
            }
            if(d.angular_rate_fresh && have_acc)
            {
                const float g = sqrtf((up[0] * up[0]) + (up[1] * up[1]) + (up[2] * up[2]));
                float v[6], rate = 0.0f, spin = 0.0f;
                for(int i = 0; i < 3; ++i)
                {
                    v[i] = d.angular_rate_mdps[i] / 1000.0f;
                    v[i + 3] = acc[i];
                    spin += (v[i] - bias[i]) * (v[i] - bias[i]);
                    if(g > 300.0f) rate += (v[i] - bias[i]) * up[i] / g;
                }
                if(spin > (MOTION_MOVING_DPS * MOTION_MOVING_DPS)) s_moved_ms = (uint32_t)(now / 1000LL);
                if(still_update_(&window, v, bias)) s_state = TRICK_MOTION_READY;
                /* At rest the accelerometer points up, so a positive rate is counter-clockwise. */
                if((s_state == TRICK_MOTION_READY) && (last_us != 0))
                {
                    float dt = (float)(now - last_us) / 1000000.0f;
                    if(dt > 0.25f) dt = 0.25f;
                    s_heading = trick_wrap360(s_heading - (0.5f * (rate + last_rate) * dt));
                }
                last_rate = rate;
                last_us = now;
            }
        }
        if((now - last_step_us) >= ((int64_t)MOTION_STEP_POLL_MS * 1000LL))
        {
            uint16_t steps;
            last_step_us = now;
            if(poom_imu_stream_steps_read(&steps))
            {
                s_steps += (uint16_t)(steps - last_steps);
                last_steps = steps;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(MOTION_TICK_MS));
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

bool trick_motion_start(void)
{
    trick_motion_stop();
    s_heading = 0.0f;
    s_steps = 0U;
    if(!poom_imu_stream_init_gestures())
    {
        s_state = TRICK_MOTION_ERROR;
        return false;
    }
    (void)poom_imu_stream_steps_start();
    s_state = TRICK_MOTION_CALIBRATING;
    s_run = true;
    if(xTaskCreate(motion_task_, "trick_motion", MOTION_STACK, NULL, MOTION_PRIO, &s_task) != pdPASS)
    {
        s_run = false;
        s_task = NULL;
        s_state = TRICK_MOTION_ERROR;
        return false;
    }
    return true;
}

void trick_motion_stop(void)
{
    s_run = false;
    while(s_task != NULL) vTaskDelay(pdMS_TO_TICKS(MOTION_TICK_MS));
    s_state = TRICK_MOTION_OFF;
}

trick_motion_state_t trick_motion_state(void)
{
    return s_state;
}

float trick_motion_heading(void)
{
    return s_heading;
}

bool trick_motion_moving(void)
{
    if(s_state == TRICK_MOTION_CALIBRATING) return true;
    return (s_state == TRICK_MOTION_READY) &&
           (((uint32_t)(esp_timer_get_time() / 1000LL) - s_moved_ms) < MOTION_MOVING_MS);
}

uint32_t trick_motion_steps(void)
{
    return s_steps;
}
