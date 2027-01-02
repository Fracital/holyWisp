/*
 * holywisp/npm_core.h - SRI (sha512-<base64>) formatting, parsing and verification.
 */
#include "holywisp/base64.h"
#include "holywisp/ed25519_verify.h"
#include "holywisp/npm_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
	if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
	if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static int b64_decode_exact(const char *in, size_t in_len, uint8_t *out, size_t out_len) {
	if (in_len % 4 != 0) return -1;
	size_t o = 0;
	for (size_t i = 0; i < in_len; i += 4) {
		int a = b64_val((unsigned char)in[i]);
		int b = b64_val((unsigned char)in[i + 1]);
		if (a < 0 || b < 0) return -1;
		int pad = 0;
		int c = 0;
		int d = 0;
		if (in[i + 2] == '=') {
			if (in[i + 3] != '=' || i + 4 != in_len) return -1;
			pad = 2;
		} else {
			c = b64_val((unsigned char)in[i + 2]);
			if (c < 0) return -1;
			if (in[i + 3] == '=') {
				if (i + 4 != in_len) return -1;
				pad = 1;
			} else {
				d = b64_val((unsigned char)in[i + 3]);
				if (d < 0) return -1;
			}
		}

		// Reject non-zero trailing padding bits for canonical RFC 4648 base64.
		if (pad == 1 && (c & 0x03) != 0) return -1;
		if (pad == 2 && (b & 0x0f) != 0) return -1;

		uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
		if (o >= out_len) return -1;
		out[o++] = (uint8_t)((v >> 16) & 0xff);
		if (pad < 2) {
			if (o >= out_len) return -1;
			out[o++] = (uint8_t)((v >> 8) & 0xff);
		}
		if (pad == 0) {
			if (o >= out_len) return -1;
			out[o++] = (uint8_t)(v & 0xff);
		}
	}
	return o == out_len ? 0 : -1;
}

int hw_sri_digest_eq(const uint8_t a[HW_SHA512_LEN], const uint8_t b[HW_SHA512_LEN]) {
	if (!a || !b) return 0;
	uint8_t diff = 0;
	for (size_t i = 0; i < HW_SHA512_LEN; i++) {
		diff |= a[i] ^ b[i];
	}
	return diff == 0;
}

int hw_sri_format_sha512(const uint8_t digest[HW_SHA512_LEN], char *out, size_t out_cap) {
	static const char prefix[] = "sha512-";
	const size_t prefix_len = 7;
	const size_t b64_need = HW_BASE64_LEN(HW_SHA512_LEN);
	if (!digest || !out || out_cap < prefix_len + b64_need) return -1;
	memcpy(out, prefix, prefix_len);
	size_t n = hw_base64_encode(digest, HW_SHA512_LEN, out + prefix_len, out_cap - prefix_len);
	return n == b64_need - 1 ? 0 : -1;
}

int hw_sri_parse_sha512(const char *sri, uint8_t out[HW_SHA512_LEN]) {
	static const char prefix[] = "sha512-";
	const size_t prefix_len = 7;
	if (!sri || !out) return -1;
	if (strncmp(sri, prefix, prefix_len) != 0) return -1;
	const char *b64 = sri + prefix_len;
	size_t b64_len = strlen(b64);
	if (b64_len != HW_BASE64_LEN(HW_SHA512_LEN) - 1) return -1;
	return b64_decode_exact(b64, b64_len, out, HW_SHA512_LEN);
}

int hw_sri_verify_sha512(const char *sri, const void *data, size_t len) {
	if (!sri) return -1;
	if (len > 0 && !data) return -1;
	uint8_t expected[HW_SHA512_LEN];
	if (hw_sri_parse_sha512(sri, expected) != 0) return -1;
	uint8_t actual[HW_SHA512_LEN];
	hw_sha512(data, len, actual);
	return hw_sri_digest_eq(expected, actual) ? 0 : -1;
}

static int tree_entry_cmp(const void *a, const void *b) {
	const hw_npm_tree_entry *ea = *(const hw_npm_tree_entry *const *)a;
	const hw_npm_tree_entry *eb = *(const hw_npm_tree_entry *const *)b;
	return strcmp(ea->path, eb->path);
}

static int is_attest_file(const char *path) {
	if (strcmp(path, ".holywisp-attest.json") == 0) return 1;
	if (strcmp(path, "./.holywisp-attest.json") == 0) return 1;
	if (strcmp(path, "package/.holywisp-attest.json") == 0) return 1;
	return 0;
}

int hw_npm_tree_hash(const hw_npm_tree_entry *entries, size_t count, uint8_t out[HW_SHA512_LEN]) {
	if (!out) return -1;
	if (count > 0 && !entries) return -1;

	const hw_npm_tree_entry **ptrs = NULL;
	size_t kept = 0;
	if (count > 0) {
		ptrs = (const hw_npm_tree_entry **)malloc(count * sizeof(*ptrs));
		if (!ptrs) return -1;
		for (size_t i = 0; i < count; i++) {
			if (!entries[i].path || entries[i].path[0] == '\0' || strchr(entries[i].path, '\n') != NULL ||
			    strchr(entries[i].path, '\r') != NULL) {
				free(ptrs);
				return -1;
			}
			if (is_attest_file(entries[i].path)) continue;
			ptrs[kept++] = &entries[i];
		}
		if (kept > 1) {
			qsort(ptrs, kept, sizeof(*ptrs), tree_entry_cmp);
		}
	}

	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	for (size_t i = 0; i < kept; i++) {
		const hw_npm_tree_entry *e = ptrs[i];
		char hex[HW_CAS_HEX_LEN];
		hw_cas_hex_sha512(e->sha512, hex);
		char meta[192];
		size_t pos = 0;
		unsigned int mode = (unsigned int)(e->mode & 0777U);
		char otmp[8];
		int on = 0;
		do {
			otmp[on++] = (char)('0' + (mode & 7U));
			mode >>= 3;
		} while (mode != 0);
		while (on > 0) meta[pos++] = otmp[--on];
		meta[pos++] = '\0';
		uint64_t sz = (uint64_t)e->size;
		char stmp[24];
		int sn = 0;
		do {
			stmp[sn++] = (char)('0' + (sz % 10U));
			sz /= 10U;
		} while (sz != 0);
		while (sn > 0) meta[pos++] = stmp[--sn];
		meta[pos++] = '\0';
		size_t hlen = strlen(hex);
		if (pos + hlen + 1u > sizeof(meta)) {
			free(ptrs);
			return -1;
		}
		memcpy(meta + pos, hex, hlen);
		pos += hlen;
		meta[pos++] = '\n';
		hw_sha512_update(&ctx, e->path, strlen(e->path));
		hw_sha512_update(&ctx, "", 1);
		hw_sha512_update(&ctx, meta, pos);
	}
	hw_sha512_final(&ctx, out);
	free(ptrs);
	return 0;
}

int hw_npm_attest_format(const hw_npm_attestation *att, char *out, size_t out_cap) {
	if (!att || !att->pkg || !att->ver || !att->signer_key_id || !att->git_sha || !out || out_cap == 0) {
		return -1;
	}
	if (strpbrk(att->pkg, "\r\n") || strpbrk(att->ver, "\r\n") || strpbrk(att->signer_key_id, "\r\n") ||
	    strpbrk(att->git_sha, "\r\n")) {
		return -1;
	}
	char tb_hex[HW_CAS_HEX_LEN];
	char tr_hex[HW_CAS_HEX_LEN];
	hw_cas_hex_sha512(att->tarball_sha512, tb_hex);
	hw_cas_hex_sha512(att->tree_sha512, tr_hex);

	int n = snprintf(out, out_cap, "holywisp-attest-v1\n%s@%s\n%s\n%s\n%s\n%s\n%llu\n", att->pkg, att->ver, tb_hex,
	                 tr_hex, att->signer_key_id, att->git_sha, (unsigned long long)att->ts);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return n;
}

int hw_npm_attest_verify(const hw_npm_attestation *att, const uint8_t pubkey[32]) {
	if (!att || !pubkey) return -1;
	char msg[1024];
	int msg_len = hw_npm_attest_format(att, msg, sizeof(msg));
	if (msg_len < 0) return -1;
	return hw_ed25519_verify(att->sig, (const uint8_t *)msg, (size_t)msg_len, pubkey);
}
