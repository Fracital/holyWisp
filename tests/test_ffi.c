/*
 * tests/test_ffi.c - unit tests for the zero-copy Rust <-> holyWisp C11 FFI ABI.
 */
#include "holywisp/ffi.h"
#include "holywisp/hw.h"
#include "holywisp/wisp.h"

#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct custom_drop_state {
	int calls;
	uint8_t *last_ptr;
	size_t last_cap;
} custom_drop_state;

static void custom_drop_cb(void *ctx, uint8_t *ptr, size_t cap) {
	custom_drop_state *st = (custom_drop_state *)ctx;
	st->calls++;
	st->last_ptr = ptr;
	st->last_cap = cap;
	free(ptr);
}

static void test_abi_version(void) {
	CHECK_EQ(hw_ffi_abi_version(), HW_FFI_ABI_VERSION);
	CHECK_EQ(hw_ffi_abi_version(), 1U);
}

static void test_buf_alloc_and_drop(void) {
	hw_ffi_buf empty = hw_ffi_buf_alloc(0);
	CHECK(empty.ptr == NULL, "zero-cap alloc should return NULL ptr");
	CHECK_EQ(empty.len, 0);
	CHECK_EQ(empty.cap, 0);
	CHECK(empty.drop_fn == NULL, "zero-cap alloc should have NULL drop_fn");
	hw_ffi_buf_drop(&empty);

	hw_ffi_buf b = hw_ffi_buf_alloc(128);
	CHECK(b.ptr != NULL, "alloc 128 should succeed");
	CHECK_EQ(b.len, 0);
	CHECK_EQ(b.cap, 128);
	CHECK(b.drop_fn != NULL, "alloc should populate drop_fn");
	memset(b.ptr, 0xAB, 64);
	b.len = 64;
	hw_ffi_buf_drop(&b);
	CHECK(b.ptr == NULL, "drop should zero ptr");
	CHECK_EQ(b.len, 0);
	CHECK_EQ(b.cap, 0);
	CHECK(b.drop_fn == NULL, "drop should zero drop_fn");
	// Second drop must be a safe no-op.
	hw_ffi_buf_drop(&b);
	hw_ffi_buf_drop(NULL);

	// Custom drop callback simulating a Rust-allocated buffer handed to C.
	custom_drop_state st = {0};
	uint8_t *mem = malloc(96);
	CHECK(mem != NULL, "malloc 96");
	hw_ffi_buf custom = {
	    .ptr = mem,
	    .len = 12,
	    .cap = 96,
	    .drop_fn = custom_drop_cb,
	    .drop_ctx = &st,
	};
	hw_ffi_buf_drop(&custom);
	CHECK_EQ(st.calls, 1);
	CHECK(st.last_ptr == mem, "custom drop should receive original ptr");
	CHECK_EQ(st.last_cap, 96);
	CHECK(custom.ptr == NULL, "custom drop should zero struct");
	hw_ffi_buf_drop(&custom);
	CHECK_EQ(st.calls, 1);
}

static void test_wisp_parse_and_write(void) {
	uint8_t wire[32];
	const char payload[] = "hello-zero-copy";
	size_t payload_len = sizeof(payload) - 1;

	hw_ffi_mut_slice short_out = {.ptr = wire, .len = 4};
	CHECK_EQ(hw_ffi_wisp_write_header(short_out, HW_WISP_DATA, 42), 0);

	hw_ffi_mut_slice out = {.ptr = wire, .len = sizeof(wire)};
	size_t written = hw_ffi_wisp_write_header(out, HW_WISP_DATA, 0x12345678U);
	CHECK_EQ(written, HW_WISP_HEADER_LEN);
	memcpy(wire + written, payload, payload_len);

	hw_ffi_slice raw = {.ptr = wire, .len = written + payload_len};
	hw_ffi_wisp_packet pkt;
	CHECK_EQ(hw_ffi_wisp_parse(raw, &pkt), HW_OK);
	CHECK_EQ(pkt.type, HW_WISP_DATA);
	CHECK_EQ(pkt.stream_id, 0x12345678U);
	CHECK(pkt.payload.ptr == raw.ptr + 5, "payload must borrow directly into raw.ptr + 5");
	CHECK_EQ(pkt.payload.len, payload_len);
	CHECK(memcmp(pkt.payload.ptr, payload, payload_len) == 0, "payload bytes match");

	hw_ffi_slice truncated = {.ptr = wire, .len = 4};
	CHECK_EQ(hw_ffi_wisp_parse(truncated, &pkt), HW_ERR_INVALID);
	CHECK_EQ(hw_ffi_wisp_parse(raw, NULL), HW_ERR_INVALID);
}

static void test_ws_mask_inplace(void) {
	// Larger than 32 bytes so the AVX2 path runs on x86_64 alongside the scalar tail.
	uint8_t orig[137];
	uint8_t buf[137];
	for (size_t i = 0; i < sizeof(orig); i++) orig[i] = (uint8_t)(i * 31U + 7U);
	memcpy(buf, orig, sizeof(orig));

	const uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
	hw_ffi_mut_slice slice = {.ptr = buf, .len = sizeof(buf)};

	CHECK_EQ(hw_ffi_ws_mask_inplace(slice, mask, 0), HW_OK);
	CHECK(memcmp(buf, orig, sizeof(orig)) != 0, "masked buffer should differ from original");
	CHECK_EQ(hw_ffi_ws_mask_inplace(slice, mask, 0), HW_OK);
	CHECK(memcmp(buf, orig, sizeof(orig)) == 0, "unmask round-trip must restore original bytes");

	// Split unmask with non-zero offset.
	CHECK_EQ(hw_ffi_ws_mask_inplace(slice, mask, 0), HW_OK);
	hw_ffi_mut_slice part1 = {.ptr = buf, .len = 19};
	hw_ffi_mut_slice part2 = {.ptr = buf + 19, .len = sizeof(buf) - 19};
	CHECK_EQ(hw_ffi_ws_mask_inplace(part1, mask, 0), HW_OK);
	CHECK_EQ(hw_ffi_ws_mask_inplace(part2, mask, 19), HW_OK);
	CHECK(memcmp(buf, orig, sizeof(orig)) == 0, "split offset unmask must restore original bytes");

	hw_ffi_mut_slice empty = {.ptr = NULL, .len = 0};
	CHECK_EQ(hw_ffi_ws_mask_inplace(empty, mask, 0), HW_OK);
	CHECK_EQ(hw_ffi_ws_mask_inplace(slice, NULL, 0), HW_ERR_INVALID);
}

static void test_knet_rewrite(void) {
	// Spoofed KNET_CONNECT_RESPONSE with attacker-controlled forwarded IP.
	uint8_t in[32] = {0};
	in[0] = 0x03; // KNET_CONNECT_RESPONSE
	in[1] = 0x11;
	in[2] = 0x22;
	in[3] = 0x33;
	in[4] = 0x44;                                                   // salt
	for (size_t i = 0; i < 8; i++) in[5 + i] = (uint8_t)(0xA0 + i); // cookie
	const char spoof[] = "1.2.3.4";
	in[13] = (uint8_t)(sizeof(spoof) - 1);
	memcpy(in + 14, spoof, sizeof(spoof) - 1);
	size_t in_len = 14 + (sizeof(spoof) - 1);

	const char real_ip[] = "203.0.113.42";
	uint8_t out[64];
	size_t out_len = 0;

	hw_ffi_slice in_s = {.ptr = in, .len = in_len};
	hw_ffi_slice ip_s = {.ptr = (const uint8_t *)real_ip, .len = sizeof(real_ip) - 1};
	hw_ffi_mut_slice out_s = {.ptr = out, .len = sizeof(out)};

	CHECK_EQ(hw_ffi_knet_rewrite(in_s, ip_s, out_s, &out_len), 1);
	CHECK_EQ(out_len, 14 + (sizeof(real_ip) - 1));
	CHECK(memcmp(out, in, 13) == 0, "type, salt, and cookie preserved");
	CHECK_EQ(out[13], sizeof(real_ip) - 1);
	CHECK(memcmp(out + 14, real_ip, sizeof(real_ip) - 1) == 0, "verified client IP injected");

	// Non-connect packet passes through (returns 0).
	uint8_t other[16] = {0x05};
	hw_ffi_slice other_s = {.ptr = other, .len = sizeof(other)};
	CHECK_EQ(hw_ffi_knet_rewrite(other_s, ip_s, out_s, &out_len), 0);

	// Embedded NUL in client_ip slice is rejected.
	const uint8_t bad_ip[] = {'1', '.', '2', '\0', '3'};
	hw_ffi_slice bad_ip_s = {.ptr = bad_ip, .len = sizeof(bad_ip)};
	CHECK_EQ(hw_ffi_knet_rewrite(in_s, bad_ip_s, out_s, &out_len), -1);
}

static void test_hdr_normalize(void) {
	const char raw_head[] = "HTTP/1.1 200 OK\r\n"
	                        "server: openresty\r\n"
	                        "Vary: Accept-Encoding\r\n"
	                        "Content-Type: text/plain\r\n"
	                        "vary: Origin, Accept-Encoding\r\n"
	                        "\r\n";
	uint8_t out[512];
	size_t out_len = 0;

	hw_ffi_slice in_s = {.ptr = (const uint8_t *)raw_head, .len = sizeof(raw_head) - 1};
	hw_ffi_mut_slice out_s = {.ptr = out, .len = sizeof(out)};
	CHECK_EQ(hw_ffi_hdr_normalize(in_s, out_s, &out_len), 0);
	CHECK(out_len > 0 && out_len < sizeof(out), "normalized head length in range");
	out[out_len] = '\0';

	const char *res = (const char *)out;
	CHECK(strstr(res, "openresty") == NULL, "server: openresty must be stripped");
	CHECK(strstr(res, "server:") == NULL && strstr(res, "Server:") == NULL, "Server header must be stripped");
	CHECK(strstr(res, "Vary: Accept-Encoding, Origin\r\n") != NULL, "duplicate Vary headers must merge");
	CHECK(strstr(res, "Content-Type: text/plain\r\n") != NULL, "Content-Type preserved");

	// Verify only one Vary header remains.
	const char *first_vary = strstr(res, "Vary:");
	CHECK(first_vary != NULL, "Vary present");
	CHECK(strstr(first_vary + 5, "Vary:") == NULL, "only one merged Vary header");

	hw_ffi_mut_slice tiny = {.ptr = out, .len = 4};
	CHECK_EQ(hw_ffi_hdr_normalize(in_s, tiny, &out_len), -1);
}

int main(void) {
	RUN(test_abi_version);
	RUN(test_buf_alloc_and_drop);
	RUN(test_wisp_parse_and_write);
	RUN(test_ws_mask_inplace);
	RUN(test_knet_rewrite);
	RUN(test_hdr_normalize);
	return 0;
}
