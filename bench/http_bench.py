#!/usr/bin/env python3
"""
bench/http_bench.py - paired, rotated HTTP/HTTPS web server benchmark: holyWisp vs nginx vs Caddy.

Runs 3 rotated rounds of 5s wrk benchmarks across 5 real web server workloads:
  1. static_4k      : HTTP/1.1 4 KiB static HTML (L1 / open_file_cache)
  2. static_gz_64k  : HTTP/1.1 64 KiB JS with precompressed .gz sidecar
  3. static_1m      : HTTP/1.1 1 MiB binary streaming (sendfile)
  4. rproxy_ping    : HTTP/1.1 reverse proxy (keep-alive to a fast C epoll upstream)
  5. https_4k       : HTTPS (TLS 1.3) 4 KiB static HTML

Also records steady-state RSS (MiB, master + all workers) and binary size (MiB), plus system
loadavg, CPU, kernel, and server versions. Writes JSON to bench/results/http/results.json.
"""
import argparse
import gzip
import json
import os
import pathlib
import platform
import re
import shutil
import signal
import socket
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_DIR = ROOT / "bench" / "results" / "http"

UPSTREAM_C = r"""
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

static const char RESP[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/json\r\n"
    "Content-Length: 15\r\n"
    "Connection: keep-alive\r\n"
    "\r\n"
    "{\"status\":\"ok\"}";

static int g_port = 0;

static void *worker_main(void *arg) {
    (void)arg;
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
    struct epoll_event events[256];
    char buf[4096];
    for (;;) {
        int n = epoll_wait(ep, events, 256, -1);
        for (int i = 0; i < n; i++) {
            int fd = events[i].data.fd;
            if (fd == lfd) {
                for (;;) {
                    int cfd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (cfd < 0) break;
                    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    struct epoll_event cev = {.events = EPOLLIN, .data.fd = cfd};
                    epoll_ctl(ep, EPOLL_CTL_ADD, cfd, &cev);
                }
            } else {
                ssize_t r = recv(fd, buf, sizeof(buf), 0);
                if (r <= 0) {
                    epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
                    close(fd);
                    continue;
                }
                // Count pipelined or single HTTP requests by "\r\n\r\n" terminators.
                int reqs = 0;
                for (ssize_t k = 0; k + 3 < r; k++) {
                    if (buf[k] == '\r' && buf[k + 1] == '\n' && buf[k + 2] == '\r' && buf[k + 3] == '\n') {
                        reqs++;
                    }
                }
                if (reqs == 0) reqs = 1;
                for (int q = 0; q < reqs; q++) {
                    ssize_t w = send(fd, RESP, sizeof(RESP) - 1, MSG_NOSIGNAL);
                    if (w <= 0) break;
                }
            }
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    signal(SIGPIPE, SIG_IGN);
    g_port = atoi(argv[1]);
    int nworkers = argc >= 3 ? atoi(argv[2]) : 4;
    pthread_t th[16];
    if (nworkers > 16) nworkers = 16;
    for (int i = 0; i < nworkers; i++) pthread_create(&th[i], NULL, worker_main, NULL);
    for (int i = 0; i < nworkers; i++) pthread_join(th[i], NULL);
    return 0;
}
"""


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def wait_port(port, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.05)
    return False


def tree_rss_mib(pid):
    """Sum VmRSS across pid and all its descendant processes."""
    pids = {pid}
    try:
        out = subprocess.check_output(["pgrep", "-P", str(pid)], text=True)
        for line in out.splitlines():
            if line.strip().isdigit():
                pids.add(int(line.strip()))
    except subprocess.CalledProcessError:
        pass
    total_kb = 0
    for p in pids:
        try:
            with open(f"/proc/{p}/status") as f:
                for line in f:
                    if line.startswith("VmRSS:"):
                        total_kb += int(line.split()[1])
                        break
        except OSError:
            pass
    return round(total_kb / 1024.0, 2)


def parse_wrk(output):
    rps = None
    tp_mibs = None
    p50_ms = None
    p99_ms = None
    errors = 0

    m = re.search(r"Requests/sec:\s+([0-9.]+)", output)
    if m:
        rps = float(m.group(1))
    m = re.search(r"Transfer/sec:\s+([0-9.]+)(B|KB|MB|GB)", output)
    if m:
        v = float(m.group(1))
        unit = m.group(2)
        scale = {"B": 1 / (1024 * 1024), "KB": 1 / 1024, "MB": 1.0, "GB": 1024.0}[unit]
        tp_mibs = v * scale
    for pct, name in [("50%", "p50"), ("99%", "p99")]:
        m = re.search(rf"^\s*{pct}\s+([0-9.]+)(us|ms|s)", output, re.M)
        if m:
            v = float(m.group(1))
            unit = m.group(2)
            ms = v / 1000.0 if unit == "us" else (v * 1000.0 if unit == "s" else v)
            if name == "p50":
                p50_ms = ms
            else:
                p99_ms = ms
    for m in re.finditer(r"Non-2xx or 3xx responses:\s+(\d+)", output):
        errors += int(m.group(1))
    for m in re.finditer(r"Socket errors:\s+connect\s+(\d+),\s+read\s+(\d+),\s+write\s+(\d+),\s+timeout\s+(\d+)", output):
        errors += sum(int(m.group(i)) for i in range(1, 5))

    return {"rps": rps, "mib_s": tp_mibs, "p50_ms": p50_ms, "p99_ms": p99_ms, "errors": errors}


def run_wrk(url, threads, conns, duration, headers=None):
    cmd = ["wrk", f"-t{threads}", f"-c{conns}", f"-d{duration}s", "--latency"]
    for h in headers or []:
        cmd += ["-H", h]
    cmd.append(url)
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    res = parse_wrk(proc.stdout + "\n" + proc.stderr)
    if res["rps"] is None:
        raise RuntimeError(f"wrk failed for {url}:\n{proc.stdout}\n{proc.stderr}")
    return res


def setup_fixtures(tmp):
    www = tmp / "www"
    www.mkdir()
    # 4 KiB HTML
    html_body = "<!doctype html><html><head><title>bench</title></head><body>" + ("x" * 4000) + "</body></html>\n"
    (www / "index.html").write_text(html_body)

    # 64 KiB JS + precompressed .gz
    js_body = ("export const f=(x)=>x+1; // " + ("abcdefghij0123456789" * 4) + "\n") * 600
    js_bytes = js_body.encode()[:65536]
    (www / "app.js").write_bytes(js_bytes)
    (www / "app.js.gz").write_bytes(gzip.compress(js_bytes, compresslevel=9))

    # 1 MiB binary
    blob = os.urandom(1024 * 1024)
    (www / "blob.bin").write_bytes(blob)

    # Self-signed ECDSA P-256 cert for localhost HTTPS benchmarks
    cert = tmp / "cert.pem"
    key = tmp / "key.pem"
    subprocess.run(
        [
            "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
            "-keyout", str(key), "-out", str(cert), "-days", "2", "-nodes",
            "-subj", "/CN=localhost",
        ],
        check=True,
        capture_output=True,
    )
    return www, cert, key


def start_server(name, tmp, www, cert, key, http_port, https_port, up_port, workers, hw_bin):
    if name == "holywisp":
        conf = tmp / "holywisp.conf"
        conf.write_text(
            f"upstream bench_up {{\n"
            f"    server 127.0.0.1:{up_port};\n"
            f"    keepalive 128;\n"
            f"}}\n"
            f"server {{\n"
            f"    listen {http_port};\n"
            f"    listen {https_port} ssl;\n"
            f"    server_name _;\n"
            f"    ssl_certificate {cert};\n"
            f"    ssl_certificate_key {key};\n"
            f"    site {www} {{\n"
            f"        preset static;\n"
            f"    }}\n"
            f"    location /api/ {{\n"
            f"        proxy_pass http://bench_up;\n"
            f"    }}\n"
            f"}}\n"
        )
        cmd = [
            str(hw_bin),
            "--host", "127.0.0.1",
            "--port", str(http_port),
            "--workers", str(workers),
            "--nginx-config", str(conf),
            "--https-port", str(https_port),
            "--webtransport-cert", str(cert),
            "--webtransport-key", str(key),
            "--log-level", "error",
        ]
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    elif name == "nginx":
        conf = tmp / "nginx.conf"
        pidfile = tmp / "nginx.pid"
        body_tmp = tmp / "ng_body"
        proxy_tmp = tmp / "ng_proxy"
        body_tmp.mkdir(exist_ok=True)
        proxy_tmp.mkdir(exist_ok=True)
        conf.write_text(
            f"worker_processes {workers};\n"
            f"daemon off;\n"
            f"pid {pidfile};\n"
            f"error_log /dev/null crit;\n"
            f"events {{\n"
            f"    worker_connections 4096;\n"
            f"    multi_accept on;\n"
            f"}}\n"
            f"http {{\n"
            f"    access_log off;\n"
            f"    sendfile on;\n"
            f"    tcp_nopush on;\n"
            f"    tcp_nodelay on;\n"
            f"    keepalive_timeout 65;\n"
            f"    keepalive_requests 100000;\n"
            f"    open_file_cache max=1024 inactive=60s;\n"
            f"    open_file_cache_valid 60s;\n"
            f"    open_file_cache_min_uses 1;\n"
            f"    gzip_static on;\n"
            f"    client_body_temp_path {body_tmp};\n"
            f"    proxy_temp_path {proxy_tmp};\n"
            f"    upstream bench_up {{\n"
            f"        server 127.0.0.1:{up_port};\n"
            f"        keepalive 128;\n"
            f"    }}\n"
            f"    server {{\n"
            f"        listen 127.0.0.1:{http_port} reuseport;\n"
            f"        listen 127.0.0.1:{https_port} ssl reuseport;\n"
            f"        ssl_certificate {cert};\n"
            f"        ssl_certificate_key {key};\n"
            f"        ssl_protocols TLSv1.2 TLSv1.3;\n"
            f"        root {www};\n"
            f"        location /api/ {{\n"
            f"            proxy_pass http://bench_up;\n"
            f"            proxy_http_version 1.1;\n"
            f"            proxy_set_header Connection \"\";\n"
            f"        }}\n"
            f"    }}\n"
            f"}}\n"
        )
        proc = subprocess.Popen(["/usr/sbin/nginx", "-c", str(conf)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    elif name == "caddy":
        conf = tmp / "Caddyfile"
        conf.write_text(
            f"{{\n"
            f"    admin off\n"
            f"    auto_https off\n"
            f"}}\n"
            f"http://127.0.0.1:{http_port} {{\n"
            f"    root * {www}\n"
            f"    handle /api/* {{\n"
            f"        reverse_proxy 127.0.0.1:{up_port}\n"
            f"    }}\n"
            f"    handle {{\n"
            f"        file_server {{\n"
            f"            precompressed gzip\n"
            f"        }}\n"
            f"    }}\n"
            f"}}\n"
            f"https://127.0.0.1:{https_port} {{\n"
            f"    tls {cert} {key}\n"
            f"    root * {www}\n"
            f"    handle {{\n"
            f"        file_server {{\n"
            f"            precompressed gzip\n"
            f"        }}\n"
            f"    }}\n"
            f"}}\n"
        )
        env = os.environ.copy()
        env["GOMAXPROCS"] = str(workers)
        env["HOME"] = str(tmp)
        proc = subprocess.Popen(
            ["/usr/bin/caddy", "run", "--config", str(conf), "--adapter", "caddyfile"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=env,
        )
    else:
        raise ValueError(name)

    if not wait_port(http_port) or not wait_port(https_port):
        out, err = proc.communicate(timeout=2)
        raise RuntimeError(f"{name} failed to start on {http_port}/{https_port}:\n{out.decode()}\n{err.decode()}")
    return proc


def stop_proc(proc):
    if proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=2)


def get_versions(hw_bin):
    vers = {}
    try:
        vers["holywisp"] = subprocess.check_output([str(hw_bin), "--version"], text=True).strip()
    except Exception:
        vers["holywisp"] = "holyWisp"
    try:
        out = subprocess.run(["/usr/sbin/nginx", "-v"], capture_output=True, text=True).stderr.strip()
        vers["nginx"] = out.replace("nginx version: ", "")
    except Exception:
        vers["nginx"] = "nginx"
    try:
        vers["caddy"] = "caddy " + subprocess.check_output(["/usr/bin/caddy", "version"], text=True).strip().split()[0]
    except Exception:
        vers["caddy"] = "caddy"
    return vers


def bin_size_mib(path):
    return round(os.path.getsize(path) / (1024 * 1024), 2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--duration", type=int, default=5)
    ap.add_argument("--workers", type=int, default=8)
    ap.add_argument("--wrk-threads", type=int, default=8)
    ap.add_argument("--hw-bin", default=str(ROOT / "build" / "release" / "holywisp"))
    ap.add_argument("--out", default=str(OUT_DIR / "results.json"))
    args = ap.parse_args()

    hw_bin = pathlib.Path(args.hw_bin).resolve()
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="hw-http-bench-") as td:
        tmp = pathlib.Path(td)
        www, cert, key = setup_fixtures(tmp)

        # Build fast C epoll upstream
        up_src = tmp / "up.c"
        up_bin = tmp / "up"
        up_src.write_text(UPSTREAM_C)
        subprocess.run(["gcc", "-O2", "-pthread", str(up_src), "-o", str(up_bin)], check=True)
        up_port = free_port()
        up_proc = subprocess.Popen([str(up_bin), str(up_port), str(args.workers)])
        if not wait_port(up_port):
            raise RuntimeError("upstream failed to start")

        servers = ["holywisp", "nginx", "caddy"]
        scenarios = [
            ("static_4k", "http", "/index.html", 128, None),
            ("static_gz_64k", "http", "/app.js", 128, ["Accept-Encoding: gzip"]),
            ("static_1m", "http", "/blob.bin", 64, None),
            ("rproxy_ping", "http", "/api/ping", 128, None),
            ("https_4k", "https", "/index.html", 128, None),
        ]

        raw = {s: {sc[0]: [] for sc in scenarios} for s in servers}
        rss = {s: [] for s in servers}
        load_start = os.getloadavg()

        try:
            for r in range(args.rounds):
                order = servers[r % len(servers):] + servers[:r % len(servers)]
                print(f"=== Round {r + 1}/{args.rounds} order={order} ===", flush=True)
                for s in order:
                    hp = free_port()
                    sp = free_port()
                    proc = start_server(s, tmp, www, cert, key, hp, sp, up_port, args.workers, hw_bin)
                    try:
                        # Short warmup
                        run_wrk(f"http://127.0.0.1:{hp}/index.html", 4, 32, 1)
                        for sc_name, scheme, path, conns, hdrs in scenarios:
                            port = sp if scheme == "https" else hp
                            url = f"{scheme}://127.0.0.1:{port}{path}"
                            res = run_wrk(url, args.wrk_threads, conns, args.duration, hdrs)
                            raw[s][sc_name].append(res)
                            print(
                                f"  [{s:8s}] {sc_name:14s}: {res['rps']:10.0f} req/s  "
                                f"{res['mib_s']:7.1f} MiB/s  p99={res['p99_ms'] or 0:6.2f} ms  err={res['errors']}",
                                flush=True,
                            )
                        rss[s].append(tree_rss_mib(proc.pid))
                    finally:
                        stop_proc(proc)
                        time.sleep(0.2)
        finally:
            stop_proc(up_proc)

    load_end = os.getloadavg()
    summary = {}
    for s in servers:
        summary[s] = {"rss_mib": round(statistics.median(rss[s]), 2)}
        for sc_name, *_ in scenarios:
            runs = raw[s][sc_name]
            summary[s][sc_name] = {
                "rps": round(statistics.median(x["rps"] for x in runs), 1),
                "mib_s": round(statistics.median(x["mib_s"] for x in runs), 2),
                "p50_ms": round(statistics.median(x["p50_ms"] for x in runs if x["p50_ms"] is not None), 2),
                "p99_ms": round(statistics.median(x["p99_ms"] for x in runs if x["p99_ms"] is not None), 2),
                "errors": sum(x["errors"] for x in runs),
            }

    cpu_model = "unknown"
    try:
        for line in open("/proc/cpuinfo"):
            if line.startswith("model name"):
                cpu_model = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass

    result = {
        "date": time.strftime("%Y-%m-%d"),
        "env": {
            "host": platform.node(),
            "kernel": platform.release(),
            "cpu": cpu_model,
            "cpus": os.cpu_count(),
            "workers": args.workers,
            "wrk_threads": args.wrk_threads,
            "rounds": args.rounds,
            "duration_s": args.duration,
            "load_start": [round(x, 2) for x in load_start],
            "load_end": [round(x, 2) for x in load_end],
        },
        "versions": get_versions(hw_bin),
        "binary_mib": {
            "holywisp": bin_size_mib(hw_bin),
            "nginx": bin_size_mib("/usr/sbin/nginx"),
            "caddy": bin_size_mib("/usr/bin/caddy"),
        },
        "summary": summary,
        "raw": raw,
    }

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(result, indent=2) + "\n")
    print(f"\nWrote {out_path}")


if __name__ == "__main__":
    main()
