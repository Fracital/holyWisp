#include "luau_lift_abi.h"

#include "luau_bc.h"
#include "luau_lift.h"
#include "luau_print.h"

#include <stdlib.h>
#include <string.h>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define HW_LIFT_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define HW_LIFT_EXPORT
#endif

static char *dup_cstr(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

HW_LIFT_EXPORT void *luau_lift_alloc(size_t n) {
	return malloc(n ? n : 1);
}

HW_LIFT_EXPORT void luau_lift_free(void *ptr) {
	free(ptr);
}

HW_LIFT_EXPORT const char *luau_lift_version(void) {
	return "luau_lift/1.0.0";
}

HW_LIFT_EXPORT char *luau_lift_bytes(const uint8_t *data, size_t len, int flags) {
	LuauBytecode bc;
	if (luau_bc_parse(data, len, &bc) != 0) {
		LuauStrBuf err;
		luau_sb_init(&err);
		if (flags & LUAU_LIFT_FLAG_JSON) {
			luau_sb_append(&err, "{\"error\":");
			luau_sb_append_json_str(&err, bc.error);
			luau_sb_append(&err, "}");
		} else {
			luau_sb_printf(&err, "-- NOT RECOVERED: %s\n", bc.error);
		}
		char *out = err.data ? err.data : dup_cstr("-- NOT RECOVERED: error\n");
		return out;
	}

	LuauLiftResult res;
	if (luau_lift_bytecode(&bc, &res) != 0) {
		LuauStrBuf err;
		luau_sb_init(&err);
		if (flags & LUAU_LIFT_FLAG_JSON) {
			luau_sb_append(&err, "{\"error\":");
			luau_sb_append_json_str(&err, res.error);
			luau_sb_append(&err, "}");
		} else {
			luau_sb_printf(&err, "-- NOT RECOVERED: %s\n", res.error);
		}
		luau_lift_free_result(&res);
		luau_bc_free(&bc);
		return err.data ? err.data : dup_cstr("-- NOT RECOVERED: lift failed\n");
	}

	LuauStrBuf out;
	luau_sb_init(&out);
	if (flags & LUAU_LIFT_FLAG_JSON) {
		luau_print_full_json(&bc, &res, (flags & LUAU_LIFT_FLAG_PROTO_DUMP) != 0, &out);
	} else if (flags & LUAU_LIFT_FLAG_PROTO_DUMP) {
		luau_print_proto_dump_json(&bc, &out);
	} else {
		luau_print_source(&res, (flags & LUAU_LIFT_FLAG_STATS_HDR) != 0, &out);
	}

	luau_lift_free_result(&res);
	luau_bc_free(&bc);
	return out.data ? out.data : dup_cstr("");
}

HW_LIFT_EXPORT char *luau_lift_string(const uint8_t *data, size_t len) {
	return luau_lift_bytes(data, len, LUAU_LIFT_FLAG_STATS_HDR);
}

HW_LIFT_EXPORT char *luau_lift_stats_json(const uint8_t *data, size_t len) {
	LuauBytecode bc;
	if (luau_bc_parse(data, len, &bc) != 0) {
		LuauStrBuf err;
		luau_sb_init(&err);
		luau_sb_append(&err, "{\"error\":");
		luau_sb_append_json_str(&err, bc.error);
		luau_sb_append(&err, "}");
		return err.data ? err.data : dup_cstr("{\"error\":\"parse failed\"}");
	}
	LuauLiftResult res;
	if (luau_lift_bytecode(&bc, &res) != 0) {
		LuauStrBuf err;
		luau_sb_init(&err);
		luau_sb_append(&err, "{\"error\":");
		luau_sb_append_json_str(&err, res.error);
		luau_sb_append(&err, "}");
		luau_lift_free_result(&res);
		luau_bc_free(&bc);
		return err.data ? err.data : dup_cstr("{\"error\":\"lift failed\"}");
	}
	LuauStrBuf out;
	luau_sb_init(&out);
	luau_print_stats_json(&res, &out);
	luau_lift_free_result(&res);
	luau_bc_free(&bc);
	return out.data ? out.data : dup_cstr("{}");
}
