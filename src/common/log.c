/*
 * holywisp/log.h implementation: one formatted line per call, one write(2), so lines from
 * different worker threads never interleave.
 */
#include "holywisp/log.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define LOG_LINE_MAX 1024

_Atomic int hw_log_level_val = HW_LOG_INFO;
static const char *const LEVEL_NAMES[] = {"debug", "info", "warn", "error", "none"};

void hw_log_set_level(int level) {
	if (level < HW_LOG_DEBUG) level = HW_LOG_DEBUG;
	if (level > HW_LOG_NONE) level = HW_LOG_NONE;
	atomic_store_explicit(&hw_log_level_val, level, memory_order_relaxed);
}

int hw_log_get_level(void) {
	return atomic_load_explicit(&hw_log_level_val, memory_order_relaxed);
}

const char *hw_log_level_name(int level) {
	if (level < HW_LOG_DEBUG) level = HW_LOG_DEBUG;
	if (level > HW_LOG_NONE) level = HW_LOG_NONE;
	return LEVEL_NAMES[level];
}

int hw_log_level_parse(const char *name) {
	for (size_t i = 0; i < HW_ARRAY_LEN(LEVEL_NAMES); i++) {
		if (strcasecmp(name, LEVEL_NAMES[i]) == 0) return (int)i;
	}
	if (strcasecmp(name, "warning") == 0) return HW_LOG_WARN;
	return -1;
}

int hw_log_limit_take(hw_log_limit *l, uint64_t now_ms, uint32_t *held) {
	uint64_t second = now_ms / 1000;
	uint64_t seen = atomic_load_explicit(&l->second, memory_order_relaxed);
	// One thread turns the second over; the others count into whichever second they find.
	if (seen != second && atomic_compare_exchange_strong_explicit(&l->second, &seen, second, memory_order_relaxed,
	                                                              memory_order_relaxed)) {
		atomic_store_explicit(&l->count, 0, memory_order_relaxed);
	}
	if (atomic_fetch_add_explicit(&l->count, 1, memory_order_relaxed) >= HW_LOG_BURST) {
		atomic_fetch_add_explicit(&l->held, 1, memory_order_relaxed);
		return 0;
	}
	*held = atomic_exchange_explicit(&l->held, 0, memory_order_relaxed);
	return 1;
}

// Append msg to line (which has room for cap bytes, and for the newline after them) with every
// control byte written as \xNN. A message carries what clients sent (a CONNECT host, a user
// name): raw, a line feed in one starts a line the server never wrote, and an escape sequence
// reaches the terminal of whoever reads the log. An escape is written whole or not at all.
static size_t append_escaped(char *line, size_t off, size_t cap, const char *msg, size_t len) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)msg[i];
		if (c >= 0x20 && c != 0x7f) {
			if (off + 1 > cap) break;
			line[off++] = (char)c;
			continue;
		}
		if (off + 4 > cap) break;
		line[off++] = '\\';
		line[off++] = 'x';
		line[off++] = hex[c >> 4];
		line[off++] = hex[c & 15];
	}
	return off;
}

void hw_log(int level, const char *tag, const char *fmt, ...) {
	if (level < HW_LOG_DEBUG || level >= HW_LOG_NONE) return;
	char line[LOG_LINE_MAX];
	char msg[LOG_LINE_MAX];
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	gmtime_r(&ts.tv_sec, &tm);
	int n = snprintf(line, sizeof(line), "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ [%s] ", tm.tm_year + 1900, tm.tm_mon + 1,
	                 tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000, LEVEL_NAMES[level]);
	if (n < 0) return;
	size_t off = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
	// The last byte of the line is kept for its newline, the only control byte that is written.
	size_t cap = sizeof(line) - 1;
	off = append_escaped(line, off, cap, tag, strlen(tag));
	off = append_escaped(line, off, cap, ": ", 2);
	va_list ap;
	va_start(ap, fmt);
	n = vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	if (n < 0) return;
	size_t len = (size_t)n < sizeof(msg) ? (size_t)n : sizeof(msg) - 1;
	off = append_escaped(line, off, cap, msg, len);
	line[off++] = '\n';
	ssize_t r = write(STDERR_FILENO, line, off);
	(void)r;
}
