// SPDX-License-Identifier: GPL-2.0-only
#include <ritos/interface.hpp>
#include <rit/virtual_filesystem.hpp>
#include <rit/system.hpp>
#include <kernel/debug_log.h>
#include <kernel/interrupts.h>
#include <kernel/keyboard.h>
#include <kernel/mouse.h>
#include <kernel/scheduler.h>
#include <kernel/syscall.h>
#include <kernel/framebuffer.h>
#include <kernel/window_server.h>

/*
 * Bring-up of the user environment and the supervisor that keeps it alive.
 *
 * The desktop (or the console shell in NOGUI builds) runs as an ordinary
 * user process like every app. If it crashes, only that process ends: the
 * kernel notices and starts it again, while open apps keep running.
 */

#ifdef NOGUI
static const char* const SHELL_PATH = "/system/shell/console_shell.rbx";
#else
static const char* const SHELL_PATH = "/system/shell/desktop.rbx";
#endif

/* More restarts than this inside RESTART_WINDOW_MS means the shell cannot
 * start at all; stop instead of looping forever. */
static const int      MAX_QUICK_RESTARTS = 5;
static const uint32_t RESTART_WINDOW_MS  = 30000;

static volatile int g_shell_pid = -1;
static volatile int g_shell_restart_requested = 0;

extern "C" {
	/* The desktop is started again on purpose (the screen changed size):
	 * this does not count as a failure */
	void shell_restart(void) {
		if (g_shell_pid <= 0) return;
		g_shell_restart_requested = 1;
		process_terminate(g_shell_pid);
	}

	void ritos_init_framework() {
		ritos::init();
	}

	// Declared in generated embedded_apps.cpp
	void ritos_load_embedded_apps(void);

	void ritos_launch_gui() {
		debug_log("launch_gui: VFS init\n");
		rit::VFS::init();

		debug_log("launch_gui: load_embedded_apps\n");
		ritos_load_embedded_apps();

		debug_log("launch_gui: input devices\n");
		keyboard_init();
		rit::System::init_mouse();

		syscall_init(rit::System::get_api_table());
		window_server_start();

		int restarts = 0;
		uint32_t window_start = timer_milliseconds();
		for (;;) {
			debug_log("launch_gui: starting ");
			debug_log(SHELL_PATH);
			debug_log("\n");
			int pid = process_spawn(SHELL_PATH, 0);
			g_shell_pid = pid;
			if (pid < 0) {
				kernel_panic("The desktop could not be started",
				             "The shell program is missing or damaged.");
			}

			while (process_is_alive(pid)) scheduler_sleep_ms(50);
			if (g_shell_restart_requested) {
				g_shell_restart_requested = 0;
				keyboard_discard_pending();
				mouse_discard_pending();
				continue;
			}

			uint32_t now = timer_milliseconds();
			if (now - window_start > RESTART_WINDOW_MS) {
				window_start = now;
				restarts = 0;
			}
			if (++restarts > MAX_QUICK_RESTARTS) {
				kernel_panic("The desktop keeps stopping",
				             "It was restarted several times in a row and failed again.");
			}
			debug_log("launch_gui: shell ended, restarting\n");
			scheduler_sleep_ms(1000);
			/* Clicks and keys meant for the old desktop must not reach
			 * the new one */
			keyboard_discard_pending();
			mouse_discard_pending();
		}
	}
}
