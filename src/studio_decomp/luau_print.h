#ifndef HW_LUAU_PRINT_H
#define HW_LUAU_PRINT_H

#include "luau_bc.h"
#include "luau_lift.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	char *data;
	size_t len;
	size_t cap;
	int oom;
} LuauStrBuf;

void luau_sb_init(LuauStrBuf *sb);
void luau_sb_free(LuauStrBuf *sb);
void luau_sb_append_len(LuauStrBuf *sb, const char *s, size_t n);
void luau_sb_append(LuauStrBuf *sb, const char *s);
void luau_sb_printf(LuauStrBuf *sb, const char *fmt, ...);
void luau_sb_append_lua_str(LuauStrBuf *sb, const char *s);
void luau_sb_append_json_str(LuauStrBuf *sb, const char *s);

/* Print lifted AST to Luau source code. If include_header is non-zero,
 * prepends metadata comments (version, opcode_mode, coverage, partial reasons). */
void luau_print_source(const LuauLiftResult *res, int include_header, LuauStrBuf *out);

/* Print JSON summary of lift stats only. */
void luau_print_stats_json(const LuauLiftResult *res, LuauStrBuf *out);

/* Print full JSON payload with source, stats, and optional proto dump. */
void luau_print_full_json(const LuauBytecode *bc, const LuauLiftResult *res, int include_protos, LuauStrBuf *out);

/* Print proto table summary in JSON (used for differential testing vs Python oracle). */
void luau_print_proto_dump_json(const LuauBytecode *bc, LuauStrBuf *out);

#ifdef __cplusplus
}
#endif

#endif /* HW_LUAU_PRINT_H */
