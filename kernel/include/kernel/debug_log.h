/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_DEBUG_LOG_H
#define KERNEL_DEBUG_LOG_H

/* Kernel diagnostic output (x86: COM1 serial port). Visible in QEMU with
 * -serial stdio or -serial file:<path>. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void debug_log_init(void);
void debug_log(const char* text);
void debug_log_hex(uint32_t value);
void debug_log_decimal(uint32_t value);

/* Format helpers shared with the crash screen */
void format_hex(char* out, uint32_t value);           /* "0x" + 8 digits */
void format_decimal(char* out, uint32_t value);

#ifdef __cplusplus
}
#endif

#endif
