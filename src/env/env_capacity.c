/*
 * src/env/env_capacity.c - Pool-backed capacity routing for holyWisp envs.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/env.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define ENV_LOCAL_SATURATED_NORM_LOAD 1.5

static int read_local_nproc(void) {
	long n = sysconf(_SC_NPROCESSORS_ONLN);
	if (n < 1) return 1;
	if (n > 4096) return 4096;
	return (int)n;
}

static double read_local_load1(void) {
	FILE *f = fopen("/proc/loadavg", "r");
	if (!f) return 0.0;
	double load1 = 0.0;
	if (fscanf(f, "%lf", &load1) != 1) load1 = 0.0;
	fclose(f);
	return load1 < 0.0 ? 0.0 : load1;
}

static double read_local_psi_cpu_avg10(void) {
	FILE *f = fopen("/proc/pressure/cpu", "r");
	if (!f) return 0.0;
	char line[256];
	double avg10 = 0.0;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "some ", 5) == 0) {
			const char *p = strstr(line, "avg10=");
			if (p && sscanf(p + 6, "%lf", &avg10) == 1) break;
		}
	}
	fclose(f);
	return avg10 < 0.0 ? 0.0 : avg10;
}

static uint64_t read_local_mem_avail_mib(void) {
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f) return 0;
	char line[256];
	unsigned long long kb = 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) break;
	}
	fclose(f);
	return (uint64_t)(kb / 1024ULL);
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

	hw_env_pool pool;
	memset(&pool, 0, sizeof(pool));

	if (bench && bench->state == HW_BENCH_OK && pool.node_count < HW_ENV_MAX_NODES) {
		hw_env_node *bn = &pool.nodes[pool.node_count++];
		snprintf(bn->node_id, sizeof(bn->node_id), "host-bench");
		bn->role = HW_ENV_ROLE_BUILDER;
		bn->state = HW_ENV_NODE_OK;
		bn->nproc = 28;
		bn->load1 = bench->load1 >= 0.0 ? bench->load1 : 0.0;
		bn->psi_cpu_avg10 = 0.0;
		bn->mem_avail_mib =
		    bench->mem_available_gib > 0.0 ? (uint64_t)(bench->mem_available_gib * 1024.0) : HW_ENV_MIN_MEM_AVAIL_MIB;
		bn->disk_free_gib = bench->disk_free_gib > 0.0 ? (uint64_t)bench->disk_free_gib : 0;
		bn->temp_mc = -1;
		bn->on_ac = 1;
		bn->authed = 1;
	} else if (!out->devbox_saturated && pool.node_count < HW_ENV_MAX_NODES) {
		hw_env_node *ln = &pool.nodes[pool.node_count++];
		snprintf(ln->node_id, sizeof(ln->node_id), "devbox");
		ln->role = HW_ENV_ROLE_COORDINATOR;
		ln->state = HW_ENV_NODE_OK;
		ln->nproc = read_local_nproc();
		ln->load1 = read_local_load1();
		ln->psi_cpu_avg10 = read_local_psi_cpu_avg10();
		uint64_t avail_mib = read_local_mem_avail_mib();
		ln->mem_avail_mib = avail_mib > 0 ? avail_mib : HW_ENV_MIN_MEM_AVAIL_MIB;
		ln->temp_mc = -1;
		ln->on_ac = 1;
		ln->authed = 1;
	}

	char pool_reason[sizeof(out->reason)] = "";
	const hw_env_node *selected = hw_env_pool_select(&pool, kind, pool_reason, sizeof(pool_reason));
	if (selected && strcmp(selected->node_id, "host-bench") == 0) {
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
	} else if (pool_reason[0]) {
		snprintf(out->reason, sizeof(out->reason), "host-bench %s (%.96s); falling back to devbox", state_name,
		         pool_reason);
	} else {
		snprintf(out->reason, sizeof(out->reason), "host-bench %s; falling back to devbox", state_name);
	}
}

void hw_env_capacity_route(hw_env_work_kind kind, int force_refresh, hw_env_capacity_decision *out) {
	hw_ci_bench_probe_result bench = hw_ci_bench_probe(force_refresh);
	int nproc = read_local_nproc();
	double load1 = read_local_load1();
	double psi_cpu = read_local_psi_cpu_avg10();
	double norm_load = (load1 / (double)nproc) + (psi_cpu / 100.0);
	int saturated = (norm_load >= ENV_LOCAL_SATURATED_NORM_LOAD) ? 1 : 0;
	hw_env_capacity_route_eval(kind, &bench, saturated, out);
}
