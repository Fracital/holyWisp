/*
 * src/npm/edge_tui.c - Pure C11 256-color ANSI TUI primitives for holywisp CLI.
 *
 * Faithful C11 port of mcp/lib/tui.mjs with zero heap churn on hot paths
 * and strict UTF-8 / CSI / OSC 8 escape handling.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "edge_tui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>

#define HW_ETUI_MAX_COLS 32

static void etui_copy(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static size_t etui_append(char *dst, size_t cap, size_t pos, const char *src, size_t len) {
	if (!dst || cap == 0 || pos >= cap - 1) return pos;
	size_t avail = (cap - 1) - pos;
	size_t n = (len < avail) ? len : avail;
	if (n > 0) memcpy(dst + pos, src, n);
	pos += n;
	dst[pos] = '\0';
	return pos;
}

static void fput_repeat(FILE *out, const char *s, size_t count) {
	for (size_t i = 0; i < count; i++) fputs(s, out);
}

int hw_etui_should_color(int color_override, int argc, char **argv, FILE *out) {
	if (color_override == 0 || color_override == 1) return color_override;
	if (argv) {
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--no-color") == 0) return 0;
			if (strcmp(argv[i], "--color") == 0) return 1;
		}
	}
	const char *no_color = getenv("NO_COLOR");
	if (no_color && no_color[0] != '\0') return 0;
	const char *force_color = getenv("FORCE_COLOR");
	if (force_color && force_color[0] != '\0' && strcmp(force_color, "0") != 0) return 1;
	const char *cli_force = getenv("CLICOLOR_FORCE");
	if (cli_force && cli_force[0] != '\0' && strcmp(cli_force, "0") != 0) return 1;
	FILE *fp = out ? out : stdout;
	int fd = fileno(fp);
	return (fd >= 0 && isatty(fd)) ? 1 : 0;
}

int hw_etui_term_width(int width_override, int is_tty) {
	if (width_override > 0) return width_override < 48 ? 48 : width_override;
#if defined(TIOCGWINSZ)
	struct winsize ws;
	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) {
		int cols = (int)ws.ws_col;
		return cols < 48 ? 48 : (cols > 512 ? 512 : cols);
	}
#endif
	const char *env_cols = getenv("COLUMNS");
	if (env_cols && env_cols[0] != '\0') {
		char *end = NULL;
		long cols = strtol(env_cols, &end, 10);
		if (end && end != env_cols && cols > 0) {
			return (int)(cols < 48 ? 48 : (cols > 512 ? 512 : cols));
		}
	}
	return is_tty ? 100 : 140;
}

void hw_etui_theme_init(hw_etui_theme *t, int color_override, int width_override, int argc, char **argv, FILE *out) {
	if (!t) return;
	FILE *fp = out ? out : stdout;
	int fd = fileno(fp);
	int is_tty = (fd >= 0 && isatty(fd)) ? 1 : 0;
	t->color = hw_etui_should_color(color_override, argc, argv, fp);
	t->width = hw_etui_term_width(width_override, is_tty);
	if (width_override <= 0 && t->width > 120) t->width = 120;
	t->truecolor = 0;
	if (t->color && is_tty) {
		const char *ct = getenv("COLORTERM");
		if (ct && (strstr(ct, "truecolor") != NULL || strstr(ct, "24bit") != NULL)) {
			t->truecolor = 1;
		}
	}
}

const char *hw_etui_tone_code(hw_etui_tone tone) {
	switch (tone) {
	case HW_ETUI_TONE_BOLD:
		return "1";
	case HW_ETUI_TONE_DIM:
		return "2";
	case HW_ETUI_TONE_CYAN:
	case HW_ETUI_TONE_INFO:
	case HW_ETUI_TONE_FRVR_CYAN:
		return "38;5;45";
	case HW_ETUI_TONE_BLUE:
		return "38;5;75";
	case HW_ETUI_TONE_GREEN:
	case HW_ETUI_TONE_OK:
	case HW_ETUI_TONE_FRVR_EMERALD:
		return "38;5;84";
	case HW_ETUI_TONE_YELLOW:
	case HW_ETUI_TONE_WARN:
		return "38;5;221";
	case HW_ETUI_TONE_FRVR_GOLD:
		return "38;5;214";
	case HW_ETUI_TONE_ORANGE:
		return "38;5;208";
	case HW_ETUI_TONE_RED:
	case HW_ETUI_TONE_CRIT:
	case HW_ETUI_TONE_ERROR:
	case HW_ETUI_TONE_FRVR_CRIMSON:
		return "38;5;203";
	case HW_ETUI_TONE_MAGENTA:
		return "38;5;177";
	case HW_ETUI_TONE_FRVR_VIOLET:
		return "38;5;141";
	case HW_ETUI_TONE_FRVR_PINK:
		return "38;5;198";
	case HW_ETUI_TONE_GRAY:
	case HW_ETUI_TONE_NEUTRAL:
		return "38;5;245";
	case HW_ETUI_TONE_DARK_GRAY:
		return "38;5;240";
	case HW_ETUI_TONE_WHITE:
		return "38;5;255";
	case HW_ETUI_TONE_ACCENT:
		return "1;38;5;51";
	case HW_ETUI_TONE_NONE:
	case HW_ETUI_TONE_AUTO:
	default:
		return "";
	}
}

const char *hw_etui_tone_code_for_theme(const hw_etui_theme *t, hw_etui_tone tone) {
	if (t && t->truecolor) {
		switch (tone) {
		case HW_ETUI_TONE_FRVR_PINK:
			return "38;2;255;30;140";
		case HW_ETUI_TONE_CYAN:
		case HW_ETUI_TONE_INFO:
		case HW_ETUI_TONE_FRVR_CYAN:
			return "38;2;0;190;255";
		case HW_ETUI_TONE_MAGENTA:
		case HW_ETUI_TONE_FRVR_VIOLET:
			return "38;2;185;65;255";
		case HW_ETUI_TONE_YELLOW:
		case HW_ETUI_TONE_WARN:
		case HW_ETUI_TONE_FRVR_GOLD:
			return "38;2;255;195;0";
		case HW_ETUI_TONE_GREEN:
		case HW_ETUI_TONE_OK:
		case HW_ETUI_TONE_FRVR_EMERALD:
			return "38;2;0;230;145";
		case HW_ETUI_TONE_RED:
		case HW_ETUI_TONE_CRIT:
		case HW_ETUI_TONE_ERROR:
		case HW_ETUI_TONE_FRVR_CRIMSON:
			return "38;2;255;75;110";
		case HW_ETUI_TONE_GRAY:
		case HW_ETUI_TONE_NEUTRAL:
			return "38;2;148;163;184";
		case HW_ETUI_TONE_DARK_GRAY:
			return "38;2;92;104;128";
		default:
			break;
		}
	}
	return hw_etui_tone_code(tone);
}

hw_etui_tone hw_etui_pct_tone(double pct, double warn, double crit) {
	if (!isfinite(pct)) return HW_ETUI_TONE_GRAY;
	if (pct >= crit) return HW_ETUI_TONE_RED;
	if (pct >= warn) return HW_ETUI_TONE_YELLOW;
	return HW_ETUI_TONE_GREEN;
}

hw_etui_tone hw_etui_rtt_tone(double ms) {
	if (!isfinite(ms)) return HW_ETUI_TONE_GRAY;
	if (ms >= 120.0) return HW_ETUI_TONE_RED;
	if (ms >= 40.0) return HW_ETUI_TONE_YELLOW;
	return HW_ETUI_TONE_GREEN;
}

void hw_etui_paint(const hw_etui_theme *t, hw_etui_tone tone, const char *text, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *s = text ? text : "";
	const char *code = hw_etui_tone_code_for_theme(t, tone);
	if (!t || !t->color || !code[0]) {
		etui_copy(out, cap, s);
		return;
	}
	snprintf(out, cap, "\x1b[%sm%s\x1b[0m", code, s);
}

void hw_etui_paint_bold(const hw_etui_theme *t, hw_etui_tone tone, const char *text, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *s = text ? text : "";
	const char *code = hw_etui_tone_code_for_theme(t, tone);
	if (!t || !t->color) {
		etui_copy(out, cap, s);
		return;
	}
	if (!code[0] || tone == HW_ETUI_TONE_BOLD) {
		snprintf(out, cap, "\x1b[1m%s\x1b[0m", s);
		return;
	}
	snprintf(out, cap, "\x1b[1;%sm%s\x1b[0m", code, s);
}

void hw_etui_badge(const hw_etui_theme *t, const char *label, hw_etui_tone tone, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *lbl = label ? label : "";
	if (!t || !t->color) {
		snprintf(out, cap, "[%s]", lbl);
		return;
	}
	const char *code = "1;30;48;5;45";
	if (t->truecolor) {
		switch (tone) {
		case HW_ETUI_TONE_OK:
		case HW_ETUI_TONE_GREEN:
		case HW_ETUI_TONE_FRVR_EMERALD:
			code = "1;38;2;10;16;24;48;2;0;230;145";
			break;
		case HW_ETUI_TONE_WARN:
		case HW_ETUI_TONE_YELLOW:
		case HW_ETUI_TONE_FRVR_GOLD:
			code = "1;38;2;10;16;24;48;2;255;195;0";
			break;
		case HW_ETUI_TONE_CRIT:
		case HW_ETUI_TONE_ERROR:
		case HW_ETUI_TONE_RED:
		case HW_ETUI_TONE_FRVR_CRIMSON:
			code = "1;38;2;255;255;255;48;2;255;75;110";
			break;
		case HW_ETUI_TONE_FRVR_PINK:
			code = "1;38;2;255;255;255;48;2;255;30;140";
			break;
		case HW_ETUI_TONE_INFO:
		case HW_ETUI_TONE_CYAN:
		case HW_ETUI_TONE_FRVR_CYAN:
			code = "1;38;2;10;16;24;48;2;0;190;255";
			break;
		case HW_ETUI_TONE_MAGENTA:
		case HW_ETUI_TONE_FRVR_VIOLET:
			code = "1;38;2;255;255;255;48;2;185;65;255";
			break;
		case HW_ETUI_TONE_BLUE:
			code = "1;97;48;5;69";
			break;
		case HW_ETUI_TONE_GRAY:
		case HW_ETUI_TONE_NEUTRAL:
		case HW_ETUI_TONE_DARK_GRAY:
			code = "38;2;226;232;240;48;2;51;65;85";
			break;
		default:
			code = "1;38;2;10;16;24;48;2;0;190;255";
			break;
		}
		snprintf(out, cap, "\x1b[%sm %s \x1b[0m", code, lbl);
		return;
	}
	switch (tone) {
	case HW_ETUI_TONE_OK:
	case HW_ETUI_TONE_GREEN:
	case HW_ETUI_TONE_FRVR_EMERALD:
		code = "1;30;48;5;84";
		break;
	case HW_ETUI_TONE_WARN:
	case HW_ETUI_TONE_YELLOW:
	case HW_ETUI_TONE_FRVR_GOLD:
		code = "1;30;48;5;221";
		break;
	case HW_ETUI_TONE_CRIT:
	case HW_ETUI_TONE_ERROR:
	case HW_ETUI_TONE_RED:
	case HW_ETUI_TONE_FRVR_CRIMSON:
		code = "1;97;48;5;196";
		break;
	case HW_ETUI_TONE_FRVR_PINK:
		code = "1;97;48;5;198";
		break;
	case HW_ETUI_TONE_INFO:
	case HW_ETUI_TONE_CYAN:
	case HW_ETUI_TONE_FRVR_CYAN:
		code = "1;30;48;5;45";
		break;
	case HW_ETUI_TONE_MAGENTA:
	case HW_ETUI_TONE_FRVR_VIOLET:
		code = "1;30;48;5;177";
		break;
	case HW_ETUI_TONE_BLUE:
		code = "1;97;48;5;69";
		break;
	case HW_ETUI_TONE_GRAY:
	case HW_ETUI_TONE_NEUTRAL:
	case HW_ETUI_TONE_DARK_GRAY:
		code = "38;5;252;48;5;238";
		break;
	default:
		code = "1;30;48;5;45";
		break;
	}
	snprintf(out, cap, "\x1b[%sm %s \x1b[0m", code, lbl);
}

void hw_etui_frvr_wordmark(const hw_etui_theme *t, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (!t || !t->color) {
		etui_copy(out, cap, "frvr");
		return;
	}
	if (t->truecolor) {
		snprintf(out, cap,
		         "\x1b[1;38;2;0;190;255mf\x1b[1;38;2;185;65;255mr"
		         "\x1b[1;38;2;255;30;140mv\x1b[1;38;2;255;195;0mr\x1b[0m");
		return;
	}
	snprintf(out, cap,
	         "\x1b[1;38;5;45mf\x1b[1;38;5;141mr"
	         "\x1b[1;38;5;198mv\x1b[1;38;5;214mr\x1b[0m");
}

void hw_etui_container_label(const hw_etui_theme *t, const char *name, const char *parent, char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *n = (name && name[0]) ? name : "ct";
	const char *p = (parent && parent[0]) ? parent : NULL;
	if (!t || !t->color) {
		if (p)
			snprintf(out, cap, "\xe2\xac\xa2 %s[%s]", n, p);
		else
			snprintf(out, cap, "\xe2\xac\xa2 %s", n);
		return;
	}
	char g_p[64], n_p[192];
	hw_etui_paint_bold(t, HW_ETUI_TONE_FRVR_VIOLET, "\xe2\xac\xa2", g_p, sizeof(g_p));
	if (strcmp(n, "frvr") == 0)
		hw_etui_frvr_wordmark(t, n_p, sizeof(n_p));
	else
		hw_etui_paint_bold(t, HW_ETUI_TONE_FRVR_CYAN, n, n_p, sizeof(n_p));
	if (!p) {
		snprintf(out, cap, "%s %s", g_p, n_p);
		return;
	}
	char lb[48], rb[48], par_p[192];
	hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, "[", lb, sizeof(lb));
	hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, "]", rb, sizeof(rb));
	if (strcmp(p, "frvr") == 0)
		hw_etui_frvr_wordmark(t, par_p, sizeof(par_p));
	else if (strcmp(p, "swerble") == 0)
		hw_etui_paint_bold(t, HW_ETUI_TONE_FRVR_GOLD, p, par_p, sizeof(par_p));
	else
		hw_etui_paint_bold(t, HW_ETUI_TONE_FRVR_CYAN, p, par_p, sizeof(par_p));
	snprintf(out, cap, "%s %s%s%s%s", g_p, n_p, lb, par_p, rb);
}

static void strip_shell_val(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	dst[0] = '\0';
	if (!src) return;
	while (*src == ' ' || *src == '\t' || *src == '"' || *src == '\'') src++;
	size_t n = strlen(src);
	while (n > 0 && (src[n - 1] == '\n' || src[n - 1] == '\r' || src[n - 1] == ' ' || src[n - 1] == '\t' ||
	                 src[n - 1] == '"' || src[n - 1] == '\'')) {
		n--;
	}
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

int hw_etui_read_shell_topology(char *role, size_t role_cap, char *node, size_t node_cap, char *parent,
                                size_t parent_cap) {
	if (role && role_cap > 0) role[0] = '\0';
	if (node && node_cap > 0) node[0] = '\0';
	if (parent && parent_cap > 0) parent[0] = '\0';
	FILE *fp = fopen("/etc/frvr-shell.conf", "r");
	if (!fp) return -1;
	char line[256];
	while (fgets(line, sizeof(line), fp) != NULL) {
		if (strncmp(line, "FRVR_ROLE=", 10) == 0 && role) {
			strip_shell_val(line + 10, role, role_cap);
		} else if (strncmp(line, "FRVR_NODE=", 10) == 0 && node) {
			strip_shell_val(line + 10, node, node_cap);
		} else if (strncmp(line, "FRVR_PARENT=", 12) == 0 && parent) {
			strip_shell_val(line + 12, parent, parent_cap);
		}
	}
	fclose(fp);
	return (node && node[0]) ? 0 : -1;
}

static size_t skip_escape_seq(const unsigned char *p) {
	if (p[0] != 0x1b) return 0;
	if (p[1] == '[') {
		size_t i = 2;
		while (p[i] && !(p[i] >= 0x40 && p[i] <= 0x7e)) i++;
		if (p[i]) i++;
		return i;
	}
	if (p[1] == ']') {
		size_t i = 2;
		while (p[i]) {
			if (p[i] == 0x07) return i + 1;
			if (p[i] == 0x1b && p[i + 1] == '\\') return i + 2;
			i++;
		}
		return i;
	}
	return 1;
}

static size_t utf8_char_len(const unsigned char *p) {
	if (!p || !*p) return 0;
	if ((*p & 0x80u) == 0) return 1;
	if ((*p & 0xe0u) == 0xc0u && (p[1] & 0xc0u) == 0x80u) return 2;
	if ((*p & 0xf0u) == 0xe0u && (p[1] & 0xc0u) == 0x80u && (p[2] & 0xc0u) == 0x80u) return 3;
	if ((*p & 0xf8u) == 0xf0u && (p[1] & 0xc0u) == 0x80u && (p[2] & 0xc0u) == 0x80u && (p[3] & 0xc0u) == 0x80u) {
		return 4;
	}
	return 1;
}

size_t hw_etui_visible_width(const char *s) {
	if (!s) return 0;
	size_t w = 0;
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		if (*p == 0x1b) {
			p += skip_escape_seq(p);
			continue;
		}
		p += utf8_char_len(p);
		w++;
	}
	return w;
}

size_t hw_etui_truncate_visible(const char *s, size_t max_width, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	if (!s || max_width == 0) return 0;

	if (hw_etui_visible_width(s) <= max_width) {
		etui_copy(out, cap, s);
		return strlen(out);
	}

	int has_ansi = (strstr(s, "\x1b[") != NULL || strstr(s, "\x1b]") != NULL);
	size_t target = (max_width > 1) ? (max_width - 1) : max_width;
	size_t vis = 0;
	size_t pos = 0;
	const unsigned char *p = (const unsigned char *)s;

	while (*p && vis < target) {
		if (*p == 0x1b) {
			size_t elen = skip_escape_seq(p);
			pos = etui_append(out, cap, pos, (const char *)p, elen);
			p += elen;
			continue;
		}
		size_t clen = utf8_char_len(p);
		pos = etui_append(out, cap, pos, (const char *)p, clen);
		p += clen;
		vis++;
	}
	if (max_width > 1) pos = etui_append(out, cap, pos, "~", 1);
	if (has_ansi) pos = etui_append(out, cap, pos, "\x1b[0m", 4);
	return pos;
}

size_t hw_etui_pad_visible(const char *s, size_t width, hw_etui_align align, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	const char *src = s ? s : "";
	size_t v = hw_etui_visible_width(src);
	if (v > width) return hw_etui_truncate_visible(src, width, out, cap);

	size_t gap = width - v;
	size_t left = 0;
	size_t right = gap;
	if (align == HW_ETUI_ALIGN_RIGHT) {
		left = gap;
		right = 0;
	} else if (align == HW_ETUI_ALIGN_CENTER) {
		left = gap / 2;
		right = gap - left;
	}

	size_t pos = 0;
	for (size_t i = 0; i < left; i++) pos = etui_append(out, cap, pos, " ", 1);
	pos = etui_append(out, cap, pos, src, strlen(src));
	for (size_t i = 0; i < right; i++) pos = etui_append(out, cap, pos, " ", 1);
	return pos;
}

void hw_etui_render_bar(const hw_etui_theme *t, double pct, int bar_width, double warn, double crit,
                        hw_etui_tone tone_override, char *out, size_t cap) {
	if (!out || cap == 0) return;
	int w = (bar_width < 4) ? 4 : (bar_width > 64 ? 64 : bar_width);
	double clamped = isfinite(pct) ? pct : 0.0;
	if (clamped < 0.0) clamped = 0.0;
	if (clamped > 100.0) clamped = 100.0;
	int filled = (int)llround((clamped / 100.0) * (double)w);
	if (filled < 0) filled = 0;
	if (filled > w) filled = w;
	int empty = w - filled;

	char full_buf[256];
	char empty_buf[256];
	size_t fpos = 0;
	size_t epos = 0;
	full_buf[0] = '\0';
	empty_buf[0] = '\0';
	for (int i = 0; i < filled; i++) fpos = etui_append(full_buf, sizeof(full_buf), fpos, "\xe2\x96\x88", 3);
	for (int i = 0; i < empty; i++) epos = etui_append(empty_buf, sizeof(empty_buf), epos, "\xe2\x96\x91", 3);

	hw_etui_tone tone = (tone_override != HW_ETUI_TONE_NONE && tone_override != HW_ETUI_TONE_AUTO)
	                        ? tone_override
	                        : hw_etui_pct_tone(clamped, warn, crit);
	char full_painted[320];
	char empty_painted[320];
	hw_etui_paint(t, tone, full_buf, full_painted, sizeof(full_painted));
	hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, empty_buf, empty_painted, sizeof(empty_painted));
	snprintf(out, cap, "%s%s", full_painted, empty_painted);
}

static void resample_series(const double *values, size_t n_values, double *out, size_t target_len) {
	if (target_len == 0) return;
	if (!values || n_values == 0) {
		for (size_t i = 0; i < target_len; i++) out[i] = 0.0;
		return;
	}
	if (n_values == target_len) {
		for (size_t i = 0; i < target_len; i++) out[i] = isfinite(values[i]) ? values[i] : 0.0;
		return;
	}
	for (size_t i = 0; i < target_len; i++) {
		size_t start = (i * n_values) / target_len;
		size_t end = ((i + 1) * n_values) / target_len;
		if (end <= start) end = start + 1;
		if (end > n_values) end = n_values;
		double peak = isfinite(values[start]) ? values[start] : 0.0;
		double sum = 0.0;
		size_t cnt = 0;
		for (size_t j = start; j < end; j++) {
			double v = isfinite(values[j]) ? values[j] : 0.0;
			sum += v;
			cnt++;
			if (v > peak) peak = v;
		}
		double avg = cnt > 0 ? (sum / (double)cnt) : 0.0;
		/* Preserve spikes while smoothing when downsampling heavily. */
		out[i] = (n_values > target_len * 2) ? (peak * 0.4 + avg * 0.6) : avg;
	}
}

void hw_etui_render_sparkline(const hw_etui_theme *t, const double *values, size_t n_values, int width, double max_val,
                              hw_etui_tone tone, char *out, size_t cap) {
	static const char *const spark[8] = {
	    "\xe2\x96\x81", /* ▁ */
	    "\xe2\x96\x82", /* ▂ */
	    "\xe2\x96\x83", /* ▃ */
	    "\xe2\x96\x84", /* ▄ */
	    "\xe2\x96\x85", /* ▅ */
	    "\xe2\x96\x86", /* ▆ */
	    "\xe2\x96\x87", /* ▇ */
	    "\xe2\x96\x88", /* █ */
	};
	if (!out || cap == 0) return;
	out[0] = '\0';
	int w = (width < 4) ? 4 : (width > 128 ? 128 : width);
	double samples[128];
	resample_series(values, n_values, samples, (size_t)w);

	double hi = (isfinite(max_val) && max_val > 0.0) ? max_val : 1.0;
	if (!(isfinite(max_val) && max_val > 0.0)) {
		for (int i = 0; i < w; i++) {
			if (samples[i] > hi) hi = samples[i];
		}
	}

	char raw[512];
	size_t pos = 0;
	raw[0] = '\0';
	for (int i = 0; i < w; i++) {
		double norm = samples[i] / hi;
		if (norm < 0.0) norm = 0.0;
		if (norm > 1.0) norm = 1.0;
		int idx = (int)llround(norm * 7.0);
		if (idx < 0) idx = 0;
		if (idx > 7) idx = 7;
		pos = etui_append(raw, sizeof(raw), pos, spark[idx], 3);
	}
	hw_etui_tone paint_tone = (tone == HW_ETUI_TONE_NONE || tone == HW_ETUI_TONE_AUTO) ? HW_ETUI_TONE_CYAN : tone;
	hw_etui_paint(t, paint_tone, raw, out, cap);
}

size_t hw_etui_render_hbar_chart(const hw_etui_theme *t, const hw_etui_hbar_item *items, size_t n_items, int width,
                                 char *const *out_lines, size_t line_cap) {
	static const hw_etui_tone palette[7] = {
	    HW_ETUI_TONE_FRVR_CYAN, HW_ETUI_TONE_FRVR_VIOLET, HW_ETUI_TONE_FRVR_PINK, HW_ETUI_TONE_FRVR_GOLD,
	    HW_ETUI_TONE_FRVR_EMERALD, HW_ETUI_TONE_BLUE, HW_ETUI_TONE_ORANGE,
	};
	if (!out_lines || line_cap == 0) return 0;
	if (!items || n_items == 0) {
		hw_etui_paint(t, HW_ETUI_TONE_GRAY, "(no data)", out_lines[0], line_cap);
		return 1;
	}

	double max_val = 1e-9;
	size_t label_w = 8;
	size_t val_w = 6;
	size_t extra_w = 0;

	for (size_t i = 0; i < n_items; i++) {
		double v = (isfinite(items[i].value) && items[i].value > 0.0) ? items[i].value : 0.0;
		if (v > max_val) max_val = v;

		size_t lw = hw_etui_visible_width(items[i].label ? items[i].label : "");
		if (lw > label_w) label_w = lw;

		char vbuf[64];
		const char *vs = items[i].value_label;
		if (!vs) {
			snprintf(vbuf, sizeof(vbuf), "%.1f", v);
			vs = vbuf;
		}
		size_t vw = hw_etui_visible_width(vs);
		if (vw > val_w) val_w = vw;

		if (items[i].extra && items[i].extra[0]) {
			size_t ew = hw_etui_visible_width(items[i].extra) + 2;
			if (ew > extra_w) extra_w = ew;
		}
	}
	if (label_w > 20) label_w = 20;

	int total_w = (width > 0) ? width : 80;
	int bar_w = total_w - (int)label_w - (int)val_w - (int)extra_w - 4;
	if (bar_w < 8) bar_w = 8;
	if (bar_w > 64) bar_w = 64;

	for (size_t i = 0; i < n_items; i++) {
		double v = (isfinite(items[i].value) && items[i].value > 0.0) ? items[i].value : 0.0;
		int filled = (int)llround((v / max_val) * (double)bar_w);
		if (filled < 0) filled = 0;
		if (filled > bar_w) filled = bar_w;
		int empty = bar_w - filled;

		char full_buf[256], empty_buf[256];
		size_t fpos = 0, epos = 0;
		full_buf[0] = '\0';
		empty_buf[0] = '\0';
		for (int k = 0; k < filled; k++) fpos = etui_append(full_buf, sizeof(full_buf), fpos, "\xe2\x96\x88", 3);
		for (int k = 0; k < empty; k++) epos = etui_append(empty_buf, sizeof(empty_buf), epos, "\xe2\x96\x91", 3);

		hw_etui_tone tone = (items[i].tone != HW_ETUI_TONE_NONE && items[i].tone != HW_ETUI_TONE_AUTO)
		                        ? items[i].tone
		                        : (v <= 0.0 ? HW_ETUI_TONE_DARK_GRAY : palette[i % 7]);
		char full_p[320], empty_p[320];
		hw_etui_paint(t, tone, full_buf, full_p, sizeof(full_p));
		hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, empty_buf, empty_p, sizeof(empty_p));

		char lbl_pad[192], val_raw[64], val_pad[192], val_p[256];
		hw_etui_pad_visible(items[i].label ? items[i].label : "", label_w, HW_ETUI_ALIGN_LEFT, lbl_pad,
		                    sizeof(lbl_pad));
		if (items[i].value_label) {
			etui_copy(val_raw, sizeof(val_raw), items[i].value_label);
		} else {
			snprintf(val_raw, sizeof(val_raw), "%.1f", v);
		}
		hw_etui_pad_visible(val_raw, val_w, HW_ETUI_ALIGN_RIGHT, val_pad, sizeof(val_pad));
		if (v <= 0.0 && t && t->color) {
			char lbl_dim[256];
			hw_etui_paint(t, HW_ETUI_TONE_GRAY, lbl_pad, lbl_dim, sizeof(lbl_dim));
			hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, val_pad, val_p, sizeof(val_p));
			if (items[i].extra && items[i].extra[0]) {
				snprintf(out_lines[i], line_cap, "%s %s%s %s  %s", lbl_dim, full_p, empty_p, val_p, items[i].extra);
			} else {
				snprintf(out_lines[i], line_cap, "%s %s%s %s", lbl_dim, full_p, empty_p, val_p);
			}
			continue;
		}
		etui_copy(val_p, sizeof(val_p), val_pad);

		if (items[i].extra && items[i].extra[0]) {
			snprintf(out_lines[i], line_cap, "%s %s%s %s  %s", lbl_pad, full_p, empty_p, val_p, items[i].extra);
		} else {
			snprintf(out_lines[i], line_cap, "%s %s%s %s", lbl_pad, full_p, empty_p, val_p);
		}
	}
	return n_items;
}

static void append_braille_cell(char *dst, size_t cap, size_t *pos, unsigned char bits) {
	unsigned int cp = 0x2800u | (unsigned int)bits;
	char utf8[3];
	utf8[0] = (char)(0xe0u | ((cp >> 12) & 0x0fu));
	utf8[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
	utf8[2] = (char)(0x80u | (cp & 0x3fu));
	*pos = etui_append(dst, cap, *pos, utf8, 3);
}

size_t hw_etui_render_braille_chart(const hw_etui_theme *t, const double *values, size_t n_values, int width,
                                    int height, double min_val, double max_val, hw_etui_tone tone,
                                    const char *(*fmt_y)(double val, char *buf, size_t cap), char *const *out_lines,
                                    size_t max_lines, size_t line_cap) {
	if (!out_lines || max_lines == 0 || line_cap == 0) return 0;
	if (!values || n_values == 0) {
		hw_etui_paint(t, HW_ETUI_TONE_GRAY, "(no telemetry samples)", out_lines[0], line_cap);
		return 1;
	}

	int rows = (height < 3) ? 3 : (height > 16 ? 16 : height);
	if ((size_t)rows + 1 > max_lines) rows = (int)max_lines - 1;
	if (rows < 2) rows = 2;

	/* Measure Y-axis label width from min/mid/max. */
	double lo = min_val;
	double hi = max_val;
	if (!isfinite(lo) || !isfinite(hi) || hi <= lo) {
		lo = isfinite(values[0]) ? values[0] : 0.0;
		hi = lo;
		for (size_t i = 1; i < n_values; i++) {
			double v = isfinite(values[i]) ? values[i] : 0.0;
			if (v < lo) lo = v;
			if (v > hi) hi = v;
		}
		if (hi <= lo) {
			hi = lo + 1.0;
		} else {
			double pad = (hi - lo) * 0.08;
			lo = (lo - pad < 0.0) ? 0.0 : (lo - pad);
			hi += pad;
		}
	}

	char y_top[32], y_mid[32], y_bot[32];
	double mid = lo + (hi - lo) * 0.5;
	if (fmt_y) {
		fmt_y(hi, y_top, sizeof(y_top));
		fmt_y(mid, y_mid, sizeof(y_mid));
		fmt_y(lo, y_bot, sizeof(y_bot));
	} else {
		snprintf(y_top, sizeof(y_top), "%.1f", hi);
		snprintf(y_mid, sizeof(y_mid), "%.1f", mid);
		snprintf(y_bot, sizeof(y_bot), "%.1f", lo);
	}
	size_t yw = hw_etui_visible_width(y_top);
	size_t mw = hw_etui_visible_width(y_mid);
	size_t bw = hw_etui_visible_width(y_bot);
	if (mw > yw) yw = mw;
	if (bw > yw) yw = bw;
	if (yw < 5) yw = 5;

	int plot_cols = width - (int)yw - 2;
	if (plot_cols < 12) plot_cols = 12;
	if (plot_cols > 128) plot_cols = 128;

	size_t x_dots = (size_t)plot_cols * 2u;
	size_t y_dots = (size_t)rows * 4u;

	double samples[256];
	if (x_dots > 256) x_dots = 256;
	/* Smooth linear interpolation when upsampling, peak/avg when downsampling. */
	if (n_values == 1) {
		double v0 = isfinite(values[0]) ? values[0] : lo;
		for (size_t x = 0; x < x_dots; x++) samples[x] = v0;
	} else if (x_dots >= n_values) {
		for (size_t x = 0; x < x_dots; x++) {
			double pos = ((double)x * (double)(n_values - 1)) / (double)(x_dots - 1);
			size_t i0 = (size_t)pos;
			size_t i1 = (i0 + 1 < n_values) ? (i0 + 1) : i0;
			double frac = pos - (double)i0;
			double v0 = isfinite(values[i0]) ? values[i0] : lo;
			double v1 = isfinite(values[i1]) ? values[i1] : lo;
			samples[x] = v0 + (v1 - v0) * frac;
		}
	} else {
		resample_series(values, n_values, samples, x_dots);
	}

	/* Grid of cell bitmasks: grid[r * plot_cols + c]. */
	unsigned char grid[16 * 128];
	memset(grid, 0, (size_t)rows * (size_t)plot_cols);

	static const unsigned char dot_bit[2][4] = {
	    {0x01, 0x02, 0x04, 0x40}, /* left column, rows 0..3 (top..bottom) */
	    {0x08, 0x10, 0x20, 0x80}, /* right column, rows 0..3 (top..bottom) */
	};

	double span = hi - lo;
	if (span <= 1e-12) span = 1.0;

	int prev_py = -1;
	for (size_t x = 0; x < x_dots; x++) {
		double norm = (samples[x] - lo) / span;
		if (norm < 0.0) norm = 0.0;
		if (norm > 1.0) norm = 1.0;
		int py = (int)llround((1.0 - norm) * (double)(y_dots - 1));
		if (py < 0) py = 0;
		if (py >= (int)y_dots) py = (int)y_dots - 1;

		size_t cell_c = x / 2u;
		size_t sub_x = x & 1u;

		/* Connect from prev_py to py for a continuous curve. */
		int y0 = (prev_py < 0) ? py : (prev_py < py ? prev_py : py);
		int y1 = (prev_py < 0) ? py : (prev_py > py ? prev_py : py);
		for (int y = y0; y <= y1; y++) {
			size_t cell_r = (size_t)y / 4u;
			size_t sub_y = (size_t)y & 3u;
			grid[cell_r * (size_t)plot_cols + cell_c] |= dot_bit[sub_x][sub_y];
		}
		/* Subtle bottom dot fill on every other column for visual density. */
		if ((x & 1u) == 0u) {
			for (int y = py + 2; y < (int)y_dots; y += 2) {
				size_t cell_r = (size_t)y / 4u;
				size_t sub_y = (size_t)y & 3u;
				grid[cell_r * (size_t)plot_cols + cell_c] |= dot_bit[sub_x][sub_y];
			}
		}
		prev_py = py;
	}

	hw_etui_tone paint_tone = (tone == HW_ETUI_TONE_NONE || tone == HW_ETUI_TONE_AUTO) ? HW_ETUI_TONE_CYAN : tone;
	int mid_r = rows / 2;

	for (int r = 0; r < rows; r++) {
		const char *ylbl = "";
		if (r == 0)
			ylbl = y_top;
		else if (r == rows - 1)
			ylbl = y_bot;
		else if (r == mid_r && rows >= 3)
			ylbl = y_mid;

		char ypad[96], ypainted[160], axis_p[64];
		hw_etui_pad_visible(ylbl, yw, HW_ETUI_ALIGN_RIGHT, ypad, sizeof(ypad));
		hw_etui_paint(t, HW_ETUI_TONE_GRAY, ypad, ypainted, sizeof(ypainted));
		hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, "\xe2\x94\x82", axis_p, sizeof(axis_p)); /* │ */

		char raw_row[512];
		size_t rpos = 0;
		raw_row[0] = '\0';
		for (int c = 0; c < plot_cols; c++) {
			append_braille_cell(raw_row, sizeof(raw_row), &rpos, grid[(size_t)r * (size_t)plot_cols + (size_t)c]);
		}
		char row_p[640];
		hw_etui_paint(t, paint_tone, raw_row, row_p, sizeof(row_p));
		snprintf(out_lines[r], line_cap, "%s %s%s", ypainted, axis_p, row_p);
	}

	/* Bottom X-axis line: "      └──────" */
	char sp[64];
	hw_etui_pad_visible("", yw, HW_ETUI_ALIGN_RIGHT, sp, sizeof(sp));
	char xraw[512];
	size_t xpos = 0;
	xraw[0] = '\0';
	xpos = etui_append(xraw, sizeof(xraw), xpos, "\xe2\x94\x94", 3); /* └ */
	for (int c = 0; c < plot_cols; c++) {
		xpos = etui_append(xraw, sizeof(xraw), xpos, "\xe2\x94\x80", 3); /* ─ */
	}
	char x_p[640];
	hw_etui_paint(t, HW_ETUI_TONE_DARK_GRAY, xraw, x_p, sizeof(x_p));
	snprintf(out_lines[rows], line_cap, "%s %s", sp, x_p);
	return (size_t)rows + 1;
}

static void fput_toned(FILE *out, const hw_etui_theme *t, hw_etui_tone tone, const char *s) {
	const char *code = hw_etui_tone_code_for_theme(t, tone);
	if (!t || !t->color || !code[0]) {
		fputs(s, out);
		return;
	}
	fprintf(out, "\x1b[%sm%s\x1b[0m", code, s);
}

void hw_etui_render_box(FILE *out, const hw_etui_theme *t, const char *title, const char *subtitle,
                        const char *const *lines, size_t n_lines, hw_etui_tone tone) {
	FILE *fp = out ? out : stdout;
	int box_w = (t && t->width >= 36) ? t->width : 80;
	int inner_w = box_w - 4;
	hw_etui_tone bt = (tone == HW_ETUI_TONE_NONE) ? HW_ETUI_TONE_CYAN : tone;

	char head_text[256] = "";
	if (title && title[0]) {
		char styled_title[224];
		hw_etui_paint_bold(t, bt, title, styled_title, sizeof(styled_title));
		snprintf(head_text, sizeof(head_text), " %s ", styled_title);
	}
	char sub_text[256] = "";
	if (subtitle && subtitle[0]) {
		char styled_sub[224];
		hw_etui_paint(t, HW_ETUI_TONE_DIM, subtitle, styled_sub, sizeof(styled_sub));
		snprintf(sub_text, sizeof(sub_text), " %s ", styled_sub);
	}

	size_t head_vis = hw_etui_visible_width(head_text);
	size_t sub_vis = hw_etui_visible_width(sub_text);
	int show_sub = (sub_vis > 0 && (size_t)box_w >= 2 + head_vis + sub_vis + 2);

	/* Top border: ╭─ title ─── subtitle ╮ */
	const char *bcode = hw_etui_tone_code_for_theme(t, bt);
	int use_c = (t && t->color && bcode[0]);
	if (use_c) fprintf(fp, "\x1b[%sm", bcode);
	fputs("\xe2\x95\xad\xe2\x94\x80", fp); /* ╭─ */
	if (use_c) fputs("\x1b[0m", fp);
	fputs(head_text, fp);
	if (show_sub) {
		size_t used = 3 + head_vis + sub_vis + 1;
		size_t dashes = ((size_t)box_w > used) ? ((size_t)box_w - used) : 0;
		if (use_c) fprintf(fp, "\x1b[%sm", bcode);
		fput_repeat(fp, "\xe2\x94\x80", dashes); /* ─ */
		if (use_c) fputs("\x1b[0m", fp);
		fputs(sub_text, fp);
	} else {
		size_t used = 3 + head_vis;
		size_t dashes = ((size_t)box_w > used) ? ((size_t)box_w - used) : 0;
		if (use_c) fprintf(fp, "\x1b[%sm", bcode);
		fput_repeat(fp, "\xe2\x94\x80", dashes); /* ─ */
		if (use_c) fputs("\x1b[0m", fp);
	}
	fput_toned(fp, t, bt, "\xe2\x95\xae"); /* ╮ */
	fputc('\n', fp);

	/* Body lines */
	char padded[2048];
	for (size_t i = 0; i < n_lines; i++) {
		const char *raw = (lines && lines[i]) ? lines[i] : "";
		hw_etui_pad_visible(raw, (size_t)inner_w, HW_ETUI_ALIGN_LEFT, padded, sizeof(padded));
		fput_toned(fp, t, bt, "\xe2\x94\x82"); /* │ */
		fputc(' ', fp);
		fputs(padded, fp);
		fputc(' ', fp);
		fput_toned(fp, t, bt, "\xe2\x94\x82"); /* │ */
		fputc('\n', fp);
	}

	/* Bottom border: ╰────╯ */
	if (use_c) fprintf(fp, "\x1b[%sm", bcode);
	fputs("\xe2\x95\xb0", fp); /* ╰ */
	fput_repeat(fp, "\xe2\x94\x80", (size_t)(box_w - 2));
	fputs("\xe2\x95\xaf", fp); /* ╯ */
	if (use_c) fputs("\x1b[0m", fp);
	fputc('\n', fp);
}

static size_t compute_table_width(const size_t *widths, size_t n_active) {
	size_t total = 1;
	for (size_t i = 0; i < n_active; i++) total += widths[i] + 3;
	return total;
}

static void measure_active_cols(const hw_etui_table *tbl, const size_t *active, size_t n_active, size_t *widths) {
	for (size_t a = 0; a < n_active; a++) {
		size_t c = active[a];
		const hw_etui_col *col = &tbl->cols[c];
		size_t min_w = (col->min_width > 0) ? (size_t)col->min_width : 1;
		size_t w = hw_etui_visible_width(col->title);
		if (w < min_w) w = min_w;
		for (size_t r = 0; r < tbl->n_rows; r++) {
			const char *cell = (tbl->rows && tbl->rows[r] && tbl->rows[r][c]) ? tbl->rows[r][c] : "-";
			size_t cw = hw_etui_visible_width(cell);
			if (cw > w) w = cw;
		}
		if (tbl->total_row) {
			const char *cell = tbl->total_row[c] ? tbl->total_row[c] : "-";
			size_t cw = hw_etui_visible_width(cell);
			if (cw > w) w = cw;
		}
		if (col->max_width > 0 && w > (size_t)col->max_width) w = (size_t)col->max_width;
		widths[a] = w;
	}
}

static void table_hline(FILE *fp, const hw_etui_theme *t, hw_etui_tone bt, const size_t *widths, size_t n_active,
                        const char *left, const char *mid, const char *right) {
	const char *bcode = hw_etui_tone_code_for_theme(t, bt);
	int use_c = (t && t->color && bcode[0]);
	if (use_c) fprintf(fp, "\x1b[%sm", bcode);
	fputs(left, fp);
	for (size_t i = 0; i < n_active; i++) {
		if (i > 0) fputs(mid, fp);
		fput_repeat(fp, "\xe2\x94\x80", widths[i] + 2); /* ─ */
	}
	fputs(right, fp);
	if (use_c) fputs("\x1b[0m", fp);
	fputc('\n', fp);
}

void hw_etui_render_table(const hw_etui_table *tbl) {
	if (!tbl || !tbl->cols || tbl->n_cols == 0) return;
	FILE *fp = tbl->out ? tbl->out : stdout;
	const hw_etui_theme *t = tbl->theme;
	hw_etui_tone bt = (tbl->border_tone == HW_ETUI_TONE_NONE) ? HW_ETUI_TONE_DARK_GRAY : tbl->border_tone;
	size_t max_w = (t && t->width >= 44) ? (size_t)t->width : 120;

	size_t n_cols = tbl->n_cols;
	if (n_cols > HW_ETUI_MAX_COLS) n_cols = HW_ETUI_MAX_COLS;

	size_t active[HW_ETUI_MAX_COLS];
	size_t widths[HW_ETUI_MAX_COLS];
	size_t n_active = n_cols;
	for (size_t i = 0; i < n_active; i++) active[i] = i;

	measure_active_cols(tbl, active, n_active, widths);

	/* Drop lowest-priority columns (4, 3, 2) from right to left until table fits max_w. */
	for (int drop_prio = 4; drop_prio >= 2; drop_prio--) {
		while (compute_table_width(widths, n_active) > max_w && n_active > 1) {
			ssize_t drop_idx = -1;
			for (size_t i = n_active; i-- > 0;) {
				int prio = tbl->cols[active[i]].priority;
				if (prio == 0) prio = 1;
				if (prio == drop_prio) {
					drop_idx = (ssize_t)i;
					break;
				}
			}
			if (drop_idx < 0) break;
			for (size_t i = (size_t)drop_idx; i + 1 < n_active; i++) active[i] = active[i + 1];
			n_active--;
			measure_active_cols(tbl, active, n_active, widths);
		}
	}

	/* If still wider than max_w, shrink the widest flexible column(s). */
	while (compute_table_width(widths, n_active) > max_w) {
		ssize_t widest_idx = -1;
		size_t widest_val = 4;
		for (size_t i = 0; i < n_active; i++) {
			const hw_etui_col *col = &tbl->cols[active[i]];
			size_t tw = hw_etui_visible_width(col->title);
			size_t min_allow = (col->min_width > 0) ? (size_t)col->min_width : (tw < 4 ? tw : 4);
			if (widths[i] > min_allow && widths[i] > widest_val) {
				widest_val = widths[i];
				widest_idx = (ssize_t)i;
			}
		}
		if (widest_idx < 0) break;
		widths[widest_idx]--;
	}

	char cell_buf[1024];
	char styled_buf[1152];

	/* Top border: ╭─┬─╮ */
	table_hline(fp, t, bt, widths, n_active, "\xe2\x95\xad", "\xe2\x94\xac", "\xe2\x95\xae");

	/* Header row */
	fput_toned(fp, t, bt, "\xe2\x94\x82");
	for (size_t i = 0; i < n_active; i++) {
		const hw_etui_col *col = &tbl->cols[active[i]];
		hw_etui_pad_visible(col->title, widths[i], col->align, cell_buf, sizeof(cell_buf));
		hw_etui_paint_bold(t, HW_ETUI_TONE_WHITE, cell_buf, styled_buf, sizeof(styled_buf));
		fprintf(fp, " %s ", styled_buf);
		fput_toned(fp, t, bt, "\xe2\x94\x82");
	}
	fputc('\n', fp);

	/* Header separator: ├─┼─┤ */
	table_hline(fp, t, bt, widths, n_active, "\xe2\x94\x9c", "\xe2\x94\xbc", "\xe2\x94\xa4");

	/* Data rows */
	for (size_t r = 0; r < tbl->n_rows; r++) {
		fput_toned(fp, t, bt, "\xe2\x94\x82");
		for (size_t i = 0; i < n_active; i++) {
			size_t c = active[i];
			const hw_etui_col *col = &tbl->cols[c];
			const char *raw = (tbl->rows && tbl->rows[r] && tbl->rows[r][c]) ? tbl->rows[r][c] : "-";
			hw_etui_pad_visible(raw, widths[i], col->align, cell_buf, sizeof(cell_buf));
			fprintf(fp, " %s ", cell_buf);
			fput_toned(fp, t, bt, "\xe2\x94\x82");
		}
		fputc('\n', fp);
	}

	/* Optional summary row */
	if (tbl->total_row) {
		table_hline(fp, t, bt, widths, n_active, "\xe2\x94\x9c", "\xe2\x94\xbc", "\xe2\x94\xa4");
		fput_toned(fp, t, bt, "\xe2\x94\x82");
		for (size_t i = 0; i < n_active; i++) {
			size_t c = active[i];
			const hw_etui_col *col = &tbl->cols[c];
			const char *raw = tbl->total_row[c] ? tbl->total_row[c] : "-";
			hw_etui_pad_visible(raw, widths[i], col->align, cell_buf, sizeof(cell_buf));
			hw_etui_paint(t, HW_ETUI_TONE_BOLD, cell_buf, styled_buf, sizeof(styled_buf));
			fprintf(fp, " %s ", styled_buf);
			fput_toned(fp, t, bt, "\xe2\x94\x82");
		}
		fputc('\n', fp);
	}

	/* Bottom border: ╰─┴─╯ */
	table_hline(fp, t, bt, widths, n_active, "\xe2\x95\xb0", "\xe2\x94\xb4", "\xe2\x95\xaf");
}
