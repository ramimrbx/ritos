// SPDX-License-Identifier: GPL-2.0-only
#include <kernel/file_dialog.h>
#include <kernel/scheduler.h>
#include <kernel/window_server.h>
#include <kernel/ui_toolkit.h>
#include <kernel/string.h>
#include <kernel/debug_log.h>
#include <rit/ritos_api.h>

/*
 * Open and Save dialogs.
 *
 * Like the file pickers of other modern systems, the dialog is not part
 * of the program that asks: the system starts its own file picker program
 * (/system/executables/file_dialog.rbx). The program never browses the
 * file system on its own behalf to choose a file; it gets back only the
 * path the user picked.
 *
 * A request remembers who asked (process and window) and which picker
 * process serves it. Only that picker can answer, and if it ends without
 * answering, the request is cancelled.
 */

#define MAX_REQUESTS 16
#define PICKER_PATH  "/system/executables/file_dialog.rbx"

typedef struct {
	int  used;
	int  id;
	int  owner_pid;
	int  owner_window;
	int  picker_pid;
	int  answered;
	char path[RITOS_PATH_MAX];
} request_t;

static request_t g_requests[MAX_REQUESTS];
static int g_next_id = 1;

static void copy(char* dst, const char* src, int max) {
	int i = 0;
	if (src) while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
	dst[i] = '\0';
}

/* Arguments for the picker: fields separated by newlines, so that names
 * may contain any other character */
static int append(char* out, int at, int max, const char* text) {
	if (text) while (*text && at < max - 2) {
		char c = *text++;
		out[at++] = (c == '\n' || c == '\r') ? ' ' : c;
	}
	out[at++] = '\n';
	out[at] = '\0';
	return at;
}

static int append_number(char* out, int at, int max, int value) {
	char digits[16];
	int n = 0;
	int negative = value < 0;
	unsigned v = negative ? (unsigned)(-value) : (unsigned)value;
	do { digits[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	if (negative) digits[n++] = '-';
	char text[16];
	for (int i = 0; i < n; i++) text[i] = digits[n - 1 - i];
	text[n] = '\0';
	return append(out, at, max, text);
}

int file_dialog_open(int window, int mode, const char* title, const char* folder,
                     const char* name) {
	int pid = scheduler_current_pid();
	if (!pid || ws_window_pid(window) != pid) return -1;
	if (mode != RITOS_FILE_OPEN && mode != RITOS_FILE_SAVE) return -1;

	request_t* r = 0;
	for (int i = 0; i < MAX_REQUESTS; i++)
		if (!g_requests[i].used) { r = &g_requests[i]; break; }
	if (!r) return -1;

	int wx, wy, ww, wh;
	ws_window_rect(window, &wx, &wy, &ww, &wh);

	char argument[256];
	int at = 0;
	argument[0] = '\0';
	at = append(argument, at, sizeof(argument), mode == RITOS_FILE_SAVE ? "save" : "open");
	at = append_number(argument, at, sizeof(argument), g_next_id);
	at = append_number(argument, at, sizeof(argument), wx + ww / 2);
	at = append_number(argument, at, sizeof(argument), wy + wh / 2);
	at = append(argument, at, sizeof(argument), title);
	at = append(argument, at, sizeof(argument), folder);
	at = append(argument, at, sizeof(argument), name);

	int picker = process_spawn(PICKER_PATH, argument);
	if (picker <= 0) { debug_log("file dialog: the picker could not be started\n"); return -1; }

	memset(r, 0, sizeof(*r));
	r->used = 1;
	r->id = g_next_id++;
	r->owner_pid = pid;
	r->owner_window = window;
	r->picker_pid = picker;
	return r->id;
}

static void finish(request_t* r, int chosen) {
	r->answered = 1;
	if (ws_window_pid(r->owner_window) == r->owner_pid)
		ws_push(r->owner_window, UI_EVENT_FILE, r->id, chosen, 0, 0);
	if (!chosen) r->used = 0;           /* nothing to collect */
	r->picker_pid = 0;
}

int file_dialog_reply(int id, const char* path) {
	int pid = scheduler_current_pid();
	for (int i = 0; i < MAX_REQUESTS; i++) {
		request_t* r = &g_requests[i];
		if (!r->used || r->id != id || r->picker_pid != pid || r->answered) continue;
		if (path && path[0] == '/') {
			copy(r->path, path, sizeof(r->path));
			finish(r, 1);
		} else {
			finish(r, 0);
		}
		return 1;
	}
	return 0;
}

int file_dialog_result(int id, char* out, int max) {
	int pid = scheduler_current_pid();
	for (int i = 0; i < MAX_REQUESTS; i++) {
		request_t* r = &g_requests[i];
		if (!r->used || r->id != id || r->owner_pid != pid || !r->answered) continue;
		copy(out, r->path, max);
		r->used = 0;                    /* collected */
		return (int)strlen(out);
	}
	if (out && max > 0) out[0] = '\0';
	return 0;
}

void file_dialog_process_exited(int pid) {
	for (int i = 0; i < MAX_REQUESTS; i++) {
		request_t* r = &g_requests[i];
		if (!r->used) continue;
		if (r->owner_pid == pid) { r->used = 0; continue; }
		if (r->picker_pid == pid && !r->answered) finish(r, 0);
	}
}
