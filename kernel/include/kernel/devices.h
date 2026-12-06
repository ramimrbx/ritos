/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_DEVICES_H
#define KERNEL_DEVICES_H

#ifdef __cplusplus
extern "C" {
#endif

/* The hardware the system found, one "kind|name|detail" line per device */
int device_list(char* out, int max);

#ifdef __cplusplus
}
#endif

#endif
