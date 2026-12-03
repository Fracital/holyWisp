#!/usr/bin/env python3
"""Unit tests for benchmark bookkeeping; no servers or network access required."""
import importlib.util
import os
import pathlib
import tempfile
import unittest
from unittest import mock

spec = importlib.util.spec_from_file_location("bench_run", pathlib.Path(__file__).with_name("run.py"))
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)
charts_spec = importlib.util.spec_from_file_location("bench_charts", pathlib.Path(__file__).with_name("charts.py"))
charts = importlib.util.module_from_spec(charts_spec)
charts_spec.loader.exec_module(charts)


class BenchmarkTests(unittest.TestCase):
    def test_eight_cpu_scenarios(self):
        self.assertEqual(bench.BENCH_CPUS, 8)
        self.assertNotIn("native-16x4", bench.SCENARIOS)
        self.assertTrue(all(s["client"]["procs"] <= 8 for s in bench.SCENARIOS.values()))

    def test_run_order_balances_slots(self):
        servers = list(range(6))
        orders = [bench.run_order(servers, i) for i in range(12)]
        for server in servers:
            for slot in range(6):
                self.assertEqual(sum(order[slot] == server for order in orders), 2)

    def test_measurement_intervals(self):
        self.assertTrue(bench.measurement_interval_ok(10, 10.0, 10.1))
        self.assertFalse(bench.measurement_interval_ok(10, 7.868, 10.0))
        self.assertFalse(bench.measurement_interval_ok(10, 10.0, 20.0))
        self.assertFalse(bench.measurement_interval_ok(10, 12.1, 12.1))

    def test_udp_window_alignment(self):
        reports = [{"window_open_us": 5000, "window_close_us": 15000} for _ in range(8)]
        self.assertTrue(bench.udp_window_ok(reports, 5000, 0.01))
        self.assertFalse(bench.udp_window_ok([], 5000, 0.01))
        self.assertFalse(bench.udp_window_ok(reports[:-1] + [{}], 5000, 0.01))
        reports[3] = {"window_open_us": 6000, "window_close_us": 16000}
        self.assertFalse(bench.udp_window_ok(reports, 5000, 0.01))

    def test_feature_gating(self):
        published = [k for k in bench.SERVERS if k not in ("holywisp-exp", "holywisp-sockbuf")]
        for scen, s in bench.SCENARIOS.items():
            runs_on = [k for k in published if bench.supports(k, scen)]
            if s.get("needs") in ("webtransport", "webtransport-udp"):
                self.assertEqual(runs_on, ["holywisp"], scen)
            elif s.get("needs") == "udp-rtt":
                self.assertEqual(runs_on, [k for k in published if k != "epoxy"], scen)
            elif s.get("needs") == "tcp-1m":
                self.assertEqual(runs_on, [k for k in published if k != "wisp-python"], scen)
            else:
                self.assertEqual(runs_on, published, scen)
        self.assertEqual(bench.server_cmd("holywisp", "native-1"), bench.SERVERS["holywisp"]["cmd"])
        self.assertIn("--webtransport=on", bench.server_cmd("holywisp", "wt-native-1"))
        self.assertIn("--allow-udp=on", bench.server_cmd("holywisp", "udp-1200-w32"))
        self.assertEqual(bench.server_cmd("epoxy", "udp-1200-w32"), bench.SERVERS["epoxy"]["cmd"])
        self.assertTrue(bench.supports("epoxy", "udp-1200-w32"))
        self.assertFalse(bench.supports("epoxy", "udp-rtt-64"))
        self.assertTrue(bench.supports("holywisp-exp", "wt-udp-1200-w32"))
        self.assertTrue(bench.supports("holywisp", "native-10-1m"))
        self.assertFalse(bench.supports("wisp-python", "native-10-1m"))

    def test_unsupported_throughput_is_na_everywhere(self):
        summary = {"native-10-1m": {}}
        md = bench.markdown(summary, ["wisp-python"], {"cpu": "test", "duration": 10, "repeats": 1})
        self.assertIn("n/a", md)
        self.assertNotIn("DNF", md)
        meta = {"servers": {"wisp-python": {"features": {}}, "holywisp": {"features": {"tcp-1m": []}}},
                "scenarios": {"native-10-1m": {"needs": "tcp-1m"}}}
        values = {"wisp-python": charts.metric(meta, summary, "native-10-1m", "wisp-python", "mib_s"),
                  "holywisp": 10}
        svg = charts.grouped_bars_h("t", "s", [("native-10-1m", "1 MiB")], ["wisp-python", "holywisp"],
                                    {"wisp-python": "Python", "holywisp": "holyWisp"}, [values], "MiB/s")
        self.assertIn("n/a", svg)

    def test_load_ceiling(self):
        self.assertTrue(bench.load1_exceeded({"load1": 9.0}, 8.0))
        self.assertFalse(bench.load1_exceeded({"load1": 7.0}, 8.0))
        self.assertFalse(bench.load1_exceeded(None, 8.0))
        self.assertFalse(bench.load1_exceeded({"load1": 99.0}, None))

    def test_transport_pairs(self):
        for scen, s in bench.SCENARIOS.items():
            if s["group"] != bench.TRANSPORT_GROUP:
                self.assertNotIn("pair", s)
                continue
            twin = bench.SCENARIOS[s["pair"]]
            self.assertEqual(s["kind"], twin["kind"], scen)
            self.assertNotEqual(twin["group"], bench.TRANSPORT_GROUP)
            # Same pump arguments but the URL: https:// and --insecure in place of ws://.
            strip = lambda cmd: [a for a in cmd if not a.startswith(("ws://", "https://")) and a != "--insecure"]  # noqa: E731
            self.assertEqual(strip(s["client"]["cmd"]), strip(twin["client"]["cmd"]), scen)

    def test_transport_report_respects_server_selection(self):
        summary = {
            "udp-1200-w32": {
                "holywisp": {"mib_s": 10, "loss_pct": 0, "server_cpu_cores": 1},
                "holywisp-exp": {"mib_s": 20, "loss_pct": 0, "server_cpu_cores": 1},
            },
            "wt-udp-1200-w32": {
                "holywisp": {"mib_s": 30, "loss_pct": 0, "server_cpu_cores": 1},
                "holywisp-exp": {"mib_s": 40, "loss_pct": 0, "server_cpu_cores": 1},
            },
        }
        exp = "\n".join(bench.transport_markdown(summary, ["holywisp-exp"]))
        self.assertIn("holyWisp (experimental build) alone", exp)
        self.assertIn("2.00x", exp)
        self.assertNotIn("holyWisp (C11) alone", exp)
        both = "\n".join(bench.transport_markdown(summary, ["holywisp", "holywisp-exp"]))
        self.assertIn("3.00x", both)
        self.assertIn("2.00x", both)
        self.assertEqual(both.count("alone: WebSocket against WebTransport"), 2)
        self.assertEqual(bench.transport_markdown(summary, ["epoxy"]), [])

    def test_netem_commands(self):
        cmds = bench.netem_commands("delay 10ms loss 0.3%")
        netem = next(c for c in cmds if "netem" in c)
        self.assertEqual(netem[netem.index("netem") + 1:], ["delay", "10ms", "loss", "0.3%", "limit", "1000000"])
        netem = next(c for c in bench.netem_commands("delay 5ms limit 50") if "netem" in c)
        self.assertEqual(netem[-2:], ["limit", "50"])
        filters = [c for c in cmds if c[1] == "filter"]
        self.assertEqual({c[c.index("match") + 2] for c in filters}, {"dport", "sport"})
        self.assertTrue(all(str(bench.WISP_PORT) in c for c in filters))

    def test_netem_rejects_missing_isolation_before_tc(self):
        with mock.patch.object(bench, "netem_isolated", return_value=False), mock.patch.object(
                bench.subprocess, "run") as run:
            with self.assertRaisesRegex(SystemExit, "outside a separate network namespace"):
                bench.netem_setup("delay 10ms")
            run.assert_not_called()

    def test_netem_requires_a_distinct_network_namespace_fd(self):
        parent = os.open("/proc/self/ns/net", os.O_RDONLY)
        try:
            with mock.patch.dict(os.environ, {"BENCH_NETEM_PARENT_NS_FD": str(parent)}):
                self.assertFalse(bench.netem_isolated())  # same namespace
            with tempfile.TemporaryFile() as unrelated:
                with mock.patch.dict(os.environ, {"BENCH_NETEM_PARENT_NS_FD": str(unrelated.fileno())}):
                    self.assertFalse(bench.netem_isolated())  # not a netns descriptor
        finally:
            os.close(parent)

    def test_provenance_hash(self):
        with tempfile.TemporaryDirectory() as d:
            path = pathlib.Path(d) / "input"
            path.write_bytes(b"abc")
            self.assertEqual(bench.file_sha256(path),
                             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
            self.assertIsNone(bench.file_sha256(path.with_name("missing")))

    def test_memory_snapshot(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            for name, value in {
                "memory.current": "1000\n", "memory.high": "max\n", "memory.max": "4096\n",
                "memory.stat": "anon 50\nsock 125\n", "memory.events": "low 0\nhigh 2\n",
                "memory.pressure": "some avg10=0.00 total=100\nfull avg10=0.00 total=50\n",
            }.items():
                (root / name).write_text(value)
            old = bench.BENCH_MEMORY_CGROUP
            try:
                bench.BENCH_MEMORY_CGROUP = root
                self.assertEqual(bench.memory_snapshot(), {
                    "current": 1000, "high_limit": None, "max_limit": 4096,
                    "sock": 125, "high_events": 2, "full_us": 50,
                })
                (root / "memory.current").unlink()
                self.assertIsNone(bench.memory_snapshot())
            finally:
                bench.BENCH_MEMORY_CGROUP = old

    def test_load_resumed_runs(self):
        import json
        servers = ["holywisp", "holywisp-exp", "finalwisp"]
        scenarios = ["native-1", "native-10"]
        with tempfile.TemporaryDirectory() as d:
            p = pathlib.Path(d) / "runs.jsonl"
            # Missing file starts fresh.
            self.assertEqual(bench.load_resumed_runs(p, servers, scenarios, 3), ([], set()))
            rows = [
                # Repeat 0 native-1: complete (all 3 servers).
                {"repeat": 0, "scenario": "native-1", "server": "holywisp", "ok": True, "mib_s": 100},
                {"repeat": 0, "scenario": "native-1", "server": "holywisp-exp", "ok": True, "mib_s": 105},
                {"repeat": 0, "scenario": "native-1", "server": "finalwisp", "ok": True, "mib_s": 95},
                # Repeat 0 native-10: aborted on finalwisp -> whole paired group dropped.
                {"repeat": 0, "scenario": "native-10", "server": "holywisp", "ok": True, "mib_s": 200},
                {"repeat": 0, "scenario": "native-10", "server": "holywisp-exp", "ok": True, "mib_s": 210},
                {"repeat": 0, "scenario": "native-10", "server": "finalwisp", "ok": False, "abort_run": True},
                # Repeat 1 native-1: complete with a non-aborted DNF.
                {"repeat": 1, "scenario": "native-1", "server": "holywisp-exp", "ok": True, "mib_s": 110},
                {"repeat": 1, "scenario": "native-1", "server": "finalwisp", "ok": False},
                {"repeat": 1, "scenario": "native-1", "server": "holywisp", "ok": True, "mib_s": 102},
                # Out-of-range repeat and unselected server are ignored.
                {"repeat": 3, "scenario": "native-1", "server": "holywisp", "ok": True, "mib_s": 999},
                {"repeat": 0, "scenario": "native-1", "server": "epoxy", "ok": True, "mib_s": 50},
            ]
            p.write_text("\n".join(json.dumps(r) for r in rows) + "\n")
            kept, done = bench.load_resumed_runs(p, servers, scenarios, 3)
            self.assertEqual(done, {(0, "native-1"), (1, "native-1")})
            self.assertEqual(len(kept), 6)
            # Preserves rotated run_order for each repeat.
            self.assertEqual([r["server"] for r in kept[:3]], bench.run_order(servers, 0))
            self.assertEqual([r["server"] for r in kept[3:]], bench.run_order(servers, 1))
            # Unsupported server (wisp-python on native-10-1m) is not required.
            p2 = pathlib.Path(d) / "runs2.jsonl"
            p2.write_text(json.dumps({"repeat": 0, "scenario": "native-10-1m", "server": "holywisp", "ok": True}) + "\n")
            kept2, done2 = bench.load_resumed_runs(p2, ["holywisp", "wisp-python"], ["native-10-1m"], 1)
            self.assertEqual(done2, {(0, "native-10-1m")})
            self.assertEqual(len(kept2), 1)


if __name__ == "__main__":
    unittest.main()
