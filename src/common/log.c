/*
 * holywisp/log.h implementation: one formatted line per call, one write(2), so lines from
 * different worker threads never interleave.
 */
#include "holywisp/log.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define LOG_LINE_MAX 1024

_Atomic int g_hw_log_level = HW_LOG_INFO;
static const char *const LEVEL_NAMES[] = {"debug", "info", "warn", "error", "none"};
static pthread_mutex_t g_event_dir_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_event_dir[256];
static _Atomic int g_event_dir_on = 0;

void hw_log_set_event_dir(const char *dir) {
	pthread_mutex_lock(&g_event_dir_lock);
	if (dir && *dir && strlen(dir) < sizeof(g_event_dir)) {
		snprintf(g_event_dir, sizeof(g_event_dir), "%s", dir);
		atomic_store_explicit(&g_event_dir_on, 1, memory_order_release);
	} else {
		g_event_dir[0] = '\0';
		atomic_store_explicit(&g_event_dir_on, 0, memory_order_release);
	}
	pthread_mutex_unlock(&g_event_dir_lock);
}

static int is_security_event_tag(const char *tag) {
	if (!tag || !*tag) return 0;
	static const char *const tags[] = {"flood",  "abuse", "reputation",   "syn",     "auth",
	                                   "filter", "ddos",  "edge_defense", "io_stall"};
	for (size_t i = 0; i < HW_ARRAY_LEN(tags); i++) {
		if (strcasecmp(tag, tags[i]) == 0) return 1;
	}
	return 0;
}

static void write_event_line(const struct tm *tm, const char *line, size_t off) {
#if defined(__linux__) || defined(__APPLE__)
	char dir[256];
	pthread_mutex_lock(&g_event_dir_lock);
	snprintf(dir, sizeof(dir), "%s", g_event_dir);
	pthread_mutex_unlock(&g_event_dir_lock);
	if (!dir[0]) return;
	char path[512];
	int n = snprintf(path, sizeof(path), "%s/attacks-errors-%04d-%02d-%02d.log", dir, tm->tm_year + 1900,
	                 tm->tm_mon + 1, tm->tm_mday);
	if (n < 0 || (size_t)n >= sizeof(path)) return;
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
	if (fd < 0) return;
	ssize_t wr = write(fd, line, off);
	(void)wr;
	close(fd);
#else
	(void)tm;
	(void)line;
	(void)off;
#endif
}

void hw_log_set_level(int level) {
	if (level < HW_LOG_DEBUG) level = HW_LOG_DEBUG;
	if (level > HW_LOG_NONE) level = HW_LOG_NONE;
	atomic_store_explicit(&g_hw_log_level, level, memory_order_relaxed);
}

int hw_log_get_level(void) {
	return atomic_load_explicit(&g_hw_log_level, memory_order_relaxed);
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
	if (atomic_load_explicit(&g_event_dir_on, memory_order_acquire) &&
	    (level >= HW_LOG_WARN || is_security_event_tag(tag))) {
		write_event_line(&tm, line, off);
	}
}

int hw_log_prune_dir(const char *dir, int max_age_days) {
	if (!dir || !*dir || max_age_days <= 0) return 0;
#if defined(__linux__) || defined(__APPLE__)
	DIR *d = opendir(dir);
	if (!d) return (errno == ENOENT) ? 0 : -1;
	time_t now = time(NULL);
	time_t max_age = (time_t)max_age_days * 86400;
	time_t cutoff = (now > max_age) ? (now - max_age) : 0;
	int removed = 0;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (ent->d_name[0] == '.') continue;
		char full[512];
		int n = snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
		if (n < 0 || (size_t)n >= sizeof(full)) continue;
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (!S_ISREG(st.st_mode)) continue;
		if (st.st_mtime < cutoff && unlink(full) == 0) removed++;
	}
	closedir(d);
	return removed;
#else
	(void)dir;
	(void)max_age_days;
	return 0;
#endif
}
