/*
 * src/env/env_capacity.c - Host-bench-first capacity routing for holyWisp envs.
 */
#include "holywisp/env.h"

#include <stdio.h>
#include <string.h>

#define ENV_DEVBOX_SATURATED_LOAD1 24.0

static double read_local_load1(void) {
	FILE *f = fopen("/proc/loadavg", "r");
	if (!f) return 0.0;
	double load1 = 0.0;
	if (fscanf(f, "%lf", &load1) != 1) load1 = 0.0;
	fclose(f);
	return load1;
}

void hw_env_capacity_route_eval(hw_env_work_kind kind, const hw_ci_bench_probe_result *bench, int devbox_saturated,
                                hw_env_capacity_decision *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));

	out->devbox_saturated = devbox_saturated ? 1 : 0;
	if (bench) {
		out->bench_state = bench->state;
		out->bench_load1 = bench->load1;
		out->bench_mem_avail_gib = bench->mem_available_gib;
		out->bench_disk_free_gib = bench->disk_free_gib;
	} else {
		out->bench_state = HW_BENCH_DOWN;
	}

	if (kind == HW_ENV_WORK_INTERACTIVE) {
		snprintf(out->target_host, sizeof(out->target_host), "devbox");
		out->deferred = 0;
		snprintf(out->reason, sizeof(out->reason), "interactive workload routes to local devbox");
		return;
	}

	if (bench && bench->state == HW_BENCH_OK) {
		snprintf(out->target_host, sizeof(out->target_host), "host-bench");
		out->deferred = 0;
		snprintf(out->reason, sizeof(out->reason), "host-bench healthy (load1=%.2f, mem_avail=%.1fGiB, disk=%.1fGiB)",
		         bench->load1, bench->mem_available_gib, bench->disk_free_gib);
		return;
	}

	snprintf(out->target_host, sizeof(out->target_host), "devbox");
	out->deferred = hw_ci_bench_should_defer(out->bench_state, out->devbox_saturated);
	const char *state_name = hw_ci_bench_state_name(out->bench_state);

	if (out->deferred) {
		snprintf(out->reason, sizeof(out->reason), "host-bench %s and devbox saturated; deferring heavy workload",
		         state_name);
	} else if (bench && bench->reason[0]) {
		snprintf(out->reason, sizeof(out->reason), "host-bench %s (%.96s); falling back to devbox", state_name,
		         bench->reason);
	} else {
		snprintf(out->reason, sizeof(out->reason), "host-bench %s; falling back to devbox", state_name);
	}
}

void hw_env_capacity_route(hw_env_work_kind kind, int force_refresh, hw_env_capacity_decision *out) {
	hw_ci_bench_probe_result bench = hw_ci_bench_probe(force_refresh);
	double load1 = read_local_load1();
	int saturated = (load1 >= ENV_DEVBOX_SATURATED_LOAD1) ? 1 : 0;
	hw_env_capacity_route_eval(kind, &bench, saturated, out);
}
