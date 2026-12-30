#define _POSIX_C_SOURCE 200809L
#include "luau_bc.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__wasm__) && !defined(__EMSCRIPTEN__) && !defined(_WIN32)
#define HW_LUAU_POSIX_ZSTD 1
#include <dlfcn.h>
#include <unistd.h>
#else
#define HW_LUAU_POSIX_ZSTD 0
#endif

const LuauOpcodeInfo LUAU_OPCODE_TABLE[] = {
    {"NOP", LUAU_OPMODE_NONE, 0},       {"BREAK", LUAU_OPMODE_NONE, 0},       {"LOADNIL", LUAU_OPMODE_A, 0},
    {"LOADB", LUAU_OPMODE_ABC, 0},      {"LOADN", LUAU_OPMODE_AD, 0},         {"LOADK", LUAU_OPMODE_AD, 0},
    {"MOVE", LUAU_OPMODE_AB, 0},        {"GETGLOBAL", LUAU_OPMODE_AC, 1},     {"SETGLOBAL", LUAU_OPMODE_AC, 1},
    {"GETUPVAL", LUAU_OPMODE_AB, 0},    {"SETUPVAL", LUAU_OPMODE_AB, 0},      {"CLOSEUPVALS", LUAU_OPMODE_A, 0},
    {"GETIMPORT", LUAU_OPMODE_AD, 1},   {"GETTABLE", LUAU_OPMODE_ABC, 0},     {"SETTABLE", LUAU_OPMODE_ABC, 0},
    {"GETTABLEKS", LUAU_OPMODE_ABC, 1}, {"SETTABLEKS", LUAU_OPMODE_ABC, 1},   {"GETTABLEN", LUAU_OPMODE_ABC, 0},
    {"SETTABLEN", LUAU_OPMODE_ABC, 0},  {"NEWCLOSURE", LUAU_OPMODE_AD, 0},    {"NAMECALL", LUAU_OPMODE_ABC, 1},
    {"CALL", LUAU_OPMODE_ABC, 0},       {"RETURN", LUAU_OPMODE_AB, 0},        {"JUMP", LUAU_OPMODE_AD, 0},
    {"JUMPBACK", LUAU_OPMODE_AD, 0},    {"JUMPIF", LUAU_OPMODE_AD, 0},        {"JUMPIFNOT", LUAU_OPMODE_AD, 0},
    {"JUMPIFEQ", LUAU_OPMODE_AD, 1},    {"JUMPIFLE", LUAU_OPMODE_AD, 1},      {"JUMPIFLT", LUAU_OPMODE_AD, 1},
    {"JUMPIFNOTEQ", LUAU_OPMODE_AD, 1}, {"JUMPIFNOTLE", LUAU_OPMODE_AD, 1},   {"JUMPIFNOTLT", LUAU_OPMODE_AD, 1},
    {"ADD", LUAU_OPMODE_ABC, 0},        {"SUB", LUAU_OPMODE_ABC, 0},          {"MUL", LUAU_OPMODE_ABC, 0},
    {"DIV", LUAU_OPMODE_ABC, 0},        {"MOD", LUAU_OPMODE_ABC, 0},          {"POW", LUAU_OPMODE_ABC, 0},
    {"ADDK", LUAU_OPMODE_ABC, 0},       {"SUBK", LUAU_OPMODE_ABC, 0},         {"MULK", LUAU_OPMODE_ABC, 0},
    {"DIVK", LUAU_OPMODE_ABC, 0},       {"MODK", LUAU_OPMODE_ABC, 0},         {"POWK", LUAU_OPMODE_ABC, 0},
    {"AND", LUAU_OPMODE_ABC, 0},        {"OR", LUAU_OPMODE_ABC, 0},           {"ANDK", LUAU_OPMODE_ABC, 0},
    {"ORK", LUAU_OPMODE_ABC, 0},        {"CONCAT", LUAU_OPMODE_ABC, 0},       {"NOT", LUAU_OPMODE_AB, 0},
    {"MINUS", LUAU_OPMODE_AB, 0},       {"LENGTH", LUAU_OPMODE_AB, 0},        {"NEWTABLE", LUAU_OPMODE_AB, 1},
    {"DUPTABLE", LUAU_OPMODE_AD, 0},    {"SETLIST", LUAU_OPMODE_ABC, 1},      {"FORNPREP", LUAU_OPMODE_AD, 0},
    {"FORNLOOP", LUAU_OPMODE_AD, 0},    {"FORGLOOP", LUAU_OPMODE_AD, 1},      {"FORGPREP_INEXT", LUAU_OPMODE_AD, 0},
    {"FASTCALL3", LUAU_OPMODE_ABC, 1},  {"FORGPREP_NEXT", LUAU_OPMODE_AD, 0}, {"NATIVECALL", LUAU_OPMODE_NONE, 0},
    {"GETVARARGS", LUAU_OPMODE_AB, 0},  {"DUPCLOSURE", LUAU_OPMODE_AD, 0},    {"PREPVARARGS", LUAU_OPMODE_A, 0},
    {"LOADKX", LUAU_OPMODE_A, 1},       {"JUMPX", LUAU_OPMODE_E, 0},          {"FASTCALL", LUAU_OPMODE_AC, 0},
    {"COVERAGE", LUAU_OPMODE_E, 0},     {"CAPTURE", LUAU_OPMODE_AB, 0},       {"SUBRK", LUAU_OPMODE_ABC, 0},
    {"DIVRK", LUAU_OPMODE_ABC, 0},      {"FASTCALL1", LUAU_OPMODE_ABC, 0},    {"FASTCALL2", LUAU_OPMODE_ABC, 1},
    {"FASTCALL2K", LUAU_OPMODE_ABC, 1}, {"FORGPREP", LUAU_OPMODE_AD, 0},      {"JUMPXEQKNIL", LUAU_OPMODE_AD, 1},
    {"JUMPXEQKB", LUAU_OPMODE_AD, 1},   {"JUMPXEQKN", LUAU_OPMODE_AD, 1},     {"JUMPXEQKS", LUAU_OPMODE_AD, 1},
    {"IDIV", LUAU_OPMODE_ABC, 0},       {"IDIVK", LUAU_OPMODE_ABC, 0},
};

const size_t LUAU_OPCODE_COUNT = sizeof(LUAU_OPCODE_TABLE) / sizeof(LUAU_OPCODE_TABLE[0]);

static const char *const LUAU_BUILTINS[] = {
    "NONE",
    "assert",
    "math.abs",
    "math.acos",
    "math.asin",
    "math.atan2",
    "math.atan",
    "math.ceil",
    "math.cosh",
    "math.cos",
    "math.deg",
    "math.exp",
    "math.floor",
    "math.fmod",
    "math.frexp",
    "math.ldexp",
    "math.log10",
    "math.log",
    "math.max",
    "math.min",
    "math.modf",
    "math.pow",
    "math.rad",
    "math.sinh",
    "math.sin",
    "math.sqrt",
    "math.tanh",
    "math.tan",
    "bit32.arshift",
    "bit32.band",
    "bit32.bnot",
    "bit32.bor",
    "bit32.bxor",
    "bit32.btest",
    "bit32.extract",
    "bit32.lrotate",
    "bit32.lshift",
    "bit32.replace",
    "bit32.rrotate",
    "bit32.rshift",
    "type",
    "string.byte",
    "string.char",
    "string.len",
    "typeof",
    "string.sub",
    "math.clamp",
    "math.sign",
    "math.round",
    "rawset",
    "rawget",
    "rawequal",
    "table.insert",
    "table.unpack",
    "vector",
    "bit32.countlz",
    "bit32.countrz",
    "select",
    "rawlen",
    "bit32.extract_k",
    "getmetatable",
    "setmetatable",
    "tonumber",
    "tostring",
    "bit32.byteswap",
    "buffer.readi8",
    "buffer.readu8",
    "buffer.writei8",
    "buffer.writeu8",
    "buffer.readi16",
    "buffer.readu16",
    "buffer.writei16",
    "buffer.writeu16",
    "buffer.readi32",
    "buffer.readu32",
    "buffer.writei32",
    "buffer.writeu32",
    "buffer.readf32",
    "buffer.writef32",
    "buffer.readf64",
    "buffer.writef64",
    "vector.magnitude",
    "vector.normalize",
    "vector.cross",
    "vector.dot",
    "vector.angle",
    "vector.floor",
    "vector.ceil",
    "vector.abs",
    "vector.sign",
    "vector.clamp",
    "vector.min",
    "vector.max",
    "math.lerp",
    "vector.lerp",
    "math.isnan",
    "math.isinf",
    "math.isfinite",
    "math.map",
};

const char *luau_builtin_name(uint32_t id) {
	size_t n = sizeof(LUAU_BUILTINS) / sizeof(LUAU_BUILTINS[0]);
	return id < n ? LUAU_BUILTINS[id] : NULL;
}

static const char *const LUAU_KEYWORDS[] = {
    "and",   "break", "do",  "else", "elseif", "end",    "false", "for",  "function", "if",    "in",
    "local", "nil",   "not", "or",   "repeat", "return", "then",  "true", "until",    "while",
};

int luau_is_valid_ident(const char *s) {
	if (!s || !s[0]) return 0;
	unsigned char c0 = (unsigned char)s[0];
	if (!(isalpha(c0) || c0 == '_')) return 0;
	for (size_t i = 1; s[i]; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!(isalnum(c) || c == '_')) return 0;
	}
	size_t nkw = sizeof(LUAU_KEYWORDS) / sizeof(LUAU_KEYWORDS[0]);
	for (size_t i = 0; i < nkw; i++) {
		if (strcmp(s, LUAU_KEYWORDS[i]) == 0) return 0;
	}
	return 1;
}

typedef struct {
	const uint8_t *buf;
	size_t len;
	size_t pos;
} ByteReader;

static int br_u8(ByteReader *r, uint8_t *out) {
	if (r->pos >= r->len) return -1;
	*out = r->buf[r->pos++];
	return 0;
}

static int br_u32(ByteReader *r, uint32_t *out) {
	if (r->len - r->pos < 4) return -1;
	const uint8_t *p = r->buf + r->pos;
	*out = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
	r->pos += 4;
	return 0;
}

static int br_f32(ByteReader *r, float *out) {
	uint32_t bits = 0;
	if (br_u32(r, &bits) != 0) return -1;
	memcpy(out, &bits, 4);
	return 0;
}

static int br_f64(ByteReader *r, double *out) {
	if (r->len - r->pos < 8) return -1;
	uint64_t lo = 0, hi = 0;
	const uint8_t *p = r->buf + r->pos;
	lo = (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24);
	hi = (uint64_t)p[4] | ((uint64_t)p[5] << 8) | ((uint64_t)p[6] << 16) | ((uint64_t)p[7] << 24);
	uint64_t bits = lo | (hi << 32);
	memcpy(out, &bits, 8);
	r->pos += 8;
	return 0;
}

static int br_varint(ByteReader *r, uint32_t *out) {
	uint32_t res = 0;
	int shift = 0;
	for (;;) {
		if (r->pos >= r->len) return -1;
		uint8_t b = r->buf[r->pos++];
		if (shift >= 35) return -1;
		if (shift == 28 && (b & 0xF0u) != 0) return -1;
		res |= (uint32_t)(b & 0x7Fu) << shift;
		if ((b & 0x80u) == 0) {
			*out = res;
			return 0;
		}
		shift += 7;
	}
}

static int br_skip(ByteReader *r, size_t n) {
	if (r->len - r->pos < n) return -1;
	r->pos += n;
	return 0;
}

const char *luau_bc_string(const LuauBytecode *bc, uint32_t idx1) {
	if (!bc || idx1 == 0 || idx1 > bc->str_count) return "";
	return bc->strings[idx1 - 1] ? bc->strings[idx1 - 1] : "";
}

static void bc_set_err(LuauBytecode *bc, const char *msg) {
	snprintf(bc->error, sizeof(bc->error), "%s", msg);
}

void luau_bc_free(LuauBytecode *bc) {
	if (!bc) return;
	if (bc->strings) {
		for (uint32_t i = 0; i < bc->str_count; i++) free(bc->strings[i]);
		free(bc->strings);
	}
	free(bc->str_lens);
	free(bc->userdata_types);
	if (bc->protos) {
		for (uint32_t i = 0; i < bc->proto_count; i++) {
			LuauProto *p = &bc->protos[i];
			free(p->code);
			if (p->consts) {
				for (uint32_t k = 0; k < p->sizek; k++) {
					if (p->consts[k].tag == LUAU_CONST_TABLE) {
						free(p->consts[k].u.tbl.keys);
					} else if (p->consts[k].tag == LUAU_CONST_TABLE_CONST) {
						free(p->consts[k].u.tbl_const.pairs);
					}
				}
				free(p->consts);
			}
			free(p->children);
			free(p->locvars);
			free(p->upvalnames);
		}
		free(bc->protos);
	}
	memset(bc, 0, sizeof(*bc));
}

int luau_bc_parse(const uint8_t *data, size_t len, LuauBytecode *out) {
	memset(out, 0, sizeof(*out));
	if (!data || len == 0) {
		bc_set_err(out, "empty bytecode buffer");
		return -1;
	}
	out->bytes_total = len;

	ByteReader r = {data, len, 0};
	uint8_t version = 0;
	if (br_u8(&r, &version) != 0) {
		bc_set_err(out, "truncated header");
		return -1;
	}
	out->version = version;
	if (version == 0) {
		size_t mlen = len > 1 ? len - 1 : 0;
		if (mlen >= sizeof(out->error)) mlen = sizeof(out->error) - 1;
		if (mlen > 0) memcpy(out->error, data + 1, mlen);
		out->error[mlen] = '\0';
		return -1;
	}
	if (version < 3 || version > 10) {
		snprintf(out->error, sizeof(out->error), "unsupported bytecode version %u", version);
		return -1;
	}
	if (version >= 4) {
		if (br_u8(&r, &out->types_version) != 0) {
			bc_set_err(out, "truncated types_version");
			return -1;
		}
	}

	uint32_t str_count = 0;
	if (br_varint(&r, &str_count) != 0) {
		bc_set_err(out, "truncated string table count");
		return -1;
	}
	if (str_count > 1000000u || str_count > r.len - r.pos) {
		bc_set_err(out, "string table count exceeds limit");
		return -1;
	}
	out->str_count = str_count;
	if (str_count > 0) {
		out->strings = (char **)calloc(str_count, sizeof(char *));
		out->str_lens = (uint32_t *)calloc(str_count, sizeof(uint32_t));
		if (!out->strings || !out->str_lens) {
			bc_set_err(out, "out of memory allocating string table");
			luau_bc_free(out);
			return -1;
		}
		for (uint32_t i = 0; i < str_count; i++) {
			uint32_t slen = 0;
			if (br_varint(&r, &slen) != 0 || r.len - r.pos < slen) {
				bc_set_err(out, "truncated string entry");
				luau_bc_free(out);
				return -1;
			}
			char *s = (char *)malloc((size_t)slen + 1);
			if (!s) {
				bc_set_err(out, "out of memory allocating string");
				luau_bc_free(out);
				return -1;
			}
			if (slen > 0) memcpy(s, r.buf + r.pos, slen);
			s[slen] = '\0';
			r.pos += slen;
			out->strings[i] = s;
			out->str_lens[i] = slen;
		}
	}

	if (out->types_version == 3) {
		uint32_t cap = 0;
		for (;;) {
			uint8_t idx = 0;
			if (br_u8(&r, &idx) != 0) {
				bc_set_err(out, "truncated userdata type table");
				luau_bc_free(out);
				return -1;
			}
			if (idx == 0) break;
			if (out->userdata_count >= 256u) {
				bc_set_err(out, "userdata type count exceeds limit");
				luau_bc_free(out);
				return -1;
			}
			uint32_t name_ref = 0;
			if (br_varint(&r, &name_ref) != 0) {
				bc_set_err(out, "truncated userdata type name ref");
				luau_bc_free(out);
				return -1;
			}
			if (out->userdata_count == cap) {
				uint32_t ncap = cap ? cap * 2 : 8;
				LuauUserdataType *nt = (LuauUserdataType *)realloc(out->userdata_types,
				                                                   ncap * sizeof(LuauUserdataType));
				if (!nt) {
					bc_set_err(out, "out of memory allocating userdata types");
					luau_bc_free(out);
					return -1;
				}
				out->userdata_types = nt;
				cap = ncap;
			}
			out->userdata_types[out->userdata_count].idx = idx;
			out->userdata_types[out->userdata_count].name_idx = name_ref;
			out->userdata_count++;
		}
	}

	uint32_t proto_count = 0;
	if (br_varint(&r, &proto_count) != 0) {
		bc_set_err(out, "truncated proto count");
		luau_bc_free(out);
		return -1;
	}
	if (proto_count > 500000u) {
		bc_set_err(out, "proto count exceeds limit");
		luau_bc_free(out);
		return -1;
	}
	out->proto_count = proto_count;
	if (proto_count > 0) {
		out->protos = (LuauProto *)calloc(proto_count, sizeof(LuauProto));
		if (!out->protos) {
			bc_set_err(out, "out of memory allocating protos");
			luau_bc_free(out);
			return -1;
		}
	}

	for (uint32_t pid = 0; pid < proto_count; pid++) {
		LuauProto *p = &out->protos[pid];
		p->id = pid;
		if (br_u8(&r, &p->maxstack) != 0 || br_u8(&r, &p->numparams) != 0 || br_u8(&r, &p->nups) != 0 ||
		    br_u8(&r, &p->is_vararg) != 0) {
			bc_set_err(out, "truncated proto header");
			luau_bc_free(out);
			return -1;
		}
		if (version >= 4) {
			uint32_t typesize = 0;
			if (br_u8(&r, &p->flags) != 0 || br_varint(&r, &typesize) != 0 || br_skip(&r, typesize) != 0) {
				bc_set_err(out, "truncated proto typeinfo");
				luau_bc_free(out);
				return -1;
			}
			p->typeinfo_len = typesize;
		}

		uint32_t sizecode = 0;
		if (br_varint(&r, &sizecode) != 0 || (size_t)sizecode > (r.len - r.pos) / 4) {
			bc_set_err(out, "truncated proto code");
			luau_bc_free(out);
			return -1;
		}
		p->sizecode = sizecode;
		if (sizecode > 0) {
			p->code = (uint32_t *)malloc((size_t)sizecode * sizeof(uint32_t));
			if (!p->code) {
				bc_set_err(out, "out of memory allocating proto code");
				luau_bc_free(out);
				return -1;
			}
			for (uint32_t i = 0; i < sizecode; i++) {
				if (br_u32(&r, &p->code[i]) != 0) {
					bc_set_err(out, "truncated instruction word");
					luau_bc_free(out);
					return -1;
				}
			}
		}

		uint32_t sizek = 0;
		if (br_varint(&r, &sizek) != 0 || sizek > 1000000u || sizek > r.len - r.pos) {
			bc_set_err(out, "invalid constant count");
			luau_bc_free(out);
			return -1;
		}
		p->sizek = sizek;
		if (sizek > 0) {
			p->consts = (LuauConst *)calloc(sizek, sizeof(LuauConst));
			if (!p->consts) {
				bc_set_err(out, "out of memory allocating constants");
				luau_bc_free(out);
				return -1;
			}
			for (uint32_t k = 0; k < sizek; k++) {
				uint8_t tag = 0;
				if (br_u8(&r, &tag) != 0) {
					bc_set_err(out, "truncated constant tag");
					luau_bc_free(out);
					return -1;
				}
				LuauConst *c = &p->consts[k];
				c->tag = tag;
				switch (tag) {
				case LUAU_CONST_NIL:
					break;
				case LUAU_CONST_BOOL:
					if (br_u8(&r, &c->u.b) != 0) {
						bc_set_err(out, "truncated bool constant");
						luau_bc_free(out);
						return -1;
					}
					c->u.b = c->u.b != 0;
					break;
				case LUAU_CONST_NUM:
					if (br_f64(&r, &c->u.num) != 0) {
						bc_set_err(out, "truncated number constant");
						luau_bc_free(out);
						return -1;
					}
					break;
				case LUAU_CONST_STR:
					if (br_varint(&r, &c->u.str_idx) != 0) {
						bc_set_err(out, "truncated string constant");
						luau_bc_free(out);
						return -1;
					}
					break;
				case LUAU_CONST_IMPORT:
					if (br_u32(&r, &c->u.import_id) != 0) {
						bc_set_err(out, "truncated import constant");
						luau_bc_free(out);
						return -1;
					}
					break;
				case LUAU_CONST_TABLE: {
					uint32_t klen = 0;
					if (br_varint(&r, &klen) != 0 || klen > 100000u || klen > r.len - r.pos) {
						bc_set_err(out, "invalid table constant length");
						luau_bc_free(out);
						return -1;
					}
					c->u.tbl.len = klen;
					if (klen > 0) {
						c->u.tbl.keys = (uint32_t *)malloc((size_t)klen * sizeof(uint32_t));
						if (!c->u.tbl.keys) {
							bc_set_err(out, "out of memory allocating table constant");
							luau_bc_free(out);
							return -1;
						}
						for (uint32_t j = 0; j < klen; j++) {
							if (br_varint(&r, &c->u.tbl.keys[j]) != 0) {
								bc_set_err(out, "truncated table constant key");
								luau_bc_free(out);
								return -1;
							}
						}
					}
					break;
				}
				case LUAU_CONST_CLOSURE:
					if (br_varint(&r, &c->u.closure_id) != 0) {
						bc_set_err(out, "truncated closure constant");
						luau_bc_free(out);
						return -1;
					}
					break;
				case LUAU_CONST_VEC:
					if (br_f32(&r, &c->u.vec[0]) != 0 || br_f32(&r, &c->u.vec[1]) != 0 ||
					    br_f32(&r, &c->u.vec[2]) != 0 || br_f32(&r, &c->u.vec[3]) != 0) {
						bc_set_err(out, "truncated vector constant");
						luau_bc_free(out);
						return -1;
					}
					break;
				case LUAU_CONST_TABLE_CONST: {
					uint32_t klen = 0;
					if (br_varint(&r, &klen) != 0 || klen > 100000u || klen > (r.len - r.pos) / 5) {
						bc_set_err(out, "invalid table_const length");
						luau_bc_free(out);
						return -1;
					}
					c->u.tbl_const.len = klen;
					if (klen > 0) {
						c->u.tbl_const.pairs = (LuauTableConstPair *)malloc((size_t)klen * sizeof(LuauTableConstPair));
						if (!c->u.tbl_const.pairs) {
							bc_set_err(out, "out of memory allocating table_const");
							luau_bc_free(out);
							return -1;
						}
						for (uint32_t j = 0; j < klen; j++) {
							if (br_varint(&r, &c->u.tbl_const.pairs[j].key_idx) != 0 ||
							    br_u32(&r, &c->u.tbl_const.pairs[j].val_idx) != 0) {
								bc_set_err(out, "truncated table_const pair");
								luau_bc_free(out);
								return -1;
							}
						}
					}
					break;
				}
				default:
					snprintf(out->error, sizeof(out->error), "unknown constant tag %u in proto %u", tag, pid);
					luau_bc_free(out);
					return -1;
				}
			}
		}

		uint32_t sizep = 0;
		if (br_varint(&r, &sizep) != 0 || sizep > 100000u || sizep > r.len - r.pos) {
			bc_set_err(out, "invalid child proto count");
			luau_bc_free(out);
			return -1;
		}
		p->sizep = sizep;
		if (sizep > 0) {
			p->children = (uint32_t *)malloc((size_t)sizep * sizeof(uint32_t));
			if (!p->children) {
				bc_set_err(out, "out of memory allocating children");
				luau_bc_free(out);
				return -1;
			}
			for (uint32_t j = 0; j < sizep; j++) {
				if (br_varint(&r, &p->children[j]) != 0) {
					bc_set_err(out, "truncated child proto id");
					luau_bc_free(out);
					return -1;
				}
			}
		}

		if (br_varint(&r, &p->linedefined) != 0 || br_varint(&r, &p->debugname_idx) != 0) {
			bc_set_err(out, "truncated proto debug header");
			luau_bc_free(out);
			return -1;
		}

		uint8_t has_lineinfo = 0;
		if (br_u8(&r, &has_lineinfo) != 0) {
			bc_set_err(out, "truncated lineinfo flag");
			luau_bc_free(out);
			return -1;
		}
		p->has_lineinfo = has_lineinfo != 0;
		if (has_lineinfo) {
			uint8_t log2 = 0;
			if (br_u8(&r, &log2) != 0) {
				bc_set_err(out, "truncated linegaplog2");
				luau_bc_free(out);
				return -1;
			}
			if (log2 >= 31) {
				bc_set_err(out, "invalid linegaplog2");
				luau_bc_free(out);
				return -1;
			}
			size_t intervals = sizecode > 0 ? ((size_t)(sizecode - 1) >> log2) + 1 : 0;
			size_t skip_bytes = (size_t)sizecode;
			if (intervals > (SIZE_MAX - skip_bytes) / 4 || br_skip(&r, skip_bytes + intervals * 4) != 0) {
				bc_set_err(out, "truncated lineinfo payload");
				luau_bc_free(out);
				return -1;
			}
		}

		uint8_t has_debuginfo = 0;
		if (br_u8(&r, &has_debuginfo) != 0) {
			bc_set_err(out, "truncated debuginfo flag");
			luau_bc_free(out);
			return -1;
		}
		if (has_debuginfo) {
			uint32_t nloc = 0;
			if (br_varint(&r, &nloc) != 0 || nloc > 100000u || nloc > (r.len - r.pos) / 4) {
				bc_set_err(out, "invalid locvar count");
				luau_bc_free(out);
				return -1;
			}
			p->nlocvars = nloc;
			if (nloc > 0) {
				p->locvars = (LuauLocVar *)calloc(nloc, sizeof(LuauLocVar));
				if (!p->locvars) {
					bc_set_err(out, "out of memory allocating locvars");
					luau_bc_free(out);
					return -1;
				}
				for (uint32_t j = 0; j < nloc; j++) {
					if (br_varint(&r, &p->locvars[j].name_idx) != 0 || br_varint(&r, &p->locvars[j].start_pc) != 0 ||
					    br_varint(&r, &p->locvars[j].end_pc) != 0 || br_u8(&r, &p->locvars[j].reg) != 0) {
						bc_set_err(out, "truncated locvar");
						luau_bc_free(out);
						return -1;
					}
				}
			}
			uint32_t nup = 0;
			if (br_varint(&r, &nup) != 0 || nup > 100000u || nup > r.len - r.pos) {
				bc_set_err(out, "invalid upvalname count");
				luau_bc_free(out);
				return -1;
			}
			p->nupvalnames = nup;
			if (nup > 0) {
				p->upvalnames = (uint32_t *)calloc(nup, sizeof(uint32_t));
				if (!p->upvalnames) {
					bc_set_err(out, "out of memory allocating upvalnames");
					luau_bc_free(out);
					return -1;
				}
				for (uint32_t j = 0; j < nup; j++) {
					if (br_varint(&r, &p->upvalnames[j]) != 0) {
						bc_set_err(out, "truncated upvalname");
						luau_bc_free(out);
						return -1;
					}
				}
			}
		}
	}

	if (br_varint(&r, &out->mainid) != 0) {
		bc_set_err(out, "truncated mainid");
		luau_bc_free(out);
		return -1;
	}
	out->bytes_consumed = r.pos;

	/* Detect standard vs mul227 opcode encoding using the same heuristic as the oracle. */
	out->opcode_mode = LUAU_OPCODE_MODE_STANDARD;
	if (out->protos && out->mainid < out->proto_count) {
		const LuauProto *mp = &out->protos[out->mainid];
		if (mp->sizecode > 0) {
			uint8_t last_op = (uint8_t)(mp->code[mp->sizecode - 1] & 0xFFu);
			uint8_t first_op = (uint8_t)(mp->code[0] & 0xFFu);
			if (last_op == (uint8_t)((22u * 227u) & 0xFFu)) {
				out->opcode_mode = LUAU_OPCODE_MODE_MUL227;
			} else if (last_op != 22u && first_op == (uint8_t)((65u * 227u) & 0xFFu)) {
				out->opcode_mode = LUAU_OPCODE_MODE_MUL227;
			}
		}
	}

	return 0;
}

int luau_proto_decode_insns(const LuauProto *proto, uint8_t opcode_mode, LuauInsn **out_insns, size_t *out_count) {
	*out_insns = NULL;
	*out_count = 0;
	if (!proto || proto->sizecode == 0) return 0;

	LuauInsn *arr = (LuauInsn *)malloc((size_t)proto->sizecode * sizeof(LuauInsn));
	if (!arr) return -1;

	size_t n = 0;
	uint32_t pc = 0;
	while (pc < proto->sizecode) {
		uint32_t w = proto->code[pc];
		uint8_t op = luau_decode_op((uint8_t)(w & 0xFFu), opcode_mode);
		uint8_t a = (uint8_t)((w >> 8) & 0xFFu);
		uint8_t b = (uint8_t)((w >> 16) & 0xFFu);
		uint8_t c = (uint8_t)((w >> 24) & 0xFFu);
		uint32_t du = w >> 16;
		int32_t d = (du >= 0x8000u) ? (int32_t)du - 0x10000 : (int32_t)du;
		uint32_t eu = w >> 8;
		int32_t e = (eu >= 0x800000u) ? (int32_t)eu - 0x1000000 : (int32_t)eu;
		uint8_t size = 1;
		uint32_t aux = 0;
		if (op < LUAU_OPCODE_COUNT && LUAU_OPCODE_TABLE[op].has_aux && pc + 1 < proto->sizecode) {
			aux = proto->code[pc + 1];
			size = 2;
		}
		LuauInsn ins;
		ins.pc = pc;
		ins.size = size;
		ins.op = op;
		ins.a = a;
		ins.b = b;
		ins.c = c;
		ins.d = d;
		ins.e = e;
		ins.aux = aux;
		arr[n++] = ins;
		pc += size;
	}

	*out_insns = arr;
	*out_count = n;
	return 0;
}

int64_t luau_insn_target_pc(const LuauInsn *ins) {
	if (!ins) return -1;
	int64_t delta = (ins->op == 67 /* JUMPX */) ? (int64_t)ins->e : (int64_t)ins->d;
	/* In the Luau VM, jump offsets are always relative to pc + 1 (not pc + size). */
	return (int64_t)ins->pc + 1 + delta;
}

/* ---- Optional libzstd via dlopen + CLI fallback + LZ4 block decoder ---- */

#if HW_LUAU_POSIX_ZSTD
typedef size_t (*zstd_decomp_fn)(void *, size_t, const void *, size_t);
typedef unsigned (*zstd_is_err_fn)(size_t);

static int g_zstd_probed = 0;
static zstd_decomp_fn g_zstd_decomp = NULL;
static zstd_is_err_fn g_zstd_is_err = NULL;

static void probe_zstd(void) {
	if (g_zstd_probed) return;
	g_zstd_probed = 1;
	static const char *const libs[] = {"libzstd.so.1", "libzstd.so", "libzstd.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]) && !h; i++) {
		h = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
	}
	if (!h) return;
	g_zstd_decomp = (zstd_decomp_fn)dlsym(h, "ZSTD_decompress");
	g_zstd_is_err = (zstd_is_err_fn)dlsym(h, "ZSTD_isError");
	if (!g_zstd_decomp || !g_zstd_is_err) {
		g_zstd_decomp = NULL;
		g_zstd_is_err = NULL;
	}
}
#endif

int luau_zstd_available(void) {
#if HW_LUAU_POSIX_ZSTD
	probe_zstd();
	return g_zstd_decomp != NULL;
#else
	return 0;
#endif
}

static int lz4_decompress_block(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
	size_t si = 0, di = 0;
	while (si < src_len) {
		uint8_t tok = src[si++];
		size_t lit = (size_t)(tok >> 4);
		if (lit == 15) {
			while (si < src_len) {
				uint8_t b = src[si++];
				if (lit > dst_len - di || b > dst_len - di - lit) return -1;
				lit += b;
				if (b != 255) break;
			}
		}
		if (lit > src_len - si || lit > dst_len - di) return -1;
		if (lit > 0) {
			memcpy(dst + di, src + si, lit);
			si += lit;
			di += lit;
		}
		if (si >= src_len) break;
		if (src_len - si < 2) return -1;
		size_t off = (size_t)src[si] | ((size_t)src[si + 1] << 8);
		si += 2;
		if (off == 0 || off > di) return -1;
		size_t mlen = (size_t)(tok & 0x0Fu) + 4;
		if ((tok & 0x0Fu) == 15) {
			while (si < src_len) {
				uint8_t b = src[si++];
				if (mlen > dst_len - di || b > dst_len - di - mlen) return -1;
				mlen += b;
				if (b != 255) break;
			}
		}
		if (mlen > dst_len - di) return -1;
		for (size_t k = 0; k < mlen; k++) {
			dst[di] = dst[di - off];
			di++;
		}
	}
	return di == dst_len ? 0 : -1;
}

static int decompress_rbxm_chunk(const uint8_t *raw, uint32_t clen, uint32_t ulen, uint8_t **out_buf, size_t *out_len,
                                 const char **out_kind) {
	*out_buf = NULL;
	*out_len = 0;
	if (clen == 0) {
		uint8_t *b = (uint8_t *)malloc(ulen ? ulen : 1);
		if (!b) return -1;
		if (ulen) memcpy(b, raw, ulen);
		*out_buf = b;
		*out_len = ulen;
		*out_kind = "raw";
		return 0;
	}
	if (clen >= 4 && raw[0] == 0x28 && raw[1] == 0xB5 && raw[2] == 0x2F && raw[3] == 0xFD) {
		*out_kind = "zstd";
#if HW_LUAU_POSIX_ZSTD
		probe_zstd();
		if (g_zstd_decomp) {
			uint8_t *dst = (uint8_t *)malloc(ulen ? ulen : 1);
			if (!dst) return -1;
			size_t got = g_zstd_decomp(dst, ulen, raw, clen);
			if (g_zstd_is_err(got)) {
				free(dst);
				return -1;
			}
			*out_buf = dst;
			*out_len = got;
			return 0;
		}
		/* Documented fallback: shell out to zstd CLI when libzstd is absent. */
		char in_tpl[] = "/tmp/hw_luau_zstd_in_XXXXXX";
		int in_fd = mkstemp(in_tpl);
		if (in_fd < 0) return -1;
		size_t wr = 0;
		while (wr < clen) {
			ssize_t n = write(in_fd, raw + wr, clen - wr);
			if (n <= 0) {
				close(in_fd);
				unlink(in_tpl);
				return -1;
			}
			wr += (size_t)n;
		}
		close(in_fd);
		char cmd[128];
		snprintf(cmd, sizeof(cmd), "zstd -dc %s 2>/dev/null", in_tpl);
		FILE *fp = popen(cmd, "r");
		if (!fp) {
			unlink(in_tpl);
			return -1;
		}
		uint8_t *dst = (uint8_t *)malloc(ulen ? ulen : 1);
		if (!dst) {
			pclose(fp);
			unlink(in_tpl);
			return -1;
		}
		size_t got = 0;
		while (got < ulen) {
			size_t n = fread(dst + got, 1, ulen - got, fp);
			if (n == 0) break;
			got += n;
		}
		int rc = pclose(fp);
		unlink(in_tpl);
		if (rc != 0 || got != ulen) {
			free(dst);
			return -1;
		}
		*out_buf = dst;
		*out_len = got;
		return 0;
#else
		return -2; /* ZSTD unavailable in this build target */
#endif
	}
	*out_kind = "lz4";
	uint8_t *dst = (uint8_t *)malloc(ulen ? ulen : 1);
	if (!dst) return -1;
	if (lz4_decompress_block(raw, clen, dst, ulen) != 0) {
		free(dst);
		return -1;
	}
	*out_buf = dst;
	*out_len = ulen;
	return 0;
}

typedef struct {
	uint32_t tid;
	char *tname;
	uint32_t count;
	int32_t *refs;
} RbxmTypeEntry;

typedef struct {
	int32_t ref;
	char *name;
	int32_t parent;
} RbxmNodeInfo;

static int read_referents(ByteReader *r, uint32_t count, int32_t **out) {
	*out = NULL;
	if (count == 0) return 0;
	if ((size_t)count > (r->len - r->pos) / 4) return -1;
	const uint8_t *raw = r->buf + r->pos;
	r->pos += (size_t)count * 4;
	int32_t *vals = (int32_t *)malloc((size_t)count * sizeof(int32_t));
	if (!vals) return -1;
	uint32_t prev = 0;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t zz = ((uint32_t)raw[i] << 24) | ((uint32_t)raw[count + i] << 16) |
		              ((uint32_t)raw[2 * count + i] << 8) | (uint32_t)raw[3 * count + i];
		uint32_t delta = (zz >> 1) ^ (uint32_t)(-(int32_t)(zz & 1u));
		prev += delta;
		vals[i] = (int32_t)prev;
	}
	*out = vals;
	return 0;
}

static char *dup_slice(const uint8_t *p, size_t n) {
	char *s = (char *)malloc(n + 1);
	if (!s) return NULL;
	if (n) memcpy(s, p, n);
	s[n] = '\0';
	return s;
}

static RbxmNodeInfo *find_or_add_node(RbxmNodeInfo **nodes, size_t *count, size_t *cap, int32_t ref) {
	for (size_t i = 0; i < *count; i++) {
		if ((*nodes)[i].ref == ref) return &(*nodes)[i];
	}
	if (*count == *cap) {
		size_t ncap = *cap ? *cap * 2 : 64;
		RbxmNodeInfo *nn = (RbxmNodeInfo *)realloc(*nodes, ncap * sizeof(RbxmNodeInfo));
		if (!nn) return NULL;
		*nodes = nn;
		*cap = ncap;
	}
	RbxmNodeInfo *n = &(*nodes)[(*count)++];
	n->ref = ref;
	n->name = NULL;
	n->parent = -1;
	return n;
}

static const RbxmNodeInfo *find_node_const(const RbxmNodeInfo *nodes, size_t count, int32_t ref) {
	for (size_t i = 0; i < count; i++) {
		if (nodes[i].ref == ref) return &nodes[i];
	}
	return NULL;
}

static char *build_node_path(const RbxmNodeInfo *nodes, size_t count, int32_t ref) {
	const char *parts[64];
	int nparts = 0;
	int32_t cur = ref;
	while (cur != -1 && nparts < 64) {
		const RbxmNodeInfo *ni = find_node_const(nodes, count, cur);
		if (!ni || !ni->name) break;
		parts[nparts++] = ni->name;
		if (ni->parent == cur) break;
		cur = ni->parent;
	}
	if (nparts == 0) {
		char tmp[32];
		snprintf(tmp, sizeof(tmp), "ref_%d", ref);
		return dup_slice((const uint8_t *)tmp, strlen(tmp));
	}
	size_t total = 0;
	for (int i = nparts - 1; i >= 0; i--) {
		total += strlen(parts[i]) + (i > 0 ? 1 : 0);
	}
	char *out = (char *)malloc(total + 1);
	if (!out) return NULL;
	size_t pos = 0;
	for (int i = nparts - 1; i >= 0; i--) {
		size_t pl = strlen(parts[i]);
		memcpy(out + pos, parts[i], pl);
		pos += pl;
		if (i > 0) out[pos++] = '/';
	}
	out[pos] = '\0';
	return out;
}

void luau_rbxm_free(LuauRbxmContainer *c) {
	if (!c) return;
	if (c->scripts) {
		for (size_t i = 0; i < c->count; i++) {
			free(c->scripts[i].class_name);
			free(c->scripts[i].path);
			free(c->scripts[i].raw);
		}
		free(c->scripts);
	}
	memset(c, 0, sizeof(*c));
}

int luau_rbxm_parse(const uint8_t *data, size_t len, LuauRbxmContainer *out) {
	static const uint8_t magic[14] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xFF, '\r', '\n', 0x1A, '\n'};
	memset(out, 0, sizeof(*out));
	if (!data || len < 32 || memcmp(data, magic, 14) != 0) {
		snprintf(out->error, sizeof(out->error), "not a binary RBXM buffer");
		return -1;
	}

	RbxmTypeEntry *types = NULL;
	size_t ntypes = 0, cap_types = 0;
	RbxmNodeInfo *nodes = NULL;
	size_t nnodes = 0, cap_nodes = 0;
	size_t cap_scripts = 0;
	size_t pos = 32;
	int rc = 0;

	while (pos + 16 <= len) {
		const uint8_t *ct = data + pos;
		uint32_t clen = (uint32_t)data[pos + 4] | ((uint32_t)data[pos + 5] << 8) | ((uint32_t)data[pos + 6] << 16) |
		                ((uint32_t)data[pos + 7] << 24);
		uint32_t ulen = (uint32_t)data[pos + 8] | ((uint32_t)data[pos + 9] << 8) | ((uint32_t)data[pos + 10] << 16) |
		                ((uint32_t)data[pos + 11] << 24);
		pos += 16;
		uint32_t rlen = clen ? clen : ulen;
		if (len - pos < rlen) {
			snprintf(out->error, sizeof(out->error), "truncated RBXM chunk");
			rc = -1;
			break;
		}
		const uint8_t *raw = data + pos;
		pos += rlen;
		if (memcmp(ct, "END\0", 4) == 0) break;

		int is_inst = memcmp(ct, "INST", 4) == 0;
		int is_prop = memcmp(ct, "PROP", 4) == 0;
		int is_prnt = memcmp(ct, "PRNT", 4) == 0;
		if (!is_inst && !is_prop && !is_prnt) continue;

		uint8_t *dec = NULL;
		size_t dlen = 0;
		const char *ckind = "raw";
		int drc = decompress_rbxm_chunk(raw, clen, ulen, &dec, &dlen, &ckind);
		if (drc != 0) {
			snprintf(out->error, sizeof(out->error), "%s",
			         drc == -2 ? "ZSTD decompression unavailable in this build" : "RBXM chunk decompression failed");
			rc = -1;
			break;
		}
		snprintf(out->compression, sizeof(out->compression), "%s", ckind);

		ByteReader r = {dec, dlen, 0};
		if (is_inst) {
			uint32_t tid = 0, nlen = 0, cnt = 0;
			uint8_t is_svc = 0;
			if (br_u32(&r, &tid) == 0 && br_u32(&r, &nlen) == 0 && r.len - r.pos >= nlen) {
				char *tname = dup_slice(r.buf + r.pos, nlen);
				r.pos += nlen;
				if (tname && br_u8(&r, &is_svc) == 0 && br_u32(&r, &cnt) == 0) {
					int32_t *refs = NULL;
					if (read_referents(&r, cnt, &refs) == 0) {
						if (ntypes == cap_types) {
							size_t nc = cap_types ? cap_types * 2 : 16;
							RbxmTypeEntry *nt = (RbxmTypeEntry *)realloc(types, nc * sizeof(RbxmTypeEntry));
							if (nt) {
								types = nt;
								cap_types = nc;
							}
						}
						if (ntypes < cap_types) {
							types[ntypes].tid = tid;
							types[ntypes].tname = tname;
							types[ntypes].count = cnt;
							types[ntypes].refs = refs;
							ntypes++;
							tname = NULL;
						} else {
							free(refs);
						}
					}
				}
				free(tname);
			}
		} else if (is_prop) {
			uint32_t tid = 0, nlen = 0;
			uint8_t ptype = 0;
			if (br_u32(&r, &tid) == 0 && br_u32(&r, &nlen) == 0 && r.len - r.pos >= nlen) {
				const uint8_t *pnp = r.buf + r.pos;
				r.pos += nlen;
				if (br_u8(&r, &ptype) == 0) {
					RbxmTypeEntry *te = NULL;
					for (size_t i = 0; i < ntypes; i++) {
						if (types[i].tid == tid) {
							te = &types[i];
							break;
						}
					}
					if (te && nlen == 4 && memcmp(pnp, "Name", 4) == 0 && ptype == 0x01) {
						for (uint32_t i = 0; i < te->count; i++) {
							uint32_t slen = 0;
							if (br_u32(&r, &slen) != 0 || r.len - r.pos < slen) break;
							RbxmNodeInfo *ni = find_or_add_node(&nodes, &nnodes, &cap_nodes, te->refs[i]);
							if (ni) {
								free(ni->name);
								ni->name = dup_slice(r.buf + r.pos, slen);
							}
							r.pos += slen;
						}
					} else if (te && nlen == 6 && memcmp(pnp, "Source", 6) == 0 && (ptype == 0x01 || ptype == 0x1D)) {
						for (uint32_t i = 0; i < te->count; i++) {
							uint32_t slen = 0;
							if (br_u32(&r, &slen) != 0 || r.len - r.pos < slen) break;
							if (out->count == cap_scripts) {
								size_t nc = cap_scripts ? cap_scripts * 2 : 32;
								LuauRbxmScript *ns = (LuauRbxmScript *)realloc(out->scripts,
								                                               nc * sizeof(LuauRbxmScript));
								if (!ns) break;
								out->scripts = ns;
								cap_scripts = nc;
							}
							char *cname = dup_slice((const uint8_t *)te->tname, strlen(te->tname));
							uint8_t *raw_copy = (uint8_t *)malloc(slen ? slen : 1);
							if (!cname || !raw_copy) {
								free(cname);
								free(raw_copy);
								break;
							}
							if (slen)
								memcpy(raw_copy, r.buf + r.pos, slen);
							else
								raw_copy[0] = 0;
							LuauRbxmScript *sc = &out->scripts[out->count++];
							sc->ref = te->refs[i];
							sc->class_name = cname;
							sc->path = NULL;
							sc->raw = raw_copy;
							sc->raw_len = slen;
							sc->is_bytecode = (ptype == 0x1D);
							sc->prop_type = ptype;
							r.pos += slen;
						}
					}
				}
			}
		} else if (is_prnt) {
			uint8_t ver = 0;
			uint32_t cnt = 0;
			if (br_u8(&r, &ver) == 0 && br_u32(&r, &cnt) == 0) {
				int32_t *ch = NULL, *pa = NULL;
				if (read_referents(&r, cnt, &ch) == 0 && read_referents(&r, cnt, &pa) == 0) {
					for (uint32_t i = 0; i < cnt; i++) {
						RbxmNodeInfo *ni = find_or_add_node(&nodes, &nnodes, &cap_nodes, ch[i]);
						if (ni) ni->parent = pa[i];
					}
				}
				free(ch);
				free(pa);
			}
		}
		free(dec);
	}

	if (rc == 0) {
		for (size_t i = 0; i < out->count; i++) {
			out->scripts[i].path = build_node_path(nodes, nnodes, out->scripts[i].ref);
		}
	}

	for (size_t i = 0; i < ntypes; i++) {
		free(types[i].tname);
		free(types[i].refs);
	}
	free(types);
	for (size_t i = 0; i < nnodes; i++) free(nodes[i].name);
	free(nodes);

	if (rc != 0) luau_rbxm_free(out);
	return rc;
}
