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
static const uint8_t LEVEL_NAME_LEN[] = {5, 4, 4, 5, 4};
static const char DIGIT_PAIRS[201] = "0001020304050607080910111213141516171819"
                                       "2021222324252627282930313233343536373839"
                                       "4041424344454647484950515253545556575859"
                                       "6061626364656667686970717273747576777879"
                                       "8081828384858687888990919293949596979899";

typedef struct log_ts_cache {
	time_t sec;
	int valid;
	int year;
	int mon;
	int mday;
	char prefix[20]; // "YYYY-MM-DDTHH:MM:SS."
} log_ts_cache;

static _Thread_local log_ts_cache g_ts_cache;

static pthread_mutex_t g_event_dir_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_event_dir[256];
static size_t g_event_dir_len = 0;
static _Atomic int g_event_dir_on = 0;

void hw_log_set_event_dir(const char *dir) {
	pthread_mutex_lock(&g_event_dir_lock);
	size_t dlen = dir ? strlen(dir) : 0;
	if (dlen > 0 && dlen < sizeof(g_event_dir)) {
		memcpy(g_event_dir, dir, dlen + 1);
		g_event_dir_len = dlen;
		atomic_store_explicit(&g_event_dir_on, 1, memory_order_release);
	} else {
		g_event_dir[0] = '\0';
		g_event_dir_len = 0;
		atomic_store_explicit(&g_event_dir_on, 0, memory_order_release);
	}
	pthread_mutex_unlock(&g_event_dir_lock);
}

static int is_security_event_tag(const char *tag) {
	if (!tag || !*tag) return 0;
	switch ((unsigned char)tag[0] | 0x20u) {
	case 'a':
		return strcasecmp(tag, "abuse") == 0 || strcasecmp(tag, "auth") == 0;
	case 'd':
		return strcasecmp(tag, "ddos") == 0;
	case 'e':
		return strcasecmp(tag, "edge_defense") == 0;
	case 'f':
		return strcasecmp(tag, "flood") == 0 || strcasecmp(tag, "filter") == 0;
	case 'i':
		return strcasecmp(tag, "io_stall") == 0;
	case 'r':
		return strcasecmp(tag, "reputation") == 0;
	case 's':
		return strcasecmp(tag, "syn") == 0;
	default:
		return 0;
	}
}

static void write_event_line(int year, int mon, int mday, const char *line, size_t off) {
#if defined(__linux__) || defined(__APPLE__)
	char dir[256];
	size_t dlen;
	pthread_mutex_lock(&g_event_dir_lock);
	dlen = g_event_dir_len;
	if (dlen) memcpy(dir, g_event_dir, dlen + 1);
	pthread_mutex_unlock(&g_event_dir_lock);
	if (!dlen) return;
	char path[512];
	int n = snprintf(path, sizeof(path), "%s/attacks-errors-%04d-%02d-%02d.log", dir, year, mon, mday);
	if (n < 0 || (size_t)n >= sizeof(path)) return;
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
	if (fd < 0) return;
	ssize_t wr = write(fd, line, off);
	(void)wr;
	close(fd);
#else
	(void)year;
	(void)mon;
	(void)mday;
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
	if (__builtin_expect(seen != second, 0) &&
	    atomic_compare_exchange_strong_explicit(&l->second, &seen, second, memory_order_relaxed,
	                                            memory_order_relaxed)) {
		atomic_store_explicit(&l->count, 0, memory_order_relaxed);
	}
	if (__builtin_expect(atomic_fetch_add_explicit(&l->count, 1, memory_order_relaxed) >= HW_LOG_BURST, 0)) {
		atomic_fetch_add_explicit(&l->held, 1, memory_order_relaxed);
		return 0;
	}
	// Avoid an unconditional lock xchg when no lines were held back.
	uint32_t h = atomic_load_explicit(&l->held, memory_order_relaxed);
	*held = __builtin_expect(h != 0, 0) ? atomic_exchange_explicit(&l->held, 0, memory_order_relaxed) : 0;
	return 1;
}

// SWAR predicate: non-zero iff any byte in w is < 0x20 or == 0x7f.
static inline uint64_t swar_has_ctrl_or_del(uint64_t w) {
	uint64_t lt20 = (w - 0x2020202020202020ULL) & ~w & 0x8080808080808080ULL;
	uint64_t x = w ^ 0x7f7f7f7f7f7f7f7fULL;
	uint64_t eq7f = (x - 0x0101010101010101ULL) & ~x & 0x8080808080808080ULL;
	return lt20 | eq7f;
}

// Return index of the first byte in s[0..len) that is < 0x20 or == 0x7f, or len if all are clean.
static inline size_t find_ctrl_or_del(const char *s, size_t len) {
	size_t i = 0;
	while (i + 8 <= len) {
		uint64_t w;
		memcpy(&w, s + i, 8);
		if (__builtin_expect(swar_has_ctrl_or_del(w) != 0, 0)) {
			for (size_t j = 0; j < 8; j++) {
				unsigned char c = (unsigned char)s[i + j];
				if (c < 0x20 || c == 0x7f) return i + j;
			}
		}
		i += 8;
	}
	for (; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 || c == 0x7f) return i;
	}
	return len;
}

// Append msg to line (which has room for cap bytes, and for the newline after them) with every
// control byte written as \xNN. A message carries what clients sent (a CONNECT host, a user
// name): raw, a line feed in one starts a line the server never wrote, and an escape sequence
// reaches the terminal of whoever reads the log. An escape is written whole or not at all.
static size_t append_escaped(char *line, size_t off, size_t cap, const char *msg, size_t len) {
	static const char hex[] = "0123456789abcdef";
	size_t i = 0;
	while (i + 8 <= len && off + 8 <= cap) {
		uint64_t w;
		memcpy(&w, msg + i, 8);
		if (__builtin_expect(swar_has_ctrl_or_del(w) != 0, 0)) break;
		memcpy(line + off, msg + i, 8);
		i += 8;
		off += 8;
	}
	for (; i < len; i++) {
		unsigned char c = (unsigned char)msg[i];
		if (__builtin_expect(c >= 0x20 && c != 0x7f, 1)) {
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

static void format_ts_prefix(time_t sec, log_ts_cache *c) {
	struct tm tm;
	gmtime_r(&sec, &tm);
	int year = tm.tm_year + 1900;
	int mon = tm.tm_mon + 1;
	int mday = tm.tm_mday;
	c->sec = sec;
	c->valid = 1;
	c->year = year;
	c->mon = mon;
	c->mday = mday;
	if (__builtin_expect(year >= 0 && year <= 9999, 1)) {
		unsigned yhi = (unsigned)year / 100u;
		unsigned ylo = (unsigned)year - yhi * 100u;
		memcpy(c->prefix + 0, DIGIT_PAIRS + yhi * 2u, 2);
		memcpy(c->prefix + 2, DIGIT_PAIRS + ylo * 2u, 2);
		c->prefix[4] = '-';
		memcpy(c->prefix + 5, DIGIT_PAIRS + (unsigned)mon * 2u, 2);
		c->prefix[7] = '-';
		memcpy(c->prefix + 8, DIGIT_PAIRS + (unsigned)mday * 2u, 2);
		c->prefix[10] = 'T';
		memcpy(c->prefix + 11, DIGIT_PAIRS + (unsigned)tm.tm_hour * 2u, 2);
		c->prefix[13] = ':';
		memcpy(c->prefix + 14, DIGIT_PAIRS + (unsigned)tm.tm_min * 2u, 2);
		c->prefix[16] = ':';
		memcpy(c->prefix + 17, DIGIT_PAIRS + (unsigned)tm.tm_sec * 2u, 2);
		c->prefix[19] = '.';
	} else {
		char tmp[64];
		snprintf(tmp, sizeof(tmp), "%04d-%02d-%02dT%02d:%02d:%02d", year, mon, mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
		memcpy(c->prefix, tmp, 19);
		c->prefix[19] = '.';
	}
}

void hw_log(int level, const char *tag, const char *fmt, ...) {
	if (__builtin_expect(level < HW_LOG_DEBUG || level >= HW_LOG_NONE, 0)) return;
	char line[LOG_LINE_MAX];
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	if (__builtin_expect(!g_ts_cache.valid || g_ts_cache.sec != ts.tv_sec, 0)) {
		format_ts_prefix(ts.tv_sec, &g_ts_cache);
	}
	memcpy(line, g_ts_cache.prefix, 20);
	unsigned ms = (unsigned)(ts.tv_nsec / 1000000);
	unsigned ms_hi = ms / 100u;
	unsigned ms_lo = ms - ms_hi * 100u;
	line[20] = (char)('0' + ms_hi);
	memcpy(line + 21, DIGIT_PAIRS + ms_lo * 2u, 2);
	line[23] = 'Z';
	line[24] = ' ';
	line[25] = '[';
	size_t off = 26;
	size_t llen = LEVEL_NAME_LEN[level];
	memcpy(line + off, LEVEL_NAMES[level], llen);
	off += llen;
	line[off++] = ']';
	line[off++] = ' ';
	// The last byte of the line is kept for its newline, the only control byte that is written.
	size_t cap = sizeof(line) - 1;
	off = append_escaped(line, off, cap, tag, strlen(tag));
	if (__builtin_expect(off + 2 <= cap, 1)) {
		line[off++] = ':';
		line[off++] = ' ';
	} else if (off < cap) {
		line[off++] = ':';
	}
	if (__builtin_expect(off < cap, 1)) {
		size_t avail = cap - off;
		va_list ap;
		va_start(ap, fmt);
		int n = vsnprintf(line + off, avail + 1, fmt, ap);
		va_end(ap);
		if (__builtin_expect(n < 0, 0)) return;
		size_t len = (size_t)n < avail ? (size_t)n : avail;
		size_t bad = find_ctrl_or_del(line + off, len);
		if (__builtin_expect(bad == len, 1)) {
			off += len;
		} else {
			// Rare path: message contains a control byte; escape only the suffix starting at bad.
			char msg[LOG_LINE_MAX];
			size_t slen = len - bad;
			memcpy(msg, line + off + bad, slen);
			off = append_escaped(line, off + bad, cap, msg, slen);
		}
	}
	line[off++] = '\n';
	ssize_t r = write(STDERR_FILENO, line, off);
	(void)r;
	if (__builtin_expect(atomic_load_explicit(&g_event_dir_on, memory_order_acquire) != 0, 0) &&
	    (level >= HW_LOG_WARN || is_security_event_tag(tag))) {
		write_event_line(g_ts_cache.year, g_ts_cache.mon, g_ts_cache.mday, line, off);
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
