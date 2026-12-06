/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef KERNEL_FILE_DIALOG_H
#define KERNEL_FILE_DIALOG_H

/* Open and Save dialogs served by the system's file picker program
 * (see kernel/core/file_dialog.c) */

#ifdef __cplusplus
extern "C" {
#endif

int  file_dialog_open(int window, int mode, const char* title, const char* folder,
                      const char* name);
int  file_dialog_reply(int id, const char* path);
int  file_dialog_result(int id, char* out, int max);
void file_dialog_process_exited(int pid);

#ifdef __cplusplus
}
#endif

#endif
