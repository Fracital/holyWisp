/*
 * tests/test_env_pool.c - Unit tests for multi-host env pool, HMAC-SHA256 auth, fencing, and cache.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/env.h"
#include "holywisp/sha256.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void compute_auth_mac(const uint8_t *key, size_t key_len, const char *node_id, const uint8_t *nonce,
                             size_t nonce_len, uint8_t out[32]) {
	size_t id_len = strlen(node_id);
	uint8_t msg[128];
	CHECK(id_len + nonce_len <= sizeof(msg), "auth message fits buffer");
	memcpy(msg, node_id, id_len);
	if (nonce_len > 0) memcpy(msg + id_len, nonce, nonce_len);
	hw_hmac_sha256(key, key_len, msg, id_len + nonce_len, out);
}

static hw_env_node make_node(const char *id, int nproc, double load1, double psi_cpu, uint64_t mem_mib, int temp_mc,
                             int on_ac) {
	hw_env_node n;
	memset(&n, 0, sizeof(n));
	snprintf(n.node_id, sizeof(n.node_id), "%s", id);
	n.role = HW_ENV_ROLE_BUILDER;
	n.state = HW_ENV_NODE_OK;
	n.nproc = nproc;
	n.load1 = load1;
	n.psi_cpu_avg10 = psi_cpu;
	n.mem_avail_mib = mem_mib;
	n.disk_free_gib = 100;
	n.temp_mc = temp_mc;
	n.on_ac = on_ac;
	n.authed = 1; // register must clear this
	return n;
}

static void test_auth_and_heartbeat(void) {
	const uint8_t key[] = "test-pool-secret-key-0123456789";
	hw_env_pool pool;
	char err[128];
	CHECK_EQ(hw_env_pool_init(&pool, NULL, key, sizeof(key) - 1, err, sizeof(err)), 0);
	CHECK_EQ(pool.boot_gen, 1u);

	hw_env_node n = make_node("node-a", 8, 1.0, 2.0, 8192, 50000, 1);
	CHECK_EQ(hw_env_pool_register_node(&pool, &n, err, sizeof(err)), 0);
	CHECK_EQ(pool.nodes[0].authed, 0);

	// Unauthenticated heartbeat and lease must be rejected.
	CHECK_EQ(hw_env_pool_heartbeat(&pool, &n, 1000), -1);
	CHECK_EQ(hw_env_pool_acquire_lease(&pool, "node-a"), 0u);

	const uint8_t nonce[] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
	uint8_t bad_mac[32];
	uint8_t good_mac[32];
	compute_auth_mac(key, sizeof(key) - 1, "node-a", nonce, sizeof(nonce), good_mac);
	memcpy(bad_mac, good_mac, 32);
	bad_mac[0] ^= 0x01;

	CHECK_EQ(hw_env_pool_auth_node(&pool, "node-a", nonce, sizeof(nonce), bad_mac), -1);
	CHECK_EQ(pool.nodes[0].authed, 0);
	CHECK_EQ(hw_env_pool_auth_node(&pool, "node-a", nonce, sizeof(nonce), good_mac), 0);
	CHECK_EQ(pool.nodes[0].authed, 1);

	CHECK_EQ(hw_env_pool_heartbeat(&pool, &n, 1000), 0);
	CHECK_EQ(pool.nodes[0].last_seen_ms, 1000);
	CHECK_EQ(pool.nodes[0].state, HW_ENV_NODE_OK);
}

static void test_scoring_and_shedding(void) {
	const uint8_t key[] = "scoring-secret";
	const uint8_t nonce[] = "n1";
	uint8_t mac[32];
	hw_env_pool pool;
	char err[128];
	char reason[128];
	CHECK_EQ(hw_env_pool_init(&pool, NULL, key, sizeof(key) - 1, err, sizeof(err)), 0);

	// 4T laptop at load1=3.0 (0.75) vs 28T bench at load1=8.4 (0.30).
	hw_env_node laptop = make_node("laptop-4t", 4, 3.0, 0.0, 8192, 60000, 1);
	hw_env_node bench = make_node("bench-28t", 28, 8.4, 0.0, 32768, -1, 1);
	hw_env_node hot = make_node("hot-node", 28, 0.1, 0.0, 32768, 85000, 1);
	hw_env_node batt = make_node("batt-node", 16, 0.1, 0.0, 16384, 40000, 0);
	hw_env_node lowmem = make_node("lowmem-node", 16, 0.1, 0.0, 1024, 40000, 1);

	hw_env_node *all[] = {&laptop, &bench, &hot, &batt, &lowmem};
	for (size_t i = 0; i < 5; i++) {
		CHECK_EQ(hw_env_pool_register_node(&pool, all[i], err, sizeof(err)), 0);
		compute_auth_mac(key, sizeof(key) - 1, all[i]->node_id, nonce, sizeof(nonce) - 1, mac);
		CHECK_EQ(hw_env_pool_auth_node(&pool, all[i]->node_id, nonce, sizeof(nonce) - 1, mac), 0);
		CHECK_EQ(hw_env_pool_heartbeat(&pool, all[i], 5000), 0);
	}

	CHECK(hw_env_pool_score_node(&pool.nodes[0], HW_ENV_WORK_COMPILE) >
	      hw_env_pool_score_node(&pool.nodes[1], HW_ENV_WORK_COMPILE), "4T higher load score than 28T");
	CHECK(hw_env_pool_score_node(&pool.nodes[1], HW_ENV_WORK_COMPILE) >= 0.0, "temp_mc == -1 does not shed");
	CHECK(hw_env_pool_score_node(&pool.nodes[2], HW_ENV_WORK_COMPILE) < 0.0, "85000 sheds");
	CHECK(hw_env_pool_score_node(&pool.nodes[3], HW_ENV_WORK_COMPILE) < 0.0, "on_ac == 0 sheds");
	CHECK(hw_env_pool_score_node(&pool.nodes[4], HW_ENV_WORK_COMPILE) < 0.0, "mem < 2048 sheds");

	const hw_env_node *picked = hw_env_pool_select(&pool, HW_ENV_WORK_TEST, reason, sizeof(reason));
	CHECK(picked != NULL, "picked node non-null");
	CHECK_EQ(strcmp(picked->node_id, "bench-28t"), 0);
	CHECK(reason[0] != '\0', "reason populated");
}

static void test_sweep_transitions(void) {
	const uint8_t key[] = "sweep-secret";
	const uint8_t nonce[] = "s1";
	uint8_t mac[32];
	hw_env_pool pool;
	char err[128];
	CHECK_EQ(hw_env_pool_init(&pool, NULL, key, sizeof(key) - 1, err, sizeof(err)), 0);

	hw_env_node n = make_node("worker-1", 8, 1.0, 0.0, 8192, -1, 1);
	CHECK_EQ(hw_env_pool_register_node(&pool, &n, err, sizeof(err)), 0);
	compute_auth_mac(key, sizeof(key) - 1, "worker-1", nonce, sizeof(nonce) - 1, mac);
	CHECK_EQ(hw_env_pool_auth_node(&pool, "worker-1", nonce, sizeof(nonce) - 1, mac), 0);
	CHECK_EQ(hw_env_pool_heartbeat(&pool, &n, 1000), 0);

	CHECK_EQ(hw_env_pool_sweep(&pool, 1750), 0u);
	CHECK_EQ(pool.nodes[0].state, HW_ENV_NODE_OK);

	CHECK_EQ(hw_env_pool_sweep(&pool, 1751), 0u);
	CHECK_EQ(pool.nodes[0].state, HW_ENV_NODE_SUSPECT);

	CHECK_EQ(hw_env_pool_sweep(&pool, 3000), 0u);
	CHECK_EQ(pool.nodes[0].state, HW_ENV_NODE_SUSPECT);

	CHECK_EQ(hw_env_pool_sweep(&pool, 3001), 1u);
	CHECK_EQ(pool.nodes[0].state, HW_ENV_NODE_DEAD);

	// Sweeping again must not double-count DEAD.
	CHECK_EQ(hw_env_pool_sweep(&pool, 4000), 0u);
}

static void test_restart_fence(void) {
	char tmpl[] = "/tmp/hw_env_pool_test_XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL, "mkdtemp succeeded");

	const uint8_t key[] = "fence-secret";
	const uint8_t nonce[] = "f1";
	uint8_t mac[32];
	char err[128];

	hw_env_pool p1;
	CHECK_EQ(hw_env_pool_init(&p1, dir, key, sizeof(key) - 1, err, sizeof(err)), 0);
	CHECK_EQ(p1.boot_gen, 1u);

	hw_env_node n = make_node("worker-f", 16, 1.0, 0.0, 16384, -1, 1);
	CHECK_EQ(hw_env_pool_register_node(&p1, &n, err, sizeof(err)), 0);
	compute_auth_mac(key, sizeof(key) - 1, "worker-f", nonce, sizeof(nonce) - 1, mac);
	CHECK_EQ(hw_env_pool_auth_node(&p1, "worker-f", nonce, sizeof(nonce) - 1, mac), 0);
	CHECK_EQ(hw_env_pool_heartbeat(&p1, &n, 100), 0);

	uint64_t old_epoch = hw_env_pool_acquire_lease(&p1, "worker-f");
	CHECK(old_epoch != 0, "old_epoch nonzero");
	CHECK_EQ((old_epoch >> 32), 1u);
	CHECK_EQ(hw_env_pool_validate_epoch(&p1, "worker-f", old_epoch), 1);

	// Restart coordinator on the same state_dir -> boot_gen becomes 2.
	hw_env_pool p2;
	CHECK_EQ(hw_env_pool_init(&p2, dir, key, sizeof(key) - 1, err, sizeof(err)), 0);
	CHECK_EQ(p2.boot_gen, 2u);
	CHECK_EQ(hw_env_pool_register_node(&p2, &n, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_pool_auth_node(&p2, "worker-f", nonce, sizeof(nonce) - 1, mac), 0);
	CHECK_EQ(hw_env_pool_heartbeat(&p2, &n, 200), 0);

	CHECK_EQ(hw_env_pool_validate_epoch(&p2, "worker-f", old_epoch), 0);
	uint64_t new_epoch = hw_env_pool_acquire_lease(&p2, "worker-f");
	CHECK_EQ((new_epoch >> 32), 2u);
	CHECK_EQ(hw_env_pool_validate_epoch(&p2, "worker-f", new_epoch), 1);

	char epoch_path[256];
	snprintf(epoch_path, sizeof(epoch_path), "%s/pool.epoch", dir);
	unlink(epoch_path);
	rmdir(dir);
}

static void test_action_cache(void) {
	hw_env_pool pool;
	char err[128];
	CHECK_EQ(hw_env_pool_init(&pool, NULL, NULL, 0, err, sizeof(err)), 0);

	hw_env_action_key key;
	memset(&key, 0x11, sizeof(key));
	hw_env_pool_cache_put(&pool, &key, 0, 1700000000, 42);

	hw_env_action_entry hit;
	CHECK_EQ(hw_env_pool_cache_lookup(&pool, &key, &hit), 1);
	CHECK_EQ(hit.exit_code, 0);
	CHECK_EQ(hit.duration_ms, 42u);

	hw_env_action_key flip_envp = key;
	flip_envp.envp_hash[31] ^= 0x01;
	CHECK_EQ(hw_env_pool_cache_lookup(&pool, &flip_envp, &hit), 0);

	hw_env_action_key flip_untracked = key;
	flip_untracked.untracked_hash[0] ^= 0x80;
	CHECK_EQ(hw_env_pool_cache_lookup(&pool, &flip_untracked, &hit), 0);
}

int main(void) {
	test_auth_and_heartbeat();
	test_scoring_and_shedding();
	test_sweep_transitions();
	test_restart_fence();
	test_action_cache();
	printf("test_env_pool: PASS\n");
	return 0;
}
