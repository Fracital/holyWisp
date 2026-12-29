/*
 * tests/test_rcc_faststart.c - Benchmarks and concurrency/correctness tests for RCC lobby
 * fast-start optimizations in src/apps/rcc_rooms.c:
 *   - Refcounted parsed-place LRU cache (hw_rcc_place + extracted scripts + pre-baked join batch)
 *   - Cache invalidation on (path, mtime, size) change and LRU eviction when full
 *   - O(1) pre-warmed/recycled room slab + AOI pool with minimal mutex hold time
 *   - Non-blocking coalesced async Postgres presence sync (never stalls HTTP 201 or WS join)
 *   - Cold vs warm room create + player join latency (< 2 ms warm target)
 *   - Thread-safe concurrent room creates (cold thundering-herd + warm churn)
 */
#include "holywisp/app.h"
#include "holywisp/blake2b.h"
#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include "apps/rcc_rooms.h"
#include "apps/rcc_rooms_aoi.h"
#include "test.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

static uint64_t mono_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static double ns_to_ms(uint64_t ns) {
	return (double)ns / 1000000.0;
}

static void sleep_ms(unsigned ms) {
	struct timespec ts;
	ts.tv_sec = (time_t)(ms / 1000u);
	ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
	while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
	}
}

static int64_t fixed_wall_sec(void *ud) {
	(void)ud;
	return 1760000000LL;
}

// ---- Mock Postgres pool (fast session lookup + artificially slow presence sync) ---------------

typedef struct mock_pg_state {
	pthread_mutex_t mu;
	unsigned presence_delay_ms;
	size_t presence_calls;
	int64_t last_place_id;
	int last_players;
	int last_rooms;
} mock_pg_state;

static int mock_pg_exec_params(void *impl, const char *sql, int nparams, const char *const *params,
                               hw_app_pg_result *out) {
	mock_pg_state *pg = impl;
	memset(out, 0, sizeof(*out));
	if (!sql) return -1;

	if (strstr(sql, "FROM roblox_sessions") != NULL) {
		// Return one 12-column active session row matching hw_roblox_accounts_lookup_session().
		static const char *const k_vals[12] = {"sid-faststart-1", "4242",       "fastplayer", "FastPlayer",
		                                       "",                "1759990000", "1890000000", "f",
		                                       "e3b0c44298fc1c14", "f",         "0",          "f"};
		out->rows = calloc(1, sizeof(*out->rows));
		out->rows[0].cols = calloc(12, sizeof(char *));
		out->rows[0].col_count = 12;
		out->row_count = 1;
		out->col_count = 12;
		for (size_t i = 0; i < 12; i++) {
			out->rows[0].cols[i] = strdup(k_vals[i]);
		}
		return 0;
	}

	if (strstr(sql, "UPDATE roblox_catalog_entries") != NULL) {
		unsigned delay = 0;
		pthread_mutex_lock(&pg->mu);
		delay = pg->presence_delay_ms;
		pthread_mutex_unlock(&pg->mu);
		if (delay > 0) sleep_ms(delay);
		pthread_mutex_lock(&pg->mu);
		pg->presence_calls++;
		if (nparams >= 3 && params[0] && params[1] && params[2]) {
			pg->last_players = (int)strtol(params[0], NULL, 10);
			pg->last_rooms = (int)strtol(params[1], NULL, 10);
			pg->last_place_id = strtoll(params[2], NULL, 10);
		}
		pthread_mutex_unlock(&pg->mu);
		return 0;
	}
	return 0;
}

static const hw_app_pg_ops K_MOCK_PG_OPS = {
    .exec_params = mock_pg_exec_params,
};

// ---- Mock WebSocket connection ----------------------------------------------------------------

typedef struct mock_ws_ctx {
	size_t send_count;
	size_t bytes_sent;
	size_t binary_bytes_sent;
	int closed;
	uint16_t close_code;
} mock_ws_ctx;

static int mock_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	(void)data;
	mock_ws_ctx *ctx = conn->transport_ud;
	ctx->send_count++;
	ctx->bytes_sent += len;
	if (opcode == HW_APP_WS_BINARY) ctx->binary_bytes_sent += len;
	return 0;
}

static void mock_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)reason;
	mock_ws_ctx *ctx = conn->transport_ud;
	ctx->closed = 1;
	ctx->close_code = code;
}

// ---- Test fixture generators (schema.json, template.replay, realistic .rbxlx places) ----------

static void write_file_bytes(const char *path, const void *data, size_t len) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s failed", path);
	size_t wn = fwrite(data, 1, len, f);
	CHECK_EQ(wn, len);
	int frc = fclose(f);
	CHECK_EQ(frc, 0);
}

static void write_test_schema(const char *path) {
	static const char k_schema[] = "{\n"
	                               "  \"classes\": [\n"
	                               "    {\"name\": \"Workspace\", \"props\": [\n"
	                               "      {\"name\": \"Name\", \"type\": 2, \"id\": 1},\n"
	                               "      {\"name\": \"Gravity\", \"type\": 11, \"id\": 2}\n"
	                               "    ]},\n"
	                               "    {\"name\": \"Lighting\", \"props\": [\n"
	                               "      {\"name\": \"Name\", \"type\": 2, \"id\": 3}\n"
	                               "    ]},\n"
	                               "    {\"name\": \"Part\", \"props\": [\n"
	                               "      {\"name\": \"Name\", \"type\": 2, \"id\": 10},\n"
	                               "      {\"name\": \"size\", \"type\": 22, \"id\": 11},\n"
	                               "      {\"name\": \"CFrame\", \"type\": 27, \"id\": 12},\n"
	                               "      {\"name\": \"Color3uint8\", \"type\": 20, \"id\": 13},\n"
	                               "      {\"name\": \"Anchored\", \"type\": 9, \"id\": 14}\n"
	                               "    ]},\n"
	                               "    {\"name\": \"Script\", \"props\": [\n"
	                               "      {\"name\": \"Name\", \"type\": 2, \"id\": 20},\n"
	                               "      {\"name\": \"Disabled\", \"type\": 9, \"id\": 21}\n"
	                               "    ]}\n"
	                               "  ]\n"
	                               "}\n";
	write_file_bytes(path, k_schema, sizeof(k_schema) - 1u);
}

static void append_replay_rec(hw_buf *out, uint8_t kind, const uint8_t hdr[7], const uint8_t *body, size_t body_len) {
	uint8_t rec[12];
	rec[0] = kind;
	memcpy(rec + 1, hdr, 7);
	uint32_t total = (uint32_t)(body_len + 4u);
	rec[8] = (uint8_t)(total >> 24);
	rec[9] = (uint8_t)(total >> 16);
	rec[10] = (uint8_t)(total >> 8);
	rec[11] = (uint8_t)total;
	int rc = hw_buf_append(out, rec, sizeof(rec));
	CHECK_EQ(rc, 0);
	uint8_t mhdr[4] = {(uint8_t)(body_len >> 24), (uint8_t)(body_len >> 16), (uint8_t)(body_len >> 8),
	                   (uint8_t)body_len};
	rc = hw_buf_append(out, mhdr, sizeof(mhdr));
	CHECK_EQ(rc, 0);
	if (body_len > 0) {
		rc = hw_buf_append(out, body, body_len);
		CHECK_EQ(rc, 0);
	}
}

static void write_test_replay(const char *path) {
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf rep = {0};

	// Event 0: 0x81 service table with Workspace (class_id=0, id=100) and Lighting (class_id=1, id=101).
	uint8_t svc_msg[13 + 1 + 2 * (1 + 8)];
	memset(svc_msg, 0, sizeof(svc_msg));
	svc_msg[0] = 0x81;
	svc_msg[13] = 2; // count = 2
	// Entry 0: peer=0, id=100, class_id=0
	svc_msg[14] = 0;
	svc_msg[15] = 100;
	svc_msg[19] = 0;
	// Entry 1: peer=0, id=101, class_id=1
	svc_msg[23] = 0;
	svc_msg[24] = 101;
	svc_msg[28] = 1;
	append_replay_rec(&rep, 1, k_bulk_hdr, svc_msg, sizeof(svc_msg));

	// Event 1: 0xba 0x16 marker join batch where world injection occurs.
	static const uint8_t k_batch_marker[4] = {0xba, 0x16, 0x04, 0x00};
	append_replay_rec(&rep, 1, k_bulk_hdr, k_batch_marker, sizeof(k_batch_marker));

	write_file_bytes(path, hw_buf_head(&rep), hw_buf_avail(&rep));
	hw_buf_free(&rep);
}

static void write_test_place_xml(const char *path, size_t num_parts, size_t num_scripts) {
	hw_buf b = {0};
	static const char k_head[] = "<roblox version=\"4\">\n"
	                             "  <Item class=\"Workspace\" referent=\"RBX_WS\">\n"
	                             "    <Properties>\n"
	                             "      <string name=\"Name\">Workspace</string>\n"
	                             "      <float name=\"Gravity\">196.2</float>\n"
	                             "    </Properties>\n";
	int rc = hw_buf_append(&b, k_head, sizeof(k_head) - 1u);
	CHECK_EQ(rc, 0);

	char chunk[512];
	for (size_t i = 0; i < num_parts; i++) {
		int n = snprintf(chunk, sizeof(chunk),
		                 "    <Item class=\"Part\" referent=\"RBX_P%zu\">\n"
		                 "      <Properties>\n"
		                 "        <string name=\"Name\">Part_%zu</string>\n"
		                 "        <Vector3 name=\"Size\"><X>4</X><Y>1</Y><Z>4</Z></Vector3>\n"
		                 "        <CoordinateFrame name=\"CFrame\"><X>%zu</X><Y>2</Y><Z>%zu</Z>"
		                 "<R00>1</R00><R01>0</R01><R02>0</R02><R10>0</R10><R11>1</R11><R12>0</R12>"
		                 "<R20>0</R20><R21>0</R21><R22>1</R22></CoordinateFrame>\n"
		                 "        <Color3uint8 name=\"Color3uint8\">4288914085</Color3uint8>\n"
		                 "        <bool name=\"Anchored\">true</bool>\n"
		                 "      </Properties>\n"
		                 "    </Item>\n",
		                 i, i, (i % 64u) * 4u, (i / 64u) * 4u);
		CHECK(n > 0 && (size_t)n < sizeof(chunk), "snprintf part failed");
		rc = hw_buf_append(&b, chunk, (size_t)n);
		CHECK_EQ(rc, 0);
	}
	for (size_t i = 0; i < num_scripts; i++) {
		const char *cls = (i % 3 == 0) ? "Script" : ((i % 3 == 1) ? "LocalScript" : "ModuleScript");
		int n = snprintf(chunk, sizeof(chunk),
		                 "    <Item class=\"%s\" referent=\"RBX_S%zu\">\n"
		                 "      <Properties>\n"
		                 "        <string name=\"Name\">Script_%zu</string>\n"
		                 "        <ProtectedString name=\"Source\">print(\"faststart %zu\")</ProtectedString>\n"
		                 "        <bool name=\"Disabled\">false</bool>\n"
		                 "      </Properties>\n"
		                 "    </Item>\n",
		                 cls, i, i, i);
		CHECK(n > 0 && (size_t)n < sizeof(chunk), "snprintf script failed");
		rc = hw_buf_append(&b, chunk, (size_t)n);
		CHECK_EQ(rc, 0);
	}
	static const char k_tail[] = "  </Item>\n</roblox>\n";
	rc = hw_buf_append(&b, k_tail, sizeof(k_tail) - 1u);
	CHECK_EQ(rc, 0);

	write_file_bytes(path, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
}

// ---- HTTP response helpers --------------------------------------------------------------------

static const char *resp_find_hdr(const hw_app_http_resp *resp, const char *prefix) {
	size_t plen = strlen(prefix);
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strncasecmp(resp->extra_headers[i], prefix, plen) == 0) {
			return resp->extra_headers[i] + plen;
		}
	}
	return NULL;
}

static int extract_json_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	char needle[64];
	snprintf(needle, sizeof(needle), "\"%s\":\"", key);
	const char *p = strstr(json, needle);
	if (!p || (size_t)(p - json) >= len) return -1;
	p += strlen(needle);
	const char *end = strchr(p, '"');
	if (!end) return -1;
	size_t n = (size_t)(end - p);
	if (n + 1 > cap) return -1;
	memcpy(out, p, n);
	out[n] = '\0';
	return 0;
}

static int cmp_double(const void *a, const void *b) {
	double da = *(const double *)a;
	double db = *(const double *)b;
	return (da > db) - (da < db);
}

static int http_create_room(const hw_app_module *mod, void *st, const char *place, char *room_id_out, size_t id_cap,
                            int *place_hit_out, int *slab_warm_out) {
	char body[256];
	snprintf(body, sizeof(body), "{\"place\":\"%s\",\"title\":\"Bench\",\"maxPlayers\":128}", place);
	hw_app_http_req req = {
	    .method = "POST",
	    .path = "/rcc/rooms",
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	    .body = (const uint8_t *)body,
	    .body_len = strlen(body),
	};
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	int handled = mod->on_http(st, &req, &resp);
	CHECK_EQ(handled, 1);
	int status = resp.status;
	if (status == 201 && room_id_out && id_cap > 0) {
		int jrc = extract_json_str((const char *)resp.body, resp.body_len, "id", room_id_out, id_cap);
		CHECK_EQ(jrc, 0);
	}
	if (place_hit_out) {
		const char *h = resp_find_hdr(&resp, "X-RCC-Place-Cache: ");
		*place_hit_out = (h && strcmp(h, "hit") == 0) ? 1 : 0;
	}
	if (slab_warm_out) {
		const char *h = resp_find_hdr(&resp, "X-RCC-Slab-Pool: ");
		*slab_warm_out = (h && strcmp(h, "warm") == 0) ? 1 : 0;
	}
	hw_app_http_resp_free(&resp);
	return status;
}

static int http_join_room(const hw_app_module *mod, void *st, const char *room_id, char *ticket_out,
                          size_t ticket_cap) {
	char path[128];
	snprintf(path, sizeof(path), "/rcc/rooms/%s/join", room_id);
	hw_app_header hdrs[1] = {{"Authorization", "Bearer test-session-token"}};
	hw_app_http_req req = {
	    .method = "POST",
	    .path = path,
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	    .headers = hdrs,
	    .header_count = 1,
	};
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	int handled = mod->on_http(st, &req, &resp);
	CHECK_EQ(handled, 1);
	int status = resp.status;
	if (status == 200 && ticket_out && ticket_cap > 0) {
		int jrc = extract_json_str((const char *)resp.body, resp.body_len, "ticket", ticket_out, ticket_cap);
		CHECK_EQ(jrc, 0);
	}
	hw_app_http_resp_free(&resp);
	return status;
}

static int http_delete_room(const hw_app_module *mod, void *st, const char *room_id) {
	char path[128];
	snprintf(path, sizeof(path), "/rcc/rooms/%s", room_id);
	hw_app_http_req req = {
	    .method = "DELETE",
	    .path = path,
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	};
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	int handled = mod->on_http(st, &req, &resp);
	CHECK_EQ(handled, 1);
	int status = resp.status;
	hw_app_http_resp_free(&resp);
	return status;
}

static void ws_join_replay_and_close(const hw_app_module *mod, void *st, const char *room_id, const char *ticket,
                                     double *ws_open_ms_out, double *replay_ms_out, size_t *bytes_out) {
	char path[128];
	char query[256];
	snprintf(path, sizeof(path), "/rcc/rooms/%s/ws", room_id);
	snprintf(query, sizeof(query), "ticket=%s", ticket);

	mock_ws_ctx wctx;
	memset(&wctx, 0, sizeof(wctx));
	hw_app_ws_conn conn = {
	    .conn_id = 1,
	    .path = path,
	    .query = query,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &wctx,
	};

	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	uint64_t t0 = mono_ns();
	int wrc = mod->on_ws(st, &conn, &f_open);
	uint64_t t1 = mono_ns();
	CHECK_EQ(wrc, 1);
	CHECK_EQ(wctx.closed, 0);
	if (ws_open_ms_out) *ws_open_ms_out = ns_to_ms(t1 - t0);

	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_txt = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	wrc = mod->on_ws(st, &conn, &f_txt);
	CHECK_EQ(wrc, 1);
	CHECK(wctx.send_count >= 1, "expected ready text frame");

	// Send client bulk channel header frame to trigger template replay + cached world injection.
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf frame = {0};
	int frc = hw_rcc_frame_encode(&frame, HW_RCC_T_DATA, 0, k_bulk_hdr, sizeof(k_bulk_hdr));
	CHECK_EQ(frc, 0);
	hw_app_ws_frame f_bin = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&frame), .len = hw_buf_avail(&frame)};
	uint64_t t2 = mono_ns();
	wrc = mod->on_ws(st, &conn, &f_bin);
	uint64_t t3 = mono_ns();
	CHECK_EQ(wrc, 1);
	hw_buf_free(&frame);
	CHECK(wctx.bytes_sent > 64, "expected world replay payload bytes, got %zu", wctx.bytes_sent);
	if (replay_ms_out) *replay_ms_out = ns_to_ms(t3 - t2);
	if (bytes_out) *bytes_out = wctx.binary_bytes_sent;

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	wrc = mod->on_ws(st, &conn, &f_close);
	CHECK_EQ(wrc, 1);
}

// ---- Test 1: Cold vs Warm latency + non-blocking async Postgres presence sync -----------------

static void test_cold_vs_warm_and_async_presence(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	pg_impl.presence_delay_ms = 50u; // 50 ms slow DB I/O on every presence sync

	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};
	char arg[1024];
	snprintf(arg, sizeof(arg), "places_dir=%s/places,data_dir=%s/data,max_rooms=64,max_players=128,prewarm_rooms=4",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};

	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "rcc_rooms init failed: %s", err);

	// 1) Cold room create + join + WS open + world replay.
	char room_id[64] = "";
	char ticket[256] = "";
	int place_hit = -1;
	int slab_warm = -1;

	uint64_t t0 = mono_ns();
	int st_create = http_create_room(mod, st, "100001", room_id, sizeof(room_id), &place_hit, &slab_warm);
	uint64_t t1 = mono_ns();
	CHECK_EQ(st_create, 201);
	double cold_create_ms = ns_to_ms(t1 - t0);
	CHECK_EQ(place_hit, 0);
	CHECK_EQ(slab_warm, 1);

	uint64_t t2 = mono_ns();
	int st_join = http_join_room(mod, st, room_id, ticket, sizeof(ticket));
	uint64_t t3 = mono_ns();
	CHECK_EQ(st_join, 200);
	double cold_join_http_ms = ns_to_ms(t3 - t2);

	double cold_ws_open_ms = 0.0;
	double cold_replay_ms = 0.0;
	size_t cold_bytes = 0;
	ws_join_replay_and_close(mod, st, room_id, ticket, &cold_ws_open_ms, &cold_replay_ms, &cold_bytes);
	CHECK_EQ(http_delete_room(mod, st, room_id), 200);

	// Must NOT have blocked on the 50 ms Postgres presence sync!
	CHECK(cold_ws_open_ms < 2.0, "cold WS open blocked on presence sync: %.3f ms", cold_ws_open_ms);

	// 2) Warm iterations (24 cycles of create -> join -> WS open -> replay -> close/recycle).
	enum {
		WARM_ITERS = 24
	};
	double warm_create[WARM_ITERS];
	double warm_join_http[WARM_ITERS];
	double warm_ws_open[WARM_ITERS];
	double warm_replay[WARM_ITERS];
	double sum_create = 0.0;
	double sum_join_http = 0.0;
	double sum_ws_open = 0.0;
	double sum_replay = 0.0;

	for (int i = 0; i < WARM_ITERS; i++) {
		uint64_t c0 = mono_ns();
		int cstatus = http_create_room(mod, st, "100001", room_id, sizeof(room_id), &place_hit, &slab_warm);
		uint64_t c1 = mono_ns();
		CHECK_EQ(cstatus, 201);
		CHECK_EQ(place_hit, 1);
		CHECK_EQ(slab_warm, 1);
		warm_create[i] = ns_to_ms(c1 - c0);
		sum_create += warm_create[i];

		uint64_t j0 = mono_ns();
		int jstatus = http_join_room(mod, st, room_id, ticket, sizeof(ticket));
		uint64_t j1 = mono_ns();
		CHECK_EQ(jstatus, 200);
		warm_join_http[i] = ns_to_ms(j1 - j0);
		sum_join_http += warm_join_http[i];

		size_t wbytes = 0;
		ws_join_replay_and_close(mod, st, room_id, ticket, &warm_ws_open[i], &warm_replay[i], &wbytes);
		CHECK_EQ(http_delete_room(mod, st, room_id), 200);
		// Allow a small periodic tick/AOI packet (<= 128 B) if the room ticker fires during join.
		CHECK(wbytes >= cold_bytes && wbytes <= cold_bytes + 128, "wbytes=%zu cold_bytes=%zu", wbytes, cold_bytes);
		sum_ws_open += warm_ws_open[i];
		sum_replay += warm_replay[i];
	}

	qsort(warm_create, WARM_ITERS, sizeof(double), cmp_double);
	qsort(warm_join_http, WARM_ITERS, sizeof(double), cmp_double);
	qsort(warm_ws_open, WARM_ITERS, sizeof(double), cmp_double);
	qsort(warm_replay, WARM_ITERS, sizeof(double), cmp_double);

	double avg_create = sum_create / (double)WARM_ITERS;
	double p95_create = warm_create[(WARM_ITERS * 95) / 100];
	double avg_join_http = sum_join_http / (double)WARM_ITERS;
	double p95_join_http = warm_join_http[(WARM_ITERS * 95) / 100];
	double avg_ws_open = sum_ws_open / (double)WARM_ITERS;
	double p95_ws_open = warm_ws_open[(WARM_ITERS * 95) / 100];
	double avg_replay = sum_replay / (double)WARM_ITERS;
	double p95_replay = warm_replay[(WARM_ITERS * 95) / 100];

	printf("\n=== RCC Lobby Fast-Start Benchmark (1,500 parts + 20 scripts, 50 ms mock PG) ===\n");
	printf("  %-26s | %10s | %10s | %10s\n", "Phase", "Cold (ms)", "Warm avg", "Warm p95");
	printf("  %-26s-+-%10s-+-%10s-+-%10s\n", "--------------------------", "----------", "----------", "----------");
	printf("  %-26s | %10.3f | %10.3f | %10.3f\n", "POST /rcc/rooms (create)", cold_create_ms, avg_create, p95_create);
	printf("  %-26s | %10.3f | %10.3f | %10.3f\n", "POST /rcc/rooms/:id/join", cold_join_http_ms, avg_join_http,
	       p95_join_http);
	printf("  %-26s | %10.3f | %10.3f | %10.3f\n", "WS_OPEN (player attach)", cold_ws_open_ms, avg_ws_open,
	       p95_ws_open);
	printf("  %-26s | %10.3f | %10.3f | %10.3f\n", "World replay (cached zstd)", cold_replay_ms, avg_replay,
	       p95_replay);
	printf("  %-26s | %10.3f | %10.3f | %10.3f\n", "Total create + join + WS",
	       cold_create_ms + cold_join_http_ms + cold_ws_open_ms, avg_create + avg_join_http + avg_ws_open,
	       p95_create + p95_join_http + p95_ws_open);
	fflush(stdout);

	CHECK(avg_create < 2.0, "warm create avg %.3f ms >= 2.0 ms target", avg_create);
	CHECK(p95_create < 2.0, "warm create p95 %.3f ms >= 2.0 ms target", p95_create);
	CHECK(avg_ws_open < 2.0, "warm WS_OPEN avg %.3f ms >= 2.0 ms target", avg_ws_open);
	CHECK(p95_ws_open < 2.0, "warm WS_OPEN p95 %.3f ms >= 2.0 ms target", p95_ws_open);
	CHECK(avg_create + avg_join_http + avg_ws_open < 2.0, "warm total create+join+WS %.3f ms >= 2.0 ms",
	      avg_create + avg_join_http + avg_ws_open);

	// Wait briefly for background presence worker to flush at least one coalesced update.
	size_t sync_calls = 0;
	for (int w = 0; w < 40; w++) {
		pthread_mutex_lock(&pg_impl.mu);
		sync_calls = pg_impl.presence_calls;
		pthread_mutex_unlock(&pg_impl.mu);
		if (sync_calls > 0) break;
		sleep_ms(10);
	}
	CHECK(sync_calls >= 1, "expected background presence worker to flush >= 1 update");
	// 25 creates + 25 joins + 25 closes = 75 events must have coalesced into far fewer DB calls!
	CHECK(sync_calls < 20, "expected coalesced presence syncs (< 20), got %zu", sync_calls);
	printf("ok cold_vs_warm_and_async_presence (75 presence events coalesced to %zu async PG calls)\n", sync_calls);
	fflush(stdout);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
}

// ---- Test 2: LRU eviction & (path, mtime, size) invalidation ----------------------------------

static void test_lru_eviction_and_invalidation(const char *base_dir) {
	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=2,prewarm_rooms=2",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init failed: %s", err);

	char rid[64] = "";
	int hit = -1;
	int warm = -1;

	// Load 100002 -> miss, delete -> retained in LRU with refcount 0 -> re-create -> hit.
	int st_rc = http_create_room(mod, st, "100002", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 0);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);
	st_rc = http_create_room(mod, st, "100002", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 1);
	CHECK_EQ(warm, 1);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	// Load 100003 -> miss; cache now [100003 (MRU), 100002 (LRU)].
	st_rc = http_create_room(mod, st, "100003", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 0);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	// Load 100004 -> miss; evicts LRU tail 100002; cache now [100004 (MRU), 100003 (LRU)].
	st_rc = http_create_room(mod, st, "100004", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 0);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	// 100003 must still be cached (hit), promoting it to MRU.
	st_rc = http_create_room(mod, st, "100003", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 1);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	// 100002 was evicted -> must be a miss now.
	st_rc = http_create_room(mod, st, "100002", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 0);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	// Modify 100002.rbxlx on disk (change size) -> must invalidate cache and re-parse (miss -> hit).
	char p2[512];
	snprintf(p2, sizeof(p2), "%s/places/100002.rbxlx", base_dir);
	write_test_place_xml(p2, 25, 3);
	st_rc = http_create_room(mod, st, "100002", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 0);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);
	st_rc = http_create_room(mod, st, "100002", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(st_rc, 201);
	CHECK_EQ(hit, 1);
	st_rc = http_delete_room(mod, st, rid);
	CHECK_EQ(st_rc, 200);

	mod->destroy(st);
	printf("ok lru_eviction_and_invalidation\n");
	fflush(stdout);
}

// ---- Test 3: Thread-safe concurrent room creates (cold herd + warm churn) ---------------------

typedef struct conc_worker_arg {
	const hw_app_module *mod;
	void *st;
	pthread_barrier_t *barrier;
	int tid;
	double max_warm_ms;
} conc_worker_arg;

static void *conc_worker_fn(void *arg) {
	conc_worker_arg *w = arg;
	char rid[64] = "";
	int hit = 0;
	int warm = 0;

	// Phase 1: Cold thundering herd on 100001 across all threads simultaneously.
	pthread_barrier_wait(w->barrier);
	int rc = http_create_room(w->mod, w->st, "100001", rid, sizeof(rid), &hit, &warm);
	CHECK_EQ(rc, 201);
	rc = http_delete_room(w->mod, w->st, rid);
	CHECK_EQ(rc, 200);

	// Phase 2: Warm concurrent churn (16 creates + deletes per thread = 128 total).
	pthread_barrier_wait(w->barrier);
	w->max_warm_ms = 0.0;
	for (int i = 0; i < 16; i++) {
		uint64_t t0 = mono_ns();
		rc = http_create_room(w->mod, w->st, "100001", rid, sizeof(rid), &hit, &warm);
		uint64_t t1 = mono_ns();
		CHECK_EQ(rc, 201);
		CHECK_EQ(hit, 1);
		double ms = ns_to_ms(t1 - t0);
		if (ms > w->max_warm_ms) w->max_warm_ms = ms;
		rc = http_delete_room(w->mod, w->st, rid);
		CHECK_EQ(rc, 200);
	}
	return NULL;
}

static void test_concurrent_creates(const char *base_dir) {
	char arg[1024];
	snprintf(arg, sizeof(arg), "places_dir=%s/places,data_dir=%s/data,max_rooms=64,max_players=64,prewarm_rooms=8",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "init failed: %s", err);

	enum {
		NTHREADS = 8
	};
	pthread_t threads[NTHREADS];
	conc_worker_arg args[NTHREADS];
	pthread_barrier_t barrier;
	int brc = pthread_barrier_init(&barrier, NULL, NTHREADS);
	CHECK_EQ(brc, 0);

	for (int i = 0; i < NTHREADS; i++) {
		args[i].mod = mod;
		args[i].st = st;
		args[i].barrier = &barrier;
		args[i].tid = i;
		args[i].max_warm_ms = 0.0;
		int prc = pthread_create(&threads[i], NULL, conc_worker_fn, &args[i]);
		CHECK_EQ(prc, 0);
	}
	double worst_ms = 0.0;
	for (int i = 0; i < NTHREADS; i++) {
		int jrc = pthread_join(threads[i], NULL);
		CHECK_EQ(jrc, 0);
		if (args[i].max_warm_ms > worst_ms) worst_ms = args[i].max_warm_ms;
	}
	pthread_barrier_destroy(&barrier);
	mod->destroy(st);

	// Allow headroom for occasional OS preemption on shared CI hosts while still catching real regressions.
	CHECK(worst_ms < 25.0, "concurrent warm create worst %.3f ms too high", worst_ms);
	printf("ok concurrent_creates (8 threads x 16 warm creates, worst=%.3f ms)\n", worst_ms);
	fflush(stdout);
}

// ---- Test 4: Checkpoint -> destroy -> re-init -> resume=1 -------------------------------------

static void test_checkpoint_restore_and_resume(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st1 = mod->init(&host, err, sizeof(err));
	CHECK(st1 != NULL, "checkpoint test init1 failed: %s", err);

	char room_id[64] = "";
	int hit = 0;
	int warm = 0;
	int rc = http_create_room(mod, st1, "100002", room_id, sizeof(room_id), &hit, &warm);
	CHECK_EQ(rc, 201);

	char ticket[256] = "";
	rc = http_join_room(mod, st1, room_id, ticket, sizeof(ticket));
	CHECK_EQ(rc, 200);

	// Connect once (consumes jti), then checkpoint via loopback HTTP while active.
	mock_ws_ctx cap;
	memset(&cap, 0, sizeof(cap));
	char wpath[128];
	char wquery[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wquery, sizeof(wquery), "ticket=%s", ticket);
	hw_app_ws_conn ws1 = {
	    .conn_id = 101,
	    .path = wpath,
	    .query = wquery,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st1, &ws1, &f_open), 1);
	CHECK_EQ(cap.closed, 0);

	// Non-loopback checkpoint must be rejected 403.
	hw_app_http_req creq_ext = {.method = "POST", .path = "/rcc/internal/checkpoint", .client_ip = "203.0.113.10"};
	hw_app_http_resp cresp_ext;
	hw_app_http_resp_init(&cresp_ext);
	CHECK_EQ(mod->on_http(st1, &creq_ext, &cresp_ext), 1);
	CHECK_EQ(cresp_ext.status, 403);
	hw_app_http_resp_free(&cresp_ext);

	// Loopback checkpoint must succeed 200.
	hw_app_http_req creq = {.method = "POST", .path = "/rcc/internal/checkpoint", .client_ip = "127.0.0.1"};
	hw_app_http_resp cresp;
	hw_app_http_resp_init(&cresp);
	CHECK_EQ(mod->on_http(st1, &creq, &cresp), 1);
	CHECK_EQ(cresp.status, 200);
	hw_app_http_resp_free(&cresp);

	// Graceful destroy saves checkpoint and sends WS close 1012.
	mod->destroy(st1);
	CHECK_EQ(cap.close_code, 1012);

	// Re-init restores exact room ID + ticket_key.
	void *st2 = mod->init(&host, err, sizeof(err));
	CHECK(st2 != NULL, "checkpoint test init2 failed: %s", err);

	// Reconnect with same ticket + resume=1 must succeed on the SAME room ID!
	mock_ws_ctx cap2;
	memset(&cap2, 0, sizeof(cap2));
	char rquery[340];
	snprintf(rquery, sizeof(rquery), "ticket=%s&resume=1", ticket);
	hw_app_ws_conn ws2 = {
	    .conn_id = 102,
	    .path = wpath,
	    .query = rquery,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &cap2,
	};
	CHECK_EQ(mod->on_ws(st2, &ws2, &f_open), 1);
	CHECK_EQ(cap2.closed, 0);

	// Clean close & destroy.
	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	(void)mod->on_ws(st2, &ws2, &f_close);
	mod->destroy(st2);
	printf("ok checkpoint_restore_and_resume (room=%s, close_code=1012, resume=1)\n", room_id);
	fflush(stdout);
}

// ---- Test 5: Multi-peer join + disconnect cleanup in same room --------------------------------

static void test_two_peer_join_and_disconnect(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "two_peer init failed: %s", err);

	char room_id[64] = "";
	int hit = 0;
	int warm = 0;
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), &hit, &warm), 201);

	char t1[256] = "";
	char t2[256] = "";
	CHECK_EQ(http_join_room(mod, st, room_id, t1, sizeof(t1)), 200);
	CHECK_EQ(http_join_room(mod, st, room_id, t2, sizeof(t2)), 200);

	char wpath[128];
	char q1[320];
	char q2[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(q1, sizeof(q1), "ticket=%s", t1);
	snprintf(q2, sizeof(q2), "ticket=%s", t2);

	mock_ws_ctx c1;
	mock_ws_ctx c2;
	memset(&c1, 0, sizeof(c1));
	memset(&c2, 0, sizeof(c2));
	hw_app_ws_conn ws1 = {
	    .conn_id = 201,
	    .path = wpath,
	    .query = q1,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_conn ws2 = {
	    .conn_id = 202,
	    .path = wpath,
	    .query = q2,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c2,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);
	CHECK_EQ(mod->on_ws(st, &ws2, &f_open), 1);
	CHECK_EQ(c1.closed, 0);
	CHECK_EQ(c2.closed, 0);

	// Close peer 2, then peer 1; room must stay intact for peer 1 and clean up cleanly.
	CHECK_EQ(mod->on_ws(st, &ws2, &f_close), 1);
	CHECK_EQ(c1.closed, 0);
	CHECK_EQ(mod->on_ws(st, &ws1, &f_close), 1);
	mod->destroy(st);
	printf("ok two_peer_join_and_disconnect (room=%s)\n", room_id);
	fflush(stdout);
}

// ---- Test 6: Non-axis-aligned CFrame quaternion round-trip ------------------------------------

static void test_cframe_quat_roundtrip(void) {
	// Verify all 4 branches (diag>0, r0>r4&r8, r4<=r8, else) via 30 deg Y and 180 deg axis rotations.
	static const struct {
		const char *name;
		float r[9];
	} K_ROTS[] = {
	    {"Y30", {0.8660254f, 0.0f, 0.5f, 0.0f, 1.0f, 0.0f, -0.5f, 0.0f, 0.8660254f}},
	    {"NDS_wall", {-0.9659f, -0.0670f, 0.2500f, 0.0f, 0.9659f, 0.2588f, -0.2588f, 0.2500f, -0.9330f}},
	    {"X180", {1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, -1.0f}},
	    {"Y180", {-1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, -1.0f}},
	    {"Z180", {-1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f}},
	};
	for (size_t i = 0; i < sizeof(K_ROTS) / sizeof(K_ROTS[0]); i++) {
		const float *r = K_ROTS[i].r;
		CHECK((hw_rcc_rot_to_id(r) == 0) == (i < 2), "rot_to_id mismatch for %s", K_ROTS[i].name);
		float q[4];
		float diag = 1.0f + r[0] + r[4] + r[8];
		if (diag > 0.0f) {
			float s = (float)__builtin_sqrt((double)diag);
			q[0] = (r[7] - r[5]) / (2.0f * s);
			q[1] = (r[2] - r[6]) / (2.0f * s);
			q[2] = (r[3] - r[1]) / (2.0f * s);
			q[3] = s / 2.0f;
		} else if (r[0] > r[4] && r[0] > r[8]) {
			float s = -(float)__builtin_sqrt((double)(r[0] - r[4] - r[8] + 1.0f));
			q[0] = s / 2.0f;
			q[1] = (r[3] + r[1]) / (2.0f * s);
			q[2] = (r[6] + r[2]) / (2.0f * s);
			q[3] = (r[7] - r[5]) / (2.0f * s);
		} else if (r[4] <= r[8]) {
			float s = -(float)__builtin_sqrt((double)(r[8] - r[0] - r[4] + 1.0f));
			q[0] = (r[6] + r[2]) / (2.0f * s);
			q[1] = (r[7] + r[5]) / (2.0f * s);
			q[2] = s / 2.0f;
			q[3] = (r[3] - r[1]) / (2.0f * s);
		} else {
			float s = -(float)__builtin_sqrt((double)(r[4] - r[0] - r[8] + 1.0f));
			q[0] = (r[3] + r[1]) / (2.0f * s);
			q[1] = s / 2.0f;
			q[2] = (r[7] + r[5]) / (2.0f * s);
			q[3] = (r[2] - r[6]) / (2.0f * s);
		}
		int big = 0;
		for (int k = 1; k < 4; k++) {
			if (__builtin_fabsf(q[k]) > __builtin_fabsf(q[big])) big = k;
		}
		float norm = (float)__builtin_sqrt((double)(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]));
		float sign = q[big] < 0.0f ? -1.0f : 1.0f;
		uint32_t c[3] = {0, 0, 0};
		for (int qi = 0, k = 0; qi < 4; qi++) {
			if (qi == big) continue;
			float v = sign * q[qi] / norm * 1.41421356f * 16383.0f;
			v += v < 0.0f ? -0.5f : 0.5f;
			c[k++] = (uint32_t)((int32_t)v & 0x7fff);
		}
		uint32_t w = ((uint32_t)big << 30) | (c[1] << 15) | c[2];
		uint8_t x[6] = {(uint8_t)c[0],     (uint8_t)(c[0] >> 8), (uint8_t)w,
		                (uint8_t)(w >> 8), (uint8_t)(w >> 16),   (uint8_t)(w >> 24)};
		// Decode back using WebClient.wasm (0x87cc20) signed 15-bit two's-complement LE layout.
		static const uint8_t K_DEC_IDX[4][3] = {{1, 2, 3}, {0, 2, 3}, {0, 1, 3}, {0, 1, 2}};
		uint32_t dc0 = (uint32_t)x[0] | ((uint32_t)x[1] << 8);
		uint32_t dw = (uint32_t)x[2] | ((uint32_t)x[3] << 8) | ((uint32_t)x[4] << 16) | ((uint32_t)x[5] << 24);
		int dbig = (int)(dw >> 30);
		uint32_t dc[3] = {dc0, (dw >> 15) & 0x7fffu, dw & 0x7fffu};
		float dq[4] = {0};
		float sum_sq = 0.0f;
		for (int k = 0; k < 3; k++) {
			int32_t sv = (int32_t)(dc[k] << 17) >> 17;
			float v = ((float)sv) / (1.41421356f * 16383.0f);
			dq[K_DEC_IDX[dbig][k]] = v;
			sum_sq += v * v;
		}
		dq[dbig] = sum_sq < 1.0f ? (float)__builtin_sqrt((double)(1.0f - sum_sq)) : 0.0f;
		float r2[9] = {
		    1.0f - 2.0f * (dq[1] * dq[1] + dq[2] * dq[2]), 2.0f * (dq[0] * dq[1] - dq[2] * dq[3]),
		    2.0f * (dq[0] * dq[2] + dq[1] * dq[3]),        2.0f * (dq[0] * dq[1] + dq[2] * dq[3]),
		    1.0f - 2.0f * (dq[0] * dq[0] + dq[2] * dq[2]), 2.0f * (dq[1] * dq[2] - dq[0] * dq[3]),
		    2.0f * (dq[0] * dq[2] - dq[1] * dq[3]),        2.0f * (dq[1] * dq[2] + dq[0] * dq[3]),
		    1.0f - 2.0f * (dq[0] * dq[0] + dq[1] * dq[1]),
		};
		float max_err = 0.0f;
		for (int k = 0; k < 9; k++) {
			float e = __builtin_fabsf(r[k] - r2[k]);
			if (e > max_err) max_err = e;
		}
		CHECK(max_err < 0.002f, "quat roundtrip failed for %s: err=%.6f", K_ROTS[i].name, (double)max_err);
	}
	printf("ok cframe_quat_roundtrip (5 rotations, all 4 branches)\n");
	fflush(stdout);
}

// ---- Test 7: ID_PHYSICS (0xa1) varint header parser, AOI non-collision, and native HRP remap --

static void test_physics_dgram_header_and_remap(void) {
	// Verify AOI custom datagram kind no longer collides with Roblox ID_PHYSICS (0xa1).
	CHECK(HW_RCC_AOI_DGRAM_KIND != 0xa1u, "AOI kind must not collide with ID_PHYSICS (0xa1)");
	CHECK_EQ(HW_RCC_AOI_DGRAM_KIND, 0x5du);

	// 1. Real captured 3-byte header (seq=50, kind=0x04, 1B varint 0x32, sub=0x00, 0xa1 at p[3], off=16).
	static const uint8_t pkt_seq50[] = {
	    0x04, 0x32, 0x00, 0xa1, 0xd6, 0x06, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x65, 0xff, 0xff, 0xff,
	    0x01, 0x00, 0x00, 0x00, 0x01, 0x7a, 0x50, 0x00, 0x00, 0x68, 0x01, 0x03, 0x00, 0x04, 0x00, 0x00,
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x10, 0xa8, 0x2d, 0x4b, 0xc0, 0x3a, 0xf1, 0xb8, 0x37,
	    0xf4, 0x7f, 0x23, 0xb1, 0xfe, 0x01, 0x00, 0xb5, 0x09, 0x00, 0xf3, 0xeb, 0xff, 0xd7, 0xc6,
	};
	hw_rcc_physics_dgram_hdr h;
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(pkt_seq50, sizeof(pkt_seq50), &h), 1);
	CHECK_EQ(h.has_kind_hdr, 1u);
	CHECK_EQ(h.a1_off, 3u);
	CHECK_EQ(h.blocks_off, 16u);
	CHECK_EQ(h.seq, 50u);
	CHECK_EQ(h.tick, 1750u);

	// 2. Real captured 4-byte header (seq=64, kind=0x04, 2B varint 0x40 0x40, sub=0x00, 0xa1 at p[4], off=17).
	static const uint8_t pkt_seq64[] = {
	    0x04, 0x40, 0x40, 0x00, 0xa1, 0xb6, 0x06, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x78, 0xff, 0xff,
	    0xff, 0x01, 0x00, 0x00, 0x00, 0x01, 0x7a, 0x50, 0x00, 0x00, 0x68, 0x01, 0x03, 0x00, 0x04, 0x00,
	    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x10, 0x58, 0xa6, 0x4b, 0x00, 0x3c, 0x31, 0xe1,
	    0x35, 0xe4, 0xd4, 0x00, 0x90, 0x78, 0x03, 0x00, 0x8d, 0x0b, 0x00, 0xf3, 0xeb, 0xff, 0x83, 0x85,
	};
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(pkt_seq64, sizeof(pkt_seq64), &h), 1);
	CHECK_EQ(h.has_kind_hdr, 1u);
	CHECK_EQ(h.a1_off, 4u);
	CHECK_EQ(h.blocks_off, 17u);
	CHECK_EQ(h.seq, 64u);
	CHECK_EQ(h.tick, 1718u);

	// 3. 4-byte RFC 9000 varint header (seq=16384 -> 0x80 0x00 0x40 0x00, 0xa1 at p[6], off=19).
	uint8_t pkt_seq16384[sizeof(pkt_seq50) + 3u];
	pkt_seq16384[0] = 0x04u;
	pkt_seq16384[1] = 0x80u;
	pkt_seq16384[2] = 0x00u;
	pkt_seq16384[3] = 0x40u;
	pkt_seq16384[4] = 0x00u;
	pkt_seq16384[5] = 0x00u;
	memcpy(pkt_seq16384 + 6u, pkt_seq50 + 3u, sizeof(pkt_seq50) - 3u);
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(pkt_seq16384, sizeof(pkt_seq16384), &h), 1);
	CHECK_EQ(h.a1_off, 6u);
	CHECK_EQ(h.blocks_off, 19u);
	CHECK_EQ(h.seq, 16384u);
	CHECK_EQ(h.tick, 1750u);

	// 4. Raw p[0] == 0xa1 framing (a1_off=0, blocks_off=13).
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(pkt_seq50 + 3u, sizeof(pkt_seq50) - 3u, &h), 1);
	CHECK_EQ(h.has_kind_hdr, 0u);
	CHECK_EQ(h.a1_off, 0u);
	CHECK_EQ(h.blocks_off, 13u);
	CHECK_EQ(h.tick, 1750u);

	// 5. Negative: 0xa1 appears inside payload bytes while header byte at a1_off is NOT 0xa1 -> MUST NOT match.
	uint8_t pkt_false_a1[sizeof(pkt_seq50)];
	memcpy(pkt_false_a1, pkt_seq50, sizeof(pkt_seq50));
	pkt_false_a1[3] = 0x99u; // not ID_PHYSICS at expected header offset
	pkt_false_a1[4] = 0xa1u; // 0xa1 appears one byte later in payload
	pkt_false_a1[40] = 0xa1u;
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(pkt_false_a1, sizeof(pkt_false_a1), &h), 0);

	// 6. Native HRP remap on seq=64 packet -> out_seq=70 (4B header), peer HRP ref 0x40000083, full 24B pay preserved.
	uint8_t out[256];
	int rlen = hw_rcc_physics_dgram_remap_hrp(pkt_seq64, sizeof(pkt_seq64), 20602u, 0x40000083u, 70u, out, sizeof(out));
	CHECK_EQ(rlen, (int)sizeof(pkt_seq64));
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(out, (size_t)rlen, &h), 1);
	CHECK_EQ(h.a1_off, 4u);
	CHECK_EQ(h.seq, 70u);
	CHECK_EQ(h.tick, 1718u);
	// Verify rewritten HRP id at blocks_off + 4 (cnt) + 1 (peer) = 22..25
	uint32_t rewritten_id = 0u;
	memcpy(&rewritten_id, out + h.blocks_off + 5u, 4u);
	CHECK_EQ(rewritten_id, 0x40000083u);
	// Verify all 24 payload bytes (pos + 15B orientation/velocity) match verbatim.
	CHECK_EQ(memcmp(out + h.blocks_off + 23u, pkt_seq64 + 17u + 23u, 24u), 0);

	// 7. Native HRP remap with out_seq=5 (3B header) from seq=64 input (4B header).
	rlen = hw_rcc_physics_dgram_remap_hrp(pkt_seq64, sizeof(pkt_seq64), 20602u, 0x40000103u, 5u, out, sizeof(out));
	CHECK_EQ(rlen, (int)sizeof(pkt_seq64) - 1);
	CHECK_EQ(hw_rcc_physics_dgram_parse_hdr(out, (size_t)rlen, &h), 1);
	CHECK_EQ(h.a1_off, 3u);
	CHECK_EQ(h.seq, 5u);
	CHECK_EQ(h.tick, 1718u);

	printf("ok physics_dgram_header_and_remap (3B/4B/6B/raw/false-0xa1/remap)\n");
	fflush(stdout);
}

static size_t enc_ref(uint8_t *dst, uint32_t ref) {
	if (ref == 0u) {
		dst[0] = 0u;
		return 1;
	}
	dst[0] = 1u;
	dst[1] = (uint8_t)(ref & 0xffu);
	dst[2] = (uint8_t)((ref >> 8) & 0xffu);
	dst[3] = (uint8_t)((ref >> 16) & 0xffu);
	dst[4] = (uint8_t)((ref >> 24) & 0xffu);
	return 5;
}

static void test_anim_relay_framing(void) {
	const uint32_t src_hum = 20570u; // real crossroads Humanoid ref (0x505a)
	const uint32_t dst_hum = 0x4000008au;
	const uint32_t src_anim = 0x513fu; // real crossroads Animator ref
	const uint32_t dst_anim = 0x40000097u;
	const uint32_t other_hum = 0x4000004au; // another player in a >2-player room
	uint8_t in[256];
	uint8_t out[256];
	size_t p = 0;

	// Case 1: Real Roblox 0.745 wire shapes captured from live TX (task-526):
	// - Entry 1 (sender): 0xdd Humanoid.MoveDirectionInternal (0x0f04) directly 12B (no 0x01 vflag), embedded 0x00
	// bytes
	// - Entry 2 (other player in 4-player room): must be skipped
	// - Entry 3 (sender): 0xdd Humanoid.NetworkHumanoidState (0x0f07) directly 2B (0x00 0x08)
	// - Entry 4 (sender): 0xf6 Animator (0x513f) event 0x011b (283 OnStreamingUpdated2), 12B schema-typed args
	// - Entry 5 (unknown trailing opcode): must STOP cleanly without copying or double-terminating
	in[p++] = 0xba;

	in[p++] = 0xdd;
	p += enc_ref(in + p, src_hum);
	in[p++] = 0x04;
	in[p++] = 0x0f;
	const uint8_t vec1[12] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0xbf};
	memcpy(in + p, vec1, sizeof(vec1));
	p += sizeof(vec1);

	in[p++] = 0xdd;
	p += enc_ref(in + p, other_hum);
	in[p++] = 0x04;
	in[p++] = 0x0f;
	const uint8_t vec_other[12] = {0x00, 0x00, 0x00, 0xbf, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
	memcpy(in + p, vec_other, sizeof(vec_other));
	p += sizeof(vec_other);

	in[p++] = 0xdd;
	p += enc_ref(in + p, src_hum);
	in[p++] = 0x07;
	in[p++] = 0x0f;
	in[p++] = 0x00;
	in[p++] = 0x08;

	in[p++] = 0xf6;
	p += enc_ref(in + p, src_anim);
	in[p++] = 0x1b;
	in[p++] = 0x01;
	const uint8_t ev283_args[12] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20};
	memcpy(in + p, ev283_args, sizeof(ev283_args));
	p += sizeof(ev283_args);

	// Trailing unknown opcode (must NOT be copied and must NOT cause double 0x00 terminator).
	in[p++] = 0x4e;
	in[p++] = 0x33;
	in[p++] = 0x03;
	in[p++] = 0x00;

	int rlen = hw_rcc_build_anim_relay(in, p, src_hum, dst_hum, src_anim, dst_anim, out, sizeof(out));
	// Expected: 0xba(1) + entry1(1+5+2+12=20) + entry3(1+5+2+2=10) + entry4(1+5+2+12=20) + 0x00(1) = 52 bytes.
	CHECK_EQ(rlen, 52);
	CHECK_EQ(out[0], 0xba);
	CHECK_EQ(out[rlen - 1], 0x00);
	CHECK_EQ(out[rlen - 2], 0x20); // last byte of ev283_args, NOT a second 0x00!

	uint8_t exp_hum_ref[5], exp_anim_ref[5];
	CHECK_EQ(enc_ref(exp_hum_ref, dst_hum), 5u);
	CHECK_EQ(enc_ref(exp_anim_ref, dst_anim), 5u);

	CHECK_EQ(out[1], 0xdd);
	CHECK_EQ(memcmp(out + 2, exp_hum_ref, 5), 0);
	CHECK_EQ(memcmp(out + 9, vec1, 12), 0);

	CHECK_EQ(out[21], 0xdd);
	CHECK_EQ(memcmp(out + 22, exp_hum_ref, 5), 0);
	CHECK_EQ(out[29], 0x00);
	CHECK_EQ(out[30], 0x08);

	CHECK_EQ(out[31], 0xf6);
	CHECK_EQ(memcmp(out + 32, exp_anim_ref, 5), 0);
	CHECK_EQ(out[37], 0x1b);
	CHECK_EQ(out[38], 0x01);
	CHECK_EQ(memcmp(out + 39, ev283_args, 12), 0);

	// Case 2: Only OTHER player's entries -> returns 0 (nothing relayed).
	uint8_t only_other[64];
	size_t op = 0;
	only_other[op++] = 0xba;
	only_other[op++] = 0xdd;
	op += enc_ref(only_other + op, other_hum);
	only_other[op++] = 0x04;
	only_other[op++] = 0x0f;
	memcpy(only_other + op, vec_other, 12);
	op += 12;
	only_other[op++] = 0x00;
	CHECK_EQ(hw_rcc_build_anim_relay(only_other, op, src_hum, dst_hum, src_anim, dst_anim, out, sizeof(out)), 0);

	printf("ok anim_relay_framing (exact-len/single-term/direct-0f04-0f07/f6-ev283/multi-peer-filter)\n");
	fflush(stdout);
}

static void test_tool_parent_dd_filter(void) {
	const uint16_t parent_pid = 0x0003u;
	const uint16_t bogus_pid = 0x2851u; // 10321 captured on sword oid 0x50000012 at +533ms
	const uint32_t bp_id = 0x50000001u;
	const uint32_t char_id = 0x50000002u;

	// Case A: genuine Tool.Parent = nil -> unequip (1)
	CHECK_EQ(hw_rcc_tool_dd_classify(1, parent_pid, parent_pid, 0x00u, 0u, bp_id), 1);
	// Case B: unrelated 0x2851 write with val_flag=0x00 -> ignore (0)
	CHECK_EQ(hw_rcc_tool_dd_classify(1, parent_pid, bogus_pid, 0x00u, 0u, bp_id), 0);
	// Case C: genuine Tool.Parent = Backpack -> unequip (1)
	CHECK_EQ(hw_rcc_tool_dd_classify(1, parent_pid, parent_pid, 0x01u, bp_id, bp_id), 1);
	// Case D: genuine Tool.Parent = Character -> equip (2)
	CHECK_EQ(hw_rcc_tool_dd_classify(1, parent_pid, parent_pid, 0x01u, char_id, bp_id), 2);
	// Case E: missing Parent prop id -> ignore unrelated 0x2851 write (0), rely on 0xc6
	CHECK_EQ(hw_rcc_tool_dd_classify(0, 0u, bogus_pid, 0x00u, 0u, bp_id), 0);

	printf("ok tool_parent_dd_filter (genuine-unequip/0x2851-ignored/backpack/equip/no-parent-prop)\n");
	fflush(stdout);
}

static int ps_test_read_varint(const uint8_t *buf, size_t len, size_t *pos, uint32_t *out) {
	uint32_t v = 0;
	unsigned shift = 0;
	while (*pos < len && shift < 35) {
		uint8_t byte = buf[(*pos)++];
		v |= (uint32_t)(byte & 0x7fu) << shift;
		if (!(byte & 0x80u)) {
			*out = v;
			return 0;
		}
		shift += 7;
	}
	return -1;
}

static size_t ps_test_zstd_decompress(uint8_t *dst, size_t dst_cap, const uint8_t *src, size_t src_len) {
	void *dl = hw_sys_dlopen("libzstd.so.1");
	if (!dl) dl = hw_sys_dlopen("libzstd.so");
	if (!dl) return 0;
	size_t (*dec_fn)(void *, size_t, const void *, size_t) = NULL;
	unsigned (*err_fn)(size_t) = NULL;
	void *s1 = hw_sys_dlsym(dl, "ZSTD_decompress");
	void *s2 = hw_sys_dlsym(dl, "ZSTD_isError");
	if (!s1 || !s2) {
		hw_sys_dlclose(dl);
		return 0;
	}
	memcpy(&dec_fn, &s1, sizeof(dec_fn));
	memcpy(&err_fn, &s2, sizeof(err_fn));
	size_t n = dec_fn(dst, dst_cap, src, src_len);
	int is_err = err_fn(n) ? 1 : 0;
	hw_sys_dlclose(dl);
	return is_err ? 0 : n;
}

static int ps_test_find_key_after_prop(const uint8_t *buf, size_t len, uint8_t prop_idx, const uint8_t key[16]) {
	for (size_t i = 0; i + 17 <= len; i++) {
		if (buf[i] == prop_idx && memcmp(buf + i + 1, key, 16) == 0) return 1;
	}
	return 0;
}

static void test_protected_string_case47_and_dict(const char *base_dir) {
	char schema_path[320], place_path[320], err[256] = "";
	snprintf(schema_path, sizeof(schema_path), "%s/ps_schema.json", base_dir);
	snprintf(place_path, sizeof(place_path), "%s/ps_place.rbxlx", base_dir);

	// Script has Source at prop index 0; ModuleScript has LinkedSource at 0 and Source at prop index 1.
	FILE *sf = fopen(schema_path, "wb");
	CHECK(sf != NULL, "open ps_schema.json");
	fputs("{\"classes\":["
	      "{\"id\":0,\"name\":\"Workspace\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":1}]},"
	      "{\"id\":1,\"name\":\"Script\",\"props\":["
	      "{\"name\":\"Source\",\"type\":47,\"id\":6843},"
	      "{\"name\":\"Name\",\"type\":49,\"id\":2}]},"
	      "{\"id\":2,\"name\":\"ModuleScript\",\"props\":["
	      "{\"name\":\"LinkedSource\",\"type\":33,\"id\":5194},"
	      "{\"name\":\"Source\",\"type\":47,\"id\":5195},"
	      "{\"name\":\"Name\",\"type\":49,\"id\":3}]}"
	      "]}\n",
	      sf);
	fclose(sf);

	FILE *pf = fopen(place_path, "wb");
	CHECK(pf != NULL, "open ps_place.rbxlx");
	fputs("<roblox version=\"4\">\n"
	      "  <Item class=\"Workspace\" referent=\"RBX0\">\n"
	      "    <Properties><string name=\"Name\">Workspace</string></Properties>\n"
	      "    <Item class=\"Script\" referent=\"RBX1\">\n"
	      "      <Properties>\n"
	      "        <string name=\"Name\">S1</string>\n"
	      "        <ProtectedString name=\"Source\">print(\"hello script\")</ProtectedString>\n"
	      "      </Properties>\n"
	      "    </Item>\n"
	      "    <Item class=\"ModuleScript\" referent=\"RBX2\">\n"
	      "      <Properties>\n"
	      "        <string name=\"Name\">M1</string>\n"
	      "        <ProtectedString name=\"Source\">return 42</ProtectedString>\n"
	      "      </Properties>\n"
	      "    </Item>\n"
	      "  </Item>\n"
	      "</roblox>\n",
	      pf);
	fclose(pf);

	hw_rcc_schema schema;
	memset(&schema, 0, sizeof(schema));
	CHECK_EQ(hw_rcc_schema_load(schema_path, &schema, err, sizeof(err)), 0);
	hw_rcc_place place;
	memset(&place, 0, sizeof(place));
	CHECK_EQ(hw_rcc_place_load(place_path, &place, err, sizeof(err)), 0);
	hw_rcc_replicator *rep = hw_rcc_replicator_new(&place, &schema);
	CHECK(rep != NULL, "replicator_new");

	hw_rcc_service_ids svc;
	memset(&svc, 0, sizeof(svc));
	svc.class_id[0] = 0;
	svc.id[0] = 100u;
	svc.count = 1;

	// Single-script cap (ps_limit=1): 0xba 0x16 0x01 dictionary must be emitted with exact header and BLAKE2b-128 key.
	hw_buf dict1 = {0}, batch1 = {0};
	size_t n1 = 0;
	CHECK_EQ(hw_rcc_replicator_join_batch_with_scripts(rep, &svc, &dict1, 1, &batch1, &n1), 0);
	CHECK_EQ(n1, 2u);
#ifdef HW_WITH_LUAU_UPSTREAM
	CHECK(hw_buf_avail(&dict1) > 11u, "dict1 len=%zu", hw_buf_avail(&dict1));
	const uint8_t *d1 = hw_buf_head(&dict1);
	CHECK_EQ(d1[0], 0xba);
	CHECK_EQ(d1[1], 0x16);
	CHECK_EQ(d1[2], 0x01);
	uint32_t zlen1 = 0, rlen1 = 0;
	memcpy(&zlen1, d1 + 3, 4);
	memcpy(&rlen1, d1 + 7, 4);
	// 11-byte header (0xba 0x16 0x01 + zlen + rlen) + zstd payload + 1-byte 0x00 message terminator.
	CHECK_EQ((size_t)zlen1 + 12u, hw_buf_avail(&dict1));
	CHECK_EQ(d1[11u + zlen1], 0x00);
	CHECK(rlen1 > 18u, "rlen1=%u", rlen1);

	uint8_t *raw1 = malloc(rlen1);
	CHECK(raw1 != NULL, "malloc raw1");
	CHECK_EQ(ps_test_zstd_decompress(raw1, rlen1, d1 + 11, zlen1), (size_t)rlen1);
	size_t p1 = 0;
	uint8_t key1[16];
	memcpy(key1, raw1 + p1, 16);
	p1 += 16;
	CHECK_EQ(raw1[p1], 0x00);
	p1 += 1;
	uint32_t plen1 = 0;
	CHECK_EQ(ps_test_read_varint(raw1, rlen1, &p1, &plen1), 0);
	CHECK_EQ(p1 + plen1, (size_t)rlen1);
	uint8_t hash1[16];
	hw_blake2b(raw1 + p1, plen1, hash1, 16);
	CHECK_EQ(memcmp(key1, hash1, 16), 0);

	// Verify 0xba 0x16 0x04 batch carries key1 immediately after Script prop index 0.
	const uint8_t *b1 = hw_buf_head(&batch1);
	CHECK_EQ(b1[0], 0xba);
	CHECK_EQ(b1[1], 0x16);
	CHECK_EQ(b1[2], 0x04);
	uint32_t bz1 = 0, br1 = 0;
	memcpy(&bz1, b1 + 3, 4);
	memcpy(&br1, b1 + 7, 4);
	uint8_t *braw1 = malloc(br1);
	CHECK(braw1 != NULL, "malloc braw1");
	CHECK_EQ(ps_test_zstd_decompress(braw1, br1, b1 + 11, bz1), (size_t)br1);
	CHECK(ps_test_find_key_after_prop(braw1, br1, 0, key1), "Script prop 0 must carry key1");
	free(braw1);
	free(raw1);

	// Verify combined wire stream orders 0xba 0x16 0x01 strictly before 0xba 0x16 0x04.
	hw_buf stream = {0};
	CHECK_EQ(hw_buf_append(&stream, hw_buf_head(&dict1), hw_buf_avail(&dict1)), 0);
	CHECK_EQ(hw_buf_append(&stream, hw_buf_head(&batch1), hw_buf_avail(&batch1)), 0);
	const uint8_t *st = hw_buf_head(&stream);
	CHECK_EQ(st[0], 0xba);
	CHECK_EQ(st[1], 0x16);
	CHECK_EQ(st[2], 0x01);
	CHECK_EQ(st[hw_buf_avail(&dict1) + 0], 0xba);
	CHECK_EQ(st[hw_buf_avail(&dict1) + 1], 0x16);
	CHECK_EQ(st[hw_buf_avail(&dict1) + 2], 0x04);
	hw_buf_free(&stream);

	// Unlimited (ps_limit=-1): dictionary grows to hold BOTH Script (prop 0) and ModuleScript (prop 1).
	hw_buf dict_all = {0}, batch_all = {0};
	size_t n_all = 0;
	CHECK_EQ(hw_rcc_replicator_join_batch_with_scripts(rep, &svc, &dict_all, -1, &batch_all, &n_all), 0);
	CHECK_EQ(n_all, 2u);
	const uint8_t *da = hw_buf_head(&dict_all);
	CHECK_EQ(da[0], 0xba);
	CHECK_EQ(da[1], 0x16);
	CHECK_EQ(da[2], 0x01);
	uint32_t zlen_all = 0, rlen_all = 0;
	memcpy(&zlen_all, da + 3, 4);
	memcpy(&rlen_all, da + 7, 4);
	CHECK(rlen_all > rlen1, "dict_all raw (%u) must exceed single-script raw (%u)", rlen_all, rlen1);

	uint8_t *rawa = malloc(rlen_all);
	CHECK(rawa != NULL, "malloc rawa");
	CHECK_EQ(ps_test_zstd_decompress(rawa, rlen_all, da + 11, zlen_all), (size_t)rlen_all);
	size_t pa = 0;
	uint8_t keys_a[2][16];
	int ent_count = 0;
	while (pa < rlen_all && ent_count < 2) {
		memcpy(keys_a[ent_count], rawa + pa, 16);
		pa += 16;
		CHECK_EQ(rawa[pa], 0x00);
		pa += 1;
		uint32_t pl = 0;
		CHECK_EQ(ps_test_read_varint(rawa, rlen_all, &pa, &pl), 0);
		CHECK(pa + pl <= rlen_all, "entry %d overflows raw dict", ent_count);
		uint8_t hh[16];
		hw_blake2b(rawa + pa, pl, hh, 16);
		CHECK_EQ(memcmp(keys_a[ent_count], hh, 16), 0);
		pa += pl;
		ent_count++;
	}
	CHECK_EQ(ent_count, 2);
	CHECK_EQ(pa, (size_t)rlen_all);

	const uint8_t *ba = hw_buf_head(&batch_all);
	uint32_t bza = 0, bra = 0;
	memcpy(&bza, ba + 3, 4);
	memcpy(&bra, ba + 7, 4);
	uint8_t *brawa = malloc(bra);
	CHECK(brawa != NULL, "malloc brawa");
	CHECK_EQ(ps_test_zstd_decompress(brawa, bra, ba + 11, bza), (size_t)bra);
	CHECK(ps_test_find_key_after_prop(brawa, bra, 0, keys_a[0]), "Script prop 0 must carry key[0]");
	CHECK(ps_test_find_key_after_prop(brawa, bra, 1, keys_a[1]), "ModuleScript prop 1 must carry key[1]");
	free(brawa);
	free(rawa);
	hw_buf_free(&dict_all);
	hw_buf_free(&batch_all);
#endif
	hw_buf_free(&dict1);
	hw_buf_free(&batch1);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&place);
	hw_rcc_schema_free(&schema);
	unlink(schema_path);
	unlink(place_path);
	printf("ok protected_string_case47_and_dict (0xba1601/blake2b128/varint/order/Script-idx0/ModuleScript-idx1)\n");
}

static int http_studio_req(const hw_app_module *mod, void *st, const char *method, const char *path, const char *query,
                           const char *body, int with_cookie, char *resp_out, size_t resp_cap) {
	hw_app_header hdrs[1] = {{"Authorization", "Bearer test-session-token"}};
	hw_app_http_req req = {
	    .method = method,
	    .path = path,
	    .query = query,
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	    .headers = with_cookie ? hdrs : NULL,
	    .header_count = with_cookie ? 1u : 0u,
	    .body = body ? (const uint8_t *)body : NULL,
	    .body_len = body ? strlen(body) : 0u,
	};
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	int handled = mod->on_http(st, &req, &resp);
	CHECK_EQ(handled, 1);
	int status = resp.status;
	if (resp_out && resp_cap > 0) {
		size_t n = resp.body_len < resp_cap - 1u ? resp.body_len : resp_cap - 1u;
		if (resp.body && n > 0) memcpy(resp_out, resp.body, n);
		resp_out[n] = '\0';
	}
	hw_app_http_resp_free(&resp);
	return status;
}

static void test_studio_private_access_and_console_clear(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "studio parity test init failed: %s", err);

	// Create a private room as the authenticated owner.
	char create_resp[1024] = "";
	int st_rc = http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                            "{\"place\":\"100002\",\"title\":\"PrivateStudio\",\"isPrivate\":true}", 1, create_resp,
	                            sizeof(create_resp));
	CHECK_EQ(st_rc, 201);
	char room_id[64] = "";
	char access_code[64] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", room_id, sizeof(room_id)), 0);
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "accessCode", access_code, sizeof(access_code)), 0);
	CHECK_EQ(strlen(access_code), 32u);

	char p_pause[128], p_resume[128], p_stats[128], p_respawn[128], p_kick[128], p_console[128], p_cleanup[128],
	    p_exec[128];
	snprintf(p_pause, sizeof(p_pause), "/rcc/rooms/%s/pause", room_id);
	snprintf(p_resume, sizeof(p_resume), "/rcc/rooms/%s/resume", room_id);
	snprintf(p_stats, sizeof(p_stats), "/rcc/rooms/%s/stats", room_id);
	snprintf(p_respawn, sizeof(p_respawn), "/rcc/rooms/%s/respawn", room_id);
	snprintf(p_kick, sizeof(p_kick), "/rcc/rooms/%s/kick", room_id);
	snprintf(p_console, sizeof(p_console), "/rcc/rooms/%s/console", room_id);
	snprintf(p_cleanup, sizeof(p_cleanup), "/rcc/rooms/%s/cleanup", room_id);
	snprintf(p_exec, sizeof(p_exec), "/rcc/rooms/%s/exec", room_id);

	// 1) Unauthenticated caller without accessCode must get 404 on every Studio control route.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_resume, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_stats, NULL, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_respawn, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_kick, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_console, NULL, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_console, NULL, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_exec, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_cleanup, NULL, "{}", 0, NULL, 0), 404);

	// 2) Wrong 32-char accessCode must also get 404.
	const char *bad_q = "accessCode=00000000000000000000000000000000";
	CHECK_EQ(http_studio_req(mod, st, "GET", p_stats, bad_q, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, bad_q, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_console, bad_q, NULL, 0, NULL, 0), 404);

	// 3) Valid accessCode via query or JSON body succeeds for unauthenticated Studio client.
	char good_q[128];
	char body_code[128];
	snprintf(good_q, sizeof(good_q), "accessCode=%s", access_code);
	snprintf(body_code, sizeof(body_code), "{\"accessCode\":\"%s\"}", access_code);

	char buf[2048] = "";
	CHECK_EQ(http_studio_req(mod, st, "GET", p_stats, good_q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, NULL, body_code, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"paused\":true") != NULL, "expected paused:true, got %s", buf);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_resume, good_q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"paused\":false") != NULL, "expected paused:false, got %s", buf);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_respawn, NULL, body_code, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_kick, NULL, body_code, 0, buf, sizeof(buf)), 400);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_exec, NULL, body_code, 0, buf, sizeof(buf)), 400);

	// 4) Authenticated owner without accessCode also succeeds.
	CHECK_EQ(http_studio_req(mod, st, "GET", p_console, NULL, NULL, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "server paused") != NULL, "expected paused log line, got %s", buf);

	// 5) Console since=UINT64_MAX must NOT overflow to start=0 and dump all lines.
	char q_max[192];
	snprintf(q_max, sizeof(q_max), "accessCode=%s&since=18446744073709551615", access_code);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_console, q_max, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"lines\":[]") != NULL, "UINT64_MAX since must return empty lines, got %s", buf);

	// 6) DELETE /console clears ring lines while preserving nextSeq cursor for incremental pollers.
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_console, good_q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"cleared\":true") != NULL, "expected cleared:true, got %s", buf);
	const char *ns_p = strstr(buf, "\"nextSeq\":");
	CHECK(ns_p != NULL, "expected nextSeq in clear response: %s", buf);
	unsigned long long seq_before = strtoull(ns_p + 10, NULL, 10);
	CHECK(seq_before >= 2ULL, "expected nextSeq >= 2, got %llu", seq_before);

	CHECK_EQ(http_studio_req(mod, st, "GET", p_console, good_q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"lines\":[]") != NULL, "cleared console must return empty lines, got %s", buf);

	// Push one new line and verify ?since=<seq_before> returns only the new line.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, good_q, NULL, 0, NULL, 0), 200);
	char q_since[192];
	snprintf(q_since, sizeof(q_since), "accessCode=%s&since=%llu", access_code, seq_before);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_console, q_since, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "server paused") != NULL, "expected new paused line after clear, got %s", buf);
	CHECK(strstr(buf, "room ") == NULL, "old pre-clear room created line must not reappear: %s", buf);

	// 7) Cleanup with valid accessCode succeeds 200.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_cleanup, NULL, body_code, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"ok\":true") != NULL, "expected cleanup ok, got %s", buf);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok studio_private_access_and_console_clear (9 routes gated, UINT64_MAX since safe, DELETE /console)\n");
	fflush(stdout);
}

static uint32_t extract_json_u32(const char *buf, const char *key) {
	char needle[64];
	snprintf(needle, sizeof(needle), "\"%s\":", key);
	const char *p = strstr(buf, needle);
	CHECK(p != NULL, "missing key %s in %s", key, buf);
	return (uint32_t)strtoul(p + strlen(needle), NULL, 10);
}

static void test_studio_step_and_datamodel(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "studio step/datamodel init failed: %s", err);

	// Create a private room (owner) and a public room.
	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PrivateStep\",\"isPrivate\":true}", 1, create_resp,
	                         sizeof(create_resp)),
	         201);
	char priv_id[64] = "";
	char access_code[64] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", priv_id, sizeof(priv_id)), 0);
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "accessCode", access_code, sizeof(access_code)), 0);
	CHECK_EQ(strlen(access_code), 32u);

	char pub_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PublicDM\",\"isPrivate\":false}", 1, pub_resp,
	                         sizeof(pub_resp)),
	         201);
	char pub_id[64] = "";
	CHECK_EQ(extract_json_str(pub_resp, strlen(pub_resp), "id", pub_id, sizeof(pub_id)), 0);

	char p_pause[128], p_resume[128], p_step[128], p_dm[128], pub_dm[128];
	snprintf(p_pause, sizeof(p_pause), "/rcc/rooms/%s/pause", priv_id);
	snprintf(p_resume, sizeof(p_resume), "/rcc/rooms/%s/resume", priv_id);
	snprintf(p_step, sizeof(p_step), "/rcc/rooms/%s/step", priv_id);
	snprintf(p_dm, sizeof(p_dm), "/rcc/rooms/%s/datamodel", priv_id);
	snprintf(pub_dm, sizeof(pub_dm), "/rcc/rooms/%s/datamodel", pub_id);

	char good_q[128];
	snprintf(good_q, sizeof(good_q), "accessCode=%s", access_code);
	const char *bad_q = "accessCode=00000000000000000000000000000000";

	char buf[4096] = "";
	// 1) Method enforcement.
	CHECK_EQ(http_studio_req(mod, st, "GET", p_step, good_q, NULL, 0, NULL, 0), 405);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_dm, good_q, "{}", 0, NULL, 0), 405);

	// 2) Private-room 404 gate without accessCode or with wrong accessCode.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, bad_q, "{}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, NULL, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, bad_q, NULL, 0, NULL, 0), 404);

	// 3) Reject stepping a running (unpaused) room with 409.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, good_q, "{}", 0, buf, sizeof(buf)), 409);
	CHECK(strstr(buf, "room is not paused") != NULL, "expected room is not paused, got %s", buf);

	// 4) Pause room and test default step (1), multi-step (5), query step (3), and clamping (999 -> 60, 0 -> 1).
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, good_q, NULL, 0, buf, sizeof(buf)), 200);
	uint32_t t0 = extract_json_u32(buf, "tick");

	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, good_q, "{}", 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 1u);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 1u);
	CHECK(strstr(buf, "\"paused\":true") != NULL, "expected paused:true, got %s", buf);

	char body_5[160];
	snprintf(body_5, sizeof(body_5), "{\"accessCode\":\"%s\",\"steps\":5}", access_code);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, body_5, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 5u);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 6u);

	char q_3[160];
	snprintf(q_3, sizeof(q_3), "accessCode=%s&steps=3", access_code);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, q_3, NULL, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 3u);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 9u);

	char body_clamp[160];
	snprintf(body_clamp, sizeof(body_clamp), "{\"accessCode\":\"%s\",\"steps\":999}", access_code);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, body_clamp, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 60u);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 69u);

	char body_zero[160];
	snprintf(body_zero, sizeof(body_zero), "{\"accessCode\":\"%s\",\"steps\":0}", access_code);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, body_zero, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 1u);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 70u);

	// 5) GET /datamodel on private room succeeds with valid accessCode and with authenticated owner.
	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, good_q, NULL, 0, buf, sizeof(buf)), 200);
	char expect_rid[96];
	snprintf(expect_rid, sizeof(expect_rid), "\"roomId\":\"%s\"", priv_id);
	CHECK(strstr(buf, expect_rid) != NULL, "expected %s in datamodel: %s", expect_rid, buf);
	CHECK(strstr(buf, "\"services\":[") != NULL, "expected services in datamodel: %s", buf);
	CHECK(strstr(buf, "\"players\":[") != NULL, "expected players in datamodel: %s", buf);
	CHECK(strstr(buf, "\"dynParts\":[") != NULL, "expected dynParts in datamodel: %s", buf);
	CHECK_EQ(extract_json_u32(buf, "tick"), t0 + 70u);

	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, NULL, NULL, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, expect_rid) != NULL, "expected %s for owner datamodel: %s", expect_rid, buf);

	// 6) GET /datamodel on public room succeeds without accessCode or auth.
	CHECK_EQ(http_studio_req(mod, st, "GET", pub_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	snprintf(expect_rid, sizeof(expect_rid), "\"roomId\":\"%s\"", pub_id);
	CHECK(strstr(buf, expect_rid) != NULL, "expected %s in public datamodel: %s", expect_rid, buf);
	CHECK(strstr(buf, "\"services\":[") != NULL, "expected services in public datamodel: %s", buf);
	CHECK(strstr(buf, "\"players\":[") != NULL, "expected players in public datamodel: %s", buf);

	// 7) Resuming the room rejects step with 409 again.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_resume, good_q, NULL, 0, NULL, 0), 200);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, good_q, "{}", 0, NULL, 0), 409);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok studio_step_and_datamodel (step 1/5/3/clamp-60/clamp-1/409, datamodel public+private)\n");
	fflush(stdout);
}

static void test_studio_instances_crud(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "studio instances crud init failed: %s", err);

	// Create public and private rooms.
	char pub_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PublicInst\",\"isPrivate\":false}", 1, pub_resp,
	                         sizeof(pub_resp)),
	         201);
	char pub_id[64] = "";
	CHECK_EQ(extract_json_str(pub_resp, strlen(pub_resp), "id", pub_id, sizeof(pub_id)), 0);

	char priv_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PrivateInst\",\"isPrivate\":true}", 1, priv_resp,
	                         sizeof(priv_resp)),
	         201);
	char priv_id[64] = "";
	char access_code[64] = "";
	CHECK_EQ(extract_json_str(priv_resp, strlen(priv_resp), "id", priv_id, sizeof(priv_id)), 0);
	CHECK_EQ(extract_json_str(priv_resp, strlen(priv_resp), "accessCode", access_code, sizeof(access_code)), 0);
	CHECK_EQ(strlen(access_code), 32u);

	char pub_inst[128], pub_dm[128], priv_inst[128], priv_dm[128];
	snprintf(pub_inst, sizeof(pub_inst), "/rcc/rooms/%s/instances", pub_id);
	snprintf(pub_dm, sizeof(pub_dm), "/rcc/rooms/%s/datamodel", pub_id);
	snprintf(priv_inst, sizeof(priv_inst), "/rcc/rooms/%s/instances", priv_id);
	snprintf(priv_dm, sizeof(priv_dm), "/rcc/rooms/%s/datamodel", priv_id);

	char buf[4096] = "";
	// 1) Method and parameter validation.
	CHECK_EQ(http_studio_req(mod, st, "GET", pub_inst, NULL, NULL, 0, NULL, 0), 405);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", pub_inst, NULL, NULL, 0, NULL, 0), 400);
	char bad_inst_path[160];
	snprintf(bad_inst_path, sizeof(bad_inst_path), "%s/notanumber", pub_inst);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", bad_inst_path, NULL, NULL, 0, NULL, 0), 400);
	CHECK_EQ(http_studio_req(mod, st, "POST", bad_inst_path, NULL, "{}", 0, NULL, 0), 405);

	// 2) Create a live dynamic part via POST /instances and verify in GET /datamodel.
	CHECK_EQ(http_studio_req(mod, st, "POST", pub_inst, NULL,
	                         "{\"name\":\"StudioBox\",\"x\":12.5,\"y\":6.0,\"z\":-3.25,"
	                         "\"sx\":8.0,\"sy\":2.5,\"sz\":4.0,\"r\":255,\"g\":64,\"b\":32,"
	                         "\"anchored\":true,\"canCollide\":false}",
	                         0, buf, sizeof(buf)),
	         201);
	CHECK(strstr(buf, "\"ok\":true") != NULL, "expected ok:true: %s", buf);
	CHECK(strstr(buf, "\"part\":{") != NULL, "expected part object: %s", buf);
	CHECK(strstr(buf, "\"name\":\"StudioBox\"") != NULL, "expected name StudioBox: %s", buf);
	CHECK(strstr(buf, "\"pos\":[12.500,6.000,-3.250]") != NULL, "expected pos: %s", buf);
	CHECK(strstr(buf, "\"size\":[8.000,2.500,4.000]") != NULL, "expected size: %s", buf);
	CHECK(strstr(buf, "\"rgb\":[255,64,32]") != NULL, "expected rgb: %s", buf);
	CHECK(strstr(buf, "\"anchored\":true") != NULL, "expected anchored:true: %s", buf);
	CHECK(strstr(buf, "\"canCollide\":false") != NULL, "expected canCollide:false: %s", buf);
	uint32_t part_id = extract_json_u32(buf, "id");
	CHECK(part_id != 0u, "expected nonzero part_id");

	CHECK_EQ(http_studio_req(mod, st, "GET", pub_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	char expect_id[64];
	snprintf(expect_id, sizeof(expect_id), "\"id\":%u", part_id);
	CHECK(strstr(buf, expect_id) != NULL, "expected %s in datamodel: %s", expect_id, buf);
	CHECK(strstr(buf, "\"name\":\"StudioBox\"") != NULL, "expected StudioBox in datamodel: %s", buf);
	CHECK(strstr(buf, "\"pos\":[12.500,6.000,-3.250]") != NULL, "expected pos in datamodel: %s", buf);
	CHECK(strstr(buf, "\"size\":[8.000,2.500,4.000]") != NULL, "expected size in datamodel: %s", buf);

	// 3) Update position/size/name via second POST /instances with id.
	char upd_body[256];
	snprintf(upd_body, sizeof(upd_body),
	         "{\"id\":%u,\"name\":\"MovedBox\",\"x\":20.0,\"y\":10.5,\"z\":5.0,"
	         "\"sx\":6.0,\"sy\":3.0,\"sz\":2.0,\"canCollide\":true}",
	         part_id);
	CHECK_EQ(http_studio_req(mod, st, "POST", pub_inst, NULL, upd_body, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"name\":\"MovedBox\"") != NULL, "expected updated name: %s", buf);
	CHECK(strstr(buf, "\"pos\":[20.000,10.500,5.000]") != NULL, "expected updated pos: %s", buf);
	CHECK(strstr(buf, "\"size\":[6.000,3.000,2.000]") != NULL, "expected updated size: %s", buf);
	CHECK(strstr(buf, "\"rgb\":[255,64,32]") != NULL, "expected preserved rgb: %s", buf);
	CHECK(strstr(buf, "\"canCollide\":true") != NULL, "expected updated canCollide: %s", buf);

	CHECK_EQ(http_studio_req(mod, st, "GET", pub_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"name\":\"MovedBox\"") != NULL, "expected MovedBox in datamodel: %s", buf);
	CHECK(strstr(buf, "\"StudioBox\"") == NULL, "old name must not remain in datamodel: %s", buf);
	CHECK(strstr(buf, "\"pos\":[20.000,10.500,5.000]") != NULL, "expected updated pos in datamodel: %s", buf);
	CHECK(strstr(buf, "\"size\":[6.000,3.000,2.000]") != NULL, "expected updated size in datamodel: %s", buf);

	// Unknown update id returns 404.
	CHECK_EQ(http_studio_req(mod, st, "POST", pub_inst, NULL, "{\"id\":999999,\"name\":\"Ghost\"}", 0, NULL, 0), 404);

	// 4) DELETE /instances/<partId> removes it cleanly; subsequent DELETE returns 404.
	char del_path[160];
	snprintf(del_path, sizeof(del_path), "%s/%u", pub_inst, part_id);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", del_path, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"ok\":true") != NULL, "expected ok:true on delete: %s", buf);
	CHECK_EQ(extract_json_u32(buf, "deletedId"), part_id);

	CHECK_EQ(http_studio_req(mod, st, "GET", pub_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"dynParts\":[]") != NULL, "expected empty dynParts after delete: %s", buf);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", del_path, NULL, NULL, 0, NULL, 0), 404);

	// 5) DELETE /instances?id=<partId> query form also works.
	CHECK_EQ(http_studio_req(mod, st, "POST", pub_inst, NULL, "{\"name\":\"QueryDelPart\"}", 0, buf, sizeof(buf)), 201);
	uint32_t part_id2 = extract_json_u32(buf, "id");
	char q_del[64];
	snprintf(q_del, sizeof(q_del), "id=%u", part_id2);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", pub_inst, q_del, NULL, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "deletedId"), part_id2);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", pub_inst, q_del, NULL, 0, NULL, 0), 404);

	// 6) Private-room 404 gating on POST and DELETE without accessCode, and success with accessCode / owner session.
	char good_q[128];
	snprintf(good_q, sizeof(good_q), "accessCode=%s", access_code);
	const char *bad_q = "accessCode=00000000000000000000000000000000";

	CHECK_EQ(http_studio_req(mod, st, "POST", priv_inst, NULL, "{\"name\":\"Blocked\"}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", priv_inst, bad_q, "{\"name\":\"Blocked\"}", 0, NULL, 0), 404);

	char priv_create_body[256];
	snprintf(priv_create_body, sizeof(priv_create_body),
	         "{\"accessCode\":\"%s\",\"name\":\"SecretPart\",\"x\":1.0,\"y\":2.0,\"z\":3.0}", access_code);
	CHECK_EQ(http_studio_req(mod, st, "POST", priv_inst, NULL, priv_create_body, 0, buf, sizeof(buf)), 201);
	uint32_t priv_part_id = extract_json_u32(buf, "id");

	// Unauthenticated update/delete without accessCode -> 404.
	char priv_upd[160];
	snprintf(priv_upd, sizeof(priv_upd), "{\"id\":%u,\"name\":\"OwnerUpdated\",\"x\":9.0}", priv_part_id);
	CHECK_EQ(http_studio_req(mod, st, "POST", priv_inst, NULL, priv_upd, 0, NULL, 0), 404);

	// Authenticated owner session succeeds without accessCode.
	CHECK_EQ(http_studio_req(mod, st, "POST", priv_inst, NULL, priv_upd, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"name\":\"OwnerUpdated\"") != NULL, "expected owner update: %s", buf);

	char priv_del_path[160];
	snprintf(priv_del_path, sizeof(priv_del_path), "%s/%u", priv_inst, priv_part_id);
	char priv_del_q[128];
	snprintf(priv_del_q, sizeof(priv_del_q), "id=%u", priv_part_id);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", priv_del_path, NULL, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", priv_del_path, bad_q, NULL, 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", priv_inst, priv_del_q, NULL, 0, NULL, 0), 404);

	// Cross-origin mutating requests are rejected with 403.
	{
		hw_app_header evil_hdrs[1] = {{"Origin", "https://evil.example"}};
		hw_app_http_req ereq = {
		    .method = "POST",
		    .path = pub_inst,
		    .host = "localhost",
		    .client_ip = "127.0.0.1",
		    .headers = evil_hdrs,
		    .header_count = 1u,
		    .body = (const uint8_t *)"{\"name\":\"Evil\"}",
		    .body_len = 15u,
		};
		hw_app_http_resp eresp;
		hw_app_http_resp_init(&eresp);
		CHECK_EQ(mod->on_http(st, &ereq, &eresp), 1);
		CHECK_EQ(eresp.status, 403);
		hw_app_http_resp_free(&eresp);

		ereq.method = "DELETE";
		ereq.path = priv_del_path;
		ereq.body = NULL;
		ereq.body_len = 0;
		hw_app_http_resp_init(&eresp);
		CHECK_EQ(mod->on_http(st, &ereq, &eresp), 1);
		CHECK_EQ(eresp.status, 403);
		hw_app_http_resp_free(&eresp);
	}

	// Valid accessCode DELETE succeeds 200; subsequent owner DELETE returns 404.
	CHECK_EQ(http_studio_req(mod, st, "DELETE", priv_del_path, good_q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK_EQ(extract_json_u32(buf, "deletedId"), priv_part_id);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", priv_del_path, NULL, NULL, 1, NULL, 0), 404);

	CHECK_EQ(http_studio_req(mod, st, "GET", priv_dm, NULL, NULL, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"dynParts\":[]") != NULL, "expected empty private dynParts: %s", buf);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok studio_instances_crud (POST create/update, DELETE path+query, datamodel sync, private 404, "
	       "origin 403)\n");
	fflush(stdout);
}

int main(void) {
	char base_dir[256];
	char places_dir[320];
	char data_dir[320];
	char path[384];
	snprintf(base_dir, sizeof(base_dir), "/tmp/hw_rcc_faststart_%ld", (long)getpid());
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/data", base_dir);
	int mrc = mkdir(base_dir, 0700);
	CHECK_EQ(mrc, 0);
	mrc = mkdir(places_dir, 0700);
	CHECK_EQ(mrc, 0);
	mrc = mkdir(data_dir, 0700);
	CHECK_EQ(mrc, 0);

	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	write_test_schema(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	// 100001.rbxlx: 1,500 Parts + 20 Scripts (~620 KiB XML) for realistic cold-vs-warm benchmark.
	snprintf(path, sizeof(path), "%s/100001.rbxlx", places_dir);
	write_test_place_xml(path, 1500, 20);
	snprintf(path, sizeof(path), "%s/100002.rbxlx", places_dir);
	write_test_place_xml(path, 10, 2);
	snprintf(path, sizeof(path), "%s/100003.rbxlx", places_dir);
	write_test_place_xml(path, 10, 2);
	snprintf(path, sizeof(path), "%s/100004.rbxlx", places_dir);
	write_test_place_xml(path, 10, 2);

	test_cold_vs_warm_and_async_presence(base_dir);
	test_lru_eviction_and_invalidation(base_dir);
	test_concurrent_creates(base_dir);
	test_checkpoint_restore_and_resume(base_dir);
	test_two_peer_join_and_disconnect(base_dir);
	test_cframe_quat_roundtrip();
	test_physics_dgram_header_and_remap();
	test_anim_relay_framing();
	test_tool_parent_dd_filter();
	test_protected_string_case47_and_dict(base_dir);
	test_studio_private_access_and_console_clear(base_dir);
	test_studio_step_and_datamodel(base_dir);
	test_studio_instances_crud(base_dir);

	// Cleanup temporary fixture directory.
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/100001.rbxlx", places_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/100002.rbxlx", places_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/100003.rbxlx", places_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/100004.rbxlx", places_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(places_dir);
	rmdir(data_dir);
	rmdir(base_dir);

	printf("ALL RCC FASTSTART TESTS PASSED\n");
	return 0;
}
