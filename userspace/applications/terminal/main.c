// SPDX-License-Identifier: GPL-2.0-only
/*
 * Terminal - a command line for files and programs.
 *
 * Type `help` for the list of commands. Up and Down walk through earlier
 * commands.
 */
#include <ritos.h>

#define W 780
#define H 480
#define HISTORY 32
#define LINE 512

#ifndef RITOS_USER_NAME
#define RITOS_USER_NAME "ramim"
#endif
#define HOME "/users/" RITOS_USER_NAME "/"

static int g_win, g_out, g_in, g_prompt;
static char g_cwd[160] = HOME;
static char g_history[HISTORY][LINE];
static int  g_history_n = 0, g_history_at = 0;

static void out(const char* text) { ui_append_text(g_win, g_out, text); }

static void outf(const char* format, const char* a, const char* b) {
	char line[LINE];
	rt_format(line, sizeof(line), format, a, b);
	out(line);
}

/* Extension check, ignoring case */
static int has_ext(const char* s, const char* ext) {
	size_t a = strlen(s), b = strlen(ext);
	if (a < b) return 0;
	for (size_t i = 0; i < b; i++) {
		char c = s[a - b + i];
		if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
		if (c != ext[i]) return 0;
	}
	return 1;
}

static void update_prompt(void) {
	char text[200];
	size_t home = strlen(HOME) - 1;                /* without the last / */
	if (!strcmp(g_cwd, HOME)) rt_copy(text, "~ $", sizeof(text));
	else if (!strncmp(g_cwd, HOME, home)) rt_format(text, sizeof(text), "~%s $", g_cwd + home);
	else rt_format(text, sizeof(text), "%s $", g_cwd);
	ui_set_text(g_win, g_prompt, text);
	/* The command line starts right after the prompt */
	int pw = gfx_text_width(text, RITOS_FONT_MONO) + 14;
	if (pw < 40) pw = 40;
	int width = ui_get(g_win, g_out, UI_PROP_WIDTH) + 8;
	ui_set(g_win, g_prompt, UI_PROP_WIDTH, pw);
	ui_set(g_win, g_in, UI_PROP_X, 8 + pw);
	ui_set(g_win, g_in, UI_PROP_WIDTH, width - pw - 16);
}

/* Absolute path for an argument */
static void resolve(const char* arg, char* outp, int max) {
	if (!arg || !arg[0]) { rt_copy(outp, g_cwd, (size_t)max); return; }
	if (arg[0] == '/') rt_copy(outp, arg, (size_t)max);
	else if (arg[0] == '~') rt_format(outp, max, "%s%s", HOME, arg[1] == '/' ? arg + 2 : arg + 1);
	else rt_format(outp, max, "%s%s", g_cwd, arg);
}

static void normalize_dir(char* p) {
	/* collapse "dir/../" and "./" */
	char parts[24][64];
	int n = 0;
	const char* s = p;
	while (*s) {
		while (*s == '/') s++;
		if (!*s) break;
		char part[64];
		int k = 0;
		while (*s && *s != '/' && k < 63) part[k++] = *s++;
		part[k] = '\0';
		while (*s && *s != '/') s++;
		if (!strcmp(part, ".")) continue;
		if (!strcmp(part, "..")) { if (n) n--; continue; }
		if (n < 24) rt_copy(parts[n++], part, 64);
	}
	char result[160] = "/";
	for (int i = 0; i < n; i++) { strcat(result, parts[i]); strcat(result, "/"); }
	rt_copy(p, result, 160);
}

static int dir_exists(const char* dir) {
	if (!strcmp(dir, "/")) return 1;
	char name[128];
	return rt_file_list(dir, name, sizeof(name), 1) > 0;
}

static void cmd_help(void) {
	out("Commands\n"
	    "  ls [folder]          list a folder\n"
	    "  cd <folder>          change folder (.. goes up, ~ is home)\n"
	    "  pwd                  show the current folder\n"
	    "  cat <file>           show a file\n"
	    "  write <file> <text>  create or replace a file\n"
	    "  append <file> <text> add a line to a file\n"
	    "  rm <file>            delete a file\n"
	    "  mv <from> <to>       rename a file\n"
	    "  open <file|program>  open with the right app\n"
	    "  run <program>        start a program (Calculator, /apps/x.rbx)\n"
	    "  ps                   running programs\n"
	    "  kill <pid>           end a program\n"
	    "  date, time, uptime   clock\n"
	    "  mem, sysinfo         memory and system\n"
	    "  disk                 the attached disk and its file system\n"
	    "  mount                copy the disk's files into /volumes/disk\n"
	    "  save <file>          write a file out to the disk\n"
	    "  net                  network card and address\n"
	    "  ping <host>          check that a computer answers\n"
	    "  devices              hardware the system found\n"
	    "  browse <address>     open a web page in Browser\n"
	    "  echo <text>          print text\n"
	    "  clear                clear the screen\n"
	    "  exit                 close the terminal\n");
}

static void cmd_ls(const char* arg) {
	char dir[160];
	resolve(arg, dir, sizeof(dir));
	size_t l = strlen(dir);
	if (dir[l - 1] != '/') strcat(dir, "/");
	normalize_dir(dir);
	char* names = (char*)malloc(256 * 128);
	if (!names) return;
	int n = rt_file_list(dir, names, 128, 256);
	if (!n) { outf("ls: %s is empty or does not exist\n", dir, 0); free(names); return; }
	size_t dl = strlen(dir);
	char shown[64][64];
	int count = 0;
	for (int i = 0; i < n && count < 64; i++) {
		const char* rest = names + i * 128 + dl;
		const char* slash = strchr(rest, '/');
		char entry[64];
		if (slash) {
			int len = (int)(slash - rest);
			if (len > 62) len = 62;
			memcpy(entry, rest, (size_t)len);
			entry[len] = '/'; entry[len + 1] = '\0';
		} else {
			if (!strcmp(rest, ".folder")) continue;
			rt_copy(entry, rest, sizeof(entry));
		}
		int dup = 0;
		for (int k = 0; k < count; k++) if (!strcmp(shown[k], entry)) dup = 1;
		if (dup) continue;
		rt_copy(shown[count++], entry, 64);
	}
	for (int i = 0; i < count; i++) {
		char line[128];
		if (shown[i][strlen(shown[i]) - 1] == '/') rt_format(line, sizeof(line), "  %s\n", shown[i]);
		else {
			char path[256];
			rt_format(path, sizeof(path), "%s%s", dir, shown[i]);
			rt_format(line, sizeof(line), "  %-32s %d bytes\n", shown[i], rt_file_size(path));
		}
		out(line);
	}
	free(names);
}

static void cmd_cd(const char* arg) {
	char dir[160];
	if (!arg || !arg[0]) { rt_copy(g_cwd, HOME, sizeof(g_cwd)); update_prompt(); return; }
	resolve(arg, dir, sizeof(dir));
	normalize_dir(dir);
	if (!dir_exists(dir)) { outf("cd: %s: no such folder\n", arg, 0); return; }
	rt_copy(g_cwd, dir, sizeof(g_cwd));
	update_prompt();
}

static void cmd_cat(const char* arg) {
	char path[200];
	if (!arg || !arg[0]) { out("cat: which file?\n"); return; }
	resolve(arg, path, sizeof(path));
	int length = 0;
	char* data = rt_file_load(path, &length);
	if (!data) { outf("cat: %s: no such file\n", arg, 0); return; }
	for (int i = 0; i < length; i++)
		if ((unsigned char)data[i] < 32 && data[i] != '\n' && data[i] != '\t') data[i] = '.';
	out(data);
	if (length && data[length - 1] != '\n') out("\n");
	free(data);
}

static void cmd_write(char* arg, int append) {
	if (!arg || !arg[0]) { out(append ? "append: append <file> <text>\n" : "write: write <file> <text>\n"); return; }
	char* text = strchr(arg, ' ');
	if (text) *text++ = '\0'; else text = "";
	char path[200];
	resolve(arg, path, sizeof(path));
	char* data = 0;
	int length = 0;
	if (append) data = rt_file_load(path, &length);
	int add = (int)strlen(text);
	char* all = (char*)malloc((size_t)length + (size_t)add + 2);
	if (!all) { free(data); return; }
	if (data) memcpy(all, data, (size_t)length);
	memcpy(all + length, text, (size_t)add);
	all[length + add] = '\n';
	if (!rt_file_write(path, all, length + add + 1)) outf("%s: could not write %s\n", append ? "append" : "write", path);
	free(all);
	free(data);
}

static void cmd_ps(void) {
	ritos_process_info list[64];
	int n = rt_processes(list, 64);
	out("  PID  MEMORY     WINDOWS  PROGRAM\n");
	for (int i = 0; i < n; i++) {
		char line[128];
		rt_format(line, sizeof(line), "  %-4d %-6u KB  %-7d  %s\n", list[i].pid, list[i].memory_kb, list[i].windows, list[i].name);
		out(line);
	}
}

static void cmd_sysinfo(int full) {
	ritos_sysinfo s;
	if (!rt_sysinfo(&s)) return;
	char line[160];
	rt_format(line, sizeof(line), "memory   %u MB used, %u MB free, %u MB total\n",
	          (s.memory_total - s.memory_free) >> 20, s.memory_free >> 20, s.memory_total >> 20);
	out(line);
	if (!full) return;
	rt_format(line, sizeof(line), "system   RitOS %s (x86, 32-bit)\nprocessor %u%% busy\ndisplay  %d x %d\nprograms %d running\n",
	          s.version, s.cpu_load_permille / 10, s.screen_width, s.screen_height, s.processes);
	out(line);
}

static void cmd_net(void) {
	ritos_net_info n;
	rt_net_info(&n);
	if (!n.present) { out("net: no supported network card (Intel PRO/1000 cards work)\n"); return; }
	char a[20], m[20], g[20], d[20], line[256];
	rt_ip_text(n.address, a, sizeof(a)); rt_ip_text(n.netmask, m, sizeof(m));
	rt_ip_text(n.gateway, g, sizeof(g)); rt_ip_text(n.dns, d, sizeof(d));
	rt_format(line, sizeof(line), "adapter  %s\nmac      %02x:%02x:%02x:%02x:%02x:%02x\nlink     %s\n",
	          n.adapter, n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5],
	          n.link ? "up" : "down (no cable)");
	out(line);
	if (!n.configured) { out("address  waiting for DHCP\n"); return; }
	rt_format(line, sizeof(line), "address  %s\nnetmask  %s\ngateway  %s\ndns      %s\nframes   %u sent, %u received\n",
	          a, m, g, d, n.sent, n.received);
	out(line);
}

static void cmd_ping(const char* host) {
	if (!host) { out("ping: which host?\n"); return; }
	uint32_t ip;
	if (rt_resolve(host, &ip) != 0) { outf("ping: cannot find %s\n", host, 0); return; }
	char a[20], line[128];
	rt_ip_text(ip, a, sizeof(a));
	for (int i = 0; i < 4; i++) {
		int ms = rt_ping(ip, 2000);
		if (ms < 0) rt_format(line, sizeof(line), "%s: no answer\n", a);
		else rt_format(line, sizeof(line), "reply from %s: %d ms\n", a, ms);
		out(line);
		if (i < 3) rt_sleep_ms(500);
	}
}

static void cmd_devices(void) {
	char* list = (char*)malloc(8192);
	if (!list) return;
	rt_devices(list, 8192);
	char* line = list;
	while (*line) {
		char* end = strchr(line, '\n');
		if (end) *end = '\0';
		char* name = strchr(line, '|');
		char* detail = name ? strchr(name + 1, '|') : 0;
		if (name) *name++ = '\0';
		if (detail) *detail++ = '\0';
		char text[200];
		rt_format(text, sizeof(text), "  %-9s %s%s%s\n", line, name ? name : "", detail && *detail ? " - " : "", detail ? detail : "");
		out(text);
		if (!end) break;
		line = end + 1;
	}
	free(list);
}

static void run_command(char* line) {
	while (*line == ' ') line++;
	size_t l = strlen(line);
	while (l && line[l - 1] == ' ') line[--l] = '\0';
	if (!line[0]) return;
	char* arg = strchr(line, ' ');
	if (arg) { *arg++ = '\0'; while (*arg == ' ') arg++; }

	char path[200], text[160];
	if (!strcmp(line, "help")) cmd_help();
	else if (!strcmp(line, "clear") || !strcmp(line, "cls")) ui_set_text(g_win, g_out, "");
	else if (!strcmp(line, "ls") || !strcmp(line, "dir")) cmd_ls(arg);
	else if (!strcmp(line, "cd")) cmd_cd(arg);
	else if (!strcmp(line, "pwd")) { out(g_cwd); out("\n"); }
	else if (!strcmp(line, "cat") || !strcmp(line, "type")) cmd_cat(arg);
	else if (!strcmp(line, "write")) cmd_write(arg, 0);
	else if (!strcmp(line, "append")) cmd_write(arg, 1);
	else if (!strcmp(line, "echo")) { out(arg ? arg : ""); out("\n"); }
	else if (!strcmp(line, "rm") || !strcmp(line, "del")) {
		if (!arg) { out("rm: which file?\n"); return; }
		resolve(arg, path, sizeof(path));
		if (!rt_file_delete(path)) outf("rm: %s: no such file\n", arg, 0);
	} else if (!strcmp(line, "mv") || !strcmp(line, "ren")) {
		char* to = arg ? strchr(arg, ' ') : 0;
		if (!to) { out("mv: mv <from> <to>\n"); return; }
		*to++ = '\0';
		char dest[200];
		resolve(arg, path, sizeof(path));
		resolve(to, dest, sizeof(dest));
		if (!rt_file_rename(path, dest)) outf("mv: could not rename %s\n", arg, 0);
	} else if (!strcmp(line, "run") || !strcmp(line, "start")) {
		if (!arg) { out("run: which program?\n"); return; }
		if (strchr(arg, '/') && arg[0] != '/') { resolve(arg, path, sizeof(path)); arg = path; }
		if (rt_launch(arg) < 0) outf("run: %s could not be started\n", arg, 0);
	} else if (!strcmp(line, "open")) {
		if (!arg) { out("open: what?\n"); return; }
		resolve(arg, path, sizeof(path));
		if (has_ext(path, ".rbx")) rt_launch(path);
		else if (has_ext(path, ".bmp") || has_ext(path, ".rimg")) rt_open_with("Image Viewer", path);
		else if (has_ext(path, ".html") || has_ext(path, ".htm")) {
			char url[220];
			rt_format(url, sizeof(url), "file://%s", path);
			rt_open_with("Browser", url);
		}
		else if (rt_file_exists(path)) rt_open_with("Text Editor", path);
		else if (rt_launch(arg) < 0) outf("open: %s not found\n", arg, 0);
	} else if (!strcmp(line, "ps")) cmd_ps();
	else if (!strcmp(line, "kill")) {
		int pid = arg ? rt_atoi(arg) : 0;
		if (pid <= 1) out("kill: give the PID of a program (see ps)\n");
		else if (!rt_end_process(pid)) out("kill: no such program\n");
	} else if (!strcmp(line, "date")) {
		int y, m, d;
		rt_date(&y, &m, &d);
		rt_format(text, sizeof(text), "%04d-%02d-%02d\n", y, m, d);
		out(text);
	} else if (!strcmp(line, "time")) {
		int h, m, s;
		rt_time(&h, &m, &s);
		rt_format(text, sizeof(text), "%02d:%02d:%02d\n", h, m, s);
		out(text);
	} else if (!strcmp(line, "uptime")) {
		uint32_t t = rt_uptime_ms() / 1000;
		rt_format(text, sizeof(text), "up %u:%02u:%02u\n", t / 3600, (t / 60) % 60, t % 60);
		out(text);
	} else if (!strcmp(line, "mem") || !strcmp(line, "free")) cmd_sysinfo(0);
	else if (!strcmp(line, "sysinfo") || !strcmp(line, "uname") || !strcmp(line, "ver")) cmd_sysinfo(1);
	else if (!strcmp(line, "disk")) {
		char info[256];
		if (ritos->storage_describe(info, sizeof(info)) > 0) { out(info); out("\n"); }
		else out("disk: no disk found\n");
	} else if (!strcmp(line, "mount")) {
		int n = ritos->storage_import();
		if (n < 0) out("mount: no readable disk\n");
		else { rt_format(text, sizeof(text), "%d files copied into /volumes/disk\n", n); out(text); }
	} else if (!strcmp(line, "save")) {
		if (!arg) { out("save: which file?\n"); return; }
		resolve(arg, path, sizeof(path));
		out(ritos->storage_export(path) ? "saved to the disk\n" : "save: could not write it to the disk\n");
	}
	else if (!strcmp(line, "net") || !strcmp(line, "ifconfig") || !strcmp(line, "ipconfig")) cmd_net();
	else if (!strcmp(line, "ping")) cmd_ping(arg);
	else if (!strcmp(line, "browse") || !strcmp(line, "web")) rt_open_with("Browser", arg ? arg : "about:home");
	else if (!strcmp(line, "devices") || !strcmp(line, "lspci") || !strcmp(line, "lsusb")) cmd_devices();
	else if (!strcmp(line, "exit")) rt_exit(0);
	else {
		/* A program by name? */
		if (rt_launch(line) < 0) outf("%s: unknown command. Type help for the list.\n", line, 0);
	}
}

static void submit(void) {
	char line[LINE];
	ui_get_text(g_win, g_in, line, sizeof(line));
	ui_set_text(g_win, g_in, "");
	char prompt[200], echo[LINE + 210];
	ui_get_text(g_win, g_prompt, prompt, sizeof(prompt));
	rt_format(echo, sizeof(echo), "%s %s\n", prompt, line);
	out(echo);
	if (line[0]) {
		if (g_history_n == HISTORY) { memmove(g_history[0], g_history[1], sizeof(g_history[0]) * (HISTORY - 1)); g_history_n--; }
		rt_copy(g_history[g_history_n++], line, LINE);
	}
	g_history_at = g_history_n;
	run_command(line);
}

static void recall(int step) {
	if (!g_history_n) return;
	g_history_at += step;
	if (g_history_at < 0) g_history_at = 0;
	if (g_history_at >= g_history_n) { g_history_at = g_history_n; ui_set_text(g_win, g_in, ""); return; }
	ui_set_text(g_win, g_in, g_history[g_history_at]);
}

int main(void) {
	g_win = ui_window("Terminal", W, H, UI_WINDOW_RESIZABLE);
	if (g_win < 0) return 1;

	int back = ui_card(g_win, 0, 0, W, H);
	ui_set(g_win, back, UI_PROP_COLOR, (int)0xFF101114u);
	ui_anchor(g_win, back, UI_ANCHOR_ALL);

	g_out = ui_textarea(g_win, 4, 4, W - 8, H - 48, "");
	ui_style(g_win, g_out, UI_TEXT_MONO | UI_STYLE_DARK | UI_STYLE_READ_ONLY);
	ui_anchor(g_win, g_out, UI_ANCHOR_ALL);

	g_prompt = ui_label(g_win, 16, H - 36, 180, 24, "");
	ui_style(g_win, g_prompt, UI_TEXT_MONO);
	ui_set(g_win, g_prompt, UI_PROP_COLOR, (int)0xFF6CC4FFu);
	ui_anchor(g_win, g_prompt, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
	g_in = ui_textbox(g_win, 196, H - 42, W - 204, 34, "type a command, or help");
	ui_style(g_win, g_in, UI_TEXT_MONO | UI_STYLE_DARK);
	ui_anchor(g_win, g_in, UI_ANCHOR_LEFT | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);

	update_prompt();
	ritos_sysinfo s;
	rt_sysinfo(&s);
	char hello[128];
	rt_format(hello, sizeof(hello), "RitOS %s terminal. Type help to see the commands.\n\n", s.version);
	out(hello);
	ui_focus(g_win, g_in);

	ritos_event e;
	while (ui_wait(&e, 0)) {
		if (e.type == RITOS_EVENT_CLOSE) break;
		if (e.type == UI_EVENT_SUBMIT && e.x == g_in) submit();
		if (e.type == RITOS_EVENT_KEY) {
			if (e.key >= 32 && e.key < 127 && !ui_get(g_win, g_in, UI_PROP_FOCUS)) {
				/* Typing while the output has focus goes to the command line */
				char ch[2] = { (char)e.key, 0 };
				ui_focus(g_win, g_in);
				ui_append_text(g_win, g_in, ch);
			} else if (e.key == '\n' && !ui_get(g_win, g_in, UI_PROP_FOCUS)) {
				ui_focus(g_win, g_in);
			} else if (e.key == RITOS_KEY_UP) recall(-1);
			else if (e.key == RITOS_KEY_DOWN) recall(1);
			else if (e.key == RITOS_KEY_CTRL('l')) ui_set_text(g_win, g_out, "");
		}
	}
	return 0;
}
