#include "hw_top.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define HW_TOP_MAX_CORES       256
#define HW_TOP_MAX_HIST        64
#define HW_TOP_MAX_DISKS       8
#define HW_TOP_MAX_DISKSTATS   64
#define HW_TOP_MAX_NICS        32
#define HW_TOP_MAX_CONTAINERS  64
#define HW_TOP_MAX_LOBBIES     64
#define HW_TOP_MAX_PROCS       1024
#define HW_TOP_UID_CACHE       128
#define HW_TOP_BUF_CAP         (256 * 1024)
#define HW_TOP_HTTP_BUF        16384
#define HW_TOP_HTTP_TIMEOUT_MS 80

#define HW_TOP_MIN_INTERVAL_MS 250
#define HW_TOP_MAX_INTERVAL_MS 5000
#define HW_TOP_DEF_INTERVAL_MS 1000

/* UTF-8 box drawing / meter / braille sequences written in plain ASCII escapes. */
#define BOX_TL_U  "\xe2\x95\xad" /* rounded top-left */
#define BOX_TR_U  "\xe2\x95\xae" /* rounded top-right */
#define BOX_BL_U  "\xe2\x95\xb0" /* rounded bottom-left */
#define BOX_BR_U  "\xe2\x95\xaf" /* rounded bottom-right */
#define BOX_H_U   "\xe2\x94\x80" /* horizontal */
#define BOX_V_U   "\xe2\x94\x82" /* vertical */
#define BAR_ON_U  "\xe2\x96\x88" /* full block */
#define BAR_OFF_U "\xe2\x96\x91" /* light shade */

static const char *const k_braille_bars[9] = {
    " ",
    "\xe2\xa2\x80", /* U+2880 */
    "\xe2\xa2\xa0", /* U+28A0 */
    "\xe2\xa3\xa0", /* U+28E0 */
    "\xe2\xa3\xb0", /* U+28F0 */
    "\xe2\xa3\xb4", /* U+28F4 */
    "\xe2\xa3\xb6", /* U+28F6 */
    "\xe2\xa3\xb7", /* U+28F7 */
    "\xe2\xa3\xbf", /* U+28FF */
};

static const char k_ascii_bars[9] = {' ', '.', '.', '-', '-', '=', '=', '#', '#'};

typedef enum {
    HW_SORT_CPU = 0,
    HW_SORT_MEM = 1,
    HW_SORT_PID = 2,
} hw_sort_mode_t;

typedef struct {
    bool once;
    bool json;
    bool ascii;
    bool all_nics;
    bool reverse;
    int interval_ms;
    int limit;
    hw_sort_mode_t sort;
} hw_top_opts_t;

typedef struct {
    uint64_t user;
    uint64_t nice;
    uint64_t system;
    uint64_t idle;
    uint64_t iowait;
    uint64_t irq;
    uint64_t softirq;
    uint64_t steal;
} hw_cpu_raw_t;

typedef struct {
    char model[128];
    hw_cpu_raw_t total_raw;
    hw_cpu_raw_t core_raw[HW_TOP_MAX_CORES];
    double total_pct;
    double core_pct[HW_TOP_MAX_CORES];
    int n_cores;
    double temp_c; /* < 0 if unavailable */
    double load1;
    double load5;
    double load15;
    double uptime_s;
    double hist[HW_TOP_MAX_HIST];
    int hist_len;
    int hist_pos;
} hw_cpu_state_t;

typedef struct {
    uint64_t mem_total_kb;
    uint64_t mem_free_kb;
    uint64_t mem_avail_kb;
    uint64_t buffers_kb;
    uint64_t cached_kb;
    uint64_t sreclaim_kb;
    uint64_t mem_used_kb;
    uint64_t swap_total_kb;
    uint64_t swap_free_kb;
    uint64_t swap_used_kb;
} hw_mem_state_t;

typedef struct {
    char mount[64];
    uint64_t total_b;
    uint64_t used_b;
    uint64_t avail_b;
    uint64_t dev_id;
} hw_disk_t;

typedef struct {
    char name[32];
    uint64_t read_sectors;
    uint64_t write_sectors;
    double read_bps;
    double write_bps;
} hw_diskstat_t;

typedef struct {
    char name[32];
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    double rx_bps;
    double tx_bps;
} hw_nic_t;

typedef struct {
    bool online;
    char source[64];
    int workers;
    int connections;
    int streams;
    char note[96];
} hw_wisp_state_t;

typedef struct {
    char name[64];
    char state[24];
    char ip[48];
} hw_container_t;

typedef struct {
    char source[48];
    bool reachable;
    char id[64];
    char status[32];
    int players;
} hw_lobby_t;

typedef struct {
    int pid;
    char comm[64];
    char cmdline[160];
    int threads;
    uid_t uid;
    char user[32];
    uint64_t rss_bytes;
    uint64_t cpu_ticks;
    double cpu_pct;
    bool highlight;
} hw_proc_t;

typedef struct {
    uid_t uid;
    bool valid;
    char name[32];
} hw_uid_ent_t;

typedef struct {
    hw_cpu_state_t cpu;
    hw_mem_state_t mem;
    hw_disk_t disks[HW_TOP_MAX_DISKS];
    int n_disks;
    hw_diskstat_t diskstats[HW_TOP_MAX_DISKSTATS];
    int n_diskstats;
    hw_nic_t nics[HW_TOP_MAX_NICS];
    int n_nics;
    hw_wisp_state_t wisp;
    hw_container_t containers[HW_TOP_MAX_CONTAINERS];
    int n_containers;
    hw_lobby_t lobbies[HW_TOP_MAX_LOBBIES];
    int n_lobbies;
    bool lobby_ep_ok[2];
    hw_proc_t procs[HW_TOP_MAX_PROCS];
    int n_procs;
    uint64_t total_cpu_ticks;
    double sample_dt_s;
    uint64_t last_mono_ms;
    uint64_t last_probe_ms;
    hw_uid_ent_t uid_cache[HW_TOP_UID_CACHE];
} hw_top_state_t;

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} hw_strbuf_t;

/* Terminal restoration state (async-signal-safe flags). */
static struct termios g_orig_termios;
static volatile sig_atomic_t g_term_active = 0;
static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_winch = 0;

static void hw_top_restore_term(void) {
    if (!g_term_active) {
        return;
    }
    g_term_active = 0;
    const char *seq = "\x1b[?25h\x1b[0m\x1b[?1049l";
    ssize_t wr = write(STDOUT_FILENO, seq, strlen(seq));
    (void)wr;
    (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
}

static void hw_top_sig_handler(int sig) {
    if (sig == SIGWINCH) {
        g_winch = 1;
        return;
    }
    g_stop = 1;
}

static void hw_top_enter_term(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        return;
    }
    if (tcgetattr(STDIN_FILENO, &g_orig_termios) != 0) {
        return;
    }
    struct termios raw = g_orig_termios;
    raw.c_lflag &= (tcflag_t) ~(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_iflag &= (tcflag_t) ~(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        return;
    }
    g_term_active = 1;
    atexit(hw_top_restore_term);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = hw_top_sig_handler;
    sigemptyset(&sa.sa_mask);
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);
    (void)sigaction(SIGWINCH, &sa, NULL);

    const char *seq = "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
    ssize_t wr = write(STDOUT_FILENO, seq, strlen(seq));
    (void)wr;
}

static uint64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void sleep_ms(int ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        if (g_stop) {
            break;
        }
    }
}

static uint64_t cpu_raw_total(const hw_cpu_raw_t *r) {
    return r->user + r->nice + r->system + r->idle + r->iowait + r->irq + r->softirq + r->steal;
}

static uint64_t cpu_raw_idle(const hw_cpu_raw_t *r) {
    return r->idle + r->iowait;
}

double hw_top_calc_cpu_pct(uint64_t total_delta, uint64_t idle_delta) {
    if (total_delta == 0) {
        return 0.0;
    }
    if (idle_delta >= total_delta) {
        return 0.0;
    }
    double pct = 100.0 * (double)(total_delta - idle_delta) / (double)total_delta;
    if (pct < 0.0) {
        return 0.0;
    }
    if (pct > 100.0) {
        return 100.0;
    }
    return pct;
}

static bool sb_reserve(hw_strbuf_t *sb, size_t add) {
    if (sb->len + add + 1 <= sb->cap) {
        return true;
    }
    size_t ncap = sb->cap ? sb->cap * 2 : 16384;
    while (ncap < sb->len + add + 1) {
        ncap *= 2;
    }
    if (ncap > 4 * 1024 * 1024) {
        return false;
    }
    char *nd = realloc(sb->data, ncap);
    if (!nd) {
        return false;
    }
    sb->data = nd;
    sb->cap = ncap;
    return true;
}

static void sb_append(hw_strbuf_t *sb, const char *s) {
    size_t n = strlen(s);
    if (!sb_reserve(sb, n)) {
        return;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append_n(hw_strbuf_t *sb, const char *s, size_t n) {
    if (!sb_reserve(sb, n)) {
        return;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_printf(hw_strbuf_t *sb, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    if ((size_t)n >= sizeof(tmp)) {
        n = (int)sizeof(tmp) - 1;
    }
    sb_append_n(sb, tmp, (size_t)n);
}

static void sb_json_str(hw_strbuf_t *sb, const char *s) {
    sb_append_n(sb, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"':
            sb_append_n(sb, "\\\"", 2);
            break;
        case '\\':
            sb_append_n(sb, "\\\\", 2);
            break;
        case '\b':
            sb_append_n(sb, "\\b", 2);
            break;
        case '\f':
            sb_append_n(sb, "\\f", 2);
            break;
        case '\n':
            sb_append_n(sb, "\\n", 2);
            break;
        case '\r':
            sb_append_n(sb, "\\r", 2);
            break;
        case '\t':
            sb_append_n(sb, "\\t", 2);
            break;
        default:
            if (*p < 0x20) {
                sb_printf(sb, "\\u%04x", (unsigned)*p);
            } else {
                char c = (char)*p;
                sb_append_n(sb, &c, 1);
            }
            break;
        }
    }
    sb_append_n(sb, "\"", 1);
}

static ssize_t read_file_small(const char *path, char *buf, size_t cap) {
    if (cap == 0) {
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    size_t off = 0;
    while (off + 1 < cap) {
        ssize_t n = read(fd, buf + off, cap - 1 - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    close(fd);
    buf[off] = '\0';
    return (ssize_t)off;
}

static void trim_ws(char *s) {
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
    char *p = s;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) {
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void format_bytes(uint64_t b, char *out, size_t cap) {
    static const char *const units[] = {"B", "K", "M", "G", "T", "P"};
    double v = (double)b;
    size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof(units) / sizeof(units[0])) {
        v /= 1024.0;
        u++;
    }
    if (u == 0) {
        snprintf(out, cap, "%lluB", (unsigned long long)b);
    } else if (v >= 100.0) {
        snprintf(out, cap, "%.0f%s", v, units[u]);
    } else if (v >= 10.0) {
        snprintf(out, cap, "%.1f%s", v, units[u]);
    } else {
        snprintf(out, cap, "%.2f%s", v, units[u]);
    }
}

static void format_rate(double bps, char *out, size_t cap) {
    if (bps < 0.0) {
        bps = 0.0;
    }
    static const char *const units[] = {"B/s", "K/s", "M/s", "G/s"};
    double v = bps;
    size_t u = 0;
    while (v >= 1024.0 && u + 1 < sizeof(units) / sizeof(units[0])) {
        v /= 1024.0;
        u++;
    }
    if (u == 0) {
        snprintf(out, cap, "%.0f%s", v, units[u]);
    } else if (v >= 100.0) {
        snprintf(out, cap, "%.0f%s", v, units[u]);
    } else {
        snprintf(out, cap, "%.1f%s", v, units[u]);
    }
}

static void format_uptime(double secs, char *out, size_t cap) {
    uint64_t s = secs > 0.0 ? (uint64_t)secs : 0;
    uint64_t days = s / 86400;
    uint64_t hrs = (s % 86400) / 3600;
    uint64_t mins = (s % 3600) / 60;
    if (days > 0) {
        snprintf(out, cap, "%llud %lluh %llum",
                 (unsigned long long)days, (unsigned long long)hrs, (unsigned long long)mins);
    } else {
        snprintf(out, cap, "%lluh %llum %llus",
                 (unsigned long long)hrs, (unsigned long long)mins, (unsigned long long)(s % 60));
    }
}

static bool is_highlighted_proc(const char *comm, const char *cmdline) {
    static const char *const keys[] = {
        "holywisp", "kn-", "deblox", "edge-mail", "systemd-nspawn",
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (strstr(comm, keys[i]) != NULL || strstr(cmdline, keys[i]) != NULL) {
            return true;
        }
    }
    return false;
}

static void sample_cpu_model(hw_cpu_state_t *cpu) {
    if (cpu->model[0] != '\0') {
        return;
    }
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (!fp) {
        copy_str(cpu->model, sizeof(cpu->model), "unknown CPU");
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "model name", 10) == 0 ||
            strncmp(line, "Hardware", 8) == 0 ||
            strncmp(line, "cpu model", 9) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                trim_ws(colon + 1);
                if (colon[1] != '\0') {
                    copy_str(cpu->model, sizeof(cpu->model), colon + 1);
                    break;
                }
            }
        }
    }
    fclose(fp);
    if (cpu->model[0] == '\0') {
        copy_str(cpu->model, sizeof(cpu->model), "unknown CPU");
    }
}

static double read_temp_file(const char *path) {
    char buf[64];
    if (read_file_small(path, buf, sizeof(buf)) <= 0) {
        return -1.0;
    }
    long raw = strtol(buf, NULL, 10);
    if (raw <= 0 || raw > 200000) {
        return -1.0;
    }
    return (double)raw / 1000.0;
}

static void sample_cpu_temp(hw_cpu_state_t *cpu) {
    double best = -1.0;
    DIR *d = opendir("/sys/class/thermal");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strncmp(de->d_name, "thermal_zone", 12) != 0) {
                continue;
            }
            char path[320];
            snprintf(path, sizeof(path), "/sys/class/thermal/%s/temp", de->d_name);
            double t = read_temp_file(path);
            if (t > best && t < 150.0) {
                best = t;
            }
        }
        closedir(d);
    }
    if (best < 0.0) {
        d = opendir("/sys/class/hwmon");
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (strncmp(de->d_name, "hwmon", 5) != 0) {
                    continue;
                }
                for (int i = 1; i <= 8; i++) {
                    char path[320];
                    snprintf(path, sizeof(path), "/sys/class/hwmon/%s/temp%d_input", de->d_name, i);
                    double t = read_temp_file(path);
                    if (t > best && t < 150.0) {
                        best = t;
                    }
                }
            }
            closedir(d);
        }
    }
    cpu->temp_c = best;
}

static void sample_cpu(hw_cpu_state_t *cpu, bool is_first, uint64_t *total_delta_out) {
    sample_cpu_model(cpu);
    sample_cpu_temp(cpu);

    FILE *fp = fopen("/proc/stat", "r");
    if (fp) {
        char line[512];
        int core_idx = 0;
        while (fgets(line, sizeof(line), fp) != NULL) {
            if (strncmp(line, "cpu ", 4) == 0) {
                hw_cpu_raw_t r = {0};
                int matched = sscanf(line + 4,
                                     "%llu %llu %llu %llu %llu %llu %llu %llu",
                                     (unsigned long long *)&r.user,
                                     (unsigned long long *)&r.nice,
                                     (unsigned long long *)&r.system,
                                     (unsigned long long *)&r.idle,
                                     (unsigned long long *)&r.iowait,
                                     (unsigned long long *)&r.irq,
                                     (unsigned long long *)&r.softirq,
                                     (unsigned long long *)&r.steal);
                if (matched >= 4) {
                    uint64_t dt = cpu_raw_total(&r) - cpu_raw_total(&cpu->total_raw);
                    uint64_t di = cpu_raw_idle(&r) - cpu_raw_idle(&cpu->total_raw);
                    if (total_delta_out) {
                        *total_delta_out = dt;
                    }
                    if (!is_first && dt > 0) {
                        cpu->total_pct = hw_top_calc_cpu_pct(dt, di);
                        cpu->hist[cpu->hist_pos] = cpu->total_pct;
                        cpu->hist_pos = (cpu->hist_pos + 1) % HW_TOP_MAX_HIST;
                        if (cpu->hist_len < HW_TOP_MAX_HIST) {
                            cpu->hist_len++;
                        }
                    }
                    cpu->total_raw = r;
                }
            } else if (strncmp(line, "cpu", 3) == 0 && isdigit((unsigned char)line[3])) {
                if (core_idx >= HW_TOP_MAX_CORES) {
                    continue;
                }
                char *sp = strchr(line, ' ');
                if (!sp) {
                    continue;
                }
                hw_cpu_raw_t r = {0};
                int matched = sscanf(sp + 1,
                                     "%llu %llu %llu %llu %llu %llu %llu %llu",
                                     (unsigned long long *)&r.user,
                                     (unsigned long long *)&r.nice,
                                     (unsigned long long *)&r.system,
                                     (unsigned long long *)&r.idle,
                                     (unsigned long long *)&r.iowait,
                                     (unsigned long long *)&r.irq,
                                     (unsigned long long *)&r.softirq,
                                     (unsigned long long *)&r.steal);
                if (matched >= 4) {
                    uint64_t dt = cpu_raw_total(&r) - cpu_raw_total(&cpu->core_raw[core_idx]);
                    uint64_t di = cpu_raw_idle(&r) - cpu_raw_idle(&cpu->core_raw[core_idx]);
                    if (!is_first && dt > 0) {
                        cpu->core_pct[core_idx] = hw_top_calc_cpu_pct(dt, di);
                    }
                    cpu->core_raw[core_idx] = r;
                    core_idx++;
                }
            }
        }
        fclose(fp);
        cpu->n_cores = core_idx;
    }

    char buf[128];
    if (read_file_small("/proc/loadavg", buf, sizeof(buf)) > 0) {
        (void)sscanf(buf, "%lf %lf %lf", &cpu->load1, &cpu->load5, &cpu->load15);
    }
    if (read_file_small("/proc/uptime", buf, sizeof(buf)) > 0) {
        (void)sscanf(buf, "%lf", &cpu->uptime_s);
    }
}

static void sample_mem(hw_mem_state_t *mem) {
    memset(mem, 0, sizeof(*mem));
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) {
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp) != NULL) {
        char key[64];
        unsigned long long val = 0;
        if (sscanf(line, "%63[^:]: %llu", key, &val) != 2) {
            continue;
        }
        if (strcmp(key, "MemTotal") == 0) {
            mem->mem_total_kb = val;
        } else if (strcmp(key, "MemFree") == 0) {
            mem->mem_free_kb = val;
        } else if (strcmp(key, "MemAvailable") == 0) {
            mem->mem_avail_kb = val;
        } else if (strcmp(key, "Buffers") == 0) {
            mem->buffers_kb = val;
        } else if (strcmp(key, "Cached") == 0) {
            mem->cached_kb = val;
        } else if (strcmp(key, "SReclaimable") == 0) {
            mem->sreclaim_kb = val;
        } else if (strcmp(key, "SwapTotal") == 0) {
            mem->swap_total_kb = val;
        } else if (strcmp(key, "SwapFree") == 0) {
            mem->swap_free_kb = val;
        }
    }
    fclose(fp);
    if (mem->mem_avail_kb > 0 && mem->mem_total_kb >= mem->mem_avail_kb) {
        mem->mem_used_kb = mem->mem_total_kb - mem->mem_avail_kb;
    } else if (mem->mem_total_kb >= mem->mem_free_kb + mem->buffers_kb + mem->cached_kb) {
        mem->mem_used_kb = mem->mem_total_kb - mem->mem_free_kb - mem->buffers_kb - mem->cached_kb;
    }
    if (mem->swap_total_kb >= mem->swap_free_kb) {
        mem->swap_used_kb = mem->swap_total_kb - mem->swap_free_kb;
    }
}

static void add_disk_if_distinct(hw_top_state_t *st, const char *mount) {
    if (st->n_disks >= HW_TOP_MAX_DISKS) {
        return;
    }
    struct stat sb;
    if (stat(mount, &sb) != 0) {
        return;
    }
    for (int i = 0; i < st->n_disks; i++) {
        if (st->disks[i].dev_id == (uint64_t)sb.st_dev) {
            return;
        }
    }
    struct statvfs vfs;
    if (statvfs(mount, &vfs) != 0) {
        return;
    }
    hw_disk_t *d = &st->disks[st->n_disks++];
    copy_str(d->mount, sizeof(d->mount), mount);
    d->total_b = (uint64_t)vfs.f_blocks * (uint64_t)vfs.f_frsize;
    d->avail_b = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
    uint64_t free_b = (uint64_t)vfs.f_bfree * (uint64_t)vfs.f_frsize;
    d->used_b = d->total_b >= free_b ? d->total_b - free_b : 0;
    d->dev_id = (uint64_t)sb.st_dev;
}

static void sample_disks(hw_top_state_t *st, double dt_s, bool is_first) {
    st->n_disks = 0;
    add_disk_if_distinct(st, "/");
    add_disk_if_distinct(st, "/var/lib/machines");

    FILE *fp = fopen("/proc/diskstats", "r");
    if (!fp) {
        return;
    }
    hw_diskstat_t next[HW_TOP_MAX_DISKSTATS];
    int n_next = 0;
    char line[512];
    while (fgets(line, sizeof(line), fp) != NULL && n_next < HW_TOP_MAX_DISKSTATS) {
        unsigned int major = 0, minor = 0;
        char name[32];
        unsigned long long r_ios = 0, r_merges = 0, r_sec = 0, r_ms = 0;
        unsigned long long w_ios = 0, w_merges = 0, w_sec = 0, w_ms = 0;
        int m = sscanf(line,
                       "%u %u %31s %llu %llu %llu %llu %llu %llu %llu %llu",
                       &major, &minor, name,
                       &r_ios, &r_merges, &r_sec, &r_ms,
                       &w_ios, &w_merges, &w_sec, &w_ms);
        if (m < 10) {
            continue;
        }
        /* Skip loop/ram devices to keep IO counters focused on real disks. */
        if (strncmp(name, "loop", 4) == 0 || strncmp(name, "ram", 3) == 0) {
            continue;
        }
        if (r_sec == 0 && w_sec == 0) {
            continue;
        }
        hw_diskstat_t *ds = &next[n_next++];
        memset(ds, 0, sizeof(*ds));
        copy_str(ds->name, sizeof(ds->name), name);
        ds->read_sectors = r_sec;
        ds->write_sectors = w_sec;
        if (!is_first && dt_s > 0.001) {
            for (int i = 0; i < st->n_diskstats; i++) {
                if (strcmp(st->diskstats[i].name, name) == 0) {
                    if (r_sec >= st->diskstats[i].read_sectors) {
                        ds->read_bps = (double)(r_sec - st->diskstats[i].read_sectors) * 512.0 / dt_s;
                    }
                    if (w_sec >= st->diskstats[i].write_sectors) {
                        ds->write_bps = (double)(w_sec - st->diskstats[i].write_sectors) * 512.0 / dt_s;
                    }
                    break;
                }
            }
        }
    }
    fclose(fp);
    memcpy(st->diskstats, next, (size_t)n_next * sizeof(next[0]));
    st->n_diskstats = n_next;
}

static void sample_net(hw_top_state_t *st, bool all_nics, double dt_s, bool is_first) {
    FILE *fp = fopen("/proc/net/dev", "r");
    if (!fp) {
        return;
    }
    hw_nic_t next[HW_TOP_MAX_NICS];
    int n_next = 0;
    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof(line), fp) != NULL && n_next < HW_TOP_MAX_NICS) {
        lineno++;
        if (lineno <= 2) {
            continue;
        }
        char *colon = strchr(line, ':');
        if (!colon) {
            continue;
        }
        *colon = '\0';
        char name[32];
        copy_str(name, sizeof(name), line);
        trim_ws(name);
        if (!all_nics && strcmp(name, "lo") == 0) {
            continue;
        }
        unsigned long long rx_b = 0, rx_p = 0, rx_e = 0, rx_d = 0;
        unsigned long long rx_f = 0, rx_fr = 0, rx_c = 0, rx_m = 0;
        unsigned long long tx_b = 0;
        int matched = sscanf(colon + 1,
                             "%llu %llu %llu %llu %llu %llu %llu %llu %llu",
                             &rx_b, &rx_p, &rx_e, &rx_d, &rx_f, &rx_fr, &rx_c, &rx_m, &tx_b);
        if (matched < 9) {
            continue;
        }
        hw_nic_t *nic = &next[n_next++];
        memset(nic, 0, sizeof(*nic));
        copy_str(nic->name, sizeof(nic->name), name);
        nic->rx_bytes = rx_b;
        nic->tx_bytes = tx_b;
        if (!is_first && dt_s > 0.001) {
            for (int i = 0; i < st->n_nics; i++) {
                if (strcmp(st->nics[i].name, name) == 0) {
                    if (rx_b >= st->nics[i].rx_bytes) {
                        nic->rx_bps = (double)(rx_b - st->nics[i].rx_bytes) / dt_s;
                    }
                    if (tx_b >= st->nics[i].tx_bytes) {
                        nic->tx_bps = (double)(tx_b - st->nics[i].tx_bytes) / dt_s;
                    }
                    break;
                }
            }
        }
    }
    fclose(fp);
    memcpy(st->nics, next, (size_t)n_next * sizeof(next[0]));
    st->n_nics = n_next;
}

/* Minimal non-blocking HTTP/1.0 GET with short timeout for loopback/local probes. */
static bool http_probe_get(const char *ip, uint16_t port, const char *path,
                           int timeout_ms, char *out, size_t out_cap) {
    if (out_cap == 0) {
        return false;
    }
    out[0] = '\0';

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        close(fd);
        return false;
    }

    uint64_t deadline = mono_ms() + (uint64_t)timeout_ms;
    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return false;
    }
    if (rc < 0) {
        int rem = (int)(deadline > mono_ms() ? deadline - mono_ms() : 0);
        struct pollfd pfd = {.fd = fd, .events = POLLOUT};
        if (poll(&pfd, 1, rem) <= 0 || !(pfd.revents & POLLOUT)) {
            close(fd);
            return false;
        }
        int err = 0;
        socklen_t elen = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0) {
            close(fd);
            return false;
        }
    }

    char req[256];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n\r\n",
                        path, ip, (unsigned)port);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req)) {
        close(fd);
        return false;
    }
    size_t sent = 0;
    while (sent < (size_t)rlen) {
        ssize_t w = send(fd, req + sent, (size_t)rlen - sent, MSG_NOSIGNAL);
        if (w > 0) {
            sent += (size_t)w;
            continue;
        }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int rem = (int)(deadline > mono_ms() ? deadline - mono_ms() : 0);
            if (rem <= 0) {
                break;
            }
            struct pollfd pfd = {.fd = fd, .events = POLLOUT};
            if (poll(&pfd, 1, rem) <= 0) {
                break;
            }
            continue;
        }
        close(fd);
        return false;
    }

    size_t total = 0;
    while (total + 1 < out_cap) {
        int rem = (int)(deadline > mono_ms() ? deadline - mono_ms() : 0);
        if (rem <= 0) {
            break;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int pr = poll(&pfd, 1, rem);
        if (pr <= 0) {
            break;
        }
        ssize_t n = recv(fd, out + total, out_cap - 1 - total, 0);
        if (n > 0) {
            total += (size_t)n;
            continue;
        }
        if (n == 0) {
            break;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        }
        break;
    }
    close(fd);
    out[total] = '\0';

    /* Require HTTP 200 and return body only. */
    if (strncmp(out, "HTTP/1.", 7) != 0 || strstr(out, " 200 ") == NULL) {
        return false;
    }
    char *body = strstr(out, "\r\n\r\n");
    if (!body) {
        return false;
    }
    body += 4;
    size_t blen = strlen(body);
    memmove(out, body, blen + 1);
    return true;
}

/* Lightweight JSON field extractors for trusted local telemetry payloads. */
static bool json_find_int(const char *json, const char *key, int *out) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) {
        p++;
    }
    if (!isdigit((unsigned char)*p) && *p != '-') {
        return false;
    }
    *out = (int)strtol(p, NULL, 10);
    return true;
}

static bool json_find_str(const char *json, const char *key, char *out, size_t cap) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) {
        p++;
    }
    if (*p != '"') {
        return false;
    }
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) {
            p++;
        }
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static void parse_containers_json(hw_top_state_t *st, const char *json) {
    st->n_containers = 0;
    const char *p = json;
    while (*p && st->n_containers < HW_TOP_MAX_CONTAINERS) {
        const char *obj = strchr(p, '{');
        if (!obj) {
            break;
        }
        const char *end = strchr(obj, '}');
        if (!end) {
            break;
        }
        size_t len = (size_t)(end - obj + 1);
        char chunk[512];
        if (len >= sizeof(chunk)) {
            len = sizeof(chunk) - 1;
        }
        memcpy(chunk, obj, len);
        chunk[len] = '\0';

        hw_container_t c;
        memset(&c, 0, sizeof(c));
        bool has_name = json_find_str(chunk, "name", c.name, sizeof(c.name));
        if (!has_name) {
            has_name = json_find_str(chunk, "id", c.name, sizeof(c.name));
        }
        if (has_name && c.name[0] != '\0') {
            if (!json_find_str(chunk, "state", c.state, sizeof(c.state))) {
                if (!json_find_str(chunk, "status", c.state, sizeof(c.state))) {
                    copy_str(c.state, sizeof(c.state), "unknown");
                }
            }
            if (!json_find_str(chunk, "ip", c.ip, sizeof(c.ip))) {
                copy_str(c.ip, sizeof(c.ip), "-");
            }
            st->containers[st->n_containers++] = c;
        }
        p = end + 1;
    }
}

static void sample_containers(hw_top_state_t *st) {
    char *buf = malloc(HW_TOP_HTTP_BUF);
    if (!buf) {
        return;
    }
    if (read_file_small("/var/lib/frvr-containers/registry.json", buf, HW_TOP_HTTP_BUF) > 0) {
        parse_containers_json(st, buf);
    } else {
        st->n_containers = 0;
    }
    free(buf);
}

static void parse_lobbies_json(hw_top_state_t *st, const char *source, const char *json) {
    const char *p = json;
    int added = 0;
    while (*p && st->n_lobbies < HW_TOP_MAX_LOBBIES) {
        const char *obj = strchr(p, '{');
        if (!obj) {
            break;
        }
        const char *end = strchr(obj, '}');
        if (!end) {
            break;
        }
        size_t len = (size_t)(end - obj + 1);
        char chunk[512];
        if (len >= sizeof(chunk)) {
            len = sizeof(chunk) - 1;
        }
        memcpy(chunk, obj, len);
        chunk[len] = '\0';

        char id[64] = {0};
        if (json_find_str(chunk, "id", id, sizeof(id)) ||
            json_find_str(chunk, "job_id", id, sizeof(id)) ||
            json_find_str(chunk, "lobby", id, sizeof(id))) {
            hw_lobby_t *l = &st->lobbies[st->n_lobbies++];
            memset(l, 0, sizeof(*l));
            copy_str(l->source, sizeof(l->source), source);
            l->reachable = true;
            copy_str(l->id, sizeof(l->id), id);
            if (!json_find_str(chunk, "status", l->status, sizeof(l->status))) {
                copy_str(l->status, sizeof(l->status), "ok");
            }
            int players = 0;
            if (json_find_int(chunk, "players", &players) ||
                json_find_int(chunk, "count", &players)) {
                l->players = players;
            }
            added++;
        }
        p = end + 1;
    }
    if (added == 0 && st->n_lobbies < HW_TOP_MAX_LOBBIES) {
        int players = 0;
        if (json_find_int(json, "players", &players) ||
            json_find_int(json, "active", &players) ||
            json_find_int(json, "lobbies", &players)) {
            hw_lobby_t *l = &st->lobbies[st->n_lobbies++];
            memset(l, 0, sizeof(*l));
            copy_str(l->source, sizeof(l->source), source);
            l->reachable = true;
            copy_str(l->id, sizeof(l->id), "summary");
            copy_str(l->status, sizeof(l->status), "ok");
            l->players = players;
        }
    }
}

static void sample_remote_probes(hw_top_state_t *st) {
    char *buf = malloc(HW_TOP_HTTP_BUF);
    if (!buf) {
        return;
    }

    memset(&st->wisp, 0, sizeof(st->wisp));
    if (http_probe_get("127.0.0.1", 6001, "/stats.json", HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF) ||
        http_probe_get("127.0.0.1", 6001, "/_hw/stats", HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF)) {
        st->wisp.online = true;
        copy_str(st->wisp.source, sizeof(st->wisp.source), "127.0.0.1:6001");
        (void)json_find_int(buf, "workers", &st->wisp.workers);
        if (!json_find_int(buf, "connections", &st->wisp.connections)) {
            (void)json_find_int(buf, "active_connections", &st->wisp.connections);
        }
        if (!json_find_int(buf, "streams", &st->wisp.streams)) {
            (void)json_find_int(buf, "active_streams", &st->wisp.streams);
        }
        copy_str(st->wisp.note, sizeof(st->wisp.note), "online");
    } else {
        st->wisp.online = false;
        copy_str(st->wisp.source, sizeof(st->wisp.source), "127.0.0.1:6001");
        copy_str(st->wisp.note, sizeof(st->wisp.note), "offline (stats endpoint unreachable)");
    }

    st->n_lobbies = 0;
    st->lobby_ep_ok[0] = http_probe_get("127.0.0.1", 8083, "/mm/status",
                                        HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF);
    if (st->lobby_ep_ok[0]) {
        parse_lobbies_json(st, "127.0.0.1:8083", buf);
    }
    st->lobby_ep_ok[1] = http_probe_get("10.88.0.40", 8083, "/mm/status",
                                        HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF);
    if (st->lobby_ep_ok[1]) {
        parse_lobbies_json(st, "10.88.0.40:8083", buf);
    }

    free(buf);
}

static void lookup_user(hw_top_state_t *st, uid_t uid, char *out, size_t cap) {
    for (int i = 0; i < HW_TOP_UID_CACHE; i++) {
        if (st->uid_cache[i].valid && st->uid_cache[i].uid == uid) {
            copy_str(out, cap, st->uid_cache[i].name);
            return;
        }
    }
    struct passwd pwd;
    struct passwd *res = NULL;
    char pbuf[1024];
    char name[32];
    if (getpwuid_r(uid, &pwd, pbuf, sizeof(pbuf), &res) == 0 && res && res->pw_name) {
        copy_str(name, sizeof(name), res->pw_name);
    } else {
        snprintf(name, sizeof(name), "%u", (unsigned)uid);
    }
    size_t slot = (size_t)uid % HW_TOP_UID_CACHE;
    st->uid_cache[slot].uid = uid;
    st->uid_cache[slot].valid = true;
    copy_str(st->uid_cache[slot].name, sizeof(st->uid_cache[slot].name), name);
    copy_str(out, cap, name);
}

static bool read_proc_entry(hw_top_state_t *st, int pid, long page_sz, hw_proc_t *out) {
    char path[128];
    char buf[1024];
    memset(out, 0, sizeof(*out));
    out->pid = pid;

    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    if (read_file_small(path, buf, sizeof(buf)) <= 0) {
        return false;
    }
    char *lp = strchr(buf, '(');
    char *rp = strrchr(buf, ')');
    if (!lp || !rp || rp <= lp) {
        return false;
    }
    size_t clen = (size_t)(rp - lp - 1);
    if (clen >= sizeof(out->comm)) {
        clen = sizeof(out->comm) - 1;
    }
    memcpy(out->comm, lp + 1, clen);
    out->comm[clen] = '\0';

    /* Fields after ") ": state(3) ppid(4) pgrp(5) session(6) tty(7) tpgid(8)
       flags(9) minflt(10) cminflt(11) majflt(12) cmajflt(13) utime(14) stime(15)
       cutime(16) cstime(17) priority(18) nice(19) num_threads(20) itreal(21)
       starttime(22) vsize(23) rss(24). */
    char state_ch = '?';
    unsigned long long utime = 0, stime = 0;
    long long num_threads = 1, rss_pages = 0;
    unsigned long long skip_u = 0;
    long long skip_l = 0;
    int m = sscanf(rp + 2,
                   "%c %lld %lld %lld %lld %lld %llu %llu %llu %llu %llu "
                   "%llu %llu %lld %lld %lld %lld %lld %lld %llu %llu %lld",
                   &state_ch, &skip_l, &skip_l, &skip_l, &skip_l, &skip_l,
                   &skip_u, &skip_u, &skip_u, &skip_u, &skip_u,
                   &utime, &stime, &skip_l, &skip_l, &skip_l, &skip_l,
                   &num_threads, &skip_l, &skip_u, &skip_u, &rss_pages);
    if (m >= 22) {
        out->cpu_ticks = utime + stime;
        out->threads = num_threads > 0 ? (int)num_threads : 1;
        out->rss_bytes = rss_pages > 0 ? (uint64_t)rss_pages * (uint64_t)page_sz : 0;
    }

    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    if (read_file_small(path, buf, sizeof(buf)) > 0) {
        char *up = strstr(buf, "\nUid:");
        if (!up && strncmp(buf, "Uid:", 4) == 0) {
            up = buf;
        }
        if (up) {
            unsigned int uid_val = 0;
            if (sscanf(up, "%*[^:]: %u", &uid_val) == 1) {
                out->uid = (uid_t)uid_val;
            }
        }
    }
    lookup_user(st, out->uid, out->user, sizeof(out->user));

    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    ssize_t cn = read_file_small(path, out->cmdline, sizeof(out->cmdline));
    if (cn > 0) {
        for (ssize_t i = 0; i < cn; i++) {
            if (out->cmdline[i] == '\0') {
                out->cmdline[i] = ' ';
            }
        }
        trim_ws(out->cmdline);
    }
    if (out->cmdline[0] == '\0') {
        snprintf(out->cmdline, sizeof(out->cmdline), "[%s]", out->comm);
    }
    out->highlight = is_highlighted_proc(out->comm, out->cmdline);
    return true;
}

static uint64_t find_prev_ticks(const hw_top_state_t *st, int pid) {
    for (int i = 0; i < st->n_procs; i++) {
        if (st->procs[i].pid == pid) {
            return st->procs[i].cpu_ticks;
        }
    }
    return UINT64_MAX;
}

static int cmp_sort_mode = HW_SORT_CPU;
static bool cmp_sort_rev = false;

static int cmp_procs(const void *a, const void *b) {
    const hw_proc_t *pa = (const hw_proc_t *)a;
    const hw_proc_t *pb = (const hw_proc_t *)b;
    int r = 0;
    if (cmp_sort_mode == HW_SORT_MEM) {
        if (pa->rss_bytes > pb->rss_bytes) {
            r = -1;
        } else if (pa->rss_bytes < pb->rss_bytes) {
            r = 1;
        }
    } else if (cmp_sort_mode == HW_SORT_PID) {
        if (pa->pid < pb->pid) {
            r = -1;
        } else if (pa->pid > pb->pid) {
            r = 1;
        }
    } else {
        if (pa->cpu_pct > pb->cpu_pct) {
            r = -1;
        } else if (pa->cpu_pct < pb->cpu_pct) {
            r = 1;
        } else if (pa->rss_bytes > pb->rss_bytes) {
            r = -1;
        } else if (pa->rss_bytes < pb->rss_bytes) {
            r = 1;
        }
    }
    if (r == 0) {
        r = (pa->pid < pb->pid) ? -1 : (pa->pid > pb->pid ? 1 : 0);
    }
    return cmp_sort_rev ? -r : r;
}

static void sample_procs(hw_top_state_t *st, uint64_t cpu_total_delta, bool is_first) {
    DIR *d = opendir("/proc");
    if (!d) {
        return;
    }
    long page_sz = sysconf(_SC_PAGESIZE);
    if (page_sz <= 0) {
        page_sz = 4096;
    }
    int ncores = st->cpu.n_cores > 0 ? st->cpu.n_cores : 1;

    hw_proc_t *next = calloc(HW_TOP_MAX_PROCS, sizeof(*next));
    if (!next) {
        closedir(d);
        return;
    }
    int n_next = 0;
    int hw_proc_count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n_next < HW_TOP_MAX_PROCS) {
        if (!isdigit((unsigned char)de->d_name[0])) {
            continue;
        }
        int pid = (int)strtol(de->d_name, NULL, 10);
        if (pid <= 0) {
            continue;
        }
        hw_proc_t *p = &next[n_next];
        if (!read_proc_entry(st, pid, page_sz, p)) {
            continue;
        }
        if (!is_first && cpu_total_delta > 0) {
            uint64_t prev = find_prev_ticks(st, pid);
            if (prev != UINT64_MAX && p->cpu_ticks >= prev) {
                uint64_t dt = p->cpu_ticks - prev;
                double pct = 100.0 * (double)dt * (double)ncores / (double)cpu_total_delta;
                if (pct > 100.0 * (double)ncores) {
                    pct = 100.0 * (double)ncores;
                }
                p->cpu_pct = pct;
            }
        }
        if (strstr(p->comm, "holywisp") != NULL) {
            hw_proc_count++;
        }
        n_next++;
    }
    closedir(d);
    memcpy(st->procs, next, (size_t)n_next * sizeof(*next));
    st->n_procs = n_next;
    free(next);

    if (!st->wisp.online && hw_proc_count > 0) {
        st->wisp.workers = hw_proc_count;
    }
}

static void collect_sample(hw_top_state_t *st, const hw_top_opts_t *opts, bool is_first, bool force_probe) {
    uint64_t now = mono_ms();
    double dt_s = 0.0;
    if (!is_first && now > st->last_mono_ms) {
        dt_s = (double)(now - st->last_mono_ms) / 1000.0;
    }
    st->sample_dt_s = dt_s;
    st->last_mono_ms = now;

    uint64_t cpu_delta = 0;
    sample_cpu(&st->cpu, is_first, &cpu_delta);
    sample_mem(&st->mem);
    sample_disks(st, dt_s, is_first);
    sample_net(st, opts->all_nics, dt_s, is_first);
    sample_containers(st);
    if (force_probe || st->last_probe_ms == 0 || (now - st->last_probe_ms) >= 2000u) {
        sample_remote_probes(st);
        st->last_probe_ms = now;
    }
    sample_procs(st, cpu_delta, is_first);

    cmp_sort_mode = (int)opts->sort;
    cmp_sort_rev = opts->reverse;
    if (st->n_procs > 1) {
        qsort(st->procs, (size_t)st->n_procs, sizeof(st->procs[0]), cmp_procs);
    }
}

static void render_bar(hw_strbuf_t *sb, double pct, int width, bool ascii, const char *fg) {
    if (width <= 0) {
        return;
    }
    if (pct < 0.0) {
        pct = 0.0;
    }
    if (pct > 100.0) {
        pct = 100.0;
    }
    int fill = (int)((pct * (double)width) / 100.0 + 0.5);
    if (fill > width) {
        fill = width;
    }
    if (!ascii && fg) {
        sb_append(sb, fg);
    }
    for (int i = 0; i < fill; i++) {
        sb_append(sb, ascii ? "#" : BAR_ON_U);
    }
    if (!ascii) {
        sb_append(sb, "\x1b[38;5;239m");
    }
    for (int i = fill; i < width; i++) {
        sb_append(sb, ascii ? "." : BAR_OFF_U);
    }
    if (!ascii) {
        sb_append(sb, "\x1b[0m");
    }
}

static void render_sparkline(hw_strbuf_t *sb, const hw_cpu_state_t *cpu, int width, bool ascii) {
    if (width <= 0) {
        return;
    }
    if (!ascii) {
        sb_append(sb, "\x1b[38;5;114m");
    }
    int start = (cpu->hist_len < width) ? (width - cpu->hist_len) : 0;
    for (int i = 0; i < start; i++) {
        sb_append(sb, ascii ? " " : k_braille_bars[0]);
    }
    int count = width - start;
    for (int i = 0; i < count; i++) {
        int idx = (cpu->hist_pos - count + i + HW_TOP_MAX_HIST * 2) % HW_TOP_MAX_HIST;
        double v = cpu->hist[idx];
        int level = (int)(v * 8.0 / 100.0 + 0.5);
        if (level < 0) {
            level = 0;
        }
        if (level > 8) {
            level = 8;
        }
        if (ascii) {
            char c = k_ascii_bars[level];
            sb_append_n(sb, &c, 1);
        } else {
            sb_append(sb, k_braille_bars[level]);
        }
    }
    if (!ascii) {
        sb_append(sb, "\x1b[0m");
    }
}

static void panel_top(hw_strbuf_t *sb, const char *title, int width, bool ascii, const char *color) {
    if (width < 12) {
        width = 12;
    }
    if (!ascii && color) {
        sb_append(sb, color);
    }
    sb_append(sb, ascii ? "+" : BOX_TL_U);
    sb_append(sb, ascii ? "-" : BOX_H_U);
    if (!ascii) {
        sb_append(sb, "\x1b[1m");
    }
    sb_printf(sb, " %s ", title);
    if (!ascii) {
        sb_append(sb, "\x1b[22m");
        if (color) {
            sb_append(sb, color);
        }
    }
    int used = 4 + (int)strlen(title);
    for (int i = used; i < width - 1; i++) {
        sb_append(sb, ascii ? "-" : BOX_H_U);
    }
    sb_append(sb, ascii ? "+" : BOX_TR_U);
    if (!ascii) {
        sb_append(sb, "\x1b[0m");
    }
    sb_append(sb, "\r\n");
}

static void panel_bottom(hw_strbuf_t *sb, int width, bool ascii, const char *color) {
    if (width < 4) {
        width = 4;
    }
    if (!ascii && color) {
        sb_append(sb, color);
    }
    sb_append(sb, ascii ? "+" : BOX_BL_U);
    for (int i = 1; i < width - 1; i++) {
        sb_append(sb, ascii ? "-" : BOX_H_U);
    }
    sb_append(sb, ascii ? "+" : BOX_BR_U);
    if (!ascii) {
        sb_append(sb, "\x1b[0m");
    }
    sb_append(sb, "\r\n");
}

static const char *pct_color(double pct) {
    if (pct >= 85.0) {
        return "\x1b[38;5;203m";
    }
    if (pct >= 60.0) {
        return "\x1b[38;5;221m";
    }
    return "\x1b[38;5;114m";
}

static const char *sort_label(hw_sort_mode_t m) {
    switch (m) {
    case HW_SORT_MEM:
        return "mem";
    case HW_SORT_PID:
        return "pid";
    case HW_SORT_CPU:
    default:
        return "cpu";
    }
}

static void render_frame(hw_strbuf_t *sb, const hw_top_state_t *st, const hw_top_opts_t *opts,
                         int cols, int rows, int scroll, bool paused, bool alt_screen) {
    bool ascii = opts->ascii;
    if (cols < 72) {
        cols = 72;
    }
    if (cols > 180) {
        cols = 180;
    }
    if (rows < 24) {
        rows = 24;
    }

    if (alt_screen) {
        sb_append(sb, "\x1b[H\x1b[2J");
    }

    const char *c_cpu = "\x1b[38;5;114m";
    const char *c_mem = "\x1b[38;5;75m";
    const char *c_net = "\x1b[38;5;214m";
    const char *c_proc = "\x1b[38;5;176m";
    const char *vbar = ascii ? "|" : BOX_V_U;

    time_t now_t = time(NULL);
    struct tm tm_buf;
    char clock_str[32] = "--:--:--";
    if (localtime_r(&now_t, &tm_buf) != NULL) {
        (void)strftime(clock_str, sizeof(clock_str), "%Y-%m-%d %H:%M:%S", &tm_buf);
    }
    char up_str[48];
    format_uptime(st->cpu.uptime_s, up_str, sizeof(up_str));

    /* Panel 1: cpu */
    panel_top(sb, "cpu", cols, ascii, c_cpu);
    sb_printf(sb, "%s %.56s  load %.2f %.2f %.2f  up %s  %s%s\r\n",
              vbar, st->cpu.model, st->cpu.load1, st->cpu.load5, st->cpu.load15,
              up_str, clock_str, paused ? " [PAUSED]" : "");

    sb_printf(sb, "%s CPU %5.1f%% [", vbar, st->cpu.total_pct);
    render_bar(sb, st->cpu.total_pct, 24, ascii, pct_color(st->cpu.total_pct));
    sb_append(sb, "] ");
    int spark_w = cols - 58;
    if (spark_w < 10) {
        spark_w = 10;
    }
    if (spark_w > 48) {
        spark_w = 48;
    }
    render_sparkline(sb, &st->cpu, spark_w, ascii);
    if (st->cpu.temp_c > 0.0) {
        sb_printf(sb, " %.1fC\r\n", st->cpu.temp_c);
    } else {
        sb_append(sb, " n/a\r\n");
    }

    int show_cores = st->cpu.n_cores;
    if (show_cores > 16) {
        show_cores = 16;
    }
    if (show_cores > 0) {
        sb_printf(sb, "%s ", vbar);
        for (int i = 0; i < show_cores; i++) {
            sb_printf(sb, "C%d:%4.0f%% ", i, st->cpu.core_pct[i]);
            if ((i + 1) % 8 == 0 && i + 1 < show_cores) {
                sb_printf(sb, "\r\n%s ", vbar);
            }
        }
        if (st->cpu.n_cores > show_cores) {
            sb_printf(sb, "(+%d cores)", st->cpu.n_cores - show_cores);
        }
        sb_append(sb, "\r\n");
    }
    panel_bottom(sb, cols, ascii, c_cpu);

    /* Panel 2: mem & disks */
    panel_top(sb, "mem & disks", cols, ascii, c_mem);
    double ram_pct = st->mem.mem_total_kb > 0
                         ? 100.0 * (double)st->mem.mem_used_kb / (double)st->mem.mem_total_kb
                         : 0.0;
    double swap_pct = st->mem.swap_total_kb > 0
                          ? 100.0 * (double)st->mem.swap_used_kb / (double)st->mem.swap_total_kb
                          : 0.0;
    char t_s[16], u_s[16], a_s[16], c_s[16], f_s[16];
    format_bytes(st->mem.mem_total_kb * 1024u, t_s, sizeof(t_s));
    format_bytes(st->mem.mem_used_kb * 1024u, u_s, sizeof(u_s));
    format_bytes(st->mem.mem_avail_kb * 1024u, a_s, sizeof(a_s));
    format_bytes((st->mem.cached_kb + st->mem.buffers_kb) * 1024u, c_s, sizeof(c_s));
    format_bytes(st->mem.mem_free_kb * 1024u, f_s, sizeof(f_s));

    sb_printf(sb, "%s RAM  %5.1f%% [", vbar, ram_pct);
    render_bar(sb, ram_pct, 18, ascii, pct_color(ram_pct));
    sb_printf(sb, "] tot=%s used=%s avail=%s cache=%s free=%s\r\n", t_s, u_s, a_s, c_s, f_s);

    format_bytes(st->mem.swap_total_kb * 1024u, t_s, sizeof(t_s));
    format_bytes(st->mem.swap_used_kb * 1024u, u_s, sizeof(u_s));
    sb_printf(sb, "%s SWAP %5.1f%% [", vbar, swap_pct);
    render_bar(sb, swap_pct, 18, ascii, "\x1b[38;5;75m");
    sb_printf(sb, "] tot=%s used=%s\r\n", t_s, u_s);

    for (int i = 0; i < st->n_disks; i++) {
        const hw_disk_t *d = &st->disks[i];
        double dpct = d->total_b > 0 ? 100.0 * (double)d->used_b / (double)d->total_b : 0.0;
        char dt_s[16], du_s[16], da_s[16];
        format_bytes(d->total_b, dt_s, sizeof(dt_s));
        format_bytes(d->used_b, du_s, sizeof(du_s));
        format_bytes(d->avail_b, da_s, sizeof(da_s));
        sb_printf(sb, "%s DISK %-17s %5.1f%% [", vbar, d->mount, dpct);
        render_bar(sb, dpct, 14, ascii, pct_color(dpct));
        sb_printf(sb, "] %s/%s avail=%s\r\n", du_s, dt_s, da_s);
    }
    int shown_ds = st->n_diskstats < 3 ? st->n_diskstats : 3;
    for (int i = 0; i < shown_ds; i++) {
        const hw_diskstat_t *ds = &st->diskstats[i];
        char rb[16], wb[16];
        format_rate(ds->read_bps, rb, sizeof(rb));
        format_rate(ds->write_bps, wb, sizeof(wb));
        sb_printf(sb, "%s IO   %-10s R=%s W=%s (sec r=%llu w=%llu)\r\n",
                  vbar, ds->name, rb, wb,
                  (unsigned long long)ds->read_sectors,
                  (unsigned long long)ds->write_sectors);
    }
    panel_bottom(sb, cols, ascii, c_mem);

    /* Panel 3: net & holywisp */
    panel_top(sb, "net & holywisp", cols, ascii, c_net);
    if (st->n_nics == 0) {
        sb_printf(sb, "%s NIC  none\r\n", vbar);
    } else {
        int show_nics = st->n_nics < 4 ? st->n_nics : 4;
        for (int i = 0; i < show_nics; i++) {
            const hw_nic_t *n = &st->nics[i];
            char rx_r[16], tx_r[16], rx_t[16], tx_t[16];
            format_rate(n->rx_bps, rx_r, sizeof(rx_r));
            format_rate(n->tx_bps, tx_r, sizeof(tx_r));
            format_bytes(n->rx_bytes, rx_t, sizeof(rx_t));
            format_bytes(n->tx_bytes, tx_t, sizeof(tx_t));
            sb_printf(sb, "%s NIC  %-10s RX %-9s (tot %s)  TX %-9s (tot %s)\r\n",
                      vbar, n->name, rx_r, rx_t, tx_r, tx_t);
        }
    }
    if (st->wisp.online) {
        sb_printf(sb, "%s WISP online (%s) workers=%d conns=%d streams=%d\r\n",
                  vbar, st->wisp.source, st->wisp.workers, st->wisp.connections, st->wisp.streams);
    } else {
        sb_printf(sb, "%s WISP %s (proc workers=%d)\r\n",
                  vbar, st->wisp.note, st->wisp.workers);
    }
    if (st->n_containers > 0) {
        sb_printf(sb, "%s CT   %d registered: ", vbar, st->n_containers);
        int sc = st->n_containers < 4 ? st->n_containers : 4;
        for (int i = 0; i < sc; i++) {
            sb_printf(sb, "%s(%s)%s", st->containers[i].name, st->containers[i].state,
                      i + 1 < sc ? ", " : "");
        }
        sb_append(sb, "\r\n");
    } else {
        sb_printf(sb, "%s CT   no readable frvr-ctl registry\r\n", vbar);
    }
    if (st->n_lobbies > 0) {
        sb_printf(sb, "%s MM   %d lobby entries active\r\n", vbar, st->n_lobbies);
    } else {
        sb_printf(sb, "%s MM   127.0.0.1:8083=%s 10.88.0.40:8083=%s\r\n",
                  vbar,
                  st->lobby_ep_ok[0] ? "ok" : "offline",
                  st->lobby_ep_ok[1] ? "ok" : "offline");
    }
    panel_bottom(sb, cols, ascii, c_net);

    /* Panel 4: proc */
    char ptitle[96];
    snprintf(ptitle, sizeof(ptitle), "proc (%d) sort=%s%s interval=%dms",
             st->n_procs, sort_label(opts->sort), opts->reverse ? " rev" : "",
             opts->interval_ms);
    panel_top(sb, ptitle, cols, ascii, c_proc);

    sb_printf(sb, "%s %7s %-16s %4s %-10s %8s %6s %s\r\n",
              vbar, "PID", "Program", "Thr", "User", "MemB", "CPU%", "Command");

    int max_rows = rows - 22;
    if (max_rows < 6) {
        max_rows = 6;
    }
    if (opts->limit > 0 && opts->limit < max_rows) {
        max_rows = opts->limit;
    }
    if (!alt_screen && opts->limit <= 0) {
        max_rows = 16;
    }
    if (scroll < 0) {
        scroll = 0;
    }
    if (scroll >= st->n_procs && st->n_procs > 0) {
        scroll = st->n_procs - 1;
    }
    int end = scroll + max_rows;
    if (end > st->n_procs) {
        end = st->n_procs;
    }

    int cmd_w = cols - 62;
    if (cmd_w < 12) {
        cmd_w = 12;
    }
    if (cmd_w > 88) {
        cmd_w = 88;
    }

    for (int i = scroll; i < end; i++) {
        const hw_proc_t *p = &st->procs[i];
        char mem_s[16];
        format_bytes(p->rss_bytes, mem_s, sizeof(mem_s));
        char cmd_trunc[96];
        copy_str(cmd_trunc, (size_t)cmd_w + 1 < sizeof(cmd_trunc) ? (size_t)cmd_w + 1 : sizeof(cmd_trunc),
                 p->cmdline);

        if (p->highlight && !ascii) {
            sb_printf(sb, "%s \x1b[1;38;5;221m%7d %-16.16s %4d %-10.10s %8s %5.1f%% %s\x1b[0m\r\n",
                      vbar, p->pid, p->comm, p->threads, p->user, mem_s, p->cpu_pct, cmd_trunc);
        } else if (p->highlight && ascii) {
            sb_printf(sb, "%s*%7d %-16.16s %4d %-10.10s %8s %5.1f%% %s\r\n",
                      vbar, p->pid, p->comm, p->threads, p->user, mem_s, p->cpu_pct, cmd_trunc);
        } else {
            sb_printf(sb, "%s %7d %-16.16s %4d %-10.10s %8s %5.1f%% %s\r\n",
                      vbar, p->pid, p->comm, p->threads, p->user, mem_s, p->cpu_pct, cmd_trunc);
        }
    }
    panel_bottom(sb, cols, ascii, c_proc);

    sb_append(sb, "keys: [q/Esc] quit  [p] pause  [c] cpu  [m] mem  [i] pid  [r] rev  [+/-] rate  [j/k/Up/Down] scroll\r\n");
}

static void render_json(hw_strbuf_t *sb, const hw_top_state_t *st, const hw_top_opts_t *opts) {
    sb_append(sb, "{");

    /* cpu */
    sb_append(sb, "\"cpu\":{\"model\":");
    sb_json_str(sb, st->cpu.model);
    sb_printf(sb, ",\"total_pct\":%.2f,\"cores\":%d,\"core_pct\":[", st->cpu.total_pct, st->cpu.n_cores);
    for (int i = 0; i < st->cpu.n_cores; i++) {
        sb_printf(sb, "%s%.2f", i ? "," : "", st->cpu.core_pct[i]);
    }
    sb_printf(sb, "],\"temp_c\":%.2f,\"loadavg\":[%.2f,%.2f,%.2f],\"uptime_s\":%.2f},",
              st->cpu.temp_c, st->cpu.load1, st->cpu.load5, st->cpu.load15, st->cpu.uptime_s);

    /* mem & swap */
    sb_printf(sb,
              "\"mem\":{\"total_bytes\":%llu,\"used_bytes\":%llu,\"available_bytes\":%llu,"
              "\"cached_bytes\":%llu,\"free_bytes\":%llu},"
              "\"swap\":{\"total_bytes\":%llu,\"used_bytes\":%llu,\"free_bytes\":%llu},",
              (unsigned long long)st->mem.mem_total_kb * 1024ull,
              (unsigned long long)st->mem.mem_used_kb * 1024ull,
              (unsigned long long)st->mem.mem_avail_kb * 1024ull,
              (unsigned long long)(st->mem.cached_kb + st->mem.buffers_kb) * 1024ull,
              (unsigned long long)st->mem.mem_free_kb * 1024ull,
              (unsigned long long)st->mem.swap_total_kb * 1024ull,
              (unsigned long long)st->mem.swap_used_kb * 1024ull,
              (unsigned long long)st->mem.swap_free_kb * 1024ull);

    /* disks */
    sb_append(sb, "\"disks\":[");
    for (int i = 0; i < st->n_disks; i++) {
        const hw_disk_t *d = &st->disks[i];
        sb_printf(sb, "%s{\"mount\":", i ? "," : "");
        sb_json_str(sb, d->mount);
        sb_printf(sb, ",\"total_bytes\":%llu,\"used_bytes\":%llu,\"avail_bytes\":%llu}",
                  (unsigned long long)d->total_b,
                  (unsigned long long)d->used_b,
                  (unsigned long long)d->avail_b);
    }
    sb_append(sb, "],");

    /* net */
    sb_append(sb, "\"net\":[");
    for (int i = 0; i < st->n_nics; i++) {
        const hw_nic_t *n = &st->nics[i];
        sb_printf(sb, "%s{\"name\":", i ? "," : "");
        sb_json_str(sb, n->name);
        sb_printf(sb, ",\"rx_bytes\":%llu,\"tx_bytes\":%llu,\"rx_bps\":%.2f,\"tx_bps\":%.2f}",
                  (unsigned long long)n->rx_bytes,
                  (unsigned long long)n->tx_bytes,
                  n->rx_bps, n->tx_bps);
    }
    sb_append(sb, "],");

    /* containers */
    sb_append(sb, "\"containers\":[");
    for (int i = 0; i < st->n_containers; i++) {
        const hw_container_t *c = &st->containers[i];
        sb_printf(sb, "%s{\"name\":", i ? "," : "");
        sb_json_str(sb, c->name);
        sb_append(sb, ",\"state\":");
        sb_json_str(sb, c->state);
        sb_append(sb, ",\"ip\":");
        sb_json_str(sb, c->ip);
        sb_append(sb, "}");
    }
    sb_append(sb, "],");

    /* lobbies */
    sb_append(sb, "\"lobbies\":[");
    for (int i = 0; i < st->n_lobbies; i++) {
        const hw_lobby_t *l = &st->lobbies[i];
        sb_printf(sb, "%s{\"source\":", i ? "," : "");
        sb_json_str(sb, l->source);
        sb_append(sb, ",\"id\":");
        sb_json_str(sb, l->id);
        sb_append(sb, ",\"status\":");
        sb_json_str(sb, l->status);
        sb_printf(sb, ",\"players\":%d}", l->players);
    }
    sb_append(sb, "],");

    /* procs */
    int max_p = st->n_procs;
    if (opts->limit > 0 && opts->limit < max_p) {
        max_p = opts->limit;
    }
    sb_append(sb, "\"procs\":[");
    for (int i = 0; i < max_p; i++) {
        const hw_proc_t *p = &st->procs[i];
        sb_printf(sb, "%s{\"pid\":%d,\"program\":", i ? "," : "", p->pid);
        sb_json_str(sb, p->comm);
        sb_append(sb, ",\"command\":");
        sb_json_str(sb, p->cmdline);
        sb_printf(sb, ",\"threads\":%d,\"user\":", p->threads);
        sb_json_str(sb, p->user);
        sb_printf(sb, ",\"mem_bytes\":%llu,\"cpu_pct\":%.2f,\"highlight\":%s}",
                  (unsigned long long)p->rss_bytes, p->cpu_pct,
                  p->highlight ? "true" : "false");
    }
    sb_append(sb, "]}\n");
}

static void get_term_size(int *cols, int *rows) {
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = (int)ws.ws_col;
        *rows = (int)ws.ws_row;
    } else {
        *cols = 100;
        *rows = 36;
    }
}

static void print_help(void) {
    fputs(
        "Usage: holywisp top [options]\n"
        "       holywisp live [options]\n"
        "\n"
        "Options:\n"
        "  --once             Collect two samples (120ms apart), print one frame, exit\n"
        "  --json             Emit JSON snapshot (cpu, mem, swap, disks, net, containers, lobbies, procs)\n"
        "  --interval <ms>    Refresh interval in ms (default 1000, range 250..5000)\n"
        "  --limit <n>        Maximum number of processes displayed\n"
        "  --sort <key>       Sort processes by cpu, mem, or pid (default cpu)\n"
        "  --all-nics         Include loopback interface (lo) in net panel\n"
        "  --ascii            Use plain ASCII box drawing and bars\n"
        "  --help, -h         Show this help text\n"
        "\n"
        "Interactive keys:\n"
        "  q / Esc            Quit\n"
        "  p                  Pause / resume sampling\n"
        "  c / m / i          Sort by CPU / Mem / PID\n"
        "  r                  Reverse sort order\n"
        "  + / -              Decrease / increase refresh interval\n"
        "  Up/Down or j/k     Scroll process list\n",
        stdout);
}

static int parse_opts(int argc, char **argv, hw_top_opts_t *opts, bool *show_help) {
    memset(opts, 0, sizeof(*opts));
    opts->interval_ms = HW_TOP_DEF_INTERVAL_MS;
    opts->sort = HW_SORT_CPU;

    const char *term = getenv("TERM");
    if (term && strcmp(term, "dumb") == 0) {
        opts->ascii = true;
    }

    *show_help = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            *show_help = true;
            return 0;
        } else if (strcmp(a, "--once") == 0) {
            opts->once = true;
        } else if (strcmp(a, "--json") == 0) {
            opts->json = true;
        } else if (strcmp(a, "--ascii") == 0) {
            opts->ascii = true;
        } else if (strcmp(a, "--all-nics") == 0) {
            opts->all_nics = true;
        } else if (strcmp(a, "--interval") == 0 && i + 1 < argc) {
            int ms = (int)strtol(argv[++i], NULL, 10);
            if (ms < HW_TOP_MIN_INTERVAL_MS) {
                ms = HW_TOP_MIN_INTERVAL_MS;
            }
            if (ms > HW_TOP_MAX_INTERVAL_MS) {
                ms = HW_TOP_MAX_INTERVAL_MS;
            }
            opts->interval_ms = ms;
        } else if (strcmp(a, "--limit") == 0 && i + 1 < argc) {
            int lim = (int)strtol(argv[++i], NULL, 10);
            opts->limit = lim > 0 ? lim : 0;
        } else if (strcmp(a, "--sort") == 0 && i + 1 < argc) {
            const char *s = argv[++i];
            if (strcasecmp(s, "cpu") == 0) {
                opts->sort = HW_SORT_CPU;
            } else if (strcasecmp(s, "mem") == 0) {
                opts->sort = HW_SORT_MEM;
            } else if (strcasecmp(s, "pid") == 0) {
                opts->sort = HW_SORT_PID;
            } else {
                fprintf(stderr, "holywisp top: invalid --sort value '%s' (use cpu|mem|pid)\n", s);
                return 1;
            }
        } else {
            fprintf(stderr, "holywisp top: unknown option '%s' (try --help)\n", a);
            return 1;
        }
    }
    return 0;
}

static void handle_key(unsigned char ch, hw_top_opts_t *opts, int *scroll, bool *paused, int n_procs) {
    if (ch == 'q' || ch == 3) {
        g_stop = 1;
    } else if (ch == 'p') {
        *paused = !*paused;
    } else if (ch == 'c') {
        opts->sort = HW_SORT_CPU;
    } else if (ch == 'm') {
        opts->sort = HW_SORT_MEM;
    } else if (ch == 'i') {
        opts->sort = HW_SORT_PID;
    } else if (ch == 'r') {
        opts->reverse = !opts->reverse;
    } else if (ch == '+' || ch == '=') {
        opts->interval_ms -= 250;
        if (opts->interval_ms < HW_TOP_MIN_INTERVAL_MS) {
            opts->interval_ms = HW_TOP_MIN_INTERVAL_MS;
        }
    } else if (ch == '-' || ch == '_') {
        opts->interval_ms += 250;
        if (opts->interval_ms > HW_TOP_MAX_INTERVAL_MS) {
            opts->interval_ms = HW_TOP_MAX_INTERVAL_MS;
        }
    } else if (ch == 'j') {
        if (*scroll + 1 < n_procs) {
            (*scroll)++;
        }
    } else if (ch == 'k') {
        if (*scroll > 0) {
            (*scroll)--;
        }
    }
}

int hw_ops_top(int argc, char **argv) {
    hw_top_opts_t opts;
    bool show_help = false;
    if (parse_opts(argc, argv, &opts, &show_help) != 0) {
        return 1;
    }
    if (show_help) {
        print_help();
        return 0;
    }

    hw_top_state_t *st = calloc(1, sizeof(*st));
    if (!st) {
        fprintf(stderr, "holywisp top: out of memory\n");
        return 1;
    }

    if (opts.once || opts.json) {
        collect_sample(st, &opts, true, true);
        sleep_ms(120);
        collect_sample(st, &opts, false, false);

        hw_strbuf_t sb = {0};
        if (opts.json) {
            render_json(&sb, st, &opts);
        } else {
            int cols = 100, rows = 36;
            get_term_size(&cols, &rows);
            render_frame(&sb, st, &opts, cols, rows, 0, false, false);
        }
        if (sb.data && sb.len > 0) {
            (void)fwrite(sb.data, 1, sb.len, stdout);
            fflush(stdout);
        }
        free(sb.data);
        free(st);
        return 0;
    }

    g_stop = 0;
    g_winch = 0;
    hw_top_enter_term();

    int scroll = 0;
    bool paused = false;
    collect_sample(st, &opts, true, true);
    sleep_ms(120);
    collect_sample(st, &opts, false, false);

    hw_strbuf_t sb = {0};
    while (!g_stop) {
        int cols = 100, rows = 36;
        get_term_size(&cols, &rows);

        sb.len = 0;
        render_frame(&sb, st, &opts, cols, rows, scroll, paused, g_term_active != 0);
        if (sb.data && sb.len > 0) {
            ssize_t wr = write(STDOUT_FILENO, sb.data, sb.len);
            (void)wr;
        }

        uint64_t next_tick = mono_ms() + (uint64_t)opts.interval_ms;
        while (!g_stop && mono_ms() < next_tick) {
            if (g_winch) {
                g_winch = 0;
                break;
            }
            int rem = (int)(next_tick - mono_ms());
            if (rem > 100) {
                rem = 100;
            }
            struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
            int pr = poll(&pfd, 1, rem);
            if (pr > 0 && (pfd.revents & POLLIN)) {
                unsigned char buf[16];
                ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
                if (n <= 0) {
                    continue;
                }
                if (buf[0] == 0x1b) {
                    if (n == 1) {
                        g_stop = 1;
                        break;
                    }
                    if (n >= 3 && buf[1] == '[') {
                        if (buf[2] == 'A' && scroll > 0) {
                            scroll--;
                        } else if (buf[2] == 'B' && scroll + 1 < st->n_procs) {
                            scroll++;
                        }
                    }
                } else {
                    for (ssize_t i = 0; i < n; i++) {
                        handle_key(buf[i], &opts, &scroll, &paused, st->n_procs);
                    }
                }
                cmp_sort_mode = (int)opts.sort;
                cmp_sort_rev = opts.reverse;
                if (st->n_procs > 1) {
                    qsort(st->procs, (size_t)st->n_procs, sizeof(st->procs[0]), cmp_procs);
                }
                break;
            }
        }
        if (!paused && !g_stop) {
            collect_sample(st, &opts, false, false);
        }
    }

    hw_top_restore_term();
    free(sb.data);
    free(st);
    return 0;
}
