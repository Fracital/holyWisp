#!/usr/bin/env python3
"""
bench/run.py - drive every Wisp server through the same scenarios and record the numbers.

Methodology follows wispmark: one TCP echo service on loopback, a Wisp server in front of it,
clients pumping data through streams to the echo port; the metric is bytes that crossed the echo
port per second (one direction), measured by the echo service itself so it is independent of the
client. On top of that the harness samples the server process's CPU time over the measurement window,
cgroup memory and pressure, host load, and the process-lifetime peak RSS at the end of each run.

    python3 -I bench/run.py [--duration 10] [--repeats 3] [--only SERVER,...] [--scenarios NAME,...]
                            [--out bench/results/<timestamp>] [--any-cpus] [--netem SPEC]

The scenarios are sized for an 8-CPU host (BENCH_CPUS); on any other the harness refuses to start.

UDP scenarios (kind=udp) relay Wisp UDP streams to the echo service's UDP port and take their
delivered rate and loss from the pump; WebTransport scenarios run holyWisp alone (see SERVERS'
"features" and README.md). --netem runs the whole matrix inside `unshare -Urn` with a delay and loss
on the path between the clients and the server (see netem_setup).
"""
import argparse
import hashlib
import json
import os
import pathlib
import re
import shlex
import signal
import socket
import statistics
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = pathlib.Path(os.environ.get("BENCH_SRC", ROOT.parent))  # where the other servers are checked out
BENCH_BIN = ROOT / "build" / "bench"
WISP_PORT = 16401
ECHO_PORT = 16402
ECHO_PORTS = 8  # the echo service listens on this many consecutive ports (see the churn scenario)
# The scenarios are sized for a host with this many CPUs, which the servers, the clients and the
# echo service share: the widest row is 8 connections. Every server starts one worker per CPU it
# sees, and holyWisp and wisp-server-python count the online CPUs rather than their affinity, so an
# 8-CPU host means an 8-CPU VM or container, not taskset on a bigger one.
BENCH_CPUS = 8
# Some container cgroup namespaces hide the parent's memory limit. An operator can supply it.
BENCH_MEMORY_LIMIT = None
BENCH_MEMORY_CGROUP = None

# ------------------------------------------------------------------------------------- servers
# Every server gets its "speed" profile: loopback + literal-IP egress allowed (the echo is at
# 127.0.0.1), flood protection, reputation and per-IP connection limits off, error-level logging,
# default worker count (= CPUs for every server).
#
# "features" lists what a server can do beyond TCP over a WebSocket, each with the arguments it
# needs: a scenario that "needs" a feature runs only on servers listing it, otherwise it is skipped
# (not DNF). UDP stream support alone does not guarantee a one-datagram round trip: epoxy-server
# buffers its UDP replies, so it runs UDP throughput (many datagrams in flight) but not UDP RTT.
# Both wispurrs, finalwisp and wisp-server-python have UDP on in their bench config/defaults.
# holyWisp additionally implements WebTransport and UDP DATA over QUIC datagrams where they fit.
HW_UDP = ["--allow-udp=on"]
HW_WT = HW_UDP + ["--webtransport=on"]

HW_COMMON = ["--port", str(WISP_PORT), "--allow-loopback=on", "--allow-direct-ip=on", "--flood-protection=off",
             "--reputation=off", "--connections-limit-per-ip=0", "--connection-window-s=0",
             "--serve-webclient=off", "--log-level=error"]

SERVERS = {
    "holywisp": {
        # The shipped defaults (16 MiB per-stream queue, so an 8-packet CONTINUE window for 1 MiB
        # packets; kernel socket buffers), only the permission flags added.
        "label": "holyWisp (C11)",
        "cmd": [str(ROOT / "build/release/holywisp")] + HW_COMMON,
        "version": [str(ROOT / "build/release/holywisp"), "--version"],
        "features": {"tcp-1m": [], "udp": HW_UDP, "udp-rtt": HW_UDP, "webtransport": HW_WT, "webtransport-udp": HW_WT},
    },
    "holywisp-sockbuf": {
        # Same, plus the 32 MiB socket buffers wispurr's bench config asks for (socketBufferSize).
        "label": "holyWisp (C11, 32 MiB socket buffers)",
        "cmd": [str(ROOT / "build/release/holywisp")] + HW_COMMON + ["--socket-buffer-size=33554432"],
        "features": {"tcp-1m": [], "udp": HW_UDP, "udp-rtt": HW_UDP},
    },
    "holywisp-exp": {
        # A/B slot: the binary named by HW_EXP_BIN (an experimental build), same flags as holywisp.
        "label": "holyWisp (experimental build)",
        "cmd": [os.environ.get("HW_EXP_BIN", str(ROOT / "build/exp/holywisp"))] + HW_COMMON,
        "features": {"tcp-1m": [], "udp": HW_UDP, "udp-rtt": HW_UDP, "webtransport": HW_WT, "webtransport-udp": HW_WT},
    },
    "wispurr-go": {
        "label": "wispurr (Go)",
        "cmd": [str(SRC / "wispurr/wispurr"), "-config", str(ROOT / "bench/configs/wispurr-go-bench.json"),
                "-port", str(WISP_PORT)],
        "cwd": str(SRC / "wispurr"),
        "features": {"tcp-1m": [], "udp": [], "udp-rtt": []},
    },
    "wisp-python": {
        # wispmark's install: a venv with `pip install -e .`; run the way wispmark runs it.
        "label": "wisp-server-python",
        "cmd": [str(SRC / "wisp-server-python/.venv/bin/python"), "-m", "wisp.server", "--port", str(WISP_PORT),
                "--allow-loopback", "--log-level", "error"],
        "cwd": str(SRC / "wisp-server-python"),
        "features": {"udp": [], "udp-rtt": []},
    },
    "finalwisp": {
        # https://github.com/theogbob/finalwisp, built with its own bench/release.sh (static, its
        # pinned toolchain). Started the way its own harness starts it (bench/servers.json), with
        # error-level logging like every server here. Its limits are off by default.
        "label": "finalwisp (Rust)",
        "cmd": [str(SRC / "finalwisp/server/target/x86_64-unknown-linux-gnu/release/finalwisp"), "--port", str(WISP_PORT),
                "--allow-loopback", "--allow-private", "--log-level", "error"],
        "cwd": str(SRC / "finalwisp"),
        "features": {"tcp-1m": [], "udp": [], "udp-rtt": []},
    },
    "epoxy": {
        # epoxy-server from https://github.com/MercuryWorkshop/epoxy-tls (server/), the server
        # epoxy's own Wisp client is made for, built with `cargo build --release`. Its config is
        # its defaults (multi-threaded runtime, a 128-packet window, 128 KiB reads) with the bind
        # address, error-level logging and a 1 MiB message limit: its default of 64 KiB is less than
        # one of the native client's 64 KiB packets plus its Wisp header, so it refused every row.
        "label": "epoxy-server (Rust)",
        "cmd": [str(SRC / "epoxy-tls/target/release/epoxy-server"), str(ROOT / "bench/configs/epoxy-server-bench.toml")],
        "cwd": str(SRC / "epoxy-tls"),
        # Replies are delivered when enough data accumulates to flush the WebSocket writer.
        # A UDP RTT pump with one in flight times out, but windowed UDP throughput works.
        "features": {"tcp-1m": [], "udp": []},
    },
    "wispurr-cpp": {
        "label": "wispurr (C++23)",
        "cmd": [str(SRC / "wispurr-cpp23/wispurr"), "-config", str(ROOT / "bench/configs/wispurr-bench.json"),
                "-port", str(WISP_PORT)],
        "cwd": str(SRC / "wispurr-cpp23"),
        "features": {"tcp-1m": [], "udp": [], "udp-rtt": []},
    },
}

# ----------------------------------------------------------------------------------- scenarios
# kind=tp: throughput measured at the echo port. kind=rtt / churn: the pump reports the metric.

PUMP = str(BENCH_BIN / "pump")
WISPJS = SRC / "wispmark/client/js"


def pump(mode, procs, wt=False, flags=(), **kw):
    url = ["-s", f"https://127.0.0.1:{WISP_PORT}/", "--insecure"] if wt else ["-s", f"ws://127.0.0.1:{WISP_PORT}/"]
    args = [PUMP] + url + ["--mode", mode, "--settle-ms", "200"] + list(flags)
    for k, v in kw.items():
        args += [f"--{k.replace('_', '-')}", str(v)]
    args += ["127.0.0.1", str(ECHO_PORT)]
    return {"procs": procs, "cmd": args}


# UDP throughput is a closed loop of --inflight datagrams per stream (README.md, "UDP"). The pump
# opens its measurement window after the same 1.5 s the TCP rows warm up for, and says so on stdout.
UDP_WARMUP_MS = 1500
# A multi-client row gets one absolute CLOCK_MONOTONIC window. The margin lets every process finish
# connecting and settling before it opens; a pump that misses it fails the run instead of measuring
# a different interval from its neighbours.
UDP_START_MARGIN_MS = 2000


def udp_pump(procs, inflight, wt=False):
    return pump("tp", procs, wt=wt, flags=["--udp"], chunk=1200, inflight=inflight, warmup_ms=UDP_WARMUP_MS)


SCENARIOS = {
    "wispjs-10": {
        "label": "wisp-js, 10 streams", "kind": "tp", "group": "wispmark",
        "client": {"procs": 1, "cmd": ["node", str(WISPJS / "client.mjs"), str(WISP_PORT), str(ECHO_PORT), "10"]},
    },
    "wispjs-5x10": {
        "label": "wisp-js, 5 conns x 10 streams", "kind": "tp", "group": "wispmark",
        "client": {"procs": 5, "cmd": ["node", str(WISPJS / "client.mjs"), str(WISP_PORT), str(ECHO_PORT), "10"]},
    },
    "native-1": {"label": "native, 1 stream", "kind": "tp", "group": "native", "client": pump("tp", 1, streams=1)},
    "native-10": {"label": "native, 10 streams", "kind": "tp", "group": "native", "client": pump("tp", 1, streams=10)},
    # wisp-server-python's library caps a Wisp message below this row's packet plus its header.
    "native-10-1m": {"label": "native, 10 streams, 1 MiB packets", "kind": "tp", "group": "native",
                     "needs": "tcp-1m", "client": pump("tp", 1, streams=10, chunk=1048576)},
    "native-8x4": {"label": "native, 8 conns x 4 streams", "kind": "tp", "group": "native",
                   "client": pump("tp", 8, streams=4)},
    "rtt-64": {"label": "round trip, 64 B", "kind": "rtt", "group": "latency", "client": pump("rtt", 1, chunk=64)},
    # Each connection churns against its own echo port. Against a single one every server tops out
    # near the same 15-18 thousand streams a second with almost all of its CPU time inside
    # connect(): the kernel is hunting for a free local port to that one destination, and the row
    # says nothing about the server (measured: 15.6k/s and 380 us of CPU per stream against one
    # port, 80k/s and 49 us against eight, same binary).
    "churn-8x32": {"label": "stream churn, 8 conns x 32 in flight", "kind": "churn", "group": "churn",
                   "client": {**pump("churn", 8, inflight=32), "spread_ports": True}},
    # Wisp UDP streams (CONNECT type 0x02) over the WebSocket, on every server that has them.
    # 1200-byte datagrams, the size QUIC sends. 32 in flight fits in any server's socket buffers;
    # 256 does not, unless the server reads them promptly or makes its buffers bigger.
    "udp-1200-w32": {"label": "UDP, 1200 B, 32 in flight", "kind": "udp", "group": "udp", "needs": "udp",
                     "client": udp_pump(1, 32)},
    "udp-1200-w256": {"label": "UDP, 1200 B, 256 in flight", "kind": "udp", "group": "udp", "needs": "udp",
                      "client": udp_pump(1, 256)},
    "udp-8x1200-w32": {"label": "UDP, 1200 B, 8 conns x 32 in flight", "kind": "udp", "group": "udp",
                       "needs": "udp", "client": udp_pump(8, 32)},
    "udp-rtt-64": {"label": "UDP round trip, 64 B", "kind": "rtt", "group": "udp", "needs": "udp-rtt",
                   "client": pump("rtt", 1, flags=["--udp"], chunk=64)},
    # Wisp over WebTransport (QUIC over UDP), holyWisp alone. Each one is the WebTransport twin of a
    # WebSocket row ("pair"). The report puts each pair side by side in a section of its own, never
    # in the tables that give every server a column.
    "wt-native-1": {"label": "native, 1 stream", "kind": "tp", "group": "webtransport", "needs": "webtransport",
                    "pair": "native-1", "client": pump("tp", 1, wt=True, streams=1)},
    "wt-native-10": {"label": "native, 10 streams", "kind": "tp", "group": "webtransport", "needs": "webtransport",
                     "pair": "native-10", "client": pump("tp", 1, wt=True, streams=10)},
    "wt-rtt-64": {"label": "round trip, 64 B", "kind": "rtt", "group": "webtransport", "needs": "webtransport",
                  "pair": "rtt-64", "client": pump("rtt", 1, wt=True, chunk=64)},
    "wt-udp-1200-w32": {"label": "UDP, 1200 B, 32 in flight", "kind": "udp", "group": "webtransport",
                        "needs": "webtransport-udp", "pair": "udp-1200-w32", "client": udp_pump(1, 32, wt=True)},
}

# The head-to-head tables and charts take every scenario but these.
TRANSPORT_GROUP = "webtransport"


def supports(server_key, scen_key):
    need = SCENARIOS[scen_key].get("needs")
    return need is None or need in SERVERS[server_key].get("features", {})


def server_cmd(server_key, scen_key):
    srv = SERVERS[server_key]
    need = SCENARIOS[scen_key].get("needs")
    return srv["cmd"] + (srv.get("features", {}).get(need, []) if need else [])


# -------------------------------------------------------------------------------------- helpers
def load_snapshot():
    """Host load and CPU pressure, for noise assessment and an optional load1 ceiling."""
    try:
        fields = pathlib.Path("/proc/loadavg").read_text().split()
        out = {"load1": float(fields[0]), "load5": float(fields[1]), "load15": float(fields[2]),
               "running": int(fields[3].split("/")[0]), "tasks": int(fields[3].split("/")[1])}
        for line in pathlib.Path("/proc/pressure/cpu").read_text().splitlines():
            parts = line.split()
            out[f"cpu_{parts[0]}_us"] = next(int(p.split("=", 1)[1]) for p in parts if p.startswith("total="))
        return out
    except (OSError, ValueError, IndexError, StopIteration):
        return None


def load1_exceeded(snapshot, limit):
    return limit is not None and snapshot is not None and snapshot["load1"] > limit


def memory_snapshot():
    """Cgroup v2 memory use and pressure, when the host exposes them."""
    try:
        path = next(line.split("::", 1)[1] for line in pathlib.Path("/proc/self/cgroup").read_text().splitlines()
                    if line.startswith("0::"))
        root = BENCH_MEMORY_CGROUP or pathlib.Path("/sys/fs/cgroup") / path.lstrip("/")

        def number(name):
            text = (root / name).read_text().strip()
            return int(text) if text != "max" else None
        def fields(name):
            return {k: int(v) for k, v in (line.split() for line in (root / name).read_text().splitlines())}
        pressure = (root / "memory.pressure").read_text().splitlines()
        full = next(int(part.split("=", 1)[1]) for line in pressure if line.startswith("full ")
                    for part in line.split() if part.startswith("total="))
        return {"current": number("memory.current"), "high_limit": number("memory.high"),
                "max_limit": number("memory.max"), "sock": fields("memory.stat").get("sock", 0),
                "high_events": fields("memory.events").get("high", 0), "full_us": full}
    except (OSError, ValueError, StopIteration):
        return None


NETEM_MTU = 1500


def netem_commands(spec):
    """The commands netem_setup runs, in order (a list of argv lists).

    Everything is on lo, so the delay and loss go on lo's egress, which every packet crosses once:
    a spec of `delay 10ms loss 0.3%` gives 20 ms round trips and 0.3% loss each way. A prio qdisc
    sends what comes from or goes to the Wisp port (TCP and UDP alike) to its third band and
    everything else (server to echo) to its first, untouched. The third band is a tbf, too fast to
    limit anything, with netem under it: netem drops a GSO or TSO super-packet whole (64 KiB of
    TCP, or a burst of QUIC datagrams written at once), and tbf cuts every skb larger than its
    1600-byte bucket into the packets a wire would carry before netem sees them. lo's MTU is set to
    1500 so that those are a real path's packets. netem's queue limit is raised from its 1000
    packets (150 MB/s at 10 ms) unless the spec names one."""
    if "limit" not in spec.split():
        spec += " limit 1000000"
    dev = ["dev", "lo"]
    return [
        ["ip", "link", "set", "lo", "up", "mtu", str(NETEM_MTU)],
        ["tc", "qdisc", "add", *dev, "root", "handle", "1:", "prio", "bands", "3", "priomap", *["0"] * 16],
        ["tc", "qdisc", "add", *dev, "parent", "1:3", "handle", "30:", "tbf", "rate", "40gbit", "burst", "1600",
         "limit", "100mb"],
        ["tc", "qdisc", "add", *dev, "parent", "30:1", "handle", "31:", "netem", *spec.split()],
        *[["tc", "filter", "add", *dev, "parent", "1:", "protocol", "ip", "prio", "1", "u32", "match", "ip", way,
           str(WISP_PORT), "0xffff", "flowid", "1:3"] for way in ("dport", "sport")],
    ]


def netem_isolated():
    """Only touch lo when unshare inherited a handle to the namespace we started in."""
    try:
        parent = int(os.environ["BENCH_NETEM_PARENT_NS_FD"])
        if not os.readlink(f"/proc/self/fd/{parent}").startswith("net:["):
            return False
        return os.fstat(parent).st_ino != os.stat("/proc/self/ns/net").st_ino
    except (OSError, ValueError, KeyError):
        return False


def netem_setup(spec):
    """Inside the namespace run.py re-executed itself in: lo with the path netem_commands builds."""
    # BENCH_NETEM_INSIDE is only a re-exec marker, not proof of network isolation. If inherited
    # or supplied by hand it must never let a benchmark reconfigure the host's loopback device.
    if not netem_isolated():
        sys.exit("run.py: --netem refuses to change lo outside a separate network namespace")
    for cmd in netem_commands(spec):
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"run.py: --netem: {shlex.join(cmd)}: {r.stderr.strip()} (needs `unshare -Urn`, tc with "
                     f"sch_prio, sch_tbf and sch_netem)")


def netem_describe(spec):
    return {"spec": spec, "mtu": NETEM_MTU, "where": f"lo egress, to and from port {WISP_PORT}, both ways",
            "qdiscs": subprocess.run(["tc", "qdisc", "show", "dev", "lo"], capture_output=True, text=True).stdout}


def measurement_interval_ok(duration, echo_elapsed, wall_elapsed):
    """The echo counter and CPU samples must cover the same complete measurement window."""
    return duration * 0.95 <= echo_elapsed <= duration * 1.2 and abs(wall_elapsed - echo_elapsed) <= 1.0


def wait_http(port, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.5) as s:
                s.sendall(b"GET /health HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
                if s.recv(64).startswith(b"HTTP/1.1"):
                    return True
        except OSError:
            time.sleep(0.05)
    return False


def wait_port_free(port, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                time.sleep(0.1)
        except OSError:
            return True
    return False


def session_pids(leader):
    """The leader plus every process in its session (wisp-server-python forks workers)."""
    pids = []
    for d in os.listdir("/proc"):
        if not d.isdigit():
            continue
        try:
            with open(f"/proc/{d}/stat") as f:
                fields = f.read().rsplit(")", 1)[1].split()
            if int(fields[3]) == leader:  # session id
                pids.append(int(d))
        except (OSError, IndexError, ValueError):
            continue
    return pids or [leader]


def proc_cpu_seconds(pid):
    """utime + stime of every thread of every process in the server's session, in seconds."""
    tck = os.sysconf("SC_CLK_TCK")
    total = 0
    for p in session_pids(pid):
        try:
            with open(f"/proc/{p}/stat") as f:
                fields = f.read().rsplit(")", 1)[1].split()
            total += int(fields[11]) + int(fields[12])
        except OSError:
            continue
    return total / tck


def proc_peak_rss_kib(pid):
    """Process-lifetime VmHWM summed over the server's session, read when the measurement ends."""
    total = 0
    for p in session_pids(pid):
        try:
            with open(f"/proc/{p}/status") as f:
                m = re.search(r"VmHWM:\s+(\d+)", f.read())
            total += int(m.group(1)) if m else 0
        except OSError:
            continue
    return total


def kill(p):
    """Terminate a process and everything in its session: wisp-server-python forks one worker per
    CPU, and an orphaned worker would keep the SO_REUSEPORT port and steal the next server's
    connections."""
    if p is None:
        return
    try:
        os.killpg(p.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        p.wait(3)
    except subprocess.TimeoutExpired:
        pass
    # The leader can exit before its workers. Escalate for the whole group even then.
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    try:
        p.wait(3)
    except subprocess.TimeoutExpired:
        raise RuntimeError(f"process group {p.pid} did not stop")


class Echo:
    """The counting echo service; keeps the latest (ts_ns, bytes, conns) line it printed, and the
    datagrams its UDP sockets dropped for a full receive buffer (the line's fourth field)."""

    def __init__(self):
        self.p = subprocess.Popen([str(BENCH_BIN / "echo"), str(ECHO_PORT), str(ECHO_PORTS)], stdout=subprocess.PIPE, text=True,
                                  start_new_session=True)
        self.latest = (0, 0, 0)
        self.drops = 0
        self.lock = threading.Lock()
        t = threading.Thread(target=self._reader, daemon=True)
        t.start()
        if not wait_port_open(ECHO_PORT):
            raise RuntimeError("echo did not start")

    def _reader(self):
        for line in self.p.stdout:
            f = [int(x) for x in line.split()]
            with self.lock:
                self.latest = (f[0], f[1], f[2])
                self.drops = f[3] if len(f) > 3 else 0

    def sample(self):
        with self.lock:
            return self.latest

    def sample_drops(self):
        with self.lock:
            return self.drops

    def close(self):
        kill(self.p)


def wait_port_open(port, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.05)
    return False


# ------------------------------------------------------------------------------------- one run
def memory_guard(result):
    """Sample cgroup memory into result; True when the run has to stop (85% of the limit)."""
    memory = memory_snapshot()
    if not memory:
        return False
    result["memory_peak_sampled"] = max(result.get("memory_peak_sampled", 0), memory["current"])
    result["sock_peak_sampled"] = max(result.get("sock_peak_sampled", 0), memory["sock"])
    limit = BENCH_MEMORY_LIMIT or memory["high_limit"] or memory["max_limit"]
    if limit and memory["current"] >= limit * 0.85:
        result["error"] = "container memory reached 85% of its limit"
        result["abort_run"] = True
        return True
    return False


def memory_watch(result, clients, stop):
    """RTT/churn have no pump marker loop, so sample beside communicate() and stop on the limit."""
    while not stop.wait(1):
        if memory_guard(result):
            for c in clients:
                kill(c)
            return


def udp_window_ok(reports, open_us, duration):
    """Every pump in a row must prove it used the same absolute measurement window."""
    close_us = open_us + duration * 1000000
    return bool(reports) and all(r.get("window_open_us") == open_us and r.get("window_close_us") == close_us
                                 for r in reports)


def run_udp(result, sp, client, duration, echo, log_dir, tag, clients):
    """kind=udp: every pump gets the same absolute measurement window and prints {"event":"window"}
    and {"event":"window_end"} at its edges. The server's CPU time and the echo's counters are
    sampled at those shared edges, and every report must name the requested window. The delivered
    rate and loss come from the pumps, which count datagrams sent inside it and those that came
    back. The echo's byte counter (what reached the echo port) splits loss before and after the
    echo, and its drop counter says whether the echo itself dropped any."""
    cmd = list(client["cmd"]) + ["--duration", str(duration)]
    window_open_us = time.monotonic_ns() // 1000 + (UDP_WARMUP_MS + UDP_START_MARGIN_MS) * 1000
    cmd += ["--window-start-us", str(window_open_us)]
    marks = {}
    events = {}
    marked = threading.Condition()

    def reader(p, i):
        out = []
        for line in p.stdout:
            line = line.strip()
            if line in ('{"event":"window"}', '{"event":"window_end"}'):
                kind = "start" if line.endswith('window"}') else "end"
                now = time.monotonic()
                ns, b, _ = echo.sample()
                sample = (ns, b, echo.sample_drops(), proc_cpu_seconds(sp.pid), now)
                with marked:
                    events[(i, kind)] = now
                    if kind not in marks:
                        marks[kind] = sample
                    marked.notify_all()
            elif line:
                out.append(line)
        p.lines = out

    threads = []
    before = echo.sample()[1]
    for i in range(client["procs"]):
        clog = open(log_dir / f"client-{tag}-{i}.log", "w")
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=clog, text=True, start_new_session=True)
        clog.close()
        clients.append(p)
        t = threading.Thread(target=reader, args=(p, i), daemon=True)
        t.start()
        threads.append(t)
    timeline = []
    give_up = time.monotonic() + (UDP_WARMUP_MS + UDP_START_MARGIN_MS) / 1000 + duration + 15
    next_memory = 0.0
    with marked:
        while sum((i, "end") in events for i in range(client["procs"])) < client["procs"] \
                and time.monotonic() < give_up and all(c.poll() is None for c in clients):
            marked.wait(0.25)
            if "start" in marks:
                ns, b, _ = echo.sample()
                timeline.append([round((ns - marks["start"][0]) / 1e9, 3), b - marks["start"][1]])
            if time.monotonic() >= next_memory:
                next_memory = time.monotonic() + 1
                if memory_guard(result):
                    return
    missing = [(i, kind) for i in range(client["procs"]) for kind in ("start", "end") if (i, kind) not in events]
    if missing:
        result["error"] = f"the UDP clients did not share a whole window (missing {missing})"
        return
    (ns0, _, d0, cpu0, w0), (ns1, _, d1, cpu1, w1) = marks["start"], marks["end"]
    reports = []
    for i, (c, t) in enumerate(zip(clients, threads)):
        try:
            rc = c.wait(timeout=20)
        except subprocess.TimeoutExpired:
            result["error"] = "UDP client did not finish"
            return
        t.join(5)
        lines = [line for line in getattr(c, "lines", []) if line.startswith("{")]
        if rc != 0 or not lines:
            tail = (log_dir / f"client-{tag}-{i}.log").read_text().strip().splitlines()
            result["error"] = f"UDP client exit {rc} or missing report" + (f"; client said: {tail[-1][-160:]}" if tail else "")
            return
        reports.append(json.loads(lines[-1]))
    if not udp_window_ok(reports, window_open_us, duration):
        result["error"] = "the UDP clients reported different measurement windows"
        return
    result["window_event_spread_ms"] = {
        kind: round((max(events[(i, kind)] for i in range(client["procs"])) -
                     min(events[(i, kind)] for i in range(client["procs"]))) * 1000, 3)
        for kind in ("start", "end")}
    el = (ns1 - ns0) / 1e9
    result["timeline"] = timeline
    if not measurement_interval_ok(duration, el, w1 - w0):
        result.update(abort_run=True, error=f"misaligned measurement: echo {el:.2f}s, wall {w1 - w0:.2f}s")
        return
    sent = sum(r["sent"] for r in reports)
    back = sum(r["received"] for r in reports)
    chunk = reports[0]["chunk"]
    if back == 0:
        result["error"] = "no datagram came back during the window"
        return
    delivered = sum(r["mib_s"] for r in reports)
    # Where the datagrams were lost, over the whole run (warmup and drain too): the echo's counter
    # from before the pumps started to after they ended against what they sent and got back. The
    # window's edges would not line up with the echo's 100 ms lines to better than a percent.
    time.sleep(0.25)  # one more echo line, after the last datagram
    sent_all = sum(r["sent_all"] for r in reports)
    echoed = (echo.sample()[1] - before) / chunk
    back_all = sum(r["received_all"] for r in reports)
    result.update({
        "elapsed_s": el,
        "mib_s": delivered,
        "offered_mib_s": sum(r["offered_mib_s"] for r in reports),
        "sent": sent,
        "received": back,
        "loss_pct": 100 * (sent - back) / sent,
        # Before the echo: client to server to echo. After it: what reached the echo and not the
        # client. Shares of everything sent in the run, not only in the window.
        "loss_up_pct": 100 * max(0.0, sent_all - echoed) / sent_all,
        "loss_down_pct": 100 * max(0.0, min(echoed, sent_all) - back_all) / sent_all,
        "echo_drops": d1 - d0,
        "p50_us": statistics.median(r["p50_us"] for r in reports),
        "p99_us": max(r["p99_us"] for r in reports),
        "server_cpu_s": cpu1 - cpu0,
        "server_cpu_cores": (cpu1 - cpu0) / el,
        "mib_per_cpu_s": delivered * el / max(cpu1 - cpu0, 1e-9),
        "server_peak_rss_mib": proc_peak_rss_kib(sp.pid) / 1024,
        "client_stalls": sum(r["stalls"] for r in reports),
        "ok": True,
    })


def run_once(server_key, scen_key, duration, echo, log_dir, repeat):
    srv = SERVERS[server_key]
    scen = SCENARIOS[scen_key]
    slog = open(log_dir / f"server-{server_key}-{scen_key}.log", "a")
    sp = subprocess.Popen(server_cmd(server_key, scen_key), cwd=srv.get("cwd"), stdout=slog, stderr=subprocess.STDOUT,
                          start_new_session=True)
    result = {"server": server_key, "scenario": scen_key, "kind": scen["kind"], "ok": False}
    clients = []
    try:
        if not wait_http(WISP_PORT):
            result["error"] = "server did not come up"
            return result
        time.sleep(0.3)
        client = scen["client"]
        if scen["kind"] == "tp":
            cmd = list(client["cmd"])
            if cmd[0] == PUMP:
                cmd += ["--duration", str(duration + 4)]
            for i in range(client["procs"]):
                with open(log_dir / f"client-{server_key}-{scen_key}-{repeat}-{i}.log", "w") as clog:
                    clients.append(subprocess.Popen(cmd, stdout=clog, stderr=subprocess.STDOUT, start_new_session=True))
            time.sleep(1.5)  # warm up: connections open, windows fill, JIT settles
            ns0, b0, _ = echo.sample()
            wall0 = time.monotonic()
            cpu0 = proc_cpu_seconds(sp.pid)
            # Sample the echo counter every 250 ms so the result carries a throughput-over-time
            # series (and so a mid-run stall is visible, not just averaged in).
            timeline = []
            t_end = time.monotonic() + duration
            next_memory = time.monotonic()
            while True:
                time.sleep(0.25)
                ns, b, _ = echo.sample()
                timeline.append([round((ns - ns0) / 1e9, 3), b - b0])
                now = time.monotonic()
                if now >= next_memory:
                    if memory_guard(result):
                        return result
                    next_memory = now + 1
                if now >= t_end:
                    break
            ns1, b1, _ = echo.sample()
            cpu1 = proc_cpu_seconds(sp.pid)
            wall_el = time.monotonic() - wall0
            el = (ns1 - ns0) / 1e9
            result["timeline"] = timeline
            if not measurement_interval_ok(duration, el, wall_el):
                result.update(abort_run=True, error=f"misaligned measurement: echo {el:.2f}s, wall {wall_el:.2f}s")
                return result
            if el <= 0 or b1 == b0:
                tails = []
                for i in range(client["procs"]):
                    lines = (log_dir / f"client-{server_key}-{scen_key}-{repeat}-{i}.log").read_text().strip().splitlines()
                    if lines and lines[-1] not in tails:
                        tails.append(lines[-1][-160:])
                result["error"] = ("no traffic reached the echo port during the window"
                                   + (f"; client said: {' | '.join(tails)}" if tails else ""))
                return result
            result.update({
                "elapsed_s": el,
                "bytes": b1 - b0,
                "mib_s": (b1 - b0) / 1048576 / el,
                "server_cpu_s": cpu1 - cpu0,
                "server_cpu_cores": (cpu1 - cpu0) / el,
                "mib_per_cpu_s": (b1 - b0) / 1048576 / max(cpu1 - cpu0, 1e-9),
                "server_peak_rss_mib": proc_peak_rss_kib(sp.pid) / 1024,
                "ok": True,
            })
            if cmd[0] == PUMP:
                # The pump emits its report only when its own duration ends. Let it finish after
                # the echo measurement instead of terminating it and recording missing reports
                # as zero stalls. Its duration includes the warmup and some extra margin.
                stalls = 0
                for i, c in enumerate(clients):
                    try:
                        rc = c.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        result.update(ok=False, error="throughput client did not finish")
                        return result
                    lines = (log_dir / f"client-{server_key}-{scen_key}-{repeat}-{i}.log").read_text().splitlines()
                    reports = [line for line in lines if line.startswith("{")]
                    if rc != 0 or not reports:
                        result.update(ok=False, error=f"throughput client exit {rc} or missing report")
                        return result
                    stalls += json.loads(reports[-1])["stalls"]
                result["client_stalls"] = stalls
            elif any(c.poll() is not None for c in clients):
                result.update(ok=False, error="throughput client exited during measurement")
                return result
        elif scen["kind"] == "udp":
            run_udp(result, sp, client, duration, echo, log_dir, f"{server_key}-{scen_key}-{repeat}", clients)
        else:
            cmd = list(client["cmd"]) + ["--duration", str(duration)]
            cpu0 = proc_cpu_seconds(sp.pid)
            t0 = time.monotonic()
            for i in range(client["procs"]):
                pcmd = list(cmd)
                if client.get("spread_ports"):
                    pcmd[pcmd.index(str(ECHO_PORT))] = str(ECHO_PORT + i % ECHO_PORTS)
                clients.append(subprocess.Popen(pcmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                                start_new_session=True))
            stop_memory = threading.Event()
            watcher = threading.Thread(target=memory_watch, args=(result, clients, stop_memory), daemon=True)
            watcher.start()
            try:
                outs = [c.communicate(timeout=duration + 30) for c in clients]
            finally:
                stop_memory.set()
                watcher.join(5)
            if result.get("abort_run"):
                return result
            el = time.monotonic() - t0
            cpu1 = proc_cpu_seconds(sp.pid)
            reports = []
            for c, (out, err) in zip(clients, outs):
                if c.returncode != 0:
                    result["error"] = f"client exit {c.returncode}: {err.strip()[-300:]}"
                    return result
                reports.append(json.loads(out.strip().splitlines()[-1]))
            result["server_cpu_s"] = cpu1 - cpu0
            result["server_cpu_cores"] = (cpu1 - cpu0) / el
            result["server_peak_rss_mib"] = proc_peak_rss_kib(sp.pid) / 1024
            if scen["kind"] == "rtt":
                r = reports[0]
                result.update({k: r[k] for k in ("count", "mean_us", "p50_us", "p90_us", "p99_us", "p999_us",
                                                  "max_us", "rps", "stalls")})
                if "lost" in r:  # UDP: datagrams that did not come back in --loss-ms
                    result["lost"] = r["lost"]
                    result["loss_pct"] = 100 * r["lost"] / max(r["lost"] + r["count"], 1)
            else:
                result["completed"] = sum(r["completed"] for r in reports)
                result["failed"] = sum(r["failed"] for r in reports)
                result["per_s"] = sum(r["per_s"] for r in reports)
            result["ok"] = True
        return result
    finally:
        for c in clients:
            kill(c)
        kill(sp)
        slog.close()
        if not wait_port_free(WISP_PORT):
            raise RuntimeError(f"server port {WISP_PORT} is still in use after cleanup")


# ----------------------------------------------------------------------------------- aggregate
def median_of(runs, key):
    vals = [r[key] for r in runs if r.get("ok") and key in r]
    return statistics.median(vals) if vals else None


def aggregate(runs):
    out = {}
    for r in runs:
        out.setdefault(r["scenario"], {}).setdefault(r["server"], []).append(r)
    summary = {}
    for scen, by_server in out.items():
        summary[scen] = {}
        for server, rs in by_server.items():
            kind = rs[0]["kind"]
            keys = {"tp": ["mib_s", "server_cpu_cores", "mib_per_cpu_s", "server_peak_rss_mib", "client_stalls"],
                    "rtt": ["p50_us", "p90_us", "p99_us", "p999_us", "mean_us", "rps", "stalls", "server_cpu_cores",
                            "lost", "loss_pct"],
                    "udp": ["mib_s", "offered_mib_s", "loss_pct", "loss_up_pct", "loss_down_pct", "echo_drops",
                            "p50_us", "p99_us", "server_cpu_cores", "mib_per_cpu_s", "server_peak_rss_mib",
                            "client_stalls"],
                    "churn": ["per_s", "failed", "server_cpu_cores", "server_peak_rss_mib"]}[kind]
            agg = {k: median_of(rs, k) for k in keys}
            if kind == "rtt" and agg["lost"] is None:  # a TCP round trip has no loss to report
                del agg["lost"], agg["loss_pct"]
            agg["runs"] = len(rs)
            agg["ok_runs"] = sum(1 for r in rs if r.get("ok"))
            agg["errors"] = [r.get("error") for r in rs if not r.get("ok")]
            if kind in ("tp", "udp"):
                agg["mib_s_all"] = [r["mib_s"] for r in rs if r.get("ok")]
            summary[scen][server] = agg
    return summary


def fmt(v, unit=""):
    if v is None:
        return "DNF"
    if isinstance(v, float):
        return (f"{v:,.0f}" if v >= 100 else f"{v:,.2f}") + unit
    return f"{v}{unit}"


def markdown(summary, servers, meta):
    path = (f"\nPath: netem {meta['netem']['spec']} on {meta['netem']['where']}, MTU {meta['netem']['mtu']}"
            if meta.get("netem") else "")
    lines = [f"```\nCPU: {meta['cpu']}\nTest duration: {meta['duration']}s x {meta['repeats']} (median){path}\n```", ""]
    tp = [s for s in SCENARIOS if SCENARIOS[s]["kind"] == "tp" and s in summary
          and SCENARIOS[s]["group"] != TRANSPORT_GROUP]
    head = "| server | " + " | ".join(SCENARIOS[s]["label"] for s in tp) + " |"
    lines += ["### Throughput (MiB/s through the echo port)", "", head, "|" + "---|" * (len(tp) + 1)]
    for sv in servers:
        lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
            "n/a" if not supports(sv, s) else fmt(summary[s].get(sv, {}).get("mib_s")) for s in tp) + " |")
    lines += ["", "### Server CPU cores busy during the throughput tests", "", head, "|" + "---|" * (len(tp) + 1)]
    for sv in servers:
        lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
            "n/a" if not supports(sv, s) else fmt(summary[s].get(sv, {}).get("server_cpu_cores")) for s in tp) + " |")
    lines += ["", "### MiB relayed per server CPU-second (efficiency)", "", head, "|" + "---|" * (len(tp) + 1)]
    for sv in servers:
        lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
            "n/a" if not supports(sv, s) else fmt(summary[s].get(sv, {}).get("mib_per_cpu_s")) for s in tp) + " |")
    if "rtt-64" in summary:
        lines += ["", "### Round-trip latency, 64 B echo, one stream (us)", "",
                  "| server | p50 | p90 | p99 | p99.9 | mean | round trips/s |", "|---|---|---|---|---|---|---|"]
        for sv in servers:
            a = summary["rtt-64"].get(sv, {})
            lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
                fmt(a.get(k)) for k in ("p50_us", "p90_us", "p99_us", "p999_us", "mean_us", "rps")) + " |")
    churn = [s for s in SCENARIOS if SCENARIOS[s]["kind"] == "churn" and s in summary]
    if churn:
        lines += ["", "### Stream churn (open + 1 B echo + close, lifecycles/s)", "",
                  "| server | " + " | ".join(SCENARIOS[s]["label"] for s in churn) + " | server cores | peak RSS MiB |",
                  "|" + "---|" * (len(churn) + 3)]
        for sv in servers:
            a = [summary[s].get(sv, {}) for s in churn]
            lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(fmt(x.get("per_s")) for x in a) +
                         f" | {fmt(a[0].get('server_cpu_cores'))} | {fmt(a[0].get('server_peak_rss_mib'))} |")
    lines += udp_markdown(summary, servers)
    lines += transport_markdown(summary, servers)
    return "\n".join(lines) + "\n"


def pct(v):
    return "DNF" if v is None else f"{v:.2f}%" if v < 10 else f"{v:.1f}%"


def udp_markdown(summary, servers):
    """The UDP rows, every server that has UDP streams: delivered rate and loss, CPU, round trips."""
    udp = [s for s in SCENARIOS if SCENARIOS[s]["kind"] == "udp" and s in summary
           and SCENARIOS[s]["group"] != TRANSPORT_GROUP]
    lines = []
    if udp:
        head = "| server | " + " | ".join(SCENARIOS[s]["label"] for s in udp) + " |"
        lines += ["", "### UDP streams: MiB/s delivered back to the client (datagrams lost)", "", head,
                  "|" + "---|" * (len(udp) + 1)]
        for sv in servers:
            cells = []
            for s in udp:
                a = summary[s].get(sv, {})
                cells.append("n/a" if not supports(sv, s) else
                             "DNF" if a.get("mib_s") is None else f"{fmt(a['mib_s'])} ({pct(a.get('loss_pct'))})")
            lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(cells) + " |")
        lines += ["", "### UDP streams: server CPU cores busy / MiB delivered per CPU-second", "", head,
                  "|" + "---|" * (len(udp) + 1)]
        for sv in servers:
            lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
                "n/a" if not supports(sv, s) else
                f"{fmt(summary[s].get(sv, {}).get('server_cpu_cores'))} / {fmt(summary[s].get(sv, {}).get('mib_per_cpu_s'))}"
                for s in udp) + " |")
    if "udp-rtt-64" in summary:
        lines += ["", "### UDP round-trip latency, 64 B datagrams, one in flight (us)", "",
                  "| server | p50 | p90 | p99 | p99.9 | mean | round trips/s | lost |", "|---|---|---|---|---|---|---|---|"]
        for sv in servers:
            a = summary["udp-rtt-64"].get(sv, {})
            lines.append(f"| {SERVERS[sv]['label']} | " + " | ".join(
                ("n/a" if not supports(sv, "udp-rtt-64") else fmt(a.get(k)))
                for k in ("p50_us", "p90_us", "p99_us", "p999_us", "mean_us", "rps", "lost")) + " |")
    return lines


def transport_markdown(summary, servers):
    """Keep WebSocket/WebTransport comparisons within each server binary, including A/B builds."""
    lines = []
    for server in servers:
        wt = [s for s in SCENARIOS if SCENARIOS[s]["group"] == TRANSPORT_GROUP and
              s in summary and server in summary[s] and supports(server, s)]
        if not wt:
            continue
        lines += ["", f"### {SERVERS[server]['label']} alone: WebSocket against WebTransport", "",
                  "| row | WebSocket | WebTransport | WebTransport / WebSocket | server cores, WS / WT |",
                  "|---|---|---|---|---|"]
        for s in wt:
            kind = SCENARIOS[s]["kind"]
            a = summary.get(SCENARIOS[s]["pair"], {}).get(server, {})
            b = summary[s][server]
            if kind == "rtt":
                cell = lambda x: "DNF" if x.get("p50_us") is None else f"{fmt(x['p50_us'])} / {fmt(x.get('p99_us'))} us"  # noqa: E731
                key, label = "p50_us", f"{SCENARIOS[s]['label']} (p50 / p99)"
            elif kind == "udp":
                cell = lambda x: "DNF" if x.get("mib_s") is None else f"{fmt(x['mib_s'])} MiB/s ({pct(x.get('loss_pct'))} lost)"  # noqa: E731
                key, label = "mib_s", SCENARIOS[s]["label"]
            else:
                cell = lambda x: "DNF" if x.get("mib_s") is None else f"{fmt(x['mib_s'])} MiB/s"  # noqa: E731
                key, label = "mib_s", SCENARIOS[s]["label"]
            ratio = f"{b[key] / a[key]:.2f}x" if a.get(key) and b.get(key) else ""
            lines.append(f"| {label} | {cell(a)} | {cell(b)} | {ratio} | "
                         f"{fmt(a.get('server_cpu_cores'))} / {fmt(b.get('server_cpu_cores'))} |")
    return lines


def file_sha256(path):
    try:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1024 * 1024), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


def git_state(path):
    """Exact HEAD and dirty state; capture_provenance also saves the diff itself."""
    path = pathlib.Path(path)
    if not (path / ".git").exists():
        return None
    def git(*args, text=True):
        return subprocess.run(["git", "-C", str(path), *args], capture_output=True, text=text).stdout
    diff = git("diff", "--binary", "HEAD", text=False)
    status = git("status", "--porcelain", text=True)
    return {"head": git("rev-parse", "HEAD").strip(), "dirty": bool(status),
            "status": status.splitlines(), "diff_sha256": hashlib.sha256(diff).hexdigest()}


def source_paths():
    paths = {"holywisp": ROOT, "wispurr-go": SRC / "wispurr", "wispurr-cpp": SRC / "wispurr-cpp23",
             "wisp-python": SRC / "wisp-server-python", "epoxy": SRC / "epoxy-tls", "finalwisp": SRC / "finalwisp"}
    if os.environ.get("HW_EXP_SOURCE"):
        paths["holywisp-exp"] = pathlib.Path(os.environ["HW_EXP_SOURCE"])
    return paths


def capture_provenance(out, servers):
    """Keep the inputs a result was made from, not only their versions and command lines."""
    dest = out / "provenance"
    dest.mkdir(exist_ok=True)
    recorded = {"sources": {}, "configs": {}}
    for name, path in source_paths().items():
        if name not in servers:
            continue
        state = git_state(path)
        if state is None:
            continue
        recorded["sources"][name] = state
        base = dest / f"{name}-source"
        diff = subprocess.run(["git", "-C", str(path), "diff", "--binary", "HEAD"], capture_output=True).stdout
        base.with_suffix(".diff").write_bytes(diff)
        base.with_suffix(".status.txt").write_text("\n".join(state["status"]) + ("\n" if state["status"] else ""))
    for name in servers:
        srv = SERVERS[name]
        recorded["configs"][name] = []
        for i, arg in enumerate(srv["cmd"]):
            path = pathlib.Path(arg)
            if path.suffix not in (".json", ".toml", ".conf", ".yaml", ".yml") or not path.is_file():
                continue
            target = dest / f"{name}-{i}-{path.name}"
            target.write_bytes(path.read_bytes())
            recorded["configs"][name].append({"source": str(path), "saved": target.name,
                                              "sha256": file_sha256(path)})
    return recorded


def cpu_name():
    with open("/proc/cpuinfo") as f:
        txt = f.read()
    m = re.search(r"model name\s*:\s*(.+)", txt)
    return f"{m.group(1).strip() if m else 'unknown'} (x{txt.count('processor')})"


def versions():
    v = {}
    try:
        v["holywisp"] = subprocess.run(SERVERS["holywisp"]["version"], capture_output=True, text=True).stdout.strip()
        v["holywisp_git"] = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short", "HEAD"],
                                           capture_output=True, text=True).stdout.strip()
        v["wispurr_go_git"] = subprocess.run(["git", "-C", str(SRC / "wispurr"), "rev-parse", "--short", "HEAD"],
                                             capture_output=True, text=True).stdout.strip()
        v["wispurr_cpp_git"] = subprocess.run(["git", "-C", str(SRC / "wispurr-cpp23"), "rev-parse", "--short", "HEAD"],
                                              capture_output=True, text=True).stdout.strip() or "not a git checkout"
        v["wisp_python_git"] = subprocess.run(["git", "-C", str(SRC / "wisp-server-python"), "rev-parse", "--short", "HEAD"],
                                              capture_output=True, text=True).stdout.strip()
        v["python"] = subprocess.run([str(SRC / "wisp-server-python/.venv/bin/python"), "--version"],
                                     capture_output=True, text=True).stdout.strip()
        v["node"] = subprocess.run(["node", "--version"], capture_output=True, text=True).stdout.strip()
        v["wisp-js"] = json.load(open(WISPJS / "node_modules/@mercuryworkshop/wisp-js/package.json"))["version"]
        v["go"] = subprocess.run(["go", "version"], capture_output=True, text=True).stdout.strip()
        v["gcc"] = subprocess.run(["g++", "--version"], capture_output=True, text=True).stdout.splitlines()[0]
        v["kernel"] = os.uname().release
        if (SRC / "finalwisp").is_dir():
            # It has no --version; its release build writes what it is next to the binary.
            info = pathlib.Path(SERVERS["finalwisp"]["cmd"][0]).with_name("BUILDINFO").read_text()
            v["finalwisp"] = "; ".join(line for line in info.splitlines() if line.startswith(("rustc:", "target:", "allocator:")))
            v["finalwisp_git"] = subprocess.run(["git", "-C", str(SRC / "finalwisp"), "rev-parse", "--short", "HEAD"],
                                                capture_output=True, text=True).stdout.strip()
        exp_bin = SERVERS["holywisp-exp"]["cmd"][0]
        if pathlib.Path(exp_bin).is_file():
            v["holywisp_exp"] = subprocess.run([exp_bin, "--version"], capture_output=True, text=True).stdout.strip()
            v["holywisp_exp_binary_sha256"] = file_sha256(exp_bin)
        v["sources"] = {name: state for name, path in source_paths().items() if (state := git_state(path)) is not None}
    except Exception as e:  # noqa: BLE001 - versions are informational
        v["error"] = str(e)
    return v


def run_order(servers, rep):
    """The order the servers run in for one repeat.

    The slot a server runs in is not neutral: the first run of a scenario inherits whatever the
    previous scenario left the host in (measured on a 16-vCPU VM: the first slot after a light
    scenario is 6-10% slower for 8 connections, the first slot after a saturating one has 40% lower
    round-trip latency). So the order rotates by one each repeat, and reverses after every full
    rotation so a server does not always follow the same neighbour. Every server takes every slot
    equally often when the repeat count is a multiple of the server count; twice that also
    balances the neighbours.
    """
    n = len(servers)
    base = servers if (rep // n) % 2 == 0 else list(reversed(servers))
    k = rep % n
    return base[k:] + base[:k]


def load_resumed_runs(runs_path, servers, scenarios, repeats):
    """Keep only complete paired (repeat, scenario) groups from a prior runs.jsonl.

    An aborted run (memory pressure, load ceiling) leaves the last (repeat, scenario) group partial.
    Dropping any partial group lets --resume re-run the whole paired group together in its rotated
    server order instead of splitting a pair across different host conditions.
    """
    if not runs_path.exists():
        return [], set()
    server_set = set(servers)
    scenario_set = set(scenarios)
    grouped = {}
    for line in runs_path.read_text().splitlines():
        line = line.strip()
        if not line:
            continue
        r = json.loads(line)
        rep = r.get("repeat")
        scen = r.get("scenario")
        sv = r.get("server")
        if r.get("abort_run") or rep is None or not (0 <= rep < repeats):
            continue
        if sv not in server_set or scen not in scenario_set:
            continue
        grouped.setdefault((rep, scen), {})[sv] = r
    kept = []
    done = set()
    for rep in range(repeats):
        order = run_order(servers, rep)
        for scen in scenarios:
            need = [sv for sv in order if supports(sv, scen)]
            have = grouped.get((rep, scen), {})
            if need and all(sv in have for sv in need):
                done.add((rep, scen))
                for sv in need:
                    kept.append(have[sv])
    return kept, done


def main():
    global BENCH_MEMORY_CGROUP, BENCH_MEMORY_LIMIT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--duration", type=int, default=10)
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--only", default=",".join(k for k in SERVERS if k not in ("holywisp-exp", "holywisp-sockbuf")))
    ap.add_argument("--scenarios", default=",".join(SCENARIOS))
    ap.add_argument("--out", default=None)
    ap.add_argument("--replace", action="store_true",
                    help="re-run only the servers in --only and splice them into an existing --out directory")
    ap.add_argument("--resume", action="store_true",
                    help="keep complete paired (repeat, scenario) groups from --out/runs.jsonl and run the rest")
    ap.add_argument("--any-cpus", action="store_true",
                    help=f"run on a host that does not have {BENCH_CPUS} CPUs (its numbers do not compare)")
    ap.add_argument("--memory-cgroup", type=pathlib.Path, help="cgroup v2 directory to monitor instead of this process's")
    ap.add_argument("--memory-limit-mib", type=int, help="memory ceiling in MiB if hidden by a container namespace")
    ap.add_argument("--load1-max", type=float,
                    help="abort rather than count a run when /proc/loadavg's one-minute load exceeds this")
    ap.add_argument("--netem", metavar="SPEC",
                    help="run inside `unshare -Urn` with this netem spec on the client-server path, both ways "
                         "(e.g. 'delay 10ms loss 0.3%%': 20 ms round trips)")
    a = ap.parse_args()
    if a.netem and os.environ.get("BENCH_NETEM_INSIDE") != a.netem:
        # A network namespace of our own, where we may change lo. Everything (servers, clients,
        # echo) runs in it, and nothing outside it sees the delay or the loss. Keep an inherited
        # descriptor to the original netns so the child can verify that unshare actually moved.
        # Looking at /proc/1/ns/net is not reliable: a restricted procfs can refuse that read.
        parent_ns = os.open("/proc/self/ns/net", os.O_RDONLY)
        os.set_inheritable(parent_ns, True)
        env = {**os.environ, "BENCH_NETEM_INSIDE": a.netem,
               "BENCH_NETEM_PARENT_NS_FD": str(parent_ns)}
        os.execvpe("unshare", ["unshare", "-Urn", sys.executable, "-I", str(pathlib.Path(__file__).resolve()),
                               *sys.argv[1:]], env)
    if a.netem:
        netem_setup(a.netem)
    if a.replace and a.resume:
        ap.error("--resume cannot be combined with --replace")
    if a.resume and not a.out:
        ap.error("--resume requires --out")
    if a.memory_limit_mib is not None and a.memory_limit_mib <= 0:
        ap.error("--memory-limit-mib must be positive")
    if a.load1_max is not None and a.load1_max <= 0:
        ap.error("--load1-max must be positive")
    BENCH_MEMORY_CGROUP = a.memory_cgroup
    BENCH_MEMORY_LIMIT = a.memory_limit_mib * 1048576 if a.memory_limit_mib else None
    if (a.memory_cgroup or a.memory_limit_mib) and memory_snapshot() is None:
        ap.error("cannot read the selected cgroup's memory and pressure counters")
    ncpu = os.cpu_count()
    if not a.any_cpus and (ncpu != BENCH_CPUS or len(os.sched_getaffinity(0)) != BENCH_CPUS):
        sys.exit(f"run.py: this host has {ncpu} CPUs ({len(os.sched_getaffinity(0))} usable); the scenarios are "
                 f"sized for {BENCH_CPUS}. Run it in a VM or container with {BENCH_CPUS} CPUs, or pass --any-cpus.")
    servers = [s for s in a.only.split(",") if s]
    scenarios = [s for s in a.scenarios.split(",") if s]
    out = pathlib.Path(a.out) if a.out else ROOT / "bench/results" / time.strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True, exist_ok=True)
    log_dir = out / "logs"
    log_dir.mkdir(exist_ok=True)
    provenance = capture_provenance(out, servers)
    meta = {"cpu": cpu_name(), "duration": a.duration, "repeats": a.repeats, "load1_max": a.load1_max,
            "started": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
            "versions": versions(), "provenance": provenance,
            "servers": {k: {"label": v["label"], "cmd": shlex.join(v["cmd"]),
                            "binary_sha256": file_sha256(v["cmd"][0]),
                            "features": {f: shlex.join(x) for f, x in v.get("features", {}).items()}}
                        for k, v in SERVERS.items() if k in servers},
            "scenarios": {k: {"label": v["label"], "kind": v["kind"], "group": v["group"], "procs": v["client"]["procs"],
                              "cmd": shlex.join(v["client"]["cmd"]),
                              **{f: v[f] for f in ("needs", "pair") if f in v}}
                          for k, v in SCENARIOS.items() if k in scenarios}}
    if a.netem:
        meta["netem"] = netem_describe(a.netem)
    echo = Echo()
    runs = []
    done_pairs = set()
    if a.replace:
        prev = json.load(open(out / "results.json"))
        runs = [r for r in prev["runs"] if r["server"] not in servers or r["scenario"] not in scenarios]
        for k in ("servers", "scenarios"):
            meta[k] = {**prev["meta"][k], **meta[k]}
        meta["replaced"] = prev["meta"].get("replaced", []) + [{"servers": servers, "scenarios": scenarios,
                                                                 "at": meta["started"]}]
        (out / "runs.jsonl").unlink(missing_ok=True)
        for r in runs:
            with open(out / "runs.jsonl", "a") as f:
                f.write(json.dumps(r) + "\n")
        servers_all = list(meta["servers"])
    elif a.resume:
        runs, done_pairs = load_resumed_runs(out / "runs.jsonl", servers, scenarios, a.repeats)
        tmp = out / "runs.jsonl.tmp"
        with open(tmp, "w") as f:
            for r in runs:
                f.write(json.dumps(r) + "\n")
        os.replace(tmp, out / "runs.jsonl")
        if done_pairs:
            print(f"[resume] kept {len(done_pairs)} complete scenario rounds ({len(runs)} runs)", flush=True)
        servers_all = servers
    else:
        servers_all = servers
    try:
        for rep in range(a.repeats):
            order = run_order(servers, rep)
            for scen in scenarios:
                if (rep, scen) in done_pairs:
                    continue
                for slot, sv in enumerate(order):
                    if not supports(sv, scen):
                        continue  # not a DNF: the server does not have what the row measures
                    started = time.time()
                    before = memory_snapshot()
                    load_before = load_snapshot()
                    if load1_exceeded(load_before, a.load1_max):
                        r = {"server": sv, "scenario": scen, "kind": SCENARIOS[scen]["kind"], "ok": False,
                             "abort_run": True, "error": f"host load1 {load_before['load1']} exceeds {a.load1_max}"}
                    else:
                        r = run_once(sv, scen, a.duration, echo, log_dir, rep)
                    after = memory_snapshot()
                    load_after = load_snapshot()
                    r["started_unix"] = started
                    r["finished_unix"] = time.time()
                    r["memory_before"] = before
                    r["memory_after"] = after
                    r["load_before"] = load_before
                    r["load_after"] = load_after
                    for key in ("cpu_some_us", "cpu_full_us"):
                        if load_before and load_after and key in load_before and key in load_after:
                            r[key] = load_after[key] - load_before[key]
                    if not r.get("abort_run") and load1_exceeded(load_after, a.load1_max):
                        r.update(ok=False, abort_run=True,
                                 error=f"host load1 {load_after['load1']} exceeds {a.load1_max}")
                    if before and after:
                        high = after["high_events"] - before["high_events"]
                        full_us = after["full_us"] - before["full_us"]
                        if high > 0 or full_us > 100000:
                            r.update(ok=False, abort_run=True,
                                     error=f"container memory pressure: {high} high events, {full_us} us full")
                    r["repeat"] = rep
                    r["slot"] = slot
                    runs.append(r)
                    msg = (f"{r['mib_s']:8.0f} MiB/s  {r['server_cpu_cores']:.2f} cores" if r["ok"] and r["kind"] == "tp"
                           else f"{r['mib_s']:8.0f} MiB/s back, {r['loss_pct']:.2f}% lost, {r['server_cpu_cores']:.2f} cores"
                           if r["ok"] and r["kind"] == "udp"
                           else f"p50 {r['p50_us']} us p99 {r['p99_us']} us" + (f" lost {r['lost']}" if "lost" in r else "")
                           if r["ok"] and r["kind"] == "rtt"
                           else f"{r['per_s']:.0f} streams/s" if r["ok"] else f"FAILED: {r.get('error')}")
                    print(f"[{rep + 1}/{a.repeats}] {sv:12s} {scen:12s} {msg}", flush=True)
                    with open(out / "runs.jsonl", "a") as f:
                        f.write(json.dumps(r) + "\n")
                    if r.get("abort_run"):
                        raise RuntimeError(f"benchmark stopped: {r['error']}; completed runs are in {out / 'runs.jsonl'}")
    finally:
        echo.close()
    summary = aggregate(runs)
    json.dump({"meta": meta, "summary": summary, "runs": runs}, open(out / "results.json", "w"), indent=1)
    md = markdown(summary, servers_all, meta)
    (out / "results.md").write_text(md)
    with open(out / "results.csv", "w") as f:
        keys = ["repeat", "server", "scenario", "kind", "ok", "mib_s", "server_cpu_cores", "mib_per_cpu_s",
                "server_peak_rss_mib", "client_stalls", "stalls", "p50_us", "p90_us", "p99_us", "p999_us", "mean_us", "rps", "per_s", "failed",
                "offered_mib_s", "loss_pct", "loss_up_pct", "loss_down_pct", "echo_drops", "lost"]
        f.write(",".join(keys) + "\n")
        for r in runs:
            f.write(",".join("" if r.get(k) is None else str(r[k]) for k in keys) + "\n")
    print(md)
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
