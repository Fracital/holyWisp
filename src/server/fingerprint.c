/*
 * server/fingerprint.h implementation: inbound TLS (JA3/JA4) and HTTP (JA4H) client
 * fingerprinting, server-side bot-likelihood scoring aligned with estrogen's detect.ts taxonomy,
 * and outbound Chrome-mimic HTTP/1.1 header serialization.
 */
#include "fingerprint.h"

#include "holywisp/hw.h"
#include "holywisp/sha256.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- Small helpers ---------------------------------------------------------------------------

static const char HEX_LOWER[] = "0123456789abcdef";

static inline unsigned char ascii_lower(unsigned char ch) {
	return (ch >= 'A' && ch <= 'Z') ? (unsigned char)(ch + ('a' - 'A')) : ch;
}

static inline int ascii_is_alnum(unsigned char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
}

static void hex_encode_lower(const uint8_t *src, size_t n, char *out) {
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = HEX_LOWER[src[i] >> 4];
		out[i * 2 + 1] = HEX_LOWER[src[i] & 0x0f];
	}
	out[n * 2] = '\0';
}

static void sha256_hex_full(const void *data, size_t len, char out[HW_FP_SHA256_HEX]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	hex_encode_lower(digest, HW_SHA256_LEN, out);
}

static void sha256_hex_12(const void *data, size_t len, char out[13]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	hex_encode_lower(digest, 6, out);
}

static inline uint16_t read_u16_be(const uint8_t *p) {
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t read_u24_be(const uint8_t *p) {
	return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

// RFC 8701 GREASE values: 0x?a?a where both nibbles match (0x0a0a, 0x1a1a, ..., 0xfafa).
static inline int is_grease_u16(uint16_t v) {
	return (v & 0x0f0fu) == 0x0a0au && ((v >> 8) == (v & 0x00ffu));
}

// Insertion sort is branch-predictable and beats libc qsort for <= 64 uint16_t values.
static void sort_u16(uint16_t *arr, size_t n) {
	for (size_t i = 1; i < n; i++) {
		uint16_t key = arr[i];
		size_t j = i;
		while (j > 0 && arr[j - 1] > key) {
			arr[j] = arr[j - 1];
			j--;
		}
		arr[j] = key;
	}
}

static inline uint64_t has_zero_byte_u64(uint64_t w) {
	return (w - 0x0101010101010101ull) & ~w & 0x8080808080808080ull;
}

static int contains_crlf_or_nul(const char *s, size_t len) {
	size_t i = 0;
	while (i + 8u <= len) {
		uint64_t w;
		memcpy(&w, s + i, 8u);
		if (has_zero_byte_u64(w) || has_zero_byte_u64(w ^ 0x0d0d0d0d0d0d0d0dull) ||
		    has_zero_byte_u64(w ^ 0x0a0a0a0a0a0a0a0aull)) {
			return 1;
		}
		i += 8u;
	}
	for (; i < len; i++) {
		if (s[i] == '\r' || s[i] == '\n' || s[i] == '\0') return 1;
	}
	return 0;
}

static inline int mem_contains(const char *hay, size_t hlen, const char *needle, size_t nlen) {
	if (nlen == 0) return 1;
	if (nlen > hlen) return 0;
	const char *p = hay;
	size_t rem = hlen - nlen + 1u;
	int first = (unsigned char)needle[0];
	while (rem > 0) {
		const char *hit = memchr(p, first, rem);
		if (!hit) return 0;
		if (nlen == 1u || memcmp(hit + 1, needle + 1, nlen - 1u) == 0) return 1;
		size_t adv = (size_t)(hit - p) + 1u;
		p += adv;
		rem -= adv;
	}
	return 0;
}

static inline int buf_append_bytes(char *buf, size_t cap, size_t *pos, const void *data, size_t n) {
	if (*pos >= cap || n >= cap - *pos) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	if (n > 0) memcpy(buf + *pos, data, n);
	*pos += n;
	buf[*pos] = '\0';
	return 0;
}

static inline int buf_append_char(char *buf, size_t cap, size_t *pos, char ch) {
	if (*pos + 1u >= cap) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	buf[(*pos)++] = ch;
	buf[*pos] = '\0';
	return 0;
}

static inline int buf_append_u16_dec(char *buf, size_t cap, size_t *pos, unsigned v) {
	char tmp[8];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v > 0);
	if (*pos + n >= cap) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	char *dst = buf + *pos;
	for (size_t i = 0; i < n; i++) dst[i] = tmp[n - 1u - i];
	*pos += n;
	buf[*pos] = '\0';
	return 0;
}

static inline int buf_append_u16_hex4(char *buf, size_t cap, size_t *pos, uint16_t v) {
	if (*pos + 4u >= cap) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	char *dst = buf + *pos;
	dst[0] = HEX_LOWER[(v >> 12) & 0x0fu];
	dst[1] = HEX_LOWER[(v >> 8) & 0x0fu];
	dst[2] = HEX_LOWER[(v >> 4) & 0x0fu];
	dst[3] = HEX_LOWER[v & 0x0fu];
	*pos += 4u;
	buf[*pos] = '\0';
	return 0;
}

static inline void write_u2_dec(char out[2], unsigned v) {
	if (v > 99u) v = 99u;
	out[0] = (char)('0' + (v / 10u));
	out[1] = (char)('0' + (v % 10u));
}

// ---- TLS ClientHello (JA3 / JA4) -------------------------------------------------------------

static inline void tls_ver_tag(uint16_t ver, char out[2]) {
	switch (ver) {
	case 0x0304:
		out[0] = '1';
		out[1] = '3';
		break;
	case 0x0303:
		out[0] = '1';
		out[1] = '2';
		break;
	case 0x0302:
		out[0] = '1';
		out[1] = '1';
		break;
	case 0x0301:
		out[0] = '1';
		out[1] = '0';
		break;
	case 0x0300:
		out[0] = 's';
		out[1] = '3';
		break;
	default:
		out[0] = '0';
		out[1] = '0';
		break;
	}
}

static void tls_alpn_tag(const hw_fp_tls *t, char out[2]) {
	if (t->alpn_count == 0 || !t->alpn[0][0]) {
		out[0] = '0';
		out[1] = '0';
		return;
	}
	const char *p = t->alpn[0];
	size_t n = strlen(p);
	out[0] = ascii_is_alnum((unsigned char)p[0]) ? p[0] : '0';
	out[1] = ascii_is_alnum((unsigned char)p[n - 1u]) ? p[n - 1u] : '0';
}

static void tls_compute_hashes(hw_fp_tls *out) {
	// 1. JA3 canonical string: TLSVersion,Ciphers,Extensions,EllipticCurves,ECPointFormats
	//    (wire order preserved, GREASE excluded).
	size_t pos = 0;
	out->ja3_raw[0] = '\0';
	(void)buf_append_u16_dec(out->ja3_raw, sizeof(out->ja3_raw), &pos, out->legacy_version);
	(void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, ',');
	for (size_t i = 0; i < out->cipher_count; i++) {
		if (i > 0) (void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, '-');
		(void)buf_append_u16_dec(out->ja3_raw, sizeof(out->ja3_raw), &pos, out->ciphers[i]);
	}
	(void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, ',');
	for (size_t i = 0; i < out->extension_count; i++) {
		if (i > 0) (void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, '-');
		(void)buf_append_u16_dec(out->ja3_raw, sizeof(out->ja3_raw), &pos, out->extensions[i]);
	}
	(void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, ',');
	for (size_t i = 0; i < out->group_count; i++) {
		if (i > 0) (void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, '-');
		(void)buf_append_u16_dec(out->ja3_raw, sizeof(out->ja3_raw), &pos, out->groups[i]);
	}
	(void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, ',');
	for (size_t i = 0; i < out->ec_point_format_count; i++) {
		if (i > 0) (void)buf_append_char(out->ja3_raw, sizeof(out->ja3_raw), &pos, '-');
		(void)buf_append_u16_dec(out->ja3_raw, sizeof(out->ja3_raw), &pos, out->ec_point_formats[i]);
	}
	sha256_hex_full(out->ja3_raw, pos, out->ja3_sha256);

	// 2. JA4-style TLS fingerprint:
	//    <proto><ver><sni><cc><ec><alpn>_<sha256_12(sorted_ciphers)>_<sha256_12(sorted_exts_no_sni_alpn + "_" +
	//    sigalgs)>
	uint16_t sorted_ciphers[HW_FP_MAX_CIPHERS];
	char cbuf[HW_FP_MAX_CIPHERS * 5 + 1];
	size_t cpos = 0;
	if (out->cipher_count > 0) {
		memcpy(sorted_ciphers, out->ciphers, out->cipher_count * sizeof(uint16_t));
		sort_u16(sorted_ciphers, out->cipher_count);
		for (size_t i = 0; i < out->cipher_count; i++) {
			if (i > 0) cbuf[cpos++] = ',';
			cbuf[cpos++] = HEX_LOWER[(sorted_ciphers[i] >> 12) & 0x0fu];
			cbuf[cpos++] = HEX_LOWER[(sorted_ciphers[i] >> 8) & 0x0fu];
			cbuf[cpos++] = HEX_LOWER[(sorted_ciphers[i] >> 4) & 0x0fu];
			cbuf[cpos++] = HEX_LOWER[sorted_ciphers[i] & 0x0fu];
		}
	}
	char c_hash[13];
	if (cpos > 0) {
		sha256_hex_12(cbuf, cpos, c_hash);
	} else {
		memcpy(c_hash, "000000000000", 13);
	}

	uint16_t sorted_exts[HW_FP_MAX_EXTS];
	size_t filt_ext_count = 0;
	for (size_t i = 0; i < out->extension_count; i++) {
		uint16_t ext = out->extensions[i];
		if (ext == 0x0000u || ext == 0x0010u) continue; // JA4 excludes SNI (0x0000) and ALPN (0x0010)
		sorted_exts[filt_ext_count++] = ext;
	}
	char ebuf[(HW_FP_MAX_EXTS + HW_FP_MAX_SIGALGS) * 5 + 4];
	size_t epos = 0;
	if (filt_ext_count > 0) {
		sort_u16(sorted_exts, filt_ext_count);
		for (size_t i = 0; i < filt_ext_count; i++) {
			if (i > 0) ebuf[epos++] = ',';
			ebuf[epos++] = HEX_LOWER[(sorted_exts[i] >> 12) & 0x0fu];
			ebuf[epos++] = HEX_LOWER[(sorted_exts[i] >> 8) & 0x0fu];
			ebuf[epos++] = HEX_LOWER[(sorted_exts[i] >> 4) & 0x0fu];
			ebuf[epos++] = HEX_LOWER[sorted_exts[i] & 0x0fu];
		}
	}
	if (out->sig_alg_count > 0) {
		ebuf[epos++] = '_';
		for (size_t i = 0; i < out->sig_alg_count; i++) {
			if (i > 0) ebuf[epos++] = ',';
			(void)buf_append_u16_hex4(ebuf, sizeof(ebuf), &epos, out->sig_algs[i]);
		}
	}
	char e_hash[13];
	if (epos > 0) {
		sha256_hex_12(ebuf, epos, e_hash);
	} else {
		memcpy(e_hash, "000000000000", 13);
	}

	char *j = out->ja4_tls;
	j[0] = out->is_quic ? 'q' : 't';
	tls_ver_tag(out->max_version, j + 1);
	j[3] = out->has_sni ? 'd' : 'i';
	write_u2_dec(j + 4, (unsigned)out->cipher_count);
	write_u2_dec(j + 6, (unsigned)out->extension_count);
	tls_alpn_tag(out, j + 8);
	j[10] = '_';
	memcpy(j + 11, c_hash, 12);
	j[23] = '_';
	memcpy(j + 24, e_hash, 12);
	j[36] = '\0';
}

static void parse_sni_ext(const uint8_t *p, size_t len, hw_fp_tls *out) {
	if (len < 2u) return;
	uint16_t list_len = read_u16_be(p);
	if (2u + list_len > len) return;
	size_t pos = 2u;
	size_t end = 2u + list_len;
	while (pos + 3u <= end) {
		uint8_t name_type = p[pos];
		uint16_t name_len = read_u16_be(p + pos + 1u);
		pos += 3u;
		if (pos + name_len > end) return;
		if (name_type == 0x00u && name_len > 0) {
			size_t n = name_len;
			while (n > 0 && p[pos + n - 1u] == '.') n--;
			if (n > 0 && n < sizeof(out->sni)) {
				int ok = 1;
				for (size_t i = 0; i < n; i++) {
					unsigned char ch = p[pos + i];
					if (ch <= 0x20 || ch >= 0x7f) {
						ok = 0;
						break;
					}
					out->sni[i] = (char)ascii_lower(ch);
				}
				if (ok) {
					out->sni[n] = '\0';
					out->has_sni = 1;
				}
			}
			return;
		}
		pos += name_len;
	}
}

static void parse_alpn_ext(const uint8_t *p, size_t len, hw_fp_tls *out) {
	if (len < 2u) return;
	uint16_t list_len = read_u16_be(p);
	if (2u + list_len > len) return;
	size_t pos = 2u;
	size_t end = 2u + list_len;
	while (pos < end) {
		uint8_t plen = p[pos++];
		if (plen == 0 || pos + plen > end) break;
		if (out->alpn_count < HW_FP_MAX_ALPN) {
			size_t copy = plen < HW_FP_ALPN_NAME - 1u ? plen : HW_FP_ALPN_NAME - 1u;
			memcpy(out->alpn[out->alpn_count], p + pos, copy);
			out->alpn[out->alpn_count][copy] = '\0';
			out->alpn_count++;
			out->has_alpn = 1;
		}
		pos += plen;
	}
}

int hw_fp_tls_parse(const uint8_t *buf, size_t len, hw_fp_tls *out) {
	if (!buf || !out) return -1;
	memset(out, 0, sizeof(*out));
	if (len == 0) return 0;

	size_t hs_off = 0;
	size_t hs_limit = 0;
	if (buf[0] == 0x16u) {
		// Standard TLS Record layer: 0x16, version(2), length(2), followed by Handshake.
		if (len < 5u) return 0;
		if (buf[1] != 0x03u || buf[2] > 0x04u) return -1;
		uint16_t rec_len = read_u16_be(buf + 3u);
		if (rec_len < 4u || rec_len > 16384u) return -1;
		if (len < 5u + rec_len) return 0;
		hs_off = 5u;
		hs_limit = 5u + rec_len;
		out->is_quic = 0;
	} else if (buf[0] == 0x01u) {
		// Raw Handshake message (e.g. QUIC CRYPTO frame in src/quic/tls13.c).
		if (len < 4u) return 0;
		hs_off = 0;
		hs_limit = len;
		out->is_quic = 1;
	} else {
		return -1;
	}

	if (hs_off + 4u > hs_limit) return -1;
	if (buf[hs_off] != 0x01u) return -1; // not ClientHello
	uint32_t hs_len = read_u24_be(buf + hs_off + 1u);
	if (hs_off + 4u + hs_len > len) return 0;
	if (hs_off + 4u + hs_len > hs_limit) return -1;

	size_t pos = hs_off + 4u;
	size_t hs_end = pos + hs_len;

	// client_version (2) + random (32)
	if (pos + 34u > hs_end) return -1;
	out->legacy_version = read_u16_be(buf + pos);
	out->max_version = out->legacy_version;
	pos += 34u;

	// session_id
	if (pos + 1u > hs_end) return -1;
	uint8_t sid_len = buf[pos++];
	if (sid_len > 32u || pos + sid_len > hs_end) return -1;
	pos += sid_len;

	// cipher_suites
	if (pos + 2u > hs_end) return -1;
	uint16_t cs_len = read_u16_be(buf + pos);
	pos += 2u;
	if (cs_len < 2u || (cs_len & 1u) != 0 || pos + cs_len > hs_end) return -1;
	for (size_t i = 0; i < cs_len; i += 2u) {
		uint16_t cs = read_u16_be(buf + pos + i);
		if (is_grease_u16(cs)) {
			out->grease_count++;
		} else if (out->cipher_count < HW_FP_MAX_CIPHERS) {
			out->ciphers[out->cipher_count++] = cs;
		}
	}
	pos += cs_len;

	// compression_methods
	if (pos + 1u > hs_end) return -1;
	uint8_t comp_len = buf[pos++];
	if (comp_len < 1u || pos + comp_len > hs_end) return -1;
	pos += comp_len;

	// extensions (optional)
	if (pos < hs_end) {
		if (pos + 2u > hs_end) return -1;
		uint16_t ext_total = read_u16_be(buf + pos);
		pos += 2u;
		if (pos + ext_total > hs_end) return -1;
		size_t ext_end = pos + ext_total;

		while (pos < ext_end) {
			if (pos + 4u > ext_end) return -1;
			uint16_t ext_type = read_u16_be(buf + pos);
			uint16_t ext_len = read_u16_be(buf + pos + 2u);
			pos += 4u;
			if (pos + ext_len > ext_end) return -1;

			if (is_grease_u16(ext_type)) {
				out->grease_count++;
			} else {
				if (out->extension_count < HW_FP_MAX_EXTS) {
					out->extensions[out->extension_count++] = ext_type;
				}
				const uint8_t *eb = buf + pos;
				switch (ext_type) {
				case 0x0000u: // server_name
					parse_sni_ext(eb, ext_len, out);
					break;
				case 0x000au: // supported_groups
					if (ext_len >= 2u) {
						uint16_t glen = read_u16_be(eb);
						if ((glen & 1u) == 0 && 2u + glen <= ext_len) {
							for (size_t i = 0; i < glen; i += 2u) {
								uint16_t g = read_u16_be(eb + 2u + i);
								if (is_grease_u16(g)) {
									out->grease_count++;
								} else if (out->group_count < HW_FP_MAX_GROUPS) {
									out->groups[out->group_count++] = g;
								}
							}
						}
					}
					break;
				case 0x000bu: // ec_point_formats
					if (ext_len >= 1u) {
						uint8_t flen = eb[0];
						if (1u + flen <= ext_len) {
							for (size_t i = 0; i < flen && out->ec_point_format_count < HW_FP_MAX_EC_FMTS; i++) {
								out->ec_point_formats[out->ec_point_format_count++] = eb[1u + i];
							}
						}
					}
					break;
				case 0x000du: // signature_algorithms
					if (ext_len >= 2u) {
						uint16_t slen = read_u16_be(eb);
						if ((slen & 1u) == 0 && 2u + slen <= ext_len) {
							for (size_t i = 0; i < slen && out->sig_alg_count < HW_FP_MAX_SIGALGS; i += 2u) {
								out->sig_algs[out->sig_alg_count++] = read_u16_be(eb + 2u + i);
							}
						}
					}
					break;
				case 0x0010u: // ALPN
					parse_alpn_ext(eb, ext_len, out);
					break;
				case 0x002bu: // supported_versions
					if (ext_len >= 3u) {
						uint8_t vlen = eb[0];
						if ((vlen & 1u) == 0 && 1u + vlen <= ext_len) {
							uint16_t best = 0;
							for (size_t i = 0; i < vlen; i += 2u) {
								uint16_t v = read_u16_be(eb + 1u + i);
								if (is_grease_u16(v)) {
									out->grease_count++;
								} else if (v > best) {
									best = v;
								}
							}
							if (best > 0) out->max_version = best;
						}
					}
					break;
				default:
					break;
				}
			}
			pos += ext_len;
		}
	}

	out->present = 1;
	out->from_raw_hello = 1;
	tls_compute_hashes(out);
	return 1;
}

int hw_fp_tls_from_meta(const char *sni, const char *alpn, uint16_t tls_version, hw_fp_tls *out) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	out->present = 1;
	out->from_raw_hello = 0;
	out->legacy_version = tls_version ? tls_version : 0x0303u;
	out->max_version = out->legacy_version;
	if (sni && *sni) {
		size_t n = strlen(sni);
		if (n >= sizeof(out->sni)) n = sizeof(out->sni) - 1u;
		for (size_t i = 0; i < n; i++) out->sni[i] = (char)ascii_lower((unsigned char)sni[i]);
		out->sni[n] = '\0';
		out->has_sni = 1;
	}
	if (alpn && *alpn) {
		size_t n = strlen(alpn);
		if (n >= sizeof(out->alpn[0])) n = sizeof(out->alpn[0]) - 1u;
		memcpy(out->alpn[0], alpn, n);
		out->alpn[0][n] = '\0';
		out->alpn_count = 1;
		out->has_alpn = 1;
	}
	tls_compute_hashes(out);
	return 0;
}

// ---- HTTP header-order extractor & JA4H-style fingerprint ------------------------------------

static const char *transport_tag(hw_fp_transport tr) {
	switch (tr) {
	case HW_FP_TRANSPORT_HTTP1:
		return "h1";
	case HW_FP_TRANSPORT_TLS_HTTP1:
		return "t1";
	case HW_FP_TRANSPORT_TLS_HTTP2:
		return "t2";
	case HW_FP_TRANSPORT_QUIC_H3:
		return "q3";
	default:
		return "xx";
	}
}

static void extract_accept_lang_tag(const char *val, char out[16]) {
	size_t n = 0;
	for (size_t i = 0; val[i] && val[i] != ',' && val[i] != ';' && n < 4u; i++) {
		unsigned char ch = (unsigned char)val[i];
		if (ascii_is_alnum(ch)) out[n++] = (char)ascii_lower(ch);
	}
	while (n < 4u) out[n++] = '0';
	out[4] = '\0';
}

static void parse_cookie_names(const char *val, hw_fp_http *out) {
	const char *p = val;
	while (*p && out->cookie_count < HW_FP_MAX_COOKIES) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != '=' && *p != ';') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t n = (size_t)(end - start);
		if (n > 0) {
			if (n >= HW_FP_COOKIE_MAX) n = HW_FP_COOKIE_MAX - 1u;
			memcpy(out->cookie_names[out->cookie_count], start, n);
			out->cookie_names[out->cookie_count][n] = '\0';
			out->cookie_count++;
		}
		while (*p && *p != ';') p++;
	}
}

static const uint8_t *find_crlf(const uint8_t *p, const uint8_t *end) {
	while (p + 1u < end) {
		const uint8_t *cr = memchr(p, '\r', (size_t)(end - p - 1u));
		if (!cr) return NULL;
		if (cr[1] == '\n') return cr;
		p = cr + 1u;
	}
	return NULL;
}

int hw_fp_http_parse(const uint8_t *raw, size_t len, hw_fp_transport transport, hw_fp_http *out) {
	if (!raw || len == 0 || !out) return -1;

	// Avoid zeroing the ~27 KiB headers[] and cookie_names[] arrays; initialize all scalar fields.
	out->present = 0;
	out->transport = transport;
	out->method[0] = '\0';
	out->version[0] = '\0';
	out->header_count = 0;
	out->cookie_count = 0;
	out->user_agent[0] = '\0';
	memcpy(out->accept_lang, "0000", 5);
	out->has_host = 0;
	out->has_accept = 0;
	out->has_accept_encoding = 0;
	out->has_accept_language = 0;
	out->has_sec_fetch_site = 0;
	out->has_sec_fetch_mode = 0;
	out->has_sec_ch_ua = 0;
	out->has_sec_ch_ua_mobile = 0;
	out->has_sec_ch_ua_platform = 0;
	out->has_upgrade_insecure = 0;
	out->has_referer = 0;
	out->has_cookie = 0;
	out->host_index = -1;
	out->user_agent_index = -1;
	out->accept_index = -1;
	out->header_order_hash[0] = '\0';
	out->ja4h[0] = '\0';

	const uint8_t *buf_end = raw + len;
	const uint8_t *req_eol = find_crlf(raw, buf_end);
	if (!req_eol || req_eol == raw) return -1;
	size_t line_end = (size_t)(req_eol - raw);

	// Parse request line: METHOD SP target SP VERSION
	const uint8_t *sp1p = memchr(raw, ' ', line_end);
	if (!sp1p || sp1p == raw) return -1;
	size_t sp1 = (size_t)(sp1p - raw);
	if (sp1 >= sizeof(out->method) || sp1 >= line_end) return -1;
	memcpy(out->method, raw, sp1);
	out->method[sp1] = '\0';

	size_t sp2 = line_end;
	while (sp2 > sp1 + 1u && raw[sp2 - 1u] != ' ') sp2--;
	if (sp2 <= sp1 + 1u || sp2 >= line_end) return -1;
	size_t vlen = line_end - sp2;
	if (vlen == 0 || vlen >= sizeof(out->version)) return -1;
	memcpy(out->version, raw + sp2, vlen);
	out->version[vlen] = '\0';

	hw_sha256_ctx ord_ctx;
	hw_sha256_ctx ja4_hdr_ctx;
	hw_sha256_init(&ord_ctx);
	hw_sha256_init(&ja4_hdr_ctx);
	size_t ja4_hdr_count = 0;

	const uint8_t *p = req_eol + 2u;
	int saw_end = 0;
	while (p + 1u < buf_end) {
		if (p[0] == '\r' && p[1] == '\n') {
			saw_end = 1;
			break;
		}
		const uint8_t *eol = find_crlf(p, buf_end);
		if (!eol) return -1;

		const uint8_t *colon = memchr(p, ':', (size_t)(eol - p));
		if (!colon || colon == p) return -1;

		size_t nlen = (size_t)(colon - p);
		const uint8_t *vstart = colon + 1u;
		while (vstart < eol && (*vstart == ' ' || *vstart == '\t')) vstart++;
		const uint8_t *vend = eol;
		while (vend > vstart && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
		size_t val_len = (size_t)(vend - vstart);

		if (out->header_count < HW_FP_MAX_HEADERS) {
			hw_fp_hdr *h = &out->headers[out->header_count];
			size_t cn = nlen < sizeof(h->name) - 1u ? nlen : sizeof(h->name) - 1u;
			for (size_t i = 0; i < cn; i++) {
				unsigned char ch = p[i];
				h->name[i] = (char)ch;
				h->name_lower[i] = (char)ascii_lower(ch);
			}
			h->name[cn] = '\0';
			h->name_lower[cn] = '\0';

			size_t cv = val_len < sizeof(h->value) - 1u ? val_len : sizeof(h->value) - 1u;
			if (cv > 0) memcpy(h->value, vstart, cv);
			h->value[cv] = '\0';

			int idx = (int)out->header_count;
			int skip_ja4h = 0;
			const char *nl = h->name_lower;
			switch (cn) {
			case 4:
				if (memcmp(nl, "host", 4) == 0) {
					out->has_host = 1;
					if (out->host_index < 0) out->host_index = idx;
				}
				break;
			case 6:
				if (nl[0] == 'a' && memcmp(nl, "accept", 6) == 0) {
					out->has_accept = 1;
					if (out->accept_index < 0) out->accept_index = idx;
				} else if (nl[0] == 'c' && memcmp(nl, "cookie", 6) == 0) {
					out->has_cookie = 1;
					skip_ja4h = 1;
					parse_cookie_names(h->value, out);
				}
				break;
			case 7:
				if (memcmp(nl, "referer", 7) == 0) {
					out->has_referer = 1;
					skip_ja4h = 1;
				}
				break;
			case 9:
				if (memcmp(nl, "sec-ch-ua", 9) == 0) out->has_sec_ch_ua = 1;
				break;
			case 10:
				if (memcmp(nl, "user-agent", 10) == 0) {
					if (out->user_agent_index < 0) {
						out->user_agent_index = idx;
						memcpy(out->user_agent, h->value, cv + 1u);
					}
				}
				break;
			case 14:
				if (nl[10] == 's' && memcmp(nl, "sec-fetch-site", 14) == 0) {
					out->has_sec_fetch_site = 1;
				} else if (nl[10] == 'm' && memcmp(nl, "sec-fetch-mode", 14) == 0) {
					out->has_sec_fetch_mode = 1;
				}
				break;
			case 15:
				if (nl[7] == 'e' && memcmp(nl, "accept-encoding", 15) == 0) {
					out->has_accept_encoding = 1;
				} else if (nl[7] == 'l' && memcmp(nl, "accept-language", 15) == 0) {
					out->has_accept_language = 1;
					extract_accept_lang_tag(h->value, out->accept_lang);
				}
				break;
			case 16:
				if (memcmp(nl, "sec-ch-ua-mobile", 16) == 0) out->has_sec_ch_ua_mobile = 1;
				break;
			case 18:
				if (memcmp(nl, "sec-ch-ua-platform", 18) == 0) out->has_sec_ch_ua_platform = 1;
				break;
			case 25:
				if (memcmp(nl, "upgrade-insecure-requests", 25) == 0) out->has_upgrade_insecure = 1;
				break;
			default:
				break;
			}

			// Feed both hashes inline to avoid a second pass over headers[].
			if (idx > 0) hw_sha256_update(&ord_ctx, ",", 1);
			hw_sha256_update(&ord_ctx, h->name, cn);
			if (!skip_ja4h) {
				if (ja4_hdr_count > 0) hw_sha256_update(&ja4_hdr_ctx, ",", 1);
				hw_sha256_update(&ja4_hdr_ctx, nl, cn);
				ja4_hdr_count++;
			}
			out->header_count++;
		}
		p = eol + 2u;
	}
	if (!saw_end) return -1;

	uint8_t ord_dig[HW_SHA256_LEN];
	hw_sha256_final(&ord_ctx, ord_dig);
	hex_encode_lower(ord_dig, HW_SHA256_LEN, out->header_order_hash);

	char h_hash[13];
	if (ja4_hdr_count > 0) {
		uint8_t hdig[HW_SHA256_LEN];
		hw_sha256_final(&ja4_hdr_ctx, hdig);
		hex_encode_lower(hdig, 6, h_hash);
	} else {
		memcpy(h_hash, "000000000000", 13);
	}

	char ck_hash[13];
	if (out->cookie_count > 0) {
		hw_sha256_ctx ck_ctx;
		hw_sha256_init(&ck_ctx);
		for (size_t i = 0; i < out->cookie_count; i++) {
			if (i > 0) hw_sha256_update(&ck_ctx, ",", 1);
			hw_sha256_update(&ck_ctx, out->cookie_names[i], strlen(out->cookie_names[i]));
		}
		uint8_t cdig[HW_SHA256_LEN];
		hw_sha256_final(&ck_ctx, cdig);
		hex_encode_lower(cdig, 6, ck_hash);
	} else {
		memcpy(ck_hash, "000000000000", 13);
	}

	char m0 = (char)ascii_lower((unsigned char)out->method[0]);
	char m1 = out->method[1] ? (char)ascii_lower((unsigned char)out->method[1]) : '0';
	const char *vtag = "11";
	if (vlen == 8u && memcmp(out->version, "HTTP/1.0", 8) == 0) {
		vtag = "10";
	} else if ((vlen == 6u && memcmp(out->version, "HTTP/2", 6) == 0) ||
	           (vlen == 8u && memcmp(out->version, "HTTP/2.0", 8) == 0)) {
		vtag = "20";
	} else if ((vlen == 6u && memcmp(out->version, "HTTP/3", 6) == 0) ||
	           (vlen == 8u && memcmp(out->version, "HTTP/3.0", 8) == 0)) {
		vtag = "30";
	}
	char *j = out->ja4h;
	j[0] = m0;
	j[1] = m1;
	j[2] = vtag[0];
	j[3] = vtag[1];
	j[4] = out->has_cookie ? 'c' : 'n';
	j[5] = out->has_referer ? 'r' : 'n';
	write_u2_dec(j + 6, (unsigned)ja4_hdr_count);
	memcpy(j + 8, out->accept_lang, 4);
	j[12] = '_';
	memcpy(j + 13, h_hash, 12);
	j[25] = '_';
	memcpy(j + 26, ck_hash, 12);
	j[38] = '_';
	const char *tr = transport_tag(transport);
	j[39] = tr[0];
	j[40] = tr[1];
	j[41] = '\0';

	out->present = 1;
	return 0;
}

int hw_fp_client_finalize(hw_fp_client *fp) {
	if (!fp || (!fp->tls.present && !fp->http.present)) return -1;
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	if (fp->tls.present) {
		hw_sha256_update(&ctx, "tls:", 4);
		hw_sha256_update(&ctx, fp->tls.ja4_tls, strlen(fp->tls.ja4_tls));
		hw_sha256_update(&ctx, "|", 1);
		hw_sha256_update(&ctx, fp->tls.ja3_sha256, strlen(fp->tls.ja3_sha256));
		hw_sha256_update(&ctx, "\n", 1);
	}
	if (fp->http.present) {
		hw_sha256_update(&ctx, "http:", 5);
		hw_sha256_update(&ctx, fp->http.ja4h, strlen(fp->http.ja4h));
		hw_sha256_update(&ctx, "|", 1);
		hw_sha256_update(&ctx, fp->http.header_order_hash, strlen(fp->http.header_order_hash));
		hw_sha256_update(&ctx, "\n", 1);
	}
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_final(&ctx, digest);
	hex_encode_lower(digest, HW_SHA256_LEN, fp->combined_hash);
	return 0;
}

// ---- Server-side bot scoring -----------------------------------------------------------------

// Single-pass scan over ASCII-lowercased UA for all 20 BOT_UA_TOKENS and 6 mobile browser tokens.
static void scan_ua_lower(const char *ua_lower, size_t ua_len, int *bot_hit_out, int *mobile_hit_out) {
	int bot_hit = 0;
	int mobile_hit = 0;
	for (size_t i = 0; i < ua_len; i++) {
		const char *p = ua_lower + i;
		size_t rem = ua_len - i;
		if (rem < 5u) break;
		switch ((unsigned char)*p) {
		case 'a':
			if (!bot_hit && ((rem >= 6u && memcmp(p, "axios/", 6) == 0) ||
			                 (rem >= 7u && memcmp(p, "aiohttp", 7) == 0))) {
				bot_hit = 1;
			}
			if (!mobile_hit && rem >= 7u && memcmp(p, "android", 7) == 0) mobile_hit = 1;
			break;
		case 'c':
			if (!bot_hit && memcmp(p, "curl/", 5) == 0) bot_hit = 1;
			if (!mobile_hit && memcmp(p, "crios", 5) == 0) mobile_hit = 1;
			break;
		case 'e':
			if (!mobile_hit && rem >= 6u && memcmp(p, "edgios", 6) == 0) mobile_hit = 1;
			break;
		case 'f':
			if (!mobile_hit && memcmp(p, "fxios", 5) == 0) mobile_hit = 1;
			break;
		case 'g':
			if (!bot_hit && rem >= 14u && memcmp(p, "go-http-client", 14) == 0) bot_hit = 1;
			break;
		case 'h':
			if (!bot_hit && ((rem >= 10u && memcmp(p, "httpclient", 10) == 0) ||
			                 (rem >= 14u && memcmp(p, "headlesschrome", 14) == 0))) {
				bot_hit = 1;
			}
			break;
		case 'j':
			if (!bot_hit && memcmp(p, "java/", 5) == 0) bot_hit = 1;
			break;
		case 'l':
			if (!bot_hit && rem >= 11u && memcmp(p, "libwww-perl", 11) == 0) bot_hit = 1;
			break;
		case 'm':
			if (!mobile_hit && rem >= 6u && memcmp(p, "mobile", 6) == 0) mobile_hit = 1;
			break;
		case 'n':
			if (!bot_hit && rem >= 10u && memcmp(p, "node-fetch", 10) == 0) bot_hit = 1;
			break;
		case 'o':
			if (!bot_hit && rem >= 7u && memcmp(p, "okhttp/", 7) == 0) bot_hit = 1;
			if (!mobile_hit && memcmp(p, "opios", 5) == 0) mobile_hit = 1;
			break;
		case 'p':
			if (!bot_hit && ((rem >= 9u && (memcmp(p, "phantomjs", 9) == 0 || memcmp(p, "puppeteer", 9) == 0)) ||
			                 (rem >= 10u && memcmp(p, "playwright", 10) == 0) ||
			                 (rem >= 13u && memcmp(p, "python-urllib", 13) == 0) ||
			                 (rem >= 15u && memcmp(p, "python-requests", 15) == 0))) {
				bot_hit = 1;
			}
			break;
		case 's':
			if (!bot_hit && ((rem >= 6u && memcmp(p, "scrapy", 6) == 0) ||
			                 (rem >= 8u && (memcmp(p, "slimerjs", 8) == 0 || memcmp(p, "selenium", 8) == 0)))) {
				bot_hit = 1;
			}
			break;
		case 'u':
			if (!bot_hit && rem >= 6u && memcmp(p, "undici", 6) == 0) bot_hit = 1;
			break;
		case 'w':
			if (!bot_hit && memcmp(p, "wget/", 5) == 0) bot_hit = 1;
			break;
		default:
			break;
		}
		if (bot_hit && mobile_hit) break;
	}
	*bot_hit_out = bot_hit;
	*mobile_hit_out = mobile_hit;
}

static void add_signal(hw_fp_score_result *res, const char *id, int weight, int hard, const char *detail) {
	if (res->signal_count >= HW_FP_MAX_SIGNALS) return;
	hw_fp_signal *s = &res->signals[res->signal_count++];
	s->id = id;
	s->weight = weight;
	s->hard = hard;
	if (detail && *detail) {
		size_t n = strlen(detail);
		if (n >= sizeof(s->detail)) n = sizeof(s->detail) - 1u;
		memcpy(s->detail, detail, n);
		s->detail[n] = '\0';
	} else {
		s->detail[0] = '\0';
	}
	res->raw_score += weight;
	if (hard) res->hard_fail = 1;
}

static int parse_chrome_major(const char *ua) {
	const char *p = strstr(ua, "Chrome/");
	if (!p) return 0;
	p += 7;
	int v = 0;
	while (*p >= '0' && *p <= '9' && v < 10000) {
		v = v * 10 + (*p - '0');
		p++;
	}
	return v;
}

static int tls_has_alpn_proto(const hw_fp_tls *tls, const char *proto, size_t plen) {
	for (size_t i = 0; i < tls->alpn_count; i++) {
		if (memcmp(tls->alpn[i], proto, plen + 1u) == 0) return 1;
	}
	return 0;
}

void hw_fp_profile_defaults(hw_fp_profile *profile) {
	if (!profile) return;
	profile->suspect_threshold = 35;
	profile->bot_threshold = 80;
	profile->max_score = 45;
	profile->require_tls = 0;
}

int hw_fingerprint_score(const hw_fp_client *fp, const hw_fp_profile *profile_in, hw_fp_score_result *out) {
	if (!fp || !out) return -1;
	out->score = 0;
	out->raw_score = 0;
	out->hard_fail = 0;
	out->challenge_required = 0;
	out->verdict = HW_FP_VERDICT_HUMAN;
	out->signals_hash[0] = '\0';
	out->signal_count = 0;

	hw_fp_profile prof;
	if (profile_in) {
		prof = *profile_in;
		if (prof.suspect_threshold <= 0) prof.suspect_threshold = 35;
		if (prof.bot_threshold <= 0) prof.bot_threshold = 80;
		if (prof.max_score <= 0) prof.max_score = 45;
	} else {
		hw_fp_profile_defaults(&prof);
	}

	int is_chrome = 0;
	int is_modern_browser_ua = 0;

	// 1. HTTP-layer signals.
	if (fp->http.present) {
		const hw_fp_http *h = &fp->http;
		const char *ua = h->user_agent;

		if (!ua[0]) {
			add_signal(out, "missing-ua", 45, 0, "no User-Agent header");
		} else {
			char ua_lower[HW_FP_HDR_VAL_MAX];
			size_t ua_len = 0;
			while (ua[ua_len] && ua_len < HW_FP_HDR_VAL_MAX - 1u) {
				ua_lower[ua_len] = (char)ascii_lower((unsigned char)ua[ua_len]);
				ua_len++;
			}
			ua_lower[ua_len] = '\0';

			int bot_hit = 0;
			int mobile_hit = 0;
			scan_ua_lower(ua_lower, ua_len, &bot_hit, &mobile_hit);
			if (bot_hit) add_signal(out, "headless-ua", 60, 1, ua);
			is_chrome = !mobile_hit && parse_chrome_major(ua) >= 90;
			is_modern_browser_ua = is_chrome || strstr(ua, "Firefox/") != NULL || strstr(ua, "Safari/") != NULL;
		}

		if (!h->has_accept_language) {
			add_signal(out, "missing-accept-language", 25, 0, "no Accept-Language header");
		}
		if (!h->has_accept_encoding) {
			add_signal(out, "missing-accept-encoding", 20, 0, "no Accept-Encoding header");
		}
		if (h->header_count < 4u) {
			char det[64];
			snprintf(det, sizeof(det), "header_count=%zu", h->header_count);
			add_signal(out, "sparse-headers", 25, 0, det);
		}
		if (is_chrome) {
			int is_tls_tr = h->transport != HW_FP_TRANSPORT_HTTP1 || fp->tls.present;
			if (is_tls_tr && !h->has_sec_ch_ua && !h->has_sec_fetch_mode) {
				add_signal(out, "chrome-ua-missing-ch", 35, 0, "desktop Chrome UA without sec-ch-ua or Sec-Fetch");
			}
			if (h->host_index >= 0 && h->user_agent_index >= 0 && h->user_agent_index < h->host_index) {
				add_signal(out, "chrome-ua-wrong-hdr-order", 20, 0, "User-Agent precedes Host");
			} else if (h->user_agent_index >= 0 && h->accept_index >= 0 && h->accept_index < h->user_agent_index) {
				add_signal(out, "chrome-ua-wrong-hdr-order", 20, 0, "Accept precedes User-Agent");
			}
		}
	}

	// 2. TLS-layer signals.
	if (fp->tls.present) {
		const hw_fp_tls *t = &fp->tls;
		if (t->max_version > 0 && t->max_version < 0x0303u) {
			char det[32];
			snprintf(det, sizeof(det), "max_version=0x%04x", (unsigned)t->max_version);
			add_signal(out, "tls-old-version", 30, 0, det);
		}
		if (t->from_raw_hello) {
			if (t->cipher_count < 5u) {
				char det[48];
				snprintf(det, sizeof(det), "cipher_count=%zu", t->cipher_count);
				add_signal(out, "tls-low-cipher-count", 20, 0, det);
			}
			if (is_chrome && t->grease_count == 0) {
				add_signal(out, "tls-no-grease", 25, 0, "Chrome UA without TLS GREASE");
			}
			if (!t->has_alpn) {
				add_signal(out, "tls-no-alpn", 15, 0, "ClientHello missing ALPN");
			}
		}
		if (is_modern_browser_ua && t->has_alpn && !tls_has_alpn_proto(t, "h2", 2) && !tls_has_alpn_proto(t, "h3", 2)) {
			add_signal(out, "tls-ua-mismatch", 35, 0, "browser UA without h2/h3 ALPN");
		}
	} else if (prof.require_tls) {
		add_signal(out, "missing-tls", 20, 0, "plaintext request where TLS required");
	}

	// Compute clamped score, verdict, challenge_required, and signals_hash (matches estrogen detect.ts).
	out->score = out->raw_score > 100 ? 100 : out->raw_score;
	if (out->hard_fail || out->score >= prof.bot_threshold) {
		out->verdict = HW_FP_VERDICT_BOT;
	} else if (out->score >= prof.suspect_threshold) {
		out->verdict = HW_FP_VERDICT_SUSPECT;
	} else {
		out->verdict = HW_FP_VERDICT_HUMAN;
	}
	out->challenge_required = (out->hard_fail || out->score > prof.max_score) ? 1 : 0;

	char sig_list[512];
	size_t spos = 0;
	sig_list[0] = '\0';
	for (size_t i = 0; i < out->signal_count; i++) {
		if (i > 0) (void)buf_append_char(sig_list, sizeof(sig_list), &spos, ',');
		(void)buf_append_bytes(sig_list, sizeof(sig_list), &spos, out->signals[i].id, strlen(out->signals[i].id));
		(void)buf_append_char(sig_list, sizeof(sig_list), &spos, ':');
		int w = out->signals[i].weight;
		if (w < 0) {
			(void)buf_append_char(sig_list, sizeof(sig_list), &spos, '-');
			w = -w;
		}
		(void)buf_append_u16_dec(sig_list, sizeof(sig_list), &spos, (unsigned)w);
	}
	uint8_t sdig[HW_SHA256_LEN];
	hw_sha256(sig_list, spos, sdig);
	hex_encode_lower(sdig, 8, out->signals_hash);

	return out->score;
}

// ---- Outbound Chrome browser mimic profile ---------------------------------------------------

// Exact Chrome 131+ HTTP/1.1 header order and wire casing (note lowercase sec-ch-ua*).
static const char *const CHROME_HTTP1_HEADER_ORDER[] = {
    "Host",
    "Connection",
    "sec-ch-ua",
    "sec-ch-ua-mobile",
    "sec-ch-ua-platform",
    "Upgrade-Insecure-Requests",
    "User-Agent",
    "Accept",
    "Sec-Fetch-Site",
    "Sec-Fetch-Mode",
    "Sec-Fetch-User",
    "Sec-Fetch-Dest",
    "Accept-Encoding",
    "Accept-Language",
};

// Chrome 131+ TLS cipher-suite order (non-GREASE, TLS 1.3 first then TLS 1.2 AEAD suites).
static const uint16_t CHROME_TLS_CIPHERS[] = {
    0x1301u, // TLS_AES_128_GCM_SHA256
    0x1302u, // TLS_AES_256_GCM_SHA384
    0x1303u, // TLS_CHACHA20_POLY1305_SHA256
    0xc02bu, // TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
    0xc02fu, // TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256
    0xc02cu, // TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384
    0xc030u, // TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
    0xcca9u, // TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256
    0xcca8u, // TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256
    0xc013u, // TLS_ECDHE_RSA_WITH_AES_128_CBC_SHA
    0xc014u, // TLS_ECDHE_RSA_WITH_AES_256_CBC_SHA
    0x009cu, // TLS_RSA_WITH_AES_128_GCM_SHA256
    0x009du, // TLS_RSA_WITH_AES_256_GCM_SHA384
    0x002fu, // TLS_RSA_WITH_AES_128_CBC_SHA
    0x0035u, // TLS_RSA_WITH_AES_256_CBC_SHA
};

// Canonical Chrome 131+ TLS extension set (non-GREASE, ordered; Chrome permutes non-PSK extensions
// per connection, with pre_shared_key last when present).
static const uint16_t CHROME_TLS_EXTENSIONS[] = {
    0x0000u, // server_name
    0x0017u, // extended_master_secret
    0xff01u, // renegotiation_info
    0x000au, // supported_groups
    0x000bu, // ec_point_formats
    0x0023u, // session_ticket
    0x0010u, // application_layer_protocol_negotiation
    0x0005u, // status_request
    0x000du, // signature_algorithms
    0x0012u, // signed_certificate_timestamp
    0x0033u, // key_share
    0x002du, // psk_key_exchange_modes
    0x002bu, // supported_versions
    0x001bu, // compress_certificate
    0x4469u, // application_settings (ALPS)
    0xfe0du, // encrypted_client_hello
};

static const uint16_t CHROME_TLS_GROUPS[] = {
    0x11ecu, // X25519MLKEM768
    0x001du, // x25519
    0x0017u, // secp256r1
    0x0018u, // secp384r1
};

static const uint16_t CHROME_TLS_SIGALGS[] = {
    0x0403u, // ecdsa_secp256r1_sha256
    0x0804u, // rsa_pss_rsae_sha256
    0x0401u, // rsa_pkcs1_sha256
    0x0503u, // ecdsa_secp384r1_sha384
    0x0805u, // rsa_pss_rsae_sha384
    0x0501u, // rsa_pkcs1_sha384
    0x0806u, // rsa_pss_rsae_sha512
    0x0601u, // rsa_pkcs1_sha512
};

static const hw_fp_mimic_profile PROFILE_CHROME_WIN = {
    .name = "chrome-win",
    .platform = "\"Windows\"",
    .header_order = CHROME_HTTP1_HEADER_ORDER,
    .header_order_count = HW_ARRAY_LEN(CHROME_HTTP1_HEADER_ORDER),
    .alpn_csv = "h2,http/1.1",
    .tls_ciphers = CHROME_TLS_CIPHERS,
    .tls_cipher_count = HW_ARRAY_LEN(CHROME_TLS_CIPHERS),
    .tls_extensions = CHROME_TLS_EXTENSIONS,
    .tls_extension_count = HW_ARRAY_LEN(CHROME_TLS_EXTENSIONS),
    .tls_groups = CHROME_TLS_GROUPS,
    .tls_group_count = HW_ARRAY_LEN(CHROME_TLS_GROUPS),
    .tls_sig_algs = CHROME_TLS_SIGALGS,
    .tls_sig_alg_count = HW_ARRAY_LEN(CHROME_TLS_SIGALGS),
    .min_tls_version = 0x0303u, // TLS 1.2 floor; never downgrade below TLS 1.2
};

static const hw_fp_mimic_profile PROFILE_CHROME_LINUX = {
    .name = "chrome-linux",
    .platform = "\"Linux\"",
    .header_order = CHROME_HTTP1_HEADER_ORDER,
    .header_order_count = HW_ARRAY_LEN(CHROME_HTTP1_HEADER_ORDER),
    .alpn_csv = "h2,http/1.1",
    .tls_ciphers = CHROME_TLS_CIPHERS,
    .tls_cipher_count = HW_ARRAY_LEN(CHROME_TLS_CIPHERS),
    .tls_extensions = CHROME_TLS_EXTENSIONS,
    .tls_extension_count = HW_ARRAY_LEN(CHROME_TLS_EXTENSIONS),
    .tls_groups = CHROME_TLS_GROUPS,
    .tls_group_count = HW_ARRAY_LEN(CHROME_TLS_GROUPS),
    .tls_sig_algs = CHROME_TLS_SIGALGS,
    .tls_sig_alg_count = HW_ARRAY_LEN(CHROME_TLS_SIGALGS),
    .min_tls_version = 0x0303u, // TLS 1.2 floor; never downgrade below TLS 1.2
};

typedef struct {
	const char *ua_win;
	const char *ua_linux;
	const char *sec_ch_ua;
} chrome_ua_entry;

// Version-locked UA + sec-ch-ua pool so User-Agent major version always matches sec-ch-ua.
static const chrome_ua_entry CHROME_UA_POOL[] = {
    {
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 "
        "Safari/537.36",
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
        "\"Google Chrome\";v=\"131\", \"Chromium\";v=\"131\", \"Not_A Brand\";v=\"24\"",
    },
    {
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/132.0.0.0 "
        "Safari/537.36",
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/132.0.0.0 Safari/537.36",
        "\"Not A(Brand\";v=\"8\", \"Chromium\";v=\"132\", \"Google Chrome\";v=\"132\"",
    },
    {
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/133.0.0.0 "
        "Safari/537.36",
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/133.0.0.0 Safari/537.36",
        "\"Not(A:Brand\";v=\"99\", \"Google Chrome\";v=\"133\", \"Chromium\";v=\"133\"",
    },
    {
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/134.0.0.0 "
        "Safari/537.36",
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/134.0.0.0 Safari/537.36",
        "\"Chromium\";v=\"134\", \"Not:A-Brand\";v=\"24\", \"Google Chrome\";v=\"134\"",
    },
};

void hw_fp_mimic_config_defaults(hw_fp_mimic_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->mode = HW_FP_MIMIC_OFF;
	cfg->include_sec_fetch = 1;
	cfg->sec_fetch_site = "none";
	cfg->sec_fetch_mode = "navigate";
	cfg->sec_fetch_dest = "document";
	cfg->accept_lang = "en-US,en;q=0.9";
}

const hw_fp_mimic_profile *hw_fp_mimic_get_profile(hw_fp_mimic_mode mode) {
	switch (mode) {
	case HW_FP_MIMIC_CHROME_WIN:
		return &PROFILE_CHROME_WIN;
	case HW_FP_MIMIC_CHROME_LINUX:
		return &PROFILE_CHROME_LINUX;
	default:
		return NULL;
	}
}

int hw_fp_mimic_select_ua(hw_fp_mimic_mode mode, uint32_t seed, const char **ua_out, const char **sec_ch_ua_out,
                          const char **platform_out) {
	if (mode != HW_FP_MIMIC_CHROME_WIN && mode != HW_FP_MIMIC_CHROME_LINUX) return -1;
	const chrome_ua_entry *e = &CHROME_UA_POOL[seed % HW_ARRAY_LEN(CHROME_UA_POOL)];
	if (ua_out) *ua_out = (mode == HW_FP_MIMIC_CHROME_WIN) ? e->ua_win : e->ua_linux;
	if (sec_ch_ua_out) *sec_ch_ua_out = e->sec_ch_ua;
	if (platform_out) *platform_out = (mode == HW_FP_MIMIC_CHROME_WIN) ? "\"Windows\"" : "\"Linux\"";
	return 0;
}

static int chrome_slot_index(const char *name, size_t nlen, int include_sec_fetch) {
	switch (nlen) {
	case 4:
		if (((unsigned char)name[0] | 0x20u) == 'h' && strncasecmp(name, "host", 4) == 0) return 0;
		break;
	case 6:
		if (((unsigned char)name[0] | 0x20u) == 'a' && strncasecmp(name, "accept", 6) == 0) return 7;
		break;
	case 9:
		if (((unsigned char)name[0] | 0x20u) == 's' && strncasecmp(name, "sec-ch-ua", 9) == 0) return 2;
		break;
	case 10: {
		unsigned char c0 = (unsigned char)name[0] | 0x20u;
		if (c0 == 'c' && strncasecmp(name, "connection", 10) == 0) return 1;
		if (c0 == 'u' && strncasecmp(name, "user-agent", 10) == 0) return 6;
		break;
	}
	case 14:
		if (include_sec_fetch && ((unsigned char)name[0] | 0x20u) == 's') {
			unsigned char c10 = (unsigned char)name[10] | 0x20u;
			if (c10 == 's' && strncasecmp(name, "sec-fetch-site", 14) == 0) return 8;
			if (c10 == 'm' && strncasecmp(name, "sec-fetch-mode", 14) == 0) return 9;
			if (c10 == 'u' && strncasecmp(name, "sec-fetch-user", 14) == 0) return 10;
			if (c10 == 'd' && strncasecmp(name, "sec-fetch-dest", 14) == 0) return 11;
		}
		break;
	case 15:
		if (((unsigned char)name[0] | 0x20u) == 'a') {
			unsigned char c7 = (unsigned char)name[7] | 0x20u;
			if (c7 == 'e' && strncasecmp(name, "accept-encoding", 15) == 0) return 12;
			if (c7 == 'l' && strncasecmp(name, "accept-language", 15) == 0) return 13;
		}
		break;
	case 16:
		if (((unsigned char)name[0] | 0x20u) == 's' && strncasecmp(name, "sec-ch-ua-mobile", 16) == 0) return 3;
		break;
	case 18:
		if (((unsigned char)name[0] | 0x20u) == 's' && strncasecmp(name, "sec-ch-ua-platform", 18) == 0) return 4;
		break;
	case 25:
		if (((unsigned char)name[0] | 0x20u) == 'u' && strncasecmp(name, "upgrade-insecure-requests", 25) == 0) return 5;
		break;
	default:
		break;
	}
	return -1;
}

static inline int emit_hdr_len(char *out, size_t cap, size_t *pos, const char *name, size_t nlen, const char *value) {
	size_t vlen = strlen(value);
	if (nlen == 0 || contains_crlf_or_nul(name, nlen) || contains_crlf_or_nul(value, vlen)) return -1;
	size_t need = nlen + 2u + vlen + 2u;
	if (*pos + need >= cap) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	char *dst = out + *pos;
	memcpy(dst, name, nlen);
	dst += nlen;
	dst[0] = ':';
	dst[1] = ' ';
	dst += 2u;
	if (vlen > 0) memcpy(dst, value, vlen);
	dst += vlen;
	dst[0] = '\r';
	dst[1] = '\n';
	dst[2] = '\0';
	*pos += need;
	return 0;
}

static inline int emit_hdr(char *out, size_t cap, size_t *pos, const char *name, const char *value) {
	return emit_hdr_len(out, cap, pos, name, strlen(name), value);
}

static inline int emit_hdr_lit(char *out, size_t cap, size_t *pos, const char *name, size_t nlen, const char *value) {
	size_t vlen = strlen(value);
	if (contains_crlf_or_nul(value, vlen)) return -1;
	size_t need = nlen + 2u + vlen + 2u;
	if (*pos + need >= cap) {
		*pos = cap > 0 ? cap - 1u : 0;
		return -1;
	}
	char *dst = out + *pos;
	memcpy(dst, name, nlen);
	dst += nlen;
	dst[0] = ':';
	dst[1] = ' ';
	dst += 2u;
	if (vlen > 0) memcpy(dst, value, vlen);
	dst += vlen;
	dst[0] = '\r';
	dst[1] = '\n';
	dst[2] = '\0';
	*pos += need;
	return 0;
}

int hw_fp_mimic_format_http1(const hw_fp_mimic_config *cfg, const char *method, const char *path, const char *host,
                             const hw_fp_hdr *extra, size_t extra_count, char *out, size_t cap, size_t *out_len) {
	if (!method || !*method || !path || !*path || !host || !*host || !out || cap < 32u) return -1;
	if (extra_count > 0 && !extra) return -1;
	if (extra_count > HW_FP_MAX_HEADERS) return -1;
	size_t mlen = strlen(method);
	size_t plen = strlen(path);
	size_t hlen = strlen(host);
	if (contains_crlf_or_nul(method, mlen) || contains_crlf_or_nul(path, plen) || contains_crlf_or_nul(host, hlen)) {
		return -1;
	}

	hw_fp_mimic_config local_cfg;
	if (cfg) {
		local_cfg = *cfg;
	} else {
		hw_fp_mimic_config_defaults(&local_cfg);
	}

	// Emit request line: "<method> <path> HTTP/1.1\r\n"
	size_t rl_need = mlen + 1u + plen + 11u;
	if (rl_need >= cap) return -1;
	char *dst = out;
	memcpy(dst, method, mlen);
	dst += mlen;
	*dst++ = ' ';
	memcpy(dst, path, plen);
	dst += plen;
	memcpy(dst, " HTTP/1.1\r\n", 12u);
	size_t pos = rl_need;

	if (local_cfg.mode == HW_FP_MIMIC_OFF) {
		if (emit_hdr_lit(out, cap, &pos, "Host", 4, host) != 0) return -1;
		for (size_t i = 0; i < extra_count; i++) {
			if (strcasecmp(extra[i].name, "Host") == 0) continue;
			if (emit_hdr(out, cap, &pos, extra[i].name, extra[i].value) != 0) return -1;
		}
		if (buf_append_bytes(out, cap, &pos, "\r\n", 2) != 0) return -1;
		if (out_len) *out_len = pos;
		return 0;
	}

	const char *ua = NULL;
	const char *sec_ch_ua = NULL;
	const char *platform = NULL;
	if (hw_fp_mimic_select_ua(local_cfg.mode, local_cfg.ua_rotation_seed, &ua, &sec_ch_ua, &platform) != 0) return -1;

	// Single pass over extra[] to slot overrides and mark used entries (first match wins).
	const char *slots[14] = {0};
	uint8_t used[HW_FP_MAX_HEADERS];
	if (extra_count > 0) {
		memset(used, 0, extra_count);
		for (size_t i = 0; i < extra_count; i++) {
			int si = chrome_slot_index(extra[i].name, strlen(extra[i].name), local_cfg.include_sec_fetch);
			if (si >= 0 && !slots[si]) {
				slots[si] = extra[i].value;
				used[i] = 1;
			}
		}
	}

	static const char ACCEPT_DEFAULT[] =
	    "text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,image/apng,*/*;q=0.8,"
	    "application/signed-exchange;v=b3;q=0.7";
	const char *accept_lang = (local_cfg.accept_lang && local_cfg.accept_lang[0]) ? local_cfg.accept_lang
	                                                                              : "en-US,en;q=0.9";
	const char *sf_site = (local_cfg.sec_fetch_site && local_cfg.sec_fetch_site[0]) ? local_cfg.sec_fetch_site : "none";
	const char *sf_mode = (local_cfg.sec_fetch_mode && local_cfg.sec_fetch_mode[0]) ? local_cfg.sec_fetch_mode
	                                                                                : "navigate";
	const char *sf_dest = (local_cfg.sec_fetch_dest && local_cfg.sec_fetch_dest[0]) ? local_cfg.sec_fetch_dest
	                                                                                : "document";

	// Emit headers in exact CHROME_HTTP1_HEADER_ORDER with exact Chrome wire casing.
	if (emit_hdr_lit(out, cap, &pos, "Host", 4, host) != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "Connection", 10, slots[1] ? slots[1] : "keep-alive") != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "sec-ch-ua", 9, slots[2] ? slots[2] : sec_ch_ua) != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "sec-ch-ua-mobile", 16, slots[3] ? slots[3] : "?0") != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "sec-ch-ua-platform", 18, slots[4] ? slots[4] : platform) != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "Upgrade-Insecure-Requests", 25, slots[5] ? slots[5] : "1") != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "User-Agent", 10, slots[6] ? slots[6] : ua) != 0) return -1;
	if (emit_hdr_lit(out, cap, &pos, "Accept", 6, slots[7] ? slots[7] : ACCEPT_DEFAULT) != 0) return -1;

	if (local_cfg.include_sec_fetch) {
		if (emit_hdr_lit(out, cap, &pos, "Sec-Fetch-Site", 14, slots[8] ? slots[8] : sf_site) != 0) return -1;
		if (emit_hdr_lit(out, cap, &pos, "Sec-Fetch-Mode", 14, slots[9] ? slots[9] : sf_mode) != 0) return -1;
		if (emit_hdr_lit(out, cap, &pos, "Sec-Fetch-User", 14, slots[10] ? slots[10] : "?1") != 0) return -1;
		if (emit_hdr_lit(out, cap, &pos, "Sec-Fetch-Dest", 14, slots[11] ? slots[11] : sf_dest) != 0) return -1;
	}

	if (emit_hdr_lit(out, cap, &pos, "Accept-Encoding", 15, slots[12] ? slots[12] : "gzip, deflate, br, zstd") != 0) {
		return -1;
	}
	if (emit_hdr_lit(out, cap, &pos, "Accept-Language", 15, slots[13] ? slots[13] : accept_lang) != 0) return -1;

	// Append remaining caller-supplied headers (e.g. Cookie, Referer, Content-Type) in caller order.
	for (size_t i = 0; i < extra_count; i++) {
		if (used[i]) continue;
		if (emit_hdr(out, cap, &pos, extra[i].name, extra[i].value) != 0) return -1;
	}

	if (buf_append_bytes(out, cap, &pos, "\r\n", 2) != 0) return -1;
	if (out_len) *out_len = pos;
	return 0;
}
