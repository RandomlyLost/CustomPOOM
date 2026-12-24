// SPDX-License-Identifier: GPL-3.0-or-later
//
// POOM integration for ESP-SDR ("THE TRICK > ESP SDR"). See poom_beast.h.

#include "poom_beast.h"

#if CONFIG_ESP_SDR_POOM_BEAST

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"

#if !CONFIG_IDF_TARGET_ESP32C5
#error "The POOM build of ESP-SDR targets the POOM ESP32-C5 board"
#endif

/* POOM ESP32-C5 board pins (the_poom/board/include/bsp_pong.h). */
#define POOM_I2C_SCL_PIN  1
#define POOM_I2C_SDA_PIN  0
#define POOM_I2C_FREQ_HZ  100000
#define POOM_OLED_ADDR    0x3C
#define POOM_PIN_MISO     8
#define POOM_PIN_MOSI     4
#define POOM_PIN_CLK      6
#define POOM_PIN_CS       5
#define POOM_PIN_WS2812   27
#define POOM_PIN_A        28
#define POOM_PIN_B        9
#define POOM_PIN_LEFT     3
#define POOM_PIN_RIGHT    23
#define POOM_PIN_UP       7
#define POOM_PIN_DOWN     24
#define POOM_PIN_BUZZER   26
#define POOM_PIN_INT_NFC  2
#define POOM_PIN_IR_TX    25
#define POOM_PIN_IR_RX    10

/* Hold B this long to return to POOM. */
#define POOM_EXIT_HOLD_MS 1000
#define POOM_EXIT_POLL_MS 50

/* POOM's LP-core exit watcher runs from this LP RAM window while ESP-SDR owns
 * the HP core (the_poom/modules/poom_lp_exit_watcher). Keep the heap off it. */
SOC_RESERVE_MEMORY_REGION(0x50003E00, 0x50003FC0, poom_lpw_window);

#define POOM_BIT(n) (UINT64_C(1) << (n))

extern const uint8_t poom_beast_font5x7[];

static i2c_master_dev_handle_t s_oled;

static const uint8_t s_buttons[] = {
    POOM_PIN_A, POOM_PIN_B, POOM_PIN_LEFT, POOM_PIN_RIGHT, POOM_PIN_UP, POOM_PIN_DOWN,
};

uint64_t poom_beast_reserved_pins(void) {
    uint64_t mask = POOM_BIT(POOM_I2C_SCL_PIN) | POOM_BIT(POOM_I2C_SDA_PIN) | POOM_BIT(POOM_PIN_MISO) |
                    POOM_BIT(POOM_PIN_MOSI) | POOM_BIT(POOM_PIN_CLK) | POOM_BIT(POOM_PIN_CS) | POOM_BIT(POOM_PIN_WS2812) |
                    POOM_BIT(POOM_PIN_BUZZER) | POOM_BIT(POOM_PIN_INT_NFC) | POOM_BIT(POOM_PIN_IR_TX) |
                    POOM_BIT(POOM_PIN_IR_RX);
    for (size_t i = 0; i < sizeof(s_buttons); ++i) mask |= POOM_BIT(s_buttons[i]);
    return mask;
}

static void buttons_init(void) {
    uint64_t mask = 0;
    for (size_t i = 0; i < sizeof(s_buttons); ++i) mask |= POOM_BIT(s_buttons[i]);
    const gpio_config_t config = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    (void)gpio_config(&config);
}

/* ---- SH1106 128x64 OLED, same init sequence as POOM's oled driver ---- */

static bool oled_init(void) {
    i2c_master_bus_handle_t bus;
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = 0,
        .sda_io_num = POOM_I2C_SDA_PIN,
        .scl_io_num = POOM_I2C_SCL_PIN,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_config, &bus) != ESP_OK) return false;
    const i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = POOM_OLED_ADDR,
        .scl_speed_hz = POOM_I2C_FREQ_HZ,
    };
    if (i2c_master_bus_add_device(bus, &dev_config, &s_oled) != ESP_OK) return false;
    static const uint8_t init_seq[] = {
        0x00,       /* command stream */
        0xAE,       /* display off */
        0xA8, 0x3F, /* multiplex 64 */
        0xD3, 0x00, /* display offset */
        0x40,       /* start line 0 */
        0xA1,       /* segment remap */
        0xC8,       /* COM scan direction */
        0xD5, 0x80, /* clock divide */
        0xDA, 0x12, /* COM pins */
        0x81, 0xFF, /* contrast */
        0xA4,       /* display RAM */
        0xDB, 0x40, /* VCOMH */
        0x20, 0x02, /* page addressing */
        0x00, 0x10, /* column 0 */
        0x8D, 0x14, /* charge pump on */
        0x2E,       /* no scroll */
        0xA6,       /* normal colours */
        0xAF,       /* display on */
    };
    return i2c_master_transmit(s_oled, init_seq, sizeof(init_seq), 100) == ESP_OK;
}

/* Draws one 8-pixel text row (21 characters of 6 px). */
static void oled_line(uint8_t page, const char *text, bool inverted) {
    uint8_t buf[1 + 128];
    memset(buf, 0, sizeof(buf));
    buf[0] = 0x40; /* data stream */
    size_t col = 1;
    for (const char *c = text; *c && col + 6 <= sizeof(buf); ++c) {
        unsigned ch = (unsigned char)*c;
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        memcpy(&buf[col], &poom_beast_font5x7[(ch - 0x20) * 5], 5);
        col += 6;
    }
    if (inverted)
        for (size_t i = 1; i < sizeof(buf); ++i) buf[i] = (uint8_t)~buf[i];
    /* SH1106 RAM is 132 columns wide; the visible area starts at column 2. */
    const uint8_t pos[] = {0x00, (uint8_t)(0xB0 | page), 0x02, 0x10};
    if (i2c_master_transmit(s_oled, pos, sizeof(pos), 100) != ESP_OK) return;
    (void)i2c_master_transmit(s_oled, buf, sizeof(buf), 100);
}

static void oled_screen(const char *const lines[8]) {
    if (!s_oled) return;
    for (uint8_t page = 0; page < 8; ++page) oled_line(page, lines[page] ? lines[page] : "", page == 0);
}

static const char *const s_running_screen[8] = {
    "  THE TRICK: ESP SDR ",
    "",
    "Plug USB into a",
    "computer, then open",
    "espargos.net/espsdr/",
    "app in Chrome.",
    "",
    "Hold B: back to POOM",
};

static const char *const s_leaving_screen[8] = {
    "  THE TRICK: ESP SDR ",
    "",
    "",
    "  Back to POOM...",
    "",
    "",
    "",
    "",
};

static void exit_task(void *arg) {
    (void)arg;
    uint32_t held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POOM_EXIT_POLL_MS));
        held_ms = gpio_get_level(POOM_PIN_B) == 0 ? held_ms + POOM_EXIT_POLL_MS : 0;
        if (held_ms < POOM_EXIT_HOLD_MS) continue;
        oled_screen(s_leaving_screen);
        /* Wait (briefly) for B to be released so POOM does not see the press. */
        for (int i = 0; i < 60 && gpio_get_level(POOM_PIN_B) == 0; ++i) vTaskDelay(pdMS_TO_TICKS(50));
        /* The POOM bootloader already re-armed ota_0, so a restart returns to POOM. */
        esp_restart();
    }
}

void poom_beast_start(void) {
    buttons_init();
    if (!oled_init()) s_oled = NULL;
    oled_screen(s_running_screen);
    (void)xTaskCreate(exit_task, "poom_exit", 3072, NULL, 5, NULL);
}

#endif /* CONFIG_ESP_SDR_POOM_BEAST */
