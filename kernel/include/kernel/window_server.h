/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_WINDOW_SERVER_H
#define KERNEL_WINDOW_SERVER_H

/*
 * Window server and compositor.
 *
 * Every program owns one or more windows. A window is a block of pixels
 * (its surface) that the program draws into from user mode; the kernel
 * never lets one program touch another program's surface. The compositor
 * thread stacks the surfaces in layer order, adds shadows, draws the
 * pointer and sends input to the right program as events.
 *
 * Calls marked (program) act for the current user process and are reached
 * through the system gate; see RitOS_API version 3.
 */

#include <stdint.h>
#include <rit/ritos_api.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start the compositor thread (needs a framebuffer). */
void window_server_start(void);
int  window_server_running(void);

/* (program) */
int  window_create(const ritos_window_spec* spec);
void window_broadcast_settings(void);
void window_broadcast_settings_all(void);
void window_server_screen_changed(void);
void window_destroy(int id);
int  window_info(int id, ritos_window_info* out);
int  window_begin_paint(int id, int origin_x, int origin_y);
void window_present(int id, int x, int y, int w, int h);
int  window_set_state(int id, int action);
void window_set_title(int id, const char* title);
int  window_move(int id, int x, int y);
int  window_list(ritos_window_entry* out, int max);
int  window_wait_event(ritos_event* out, uint32_t timeout_ms);

/* The paint target of the current process, for redirected drawing calls.
 * Returns 0 if the process has none. */
int  window_paint_target(uint32_t** pixels, int* width, int* height,
                         int* origin_x, int* origin_y);

/* Bring the window of a running program to the front. 1 if it had one. */
int  window_activate_program(int pid);

/* Called by the scheduler when a process ends */
void window_server_process_exited(int pid);

#ifdef __cplusplus
}
#endif

#endif
