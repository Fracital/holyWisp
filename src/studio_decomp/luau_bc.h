#ifndef HW_LUAU_BC_H
#define HW_LUAU_BC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	LUAU_OPMODE_NONE = 0,
	LUAU_OPMODE_A,
	LUAU_OPMODE_AB,
	LUAU_OPMODE_ABC,
	LUAU_OPMODE_AD,
	LUAU_OPMODE_AC,
	LUAU_OPMODE_E
} LuauOpMode;

typedef struct {
	const char *name;
	LuauOpMode mode;
	uint8_t has_aux;
} LuauOpcodeInfo;

typedef enum {
	LUAU_CONST_NIL = 0,
	LUAU_CONST_BOOL = 1,
	LUAU_CONST_NUM = 2,
	LUAU_CONST_STR = 3,
	LUAU_CONST_IMPORT = 4,
	LUAU_CONST_TABLE = 5,
	LUAU_CONST_CLOSURE = 6,
	LUAU_CONST_VEC = 7,
	LUAU_CONST_TABLE_CONST = 8
} LuauConstTag;

typedef struct {
	uint32_t key_idx;
	uint32_t val_idx;
} LuauTableConstPair;

typedef struct {
	uint8_t tag;
	union {
		uint8_t b;
		double num;
		uint32_t str_idx; /* 1-based index into bc->strings (0 = empty) */
		uint32_t import_id;
		struct {
			uint32_t *keys;
			uint32_t len;
		} tbl;
		uint32_t closure_id;
		float vec[4];
		struct {
			LuauTableConstPair *pairs;
			uint32_t len;
		} tbl_const;
	} u;
} LuauConst;

typedef struct {
	uint32_t name_idx; /* 1-based into bc->strings */
	uint32_t start_pc;
	uint32_t end_pc;
	uint8_t reg;
} LuauLocVar;

typedef struct {
	uint32_t id;
	uint8_t maxstack;
	uint8_t numparams;
	uint8_t nups;
	uint8_t is_vararg;
	uint8_t flags;
	uint8_t has_lineinfo;
	uint32_t typeinfo_len;
	uint32_t sizecode;
	uint32_t *code;
	uint32_t sizek;
	LuauConst *consts;
	uint32_t sizep;
	uint32_t *children;
	uint32_t linedefined;
	uint32_t debugname_idx; /* 1-based into bc->strings */
	uint32_t nlocvars;
	LuauLocVar *locvars;
	uint32_t nupvalnames;
	uint32_t *upvalnames; /* 1-based into bc->strings */
} LuauProto;

typedef struct {
	uint8_t idx;
	uint32_t name_idx; /* 1-based into bc->strings */
} LuauUserdataType;

typedef enum {
	LUAU_OPCODE_MODE_STANDARD = 0,
	LUAU_OPCODE_MODE_MUL227 = 1
} LuauEncodingMode;

typedef struct {
	uint8_t version;
	uint8_t types_version;
	uint8_t opcode_mode;
	uint32_t str_count;
	char **strings;
	uint32_t *str_lens;
	uint32_t userdata_count;
	LuauUserdataType *userdata_types;
	uint32_t proto_count;
	LuauProto *protos;
	uint32_t mainid;
	size_t bytes_consumed;
	size_t bytes_total;
	char error[256];
} LuauBytecode;

typedef struct {
	uint32_t pc;
	uint8_t size;
	uint8_t op;
	uint8_t a;
	uint8_t b;
	uint8_t c;
	int32_t d;
	int32_t e;
	uint32_t aux;
} LuauInsn;

/* Opcode table (indices 0..82) matching Luau bytecode v7 standard encoding. */
extern const LuauOpcodeInfo LUAU_OPCODE_TABLE[];
extern const size_t LUAU_OPCODE_COUNT;

/* Builtin table lookup for FASTCALL* hints (0..98). Returns NULL if unknown. */
const char *luau_builtin_name(uint32_t id);

/* Decode a raw opcode byte according to standard vs mul227 encoding. */
static inline uint8_t luau_decode_op(uint8_t raw, uint8_t mode) {
	return mode == LUAU_OPCODE_MODE_MUL227 ? (uint8_t)((raw * 203u) & 0xFFu) : raw;
}

/* Parse a Luau bytecode buffer (v3..v10, incl. v7/t3 and constant tag 8).
 * Returns 0 on success, non-zero on error (message stored in out->error). */
int luau_bc_parse(const uint8_t *data, size_t len, LuauBytecode *out);

/* Free all allocations owned by bc. Safe on zeroed or partially parsed structs. */
void luau_bc_free(LuauBytecode *bc);

/* Return NUL-terminated string for a 1-based string table index, or "" if invalid. */
const char *luau_bc_string(const LuauBytecode *bc, uint32_t idx1);

/* Decode all instructions in a proto. Caller frees *out_insns.
 * Returns 0 on success, -1 on OOM. */
int luau_proto_decode_insns(const LuauProto *proto, uint8_t opcode_mode, LuauInsn **out_insns, size_t *out_count);

/* Compute branch target PC for a jump instruction. */
int64_t luau_insn_target_pc(const LuauInsn *ins);

/* Check whether a string is a valid Luau identifier and not a reserved keyword. */
int luau_is_valid_ident(const char *s);

/* RBXM container helper (optional dlopen of libzstd, fallback to zstd CLI). */
typedef struct {
	int32_t ref;
	char *class_name;
	char *path;
	uint8_t *raw;
	size_t raw_len;
	int is_bytecode;
	uint8_t prop_type;
} LuauRbxmScript;

typedef struct {
	LuauRbxmScript *scripts;
	size_t count;
	char compression[16];
	char error[256];
} LuauRbxmContainer;

/* Parse a binary RBXM buffer into script records.
 * On wasm/freestanding builds without OS support, ZSTD chunks return an error. */
int luau_rbxm_parse(const uint8_t *data, size_t len, LuauRbxmContainer *out);
void luau_rbxm_free(LuauRbxmContainer *c);

/* Optional: load libzstd via dlopen for in-process decompression.
 * Returns 1 if libzstd is loaded, 0 otherwise. */
int luau_zstd_available(void);

#ifdef __cplusplus
}
#endif

#endif /* HW_LUAU_BC_H */
