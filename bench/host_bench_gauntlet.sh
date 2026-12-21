#!/usr/bin/env bash
# bench/host_bench_gauntlet.sh
#
# Reproducible 28-thread Zen 4 max-saturation gauntlet & perf hotspot profiler
# for holyWisp. Uses lightweight C epoll / OpenSSL / libholywisp-client saturators
# compiled on the benchmark host so the load generator is never the bottleneck.
#
# Usage:
#   # Run locally on the benchmark host (from repo root):
#   ./bench/host_bench_gauntlet.sh
#
#   # Sync from devbox to host-bench, build, run, and clean up:
#   ./bench/host_bench_gauntlet.sh --remote host-bench
#
# Environment overrides:
#   WORKERS       (default: 28)
#   DURATION      (default: 5)    # seconds per round
#   ROUNDS        (default: 2)    # paired A,B,B,A rounds (2 => std,zen4,zen4,std)
#   COMPARE_STD   (default: 1)    # 1 = build & compare std Release vs Zen 4 native
#   RUN_PERF      (default: 1)    # 1 = capture top-10 perf hotspot symbols
#   CC_BIN        (default: gcc)  # gcc or clang
#   REMOTE_DIR    (default: /tmp/holywisp-hb)
#   KEEP_REMOTE   (default: 0)    # 1 = keep REMOTE_DIR after remote run

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

REMOTE_HOST=""
KEEP_REMOTE="${KEEP_REMOTE:-0}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --remote)
            REMOTE_HOST="${2:?missing host for --remote}"
            shift 2
            ;;
        --keep-remote)
            KEEP_REMOTE=1
            shift
            ;;
        *)
            echo "usage: $0 [--remote <ssh-host>] [--keep-remote]" >&2
            exit 2
            ;;
    esac
done

REMOTE_DIR="${REMOTE_DIR:-/tmp/holywisp-hb}"

if [[ -n "$REMOTE_HOST" ]]; then
    echo "=== Syncing $REPO_ROOT -> $REMOTE_HOST:$REMOTE_DIR ==="
    rsync -az --delete \
        --exclude 'build/' \
        --exclude 'build-*' \
        --exclude '.git/' \
        --exclude 'node_modules/' \
        --exclude '.cache/' \
        "$REPO_ROOT/" "$REMOTE_HOST:$REMOTE_DIR/"

    cleanup_remote() {
        if [[ "$KEEP_REMOTE" != "1" ]]; then
            ssh -o BatchMode=yes "$REMOTE_HOST" "rm -rf '$REMOTE_DIR'" >/dev/null 2>&1 || true
        fi
    }
    trap cleanup_remote EXIT

    ssh -o BatchMode=yes "$REMOTE_HOST" \
        "WORKERS='${WORKERS:-28}' DURATION='${DURATION:-5}' ROUNDS='${ROUNDS:-2}' COMPARE_STD='${COMPARE_STD:-1}' RUN_PERF='${RUN_PERF:-1}' CC_BIN='${CC_BIN:-gcc}' bash '$REMOTE_DIR/bench/host_bench_gauntlet.sh'"
    exit $?
fi

# ---------------------------------------------------------------------------
# Local execution (on host-bench or any Linux box)
# ---------------------------------------------------------------------------
WORKERS="${WORKERS:-28}"
DURATION="${DURATION:-5}"
ROUNDS="${ROUNDS:-2}"
COMPARE_STD="${COMPARE_STD:-1}"
RUN_PERF="${RUN_PERF:-1}"
CC_BIN="${CC_BIN:-gcc}"

for cmd in cmake ninja "$CC_BIN" openssl python3; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "error: required command not found: $cmd" >&2
        exit 1
    fi
done

BUILD_STD="$REPO_ROOT/build-std"
BUILD_ZEN4="$REPO_ROOT/build-zen4"
WORKDIR="$(mktemp -d "/tmp/hw-hb-run.XXXXXX")"
declare -a BG_PIDS=()

stop_pid() {
    local pid="$1"
    if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
        kill -TERM "$pid" 2>/dev/null || true
        for _ in $(seq 1 40); do
            kill -0 "$pid" 2>/dev/null || return 0
            sleep 0.05
        done
        kill -KILL "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}

cleanup() {
    set +e
    for pid in "${BG_PIDS[@]:-}"; do
        stop_pid "$pid"
    done
    rm -rf "$WORKDIR"
}
trap cleanup EXIT INT TERM

free_port() {
    python3 -c '
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
'
}

wait_tcp_port() {
    local port="$1"
    for _ in $(seq 1 100); do
        if python3 -c "
import socket, sys
try:
    with socket.create_connection(('127.0.0.1', $port), timeout=0.1):
        sys.exit(0)
except OSError:
    sys.exit(1)
" 2>/dev/null; then
            return 0
        fi
        sleep 0.05
    done
    echo "error: TCP port $port did not open in time" >&2
    return 1
}

rss_mb_of() {
    local pid="$1"
    awk '/VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo "0.0"
}

echo "=== Host Environment ==="
echo "uname    : $(uname -a)"
echo "cpu      : $(lscpu | awk -F: '/Model name/ {gsub(/^[ \t]+/, "", $2); print $2; exit}')"
echo "nproc    : $(nproc) | workers: $WORKERS | duration: ${DURATION}s | rounds: $ROUNDS"
echo "compiler : $("$CC_BIN" --version | head -n1)"
echo "openssl  : $(openssl version)"
echo "ulimit -n: $(ulimit -n)"
echo "loadavg  : $(cat /proc/loadavg) (start)"
echo ""

# ---------------------------------------------------------------------------
# 1. Build holyWisp (Zen 4 native + optional standard Release)
# ---------------------------------------------------------------------------
LTO_FLAG="-flto=auto"
if [[ "$CC_BIN" == *clang* ]]; then
    LTO_FLAG="-flto=thin"
fi

echo "=== Building Zen 4 native Release ($CC_BIN -O3 -march=native $LTO_FLAG -g1) ==="
cmake -S "$REPO_ROOT" -B "$BUILD_ZEN4" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DHW_BUILD_TESTS=OFF \
    -DCMAKE_C_COMPILER="$CC_BIN" \
    -DCMAKE_C_FLAGS="-O3 -march=native $LTO_FLAG -g1" \
    -DCMAKE_EXE_LINKER_FLAGS="$LTO_FLAG" >/dev/null
ninja -C "$BUILD_ZEN4" -j "$WORKERS" holywisp holywisp-client

if [[ "$COMPARE_STD" == "1" ]]; then
    echo "=== Building standard Release ($CC_BIN) ==="
    cmake -S "$REPO_ROOT" -B "$BUILD_STD" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DHW_BUILD_TESTS=OFF \
        -DCMAKE_C_COMPILER="$CC_BIN" >/dev/null
    ninja -C "$BUILD_STD" -j "$WORKERS" holywisp
fi

echo "=== Compiling lightweight C saturators & backends ==="

# (a) bench/echo.c & bench/pump.c
HW_ECHO="$WORKDIR/hw-echo"
HW_PUMP="$WORKDIR/hw-pump"
"$CC_BIN" -O3 -march=native -pthread "$REPO_ROOT/bench/echo.c" -o "$HW_ECHO"
"$CC_BIN" -O3 -march=native -pthread -I"$REPO_ROOT/include" \
    "$REPO_ROOT/bench/pump.c" \
    "$BUILD_ZEN4/libholywisp-client.a" \
    "$BUILD_ZEN4/libhw_wt.a" \
    "$BUILD_ZEN4/libhw_quic.a" \
    "$BUILD_ZEN4/libhw_tls.a" \
    "$BUILD_ZEN4/libhw_quic_wire.a" \
    "$BUILD_ZEN4/libhw_crypto_asym.a" \
    "$BUILD_ZEN4/libhw_crypto_sym.a" \
    "$BUILD_ZEN4/libholywisp.a" \
    -lm -o "$HW_PUMP"

# (b) 28-worker SO_REUSEPORT HTTP upstream (256 KiB bulk + ping)
UPSTREAM_C="$WORKDIR/upstream.c"
UPSTREAM_BIN="$WORKDIR/upstream"
cat >"$UPSTREAM_C" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#define BULK_LEN (256 * 1024)
#define MAX_FD 65536

static const char RESP_BULK_HEAD[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/octet-stream\r\n"
    "Content-Length: 262144\r\n"
    "Connection: keep-alive\r\n"
    "\r\n";

static char g_bulk_resp[sizeof(RESP_BULK_HEAD) - 1 + BULK_LEN];
static size_t g_bulk_resp_len = 0;
static int g_port = 0;

struct conn_tx {
    size_t off;
    int active;
};

static int flush_tx(int ep, int fd, struct conn_tx *tx) {
    while (tx->off < g_bulk_resp_len) {
        ssize_t w = send(fd, g_bulk_resp + tx->off, g_bulk_resp_len - tx->off, MSG_NOSIGNAL);
        if (w > 0) {
            tx->off += (size_t)w;
            continue;
        }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct epoll_event ev = {.events = EPOLLIN | EPOLLOUT, .data.fd = fd};
            epoll_ctl(ep, EPOLL_CTL_MOD, fd, &ev);
            return 0;
        }
        return -1;
    }
    tx->active = 0;
    tx->off = 0;
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = fd};
    epoll_ctl(ep, EPOLL_CTL_MOD, fd, &ev);
    return 1;
}

static void *worker_main(void *arg) {
    (void)arg;
    struct conn_tx *txs = calloc(MAX_FD, sizeof(*txs));
    if (!txs) exit(2);
    int lfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(lfd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)g_port);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 4096) != 0) {
        perror("upstream bind/listen");
        exit(1);
    }
    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = lfd};
    epoll_ctl(ep, EPOLL_CTL_ADD, lfd, &ev);
    struct epoll_event events[512];
    char buf[8192];
    for (;;) {
        int n = epoll_wait(ep, events, 512, -1);
        for (int i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            uint32_t e = events[i].events;
            if (fd == lfd) {
                for (;;) {
                    int cfd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (cfd < 0) break;
                    if (cfd >= MAX_FD) { close(cfd); continue; }
                    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    txs[cfd].active = 0;
                    txs[cfd].off = 0;
                    struct epoll_event cev = {.events = EPOLLIN, .data.fd = cfd};
                    epoll_ctl(ep, EPOLL_CTL_ADD, cfd, &cev);
                }
                continue;
            }
            if (e & (EPOLLERR | EPOLLHUP)) {
                epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                close(fd);
                txs[fd].active = 0;
                continue;
            }
            if ((e & EPOLLOUT) && txs[fd].active) {
                if (flush_tx(ep, fd, &txs[fd]) < 0) {
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    txs[fd].active = 0;
                    continue;
                }
            }
            if (e & EPOLLIN) {
                ssize_t r = recv(fd, buf, sizeof(buf), 0);
                if (r <= 0) {
                    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    txs[fd].active = 0;
                    continue;
                }
                txs[fd].active = 1;
                txs[fd].off = 0;
                if (flush_tx(ep, fd, &txs[fd]) < 0) {
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    txs[fd].active = 0;
                }
            }
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) return 1;
    signal(SIGPIPE, SIG_IGN);
    size_t hlen = sizeof(RESP_BULK_HEAD) - 1;
    memcpy(g_bulk_resp, RESP_BULK_HEAD, hlen);
    memset(g_bulk_resp + hlen, 'B', BULK_LEN);
    g_bulk_resp_len = hlen + BULK_LEN;
    g_port = atoi(argv[1]);
    int nworkers = atoi(argv[2]);
    if (nworkers < 1) nworkers = 1;
    if (nworkers > 64) nworkers = 64;
    pthread_t th[64];
    for (int i = 0; i < nworkers; i++) pthread_create(&th[i], NULL, worker_main, NULL);
    for (int i = 0; i < nworkers; i++) pthread_join(th[i], NULL);
    return 0;
}
EOF
"$CC_BIN" -O3 -march=native -pthread "$UPSTREAM_C" -o "$UPSTREAM_BIN"

# (c) 28-thread SO_REUSEPORT recvmmsg/sendmmsg UDP echo (never drops!)
UDP_ECHO_C="$WORKDIR/udp_echo.c"
UDP_ECHO_BIN="$WORKDIR/udp_echo"
cat >"$UDP_ECHO_C" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define BATCH 64
#define PKT_MAX 2048

static int g_port = 0;

static void *udp_worker(void *arg) {
    (void)arg;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int one = 1;
    int buf = 4 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof(buf));
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf, sizeof(buf));
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)g_port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("udp_echo bind");
        exit(1);
    }
    struct mmsghdr msgs[BATCH];
    struct iovec iovs[BATCH];
    struct sockaddr_in addrs[BATCH];
    unsigned char (*pkts)[PKT_MAX] = calloc(BATCH, PKT_MAX);
    if (!pkts) exit(2);
    for (;;) {
        for (int i = 0; i < BATCH; i++) {
            memset(&msgs[i], 0, sizeof(msgs[i]));
            iovs[i].iov_base = pkts[i];
            iovs[i].iov_len = PKT_MAX;
            msgs[i].msg_hdr.msg_iov = &iovs[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
            msgs[i].msg_hdr.msg_name = &addrs[i];
            msgs[i].msg_hdr.msg_namelen = sizeof(addrs[i]);
        }
        int n = recvmmsg(fd, msgs, BATCH, MSG_WAITFORONE, NULL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            continue;
        }
        for (int i = 0; i < n; i++) {
            iovs[i].iov_len = msgs[i].msg_len;
        }
        int sent = 0;
        while (sent < n) {
            int s = sendmmsg(fd, &msgs[sent], (unsigned int)(n - sent), 0);
            if (s <= 0) break;
            sent += s;
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 3) return 1;
    signal(SIGPIPE, SIG_IGN);
    g_port = atoi(argv[1]);
    int nworkers = atoi(argv[2]);
    if (nworkers < 1) nworkers = 1;
    if (nworkers > 64) nworkers = 64;
    pthread_t th[64];
    for (int i = 0; i < nworkers; i++) pthread_create(&th[i], NULL, udp_worker, NULL);
    for (int i = 0; i < nworkers; i++) pthread_join(th[i], NULL);
    return 0;
}
EOF
"$CC_BIN" -O3 -march=native -pthread "$UDP_ECHO_C" -o "$UDP_ECHO_BIN"

# (d) Multi-threaded C epoll HTTP/1.1 saturator (1 KiB RPS + 100 MB sendfile + 256 KiB proxy)
HTTP_SAT_C="$WORKDIR/http_sat.c"
HTTP_SAT_BIN="$WORKDIR/http_sat"
cat >"$HTTP_SAT_C" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define HIST_MAX_US 200000
#define READ_BUF_SZ (512 * 1024)

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

struct sat_cfg {
    int port;
    int threads;
    int conns_per_thread;
    int duration_s;
    const char *path;
    int bulk_mode;
};

struct conn {
    int fd;
    int header_done;
    size_t content_len;
    size_t body_read;
    size_t hdr_len;
    char hdr_buf[1024];
    uint64_t req_start_ns;
};

struct thread_res {
    uint64_t reqs;
    uint64_t bytes;
    uint64_t errors;
    uint64_t *hist; // HIST_MAX_US + 1
    uint64_t actual_ns;
    const struct sat_cfg *cfg;
    char req_str[256];
    size_t req_len;
};

static _Atomic int g_stop = 0;

static int parse_content_length(const char *hdr, size_t len, size_t *out_cl) {
    const char *p = hdr;
    const char *end = hdr + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t l = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (l > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            const char *v = p + 15;
            while (v < p + l && (*v == ' ' || *v == '\t')) v++;
            *out_cl = strtoull(v, NULL, 10);
            return 0;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return -1;
}

static int send_req(struct conn *c, const char *req, size_t len) {
    c->header_done = 0;
    c->content_len = 0;
    c->body_read = 0;
    c->hdr_len = 0;
    c->req_start_ns = now_ns();
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(c->fd, req + off, len - off, MSG_NOSIGNAL);
        if (w > 0) {
            off += (size_t)w;
            continue;
        }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return -1;
    }
    return 0;
}

static void *sat_thread(void *arg) {
    struct thread_res *res = (struct thread_res *)arg;
    const struct sat_cfg *cfg = res->cfg;
    res->hist = calloc(HIST_MAX_US + 1, sizeof(uint64_t));
    char *rbuf = malloc(READ_BUF_SZ);
    if (!res->hist || !rbuf) exit(2);

    int ep = epoll_create1(EPOLL_CLOEXEC);
    int nconns = cfg->conns_per_thread;
    struct conn *conns = calloc((size_t)nconns, sizeof(*conns));
    if (!conns) exit(2);

    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)cfg->port);
    int one = 1;

    for (int i = 0; i < nconns; i++) {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) exit(3);
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
            perror("http_sat connect");
            exit(4);
        }
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        conns[i].fd = fd;
        struct epoll_event ev = {.events = EPOLLIN, .data.ptr = &conns[i]};
        epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
        if (send_req(&conns[i], res->req_str, res->req_len) != 0) res->errors++;
    }

    uint64_t t0 = now_ns();
    struct epoll_event events[256];
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        int n = epoll_wait(ep, events, 256, 50);
        for (int i = 0; i < n; i++) {
            struct conn *c = (struct conn *)events[i].data.ptr;
            if (events[i].events & (EPOLLERR | EPOLLHUP)) {
                res->errors++;
                epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, NULL);
                close(c->fd);
                c->fd = -1;
                continue;
            }
            for (;;) {
                ssize_t r = recv(c->fd, rbuf, READ_BUF_SZ, 0);
                if (r < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    res->errors++;
                    break;
                }
                if (r == 0) {
                    res->errors++;
                    epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, NULL);
                    close(c->fd);
                    c->fd = -1;
                    break;
                }
                res->bytes += (uint64_t)r;
                size_t off = 0;
                size_t rem = (size_t)r;
                while (rem > 0) {
                    if (!c->header_done) {
                        size_t need = sizeof(c->hdr_buf) - c->hdr_len;
                        size_t take = rem < need ? rem : need;
                        memcpy(c->hdr_buf + c->hdr_len, rbuf + off, take);
                        size_t old_len = c->hdr_len;
                        c->hdr_len += take;
                        char *eoh = NULL;
                        for (size_t k = (old_len >= 3 ? old_len - 3 : 0); k + 3 < c->hdr_len; k++) {
                            if (c->hdr_buf[k] == '\r' && c->hdr_buf[k+1] == '\n' &&
                                c->hdr_buf[k+2] == '\r' && c->hdr_buf[k+3] == '\n') {
                                eoh = c->hdr_buf + k + 4;
                                break;
                            }
                        }
                        if (!eoh) {
                            off += take;
                            rem -= take;
                            continue;
                        }
                        size_t hdr_total = (size_t)(eoh - c->hdr_buf);
                        size_t consumed_from_buf = hdr_total - old_len;
                        off += consumed_from_buf;
                        rem -= consumed_from_buf;
                        size_t cl = 0;
                        if (parse_content_length(c->hdr_buf, hdr_total, &cl) != 0) cl = 0;
                        c->content_len = cl;
                        c->body_read = 0;
                        c->header_done = 1;
                    }
                    if (c->header_done) {
                        size_t left = c->content_len - c->body_read;
                        size_t take = rem < left ? rem : left;
                        c->body_read += take;
                        off += take;
                        rem -= take;
                        if (c->body_read == c->content_len) {
                            uint64_t lat_us = (now_ns() - c->req_start_ns) / 1000ull;
                            if (lat_us > HIST_MAX_US) lat_us = HIST_MAX_US;
                            res->hist[lat_us]++;
                            res->reqs++;
                            if (atomic_load_explicit(&g_stop, memory_order_relaxed)) {
                                break;
                            }
                            if (send_req(c, res->req_str, res->req_len) != 0) {
                                res->errors++;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
    res->actual_ns = now_ns() - t0;
    for (int i = 0; i < nconns; i++) {
        if (conns[i].fd >= 0) close(conns[i].fd);
    }
    close(ep);
    free(conns);
    free(rbuf);
    return NULL;
}

static double pct_us(const uint64_t *hist, uint64_t total, double p) {
    if (total == 0) return 0.0;
    uint64_t target = (uint64_t)((double)total * p / 100.0);
    if (target == 0) target = 1;
    uint64_t acc = 0;
    for (uint64_t i = 0; i <= HIST_MAX_US; i++) {
        acc += hist[i];
        if (acc >= target) return (double)i;
    }
    return (double)HIST_MAX_US;
}

int main(int argc, char **argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: %s <port> <threads> <conns_per_thread> <duration_s> <path>\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    struct sat_cfg cfg = {
        .port = atoi(argv[1]),
        .threads = atoi(argv[2]),
        .conns_per_thread = atoi(argv[3]),
        .duration_s = atoi(argv[4]),
        .path = argv[5],
        .bulk_mode = 0,
    };
    if (cfg.threads > 64) cfg.threads = 64;
    pthread_t th[64];
    struct thread_res res[64];
    memset(res, 0, sizeof(res));

    for (int i = 0; i < cfg.threads; i++) {
        res[i].cfg = &cfg;
        res[i].req_len = (size_t)snprintf(res[i].req_str, sizeof(res[i].req_str),
            "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n", cfg.path);
        pthread_create(&th[i], NULL, sat_thread, &res[i]);
    }
    sleep((unsigned int)cfg.duration_s);
    atomic_store_explicit(&g_stop, 1, memory_order_release);
    for (int i = 0; i < cfg.threads; i++) pthread_join(th[i], NULL);

    uint64_t tot_reqs = 0, tot_bytes = 0, tot_err = 0;
    uint64_t *hist = calloc(HIST_MAX_US + 1, sizeof(uint64_t));
    double avg_s = 0.0;
    for (int i = 0; i < cfg.threads; i++) {
        tot_reqs += res[i].reqs;
        tot_bytes += res[i].bytes;
        tot_err += res[i].errors;
        avg_s += (double)res[i].actual_ns / 1e9;
        for (uint64_t k = 0; k <= HIST_MAX_US; k++) hist[k] += res[i].hist[k];
        free(res[i].hist);
    }
    avg_s /= (double)cfg.threads;
    double rps = (double)tot_reqs / avg_s;
    double gbps = ((double)tot_bytes * 8.0) / (avg_s * 1e9);
    double gbs = (double)tot_bytes / (avg_s * 1e9);
    double p50 = pct_us(hist, tot_reqs, 50.0) / 1000.0;
    double p99 = pct_us(hist, tot_reqs, 99.0) / 1000.0;
    double p999 = pct_us(hist, tot_reqs, 99.9) / 1000.0;
    free(hist);
    printf("{\"rps\":%.1f,\"gbps\":%.2f,\"gbs\":%.2f,\"p50_ms\":%.3f,\"p99_ms\":%.3f,\"p999_ms\":%.3f,\"reqs\":%llu,\"bytes\":%llu,\"errors\":%llu}\n",
           rps, gbps, gbs, p50, p99, p999,
           (unsigned long long)tot_reqs, (unsigned long long)tot_bytes, (unsigned long long)tot_err);
    return 0;
}
EOF
"$CC_BIN" -O3 -march=native -pthread "$HTTP_SAT_C" -o "$HTTP_SAT_BIN"

# (e) Multi-threaded OpenSSL 3.5 + kTLS HTTPS bulk saturator (100 MB SSL_sendfile)
HTTPS_SAT_C="$WORKDIR/https_sat.c"
HTTPS_SAT_BIN="$WORKDIR/https_sat"
cat >"$HTTPS_SAT_C" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define READ_BUF_SZ (256 * 1024)

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

struct tls_res {
    int port;
    const char *path;
    SSL_CTX *ctx;
    uint64_t bytes;
    uint64_t reqs;
    uint64_t errors;
    uint64_t actual_ns;
    int ktls_rx;
};

static _Atomic int g_stop = 0;

static void *tls_thread(void *arg) {
    struct tls_res *res = (struct tls_res *)arg;
    char *rbuf = malloc(READ_BUF_SZ);
    if (!rbuf) exit(2);

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)res->port);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("https_sat connect");
        exit(3);
    }
    SSL *ssl = SSL_new(res->ctx);
    SSL_set_fd(ssl, fd);
    if (SSL_connect(ssl) != 1) {
        ERR_print_errors_fp(stderr);
        exit(4);
    }
    res->ktls_rx = (int)BIO_get_ktls_recv(SSL_get_rbio(ssl));

    char req[256];
    int req_len = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n", res->path);

    uint64_t t0 = now_ns();
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
        if (SSL_write(ssl, req, req_len) <= 0) {
            res->errors++;
            break;
        }
        // Read header + body
        size_t hdr_len = 0;
        char hdr[1024];
        size_t cl = 0;
        size_t body = 0;
        int hdr_done = 0;
        while (!atomic_load_explicit(&g_stop, memory_order_relaxed)) {
            int r = SSL_read(ssl, rbuf, READ_BUF_SZ);
            if (r <= 0) {
                res->errors++;
                goto done;
            }
            res->bytes += (uint64_t)r;
            size_t off = 0;
            size_t rem = (size_t)r;
            if (!hdr_done) {
                size_t need = sizeof(hdr) - hdr_len;
                size_t take = rem < need ? rem : need;
                memcpy(hdr + hdr_len, rbuf, take);
                size_t old = hdr_len;
                hdr_len += take;
                char *eoh = NULL;
                for (size_t k = (old >= 3 ? old - 3 : 0); k + 3 < hdr_len; k++) {
                    if (hdr[k] == '\r' && hdr[k+1] == '\n' && hdr[k+2] == '\r' && hdr[k+3] == '\n') {
                        eoh = hdr + k + 4;
                        break;
                    }
                }
                if (!eoh) continue;
                size_t htot = (size_t)(eoh - hdr);
                off = htot - old;
                rem -= off;
                const char *p = hdr;
                const char *end = hdr + htot;
                while (p < end) {
                    const char *nl = memchr(p, '\n', (size_t)(end - p));
                    size_t l = nl ? (size_t)(nl - p) : (size_t)(end - p);
                    if (l > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
                        const char *v = p + 15;
                        while (v < p + l && (*v == ' ' || *v == '\t')) v++;
                        cl = strtoull(v, NULL, 10);
                        break;
                    }
                    if (!nl) break;
                    p = nl + 1;
                }
                hdr_done = 1;
            }
            if (hdr_done) {
                body += rem;
                if (body >= cl) {
                    res->reqs++;
                    break;
                }
            }
        }
    }
done:
    res->actual_ns = now_ns() - t0;
    SSL_free(ssl);
    close(fd);
    free(rbuf);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s <port> <threads> <duration_s> <path>\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    int port = atoi(argv[1]);
    int threads = atoi(argv[2]);
    int dur = atoi(argv[3]);
    const char *path = argv[4];
    if (threads > 64) threads = 64;

    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
    SSL_CTX_set_options(ctx, SSL_OP_ENABLE_KTLS);
    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);

    pthread_t th[64];
    struct tls_res res[64];
    memset(res, 0, sizeof(res));
    for (int i = 0; i < threads; i++) {
        res[i].port = port;
        res[i].path = path;
        res[i].ctx = ctx;
        pthread_create(&th[i], NULL, tls_thread, &res[i]);
    }
    sleep((unsigned int)dur);
    atomic_store_explicit(&g_stop, 1, memory_order_release);
    for (int i = 0; i < threads; i++) pthread_join(th[i], NULL);

    uint64_t tot_bytes = 0, tot_reqs = 0, tot_err = 0;
    int ktls_rx_cnt = 0;
    double avg_s = 0.0;
    for (int i = 0; i < threads; i++) {
        tot_bytes += res[i].bytes;
        tot_reqs += res[i].reqs;
        tot_err += res[i].errors;
        ktls_rx_cnt += res[i].ktls_rx ? 1 : 0;
        avg_s += (double)res[i].actual_ns / 1e9;
    }
    avg_s /= (double)threads;
    double gbps = ((double)tot_bytes * 8.0) / (avg_s * 1e9);
    double gbs = (double)tot_bytes / (avg_s * 1e9);
    SSL_CTX_free(ctx);
    printf("{\"gbps\":%.2f,\"gbs\":%.2f,\"reqs\":%llu,\"bytes\":%llu,\"errors\":%llu,\"ktls_rx_threads\":%d}\n",
           gbps, gbs, (unsigned long long)tot_reqs, (unsigned long long)tot_bytes,
           (unsigned long long)tot_err, ktls_rx_cnt);
    return 0;
}
EOF
"$CC_BIN" -O3 -march=native -pthread "$HTTPS_SAT_C" -lssl -lcrypto -o "$HTTPS_SAT_BIN"

# ---------------------------------------------------------------------------
# 2. Fixtures & self-signed ECDSA cert
# ---------------------------------------------------------------------------
WWW="$WORKDIR/www"
mkdir -p "$WWW"
python3 -c "
import os
with open('$WWW/1k.bin', 'wb') as f:
    f.write(b'A' * 1024)
chunk = os.urandom(1024 * 1024)
with open('$WWW/100m.bin', 'wb') as f:
    for _ in range(100):
        f.write(chunk)
"
CERT="$WORKDIR/cert.pem"
KEY="$WORKDIR/key.pem"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 \
    -keyout "$KEY" -out "$CERT" -days 2 -nodes -subj "/CN=localhost" >/dev/null 2>&1

# Start shared backends: 28-worker HTTP upstream, Wisp TCP --source echo, 28-worker UDP echo
UP_PORT="$(free_port)"
"$UPSTREAM_BIN" "$UP_PORT" "$WORKERS" &
UP_PID=$!
BG_PIDS+=("$UP_PID")
wait_tcp_port "$UP_PORT"

WISP_SRC_PORT="$(free_port)"
"$HW_ECHO" --source "$WISP_SRC_PORT" >/dev/null &
SRC_PID=$!
BG_PIDS+=("$SRC_PID")
wait_tcp_port "$WISP_SRC_PORT"

UDP_PORT="$(free_port)"
"$UDP_ECHO_BIN" "$UDP_PORT" "$WORKERS" &
UDP_PID=$!
BG_PIDS+=("$UDP_PID")
sleep 0.2

start_hw_web() {
    local bin="$1"
    local http_port="$2"
    local https_port="$3"
    local conf="$4"
    cat >"$conf" <<EOF
upstream bench_up {
    server 127.0.0.1:$UP_PORT;
    keepalive 256;
}
server {
    listen $http_port;
    listen $https_port ssl;
    server_name _;
    ssl_certificate $CERT;
    ssl_certificate_key $KEY;
    site $WWW {
        preset static;
    }
    location /api/ {
        proxy_pass http://bench_up;
    }
}
EOF
    "$bin" \
        --host 127.0.0.1 \
        --port "$http_port" \
        --workers "$WORKERS" \
        --nginx-config "$conf" \
        --https-port "$https_port" \
        --webtransport-cert "$CERT" \
        --webtransport-key "$KEY" \
        --allow-loopback=on \
        --allow-direct-ip=on \
        --flood-protection=off \
        --reputation=off \
        --connections-limit-per-ip=0 \
        --connection-window-s=0 \
        --serve-webclient=off \
        --log-level=error >/dev/null 2>&1 &
    local pid=$!
    BG_PIDS+=("$pid")
    wait_tcp_port "$http_port"
    wait_tcp_port "$https_port"
    echo "$pid"
}

start_hw_wisp() {
    local bin="$1"
    local port="$2"
    local wt="$3"
    local extra=()
    if [[ "$wt" == "1" ]]; then
        extra+=(--webtransport=on --allow-udp=on --webtransport-cert "$CERT" --webtransport-key "$KEY")
    fi
    "$bin" \
        --host 127.0.0.1 \
        --port "$port" \
        --workers "$WORKERS" \
        --allow-loopback=on \
        --allow-direct-ip=on \
        --flood-protection=off \
        --reputation=off \
        --connections-limit-per-ip=0 \
        --connection-window-s=0 \
        --serve-webclient=off \
        --log-level=error \
        "${extra[@]}" >/dev/null 2>&1 &
    local pid=$!
    BG_PIDS+=("$pid")
    wait_tcp_port "$port"
    echo "$pid"
}

run_wisp_splice() {
    local port="$1"
    local nprocs="$WORKERS"
    local outdir="$WORKDIR/wisp-$$-$RANDOM"
    mkdir -p "$outdir"
    local pids=()
    for i in $(seq 1 "$nprocs"); do
        "$HW_PUMP" -s "ws://127.0.0.1:$port/" --v2 --mode down --streams 2 --duration "$DURATION" --settle-ms 100 \
            127.0.0.1 "$WISP_SRC_PORT" >"$outdir/$i.json" 2>/dev/null &
        pids+=($!)
    done
    for p in "${pids[@]}"; do wait "$p" || true; done
    python3 - "$outdir" <<'PY'
import glob, json, sys
files = glob.glob(sys.argv[1] + "/*.json")
tot_mib_s = 0.0
ok = 0
for f in files:
    try:
        d = json.loads(open(f).read().strip().splitlines()[-1])
        tot_mib_s += float(d.get("mib_s", 0.0))
        ok += 1
    except Exception:
        pass
gbs = tot_mib_s * 1048576.0 / 1e9
gbps = gbs * 8.0
print(json.dumps({"gbps": round(gbps, 2), "gbs": round(gbs, 2), "procs_ok": ok}))
PY
    rm -rf "$outdir"
}

run_wt_dgram() {
    local port="$1"
    local chunk="$2"
    local nprocs="$WORKERS"
    local outdir="$WORKDIR/wt-$$-$RANDOM"
    mkdir -p "$outdir"
    local pids=()
    for i in $(seq 1 "$nprocs"); do
        "$HW_PUMP" -s "https://127.0.0.1:$port/" --insecure --v2 --mode tp --udp \
            --streams 2 --chunk "$chunk" --inflight 64 --duration "$DURATION" \
            --warmup-ms 400 --drain-ms 400 \
            127.0.0.1 "$UDP_PORT" >"$outdir/$i.json" 2>/dev/null &
        pids+=($!)
    done
    for p in "${pids[@]}"; do wait "$p" || true; done
    python3 - "$outdir" "$DURATION" "$chunk" <<'PY'
import glob, json, sys
files = glob.glob(sys.argv[1] + "/*.json")
dur = float(sys.argv[2])
chunk = int(sys.argv[3])
tot_recv = 0
tot_sent = 0
tot_mib_s = 0.0
p99s = []
ok = 0
for f in files:
    try:
        lines = [l for l in open(f).read().splitlines() if l.strip().startswith("{")]
        d = json.loads(lines[-1])
        tot_recv += int(d.get("received", 0))
        tot_sent += int(d.get("sent", 0))
        tot_mib_s += float(d.get("mib_s", 0.0))
        if "p99_us" in d:
            p99s.append(float(d["p99_us"]))
        ok += 1
    except Exception:
        pass
# Each echoed datagram traverses client->server->echo->server->client (2 datagram forwards in server)
echo_mpps = (tot_recv / dur) / 1e6
fwd_mpps = (2.0 * tot_recv / dur) / 1e6
gbs = tot_mib_s * 1048576.0 / 1e9
# One-way echoed payload Gbps; bidirectional through server is 2x
gbps_1w = gbs * 8.0
gbps_bi = gbps_1w * 2.0
loss_pct = (100.0 * (tot_sent - tot_recv) / tot_sent) if tot_sent > 0 else 0.0
p99_ms = (sum(p99s) / len(p99s) / 1000.0) if p99s else 0.0
print(json.dumps({
    "echo_mpps": round(echo_mpps, 3),
    "fwd_mpps": round(fwd_mpps, 3),
    "gbps_1w": round(gbps_1w, 2),
    "gbps_bi": round(gbps_bi, 2),
    "loss_pct": round(loss_pct, 2),
    "p99_ms": round(p99_ms, 2),
    "procs_ok": ok
}))
PY
    rm -rf "$outdir"
}

RESULTS_JSONL="$WORKDIR/results.jsonl"
touch "$RESULTS_JSONL"

# Build rotated schedule: if COMPARE_STD=1 and ROUNDS=2 => std, zen4, zen4, std
SCHEDULE=()
if [[ "$COMPARE_STD" == "1" ]]; then
    for r in $(seq 1 "$ROUNDS"); do
        if (( r % 2 == 1 )); then
            SCHEDULE+=("std" "zen4")
        else
            SCHEDULE+=("zen4" "std")
        fi
    done
else
    for r in $(seq 1 "$ROUNDS"); do
        SCHEDULE+=("zen4")
    done
fi

echo ""
echo "=== Running Paired Rotated Gauntlet (${SCHEDULE[*]}) ==="

round_idx=0
for variant in "${SCHEDULE[@]}"; do
    round_idx=$((round_idx + 1))
    if [[ "$variant" == "std" ]]; then
        BIN="$BUILD_STD/holywisp"
    else
        BIN="$BUILD_ZEN4/holywisp"
    fi
    load_b="$(cat /proc/loadavg)"
    echo "--- Round $round_idx [$variant] (loadavg before: $load_b) ---"

    # Web workloads (1k static, 100M HTTP, 100M HTTPS kTLS, 256k proxy)
    HP="$(free_port)"
    HSP="$(free_port)"
    HWPID="$(start_hw_web "$BIN" "$HP" "$HSP" "$WORKDIR/hw-$round_idx.conf")"

    r_1k="$("$HTTP_SAT_BIN" "$HP" "$WORKERS" 16 "$DURATION" "/1k.bin")"
    echo "  1k_static   : $r_1k (rss=$(rss_mb_of "$HWPID") MiB)"

    r_100m_http="$("$HTTP_SAT_BIN" "$HP" "$WORKERS" 2 "$DURATION" "/100m.bin")"
    echo "  100m_http   : $r_100m_http (rss=$(rss_mb_of "$HWPID") MiB)"

    r_100m_https="$("$HTTPS_SAT_BIN" "$HSP" "$WORKERS" "$DURATION" "/100m.bin")"
    echo "  100m_https  : $r_100m_https (rss=$(rss_mb_of "$HWPID") MiB)"

    r_proxy256k="$("$HTTP_SAT_BIN" "$HP" "$WORKERS" 4 "$DURATION" "/api/bulk256k")"
    echo "  proxy_256k  : $r_proxy256k (rss=$(rss_mb_of "$HWPID") MiB)"

    stop_pid "$HWPID"

    # Wisp v2 TCP splice relay
    WP="$(free_port)"
    WPPID="$(start_hw_wisp "$BIN" "$WP" 0)"
    r_wisp="$(run_wisp_splice "$WP")"
    echo "  wisp_splice : $r_wisp (rss=$(rss_mb_of "$WPPID") MiB)"
    stop_pid "$WPPID"

    # QUIC/WebTransport datagram burst (1200 B & 64 B)
    WTP="$(free_port)"
    WTPID="$(start_hw_wisp "$BIN" "$WTP" 1)"
    r_wt_1200="$(run_wt_dgram "$WTP" 1200)"
    echo "  wt_dgram_1200: $r_wt_1200 (rss=$(rss_mb_of "$WTPID") MiB)"
    r_wt_64="$(run_wt_dgram "$WTP" 64)"
    echo "  wt_dgram_64  : $r_wt_64 (rss=$(rss_mb_of "$WTPID") MiB)"
    stop_pid "$WTPID"

    load_a="$(cat /proc/loadavg)"
    echo "  loadavg after: $load_a"

    python3 - "$variant" "$round_idx" "$r_1k" "$r_100m_http" "$r_100m_https" "$r_proxy256k" "$r_wisp" "$r_wt_1200" "$r_wt_64" "$load_b" "$load_a" >>"$RESULTS_JSONL" <<'PY'
import json, sys
print(json.dumps({
    "variant": sys.argv[1],
    "round": int(sys.argv[2]),
    "1k_static": json.loads(sys.argv[3]),
    "100m_http": json.loads(sys.argv[4]),
    "100m_https": json.loads(sys.argv[5]),
    "proxy_256k": json.loads(sys.argv[6]),
    "wisp_splice": json.loads(sys.argv[7]),
    "wt_dgram_1200": json.loads(sys.argv[8]),
    "wt_dgram_64": json.loads(sys.argv[9]),
    "load_before": sys.argv[10],
    "load_after": sys.argv[11],
}))
PY
done

# ---------------------------------------------------------------------------
# 3. Aggregated Summary
# ---------------------------------------------------------------------------
echo ""
echo "=== Aggregated Summary (median / max across rounds) ==="
python3 - "$RESULTS_JSONL" <<'PY'
import json, statistics, sys
rows = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
by_var = {}
for r in rows:
    by_var.setdefault(r["variant"], []).append(r)

def med(vals):
    return statistics.median(vals)

for v, rs in by_var.items():
    print(f"\nVariant: {v} ({len(rs)} rounds)")
    print(f"  1 KiB static HTTP/1.1  : {med([r['1k_static']['rps'] for r in rs]):,.0f} RPS (max {max(r['1k_static']['rps'] for r in rs):,.0f}) | p50 {med([r['1k_static']['p50_ms'] for r in rs]):.2f}ms | p99 {med([r['1k_static']['p99_ms'] for r in rs]):.2f}ms | p99.9 {med([r['1k_static']['p999_ms'] for r in rs]):.2f}ms")
    print(f"  100 MB HTTP sendfile   : {med([r['100m_http']['gbps'] for r in rs]):.2f} Gbps ({med([r['100m_http']['gbs'] for r in rs]):.2f} GB/s) | max {max(r['100m_http']['gbps'] for r in rs):.2f} Gbps")
    print(f"  100 MB HTTPS kTLS      : {med([r['100m_https']['gbps'] for r in rs]):.2f} Gbps ({med([r['100m_https']['gbs'] for r in rs]):.2f} GB/s) | max {max(r['100m_https']['gbps'] for r in rs):.2f} Gbps | ktls_rx_threads={rs[0]['100m_https']['ktls_rx_threads']}")
    print(f"  256 KiB spliced proxy  : {med([r['proxy_256k']['gbps'] for r in rs]):.2f} Gbps ({med([r['proxy_256k']['gbs'] for r in rs]):.2f} GB/s) | max {max(r['proxy_256k']['gbps'] for r in rs):.2f} Gbps | p99 {med([r['proxy_256k']['p99_ms'] for r in rs]):.2f}ms")
    print(f"  Wisp v2 TCP splice     : {med([r['wisp_splice']['gbps'] for r in rs]):.2f} Gbps ({med([r['wisp_splice']['gbs'] for r in rs]):.2f} GB/s) | max {max(r['wisp_splice']['gbps'] for r in rs):.2f} Gbps")
    print(f"  WT datagram (1200 B)   : {med([r['wt_dgram_1200']['fwd_mpps'] for r in rs]):.3f} Mpps fwd ({med([r['wt_dgram_1200']['echo_mpps'] for r in rs]):.3f} Mpps echo) | {med([r['wt_dgram_1200']['gbps_bi'] for r in rs]):.2f} Gbps bi ({med([r['wt_dgram_1200']['gbps_1w'] for r in rs]):.2f} Gbps 1w) | loss {med([r['wt_dgram_1200']['loss_pct'] for r in rs]):.2f}%")
    print(f"  WT datagram (64 B)     : {med([r['wt_dgram_64']['fwd_mpps'] for r in rs]):.3f} Mpps fwd ({med([r['wt_dgram_64']['echo_mpps'] for r in rs]):.3f} Mpps echo) | {med([r['wt_dgram_64']['gbps_bi'] for r in rs]):.2f} Gbps bi | loss {med([r['wt_dgram_64']['loss_pct'] for r in rs]):.2f}%")
PY

# ---------------------------------------------------------------------------
# 4. perf Top-10 CPU Hotspot Profile (Zen 4 native build at 28-thread saturation)
# ---------------------------------------------------------------------------
if [[ "$RUN_PERF" == "1" ]] && command -v perf >/dev/null 2>&1; then
    echo ""
    echo "=== perf Top-10 User-Space CPU Hotspots (Zen 4 native, 28 threads) ==="
    prof_one() {
        local label="$1"
        local pid="$2"
        local pdata="$WORKDIR/perf-$label.data"
        if perf record -q -F 999 -e cycles:u -p "$pid" -o "$pdata" -- sleep 3 2>/dev/null; then
            echo "--- perf top-10: $label ---"
            perf report --stdio --no-children --sort=symbol --percent-limit=0.5 -i "$pdata" 2>/dev/null \
                | awk '/^[[:space:]]+[0-9]+\.[0-9]+%/ {print; c++; if (c>=10) exit}'
        else
            echo "--- perf top-10: $label (perf record failed) ---"
        fi
    }

    HP="$(free_port)"
    HSP="$(free_port)"
    HWPID="$(start_hw_web "$BUILD_ZEN4/holywisp" "$HP" "$HSP" "$WORKDIR/hw-perf.conf")"

    "$HTTP_SAT_BIN" "$HP" "$WORKERS" 16 5 "/1k.bin" >/dev/null &
    LP=$!
    sleep 0.5
    prof_one "1k_static" "$HWPID"
    wait "$LP" || true

    "$HTTP_SAT_BIN" "$HP" "$WORKERS" 2 5 "/100m.bin" >/dev/null &
    LP=$!
    sleep 0.5
    prof_one "100m_http" "$HWPID"
    wait "$LP" || true

    "$HTTPS_SAT_BIN" "$HSP" "$WORKERS" 5 "/100m.bin" >/dev/null &
    LP=$!
    sleep 0.5
    prof_one "100m_https_ktls" "$HWPID"
    wait "$LP" || true

    "$HTTP_SAT_BIN" "$HP" "$WORKERS" 4 5 "/api/bulk256k" >/dev/null &
    LP=$!
    sleep 0.5
    prof_one "proxy_256k" "$HWPID"
    wait "$LP" || true

    stop_pid "$HWPID"

    WP="$(free_port)"
    WPPID="$(start_hw_wisp "$BUILD_ZEN4/holywisp" "$WP" 0)"
    (DURATION=5 run_wisp_splice "$WP" >/dev/null) &
    LP=$!
    sleep 0.8
    prof_one "wisp_v2_splice" "$WPPID"
    wait "$LP" || true
    stop_pid "$WPPID"

    WTP="$(free_port)"
    WTPID="$(start_hw_wisp "$BUILD_ZEN4/holywisp" "$WTP" 1)"
    (DURATION=5 run_wt_dgram "$WTP" 1200 >/dev/null) &
    LP=$!
    sleep 1.0
    prof_one "wt_dgram_1200" "$WTPID"
    wait "$LP" || true
    stop_pid "$WTPID"
fi

echo ""
echo "loadavg  : $(cat /proc/loadavg) (end)"
echo "=== Gauntlet complete ==="
