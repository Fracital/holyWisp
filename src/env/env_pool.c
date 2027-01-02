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
	char c0 = node_id[0];
	for (size_t i = 0; i < pool->node_count; i++) {
		if (pool->nodes[i].node_id[0] == c0 && strcmp(pool->nodes[i].node_id, node_id) == 0) return &pool->nodes[i];
	}
	return NULL;
}

static const hw_env_node *find_node(const hw_env_pool *pool, const char *node_id) {
	if (!pool || !node_id || node_id[0] == '\0') return NULL;
	char c0 = node_id[0];
	for (size_t i = 0; i < pool->node_count; i++) {
		if (pool->nodes[i].node_id[0] == c0 && strcmp(pool->nodes[i].node_id, node_id) == 0) return &pool->nodes[i];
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

static ssize_t read_file_small(const char *path, char *buf, size_t cap) {
	if (!path || !buf || cap < 2) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = read(fd, buf + total, cap - 1 - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(fd);
	buf[total] = '\0';
	return (ssize_t)total;
}

static size_t fmt_u64_buf(uint64_t val, char out[21]) {
	char rev[20];
	size_t n = 0;
	do {
		rev[n++] = (char)('0' + (val % 10u));
		val /= 10u;
	} while (val > 0);
	for (size_t i = 0; i < n; i++) out[i] = rev[n - 1 - i];
	out[n] = '\0';
	return n;
}

static int read_boot_gen(const char *epoch_path, uint32_t *out) {
	*out = 0;
	char buf[32];
	ssize_t n = read_file_small(epoch_path, buf, sizeof(buf));
	if (n < 0) return (errno == ENOENT) ? 0 : -1;
	const char *p = buf;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
	if (*p < '0' || *p > '9') return -1;
	unsigned long val = 0;
	while (*p >= '0' && *p <= '9') {
		val = val * 10ul + (unsigned long)(*p - '0');
		p++;
	}
	*out = (uint32_t)val;
	return 0;
}

static int write_boot_gen_atomic(const char *epoch_path, uint32_t boot_gen, char *err, size_t err_cap) {
	char tmp_path[HW_ENV_PATH_MAX + 64];
	size_t elen = strlen(epoch_path);
	char pid_buf[21];
	size_t plen = fmt_u64_buf((uint64_t)(unsigned long)getpid(), pid_buf);
	if (elen + 5 + plen + 1 > sizeof(tmp_path)) {
		set_err(err, err_cap, "pool epoch tmp path too long");
		return -1;
	}
	memcpy(tmp_path, epoch_path, elen);
	memcpy(tmp_path + elen, ".tmp.", 5);
	memcpy(tmp_path + elen + 5, pid_buf, plen + 1);

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		set_err(err, err_cap, "failed to open pool epoch tmp file");
		return -1;
	}

	char buf[24];
	size_t ulen = fmt_u64_buf((uint64_t)boot_gen, buf);
	buf[ulen++] = '\n';
	ssize_t len = (ssize_t)ulen;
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

	size_t sdlen = strlen(state_dir);
	if (sdlen >= sizeof(pool->state_dir)) {
		set_err(err, err_cap, "pool state_dir too long");
		return -1;
	}
	memcpy(pool->state_dir, state_dir, sdlen + 1);

	if (ensure_dir(pool->state_dir) != 0) {
		set_err(err, err_cap, "failed to create pool state_dir");
		return -1;
	}

	char epoch_path[HW_ENV_PATH_MAX + 32];
	if (sdlen + 11 + 1 > sizeof(epoch_path)) {
		set_err(err, err_cap, "pool epoch path too long");
		return -1;
	}
	memcpy(epoch_path, pool->state_dir, sdlen);
	memcpy(epoch_path + sdlen, "/pool.epoch", 12);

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
		size_t idlen = strlen(env_id);
		memcpy(n.node_id, env_id, idlen + 1);
	} else {
		memcpy(n.node_id, "laptop", 7);
	}
	memcpy(n.addr, "127.0.0.1", 10);
	n.role = (strcmp(n.node_id, "devbox") == 0) ? HW_ENV_ROLE_COORDINATOR : HW_ENV_ROLE_LAPTOP;
	long nc = sysconf(_SC_NPROCESSORS_ONLN);
	n.nproc = nc > 0 ? (int)nc : 1;
	n.temp_mc = -1;
	n.on_ac = 1;

	char buf[2048];
	if (read_file_small("/proc/loadavg", buf, sizeof(buf)) > 0) n.load1 = strtod(buf, NULL);
	if (read_file_small("/proc/pressure/cpu", buf, sizeof(buf)) > 0) {
		const char *p = strstr(buf, "avg10=");
		if (p) n.psi_cpu_avg10 = strtod(p + 6, NULL);
	}
	if (read_file_small("/proc/meminfo", buf, sizeof(buf)) > 0) {
		const char *p = strstr(buf, "MemAvailable:");
		if (p) {
			p += 13;
			while (*p == ' ' || *p == '\t') p++;
			unsigned long long kb = 0;
			while (*p >= '0' && *p <= '9') {
				kb = kb * 10ULL + (unsigned long long)(*p - '0');
				p++;
			}
			n.mem_avail_mib = (uint64_t)(kb / 1024ULL);
		}
	}
	struct statvfs vfs;
	if (statvfs("/", &vfs) == 0) {
		unsigned long long bytes = (unsigned long long)vfs.f_bavail * (unsigned long long)vfs.f_frsize;
		n.disk_free_gib = (uint64_t)(bytes / (1024ULL * 1024ULL * 1024ULL));
	}
	if (read_file_small("/sys/class/thermal/thermal_zone0/temp", buf, sizeof(buf)) > 0) {
		int t = atoi(buf);
		if (t >= 0) n.temp_mc = t;
	}
	if (read_file_small("/sys/class/power_supply/AC/online", buf, sizeof(buf)) > 0 ||
	    read_file_small("/sys/class/power_supply/ADP1/online", buf, sizeof(buf)) > 0) {
		n.on_ac = atoi(buf) ? 1 : 0;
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
	size_t hlen = strlen(host);
	if (hlen >= sizeof(n.node_id)) hlen = sizeof(n.node_id) - 1;
	memcpy(n.node_id, host, hlen);
	n.node_id[hlen] = '\0';
	size_t alen = strlen(host);
	if (alen >= sizeof(n.addr)) alen = sizeof(n.addr) - 1;
	memcpy(n.addr, host, alen);
	n.addr[alen] = '\0';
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
	const char *p = hosts_env;
	while (*p) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t tlen = (size_t)(p - start);
		if (tlen > 0 && tlen < HW_ENV_HOST_MAX) {
			char host[HW_ENV_HOST_MAX];
			memcpy(host, start, tlen);
			host[tlen] = '\0';
			probe_remote_host(pool, host, now_ms);
		}
	}
	return (int)pool->node_count;
}
