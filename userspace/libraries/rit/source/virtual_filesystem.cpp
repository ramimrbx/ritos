// SPDX-License-Identifier: GPL-2.0-only
#include <rit/virtual_filesystem.hpp>
#include <rit/user_profile.h>
#include <kernel/string.h> // for memcpy
#include <kernel/memory.h>

namespace rit {

#define VFS_MAX_FILES 128
static VirtualFile g_files[VFS_MAX_FILES];
static int g_file_count = 0;

static void str_copy(char* dst, const char* src, int max_len) {
	int i = 0;
	while (src[i] != '\0' && i < max_len - 1) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

/* Put new contents into a file, growing its buffer when needed */
static bool store(VirtualFile& f, const char* content, int length) {
	if (length < 0) length = 0;
	if (length > VFS_MAX_FILE_SIZE) length = VFS_MAX_FILE_SIZE;
	if (!f.content || f.capacity < length + 1) {
		int capacity = length + 1 < 256 ? 256 : length + 1;
		char* buffer = (char*)kmalloc((size_t)capacity);
		if (!buffer) return false;
		if (f.content) kfree(f.content);
		f.content = buffer;
		f.capacity = capacity;
	}
	if (length && content) memcpy(f.content, content, (size_t)length);
	f.content[length] = '\0';
	f.length = length;
	return true;
}

static void release(VirtualFile& f) {
	if (f.content) kfree(f.content);
	f.content = nullptr;
	f.capacity = 0;
	f.length = 0;
	f.name[0] = '\0';
	f.is_used = false;
}

static bool str_equals(const char* s1, const char* s2) {
	int i = 0;
	while (s1[i] != '\0' && s2[i] != '\0') {
		if (s1[i] != s2[i]) return false;
		i++;
	}
	return s1[i] == s2[i];
}

void VFS::init() {
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		g_files[i].content = nullptr;
		release(g_files[i]);
	}
	g_file_count = 0;

	// Populate initial files
	create_file("/system/manifest.txt",
		"RitOS\n"
		"architecture: x86\n"
		"executable format: RBX version 2\n"
	);
	create_file(RITOS_HOME_DOCUMENTS "readme.txt", 
		"Welcome to RitOS\n"
		"\n"
		"RitOS runs on its own kernel. Every program lives in its own\n"
		"protected memory and reaches the system only through the RitOS API.\n"
		"\n"
		"A few things to try:\n"
		"  - Settings > Personalization: pick a new background\n"
		"  - File Manager: open, create, rename and delete files\n"
		"  - Terminal: type help\n"
		"  - System Monitor: watch the processor and end programs\n"
		"\n"
		"Write your own apps with the RitOS SDK. Build them into an .rbx\n"
		"file, put it in /apps and it shows up in the start menu.\n"
	);
	create_file(RITOS_HOME_DOCUMENTS "todo.txt", 
		"- Check memory allocations\n"
		"- Write a new document\n"
		"- Modify settings theme"
	);
}

bool VFS::exists(const char* name) {
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (g_files[i].is_used && str_equals(g_files[i].name, name)) {
			return true;
		}
	}
	return false;
}

bool VFS::create_file(const char* name, const char* content, int length) {
	if (exists(name)) return false;

	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (!g_files[i].is_used) {
			if (content && length < 0) {
				length = 0;
				while (content[length] != '\0') length++;
			}
			if (!content) length = 0;
			if (!store(g_files[i], content, length)) return false;
			str_copy(g_files[i].name, name, 64);
			g_files[i].is_used = true;
			g_file_count++;
			return true;
		}
	}
	return false;
}

const char* VFS::read_file(const char* name, int* out_length) {
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (g_files[i].is_used && str_equals(g_files[i].name, name)) {
			if (out_length) *out_length = g_files[i].length;
			return g_files[i].content;
		}
	}
	return nullptr;
}

bool VFS::write_file(const char* name, const char* content, int length) {
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (g_files[i].is_used && str_equals(g_files[i].name, name)) {
			if (length < 0) {
				length = 0;
				while (content[length] != '\0') length++;
			}
			return store(g_files[i], content, length);
		}
	}
	/* Writing a file that doesn't exist yet creates it */
	return create_file(name, content, length);
}

bool VFS::delete_file(const char* name) {
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (g_files[i].is_used && str_equals(g_files[i].name, name)) {
			release(g_files[i]);
			g_file_count--;
			return true;
		}
	}
	return false;
}

bool VFS::rename_file(const char* old_name, const char* new_name) {
	if (exists(new_name)) return false;
	for (int i = 0; i < VFS_MAX_FILES; i++) {
		if (g_files[i].is_used && str_equals(g_files[i].name, old_name)) {
			str_copy(g_files[i].name, new_name, 64);
			return true;
		}
	}
	return false;
}

int VFS::get_file_list(const char* names[], int max_files) {
	int count = 0;
	for (int i = 0; i < VFS_MAX_FILES && count < max_files; i++) {
		if (g_files[i].is_used) {
			names[count++] = g_files[i].name;
		}
	}
	return count;
}

} // namespace rit
