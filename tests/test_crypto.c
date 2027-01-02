#include "holywisp/base64.h"
#include "holywisp/mlkem768.h"
#include "holywisp/sha1.h"
#include "holywisp/ws.h"

#include "test.h"

static void hex(const uint8_t *d, size_t n, char *out) {
	for (size_t i = 0; i < n; i++) snprintf(out + i * 2, 3, "%02x", d[i]);
}

static void check_sha1(const char *msg, const char *want) {
	uint8_t d[HW_SHA1_LEN];
	char got[HW_SHA1_LEN * 2 + 1];
	hw_sha1(msg, strlen(msg), d);
	hex(d, sizeof(d), got);
	CHECK_STR(got, want);
}

static void test_sha1_vectors(void) {
	check_sha1("", "da39a3ee5e6b4b0d3255bfef95601890afd80709");
	check_sha1("abc", "a9993e364706816aba3e25717850c26c9cd0d89d");
	// 56 bytes: the padding spills into a second block.
	check_sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
	check_sha1("The quick brown fox jumps over the lazy dog", "2fd4e1c67a2d28fced849ee1bb76e7391b93eb12");
	// 1000 x 'a' crosses many blocks.
	char big[1001];
	memset(big, 'a', 1000);
	big[1000] = '\0';
	check_sha1(big, "291e9a6c66994949b57ba5e650361e98fc36b1ba");
}

static void test_base64(void) {
	static const struct {
		const char *in;
		const char *out;
	} cases[] = {
	    {"", ""},
	    {"f", "Zg=="},
	    {"fo", "Zm8="},
	    {"foo", "Zm9v"},
	    {"foob", "Zm9vYg=="},
	    {"fooba", "Zm9vYmE="},
	    {"foobar", "Zm9vYmFy"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char out[64];
		size_t n = hw_base64_encode((const uint8_t *)cases[i].in, strlen(cases[i].in), out, sizeof(out));
		CHECK_EQ(n, strlen(cases[i].out));
		CHECK_STR(out, cases[i].out);
	}
	char small[4];
	CHECK_EQ(hw_base64_encode((const uint8_t *)"foo", 3, small, sizeof(small)), 0);
	uint8_t bin[] = {0x00, 0xff, 0x80, 0x7f};
	char out[HW_BASE64_LEN(4)];
	hw_base64_encode(bin, 4, out, sizeof(out));
	CHECK_STR(out, "AP+Afw==");
}

static void test_ws_accept_key(void) {
	// RFC 6455 section 1.3 example.
	char out[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", out);
	CHECK_STR(out, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

static void test_mlkem768(void) {
	// FIPS 202 empty-string vectors for SHA3-256 and SHA3-512.
	uint8_t d32[32], d64[64];
	char hexbuf[129];
	hw_mlkem768_sha3_256((const uint8_t *)"", 0, d32);
	hex(d32, 32, hexbuf);
	CHECK_STR(hexbuf, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a");
	hw_mlkem768_sha3_512((const uint8_t *)"", 0, d64);
	hex(d64, 64, hexbuf);
	CHECK_STR(hexbuf, "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a6"
	                  "15b2123af1f5f94c11e3e9402c3ac558f500199d95b6d3e301758586281dcd26");

	// Deterministic round-trip + AVX2 vs portable C11 bit-exact match.
	uint8_t d[32], z[32], m[32];
	for (int i = 0; i < 32; i++) {
		d[i] = (uint8_t)(i + 1);
		z[i] = (uint8_t)(i + 0x41);
		m[i] = (uint8_t)(i + 0x81);
	}
	uint8_t ek[HW_MLKEM768_EK_LEN], dk[HW_MLKEM768_DK_LEN], ct[HW_MLKEM768_CT_LEN];
	uint8_t ek_p[HW_MLKEM768_EK_LEN], dk_p[HW_MLKEM768_DK_LEN], ct_p[HW_MLKEM768_CT_LEN];
	uint8_t ss_e[32], ss_ep[32], ss_d[32], ss_dp[32];

	hw_mlkem768_force_portable(0);
	hw_mlkem768_keygen_derand(ek, dk, d, z);
	CHECK_EQ(hw_mlkem768_encaps_derand(ct, ss_e, ek, m), 0);
	CHECK_EQ(hw_mlkem768_decaps(ss_d, ct, dk), 0);
	CHECK(memcmp(ss_e, ss_d, 32) == 0, "ML-KEM-768 round-trip mismatch");

	hw_mlkem768_force_portable(1);
	hw_mlkem768_keygen_derand(ek_p, dk_p, d, z);
	CHECK_EQ(hw_mlkem768_encaps_derand(ct_p, ss_ep, ek_p, m), 0);
	CHECK_EQ(hw_mlkem768_decaps(ss_dp, ct, dk), 0);
	hw_mlkem768_force_portable(0);

	CHECK(memcmp(ek, ek_p, sizeof ek) == 0, "AVX2 vs portable ek mismatch");
	CHECK(memcmp(dk, dk_p, sizeof dk) == 0, "AVX2 vs portable dk mismatch");
	CHECK(memcmp(ct, ct_p, sizeof ct) == 0, "AVX2 vs portable ct mismatch");
	CHECK(memcmp(ss_e, ss_ep, 32) == 0, "AVX2 vs portable encaps ss mismatch");
	CHECK(memcmp(ss_d, ss_dp, 32) == 0, "AVX2 vs portable decaps ss mismatch");

	// Randomized keygen/encaps/decaps round-trip.
	uint8_t rek[HW_MLKEM768_EK_LEN], rdk[HW_MLKEM768_DK_LEN], rct[HW_MLKEM768_CT_LEN], rss1[32], rss2[32];
	CHECK_EQ(hw_mlkem768_keygen(rek, rdk), 0);
	CHECK_EQ(hw_mlkem768_encaps(rct, rss1, rek), 0);
	CHECK_EQ(hw_mlkem768_decaps(rss2, rct, rdk), 0);
	CHECK(memcmp(rss1, rss2, 32) == 0, "randomized ML-KEM-768 round-trip mismatch");

	// Encapsulation key modulus check (coeff >= 3329 rejected).
	ek_p[0] = 0xff;
	ek_p[1] = 0x0f;
	CHECK_EQ(hw_mlkem768_encaps_derand(ct_p, ss_ep, ek_p, m), -1);

	// Decapsulation key H(ek) check (tampered hash rejected).
	dk_p[2336] ^= 1;
	CHECK_EQ(hw_mlkem768_decaps(ss_dp, ct, dk_p), -1);

	// Implicit rejection on tampered ciphertext: returns 0 with deterministic different key.
	ct[0] ^= 0x01;
	uint8_t rej1[32], rej2[32];
	CHECK_EQ(hw_mlkem768_decaps(rej1, ct, dk), 0);
	CHECK_EQ(hw_mlkem768_decaps(rej2, ct, dk), 0);
	CHECK(memcmp(rej1, rej2, 32) == 0, "implicit reject not deterministic");
	CHECK(memcmp(rej1, ss_e, 32) != 0, "implicit reject returned real ss");
}

int main(void) {
	RUN(test_sha1_vectors);
	RUN(test_base64);
	RUN(test_ws_accept_key);
	RUN(test_mlkem768);
	return 0;
}
