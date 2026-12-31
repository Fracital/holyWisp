/*
 * src/env/env_pool.c - Multi-host env pool, HMAC-SHA256 node auth, fenced leases, and action cache.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/env.h"
#include "holywisp/sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define HW_ENV_CACHE_CAP (sizeof(((hw_env_pool *)0)->cache) / sizeof(((hw_env_pool *)0)->cache[0]))

static void set_err(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap > 0) snprintf(err, err_cap, "%s", msg ? msg : "error");
}

static int ensure_dir(const char *dir) {
	if (mkdir(dir, 0755) == 0 || errno == EEXIST) return 0;
	return -1;
}

static hw_env_node *find_node_mut(hw_env_pool *pool, const char *node_id) {
	if (!pool || !node_id || node_id[0] == '\0') return NULL;
	for (size_t i = 0; i < pool->node_count; i++) {
		if (strcmp(pool->nodes[i].node_id, node_id) == 0) return &pool->nodes[i];
	}
	return NULL;
}

static const hw_env_node *find_node(const hw_env_pool *pool, const char *node_id) {
	if (!pool || !node_id || node_id[0] == '\0') return NULL;
	for (size_t i = 0; i < pool->node_count; i++) {
		if (strcmp(pool->nodes[i].node_id, node_id) == 0) return &pool->nodes[i];
	}
	return NULL;
}

static int ct_equal_32(const uint8_t a[32], const uint8_t b[32]) {
	uint8_t diff = 0;
	for (size_t i = 0; i < 32; i++) diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0;
}

static int action_key_equal(const hw_env_action_key *a, const hw_env_action_key *b) {
	return memcmp(a->tree_hash, b->tree_hash, 32) == 0 &&
	       memcmp(a->untracked_hash, b->untracked_hash, 32) == 0 &&
	       memcmp(a->toolchain_hash, b->toolchain_hash, 32) == 0 &&
	       memcmp(a->envp_hash, b->envp_hash, 32) == 0 &&
	       memcmp(a->cmd_hash, b->cmd_hash, 32) == 0;
}

static int read_boot_gen(const char *epoch_path, uint32_t *out) {
	*out = 0;
	FILE *f = fopen(epoch_path, "r");
	if (!f) return (errno == ENOENT) ? 0 : -1;
	unsigned long val = 0;
	int ok = (fscanf(f, "%lu", &val) == 1);
	fclose(f);
	if (!ok) return -1;
	*out = (uint32_t)val;
	return 0;
}

static int write_boot_gen_atomic(const char *epoch_path, uint32_t boot_gen, char *err, size_t err_cap) {
	char tmp_path[HW_ENV_PATH_MAX + 64];
	int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", epoch_path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
		set_err(err, err_cap, "pool epoch tmp path too long");
		return -1;
	}

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) {
		set_err(err, err_cap, "failed to open pool epoch tmp file");
		return -1;
	}

	char buf[32];
	int len = snprintf(buf, sizeof(buf), "%u\n", (unsigned)boot_gen);
	ssize_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, buf + off, (size_t)(len - off));
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp_path);
			set_err(err, err_cap, "failed to write pool epoch tmp file");
			return -1;
		}
		off += w;
	}

	if (fsync(fd) != 0) {
		close(fd);
		unlink(tmp_path);
		set_err(err, err_cap, "failed to fsync pool epoch tmp file");
		return -1;
	}
	if (close(fd) != 0) {
		unlink(tmp_path);
		set_err(err, err_cap, "failed to close pool epoch tmp file");
		return -1;
	}
	if (rename(tmp_path, epoch_path) != 0) {
		unlink(tmp_path);
		set_err(err, err_cap, "failed to rename pool epoch file");
		return -1;
	}
	return 0;
}

int hw_env_pool_init(hw_env_pool *pool, const char *state_dir, const uint8_t *auth_key, size_t auth_key_len,
                     char *err, size_t err_cap) {
	if (!pool) {
		set_err(err, err_cap, "pool is NULL");
		return -1;
	}
	if (auth_key_len > sizeof(pool->auth_key) || (auth_key_len > 0 && !auth_key)) {
		set_err(err, err_cap, "invalid pool auth key");
		return -1;
	}

	memset(pool, 0, sizeof(*pool));
	if (auth_key_len > 0) {
		memcpy(pool->auth_key, auth_key, auth_key_len);
		pool->auth_key_len = auth_key_len;
	}

	if (!state_dir || state_dir[0] == '\0') {
		pool->boot_gen = 1;
		pool->next_seq = 0;
		return 0;
	}

	if (strlen(state_dir) >= sizeof(pool->state_dir)) {
		set_err(err, err_cap, "pool state_dir too long");
		return -1;
	}
	snprintf(pool->state_dir, sizeof(pool->state_dir), "%s", state_dir);

	if (ensure_dir(pool->state_dir) != 0) {
		set_err(err, err_cap, "failed to create pool state_dir");
		return -1;
	}

	char epoch_path[HW_ENV_PATH_MAX + 32];
	int pn = snprintf(epoch_path, sizeof(epoch_path), "%s/pool.epoch", pool->state_dir);
	if (pn < 0 || (size_t)pn >= sizeof(epoch_path)) {
		set_err(err, err_cap, "pool epoch path too long");
		return -1;
	}

	uint32_t prev = 0;
	if (read_boot_gen(epoch_path, &prev) != 0) {
		set_err(err, err_cap, "failed to read pool.epoch");
		return -1;
	}
	uint32_t next = prev + 1;
	if (next == 0) next = 1;

	if (write_boot_gen_atomic(epoch_path, next, err, err_cap) != 0) return -1;

	pool->boot_gen = next;
	pool->next_seq = 0;
	return 0;
}

int hw_env_pool_register_node(hw_env_pool *pool, const hw_env_node *node, char *err, size_t err_cap) {
	if (!pool || !node) {
		set_err(err, err_cap, "invalid pool or node");
		return -1;
	}
	if (!hw_env_valid_ident(node->node_id, HW_ENV_HOST_MAX)) {
		set_err(err, err_cap, "invalid node_id");
		return -1;
	}

	hw_env_node *dst = find_node_mut(pool, node->node_id);
	if (!dst) {
		if (pool->node_count >= HW_ENV_MAX_NODES) {
			set_err(err, err_cap, "pool node table full");
			return -1;
		}
		dst = &pool->nodes[pool->node_count++];
	}

	*dst = *node;
	dst->authed = 0;
	dst->active_epoch = 0;
	return 0;
}

int hw_env_pool_auth_node(hw_env_pool *pool, const char *node_id, const uint8_t *nonce, size_t nonce_len,
                          const uint8_t mac[32]) {
	if (!pool || !node_id || !mac || pool->auth_key_len == 0) return -1;
	if (nonce_len > 0 && !nonce) return -1;

	hw_env_node *node = find_node_mut(pool, node_id);
	if (!node) return -1;

	size_t id_len = strlen(node_id);
	size_t msg_len = id_len + nonce_len;
	uint8_t stack_buf[256];
	uint8_t *msg = stack_buf;
	if (msg_len > sizeof(stack_buf)) {
		msg = (uint8_t *)malloc(msg_len);
		if (!msg) return -1;
	}

	memcpy(msg, node_id, id_len);
	if (nonce_len > 0) memcpy(msg + id_len, nonce, nonce_len);

	uint8_t expected[HW_SHA256_LEN];
	hw_hmac_sha256(pool->auth_key, pool->auth_key_len, msg, msg_len, expected);
	if (msg != stack_buf) free(msg);

	if (!ct_equal_32(expected, mac)) return -1;

	node->authed = 1;
	return 0;
}

int hw_env_pool_heartbeat(hw_env_pool *pool, const hw_env_node *sample, int64_t now_ms) {
	if (!pool || !sample) return -1;

	hw_env_node *node = find_node_mut(pool, sample->node_id);
	if (!node || !node->authed) return -1;

	node->nproc = sample->nproc;
	node->load1 = sample->load1;
	node->psi_cpu_avg10 = sample->psi_cpu_avg10;
	node->psi_mem_avg10 = sample->psi_mem_avg10;
	node->mem_avail_mib = sample->mem_avail_mib;
	node->disk_free_gib = sample->disk_free_gib;
	node->temp_mc = sample->temp_mc;
	node->on_ac = sample->on_ac;
	memcpy(node->toolchain_hash, sample->toolchain_hash, sizeof(node->toolchain_hash));
	node->last_seen_ms = now_ms;
	node->state = HW_ENV_NODE_OK;
	return 0;
}

size_t hw_env_pool_sweep(hw_env_pool *pool, int64_t now_ms) {
	if (!pool) return 0;

	size_t newly_dead = 0;
	for (size_t i = 0; i < pool->node_count; i++) {
		hw_env_node *node = &pool->nodes[i];
		if (!node->authed || now_ms < node->last_seen_ms) continue;
		int64_t age = now_ms - node->last_seen_ms;
		if (age > HW_ENV_DEAD_TIMEOUT_MS) {
			if (node->state != HW_ENV_NODE_DEAD) {
				node->state = HW_ENV_NODE_DEAD;
				newly_dead++;
			}
		} else if (age > HW_ENV_SUSPECT_TIMEOUT_MS) {
			if (node->state == HW_ENV_NODE_OK) node->state = HW_ENV_NODE_SUSPECT;
		}
	}
	return newly_dead;
}

double hw_env_pool_score_node(const hw_env_node *node, hw_env_work_kind kind) {
	if (!node || !node->authed || node->state != HW_ENV_NODE_OK) return -1.0;

	if (kind == HW_ENV_WORK_COMPILE || kind == HW_ENV_WORK_TEST) {
		if (node->temp_mc >= 0 && node->temp_mc >= HW_ENV_THERMAL_SHED_MC) return -1.0;
		if (node->mem_avail_mib < HW_ENV_MIN_MEM_AVAIL_MIB) return -1.0;
		if (node->on_ac == 0) return -1.0;
	}

	int nproc = (node->nproc > 0) ? node->nproc : 1;
	double load1 = (node->load1 > 0.0) ? node->load1 : 0.0;
	double psi_cpu = (node->psi_cpu_avg10 > 0.0) ? node->psi_cpu_avg10 : 0.0;
	return (load1 / (double)nproc) + (psi_cpu / 100.0) + (1e-6 / (double)nproc);
}

const hw_env_node *hw_env_pool_select(const hw_env_pool *pool, hw_env_work_kind kind, char *reason, size_t reason_cap) {
	if (!pool) {
		if (reason && reason_cap > 0) snprintf(reason, reason_cap, "pool is NULL");
		return NULL;
	}

	const hw_env_node *best = NULL;
	double best_score = 0.0;
	for (size_t i = 0; i < pool->node_count; i++) {
		double score = hw_env_pool_score_node(&pool->nodes[i], kind);
		if (score < 0.0) continue;
		if (!best || score < best_score) {
			best = &pool->nodes[i];
			best_score = score;
		}
	}

	if (reason && reason_cap > 0) {
		if (best) {
			snprintf(reason, reason_cap, "selected %s (score=%.4f, nproc=%d, load1=%.2f, psi_cpu=%.1f)",
			         best->node_id, best_score, best->nproc, best->load1, best->psi_cpu_avg10);
		} else {
			snprintf(reason, reason_cap, "no eligible node");
		}
	}
	return best;
}

uint64_t hw_env_pool_acquire_lease(hw_env_pool *pool, const char *node_id) {
	if (!pool || !node_id) return 0;

	hw_env_node *node = find_node_mut(pool, node_id);
	if (!node || !node->authed || node->state != HW_ENV_NODE_OK) return 0;

	uint32_t seq = ++pool->next_seq;
	uint64_t epoch = ((uint64_t)pool->boot_gen << 32) | (uint64_t)seq;
	node->active_epoch = epoch;
	return epoch;
}

int hw_env_pool_validate_epoch(const hw_env_pool *pool, const char *node_id, uint64_t epoch) {
	if (!pool || !node_id || epoch == 0) return 0;

	const hw_env_node *node = find_node(pool, node_id);
	if (!node || !node->authed) return 0;

	return ((epoch >> 32) >= (uint64_t)pool->boot_gen && epoch >= node->active_epoch) ? 1 : 0;
}

int hw_env_pool_cache_lookup(const hw_env_pool *pool, const hw_env_action_key *key, hw_env_action_entry *out) {
	if (!pool || !key) return 0;

	for (size_t i = 0; i < pool->cache_count; i++) {
		if (action_key_equal(&pool->cache[i].key, key)) {
			if (out) *out = pool->cache[i];
			return 1;
		}
	}
	return 0;
}

void hw_env_pool_cache_put(hw_env_pool *pool, const hw_env_action_key *key, int exit_code, int64_t now_s,
                           uint64_t duration_ms) {
	if (!pool || !key) return;

	for (size_t i = 0; i < pool->cache_count; i++) {
		if (action_key_equal(&pool->cache[i].key, key)) {
			pool->cache[i].exit_code = exit_code;
			pool->cache[i].created_at = now_s;
			pool->cache[i].duration_ms = duration_ms;
			return;
		}
	}

	if (pool->cache_count < HW_ENV_CACHE_CAP) {
		hw_env_action_entry *e = &pool->cache[pool->cache_count++];
		e->key = *key;
		e->exit_code = exit_code;
		e->created_at = now_s;
		e->duration_ms = duration_ms;
		return;
	}

	memmove(&pool->cache[0], &pool->cache[1], (HW_ENV_CACHE_CAP - 1) * sizeof(pool->cache[0]));
	hw_env_action_entry *e = &pool->cache[HW_ENV_CACHE_CAP - 1];
	e->key = *key;
	e->exit_code = exit_code;
	e->created_at = now_s;
	e->duration_ms = duration_ms;
}

static void probe_auth_and_heartbeat(hw_env_pool *pool, const hw_env_node *node, int64_t now_ms) {
	if (hw_env_pool_register_node(pool, node, NULL, 0) != 0) return;
	const uint8_t nonce[8] = {'H', 'W', 'P', 'R', 'O', 'B', 'E', '1'};
	uint8_t msg[HW_ENV_HOST_MAX + sizeof(nonce)];
	size_t id_len = strlen(node->node_id);
	if (id_len > HW_ENV_HOST_MAX) id_len = HW_ENV_HOST_MAX;
	memcpy(msg, node->node_id, id_len);
	memcpy(msg + id_len, nonce, sizeof(nonce));
	uint8_t mac[32];
	hw_hmac_sha256(pool->auth_key, pool->auth_key_len, msg, id_len + sizeof(nonce), mac);
	if (hw_env_pool_auth_node(pool, node->node_id, nonce, sizeof(nonce), mac) != 0) return;
	(void)hw_env_pool_heartbeat(pool, node, now_ms);
}

static void probe_local_node(hw_env_pool *pool, int64_t now_ms) {
	hw_env_node n;
	memset(&n, 0, sizeof(n));
	const char *env_id = getenv("HOLYWISP_ENV_NODE_ID");
	if (env_id && env_id[0] && hw_env_valid_ident(env_id, sizeof(n.node_id) - 1)) {
		snprintf(n.node_id, sizeof(n.node_id), "%s", env_id);
	} else {
		snprintf(n.node_id, sizeof(n.node_id), "laptop");
	}
	snprintf(n.addr, sizeof(n.addr), "127.0.0.1");
	n.role = (strcmp(n.node_id, "devbox") == 0) ? HW_ENV_ROLE_COORDINATOR : HW_ENV_ROLE_LAPTOP;
	long nc = sysconf(_SC_NPROCESSORS_ONLN);
	n.nproc = nc > 0 ? (int)nc : 1;
	n.temp_mc = -1;
	n.on_ac = 1;

	FILE *f = fopen("/proc/loadavg", "r");
	if (f) {
		if (fscanf(f, "%lf", &n.load1) != 1) n.load1 = 0.0;
		fclose(f);
	}
	f = fopen("/proc/pressure/cpu", "r");
	if (f) {
		char line[256];
		if (fgets(line, sizeof(line), f)) {
			const char *p = strstr(line, "avg10=");
			if (p) n.psi_cpu_avg10 = strtod(p + 6, NULL);
		}
		fclose(f);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			unsigned long long kb = 0;
			if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) {
				n.mem_avail_mib = (uint64_t)(kb / 1024ULL);
				break;
			}
		}
		fclose(f);
	}
	struct statvfs vfs;
	if (statvfs("/", &vfs) == 0) {
		unsigned long long bytes = (unsigned long long)vfs.f_bavail * (unsigned long long)vfs.f_frsize;
		n.disk_free_gib = (uint64_t)(bytes / (1024ULL * 1024ULL * 1024ULL));
	}
	f = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
	if (f) {
		int t = -1;
		if (fscanf(f, "%d", &t) == 1 && t >= 0) n.temp_mc = t;
		fclose(f);
	}
	f = fopen("/sys/class/power_supply/AC/online", "r");
	if (!f) f = fopen("/sys/class/power_supply/ADP1/online", "r");
	if (f) {
		int ac = 1;
		if (fscanf(f, "%d", &ac) == 1) n.on_ac = ac ? 1 : 0;
		fclose(f);
	}
	n.caps = HW_ENV_CAP_CAS_SHA256 | HW_ENV_CAP_ACTION_CACHE | HW_ENV_CAP_GIT_DELTA;
	probe_auth_and_heartbeat(pool, &n, now_ms);
}

static void probe_remote_host(hw_env_pool *pool, const char *host, int64_t now_ms) {
	if (!host || !host[0] || !hw_env_valid_ident(host, HW_ENV_HOST_MAX - 1)) return;
	if (find_node(pool, host) != NULL) return;

	char cmd[1024];
	int nwritten = snprintf(
	    cmd, sizeof(cmd),
	    "ssh -o ConnectTimeout=3 -o BatchMode=yes -o StrictHostKeyChecking=accept-new %s "
	    "\"nproc; read l _ < /proc/loadavg; echo \\$l; "
	    "awk '/^some/{for(i=1;i<=NF;i++) if(\\$i ~ /^avg10=/){sub(/avg10=/,\\\"\\\",\\$i); print \\$i; exit}}' "
	    "/proc/pressure/cpu 2>/dev/null || echo 0; "
	    "awk '/^MemAvailable:/{print int(\\$2/1024); exit}' /proc/meminfo 2>/dev/null || echo 0; "
	    "df -BG --output=avail / 2>/dev/null | tail -n 1 | tr -dc '0-9'; echo; "
	    "cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null || echo -1; "
	    "cat /sys/class/power_supply/AC/online 2>/dev/null || echo 1\" 2>/dev/null",
	    host);
	if (nwritten < 0 || (size_t)nwritten >= sizeof(cmd)) return;

	FILE *fp = popen(cmd, "r");
	if (!fp) return;

	char lines[7][64];
	memset(lines, 0, sizeof(lines));
	int got = 0;
	while (got < 7 && fgets(lines[got], sizeof(lines[got]), fp)) {
		size_t len = strlen(lines[got]);
		while (len > 0 && (lines[got][len - 1] == '\n' || lines[got][len - 1] == '\r')) {
			lines[got][--len] = '\0';
		}
		got++;
	}
	int rc = pclose(fp);
	if (rc != 0 || got < 4) return;

	hw_env_node n;
	memset(&n, 0, sizeof(n));
	snprintf(n.node_id, sizeof(n.node_id), "%s", host);
	snprintf(n.addr, sizeof(n.addr), "%s", host);
	n.role = (strcmp(host, "frvr") == 0) ? HW_ENV_ROLE_EDGE : HW_ENV_ROLE_BUILDER;
	n.nproc = atoi(lines[0]);
	if (n.nproc <= 0) n.nproc = 1;
	n.load1 = strtod(lines[1], NULL);
	n.psi_cpu_avg10 = strtod(lines[2], NULL);
	n.mem_avail_mib = strtoull(lines[3], NULL, 10);
	n.disk_free_gib = got >= 5 && lines[4][0] ? strtoull(lines[4], NULL, 10) : 0;
	n.temp_mc = got >= 6 && lines[5][0] ? atoi(lines[5]) : -1;
	n.on_ac = got >= 7 && lines[6][0] ? (atoi(lines[6]) ? 1 : 0) : 1;
	n.caps = HW_ENV_CAP_CAS_SHA256 | HW_ENV_CAP_ACTION_CACHE | HW_ENV_CAP_GIT_DELTA;
	probe_auth_and_heartbeat(pool, &n, now_ms);
}

int hw_env_pool_probe_hosts(hw_env_pool *pool, int64_t now_ms, char *err, size_t err_cap) {
	if (!pool) {
		set_err(err, err_cap, "pool is NULL");
		return -1;
	}
	if (pool->boot_gen == 0) {
		char state_dir[HW_ENV_PATH_MAX];
		hw_env_state_dir(state_dir, sizeof(state_dir));
		const uint8_t probe_key[] = "holywisp-env-local-probe-v1";
		if (hw_env_pool_init(pool, state_dir, probe_key, sizeof(probe_key) - 1, err, err_cap) != 0) {
			if (hw_env_pool_init(pool, NULL, probe_key, sizeof(probe_key) - 1, err, err_cap) != 0) {
				return -1;
			}
		}
	}

	probe_local_node(pool, now_ms);

	const char *hosts_env = getenv("HOLYWISP_ENV_POOL_HOSTS");
	if (!hosts_env || !hosts_env[0]) hosts_env = "swerble,frvr";
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", hosts_env);
	char *save = NULL;
	for (char *tok = strtok_r(buf, ", ", &save); tok != NULL; tok = strtok_r(NULL, ", ", &save)) {
		if (tok[0] != '\0') {
			probe_remote_host(pool, tok, now_ms);
		}
	}
	return (int)pool->node_count;
}
