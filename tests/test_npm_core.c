/*
 * tests/test_npm_core.c - unit tests for SHA-512, Ed25519 verify, SRI, semver,
 * CRC-32 / gzip / eStargz, HNPK sidecar, CAS paths, and pipeline attestation.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/ed25519_verify.h"
#include "holywisp/npm_core.h"
#include "holywisp/sha512.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static void hex_decode(const char *hex, uint8_t *out, size_t out_len) {
	CHECK(strlen(hex) == out_len * 2, "hex length mismatch");
	for (size_t i = 0; i < out_len; i++) {
		int hi = hex_nibble(hex[i * 2]);
		int lo = hex_nibble(hex[i * 2 + 1]);
		CHECK(hi >= 0 && lo >= 0, "invalid hex char");
		out[i] = (uint8_t)((hi << 4) | lo);
	}
}

static void test_sha512_vectors(void) {
	uint8_t digest[HW_SHA512_LEN];
	uint8_t expect[HW_SHA512_LEN];

	// Empty string.
	hw_sha512("", 0, digest);
	hex_decode("cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce"
	           "47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e",
	           expect, sizeof(expect));
	CHECK(memcmp(digest, expect, HW_SHA512_LEN) == 0, "sha512 empty");

	// "abc"
	hw_sha512("abc", 3, digest);
	hex_decode("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
	           "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
	           expect, sizeof(expect));
	CHECK(memcmp(digest, expect, HW_SHA512_LEN) == 0, "sha512 abc");

	// NIST 112-byte vector (multi-block padding boundary).
	const char *nist = "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
	                   "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
	hw_sha512(nist, strlen(nist), digest);
	hex_decode("8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
	           "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909",
	           expect, sizeof(expect));
	CHECK(memcmp(digest, expect, HW_SHA512_LEN) == 0, "sha512 nist 112");

	// Incremental chunked update matches one-shot.
	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	size_t nlen = strlen(nist);
	for (size_t i = 0; i < nlen; i += 7) {
		size_t chunk = (nlen - i < 7) ? (nlen - i) : 7;
		hw_sha512_update(&ctx, nist + i, chunk);
	}
	hw_sha512_final(&ctx, digest);
	CHECK(memcmp(digest, expect, HW_SHA512_LEN) == 0, "sha512 chunked");
}

static void test_ed25519_rfc8032_vectors(void) {
	uint8_t pub[32], sig[64];

	// RFC 8032 section 7.1 TEST 1 (empty message).
	hex_decode("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pub, 32);
	hex_decode("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
	           "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
	           sig, 64);
	CHECK_EQ(hw_ed25519_verify(sig, (const uint8_t *)"", 0, pub), 0);

	// Tampered signature byte must fail.
	sig[0] ^= 0x01;
	CHECK_EQ(hw_ed25519_verify(sig, (const uint8_t *)"", 0, pub), -1);
	sig[0] ^= 0x01;

	// Non-canonical S >= L must fail.
	uint8_t bad_sig[64];
	memcpy(bad_sig, sig, 64);
	memset(bad_sig + 32, 0xff, 32);
	CHECK_EQ(hw_ed25519_verify(bad_sig, (const uint8_t *)"", 0, pub), -1);

	// RFC 8032 section 7.1 TEST 2 (1-byte message 0x72).
	const uint8_t msg2[1] = {0x72};
	hex_decode("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", pub, 32);
	hex_decode("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
	           "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
	           sig, 64);
	CHECK_EQ(hw_ed25519_verify(sig, msg2, sizeof(msg2), pub), 0);
	const uint8_t msg2_bad[1] = {0x73};
	CHECK_EQ(hw_ed25519_verify(sig, msg2_bad, sizeof(msg2_bad), pub), -1);

	// RFC 8032 section 7.1 TEST 3 (2-byte message 0xaf 0x82).
	const uint8_t msg3[2] = {0xaf, 0x82};
	hex_decode("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", pub, 32);
	hex_decode("6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
	           "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
	           sig, 64);
	CHECK_EQ(hw_ed25519_verify(sig, msg3, sizeof(msg3), pub), 0);
}

static void test_sri(void) {
	const char *payload = "holywisp-npm-sri-payload";
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512(payload, strlen(payload), digest);

	char sri[HW_SRI_MAX_LEN];
	CHECK_EQ(hw_sri_format_sha512(digest, sri, sizeof(sri)), 0);
	CHECK(strncmp(sri, "sha512-", 7) == 0, "sri prefix");

	uint8_t parsed[HW_SHA512_LEN];
	CHECK_EQ(hw_sri_parse_sha512(sri, parsed), 0);
	CHECK(hw_sri_digest_eq(digest, parsed) == 1, "sri round-trip");

	CHECK_EQ(hw_sri_verify_sha512(sri, payload, strlen(payload)), 0);
	CHECK_EQ(hw_sri_verify_sha512(sri, "tampered", 8), -1);
	CHECK_EQ(hw_sri_parse_sha512("sha256-aaaa", parsed), -1);
	CHECK_EQ(hw_sri_parse_sha512("sha512-not-valid!", parsed), -1);
}

static void test_semver_and_overrides(void) {
	hw_semver a, b;
	CHECK_EQ(hw_semver_parse("1.2.3", &a), 0);
	CHECK_EQ(hw_semver_parse("v1.2.3+build.42", &b), 0);
	CHECK_EQ(hw_semver_cmp(&a, &b), 0);

	CHECK_EQ(hw_semver_parse("1.2.3-alpha.1", &a), 0);
	CHECK_EQ(hw_semver_parse("1.2.3-alpha.2", &b), 0);
	CHECK(hw_semver_cmp(&a, &b) < 0, "alpha.1 < alpha.2");
	CHECK_EQ(hw_semver_parse("1.2.3-alpha", &a), 0);
	CHECK_EQ(hw_semver_parse("1.2.3", &b), 0);
	CHECK(hw_semver_cmp(&a, &b) < 0, "prerelease < release");

	CHECK_EQ(hw_semver_satisfies_str("1.4.2", "^1.2.3"), 1);
	CHECK_EQ(hw_semver_satisfies_str("2.0.0", "^1.2.3"), 0);
	CHECK_EQ(hw_semver_satisfies_str("0.2.5", "^0.2.3"), 1);
	CHECK_EQ(hw_semver_satisfies_str("0.3.0", "^0.2.3"), 0);
	CHECK_EQ(hw_semver_satisfies_str("0.0.3", "^0.0.3"), 1);
	CHECK_EQ(hw_semver_satisfies_str("0.0.4", "^0.0.3"), 0);
	CHECK_EQ(hw_semver_satisfies_str("1.2.9", "~1.2.3"), 1);
	CHECK_EQ(hw_semver_satisfies_str("1.3.0", "~1.2.3"), 0);
	CHECK_EQ(hw_semver_satisfies_str("2.5.0", ">=2.0.0 <3.0.0"), 1);
	CHECK_EQ(hw_semver_satisfies_str("3.0.0", ">=2.0.0 <3.0.0"), 0);
	CHECK_EQ(hw_semver_satisfies_str("1.5.0", "1.0.0 - 2.0.0"), 1);
	CHECK_EQ(hw_semver_satisfies_str("2.0.1", "1.0.0 - 2.0.0"), 0);
	CHECK_EQ(hw_semver_satisfies_str("4.1.0", "^1.0.0 || ^4.0.0"), 1);
	CHECK_EQ(hw_semver_satisfies_str("2.0.0", "*"), 1);
	CHECK_EQ(hw_semver_satisfies_str("1.2.0", "1.x"), 1);
	CHECK_EQ(hw_semver_satisfies_str("1.2.3-beta.1", "^1.2.3"), 0);
	CHECK_EQ(hw_semver_satisfies_str("1.2.3-beta.2", ">=1.2.3-beta.1"), 1);

	const hw_semver_override rules[] = {
		{"lodash", "*", "4.17.21"},
		{"ws", "^7.0.0", "8.18.0"},
	};
	CHECK_STR(hw_semver_override_lookup(rules, 2, "lodash", "^4.0.0"), "4.17.21");
	CHECK_STR(hw_semver_override_lookup(rules, 2, "ws", "^7.0.0"), "8.18.0");
	CHECK(hw_semver_override_lookup(rules, 2, "ws", "^8.0.0") == NULL, "non-matching range");
	CHECK(hw_semver_override_lookup(rules, 2, "express", "*") == NULL, "non-matching pkg");
}

static void test_gzip_and_estargz(void) {
	CHECK_EQ(hw_crc32("123456789", 9), 0xcbf43926U);

	const char *msg = "hello holyWisp gzip hello holyWisp gzip hello holyWisp gzip!";
	size_t msg_len = strlen(msg);

	// Stored member round-trip.
	uint8_t *gz1 = NULL;
	size_t gz1_len = 0;
	CHECK_EQ(hw_gz_write_member((const uint8_t *)msg, msg_len, 0, &gz1, &gz1_len), 0);
	uint8_t *out = NULL;
	size_t out_len = 0;
	CHECK_EQ(hw_gz_inflate(gz1, gz1_len, NULL, &out, &out_len), 0);
	CHECK_EQ(out_len, msg_len);
	CHECK(memcmp(out, msg, msg_len) == 0, "stored round-trip");
	free(out);

	// Fixed-Huffman deflate round-trip.
	uint8_t *gz2 = NULL;
	size_t gz2_len = 0;
	CHECK_EQ(hw_gz_write_member((const uint8_t *)msg, msg_len, 1, &gz2, &gz2_len), 0);
	CHECK(gz2_len < gz1_len, "fixed huffman compresses repetitive text");
	CHECK_EQ(hw_gz_inflate(gz2, gz2_len, NULL, &out, &out_len), 0);
	CHECK_EQ(out_len, msg_len);
	CHECK(memcmp(out, msg, msg_len) == 0, "fixed huffman round-trip");
	free(out);

	// Concatenated member inflate.
	uint8_t *cat = (uint8_t *)malloc(gz1_len + gz2_len);
	CHECK(cat != NULL, "alloc cat");
	memcpy(cat, gz1, gz1_len);
	memcpy(cat + gz1_len, gz2, gz2_len);
	CHECK_EQ(hw_gz_inflate(cat, gz1_len + gz2_len, NULL, &out, &out_len), 0);
	CHECK_EQ(out_len, msg_len * 2);
	CHECK(memcmp(out, msg, msg_len) == 0 && memcmp(out + msg_len, msg, msg_len) == 0, "concat inflate");
	free(out);
	free(cat);

	// Truncated reject.
	CHECK_EQ(hw_gz_inflate(gz2, gz2_len - 3, NULL, &out, &out_len), -1);

	// Bad CRC reject.
	gz1[gz1_len - 8] ^= 0xff;
	CHECK_EQ(hw_gz_inflate(gz1, gz1_len, NULL, &out, &out_len), -1);
	free(gz1);
	free(gz2);

	// Zip-bomb cap (max_output_bytes & max_ratio).
	size_t big_len = 16384;
	uint8_t *zeros = (uint8_t *)calloc(1, big_len);
	CHECK(zeros != NULL, "alloc zeros");
	uint8_t *bomb = NULL;
	size_t bomb_len = 0;
	CHECK_EQ(hw_gz_write_member(zeros, big_len, 1, &bomb, &bomb_len), 0);
	free(zeros);

	hw_gz_limits tight_bytes = {.max_output_bytes = 4096, .max_ratio = 0};
	CHECK_EQ(hw_gz_inflate(bomb, bomb_len, &tight_bytes, &out, &out_len), -1);

	hw_gz_limits tight_ratio = {.max_output_bytes = 1024 * 1024, .max_ratio = 4};
	CHECK_EQ(hw_gz_inflate(bomb, bomb_len, &tight_ratio, &out, &out_len), -1);
	free(bomb);

	// eStargz build, trailer read, footer parse, single-file extract.
	const char *paths[2] = {"package/package.json", "package/index.js"};
	const char *f0 = "{\"name\":\"demo\",\"version\":\"1.0.0\"}\n";
	const char *f1 = "module.exports = 42;\n";
	const uint8_t *contents[2] = {(const uint8_t *)f0, (const uint8_t *)f1};
	size_t sizes[2] = {strlen(f0), strlen(f1)};

	uint8_t *tgz = NULL;
	size_t tgz_len = 0;
	hw_estargz_index built;
	CHECK_EQ(hw_estargz_build_tar_gz(paths, contents, sizes, 2, &tgz, &tgz_len, &built), 0);
	CHECK_EQ(built.count, 2);

	uint64_t foff = 0, fsz = 0;
	CHECK_EQ(hw_estargz_read_trailer(tgz + tgz_len - HW_ESTARGZ_TRAILER_LEN, HW_ESTARGZ_TRAILER_LEN, &foff, &fsz),
	         0);
	CHECK_EQ(foff, built.footer_offset);
	CHECK_EQ(fsz, built.footer_size);

	hw_estargz_index parsed;
	CHECK_EQ(hw_estargz_parse_footer(tgz + foff, (size_t)fsz, &parsed), 0);
	CHECK_EQ(parsed.count, 2);
	CHECK_STR(parsed.entries[1].path, "package/index.js");

	uint8_t *extracted = NULL;
	size_t extracted_len = 0;
	CHECK_EQ(hw_estargz_extract_entry(tgz + parsed.entries[1].comp_offset, (size_t)parsed.entries[1].comp_size,
	                                  &parsed.entries[1], NULL, &extracted, &extracted_len),
	         0);
	CHECK_EQ(extracted_len, sizes[1]);
	CHECK(memcmp(extracted, f1, sizes[1]) == 0, "extracted file matches");
	free(extracted);

	hw_estargz_index_clear(&parsed);
	hw_estargz_index_clear(&built);
	free(tgz);
}

static void test_hnpk_sidecar(void) {
	hw_hnpk_version_in vers[2];
	memset(vers, 0, sizeof(vers));
	vers[0].version = "1.0.0";
	vers[0].tarball_size = 1234;
	hw_sha512("v1", 2, vers[0].sha512);
	vers[1].version = "2.0.0";
	vers[1].tarball_size = 5678;
	hw_sha512("v2", 2, vers[1].sha512);

	hw_hnpk_dist_tag_in tags[1] = {{"latest", 1}};
	const char *ij = "{\"name\":\"@scope/pkg\",\"dist-tags\":{\"latest\":\"2.0.0\"}}";

	uint8_t *buf = NULL;
	size_t buf_len = 0;
	CHECK_EQ(hw_hnpk_build("@scope/pkg", HW_HNPK_PUBLIC, vers, 2, tags, 1, (const uint8_t *)ij, strlen(ij), &buf,
	                       &buf_len),
	         0);

	char path[256];
	hw_test_tmp(path, sizeof(path), "hnpk");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "mkstemp hnpk");
	close(fd);
	CHECK_EQ(hw_hnpk_write_file(path, buf, buf_len), 0);
	free(buf);

	hw_hnpk_mmap mm;
	CHECK_EQ(hw_hnpk_mmap_open(path, 1, &mm), 0);
	CHECK_EQ(hw_hnpk_get_flags(&mm.view), HW_HNPK_PUBLIC);
	hw_hnpk_or_flags(mm.base, HW_HNPK_R2_SYNCED | HW_HNPK_PINNED);
	CHECK_EQ(hw_hnpk_get_flags(&mm.view), HW_HNPK_PUBLIC | HW_HNPK_R2_SYNCED | HW_HNPK_PINNED);

	uint32_t latest_idx = 99;
	CHECK_EQ(hw_hnpk_find_dist_tag(&mm.view, "latest", &latest_idx), 0);
	CHECK_EQ(latest_idx, 1);

	hw_hnpk_version_info vi;
	CHECK_EQ(hw_hnpk_find_version(&mm.view, "2.0.0", &vi), 0);
	CHECK_EQ(vi.tarball_size, 5678);
	CHECK(memcmp(vi.sha512, vers[1].sha512, HW_SHA512_LEN) == 0, "sha512 digest matches");

	const uint8_t *ij_ptr = NULL;
	size_t ij_len = 0;
	CHECK_EQ(hw_hnpk_get_install_json(&mm.view, &ij_ptr, &ij_len), 0);
	CHECK_EQ(ij_len, strlen(ij));
	CHECK(memcmp(ij_ptr, ij, ij_len) == 0, "install json slice");

	hw_hnpk_mmap_close(&mm);
	unlink(path);

	// Reject bad magic / truncated.
	uint8_t junk[64] = {0};
	hw_hnpk_view bad;
	CHECK_EQ(hw_hnpk_open_buf(junk, sizeof(junk), &bad), -1);
	CHECK_EQ(hw_hnpk_open_buf(junk, 10, &bad), -1);
}

static void test_cas_and_names(void) {
	char name[HW_NPM_NAME_MAX + 1];
	CHECK_EQ(hw_npm_canon_name("lodash", name, sizeof(name)), 0);
	CHECK_STR(name, "lodash");
	CHECK_EQ(hw_npm_canon_name("@scope%2fpkg", name, sizeof(name)), 0);
	CHECK_STR(name, "@scope/pkg");
	CHECK_EQ(hw_npm_canon_name("@scope%2Fpkg", name, sizeof(name)), 0);
	CHECK_STR(name, "@scope/pkg");

	CHECK_EQ(hw_npm_canon_name("../evil", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("@scope/../evil", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("a//b", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("@scope//pkg", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("bad\nname", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("", name, sizeof(name)), -1);
	CHECK_EQ(hw_npm_canon_name("@scope", name, sizeof(name)), -1);

	char root[256];
	hw_test_tmp(root, sizeof(root), "cas");
	CHECK(mkdtemp(root) != NULL, "mkdtemp cas");

	uint8_t sha[HW_SHA512_LEN];
	const char *data = "tarball-bytes";
	hw_sha512(data, strlen(data), sha);

	char expected[512];
	CHECK_EQ(hw_cas_path(root, sha, expected, sizeof(expected)), 0);
	CHECK(strstr(expected, "/sha512/") != NULL, "cas path layout");

	char written[512];
	CHECK_EQ(hw_cas_write_atomic(root, sha, (const uint8_t *)data, strlen(data), written, sizeof(written)), 0);
	CHECK_STR(written, expected);
	CHECK_EQ(access(written, R_OK), 0);

	// Clean up test directory tree.
	unlink(written);
}

static void test_tree_hash_and_attest(void) {
	hw_npm_tree_entry e_a, e_b, e_att;
	memset(&e_a, 0, sizeof(e_a));
	memset(&e_b, 0, sizeof(e_b));
	memset(&e_att, 0, sizeof(e_att));

	e_a.path = "index.js";
	e_a.mode = 0644;
	e_a.size = 10;
	hw_sha512("0123456789", 10, e_a.sha512);

	e_b.path = "package.json";
	e_b.mode = 0644;
	e_b.size = 2;
	hw_sha512("{}", 2, e_b.sha512);

	e_att.path = ".holywisp-attest.json";
	e_att.mode = 0644;
	e_att.size = 4;
	hw_sha512("sig!", 4, e_att.sha512);

	hw_npm_tree_entry set1[2] = {e_b, e_a};
	hw_npm_tree_entry set2[3] = {e_att, e_a, e_b};
	uint8_t h1[HW_SHA512_LEN], h2[HW_SHA512_LEN];
	CHECK_EQ(hw_npm_tree_hash(set1, 2, h1), 0);
	CHECK_EQ(hw_npm_tree_hash(set2, 3, h2), 0);
	CHECK(hw_sri_digest_eq(h1, h2) == 1, "tree hash is order-independent and excludes .holywisp-attest.json");

	// Tampered file changes tree hash.
	hw_npm_tree_entry set_bad[2] = {e_a, e_b};
	set_bad[0].sha512[0] ^= 1;
	uint8_t h_bad[HW_SHA512_LEN];
	CHECK_EQ(hw_npm_tree_hash(set_bad, 2, h_bad), 0);
	CHECK(hw_sri_digest_eq(h1, h_bad) == 0, "tampered file changes tree hash");

	// Attestation format + reject tampered/invalid signature.
	hw_npm_attestation att;
	memset(&att, 0, sizeof(att));
	att.pkg = "@eli/demo";
	att.ver = "1.0.0";
	hw_sha512("tarball", 7, att.tarball_sha512);
	memcpy(att.tree_sha512, h1, HW_SHA512_LEN);
	att.signer_key_id = "ci-2026";
	att.git_sha = "deadbeef";
	att.ts = 1790000000ULL;

	char msg[1024];
	int n = hw_npm_attest_format(&att, msg, sizeof(msg));
	CHECK(n > 0, "attest format succeeds");
	CHECK(strncmp(msg, "holywisp-attest-v1\n@eli/demo@1.0.0\n", 35) == 0, "attest canonical prefix");

	uint8_t zero_pub[32] = {0};
	CHECK_EQ(hw_npm_attest_verify(&att, zero_pub), -1);

	// Verify with RFC 8032 pubkey against invalid sig fails.
	uint8_t pub[32];
	hex_decode("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pub, 32);
	CHECK_EQ(hw_npm_attest_verify(&att, pub), -1);
}

int main(void) {
	RUN(test_sha512_vectors);
	RUN(test_ed25519_rfc8032_vectors);
	RUN(test_sri);
	RUN(test_semver_and_overrides);
	RUN(test_gzip_and_estargz);
	RUN(test_hnpk_sidecar);
	RUN(test_cas_and_names);
	RUN(test_tree_hash_and_attest);
	printf("%d checks passed\n", g_checks);
	return 0;
}
