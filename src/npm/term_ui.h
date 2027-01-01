/*
 * src/npm/term_ui.h - Shared header-only terminal UI primitives for holywisp CLI:
 *   ANSI 256/truecolor palette, NO_COLOR/isatty auto-detection, OSC 8 hyperlinks,
 *   ANSI+OSC-aware visible width, aligned table cells, status pills, section
 *   headers, byte/duration/relative+ISO age formatters, and capacity bars.
 */
#ifndef HOLYWISP_NPM_TERM_UI_H
#define HOLYWISP_NPM_TERM_UI_H

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HW_PM_MAINTAINER_HANDLE "@e9x"
#define HW_PM_MAINTAINER_URL    "https://pm.eli.gift/e9x"

typedef struct {
	FILE *out;
	int is_tty;
	int color;     /* 1 when ANSI SGR styling is enabled */
	int truecolor; /* 1 when 24-bit RGB SGR is supported */
	int links;     /* 1 when OSC 8 clickable terminal hyperlinks are enabled */
} hw_tui_ctx;

typedef enum {
	HW_TUI_PILL_VERIFIED = 0,
	HW_TUI_PILL_UNSIGNED,
	HW_TUI_PILL_UPTODATE,
	HW_TUI_PILL_UPDATE,
	HW_TUI_PILL_ERROR,
	HW_TUI_PILL_PUBLIC,
	HW_TUI_PILL_PRIVATE,
	HW_TUI_PILL_INFO,
	HW_TUI_PILL_WARN
} hw_tui_pill_kind;

static inline void hw_tui_init(hw_tui_ctx *ctx, FILE *fp) {
	if (!ctx) return;
	ctx->out = fp ? fp : stdout;
	int fd = fileno(ctx->out);
	ctx->is_tty = (fd >= 0 && isatty(fd)) ? 1 : 0;
	/* Per no-color.org: presence of NO_COLOR (even empty) disables color. */
	int no_color = (getenv("NO_COLOR") != NULL);
	const char *term = getenv("TERM");
	int dumb = (term && strcmp(term, "dumb") == 0);
	ctx->color = (ctx->is_tty && !no_color && !dumb) ? 1 : 0;
	const char *ct = getenv("COLORTERM");
	ctx->truecolor = (ctx->color && ct && (strstr(ct, "truecolor") != NULL || strstr(ct, "24bit") != NULL)) ? 1 : 0;
	ctx->links = (ctx->is_tty && ctx->color) ? 1 : 0;
}

static inline void hw_tui_init_forced(hw_tui_ctx *ctx, FILE *fp, int color, int links) {
	if (!ctx) return;
	ctx->out = fp ? fp : stdout;
	ctx->is_tty = (color || links) ? 1 : 0;
	ctx->color = color ? 1 : 0;
	ctx->truecolor = 0;
	ctx->links = links ? 1 : 0;
}

/* Consistent semantic palette (cyan/violet accents, emerald OK, amber warn, crimson error, dim metadata). */
static inline const char *hw_tui_reset(const hw_tui_ctx *ctx) {
	return (ctx && ctx->color) ? "\x1b[0m" : "";
}

static inline const char *hw_tui_bold(const hw_tui_ctx *ctx) {
	return (ctx && ctx->color) ? "\x1b[1m" : "";
}

static inline const char *hw_tui_dim(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;148;163;184m" : "\x1b[38;5;245m";
}

static inline const char *hw_tui_cyan(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;0;190;255m" : "\x1b[38;5;45m";
}

static inline const char *hw_tui_pink(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;255;30;140m" : "\x1b[38;5;198m";
}

static inline const char *hw_tui_violet(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;185;65;255m" : "\x1b[38;5;141m";
}

static inline const char *hw_tui_emerald(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;0;230;145m" : "\x1b[38;5;42m";
}

static inline const char *hw_tui_amber(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;255;195;0m" : "\x1b[38;5;214m";
}

static inline const char *hw_tui_crimson(const hw_tui_ctx *ctx) {
	if (!ctx || !ctx->color) return "";
	return ctx->truecolor ? "\x1b[38;2;255;75;110m" : "\x1b[38;5;203m";
}

/* Compute visible terminal column width, ignoring CSI SGR (\x1b[...m) and OSC 8 (\x1b]8;;...\x1b\\ or \x07). */
static inline size_t hw_tui_visible_len(const char *s) {
	if (!s) return 0;
	size_t n = 0;
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		if (*p == 0x1b) {
			p++;
			if (*p == '[') {
				p++;
				while (*p && !(*p >= 0x40 && *p <= 0x7e)) p++;
				if (*p) p++;
				continue;
			}
			if (*p == ']') {
				p++;
				while (*p) {
					if (*p == 0x07) {
						p++;
						break;
					}
					if (*p == 0x1b && p[1] == '\\') {
						p += 2;
						break;
					}
					p++;
				}
				continue;
			}
			continue;
		}
		/* Skip UTF-8 continuation bytes so multi-byte glyphs count as 1 column. */
		if ((*p & 0xc0u) != 0x80u) n++;
		p++;
	}
	return n;
}

static inline void hw_tui_print_cell(FILE *out, const char *text, int width, int right_align) {
	if (!out) return;
	const char *s = text ? text : "";
	size_t vlen = hw_tui_visible_len(s);
	int pad = (width > 0 && (size_t)width > vlen) ? (width - (int)vlen) : 0;
	if (right_align) {
		for (int i = 0; i < pad; i++) fputc(' ', out);
		fputs(s, out);
	} else {
		fputs(s, out);
		for (int i = 0; i < pad; i++) fputc(' ', out);
	}
}

static inline const char *hw_tui_pill_default_label(hw_tui_pill_kind kind) {
	switch (kind) {
	case HW_TUI_PILL_VERIFIED:
		return "VERIFIED";
	case HW_TUI_PILL_UNSIGNED:
		return "UNSIGNED";
	case HW_TUI_PILL_UPTODATE:
		return "UP-TO-DATE";
	case HW_TUI_PILL_UPDATE:
		return "UPDATE";
	case HW_TUI_PILL_ERROR:
		return "ERROR";
	case HW_TUI_PILL_PUBLIC:
		return "public";
	case HW_TUI_PILL_PRIVATE:
		return "private";
	case HW_TUI_PILL_INFO:
		return "INFO";
	case HW_TUI_PILL_WARN:
		return "WARN";
	}
	return "INFO";
}

static inline void hw_tui_fmt_pill(const hw_tui_ctx *ctx, hw_tui_pill_kind kind, const char *label, char *out,
                                   size_t cap) {
	if (!out || cap == 0) return;
	const char *txt = (label && label[0]) ? label : hw_tui_pill_default_label(kind);
	if (!ctx || !ctx->color) {
		snprintf(out, cap, "[%s]", txt);
		return;
	}
	const char *col = hw_tui_cyan(ctx);
	switch (kind) {
	case HW_TUI_PILL_VERIFIED:
	case HW_TUI_PILL_UPTODATE:
		col = hw_tui_emerald(ctx);
		break;
	case HW_TUI_PILL_UNSIGNED:
	case HW_TUI_PILL_WARN:
		col = hw_tui_amber(ctx);
		break;
	case HW_TUI_PILL_ERROR:
		col = hw_tui_crimson(ctx);
		break;
	case HW_TUI_PILL_PRIVATE:
		col = hw_tui_violet(ctx);
		break;
	case HW_TUI_PILL_UPDATE:
	case HW_TUI_PILL_PUBLIC:
	case HW_TUI_PILL_INFO:
		col = hw_tui_cyan(ctx);
		break;
	}
	snprintf(out, cap, "%s%s[%s]%s", hw_tui_bold(ctx), col, txt, hw_tui_reset(ctx));
}

/* Format clickable OSC 8 hyperlink when on a color TTY, else clean plain text. */
static inline void hw_tui_fmt_link(const hw_tui_ctx *ctx, const char *url, const char *label, int show_url_plain,
                                   char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *u = url ? url : "";
	const char *l = (label && label[0]) ? label : u;
	if (ctx && ctx->links && u[0]) {
		snprintf(out, cap, "\x1b]8;;%.200s\x1b\\%s%.200s%s\x1b]8;;\x1b\\", u, hw_tui_violet(ctx), l, hw_tui_reset(ctx));
		return;
	}
	if (show_url_plain && u[0] && strcmp(u, l) != 0) {
		snprintf(out, cap, "%s (%s)", l, u);
	} else {
		snprintf(out, cap, "%s", l);
	}
}

static inline void hw_tui_fmt_maintainer(const hw_tui_ctx *ctx, int show_url_plain, char *out, size_t cap) {
	hw_tui_fmt_link(ctx, HW_PM_MAINTAINER_URL, HW_PM_MAINTAINER_HANDLE, show_url_plain, out, cap);
}

static inline void hw_tui_fmt_bytes(uint64_t bytes, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (bytes < 1024u) {
		snprintf(out, cap, "%llu B", (unsigned long long)bytes);
	} else if (bytes < 1024u * 1024u) {
		snprintf(out, cap, "%.1f KB", (double)bytes / 1024.0);
	} else if (bytes < 1024ull * 1024ull * 1024ull) {
		snprintf(out, cap, "%.2f MB", (double)bytes / (1024.0 * 1024.0));
	} else if (bytes < 1024ull * 1024ull * 1024ull * 1024ull) {
		snprintf(out, cap, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
	} else {
		snprintf(out, cap, "%.2f TB", (double)bytes / (1024.0 * 1024.0 * 1024.0 * 1024.0));
	}
}

static inline void hw_tui_fmt_bytes_opt(long long bytes, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (bytes <= 0) {
		snprintf(out, cap, "-");
		return;
	}
	hw_tui_fmt_bytes((uint64_t)bytes, out, cap);
}

static inline void hw_tui_fmt_duration(long long secs, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (secs < 0) secs = 0;
	if (secs < 60) {
		snprintf(out, cap, "%llds", secs);
	} else if (secs < 3600) {
		snprintf(out, cap, "%lldm %llds", secs / 60, secs % 60);
	} else if (secs < 86400) {
		snprintf(out, cap, "%lldh %lldm", secs / 3600, (secs % 3600) / 60);
	} else if (secs < 86400ll * 30ll) {
		snprintf(out, cap, "%lldd %lldh", secs / 86400, (secs % 86400) / 3600);
	} else {
		snprintf(out, cap, "%lldd", secs / 86400);
	}
}

static inline void hw_tui_fmt_epoch_age(time_t ts, time_t now, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (ts <= 0) {
		snprintf(out, cap, "-");
		return;
	}
	if (now <= 0) now = time(NULL);
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	if (!gmtime_r(&ts, &tm_utc)) {
		snprintf(out, cap, "-");
		return;
	}
	char date_buf[40];
	snprintf(date_buf, sizeof(date_buf), "%04d-%02d-%02d", tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
	long long diff = (long long)(now - ts);
	if (diff < 0) diff = 0;
	char dur[32];
	hw_tui_fmt_duration(diff, dur, sizeof(dur));
	snprintf(out, cap, "%.20s ago (%.16s)", dur, date_buf);
}

static inline void hw_tui_fmt_iso_age(const char *iso, time_t now, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (!iso || !iso[0]) {
		snprintf(out, cap, "-");
		return;
	}
	int Y = 0, M = 0, D = 0, h = 0, m = 0, s = 0;
	if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &s) != 6) {
		/* Fallback: if it's already YYYY-MM-DD, preserve it cleanly. */
		snprintf(out, cap, "%.19s", iso);
		return;
	}
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	tm_utc.tm_year = Y - 1900;
	tm_utc.tm_mon = M - 1;
	tm_utc.tm_mday = D;
	tm_utc.tm_hour = h;
	tm_utc.tm_min = m;
	tm_utc.tm_sec = s;
	time_t ts = timegm(&tm_utc);
	if (now <= 0) now = time(NULL);
	long long diff = (long long)(now - ts);
	if (diff < 0) diff = 0;
	char dur[32];
	hw_tui_fmt_duration(diff, dur, sizeof(dur));
	snprintf(out, cap, "%s ago (%04d-%02d-%02d)", dur, Y, M, D);
}

static inline void hw_tui_fmt_bar(const hw_tui_ctx *ctx, double ratio, int width, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (ratio < 0.0) ratio = 0.0;
	if (ratio > 1.0) ratio = 1.0;
	if (width < 4) width = 4;
	if (width > 40) width = 40;
	int filled = (int)(ratio * (double)width + 0.5);
	if (filled > width) filled = width;
	int pct = (int)(ratio * 100.0 + 0.5);

	char fill_s[48];
	char empty_s[48];
	for (int i = 0; i < filled; i++) fill_s[i] = '#';
	fill_s[filled] = '\0';
	for (int i = 0; i < width - filled; i++) empty_s[i] = '.';
	empty_s[width - filled] = '\0';

	if (!ctx || !ctx->color) {
		snprintf(out, cap, "[%s%s] %d%%", fill_s, empty_s, pct);
		return;
	}
	const char *col = (ratio >= 0.90) ? hw_tui_emerald(ctx) : (ratio >= 0.50 ? hw_tui_cyan(ctx) : hw_tui_amber(ctx));
	char btmp[256];
	int bn = snprintf(btmp, sizeof(btmp), "%s[%s%.47s%s%.47s%s]%s %d%%", hw_tui_dim(ctx), col, fill_s, hw_tui_dim(ctx),
	                  empty_s, hw_tui_dim(ctx), hw_tui_reset(ctx), pct);
	if (bn < 0) bn = 0;
	if ((size_t)bn >= cap) bn = (int)(cap - 1);
	memcpy(out, btmp, (size_t)bn);
	out[bn] = '\0';
}

static inline void hw_tui_section(const hw_tui_ctx *ctx, const char *title, const char *subtitle) {
	if (!ctx || !ctx->out) return;
	if (ctx->color) {
		fprintf(ctx->out, "%s%sholywisp%s %s%s%s", hw_tui_bold(ctx), hw_tui_cyan(ctx), hw_tui_reset(ctx),
		        hw_tui_bold(ctx), title ? title : "", hw_tui_reset(ctx));
		if (subtitle && subtitle[0]) {
			fprintf(ctx->out, " %s%s%s", hw_tui_dim(ctx), subtitle, hw_tui_reset(ctx));
		}
		fputc('\n', ctx->out);
	} else {
		fprintf(ctx->out, "holywisp %s", title ? title : "");
		if (subtitle && subtitle[0]) fprintf(ctx->out, " %s", subtitle);
		fputc('\n', ctx->out);
	}
}

static inline void hw_tui_rule(const hw_tui_ctx *ctx, int width) {
	if (!ctx || !ctx->out) return;
	if (width <= 0) width = 76;
	if (width > 120) width = 120;
	if (ctx->color) fputs(hw_tui_dim(ctx), ctx->out);
	const char *ch = ctx->is_tty ? "\xe2\x94\x80" : "-";
	for (int i = 0; i < width; i++) fputs(ch, ctx->out);
	if (ctx->color) fputs(hw_tui_reset(ctx), ctx->out);
	fputc('\n', ctx->out);
}

static inline void hw_tui_kv(const hw_tui_ctx *ctx, const char *key, const char *val) {
	if (!ctx || !ctx->out) return;
	if (ctx->color) {
		fprintf(ctx->out, "  %s%-14s%s %s\n", hw_tui_dim(ctx), key ? key : "", hw_tui_reset(ctx), val ? val : "-");
	} else {
		fprintf(ctx->out, "  %-14s %s\n", key ? key : "", val ? val : "-");
	}
}

static inline void hw_tui_hint(const hw_tui_ctx *ctx, const char *hint) {
	if (!ctx || !ctx->out || !hint || !hint[0]) return;
	if (ctx->color) {
		fprintf(ctx->out, "%shint:%s %s\n", hw_tui_amber(ctx), hw_tui_reset(ctx), hint);
	} else {
		fprintf(ctx->out, "hint: %s\n", hint);
	}
}

static inline void hw_tui_error(const hw_tui_ctx *ctx, const char *cmd, const char *msg, const char *hint) {
	if (!ctx || !ctx->out) return;
	char pill[64];
	hw_tui_fmt_pill(ctx, HW_TUI_PILL_ERROR, "ERROR", pill, sizeof(pill));
	if (ctx->color) {
		fprintf(ctx->out, "%s %s%s:%s %s\n", pill, hw_tui_bold(ctx), cmd ? cmd : "holywisp", hw_tui_reset(ctx),
		        msg ? msg : "command failed");
	} else {
		fprintf(ctx->out, "%s %s: %s\n", pill, cmd ? cmd : "holywisp", msg ? msg : "command failed");
	}
	if (hint && hint[0]) hw_tui_hint(ctx, hint);
}

#endif /* HOLYWISP_NPM_TERM_UI_H */
