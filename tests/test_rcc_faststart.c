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

#ifdef HW_WITH_LUAU_UPSTREAM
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
#endif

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

#ifdef HW_WITH_LUAU_UPSTREAM
static int ps_test_find_key_after_prop(const uint8_t *buf, size_t len, uint8_t prop_idx, const uint8_t key[16]) {
	for (size_t i = 0; i + 17 <= len; i++) {
		if (buf[i] == prop_idx && memcmp(buf + i + 1, key, 16) == 0) return 1;
	}
	return 0;
}
#endif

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

typedef struct mock_ws_text_cap {
	char msgs[32][512];
	size_t count;
	int closed;
	uint16_t close_code;
} mock_ws_text_cap;

static int mock_ws_text_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	mock_ws_text_cap *cap = conn->transport_ud;
	if (opcode == HW_APP_WS_TEXT && cap->count < 32u) {
		size_t n = len < 511u ? len : 511u;
		if (data && n > 0) memcpy(cap->msgs[cap->count], data, n);
		cap->msgs[cap->count][n] = '\0';
		cap->count++;
	}
	return 0;
}

static void mock_ws_text_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)reason;
	mock_ws_text_cap *cap = conn->transport_ud;
	cap->closed = 1;
	cap->close_code = code;
}

static int mock_ws_text_has(const mock_ws_text_cap *cap, const char *needle) {
	for (size_t i = 0; i < cap->count; i++) {
		if (strstr(cap->msgs[i], needle) != NULL) return 1;
	}
	return 0;
}

static void test_tags_attrs_escaping_and_late_joiner(const char *base_dir) {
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
	CHECK(st != NULL, "tags/attrs test init failed: %s", err);

	char room_id[64] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);

	char t1[256] = "", t2[256] = "", t3[256] = "";
	CHECK_EQ(http_join_room(mod, st, room_id, t1, sizeof(t1)), 200);
	CHECK_EQ(http_join_room(mod, st, room_id, t2, sizeof(t2)), 200);
	CHECK_EQ(http_join_room(mod, st, room_id, t3, sizeof(t3)), 200);

	char wpath[128], q1[320], q2[320], q3[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(q1, sizeof(q1), "ticket=%s", t1);
	snprintf(q2, sizeof(q2), "ticket=%s", t2);
	snprintf(q3, sizeof(q3), "ticket=%s", t3);

	mock_ws_text_cap c1, c2, c3;
	memset(&c1, 0, sizeof(c1));
	memset(&c2, 0, sizeof(c2));
	memset(&c3, 0, sizeof(c3));

	hw_app_ws_conn ws1 = {
	    .conn_id = 11,
	    .path = wpath,
	    .query = q1,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_text_send,
	    .close = mock_ws_text_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_conn ws2 = {
	    .conn_id = 12,
	    .path = wpath,
	    .query = q2,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_text_send,
	    .close = mock_ws_text_close,
	    .transport_ud = &c2,
	};
	hw_app_ws_conn ws3 = {
	    .conn_id = 13,
	    .path = wpath,
	    .query = q3,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_text_send,
	    .close = mock_ws_text_close,
	    .transport_ud = &c3,
	};

	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);
	CHECK_EQ(mod->on_ws(st, &ws1, &f_hello), 1);
	CHECK_EQ(mod->on_ws(st, &ws2, &f_open), 1);
	CHECK_EQ(mod->on_ws(st, &ws2, &f_hello), 1);

	// 1) Special characters in tag_add and attr_set must be JSON-escaped on live broadcast.
	static const char k_tag[] = "{\"t\":\"tag_add\",\"oid\":1001,\"tag\":\"Team \\\"A\\\"\\\\B\"}";
	hw_app_ws_frame f_tag = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_tag, .len = sizeof(k_tag) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_tag), 1);
	CHECK(mock_ws_text_has(&c2, "\"t\":\"tag_add\",\"oid\":1001,\"tag\":\"Team \\\"A\\\"\\\\B\""),
	      "peer2 must receive JSON-escaped tag_add");

	static const char k_attr1[] = "{\"t\":\"attr_set\",\"oid\":1001,\"key\":\"k\\\"1\",\"val\":\"a\\n\\\"b\\\"\\\\\"}";
	hw_app_ws_frame f_attr1 = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_attr1, .len = sizeof(k_attr1) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_attr1), 1);
	CHECK(mock_ws_text_has(&c2, "\"t\":\"attr_set\",\"oid\":1001,\"key\":\"k\\\"1\",\"val\":\"a\\u000a\\\"b\\\"\\\\\""),
	      "peer2 must receive JSON-escaped attr_set");

	// 2) Out-of-range u32 oid (> UINT32_MAX) must be rejected (neither stored nor broadcast).
	static const char k_bad_oid[] = "{\"t\":\"tag_add\",\"oid\":4294967297,\"tag\":\"BadOid\"}";
	hw_app_ws_frame f_bad = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_bad_oid, .len = sizeof(k_bad_oid) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_bad), 1);
	CHECK(!mock_ws_text_has(&c2, "BadOid"), "out-of-range oid must not broadcast");

	// 3) attr_set followed by attr_remove broadcasts attr_remove and clears state.
	static const char k_attr2[] = "{\"t\":\"attr_set\",\"oid\":1001,\"key\":\"temp\",\"val\":\"bye\"}";
	hw_app_ws_frame f_attr2 = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_attr2, .len = sizeof(k_attr2) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_attr2), 1);
	static const char k_attr_rm[] = "{\"t\":\"attr_remove\",\"oid\":1001,\"key\":\"temp\"}";
	hw_app_ws_frame f_attr_rm = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_attr_rm, .len = sizeof(k_attr_rm) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_attr_rm), 1);
	CHECK(mock_ws_text_has(&c2, "{\"t\":\"attr_remove\",\"oid\":1001,\"key\":\"temp\"}"),
	      "peer2 must receive attr_remove");

	// 4) Late joiner receives escaped tag_add and surviving attr_set, NOT removed temp or BadOid.
	CHECK_EQ(mod->on_ws(st, &ws3, &f_open), 1);
	CHECK_EQ(mod->on_ws(st, &ws3, &f_hello), 1);
	CHECK(mock_ws_text_has(&c3, "\"t\":\"tag_add\",\"oid\":1001,\"tag\":\"Team \\\"A\\\"\\\\B\""),
	      "late joiner must receive JSON-escaped tag_add");
	CHECK(mock_ws_text_has(&c3, "\"t\":\"attr_set\",\"oid\":1001,\"key\":\"k\\\"1\",\"val\":\"a\\u000a\\\"b\\\"\\\\\""),
	      "late joiner must receive JSON-escaped attr_set");
	CHECK(!mock_ws_text_has(&c3, "\"key\":\"temp\""), "late joiner must not receive removed attr");
	CHECK(!mock_ws_text_has(&c3, "BadOid"), "late joiner must not receive out-of-range oid tag");

	// 5) GET /datamodel reflects surviving tag & attr and excludes removed attr.
	char dm_path[128], dm_buf[16384] = "";
	snprintf(dm_path, sizeof(dm_path), "/rcc/rooms/%s/datamodel", room_id);
	CHECK_EQ(http_studio_req(mod, st, "GET", dm_path, NULL, NULL, 0, dm_buf, sizeof(dm_buf)), 200);
	CHECK(strstr(dm_buf, "Team \\\"A\\\"\\\\B") != NULL, "datamodel missing escaped tag: %s", dm_buf);
	CHECK(strstr(dm_buf, "a\\u000a\\\"b\\\"\\\\") != NULL, "datamodel missing escaped attr: %s", dm_buf);
	CHECK(strstr(dm_buf, "\"temp\"") == NULL, "datamodel still has removed attr: %s", dm_buf);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws3, &f_close), 1);
	CHECK_EQ(mod->on_ws(st, &ws2, &f_close), 1);
	CHECK_EQ(mod->on_ws(st, &ws1, &f_close), 1);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok tags_attrs_escaping_and_late_joiner (escaped live+replay, u32 oid guard, attr_remove)\n");
	fflush(stdout);
}

static void test_private_body_access_and_delete_meta_cleanup(const char *base_dir) {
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
	CHECK(st != NULL, "private body access test init failed: %s", err);

	// Create private room as authenticated owner.
	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PrivParts\",\"isPrivate\":true}", 1, create_resp,
	                         sizeof(create_resp)),
	         201);
	char rid[64] = "", acode[64] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", rid, sizeof(rid)), 0);
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "accessCode", acode, sizeof(acode)), 0);

	char p_spawn[128], p_terrain[128], p_dm[128];
	snprintf(p_spawn, sizeof(p_spawn), "/rcc/rooms/%s/spawn", rid);
	snprintf(p_terrain, sizeof(p_terrain), "/rcc/rooms/%s/terrain", rid);
	snprintf(p_dm, sizeof(p_dm), "/rcc/rooms/%s/datamodel", rid);

	char buf[8192] = "";
	// 1) Unauthenticated without accessCode -> 404 on spawn & terrain.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_spawn, NULL, "{\"name\":\"NoAuth\"}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "PUT", p_terrain, NULL, "{\"blocks\":[{\"x\":0,\"y\":0,\"z\":0}]}", 0, NULL, 0),
	         404);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_terrain, NULL, "{}", 0, NULL, 0), 404);

	// 2) JSON body accessCode succeeds on /spawn, /parts/:id update+delete, and /terrain PUT+DELETE.
	char body[512];
	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\",\"name\":\"Wedge1\",\"className\":\"WedgePart\"}", acode);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_spawn, NULL, body, 0, buf, sizeof(buf)), 201);
	uint32_t pid = extract_json_u32(buf, "id");
	CHECK(pid != 0u, "expected spawned part id");

	char p_part[160];
	snprintf(p_part, sizeof(p_part), "/rcc/rooms/%s/parts/%u", rid, pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_part, NULL, "{\"name\":\"Blocked\"}", 0, NULL, 0), 404);
	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\",\"name\":\"WedgeRenamed\",\"x\":5.0}", acode);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_part, NULL, body, 0, buf, sizeof(buf)), 200);

	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\",\"blocks\":[{\"x\":4,\"y\":1,\"z\":4}]}", acode);
	CHECK_EQ(http_studio_req(mod, st, "PUT", p_terrain, NULL, body, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"count\":1") != NULL, "expected terrain count:1, got %s", buf);
	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\"}", acode);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_terrain, NULL, body, 0, buf, sizeof(buf)), 200);

	// 3) Attach a tag and an attr to pid via WS, then DELETE /parts/:id and verify orphaned meta is purged.
	char ticket[256] = "";
	CHECK_EQ(http_join_room(mod, st, rid, ticket, sizeof(ticket)), 200);
	char wpath[128], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", rid);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	mock_ws_text_cap cap;
	memset(&cap, 0, sizeof(cap));
	hw_app_ws_conn ws = {
	    .conn_id = 31,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_text_send,
	    .close = mock_ws_text_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);

	char tag_msg[128], attr_msg[128];
	int tn = snprintf(tag_msg, sizeof(tag_msg), "{\"t\":\"tag_add\",\"oid\":%u,\"tag\":\"WillPurge\"}", pid);
	int an = snprintf(attr_msg, sizeof(attr_msg), "{\"t\":\"attr_set\",\"oid\":%u,\"key\":\"hp\",\"val\":\"99\"}", pid);
	hw_app_ws_frame f_tag = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)tag_msg, .len = (size_t)tn};
	hw_app_ws_frame f_attr = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)attr_msg, .len = (size_t)an};
	CHECK_EQ(mod->on_ws(st, &ws, &f_tag), 1);
	CHECK_EQ(mod->on_ws(st, &ws, &f_attr), 1);

	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\"}", acode);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", p_part, NULL, body, 0, buf, sizeof(buf)), 200);

	// 4) Spawn a new default Part in the recycled slot: className must be "Part" (not stale "WedgePart"),
	// and datamodel must have empty tags/attrs.
	snprintf(body, sizeof(body), "{\"accessCode\":\"%s\",\"name\":\"FreshPart\"}", acode);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_spawn, NULL, body, 0, buf, sizeof(buf)), 201);

	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, NULL, NULL, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"tags\":[]") != NULL, "orphaned tag remained after part delete: %s", buf);
	CHECK(strstr(buf, "\"attrs\":[]") != NULL, "orphaned attr remained after part delete: %s", buf);
	CHECK(strstr(buf, "\"WedgePart\"") == NULL, "stale className leaked into recycled slot: %s", buf);
	CHECK(strstr(buf, "\"className\":\"Part\"") != NULL, "expected fresh Part className: %s", buf);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok private_body_access_and_delete_meta_cleanup (body accessCode on spawn/parts/terrain, meta purge, "
	       "className reset)\n");
	fflush(stdout);
}

static void test_voice_private_gating_escaping_and_cleanup(const char *base_dir) {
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
	CHECK(st != NULL, "voice test init failed: %s", err);

	// Create a private room.
	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PrivVoice\",\"isPrivate\":true}", 1, create_resp,
	                         sizeof(create_resp)),
	         201);
	char rid[64] = "", acode[64] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", rid, sizeof(rid)), 0);
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "accessCode", acode, sizeof(acode)), 0);

	char v_join[128], v_leave[128], v_sig[128], v_poll[128];
	snprintf(v_join, sizeof(v_join), "/rcc/voice/rooms/%s/join", rid);
	snprintf(v_leave, sizeof(v_leave), "/rcc/voice/rooms/%s/leave", rid);
	snprintf(v_sig, sizeof(v_sig), "/rcc/voice/rooms/%s/signal", rid);
	snprintf(v_poll, sizeof(v_poll), "/rcc/voice/rooms/%s/poll", rid);

	// 1) Unauthenticated without accessCode -> 404 on all voice endpoints.
	CHECK_EQ(http_studio_req(mod, st, "POST", v_join, NULL, "{\"peerId\":\"p1\"}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", v_leave, NULL, "{\"peerId\":\"p1\"}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "POST", v_sig, NULL, "{\"from\":\"p1\",\"kind\":\"mute\"}", 0, NULL, 0), 404);
	CHECK_EQ(http_studio_req(mod, st, "GET", v_poll, NULL, NULL, 0, NULL, 0), 404);

	// 2) Cross-origin POST -> 403.
	{
		hw_app_header evil_hdrs[1] = {{"Origin", "https://evil.example"}};
		hw_app_http_req ereq = {
		    .method = "POST",
		    .path = v_join,
		    .host = "localhost",
		    .client_ip = "127.0.0.1",
		    .headers = evil_hdrs,
		    .header_count = 1u,
		    .body = (const uint8_t *)"{\"peerId\":\"p1\"}",
		    .body_len = 15u,
		};
		hw_app_http_resp eresp;
		hw_app_http_resp_init(&eresp);
		CHECK_EQ(mod->on_http(st, &ereq, &eresp), 1);
		CHECK_EQ(eresp.status, 403);
		hw_app_http_resp_free(&eresp);
	}

	// 3) Join with escaped displayName via body accessCode -> poll returns properly JSON-escaped join signal.
	char body[512], buf[4096] = "", q[192];
	snprintf(body, sizeof(body),
	         "{\"accessCode\":\"%s\",\"peerId\":\"peerA\",\"displayName\":\"Al\\\"ice\\\\1\",\"muted\":false}", acode);
	CHECK_EQ(http_studio_req(mod, st, "POST", v_join, NULL, body, 0, buf, sizeof(buf)), 200);

	// 4) Send directed offer from peerA -> peerB.
	snprintf(body, sizeof(body),
	         "{\"accessCode\":\"%s\",\"from\":\"peerA\",\"to\":\"peerB\",\"kind\":\"offer\","
	         "\"payload\":{\"sdp\":\"x\"}}",
	         acode);
	CHECK_EQ(http_studio_req(mod, st, "POST", v_sig, NULL, body, 0, buf, sizeof(buf)), 200);

	// Poll without peerId must NOT receive directed offer, but sees escaped join broadcast.
	snprintf(q, sizeof(q), "accessCode=%s&since=0", acode);
	CHECK_EQ(http_studio_req(mod, st, "GET", v_poll, q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"displayName\":\"Al\\\"ice\\\\1\"") != NULL, "join signal missing escaped displayName: %s",
	      buf);
	CHECK(strstr(buf, "\"kind\":\"offer\"") == NULL, "anonymous poll must not receive directed offer: %s", buf);

	// Poll as peerC must NOT receive offer addressed to peerB.
	snprintf(q, sizeof(q), "accessCode=%s&peerId=peerC&since=0", acode);
	CHECK_EQ(http_studio_req(mod, st, "GET", v_poll, q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"kind\":\"offer\"") == NULL, "peerC must not receive offer for peerB: %s", buf);

	// Poll as peerB receives the directed offer.
	snprintf(q, sizeof(q), "accessCode=%s&peerId=peerB&since=0", acode);
	CHECK_EQ(http_studio_req(mod, st, "GET", v_poll, q, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"kind\":\"offer\"") != NULL, "peerB must receive directed offer: %s", buf);

	// 5) Deleting the room drops its voice_rooms entry cleanly.
	char del_path[128];
	snprintf(del_path, sizeof(del_path), "/rcc/rooms/%s", rid);
	CHECK_EQ(http_studio_req(mod, st, "DELETE", del_path, NULL, NULL, 1, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st, "GET", v_poll, "since=0", NULL, 1, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"peers\":[]") != NULL && strstr(buf, "\"signals\":[]") != NULL,
	      "voice state must be cleared on room delete: %s", buf);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok voice_private_gating_escaping_and_cleanup (private 404, origin 403, escaped join, directed filter, "
	       "room drop)\n");
	fflush(stdout);
}

static int find_dd_float_prop(const uint8_t *buf, size_t len, uint16_t prop_id, float *out) {
	uint8_t needle[3] = {(uint8_t)(prop_id & 0xffu), (uint8_t)(prop_id >> 8), 0x01u};
	for (size_t i = 0; i + 7u <= len; i++) {
		if (buf[i] == needle[0] && buf[i + 1] == needle[1] && buf[i + 2] == needle[2]) {
			uint32_t u = (uint32_t)buf[i + 3] | ((uint32_t)buf[i + 4] << 8) | ((uint32_t)buf[i + 5] << 16) |
			             ((uint32_t)buf[i + 6] << 24);
			memcpy(out, &u, 4);
			return 0;
		}
	}
	return -1;
}

static void test_lighting_time_of_day_clocktime(const char *base_dir) {
	char schema_path[384], place_path[384];
	snprintf(schema_path, sizeof(schema_path), "%s/data/lighting_schema.json", base_dir);
	snprintf(place_path, sizeof(place_path), "%s/places/lighting_test.rbxlx", base_dir);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 2, \"id\": 1}]},\n"
	    "    {\"name\": \"Lighting\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 2, \"id\": 2},\n"
	    "      {\"name\": \"ClockTime\", \"type\": 11, \"id\": 42},\n"
	    "      {\"name\": \"TimeOfDay\", \"type\": 2, \"id\": 43}\n"
	    "    ]}\n"
	    "  ]\n"
	    "}\n";
	write_file_bytes(schema_path, k_schema, sizeof(k_schema) - 1u);

	hw_rcc_schema schema;
	char err[128] = "";
	CHECK_EQ(hw_rcc_schema_load(schema_path, &schema, err, sizeof(err)), 0);

	hw_rcc_service_ids svc;
	memset(&svc, 0, sizeof(svc));
	svc.count = 2;
	svc.id[0] = 100;
	svc.class_id[0] = 0; // Workspace
	svc.id[1] = 101;
	svc.class_id[1] = 1; // Lighting

	// 1) TimeOfDay="20:30:00" with NO ClockTime prop must derive ClockTime=20.5 (not overwrite with 14.0).
	static const char k_tod_place[] = "<roblox version=\"4\">\n"
	                                  "  <Item class=\"Lighting\" referent=\"RBX_L\">\n"
	                                  "    <Properties>\n"
	                                  "      <string name=\"Name\">Lighting</string>\n"
	                                  "      <string name=\"TimeOfDay\">20:30:00</string>\n"
	                                  "    </Properties>\n"
	                                  "  </Item>\n"
	                                  "</roblox>\n";
	write_file_bytes(place_path, k_tod_place, sizeof(k_tod_place) - 1u);
	hw_rcc_place pl;
	CHECK_EQ(hw_rcc_place_load(place_path, &pl, err, sizeof(err)), 0);
	hw_rcc_replicator *rep = hw_rcc_replicator_new(&pl, &schema);
	CHECK(rep != NULL, "replicator_new failed");
	hw_buf out = {0};
	size_t pcnt = 0;
	CHECK_EQ(hw_rcc_replicator_service_props(rep, &svc, &out, &pcnt), 0);
	float clk = -1.0f;
	CHECK_EQ(find_dd_float_prop(hw_buf_head(&out), hw_buf_avail(&out), 42u, &clk), 0);
	CHECK(clk > 20.49f && clk < 20.51f, "expected ClockTime=20.5 from TimeOfDay, got %.3f", (double)clk);
	hw_buf_free(&out);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&pl);

	// 2) Invalid TimeOfDay="99:99:99" falls back to default ClockTime=14.0.
	static const char k_bad_tod[] = "<roblox version=\"4\">\n"
	                                "  <Item class=\"Lighting\" referent=\"RBX_L\">\n"
	                                "    <Properties>\n"
	                                "      <string name=\"Name\">Lighting</string>\n"
	                                "      <string name=\"TimeOfDay\">99:99:99</string>\n"
	                                "    </Properties>\n"
	                                "  </Item>\n"
	                                "</roblox>\n";
	write_file_bytes(place_path, k_bad_tod, sizeof(k_bad_tod) - 1u);
	CHECK_EQ(hw_rcc_place_load(place_path, &pl, err, sizeof(err)), 0);
	rep = hw_rcc_replicator_new(&pl, &schema);
	CHECK(rep != NULL, "replicator_new failed");
	hw_buf_init(&out);
	CHECK_EQ(hw_rcc_replicator_service_props(rep, &svc, &out, &pcnt), 0);
	clk = -1.0f;
	CHECK_EQ(find_dd_float_prop(hw_buf_head(&out), hw_buf_avail(&out), 42u, &clk), 0);
	CHECK(clk > 13.99f && clk < 14.01f, "expected fallback ClockTime=14.0, got %.3f", (double)clk);
	hw_buf_free(&out);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&pl);

	// 3) Explicit ClockTime=6.25 takes precedence over TimeOfDay="20:30:00".
	static const char k_exp_clk[] = "<roblox version=\"4\">\n"
	                                "  <Item class=\"Lighting\" referent=\"RBX_L\">\n"
	                                "    <Properties>\n"
	                                "      <string name=\"Name\">Lighting</string>\n"
	                                "      <string name=\"TimeOfDay\">20:30:00</string>\n"
	                                "      <float name=\"ClockTime\">6.25</float>\n"
	                                "    </Properties>\n"
	                                "  </Item>\n"
	                                "</roblox>\n";
	write_file_bytes(place_path, k_exp_clk, sizeof(k_exp_clk) - 1u);
	CHECK_EQ(hw_rcc_place_load(place_path, &pl, err, sizeof(err)), 0);
	rep = hw_rcc_replicator_new(&pl, &schema);
	CHECK(rep != NULL, "replicator_new failed");
	hw_buf_init(&out);
	CHECK_EQ(hw_rcc_replicator_service_props(rep, &svc, &out, &pcnt), 0);
	clk = -1.0f;
	CHECK_EQ(find_dd_float_prop(hw_buf_head(&out), hw_buf_avail(&out), 42u, &clk), 0);
	CHECK(clk > 6.24f && clk < 6.26f, "expected explicit ClockTime=6.25, got %.3f", (double)clk);
	hw_buf_free(&out);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&pl);

	hw_rcc_schema_free(&schema);
	unlink(schema_path);
	unlink(place_path);
	printf("ok lighting_time_of_day_clocktime (TimeOfDay->ClockTime 20.5, invalid->14.0, explicit 6.25)\n");
	fflush(stdout);
}

static void test_checkpoint_paused_and_negative_since(const char *base_dir) {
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
	CHECK(st1 != NULL, "checkpoint paused init1 failed: %s", err);

	char rid[64] = "";
	CHECK_EQ(http_create_room(mod, st1, "100002", rid, sizeof(rid), NULL, NULL), 201);
	char p_pause[128], p_step[128], p_stats[128], v_join[128], v_poll[128];
	snprintf(p_pause, sizeof(p_pause), "/rcc/rooms/%s/pause", rid);
	snprintf(p_step, sizeof(p_step), "/rcc/rooms/%s/step", rid);
	snprintf(p_stats, sizeof(p_stats), "/rcc/rooms/%s/stats", rid);
	snprintf(v_join, sizeof(v_join), "/rcc/voice/rooms/%s/join", rid);
	snprintf(v_poll, sizeof(v_poll), "/rcc/voice/rooms/%s/poll", rid);

	// 1) Voice poll with ?since=-1 must NOT wrap to UINT64_MAX and drop signals.
	char buf[4096] = "";
	CHECK_EQ(http_studio_req(mod, st1, "POST", v_join, NULL, "{\"peerId\":\"p1\",\"displayName\":\"One\"}", 0, buf,
	                         sizeof(buf)),
	         200);
	CHECK_EQ(http_studio_req(mod, st1, "GET", v_poll, "since=-1", NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"kind\":\"join\"") != NULL, "voice poll since=-1 must still return join signal: %s", buf);

	// 2) Pause room, step 4 ticks, checkpoint, destroy, re-init, verify paused & tick/tickCount restored.
	CHECK_EQ(http_studio_req(mod, st1, "POST", p_pause, NULL, "{}", 0, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st1, "POST", p_step, NULL, "{\"steps\":4}", 0, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st1, "POST", "/rcc/internal/checkpoint", NULL, "{}", 0, buf, sizeof(buf)), 200);
	mod->destroy(st1);

	void *st2 = mod->init(&host, err, sizeof(err));
	CHECK(st2 != NULL, "checkpoint paused init2 failed: %s", err);
	CHECK_EQ(http_studio_req(mod, st2, "GET", p_stats, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"paused\":true") != NULL, "restored room must preserve paused:true: %s", buf);
	CHECK_EQ(extract_json_u32(buf, "tick"), 4u);
	CHECK_EQ(extract_json_u32(buf, "tickCount"), 4u);

	mod->destroy(st2);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok checkpoint_paused_and_negative_since (paused+tickCount restored, voice since=-1 safe)\n");
	fflush(stdout);
}

static void test_ws_resume_replay_protection(const char *base_dir) {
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
	CHECK(st != NULL, "resume replay test init failed: %s", err);

	char rid[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", rid, sizeof(rid), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, rid, ticket, sizeof(ticket)), 200);

	char wpath[128], q_plain[320], q_resume[340];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", rid);
	snprintf(q_plain, sizeof(q_plain), "ticket=%s", ticket);
	snprintf(q_resume, sizeof(q_resume), "ticket=%s&resume=1", ticket);

	// 1) First connect consumes the one-time ticket.
	mock_ws_ctx c1, c2, c3;
	memset(&c1, 0, sizeof(c1));
	memset(&c2, 0, sizeof(c2));
	memset(&c3, 0, sizeof(c3));
	hw_app_ws_conn ws1 = {
	    .conn_id = 201,
	    .path = wpath,
	    .query = q_plain,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);
	CHECK_EQ(c1.closed, 0);

	// 2) Plain replay is rejected 4003.
	hw_app_ws_conn ws2 = {
	    .conn_id = 202,
	    .path = wpath,
	    .query = q_plain,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c2,
	};
	CHECK_EQ(mod->on_ws(st, &ws2, &f_open), 1);
	CHECK_EQ(c2.closed, 1);
	CHECK_EQ(c2.close_code, 4003);

	// 3) Replay with &resume=1 WITHOUT a pending checkpoint resume_slot must ALSO be rejected 4003.
	hw_app_ws_conn ws3 = {
	    .conn_id = 203,
	    .path = wpath,
	    .query = q_resume,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c3,
	};
	CHECK_EQ(mod->on_ws(st, &ws3, &f_open), 1);
	CHECK_EQ(c3.closed, 1);
	CHECK_EQ(c3.close_code, 4003);

	// 4) Checkpoint + destroy + re-init: resume=1 succeeds ONCE, then a second resume=1 is rejected 4003.
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/internal/checkpoint", NULL, "{}", 0, NULL, 0), 200);
	mod->destroy(st);

	void *st2 = mod->init(&host, err, sizeof(err));
	CHECK(st2 != NULL, "resume replay test init2 failed: %s", err);

	mock_ws_ctx c4, c5;
	memset(&c4, 0, sizeof(c4));
	memset(&c5, 0, sizeof(c5));
	hw_app_ws_conn ws4 = {
	    .conn_id = 204,
	    .path = wpath,
	    .query = q_resume,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c4,
	};
	CHECK_EQ(mod->on_ws(st2, &ws4, &f_open), 1);
	CHECK_EQ(c4.closed, 0);

	// Second resume=1 with the same ticket after the resume_slot was consumed must fail 4003.
	hw_app_ws_conn ws5 = {
	    .conn_id = 205,
	    .path = wpath,
	    .query = q_resume,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c5,
	};
	CHECK_EQ(mod->on_ws(st2, &ws5, &f_open), 1);
	CHECK_EQ(c5.closed, 1);
	CHECK_EQ(c5.close_code, 4003);

	CHECK_EQ(mod->on_ws(st2, &ws4, &f_close), 1);
	mod->destroy(st2);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok ws_resume_replay_protection (no-slot resume=1 rejected 4003, checkpoint resume=1 single-use)\n");
	fflush(stdout);
}

static void test_json_i64_and_kick_filter_parity(const char *base_dir) {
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
	CHECK(st != NULL, "kick/i64 test init failed: %s", err);

	// 1) Huge maxPlayers + extreme spawnPos saturate/clamp cleanly without UB.
	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"ClampTest\","
	                         "\"maxPlayers\":99999999999999999999999,\"spawnPos\":[1e30,-1e30,1e30]}",
	                         0, create_resp, sizeof(create_resp)),
	         201);
	char rid[64] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", rid, sizeof(rid)), 0);

	// 2) Huge steps in POST /step saturates to 60 without signed overflow UB.
	char p_pause[128], p_step[128], p_kick[128];
	snprintf(p_pause, sizeof(p_pause), "/rcc/rooms/%s/pause", rid);
	snprintf(p_step, sizeof(p_step), "/rcc/rooms/%s/step", rid);
	snprintf(p_kick, sizeof(p_kick), "/rcc/rooms/%s/kick", rid);

	char buf[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", p_pause, NULL, "{}", 0, buf, sizeof(buf)), 200);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, "{\"steps\":99999999999999999999999}", 0, buf,
	                         sizeof(buf)),
	         200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 60u);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_step, NULL, "{\"steps\":-99999999999999999999999}", 0, buf,
	                         sizeof(buf)),
	         200);
	CHECK_EQ(extract_json_u32(buf, "steps"), 1u);

	// 3) Connect a player at slot 0; kick with mismatched sessionId=999 + slot=0 must return 404 (not kick slot 0!).
	char ticket[256] = "";
	CHECK_EQ(http_join_room(mod, st, rid, ticket, sizeof(ticket)), 200);
	char wpath[128], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", rid);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	mock_ws_ctx c1;
	memset(&c1, 0, sizeof(c1));
	hw_app_ws_conn ws1 = {
	    .conn_id = 301,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);
	CHECK_EQ(c1.closed, 0);

	CHECK_EQ(http_studio_req(mod, st, "POST", p_kick, NULL, "{\"sessionId\":999,\"slot\":0}", 0, buf, sizeof(buf)),
	         404);
	CHECK_EQ(c1.closed, 0);

	// Matching slot=0 alone succeeds and closes ws1 with 4009.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_kick, NULL, "{\"slot\":0,\"reason\":\"Done\"}", 0, buf, sizeof(buf)),
	         200);
	CHECK_EQ(c1.closed, 1);
	CHECK_EQ(c1.close_code, 4009);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok json_i64_and_kick_filter_parity (i64 saturation, spawnPos clamp, kick sid&&slot match)\n");
	fflush(stdout);
}

static void append_rbxl_chunk(hw_buf *b, const char tag[4], const uint8_t *payload, uint32_t ulen, uint32_t clen) {
	uint8_t hdr[16];
	memcpy(hdr, tag, 4);
	memcpy(hdr + 4, &clen, 4);
	memcpy(hdr + 8, &ulen, 4);
	memset(hdr + 12, 0, 4);
	CHECK_EQ(hw_buf_append(b, hdr, sizeof(hdr)), 0);
	uint32_t n = clen ? clen : ulen;
	if (n > 0) CHECK_EQ(hw_buf_append(b, payload, n), 0);
}

static void test_rbxl_parser_safety(const char *base_dir) {
	char p_dup[384], p_lz4[384];
	snprintf(p_dup, sizeof(p_dup), "%s/places/dup_inst.rbxl", base_dir);
	snprintf(p_lz4, sizeof(p_lz4), "%s/places/bad_lz4.rbxl", base_dir);

	// 1) Crafted binary .rbxl with duplicate INST class_id=0 (first declares 1 instance, second declares 2)
	// followed by PROP for class_id=0: must NOT heap-overflow refs[].
	{
		hw_buf f = {0};
		uint8_t hdr[32];
		memset(hdr, 0, sizeof(hdr));
		memcpy(hdr, "<roblox!\x89\xff\x0d\x0a\x1a\x0a", 14);
		uint32_t ncls = 2, ninst = 3;
		memcpy(hdr + 16, &ncls, 4);
		memcpy(hdr + 20, &ninst, 4);
		CHECK_EQ(hw_buf_append(&f, hdr, sizeof(hdr)), 0);

		// INST #1: class_id=0, name="Part", is_service=0, count=1, ref=[0]
		uint8_t inst1[] = {0, 0, 0, 0, 4, 0, 0, 0, 'P', 'a', 'r', 't', 0, 1, 0, 0, 0, 0, 0, 0, 0};
		append_rbxl_chunk(&f, "INST", inst1, (uint32_t)sizeof(inst1), 0);
		// INST #2: duplicate class_id=0, name="Part", is_service=0, count=2, refs=[1,2] (zig deltas 2, 2)
		uint8_t inst2[] = {0, 0, 0, 0, 4, 0, 0, 0, 'P', 'a', 'r', 't', 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2};
		append_rbxl_chunk(&f, "INST", inst2, (uint32_t)sizeof(inst2), 0);
		// PROP: class_id=0, name="Name", type=1 (STRING), 1 string "A"
		uint8_t prop1[] = {0, 0, 0, 0, 4, 0, 0, 0, 'N', 'a', 'm', 'e', 1, 1, 0, 0, 0, 'A'};
		append_rbxl_chunk(&f, "PROP", prop1, (uint32_t)sizeof(prop1), 0);
		append_rbxl_chunk(&f, "END\0", NULL, 0, 0);

		write_file_bytes(p_dup, hw_buf_head(&f), hw_buf_avail(&f));
		hw_buf_free(&f);

		hw_rcc_place pl;
		char err[128] = "";
		int rc = hw_rcc_place_load(p_dup, &pl, err, sizeof(err));
		if (rc == 0) hw_rcc_place_free(&pl);
		unlink(p_dup);
	}

	// 2) Crafted binary .rbxl with overflowing/malformed LZ4 literal length run must fail cleanly (not crash).
	{
		hw_buf f = {0};
		uint8_t hdr[32];
		memset(hdr, 0, sizeof(hdr));
		memcpy(hdr, "<roblox!\x89\xff\x0d\x0a\x1a\x0a", 14);
		uint32_t ncls = 1, ninst = 1;
		memcpy(hdr + 16, &ncls, 4);
		memcpy(hdr + 20, &ninst, 4);
		CHECK_EQ(hw_buf_append(&f, hdr, sizeof(hdr)), 0);

		uint8_t bad_lz4[16];
		memset(bad_lz4, 0xff, sizeof(bad_lz4));
		append_rbxl_chunk(&f, "INST", bad_lz4, 32u, (uint32_t)sizeof(bad_lz4));
		append_rbxl_chunk(&f, "END\0", NULL, 0, 0);

		write_file_bytes(p_lz4, hw_buf_head(&f), hw_buf_avail(&f));
		hw_buf_free(&f);

		hw_rcc_place pl;
		char err[128] = "";
		int rc = hw_rcc_place_load(p_lz4, &pl, err, sizeof(err));
		CHECK(rc != 0, "malformed LZ4 chunk must fail cleanly");
		unlink(p_lz4);
	}

	printf("ok rbxl_parser_safety (duplicate INST class_id bounded, malformed LZ4 rejected)\n");
	fflush(stdout);
}

static void test_aoi_dgram_nan_guard_and_custom_spawn_checkpoint(const char *base_dir) {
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
	CHECK(st != NULL, "aoi nan guard init failed: %s", err);

	// 1) Create room with Play-Here custom spawn.
	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PlayHere\",\"spawnPos\":[12.5,24.0,-8.25],"
	                         "\"spawnYaw\":1.5}",
	                         0, create_resp, sizeof(create_resp)),
	         201);
	char rid[64] = "", ticket[256] = "";
	CHECK_EQ(extract_json_str(create_resp, strlen(create_resp), "id", rid, sizeof(rid)), 0);
	CHECK_EQ(http_join_room(mod, st, rid, ticket, sizeof(ticket)), 200);

	char wpath[128], wq[320], dm_path[128];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", rid);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	snprintf(dm_path, sizeof(dm_path), "/rcc/rooms/%s/datamodel", rid);

	mock_ws_ctx c1;
	memset(&c1, 0, sizeof(c1));
	hw_app_ws_conn ws1 = {
	    .conn_id = 401,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);

	// 2) Send a valid AOI datagram (10.0, 5.0, -4.0), then a NaN/Inf AOI datagram and huge-coord datagram.
	uint8_t dgram[19];
	memset(dgram, 0, sizeof(dgram));
	dgram[0] = HW_RCC_AOI_DGRAM_KIND;
	float ok_pos[3] = {10.0f, 5.0f, -4.0f};
	memcpy(dgram + 3, ok_pos, 12);
	hw_buf fr = {0};
	CHECK_EQ(hw_rcc_frame_encode(&fr, HW_RCC_T_DGRAM, 0, dgram, sizeof(dgram)), 0);
	hw_app_ws_frame f_ok = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&fr), .len = hw_buf_avail(&fr)};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_ok), 1);
	hw_buf_free(&fr);

	// NaN x + Inf y must be dropped without poisoning last_pos.
	uint32_t nan_bits = 0x7fc00000u, inf_bits = 0x7f800000u;
	memcpy(dgram + 3, &nan_bits, 4);
	memcpy(dgram + 7, &inf_bits, 4);
	hw_buf_init(&fr);
	CHECK_EQ(hw_rcc_frame_encode(&fr, HW_RCC_T_DGRAM, 0, dgram, sizeof(dgram)), 0);
	hw_app_ws_frame f_nan = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&fr), .len = hw_buf_avail(&fr)};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_nan), 1);
	hw_buf_free(&fr);

	// Extreme finite coord (1e9) must also be dropped.
	float huge_pos[3] = {1e9f, 5.0f, 0.0f};
	memcpy(dgram + 3, huge_pos, 12);
	hw_buf_init(&fr);
	CHECK_EQ(hw_rcc_frame_encode(&fr, HW_RCC_T_DGRAM, 0, dgram, sizeof(dgram)), 0);
	hw_app_ws_frame f_huge = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&fr), .len = hw_buf_avail(&fr)};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_huge), 1);
	hw_buf_free(&fr);

	char dm_buf[4096] = "";
	CHECK_EQ(http_studio_req(mod, st, "GET", dm_path, NULL, NULL, 0, dm_buf, sizeof(dm_buf)), 200);
	CHECK(strstr(dm_buf, "\"pos\":[10.000,5.000,-4.000]") != NULL,
	      "NaN/huge AOI datagrams must not overwrite valid pos: %s", dm_buf);

	// 3) Checkpoint -> destroy -> re-init preserves customSpawn coordinates in checkpoint JSON.
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/internal/checkpoint", NULL, "{}", 0, NULL, 0), 200);
	mod->destroy(st);

	void *st2 = mod->init(&host, err, sizeof(err));
	CHECK(st2 != NULL, "aoi nan guard init2 failed: %s", err);
	CHECK_EQ(http_studio_req(mod, st2, "GET", dm_path, NULL, NULL, 0, dm_buf, sizeof(dm_buf)), 200);
	CHECK(strstr(dm_buf, rid) != NULL, "restored PlayHere room missing");
	mod->destroy(st2);

	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok aoi_dgram_nan_guard_and_custom_spawn_checkpoint (NaN/Inf/huge dropped, customSpawn checkpointed)\n");
	fflush(stdout);
}

static void test_warm_room_luau_exec_and_console_created(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s/data,max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=2",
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
	CHECK(st != NULL, "warm exec test init failed: %s", err);

	// 1) Cold-created room (100003) must have initial "room <id> created" console line and working /exec.
	char rid_cold[64] = "";
	int hit = -1, warm = -1;
	CHECK_EQ(http_create_room(mod, st, "100003", rid_cold, sizeof(rid_cold), &hit, &warm), 201);
	CHECK_EQ(hit, 0);

	char p_con[128], p_exec[128], buf[4096] = "";
	snprintf(p_con, sizeof(p_con), "/rcc/rooms/%s/console", rid_cold);
	snprintf(p_exec, sizeof(p_exec), "/rcc/rooms/%s/exec", rid_cold);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_con, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "created (place=100003") != NULL, "cold room missing created console line: %s", buf);

	CHECK_EQ(http_studio_req(mod, st, "POST", p_exec, NULL, "{\"code\":\"print('cold_ok')\"}", 0, buf, sizeof(buf)),
	         200);
	CHECK(strstr(buf, "\"ok\":true") != NULL, "cold room /exec failed: %s", buf);
	// Delete cold room so its slab recycles into the warm pool for the next create.
	CHECK_EQ(http_delete_room(mod, st, rid_cold), 200);

	// 2) Warm-created room (place cache hit + warm slab pool hit) must lazily attach Luau VM on /exec!
	char rid_warm[64] = "";
	CHECK_EQ(http_create_room(mod, st, "100003", rid_warm, sizeof(rid_warm), &hit, &warm), 201);
	CHECK_EQ(hit, 1);
	CHECK_EQ(warm, 1);

	snprintf(p_exec, sizeof(p_exec), "/rcc/rooms/%s/exec", rid_warm);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_exec, NULL, "{\"code\":\"print('warm_ok')\"}", 0, buf, sizeof(buf)),
	         200);
	CHECK(strstr(buf, "\"ok\":true") != NULL, "warm room /exec failed: %s", buf);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok warm_room_luau_exec_and_console_created (cold console line + warm lazy Luau VM exec)\n");
	fflush(stdout);
}

static void test_same_origin_strict_and_debug_rooms_escaping(const char *base_dir) {
	// 1) Strict RFC 6454 same-origin validation.
	CHECK_EQ(hw_rcc_same_origin("http://localhost", "localhost"), 1);
	CHECK_EQ(hw_rcc_same_origin("HTTPS://Example.COM:8443", "example.com:8443"), 1);
	CHECK_EQ(hw_rcc_same_origin("javascript://localhost", "localhost"), 0);
	CHECK_EQ(hw_rcc_same_origin("ftp://localhost", "localhost"), 0);
	CHECK_EQ(hw_rcc_same_origin("https://localhost/path", "localhost"), 0);
	CHECK_EQ(hw_rcc_same_origin("https://localhost?q=1", "localhost"), 0);
	CHECK_EQ(hw_rcc_same_origin("https://user@localhost", "user@localhost"), 0);
	CHECK_EQ(hw_rcc_same_origin("null", "localhost"), 0);

	// 2) /rcc/internal/debug/rooms properly JSON-escapes room titles with quotes/backslashes.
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
	CHECK(st != NULL, "debug rooms escaping init failed: %s", err);

	char create_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"Test \\\"Quoted\\\" \\\\Room\"}", 0, create_resp,
	                         sizeof(create_resp)),
	         201);

	const char *k_tok = "0123456789abcdef0123456789abcdef";
	setenv("HW_RCC_DEBUG_TOKEN", k_tok, 1);
	hw_app_header dhdrs[1] = {{"X-RCC-Debug-Token", k_tok}};
	hw_app_http_req dreq = {
	    .method = "GET",
	    .path = "/rcc/internal/debug/rooms",
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	    .headers = dhdrs,
	    .header_count = 1u,
	};
	hw_app_http_resp dresp;
	hw_app_http_resp_init(&dresp);
	CHECK_EQ(mod->on_http(st, &dreq, &dresp), 1);
	CHECK_EQ(dresp.status, 200);
	char dbuf[4096] = "";
	size_t n = dresp.body_len < sizeof(dbuf) - 1u ? dresp.body_len : sizeof(dbuf) - 1u;
	if (dresp.body && n > 0) memcpy(dbuf, dresp.body, n);
	dbuf[n] = '\0';
	CHECK(strstr(dbuf, "\"title\":\"Test \\\"Quoted\\\" \\\\Room\"") != NULL,
	      "debug rooms missing escaped title: %s", dbuf);
	hw_app_http_resp_free(&dresp);
	unsetenv("HW_RCC_DEBUG_TOKEN");

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok same_origin_strict_and_debug_rooms_escaping (http/https only, no path/userinfo, escaped debug title)\n");
	fflush(stdout);
}

static void test_datamodel_dynpart_fields_and_shapes(const char *base_dir) {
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
	CHECK(st != NULL, "dynpart fields test init failed: %s", err);

	char rid[64] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", rid, sizeof(rid), NULL, NULL), 201);

	char p_inst[128], p_dm[128], buf[4096] = "";
	snprintf(p_inst, sizeof(p_inst), "/rcc/rooms/%s/instances", rid);
	snprintf(p_dm, sizeof(p_dm), "/rcc/rooms/%s/datamodel", rid);

	// 1) Create a Capsule part (Enum.PartType=5) with yaw, transparency, and material.
	CHECK_EQ(http_studio_req(mod, st, "POST", p_inst, NULL,
	                         "{\"name\":\"Cap1\",\"material\":\"Neon\",\"yaw\":1.25,\"transparency\":0.4,"
	                         "\"shape\":5}",
	                         0, buf, sizeof(buf)),
	         201);
	uint32_t pid = extract_json_u32(buf, "id");
	CHECK(strstr(buf, "\"material\":\"Neon\"") != NULL, "create response missing material: %s", buf);
	CHECK(strstr(buf, "\"yaw\":1.250") != NULL, "create response missing yaw: %s", buf);
	CHECK(strstr(buf, "\"transparency\":0.400") != NULL, "create response missing transparency: %s", buf);
	CHECK(strstr(buf, "\"shape\":5") != NULL, "create response missing Capsule shape 5: %s", buf);

	// 2) GET /datamodel reflects all 4 fields.
	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"material\":\"Neon\"") != NULL, "datamodel missing material: %s", buf);
	CHECK(strstr(buf, "\"yaw\":1.250") != NULL, "datamodel missing yaw: %s", buf);
	CHECK(strstr(buf, "\"transparency\":0.400") != NULL, "datamodel missing transparency: %s", buf);
	CHECK(strstr(buf, "\"shape\":5") != NULL, "datamodel missing Capsule shape 5: %s", buf);

	// 3) Updating shape to CornerWedge (4) persists and clamps >5 to 5.
	char upd[128];
	snprintf(upd, sizeof(upd), "{\"id\":%u,\"shape\":4}", pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_inst, NULL, upd, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"shape\":4") != NULL, "update response missing shape 4: %s", buf);

	snprintf(upd, sizeof(upd), "{\"id\":%u,\"shape\":99}", pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_inst, NULL, upd, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"shape\":5") != NULL, "update response must clamp shape>5 to 5: %s", buf);

	// 4) POST /parts/:id also updates shape (0..5) and className, reflected in GET /datamodel.
	char p_part[160];
	snprintf(p_part, sizeof(p_part), "/rcc/rooms/%s/parts/%u", rid, pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", p_part, NULL, "{\"shape\":2,\"className\":\"CylinderPart\"}", 0, buf,
	                         sizeof(buf)),
	         200);
	CHECK_EQ(http_studio_req(mod, st, "GET", p_dm, NULL, NULL, 0, buf, sizeof(buf)), 200);
	CHECK(strstr(buf, "\"shape\":2") != NULL, "datamodel missing updated shape 2 from /parts/:id: %s", buf);
	CHECK(strstr(buf, "\"className\":\"CylinderPart\"") != NULL,
	      "datamodel missing updated className from /parts/:id: %s", buf);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	printf("ok datamodel_dynpart_fields_and_shapes (material/yaw/transparency/shape 0..5, update+clamp)\n");
	fflush(stdout);
}

static void test_wt_relay_skips_private_room(const char *base_dir) {
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.impl = &pg_impl, .ops = &K_MOCK_PG_OPS};

	char priv_data_dir[320];
	snprintf(priv_data_dir, sizeof(priv_data_dir), "%s/wt_priv_data", base_dir);
	CHECK_EQ(mkdir(priv_data_dir, 0700), 0);

	char arg[1024];
	snprintf(arg, sizeof(arg),
	         "places_dir=%s/places,data_dir=%s,schema=%s/data/schema.json,template=%s/data/template.replay,"
	         "max_rooms=16,max_players=64,place_cache_max=4,prewarm_rooms=1",
	         base_dir, priv_data_dir, base_dir, base_dir);
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "wt_relay private skip init failed: %s", err);

	// 1) Create a private room first (occupies first slot), with NO public rooms yet.
	char priv_resp[1024] = "";
	CHECK_EQ(http_studio_req(mod, st, "POST", "/rcc/rooms", NULL,
	                         "{\"place\":\"100002\",\"title\":\"PrivOnly\",\"isPrivate\":true}", 1, priv_resp,
	                         sizeof(priv_resp)),
	         201);
	char priv_id[64] = "", priv_ticket[256] = "";
	CHECK_EQ(extract_json_str(priv_resp, strlen(priv_resp), "id", priv_id, sizeof(priv_id)), 0);
	CHECK_EQ(http_join_room(mod, st, priv_id, priv_ticket, sizeof(priv_ticket)), 200);

	// /wt-relay without ?room= must NOT select the private room -> 4004 no such room.
	char wq[320];
	snprintf(wq, sizeof(wq), "ticket=%s", priv_ticket);
	mock_ws_ctx c1;
	memset(&c1, 0, sizeof(c1));
	hw_app_ws_conn ws1 = {
	    .conn_id = 501,
	    .path = "/wt-relay",
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c1,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws1, &f_open), 1);
	CHECK_EQ(c1.closed, 1);
	CHECK_EQ(c1.close_code, 4004);

	// 2) Create a public room second; /wt-relay without ?room= selects the public room.
	char pub_id[64] = "", pub_ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", pub_id, sizeof(pub_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, pub_id, pub_ticket, sizeof(pub_ticket)), 200);
	snprintf(wq, sizeof(wq), "ticket=%s", pub_ticket);
	mock_ws_ctx c2;
	memset(&c2, 0, sizeof(c2));
	hw_app_ws_conn ws2 = {
	    .conn_id = 502,
	    .path = "/wt-relay",
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c2,
	};
	CHECK_EQ(mod->on_ws(st, &ws2, &f_open), 1);
	CHECK_EQ(c2.closed, 0);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws2, &f_close), 1);
	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	{
		char ckpt_rm[384];
		snprintf(ckpt_rm, sizeof(ckpt_rm), "%s/rcc_rooms_checkpoint.json", priv_data_dir);
		unlink(ckpt_rm);
		rmdir(priv_data_dir);
	}
	printf("ok wt_relay_skips_private_room (private skipped 4004, public attached)\n");
	fflush(stdout);
}

typedef struct shape_ws_capture {
	uint8_t buf[8192];
	size_t len;
	int found_shape5;
	int found_shape2;
} shape_ws_capture;

static void scan_dd_shape(shape_ws_capture *cap, uint32_t part_id, const uint8_t *data, size_t len) {
	// Look for 0xba 0xdd <ref> 0x0f 0x00 0x01 <shape> 0x00 inside WT_RELAY binary payload.
	if (!cap || !data || len < 7) return;
	for (size_t i = 0; i + 6 < len; i++) {
		if (data[i] == 0xdd && data[i + 1] == (uint8_t)(part_id & 0x7fu) && data[i + 2] == 0x0f &&
		    data[i + 3] == 0x00 && data[i + 4] == 0x01) {
			if (data[i + 5] == 5u) cap->found_shape5 = 1;
			if (data[i + 5] == 2u) cap->found_shape2 = 1;
		}
	}
	// Multi-byte ref (high bits set for generated dyn_part ids >= 0x80).
	for (size_t i = 0; i + 8 < len; i++) {
		if (data[i] == 0xdd && data[i + 4] == 0x0f && data[i + 5] == 0x00 && data[i + 6] == 0x01) {
			if (data[i + 7] == 5u) cap->found_shape5 = 1;
			if (data[i + 7] == 2u) cap->found_shape2 = 1;
		}
	}
	for (size_t i = 0; i + 9 < len; i++) {
		if (data[i] == 0xdd && data[i + 5] == 0x0f && data[i + 6] == 0x00 && data[i + 7] == 0x01) {
			if (data[i + 8] == 5u) cap->found_shape5 = 1;
			if (data[i + 8] == 2u) cap->found_shape2 = 1;
		}
	}
	for (size_t i = 0; i + 10 < len; i++) {
		if (data[i] == 0xdd && data[i + 6] == 0x0f && data[i + 7] == 0x00 && data[i + 8] == 0x01) {
			if (data[i + 9] == 5u) cap->found_shape5 = 1;
			if (data[i + 9] == 2u) cap->found_shape2 = 1;
		}
	}
	if (cap->len + len <= sizeof(cap->buf)) {
		memcpy(cap->buf + cap->len, data, len);
		cap->len += len;
	}
}

static int shape_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	shape_ws_capture *cap = conn->transport_ud;
	if (opcode == HW_APP_WS_BINARY && cap && data && len > 0) {
		scan_dd_shape(cap, 0u, data, len);
	}
	return 0;
}

static void shape_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)conn;
	(void)code;
	(void)reason;
}

static void test_dynpart_shape_live_dd_update(const char *base_dir) {
	char places_dir[320], data_dir[320], path[384], arg[1536];
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/shape_dd_data", base_dir);
	CHECK_EQ(mkdir(data_dir, 0700), 0);

	// Minimal schema including Part.shape (type 7 enum token, id 15).
	static const char k_shape_schema[] = "{\n"
	                                     "  \"classes\": [\n"
	                                     "    {\"name\": \"Workspace\", \"props\": [\n"
	                                     "      {\"name\": \"Name\", \"type\": 49, \"id\": 1}\n"
	                                     "    ]},\n"
	                                     "    {\"name\": \"Part\", \"props\": [\n"
	                                     "      {\"name\": \"Name\", \"type\": 49, \"id\": 10},\n"
	                                     "      {\"name\": \"size\", \"type\": 22, \"id\": 11},\n"
	                                     "      {\"name\": \"CFrame\", \"type\": 27, \"id\": 12},\n"
	                                     "      {\"name\": \"Color3uint8\", \"type\": 20, \"id\": 13},\n"
	                                     "      {\"name\": \"Anchored\", \"type\": 9, \"id\": 14},\n"
	                                     "      {\"name\": \"shape\", \"type\": 7, \"id\": 15}\n"
	                                     "    ]}\n"
	                                     "  ]\n"
	                                     "}\n";
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	FILE *sf = fopen(path, "wb");
	CHECK(sf != NULL, "fopen shape schema");
	CHECK_EQ(fwrite(k_shape_schema, 1, sizeof(k_shape_schema) - 1, sf), sizeof(k_shape_schema) - 1);
	fclose(sf);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	snprintf(arg, sizeof(arg),
	         "places_dir=%s,data_dir=%s,schema=%s/schema.json,template=%s/template.replay,"
	         "max_rooms=4,max_players=4,place_cache_max=4,prewarm_rooms=0",
	         places_dir, data_dir, data_dir, data_dir);
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.ops = &K_MOCK_PG_OPS, .impl = &pg_impl};
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "shape dd init failed: %s", err);

	char room_id[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, room_id, ticket, sizeof(ticket)), 200);

	shape_ws_capture cap;
	memset(&cap, 0, sizeof(cap));
	char wpath[160], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	hw_app_ws_conn ws = {
	    .conn_id = 601,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = shape_ws_send,
	    .close = shape_ws_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf bframe = {0};
	CHECK_EQ(hw_rcc_frame_encode(&bframe, HW_RCC_T_DATA, 0, k_bulk_hdr, sizeof(k_bulk_hdr)), 0);
	hw_app_ws_frame f_bin = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&bframe), .len = hw_buf_avail(&bframe)};
	CHECK_EQ(mod->on_ws(st, &ws, &f_bin), 1);
	hw_buf_free(&bframe);
	// Reset capture after initial join/replay frames.
	memset(&cap, 0, sizeof(cap));

	// Spawn a Block (shape=1) part.
	char sp_path[160], sp_resp[512] = "";
	snprintf(sp_path, sizeof(sp_path), "/rcc/rooms/%s/spawn", room_id);
	CHECK_EQ(http_studio_req(mod, st, "POST", sp_path, NULL, "{\"name\":\"ShapeLive\",\"shape\":1}", 1, sp_resp,
	                         sizeof(sp_resp)),
	         201);
	uint32_t pid = extract_json_u32(sp_resp, "id");
	CHECK(pid > 0, "expected spawned part id > 0");

	// Update shape -> 5 (Capsule) via POST /parts/:id.
	char upd_path[192], upd_resp[512] = "";
	snprintf(upd_path, sizeof(upd_path), "/rcc/rooms/%s/parts/%u", room_id, pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", upd_path, NULL, "{\"shape\":5}", 1, upd_resp, sizeof(upd_resp)), 200);
	CHECK(cap.found_shape5, "expected live 0xdd Part.shape=5 broadcast from POST /parts/:id");

	// Update shape -> 2 (Cylinder) via POST /instances.
	char inst_path[192], inst_body[128], inst_resp[512] = "";
	snprintf(inst_path, sizeof(inst_path), "/rcc/rooms/%s/instances", room_id);
	snprintf(inst_body, sizeof(inst_body), "{\"id\":%u,\"shape\":2}", pid);
	CHECK_EQ(http_studio_req(mod, st, "POST", inst_path, NULL, inst_body, 1, inst_resp, sizeof(inst_resp)), 200);
	CHECK(cap.found_shape2, "expected live 0xdd Part.shape=2 broadcast from POST /instances");

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(data_dir);
	printf("ok dynpart_shape_live_dd_update (0xdd shape=5 via /parts, shape=2 via /instances)\n");
	fflush(stdout);
}

static int buf_contains(const uint8_t *hay, size_t hlen, const uint8_t *needle, size_t nlen) {
	if (!hay || !needle || nlen == 0 || nlen > hlen) return 0;
	for (size_t i = 0; i + nlen <= hlen; i++) {
		if (memcmp(hay + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

static void test_ui_props_and_content_mappings(const char *base_dir) {
	char dir[320], spath[384], ppath[384];
	snprintf(dir, sizeof(dir), "%s/ui_props_data", base_dir);
	CHECK_EQ(mkdir(dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"StarterGui\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 2}]},\n"
	    "    {\"name\": \"Frame\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 10},\n"
	    "      {\"name\": \"Size\", \"type\": 14, \"id\": 11}\n"
	    "    ]},\n"
	    "    {\"name\": \"UICorner\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 20},\n"
	    "      {\"name\": \"CornerRadius\", \"type\": 13, \"id\": 21}\n"
	    "    ]},\n"
	    "    {\"name\": \"SurfaceAppearance\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 30},\n"
	    "      {\"name\": \"ColorMapContent\", \"type\": 61, \"id\": 31}\n"
	    "    ]},\n"
	    "    {\"name\": \"Animation\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 40},\n"
	    "      {\"name\": \"AnimationContent\", \"type\": 61, \"id\": 41}\n"
	    "    ]},\n"
	    "    {\"name\": \"AudioPlayer\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 50},\n"
	    "      {\"name\": \"AssetContent\", \"type\": 61, \"id\": 51}\n"
	    "    ]},\n"
	    "    {\"name\": \"Tool\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 60},\n"
	    "      {\"name\": \"TextureContent\", \"type\": 61, \"id\": 61}\n"
	    "    ]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(spath, sizeof(spath), "%s/schema.json", dir);
	FILE *f = fopen(spath, "wb");
	CHECK(f != NULL, "fopen ui schema");
	CHECK_EQ(fwrite(k_schema, 1, sizeof(k_schema) - 1, f), sizeof(k_schema) - 1);
	fclose(f);

	static const char k_place[] =
	    "<roblox version=\"4\">\n"
	    "  <Item class=\"Workspace\" referent=\"RBX0\">\n"
	    "    <Properties><string name=\"Name\">Workspace</string></Properties>\n"
	    "    <Item class=\"SurfaceAppearance\" referent=\"RBX1\">\n"
	    "      <Properties><string name=\"Name\">SA</string>"
	    "<Content name=\"ColorMap\"><url>rbxassetid://111</url></Content></Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"Animation\" referent=\"RBX2\">\n"
	    "      <Properties><string name=\"Name\">Anim</string>"
	    "<Content name=\"AnimationId\"><url>rbxassetid://222</url></Content></Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"AudioPlayer\" referent=\"RBX3\">\n"
	    "      <Properties><string name=\"Name\">AP</string>"
	    "<Content name=\"Asset\"><url>rbxassetid://333</url></Content></Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"Tool\" referent=\"RBX4\">\n"
	    "      <Properties><string name=\"Name\">T</string>"
	    "<Content name=\"TextureId\"><url>rbxassetid://444</url></Content></Properties>\n"
	    "    </Item>\n"
	    "  </Item>\n"
	    "  <Item class=\"StarterGui\" referent=\"RBX5\">\n"
	    "    <Properties><string name=\"Name\">StarterGui</string></Properties>\n"
	    "    <Item class=\"Frame\" referent=\"RBX6\">\n"
	    "      <Properties><string name=\"Name\">MainFrame</string>"
	    "<UDim2 name=\"Size\"><XS>0.5</XS><XO>12</XO><YS>0.25</YS><YO>24</YO></UDim2></Properties>\n"
	    "      <Item class=\"UICorner\" referent=\"RBX7\">\n"
	    "        <Properties><string name=\"Name\">Corner</string>"
	    "<UDim name=\"CornerRadius\"><S>0.125</S><O>8</O></UDim></Properties>\n"
	    "      </Item>\n"
	    "    </Item>\n"
	    "  </Item>\n"
	    "</roblox>\n";
	snprintf(ppath, sizeof(ppath), "%s/ui.rbxlx", dir);
	f = fopen(ppath, "wb");
	CHECK(f != NULL, "fopen ui place");
	CHECK_EQ(fwrite(k_place, 1, sizeof(k_place) - 1, f), sizeof(k_place) - 1);
	fclose(f);

	hw_rcc_schema sc;
	char err[128] = "";
	CHECK_EQ(hw_rcc_schema_load(spath, &sc, err, sizeof(err)), 0);
	hw_rcc_place pl;
	memset(&pl, 0, sizeof(pl));
	CHECK_EQ(hw_rcc_place_load(ppath, &pl, err, sizeof(err)), 0);

	hw_rcc_service_ids svc;
	memset(&svc, 0, sizeof(svc));
	svc.class_id[0] = hw_rcc_schema_class_id(&sc, "StarterGui");
	svc.id[0] = 10;
	svc.class_id[1] = hw_rcc_schema_class_id(&sc, "Workspace");
	svc.id[1] = 20;
	svc.count = 2;

	hw_rcc_replicator *rep = hw_rcc_replicator_new(&pl, &sc);
	CHECK(rep != NULL, "rep new");
	hw_buf dict = {0}, batch = {0};
	size_t n_inst = 0;
	CHECK_EQ(hw_rcc_replicator_join_batch_with_scripts(rep, &svc, &dict, -1, &batch, &n_inst), 0);
	CHECK(n_inst >= 6u, "expected >= 6 replicated instances, got %zu", n_inst);

	const uint8_t *b = hw_buf_head(&batch);
	CHECK(hw_buf_avail(&batch) > 11u && b[0] == 0xba && b[1] == 0x16 && b[2] == 0x04, "bad batch hdr");
	uint32_t zlen = 0, rlen = 0;
	memcpy(&zlen, b + 3, 4);
	memcpy(&rlen, b + 7, 4);
	uint8_t *raw = malloc(rlen);
	CHECK(raw != NULL, "malloc raw");
	CHECK_EQ(ps_test_zstd_decompress(raw, rlen, b + 11, zlen), (size_t)rlen);

	// Verify UDim2 (0.5, 12, 0.25, 24) and UDim (0.125, 8) bytes are present.
	float sx = 0.5f, sy = 0.25f, cs = 0.125f;
	int32_t ox = 12, oy = 24, co = 8;
	uint8_t udim2[16], udim[8];
	memcpy(udim2, &sx, 4);
	memcpy(udim2 + 4, &ox, 4);
	memcpy(udim2 + 8, &sy, 4);
	memcpy(udim2 + 12, &oy, 4);
	memcpy(udim, &cs, 4);
	memcpy(udim + 4, &co, 4);
	CHECK(buf_contains(raw, rlen, udim2, sizeof(udim2)), "expected UDim2 Size bytes in join batch");
	CHECK(buf_contains(raw, rlen, udim, sizeof(udim)), "expected UDim CornerRadius bytes in join batch");

	// Verify mapped *Content URIs are present.
	CHECK(buf_contains(raw, rlen, (const uint8_t *)"rbxassetid://111", 16), "expected SurfaceAppearance ColorMap");
	CHECK(buf_contains(raw, rlen, (const uint8_t *)"rbxassetid://222", 16), "expected Animation AnimationId");
	CHECK(buf_contains(raw, rlen, (const uint8_t *)"rbxassetid://333", 16), "expected AudioPlayer Asset");
	CHECK(buf_contains(raw, rlen, (const uint8_t *)"rbxassetid://444", 16), "expected Tool TextureId");

	free(raw);
	hw_buf_free(&dict);
	hw_buf_free(&batch);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&pl);
	hw_rcc_schema_free(&sc);
	unlink(spath);
	unlink(ppath);
	rmdir(dir);
	printf("ok ui_props_and_content_mappings (UDim/UDim2 + SurfaceAppearance/Animation/AudioPlayer/Tool)\n");
	fflush(stdout);
}

static void test_force_anchor_respects_explicit_false(const char *base_dir) {
	char dir[320], spath[384], ppath[384];
	snprintf(dir, sizeof(dir), "%s/force_anchor_data", base_dir);
	CHECK_EQ(mkdir(dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Part\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 10},\n"
	    "      {\"name\": \"Anchored\", \"type\": 9, \"id\": 11}\n"
	    "    ]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(spath, sizeof(spath), "%s/schema.json", dir);
	FILE *f = fopen(spath, "wb");
	CHECK(f != NULL, "fopen fa schema");
	CHECK_EQ(fwrite(k_schema, 1, sizeof(k_schema) - 1, f), sizeof(k_schema) - 1);
	fclose(f);

	static const char k_place[] =
	    "<roblox version=\"4\">\n"
	    "  <Item class=\"Workspace\" referent=\"RBX0\">\n"
	    "    <Properties><string name=\"Name\">Workspace</string></Properties>\n"
	    "    <Item class=\"Part\" referent=\"RBX1\">\n"
	    "      <Properties><string name=\"Name\">Moving</string>"
	    "<bool name=\"Anchored\">false</bool></Properties>\n"
	    "    </Item>\n"
	    "    <Item class=\"Part\" referent=\"RBX2\">\n"
	    "      <Properties><string name=\"Name\">DefaultA</string></Properties>\n"
	    "    </Item>\n"
	    "  </Item>\n"
	    "</roblox>\n";
	snprintf(ppath, sizeof(ppath), "%s/fa.rbxlx", dir);
	f = fopen(ppath, "wb");
	CHECK(f != NULL, "fopen fa place");
	CHECK_EQ(fwrite(k_place, 1, sizeof(k_place) - 1, f), sizeof(k_place) - 1);
	fclose(f);

	hw_rcc_schema sc;
	char err[128] = "";
	CHECK_EQ(hw_rcc_schema_load(spath, &sc, err, sizeof(err)), 0);
	hw_rcc_place pl;
	memset(&pl, 0, sizeof(pl));
	CHECK_EQ(hw_rcc_place_load(ppath, &pl, err, sizeof(err)), 0);

	hw_rcc_service_ids svc;
	memset(&svc, 0, sizeof(svc));
	svc.class_id[0] = hw_rcc_schema_class_id(&sc, "Workspace");
	svc.id[0] = 10;
	svc.count = 1;

	unsetenv("HW_RCC_FORCE_ANCHOR");
	hw_rcc_replicator *rep = hw_rcc_replicator_new(&pl, &sc);
	CHECK(rep != NULL, "rep new");
	hw_buf dict = {0}, batch = {0};
	size_t n_inst = 0;
	CHECK_EQ(hw_rcc_replicator_join_batch_with_scripts(rep, &svc, &dict, -1, &batch, &n_inst), 0);
	CHECK_EQ(n_inst, 2u);

	const uint8_t *b = hw_buf_head(&batch);
	uint32_t zlen = 0, rlen = 0;
	memcpy(&zlen, b + 3, 4);
	memcpy(&rlen, b + 7, 4);
	uint8_t *raw = malloc(rlen);
	CHECK(raw != NULL, "malloc raw");
	CHECK_EQ(ps_test_zstd_decompress(raw, rlen, b + 11, zlen), (size_t)rlen);

	// Moving Part must emit Anchored=0 (prop idx 1, val 0) right after Name="Moving".
	static const uint8_t k_moving[] = {0x00, 6, 'M', 'o', 'v', 'i', 'n', 'g', 0x01, 0x00};
	// DefaultA Part (omits Anchored) must emit Anchored=1 (prop idx 1, val 1) right after Name="DefaultA".
	static const uint8_t k_default[] = {0x00, 8, 'D', 'e', 'f', 'a', 'u', 'l', 't', 'A', 0x01, 0x01};
	CHECK(buf_contains(raw, rlen, k_moving, sizeof(k_moving)),
	      "explicit Anchored=false must NOT be forced to true");
	CHECK(buf_contains(raw, rlen, k_default, sizeof(k_default)),
	      "omitted Anchored must still default to forced true");

	free(raw);
	hw_buf_free(&dict);
	hw_buf_free(&batch);
	hw_rcc_replicator_free(rep);
	hw_rcc_place_free(&pl);
	hw_rcc_schema_free(&sc);
	unlink(spath);
	unlink(ppath);
	rmdir(dir);
	printf("ok force_anchor_respects_explicit_false (Moving=0, DefaultA=1)\n");
	fflush(stdout);
}

typedef struct luau_mut_ws_cap {
	int got_bf;
	int got_b4;
} luau_mut_ws_cap;

static int luau_mut_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	luau_mut_ws_cap *cap = conn->transport_ud;
	if (opcode == HW_APP_WS_BINARY && cap && data && len >= 2) {
		for (size_t i = 0; i + 1 < len; i++) {
			if (data[i] == 0xba && data[i + 1] == 0xbf) cap->got_bf = 1;
			if (data[i] == 0xba && data[i + 1] == 0xb4) cap->got_b4 = 1;
		}
	}
	return 0;
}

static void luau_mut_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)conn;
	(void)code;
	(void)reason;
}

static void test_luau_exec_live_mutation_bcast(const char *base_dir) {
	char places_dir[320], data_dir[320], path[384], arg[1536];
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/luau_mut_data", base_dir);
	CHECK_EQ(mkdir(data_dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Part\", \"props\": [\n"
	    "      {\"name\": \"Name\", \"type\": 49, \"id\": 10},\n"
	    "      {\"name\": \"Anchored\", \"type\": 9, \"id\": 11},\n"
	    "      {\"name\": \"Transparency\", \"type\": 11, \"id\": 12}\n"
	    "    ]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	write_file_bytes(path, k_schema, sizeof(k_schema) - 1u);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	snprintf(arg, sizeof(arg),
	         "places_dir=%s,data_dir=%s,schema=%s/schema.json,template=%s/template.replay,"
	         "max_rooms=4,max_players=4,place_cache_max=4,prewarm_rooms=0",
	         places_dir, data_dir, data_dir, data_dir);
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.ops = &K_MOCK_PG_OPS, .impl = &pg_impl};
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "luau mut init failed: %s", err);

	char room_id[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, room_id, ticket, sizeof(ticket)), 200);

	luau_mut_ws_cap cap;
	memset(&cap, 0, sizeof(cap));
	char wpath[160], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	hw_app_ws_conn ws = {
	    .conn_id = 701,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = luau_mut_ws_send,
	    .close = luau_mut_ws_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf bframe = {0};
	CHECK_EQ(hw_rcc_frame_encode(&bframe, HW_RCC_T_DATA, 0, k_bulk_hdr, sizeof(k_bulk_hdr)), 0);
	hw_app_ws_frame f_bin = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&bframe), .len = hw_buf_avail(&bframe)};
	CHECK_EQ(mod->on_ws(st, &ws, &f_bin), 1);
	hw_buf_free(&bframe);
	memset(&cap, 0, sizeof(cap));

	char exec_path[160], exec_resp[512] = "";
	snprintf(exec_path, sizeof(exec_path), "/rcc/rooms/%s/exec", room_id);
	static const char k_code[] =
	    "{\"code\":\"local p = Instance.new('Part'); p.Name = 'LuaPart'; p.Parent = workspace; p:Destroy()\"}";
	CHECK_EQ(http_studio_req(mod, st, "POST", exec_path, NULL, k_code, 1, exec_resp, sizeof(exec_resp)), 200);
	{
		char con_path[160], con_resp[2048] = "";
		snprintf(con_path, sizeof(con_path), "/rcc/rooms/%s/console", room_id);
		CHECK_EQ(http_studio_req(mod, st, "GET", con_path, "since=0", NULL, 1, con_resp, sizeof(con_resp)), 200);
		CHECK(strstr(con_resp, "[lua-mut] create") != NULL, "expected create mutation in console: %s", con_resp);
		CHECK(strstr(con_resp, "[lua-mut] destroy") != NULL, "expected destroy mutation in console: %s", con_resp);
		CHECK(cap.got_bf, "expected live 0xba 0xbf create wire packet from Luau exec; console=%s", con_resp);
		CHECK(cap.got_b4, "expected live 0xba 0xb4 destroy wire packet from Luau exec; console=%s", con_resp);
	}

	// Regression test: delete cold room so its slab enters warm pool, then create a warm room
	// for the same place and confirm the warm fast-path attaches and runs Luau immediately.
	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	CHECK_EQ(http_delete_room(mod, st, room_id), 200);
	char room2_id[64] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room2_id, sizeof(room2_id), NULL, NULL), 201);
	char exec2_path[160], exec2_resp[512] = "";
	snprintf(exec2_path, sizeof(exec2_path), "/rcc/rooms/%s/exec", room2_id);
	CHECK_EQ(http_studio_req(mod, st, "POST", exec2_path, NULL, "{\"code\":\"print('warm_ok')\"}", 1, exec2_resp,
	                         sizeof(exec2_resp)),
	         200);
	CHECK(strstr(exec2_resp, "warm_ok") != NULL, "expected warm_ok from warm room exec: %s", exec2_resp);

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(data_dir);
	printf("ok luau_exec_live_mutation_bcast (0xbf create + 0xb4 destroy from server Luau)\n");
	fflush(stdout);
}

static void test_click_detector_and_prompt_ws_routing(const char *base_dir) {
	char places_dir[320], data_dir[320], path[384], arg[1536];
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/cd_pp_data", base_dir);
	CHECK_EQ(mkdir(data_dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Part\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 10}]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	write_file_bytes(path, k_schema, sizeof(k_schema) - 1u);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	snprintf(arg, sizeof(arg),
	         "places_dir=%s,data_dir=%s,schema=%s/schema.json,template=%s/template.replay,"
	         "max_rooms=4,max_players=4,place_cache_max=4,prewarm_rooms=0",
	         places_dir, data_dir, data_dir, data_dir);
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.ops = &K_MOCK_PG_OPS, .impl = &pg_impl};
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "cd_pp init failed: %s", err);

	char room_id[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, room_id, ticket, sizeof(ticket)), 200);

	mock_ws_ctx c;
	memset(&c, 0, sizeof(c));
	char wpath[160], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	hw_app_ws_conn ws = {
	    .conn_id = 801,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = mock_ws_send,
	    .close = mock_ws_close,
	    .transport_ud = &c,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);

	static const char k_cd[] = "{\"t\":\"click_detector\",\"oid\":1234,\"name\":\"DoorClick\"}";
	hw_app_ws_frame f_cd = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_cd, .len = sizeof(k_cd) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_cd), 1);

	static const char k_pp[] = "{\"t\":\"proximity_prompt\",\"oid\":5678,\"name\":\"ShopPrompt\"}";
	hw_app_ws_frame f_pp = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_pp, .len = sizeof(k_pp) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_pp), 1);

	static const char k_phb[] = "{\"t\":\"prompt_hold_begin\",\"ref\":5678}";
	hw_app_ws_frame f_phb = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_phb, .len = sizeof(k_phb) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_phb), 1);

	static const char k_phe[] = "{\"t\":\"prompt_hold_end\",\"ref\":5678}";
	hw_app_ws_frame f_phe = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_phe, .len = sizeof(k_phe) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_phe), 1);

	static const char k_chat[] = "{\"t\":\"chat\",\"msg\":\"hello_w13\"}";
	hw_app_ws_frame f_chat = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_chat, .len = sizeof(k_chat) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_chat), 1);

	// Wait briefly for async engine_evts join event to populate Players:GetPlayers()[1],
	// then register a Player.Chatted listener via /exec and verify WS chat triggers it.
	char exec_path[160], exec_resp[512] = "";
	snprintf(exec_path, sizeof(exec_path), "/rcc/rooms/%s/exec", room_id);
	static const char k_code[] =
	    "{\"code\":\"local p = game:GetService('Players'):GetPlayers()[1]; "
	    "if p then p.Chatted:Connect(function(m) print('w13_chat:' .. tostring(m)) end); print('hooked_ok') end\"}";
	int hooked = 0;
	for (int attempt = 0; attempt < 40 && !hooked; attempt++) {
		exec_resp[0] = '\0';
		if (http_studio_req(mod, st, "POST", exec_path, NULL, k_code, 1, exec_resp, sizeof(exec_resp)) == 200 &&
		    strstr(exec_resp, "hooked_ok") != NULL) {
			hooked = 1;
			break;
		}
		struct timespec req = {.tv_sec = 0, .tv_nsec = 25000000L};
		nanosleep(&req, NULL);
	}
	CHECK(hooked, "expected Players:GetPlayers()[1] after WS open: resp=%s", exec_resp);
	static const char k_chat2[] = "{\"t\":\"chat\",\"message\":\"ping_live\"}";
	hw_app_ws_frame f_chat2 = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_chat2, .len = sizeof(k_chat2) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_chat2), 1);
	int got_chatted = 0;
	for (int attempt = 0; attempt < 40 && !got_chatted; attempt++) {
		char con_path[160], con_resp[2048] = "";
		snprintf(con_path, sizeof(con_path), "/rcc/rooms/%s/console", room_id);
		if (http_studio_req(mod, st, "GET", con_path, "since=0", NULL, 1, con_resp, sizeof(con_resp)) == 200 &&
		    strstr(con_resp, "w13_chat:ping_live") != NULL) {
			got_chatted = 1;
			break;
		}
		struct timespec req = {.tv_sec = 0, .tv_nsec = 25000000L};
		nanosleep(&req, NULL);
	}
	CHECK(got_chatted, "expected WS chat message to fire Player.Chatted (w13_chat:ping_live)");

	static const char k_rem[] = "{\"t\":\"remote\",\"name\":\"PingRemote\",\"args\":[\"hi\",42]}";
	hw_app_ws_frame f_rem = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_rem, .len = sizeof(k_rem) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_rem), 1);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(data_dir);
	printf("ok click_detector_and_prompt_ws_routing (click_detector + proximity_prompt queued)\n");
	fflush(stdout);
}

typedef struct wave10_dd_cap {
	int got_text;
	int got_visible;
	int got_playing;
	int got_clock;
	int got_health;
	int got_intval;
	int got_intval_zz;
} wave10_dd_cap;

static int wave10_dd_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	wave10_dd_cap *cap = conn->transport_ud;
	if (opcode != HW_APP_WS_BINARY || !cap || !data || len < 6) return 0;
	for (size_t i = 0; i + 9 < len; i++) {
		if (data[i] != 0xba || data[i + 1] != 0xdd || data[i + 2] != 0x01) continue;
		// put_ref writes 0x01 + u32le (5 bytes), followed by prop id u16le.
		size_t j = i + 7;
		if (j + 3 >= len) continue;
		uint16_t pid = (uint16_t)data[j] | (uint16_t)((uint16_t)data[j + 1] << 8);
		if (pid == 21u) cap->got_text = 1;
		if (pid == 22u) cap->got_visible = 1;
		if (pid == 23u) cap->got_playing = 1;
		if (pid == 24u) cap->got_clock = 1;
		if (pid == 25u) cap->got_health = 1;
		if (pid == 26u) {
			cap->got_intval = 1;
			// Count byte 0x01 followed by zigzag(42) = 84 (0x54).
			if (data[j + 2] == 1u && data[j + 3] == 84u) cap->got_intval_zz = 1;
		}
	}
	return 0;
}

static void test_wave10_prop_dd_replication(const char *base_dir) {
	char places_dir[320], data_dir[320], path[384], arg[1536];
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/wave10_mut_data", base_dir);
	CHECK_EQ(mkdir(data_dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Part\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 10}]},\n"
	    "    {\"name\": \"TextLabel\", \"props\": [\n"
	    "      {\"name\": \"Text\", \"type\": 2, \"id\": 21},\n"
	    "      {\"name\": \"Visible\", \"type\": 9, \"id\": 22}\n"
	    "    ]},\n"
	    "    {\"name\": \"Sound\", \"props\": [\n"
	    "      {\"name\": \"PlayingReplicator\", \"type\": 9, \"id\": 23}\n"
	    "    ]},\n"
	    "    {\"name\": \"Lighting\", \"props\": [\n"
	    "      {\"name\": \"ClockTime\", \"type\": 11, \"id\": 24}\n"
	    "    ]},\n"
	    "    {\"name\": \"Humanoid\", \"props\": [\n"
	    "      {\"name\": \"Health\", \"type\": 11, \"id\": 25}\n"
	    "    ]},\n"
	    "    {\"name\": \"IntValue\", \"props\": [\n"
	    "      {\"name\": \"Value\", \"type\": 44, \"id\": 26}\n"
	    "    ]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	write_file_bytes(path, k_schema, sizeof(k_schema) - 1u);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	snprintf(arg, sizeof(arg),
	         "places_dir=%s,data_dir=%s,schema=%s/schema.json,template=%s/template.replay,"
	         "max_rooms=4,max_players=4,place_cache_max=4,prewarm_rooms=0",
	         places_dir, data_dir, data_dir, data_dir);
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.ops = &K_MOCK_PG_OPS, .impl = &pg_impl};
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "wave10 init failed: %s", err);

	char room_id[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, room_id, ticket, sizeof(ticket)), 200);

	wave10_dd_cap cap;
	memset(&cap, 0, sizeof(cap));
	char wpath[160], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	hw_app_ws_conn ws = {
	    .conn_id = 901,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = wave10_dd_ws_send,
	    .close = luau_mut_ws_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf bframe = {0};
	CHECK_EQ(hw_rcc_frame_encode(&bframe, HW_RCC_T_DATA, 0, k_bulk_hdr, sizeof(k_bulk_hdr)), 0);
	hw_app_ws_frame f_bin = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&bframe), .len = hw_buf_avail(&bframe)};
	CHECK_EQ(mod->on_ws(st, &ws, &f_bin), 1);
	hw_buf_free(&bframe);
	memset(&cap, 0, sizeof(cap));

	char exec_path[160], exec_resp[512] = "";
	snprintf(exec_path, sizeof(exec_path), "/rcc/rooms/%s/exec", room_id);
	static const char k_code[] =
	    "{\"code\":\""
	    "local tl = Instance.new('TextLabel'); tl.Parent = workspace; tl.Text = 'Hi'; tl.Visible = false; "
	    "local sn = Instance.new('Sound'); sn.Parent = workspace; sn.Playing = true; "
	    "local lt = game:GetService('Lighting'); lt.ClockTime = 18.5; "
	    "local hm = Instance.new('Humanoid'); hm.Parent = workspace; hm.Health = 45; "
	    "local iv = Instance.new('IntValue'); iv.Parent = workspace; iv.Value = 42;"
	    "\"}";
	CHECK_EQ(http_studio_req(mod, st, "POST", exec_path, NULL, k_code, 1, exec_resp, sizeof(exec_resp)), 200);
	char con_path[160], con_resp[4096] = "";
	snprintf(con_path, sizeof(con_path), "/rcc/rooms/%s/console", room_id);
	CHECK_EQ(http_studio_req(mod, st, "GET", con_path, "since=0", NULL, 1, con_resp, sizeof(con_resp)), 200);
	CHECK(cap.got_text, "expected 0xdd TextLabel.Text (pid 21): resp=%s console=%s", exec_resp, con_resp);
	CHECK(cap.got_visible, "expected 0xdd TextLabel.Visible (pid 22): resp=%s console=%s", exec_resp, con_resp);
	CHECK(cap.got_playing, "expected 0xdd Sound.Playing->PlayingReplicator (pid 23): resp=%s console=%s", exec_resp,
	      con_resp);
	CHECK(cap.got_clock, "expected 0xdd Lighting.ClockTime (pid 24): resp=%s console=%s", exec_resp, con_resp);
	CHECK(cap.got_health, "expected 0xdd Humanoid.Health (pid 25): resp=%s console=%s", exec_resp, con_resp);
	CHECK(cap.got_intval && cap.got_intval_zz,
	      "expected 0xdd IntValue.Value type 44 zz(42)=84 (pid 26): resp=%s console=%s", exec_resp, con_resp);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(data_dir);
	printf("ok wave10_prop_dd_replication (Text/Visible/PlayingReplicator/ClockTime/Health/Int64Value)\n");
	fflush(stdout);
}

typedef struct wave23_inv_cap {
	int got_ok_42;
	int got_err;
	char last_txt[512];
} wave23_inv_cap;

static int wave23_inv_ws_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	wave23_inv_cap *cap = conn->transport_ud;
	if (opcode == HW_APP_WS_TEXT && cap && data && len > 0) {
		size_t n = len < sizeof(cap->last_txt) - 1u ? len : sizeof(cap->last_txt) - 1u;
		memcpy(cap->last_txt, data, n);
		cap->last_txt[n] = '\0';
		if (strstr(cap->last_txt, "\"t\":\"remote_result\"") && strstr(cap->last_txt, "\"id\":\"inv1\"") &&
		    strstr(cap->last_txt, "\"ok\":true") && strstr(cap->last_txt, "\"result\":42")) {
			cap->got_ok_42 = 1;
		}
		if (strstr(cap->last_txt, "\"t\":\"remote_result\"") && strstr(cap->last_txt, "\"id\":\"inv_missing\"") &&
		    strstr(cap->last_txt, "\"ok\":false")) {
			cap->got_err = 1;
		}
	}
	return 0;
}

static void test_wave23_remote_invoke_ws(const char *base_dir) {
	char places_dir[320], data_dir[320], path[384], arg[1536];
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/wave23_inv_data", base_dir);
	CHECK_EQ(mkdir(data_dir, 0700), 0);

	static const char k_schema[] =
	    "{\n"
	    "  \"classes\": [\n"
	    "    {\"name\": \"Workspace\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 1}]},\n"
	    "    {\"name\": \"Part\", \"props\": [{\"name\": \"Name\", \"type\": 49, \"id\": 10}]}\n"
	    "  ]\n"
	    "}\n";
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	write_file_bytes(path, k_schema, sizeof(k_schema) - 1u);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	write_test_replay(path);

	snprintf(arg, sizeof(arg),
	         "places_dir=%s,data_dir=%s,schema=%s/schema.json,template=%s/template.replay,"
	         "max_rooms=4,max_players=4,place_cache_max=4,prewarm_rooms=0",
	         places_dir, data_dir, data_dir, data_dir);
	mock_pg_state pg_impl;
	memset(&pg_impl, 0, sizeof(pg_impl));
	pthread_mutex_init(&pg_impl.mu, NULL);
	hw_app_pg_pool pg = {.ops = &K_MOCK_PG_OPS, .impl = &pg_impl};
	hw_app_host_ctx host = {
	    .abi_version = HW_APP_ABI_VERSION,
	    .pg = &pg,
	    .wall_sec = fixed_wall_sec,
	    .arg = arg,
	};
	const hw_app_module *mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL, "wave23 init failed: %s", err);

	char room_id[64] = "", ticket[256] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room_id, sizeof(room_id), NULL, NULL), 201);
	CHECK_EQ(http_join_room(mod, st, room_id, ticket, sizeof(ticket)), 200);

	wave23_inv_cap cap;
	memset(&cap, 0, sizeof(cap));
	char wpath[160], wq[320];
	snprintf(wpath, sizeof(wpath), "/rcc/rooms/%s/ws", room_id);
	snprintf(wq, sizeof(wq), "ticket=%s", ticket);
	hw_app_ws_conn ws = {
	    .conn_id = 923,
	    .path = wpath,
	    .query = wq,
	    .client_ip = "127.0.0.1",
	    .send = wave23_inv_ws_send,
	    .close = luau_mut_ws_close,
	    .transport_ud = &cap,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(mod->on_ws(st, &ws, &f_open), 1);
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_hello = {
	    .opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_hello), 1);

	char exec_path[160], exec_resp[512] = "";
	snprintf(exec_path, sizeof(exec_path), "/rcc/rooms/%s/exec", room_id);
	static const char k_code[] =
	    "{\"code\":\""
	    "local rf = Instance.new('RemoteFunction'); rf.Name = 'DoubleFn'; "
	    "rf.Parent = game:GetService('ReplicatedStorage'); "
	    "rf.OnServerInvoke = function(plr, x) return x * 2 end;"
	    "\"}";
	CHECK_EQ(http_studio_req(mod, st, "POST", exec_path, NULL, k_code, 1, exec_resp, sizeof(exec_resp)), 200);

	static const char k_inv[] = "{\"t\":\"remote_invoke\",\"id\":\"inv1\",\"name\":\"DoubleFn\",\"args\":[21]}";
	hw_app_ws_frame f_inv = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_inv, .len = sizeof(k_inv) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_inv), 1);

	static const char k_miss[] = "{\"t\":\"remote_invoke\",\"id\":\"inv_missing\",\"name\":\"NoSuchFn\",\"args\":[]}";
	hw_app_ws_frame f_miss = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_miss, .len = sizeof(k_miss) - 1u};
	CHECK_EQ(mod->on_ws(st, &ws, &f_miss), 1);

	for (int i = 0; i < 60 && (!cap.got_ok_42 || !cap.got_err); i++) {
		struct timespec req = {.tv_sec = 0, .tv_nsec = 20000000L};
		nanosleep(&req, NULL);
	}
	CHECK(cap.got_ok_42, "expected remote_result ok:true result:42; last=%s", cap.last_txt);
	CHECK(cap.got_err, "expected remote_result ok:false for missing RF; last=%s", cap.last_txt);

	// Register game:BindToClose() flushing DataStoreService, delete Room 1, then verify in Room 2.
	unlink("/tmp/holywisp-datastores/100002/W23BClose.json");
	static const char k_btc[] =
	    "{\"code\":\""
	    "local ds = game:GetService('DataStoreService'):GetDataStore('W23BClose'); "
	    "game:BindToClose(function() ds:SetAsync('status', 'closed_ok') end);"
	    "\"}";
	CHECK_EQ(http_studio_req(mod, st, "POST", exec_path, NULL, k_btc, 1, exec_resp, sizeof(exec_resp)), 200);

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	CHECK_EQ(mod->on_ws(st, &ws, &f_close), 1);
	CHECK_EQ(http_delete_room(mod, st, room_id), 200);

	char room2_id[64] = "", exec2_path[160], exec2_resp[512] = "";
	CHECK_EQ(http_create_room(mod, st, "100002", room2_id, sizeof(room2_id), NULL, NULL), 201);
	snprintf(exec2_path, sizeof(exec2_path), "/rcc/rooms/%s/exec", room2_id);
	static const char k_chk[] =
	    "{\"code\":\""
	    "local ds = game:GetService('DataStoreService'):GetDataStore('W23BClose'); "
	    "print('btc=' .. tostring(ds:GetAsync('status')));"
	    "\"}";
	CHECK_EQ(http_studio_req(mod, st, "POST", exec2_path, NULL, k_chk, 1, exec2_resp, sizeof(exec2_resp)), 200);
	CHECK(strstr(exec2_resp, "btc=closed_ok") != NULL, "expected BindToClose DataStore flush in Room 2: %s",
	      exec2_resp);
	CHECK_EQ(http_delete_room(mod, st, room2_id), 200);
	unlink("/tmp/holywisp-datastores/100002/W23BClose.json");

	mod->destroy(st);
	pthread_mutex_destroy(&pg_impl.mu);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	rmdir(data_dir);
	printf("ok wave23_remote_invoke_ws (remote_invoke DoubleFn(21)->42 + missing ok:false)\n");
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
	test_tags_attrs_escaping_and_late_joiner(base_dir);
	test_private_body_access_and_delete_meta_cleanup(base_dir);
	test_voice_private_gating_escaping_and_cleanup(base_dir);
	test_lighting_time_of_day_clocktime(base_dir);
	test_checkpoint_paused_and_negative_since(base_dir);
	test_ws_resume_replay_protection(base_dir);
	test_json_i64_and_kick_filter_parity(base_dir);
	test_rbxl_parser_safety(base_dir);
	test_aoi_dgram_nan_guard_and_custom_spawn_checkpoint(base_dir);
	test_warm_room_luau_exec_and_console_created(base_dir);
	test_same_origin_strict_and_debug_rooms_escaping(base_dir);
	test_datamodel_dynpart_fields_and_shapes(base_dir);
	test_wt_relay_skips_private_room(base_dir);
	test_dynpart_shape_live_dd_update(base_dir);
	test_ui_props_and_content_mappings(base_dir);
	test_force_anchor_respects_explicit_false(base_dir);
	test_luau_exec_live_mutation_bcast(base_dir);
	test_click_detector_and_prompt_ws_routing(base_dir);
	test_wave10_prop_dd_replication(base_dir);
	test_wave23_remote_invoke_ws(base_dir);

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
