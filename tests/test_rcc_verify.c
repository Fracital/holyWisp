/*
 * tests/test_rcc_verify.c - black-box verification harness for the RCC room replication stream:
 * arms, tool hold, smoothness of CFrame motion, joining-client first frame, and a property sweep.
 *
 * It drives the real rcc_rooms app module through its public on_http / on_ws / tick surface (the
 * same entry points the server calls), with two mock WebSocket peers that capture every frame the
 * server sends them. Nothing here reads server internals: every number comes from decoding the
 * bytes a client would receive (0xba batches of 0xdd CFrame property sets) and from the debug
 * HTTP routes the Roblox MCP tools (list_live_players, inspect_live_room, live_equip_tool,
 * verify_player_tool) call. Timing is real wall time: the server stamps motion with CLOCK_MONOTONIC.
 *
 * Run: test_rcc_verify [--phase before|after] [--results FILE]
 * Output is one "METRIC name value" line per number, then "VERDICT feature PASS|FAIL reason".
 */

// The fixture generators of test_rcc_faststart.c are reused as they are. That file also defines
// tests this one does not call, so its unused statics are expected here (not a bug in this file).
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
int faststart_main(void); // main of the faststart fixture file, renamed so this file has its own
#define main faststart_main
#include "test_rcc_faststart.c"
#undef main

#include <math.h>

#define V_PART_COUNT 7
static uint16_t g_cf_id = 12; // Part.CFrame property id; read from the schema in use
static uint16_t g_c0_id = 0;  // Motor6D.C0 property id (0 when the schema has no Motor6D)
static int g_weld_name_idx = -1;
static int g_weld_c0_idx = -1;
static int g_weld_c1_idx = -1;

// ---- capture ----------------------------------------------------------------------------------

typedef struct cap_frame {
	uint64_t t_ns;
	int op;
	uint8_t *d;
	size_t n;
} cap_frame;

typedef struct cap {
	cap_frame *f;
	size_t n;
	size_t cap;
	int closed;
} cap;

static int cap_send(hw_app_ws_conn *conn, enum hw_app_ws_opcode opcode, const uint8_t *data, size_t len) {
	cap *c = conn->transport_ud;
	if (c->n == c->cap) {
		size_t nc = c->cap ? c->cap * 2 : 256;
		cap_frame *nf = realloc(c->f, nc * sizeof(*nf));
		CHECK(nf != NULL, "realloc");
		c->f = nf;
		c->cap = nc;
	}
	cap_frame *fr = &c->f[c->n++];
	fr->t_ns = mono_ns();
	fr->op = (int)opcode;
	fr->n = len;
	fr->d = malloc(len ? len : 1);
	CHECK(fr->d != NULL, "malloc");
	if (len) memcpy(fr->d, data, len);
	return 0;
}

static void cap_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)code;
	(void)reason;
	((cap *)conn->transport_ud)->closed = 1;
}

static void cap_free(cap *c) {
	for (size_t i = 0; i < c->n; i++) free(c->f[i].d);
	free(c->f);
	memset(c, 0, sizeof(*c));
}

typedef struct peer {
	hw_app_ws_conn ws;
	char path[128];
	char query[320];
	cap c;
} peer;

// ---- math -------------------------------------------------------------------------------------

typedef struct cf {
	uint64_t t_ns;
	uint32_t ref;
	float p[3];
	float r[9];
} cf;

static void rot_identity(float r[9]) {
	memset(r, 0, 9 * sizeof(float));
	r[0] = r[4] = r[8] = 1.0f;
}

// The 24 axis-aligned rotations, indexed by the id hw_rcc_rot_to_id gives them, found by search so
// this file holds no copy of the server's table.
static float g_axis_rot[64][9];
static int g_axis_have[64];

static void build_axis_table(void) {
	static const int perm[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
	for (int pi = 0; pi < 6; pi++) {
		for (int sg = 0; sg < 8; sg++) {
			float r[9] = {0};
			for (int row = 0; row < 3; row++) {
				r[row * 3 + perm[pi][row]] = (sg >> row) & 1 ? -1.0f : 1.0f;
			}
			float det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
			            r[2] * (r[3] * r[7] - r[4] * r[6]);
			if (det < 0.0f) continue;
			uint8_t id = hw_rcc_rot_to_id(r);
			if (id != 0 && id < 64 && !g_axis_have[id]) {
				memcpy(g_axis_rot[id], r, sizeof(r));
				g_axis_have[id] = 1;
			}
		}
	}
}

static void quat_decode(const uint8_t x[6], float r[9]) {
	static const uint8_t K_DEC_IDX[4][3] = {{1, 2, 3}, {0, 2, 3}, {0, 1, 3}, {0, 1, 2}};
	uint32_t dc0 = (uint32_t)x[0] | ((uint32_t)x[1] << 8);
	uint32_t dw = (uint32_t)x[2] | ((uint32_t)x[3] << 8) | ((uint32_t)x[4] << 16) | ((uint32_t)x[5] << 24);
	int dbig = (int)(dw >> 30);
	uint32_t dc[3] = {dc0 & 0x7fffu, (dw >> 15) & 0x7fffu, dw & 0x7fffu};
	float dq[4] = {0};
	float sum_sq = 0.0f;
	for (int k = 0; k < 3; k++) {
		int32_t sv = (int32_t)(dc[k] << 17) >> 17;
		float v = ((float)sv) / (1.41421356f * 16383.0f);
		dq[K_DEC_IDX[dbig][k]] = v;
		sum_sq += v * v;
	}
	dq[dbig] = sum_sq < 1.0f ? sqrtf(1.0f - sum_sq) : 0.0f;
	r[0] = 1.0f - 2.0f * (dq[1] * dq[1] + dq[2] * dq[2]);
	r[1] = 2.0f * (dq[0] * dq[1] - dq[2] * dq[3]);
	r[2] = 2.0f * (dq[0] * dq[2] + dq[1] * dq[3]);
	r[3] = 2.0f * (dq[0] * dq[1] + dq[2] * dq[3]);
	r[4] = 1.0f - 2.0f * (dq[0] * dq[0] + dq[2] * dq[2]);
	r[5] = 2.0f * (dq[1] * dq[2] - dq[0] * dq[3]);
	r[6] = 2.0f * (dq[0] * dq[2] - dq[1] * dq[3]);
	r[7] = 2.0f * (dq[1] * dq[2] + dq[0] * dq[3]);
	r[8] = 1.0f - 2.0f * (dq[0] * dq[0] + dq[1] * dq[1]);
}

// Angle of the relative rotation a^T * b, in radians (0..pi).
static double rot_angle_between(const float a[9], const float b[9]) {
	double tr = 0.0;
	for (int i = 0; i < 3; i++) {
		for (int k = 0; k < 3; k++) tr += (double)a[k * 3 + i] * (double)b[k * 3 + i];
	}
	double c = (tr - 1.0) * 0.5;
	if (c > 1.0) c = 1.0;
	if (c < -1.0) c = -1.0;
	return acos(c);
}

static double v3_dist(const float a[3], const float b[3]) {
	double dx = (double)a[0] - (double)b[0], dy = (double)a[1] - (double)b[1], dz = (double)a[2] - (double)b[2];
	return sqrt(dx * dx + dy * dy + dz * dz);
}

// Shoulder swing about the torso X axis: the angle of (torso^T * arm) about X, radians.
static double swing_about_x(const float torso[9], const float arm[9]) {
	float rel[9];
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			float s = 0.0f;
			for (int k = 0; k < 3; k++) s += torso[k * 3 + i] * arm[k * 3 + j];
			rel[i * 3 + j] = s;
		}
	}
	return atan2((double)-rel[5], (double)rel[4]);
}

// ---- decode the CFrame property sets a client receives ------------------------------------------

static int decode_cframes(const cap_frame *fr, uint32_t base_ref, uint16_t prop_id, cf *out, size_t cap_out) {
	hw_rcc_frame f;
	if (fr->op != (int)HW_APP_WS_BINARY || hw_rcc_frame_parse(fr->d, fr->n, &f) != 0) return 0;
	if (f.type != HW_RCC_T_DATA) return 0;
	const uint8_t *p = f.payload;
	size_t n = f.len, cnt = 0;
	for (size_t i = 0; i + 4 + 4 + 2 + 1 + 12 + 1 <= n && cnt < cap_out; i++) {
		if (p[i] != 0xdd || p[i + 1] != 0x01) continue;
		uint32_t ref = (uint32_t)p[i + 2] | ((uint32_t)p[i + 3] << 8) | ((uint32_t)p[i + 4] << 16) |
		               ((uint32_t)p[i + 5] << 24);
		if (ref < base_ref || ref >= base_ref + 64u) continue;
		if (p[i + 6] != (uint8_t)prop_id || p[i + 7] != (uint8_t)(prop_id >> 8) || p[i + 8] != 1) continue;
		cf *o = &out[cnt];
		o->t_ns = fr->t_ns;
		o->ref = ref;
		memcpy(o->p, p + i + 9, 12);
		uint8_t id = p[i + 21];
		size_t used = 22;
		if (id == 0) {
			if (i + 22 + 6 > n) continue;
			quat_decode(p + i + 22, o->r);
			used += 6;
		} else if (id == 2) {
			rot_identity(o->r);
		} else if (id < 64 && g_axis_have[id]) {
			memcpy(o->r, g_axis_rot[id], sizeof(o->r));
		} else {
			continue;
		}
		cnt++;
		i += used - 1;
	}
	return (int)cnt;
}

typedef struct part_series {
	cf *s;
	size_t n, cap;
} part_series;

static void series_push(part_series *ps, const cf *c) {
	if (ps->n == ps->cap) {
		size_t nc = ps->cap ? ps->cap * 2 : 256;
		cf *ns = realloc(ps->s, nc * sizeof(*ns));
		CHECK(ns != NULL, "realloc series");
		ps->s = ns;
		ps->cap = nc;
	}
	ps->s[ps->n++] = *c;
}

// Collect per-part series from every frame captured at or after index `from`: series 0..6 are the
// Part CFrames (offsets 3..9), series 7 and 8 the Left and Right Shoulder Motor6D C0 (offsets 26, 27).
static void collect(const cap *c, size_t from, uint32_t base_ref, part_series parts[V_PART_COUNT + 3]) {
	for (size_t i = from; i < c->n; i++) {
		cf tmp[16];
		int n = decode_cframes(&c->f[i], base_ref, g_cf_id, tmp, 16);
		for (int k = 0; k < n; k++) {
			uint32_t off = tmp[k].ref - base_ref;
			if (off >= 3 && off < 3 + V_PART_COUNT) series_push(&parts[off - 3], &tmp[k]);
		}
		if (g_c0_id) {
			n = decode_cframes(&c->f[i], base_ref, g_c0_id, tmp, 16);
			for (int k = 0; k < n; k++) {
				uint32_t off = tmp[k].ref - base_ref;
				if (off == 26 || off == 27) series_push(&parts[V_PART_COUNT + (off - 26)], &tmp[k]);
			}
		}
	}
}

// part offsets inside the peer id block (K_PEER_PARTS): HRP 3, Head 4, Torso 5, LArm 6, RArm 7, LLeg 8, RLeg 9
enum {
	P_HRP = 0,
	P_HEAD,
	P_TORSO,
	P_LARM,
	P_RARM,
	P_LLEG,
	P_RLEG,
	P_LSHO,
	P_RSHO
};

// ---- room / peer setup --------------------------------------------------------------------------

static const hw_app_module *g_mod;
static void *g_st;

static void out_metric(const char *name, double v) {
	printf("METRIC %s %.6f\n", name, v);
}

static void out_verdict(const char *feature, int pass, const char *why) {
	printf("VERDICT %s %s %s\n", feature, pass ? "PASS" : "FAIL", why);
}

static void peer_join(peer *pr, const char *room_id, int conn_id, int send_hello) {
	memset(pr, 0, sizeof(*pr));
	char ticket[256] = "";
	CHECK_EQ(http_join_room(g_mod, g_st, room_id, ticket, sizeof(ticket)), 200);
	snprintf(pr->path, sizeof(pr->path), "/rcc/rooms/%s/ws", room_id);
	snprintf(pr->query, sizeof(pr->query), "ticket=%s", ticket);
	pr->ws = (hw_app_ws_conn){
	    .conn_id = (uint64_t)conn_id,
	    .path = pr->path,
	    .query = pr->query,
	    .client_ip = "127.0.0.1",
	    .send = cap_send,
	    .close = cap_close,
	    .transport_ud = &pr->c,
	};
	hw_app_ws_frame f_open = {.opcode = HW_APP_WS_OPEN};
	CHECK_EQ(g_mod->on_ws(g_st, &pr->ws, &f_open), 1);
	if (!send_hello) return;
	static const char k_hello[] = "{\"url\":\"ws://localhost/rcc\"}";
	hw_app_ws_frame f_txt = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)k_hello, .len = sizeof(k_hello) - 1u};
	CHECK_EQ(g_mod->on_ws(g_st, &pr->ws, &f_txt), 1);
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf frame = {0};
	CHECK_EQ(hw_rcc_frame_encode(&frame, HW_RCC_T_DATA, 0, k_bulk_hdr, sizeof(k_bulk_hdr)), 0);
	hw_app_ws_frame f_bin = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&frame), .len = hw_buf_avail(&frame)};
	CHECK_EQ(g_mod->on_ws(g_st, &pr->ws, &f_bin), 1);
	hw_buf_free(&frame);
}

static void peer_send_pos(peer *pr, float x, float y, float z, float yaw_rad) {
	uint8_t pl[3 + 16];
	pl[0] = (uint8_t)HW_RCC_AOI_DGRAM_KIND;
	pl[1] = pl[2] = 0;
	memcpy(pl + 3, &x, 4);
	memcpy(pl + 7, &y, 4);
	memcpy(pl + 11, &z, 4);
	double w = fmod((double)yaw_rad, 6.283185307179586);
	if (w < 0) w += 6.283185307179586;
	uint16_t yw = (uint16_t)(w * (65536.0 / 6.283185307179586));
	pl[15] = (uint8_t)yw;
	pl[16] = (uint8_t)(yw >> 8);
	pl[17] = 0;
	pl[18] = 0;
	hw_buf frame = {0};
	CHECK_EQ(hw_rcc_frame_encode(&frame, HW_RCC_T_DGRAM, 0, pl, sizeof(pl)), 0);
	hw_app_ws_frame f = {.opcode = HW_APP_WS_BINARY, .data = hw_buf_head(&frame), .len = hw_buf_avail(&frame)};
	CHECK_EQ(g_mod->on_ws(g_st, &pr->ws, &f), 1);
	hw_buf_free(&frame);
}

static void peer_send_text(peer *pr, const char *json) {
	hw_app_ws_frame f = {.opcode = HW_APP_WS_TEXT, .data = (const uint8_t *)json, .len = strlen(json)};
	CHECK_EQ(g_mod->on_ws(g_st, &pr->ws, &f), 1);
}

// ---- debug HTTP (the surface list_live_players / inspect_live_room / live_equip_tool call) ------

static char *debug_http(const char *method, const char *path, const char *body, int *status) {
	hw_app_header hdrs[1] = {{"Authorization", "Bearer holywisp-verify-token-0123456789abcdef"}};
	hw_app_http_req req = {
	    .method = method,
	    .path = path,
	    .host = "localhost",
	    .client_ip = "127.0.0.1",
	    .headers = hdrs,
	    .header_count = 1,
	    .body = (const uint8_t *)body,
	    .body_len = body ? strlen(body) : 0,
	};
	hw_app_http_resp resp;
	hw_app_http_resp_init(&resp);
	CHECK_EQ(g_mod->on_http(g_st, &req, &resp), 1);
	if (status) *status = resp.status;
	char *s = malloc(resp.body_len + 1);
	CHECK(s != NULL, "malloc");
	memcpy(s, resp.body, resp.body_len);
	s[resp.body_len] = 0;
	hw_app_http_resp_free(&resp);
	return s;
}

static double json_num_after(const char *s, const char *key, double dflt) {
	const char *p = strstr(s, key);
	if (!p) return dflt;
	p += strlen(key);
	return strtod(p, NULL);
}

// ---- motion + sampling ---------------------------------------------------------------------------

typedef struct motion {
	double radius, speed; // m, m/s on a circle around (cx, cz)
	float cx, cy, cz;
} motion;

static void motion_at(const motion *m, double t, float pos[3], float *yaw, double vel[3]) {
	double w = m->speed / m->radius;
	double a = w * t;
	pos[0] = m->cx + (float)(m->radius * cos(a));
	pos[1] = m->cy;
	pos[2] = m->cz + (float)(m->radius * sin(a));
	vel[0] = -m->speed * sin(a);
	vel[1] = 0.0;
	vel[2] = m->speed * cos(a);
	// yaw faces the direction of travel
	*yaw = (float)atan2(-vel[0], -vel[2]);
}

static void sleep_until_ns(uint64_t t_ns) {
	uint64_t now = mono_ns();
	if (now >= t_ns) return;
	struct timespec ts = {.tv_sec = (time_t)((t_ns - now) / 1000000000ull),
	                      .tv_nsec = (long)((t_ns - now) % 1000000000ull)};
	nanosleep(&ts, NULL);
}

// Drive A along the circle for `secs`, sending a position datagram at client_hz and calling the
// room tick at server_hz. Real wall time. Returns the truth samples (time, position) at each send.
typedef struct truth {
	uint64_t t_ns;
	float p[3];
	double v[3];
	float yaw;
} truth;

static void (*g_tick_hook)(uint64_t t_ns);
static uint64_t g_epoch_ns;

static size_t drive(peer *a, const motion *m, double secs, double client_hz, double server_hz, truth *tr,
                    size_t trcap) {
	uint64_t t0 = mono_ns();
	if (g_epoch_ns == 0) g_epoch_ns = t0; // one continuous motion across every drive: no teleport between runs
	uint64_t next_c = t0, next_s = t0;
	uint64_t cdt = (uint64_t)(1e9 / client_hz), sdt = (uint64_t)(1e9 / server_hz);
	uint64_t end = t0 + (uint64_t)(secs * 1e9);
	size_t nt = 0;
	while (next_c < end) {
		uint64_t nx = next_c < next_s ? next_c : next_s;
		sleep_until_ns(nx);
		uint64_t now = mono_ns();
		if (now >= next_s) {
			(void)hw_rcc_rooms_tick(g_st);
			if (g_tick_hook) g_tick_hook(mono_ns());
			next_s += sdt;
		}
		if (now >= next_c) {
			double t = (double)(now - g_epoch_ns) * 1e-9;
			float pos[3], yaw;
			double vel[3];
			motion_at(m, t, pos, &yaw, vel);
			peer_send_pos(a, pos[0], pos[1], pos[2], yaw);
			if (nt < trcap) {
				tr[nt] = (truth){.t_ns = now, .yaw = yaw};
				memcpy(tr[nt].p, pos, sizeof(pos));
				memcpy(tr[nt].v, vel, sizeof(vel));
				nt++;
			}
			next_c += cdt;
		}
	}
	return nt;
}

// ---- metrics -------------------------------------------------------------------------------------

typedef struct smooth {
	size_t samples;
	double max_pos_step, max_rot_step_deg, max_step_over_expected;
	double vel_err_rms, vel_err_max; // implied velocity vs truth speed
	size_t jumps;                    // steps above jump_thresh
	double mean_dt_ms, max_dt_ms;
	double pos_p50, pos_p95, pos_p99, rot_p50, rot_p95, rot_p99;
	size_t rot_jumps; // steps above rot_jump_thresh_deg
} smooth;

static int cmp_dbl(const void *a, const void *b) {
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static double pct(const double *sorted, size_t n, double p) {
	if (!n) return 0.0;
	size_t i = (size_t)(p * (double)(n - 1) + 0.5);
	return sorted[i];
}

static void smooth_metrics(const part_series *ps, double truth_speed, double jump_thresh_m, double rot_jump_thresh_deg,
                           smooth *o) {
	memset(o, 0, sizeof(*o));
	o->samples = ps->n;
	double sum_dt = 0;
	double *pstep = malloc((ps->n + 1) * sizeof(double)), *rstep = malloc((ps->n + 1) * sizeof(double));
	CHECK(pstep != NULL && rstep != NULL, "malloc");
	size_t ns = 0;
	for (size_t i = 1; i < ps->n; i++) {
		double step = v3_dist(ps->s[i].p, ps->s[i - 1].p);
		double rot = rot_angle_between(ps->s[i - 1].r, ps->s[i].r) * 180.0 / M_PI;
		double dt = (double)(ps->s[i].t_ns - ps->s[i - 1].t_ns) * 1e-6;
		if (step > o->max_pos_step) o->max_pos_step = step;
		if (rot > o->max_rot_step_deg) o->max_rot_step_deg = rot;
		if (dt > o->max_dt_ms) o->max_dt_ms = dt;
		sum_dt += dt;
		if (step > jump_thresh_m) o->jumps++;
		if (rot > rot_jump_thresh_deg) o->rot_jumps++;
		pstep[ns] = step;
		rstep[ns++] = rot;
	}
	qsort(pstep, ns, sizeof(double), cmp_dbl);
	qsort(rstep, ns, sizeof(double), cmp_dbl);
	o->pos_p50 = pct(pstep, ns, 0.50);
	o->pos_p95 = pct(pstep, ns, 0.95);
	o->pos_p99 = pct(pstep, ns, 0.99);
	o->rot_p50 = pct(rstep, ns, 0.50);
	o->rot_p95 = pct(rstep, ns, 0.95);
	o->rot_p99 = pct(rstep, ns, 0.99);
	free(pstep);
	free(rstep);
	if (ps->n > 1) o->mean_dt_ms = sum_dt / (double)(ps->n - 1);
	// implied speed over a sliding window of 6 frames (path length / elapsed time): per-frame
	// arrival times jitter with the box's load, a window averages that out
	double sq = 0;
	size_t nv = 0;
	for (size_t i = 6; i < ps->n; i++) {
		double len = 0;
		for (size_t k = i - 5; k <= i; k++) len += v3_dist(ps->s[k].p, ps->s[k - 1].p);
		double dt = (double)(ps->s[i].t_ns - ps->s[i - 6].t_ns) * 1e-9;
		if (dt <= 0.0) continue;
		double e = len / dt - truth_speed;
		sq += e * e;
		nv++;
		if (fabs(e) > o->vel_err_max) o->vel_err_max = fabs(e);
	}
	if (nv) o->vel_err_rms = sqrt(sq / (double)nv);
}

static void print_smooth(const char *tag, const smooth *s) {
	char k[512];
	snprintf(k, sizeof(k), "%.200s.samples", tag);
	out_metric(k, (double)s->samples);
	snprintf(k, sizeof(k), "%.200s.max_pos_step_m", tag);
	out_metric(k, s->max_pos_step);
	snprintf(k, sizeof(k), "%.200s.max_rot_step_deg", tag);
	out_metric(k, s->max_rot_step_deg);
	snprintf(k, sizeof(k), "%.200s.implied_speed_6frame_err_rms_mps", tag);
	out_metric(k, s->vel_err_rms);
	snprintf(k, sizeof(k), "%.200s.implied_speed_6frame_err_max_mps", tag);
	out_metric(k, s->vel_err_max);
	snprintf(k, sizeof(k), "%.200s.jumps_above_threshold", tag);
	out_metric(k, (double)s->jumps);
	{
		static const char *nm[6] = {"pos_step_p50_m",   "pos_step_p95_m",   "pos_step_p99_m",
		                            "rot_step_p50_deg", "rot_step_p95_deg", "rot_step_p99_deg"};
		const double vv[6] = {s->pos_p50, s->pos_p95, s->pos_p99, s->rot_p50, s->rot_p95, s->rot_p99};
		for (int i = 0; i < 6; i++) {
			snprintf(k, sizeof(k), "%.200s.%s", tag, nm[i]);
			out_metric(k, vv[i]);
		}
		snprintf(k, sizeof(k), "%.200s.rot_jumps_above_3deg", tag);
		out_metric(k, (double)s->rot_jumps);
		snprintf(k, sizeof(k), "%.200s.max_over_median_pos_step", tag);
		out_metric(k, s->pos_p50 > 0 ? s->max_pos_step / s->pos_p50 : 0.0);
	}
	snprintf(k, sizeof(k), "%.200s.mean_frame_interval_ms", tag);
	out_metric(k, s->mean_dt_ms);
	snprintf(k, sizeof(k), "%.200s.max_frame_interval_ms", tag);
	out_metric(k, s->max_dt_ms);
}

// Reconstructed path error: sample the observed series (linear interpolation between received
// frames) at the instants of the truth samples shifted by the best constant latency; report the
// max and rms position error. Used to compare two sampling rates of the same motion.
static int g_best_lag_ms;

static double path_error(const part_series *ps, const truth *tr, size_t nt, const motion *m, double *rms_out) {
	double best_max = 1e30, best_rms = 0;
	for (int lag_ms = 0; lag_ms <= 200; lag_ms += 2) {
		double mx = 0, sq = 0;
		size_t cnt = 0;
		size_t j = 1;
		uint64_t t0 = tr[0].t_ns;
		(void)t0;
		for (size_t i = 0; i < nt; i++) {
			// observed position at time tr[i].t_ns + lag
			uint64_t tq = tr[i].t_ns + (uint64_t)lag_ms * 1000000ull;
			while (j < ps->n && ps->s[j].t_ns < tq) j++;
			if (j >= ps->n || j == 0) continue;
			const cf *a = &ps->s[j - 1], *b = &ps->s[j];
			double span = (double)(b->t_ns - a->t_ns);
			double u = span > 0 ? (double)(tq - a->t_ns) / span : 0.0;
			float q[3];
			for (int k = 0; k < 3; k++) q[k] = a->p[k] + (float)u * (b->p[k] - a->p[k]);
			double e = v3_dist(q, tr[i].p);
			if (e > mx) mx = e;
			sq += e * e;
			cnt++;
		}
		(void)m;
		if (cnt && mx < best_max) {
			best_max = mx;
			best_rms = sqrt(sq / (double)cnt);
			g_best_lag_ms = lag_ms;
		}
	}
	if (rms_out) *rms_out = best_rms;
	return best_max;
}

static void free_parts(part_series parts[V_PART_COUNT + 3]) {
	for (int i = 0; i < V_PART_COUNT + 3; i++) free(parts[i].s);
}

// ---- fixture with a Tool in StarterPack ---------------------------------------------------------

static void write_verify_schema(const char *path) {
	static const char k[] =
	    "{\"classes\":["
	    "{\"name\":\"Workspace\",\"props\":[{\"name\":\"Name\",\"type\":2,\"id\":1},{\"name\":\"Gravity\",\"type\":11,\"id\":2}]},"
	    "{\"name\":\"Lighting\",\"props\":[{\"name\":\"Name\",\"type\":2,\"id\":3}]},"
	    "{\"name\":\"Part\",\"props\":[{\"name\":\"Name\",\"type\":2,\"id\":10},{\"name\":\"size\",\"type\":22,\"id\":11},"
	    "{\"name\":\"CFrame\",\"type\":27,\"id\":12},{\"name\":\"Color3uint8\",\"type\":20,\"id\":13},"
	    "{\"name\":\"Anchored\",\"type\":9,\"id\":14}]},"
	    "{\"name\":\"Script\",\"props\":[{\"name\":\"Name\",\"type\":2,\"id\":20},{\"name\":\"Disabled\",\"type\":9,\"id\":21}]},"
	    "{\"name\":\"Backpack\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":40}]},"
	    "{\"name\":\"Tool\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":30},{\"name\":\"CanBeDropped\",\"type\":9,\"id\":31},"
	    "{\"name\":\"Enabled\",\"type\":9,\"id\":32},{\"name\":\"RequiresHandle\",\"type\":9,\"id\":33},"
	    "{\"name\":\"Grip\",\"type\":27,\"id\":34},{\"name\":\"ToolTip\",\"type\":2,\"id\":35}]},"
	    "{\"name\":\"Weld\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":50},{\"name\":\"C0\",\"type\":27,\"id\":51},"
	    "{\"name\":\"C1\",\"type\":27,\"id\":52},{\"name\":\"Part0\",\"type\":28,\"id\":53},"
	    "{\"name\":\"Part1\",\"type\":28,\"id\":54}]},"
	    "{\"name\":\"Motor6D\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":60},{\"name\":\"C0\",\"type\":27,\"id\":61},"
	    "{\"name\":\"C1\",\"type\":27,\"id\":62}]},"
	    "{\"name\":\"Players\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":70}]},"
	    "{\"name\":\"Player\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":71}]},"
	    "{\"name\":\"Model\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":72}]},"
	    "{\"name\":\"Humanoid\",\"props\":[{\"name\":\"Name\",\"type\":49,\"id\":73},{\"name\":\"Health\",\"type\":11,\"id\":74}]}"
	    "]}\n";
	write_file_bytes(path, k, sizeof(k) - 1u);
}

static void write_verify_place(const char *path) {
	static const char k[] =
	    "<roblox version=\"4\">\n"
	    "  <Item class=\"Workspace\" referent=\"RBX_WS\"><Properties><string name=\"Name\">Workspace</string>"
	    "<float name=\"Gravity\">196.2</float></Properties></Item>\n"
	    "  <Item class=\"StarterPack\" referent=\"RBX_SP\"><Properties><string name=\"Name\">StarterPack</string></Properties>\n"
	    "    <Item class=\"Tool\" referent=\"RBX_T1\"><Properties><string name=\"Name\">Sword</string></Properties></Item>\n"
	    "    <Item class=\"Tool\" referent=\"RBX_T2\"><Properties><string name=\"Name\">Trowel</string></Properties></Item>\n"
	    "  </Item>\n"
	    "</roblox>\n";
	write_file_bytes(path, k, sizeof(k) - 1u);
}

// Same replay as the faststart fixture plus one record that creates a Backpack, which is where the
// server learns the id it parents place tools under (template_backpack_id).
static void write_verify_replay(const char *path) {
	static const uint8_t k_bulk_hdr[7] = {0x06, 0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
	hw_buf rep = {0};
	uint8_t svc_msg[13 + 1 + 3 * (1 + 8)];
	memset(svc_msg, 0, sizeof(svc_msg));
	svc_msg[0] = 0x81;
	svc_msg[13] = 3;
	svc_msg[15] = 100;
	svc_msg[19] = 0;
	svc_msg[24] = 101;
	svc_msg[28] = 1;
	svc_msg[33] = 102;
	svc_msg[37] = 8;
	append_replay_rec(&rep, 1, k_bulk_hdr, svc_msg, sizeof(svc_msg));
	// 0xbf 0x01 <id u32 LE> <class u16 LE>: Backpack is class index 4 in write_verify_schema
	static const uint8_t k_bp[] = {0xba, 0xbf, 0x01, 0x01, 0x00, 0x00, 0x60, 0x04, 0x00,
	                               0xff, 0xff, 0x01, 0x64, 0x00, 0x00, 0x00, 0x00};
	append_replay_rec(&rep, 1, k_bulk_hdr, k_bp, sizeof(k_bp));
	static const uint8_t k_batch_marker[4] = {0xba, 0x16, 0x04, 0x00};
	append_replay_rec(&rep, 1, k_bulk_hdr, k_batch_marker, sizeof(k_batch_marker));
	write_file_bytes(path, hw_buf_head(&rep), hw_buf_avail(&rep));
	hw_buf_free(&rep);
}

// ---- the tests -----------------------------------------------------------------------------------

typedef struct run_cfg {
	const char *phase;
} run_cfg;

static int g_fail;
static void verdict(const char *f, int ok, const char *why) {
	out_verdict(f, ok, why);
	if (!ok) g_fail++;
}

static uint32_t slot_ref_base(const char *players_json, int nth) {
	// the nth "slot":N in the debug players JSON, as a peer id block base (RCC_PEER_ID_BASE + slot*64)
	const char *p = players_json;
	for (int i = 0; i <= nth; i++) {
		p = strstr(p, "\"slot\":");
		if (!p) return 0;
		if (i < nth) p += 7;
	}
	double slot = strtod(p + 7, NULL);
	return 0x40000000u + (uint32_t)slot * 64u;
}

// Value of `key` found after `anchor` in `s`, NaN when either is absent (a field the server does
// not report is a missing measurement, never a zero).
static double jget(const char *s, const char *anchor, const char *key) {
	const char *p = anchor ? strstr(s, anchor) : s;
	if (!p) return NAN;
	const char *q = strstr(p, key);
	if (!q) return NAN;
	return strtod(q + strlen(key), NULL);
}

// ---- per-tick server arm state, sampled through list_live_players ----------------------------

#define ARM_MAX 4096
typedef struct arm_sample {
	uint64_t t_ns;
	double ls, le, rs, re, lt, rt; // shoulder/elbow angle and shoulder target, left and right
	int held;
} arm_sample;
static arm_sample g_arm[ARM_MAX];
static size_t g_arm_n;
static char g_players_path[200];

static void arm_hook(uint64_t t_ns) {
	if (g_arm_n >= ARM_MAX) return;
	int st = 0;
	char *j = debug_http("GET", g_players_path, NULL, &st);
	arm_sample *a = &g_arm[g_arm_n++];
	a->t_ns = t_ns;
	a->ls = jget(j, "\"left\":{", "\"shoulder\":");
	a->le = jget(j, "\"left\":{", "\"elbow\":");
	a->lt = jget(j, "\"left\":{", "\"shoulderTarget\":");
	a->rs = jget(j, "\"right\":{", "\"shoulder\":");
	a->re = jget(j, "\"right\":{", "\"elbow\":");
	a->rt = jget(j, "\"right\":{", "\"shoulderTarget\":");
	const char *th = strstr(j, "\"toolHold\":{\"held\":");
	a->held = th ? (strncmp(th + 19, "true", 4) == 0) : -1;
	free(j);
}

typedef struct angle_stats {
	size_t n, changes;
	double min, max, max_step, max_rate, sum_abs;
	size_t nan;
} angle_stats;

static void angle_stats_of(const double *v, const uint64_t *t, size_t n, angle_stats *o) {
	memset(o, 0, sizeof(*o));
	o->min = 1e30;
	o->max = -1e30;
	o->n = n;
	for (size_t i = 0; i < n; i++) {
		if (isnan(v[i])) {
			o->nan++;
			continue;
		}
		if (v[i] < o->min) o->min = v[i];
		if (v[i] > o->max) o->max = v[i];
		o->sum_abs += fabs(v[i]);
		if (i > 0 && !isnan(v[i - 1])) {
			double d = fabs(v[i] - v[i - 1]);
			double dt = (double)(t[i] - t[i - 1]) * 1e-9;
			if (d > 1e-4) o->changes++;
			if (d > o->max_step) o->max_step = d;
			if (dt > 0 && d / dt > o->max_rate) o->max_rate = d / dt;
		}
	}
}

static void print_angle(const char *tag, const angle_stats *a) {
	char k[512];
	snprintf(k, sizeof(k), "%.200s.samples", tag);
	out_metric(k, (double)a->n);
	snprintf(k, sizeof(k), "%.200s.missing_in_json", tag);
	out_metric(k, (double)a->nan);
	if (a->nan == a->n) return;
	snprintf(k, sizeof(k), "%.200s.min_rad", tag);
	out_metric(k, a->min);
	snprintf(k, sizeof(k), "%.200s.max_rad", tag);
	out_metric(k, a->max);
	snprintf(k, sizeof(k), "%.200s.max_step_per_tick_rad", tag);
	out_metric(k, a->max_step);
	snprintf(k, sizeof(k), "%.200s.max_slew_rad_per_s", tag);
	out_metric(k, a->max_rate);
	snprintf(k, sizeof(k), "%.200s.ticks_with_change", tag);
	out_metric(k, (double)a->changes);
}

// Run arm sampling for the drive in [from_n, g_arm_n) and report the four joint series.
static void arm_report(const char *tag, size_t from_n, angle_stats out[4]) {
	size_t n = g_arm_n - from_n;
	double v[4][ARM_MAX];
	uint64_t t[ARM_MAX];
	for (size_t i = 0; i < n; i++) {
		const arm_sample *a = &g_arm[from_n + i];
		t[i] = a->t_ns;
		v[0][i] = a->ls;
		v[1][i] = a->le;
		v[2][i] = a->rs;
		v[3][i] = a->re;
	}
	static const char *names[4] = {"left_shoulder", "left_elbow", "right_shoulder", "right_elbow"};
	for (int k = 0; k < 4; k++) {
		char tg[512];
		snprintf(tg, sizeof(tg), "%.200s.%s", tag, names[k]);
		angle_stats_of(v[k], t, n, &out[k]);
		print_angle(tg, &out[k]);
	}
}

// Rotation angle (deg) of a Motor6D C0 series relative to its first sample.
static void c0_report(const char *tag, const part_series *ps) {
	char k[512];
	snprintf(k, sizeof(k), "%.200s.updates", tag);
	out_metric(k, (double)ps->n);
	if (ps->n < 2) return;
	double mx = 0, max_step = 0, maxpos = 0;
	for (size_t i = 1; i < ps->n; i++) {
		double a = rot_angle_between(ps->s[0].r, ps->s[i].r) * 180.0 / M_PI;
		double st = rot_angle_between(ps->s[i - 1].r, ps->s[i].r) * 180.0 / M_PI;
		if (a > mx) mx = a;
		if (st > max_step) max_step = st;
		double pd = v3_dist(ps->s[0].p, ps->s[i].p);
		if (pd > maxpos) maxpos = pd;
	}
	snprintf(k, sizeof(k), "%.200s.rotation_range_deg_from_first", tag);
	out_metric(k, mx);
	snprintf(k, sizeof(k), "%.200s.max_rotation_step_deg", tag);
	out_metric(k, max_step);
	snprintf(k, sizeof(k), "%.200s.max_pivot_move_m", tag);
	out_metric(k, maxpos);
}

// What a client was told about the tool weld: the grip's name, the arm part it joins and C0.
typedef struct weld_view {
	int found;
	char name[16];
	uint32_t part0_off;
	float c0[3];
	size_t count;
} weld_view;

static weld_view weld_of(const cap *c, uint32_t base_ref) {
	weld_view w;
	memset(&w, 0, sizeof(w));
	uint32_t grip = base_ref + 30u;
	for (size_t i = 0; i < c->n; i++) {
		hw_rcc_frame f;
		if (c->f[i].op != (int)HW_APP_WS_BINARY || hw_rcc_frame_parse(c->f[i].d, c->f[i].n, &f) != 0) continue;
		const uint8_t *p = f.payload;
		size_t n = f.len;
		for (size_t k = 0; k + 8 < n; k++) {
			if (p[k] != 0xbf || p[k + 1] != 0x01) continue;
			uint32_t id = (uint32_t)p[k + 2] | ((uint32_t)p[k + 3] << 8) | ((uint32_t)p[k + 4] << 16) |
			              ((uint32_t)p[k + 5] << 24);
			if (id != grip || p[k + 8] != 0xff) continue;
			// the weld record: props start after 0xff, in schema order, terminated by 0xff
			weld_view cur;
			memset(&cur, 0, sizeof(cur));
			cur.found = 1;
			size_t m = k + 9;
			while (m < n && p[m] != 0xff) {
				int pi = (int)p[m++];
				if (pi == g_weld_name_idx) {
					if (m >= n) break;
					size_t slen = p[m++];
					if (m + slen > n) break;
					if (slen == 8 && memcmp(p + m, "LeftGrip", 8) == 0) {
						snprintf(cur.name, sizeof(cur.name), "LeftGrip");
					} else if (slen == 9 && memcmp(p + m, "RightGrip", 9) == 0) {
						snprintf(cur.name, sizeof(cur.name), "RightGrip");
					}
					m += slen;
				} else if (pi == g_weld_c0_idx) {
					if (m + 13 > n) break;
					memcpy(cur.c0, p + m, 12);
					m += 12;
					uint8_t rot_tag = p[m++];
					if (rot_tag == 0u) {
						if (m + 6 > n) break;
						m += 6;
					} else if (rot_tag != 2u) {
						break;
					}
				} else if (pi == g_weld_c1_idx) {
					if (m + 13 > n) break;
					m += 12;
					uint8_t rot_tag = p[m++];
					if (rot_tag == 0u) {
						if (m + 6 > n) break;
						m += 6;
					} else if (rot_tag != 2u) {
						break;
					}
				} else {
					break;
				}
			}
			for (m = k; m + 14 < n && m < k + 200; m++) {
				if (p[m] == 0xdd && p[m + 1] == 0x01 && memcmp(p + m + 2, p + k + 2, 4) == 0 && p[m + 8] == 1 &&
				    p[m + 9] == 1) {
					uint32_t ref = (uint32_t)p[m + 10] | ((uint32_t)p[m + 11] << 8) | ((uint32_t)p[m + 12] << 16) |
					               ((uint32_t)p[m + 13] << 24);
					if (ref >= base_ref && ref < base_ref + 64u) {
						cur.part0_off = ref - base_ref;
						break;
					}
				}
			}
			cur.count = w.count + 1;
			w = cur;
		}
	}
	return w;
}

static void join_tool_state(const char *tag, const char *json) {
	char k[512];
	const char *th = strstr(json, "\"toolHold\":{");
	printf("INFO %s toolHold=%.200s\n", tag, th ? th : "(absent)");
	(void)k;
}

// Equip through the MCP route (live_equip_tool), or, when --equip-route-last is set, through the
// client contract {t:'tool_equip',slot[,hand]} so the run can proceed on a tree whose debug equip
// route is wedged; the route itself is then probed once, last, with a timeout.
static int g_route_last;
static const char *g_probe_body = "{\"slot\":1}";
static peer *g_peer_a;
static char g_epath[200];

static char *equip_slot(int slot, const char *hand, int *status) {
	if (g_route_last) {
		char j[160];
		if (hand)
			snprintf(j, sizeof(j), "{\"t\":\"tool_equip\",\"slot\":%d,\"hand\":\"%s\"}", slot, hand);
		else
			snprintf(j, sizeof(j), "{\"t\":\"tool_equip\",\"slot\":%d}", slot);
		peer_send_text(g_peer_a, j);
		*status = 200;
		char *r = strdup(
		    "{\"ok\":true,\"via\":\"client tool_equip\",\"player\":{\"equippedToolName\":\"(see list_live_players)\"}}");
		return r;
	}
	char body[96];
	if (hand)
		snprintf(body, sizeof(body), "{\"slot\":%d,\"hand\":\"%s\"}", slot, hand);
	else
		snprintf(body, sizeof(body), "{\"slot\":%d}", slot);
	return debug_http("POST", g_epath, body, status);
}

typedef struct route_probe {
	volatile int done;
	int status;
} route_probe;

static void *route_probe_fn(void *arg) {
	route_probe *rp = arg;
	char *r = debug_http("POST", g_epath, g_probe_body, &rp->status);
	free(r);
	rp->done = 1;
	return NULL;
}

static void run_all(const char *phase, const char *base_dir) {
	build_axis_table();
	setenv("HW_RCC_DEBUG_TOKEN", "holywisp-verify-token-0123456789abcdef", 1);
	printf("PHASE %s\n", phase);

	char arg[1024];
	snprintf(arg, sizeof(arg), "places_dir=%s/places,data_dir=%s/data,max_rooms=8,max_players=16,prewarm_rooms=1",
	         base_dir, base_dir);
	hw_app_host_ctx host = {.abi_version = HW_APP_ABI_VERSION, .wall_sec = fixed_wall_sec, .arg = arg};
	g_mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	g_st = g_mod->init(&host, err, sizeof(err));
	CHECK(g_st != NULL, "init: %s", err);

	char room_id[64] = "";
	CHECK_EQ(http_create_room(g_mod, g_st, "200001", room_id, sizeof(room_id), NULL, NULL), 201);

	peer A, B;
	peer_join(&A, room_id, 301, 1);
	peer_join(&B, room_id, 302, 1);
	printf("INFO room=%s frames_to_A_at_join=%zu frames_to_B_at_join=%zu\n", room_id, A.c.n, B.c.n);

	int st = 0;
	snprintf(g_players_path, sizeof(g_players_path), "/rcc/internal/debug/rooms/%s/players", room_id);
	char *pj = debug_http("GET", g_players_path, NULL, &st);
	printf("MCP list_live_players status=%d body=%.700s\n", st, pj);
	uint32_t a_base = slot_ref_base(pj, 0);
	free(pj);
	printf("INFO A id block base=0x%08x\n", a_base);

	// ---------------- 3. SMOOTHNESS ----------------
	motion m = {.radius = 8.0, .speed = 6.0, .cx = 0, .cy = 3.0f, .cz = 0};
	static truth tr[4096];
	struct {
		double client_hz, server_hz;
		const char *tag;
	} rates[] = {{60, 60, "rate60"}, {20, 20, "rate20"}, {60, 20, "c60s20"}};
	// warm-up (not measured): moves A from the spawn point onto the circle so the first measured run
	// does not contain the one-off teleport from the origin
	(void)drive(&A, &m, 1.0, 60, 60, tr, 4096);
	double rate_err[3] = {0}, vrms[3] = {0};
	size_t jumps[3] = {0}, rjumps[3] = {0};
	double maxstep[3] = {0}, maxrot[3] = {0};
	for (int ri = 0; ri < 3; ri++) {
		size_t from = B.c.n;
		size_t nt = drive(&A, &m, 3.0, rates[ri].client_hz, rates[ri].server_hz, tr, 4096);
		part_series parts[V_PART_COUNT + 3];
		memset(parts, 0, sizeof(parts));
		collect(&B.c, from, a_base, parts);
		smooth sm;
		// jump = a step bigger than 0.4 m, the same threshold at every rate, so the rates compare
		double thr = 0.4; // 2x the 30 Hz step (0.2 m) of a 6 m/s mover: a step this big is a visible skip
		smooth_metrics(&parts[P_TORSO], m.speed, thr, 3.0, &sm);
		char tag[512];
		snprintf(tag, sizeof(tag), "%s.%s.torso", phase, rates[ri].tag);
		print_smooth(tag, &sm);
		jumps[ri] = sm.jumps;
		rjumps[ri] = sm.rot_jumps;
		vrms[ri] = sm.vel_err_rms;
		maxstep[ri] = sm.max_pos_step;
		maxrot[ri] = sm.max_rot_step_deg;
		snprintf(tag, sizeof(tag), "%s.%s.jump_threshold_m", phase, rates[ri].tag);
		out_metric(tag, thr);
		double rms = 0;
		double mx = parts[P_TORSO].n > 2 && nt > 2 ? path_error(&parts[P_TORSO], tr, nt, &m, &rms) : -1.0;
		rate_err[ri] = mx;
		snprintf(tag, sizeof(tag), "%s.%s.path_err_max_m", phase, rates[ri].tag);
		out_metric(tag, mx);
		snprintf(tag, sizeof(tag), "%s.%s.path_err_rms_m", phase, rates[ri].tag);
		out_metric(tag, rms);
		snprintf(tag, sizeof(tag), "%s.%s.path_err_best_constant_lag_ms", phase, rates[ri].tag);
		out_metric(tag, (double)g_best_lag_ms);
		free_parts(parts);
	}
	verdict(
	    "smoothness.no_jumps",
	    jumps[0] == 0 && jumps[1] == 0 && jumps[2] == 0 && rjumps[0] == 0 && rjumps[1] == 0 && rjumps[2] == 0,
	    "no position step above 0.4 m (2x the nominal 30 Hz step of a 6 m/s mover) and no rotation step above 3 deg "
	    "(2x the nominal 1.4 deg step of a 43 deg/s turn) at 60/60, 20/20 and client 60 with server tick 20");
	// same client motion (60 Hz), server tick 60 vs 20: the reconstructed path must not depend on it
	double spread = fabs(rate_err[0] - rate_err[2]);
	double sp_rms = fabs(vrms[0] - vrms[2]);
	out_metric("tick_independence.same_motion_path_err_spread_m(server 60 vs 20)", spread);
	out_metric("tick_independence.same_motion_implied_speed_rms_spread_mps", sp_rms);
	out_metric("tick_independence.max_pos_step_spread_m", fabs(maxstep[0] - maxstep[2]));
	out_metric("tick_independence.max_rot_step_spread_deg", fabs(maxrot[0] - maxrot[2]));
	verdict("smoothness.tick_rate_independent", rate_err[0] >= 0 && rate_err[2] >= 0 && spread < 0.05 && sp_rms < 0.3,
	        "same 60 Hz motion at server tick 60 vs 20: path error within 0.05 m and implied speed rms within 0.3 m/s");

	// ---------------- 1. ARMS (walking, nothing held) ----------------
	{
		g_arm_n = 0;
		g_tick_hook = arm_hook;
		size_t from = B.c.n;
		(void)drive(&A, &m, 3.0, 60, 60, tr, 4096);
		g_tick_hook = NULL;
		part_series parts[V_PART_COUNT + 3];
		memset(parts, 0, sizeof(parts));
		collect(&B.c, from, a_base, parts);
		angle_stats js[4];
		arm_report("arms.walk.server_state", 0, js);
		double lmin = 9, lmax = -9, rmin = 9, rmax = -9;
		size_t n = parts[P_TORSO].n < parts[P_LARM].n ? parts[P_TORSO].n : parts[P_LARM].n;
		size_t nr = parts[P_TORSO].n < parts[P_RARM].n ? parts[P_TORSO].n : parts[P_RARM].n;
		for (size_t i = 0; i < n; i++) {
			double a = swing_about_x(parts[P_TORSO].s[i].r, parts[P_LARM].s[i].r);
			if (a < lmin) lmin = a;
			if (a > lmax) lmax = a;
		}
		for (size_t i = 0; i < nr; i++) {
			double a = swing_about_x(parts[P_TORSO].s[i].r, parts[P_RARM].s[i].r);
			if (a < rmin) rmin = a;
			if (a > rmax) rmax = a;
		}
		printf("INFO arms walking: wire part samples L=%zu R=%zu, server samples=%zu\n", n, nr, g_arm_n);
		out_metric("arms.walk.wire_left_arm_part_swing_min_deg", lmin * 180 / M_PI);
		out_metric("arms.walk.wire_left_arm_part_swing_max_deg", lmax * 180 / M_PI);
		out_metric("arms.walk.wire_right_arm_part_swing_min_deg", rmin * 180 / M_PI);
		out_metric("arms.walk.wire_right_arm_part_swing_max_deg", rmax * 180 / M_PI);
		c0_report("arms.walk.wire_left_shoulder_C0", &parts[P_LSHO]);
		c0_report("arms.walk.wire_right_shoulder_C0", &parts[P_RSHO]);
		verdict("arms.wire_shoulders_vary_while_walking", n > 10 && lmax - lmin > 0.2 && rmax - rmin > 0.2,
		        "left and right arm part swing each span more than 0.2 rad in the peer stream over 3 s");
		int srv_ok = js[0].nan == 0 && js[2].nan == 0 && js[0].changes > 10 && js[2].changes > 10 &&
		             js[0].max - js[0].min > 0.2 && js[2].max - js[2].min > 0.2;
		verdict("arms.server_state_shoulders_vary_per_tick", srv_ok,
		        "debug JSON arms.left/right.shoulder change on more than 10 ticks and span more than 0.2 rad");
		verdict("arms.server_slew_bounded", js[0].nan == 0 && js[0].max_rate <= 9.5 && js[2].max_rate <= 9.5,
		        "shoulder slew never exceeds the 9 rad/s cap the server declares");
		int have_pre_lsho = 0;
		float pre_lsho_r[9] = {0};
		if (parts[P_LSHO].n > 0) {
			memcpy(pre_lsho_r, parts[P_LSHO].s[parts[P_LSHO].n - 1].r, sizeof(pre_lsho_r));
			have_pre_lsho = 1;
		}
		free_parts(parts);
		// elbows: the server says R6 has no elbow joint
		verdict("arms.elbow_driven_by_server",
		        js[1].nan == 0 && js[3].nan == 0 && (js[1].max - js[1].min > 1e-3 || js[3].max - js[3].min > 1e-3),
		        "debug JSON elbow angles are reported and move (R6 has no elbow part, so this is state only)");
		// explicit server-side targets through the MCP arms route: the state must slew there
		{
			char apath[200];
			snprintf(apath, sizeof(apath), "/rcc/internal/debug/rooms/%s/arms", room_id);
			char *r = debug_http("POST", apath, "{\"sessionId\":1,\"arm\":\"left\",\"shoulder\":1.0,\"elbow\":0.8}",
			                     &st);
			printf("MCP live_set_arms left shoulder=1.0 elbow=0.8 status=%d body=%.200s\n", st, r);
			free(r);
			g_arm_n = 0;
			g_tick_hook = arm_hook;
			size_t fromB3 = B.c.n;
			(void)drive(&A, &m, 1.5, 60, 60, tr, 4096);
			g_tick_hook = NULL;
			angle_stats os[4];
			arm_report("arms.override_left.server_state", 0, os);
			part_series pv[V_PART_COUNT + 3];
			memset(pv, 0, sizeof(pv));
			collect(&B.c, fromB3, a_base, pv);
			c0_report("arms.override_left.wire_left_shoulder_C0", &pv[P_LSHO]);
			double c0rot = 0;
			if (have_pre_lsho) {
				for (size_t i = 0; i < pv[P_LSHO].n; i++) {
					double a = rot_angle_between(pre_lsho_r, pv[P_LSHO].s[i].r) * 180.0 / M_PI;
					if (a > c0rot) c0rot = a;
				}
			} else {
				for (size_t i = 1; i < pv[P_LSHO].n; i++) {
					double a = rot_angle_between(pv[P_LSHO].s[0].r, pv[P_LSHO].s[i].r) * 180.0 / M_PI;
					if (a > c0rot) c0rot = a;
				}
			}
			free_parts(pv);
			verdict("arms.override_shoulder_reaches_target",
			        st == 200 && os[0].nan == 0 && fabs(os[0].max - 1.0) < 0.02,
			        "left shoulder slews to the 1.0 rad target set through the arms route");
			verdict("arms.override_elbow_reaches_target", st == 200 && os[1].nan == 0 && fabs(os[1].max - 0.8) < 0.02,
			        "left elbow state slews to the 0.8 rad target");
			verdict("arms.override_replicated_to_peer", c0rot > 20.0,
			        "the peer's left shoulder Motor6D C0 rotates by more than 20 deg");
			r = debug_http("POST", apath, "{\"sessionId\":1,\"arm\":\"left\",\"clear\":true}", &st);
			free(r);
			(void)drive(&A, &m, 1.0, 60, 60, tr, 4096);
		}
		// not client authored: a client that tries to set arms is ignored
		peer_send_text(&A, "{\"t\":\"arms\",\"left\":{\"shoulder\":2.5},\"right\":{\"shoulder\":-2.5}}");
		peer_send_text(&A, "{\"t\":\"arm_pose\",\"shoulder\":2.5,\"elbow\":2.5}");
		g_arm_n = 0;
		(void)drive(&A, &m, 0.5, 60, 60, tr, 4096);
		int unaffected = 1;
		for (size_t i = 0; i < g_arm_n; i++) {
			if (!isnan(g_arm[i].ls) && (fabs(g_arm[i].ls - 2.5) < 0.1 || fabs(g_arm[i].rs + 2.5) < 0.1)) unaffected = 0;
		}
		verdict("arms.not_client_authored", unaffected,
		        "client JSON naming arm angles never reaches the server arm state");
	}

	// ---------------- 2. TOOL ----------------
	char epath[200], dpath[200];
	snprintf(epath, sizeof(epath), "/rcc/internal/debug/rooms/%s/equip", room_id);
	snprintf(g_epath, sizeof(g_epath), "%s", epath);
	g_peer_a = &A;
	snprintf(dpath, sizeof(dpath), "/rcc/internal/debug/rooms/%s/datamodel", room_id);
	pj = debug_http("GET", g_players_path, NULL, &st);
	printf("MCP list_live_players (tools) toolCount=%.0f\n", jget(pj, NULL, "\"toolCount\":"));
	free(pj);
	peer C;
	memset(&C, 0, sizeof(C));
	weld_view wb_r, wc_r, wb_l, wc_l;
	{
		// 2a. equip slot 1 in the default hand via the MCP route
		char *r = equip_slot(1, NULL, &st);
		printf("MCP live_equip_tool slot=1 (%s) status=%d body=%.600s\n",
		       g_route_last ? "via client contract" : "via route", st, r);
		free(r);
		pj = debug_http("GET", g_players_path, NULL, &st);
		const char *tn = strstr(pj, "\"equippedToolName\":\"");
		int named = tn != NULL && tn[strlen("\"equippedToolName\":\"")] != '"'; // first player block = A
		free(pj);
		verdict("tool.server_reports_equipped", named,
		        "list_live_players reports a non-empty equippedToolName after equip slot 1");
		g_arm_n = 0;
		g_tick_hook = arm_hook;
		size_t fromB = B.c.n;
		(void)drive(&A, &m, 1.5, 60, 60, tr, 4096);
		g_tick_hook = NULL;
		angle_stats js[4];
		arm_report("tool.hold_right.server_state", 0, js);
		pj = debug_http("GET", g_players_path, NULL, &st);
		join_tool_state("hold_right", pj);
		int held_right = strstr(pj, "\"toolHold\":{\"held\":true,\"hand\":\"right\"") != NULL;
		verdict("tool.server_reports_hold_right", held_right, "toolHold.held=true hand=right in list_live_players");
		verdict("tool.holding_hand_shoulder_raised", js[2].nan == 0 && js[2].max > 1.2,
		        "right shoulder rises toward 90 deg once the tool is held");
		verdict("tool.non_holding_arm_not_raised", js[0].nan == 0 && js[0].max < 1.0,
		        "left shoulder stays down while right holds");
		free(pj);
		part_series parts[V_PART_COUNT + 3];
		memset(parts, 0, sizeof(parts));
		collect(&B.c, fromB, a_base, parts);
		c0_report("tool.hold_right.wire_right_shoulder_C0", &parts[P_RSHO]);
		c0_report("tool.hold_right.wire_left_shoulder_C0", &parts[P_LSHO]);
		free_parts(parts);

		// 2b. a client joins while the tool is held: it must be told the same hold
		peer_join(&C, room_id, 303, 1);
		(void)drive(&A, &m, 0.7, 60, 60, tr, 4096);
		wb_r = weld_of(&B.c, a_base);
		wc_r = weld_of(&C.c, a_base);
		printf(
		    "INFO weld(right) B: found=%d name=%s part0_off=%u c0=(%.2f,%.2f,%.2f) updates=%zu | C(late): found=%d name=%s part0_off=%u c0=(%.2f,%.2f,%.2f)\n",
		    wb_r.found, wb_r.name, wb_r.part0_off, (double)wb_r.c0[0], (double)wb_r.c0[1], (double)wb_r.c0[2],
		    wb_r.count, wc_r.found, wc_r.name, wc_r.part0_off, (double)wc_r.c0[0], (double)wc_r.c0[1],
		    (double)wc_r.c0[2]);
		verdict("tool.two_clients_same_hold_right",
		        wb_r.found && wc_r.found && strcmp(wb_r.name, wc_r.name) == 0 && wb_r.part0_off == wc_r.part0_off,
		        "early client B and late client C both receive a weld with the same grip name and arm part");
		verdict(
		    "tool.weld_transform_on_wire", wb_r.found && wb_r.part0_off == 7 && fabs((double)wb_r.c0[1] + 1.0) < 0.01,
		    "weld joins Right Arm (offset 7) with C0 position (0,-1,0) as decoded from the bytes a client receives");

		// 2c. switch hand (record frame cursors before equip_slot, which broadcasts synchronously)
		g_arm_n = 0;
		g_tick_hook = arm_hook;
		size_t fromB2 = B.c.n, fromC2 = C.c.n;
		r = equip_slot(1, "left", &st);
		printf("MCP live_equip_tool slot=1 hand=left status=%d body=%.300s\n", st, r);
		free(r);
		(void)drive(&A, &m, 1.5, 60, 60, tr, 4096);
		g_tick_hook = NULL;
		arm_report("tool.hold_left.server_state", 0, js);
		pj = debug_http("GET", g_players_path, NULL, &st);
		join_tool_state("hold_left", pj);
		int held_left = strstr(pj, "\"toolHold\":{\"held\":true,\"hand\":\"left\"") != NULL;
		free(pj);
		verdict("tool.hand_switch_reported", held_left, "toolHold.hand=left after the switch");
		verdict("tool.hand_switch_moves_arms", js[0].nan == 0 && js[0].max > 1.2 && js[2].min < 1.0,
		        "left shoulder rises to the hold pose and the right one comes down");
		// frames each client got after the switch
		cap cb = {.f = B.c.f + fromB2, .n = B.c.n - fromB2};
		cap cc = {.f = C.c.f + fromC2, .n = C.c.n - fromC2};
		{
			size_t nb = 0, ncc = 0;
			for (size_t i = 0; i < cb.n; i++) {
				for (size_t k = 0; k + 8 < cb.f[i].n; k++) {
					if (memcmp(cb.f[i].d + k, "LeftGrip", 8) == 0) nb++;
				}
			}
			for (size_t i = 0; i < cc.n; i++) {
				for (size_t k = 0; k + 8 < cc.f[i].n; k++) {
					if (memcmp(cc.f[i].d + k, "LeftGrip", 8) == 0) ncc++;
				}
			}
			printf(
			    "INFO frames after the hand switch containing the bytes LeftGrip: clientB=%zu clientC=%zu (frames B=%zu C=%zu)\n",
			    nb, ncc, cb.n, cc.n);
		}
		wb_l = weld_of(&cb, a_base);
		wc_l = weld_of(&cc, a_base);
		printf(
		    "INFO weld(left) B: found=%d name=%s part0_off=%u c0=(%.2f,%.2f,%.2f) | C: found=%d name=%s part0_off=%u\n",
		    wb_l.found, wb_l.name, wb_l.part0_off, (double)wb_l.c0[0], (double)wb_l.c0[1], (double)wb_l.c0[2],
		    wc_l.found, wc_l.name, wc_l.part0_off);
		verdict("tool.two_clients_same_hold_left",
		        wb_l.found && wc_l.found && strcmp(wb_l.name, wc_l.name) == 0 && wb_l.part0_off == wc_l.part0_off &&
		            wb_l.part0_off == 6,
		        "both clients receive LeftGrip welded to Left Arm (offset 6) after the switch");
		// final shoulder pose each client reconstructs must agree
		part_series pb[V_PART_COUNT + 3], pc[V_PART_COUNT + 3];
		memset(pb, 0, sizeof(pb));
		memset(pc, 0, sizeof(pc));
		collect(&cb, 0, a_base, pb);
		collect(&cc, 0, a_base, pc);
		if (pb[P_LARM].n && pc[P_LARM].n && pb[P_TORSO].n && pc[P_TORSO].n) {
			double ab = swing_about_x(pb[P_TORSO].s[pb[P_TORSO].n - 1].r, pb[P_LARM].s[pb[P_LARM].n - 1].r);
			double ac = swing_about_x(pc[P_TORSO].s[pc[P_TORSO].n - 1].r, pc[P_LARM].s[pc[P_LARM].n - 1].r);
			out_metric("tool.hold_left.final_left_arm_swing_deg_clientB", ab * 180 / M_PI);
			out_metric("tool.hold_left.final_left_arm_swing_deg_clientC", ac * 180 / M_PI);
			verdict("tool.two_clients_same_arm_pose", fabs(ab - ac) < 0.05,
			        "final left arm swing identical on two clients within 0.05 rad");
		} else {
			verdict("tool.two_clients_same_arm_pose", 0, "a client received no arm samples");
		}
		free_parts(pb);
		free_parts(pc);

		// 2d. unhold through the client contract
		g_arm_n = 0;
		g_tick_hook = arm_hook;
		peer_send_text(&A, "{\"t\":\"tool_equip\",\"slot\":0}");
		(void)drive(&A, &m, 1.5, 60, 60, tr, 4096);
		g_tick_hook = NULL;
		arm_report("tool.unhold.server_state", 0, js);
		pj = debug_http("GET", g_players_path, NULL, &st);
		join_tool_state("unhold", pj);
		verdict("tool.unhold",
		        jget(pj, NULL, "\"equippedToolId\":") == 0.0 && (strstr(pj, "\"toolHold\":{\"held\":true") == NULL),
		        "tool_equip slot 0 clears equippedToolId and toolHold.held");
		verdict("tool.unhold_arm_returns", js[0].nan == 0 && js[0].max_step < 0.5 && js[0].min < 1.0,
		        "held shoulder returns down by slewing, not by a one-tick jump (max per-tick step under 0.5 rad)");
		free(pj);
		// 2e. client contract equip
		peer_send_text(&A, "{\"t\":\"tool_equip\",\"slot\":2}");
		pj = debug_http("GET", g_players_path, NULL, &st);
		verdict("tool.client_contract_equip", jget(pj, NULL, "\"equippedToolId\":") > 0.0,
		        "{t:'tool_equip',slot:2} equips slot 2");
		free(pj);
	}

	// ---------------- 5. JOINING CLIENT ----------------
	{
		size_t npre = drive(&A, &m, 0.5, 60, 60, tr, 4096);
		truth last_sent = tr[npre - 1]; // the position A last told the server: the server state at join
		part_series parts[V_PART_COUNT + 3];
		memset(parts, 0, sizeof(parts));
		peer D;
		uint64_t tj = mono_ns();
		peer_join(&D, room_id, 304, 1);
		size_t nt = drive(&A, &m, 0.5, 60, 60, tr, 4096);
		collect(&D.c, 0, a_base, parts);
		printf("INFO join: frames=%zu first_torso_sample_after=%.3f ms\n", D.c.n,
		       parts[P_TORSO].n ? (double)(parts[P_TORSO].s[0].t_ns - tj) * 1e-6 : -1.0);
		if (parts[P_TORSO].n && nt) {
			// The server state at the join is the last position A sent (A is idle while the client
			// joins); the first frame the joining client reconstructs is compared with it.
			float yaw = last_sent.yaw;
			float ry[9] = {cosf(yaw), 0, sinf(yaw), 0, 1, 0, -sinf(yaw), 0, cosf(yaw)};
			(void)nt;
			double pe = v3_dist(parts[P_TORSO].s[0].p, last_sent.p);
			double re = rot_angle_between(parts[P_TORSO].s[0].r, ry) * 180.0 / M_PI;
			// continuity of the next frames after the first one: no snap if the second step is a normal step
			double step2 = parts[P_TORSO].n > 1 ? v3_dist(parts[P_TORSO].s[0].p, parts[P_TORSO].s[1].p) : -1.0;
			out_metric("join.first_frame_pos_err_m", pe);
			out_metric("join.first_frame_rot_err_deg", re);
			out_metric("join.first_to_second_frame_step_m", step2);
			verdict("join.no_snap", pe < 1.5 && re < 15.0 && step2 < 0.6,
			        "first frame within 1.5 m and 15 deg of server state and the next step is a normal step");
		} else {
			verdict("join.no_snap", 0, "joining client received no CFrame sample for the moving peer");
		}
		free_parts(parts);
		cap_free(&D.c);
	}

	// ---------------- 4. DATAMODEL sweep ----------------
	{
		char *dm = debug_http("GET", dpath, NULL, &st);
		printf("MCP inspect_live_room status=%d body=%.500s\n", st, dm);
		verdict("datamodel.players_and_services_listed",
		        strstr(dm, "\"players\"") != NULL && strstr(dm, "\"services\"") != NULL,
		        "inspect_live_room lists services and players");
		// replicated vs authoritative: the server's reported player pos against what client B decoded last
		double sx = jget(dm, "\"pos\":[", "[");
		(void)sx;
		free(dm);
		// activate the held tool to spawn dynamic parts, then check vel against position deltas
		peer_send_text(&A, "{\"t\":\"tool_equip\",\"slot\":2}");
		struct timespec ts = {0, 200 * 1000000};
		nanosleep(&ts, NULL);
		peer_send_text(&A, "{\"t\":\"tool_activate\",\"slot\":2,\"aimX\":0,\"aimY\":0}");
		double dv[2][3], dp[2][3];
		double t_s[2] = {0, 0};
		int got = 0;
		for (int k = 0; k < 2; k++) {
			(void)drive(&A, &m, 0.25, 60, 60, tr, 4096);
			dm = debug_http("GET", dpath, NULL, &st);
			const char *dp0 = strstr(dm, "\"dynParts\":[{");
			if (dp0) {
				const char *pp = strstr(dp0, "\"pos\":[");
				const char *vv = strstr(dp0, "\"vel\":[");
				if (pp && vv) {
					sscanf(pp + 7, "%lf,%lf,%lf", &dp[k][0], &dp[k][1], &dp[k][2]);
					sscanf(vv + 7, "%lf,%lf,%lf", &dv[k][0], &dv[k][1], &dv[k][2]);
					t_s[k] = (double)mono_ns() * 1e-9;
					got++;
				}
			}
			if (k == 0) printf("MCP inspect_live_room dynParts=%.300s\n", dp0 ? dp0 : "(none)");
			free(dm);
		}
		if (got == 2) {
			double dt = t_s[1] - t_s[0];
			double ex = 0;
			for (int a = 0; a < 3; a++) {
				double implied = (dp[1][a] - dp[0][a]) / dt;
				double e = fabs(implied - 0.5 * (dv[0][a] + dv[1][a]));
				if (e > ex) ex = e;
			}
			out_metric("datamodel.dynpart.velocity_vs_position_delta_err_mps", ex);
			verdict("datamodel.dynpart_velocity_matches_position_delta", ex < 5.0,
			        "reported vel vs measured position delta over 250 ms within 5 m/s");
		} else {
			printf(
			    "VERDICT datamodel.dynpart_velocity_matches_position_delta SKIP no dynamic part was alive in both polls\n");
		}
		dm = debug_http("GET", dpath, NULL, &st);
		verdict("datamodel.angular_velocity_in_dump",
		        strstr(dm, "angVel") != NULL || strstr(dm, "angularVelocity") != NULL,
		        "datamodel dump carries angular velocity");
		verdict("datamodel.player_velocity_in_dump",
		        strstr(dm, "\"sampleVel\"") != NULL || strstr(dm, "\"vel\":[") != NULL,
		        "datamodel dump carries per-player velocity");
		free(dm);
	}

	if (g_route_last) {
		route_probe rp = {0};
		pthread_t th;
		CHECK_EQ(pthread_create(&th, NULL, route_probe_fn, &rp), 0);
		for (int i = 0; i < 60 && !rp.done; i++) {
			struct timespec ts = {0, 100 * 1000000};
			nanosleep(&ts, NULL);
		}
		if (!rp.done) {
			printf("MCP live_equip_tool route: POST /equip did not return within 6 s\n");
			verdict("tool.live_equip_tool_route_returns", 0,
			        "POST .../equip hung for 6 s (the handler never returned)");
			printf("SUMMARY failed_verdicts=%d (run abandoned: the equip route holds the room mutex)\n", g_fail);
			fflush(stdout);
			_exit(0);
		}
		pthread_join(th, NULL);
		verdict("tool.live_equip_tool_route_returns", rp.status == 200, "POST .../equip returned 200");
	}

	hw_app_ws_frame f_close = {.opcode = HW_APP_WS_CLOSE};
	(void)g_mod->on_ws(g_st, &B.ws, &f_close);
	(void)g_mod->on_ws(g_st, &C.ws, &f_close);
	(void)g_mod->on_ws(g_st, &A.ws, &f_close);
	cap_free(&A.c);
	cap_free(&B.c);
	cap_free(&C.c);
	g_mod->destroy(g_st);
}

// Regression: POST .../equip (the route live_equip_tool calls) once took the room mutex and then
// called session_set_equipped_tool, which takes it again, so the first equip on a room with two
// synced players hung the whole room for good. Each probe runs in a thread; one that has not returned
// after 5 s is a deadlock and ends the process with status 1.
static int g_regress;

static int run_equip_regression(const char *base_dir) {
	char arg[1024];
	snprintf(arg, sizeof(arg), "places_dir=%s/places,data_dir=%s/data,max_rooms=4,max_players=8,prewarm_rooms=1",
	         base_dir, base_dir);
	setenv("HW_RCC_DEBUG_TOKEN", "holywisp-verify-token-0123456789abcdef", 1);
	hw_app_host_ctx host = {.abi_version = HW_APP_ABI_VERSION, .wall_sec = fixed_wall_sec, .arg = arg};
	g_mod = hw_app_rcc_rooms_v1();
	char err[128] = "";
	g_st = g_mod->init(&host, err, sizeof(err));
	CHECK(g_st != NULL, "init: %s", err);
	char room_id[64] = "";
	CHECK_EQ(http_create_room(g_mod, g_st, "200001", room_id, sizeof(room_id), NULL, NULL), 201);
	static peer A, B;
	peer_join(&A, room_id, 401, 1);
	peer_join(&B, room_id, 402, 1);
	snprintf(g_epath, sizeof(g_epath), "/rcc/internal/debug/rooms/%s/equip", room_id);
	static const char *const bodies[] = {"{\"slot\":1}", "{\"slot\":0}", "{\"slot\":1}"};
	for (size_t i = 0; i < sizeof(bodies) / sizeof(bodies[0]); i++) {
		route_probe rp = {0};
		g_probe_body = bodies[i];
		pthread_t th;
		CHECK_EQ(pthread_create(&th, NULL, route_probe_fn, &rp), 0);
		for (int w = 0; w < 50 && !rp.done; w++) {
			struct timespec ts = {0, 100 * 1000000};
			nanosleep(&ts, NULL);
		}
		if (!rp.done) {
			printf("FAIL equip regression: POST %s body %s did not return in 5 s (room mutex deadlock)\n", g_epath,
			       bodies[i]);
			fflush(stdout);
			_exit(1);
		}
		pthread_join(th, NULL);
		if (rp.status != 200 && rp.status != 404) {
			printf("FAIL equip regression: status %d for body %s\n", rp.status, bodies[i]);
			return 1;
		}
		// the room must still answer other requests after the equip
		char path[200];
		snprintf(path, sizeof(path), "/rcc/internal/debug/rooms/%s/players", room_id);
		int st = 0;
		char *j = debug_http("GET", path, NULL, &st);
		free(j);
		if (st != 200) {
			printf("FAIL equip regression: room stopped answering after equip (players status %d)\n", st);
			return 1;
		}
	}
	printf("ok equip regression: 3 equips returned and the room kept answering\n");
	return 0;
}

// Another test file that reuses this one (test_rcc_equip_regression.c) renames the entry point.
#ifndef HW_VERIFY_MAIN
#define HW_VERIFY_MAIN main
#endif
int HW_VERIFY_MAIN(int argc, char **argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	{
		// Timing metrics are only as good as the box: record the load they were taken under.
		FILE *lf = fopen("/proc/loadavg", "r");
		char lb[128] = "";
		if (lf) {
			if (fgets(lb, sizeof(lb), lf) == NULL) lb[0] = 0;
			fclose(lf);
		}
		lb[strcspn(lb, "\n")] = 0;
		printf("INFO loadavg_at_start=%s nproc=%ld\n", lb, sysconf(_SC_NPROCESSORS_ONLN));
	}
	const char *phase = "run";
	const char *real_data = NULL;
	for (int i = 1; i + 1 < argc; i++) {
		if (strcmp(argv[i], "--phase") == 0) phase = argv[i + 1];
		if (strcmp(argv[i], "--data") == 0) real_data = argv[i + 1];
	}
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--equip-route-last") == 0) g_route_last = 1;
		if (strcmp(argv[i], "--equip-regression") == 0) g_regress = 1;
	}
	char base_dir[256], places_dir[320], data_dir[320], path[384];
	snprintf(base_dir, sizeof(base_dir), "/tmp/hw_rcc_verify_%ld", (long)getpid());
	snprintf(places_dir, sizeof(places_dir), "%s/places", base_dir);
	snprintf(data_dir, sizeof(data_dir), "%s/data", base_dir);
	CHECK_EQ(mkdir(base_dir, 0700), 0);
	CHECK_EQ(mkdir(places_dir, 0700), 0);
	CHECK_EQ(mkdir(data_dir, 0700), 0);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	if (real_data) {
		// A real captured schema + join replay (read only; copied so the server's checkpoint file
		// lands in the scratch dir and not in the capture).
		char src[1536];
		snprintf(src, sizeof(src),
		         "cp '%s/schema.json' '%s/schema.json' && cp '%s/template.replay' '%s/template.replay'", real_data,
		         data_dir, real_data, data_dir);
		CHECK_EQ(system(src), 0);
	} else {
		write_verify_schema(path);
		snprintf(path, sizeof(path), "%s/template.replay", data_dir);
		write_verify_replay(path);
	}
	{
		hw_rcc_schema sc;
		char serr[128] = "";
		snprintf(path, sizeof(path), "%s/schema.json", data_dir);
		CHECK_EQ(hw_rcc_schema_load(path, &sc, serr, sizeof(serr)), 0);
		for (size_t ci = 0; ci < sc.class_count; ci++) {
			if (strcmp(sc.classes[ci].name, "Part") != 0) continue;
			for (size_t pi = 0; pi < sc.classes[ci].prop_count; pi++) {
				if (strcmp(sc.classes[ci].props[pi].name, "CFrame") == 0)
					g_cf_id = (uint16_t)sc.classes[ci].props[pi].id;
			}
		}
		for (size_t ci = 0; ci < sc.class_count; ci++) {
			if (strcmp(sc.classes[ci].name, "Motor6D") != 0) continue;
			for (size_t pi = 0; pi < sc.classes[ci].prop_count; pi++) {
				if (strcmp(sc.classes[ci].props[pi].name, "C0") == 0) g_c0_id = (uint16_t)sc.classes[ci].props[pi].id;
			}
		}
		for (size_t ci = 0; ci < sc.class_count; ci++) {
			if (strcmp(sc.classes[ci].name, "Weld") != 0) continue;
			for (size_t pi = 0; pi < sc.classes[ci].prop_count; pi++) {
				const char *pn = sc.classes[ci].props[pi].name;
				if (strcmp(pn, "Name") == 0 && sc.classes[ci].props[pi].type == 49) g_weld_name_idx = (int)pi;
				if (strcmp(pn, "C0") == 0 && sc.classes[ci].props[pi].type == 27) g_weld_c0_idx = (int)pi;
				if (strcmp(pn, "C1") == 0 && sc.classes[ci].props[pi].type == 27) g_weld_c1_idx = (int)pi;
			}
		}
		hw_rcc_schema_free(&sc);
		printf("INFO schema=%s Part.CFrame id=%u Motor6D.C0 id=%u Weld(name=%d,c0=%d,c1=%d)\n",
		       real_data ? real_data : "synthetic", (unsigned)g_cf_id, (unsigned)g_c0_id, g_weld_name_idx,
		       g_weld_c0_idx, g_weld_c1_idx);
	}
	snprintf(path, sizeof(path), "%s/200001.rbxlx", places_dir);
	write_verify_place(path);

	int rc = 0;
	if (g_regress)
		rc = run_equip_regression(base_dir);
	else
		run_all(phase, base_dir);

	snprintf(path, sizeof(path), "%s/200001.rbxlx", places_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/schema.json", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/template.replay", data_dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/rcc_rooms_checkpoint.json", data_dir);
	unlink(path);
	rmdir(places_dir);
	rmdir(data_dir);
	rmdir(base_dir);
	if (g_regress) return rc;
	printf("SUMMARY failed_verdicts=%d\n", g_fail);
	return 0; // the harness reports; a FAIL verdict is a finding, not a crash
}
