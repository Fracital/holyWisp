/*
 * src/npm/edge_tui.h - Pure C11 256-color ANSI TUI primitives for holywisp CLI:
 *   palette, badge, pct/rtt tone helpers, UTF-8/ANSI-aware visible width,
 *   truncate/pad, block progress bar, rounded Unicode box, and responsive
 *   Unicode table with priority column dropping and summary row support.
 *
 * Faithful C11 port of mcp/lib/tui.mjs.
 */
#ifndef HOLYWISP_NPM_EDGE_TUI_H
#define HOLYWISP_NPM_EDGE_TUI_H

#include <stddef.h>
#include <stdio.h>

typedef enum {
	HW_ETUI_TONE_NONE = 0,
	HW_ETUI_TONE_AUTO,
	HW_ETUI_TONE_BOLD,
	HW_ETUI_TONE_DIM,
	HW_ETUI_TONE_CYAN,
	HW_ETUI_TONE_BLUE,
	HW_ETUI_TONE_GREEN,
	HW_ETUI_TONE_YELLOW,
	HW_ETUI_TONE_ORANGE,
	HW_ETUI_TONE_RED,
	HW_ETUI_TONE_MAGENTA,
	HW_ETUI_TONE_GRAY,
	HW_ETUI_TONE_DARK_GRAY,
	HW_ETUI_TONE_WHITE,
	HW_ETUI_TONE_ACCENT,
	/* Semantic aliases matching tui.mjs toneMap. */
	HW_ETUI_TONE_OK,
	HW_ETUI_TONE_WARN,
	HW_ETUI_TONE_CRIT,
	HW_ETUI_TONE_ERROR,
	HW_ETUI_TONE_INFO,
	HW_ETUI_TONE_NEUTRAL,
	/* Canonical FRVR palette tones. */
	HW_ETUI_TONE_FRVR_PINK,
	HW_ETUI_TONE_FRVR_CYAN,
	HW_ETUI_TONE_FRVR_VIOLET,
	HW_ETUI_TONE_FRVR_GOLD,
	HW_ETUI_TONE_FRVR_EMERALD,
	HW_ETUI_TONE_FRVR_CRIMSON
} hw_etui_tone;

typedef enum {
	HW_ETUI_ALIGN_LEFT = 0,
	HW_ETUI_ALIGN_RIGHT,
	HW_ETUI_ALIGN_CENTER
} hw_etui_align;

typedef struct {
	int color;
	int width;
	int truecolor;
} hw_etui_theme;

typedef struct {
	const char *title;
	hw_etui_align align;
	int priority;  /* 1 = highest (kept), 2..4 = dropped first when narrow */
	int min_width; /* 0 defaults to 1 */
	int max_width; /* 0 means unlimited */
} hw_etui_col;

typedef struct {
	FILE *out;
	const hw_etui_theme *theme;
	const hw_etui_col *cols;
	size_t n_cols;
	const char *const *const *rows; /* rows[r][c] */
	size_t n_rows;
	const char *const *total_row; /* optional summary row of length n_cols */
	hw_etui_tone border_tone;     /* HW_ETUI_TONE_NONE defaults to DARK_GRAY */
} hw_etui_table;

/* Color & terminal width detection (pure POSIX/C11). */
int hw_etui_should_color(int color_override, int argc, char **argv, FILE *out);
int hw_etui_term_width(int width_override, int is_tty);
void hw_etui_theme_init(hw_etui_theme *t, int color_override, int width_override, int argc, char **argv, FILE *out);

/* ANSI 256-color/truecolor palette and tone helpers. */
const char *hw_etui_tone_code(hw_etui_tone tone);
const char *hw_etui_tone_code_for_theme(const hw_etui_theme *t, hw_etui_tone tone);
hw_etui_tone hw_etui_pct_tone(double pct, double warn, double crit);
hw_etui_tone hw_etui_rtt_tone(double ms);
void hw_etui_paint(const hw_etui_theme *t, hw_etui_tone tone, const char *text, char *out, size_t cap);
void hw_etui_paint_bold(const hw_etui_theme *t, hw_etui_tone tone, const char *text, char *out, size_t cap);
void hw_etui_badge(const hw_etui_theme *t, const char *label, hw_etui_tone tone, char *out, size_t cap);
void hw_etui_frvr_wordmark(const hw_etui_theme *t, char *out, size_t cap);
void hw_etui_container_label(const hw_etui_theme *t, const char *name, const char *parent, char *out, size_t cap);
int hw_etui_read_shell_topology(char *role, size_t role_cap, char *node, size_t node_cap, char *parent,
                                size_t parent_cap);

/* UTF-8 / ANSI-escape-aware width, truncation, and padding. */
size_t hw_etui_visible_width(const char *s);
size_t hw_etui_truncate_visible(const char *s, size_t max_width, char *out, size_t cap);
size_t hw_etui_pad_visible(const char *s, size_t width, hw_etui_align align, char *out, size_t cap);

typedef struct {
	const char *label;
	double value;
	const char *value_label; /* optional; if NULL formats value as "%.1f" */
	const char *extra;       /* optional suffix printed after value */
	hw_etui_tone tone;       /* HW_ETUI_TONE_NONE / AUTO uses series palette */
} hw_etui_hbar_item;

/* Visual widgets. */
void hw_etui_render_bar(const hw_etui_theme *t, double pct, int bar_width, double warn, double crit,
                        hw_etui_tone tone_override, char *out, size_t cap);
void hw_etui_render_sparkline(const hw_etui_theme *t, const double *values, size_t n_values, int width, double max_val,
                              hw_etui_tone tone, char *out, size_t cap);
size_t hw_etui_render_hbar_chart(const hw_etui_theme *t, const hw_etui_hbar_item *items, size_t n_items, int width,
                                 char *const *out_lines, size_t line_cap);
size_t hw_etui_render_braille_chart(const hw_etui_theme *t, const double *values, size_t n_values, int width,
                                    int height, double min_val, double max_val, hw_etui_tone tone,
                                    const char *(*fmt_y)(double val, char *buf, size_t cap), char *const *out_lines,
                                    size_t max_lines, size_t line_cap);
void hw_etui_render_box(FILE *out, const hw_etui_theme *t, const char *title, const char *subtitle,
                        const char *const *lines, size_t n_lines, hw_etui_tone tone);
void hw_etui_render_table(const hw_etui_table *tbl);

#endif /* HOLYWISP_NPM_EDGE_TUI_H */
