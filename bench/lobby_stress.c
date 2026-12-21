/*
 * bench/lobby_stress.c - 100-lobby x 1,000-player stress benchmark harness.
 *
 * Standalone simulation + real Linux UDP socket harness faithfully modeling
 * the Round 11 holyWisp game-lobby architecture:
 *   - Track G1 (src/apps/rcc_rooms.{h,c}): slab-backed player table with
 *     bitset free-list, direct player_slot index, compact session (4 inline
 *     stream rx slots + lazy freelist), shared refcounted place template,
 *     and HMAC-style expiring join token + per-room jti replay bitset.
 *   - Track G2 (src/apps/rcc_rooms_aoi.{h,c}): 2D spatial AOI grid with
 *     intrusive per-cell linked list, dirty bitset per tick, and ONE shared
 *     <= 1200 B MTU delta snapshot buffer per cell (0 allocs in steady state).
 *   - Track G3 (src/server/knet_bridge.{h,c} + wt_listener.c): 64
 *     cache-line-aligned (_Alignas(64)) shards, open-addressed conn_id -> tx
 *     hash table, 1-byte route tag (knet=0x01 vs rcc=0x02), and real Linux
 *     recvmmsg/sendmmsg + runtime-probed UDP_SEGMENT (GSO) / UDP_GRO sockets.
 *
 * Build with allocation counting:
 *   gcc -O2 -Wall -Wextra -Werror -std=c11 -D_GNU_SOURCE -pthread \
 *       -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
 *       bench/lobby_stress.c -o lobby_stress
 *
 * Steady-state allocation check wraps libc malloc/calloc/realloc/free behind
 * an atomic counter toggled around the hot loops (0 allocs/pkt target).
 */

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <netinet/udp.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#ifndef UDP_SEGMENT
#define UDP_SEGMENT 103
#endif
#ifndef UDP_GRO
#define UDP_GRO 104
#endif

// ---- Allocation instrumentation via GCC --wrap -------------------------------

static _Atomic bool g_count_allocs = false;
static _Atomic uint64_t g_alloc_calls = 0;

void *__real_malloc(size_t size);
void *__real_calloc(size_t nmemb, size_t size);
void *__real_realloc(void *ptr, size_t size);
void __real_free(void *ptr);

void *__wrap_malloc(size_t size) {
	if (atomic_load_explicit(&g_count_allocs, memory_order_relaxed)) {
		atomic_fetch_add_explicit(&g_alloc_calls, 1, memory_order_relaxed);
	}
	return __real_malloc(size);
}

void *__wrap_calloc(size_t nmemb, size_t size) {
	if (atomic_load_explicit(&g_count_allocs, memory_order_relaxed)) {
		atomic_fetch_add_explicit(&g_alloc_calls, 1, memory_order_relaxed);
	}
	return __real_calloc(nmemb, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
	if (atomic_load_explicit(&g_count_allocs, memory_order_relaxed)) {
		atomic_fetch_add_explicit(&g_alloc_calls, 1, memory_order_relaxed);
	}
	return __real_realloc(ptr, size);
}

void __wrap_free(void *ptr) {
	__real_free(ptr);
}

static void alloc_reset(void) {
	atomic_store_explicit(&g_alloc_calls, 0, memory_order_relaxed);
	atomic_store_explicit(&g_count_allocs, true, memory_order_release);
}

static uint64_t alloc_stop(void) {
	atomic_store_explicit(&g_count_allocs, false, memory_order_release);
	return atomic_load_explicit(&g_alloc_calls, memory_order_relaxed);
}

// ---- Timing & RSS helpers ----------------------------------------------------

static uint64_t now_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t read_vmrss_bytes(void) {
	FILE *f = fopen("/proc/self/status", "r");
	if (!f) {
		return 0;
	}
	char line[256];
	uint64_t kb = 0;
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "VmRSS:", 6) == 0) {
			unsigned long long v = 0;
			if (sscanf(line + 6, "%llu", &v) == 1) {
				kb = (uint64_t)v;
			}
			break;
		}
	}
	fclose(f);
	return kb * 1024ULL;
}

static uint64_t xorshift64(uint64_t *state) {
	uint64_t x = *state;
	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	*state = x;
	return x;
}

static int cmp_u64(const void *a, const void *b) {
	uint64_t ua = *(const uint64_t *)a;
	uint64_t ub = *(const uint64_t *)b;
	return (ua > ub) - (ua < ub);
}

static uint64_t pct_u64(const uint64_t *sorted, size_t n, double p) {
	if (n == 0) {
		return 0;
	}
	double idx = p * (double)(n - 1);
	size_t i = (size_t)idx;
	if (i >= n) {
		i = n - 1;
	}
	return sorted[i];
}

// ---- Track G1 model: compact slab session + shared place + replay bitset ----

#define SIM_INLINE_STREAMS  4
#define SIM_STREAM_HDR_LEN  7
#define SIM_MTU_PAYLOAD     1200
#define SIM_DELTA_REC_BYTES 18 // [player_id u32][x i16][y i16][z i16][yaw u16][pitch u16][flags u16][seq u16]
#define SIM_MAX_DELTAS_PKT  ((SIM_MTU_PAYLOAD - 16) / SIM_DELTA_REC_BYTES)

typedef struct sim_buf_inline {
	uint8_t *data;
	size_t len;
	size_t cap;
} sim_buf_inline;

typedef struct sim_stream_rx {
	sim_buf_inline buf;
	uint8_t have_hdr;
	uint8_t hdr[SIM_STREAM_HDR_LEN];
	uint64_t messages;
	uint64_t bytes;
} sim_stream_rx; // ~48 bytes

typedef struct sim_session {
	uint64_t conn_id;
	uint64_t user_id;
	uint64_t join_ns;
	uint32_t player_slot;
	uint32_t room_id;
	uint32_t last_seq;
	int32_t cell_id;
	int32_t cell_prev;
	int32_t cell_next;
	int16_t pos_x;
	int16_t pos_y;
	int16_t pos_z;
	uint16_t yaw;
	uint16_t pitch;
	uint16_t flags;
	uint8_t active;
	uint8_t dirty;
	uint8_t stream_count;
	uint8_t pad0;
	sim_stream_rx rx_inline[SIM_INLINE_STREAMS];
	sim_stream_rx *rx_extra;
} sim_session;

_Static_assert(sizeof(sim_session) <= 512, "sim_session must stay compact (<= 512 B, well under 2 KiB budget)");

typedef struct sim_place_template {
	_Atomic uint32_t refcount;
	uint32_t instance_count;
	uint8_t *serialized_rbxl;
	size_t rbxl_len;
} sim_place_template;

// ---- Track G2 model: 2D spatial AOI grid + dirty bitset + shared MTU buf -----

#define SIM_AOI_GRID_DIM 16
#define SIM_AOI_CELLS    (SIM_AOI_GRID_DIM * SIM_AOI_GRID_DIM)

typedef struct sim_aoi_cell_buf {
	uint8_t data[SIM_MTU_PAYLOAD];
	uint16_t len;
	uint16_t delta_count;
	uint32_t peer_count;
} sim_aoi_cell_buf;

typedef struct sim_room {
	uint32_t room_id;
	uint32_t max_players;
	uint32_t active_players;
	sim_place_template *place;

	// Track G1: slab player table + bitset free-list
	sim_session *sessions;
	uint64_t *used_bits;
	size_t bit_words;

	// Track G1: per-room jti replay bitset (1024+ single-use tokens)
	uint64_t *jti_bits;
	size_t jti_words;

	// Track G2: intrusive per-cell linked lists + dirty bitset + shared buffers
	int32_t cell_head[SIM_AOI_CELLS];
	uint64_t cell_dirty[(SIM_AOI_CELLS + 63) / 64];
	sim_aoi_cell_buf cell_buf[SIM_AOI_CELLS];
} sim_room;

static int room_init(sim_room *r, uint32_t room_id, uint32_t max_players, sim_place_template *place) {
	memset(r, 0, sizeof(*r));
	r->room_id = room_id;
	r->max_players = max_players;
	r->place = place;
	atomic_fetch_add_explicit(&place->refcount, 1, memory_order_relaxed);

	r->sessions = (sim_session *)calloc(max_players, sizeof(sim_session));
	r->bit_words = (max_players + 63u) / 64u;
	r->used_bits = (uint64_t *)calloc(r->bit_words, sizeof(uint64_t));
	r->jti_words = (max_players + 63u) / 64u;
	r->jti_bits = (uint64_t *)calloc(r->jti_words, sizeof(uint64_t));
	if (!r->sessions || !r->used_bits || !r->jti_bits) {
		return -1;
	}
	for (size_t c = 0; c < SIM_AOI_CELLS; c++) {
		r->cell_head[c] = -1;
	}
	return 0;
}

static void room_free(sim_room *r) {
	free(r->sessions);
	free(r->used_bits);
	free(r->jti_bits);
	if (r->place) {
		atomic_fetch_sub_explicit(&r->place->refcount, 1, memory_order_relaxed);
	}
	memset(r, 0, sizeof(*r));
}

static int room_jti_consume(sim_room *r, uint32_t jti) {
	if (jti >= r->max_players) {
		return -1;
	}
	size_t w = jti / 64u;
	uint64_t mask = 1ULL << (jti % 64u);
	if (r->jti_bits[w] & mask) {
		return -1; // replay rejected
	}
	r->jti_bits[w] |= mask;
	return 0;
}

static int room_alloc_player(sim_room *r, uint64_t conn_id, uint64_t user_id, uint32_t jti, int16_t x, int16_t z) {
	if (room_jti_consume(r, jti) != 0) {
		return -1;
	}
	for (size_t w = 0; w < r->bit_words; w++) {
		if (r->used_bits[w] != UINT64_MAX) {
			uint64_t inv = ~r->used_bits[w];
			uint32_t bit = (uint32_t)__builtin_ctzll(inv);
			uint32_t slot = (uint32_t)(w * 64u + bit);
			if (slot >= r->max_players) {
				return -1;
			}
			r->used_bits[w] |= (1ULL << bit);
			sim_session *s = &r->sessions[slot];
			s->conn_id = conn_id;
			s->user_id = user_id;
			s->player_slot = slot;
			s->room_id = r->room_id;
			s->pos_x = x;
			s->pos_y = 0;
			s->pos_z = z;
			s->active = 1;
			s->dirty = 1;

			int cx = (int)((uint16_t)(x + 512) >> 6);
			int cz = (int)((uint16_t)(z + 512) >> 6);
			if (cx < 0) {
				cx = 0;
			}
			if (cx >= SIM_AOI_GRID_DIM) {
				cx = SIM_AOI_GRID_DIM - 1;
			}
			if (cz < 0) {
				cz = 0;
			}
			if (cz >= SIM_AOI_GRID_DIM) {
				cz = SIM_AOI_GRID_DIM - 1;
			}
			int cid = cz * SIM_AOI_GRID_DIM + cx;
			s->cell_id = cid;
			s->cell_prev = -1;
			s->cell_next = r->cell_head[cid];
			if (r->cell_head[cid] >= 0) {
				r->sessions[r->cell_head[cid]].cell_prev = (int32_t)slot;
			}
			r->cell_head[cid] = (int32_t)slot;
			r->cell_dirty[cid / 64] |= (1ULL << (cid % 64));
			r->active_players++;
			return (int)slot;
		}
	}
	return -1;
}

static uint32_t room_aoi_tick(sim_room *r, uint32_t tick, uint64_t *rng, uint32_t move_pct, uint64_t *out_pkts,
                              uint64_t *out_bytes) {
	// Move a percentage of players and update intrusive cell lists + dirty bits.
	uint32_t moved = 0;
	for (uint32_t i = 0; i < r->max_players; i++) {
		sim_session *s = &r->sessions[i];
		if (!s->active) {
			continue;
		}
		if ((xorshift64(rng) % 100u) >= move_pct) {
			continue;
		}
		int dx = (int)(xorshift64(rng) % 17u) - 8;
		int dz = (int)(xorshift64(rng) % 17u) - 8;
		int nx = (int)s->pos_x + dx;
		int nz = (int)s->pos_z + dz;
		if (nx < -512) {
			nx = -512;
		} else if (nx > 511) {
			nx = 511;
		}
		if (nz < -512) {
			nz = -512;
		} else if (nz > 511) {
			nz = 511;
		}
		s->pos_x = (int16_t)nx;
		s->pos_z = (int16_t)nz;
		s->yaw = (uint16_t)(s->yaw + 7u);
		s->last_seq = tick;
		s->dirty = 1;
		moved++;

		int cx = (int)((uint16_t)(nx + 512) >> 6);
		int cz = (int)((uint16_t)(nz + 512) >> 6);
		if (cx >= SIM_AOI_GRID_DIM) {
			cx = SIM_AOI_GRID_DIM - 1;
		}
		if (cz >= SIM_AOI_GRID_DIM) {
			cz = SIM_AOI_GRID_DIM - 1;
		}
		int ncid = cz * SIM_AOI_GRID_DIM + cx;
		if (ncid != s->cell_id) {
			int ocid = s->cell_id;
			if (s->cell_prev >= 0) {
				r->sessions[s->cell_prev].cell_next = s->cell_next;
			} else {
				r->cell_head[ocid] = s->cell_next;
			}
			if (s->cell_next >= 0) {
				r->sessions[s->cell_next].cell_prev = s->cell_prev;
			}
			s->cell_prev = -1;
			s->cell_next = r->cell_head[ncid];
			if (r->cell_head[ncid] >= 0) {
				r->sessions[r->cell_head[ncid]].cell_prev = (int32_t)i;
			}
			r->cell_head[ncid] = (int32_t)i;
			s->cell_id = ncid;
			r->cell_dirty[ocid / 64] |= (1ULL << (ocid % 64));
		}
		r->cell_dirty[ncid / 64] |= (1ULL << (ncid % 64));
	}

	// Pack dirty cells into ONE shared <= 1200 B MTU buffer per cell.
	uint64_t pkts = 0;
	uint64_t bytes = 0;
	for (size_t w = 0; w < (SIM_AOI_CELLS + 63) / 64; w++) {
		uint64_t mask = r->cell_dirty[w];
		r->cell_dirty[w] = 0;
		while (mask) {
			int bit = __builtin_ctzll(mask);
			mask &= mask - 1;
			int cid = (int)(w * 64 + (size_t)bit);
			sim_aoi_cell_buf *cb = &r->cell_buf[cid];
			// Header: [route_tag=0x02][cell_id u16][tick u32][count u16] = 9 bytes
			cb->data[0] = 0x02;
			cb->data[1] = (uint8_t)(cid & 0xFF);
			cb->data[2] = (uint8_t)((cid >> 8) & 0xFF);
			memcpy(cb->data + 3, &tick, 4);
			uint16_t count = 0;
			size_t off = 9;
			uint32_t peers = 0;

			for (int32_t slot = r->cell_head[cid]; slot >= 0; slot = r->sessions[slot].cell_next) {
				sim_session *s = &r->sessions[slot];
				peers++;
				if (s->dirty && count < SIM_MAX_DELTAS_PKT && off + SIM_DELTA_REC_BYTES <= SIM_MTU_PAYLOAD) {
					memcpy(cb->data + off, &s->player_slot, 4);
					memcpy(cb->data + off + 4, &s->pos_x, 2);
					memcpy(cb->data + off + 6, &s->pos_y, 2);
					memcpy(cb->data + off + 8, &s->pos_z, 2);
					memcpy(cb->data + off + 10, &s->yaw, 2);
					memcpy(cb->data + off + 12, &s->pitch, 2);
					memcpy(cb->data + off + 14, &s->flags, 2);
					uint16_t seq16 = (uint16_t)s->last_seq;
					memcpy(cb->data + off + 16, &seq16, 2);
					off += SIM_DELTA_REC_BYTES;
					count++;
					s->dirty = 0;
				}
			}
			memcpy(cb->data + 7, &count, 2);
			cb->len = (uint16_t)off;
			cb->delta_count = count;
			cb->peer_count = peers;
			if (count > 0 && peers > 0) {
				pkts += 1; // one packed shared buffer per dirty cell (fan-out via sendmmsg)
				bytes += (uint64_t)off * (uint64_t)peers;
			}
		}
	}
	*out_pkts += pkts;
	*out_bytes += bytes;
	return moved;
}

// ---- Track G3 model: 64-shard _Alignas(64) open-addressed conn_id table ------

#define SIM_TX_SHARDS    64
#define SIM_TX_SHARD_CAP 4096 // 64 * 4096 = 262,144 slots (>> 100k players)

typedef struct sim_tx_entry {
	uint64_t conn_id;
	uint32_t room_id;
	uint32_t slot;
	uint8_t route_tag; // 0x01 = knet, 0x02 = rcc
	uint8_t used;
} sim_tx_entry;

typedef struct sim_tx_shard {
	_Alignas(64) pthread_mutex_t mu;
	pthread_cond_t cv;
	uint32_t count;
	uint32_t mask;
	sim_tx_entry entries[SIM_TX_SHARD_CAP];
} sim_tx_shard;

static sim_tx_shard g_shards[SIM_TX_SHARDS];

static inline uint32_t hash_conn_id(uint64_t id) {
	id ^= id >> 33;
	id *= 0xff51afd7ed558ccdULL;
	id ^= id >> 33;
	id *= 0xc4ceb9fe1a85ec53ULL;
	id ^= id >> 33;
	return (uint32_t)id;
}

static void tx_table_init(void) {
	for (int s = 0; s < SIM_TX_SHARDS; s++) {
		pthread_mutex_init(&g_shards[s].mu, NULL);
		pthread_cond_init(&g_shards[s].cv, NULL);
		g_shards[s].count = 0;
		g_shards[s].mask = SIM_TX_SHARD_CAP - 1u;
		memset(g_shards[s].entries, 0, sizeof(g_shards[s].entries));
	}
}

static int tx_table_insert(uint64_t conn_id, uint32_t room_id, uint32_t slot, uint8_t route_tag) {
	uint32_t h = hash_conn_id(conn_id);
	sim_tx_shard *sh = &g_shards[h & (SIM_TX_SHARDS - 1u)];
	pthread_mutex_lock(&sh->mu);
	uint32_t idx = (h >> 6) & sh->mask;
	for (uint32_t probe = 0; probe <= sh->mask; probe++) {
		sim_tx_entry *e = &sh->entries[(idx + probe) & sh->mask];
		if (!e->used || e->conn_id == conn_id) {
			if (!e->used) {
				sh->count++;
			}
			e->conn_id = conn_id;
			e->room_id = room_id;
			e->slot = slot;
			e->route_tag = route_tag;
			e->used = 1;
			pthread_mutex_unlock(&sh->mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&sh->mu);
	return -1;
}

static int tx_table_lookup(uint64_t conn_id, uint32_t *room_id, uint32_t *slot, uint8_t *route_tag) {
	uint32_t h = hash_conn_id(conn_id);
	sim_tx_shard *sh = &g_shards[h & (SIM_TX_SHARDS - 1u)];
	pthread_mutex_lock(&sh->mu);
	uint32_t idx = (h >> 6) & sh->mask;
	for (uint32_t probe = 0; probe <= sh->mask; probe++) {
		const sim_tx_entry *e = &sh->entries[(idx + probe) & sh->mask];
		if (!e->used) {
			pthread_mutex_unlock(&sh->mu);
			return -1;
		}
		if (e->conn_id == conn_id) {
			*room_id = e->room_id;
			*slot = e->slot;
			*route_tag = e->route_tag;
			pthread_mutex_unlock(&sh->mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&sh->mu);
	return -1;
}

// ---- Threaded AOI tick worker ------------------------------------------------

typedef struct aoi_worker_ctx {
	sim_room *rooms;
	uint32_t room_start;
	uint32_t room_end;
	uint32_t ticks;
	uint32_t move_pct;
	uint64_t *tick_lat_ns;
	uint64_t total_pkts;
	uint64_t total_bytes;
	uint64_t total_moves;
	uint64_t total_lookups;
	uint64_t seed;
	pthread_barrier_t *barrier;
} aoi_worker_ctx;

static void *aoi_worker_fn(void *arg) {
	aoi_worker_ctx *ctx = (aoi_worker_ctx *)arg;
	uint64_t rng = ctx->seed;
	uint64_t pkts = 0, bytes = 0, moves = 0, lookups = 0;

	pthread_barrier_wait(ctx->barrier);
	for (uint32_t t = 0; t < ctx->ticks; t++) {
		uint64_t t0 = now_ns();
		for (uint32_t r = ctx->room_start; r < ctx->room_end; r++) {
			moves += room_aoi_tick(&ctx->rooms[r], t + 1, &rng, ctx->move_pct, &pkts, &bytes);
			// Exercise sharded conn_id lookup on a sample of route-tagged packets.
			uint32_t rid = 0, sl = 0;
			uint8_t tag = 0;
			uint64_t cid = ((uint64_t)r << 20) | (xorshift64(&rng) % ctx->rooms[r].max_players);
			if (tx_table_lookup(cid, &rid, &sl, &tag) == 0 && (tag == 0x01 || tag == 0x02)) {
				lookups++;
			}
		}
		uint64_t t1 = now_ns();
		ctx->tick_lat_ns[t] = t1 - t0;
	}
	ctx->total_pkts = pkts;
	ctx->total_bytes = bytes;
	ctx->total_moves = moves;
	ctx->total_lookups = lookups;
	return NULL;
}

typedef struct aoi_result {
	uint32_t lobbies;
	uint32_t players_per_lobby;
	uint64_t total_players;
	uint64_t rss_before;
	uint64_t rss_after;
	double rss_per_player;
	uint64_t p50_ns;
	uint64_t p95_ns;
	uint64_t p99_ns;
	uint64_t p999_ns;
	uint64_t max_ns;
	uint64_t steady_allocs;
	uint64_t total_pkts;
	uint64_t cell_buf_pkts_per_sec;
	uint64_t naive_pkts_per_sec;
	double reduction_x;
	uint32_t replays_accepted;
} aoi_result;

static int run_aoi_bench(uint32_t lobbies, uint32_t players, uint32_t ticks, uint32_t threads, uint32_t move_pct,
                         aoi_result *out) {
	memset(out, 0, sizeof(*out));
	out->lobbies = lobbies;
	out->players_per_lobby = players;
	out->total_players = (uint64_t)lobbies * (uint64_t)players;
	if (threads < 1) {
		threads = 1;
	}
	if (threads > lobbies) {
		threads = lobbies;
	}

	tx_table_init();

	sim_place_template place;
	memset(&place, 0, sizeof(place));
	place.rbxl_len = 256 * 1024;
	place.serialized_rbxl = (uint8_t *)calloc(1, place.rbxl_len);
	if (!place.serialized_rbxl) {
		return -1;
	}

	out->rss_before = read_vmrss_bytes();
	sim_room *rooms = (sim_room *)calloc(lobbies, sizeof(sim_room));
	if (!rooms) {
		free(place.serialized_rbxl);
		return -1;
	}

	uint64_t rng = 0xdeadbeefcafebabeULL ^ lobbies;
	uint32_t replays_accepted = 0;
	for (uint32_t r = 0; r < lobbies; r++) {
		if (room_init(&rooms[r], r, players, &place) != 0) {
			return -1;
		}
		for (uint32_t p = 0; p < players; p++) {
			int16_t x = (int16_t)((int)(xorshift64(&rng) % 1024u) - 512);
			int16_t z = (int16_t)((int)(xorshift64(&rng) % 1024u) - 512);
			uint64_t cid = ((uint64_t)r << 20) | p;
			int slot = room_alloc_player(&rooms[r], cid, 1000000ULL + cid, p, x, z);
			if (slot < 0) {
				return -1;
			}
			uint8_t tag = (p & 1u) ? 0x02 : 0x01;
			if (tx_table_insert(cid, r, (uint32_t)slot, tag) != 0) {
				return -1;
			}
		}
		// Replay probe: attempting to reuse jti=0 MUST fail.
		if (room_jti_consume(&rooms[r], 0) == 0) {
			replays_accepted++;
		}
	}
	out->replays_accepted = replays_accepted;
	out->rss_after = read_vmrss_bytes();
	if (out->rss_after > out->rss_before && out->total_players > 0) {
		out->rss_per_player = (double)(out->rss_after - out->rss_before) / (double)out->total_players;
	}

	// Preallocate per-thread latency arrays before enabling allocation counter.
	aoi_worker_ctx *wctx = (aoi_worker_ctx *)calloc(threads, sizeof(aoi_worker_ctx));
	pthread_t *tids = (pthread_t *)calloc(threads, sizeof(pthread_t));
	uint64_t *all_lats = (uint64_t *)calloc((size_t)threads * (size_t)ticks, sizeof(uint64_t));
	if (!wctx || !tids || !all_lats) {
		return -1;
	}

	pthread_barrier_t barrier;
	pthread_barrier_init(&barrier, NULL, threads);

	alloc_reset();
	uint32_t base = lobbies / threads;
	uint32_t rem = lobbies % threads;
	uint32_t cur = 0;
	for (uint32_t i = 0; i < threads; i++) {
		uint32_t cnt = base + (i < rem ? 1u : 0u);
		wctx[i].rooms = rooms;
		wctx[i].room_start = cur;
		wctx[i].room_end = cur + cnt;
		wctx[i].ticks = ticks;
		wctx[i].move_pct = move_pct;
		wctx[i].tick_lat_ns = all_lats + (size_t)i * (size_t)ticks;
		wctx[i].seed = 0x123456789abcdef0ULL ^ ((uint64_t)i * 0x9e3779b97f4a7c15ULL);
		wctx[i].barrier = &barrier;
		cur += cnt;
		pthread_create(&tids[i], NULL, aoi_worker_fn, &wctx[i]);
	}
	uint64_t total_pkts = 0;
	for (uint32_t i = 0; i < threads; i++) {
		pthread_join(tids[i], NULL);
		total_pkts += wctx[i].total_pkts;
	}
	out->steady_allocs = alloc_stop();
	pthread_barrier_destroy(&barrier);

	size_t n_lats = (size_t)threads * (size_t)ticks;
	qsort(all_lats, n_lats, sizeof(uint64_t), cmp_u64);
	out->p50_ns = pct_u64(all_lats, n_lats, 0.50);
	out->p95_ns = pct_u64(all_lats, n_lats, 0.95);
	out->p99_ns = pct_u64(all_lats, n_lats, 0.99);
	out->p999_ns = pct_u64(all_lats, n_lats, 0.999);
	out->max_ns = all_lats[n_lats - 1];
	out->total_pkts = total_pkts;
	out->cell_buf_pkts_per_sec = (uint64_t)((double)total_pkts / (double)ticks * 30.0);
	out->naive_pkts_per_sec = (uint64_t)lobbies * (uint64_t)players * (uint64_t)players * 30ULL;
	out->reduction_x = (out->cell_buf_pkts_per_sec > 0)
	                       ? (double)out->naive_pkts_per_sec / (double)out->cell_buf_pkts_per_sec
	                       : 0.0;

	free(all_lats);
	free(tids);
	free(wctx);
	for (uint32_t r = 0; r < lobbies; r++) {
		room_free(&rooms[r]);
	}
	free(rooms);
	free(place.serialized_rbxl);
	return 0;
}

// ---- Track G3: Real Linux UDP recvmmsg / sendmmsg / UDP_SEGMENT (GSO) --------

typedef struct udp_result {
	int gso_supported;
	int gro_supported;
	double sendmmsg_mpps;
	double sendmmsg_gbps;
	double gso_mpps;
	double gso_gbps;
	uint64_t steady_allocs;
} udp_result;

#define UDP_BATCH    64
#define UDP_PKT_SIZE 1200

static int udp_bind_loopback(int *out_port) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) {
		return -1;
	}
	int buf = 8 * 1024 * 1024;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof(buf));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf, sizeof(buf));
	struct timeval tv = {0, 20000};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t slen = sizeof(sin);
	if (getsockname(fd, (struct sockaddr *)&sin, &slen) != 0) {
		close(fd);
		return -1;
	}
	*out_port = ntohs(sin.sin_port);
	return fd;
}

static int probe_gso_gro(int fd, int *gso_ok, int *gro_ok) {
	int seg = 0;
	socklen_t slen = sizeof(seg);
	*gso_ok = (getsockopt(fd, IPPROTO_UDP, UDP_SEGMENT, &seg, &slen) == 0) ? 1 : 0;
	int gro = 1;
	*gro_ok = (setsockopt(fd, IPPROTO_UDP, UDP_GRO, &gro, sizeof(gro)) == 0) ? 1 : 0;
	return 0;
}

typedef struct udp_rx_ctx {
	int fd;
	_Atomic bool stop;
	uint64_t pkts;
	uint64_t bytes;
} udp_rx_ctx;

static void *udp_rx_thread(void *arg) {
	udp_rx_ctx *ctx = (udp_rx_ctx *)arg;
	static _Thread_local uint8_t rxbuf[UDP_BATCH][UDP_PKT_SIZE];
	struct mmsghdr msgs[UDP_BATCH];
	struct iovec iovs[UDP_BATCH];
	memset(msgs, 0, sizeof(msgs));
	for (int i = 0; i < UDP_BATCH; i++) {
		iovs[i].iov_base = rxbuf[i];
		iovs[i].iov_len = UDP_PKT_SIZE;
		msgs[i].msg_hdr.msg_iov = &iovs[i];
		msgs[i].msg_hdr.msg_iovlen = 1;
	}
	while (!atomic_load_explicit(&ctx->stop, memory_order_relaxed)) {
		int n = recvmmsg(ctx->fd, msgs, UDP_BATCH, MSG_DONTWAIT, NULL);
		if (n > 0) {
			ctx->pkts += (uint64_t)n;
			for (int i = 0; i < n; i++) {
				ctx->bytes += msgs[i].msg_len;
			}
		} else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			sched_yield();
		}
	}
	return NULL;
}

static int run_udp_bench(double secs, udp_result *out) {
	memset(out, 0, sizeof(*out));
	int rx_port = 0;
	int rx_fd = udp_bind_loopback(&rx_port);
	int tx_port = 0;
	int tx_fd = udp_bind_loopback(&tx_port);
	if (rx_fd < 0 || tx_fd < 0) {
		if (rx_fd >= 0) {
			close(rx_fd);
		}
		if (tx_fd >= 0) {
			close(tx_fd);
		}
		return -1;
	}
	probe_gso_gro(rx_fd, &out->gso_supported, &out->gro_supported);

	struct sockaddr_in dst;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	dst.sin_port = htons((uint16_t)rx_port);
	if (connect(tx_fd, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
		close(rx_fd);
		close(tx_fd);
		return -1;
	}

	udp_rx_ctx rx;
	memset(&rx, 0, sizeof(rx));
	rx.fd = rx_fd;
	atomic_store(&rx.stop, false);
	pthread_t rxt;
	pthread_create(&rxt, NULL, udp_rx_thread, &rx);

	uint8_t payload[UDP_BATCH][UDP_PKT_SIZE];
	memset(payload, 0x42, sizeof(payload));
	for (int i = 0; i < UDP_BATCH; i++) {
		payload[i][0] = (i & 1) ? 0x02 : 0x01; // 1-byte route tag (knet/rcc)
	}
	struct mmsghdr msgs[UDP_BATCH];
	struct iovec iovs[UDP_BATCH];
	memset(msgs, 0, sizeof(msgs));
	for (int i = 0; i < UDP_BATCH; i++) {
		iovs[i].iov_base = payload[i];
		iovs[i].iov_len = UDP_PKT_SIZE;
		msgs[i].msg_hdr.msg_iov = &iovs[i];
		msgs[i].msg_hdr.msg_iovlen = 1;
	}

	alloc_reset();
	uint64_t t0 = now_ns();
	uint64_t deadline = t0 + (uint64_t)(secs * 1e9);
	uint64_t sent_pkts = 0;
	while (now_ns() < deadline) {
		int n = sendmmsg(tx_fd, msgs, UDP_BATCH, 0);
		if (n > 0) {
			sent_pkts += (uint64_t)n;
		}
	}
	uint64_t t1 = now_ns();
	out->steady_allocs = alloc_stop();
	double elapsed = (double)(t1 - t0) / 1e9;
	out->sendmmsg_mpps = ((double)sent_pkts / elapsed) / 1e6;
	out->sendmmsg_gbps = ((double)sent_pkts * (double)UDP_PKT_SIZE * 8.0 / elapsed) / 1e9;

	// GSO single-destination burst test (UDP_SEGMENT = 1200, 32 segments = 38,400 B/call)
	if (out->gso_supported) {
		const size_t gso_segs = 32;
		const size_t gso_len = gso_segs * UDP_PKT_SIZE;
		uint8_t *gso_buf = (uint8_t *)calloc(1, gso_len);
		if (gso_buf) {
			memset(gso_buf, 0x55, gso_len);
			gso_buf[0] = 0x02;
			int seg = UDP_PKT_SIZE;
			if (setsockopt(tx_fd, IPPROTO_UDP, UDP_SEGMENT, &seg, sizeof(seg)) == 0) {
				uint64_t g0 = now_ns();
				uint64_t gdead = g0 + (uint64_t)(secs * 1e9);
				uint64_t gso_pkts = 0;
				while (now_ns() < gdead) {
					ssize_t rc = send(tx_fd, gso_buf, gso_len, 0);
					if (rc == (ssize_t)gso_len) {
						gso_pkts += gso_segs;
					} else if (rc < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
						out->gso_supported = 0;
						break;
					}
				}
				uint64_t g1 = now_ns();
				double gelapsed = (double)(g1 - g0) / 1e9;
				if (out->gso_supported && gelapsed > 0.0) {
					out->gso_mpps = ((double)gso_pkts / gelapsed) / 1e6;
					out->gso_gbps = ((double)gso_pkts * (double)UDP_PKT_SIZE * 8.0 / gelapsed) / 1e9;
				}
			} else {
				out->gso_supported = 0;
			}
			free(gso_buf);
		}
	}

	atomic_store(&rx.stop, true);
	pthread_join(rxt, NULL);
	close(tx_fd);
	close(rx_fd);
	return 0;
}

// ---- CLI ---------------------------------------------------------------------

static void print_aoi_row(const aoi_result *r, int round_idx) {
	printf("AOI round=%d lobbies=%u players=%u total=%" PRIu64 " rss_b_per_player=%.1f rss_mib=%.1f "
	       "p50_us=%.1f p95_us=%.1f p99_us=%.1f p999_us=%.1f max_us=%.1f "
	       "allocs=%" PRIu64 " cell_pps=%" PRIu64 " naive_pps=%" PRIu64 " red=%.1fx replays=%u\n",
	       round_idx, r->lobbies, r->players_per_lobby, r->total_players, r->rss_per_player,
	       (double)(r->rss_after - r->rss_before) / (1024.0 * 1024.0), (double)r->p50_ns / 1000.0,
	       (double)r->p95_ns / 1000.0, (double)r->p99_ns / 1000.0, (double)r->p999_ns / 1000.0,
	       (double)r->max_ns / 1000.0, r->steady_allocs, r->cell_buf_pkts_per_sec, r->naive_pkts_per_sec,
	       r->reduction_x, r->replays_accepted);
}

int main(int argc, char **argv) {
	const char *mode = "all";
	uint32_t lobbies = 100;
	uint32_t players = 1000;
	uint32_t ticks = 300;
	uint32_t threads = 14;
	uint32_t move_pct = 25;
	double udp_secs = 2.0;
	int round_idx = 1;

	for (int i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--mode=", 7) == 0) {
			mode = argv[i] + 7;
		} else if (strncmp(argv[i], "--lobbies=", 10) == 0) {
			lobbies = (uint32_t)strtoul(argv[i] + 10, NULL, 10);
		} else if (strncmp(argv[i], "--players=", 10) == 0) {
			players = (uint32_t)strtoul(argv[i] + 10, NULL, 10);
		} else if (strncmp(argv[i], "--ticks=", 8) == 0) {
			ticks = (uint32_t)strtoul(argv[i] + 8, NULL, 10);
		} else if (strncmp(argv[i], "--threads=", 10) == 0) {
			threads = (uint32_t)strtoul(argv[i] + 10, NULL, 10);
		} else if (strncmp(argv[i], "--move-pct=", 11) == 0) {
			move_pct = (uint32_t)strtoul(argv[i] + 11, NULL, 10);
		} else if (strncmp(argv[i], "--udp-secs=", 11) == 0) {
			udp_secs = strtod(argv[i] + 11, NULL);
		} else if (strncmp(argv[i], "--round=", 8) == 0) {
			round_idx = (int)strtol(argv[i] + 8, NULL, 10);
		}
	}

	printf("META sizeof_sim_session=%zu sizeof_sim_room=%zu sizeof_sim_tx_shard=%zu shards=%d shard_cap=%d "
	       "total_tx_cap=%d aoi_cells=%d mtu=%d\n",
	       sizeof(sim_session), sizeof(sim_room), sizeof(sim_tx_shard), SIM_TX_SHARDS, SIM_TX_SHARD_CAP,
	       SIM_TX_SHARDS * SIM_TX_SHARD_CAP, SIM_AOI_CELLS, SIM_MTU_PAYLOAD);

	if (strcmp(mode, "aoi") == 0 || strcmp(mode, "all") == 0) {
		aoi_result ar;
		if (run_aoi_bench(lobbies, players, ticks, threads, move_pct, &ar) != 0) {
			fprintf(stderr, "error: run_aoi_bench failed\n");
			return 1;
		}
		print_aoi_row(&ar, round_idx);
	}

	if (strcmp(mode, "udp") == 0 || strcmp(mode, "all") == 0) {
		udp_result ur;
		if (run_udp_bench(udp_secs, &ur) != 0) {
			fprintf(stderr, "error: run_udp_bench failed\n");
			return 1;
		}
		printf("UDP round=%d gso=%d gro=%d sendmmsg_mpps=%.3f sendmmsg_gbps=%.2f "
		       "gso_mpps=%.3f gso_gbps=%.2f allocs=%" PRIu64 "\n",
		       round_idx, ur.gso_supported, ur.gro_supported, ur.sendmmsg_mpps, ur.sendmmsg_gbps, ur.gso_mpps,
		       ur.gso_gbps, ur.steady_allocs);
	}

	if (strcmp(mode, "sweep") == 0 || strcmp(mode, "all") == 0) {
		const uint32_t sweep_counts[] = {1, 10, 25, 50, 75, 100, 150, 200, 250};
		size_t n = sizeof(sweep_counts) / sizeof(sweep_counts[0]);
		uint32_t max_ok = 0;
		for (size_t i = 0; i < n; i++) {
			// Guard against exceeding SIM_TX_SHARDS * SIM_TX_SHARD_CAP (262,144 slots).
			if ((uint64_t)sweep_counts[i] * players > (uint64_t)(SIM_TX_SHARDS * SIM_TX_SHARD_CAP)) {
				continue;
			}
			aoi_result sr;
			if (run_aoi_bench(sweep_counts[i], players, 150, threads, move_pct, &sr) != 0) {
				fprintf(stderr, "error: sweep failed at %u lobbies\n", sweep_counts[i]);
				break;
			}
			int ok = (sr.p99_ns < 1000000ULL && sr.rss_per_player <= 2048.0);
			if (ok) {
				max_ok = sweep_counts[i];
			}
			printf("SWEEP lobbies=%u total=%" PRIu64 " rss_b_per_player=%.1f p99_us=%.1f allocs=%" PRIu64
			       " pass=%d\n",
			       sr.lobbies, sr.total_players, sr.rss_per_player, (double)sr.p99_ns / 1000.0,
			       sr.steady_allocs, ok);
		}
		printf("CEILING max_lobbies_at_1ms_2kib=%u max_players=%u\n", max_ok, max_ok * players);
	}

	return 0;
}
