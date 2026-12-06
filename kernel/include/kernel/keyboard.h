/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_KEYBOARD_H
#define KERNEL_KEYBOARD_H

#include "types.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void keyboard_init(void);       /* start interrupt-driven input */
bool keyboard_poll(char* out_char);
/* Full key codes (RITOS_KEY_*), including the Shift flag and Super */
bool keyboard_poll_key(uint32_t* out_key);
void keyboard_discard_pending(void);   /* drop queued keys */
/* A PS/2 set 1 scan code from another keyboard (USB) */
void keyboard_inject_scancode(uint8_t scancode);

#ifdef __cplusplus
}
#endif

#endif
