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
#define HW_TOP_MAX_HIST        512
#define HW_TOP_MAX_DISKS       8
#define HW_TOP_MAX_DISKSTATS   64
#define HW_TOP_MAX_NICS        32
#define HW_TOP_MAX_CONTAINERS  64
#define HW_TOP_MAX_LOBBIES     64
#define HW_TOP_MAX_PROCS       1024
#define HW_TOP_MAX_ROWS        (HW_TOP_MAX_PROCS + HW_TOP_MAX_CONTAINERS + HW_TOP_MAX_LOBBIES)
#define HW_TOP_UID_CACHE       128
#define HW_TOP_HTTP_BUF        16384
#define HW_TOP_HTTP_TIMEOUT_MS 80

#define HW_TOP_MIN_INTERVAL_MS 250
#define HW_TOP_MAX_INTERVAL_MS 5000
#define HW_TOP_DEF_INTERVAL_MS 1000

/* UTF-8 rounded box drawing and meter glyphs as plain ASCII hex escapes. */
#define BOX_TL_U  "\xe2\x95\xad" /* U+256D rounded top-left */
#define BOX_TR_U  "\xe2\x95\xae" /* U+256E rounded top-right */
#define BOX_BL_U  "\xe2\x95\xb0" /* U+2570 rounded bottom-left */
#define BOX_BR_U  "\xe2\x95\xaf" /* U+256F rounded bottom-right */
#define BOX_H_U   "\xe2\x94\x80" /* U+2500 horizontal */
#define BOX_V_U   "\xe2\x94\x82" /* U+2502 vertical */
#define BOX_T_DN  "\xe2\x94\xac" /* U+252C tee down */
#define BOX_T_UP  "\xe2\x94\xb4" /* U+2534 tee up */
#define BOX_T_LT  "\xe2\x94\x90" /* U+2510 top-right connector (btop pill left) */
#define BOX_T_RT  "\xe2\x94\x8c" /* U+250C top-left connector (btop pill right) */
#define BOX_B_LT  "\xe2\x94\x98" /* U+2518 bottom-right connector (btop pill left) */
#define BOX_B_RT  "\xe2\x94\x94" /* U+2514 bottom-left connector (btop pill right) */
#define BAR_ON_U  "\xe2\x96\x88" /* U+2588 full block */
#define BAR_MID_U "\xe2\x96\xaa" /* U+25AA small square */
#define BAR_OFF_U "\xe2\x96\x91" /* U+2591 light shade */
#define BAR_SEG_U "\xe2\x96\xa0" /* U+25A0 filled segment */
#define BAR_EMP_U "\xe2\x96\xa1" /* U+25A1 empty segment */
#define SCR_THM_U "\xe2\x96\x88" /* U+2588 scrollbar thumb */
#define ARR_UP_U  "\xe2\x86\x91" /* U+2191 up arrow */
#define ARR_DN_U  "\xe2\x86\x93" /* U+2193 down arrow */
#define TRI_UP_U  "\xe2\x96\xb2" /* U+25B2 up triangle */
#define TRI_DN_U  "\xe2\x96\xbc" /* U+25BC down triangle */

/* FRVR truecolor ANSI palette for btop-style layout. */
#define COL_RST      "\x1b[0m"
#define COL_CPU_BRD  "\x1b[38;2;0;190;255m"   /* FRVR electric cyan border */
#define COL_MEM_BRD  "\x1b[38;2;185;65;255m"  /* FRVR violet border */
#define COL_NET_BRD  "\x1b[38;2;255;30;140m"  /* FRVR hot pink border */
#define COL_HW_BRD   "\x1b[38;2;255;195;0m"   /* FRVR gold border */
#define COL_TITLE    "\x1b[1;38;2;215;235;255m"
#define COL_LABEL    "\x1b[1;38;2;0;190;255m"
#define COL_SUB      "\x1b[38;2;148;163;184m"
#define COL_TEXT     "\x1b[38;2;226;232;240m"
#define COL_MUTED    "\x1b[38;2;92;104;128m"
#define COL_KEY      "\x1b[1;38;2;255;215;64m" /* bright hotkey accent */
#define COL_SEL      "\x1b[48;2;38;28;64m\x1b[1;38;2;255;255;255m"
#define COL_OK       "\x1b[38;2;0;230;145m"   /* FRVR emerald */
#define COL_WARN     "\x1b[38;2;255;195;0m"   /* FRVR gold */
#define COL_CRIT     "\x1b[38;2;255;75;110m"  /* FRVR crimson */
#define COL_RX       "\x1b[38;2;0;190;255m"   /* FRVR cyan download */
#define COL_TX       "\x1b[38;2;255;30;140m"  /* FRVR hot pink upload */
#define COL_MEM_BAR  "\x1b[38;2;185;65;255m"  /* FRVR violet mem accent */

typedef enum {
    HW_SORT_CPU = 0,
    HW_SORT_MEM = 1,
    HW_SORT_PID = 2,
} hw_sort_mode_t;

typedef enum {
    HW_ITEM_PROC = 0,
    HW_ITEM_CONTAINER = 1,
    HW_ITEM_LOBBY = 2,
} hw_item_kind_t;

typedef struct {
    bool once;
    bool json;
    bool ascii;
    bool all_nics;
    bool all_procs;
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
    double core_temp_c[HW_TOP_MAX_CORES];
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
    double rx_bps;
    double tx_bps;
    bool has_rates;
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
    char cmdline[256];
    int threads;
    uid_t uid;
    char user[32];
    uint64_t rss_bytes;
    uint64_t cpu_ticks;
    double cpu_pct;
    bool managed;
} hw_proc_t;

typedef struct {
    hw_item_kind_t kind;
    int idx;
} hw_row_ref_t;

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
    double rx_hist[HW_TOP_MAX_HIST];
    double tx_hist[HW_TOP_MAX_HIST];
    int net_hist_len;
    int net_hist_pos;
    double net_peak_bps;
    hw_wisp_state_t wisp;
    hw_container_t containers[HW_TOP_MAX_CONTAINERS];
    int n_containers;
    hw_lobby_t lobbies[HW_TOP_MAX_LOBBIES];
    int n_lobbies;
    bool lobby_ep_ok[2];
    hw_proc_t procs[HW_TOP_MAX_PROCS];
    int n_procs;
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

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int vis;
} hw_line_t;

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
    if (total_delta == 0 || idle_delta >= total_delta) {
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
    size_t ncap = sb->cap ? sb->cap * 2 : 32768;
    while (ncap < sb->len + add + 1) {
        ncap *= 2;
    }
    if (ncap > 8 * 1024 * 1024) {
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

static void sb_append_n(hw_strbuf_t *sb, const char *s, size_t n) {
    if (!sb_reserve(sb, n)) {
        return;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(hw_strbuf_t *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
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

static size_t top_fmt_u64(uint64_t val, char out[21]) {
    char rev[20];
    size_t n = 0;
    do {
        rev[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    } while (val > 0);
    for (size_t i = 0; i < n; i++) {
        out[i] = rev[n - 1 - i];
    }
    out[n] = '\0';
    return n;
}

static uint64_t top_parse_u64(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    uint64_t v = 0;
    while ((unsigned)(*p - '0') <= 9u) {
        v = v * 10u + (uint64_t)(*p - '0');
        p++;
    }
    *pp = p;
    return v;
}

static int64_t top_parse_i64(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    int neg = 0;
    if (*p == '-') {
        neg = 1;
        p++;
    }
    uint64_t v = 0;
    while ((unsigned)(*p - '0') <= 9u) {
        v = v * 10u + (uint64_t)(*p - '0');
        p++;
    }
    *pp = p;
    return neg ? -(int64_t)v : (int64_t)v;
}

static const char *top_next_field(const char *p) {
    while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
        p++;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static const char TOP_HEX_LOWER[] = "0123456789abcdef";

static void sb_json_str(hw_strbuf_t *sb, const char *s) {
    sb_append_n(sb, "\"", 1);
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        const unsigned char *run = p;
        while (*p >= 0x20 && *p != '"' && *p != '\\') {
            p++;
        }
        if (p > run) {
            sb_append_n(sb, (const char *)run, (size_t)(p - run));
        }
        if (!*p) {
            break;
        }
        unsigned char c = *p++;
        switch (c) {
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
        default: {
            char esc[6] = {'\\', 'u', '0', '0', TOP_HEX_LOWER[(c >> 4) & 0xf], TOP_HEX_LOWER[c & 0xf]};
            sb_append_n(sb, esc, sizeof(esc));
            break;
        }
        }
    }
    sb_append_n(sb, "\"", 1);
}

/* Visible-column aware line builder for exact side-by-side panel alignment. */
static bool ln_reserve(hw_line_t *ln, size_t add) {
    if (ln->len + add + 1 <= ln->cap) {
        return true;
    }
    size_t ncap = ln->cap ? ln->cap * 2 : 1024;
    while (ncap < ln->len + add + 1) {
        ncap *= 2;
    }
    if (ncap > 65536) {
        return false;
    }
    char *nd = realloc(ln->data, ncap);
    if (!nd) {
        return false;
    }
    ln->data = nd;
    ln->cap = ncap;
    return true;
}

static void ln_reset(hw_line_t *ln) {
    ln->len = 0;
    ln->vis = 0;
    if (ln->data) {
        ln->data[0] = '\0';
    }
}

static void ln_free(hw_line_t *ln) {
    free(ln->data);
    ln->data = NULL;
    ln->len = 0;
    ln->cap = 0;
    ln->vis = 0;
}

static void ln_raw(hw_line_t *ln, const char *s) {
    size_t n = strlen(s);
    if (!ln_reserve(ln, n)) {
        return;
    }
    memcpy(ln->data + ln->len, s, n);
    ln->len += n;
    ln->data[ln->len] = '\0';
}

static void ln_glyph(hw_line_t *ln, const char *s, int vis_w) {
    size_t n = strlen(s);
    if (!ln_reserve(ln, n)) {
        return;
    }
    memcpy(ln->data + ln->len, s, n);
    ln->len += n;
    ln->data[ln->len] = '\0';
    ln->vis += vis_w;
}

static void ln_ascii_clip(hw_line_t *ln, const char *s, int max_vis) {
    if (max_vis <= 0 || !s) {
        return;
    }
    size_t n = strlen(s);
    if (n > (size_t)max_vis) {
        n = (size_t)max_vis;
    }
    if (!ln_reserve(ln, n)) {
        return;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        ln->data[ln->len++] = (c >= 0x20 && c <= 0x7e) ? (char)c : ' ';
    }
    ln->data[ln->len] = '\0';
    ln->vis += (int)n;
}

static void ln_ascii(hw_line_t *ln, const char *s) {
    ln_ascii_clip(ln, s, (int)strlen(s));
}

static void ln_printf_clip(hw_line_t *ln, int max_vis, const char *fmt, ...) {
    if (max_vis <= 0) {
        return;
    }
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    if ((size_t)n >= sizeof(tmp)) {
        tmp[sizeof(tmp) - 1] = '\0';
    }
    ln_ascii_clip(ln, tmp, max_vis);
}

static void ln_pad(hw_line_t *ln, int target_vis) {
    int need = target_vis - ln->vis;
    if (need <= 0) {
        return;
    }
    if (!ln_reserve(ln, (size_t)need)) {
        return;
    }
    memset(ln->data + ln->len, ' ', (size_t)need);
    ln->len += (size_t)need;
    ln->data[ln->len] = '\0';
    ln->vis += need;
}

static void ln_repeat_h(hw_line_t *ln, int count, bool ascii) {
    for (int i = 0; i < count; i++) {
        ln_glyph(ln, ascii ? "-" : BOX_H_U, 1);
    }
}

static void ln_flush(hw_strbuf_t *sb, const hw_line_t *ln) {
    if (ln->data && ln->len > 0) {
        sb_append_n(sb, ln->data, ln->len);
    }
}

static const char *pct_color(double pct) {
    if (pct >= 85.0) {
        return COL_CRIT;
    }
    if (pct >= 60.0) {
        return COL_WARN;
    }
    return COL_OK;
}

static void ln_meter(hw_line_t *ln, double pct, int width, bool ascii, const char *fg) {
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
        ln_raw(ln, fg);
    }
    for (int i = 0; i < fill; i++) {
        ln_glyph(ln, ascii ? "#" : BAR_ON_U, 1);
    }
    if (!ascii) {
        ln_raw(ln, COL_MUTED);
    }
    for (int i = fill; i < width; i++) {
        ln_glyph(ln, ascii ? "." : BAR_OFF_U, 1);
    }
    if (!ascii) {
        ln_raw(ln, COL_RST);
    }
}

static void ln_braille_cp(hw_line_t *ln, unsigned int mask) {
    unsigned int cp = 0x2800u | (mask & 0xffu);
    char utf8[4];
    utf8[0] = (char)(0xe0u | ((cp >> 12) & 0x0fu));
    utf8[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
    utf8[2] = (char)(0x80u | (cp & 0x3fu));
    utf8[3] = '\0';
    ln_glyph(ln, utf8, 1);
}

static void ln_btop_pill(hw_line_t *ln, bool ascii, const char *brd_col,
                         const char *text, bool top) {
    if (!text || !text[0]) return;
    if (!ascii) ln_raw(ln, brd_col);
    ln_glyph(ln, ascii ? "[" : (top ? BOX_T_LT : BOX_B_LT), 1);
    if (!ascii) {
        if (text[0] >= '1' && text[0] <= '9' && text[1] == ' ') {
            /* Highlight panel hotkey digit (1..4) in bright bold accent. */
            ln_raw(ln, "\x1b[1m");
            ln_raw(ln, brd_col);
            ln_ascii_clip(ln, text, 1);
            ln_raw(ln, COL_RST);
            ln_raw(ln, COL_TITLE);
            ln_ascii_clip(ln, text + 1, (int)strlen(text + 1));
        } else {
            ln_raw(ln, COL_TITLE);
            ln_ascii_clip(ln, text, (int)strlen(text));
        }
        ln_raw(ln, COL_RST);
        ln_raw(ln, brd_col);
    } else {
        ln_ascii_clip(ln, text, (int)strlen(text));
    }
    ln_glyph(ln, ascii ? "]" : (top ? BOX_T_RT : BOX_B_RT), 1);
}

static void ln_panel_top(hw_line_t *ln, int width, bool ascii, const char *brd_col,
                         const char *title, const char *right_tag) {
    if (width < 4) {
        ln_pad(ln, ln->vis + width);
        return;
    }
    int x0 = ln->vis;
    if (!ascii) ln_raw(ln, brd_col);
    ln_glyph(ln, ascii ? "+" : BOX_TL_U, 1);
    ln_glyph(ln, ascii ? "-" : BOX_H_U, 1);

    int max_t = width - 6;
    int tlen = title ? (int)strlen(title) : 0;
    if (tlen > max_t && max_t > 0) tlen = max_t;
    if (tlen > 0) {
        char tbuf[96];
        if (tlen >= (int)sizeof(tbuf)) tlen = (int)sizeof(tbuf) - 1;
        memcpy(tbuf, title, (size_t)tlen);
        tbuf[tlen] = '\0';
        ln_btop_pill(ln, ascii, brd_col, tbuf, true);
    }

    int rlen = right_tag ? (int)strlen(right_tag) : 0;
    int avail = (x0 + width) - ln->vis - 2;
    if (rlen > 0 && rlen + 4 <= avail) {
        int mid = (x0 + width) - ln->vis - (rlen + 2) - 2;
        if (mid > 0) ln_repeat_h(ln, mid, ascii);
        ln_glyph(ln, ascii ? "[" : BOX_T_LT, 1);
        if (!ascii) ln_raw(ln, COL_SUB);
        ln_ascii_clip(ln, right_tag, rlen);
        if (!ascii) {
            ln_raw(ln, COL_RST);
            ln_raw(ln, brd_col);
        }
        ln_glyph(ln, ascii ? "]" : BOX_T_RT, 1);
    }

    int rem = (x0 + width - 1) - ln->vis;
    if (rem > 0) ln_repeat_h(ln, rem, ascii);
    ln_glyph(ln, ascii ? "+" : BOX_TR_U, 1);
    if (!ascii) ln_raw(ln, COL_RST);
}

static void ln_panel_top_cpu(hw_line_t *ln, int width, bool ascii, const char *brd_col,
                             const char *title, const char *center_tag, const char *right_tag) {
    if (width < 16) {
        ln_panel_top(ln, width, ascii, brd_col, title, right_tag);
        return;
    }
    if (!ascii) ln_raw(ln, brd_col);
    ln_glyph(ln, ascii ? "+" : BOX_TL_U, 1);
    ln_glyph(ln, ascii ? "-" : BOX_H_U, 1);
    if (title && title[0]) ln_btop_pill(ln, ascii, brd_col, title, true);

    int clen = center_tag ? (int)strlen(center_tag) : 0;
    int rlen = right_tag ? (int)strlen(right_tag) : 0;
    int r_start = width - 2 - (rlen > 0 ? rlen + 2 : 0);
    if (clen > 0) {
        int c_start = (width - (clen + 2)) / 2;
        if (c_start > ln->vis + 1 && c_start + clen + 2 < r_start - 1) {
            ln_repeat_h(ln, c_start - ln->vis, ascii);
            ln_glyph(ln, ascii ? "[" : BOX_T_LT, 1);
            if (!ascii) ln_raw(ln, COL_TITLE);
            ln_ascii_clip(ln, center_tag, clen);
            if (!ascii) {
                ln_raw(ln, COL_RST);
                ln_raw(ln, brd_col);
            }
            ln_glyph(ln, ascii ? "]" : BOX_T_RT, 1);
        }
    }
    if (rlen > 0 && r_start > ln->vis + 1) {
        ln_repeat_h(ln, r_start - ln->vis, ascii);
        ln_glyph(ln, ascii ? "[" : BOX_T_LT, 1);
        if (!ascii) {
            if (rlen >= 5 && right_tag[0] == '-' && right_tag[1] == ' ' &&
                right_tag[rlen - 2] == ' ' && right_tag[rlen - 1] == '+') {
                ln_raw(ln, "\x1b[1m");
                ln_raw(ln, brd_col);
                ln_ascii_clip(ln, right_tag, 1);
                ln_raw(ln, COL_RST);
                ln_raw(ln, COL_SUB);
                ln_ascii_clip(ln, right_tag + 1, rlen - 2);
                ln_raw(ln, "\x1b[1m");
                ln_raw(ln, brd_col);
                ln_ascii_clip(ln, right_tag + rlen - 1, 1);
            } else {
                ln_raw(ln, COL_SUB);
                ln_ascii_clip(ln, right_tag, rlen);
            }
            ln_raw(ln, COL_RST);
            ln_raw(ln, brd_col);
        } else {
            ln_ascii_clip(ln, right_tag, rlen);
        }
        ln_glyph(ln, ascii ? "]" : BOX_T_RT, 1);
    }
    int rem = (width - 1) - ln->vis;
    if (rem > 0) ln_repeat_h(ln, rem, ascii);
    ln_glyph(ln, ascii ? "+" : BOX_TR_U, 1);
    if (!ascii) ln_raw(ln, COL_RST);
}

static void ln_panel_bot(hw_line_t *ln, int width, bool ascii, const char *brd_col,
                         const char *hint) {
    if (width < 4) {
        ln_pad(ln, ln->vis + width);
        return;
    }
    int x0 = ln->vis;
    if (!ascii) ln_raw(ln, brd_col);
    ln_glyph(ln, ascii ? "+" : BOX_BL_U, 1);

    int hlen = hint ? (int)strlen(hint) : 0;
    int max_h = width - 6;
    if (hlen > 0 && max_h >= 8) {
        if (hlen > max_h) hlen = max_h;
        int pad_l = (width - 2 - (hlen + 2)) / 2;
        if (pad_l < 1) pad_l = 1;
        ln_repeat_h(ln, pad_l, ascii);
        ln_glyph(ln, ascii ? "[" : BOX_B_LT, 1);
        if (!ascii) ln_raw(ln, COL_SUB);
        ln_ascii_clip(ln, hint, hlen);
        if (!ascii) {
            ln_raw(ln, COL_RST);
            ln_raw(ln, brd_col);
        }
        ln_glyph(ln, ascii ? "]" : BOX_B_RT, 1);
    }

    int rem = (x0 + width - 1) - ln->vis;
    if (rem > 0) ln_repeat_h(ln, rem, ascii);
    ln_glyph(ln, ascii ? "+" : BOX_BR_U, 1);
    if (!ascii) ln_raw(ln, COL_RST);
}

typedef struct {
    const char *text;
    bool is_key;
} hw_hint_seg_t;

static void ln_panel_bot_keys(hw_line_t *ln, int width, bool ascii, const char *brd_col,
                              const hw_hint_seg_t *segs, int n_segs) {
    if (width < 4) {
        ln_pad(ln, ln->vis + width);
        return;
    }
    int hlen = 0;
    for (int i = 0; i < n_segs; i++) {
        hlen += (int)strlen(segs[i].text);
    }
    int x0 = ln->vis;
    if (!ascii) ln_raw(ln, brd_col);
    ln_glyph(ln, ascii ? "+" : BOX_BL_U, 1);

    int max_h = width - 6;
    if (hlen > 0 && max_h >= 8) {
        int show = hlen > max_h ? max_h : hlen;
        int pad_l = (width - 2 - (show + 2)) / 2;
        if (pad_l < 1) pad_l = 1;
        ln_repeat_h(ln, pad_l, ascii);
        ln_glyph(ln, ascii ? "[" : BOX_B_LT, 1);
        int left = show;
        for (int i = 0; i < n_segs && left > 0; i++) {
            int slen = (int)strlen(segs[i].text);
            int take = slen > left ? left : slen;
            if (!ascii) {
                ln_raw(ln, segs[i].is_key ? COL_KEY : COL_SUB);
            }
            ln_ascii_clip(ln, segs[i].text, take);
            left -= take;
        }
        if (!ascii) {
            ln_raw(ln, COL_RST);
            ln_raw(ln, brd_col);
        }
        ln_glyph(ln, ascii ? "]" : BOX_B_RT, 1);
    }

    int rem = (x0 + width - 1) - ln->vis;
    if (rem > 0) ln_repeat_h(ln, rem, ascii);
    ln_glyph(ln, ascii ? "+" : BOX_BR_U, 1);
    if (!ascii) ln_raw(ln, COL_RST);
}

/* Segmented btop-style meter bar filling exact `width` cells. */
static void ln_seg_bar(hw_line_t *ln, double pct, int width, bool ascii, const char *fg) {
    if (width <= 0) return;
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    int filled = (int)(pct * (double)width / 100.0 + 0.5);
    if (pct > 0.0 && filled == 0) filled = 1;
    if (filled > width) filled = width;
    if (!ascii && fg) ln_raw(ln, fg);
    for (int i = 0; i < filled; i++) {
        ln_glyph(ln, ascii ? "#" : BAR_SEG_U, 1);
    }
    if (!ascii) ln_raw(ln, COL_MUTED);
    for (int i = filled; i < width; i++) {
        ln_glyph(ln, ascii ? "." : BAR_EMP_U, 1);
    }
    if (!ascii) ln_raw(ln, COL_RST);
}

static void ln_vbar(hw_line_t *ln, bool ascii, const char *brd_col) {
    if (!ascii) {
        ln_raw(ln, brd_col);
    }
    ln_glyph(ln, ascii ? "|" : BOX_V_U, 1);
    if (!ascii) {
        ln_raw(ln, COL_RST);
    }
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

static bool contains_ci_len(const char *hay, const char *needle, size_t nlen) {
    if (!hay || !needle || nlen == 0) {
        return false;
    }
    unsigned char c0 = (unsigned char)tolower((unsigned char)needle[0]);
    for (const char *p = hay; *p; p++) {
        if ((unsigned char)tolower((unsigned char)*p) == c0 && strncasecmp(p, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_managed_proc(const hw_top_state_t *st, const char *comm, const char *cmdline) {
    static const struct {
        const char *s;
        size_t len;
    } keys[] = {
        {"holywisp", 8}, {"deblox", 6}, {"krunk", 5}, {"edge-mail", 9}, {"holt", 4}, {"wispbaby", 8},
        {"systemd-nspawn", 14}, {"frvr", 4}, {"nginx", 5}, {"caddy", 5}, {"postgres", 8}, {"redis", 5},
        {"mullvad", 7}, {"warp-svc", 8}, {"signal-bridge", 13}, {"holywisp-armd", 13},
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        if (contains_ci_len(comm, keys[i].s, keys[i].len) ||
            contains_ci_len(cmdline, keys[i].s, keys[i].len)) {
            return true;
        }
    }
    for (int i = 0; i < st->n_lobbies; i++) {
        if (st->lobbies[i].id[0] != '\0' && strcmp(st->lobbies[i].id, "summary") != 0) {
            size_t idlen = strlen(st->lobbies[i].id);
            if (contains_ci_len(comm, st->lobbies[i].id, idlen) ||
                contains_ci_len(cmdline, st->lobbies[i].id, idlen)) {
                return true;
            }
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
    for (int i = 0; i < HW_TOP_MAX_CORES; i++) {
        cpu->core_temp_c[i] = -1.0;
    }

    DIR *d = opendir("/sys/class/hwmon");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strncmp(de->d_name, "hwmon", 5) != 0) {
                continue;
            }
            char npath[320];
            char hname[64] = {0};
            snprintf(npath, sizeof(npath), "/sys/class/hwmon/%s/name", de->d_name);
            (void)read_file_small(npath, hname, sizeof(hname));
            trim_ws(hname);
            bool is_cpu_hwmon = (strstr(hname, "coretemp") != NULL ||
                                 strstr(hname, "k10temp") != NULL ||
                                 strstr(hname, "zenpower") != NULL ||
                                 strstr(hname, "cpu_thermal") != NULL);
            for (int i = 1; i <= 32; i++) {
                char path[320];
                snprintf(path, sizeof(path), "/sys/class/hwmon/%s/temp%d_input", de->d_name, i);
                double t = read_temp_file(path);
                if (t <= 0.0 || t >= 150.0) {
                    continue;
                }
                if (is_cpu_hwmon && t > best) {
                    best = t;
                } else if (best < 0.0 && t > best) {
                    best = t;
                }
                char lpath[320];
                char label[64] = {0};
                snprintf(lpath, sizeof(lpath), "/sys/class/hwmon/%s/temp%d_label", de->d_name, i);
                if (read_file_small(lpath, label, sizeof(label)) > 0) {
                    int cidx = -1;
                    if (sscanf(label, "Core %d", &cidx) == 1 && cidx >= 0 && cidx < HW_TOP_MAX_CORES) {
                        cpu->core_temp_c[cidx] = t;
                    } else if (strstr(label, "Tctl") != NULL || strstr(label, "Package") != NULL) {
                        if (t > best) {
                            best = t;
                        }
                    }
                }
            }
        }
        closedir(d);
    }

    if (best < 0.0) {
        d = opendir("/sys/class/thermal");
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
    }
    cpu->temp_c = best;
}

static void sample_cpu(hw_cpu_state_t *cpu, bool is_first, uint64_t *total_delta_out) {
    sample_cpu_model(cpu);
    sample_cpu_temp(cpu);

    char stat_buf[32768];
    if (read_file_small("/proc/stat", stat_buf, sizeof(stat_buf)) > 0) {
        int core_idx = 0;
        const char *p = stat_buf;
        while (*p) {
            const char *nl = strchr(p, '\n');
            if (p[0] == 'c' && p[1] == 'p' && p[2] == 'u') {
                if (p[3] == ' ') {
                    const char *q = p + 4;
                    hw_cpu_raw_t r = {0};
                    r.user = top_parse_u64(&q);
                    r.nice = top_parse_u64(&q);
                    r.system = top_parse_u64(&q);
                    r.idle = top_parse_u64(&q);
                    r.iowait = top_parse_u64(&q);
                    r.irq = top_parse_u64(&q);
                    r.softirq = top_parse_u64(&q);
                    r.steal = top_parse_u64(&q);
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
                } else if ((unsigned)(p[3] - '0') <= 9u && core_idx < HW_TOP_MAX_CORES) {
                    const char *q = p + 3;
                    while ((unsigned)(*q - '0') <= 9u) {
                        q++;
                    }
                    if (*q == ' ') {
                        hw_cpu_raw_t r = {0};
                        r.user = top_parse_u64(&q);
                        r.nice = top_parse_u64(&q);
                        r.system = top_parse_u64(&q);
                        r.idle = top_parse_u64(&q);
                        r.iowait = top_parse_u64(&q);
                        r.irq = top_parse_u64(&q);
                        r.softirq = top_parse_u64(&q);
                        r.steal = top_parse_u64(&q);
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
            if (!nl) {
                break;
            }
            p = nl + 1;
        }
        cpu->n_cores = core_idx;
    }

    char buf[128];
    if (read_file_small("/proc/loadavg", buf, sizeof(buf)) > 0) {
        char *end = NULL;
        cpu->load1 = strtod(buf, &end);
        if (end) {
            cpu->load5 = strtod(end, &end);
        }
        if (end) {
            cpu->load15 = strtod(end, NULL);
        }
    }
    if (read_file_small("/proc/uptime", buf, sizeof(buf)) > 0) {
        cpu->uptime_s = strtod(buf, NULL);
    }
}

static void sample_mem(hw_mem_state_t *mem) {
    memset(mem, 0, sizeof(*mem));
    char buf[4096];
    if (read_file_small("/proc/meminfo", buf, sizeof(buf)) <= 0) {
        return;
    }
    const char *p = buf;
    while (*p) {
        const char *nl = strchr(p, '\n');
        const char *colon = strchr(p, ':');
        if (colon && (!nl || colon < nl)) {
            size_t klen = (size_t)(colon - p);
            const char *vp = colon + 1;
            switch (p[0]) {
            case 'M':
                if (klen == 8 && memcmp(p, "MemTotal", 8) == 0) {
                    mem->mem_total_kb = top_parse_u64(&vp);
                } else if (klen == 7 && memcmp(p, "MemFree", 7) == 0) {
                    mem->mem_free_kb = top_parse_u64(&vp);
                } else if (klen == 12 && memcmp(p, "MemAvailable", 12) == 0) {
                    mem->mem_avail_kb = top_parse_u64(&vp);
                }
                break;
            case 'B':
                if (klen == 7 && memcmp(p, "Buffers", 7) == 0) {
                    mem->buffers_kb = top_parse_u64(&vp);
                }
                break;
            case 'C':
                if (klen == 6 && memcmp(p, "Cached", 6) == 0) {
                    mem->cached_kb = top_parse_u64(&vp);
                }
                break;
            case 'S':
                if (klen == 12 && memcmp(p, "SReclaimable", 12) == 0) {
                    mem->sreclaim_kb = top_parse_u64(&vp);
                } else if (klen == 9 && memcmp(p, "SwapTotal", 9) == 0) {
                    mem->swap_total_kb = top_parse_u64(&vp);
                } else if (klen == 8 && memcmp(p, "SwapFree", 8) == 0) {
                    mem->swap_free_kb = top_parse_u64(&vp);
                }
                break;
            default:
                break;
            }
        }
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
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
    double sum_rx_bps = 0.0;
    double sum_tx_bps = 0.0;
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
        sum_rx_bps += nic->rx_bps;
        sum_tx_bps += nic->tx_bps;
    }
    fclose(fp);
    memcpy(st->nics, next, (size_t)n_next * sizeof(next[0]));
    st->n_nics = n_next;

    if (!is_first) {
        st->rx_hist[st->net_hist_pos] = sum_rx_bps;
        st->tx_hist[st->net_hist_pos] = sum_tx_bps;
        st->net_hist_pos = (st->net_hist_pos + 1) % HW_TOP_MAX_HIST;
        if (st->net_hist_len < HW_TOP_MAX_HIST) {
            st->net_hist_len++;
        }
        double peak = 1024.0;
        for (int i = 0; i < st->net_hist_len; i++) {
            if (st->rx_hist[i] > peak) {
                peak = st->rx_hist[i];
            }
            if (st->tx_hist[i] > peak) {
                peak = st->tx_hist[i];
            }
        }
        st->net_peak_bps = peak;
    }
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

static const char *json_find_key_val(const char *json, const char *key) {
    char pat[80];
    size_t klen = strlen(key);
    if (klen + 3 > sizeof(pat)) {
        return NULL;
    }
    pat[0] = '"';
    memcpy(pat + 1, key, klen);
    pat[1 + klen] = '"';
    pat[2 + klen] = '\0';
    const char *p = strstr(json, pat);
    if (!p) {
        return NULL;
    }
    p += klen + 2;
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) {
        p++;
    }
    return p;
}

static bool json_find_int(const char *json, const char *key, int *out) {
    const char *p = json_find_key_val(json, key);
    if (!p || (!isdigit((unsigned char)*p) && *p != '-')) {
        return false;
    }
    *out = (int)strtol(p, NULL, 10);
    return true;
}

static bool json_find_double(const char *json, const char *key, double *out) {
    const char *p = json_find_key_val(json, key);
    if (!p || (!isdigit((unsigned char)*p) && *p != '-')) {
        return false;
    }
    *out = strtod(p, NULL);
    return true;
}

static bool json_find_str(const char *json, const char *key, char *out, size_t cap) {
    const char *p = json_find_key_val(json, key);
    if (!p || *p != '"') {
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
    st->n_containers = 0;
    char *buf = malloc(HW_TOP_HTTP_BUF);
    if (buf) {
        if (read_file_small("/var/lib/frvr-containers/registry.json", buf, HW_TOP_HTTP_BUF) > 0) {
            parse_containers_json(st, buf);
        }
        free(buf);
    }

    /* Also discover live systemd-nspawn containers (e.g. on swerble without registry.json). */
    DIR *md = opendir("/run/systemd/machines");
    if (!md) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(md)) != NULL && st->n_containers < HW_TOP_MAX_CONTAINERS) {
        if (de->d_name[0] == '.' || strncmp(de->d_name, "unit:", 5) == 0) {
            continue;
        }
        int dup = 0;
        for (int i = 0; i < st->n_containers; i++) {
            if (strcmp(st->containers[i].name, de->d_name) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) {
            continue;
        }
        char mpath[320];
        snprintf(mpath, sizeof(mpath), "/run/systemd/machines/%s", de->d_name);
        char mbuf[1024];
        if (read_file_small(mpath, mbuf, sizeof(mbuf)) <= 0) {
            continue;
        }
        if (strstr(mbuf, "CLASS=container") == NULL) {
            continue;
        }
        hw_container_t c;
        memset(&c, 0, sizeof(c));
        copy_str(c.name, sizeof(c.name), de->d_name);
        copy_str(c.state, sizeof(c.state), "running");
        copy_str(c.ip, sizeof(c.ip), "nspawn");
        st->containers[st->n_containers++] = c;
    }
    closedir(md);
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
    uint16_t probe_ports[2] = {6001, 8088};
    uint16_t hit_port = 0;
    for (size_t pi = 0; pi < 2; pi++) {
        uint16_t port = probe_ports[pi];
        if (http_probe_get("127.0.0.1", port, "/stats", HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF) ||
            http_probe_get("127.0.0.1", port, "/_hw/stats", HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF) ||
            (port == 6001 &&
             http_probe_get("127.0.0.1", port, "/stats.json", HW_TOP_HTTP_TIMEOUT_MS, buf, HW_TOP_HTTP_BUF))) {
            hit_port = port;
            break;
        }
    }
    if (hit_port != 0) {
        st->wisp.online = true;
        snprintf(st->wisp.source, sizeof(st->wisp.source), "127.0.0.1:%u", (unsigned)hit_port);
        (void)json_find_int(buf, "workers", &st->wisp.workers);
        const char *cp = strstr(buf, "\"connections\"");
        if (!cp || !json_find_int(cp, "active", &st->wisp.connections)) {
            if (!json_find_int(buf, "connections", &st->wisp.connections)) {
                (void)json_find_int(buf, "active_connections", &st->wisp.connections);
            }
        }
        const char *sp = strstr(buf, "\"streams\"");
        if (!sp || !json_find_int(sp, "active", &st->wisp.streams)) {
            if (!json_find_int(buf, "streams", &st->wisp.streams)) {
                (void)json_find_int(buf, "active_streams", &st->wisp.streams);
            }
        }
        bool hr = json_find_double(buf, "rx_bps", &st->wisp.rx_bps);
        bool ht = json_find_double(buf, "tx_bps", &st->wisp.tx_bps);
        st->wisp.has_rates = hr || ht;
        copy_str(st->wisp.note, sizeof(st->wisp.note), "online");
    } else {
        st->wisp.online = false;
        copy_str(st->wisp.source, sizeof(st->wisp.source), "127.0.0.1:6001");
        copy_str(st->wisp.note, sizeof(st->wisp.note), "offline");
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
        char ubuf[21];
        (void)top_fmt_u64((uint64_t)uid, ubuf);
        copy_str(name, sizeof(name), ubuf);
    }
    size_t slot = (size_t)uid % HW_TOP_UID_CACHE;
    st->uid_cache[slot].uid = uid;
    st->uid_cache[slot].valid = true;
    copy_str(st->uid_cache[slot].name, sizeof(st->uid_cache[slot].name), name);
    copy_str(out, cap, name);
}

static void build_proc_path(char out[64], const char *pid_str, size_t plen, const char *suf, size_t slen) {
    memcpy(out, "/proc/", 6);
    memcpy(out + 6, pid_str, plen);
    memcpy(out + 6 + plen, suf, slen + 1);
}

static bool read_proc_entry(hw_top_state_t *st, int pid, const char *pid_str, size_t pid_len,
                            long page_sz, hw_proc_t *out) {
    char path[64];
    char buf[1024];
    memset(out, 0, sizeof(*out));
    out->pid = pid;

    build_proc_path(path, pid_str, pid_len, "/stat", 5);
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

    // Direct field scan after ") ": field 3=state, 14=utime, 15=stime, 20=num_threads, 24=rss.
    if (rp[1] == ' ' && rp[2] != '\0') {
        const char *q = rp + 2;
        uint64_t utime = 0, stime = 0;
        int64_t num_threads = 1, rss_pages = 0;
        for (int f = 3; f <= 24 && *q; f++) {
            if (f == 14) {
                utime = top_parse_u64(&q);
            } else if (f == 15) {
                stime = top_parse_u64(&q);
            } else if (f == 20) {
                num_threads = top_parse_i64(&q);
            } else if (f == 24) {
                rss_pages = top_parse_i64(&q);
                out->cpu_ticks = utime + stime;
                out->threads = num_threads > 0 ? (int)num_threads : 1;
                out->rss_bytes = rss_pages > 0 ? (uint64_t)rss_pages * (uint64_t)page_sz : 0;
                break;
            }
            q = top_next_field(q);
        }
    }

    build_proc_path(path, pid_str, pid_len, "/status", 7);
    if (read_file_small(path, buf, sizeof(buf)) > 0) {
        const char *up = strstr(buf, "\nUid:");
        if (up) {
            up += 5;
        } else if (strncmp(buf, "Uid:", 4) == 0) {
            up = buf + 4;
        }
        if (up) {
            out->uid = (uid_t)top_parse_u64(&up);
        }
    }
    lookup_user(st, out->uid, out->user, sizeof(out->user));

    build_proc_path(path, pid_str, pid_len, "/cmdline", 8);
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
        size_t l = strlen(out->comm);
        if (l + 2 >= sizeof(out->cmdline)) {
            l = sizeof(out->cmdline) - 3;
        }
        out->cmdline[0] = '[';
        memcpy(out->cmdline + 1, out->comm, l);
        out->cmdline[1 + l] = ']';
        out->cmdline[2 + l] = '\0';
    }
    out->managed = is_managed_proc(st, out->comm, out->cmdline);
    return true;
}

#define HW_TOP_PID_MAP_SIZE 2048u

typedef struct {
    int pid;
    uint64_t ticks;
} hw_pid_tick_ent_t;

static uint64_t prev_map_get(const hw_pid_tick_ent_t map[HW_TOP_PID_MAP_SIZE], int pid) {
    uint32_t h = (uint32_t)pid * 2654435761u;
    size_t idx = h & (HW_TOP_PID_MAP_SIZE - 1u);
    for (size_t probe = 0; probe < HW_TOP_PID_MAP_SIZE; probe++) {
        int k = map[idx].pid;
        if (k == pid) {
            return map[idx].ticks;
        }
        if (k == 0) {
            return UINT64_MAX;
        }
        idx = (idx + 1u) & (HW_TOP_PID_MAP_SIZE - 1u);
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
    // O(N) hash map of previous PID -> cpu_ticks (replaces O(N^2) linear scan per tick).
    hw_pid_tick_ent_t *prev_map = NULL;
    if (!is_first && cpu_total_delta > 0 && st->n_procs > 0) {
        prev_map = calloc(HW_TOP_PID_MAP_SIZE, sizeof(*prev_map));
        if (prev_map) {
            for (int i = 0; i < st->n_procs; i++) {
                int k = st->procs[i].pid;
                if (k <= 0) {
                    continue;
                }
                uint32_t h = (uint32_t)k * 2654435761u;
                size_t idx = h & (HW_TOP_PID_MAP_SIZE - 1u);
                while (prev_map[idx].pid != 0) {
                    idx = (idx + 1u) & (HW_TOP_PID_MAP_SIZE - 1u);
                }
                prev_map[idx].pid = k;
                prev_map[idx].ticks = st->procs[i].cpu_ticks;
            }
        }
    }

    int n_next = 0;
    int hw_proc_count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n_next < HW_TOP_MAX_PROCS) {
        if ((unsigned)(de->d_name[0] - '0') > 9u) {
            continue;
        }
        size_t plen = strlen(de->d_name);
        if (plen == 0 || plen > 16) {
            continue;
        }
        int pid = 0;
        bool all_dig = true;
        for (size_t i = 0; i < plen; i++) {
            unsigned dig = (unsigned)(de->d_name[i] - '0');
            if (dig > 9u) {
                all_dig = false;
                break;
            }
            pid = pid * 10 + (int)dig;
        }
        if (!all_dig || pid <= 0) {
            continue;
        }
        hw_proc_t *p = &next[n_next];
        if (!read_proc_entry(st, pid, de->d_name, plen, page_sz, p)) {
            continue;
        }
        if (prev_map) {
            uint64_t prev = prev_map_get(prev_map, pid);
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
    free(prev_map);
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

static int build_visible_rows(const hw_top_state_t *st, const hw_top_opts_t *opts, hw_row_ref_t *rows) {
    int n = 0;
    if (!opts->all_procs) {
        for (int i = 0; i < st->n_containers && n < HW_TOP_MAX_ROWS; i++) {
            rows[n].kind = HW_ITEM_CONTAINER;
            rows[n].idx = i;
            n++;
        }
        for (int i = 0; i < st->n_lobbies && n < HW_TOP_MAX_ROWS; i++) {
            rows[n].kind = HW_ITEM_LOBBY;
            rows[n].idx = i;
            n++;
        }
        for (int i = 0; i < st->n_procs && n < HW_TOP_MAX_ROWS; i++) {
            if (st->procs[i].managed) {
                rows[n].kind = HW_ITEM_PROC;
                rows[n].idx = i;
                n++;
            }
        }
    } else {
        for (int i = 0; i < st->n_procs && n < HW_TOP_MAX_ROWS; i++) {
            rows[n].kind = HW_ITEM_PROC;
            rows[n].idx = i;
            n++;
        }
    }
    return n;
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

static double hist_at(const double *hist, int hist_len, int hist_pos, int samples_ago) {
    if (samples_ago < 0 || samples_ago >= hist_len || hist_len <= 0) {
        return 0.0;
    }
    int idx = (hist_pos - 1 - samples_ago + HW_TOP_MAX_HIST * 2) % HW_TOP_MAX_HIST;
    return hist[idx];
}

static size_t fmt_u8_dec(char *dst, int v) {
    unsigned u = (unsigned)v;
    if (u >= 100u) {
        dst[0] = (char)('0' + (u / 100u));
        u %= 100u;
        dst[1] = (char)('0' + (u / 10u));
        dst[2] = (char)('0' + (u % 10u));
        return 3u;
    }
    if (u >= 10u) {
        dst[0] = (char)('0' + (u / 10u));
        dst[1] = (char)('0' + (u % 10u));
        return 2u;
    }
    dst[0] = (char)('0' + u);
    return 1u;
}

/* btop-style truecolor vertical RGB gradient helper for smooth braille graphs. */
static void ln_fg_rgb(hw_line_t *ln, int r, int g, int b) {
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    if (!ln_reserve(ln, 20u)) {
        return;
    }
    char *dst = ln->data + ln->len;
    memcpy(dst, "\x1b[38;2;", 7u);
    size_t pos = 7u;
    pos += fmt_u8_dec(dst + pos, r);
    dst[pos++] = ';';
    pos += fmt_u8_dec(dst + pos, g);
    dst[pos++] = ';';
    pos += fmt_u8_dec(dst + pos, b);
    dst[pos++] = 'm';
    dst[pos] = '\0';
    ln->len += pos;
}

static void ln_braille_grad_rgb(hw_line_t *ln, double frac, bool net_up, bool net_down) {
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    if (net_up) {
        /* FRVR electric cyan -> violet gradient for RX graph. */
        int r = (int)(0.0 + frac * 185.0);
        int g = (int)(190.0 - frac * 125.0);
        int b = 255;
        ln_fg_rgb(ln, r, g, b);
    } else if (net_down) {
        /* FRVR hot pink -> gold gradient for TX graph. */
        int r = 255;
        int g = (int)(30.0 + frac * 165.0);
        int b = (int)(140.0 - frac * 140.0);
        ln_fg_rgb(ln, r, g, b);
    } else {
        /* FRVR cyan -> violet -> hot pink vertical gradient for CPU graph. */
        if (frac < 0.5) {
            double t = frac * 2.0;
            ln_fg_rgb(ln, (int)(0.0 + t * 185.0), (int)(190.0 - t * 125.0), 255);
        } else {
            double t = (frac - 0.5) * 2.0;
            ln_fg_rgb(ln, (int)(185.0 + t * 70.0), (int)(65.0 - t * 35.0), (int)(255.0 - t * 115.0));
        }
    }
}

/* Fill braille cells for a vertical bar graph of height graph_h rows (top row = 0). */
static void ln_braille_hist_row(hw_line_t *ln, const double *hist, int hist_len, int hist_pos,
                                double scale_max, int width, int row, int graph_h,
                                bool ascii, const char *fg) {
    if (width <= 0 || graph_h <= 0 || scale_max <= 0.0) {
        ln_pad(ln, ln->vis + (width > 0 ? width : 0));
        return;
    }
    static const unsigned int left_dots[4] = {0x40u, 0x04u, 0x02u, 0x01u};
    static const unsigned int right_dots[4] = {0x80u, 0x20u, 0x10u, 0x08u};
    int row_from_bot = (graph_h - 1) - row;
    int total_dots = graph_h * 4;
    bool is_net = (fg && strcmp(fg, COL_RX) == 0);
    double row_frac = graph_h > 1 ? (double)row_from_bot / (double)(graph_h - 1) : 0.25;

    if (!ascii) {
        ln_braille_grad_rgb(ln, row_frac, is_net, false);
    }
    for (int col = 0; col < width; col++) {
        int col_from_right = (width - 1) - col;
        double vl = hist_at(hist, hist_len, hist_pos, col_from_right * 2 + 1);
        double vr = hist_at(hist, hist_len, hist_pos, col_from_right * 2);
        int dl = (int)(vl * (double)total_dots / scale_max + 0.5);
        int dr = (int)(vr * (double)total_dots / scale_max + 0.5);
        if (vl > 0.0 && dl == 0) dl = 1;
        if (vr > 0.0 && dr == 0) dr = 1;
        if (dl < 0) dl = 0;
        if (dl > total_dots) dl = total_dots;
        if (dr < 0) dr = 0;
        if (dr > total_dots) dr = total_dots;

        int fl = dl - row_from_bot * 4;
        int fr = dr - row_from_bot * 4;
        if (fl < 0) fl = 0;
        if (fl > 4) fl = 4;
        if (fr < 0) fr = 0;
        if (fr > 4) fr = 4;

        if (ascii) {
            int fm = fl > fr ? fl : fr;
            char ch = ' ';
            if (fm >= 4) ch = '#';
            else if (fm == 3) ch = '=';
            else if (fm == 2) ch = '-';
            else if (fm == 1) ch = '.';
            char s[2] = {ch, '\0'};
            ln_glyph(ln, s, 1);
        } else {
            unsigned int mask = 0;
            for (int d = 0; d < fl; d++) {
                mask |= left_dots[d];
            }
            for (int d = 0; d < fr; d++) {
                mask |= right_dots[d];
            }
            if (mask == 0) {
                ln_glyph(ln, " ", 1);
            } else {
                ln_braille_cp(ln, mask);
            }
        }
    }
    if (!ascii) {
        ln_raw(ln, COL_RST);
    }
}

/* Inverted (downward) braille graph for TX below the net midline. */
static void ln_braille_hist_row_down(hw_line_t *ln, const double *hist, int hist_len, int hist_pos,
                                     double scale_max, int width, int row, int graph_h,
                                     bool ascii, const char *fg) {
    (void)fg;
    if (width <= 0 || graph_h <= 0 || scale_max <= 0.0) {
        ln_pad(ln, ln->vis + (width > 0 ? width : 0));
        return;
    }
    static const unsigned int left_dots[4] = {0x01u, 0x02u, 0x04u, 0x40u};
    static const unsigned int right_dots[4] = {0x08u, 0x10u, 0x20u, 0x80u};
    int total_dots = graph_h * 4;
    double row_frac = graph_h > 1 ? (double)row / (double)(graph_h - 1) : 0.25;

    if (!ascii) {
        ln_braille_grad_rgb(ln, row_frac, false, true);
    }
    for (int col = 0; col < width; col++) {
        int col_from_right = (width - 1) - col;
        double vl = hist_at(hist, hist_len, hist_pos, col_from_right * 2 + 1);
        double vr = hist_at(hist, hist_len, hist_pos, col_from_right * 2);
        int dl = (int)(vl * (double)total_dots / scale_max + 0.5);
        int dr = (int)(vr * (double)total_dots / scale_max + 0.5);
        if (vl > 0.0 && dl == 0) dl = 1;
        if (vr > 0.0 && dr == 0) dr = 1;
        if (dl < 0) dl = 0;
        if (dl > total_dots) dl = total_dots;
        if (dr < 0) dr = 0;
        if (dr > total_dots) dr = total_dots;

        int fl = dl - row * 4;
        int fr = dr - row * 4;
        if (fl < 0) fl = 0;
        if (fl > 4) fl = 4;
        if (fr < 0) fr = 0;
        if (fr > 4) fr = 4;

        if (ascii) {
            int fm = fl > fr ? fl : fr;
            char ch = ' ';
            if (fm >= 4) ch = '#';
            else if (fm == 3) ch = '=';
            else if (fm == 2) ch = '-';
            else if (fm == 1) ch = '.';
            char s[2] = {ch, '\0'};
            ln_glyph(ln, s, 1);
        } else {
            unsigned int mask = 0;
            for (int d = 0; d < fl; d++) {
                mask |= left_dots[d];
            }
            for (int d = 0; d < fr; d++) {
                mask |= right_dots[d];
            }
            if (mask == 0) {
                ln_glyph(ln, " ", 1);
            } else {
                ln_braille_cp(ln, mask);
            }
        }
    }
    if (!ascii) {
        ln_raw(ln, COL_RST);
    }
}

static void render_cpu_panel(hw_strbuf_t *sb, const hw_top_state_t *st, int cols, int cpu_h,
                             bool ascii, bool paused, int interval_ms, const char *clock_str) {
    hw_line_t ln = {0};
    int inner_h = cpu_h - 2;
    int inner_w = cols - 2;
    int sub_w = inner_w * 46 / 100;
    if (sub_w < 38) sub_w = 38;
    if (sub_w > 96) sub_w = 96;
    if (sub_w > inner_w - 18) sub_w = inner_w - 18;
    if (sub_w < 28) sub_w = 28;
    int left_w = inner_w - sub_w - 1;
    if (left_w < 10) left_w = 10;

    char up_str[48];
    format_uptime(st->cpu.uptime_s, up_str, sizeof(up_str));

    char rtag[32];
    if (paused) {
        snprintf(rtag, sizeof(rtag), "PAUSED");
    } else {
        snprintf(rtag, sizeof(rtag), "- %dms +", interval_ms);
    }
    ln_panel_top_cpu(&ln, cols, ascii, COL_CPU_BRD, "1 cpu", clock_str, rtag);
    ln_flush(sb, &ln);
    sb_append(sb, "\r\n");

    int graph_h = inner_h - 1;
    if (graph_h < 2) graph_h = 2;
    int mid_row = graph_h / 2;

    /* Framed inner sub-box spans rows 0..inner_h-1 on the right side. */
    int sub_inner_w = sub_w - 2;
    int sub_inner_h = inner_h - 2;
    if (sub_inner_h < 1) sub_inner_h = 1;
    int core_cell_w = 14; /* "C18 100% 96C  " */
    int rw_grid = sub_inner_w - 2;
    int core_cols = (rw_grid + 1) / (core_cell_w + 1);
    if (core_cols < 1) core_cols = 1;
    if (core_cols > 6) core_cols = 6;
    int grid_rows = sub_inner_h - 2;
    if (grid_rows < 1) grid_rows = 1;

    char cores_tag[24] = "";
    if (st->cpu.n_cores > 0) snprintf(cores_tag, sizeof(cores_tag), "%d cores", st->cpu.n_cores);

    for (int r = 0; r < inner_h; r++) {
        ln_reset(&ln);
        ln_vbar(&ln, ascii, COL_CPU_BRD);

        /* Left area: full-height braille graph with subtle btop midline + uptime. */
        if (r < graph_h) {
            int gw = left_w - 2;
            if (gw < 4) gw = 4;
            ln_ascii(&ln, " ");
            bool empty_mid = (r == mid_row && st->cpu.hist_len < 2);
            if (empty_mid) {
                const char *ml = "total";
                int mlen = (int)strlen(ml) + 4;
                int half = (gw - mlen) / 2;
                if (half < 1) half = 1;
                if (!ascii) ln_raw(&ln, COL_MUTED);
                ln_repeat_h(&ln, half, ascii);
                ln_ascii(&ln, " ");
                if (!ascii) ln_raw(&ln, COL_SUB);
                ln_ascii(&ln, ml);
                ln_ascii(&ln, " ");
                ln_glyph(&ln, ascii ? "^" : TRI_UP_U, 1);
                ln_glyph(&ln, ascii ? "v" : TRI_DN_U, 1);
                if (!ascii) ln_raw(&ln, COL_MUTED);
                int rrem = (1 + left_w) - ln.vis - 1;
                if (rrem > 0) ln_repeat_h(&ln, rrem, ascii);
                if (!ascii) ln_raw(&ln, COL_RST);
            } else {
                ln_braille_hist_row(&ln, st->cpu.hist, st->cpu.hist_len, st->cpu.hist_pos,
                                    100.0, gw, r, graph_h, ascii, pct_color(st->cpu.total_pct));
            }
            ln_pad(&ln, 1 + left_w);
        } else {
            ln_ascii(&ln, " ");
            if (!ascii) ln_raw(&ln, COL_SUB);
            ln_printf_clip(&ln, left_w - 2, "up %s", up_str);
            if (!ascii) ln_raw(&ln, COL_RST);
            ln_pad(&ln, 1 + left_w);
        }

        /* Gap before framed inner CPU sub-box. */
        ln_ascii(&ln, " ");

        /* Right framed rounded sub-box (model header, total bar, core grid, load footer). */
        int sub_x0 = ln.vis;
        if (r == 0) {
            ln_panel_top(&ln, sub_w, ascii, COL_CPU_BRD, st->cpu.model, cores_tag);
        } else if (r == inner_h - 1) {
            char load_s[64];
            snprintf(load_s, sizeof(load_s), "Load avg: %.2f %.2f %.2f",
                     st->cpu.load1, st->cpu.load5, st->cpu.load15);
            ln_panel_bot(&ln, sub_w, ascii, COL_CPU_BRD, load_s);
        } else {
            int sr = r - 1;
            ln_vbar(&ln, ascii, COL_CPU_BRD);
            int sx = ln.vis;
            ln_ascii(&ln, " ");
            int rw = sub_inner_w - 2;
            if (sr == 0) {
                if (!ascii) ln_raw(&ln, COL_LABEL);
                ln_ascii(&ln, "CPU ");
                if (!ascii) ln_raw(&ln, COL_RST);
                char tail[32];
                if (st->cpu.temp_c > 0.0) {
                    snprintf(tail, sizeof(tail), " %5.1f%% %3.0fC", st->cpu.total_pct, st->cpu.temp_c);
                } else {
                    snprintf(tail, sizeof(tail), " %5.1f%%", st->cpu.total_pct);
                }
                int bar_w = rw - 4 - (int)strlen(tail);
                if (bar_w < 6) bar_w = 6;
                ln_meter(&ln, st->cpu.total_pct, bar_w, ascii, pct_color(st->cpu.total_pct));
                if (!ascii) ln_raw(&ln, COL_TEXT);
                ln_ascii_clip(&ln, tail, rw - (ln.vis - sx - 1));
                if (!ascii) ln_raw(&ln, COL_RST);
            } else {
                int gr = sr - 1;
                int base = gr * core_cols;
                if (base < st->cpu.n_cores) {
                    for (int c = 0; c < core_cols && base + c < st->cpu.n_cores; c++) {
                        int idx = base + c;
                        double p = st->cpu.core_pct[idx];
                        double t = st->cpu.core_temp_c[idx];
                        if (gr == grid_rows - 1 && c == core_cols - 1 &&
                            (base + core_cols) < st->cpu.n_cores) {
                            if (c > 0) {
                                if (!ascii) ln_raw(&ln, COL_MUTED);
                                ln_glyph(&ln, ascii ? "|" : BOX_V_U, 1);
                                if (!ascii) ln_raw(&ln, COL_RST);
                                ln_ascii(&ln, " ");
                            }
                            if (!ascii) ln_raw(&ln, COL_SUB);
                            ln_printf_clip(&ln, core_cell_w - (c > 0 ? 1 : 0), "+%d cores",
                                           st->cpu.n_cores - (base + c));
                            if (!ascii) ln_raw(&ln, COL_RST);
                            break;
                        }
                        int cell_start = ln.vis;
                        if (c > 0) {
                            if (!ascii) ln_raw(&ln, COL_MUTED);
                            ln_glyph(&ln, ascii ? "|" : BOX_V_U, 1);
                            if (!ascii) ln_raw(&ln, COL_RST);
                            ln_ascii(&ln, " ");
                        }
                        if (!ascii) ln_raw(&ln, COL_SUB);
                        ln_printf_clip(&ln, 3, "C%-2d", idx);
                        ln_ascii(&ln, " ");
                        if (!ascii) ln_raw(&ln, pct_color(p));
                        ln_printf_clip(&ln, 4, "%3.0f%%", p);
                        if (!ascii) ln_raw(&ln, COL_SUB);
                        if (t > 0.0) {
                            ln_printf_clip(&ln, 5, " %2.0fC", t);
                        } else if (st->cpu.temp_c > 0.0) {
                            ln_printf_clip(&ln, 5, " %2.0fC", st->cpu.temp_c);
                        }
                        if (!ascii) ln_raw(&ln, COL_RST);
                        int step = core_cell_w + (c > 0 ? 1 : -1);
                        ln_pad(&ln, cell_start + step);
                    }
                }
            }
            ln_pad(&ln, sub_x0 + sub_w - 1);
            ln_vbar(&ln, ascii, COL_CPU_BRD);
        }

        ln_pad(&ln, cols - 1);
        ln_vbar(&ln, ascii, COL_CPU_BRD);
        ln_flush(sb, &ln);
        sb_append(sb, "\r\n");
    }

    ln_reset(&ln);
    ln_panel_bot(&ln, cols, ascii, COL_CPU_BRD, NULL);
    ln_flush(sb, &ln);
    sb_append(sb, "\r\n");
    ln_free(&ln);
}

static void render_mem_kv_bar(hw_line_t *ln, int col_w, bool ascii, const char *label,
                              uint64_t bytes, double pct, const char *bar_col) {
    char sz[16], pct_s[8];
    format_bytes(bytes, sz, sizeof(sz));
    snprintf(pct_s, sizeof(pct_s), "%3.0f%%", pct);
    int inner_w = col_w - 2;
    int x0 = ln->vis;
    ln_ascii(ln, " ");
    if (!ascii) ln_raw(ln, COL_SUB);
    ln_printf_clip(ln, 10, "%-9.9s ", label);
    if (!ascii) ln_raw(ln, COL_TEXT);
    ln_ascii_clip(ln, pct_s, 4);
    ln_ascii(ln, " ");
    int sz_len = (int)strlen(sz);
    int bar_w = inner_w - (ln->vis - x0) - sz_len - 1;
    if (bar_w < 4) bar_w = 4;
    ln_seg_bar(ln, pct, bar_w, ascii, bar_col);
    ln_pad(ln, x0 + col_w - 2 - sz_len);
    if (!ascii) ln_raw(ln, COL_TEXT);
    ln_ascii_clip(ln, sz, sz_len);
    if (!ascii) ln_raw(ln, COL_RST);
}

static bool diskstat_matches_mount(const char *ds_name, const char *mount) {
    size_t n = strlen(ds_name);
    if (n == 0) return false;
    /* Prefer whole block devices over numbered partitions unless root matches. */
    if (strncmp(ds_name, "zram", 4) == 0 || strncmp(ds_name, "loop", 4) == 0) return false;
    (void)mount;
    return true;
}

static void render_mem_panel_line(hw_line_t *ln, const hw_top_state_t *st, int left_w,
                                  int mem_h, int r, bool ascii) {
    int mem_w = left_w / 2;
    if (mem_w < 24) mem_w = 24;
    int dsk_w = left_w - mem_w - 1;
    if (dsk_w < 20) {
        dsk_w = 20;
        mem_w = left_w - dsk_w - 1;
    }

    if (r == 0) {
        if (!ascii) ln_raw(ln, COL_MEM_BRD);
        ln_glyph(ln, ascii ? "+" : BOX_TL_U, 1);
        ln_glyph(ln, ascii ? "-" : BOX_H_U, 1);
        ln_btop_pill(ln, ascii, COL_MEM_BRD, "2 mem", true);
        int rem_m = mem_w - ln->vis;
        if (rem_m > 0) ln_repeat_h(ln, rem_m, ascii);
        ln_glyph(ln, ascii ? "+" : BOX_T_DN, 1);
        ln_glyph(ln, ascii ? "-" : BOX_H_U, 1);
        ln_btop_pill(ln, ascii, COL_MEM_BRD, "disks", true);
        int r_io = left_w - 7;
        if (r_io > ln->vis + 1) {
            ln_repeat_h(ln, r_io - ln->vis, ascii);
            ln_btop_pill(ln, ascii, COL_MEM_BRD, "io", true);
        }
        int rem = (left_w - 1) - ln->vis;
        if (rem > 0) ln_repeat_h(ln, rem, ascii);
        ln_glyph(ln, ascii ? "+" : BOX_TR_U, 1);
        if (!ascii) ln_raw(ln, COL_RST);
        return;
    }
    if (r == mem_h - 1) {
        if (!ascii) ln_raw(ln, COL_MEM_BRD);
        ln_glyph(ln, ascii ? "+" : BOX_BL_U, 1);
        ln_repeat_h(ln, mem_w - 1, ascii);
        ln_glyph(ln, ascii ? "+" : BOX_T_UP, 1);
        int rem = (left_w - 1) - ln->vis;
        if (rem > 0) ln_repeat_h(ln, rem, ascii);
        ln_glyph(ln, ascii ? "+" : BOX_BR_U, 1);
        if (!ascii) ln_raw(ln, COL_RST);
        return;
    }

    int ir = r - 1;
    double tot = (double)st->mem.mem_total_kb * 1024.0;
    double used_pct = tot > 0.0 ? 100.0 * ((double)st->mem.mem_used_kb * 1024.0) / tot : 0.0;
    double avail_pct = tot > 0.0 ? 100.0 * ((double)st->mem.mem_avail_kb * 1024.0) / tot : 0.0;
    double cache_pct =
        tot > 0.0 ? 100.0 * ((double)(st->mem.cached_kb + st->mem.buffers_kb) * 1024.0) / tot : 0.0;
    double free_pct = tot > 0.0 ? 100.0 * ((double)st->mem.mem_free_kb * 1024.0) / tot : 0.0;
    double swap_tot = (double)st->mem.swap_total_kb * 1024.0;
    double swap_pct =
        swap_tot > 0.0 ? 100.0 * ((double)st->mem.swap_used_kb * 1024.0) / swap_tot : 0.0;

    /* Left half: btop memory breakdown (Total header + segmented bars). */
    ln_vbar(ln, ascii, COL_MEM_BRD);
    if (ir == 0) {
        char tot_s[16];
        format_bytes(st->mem.mem_total_kb * 1024u, tot_s, sizeof(tot_s));
        ln_ascii(ln, " ");
        if (!ascii) ln_raw(ln, COL_TITLE);
        ln_ascii(ln, "Total:");
        int tlen = (int)strlen(tot_s);
        ln_pad(ln, mem_w - 1 - tlen);
        ln_ascii_clip(ln, tot_s, tlen);
        if (!ascii) ln_raw(ln, COL_RST);
    } else if (ir == 1) {
        render_mem_kv_bar(ln, mem_w, ascii, "Used:", st->mem.mem_used_kb * 1024u, used_pct,
                          pct_color(used_pct));
    } else if (ir == 2) {
        render_mem_kv_bar(ln, mem_w, ascii, "Avail:", st->mem.mem_avail_kb * 1024u, avail_pct, COL_OK);
    } else if (ir == 3) {
        render_mem_kv_bar(ln, mem_w, ascii, "Cached:",
                          (st->mem.cached_kb + st->mem.buffers_kb) * 1024u, cache_pct, COL_MEM_BAR);
    } else if (ir == 4) {
        render_mem_kv_bar(ln, mem_w, ascii, "Free:", st->mem.mem_free_kb * 1024u, free_pct, COL_MEM_BAR);
    } else if (ir == 5) {
        if (!ascii) ln_raw(ln, COL_MUTED);
        ln_repeat_h(ln, mem_w - 1, ascii);
        if (!ascii) ln_raw(ln, COL_RST);
    } else if (ir == 6) {
        char stot[16];
        format_bytes(st->mem.swap_total_kb * 1024u, stot, sizeof(stot));
        ln_ascii(ln, " ");
        if (!ascii) ln_raw(ln, COL_TITLE);
        ln_ascii(ln, "Swap:");
        int slen = (int)strlen(stot);
        ln_pad(ln, mem_w - 1 - slen);
        ln_ascii_clip(ln, stot, slen);
        if (!ascii) ln_raw(ln, COL_RST);
    } else if (ir == 7) {
        render_mem_kv_bar(ln, mem_w, ascii, "Used:", st->mem.swap_used_kb * 1024u, swap_pct,
                          pct_color(swap_pct));
    } else if (ir == 8) {
        double sfree_pct = swap_tot > 0.0 ? 100.0 - swap_pct : 0.0;
        render_mem_kv_bar(ln, mem_w, ascii, "Free:", st->mem.swap_free_kb * 1024u, sfree_pct, COL_OK);
    }
    ln_pad(ln, mem_w);

    /* Center divider separating mem and disks. */
    ln_vbar(ln, ascii, COL_MEM_BRD);

    /* Right half: btop-style disk blocks (mount + size, Used% bar, Free% bar) + active IO. */
    int dx0 = ln->vis;
    int inner_d = dsk_w - 1;
    int block_h = 3; /* row 0: mount + size, row 1: Used bar, row 2: Free bar */
    int di = ir / block_h;
    int dl = ir % block_h;

    if (di < st->n_disks && (di * block_h + dl) < (mem_h - 2)) {
        const hw_disk_t *d = &st->disks[di];
        double dpct = d->total_b > 0 ? 100.0 * (double)d->used_b / (double)d->total_b : 0.0;
        double fpct = d->total_b > 0 ? 100.0 * (double)d->avail_b / (double)d->total_b : 0.0;
        if (dl == 0) {
            char dt[16];
            format_bytes(d->total_b, dt, sizeof(dt));
            ln_ascii(ln, " ");
            if (!ascii) ln_raw(ln, COL_TITLE);
            ln_ascii_clip(ln, d->mount, inner_d - (int)strlen(dt) - 3);
            int dlen = (int)strlen(dt);
            ln_pad(ln, dx0 + inner_d - dlen - 1);
            if (!ascii) ln_raw(ln, COL_TEXT);
            ln_ascii_clip(ln, dt, dlen);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (dl == 1) {
            render_mem_kv_bar(ln, dsk_w, ascii, "Used:", d->used_b, dpct, pct_color(dpct));
        } else {
            render_mem_kv_bar(ln, dsk_w, ascii, "Free:", d->avail_b, fpct, COL_OK);
        }
    } else {
        /* Compact active block-device IO rates below mounts (skip idle zero-rate partitions). */
        int io_row = ir - st->n_disks * block_h;
        int shown = 0;
        for (int i = 0; i < st->n_diskstats; i++) {
            const hw_diskstat_t *ds = &st->diskstats[i];
            if (!diskstat_matches_mount(ds->name, NULL)) continue;
            if (ds->read_bps <= 0.0 && ds->write_bps <= 0.0) continue;
            if (shown == io_row) {
                char rb[16], wb[16];
                format_rate(ds->read_bps, rb, sizeof(rb));
                format_rate(ds->write_bps, wb, sizeof(wb));
                int max_end = dx0 + inner_d;
                ln_ascii(ln, " ");
                if (!ascii) ln_raw(ln, COL_SUB);
                int name_w = inner_d >= 30 ? 9 : 7;
                ln_printf_clip(ln, name_w, "%-*.*s", name_w, name_w, ds->name);
                if (ln->vis + 2 < max_end) {
                    ln_ascii(ln, " ");
                    if (!ascii) ln_raw(ln, COL_RX);
                    ln_glyph(ln, ascii ? "v" : TRI_DN_U, 1);
                    int rcap = (max_end - ln->vis) / 2;
                    if (rcap > 0) ln_printf_clip(ln, rcap, "%s", rb);
                }
                if (ln->vis + 2 < max_end) {
                    ln_ascii(ln, " ");
                    if (!ascii) ln_raw(ln, COL_TX);
                    ln_glyph(ln, ascii ? "^" : TRI_UP_U, 1);
                    int wcap = max_end - ln->vis;
                    if (wcap > 0) ln_printf_clip(ln, wcap, "%s", wb);
                }
                if (!ascii) ln_raw(ln, COL_RST);
                break;
            }
            shown++;
        }
    }
    ln_pad(ln, left_w - 1);
    ln_vbar(ln, ascii, COL_MEM_BRD);
}

static void render_net_panel_line(hw_line_t *ln, const hw_top_state_t *st, int left_w,
                                  int net_h, int r, bool ascii) {
    const char *primary = st->n_nics > 0 ? st->nics[0].name : "none";
    double sum_rx_bps = 0.0, sum_tx_bps = 0.0;
    uint64_t sum_rx_b = 0, sum_tx_b = 0;
    double rx_top = 0.0, tx_top = 0.0;
    for (int i = 0; i < st->n_nics; i++) {
        sum_rx_bps += st->nics[i].rx_bps;
        sum_tx_bps += st->nics[i].tx_bps;
        sum_rx_b += st->nics[i].rx_bytes;
        sum_tx_b += st->nics[i].tx_bytes;
    }
    for (int i = 0; i < st->net_hist_len; i++) {
        if (st->rx_hist[i] > rx_top) rx_top = st->rx_hist[i];
        if (st->tx_hist[i] > tx_top) tx_top = st->tx_hist[i];
    }

    if (r == 0) {
        char title[64];
        snprintf(title, sizeof(title), "3 net %s", primary);
        char tag[32];
        format_rate(st->net_peak_bps > 0.0 ? st->net_peak_bps : 1024.0, tag, sizeof(tag));
        ln_panel_top(ln, left_w, ascii, COL_NET_BRD, title, tag);
        return;
    }
    if (r == net_h - 1) {
        char wtag[64];
        if (st->wisp.online) {
            snprintf(wtag, sizeof(wtag), "wisp c=%d s=%d", st->wisp.connections, st->wisp.streams);
        } else {
            snprintf(wtag, sizeof(wtag), "wisp %.58s", st->wisp.note);
        }
        ln_panel_bot(ln, left_w, ascii, COL_NET_BRD, wtag);
        return;
    }

    int ir = r - 1;
    int inner_h = net_h - 2;
    int stats_w = left_w * 34 / 100;
    if (stats_w < 24) stats_w = 24;
    if (stats_w > 34) stats_w = 34;
    int graph_w = left_w - stats_w - 3;
    if (graph_w < 10) graph_w = 10;
    int rx_h = (inner_h + 1) / 2;
    int tx_h = inner_h - rx_h;
    double scale = st->net_peak_bps > 1024.0 ? st->net_peak_bps : 1024.0;

    ln_vbar(ln, ascii, COL_NET_BRD);
    ln_ascii(ln, " ");
    if (ir < rx_h) {
        ln_braille_hist_row(ln, st->rx_hist, st->net_hist_len, st->net_hist_pos,
                            scale, graph_w, ir, rx_h, ascii, COL_RX);
    } else {
        ln_braille_hist_row_down(ln, st->tx_hist, st->net_hist_len, st->net_hist_pos,
                                 scale, graph_w, ir - rx_h, tx_h, ascii, COL_TX);
    }
    ln_pad(ln, left_w - stats_w - 2);

    /* Right rounded stats sub-box matching btop's download/upload inset. */
    int sx0 = ln->vis;
    int sw = stats_w;
    if (ir == 0) {
        ln_panel_top(ln, sw, ascii, COL_NET_BRD, "download", NULL);
    } else if (ir == inner_h - 1) {
        ln_panel_bot(ln, sw, ascii, COL_NET_BRD, "upload");
    } else {
        ln_vbar(ln, ascii, COL_NET_BRD);
        ln_ascii(ln, " ");
        int rw = sw - 4;
        char rr[16], rtop[16], rt[16], tr[16], ttop[16], tt[16];
        format_rate(sum_rx_bps, rr, sizeof(rr));
        format_rate(rx_top, rtop, sizeof(rtop));
        format_bytes(sum_rx_b, rt, sizeof(rt));
        format_rate(sum_tx_bps, tr, sizeof(tr));
        format_rate(tx_top, ttop, sizeof(ttop));
        format_bytes(sum_tx_b, tt, sizeof(tt));
        if (ir == 1) {
            if (!ascii) ln_raw(ln, COL_RX);
            ln_glyph(ln, ascii ? "v" : TRI_DN_U, 1);
            ln_printf_clip(ln, rw - 1, " %s", rr);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (ir == 2) {
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_glyph(ln, ascii ? "v" : TRI_DN_U, 1);
            ln_printf_clip(ln, rw - 1, " Top:   %s", rtop);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (ir == 3) {
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_glyph(ln, ascii ? "v" : TRI_DN_U, 1);
            ln_printf_clip(ln, rw - 1, " Total: %s", rt);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (ir == inner_h - 2) {
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_glyph(ln, ascii ? "^" : TRI_UP_U, 1);
            ln_printf_clip(ln, rw - 1, " Total: %s", tt);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (ir == inner_h - 3) {
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_glyph(ln, ascii ? "^" : TRI_UP_U, 1);
            ln_printf_clip(ln, rw - 1, " Top:   %s", ttop);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (ir == inner_h - 4) {
            if (!ascii) ln_raw(ln, COL_TX);
            ln_glyph(ln, ascii ? "^" : TRI_UP_U, 1);
            ln_printf_clip(ln, rw - 1, " %s", tr);
            if (!ascii) ln_raw(ln, COL_RST);
        }
        ln_pad(ln, sx0 + sw - 1);
        ln_vbar(ln, ascii, COL_NET_BRD);
    }

    ln_pad(ln, left_w - 1);
    ln_vbar(ln, ascii, COL_NET_BRD);
}

static void render_detail_line(hw_line_t *ln, const hw_top_state_t *st, const hw_row_ref_t *ref,
                               int right_w, int dr, bool ascii) {
    int inner_w = right_w - 4;
    ln_vbar(ln, ascii, COL_HW_BRD);
    ln_ascii(ln, " ");

    if (ref->kind == HW_ITEM_PROC) {
        const hw_proc_t *p = &st->procs[ref->idx];
        char mem_s[16];
        format_bytes(p->rss_bytes, mem_s, sizeof(mem_s));
        if (dr == 0) {
            if (!ascii) ln_raw(ln, COL_LABEL);
            ln_printf_clip(ln, inner_w, "Detail: %s (PID %d)", p->comm, p->pid);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (dr == 1) {
            if (!ascii) ln_raw(ln, COL_TEXT);
            ln_printf_clip(ln, inner_w, "User: %s  Threads: %d  RSS: %s  CPU: %.1f%%  Managed: %s",
                           p->user, p->threads, mem_s, p->cpu_pct, p->managed ? "yes" : "no");
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (dr == 2) {
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_printf_clip(ln, inner_w, "Cmd: %s", p->cmdline);
            if (!ascii) ln_raw(ln, COL_RST);
        }
    } else if (ref->kind == HW_ITEM_CONTAINER) {
        const hw_container_t *c = &st->containers[ref->idx];
        if (dr == 0) {
            if (!ascii) ln_raw(ln, COL_LABEL);
            ln_printf_clip(ln, inner_w, "Container: %s", c->name);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (dr == 1) {
            if (!ascii) ln_raw(ln, COL_TEXT);
            ln_printf_clip(ln, inner_w, "State: %s  IP: %s  Source: registry.json", c->state, c->ip);
            if (!ascii) ln_raw(ln, COL_RST);
        }
    } else if (ref->kind == HW_ITEM_LOBBY) {
        const hw_lobby_t *l = &st->lobbies[ref->idx];
        if (dr == 0) {
            if (!ascii) ln_raw(ln, COL_LABEL);
            ln_printf_clip(ln, inner_w, "Lobby: %s", l->id);
            if (!ascii) ln_raw(ln, COL_RST);
        } else if (dr == 1) {
            if (!ascii) ln_raw(ln, COL_TEXT);
            ln_printf_clip(ln, inner_w, "Status: %s  Players: %d  Source: %s",
                           l->status, l->players, l->source);
            if (!ascii) ln_raw(ln, COL_RST);
        }
    }

    ln_pad(ln, right_w - 1);
    ln_vbar(ln, ascii, COL_HW_BRD);
}

static void render_right_panel_line(hw_line_t *ln, const hw_top_state_t *st, const hw_top_opts_t *opts,
                                    const hw_row_ref_t *rows, int n_rows, int right_w, int right_h,
                                    int r, int selected, int scroll, bool show_detail, bool ascii) {
    if (r == 0) {
        char title[80];
        if (opts->all_procs) {
            snprintf(title, sizeof(title), "4 proc (%d) [all]", n_rows);
        } else {
            snprintf(title, sizeof(title), "4 holywisp (%d)", n_rows);
        }
        char tag[48];
        snprintf(tag, sizeof(tag), "sort:%s%s", sort_label(opts->sort), opts->reverse ? "^" : "v");
        ln_panel_top(ln, right_w, ascii, COL_HW_BRD, title, tag);
        return;
    }
    if (r == right_h - 1) {
        static const hw_hint_seg_t hint_long[] = {
            {"up/dn", true}, {" select  ", false},
            {"enter", true}, {" info  ", false},
            {"a", true}, {" all  ", false},
            {"c", true}, {"/", false}, {"m", true}, {" sort  ", false},
            {"p", true}, {" pause  ", false},
            {"q", true}, {" quit", false},
        };
        static const hw_hint_seg_t hint_short[] = {
            {"up/dn", true}, {" sel  ", false},
            {"enter", true}, {" info  ", false},
            {"a", true}, {" all  ", false},
            {"c", true}, {"/", false}, {"m", true}, {"  ", false},
            {"p", true}, {"  ", false},
            {"q", true}, {" quit", false},
        };
        if (right_w - 6 < 58) {
            ln_panel_bot_keys(ln, right_w, ascii, COL_HW_BRD, hint_short,
                              (int)(sizeof(hint_short) / sizeof(hint_short[0])));
        } else {
            ln_panel_bot_keys(ln, right_w, ascii, COL_HW_BRD, hint_long,
                              (int)(sizeof(hint_long) / sizeof(hint_long[0])));
        }
        return;
    }

    int inner_h = right_h - 2;
    int detail_h = (show_detail && n_rows > 0 && inner_h >= 8) ? 4 : 0;
    if (detail_h > 0 && r >= right_h - 1 - detail_h) {
        int dr = r - (right_h - 1 - detail_h);
        if (dr == 0) {
            ln_vbar(ln, ascii, COL_HW_BRD);
            if (!ascii) ln_raw(ln, COL_MUTED);
            ln_repeat_h(ln, right_w - 2, ascii);
            if (!ascii) ln_raw(ln, COL_RST);
            ln_vbar(ln, ascii, COL_HW_BRD);
            return;
        }
        int sel = selected;
        if (sel < 0) sel = 0;
        if (sel >= n_rows) sel = n_rows - 1;
        render_detail_line(ln, st, &rows[sel], right_w, dr - 1, ascii);
        return;
    }

    int ir = r - 1;
    int inner_w = right_w - 2;
    /* Exact btop column layout shared by header, CT, MM, and 4..8-digit PID rows. */
    const int col_pid = 8;
    const int col_prg = inner_w < 64 ? 12 : 14;
    const int col_thr = 4;
    const int col_usr = inner_w < 64 ? 7 : 9;
    const int col_mem = 7;
    const int col_cpu = 6;
    const int fixed_w = 1 + col_pid + 1 + col_prg + 1 + 1 + col_thr + 1 + col_usr + 1 + col_mem + 1 + col_cpu + 1;
    int col_cmd = inner_w - fixed_w;
    if (col_cmd < 4) col_cmd = 4;
    int x_pid = 2;
    int x_prg = x_pid + col_pid + 1;
    int x_cmd = x_prg + col_prg + 1;
    int x_thr = x_cmd + col_cmd + 1;
    int x_usr = x_thr + col_thr + 1;
    int x_mem = x_usr + col_usr + 1;
    int x_cpu = x_mem + col_mem + 1;

    ln_vbar(ln, ascii, COL_HW_BRD);

    if (ir == 0) {
        ln_ascii(ln, " ");
        if (!ascii) ln_raw(ln, COL_LABEL);
        ln_pad(ln, x_pid);
        ln_printf_clip(ln, col_pid, "%*s", col_pid, "Pid:");
        ln_pad(ln, x_prg);
        ln_printf_clip(ln, col_prg, "%-*s", col_prg, "Program:");
        ln_pad(ln, x_cmd);
        ln_ascii_clip(ln, "Command:", col_cmd);
        ln_pad(ln, x_thr);
        ln_printf_clip(ln, col_thr, "%*s", col_thr, "Thr:");
        ln_pad(ln, x_usr);
        ln_printf_clip(ln, col_usr, "%-*s", col_usr, "User:");
        ln_pad(ln, x_mem);
        ln_printf_clip(ln, col_mem, "%*s", col_mem, "MemB");
        ln_pad(ln, x_cpu);
        ln_printf_clip(ln, col_cpu, "%*s", col_cpu, "Cpu%");
        if (!ascii) ln_raw(ln, COL_RST);
        ln_pad(ln, right_w - 1);
        ln_vbar(ln, ascii, COL_HW_BRD);
        return;
    }

    int row_idx = scroll + (ir - 1);
    int list_cap = inner_h - 1 - detail_h;
    if (opts->limit > 0 && opts->limit < list_cap) {
        list_cap = opts->limit;
    }

    if (n_rows == 0) {
        if (ir == 1) {
            ln_ascii(ln, " ");
            if (!ascii) ln_raw(ln, COL_SUB);
            ln_printf_clip(ln, inner_w - 2,
                           "no holywisp services/containers matched (press 'a' for all procs)");
            if (!ascii) ln_raw(ln, COL_RST);
        }
    } else if (ir - 1 < list_cap && row_idx >= 0 && row_idx < n_rows) {
        bool is_sel = (row_idx == selected);
        const hw_row_ref_t *ref = &rows[row_idx];
        char cmd_buf[160];

        if (is_sel && !ascii) {
            ln_raw(ln, COL_SEL);
        } else if (!ascii) {
            ln_raw(ln, COL_TEXT);
        }
        ln_ascii(ln, (is_sel && ascii) ? ">" : " ");

        if (ref->kind == HW_ITEM_CONTAINER) {
            const hw_container_t *c = &st->containers[ref->idx];
            snprintf(cmd_buf, sizeof(cmd_buf), "nspawn container (%s)", c->ip[0] ? c->ip : "-");
            ln_pad(ln, x_pid);
            ln_printf_clip(ln, col_pid, "%8s", "CT");
            ln_pad(ln, x_prg);
            if (!ascii) {
                ln_raw(ln, "\x1b[1;38;2;185;65;255m");
                ln_glyph(ln, "\xe2\xac\xa2", 1);
                ln_raw(ln, is_sel ? COL_SEL : COL_TEXT);
                ln_ascii(ln, " ");
                ln_ascii_clip(ln, c->name, col_prg - 2);
            } else {
                ln_printf_clip(ln, col_prg, "%-*.*s", col_prg, col_prg, c->name);
            }
            ln_pad(ln, x_cmd);
            if (!ascii && !is_sel) ln_raw(ln, COL_SUB);
            ln_ascii_clip(ln, cmd_buf, col_cmd);
            ln_pad(ln, x_thr);
            ln_printf_clip(ln, col_thr, "%4s", "-");
            ln_pad(ln, x_usr);
            ln_printf_clip(ln, col_usr, "%-*.*s", col_usr, col_usr, "nspawn");
            ln_pad(ln, x_mem);
            ln_printf_clip(ln, col_mem, "%7s", "-");
            ln_pad(ln, x_cpu);
            if (!ascii && !is_sel) ln_raw(ln, strcmp(c->state, "running") == 0 ? COL_OK : COL_WARN);
            ln_printf_clip(ln, col_cpu, "%6.6s", c->state);
        } else if (ref->kind == HW_ITEM_LOBBY) {
            const hw_lobby_t *l = &st->lobbies[ref->idx];
            char pstr[16];
            snprintf(pstr, sizeof(pstr), "%dp", l->players);
            ln_pad(ln, x_pid);
            ln_printf_clip(ln, col_pid, "%8s", "MM");
            ln_pad(ln, x_prg);
            ln_printf_clip(ln, col_prg, "%-*.*s", col_prg, col_prg, l->id);
            ln_pad(ln, x_cmd);
            ln_ascii_clip(ln, l->source, col_cmd);
            ln_pad(ln, x_thr);
            ln_printf_clip(ln, col_thr, "%4s", "-");
            ln_pad(ln, x_usr);
            ln_printf_clip(ln, col_usr, "%-*.*s", col_usr, col_usr, "lobby");
            ln_pad(ln, x_mem);
            ln_printf_clip(ln, col_mem, "%7s", pstr);
            ln_pad(ln, x_cpu);
            ln_printf_clip(ln, col_cpu, "%6.6s", l->status);
        } else {
            const hw_proc_t *p = &st->procs[ref->idx];
            char mem_s[16];
            format_bytes(p->rss_bytes, mem_s, sizeof(mem_s));
            copy_str(cmd_buf,
                     (size_t)col_cmd + 1 < sizeof(cmd_buf) ? (size_t)col_cmd + 1 : sizeof(cmd_buf),
                     p->cmdline);
            ln_pad(ln, x_pid);
            if (!ascii && !is_sel) ln_raw(ln, COL_SUB);
            ln_printf_clip(ln, col_pid, "%8d", p->pid);
            ln_pad(ln, x_prg);
            if (!ascii && !is_sel) ln_raw(ln, COL_OK);
            ln_printf_clip(ln, col_prg, "%-*.*s", col_prg, col_prg, p->comm);
            ln_pad(ln, x_cmd);
            if (!ascii && !is_sel) ln_raw(ln, COL_SUB);
            ln_ascii_clip(ln, cmd_buf, col_cmd);
            ln_pad(ln, x_thr);
            if (!ascii && !is_sel) ln_raw(ln, COL_TEXT);
            ln_printf_clip(ln, col_thr, "%4d", p->threads);
            ln_pad(ln, x_usr);
            if (!ascii && !is_sel) ln_raw(ln, COL_SUB);
            ln_printf_clip(ln, col_usr, "%-*.*s", col_usr, col_usr, p->user);
            ln_pad(ln, x_mem);
            if (!ascii && !is_sel) ln_raw(ln, COL_TEXT);
            ln_printf_clip(ln, col_mem, "%7s", mem_s);
            ln_pad(ln, x_cpu);
            if (!ascii && !is_sel) ln_raw(ln, pct_color(p->cpu_pct));
            ln_printf_clip(ln, col_cpu, "%5.1f%%", p->cpu_pct);
        }
        if (is_sel && !ascii) {
            ln_pad(ln, right_w - 2);
            ln_raw(ln, COL_RST);
        } else if (!ascii) {
            ln_raw(ln, COL_RST);
        }
    }

    /* Right-edge scrollbar when list exceeds viewport height. */
    ln_pad(ln, right_w - 2);
    if (n_rows > list_cap && list_cap > 0 && ir - 1 >= 0 && ir - 1 < list_cap) {
        int thumb_h = list_cap * list_cap / n_rows;
        if (thumb_h < 1) thumb_h = 1;
        int max_scroll = n_rows - list_cap;
        int thumb_y = max_scroll > 0 ? scroll * (list_cap - thumb_h) / max_scroll : 0;
        int pos = ir - 1;
        if (!ascii) ln_raw(ln, (pos >= thumb_y && pos < thumb_y + thumb_h) ? COL_HW_BRD : COL_MUTED);
        ln_glyph(ln, ascii ? (pos >= thumb_y && pos < thumb_y + thumb_h ? "#" : "|")
                           : (pos >= thumb_y && pos < thumb_y + thumb_h ? SCR_THM_U : BOX_V_U), 1);
        if (!ascii) ln_raw(ln, COL_RST);
    }
    ln_pad(ln, right_w - 1);
    ln_vbar(ln, ascii, COL_HW_BRD);
}

static void render_frame(hw_strbuf_t *sb, const hw_top_state_t *st, const hw_top_opts_t *opts,
                         int cols, int rows, int selected, int scroll, bool paused,
                         bool show_detail, bool alt_screen) {
    bool ascii = opts->ascii;
    if (cols < 76) cols = 76;
    if (cols > 512) cols = 512;
    if (rows < 24) rows = 24;

    if (alt_screen) {
        sb_append(sb, "\x1b[H");
    }

    time_t now_t = time(NULL);
    struct tm tm_buf;
    char clock_str[16] = "--:--:--";
    if (localtime_r(&now_t, &tm_buf) != NULL) {
        (void)strftime(clock_str, sizeof(clock_str), "%H:%M:%S", &tm_buf);
    }

    int cpu_h = rows * 34 / 100;
    if (cpu_h < 9) cpu_h = 9;
    if (cpu_h > 16) cpu_h = 16;
    int rem_h = rows - cpu_h;
    if (rem_h < 15) {
        cpu_h = rows - 15;
        if (cpu_h < 7) cpu_h = 7;
        rem_h = rows - cpu_h;
    }

    int mem_h = rem_h * 56 / 100;
    if (mem_h < 9) mem_h = 9;
    if (rem_h - mem_h < 6) mem_h = rem_h - 6;
    int net_h = rem_h - mem_h;

    int left_w = cols * 48 / 100;
    if (left_w < 36) left_w = 36;
    int right_w = cols - left_w;
    if (right_w < 40) {
        right_w = 40;
        left_w = cols - right_w;
    }

    /* Build visible rows for panel 4. */
    hw_row_ref_t *vrows = calloc(HW_TOP_MAX_ROWS, sizeof(*vrows));
    int n_rows = vrows ? build_visible_rows(st, opts, vrows) : 0;

    if (selected < 0) selected = 0;
    if (n_rows > 0 && selected >= n_rows) selected = n_rows - 1;
    if (scroll < 0) scroll = 0;
    int list_cap = rem_h - 3 - ((show_detail && n_rows > 0 && rem_h - 2 >= 8) ? 4 : 0);
    if (list_cap < 1) list_cap = 1;
    if (selected < scroll) scroll = selected;
    if (selected >= scroll + list_cap) scroll = selected - list_cap + 1;
    if (scroll < 0) scroll = 0;

    /* Panel 1: full-width CPU panel */
    render_cpu_panel(sb, st, cols, cpu_h, ascii, paused, opts->interval_ms, clock_str);

    /* Panels 2+3 (left) side by side with Panel 4 (right, full height) */
    hw_line_t l_ln = {0};
    hw_line_t r_ln = {0};
    for (int r = 0; r < rem_h; r++) {
        ln_reset(&l_ln);
        ln_reset(&r_ln);
        if (r < mem_h) {
            render_mem_panel_line(&l_ln, st, left_w, mem_h, r, ascii);
        } else {
            render_net_panel_line(&l_ln, st, left_w, net_h, r - mem_h, ascii);
        }
        render_right_panel_line(&r_ln, st, opts, vrows, n_rows, right_w, rem_h,
                                r, selected, scroll, show_detail, ascii);
        ln_flush(sb, &l_ln);
        ln_flush(sb, &r_ln);
        if (r + 1 < rem_h || !alt_screen) {
            sb_append(sb, "\r\n");
        }
    }
    if (alt_screen) {
        sb_append(sb, "\x1b[J");
    }

    ln_free(&l_ln);
    ln_free(&r_ln);
    free(vrows);
}

static void render_json(hw_strbuf_t *sb, const hw_top_state_t *st, const hw_top_opts_t *opts) {
    sb_append(sb, "{");
    sb_printf(sb, "\"view\":");
    sb_json_str(sb, opts->all_procs ? "all" : "holywisp");
    sb_append(sb, ",\"cpu\":{\"model\":");
    sb_json_str(sb, st->cpu.model);
    sb_printf(sb, ",\"total_pct\":%.2f,\"cores\":%d,\"core_pct\":[", st->cpu.total_pct, st->cpu.n_cores);
    for (int i = 0; i < st->cpu.n_cores; i++) {
        sb_printf(sb, "%s%.2f", i ? "," : "", st->cpu.core_pct[i]);
    }
    sb_printf(sb, "],\"temp_c\":%.2f,\"loadavg\":[%.2f,%.2f,%.2f],\"uptime_s\":%.2f},",
              st->cpu.temp_c, st->cpu.load1, st->cpu.load5, st->cpu.load15, st->cpu.uptime_s);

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
        sb_printf(sb, ",\"mem_bytes\":%llu,\"cpu_pct\":%.2f,\"managed\":%s,\"highlight\":%s}",
                  (unsigned long long)p->rss_bytes, p->cpu_pct,
                  p->managed ? "true" : "false",
                  p->managed ? "true" : "false");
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
        const char *ec = getenv("COLUMNS");
        const char *er = getenv("LINES");
        *cols = (ec && atoi(ec) > 0) ? atoi(ec) : 120;
        *rows = (er && atoi(er) > 0) ? atoi(er) : 36;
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
        "  --limit <n>        Maximum number of rows displayed\n"
        "  --sort <key>       Sort processes by cpu, mem, or pid (default cpu)\n"
        "  --all-nics         Include loopback interface (lo) in net panel\n"
        "  --all              Show all system processes instead of holywisp-managed items\n"
        "  --ascii            Use plain ASCII box drawing and bars\n"
        "  --help, -h         Show this help text\n"
        "\n"
        "Interactive keys:\n"
        "  up/dn or j/k       Select row\n"
        "  enter              Toggle detail view for selected row\n"
        "  a                  Toggle holywisp / all system procs view\n"
        "  c / m / i          Sort by CPU / Mem / PID\n"
        "  r                  Reverse sort order\n"
        "  p                  Pause / resume sampling\n"
        "  + / -              Decrease / increase refresh interval\n"
        "  q / Esc            Quit\n",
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
        } else if (strcmp(a, "--all") == 0) {
            opts->all_procs = true;
        } else if (strcmp(a, "--interval") == 0 && i + 1 < argc) {
            int ms = (int)strtol(argv[++i], NULL, 10);
            if (ms < HW_TOP_MIN_INTERVAL_MS) ms = HW_TOP_MIN_INTERVAL_MS;
            if (ms > HW_TOP_MAX_INTERVAL_MS) ms = HW_TOP_MAX_INTERVAL_MS;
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

static int count_visible_rows(const hw_top_state_t *st, const hw_top_opts_t *opts) {
    if (opts->all_procs) {
        return st->n_procs;
    }
    int n = st->n_containers + st->n_lobbies;
    for (int i = 0; i < st->n_procs; i++) {
        if (st->procs[i].managed) {
            n++;
        }
    }
    return n;
}

static void handle_key(unsigned char ch, hw_top_opts_t *opts, int *selected,
                       bool *paused, bool *show_detail, int n_rows) {
    if (ch == 'q' || ch == 3) {
        g_stop = 1;
    } else if (ch == 'p') {
        *paused = !*paused;
    } else if (ch == 'a') {
        opts->all_procs = !opts->all_procs;
        *selected = 0;
        *show_detail = false;
    } else if (ch == '\r' || ch == '\n') {
        *show_detail = !*show_detail;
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
        if (*selected + 1 < n_rows) {
            (*selected)++;
        }
    } else if (ch == 'k') {
        if (*selected > 0) {
            (*selected)--;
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
            int cols = 120, rows = 36;
            get_term_size(&cols, &rows);
            render_frame(&sb, st, &opts, cols, rows, 0, 0, false, false, false);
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

    int selected = 0;
    int scroll = 0;
    bool paused = false;
    bool show_detail = false;
    collect_sample(st, &opts, true, true);
    sleep_ms(120);
    collect_sample(st, &opts, false, false);

    hw_strbuf_t sb = {0};
    while (!g_stop) {
        int cols = 120, rows = 36;
        get_term_size(&cols, &rows);

        int n_rows = count_visible_rows(st, &opts);
        if (selected >= n_rows && n_rows > 0) {
            selected = n_rows - 1;
        }
        if (selected < 0) {
            selected = 0;
        }

        sb.len = 0;
        render_frame(&sb, st, &opts, cols, rows, selected, scroll, paused, show_detail,
                     g_term_active != 0);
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
                n_rows = count_visible_rows(st, &opts);
                if (buf[0] == 0x1b) {
                    if (n == 1) {
                        if (show_detail) {
                            show_detail = false;
                        } else {
                            g_stop = 1;
                            break;
                        }
                    } else if (n >= 3 && buf[1] == '[') {
                        if (buf[2] == 'A' && selected > 0) {
                            selected--;
                        } else if (buf[2] == 'B' && selected + 1 < n_rows) {
                            selected++;
                        }
                    }
                } else {
                    for (ssize_t i = 0; i < n; i++) {
                        handle_key(buf[i], &opts, &selected, &paused, &show_detail, n_rows);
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
