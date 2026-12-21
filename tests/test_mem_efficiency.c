#include "holywisp/buf.h"
#include "holywisp/client.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/server.h"

#include "server/internal.h"
#include "test.h"

#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void test_struct_sizes(void) {
	CHECK(sizeof(hw_buf) == 32, "hw_buf=%zu", sizeof(hw_buf));
	CHECK(sizeof(hw_conn) <= 2048, "hw_conn=%zu exceeds 2048 B", sizeof(hw_conn));
	CHECK(sizeof(hw_stream) <= 512, "hw_stream=%zu exceeds 512 B", sizeof(hw_stream));
	CHECK(sizeof(hw_spipe) <= 64, "hw_spipe=%zu", sizeof(hw_spipe));
}

static void test_buf_slab_zero_heap_growth(void) {
	// Warm up each power-of-2 slab class (256 B .. 512 KiB) once, then run 1000 reserve/consume/
	// shrink-to-0 cycles per class and verify 0 net heap allocation growth (mallinfo2).
	static const size_t sizes[] = {256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288};
	hw_buf b;
	hw_buf_init(&b);
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		size_t sz = sizes[i];
		CHECK_EQ(hw_buf_reserve(&b, sz), 0);
		CHECK_EQ(b.cap, sz);
		hw_buf_shrink(&b, 0);
		CHECK_EQ(b.cap, 0);
		CHECK(b.data == NULL, "freed to slab");

		struct mallinfo2 before = mallinfo2();
		for (int iter = 0; iter < 1000; iter++) {
			CHECK_EQ(hw_buf_reserve(&b, sz), 0);
			CHECK_EQ(b.cap, sz);
			b.data[0] = (uint8_t)iter;
			b.data[sz - 1] = (uint8_t)(iter ^ 0x5a);
			hw_buf_commit(&b, sz);
			hw_buf_consume(&b, sz);
			hw_buf_shrink(&b, 0);
			CHECK_EQ(b.cap, 0);
			CHECK(b.data == NULL, "empty after shrink");
		}
		struct mallinfo2 after = mallinfo2();
		CHECK_EQ(after.uordblks, before.uordblks);
		CHECK_EQ(after.hblkhd, before.hblkhd);
	}
	hw_buf_free(&b);
}

static void *worker_slab_fn(void *arg) {
	(void)arg;
	hw_buf b;
	hw_buf_init(&b);
	for (int i = 0; i < 64; i++) {
		if (hw_buf_reserve(&b, 16384) != 0) return (void *)1;
		hw_buf_commit(&b, 128);
		hw_buf_consume(&b, 128);
		hw_buf_shrink(&b, 0);
	}
	hw_buf_free(&b);
	return NULL;
}

static void test_buf_slab_thread_teardown(void) {
	pthread_t th[4];
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_create(&th[i], NULL, worker_slab_fn, NULL), 0);
	}
	for (int i = 0; i < 4; i++) {
		void *ret = NULL;
		CHECK_EQ(pthread_join(th[i], &ret), 0);
		CHECK(ret == NULL, "worker slab ok");
	}
}

static void test_idle_conn_heap_footprint(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.allow_loopback = 1;
	cfg.allow_direct_ip = 1;
	cfg.reputation_enabled = 0;
	cfg.log_level = HW_LOG_ERROR;
	cfg.flood.max_concurrent_connections = 512;
	cfg.flood.max_concurrent_connections_per_ip = 0;
	cfg.flood.max_handshakes_per_ip = 0;
	cfg.connections_limit_per_ip = 0;
	cfg.connection_window_s = 0;

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "server created");
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t port = hw_server_port(srv);
	CHECK(port > 0, "ephemeral port");

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = port;
	o.timeout_ms = 5000;

	enum {
		N1 = 64,
		N2 = 128
	};
	hw_client *cl[N2];
	memset(cl, 0, sizeof(cl));
	char err[256];
	for (int i = 0; i < N1; i++) {
		cl[i] = hw_client_connect(&o, err, sizeof(err));
		CHECK(cl[i] != NULL, "client %d: %s", i, err);
	}
	usleep(50000);
	struct mallinfo2 m1 = mallinfo2();

	for (int i = N1; i < N2; i++) {
		cl[i] = hw_client_connect(&o, err, sizeof(err));
		CHECK(cl[i] != NULL, "client %d: %s", i, err);
	}
	usleep(50000);
	struct mallinfo2 m2 = mallinfo2();

	size_t delta = (m2.uordblks > m1.uordblks) ? (m2.uordblks - m1.uordblks) : 0;
	size_t per_pair = delta / (N2 - N1);
	printf("  [mem] sizeof(hw_conn)=%zu sizeof(hw_stream)=%zu sizeof(hw_buf)=%zu pair_heap=%zu B/conn\n",
	       sizeof(hw_conn), sizeof(hw_stream), sizeof(hw_buf), per_pair);
	CHECK(per_pair < 8192, "pair heap %zu B/conn (server+client) too high", per_pair);

	for (int i = 0; i < N2; i++) hw_client_free(cl[i]);
	hw_server_free(srv);
}

int main(void) {
	RUN(test_struct_sizes);
	RUN(test_buf_slab_zero_heap_growth);
	RUN(test_buf_slab_thread_teardown);
	RUN(test_idle_conn_heap_footprint);
	return 0;
}
