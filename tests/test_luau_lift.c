#include "../src/studio_decomp/luau_bc.h"
#include "../src/studio_decomp/luau_lift.h"
#include "../src/studio_decomp/luau_lift_abi.h"
#include "../src/studio_decomp/luau_print.h"
#include "../src/studio_decomp/luau_vm.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Build a minimal valid Luau v7/t3 bytecode blob:
 *   LOADN R0, 42
 *   RETURN R0, 2 (return 1 value)
 */
static size_t build_min_v7_return42(uint8_t *buf, size_t cap) {
	(void)cap;
	size_t p = 0;
	buf[p++] = 7; /* version = 7 */
	buf[p++] = 3; /* types_version = 3 */
	buf[p++] = 0; /* str_count = 0 */
	buf[p++] = 0; /* userdata terminator */
	buf[p++] = 1; /* proto_count = 1 */
	buf[p++] = 2; /* maxstack */
	buf[p++] = 0; /* numparams */
	buf[p++] = 0; /* nups */
	buf[p++] = 0; /* is_vararg */
	buf[p++] = 0; /* flags */
	buf[p++] = 0; /* typeinfo len */
	buf[p++] = 2; /* sizecode = 2 */
	/* LOADN A=0, D=42 -> op=4 */
	uint32_t ins0 = 4u | (0u << 8) | (42u << 16);
	buf[p++] = (uint8_t)(ins0 & 0xFFu);
	buf[p++] = (uint8_t)((ins0 >> 8) & 0xFFu);
	buf[p++] = (uint8_t)((ins0 >> 16) & 0xFFu);
	buf[p++] = (uint8_t)((ins0 >> 24) & 0xFFu);
	/* RETURN A=0, B=2 -> op=22 */
	uint32_t ins1 = 22u | (0u << 8) | (2u << 16);
	buf[p++] = (uint8_t)(ins1 & 0xFFu);
	buf[p++] = (uint8_t)((ins1 >> 8) & 0xFFu);
	buf[p++] = (uint8_t)((ins1 >> 16) & 0xFFu);
	buf[p++] = (uint8_t)((ins1 >> 24) & 0xFFu);
	buf[p++] = 0; /* sizek */
	buf[p++] = 0; /* sizep */
	buf[p++] = 0; /* linedefined */
	buf[p++] = 0; /* debugname_idx */
	buf[p++] = 0; /* has_lineinfo */
	buf[p++] = 0; /* has_debuginfo */
	buf[p++] = 0; /* mainid */
	return p;
}

/* Build a v7/t3 blob testing constant tag 8 (LBC_CONSTANT_TABLE_WITH_CONSTANTS)
 * and Instance.new("Frame") + Name = "VmFrame" inside the VM. */
static size_t build_v7_instance_frame(uint8_t *buf) {
	size_t p = 0;
	const char *strs[] = {"Instance", "new", "Frame", "Name", "VmFrame"};
	buf[p++] = 7; /* version */
	buf[p++] = 3; /* types_version */
	buf[p++] = 5; /* str_count */
	for (size_t i = 0; i < 5; i++) {
		size_t sl = strlen(strs[i]);
		buf[p++] = (uint8_t)sl;
		memcpy(buf + p, strs[i], sl);
		p += sl;
	}
	buf[p++] = 0; /* userdata terminator */
	buf[p++] = 1; /* proto_count */
	buf[p++] = 4; /* maxstack */
	buf[p++] = 0; /* numparams */
	buf[p++] = 0; /* nups */
	buf[p++] = 0; /* is_vararg */
	buf[p++] = 0; /* flags */
	buf[p++] = 0; /* typeinfo len */

	/* Code:
	 * 0: GETGLOBAL R0, aux=0 ("Instance")   [2 words]
	 * 2: GETTABLEKS R0, R0, aux=1 ("new")   [2 words]
	 * 4: LOADK R1, k=2 ("Frame")            [1 word]
	 * 5: CALL R0, B=2, C=2                  [1 word]
	 * 6: LOADK R1, k=4 ("VmFrame")          [1 word]
	 * 7: SETTABLEKS R1, R0, aux=3 ("Name")  [2 words]
	 * 9: RETURN R0, B=2                     [1 word]
	 */
	uint32_t code[] = {
	    7u | (0u << 8),
	    0u,
	    15u | (0u << 8) | (0u << 16),
	    1u,
	    5u | (1u << 8) | (2u << 16),
	    21u | (0u << 8) | (2u << 16) | (2u << 24),
	    5u | (1u << 8) | (4u << 16),
	    16u | (1u << 8) | (0u << 16),
	    3u,
	    22u | (0u << 8) | (2u << 16),
	};
	uint32_t ncode = (uint32_t)(sizeof(code) / sizeof(code[0]));
	buf[p++] = (uint8_t)ncode;
	for (uint32_t i = 0; i < ncode; i++) {
		uint32_t w = code[i];
		buf[p++] = (uint8_t)(w & 0xFFu);
		buf[p++] = (uint8_t)((w >> 8) & 0xFFu);
		buf[p++] = (uint8_t)((w >> 16) & 0xFFu);
		buf[p++] = (uint8_t)((w >> 24) & 0xFFu);
	}

	/* Constants: 5 strings + 1 tag-8 table_const ({Name = "VmFrame"}) */
	buf[p++] = 6;
	for (uint32_t i = 1; i <= 5; i++) {
		buf[p++] = 3; /* LUAU_CONST_STR */
		buf[p++] = (uint8_t)i;
	}
	buf[p++] = 8; /* LUAU_CONST_TABLE_CONST */
	buf[p++] = 1; /* klen = 1 */
	buf[p++] = 3; /* key_kidx = 3 ("Name") varint */
	buf[p++] = 4;
	buf[p++] = 0;
	buf[p++] = 0;
	buf[p++] = 0; /* val_kidx = 4 u32 LE */

	buf[p++] = 0; /* sizep */
	buf[p++] = 0; /* linedefined */
	buf[p++] = 0; /* debugname_idx */
	buf[p++] = 0; /* has_lineinfo */
	buf[p++] = 0; /* has_debuginfo */
	buf[p++] = 0; /* mainid */
	return p;
}

static void test_bc_parse_and_lift_min(void) {
	uint8_t buf[128];
	size_t n = build_min_v7_return42(buf, sizeof(buf));

	LuauBytecode bc;
	CHECK_EQ(luau_bc_parse(buf, n, &bc), 0);
	CHECK_EQ(bc.version, 7);
	CHECK_EQ(bc.types_version, 3);
	CHECK_EQ(bc.proto_count, 1);
	CHECK_EQ(bc.bytes_consumed, n);

	LuauLiftResult res;
	CHECK_EQ(luau_lift_bytecode(&bc, &res), 0);
	CHECK_EQ(res.total_insns, 2);
	CHECK_EQ(res.covered_insns, 2);
	CHECK_EQ(res.partial_insns, 0);
	CHECK_EQ(res.is_partial, 0);

	LuauStrBuf sb;
	luau_sb_init(&sb);
	luau_print_source(&res, 0, &sb);
	CHECK(sb.data != NULL && strstr(sb.data, "local v0 = 42") != NULL, "missing LOADN lift");
	CHECK(strstr(sb.data, "return v0") != NULL, "missing RETURN lift");
	luau_sb_free(&sb);

	luau_lift_free_result(&res);
	luau_bc_free(&bc);
}

static void test_tag8_and_vm_dom_ops(void) {
	uint8_t buf[256];
	size_t n = build_v7_instance_frame(buf);

	LuauBytecode bc;
	CHECK_EQ(luau_bc_parse(buf, n, &bc), 0);
	CHECK_EQ(bc.protos[0].sizek, 6);
	CHECK_EQ(bc.protos[0].consts[5].tag, LUAU_CONST_TABLE_CONST);
	CHECK_EQ(bc.protos[0].consts[5].u.tbl_const.len, 1);
	CHECK_EQ(bc.protos[0].consts[5].u.tbl_const.pairs[0].key_idx, 3);
	CHECK_EQ(bc.protos[0].consts[5].u.tbl_const.pairs[0].val_idx, 4);
	luau_bc_free(&bc);

	LuauVM *vm = luau_vm_new();
	CHECK(vm != NULL, "luau_vm_new failed");
	char *out = luau_vm_string(vm, buf, n);
	CHECK(out != NULL && hw_test_json_valid(out), "invalid VM json: %s", out ? out : "null");
	CHECK(strstr(out, "\"ok\":true") != NULL, "vm ok!=true: %s", out);
	CHECK(strstr(out, "\"createInstance\"") != NULL, "missing createInstance op: %s", out);
	CHECK(strstr(out, "\"Frame\"") != NULL, "missing Frame className: %s", out);
	CHECK(strstr(out, "\"VmFrame\"") != NULL, "missing VmFrame prop value: %s", out);
	CHECK(luau_vm_dom_op_count(vm) >= 2, "expected >=2 dom ops");
	char *insts = luau_vm_instances_json(vm);
	CHECK(insts != NULL && hw_test_json_valid(insts), "invalid instances json");
	CHECK(strstr(insts, "\"className\":\"Frame\"") != NULL, "missing Frame in instances json");
	CHECK(strstr(insts, "\"name\":\"VmFrame\"") != NULL, "missing VmFrame in instances json");
	luau_vm_free_str(insts);
	char *svcs = luau_vm_services_json(vm);
	CHECK(svcs != NULL && hw_test_json_valid(svcs), "invalid services json");
	luau_vm_free_str(svcs);
	char *outj = luau_vm_output_json(vm);
	CHECK(outj != NULL && hw_test_json_valid(outj), "invalid output json");
	luau_vm_free_str(outj);
	luau_vm_free_str(out);
	luau_vm_free(vm);
}

static void test_abi_helpers(void) {
	CHECK_STR(luau_lift_version(), "luau_lift/1.0.0");
	CHECK_STR(luau_vm_version(), "luau_vm/1.0.0");
	uint8_t buf[128];
	size_t n = build_min_v7_return42(buf, sizeof(buf));
	char *stats = luau_lift_stats_json(buf, n);
	CHECK(stats != NULL && hw_test_json_valid(stats), "invalid stats json");
	CHECK(strstr(stats, "\"coverage_pct\":100.00") != NULL, "expected 100.00%% coverage: %s", stats);
	luau_lift_free(stats);
}

int main(void) {
	RUN(test_bc_parse_and_lift_min);
	RUN(test_tag8_and_vm_dom_ops);
	RUN(test_abi_helpers);
	return 0;
}
