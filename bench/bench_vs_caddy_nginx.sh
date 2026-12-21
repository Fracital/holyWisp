#!/usr/bin/env bash
# bench/bench_vs_caddy_nginx.sh
#
# Reproducible, paired, rotated (A, B, B, A) head-to-head HTTP/HTTPS gauntlet
# comparing holyWisp vs Caddy (and gracefully skipping absent nginx/openresty)
# using wrk, recording /proc/loadavg before and after.
#
# Workloads:
#   (a) 1 KiB cached static HTTP/1.1      (wrk --latency -t$WRK_THREADS -c256 -d5s)
#   (b) 100 MB static HTTP & HTTPS (kTLS) (wrk -t$WRK_THREADS -c16 -d5s -> Gbps)
#   (c) Reverse proxy to C epoll backend  (ping RPS/p99 + 256 KiB bulk splice Gbps)
#   (d) Idle + active VmRSS footprint     (up to 10,000 keep-alive conns -> KiB/conn)
#   (e) Zero-downtime live reload         (wrk concurrent + SIGHUP / caddy reload)
#
# Environment overrides:
#   HOLYWISP_BIN  (default: ./build/release/holywisp)
#   CADDY_BIN     (default: /usr/bin/caddy)
#   WRK_BIN       (default: /usr/bin/wrk)
#   WORKERS       (default: 10, edge-parity 20 GbE saturation)
#   DURATION      (default: 5s)
#   MEM_CONNS     (default: 10000, clamped safely below ulimit -n)
#   TMP_PARENT    (default: /tmp)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

HOLYWISP_BIN="${HOLYWISP_BIN:-$REPO_ROOT/build/release/holywisp}"
CADDY_BIN="${CADDY_BIN:-/usr/bin/caddy}"
WRK_BIN="${WRK_BIN:-/usr/bin/wrk}"
WORKERS="${WORKERS:-10}"
DURATION="${DURATION:-5s}"
MEM_CONNS_REQ="${MEM_CONNS:-10000}"
TMP_PARENT="${TMP_PARENT:-/tmp}"
WRK_THREADS="${WRK_THREADS:-$WORKERS}"

for bin in "$HOLYWISP_BIN" "$CADDY_BIN" "$WRK_BIN"; do
    if [[ ! -x "$bin" ]]; then
        echo "error: required executable not found: $bin" >&2
        exit 1
    fi
done
for cmd in gcc openssl python3; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "error: required tool not found in PATH: $cmd" >&2
        exit 1
    fi
done

NGINX_BIN="$(command -v nginx || true)"
OPENRESTY_BIN="$(command -v openresty || true)"
if [[ -n "$NGINX_BIN" ]]; then
    echo "note: detected nginx at $NGINX_BIN (this gauntlet compares holywisp vs caddy)"
else
    echo "note: nginx not found on host; skipping nginx"
fi
if [[ -n "$OPENRESTY_BIN" ]]; then
    echo "note: detected openresty at $OPENRESTY_BIN (this gauntlet compares holywisp vs caddy)"
else
    echo "note: openresty not found on host; skipping openresty"
fi

# Clamp MEM_CONNS safely below ulimit -n.
ULIMIT_N="$(ulimit -n)"
MAX_SAFE_CONNS="$(( ULIMIT_N / 4 ))"
if [[ "$MAX_SAFE_CONNS" -lt 100 ]]; then
    MAX_SAFE_CONNS=100
fi
MEM_CONNS="$MEM_CONNS_REQ"
if [[ "$MEM_CONNS" -gt "$MAX_SAFE_CONNS" ]]; then
    MEM_CONNS="$MAX_SAFE_CONNS"
fi

WORKDIR="$(mktemp -d "$TMP_PARENT/hw-gauntlet.XXXXXX")"
RESULTS_FILE="$WORKDIR/results.jsonl"
touch "$RESULTS_FILE"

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

wait_port() {
    local port="$1"
    local tries=100
    for _ in $(seq 1 "$tries"); do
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
    echo "error: port $port did not open in time" >&2
    return 1
}

tree_rss_kb() {
    local root_pid="$1"
    python3 -c "
import os, subprocess
root = int('$root_pid')
pids = {root}
try:
    out = subprocess.check_output(['pgrep', '-P', str(root)], text=True)
    for line in out.splitlines():
        if line.strip().isdigit():
            pids.add(int(line.strip()))
except Exception:
    pass
total = 0
for p in pids:
    try:
        with open(f'/proc/{p}/status') as f:
            for line in f:
                if line.startswith('VmRSS:'):
                    total += int(line.split()[1])
                    break
    except OSError:
        pass
print(total)
"
}

# Lua script to emit exact p50/p99/p99.9 latencies in microseconds from wrk.
P999_LUA="$WORKDIR/p999.lua"
cat >"$P999_LUA" <<'EOF'
done = function(summary, latency, requests)
   io.write(string.format("P50_US: %.2f\n", latency:percentile(50.0)))
   io.write(string.format("P99_US: %.2f\n", latency:percentile(99.0)))
   io.write(string.format("P999_US: %.2f\n", latency:percentile(99.9)))
end
EOF

# Build fixtures in $WORKDIR/www and self-signed ECDSA cert.
WWW="$WORKDIR/www"
mkdir -p "$WWW"

python3 -c "
import os
with open('$WWW/1k.bin', 'wb') as f:
    f.write(b'A' * 1024)
# 100 MiB static file written in 1 MiB chunks.
chunk = os.urandom(1024 * 1024)
with open('$WWW/100m.bin', 'wb') as f:
    for _ in range(100):
        f.write(chunk)
"

CERT="$WORKDIR/cert.pem"
KEY="$WORKDIR/key.pem"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 \
    -keyout "$KEY" -out "$CERT" -days 2 -nodes -subj "/CN=localhost" >/dev/null 2>&1

# Compile tiny zero-bottleneck C epoll reverse-proxy echo backend.
# Supports:
#   GET /api/ping      -> 15-byte JSON response
#   GET /api/bulk256k  -> 256 KiB binary response (exercises >64 KiB splice path)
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

static const char RESP_PING[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/json\r\n"
    "Content-Length: 15\r\n"
    "Connection: keep-alive\r\n"
    "\r\n"
    "{\"status\":\"ok\"}";

static const char RESP_BULK_HEAD[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/octet-stream\r\n"
    "Content-Length: 262144\r\n"
    "Connection: keep-alive\r\n"
    "\r\n";

static char g_bulk_resp[sizeof(RESP_BULK_HEAD) - 1 + BULK_LEN];
static size_t g_bulk_resp_len = 0;

struct conn_tx {
    const char *buf;
    size_t len;
    size_t off;
};

static int g_port = 0;

static int flush_tx(int ep, int fd, struct conn_tx *tx) {
    while (tx->off < tx->len) {
        ssize_t w = send(fd, tx->buf + tx->off, tx->len - tx->off, MSG_NOSIGNAL);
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
    tx->buf = NULL;
    tx->len = 0;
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
        perror("bind/listen");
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
                    if (cfd >= MAX_FD) {
                        close(cfd);
                        continue;
                    }
                    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    txs[cfd].buf = NULL;
                    txs[cfd].len = 0;
                    txs[cfd].off = 0;
                    struct epoll_event cev = {.events = EPOLLIN, .data.fd = cfd};
                    epoll_ctl(ep, EPOLL_CTL_ADD, cfd, &cev);
                }
                continue;
            }
            if ((e & EPOLLOUT) && txs[fd].buf != NULL) {
                if (flush_tx(ep, fd, &txs[fd]) < 0) {
                    txs[fd].buf = NULL;
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    continue;
                }
            }
            if (e & (EPOLLERR | EPOLLHUP)) {
                txs[fd].buf = NULL;
                epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                close(fd);
                continue;
            }
            if (e & EPOLLIN) {
                ssize_t r = recv(fd, buf, sizeof(buf) - 1, 0);
                if (r <= 0) {
                    txs[fd].buf = NULL;
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    continue;
                }
                buf[r] = '\0';
                if (strstr(buf, "/api/bulk256k") != NULL) {
                    txs[fd].buf = g_bulk_resp;
                    txs[fd].len = g_bulk_resp_len;
                    txs[fd].off = 0;
                    if (flush_tx(ep, fd, &txs[fd]) < 0) {
                        txs[fd].buf = NULL;
                        epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                        close(fd);
                    }
                } else {
                    int reqs = 0;
                    for (ssize_t k = 0; k + 3 < r; k++) {
                        if (buf[k] == '\r' && buf[k + 1] == '\n' &&
                            buf[k + 2] == '\r' && buf[k + 3] == '\n') {
                            reqs++;
                        }
                    }
                    if (reqs == 0) reqs = 1;
                    for (int q = 0; q < reqs; q++) {
                        if (send(fd, RESP_PING, sizeof(RESP_PING) - 1, MSG_NOSIGNAL) <= 0) break;
                    }
                }
            }
        }
    }
    free(txs);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    signal(SIGPIPE, SIG_IGN);
    size_t hlen = sizeof(RESP_BULK_HEAD) - 1;
    memcpy(g_bulk_resp, RESP_BULK_HEAD, hlen);
    memset(g_bulk_resp + hlen, 'B', BULK_LEN);
    g_bulk_resp_len = hlen + BULK_LEN;

    g_port = atoi(argv[1]);
    int nworkers = argc >= 3 ? atoi(argv[2]) : 10;
    if (nworkers < 1) nworkers = 1;
    if (nworkers > 28) nworkers = 28;
    pthread_t th[28];
    for (int i = 0; i < nworkers; i++) pthread_create(&th[i], NULL, worker_main, NULL);
    for (int i = 0; i < nworkers; i++) pthread_join(th[i], NULL);
    return 0;
}
EOF
gcc -O2 -pthread "$UPSTREAM_C" -o "$UPSTREAM_BIN"

# Compile tiny C keep-alive connection holder for exact VmRSS measurement.
KEEPER_C="$WORKDIR/keeper.c"
KEEPER_BIN="$WORKDIR/keeper"
cat >"$KEEPER_C" <<'EOF'
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) return 1;
    signal(SIGPIPE, SIG_IGN);
    int port = atoi(argv[1]);
    int count = atoi(argv[2]);
    int active = atoi(argv[3]); // 1 = send 1 GET /1k.bin per conn and drain response
    const char req[] = "GET /1k.bin HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n";

    int *fds = calloc((size_t)count, sizeof(int));
    if (!fds) return 2;
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);

    int opened = 0;
    char rbuf[4096];
    for (int i = 0; i < count; i++) {
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) break;
        if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
            close(fd);
            break;
        }
        if (active) {
            if (send_all(fd, req, sizeof(req) - 1) == 0) {
                (void)recv(fd, rbuf, sizeof(rbuf), 0);
            }
        }
        fds[opened++] = fd;
    }
    printf("OPENED=%d\n", opened);
    fflush(stdout);
    // Wait until SIGTERM or stdin EOF.
    char c;
    while (read(STDIN_FILENO, &c, 1) > 0) {}
    for (int i = 0; i < opened; i++) close(fds[i]);
    free(fds);
    return 0;
}
EOF
gcc -O2 "$KEEPER_C" -o "$KEEPER_BIN"

# Start shared loopback echo backend.
UP_PORT="$(free_port)"
"$UPSTREAM_BIN" "$UP_PORT" "$WORKERS" &
UP_PID=$!
BG_PIDS+=("$UP_PID")
wait_port "$UP_PORT"

LOAD_BEFORE="$(cat /proc/loadavg)"
echo "=== holyWisp vs Caddy Gauntlet ==="
echo "holywisp : $HOLYWISP_BIN"
echo "caddy    : $CADDY_BIN ($("$CADDY_BIN" version))"
echo "wrk      : $WRK_BIN"
echo "workers  : $WORKERS | duration: $DURATION | mem_conns: $MEM_CONNS (ulimit -n=$ULIMIT_N)"
echo "loadavg  : $LOAD_BEFORE (before)"
echo ""

write_holywisp_conf() {
    local conf="$1"
    local http_port="$2"
    local https_port="$3"
    cat >"$conf" <<EOF
upstream bench_up {
    server 127.0.0.1:$UP_PORT;
    keepalive 128;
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
}

write_caddy_conf() {
    local conf="$1"
    local http_port="$2"
    local https_port="$3"
    local admin_port="$4"
    cat >"$conf" <<EOF
{
    admin 127.0.0.1:$admin_port
    auto_https off
}
http://127.0.0.1:$http_port {
    root * $WWW
    handle /api/* {
        reverse_proxy 127.0.0.1:$UP_PORT
    }
    handle {
        file_server
    }
}
https://127.0.0.1:$https_port {
    tls $CERT $KEY
    root * $WWW
    file_server
}
EOF
}

start_server() {
    local name="$1"
    local http_port="$2"
    local https_port="$3"
    local admin_port="$4"
    local conf="$5"
    if [[ "$name" == "holywisp" ]]; then
        write_holywisp_conf "$conf" "$http_port" "$https_port"
        "$HOLYWISP_BIN" \
            --host 127.0.0.1 \
            --port "$http_port" \
            --workers "$WORKERS" \
            --nginx-config "$conf" \
            --https-port "$https_port" \
            --webtransport-cert "$CERT" \
            --webtransport-key "$KEY" \
            --max-concurrent-connections "$(( MEM_CONNS + 2048 ))" \
            --max-concurrent-connections-per-ip "$(( MEM_CONNS + 2048 ))" \
            --max-handshakes-per-ip "$(( MEM_CONNS + 2048 ))" \
            --log-level error \
            >"$WORKDIR/${name}.out" 2>"$WORKDIR/${name}.err" &
    else
        write_caddy_conf "$conf" "$http_port" "$https_port" "$admin_port"
        GOMAXPROCS="$WORKERS" "$CADDY_BIN" run --config "$conf" --adapter caddyfile \
            >"$WORKDIR/${name}.out" 2>"$WORKDIR/${name}.err" &
    fi
    local pid=$!
    BG_PIDS+=("$pid")
    wait_port "$http_port"
    wait_port "$https_port"
    echo "$pid"
}

record_wrk_json() {
    local server="$1"
    local bench="$2"
    local round="$3"
    local wrk_out="$4"
    python3 -c '
import json, re, sys
server, bench, round_s, path = sys.argv[1:5]
text = open(path).read()

def to_ms(val, unit):
    v = float(val)
    if unit == "us": return v / 1000.0
    if unit == "s": return v * 1000.0
    return v

def to_mbs(val, unit):
    v = float(val)
    scale = {"B": 1/(1024*1024), "KB": 1/1024, "MB": 1.0, "GB": 1024.0}
    return v * scale[unit]

rps = 0.0
m = re.search(r"Requests/sec:\s+([0-9.]+)", text)
if m: rps = float(m.group(1))

mbs = 0.0
m = re.search(r"Transfer/sec:\s+([0-9.]+)(B|KB|MB|GB)", text)
if m: mbs = to_mbs(m.group(1), m.group(2))

gbps = (mbs * 1024 * 1024 * 8) / 1e9

pcts = {"50%": None, "99%": None, "99.9%": None}
for p in ("50%", "99%", "99.9%"):
    m = re.search(rf"^\s*{re.escape(p)}\s+([0-9.]+)(us|ms|s)", text, re.M)
    if m:
        pcts[p] = to_ms(m.group(1), m.group(2))
for label, key in (("P50_US", "50%"), ("P99_US", "99%"), ("P999_US", "99.9%")):
    m = re.search(rf"^{label}:\s*([0-9.]+)", text, re.M)
    if m:
        pcts[key] = float(m.group(1)) / 1000.0

errors = 0
for m in re.finditer(r"Non-2xx or 3xx responses:\s+(\d+)", text):
    errors += int(m.group(1))
for m in re.finditer(r"Socket errors:\s+connect\s+(\d+),\s+read\s+(\d+),\s+write\s+(\d+),\s+timeout\s+(\d+)", text):
    errors += sum(int(m.group(i)) for i in range(1, 5))

rec = {
    "server": server,
    "bench": bench,
    "round": int(round_s),
    "rps": rps,
    "mbs": mbs,
    "gbps": gbps,
    "p50_ms": pcts["50%"],
    "p99_ms": pcts["99%"],
    "p999_ms": pcts["99.9%"],
    "errors": errors,
}
print(json.dumps(rec))
' "$server" "$bench" "$round" "$wrk_out" >>"$RESULTS_FILE"
}

run_one_server_round() {
    local name="$1"
    local round="$2"
    local http_port https_port admin_port conf pid
    http_port="$(free_port)"
    https_port="$(free_port)"
    admin_port="$(free_port)"
    conf="$WORKDIR/${name}.r${round}.conf"

    pid="$(start_server "$name" "$http_port" "$https_port" "$admin_port" "$conf")"
    echo "[round $round] $name (pid=$pid, http=:$http_port, https=:$https_port)"

    local out="$WORKDIR/wrk.out"

    # Warmup briefly.
    "$WRK_BIN" -t2 -c32 -d1s "http://127.0.0.1:$http_port/1k.bin" >/dev/null 2>&1 || true

    # (a) 1 KiB cached static HTTP/1.1
    "$WRK_BIN" --latency -s "$P999_LUA" -t"$WRK_THREADS" -c256 -d"$DURATION" "http://127.0.0.1:$http_port/1k.bin" >"$out" 2>&1
    record_wrk_json "$name" "static_1k" "$round" "$out"

    # (b) 100 MB static HTTP and HTTPS (kTLS) throughput
    "$WRK_BIN" -t"$WRK_THREADS" -c16 -d"$DURATION" "http://127.0.0.1:$http_port/100m.bin" >"$out" 2>&1
    record_wrk_json "$name" "static_100m_http" "$round" "$out"

    "$WRK_BIN" -t"$WRK_THREADS" -c16 -d"$DURATION" "https://127.0.0.1:$https_port/100m.bin" >"$out" 2>&1
    record_wrk_json "$name" "static_100m_https" "$round" "$out"

    # (c) Reverse proxy to local C epoll echo backend (ping + 256 KiB splice bulk)
    "$WRK_BIN" --latency -s "$P999_LUA" -t"$WRK_THREADS" -c128 -d"$DURATION" "http://127.0.0.1:$http_port/api/ping" >"$out" 2>&1
    record_wrk_json "$name" "rproxy_ping" "$round" "$out"

    "$WRK_BIN" --latency -s "$P999_LUA" -t"$WRK_THREADS" -c64 -d"$DURATION" "http://127.0.0.1:$http_port/api/bulk256k" >"$out" 2>&1
    record_wrk_json "$name" "rproxy_bulk_256k" "$round" "$out"

    # (e) Zero-downtime live reload under concurrent wrk load (run before keeper holds thousands of fds)
    "$WRK_BIN" -t"$WRK_THREADS" -c64 -d"$DURATION" "http://127.0.0.1:$http_port/1k.bin" >"$out" 2>&1 &
    local wrk_pid=$!
    sleep 1.5
    if [[ "$name" == "holywisp" ]]; then
        kill -HUP "$pid" 2>/dev/null || true
    else
        "$CADDY_BIN" reload --config "$conf" --adapter caddyfile --address "127.0.0.1:$admin_port" >/dev/null 2>&1 || true
    fi
    wait "$wrk_pid" || true
    record_wrk_json "$name" "reload_1k" "$round" "$out"

    stop_pid "$pid"

    # (d) Fresh instance for clean idle + active VmRSS measurement
    pid="$(start_server "$name" "$http_port" "$https_port" "$admin_port" "$conf")"
    sleep 0.3
    local rss_base_kb rss_idle_kb rss_active_kb opened_idle opened_active
    rss_base_kb="$(tree_rss_kb "$pid")"

    # Idle keep-alive connections (0 requests sent)
    mkfifo "$WORKDIR/k_in_idle"
    "$KEEPER_BIN" "$http_port" "$MEM_CONNS" 0 <"$WORKDIR/k_in_idle" >"$WORKDIR/k_out_idle" &
    local k_pid=$!
    exec 3>"$WORKDIR/k_in_idle"
    for _ in $(seq 1 100); do
        grep -q '^OPENED=' "$WORKDIR/k_out_idle" 2>/dev/null && break
        sleep 0.1
    done
    sleep 0.3
    rss_idle_kb="$(tree_rss_kb "$pid")"
    opened_idle="$(sed -n 's/^OPENED=//p' "$WORKDIR/k_out_idle" | head -n1)"
    exec 3>&-
    wait "$k_pid" 2>/dev/null || true
    rm -f "$WORKDIR/k_in_idle" "$WORKDIR/k_out_idle"

    # Stop & restart cleanly for active VmRSS measurement
    stop_pid "$pid"
    pid="$(start_server "$name" "$http_port" "$https_port" "$admin_port" "$conf")"
    sleep 0.3
    local rss_active_base_kb
    rss_active_base_kb="$(tree_rss_kb "$pid")"

    mkfifo "$WORKDIR/k_in_act"
    "$KEEPER_BIN" "$http_port" "$MEM_CONNS" 1 <"$WORKDIR/k_in_act" >"$WORKDIR/k_out_act" &
    k_pid=$!
    exec 4>"$WORKDIR/k_in_act"
    for _ in $(seq 1 200); do
        grep -q '^OPENED=' "$WORKDIR/k_out_act" 2>/dev/null && break
        sleep 0.1
    done
    sleep 0.3
    rss_active_kb="$(tree_rss_kb "$pid")"
    opened_active="$(sed -n 's/^OPENED=//p' "$WORKDIR/k_out_act" | head -n1)"
    exec 4>&-
    wait "$k_pid" 2>/dev/null || true
    rm -f "$WORKDIR/k_in_act" "$WORKDIR/k_out_act"

    stop_pid "$pid"

    python3 -c '
import json, sys
server, round_s, base, idle, act_base, act, oi, oa = sys.argv[1:9]
oi = max(int(oi or 0), 1)
oa = max(int(oa or 0), 1)
print(json.dumps({
    "server": server,
    "bench": "mem_rss",
    "round": int(round_s),
    "rss_base_kb": int(base),
    "rss_idle_kb": int(idle),
    "rss_idle_per_conn_kb": (int(idle) - int(base)) / oi,
    "rss_idle_total_per_conn_kb": int(idle) / oi,
    "opened_idle": int(oi),
    "rss_active_base_kb": int(act_base),
    "rss_active_kb": int(act),
    "rss_active_per_conn_kb": (int(act) - int(act_base)) / oa,
    "rss_active_total_per_conn_kb": int(act) / oa,
    "opened_active": int(oa),
}))
' "$name" "$round" "$rss_base_kb" "$rss_idle_kb" "$rss_active_base_kb" "$rss_active_kb" "$opened_idle" "$opened_active" >>"$RESULTS_FILE"
}

# Paired, rotated A, B, B, A schedule.
ORDER=(holywisp caddy caddy holywisp)
for i in "${!ORDER[@]}"; do
    run_one_server_round "${ORDER[$i]}" "$(( i + 1 ))"
done

LOAD_AFTER="$(cat /proc/loadavg)"
echo ""
echo "loadavg  : $LOAD_AFTER (after)"
echo ""

# Print crisp Markdown comparison table.
python3 - "$RESULTS_FILE" <<'PY'
import json, statistics, sys

rows = [json.loads(line) for line in open(sys.argv[1]) if line.strip()]

def vals(server, bench, key):
    return [r[key] for r in rows if r["server"] == server and r["bench"] == bench and r.get(key) is not None]

def mean(xs):
    return statistics.mean(xs) if xs else 0.0

def fmt_delta(hw, cd, higher_is_better=True):
    if cd == 0:
        return "n/a"
    ratio = hw / cd
    if higher_is_better:
        pct = ((hw - cd) / cd) * 100.0
        return f"{ratio:.2f}x ({pct:+.1f}%)"
    else:
        pct = ((hw - cd) / cd) * 100.0
        return f"{ratio:.2f}x ({pct:+.1f}%)"

print("| metric | holywisp | caddy | delta |")
print("|---|---:|---:|---:|")

specs = [
    ("static_1k", "rps", "1 KiB static RPS", "{:,.0f}", True),
    ("static_1k", "mbs", "1 KiB static MB/s", "{:,.1f}", True),
    ("static_1k", "p50_ms", "1 KiB static p50 (ms)", "{:.2f}", False),
    ("static_1k", "p99_ms", "1 KiB static p99 (ms)", "{:.2f}", False),
    ("static_1k", "p999_ms", "1 KiB static p99.9 (ms)", "{:.2f}", False),
    ("static_100m_http", "gbps", "100 MB HTTP (Gbps)", "{:.2f}", True),
    ("static_100m_https", "gbps", "100 MB HTTPS kTLS (Gbps)", "{:.2f}", True),
    ("rproxy_ping", "rps", "Reverse proxy ping RPS", "{:,.0f}", True),
    ("rproxy_ping", "p99_ms", "Reverse proxy ping p99 (ms)", "{:.2f}", False),
    ("rproxy_bulk_256k", "gbps", "Reverse proxy 256 KiB (Gbps)", "{:.2f}", True),
    ("rproxy_bulk_256k", "rps", "Reverse proxy 256 KiB RPS", "{:,.0f}", True),
    ("rproxy_bulk_256k", "p99_ms", "Reverse proxy 256 KiB p99 (ms)", "{:.2f}", False),
    ("mem_rss", "rss_base_kb", "Base VmRSS (KiB)", "{:,.0f}", False),
    ("mem_rss", "rss_idle_per_conn_kb", "Idle delta VmRSS (KiB/conn)", "{:.2f}", False),
    ("mem_rss", "rss_idle_total_per_conn_kb", "Idle total VmRSS (KiB/conn)", "{:.2f}", False),
    ("mem_rss", "rss_active_per_conn_kb", "Active delta VmRSS (KiB/conn)", "{:.2f}", False),
    ("mem_rss", "rss_active_total_per_conn_kb", "Active total VmRSS (KiB/conn)", "{:.2f}", False),
]

for bench, key, label, fmt, hib in specs:
    hw = mean(vals("holywisp", bench, key))
    cd = mean(vals("caddy", bench, key))
    print(f"| {label} | {fmt.format(hw)} | {fmt.format(cd)} | {fmt_delta(hw, cd, hib)} |")

hw_err = sum(vals("holywisp", "reload_1k", "errors"))
cd_err = sum(vals("caddy", "reload_1k", "errors"))
hw_rel_rps = mean(vals("holywisp", "reload_1k", "rps"))
cd_rel_rps = mean(vals("caddy", "reload_1k", "rps"))
print(f"| Live reload RPS | {hw_rel_rps:,.0f} | {cd_rel_rps:,.0f} | {fmt_delta(hw_rel_rps, cd_rel_rps, True)} |")
print(f"| Live reload errors (2 rounds sum) | {hw_err:.0f} | {cd_err:.0f} | target: 0 |")
PY
