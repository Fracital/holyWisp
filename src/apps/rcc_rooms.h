/*
 * apps/rcc_rooms.h - First-party Roblox RCC game room module (`use rcc_rooms;`).
 *
 * Ports local-rcc (frames, .rbxl loader, replication schema, bit-level codec, join batch
 * replicator, replay loader, and wt-relay session state machine) directly onto holyWisp's
 * app-module ABI (include/holywisp/app.h) and event loop without knsvc or external link deps.
 *
 * Threading: the room registry is guarded by an internal mutex; each WebSocket session is
 * driven on the holyWisp worker loop thread that owns the connection.
 */
#ifndef HOLYWISP_RCC_ROOMS_H
#define HOLYWISP_RCC_ROOMS_H

#include "holywisp/app.h"
#include "holywisp/buf.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- wt-relay frame format: [type u8][id u32 BE][payload] -------------------------------------

enum hw_rcc_frame_type {
	HW_RCC_T_DGRAM = 1,
	HW_RCC_T_OPEN = 2,
	HW_RCC_T_DATA = 3,
	HW_RCC_T_FIN = 4,
	HW_RCC_T_RESET = 5,
	HW_RCC_T_INCOMING = 6,
	HW_RCC_T_CANCEL = 7
};

#define HW_RCC_STREAM_HDR_LEN      7
#define HW_RCC_INLINE_STREAMS      8
#define HW_RCC_MAX_STREAMS         64
#define HW_RCC_MAX_SERVICES        128
#define HW_RCC_MAX_ROOMS           128
#define HW_RCC_MAX_PLAYERS         4096
#define HW_RCC_DEFAULT_MAX_PLAYERS 1024
#define HW_RCC_REPLAY_WINDOW_BITS  8192
#define HW_RCC_MAX_HTTP_BODY       8192u
#define HW_RCC_MAX_UPLOAD_BODY     (64u << 20)

typedef struct hw_rcc_frame {
	uint8_t type;
	uint32_t id;
	const uint8_t *payload;
	size_t len;
} hw_rcc_frame;

int hw_rcc_frame_parse(const uint8_t *data, size_t len, hw_rcc_frame *out);
int hw_rcc_frame_encode(hw_buf *out, uint8_t type, uint32_t id, const void *payload, size_t len);

// ---- per-stream channel framing: 7-byte header then [u32 BE: bit31 flag | len][body] ----------

typedef struct hw_rcc_stream_rx {
	hw_buf buf;
	int have_hdr;
	uint8_t hdr[HW_RCC_STREAM_HDR_LEN];
	uint64_t messages;
	uint64_t bytes;
} hw_rcc_stream_rx;

typedef void (*hw_rcc_msg_cb)(void *ud, uint32_t stream_id, const uint8_t hdr[HW_RCC_STREAM_HDR_LEN], int flag,
                              const uint8_t *body, size_t len);

int hw_rcc_stream_feed(hw_rcc_stream_rx *rx, uint32_t stream_id, const void *data, size_t len, hw_rcc_msg_cb cb,
                       void *ud);
int hw_rcc_stream_msg_encode(hw_buf *out, int flag, const void *body, size_t len);

// ---- Roblox binary place format (.rbxl / .rbxm) -----------------------------------------------

typedef enum hw_rcc_prop_type {
	HW_RCC_PT_STRING = 0x01,
	HW_RCC_PT_BOOL = 0x02,
	HW_RCC_PT_INT32 = 0x03,
	HW_RCC_PT_FLOAT = 0x04,
	HW_RCC_PT_DOUBLE = 0x05,
	HW_RCC_PT_UDIM = 0x06,
	HW_RCC_PT_UDIM2 = 0x07,
	HW_RCC_PT_RAY = 0x08,
	HW_RCC_PT_FACES = 0x09,
	HW_RCC_PT_AXES = 0x0A,
	HW_RCC_PT_BRICKCOLOR = 0x0B,
	HW_RCC_PT_COLOR3 = 0x0C,
	HW_RCC_PT_VECTOR2 = 0x0D,
	HW_RCC_PT_VECTOR3 = 0x0E,
	HW_RCC_PT_CFRAME = 0x10,
	HW_RCC_PT_ENUM = 0x12,
	HW_RCC_PT_REF = 0x13,
	HW_RCC_PT_VECTOR3INT16 = 0x14,
	HW_RCC_PT_NUMBERSEQ = 0x15,
	HW_RCC_PT_COLORSEQ = 0x16,
	HW_RCC_PT_NUMBERRANGE = 0x17,
	HW_RCC_PT_RECT = 0x18,
	HW_RCC_PT_PHYSPROPS = 0x19,
	HW_RCC_PT_COLOR3U8 = 0x1A,
	HW_RCC_PT_INT64 = 0x1B,
	HW_RCC_PT_SHAREDSTRING = 0x1C,
	HW_RCC_PT_OPTCFRAME = 0x1E,
	HW_RCC_PT_UNIQUEID = 0x1F,
	HW_RCC_PT_FONT = 0x20,
	HW_RCC_PT_SECURITYCAPS = 0x21,
	HW_RCC_PT_CONTENT = 0x22
} hw_rcc_prop_type;

typedef struct hw_rcc_prop {
	char *name;
	uint8_t type;
	uint8_t *raw;
	size_t raw_len;
} hw_rcc_prop;

typedef struct hw_rcc_instance {
	int32_t ref;
	int32_t parent;
	uint32_t class_id;
	hw_rcc_prop *props;
	size_t prop_count;
} hw_rcc_instance;

typedef struct hw_rcc_class {
	uint32_t id;
	char *name;
	int is_service;
	size_t instance_count;
} hw_rcc_class;

typedef struct hw_rcc_place {
	hw_rcc_class *classes;
	size_t class_count;
	hw_rcc_instance *instances;
	size_t instance_count;
	char **shared_strings;
	size_t *shared_string_lens;
	size_t shared_string_count;
} hw_rcc_place;

int hw_rcc_place_load(const char *path, hw_rcc_place *out, char *err, size_t err_cap);
void hw_rcc_place_free(hw_rcc_place *p);
const hw_rcc_class *hw_rcc_place_class(const hw_rcc_place *p, uint32_t class_id);
const hw_rcc_prop *hw_rcc_instance_prop(const hw_rcc_instance *in, const char *name);
void hw_rcc_instance_name(const hw_rcc_instance *in, char *out, size_t cap);

int hw_rcc_rot_from_id(uint8_t id, float m[9]);
uint8_t hw_rcc_rot_to_id(const float m[9]);

// ---- replication schema (schema.json) and 0x81 service refs -----------------------------------

typedef struct hw_rcc_schema_prop {
	char *name;
	uint8_t type;
	uint16_t id;
} hw_rcc_schema_prop;

typedef struct hw_rcc_schema_class {
	char *name;
	hw_rcc_schema_prop *props;
	size_t prop_count;
} hw_rcc_schema_class;

typedef struct hw_rcc_schema {
	hw_rcc_schema_class *classes;
	size_t class_count;
} hw_rcc_schema;

typedef struct hw_rcc_service_ids {
	int class_id[HW_RCC_MAX_SERVICES];
	uint32_t id[HW_RCC_MAX_SERVICES];
	size_t count;
} hw_rcc_service_ids;

int hw_rcc_schema_load(const char *path, hw_rcc_schema *out, char *err, size_t err_cap);
void hw_rcc_schema_free(hw_rcc_schema *s);
int hw_rcc_schema_class_id(const hw_rcc_schema *s, const char *name);
int hw_rcc_schema_prop_index(const hw_rcc_schema *s, int class_id, const char *name);
int hw_rcc_services_parse(const uint8_t *msg, size_t len, hw_rcc_service_ids *out);
int hw_rcc_services_find(const uint8_t *msg, size_t len, int class_id, uint32_t *id_out);

// ---- bit-level writer/reader ------------------------------------------------------------------

typedef struct hw_rcc_bits {
	hw_buf buf;
	uint32_t bitpos;
} hw_rcc_bits;

typedef struct hw_rcc_bitreader {
	const uint8_t *data;
	size_t len;
	size_t bit;
} hw_rcc_bitreader;

void hw_rcc_bits_init(hw_rcc_bits *b);
void hw_rcc_bits_free(hw_rcc_bits *b);
int hw_rcc_bits_write(hw_rcc_bits *b, uint64_t value, unsigned nbits);
int hw_rcc_bits_write_bytes(hw_rcc_bits *b, const void *data, size_t len);
int hw_rcc_bits_write_varint(hw_rcc_bits *b, uint64_t v);
int hw_rcc_bits_write_string(hw_rcc_bits *b, const char *s, size_t len);
void hw_rcc_bits_align(hw_rcc_bits *b);

int hw_rcc_br_read(hw_rcc_bitreader *r, unsigned nbits, uint64_t *out);
int hw_rcc_br_varint(hw_rcc_bitreader *r, uint64_t *out);
size_t hw_rcc_br_remaining_bits(const hw_rcc_bitreader *r);

// ---- join batch replicator and template replay ------------------------------------------------

typedef struct hw_rcc_replicator hw_rcc_replicator;

hw_rcc_replicator *hw_rcc_replicator_new(const hw_rcc_place *place, const hw_rcc_schema *schema);
void hw_rcc_replicator_free(hw_rcc_replicator *r);
int hw_rcc_replicator_join_batch(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *out,
                                 size_t *instance_count);
// Build join batch (0xba 0x16 0x04) plus optional ProtectedString bytecode dictionary (0xba 0x16 0x01).
// ps_limit: 0 = omit ProtectedString props, >0 = emit up to ps_limit unique entries, <0 = unlimited.
int hw_rcc_replicator_join_batch_with_scripts(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *ps_dict_out,
                                              int ps_limit, hw_buf *out, size_t *instance_count);
int hw_rcc_replicator_service_props(hw_rcc_replicator *r, const hw_rcc_service_ids *svc, hw_buf *out,
                                    size_t *prop_count);

typedef struct hw_rcc_replay_event {
	uint8_t kind;
	uint8_t hdr[HW_RCC_STREAM_HDR_LEN];
	const uint8_t *data;
	size_t len;
} hw_rcc_replay_event;

typedef struct hw_rcc_replay {
	uint8_t *blob;
	hw_rcc_replay_event *events;
	size_t count;
} hw_rcc_replay;

int hw_rcc_replay_load(const char *path, hw_rcc_replay *out, char *err, size_t err_cap);
void hw_rcc_replay_free(hw_rcc_replay *r);

// ---- security helpers (shared with conn.c WS upgrade guard) -----------------------------------

// Returns 1 iff Origin's host[:port] matches Host (case-insensitive), matching local-rcc same_origin().
int hw_rcc_same_origin(const char *origin, const char *host);

// Validates `place_name` and resolves it strictly within `places_dir` (no traversal, no symlink escape).
// Returns 0 on success with canonical path in `out`, or -1 on rejection/error.
int hw_rcc_resolve_place_path(const char *places_dir, const char *place_name, char *out, size_t out_cap, char *err,
                              size_t err_cap);

// ---- holyWisp app module entry point ----------------------------------------------------------

const hw_app_module *hw_app_rcc_rooms_v1(void);

// Size diagnostics for slab/session memory budgeting tests.
size_t hw_rcc_session_sizeof(void);
size_t hw_rcc_room_sizeof(void);

// 30 Hz room tick: flushes dirty AOI cells across all active lobbies, returning packets fanned out.
size_t hw_rcc_rooms_tick(void *state);

// Roblox 0.745 ID_PHYSICS (0xa1) datagram header parser and native HRP ref remapper.
typedef struct hw_rcc_physics_dgram_hdr {
	size_t a1_off;
	size_t blocks_off;
	uint64_t seq;
	uint32_t tick;
	uint8_t has_kind_hdr;
} hw_rcc_physics_dgram_hdr;

// Parses kind=0x04 RFC 9000 varint header ([0x04][varint seq][u8 sub][0xa1][u32 tick][u32 hdr][u32 subhdr])
// or raw [0xa1] framing. Returns 1 on valid ID_PHYSICS header, 0 otherwise. Never scans payload for 0xa1.
int hw_rcc_physics_dgram_parse_hdr(const uint8_t *p, size_t len, hw_rcc_physics_dgram_hdr *out);

// Rewrites only the matched src_hrp_id entry -> dst_hrp_id inside an ID_PHYSICS (0xa1) datagram,
// preserving tick, hdr, subhdr, meta, orientation quaternion, and linear/angular velocity verbatim,
// wrapped with kind=0x04 + RFC 9000 varint out_seq + 0x00. Returns bytes written (>0), 0 if no match, -1 if small.
int hw_rcc_physics_dgram_remap_hrp(const uint8_t *in, size_t in_len, uint32_t src_hrp_id, uint32_t dst_hrp_id,
                                   uint64_t out_seq, uint8_t *out, size_t out_cap);

// Structurally walks a 0xba replication packet from opcode boundaries (never scanning payload bytes),
// relays only the sender's matched Humanoid properties (0x0f04 MoveDirection 12B, 0x0f07 NetworkHumanoidState 2B)
// and schema-typed Animator (0x513f -> dst_anim_id) / Humanoid (src_hum_id -> dst_hum_id) 0xf6 events,
// skipping entries belonging to other players. Stops cleanly on unknown opcodes/props/events rather than
// copying trailing bytes or double-terminating. Writes 0xba + matched entries + exactly one 0x00 terminator.
// Returns bytes written (>0), 0 if no entries matched, -1 if out_cap is too small.
int hw_rcc_build_anim_relay(const uint8_t *body, size_t len, uint32_t src_hum_id, uint32_t dst_hum_id,
                            uint32_t src_anim_id, uint32_t dst_anim_id, uint8_t *out, size_t out_cap);

// Classifies a 0xdd property write on a session-owned Tool oid.
// Returns 0 (ignore non-Parent property such as 0x2851), 1 (unequip), or 2 (equip).
int hw_rcc_tool_dd_classify(int has_parent_prop, uint16_t parent_prop_id, uint16_t prop_id, uint8_t val_flag,
                            uint32_t new_parent, uint32_t backpack_id);

#ifdef __cplusplus
}
#endif

#endif
