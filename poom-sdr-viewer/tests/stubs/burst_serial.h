#pragma once
#include <stdbool.h>
#include <stddef.h>
bool burst_serial_send(const void *data, size_t size);
size_t burst_serial_try_send(const void *data, size_t size);
bool burst_serial_stop_requested(void);
