/* Runs the real ESP-SDR spectrum code (main/common/spectrum.c and
 * spectrum_stats.c, built for the ESP32-C5) on the host and writes what it
 * would send over USB to stdout.
 * Usage: harness <SPEC command line> <frequency MHz> <ffts before stop> < iq_words.bin
 * iq_words.bin holds little-endian uint32 IQ10 words (I bits 0-9, -Q bits
 * 10-19), consumed n at a time and repeated when exhausted. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <zlib.h>
#include "spectrum.h"
#include "esp_rom_crc.h"
#include "dsps_fft2r.h"

static int16_t *table;
int16_t *dsps_fft_w_table_sc16;
static unsigned rev(unsigned x, unsigned bits) { unsigned r = 0; while (bits--) { r = r * 2 + (x & 1); x >>= 1; } return r; }
esp_err_t dsps_fft2r_init_sc16(int16_t *t, int size) {
    /* ESP-DSP: bit-reversed cos/sin twiddles, size/2 complex entries. */
    unsigned bits = 0; while ((1 << bits) < size) bits++;
    for (int j = 0; j < size / 2; j++) {
        unsigned k = rev(j, bits - 1);
        t[2 * j] = (int16_t)lrint(32767 * cos(2 * M_PI * k / size));
        t[2 * j + 1] = (int16_t)lrint(32767 * sin(2 * M_PI * k / size));
    }
    table = dsps_fft_w_table_sc16 = t;
    return ESP_OK;
}
uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *buf, uint32_t len) {
    return (uint32_t)crc32(crc, buf, len); /* ROM crc32_le == zlib crc32 */
}
static int64_t now_us;
int64_t esp_timer_get_time(void) { return now_us += 50; }
bool burst_serial_send(const void *data, size_t size) { fwrite(data, 1, size, stdout); return true; }
size_t burst_serial_try_send(const void *data, size_t size) {
    size_t k = size > 64 ? 64 : size; fwrite(data, 1, k, stdout); return k;
}
static unsigned acquisitions, stop_after;
bool burst_serial_stop_requested(void) { return acquisitions >= stop_after; }

static uint32_t *words; static size_t nwords, pos;
static uint32_t buffer[2048];
static bool acquire(unsigned n, unsigned rate, const uint32_t **out, unsigned *elapsed) {
    (void)rate;
    for (unsigned j = 0; j < n; j++) { buffer[j] = words[pos++ % nwords]; }
    acquisitions++;
    now_us += 2000;
    *out = buffer; *elapsed = 100;
    return true;
}
int main(int argc, char **argv) {
    if (argc != 4) return 2;
    stop_after = (unsigned)atoi(argv[3]);
    static uint32_t storage[1 << 20];
    nwords = fread(storage, 4, 1 << 20, stdin);
    if (!nwords) return 3;
    words = storage;
    spectrum_command(argv[1], (unsigned)atoi(argv[2]), acquire);
    return 0;
}
