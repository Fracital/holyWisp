# Benchmarks

This directory compares holyWisp with other Wisp servers using the same method as
[wispmark](https://github.com/MercuryWorkshop/wispmark): a TCP echo service listens on loopback,
one Wisp server at a time sits in front of it, and clients push data through Wisp streams to the
echo port. The number that matters is how many bytes per second cross the echo port in one
direction. Our echo service counts those bytes itself (wispmark reads the same figure from iftop),
so the result does not depend on which client generated the traffic.

On top of throughput, the harness records how much CPU time the server used during each measurement
window, its process-lifetime peak RSS at the end, cgroup memory and pressure, and host load and CPU
pressure. It has two extra scenarios that the native client drives: round-trip latency for small
messages, and how quickly a server can open and close streams.

It also measures Wisp's UDP streams (see "UDP streams" below) on every server that has them, and
Wisp over WebTransport, which only holyWisp has, as a section of its own (see "WebTransport").

None of this runs as part of `make test`. It is a tool for development.

The last full run's tables are in [RESULTS.md](RESULTS.md) and its charts (PNG) in `charts/`, in light
and dark variants; the root README embeds three of them. Fresh runs land in `results/`, which git
ignores. To refresh the committed copies after a run:

```sh
cp bench/results/full/charts/*.png bench/charts/
```

and rebuild `RESULTS.md` from `results/full/results.md` plus the version table at its top.

## What is here

| File | Purpose |
| --- | --- |
| `echo.c` | The counting echo service. One thread per connection; prints `ns bytes conns udp_drops` every 100 ms. It listens on eight consecutive ports, which only the churn scenario uses (see below). The first port also echoes UDP datagrams, on four `SO_REUSEPORT` sockets that read and answer up to 64 at a time; the fourth field is the datagrams those sockets dropped for a full receive buffer. `--sink` reads and counts without answering, `--source` sends a pattern without being asked: the far ends of the one-direction modes. |
| `pump.c` | The native load generator, built on `libholywisp-client`. `tp` keeps N streams full while respecting CONTINUE, `up` does the same toward a sink and `down` reads N streams from a source (uploads and downloads apart), `rtt` measures latency with one message in flight, `churn` opens a stream, echoes one byte and closes it, over and over. `--udp` makes `tp` and `rtt` use UDP streams (see "UDP streams"). Every mode takes `-s https://...` with `--pin`, `--pin-key` or `--insecure` for WebTransport, and reports `connect_us` (connect and Wisp handshake); `tp`, `up` and `down` add `first_byte_us` and `churn` `open_p50_us` / `open_p99_us`, CONNECT to echoed byte. Prints one JSON line when it finishes. |
| `run.py` | Starts servers and clients, takes the measurements, and writes `results.json`, `runs.jsonl`, `results.csv` and `results.md`. |
| `test_run.py` | Unit tests for scenario sizing, rotation, timing checks, cgroup memory reporting, which servers a row runs on, the WebTransport rows' twins and the netem commands (`python3 -I -m unittest discover -s bench -p test_run.py`). |
| `charts.py` | Reads a results directory and produces `charts/*.svg` in the light theme and `charts/*-dark.svg` in the dark one (add `--png` for PNGs of both too) and `report.html`. |
| `configs/` | The wispurr configs. Flood protection, reputation and connection limits are off; loopback and literal IPs are allowed. There are two files because the Go build rejects the `frameObfuscation` key, and the Go file also sets `bufferRemainingLength` to 128, since the Go server deadlocks within seconds at the 32768 its shipped speed config uses. |

## The servers

`run.py` looks for the other servers in checkouts beside this one: `../<name>` from the
repository's root, or under `$BENCH_SRC` when that is set (for a worktree, whose parent is not
where the checkouts are).

- `holywisp` is `build/release/holywisp` with the stock config plus the flags that allow loopback targets.
- `holywisp-sockbuf` is the same with `--socket-buffer-size=33554432`, which matches wispurr's `socketBufferSize`. It is an optional profile (`--only`), not part of the published run.
- `wispurr-go` is `../wispurr/wispurr`, built with `go build -o wispurr main.go`.
- `wispurr-cpp` is `../wispurr-cpp23/wispurr`, built with `make -C cpp -j LDFLAGS="-flto=auto -O3 -s"`.
  GCC 16 also needs `#include <cstdint>` added to `cpp/src/json.cpp`.
- `wisp-python` is [wisp-server-python](https://github.com/MercuryWorkshop/wisp-server-python) cloned to
  `../wisp-server-python` and run as `python -m wisp.server --allow-loopback`. Two things about
  its install differ from a plain `pip install -e .`. Its venv is on Python 3.13 (`uv python install
  3.13`, `uv venv --python 3.13 .venv`, `uv pip install -e .`) because on 3.14 it tries to use
  subinterpreters and fails to start. And `websockets` is pinned below 14 (`uv pip install
  'websockets<14'`): with the current release its WebSocket reader blocks on a full per-stream queue
  and the connection deadlocks as soon as more than a couple of streams are busy, which drops it to
  a few MiB/s. With 13.1 it behaves the way wispmark's published results show. Its library's message
  limit is below `native-10-1m`'s packet plus the Wisp header, so that scenario is skipped as
  unsupported rather than counted as a DNF.
- `finalwisp` is [finalwisp](https://github.com/theogbob/finalwisp) cloned to `../finalwisp` and
  built with its own `bench/release.sh` (a static release build with its pinned nightly toolchain),
  run as `finalwisp --allow-loopback --allow-private --log-level error`, the way its own harness
  starts it. Its limits are off by default.
- `epoxy` is `epoxy-server` from [epoxy-tls](https://github.com/MercuryWorkshop/epoxy-tls), the
  server that epoxy's Wisp client is made for, cloned to `../epoxy-tls` and built with `cargo
  build --release` in `server/` (the repository pins a nightly toolchain). It reads
  `configs/epoxy-server-bench.toml`: its defaults plus the bind address, error-level logging and a
  `max_message_size` of 1 MiB plus the Wisp header. Its default of 64 KiB is smaller than one
  64 KiB packet from the native client with its 5-byte header, so out of the box it closes the
  connection on the first one.

The wisp-js client is wispmark's own `client/js/client.mjs`. Clone wispmark to `../wispmark`
and run `npm install` in `client/js`.

## Running it

```sh
make bench                                  # release build plus build/bench/{echo,pump}
python3 -I bench/run.py --duration 10 --repeats 12 --out bench/results/full
python3 -I bench/charts.py bench/results/full --png
```

The harness's scenarios use `tp`, `rtt` and `churn` over WebSockets, the same with `--udp`, and
the `wt-*` rows over WebTransport. The other modes are for a question at hand, run by hand on
loopback against services this machine owns:

```sh
build/bench/echo --sink 16403 & build/bench/echo --source 16404 &
build/bench/pump -s ws://127.0.0.1:16401/ --mode up --streams 1 --duration 10 127.0.0.1 16403
build/bench/pump -s ws://127.0.0.1:16401/ --mode down --streams 1 --duration 10 127.0.0.1 16404
build/bench/pump -s https://127.0.0.1:16401/ --insecure --mode rtt --duration 10 127.0.0.1 16402
```

(the last one needs the server's `webtransport` on). `holywisp-client --bench BYTES` has the same
directions as `--upload` and `--download`, and prints the connect and first-byte times under its
throughput line.

The scenarios are sized for a host with 8 CPUs, which the servers, the clients and the echo
service share, and `run.py` refuses to start on any other (`--any-cpus` overrides it, for numbers
that compare with nothing). The widest row is 8 connections. Every server starts one worker per
CPU it sees, and holyWisp and wisp-server-python count the online CPUs rather than their affinity,
so the host has to be an 8-CPU VM or container: `taskset` on a bigger machine leaves those two with
more workers than cores. The published run used an 8-CPU container (see
[RESULTS.md](RESULTS.md)).

The harness records cgroup memory use, socket memory and pressure before and after each run, and
samples them during throughput, UDP, RTT and churn runs. It stops if memory reaches 85% of the known
limit or if a run encounters memory pressure. If a container hides its parent cgroup's limit, supply
the container's visible aggregate cgroup and its actual limit, for example `--memory-cgroup
/sys/fs/cgroup --memory-limit-mib 16384`. Verify the limit against the host; an incorrect value
cannot protect the container. `/proc/loadavg` and `/proc/pressure/cpu` are recorded before and after
every run. `--load1-max N` additionally rejects and stops the matrix if the one-minute load is above
N; choose N for the host rather than treating a shared host's load as a universal threshold. The
harness also rejects a throughput sample if its echo and wall-clock intervals no longer agree.
Completed runs remain in `runs.jsonl` if a run is stopped.

The `provenance/` directory holds each selected source tree's `git diff --binary HEAD` and status,
plus the benchmark config files their command lines name. `results.json` records full Git HEADs,
dirty-state hashes, server binary SHA-256s and config SHA-256s. For an experimental binary, set
`HW_EXP_BIN` to the binary and `HW_EXP_SOURCE` to its source checkout when those are not the default
`build/exp/holywisp` and this repository. `server_peak_rss_mib` is the process-lifetime `VmHWM` read
at the end, not a high-water limited to the measurement window.

Within a scenario the servers run one after another, and the order rotates by one each repeat
(reversing after every full rotation). That matters more than it sounds: the first run of a
scenario inherits the state the previous scenario left the host in. On the 16-vCPU VM of an
earlier run, the server that ran first after a light scenario was 6 to 10% slower with 8
connections for most of its window, and the one that ran first after a scenario that saturated
the host measured a 47 us median round trip against 75 to 87 us for the same server one slot
later. So use a repeat count that is a multiple of the number of servers (with the six servers
of the published run, 6 gives every server every slot once and 12, which it used, gives each slot
twice and also balances which server it follows); with any other count the medians favour or
penalise whoever held the first slot more often.

Use `--only holywisp,wispurr-cpp` or `--scenarios native-10,rtt-64` to run part of the matrix,
`--replace` with `--only` to re-measure one server and splice it into an existing results
directory, and `--resume` with `--out` to keep every complete paired `(repeat, scenario)` group
from a prior `runs.jsonl` and re-run only the remaining or aborted ones. The exact command line for
every server and scenario is stored in `results.json` under `meta`.

The churn scenario gives each of its eight connections its own echo port. Against a single port
every server measured the same 15 to 18 thousand streams a second, Python included, with nearly
all of the server's CPU time inside `connect()`: a server that dials one address and port that
often leaves the kernel hunting for a free local port to that destination, and the row measured
the hunt. On the desktop the same holyWisp binary did 15,600 streams/s at 380 us of CPU per
stream against one port and 80,300 at 49 us against eight.

## UDP streams

The `udp-*` rows open Wisp UDP streams (CONNECT type 0x02) over the WebSocket to the echo
service's UDP port, which is the same number as its first TCP port. Every server in `SERVERS` has
UDP streams, on by default and under the same loopback rule as its TCP streams, so only holyWisp
gets a flag (`--allow-udp=on`, its default as well). A row runs on the servers whose `features`
name what it `needs`. `udp-rtt` is a separate capability from windowed `udp` throughput, since
a server can relay UDP but hold a single response in its writer. An unsupported row is skipped,
not counted as a DNF.

| Server | UDP streams | Enabled by | Notes for these rows |
| --- | --- | --- | --- |
| holyWisp | yes | `allow-udp` (on) | Uses batched UDP reads and writes and requests a 1 MiB receive buffer per UDP stream by default, subject to per-connection, per-IP, server-wide and kernel caps; a socket can still drop datagrams when its actual receive buffer is full. |
| wispurr (Go) | yes | `allowUDP` (true, also in its bench config) | One goroutine reads each socket into a 1 MiB buffer as fast as the WebSocket takes it. |
| wispurr (C++23) | yes | `allowUDP` (true, also in its bench config) | At most 4 reads per stream per pass of its loop. A datagram over about 16 KiB can be cut short at the end of an arena block; 1200 bytes is safe. |
| epoxy-server | throughput only | `[stream] allow_udp` (true) | Windowed UDP throughput works. Its UDP relay writes answers without flushing the writer; with one datagram in flight the `udp-rtt-64` pump times out, so that scenario is skipped as unsupported. This was reproduced locally: 134 MiB/s at 32 in flight but a failed one-in-flight RTT run. |
| finalwisp | yes | on unless `--no-udp` | Reads up to 8 datagrams per `recvmmsg` and stops reading a stream whose queue to the client is past its mark. |
| wisp-server-python | yes (v1 only) | on unless `--block-udp` | Unbounded datagram queue from the remote. A full per-stream queue toward the remote blocks the connection's reader. |

The effective UDP receive buffer matters: the kernel's default is typically 212,992 bytes, but
holyWisp now requests a larger buffer, and an operator can tune socket buffers for other servers.
On Linux, `SO_RCVBUF` is doubled for bookkeeping and can be limited by `net.core.rmem_max`;
without `CAP_NET_ADMIN`, `SO_RCVBUFFORCE` cannot override that limit. The per-IP and server-wide
budgets cap holyWisp's extra requested capacity, not the kernel defaults of every active socket.
Of the servers that read into a bounded socket buffer, that buffer is where they lose datagrams.
Of the ones with an unbounded queue in user space, the queue grows instead.

**The load is a closed loop, not a fixed rate.** UDP has no flow control, and the pump does not
pretend to have any. It keeps a fixed number of 1200-byte datagrams, the size QUIC sends, in flight
on each stream. A datagram leaves when one comes back or is declared lost. A datagram is declared
lost when three datagrams sent after it have come back, or when it has been out for 200 ms. These
are QUIC's two thresholds, so a datagram the server loses does not hold its slot for long. The
counts in the report are what happened, not what the heuristic guessed. A datagram that comes back
after it was declared lost counts as delivered. Each datagram carries its sequence number and its
send time, so the pump also reports the round trip under load (p50, p99).

A fixed offered rate would measure one of two things, and neither of them is the server. Below
what every server can relay, every server delivers the offer and they all tie. Above it, the loss
depends on how far above the offer is. A single offer would land in a different place for every
server (tens of MiB/s for wisp-server-python, hundreds for the C servers), and choosing a rate per
server would be choosing the result. The closed loop asks every server the same question: with N
datagrams outstanding, how fast does it turn them around, and how many of them does it lose? It is
also how real UDP over Wisp behaves, because QUIC and WebRTC are congestion-controlled and keep a
window in flight.

The windows:

- **32 in flight** fits in any socket buffer on the path. 32 datagrams of 1200 bytes are about
  74 KiB of the kernel's accounting, which charges each one about 2.3 KiB, against 208 KiB. Loss
  here is a server dropping datagrams itself.
- **256 in flight** does not fit. It shows which servers read promptly or queue in user space
  instead. The split between "lost before the echo" (client to server to echo) and "lost after the
  echo" (echo to server to client) shows where the loss happened. These two are shares of
  everything the pump sent in the run, warmup and drain included, set against the echo's byte
  counter from before the pump started to after it ended. Taken over the window alone, the 100 ms
  between the echo's lines put a percent of noise into them. The echo service's own drops
  are counted separately (`echo_drops`) and have been zero.
- **8 connections of 32** is the multi-core row.

For each UDP row, `run.py` gives every pump the same absolute `CLOCK_MONOTONIC` start time, 1.5 s
of warmup plus a 2 s connection-and-settle margin after launch. A pump that cannot be ready by then
fails the run rather than opening a different window. Each pump prints `{"event":"window"}` and
`{"event":"window_end"}` at those shared edges and includes the absolute window in its final report;
`run.py` rejects a run whose reports do not all name the requested window. It samples the server's
CPU and the echo's counters at the shared edges, including for the eight-connection row. After the
window each pump stops sending and waits 1 s for datagrams still on their way. `mib_s` is the payload
of the window's datagrams that came back, per second of window. `offered_mib_s` is what was sent, and
`loss_pct` is the difference.

**What limits these rows.** A datagram of 1200 bytes costs per packet, not per byte, so on
loopback the rate is set by system calls and wakeups through the whole chain of pump, server and
echo. In one test on the 32-thread desktop, holyWisp moved about 44,000 datagrams a second with 64
in flight while no process was near a full core. The same test with `--busy-poll-us=100` on the
server alone did 67,000. A harness run on the same desktop shortly after measured 133,000 with 32
in flight. On a machine that is not dedicated to the run, these rows are noisier than the TCP
ones. The pump and the echo are the same for every server, so the rows still compare
servers. Do not read their absolute numbers as what a server can relay over a real network.

`udp-rtt-64` is the 64-byte round trip, with one datagram in flight. A datagram that does not come
back within 200 ms is counted as lost (`lost`), and the next one is sent.

## WebTransport

holyWisp is the only server here that speaks Wisp over WebTransport (QUIC over UDP,
docs/webtransport.md), so its `wt-*` rows are not a contest. Each one is the WebTransport twin
(`pair`) of a WebSocket row with the same pump arguments, sent to
`-s https://127.0.0.1:16401/ --insecure` with the server started with `--webtransport=on` (and
`--allow-udp=on`). The twins are:

| WebTransport row | WebSocket row |
| --- | --- |
| `wt-native-1` | `native-1` |
| `wt-native-10` | `native-10` |
| `wt-rtt-64` | `rtt-64` |
| `wt-udp-1200-w32` | `udp-1200-w32` |

In `wt-udp-1200-w32`, the client requests QUIC DATAGRAM transport for each Wisp UDP DATA packet.
Its 1205-byte Wisp frame does not fit the initial QUIC datagram limit, so the library sends it
reliably on the Wisp stream until a path MTU probe raises the limit. On an ordinary loopback path
this normally happens during settling, but a lossy or constrained path can delay or prevent the
probe. This row measures the complete WebTransport implementation, including that fallback; it
does not guarantee that every measured UDP packet was carried as an unreliable QUIC DATAGRAM.

`results.md` and `report.html` give these rows a section per selected WebTransport-capable binary
(including `holywisp-exp` when chosen), with its own WebSocket twin and their ratio. They never appear in
a table or chart where the other servers have a column. On loopback QUIC pays for encryption, its
own congestion control and its pacer, and gets nothing back. Expect it to lose there. Its case is a
path with delay and loss, which is the next section.

## A lossy path

`--netem SPEC` runs the whole matrix on a path with delay and loss between the clients and the
server. Run it for holyWisp's pairs like this:

```sh
python3 -I bench/run.py --netem 'delay 10ms loss 0.3%' --only holywisp \
  --scenarios native-1,native-10,rtt-64,udp-1200-w32,wt-native-1,wt-native-10,wt-rtt-64,wt-udp-1200-w32 \
  --duration 20 --repeats 6 --out bench/results/netem
```

`run.py` re-executes itself under `unshare -Urn` and verifies that its network namespace differs
from the original one through an inherited namespace descriptor before configuring `lo`.
The re-exec environment marker alone is
not accepted as proof of isolation. This gives it a user namespace and a network namespace of its
own, where it is root and owns `lo`. This needs no privilege on the host. Inside
that namespace, servers, clients and the echo service all run as usual:

- `lo` gets an MTU of 1500, so TCP segments and QUIC packets have a real path's size.
- A `prio` qdisc puts every packet to or from port 16401 (the client's side, TCP and UDP alike)
  into a band that has `tbf` and then `netem SPEC` under it.
- Everything else, the server's traffic with the echo service, passes untouched.

Every packet crosses `lo` once, so `delay 10ms loss 0.3%` gives a 20 ms round trip with 0.3% loss
each way.

The `tbf` is there because netem drops a GSO or TSO super-packet whole: 64 KiB of TCP, or a whole
burst of QUIC datagrams that holyWisp wrote with one `sendmsg`. Measured with netem alone at 10%
loss, it dropped 214 of 2,000 ten-datagram writes, so it dropped writes, not datagrams. `tbf` cuts
every skb larger than its 1600-byte bucket into the packets a wire would carry before netem sees
them. Its 40 Gbit/s rate is far above anything these rows reach. netem's queue limit is raised
from 1000 packets, which is 150 MB/s at 10 ms, to a million, unless SPEC names one. The qdiscs in
force are recorded in `results.json` under `meta.netem`.

This path is not free: with `--netem 'delay 0ms'`, one native TCP stream through holyWisp did
251 MiB/s on the desktop, against about 1,800 on plain loopback. The cost is the MTU of 1500 and
the per-packet work in tbf and netem. At 20 ms and 0.3% the rows reach 1 to 50 MiB/s, so the path
is not what limits them.

Read the UDP row on this path differently. With 32 datagrams of 1200 bytes in flight and a 20 ms
round trip, the closed loop cannot pass 32 × 1200 B / 20 ms, which is 1.8 MiB/s. That bound
belongs to the window, not to the transport. What the row shows is how close each transport comes
to the bound. Over a WebSocket, a lost TCP segment holds up every datagram behind it until it is
retransmitted. Over WebTransport, a lost datagram is only lost.

The host needs user namespaces and the `sch_prio`, `sch_tbf` and `sch_netem` modules. A process in
a user namespace cannot load modules, so in a container they must already be loaded on the host,
and the container must allow nested user namespaces (`nesting=1` on Proxmox). Without these,
`run.py` stops at the `tc` command that failed and names it.

## Reading the results

Throughput cells are MiB/s in one direction, the median of the repeats; the whiskers in the charts
show the spread. "MiB per CPU-second" is the bytes relayed divided by the CPU time the server spent
in the same window, which tells you what each server costs per byte.

UDP cells are MiB/s delivered back to the client, with the share of the window's datagrams that
never came back (see "UDP streams"). In UDP tables `n/a` marks a server without UDP streams
(none so far), which is not a DNF.

A `DNF` means either that no byte reached the echo port during the measurement window or that a
client exited with an error. The reason is in `runs.jsonl` and in the per-run logs under `logs/`.
The pump also reports `stalls`: the number of times every stream had used up its CONTINUE window
and the server sent nothing for two seconds. The harness carries that through as `client_stalls`.
