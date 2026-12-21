/*
 * bench/bench_ext_dnr.c - Benchmark fast-path domain DNR rules vs regex DNR rules,
 * measuring 1-thread vs 4-thread concurrent rwlock matching on 1,000 and 10,000 rule sets.
 */
#include "holywisp/ext_runtime.h"
#include "server/ext_internal.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BENCH_URL_COUNT 256
#define BENCH_URL_CAP   96

typedef struct start_gate {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int ready;
	int target;
	int go;
} start_gate;

typedef struct bench_url {
	char s[BENCH_URL_CAP];
} bench_url;

typedef struct worker_arg {
	const hw_ext_registry *reg;
	const char *ext_id;
	const bench_url *urls;
	size_t ops;
	size_t seed;
	start_gate *gate;
	uint64_t sink;
} worker_arg;

static uint64_t now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void read_loadavg(char *out, size_t cap) {
	FILE *fp = fopen("/proc/loadavg", "r");
	if (!fp) {
		snprintf(out, cap, "n/a");
		return;
	}
	if (!fgets(out, (int)cap, fp)) {
		snprintf(out, cap, "n/a");
	} else {
		size_t len = strlen(out);
		while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) out[--len] = '\0';
	}
	fclose(fp);
}

static void write_manifest(const char *dir) {
	char path[512];
	snprintf(path, sizeof(path), "%s/manifest.json", dir);
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		fprintf(stderr, "bench_ext_dnr: failed to create %s\n", path);
		exit(1);
	}
	fprintf(fp,
	        "{\n"
	        "  \"manifest_version\": 3,\n"
	        "  \"name\": \"BenchExt\",\n"
	        "  \"version\": \"1.0.0\",\n"
	        "  \"declarative_net_request\": {\n"
	        "    \"rule_resources\": [\n"
	        "      { \"id\": \"bench\", \"enabled\": true, \"path\": \"rules.json\" }\n"
	        "    ]\n"
	        "  }\n"
	        "}\n");
	fclose(fp);
}

static void write_rules(const char *dir, size_t rule_count, int use_regex) {
	char path[512];
	snprintf(path, sizeof(path), "%s/rules.json", dir);
	FILE *fp = fopen(path, "wb");
	if (!fp) {
		fprintf(stderr, "bench_ext_dnr: failed to create %s\n", path);
		exit(1);
	}
	fputs("[\n", fp);
	for (size_t i = 0; i < rule_count; i++) {
		int prio = (int)(i % 5) + 1;
		const char *action = (i % 10 == 0) ? "allow" : "block";
		if (use_regex) {
			fprintf(fp,
			        "  {\"id\":%zu,\"priority\":%d,\"action\":{\"type\":\"%s\"},"
			        "\"condition\":{\"regexFilter\":\"^https://([a-z0-9-]+\\\\.)*d%05zu\\\\.example(/|$)\"}}%s\n",
			        i + 1, prio, action, i, (i + 1 < rule_count) ? "," : "");
		} else {
			fprintf(fp,
			        "  {\"id\":%zu,\"priority\":%d,\"action\":{\"type\":\"%s\"},"
			        "\"condition\":{\"urlFilter\":\"||d%05zu.example^\"}}%s\n",
			        i + 1, prio, action, i, (i + 1 < rule_count) ? "," : "");
		}
	}
	fputs("]\n", fp);
	fclose(fp);
}

static void *worker_fn(void *arg) {
	worker_arg *wa = arg;
	pthread_mutex_lock(&wa->gate->mu);
	wa->gate->ready++;
	if (wa->gate->ready == wa->gate->target) {
		wa->gate->go = 1;
		pthread_cond_broadcast(&wa->gate->cv);
	} else {
		while (!wa->gate->go) {
			pthread_cond_wait(&wa->gate->cv, &wa->gate->mu);
		}
	}
	pthread_mutex_unlock(&wa->gate->mu);

	uint64_t sink = 0;
	hw_ext_match_result res;
	size_t idx = wa->seed;
	for (size_t i = 0; i < wa->ops; i++) {
		const char *url = wa->urls[idx & (BENCH_URL_COUNT - 1)].s;
		idx++;
		int m = hw_ext_match_url(wa->reg, wa->ext_id, url, HW_EXT_RES_MAIN_FRAME, &res);
		if (m > 0) sink += (uint64_t)res.matched_rule_id + (uint64_t)res.action;
	}
	wa->sink = sink;
	return NULL;
}

static double run_timed(const hw_ext_registry *reg, const char *ext_id,
                        const bench_url *urls, size_t total_ops,
                        int threads, uint64_t *sink_out) {
	start_gate gate;
	pthread_mutex_init(&gate.mu, NULL);
	pthread_cond_init(&gate.cv, NULL);
	gate.ready = 0;
	gate.target = threads;
	gate.go = 0;

	worker_arg args[4];
	pthread_t tids[4];
	size_t per_thread = total_ops / (size_t)threads;
	for (int t = 0; t < threads; t++) {
		args[t].reg = reg;
		args[t].ext_id = ext_id;
		args[t].urls = urls;
		args[t].ops = per_thread;
		args[t].seed = (size_t)t * 37u;
		args[t].gate = &gate;
		args[t].sink = 0;
	}

	uint64_t t0 = now_ns();
	if (threads == 1) {
		worker_fn(&args[0]);
	} else {
		for (int t = 0; t < threads; t++) {
			if (pthread_create(&tids[t], NULL, worker_fn, &args[t]) != 0) {
				fprintf(stderr, "bench_ext_dnr: pthread_create failed\n");
				exit(1);
			}
		}
		for (int t = 0; t < threads; t++) pthread_join(tids[t], NULL);
	}
	uint64_t elapsed = now_ns() - t0;

	pthread_cond_destroy(&gate.cv);
	pthread_mutex_destroy(&gate.mu);

	uint64_t sink = 0;
	for (int t = 0; t < threads; t++) sink += args[t].sink;
	*sink_out = sink;
	return (double)elapsed / 1e9;
}

static size_t calibrate_ops(const hw_ext_registry *reg, const char *ext_id,
                            const bench_url *urls) {
	uint64_t sink = 0;
	size_t probe = 16;
	double sec = run_timed(reg, ext_id, urls, probe, 1, &sink);
	if (sec <= 0.0) return 40000;
	double est_per_op = sec / (double)probe;
	double target_s = 0.4;
	size_t ops = (size_t)(target_s / est_per_op);
	if (ops < 32) ops = 32;
	if (ops > 200000) ops = 200000;
	ops &= ~(size_t)3u;
	return ops ? ops : 32;
}

static void verify_compile_path(void) {
	hw_ext_dnr_rule spec;
	hw_ext_compiled_rule cr;
	char err[128] = {0};

	memset(&spec, 0, sizeof(spec));
	spec.id = 1;
	spec.priority = 1;
	spec.action = HW_EXT_DNR_BLOCK;
	snprintf(spec.url_filter, sizeof(spec.url_filter), "||d00001.example^");
	if (hw_ext_dnr_compile_rule(&spec, &cr, err, sizeof(err)) != 0 || !cr.has_fast_domain || cr.has_url_re) {
		fprintf(stderr, "bench_ext_dnr: expected fast-domain compilation path\n");
		exit(1);
	}
	hw_ext_dnr_free_compiled_rule(&cr);

	memset(&spec, 0, sizeof(spec));
	spec.id = 2;
	spec.priority = 1;
	spec.action = HW_EXT_DNR_BLOCK;
	snprintf(spec.regex_filter, sizeof(spec.regex_filter), "^https://([a-z0-9-]+\\.)*d00001\\.example(/|$)");
	if (hw_ext_dnr_compile_rule(&spec, &cr, err, sizeof(err)) != 0 || cr.has_fast_domain || !cr.has_regex_re) {
		fprintf(stderr, "bench_ext_dnr: expected regex compilation path\n");
		exit(1);
	}
	hw_ext_dnr_free_compiled_rule(&cr);
}

static void run_case(size_t rule_count, int use_regex) {
	char dir[256];
	snprintf(dir, sizeof(dir), "/tmp/hw-bench-dnr-XXXXXX");
	if (!mkdtemp(dir)) {
		fprintf(stderr, "bench_ext_dnr: mkdtemp failed\n");
		exit(1);
	}
	write_manifest(dir);
	write_rules(dir, rule_count, use_regex);

	hw_ext_registry *reg = hw_ext_registry_new();
	char ext_id[HW_EXT_ID_LEN + 1] = {0};
	char err[256] = {0};
	uint64_t c0 = now_ns();
	if (hw_ext_install_dir(reg, dir, NULL, ext_id, err, sizeof(err)) != 0) {
		fprintf(stderr, "bench_ext_dnr: install failed: %s\n", err);
		exit(1);
	}
	double compile_ms = (double)(now_ns() - c0) / 1e6;

	bench_url urls[BENCH_URL_COUNT];
	for (size_t i = 0; i < BENCH_URL_COUNT; i++) {
		if ((i & 1u) == 0) {
			size_t rule_idx = (i * 37u) % rule_count;
			snprintf(urls[i].s, BENCH_URL_CAP, "https://sub.d%05zu.example/page/%zu", rule_idx, i);
		} else {
			snprintf(urls[i].s, BENCH_URL_CAP, "https://miss%03zu.unrelated.test/item", i);
		}
	}

	size_t total_ops = calibrate_ops(reg, ext_id, urls);
	uint64_t sink1 = 0, sink4 = 0;
	double sec1 = run_timed(reg, ext_id, urls, total_ops, 1, &sink1);
	double sec4 = run_timed(reg, ext_id, urls, total_ops, 4, &sink4);

	const char *mode = use_regex ? "regex" : "fast_domain";
	double ops1 = (double)total_ops / sec1;
	double ns1 = (sec1 * 1e9) / (double)total_ops;
	double ops4 = (double)total_ops / sec4;
	double ns4 = (sec4 * 1e9) / (double)total_ops;

	printf("%-11s %6zu %7d %8zu %10.2f %12.0f %10.1f %7.2fx %10.2f %llu\n",
	       mode, rule_count, 1, total_ops, sec1 * 1e3, ops1, ns1, 1.0, compile_ms,
	       (unsigned long long)sink1);
	printf("%-11s %6zu %7d %8zu %10.2f %12.0f %10.1f %7.2fx %10.2f %llu\n",
	       mode, rule_count, 4, total_ops, sec4 * 1e3, ops4, ns4, ops4 / ops1, compile_ms,
	       (unsigned long long)sink4);
	fflush(stdout);

	hw_ext_registry_free(reg);
	char path[512];
	snprintf(path, sizeof(path), "%s/manifest.json", dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/rules.json", dir);
	unlink(path);
	rmdir(dir);
}

static void json_print_escaped(const char *s) {
	putchar('"');
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
				case '"': fputs("\\\"", stdout); break;
				case '\\': fputs("\\\\", stdout); break;
				case '\b': fputs("\\b", stdout); break;
				case '\f': fputs("\\f", stdout); break;
				case '\n': fputs("\\n", stdout); break;
				case '\r': fputs("\\r", stdout); break;
				case '\t': fputs("\\t", stdout); break;
				default:
					if (*p < 0x20) printf("\\u%04x", *p);
					else putchar(*p);
					break;
			}
		}
	}
	putchar('"');
}

typedef struct probe_seed {
	int managed; /* 1 = managed, 0 = local */
	const char *key;
	const char *val_json;
} probe_seed;

static int has_perm(const hw_ext_manifest *m, const char *perm) {
	for (size_t i = 0; i < m->permission_count; i++) {
		if (strcmp(m->permissions[i], perm) == 0) return 1;
	}
	return 0;
}

static int run_probe_mode(int argc, char **argv) {
	const char *bundle_dir = NULL;
	const char *v8_so = NULL;
	const char *urls[64];
	size_t url_count = 0;
	probe_seed seeds[64];
	size_t seed_count = 0;
	uint64_t advance_ms = 0;
	int no_v8 = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--probe") == 0) {
			continue;
		} else if (strcmp(argv[i], "--bundle") == 0 && i + 1 < argc) {
			bundle_dir = argv[++i];
		} else if (strcmp(argv[i], "--v8-so") == 0 && i + 1 < argc) {
			v8_so = argv[++i];
		} else if (strcmp(argv[i], "--no-v8") == 0) {
			no_v8 = 1;
		} else if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) {
			if (url_count < 64) urls[url_count++] = argv[++i];
		} else if (strcmp(argv[i], "--seed-managed") == 0 && i + 2 < argc) {
			if (seed_count < 64) {
				seeds[seed_count].managed = 1;
				seeds[seed_count].key = argv[++i];
				seeds[seed_count].val_json = argv[++i];
				seed_count++;
			}
		} else if (strcmp(argv[i], "--seed-local") == 0 && i + 2 < argc) {
			if (seed_count < 64) {
				seeds[seed_count].managed = 0;
				seeds[seed_count].key = argv[++i];
				seeds[seed_count].val_json = argv[++i];
				seed_count++;
			}
		} else if (strcmp(argv[i], "--advance-ms") == 0 && i + 1 < argc) {
			advance_ms = strtoull(argv[++i], NULL, 10);
		}
	}

	if (!bundle_dir || !*bundle_dir) {
		fprintf(stderr, "bench_ext_dnr --probe requires --bundle <dir>\n");
		return 2;
	}
	if (url_count == 0) {
		urls[url_count++] = "https://porn.com/";
		urls[url_count++] = "https://casino.com/";
		urls[url_count++] = "https://example.com/";
	}

	hw_ext_registry *reg = hw_ext_registry_new();
	if (!reg) {
		fprintf(stderr, "bench_ext_dnr: hw_ext_registry_new failed\n");
		return 1;
	}

	int v8_attached = 0;
	if (!no_v8) {
		if (hw_ext_registry_try_attach_v8(reg, v8_so) == 0) {
			v8_attached = 1;
		}
	}

	hw_ext_storage_seed pre_seeds[64];
	for (size_t i = 0; i < seed_count; i++) {
		pre_seeds[i].area = seeds[i].managed ? HW_EXT_STORAGE_MANAGED : HW_EXT_STORAGE_LOCAL;
		pre_seeds[i].key = seeds[i].key;
		pre_seeds[i].value_json = seeds[i].val_json;
	}

	char ext_id[HW_EXT_ID_LEN + 1] = {0};
	char err[512] = {0};
	int rc = hw_ext_install_dir_seeded(reg, bundle_dir, NULL, pre_seeds, seed_count,
	                                   ext_id, err, sizeof(err));
	if (rc != 0) {
		fputs("{\"ok\":false,\"v8_attached\":", stdout);
		fputs(v8_attached ? "true" : "false", stdout);
		fputs(",\"error\":", stdout);
		json_print_escaped(err);
		fputs("}\n", stdout);
		hw_ext_registry_free(reg);
		return 1;
	}

	size_t alarms_fired = 0;
	if (advance_ms > 0) {
		alarms_fired = hw_ext_alarms_advance_ms(reg, ext_id, advance_ms);
	}

	hw_ext_manifest m;
	hw_ext_info info;
	memset(&m, 0, sizeof(m));
	memset(&info, 0, sizeof(info));
	(void)hw_ext_get_manifest(reg, ext_id, &m);
	(void)hw_ext_get_info(reg, ext_id, &info);

	int has_wr = has_perm(&m, "webRequest");
	int has_wrb = has_perm(&m, "webRequestBlocking");

	fputs("{\"ok\":true,\"v8_attached\":", stdout);
	fputs(v8_attached ? "true" : "false", stdout);
	fputs(",\"v8_init_err\":", stdout);
	json_print_escaped(err);
	fputs(",\"id\":", stdout);
	json_print_escaped(ext_id);
	fputs(",\"name\":", stdout);
	json_print_escaped(m.name);
	fputs(",\"version\":", stdout);
	json_print_escaped(m.version);
	printf(",\"manifest_version\":%d", m.manifest_version);
	fputs(",\"service_worker\":", stdout);
	json_print_escaped(m.service_worker);
	fputs(",\"bg_page\":", stdout);
	json_print_escaped(m.bg_page);
	fputs(",\"bg_scripts\":[", stdout);
	for (size_t i = 0; i < m.bg_script_count; i++) {
		if (i > 0) putchar(',');
		json_print_escaped(m.bg_scripts[i]);
	}
	fputs("],\"permissions\":[", stdout);
	for (size_t i = 0; i < m.permission_count; i++) {
		if (i > 0) putchar(',');
		json_print_escaped(m.permissions[i]);
	}
	fputs("],\"host_permissions\":[", stdout);
	for (size_t i = 0; i < m.host_permission_count; i++) {
		if (i > 0) putchar(',');
		json_print_escaped(m.host_permissions[i]);
	}
	printf("],\"has_webRequest\":%s,\"has_webRequestBlocking\":%s,\"can_block_webRequest\":%s",
	       has_wr ? "true" : "false",
	       has_wrb ? "true" : "false",
	       (has_wr && has_wrb) ? "true" : "false");
	printf(",\"static_rule_count\":%zu,\"dynamic_rule_count\":%zu,\"session_rule_count\":%zu,\"alarms_fired\":%zu",
	       info.static_rule_count, info.dynamic_rule_count, info.session_rule_count, alarms_fired);

	fputs(",\"matches\":[", stdout);
	for (size_t i = 0; i < url_count; i++) {
		hw_ext_match_result res;
		memset(&res, 0, sizeof(res));
		int matched = hw_ext_match_url_ex(reg, ext_id, urls[i], NULL, "GET", HW_EXT_RES_MAIN_FRAME, &res);
		if (i > 0) putchar(',');
		fputs("{\"url\":", stdout);
		json_print_escaped(urls[i]);
		printf(",\"matched\":%s,\"action\":", matched > 0 ? "true" : "false");
		json_print_escaped(hw_ext_dnr_action_name(res.action));
		printf(",\"rule_id\":%d,\"priority\":%d,\"is_dynamic\":%s,\"is_session\":%s,\"redirect_url\":",
		       res.matched_rule_id, res.priority,
		       res.is_dynamic ? "true" : "false",
		       res.is_session ? "true" : "false");
		json_print_escaped(res.redirect_url);
		putchar('}');
	}
	fputs("]}\n", stdout);
	fflush(stdout);

	hw_ext_registry_free(reg);
	return 0;
}

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--probe") == 0) {
			return run_probe_mode(argc, argv);
		}
	}

	verify_compile_path();

	char load_before[128], load_after[128];
	read_loadavg(load_before, sizeof(load_before));
	printf("loadavg_start: %s\n", load_before);
	printf("workload: mixed 50%% hit / 50%% miss over 256 URLs (priorities 1..5)\n");
	printf("%-11s %6s %7s %8s %10s %12s %10s %8s %10s %s\n",
	       "mode", "rules", "threads", "ops", "elapsed_ms", "ops/sec", "ns/op", "speedup", "compile_ms", "sink");

	run_case(1000, 0);
	run_case(1000, 1);
	run_case(10000, 0);
	run_case(10000, 1);

	read_loadavg(load_after, sizeof(load_after));
	printf("loadavg_end: %s\n", load_after);
	return 0;
}
