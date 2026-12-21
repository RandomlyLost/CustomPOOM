#pragma once
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
extern int16_t *dsps_fft_w_table_sc16;
esp_err_t dsps_fft2r_init_sc16(int16_t *table, int size);
