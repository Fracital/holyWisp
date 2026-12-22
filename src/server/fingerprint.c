/*
 * server/fingerprint.h implementation: inbound TLS (JA3/JA4) and HTTP (JA4H) client
 * fingerprinting, server-side bot-likelihood scoring aligned with estrogen's detect.ts taxonomy,
 * and outbound Chrome-mimic HTTP/1.1 header serialization.
 */
#include "fingerprint.h"

#include "holywisp/hw.h"
#include "holywisp/sha256.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- Small helpers ---------------------------------------------------------------------------

static void hex_encode_lower(const uint8_t *src, size_t n, char *out) {
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = HEX[src[i] >> 4];
		out[i * 2 + 1] = HEX[src[i] & 0x0f];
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

static uint16_t read_u16_be(const uint8_t *p) {
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_u24_be(const uint8_t *p) {
	return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

// RFC 8701 GREASE values: 0x?a?a where both nibbles match (0x0a0a, 0x1a1a, ..., 0xfafa).
static int is_grease_u16(uint16_t v) {
	return (v & 0x0f0fu) == 0x0a0au && ((v >> 8) == (v & 0x00ffu));
}

static int cmp_u16(const void *a, const void *b) {
	uint16_t va = *(const uint16_t *)a;
	uint16_t vb = *(const uint16_t *)b;
	return (va > vb) - (va < vb);
}

static int contains_crlf_or_nul(const char *s, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (s[i] == '\r' || s[i] == '\n' || s[i] == '\0') return 1;
	}
	return 0;
}

static int ascii_icontains(const char *hay, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0) return 1;
	size_t hlen = strlen(hay);
	if (nlen > hlen) return 0;
	for (size_t i = 0; i + nlen <= hlen; i++) {
		size_t j = 0;
		while (j < nlen && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
		if (j == nlen) return 1;
	}
	return 0;
}

static int buf_appendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...) HW_PRINTF(4, 5);

static int buf_appendf(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
	if (*pos >= cap) return -1;
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf + *pos, cap - *pos, fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= cap - *pos) {
		*pos = cap - 1;
		return -1;
	}
	*pos += (size_t)n;
	return 0;
}

// ---- TLS ClientHello (JA3 / JA4) -------------------------------------------------------------

static const char *tls_ver_tag(uint16_t ver) {
	switch (ver) {
	case 0x0304:
		return "13";
	case 0x0303:
		return "12";
	case 0x0302:
		return "11";
	case 0x0301:
		return "10";
	case 0x0300:
		return "s3";
	default:
		return "00";
	}
}

static void tls_alpn_tag(const hw_fp_tls *t, char out[3]) {
	if (t->alpn_count == 0 || !t->alpn[0][0]) {
		out[0] = '0';
		out[1] = '0';
		out[2] = '\0';
		return;
	}
	const char *p = t->alpn[0];
	size_t n = strlen(p);
	char a = isalnum((unsigned char)p[0]) ? p[0] : '0';
	char b = isalnum((unsigned char)p[n - 1]) ? p[n - 1] : '0';
	out[0] = a;
	out[1] = b;
	out[2] = '\0';
}

static void tls_compute_hashes(hw_fp_tls *out) {
	// 1. JA3 canonical string: TLSVersion,Ciphers,Extensions,EllipticCurves,ECPointFormats
	//    (wire order preserved, GREASE excluded).
	size_t pos = 0;
	out->ja3_raw[0] = '\0';
	(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, "%u,", (unsigned)out->legacy_version);
	for (size_t i = 0; i < out->cipher_count; i++) {
		(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, "%s%u", i ? "-" : "", (unsigned)out->ciphers[i]);
	}
	(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, ",");
	for (size_t i = 0; i < out->extension_count; i++) {
		(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, "%s%u", i ? "-" : "", (unsigned)out->extensions[i]);
	}
	(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, ",");
	for (size_t i = 0; i < out->group_count; i++) {
		(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, "%s%u", i ? "-" : "", (unsigned)out->groups[i]);
	}
	(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, ",");
	for (size_t i = 0; i < out->ec_point_format_count; i++) {
		(void)buf_appendf(out->ja3_raw, sizeof(out->ja3_raw), &pos, "%s%u", i ? "-" : "",
		                  (unsigned)out->ec_point_formats[i]);
	}
	sha256_hex_full(out->ja3_raw, pos, out->ja3_sha256);

	// 2. JA4-style TLS fingerprint:
	//    <proto><ver><sni><cc><ec><alpn>_<sha256_12(sorted_ciphers)>_<sha256_12(sorted_exts_no_sni_alpn + "_" +
	//    sigalgs)>
	uint16_t sorted_ciphers[HW_FP_MAX_CIPHERS];
	if (out->cipher_count > 0) {
		memcpy(sorted_ciphers, out->ciphers, out->cipher_count * sizeof(uint16_t));
		qsort(sorted_ciphers, out->cipher_count, sizeof(uint16_t), cmp_u16);
	}
	char cbuf[HW_FP_MAX_CIPHERS * 5 + 1];
	size_t cpos = 0;
	cbuf[0] = '\0';
	for (size_t i = 0; i < out->cipher_count; i++) {
		(void)buf_appendf(cbuf, sizeof(cbuf), &cpos, "%s%04x", i ? "," : "", (unsigned)sorted_ciphers[i]);
	}
	char c_hash[13];
	if (cpos > 0) {
		sha256_hex_12(cbuf, cpos, c_hash);
	} else {
		snprintf(c_hash, sizeof(c_hash), "000000000000");
	}

	uint16_t sorted_exts[HW_FP_MAX_EXTS];
	size_t filt_ext_count = 0;
	for (size_t i = 0; i < out->extension_count; i++) {
		uint16_t ext = out->extensions[i];
		if (ext == 0x0000u || ext == 0x0010u) continue; // JA4 excludes SNI (0x0000) and ALPN (0x0010)
		sorted_exts[filt_ext_count++] = ext;
	}
	if (filt_ext_count > 0) qsort(sorted_exts, filt_ext_count, sizeof(uint16_t), cmp_u16);

	char ebuf[(HW_FP_MAX_EXTS + HW_FP_MAX_SIGALGS) * 5 + 4];
	size_t epos = 0;
	ebuf[0] = '\0';
	for (size_t i = 0; i < filt_ext_count; i++) {
		(void)buf_appendf(ebuf, sizeof(ebuf), &epos, "%s%04x", i ? "," : "", (unsigned)sorted_exts[i]);
	}
	if (out->sig_alg_count > 0) {
		(void)buf_appendf(ebuf, sizeof(ebuf), &epos, "_");
		for (size_t i = 0; i < out->sig_alg_count; i++) {
			(void)buf_appendf(ebuf, sizeof(ebuf), &epos, "%s%04x", i ? "," : "", (unsigned)out->sig_algs[i]);
		}
	}
	char e_hash[13];
	if (epos > 0) {
		sha256_hex_12(ebuf, epos, e_hash);
	} else {
		snprintf(e_hash, sizeof(e_hash), "000000000000");
	}

	char alpn2[3];
	tls_alpn_tag(out, alpn2);
	unsigned cc = out->cipher_count > 99 ? 99u : (unsigned)out->cipher_count;
	unsigned ec = out->extension_count > 99 ? 99u : (unsigned)out->extension_count;
	snprintf(out->ja4_tls, sizeof(out->ja4_tls), "%c%s%c%02u%02u%s_%s_%s", out->is_quic ? 'q' : 't',
	         tls_ver_tag(out->max_version), out->has_sni ? 'd' : 'i', cc, ec, alpn2, c_hash, e_hash);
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
					out->sni[i] = (char)tolower(ch);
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
		for (size_t i = 0; i < n; i++) out->sni[i] = (char)tolower((unsigned char)sni[i]);
		out->sni[n] = '\0';
		out->has_sni = 1;
	}
	if (alpn && *alpn) {
		snprintf(out->alpn[0], sizeof(out->alpn[0]), "%s", alpn);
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
		if (isalnum(ch)) out[n++] = (char)tolower(ch);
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

int hw_fp_http_parse(const uint8_t *raw, size_t len, hw_fp_transport transport, hw_fp_http *out) {
	if (!raw || len == 0 || !out) return -1;
	memset(out, 0, sizeof(*out));
	out->transport = transport;
	out->host_index = -1;
	out->user_agent_index = -1;
	out->accept_index = -1;
	snprintf(out->accept_lang, sizeof(out->accept_lang), "0000");

	// Find end of request line (\r\n).
	size_t pos = 0;
	size_t line_end = 0;
	int found_eol = 0;
	for (size_t i = 0; i + 1u < len; i++) {
		if (raw[i] == '\r' && raw[i + 1u] == '\n') {
			line_end = i;
			found_eol = 1;
			break;
		}
	}
	if (!found_eol || line_end == 0) return -1;

	// Parse request line: METHOD SP target SP VERSION
	size_t sp1 = 0;
	while (sp1 < line_end && raw[sp1] != ' ') sp1++;
	if (sp1 == 0 || sp1 >= sizeof(out->method) || sp1 >= line_end) return -1;
	memcpy(out->method, raw, sp1);
	out->method[sp1] = '\0';

	size_t sp2 = line_end;
	while (sp2 > sp1 + 1u && raw[sp2 - 1u] != ' ') sp2--;
	if (sp2 <= sp1 + 1u || sp2 >= line_end) return -1;
	size_t vlen = line_end - sp2;
	if (vlen == 0 || vlen >= sizeof(out->version)) return -1;
	memcpy(out->version, raw + sp2, vlen);
	out->version[vlen] = '\0';

	pos = line_end + 2u;

	// Parse headers in exact wire order until blank line (\r\n).
	int saw_end = 0;
	while (pos + 1u < len) {
		if (raw[pos] == '\r' && raw[pos + 1u] == '\n') {
			saw_end = 1;
			break;
		}
		size_t eol = pos;
		int has_crlf = 0;
		while (eol + 1u < len) {
			if (raw[eol] == '\r' && raw[eol + 1u] == '\n') {
				has_crlf = 1;
				break;
			}
			eol++;
		}
		if (!has_crlf) return -1;

		size_t colon = pos;
		while (colon < eol && raw[colon] != ':') colon++;
		if (colon == pos || colon >= eol) return -1;

		size_t nlen = colon - pos;
		size_t vstart = colon + 1u;
		while (vstart < eol && (raw[vstart] == ' ' || raw[vstart] == '\t')) vstart++;
		size_t vend = eol;
		while (vend > vstart && (raw[vend - 1u] == ' ' || raw[vend - 1u] == '\t')) vend--;
		size_t val_len = vend - vstart;

		if (out->header_count < HW_FP_MAX_HEADERS) {
			hw_fp_hdr *h = &out->headers[out->header_count];
			size_t cn = nlen < sizeof(h->name) - 1u ? nlen : sizeof(h->name) - 1u;
			for (size_t i = 0; i < cn; i++) {
				unsigned char ch = raw[pos + i];
				h->name[i] = (char)ch;
				h->name_lower[i] = (char)tolower(ch);
			}
			h->name[cn] = '\0';
			h->name_lower[cn] = '\0';

			size_t cv = val_len < sizeof(h->value) - 1u ? val_len : sizeof(h->value) - 1u;
			if (cv > 0) memcpy(h->value, raw + vstart, cv);
			h->value[cv] = '\0';

			int idx = (int)out->header_count;
			if (strcmp(h->name_lower, "host") == 0) {
				out->has_host = 1;
				if (out->host_index < 0) out->host_index = idx;
			} else if (strcmp(h->name_lower, "user-agent") == 0) {
				if (out->user_agent_index < 0) {
					out->user_agent_index = idx;
					snprintf(out->user_agent, sizeof(out->user_agent), "%s", h->value);
				}
			} else if (strcmp(h->name_lower, "accept") == 0) {
				out->has_accept = 1;
				if (out->accept_index < 0) out->accept_index = idx;
			} else if (strcmp(h->name_lower, "accept-encoding") == 0) {
				out->has_accept_encoding = 1;
			} else if (strcmp(h->name_lower, "accept-language") == 0) {
				out->has_accept_language = 1;
				extract_accept_lang_tag(h->value, out->accept_lang);
			} else if (strcmp(h->name_lower, "sec-fetch-site") == 0) {
				out->has_sec_fetch_site = 1;
			} else if (strcmp(h->name_lower, "sec-fetch-mode") == 0) {
				out->has_sec_fetch_mode = 1;
			} else if (strcmp(h->name_lower, "sec-ch-ua") == 0) {
				out->has_sec_ch_ua = 1;
			} else if (strcmp(h->name_lower, "sec-ch-ua-mobile") == 0) {
				out->has_sec_ch_ua_mobile = 1;
			} else if (strcmp(h->name_lower, "sec-ch-ua-platform") == 0) {
				out->has_sec_ch_ua_platform = 1;
			} else if (strcmp(h->name_lower, "upgrade-insecure-requests") == 0) {
				out->has_upgrade_insecure = 1;
			} else if (strcmp(h->name_lower, "referer") == 0) {
				out->has_referer = 1;
			} else if (strcmp(h->name_lower, "cookie") == 0) {
				out->has_cookie = 1;
				parse_cookie_names(h->value, out);
			}
			out->header_count++;
		}
		pos = eol + 2u;
	}
	if (!saw_end) return -1;

	// Compute header-order hash (wire order of header names + casing) and JA4H hash.
	hw_sha256_ctx ord_ctx;
	hw_sha256_ctx ja4_hdr_ctx;
	hw_sha256_init(&ord_ctx);
	hw_sha256_init(&ja4_hdr_ctx);

	size_t ja4_hdr_count = 0;
	for (size_t i = 0; i < out->header_count; i++) {
		const hw_fp_hdr *h = &out->headers[i];
		if (i > 0) hw_sha256_update(&ord_ctx, ",", 1);
		hw_sha256_update(&ord_ctx, h->name, strlen(h->name));

		// JA4H excludes cookie & referer from the ordered header-name hash (they have dedicated flags/hash).
		if (strcmp(h->name_lower, "cookie") == 0 || strcmp(h->name_lower, "referer") == 0) continue;
		if (ja4_hdr_count > 0) hw_sha256_update(&ja4_hdr_ctx, ",", 1);
		hw_sha256_update(&ja4_hdr_ctx, h->name_lower, strlen(h->name_lower));
		ja4_hdr_count++;
	}

	uint8_t ord_dig[HW_SHA256_LEN];
	hw_sha256_final(&ord_ctx, ord_dig);
	hex_encode_lower(ord_dig, HW_SHA256_LEN, out->header_order_hash);

	char h_hash[13];
	if (ja4_hdr_count > 0) {
		uint8_t hdig[HW_SHA256_LEN];
		hw_sha256_final(&ja4_hdr_ctx, hdig);
		hex_encode_lower(hdig, 6, h_hash);
	} else {
		snprintf(h_hash, sizeof(h_hash), "000000000000");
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
		snprintf(ck_hash, sizeof(ck_hash), "000000000000");
	}

	char m0 = (char)tolower((unsigned char)out->method[0]);
	char m1 = out->method[1] ? (char)tolower((unsigned char)out->method[1]) : '0';
	const char *vtag = "11";
	if (strcmp(out->version, "HTTP/1.0") == 0) {
		vtag = "10";
	} else if (strcmp(out->version, "HTTP/2") == 0 || strcmp(out->version, "HTTP/2.0") == 0) {
		vtag = "20";
	} else if (strcmp(out->version, "HTTP/3") == 0 || strcmp(out->version, "HTTP/3.0") == 0) {
		vtag = "30";
	}
	unsigned hc = ja4_hdr_count > 99 ? 99u : (unsigned)ja4_hdr_count;
	snprintf(out->ja4h, sizeof(out->ja4h), "%c%c%s%c%c%02u%s_%s_%s_%s", m0, m1, vtag, out->has_cookie ? 'c' : 'n',
	         out->has_referer ? 'r' : 'n', hc, out->accept_lang, h_hash, ck_hash, transport_tag(transport));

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

static const char *const BOT_UA_TOKENS[] = {
    "HeadlessChrome", "PhantomJS",       "SlimerJS",      "Playwright",     "Puppeteer",   "Selenium", "curl/",
    "Wget/",          "python-requests", "python-urllib", "Go-http-client", "libwww-perl", "Scrapy",   "HttpClient",
    "axios/",         "node-fetch",      "undici",        "aiohttp",        "okhttp/",     "Java/",
};

static void add_signal(hw_fp_score_result *res, const char *id, int weight, int hard, const char *detail) {
	if (res->signal_count >= HW_FP_MAX_SIGNALS) return;
	hw_fp_signal *s = &res->signals[res->signal_count++];
	s->id = id;
	s->weight = weight;
	s->hard = hard;
	if (detail && *detail) {
		snprintf(s->detail, sizeof(s->detail), "%.*s", (int)(sizeof(s->detail) - 1), detail);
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

static int is_desktop_chrome_ua(const char *ua) {
	int maj = parse_chrome_major(ua);
	if (maj < 90) return 0;
	if (ascii_icontains(ua, "Android") || ascii_icontains(ua, "Mobile") || ascii_icontains(ua, "CriOS") ||
	    ascii_icontains(ua, "EdgiOS") || ascii_icontains(ua, "FxiOS") || ascii_icontains(ua, "OPiOS")) {
		return 0;
	}
	return 1;
}

static int tls_has_alpn_proto(const hw_fp_tls *tls, const char *proto) {
	for (size_t i = 0; i < tls->alpn_count; i++) {
		if (strcmp(tls->alpn[i], proto) == 0) return 1;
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
	memset(out, 0, sizeof(*out));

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
			for (size_t i = 0; i < HW_ARRAY_LEN(BOT_UA_TOKENS); i++) {
				if (ascii_icontains(ua, BOT_UA_TOKENS[i])) {
					add_signal(out, "headless-ua", 60, 1, ua);
					break;
				}
			}
			is_chrome = is_desktop_chrome_ua(ua);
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
		if (is_modern_browser_ua && t->has_alpn && !tls_has_alpn_proto(t, "h2") && !tls_has_alpn_proto(t, "h3")) {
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
		(void)buf_appendf(sig_list, sizeof(sig_list), &spos, "%s%s:%d", i ? "," : "", out->signals[i].id,
		                  out->signals[i].weight);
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

static const char *find_extra_header(const hw_fp_hdr *extra, size_t extra_count, const char *name_ci,
                                     uint8_t *used_mask) {
	for (size_t i = 0; i < extra_count; i++) {
		if (strcasecmp(extra[i].name, name_ci) == 0) {
			if (used_mask && i < HW_FP_MAX_HEADERS) used_mask[i] = 1;
			return extra[i].value;
		}
	}
	return NULL;
}

static int emit_hdr(char *out, size_t cap, size_t *pos, const char *name, const char *value) {
	size_t nlen = strlen(name);
	size_t vlen = strlen(value);
	if (nlen == 0 || contains_crlf_or_nul(name, nlen) || contains_crlf_or_nul(value, vlen)) return -1;
	return buf_appendf(out, cap, pos, "%s: %s\r\n", name, value);
}

int hw_fp_mimic_format_http1(const hw_fp_mimic_config *cfg, const char *method, const char *path, const char *host,
                             const hw_fp_hdr *extra, size_t extra_count, char *out, size_t cap, size_t *out_len) {
	if (!method || !*method || !path || !*path || !host || !*host || !out || cap < 32u) return -1;
	if (extra_count > 0 && !extra) return -1;
	if (extra_count > HW_FP_MAX_HEADERS) return -1;
	if (contains_crlf_or_nul(method, strlen(method)) || contains_crlf_or_nul(path, strlen(path)) ||
	    contains_crlf_or_nul(host, strlen(host))) {
		return -1;
	}

	hw_fp_mimic_config local_cfg;
	if (cfg) {
		local_cfg = *cfg;
	} else {
		hw_fp_mimic_config_defaults(&local_cfg);
	}

	size_t pos = 0;
	if (buf_appendf(out, cap, &pos, "%s %s HTTP/1.1\r\n", method, path) != 0) return -1;

	if (local_cfg.mode == HW_FP_MIMIC_OFF) {
		if (emit_hdr(out, cap, &pos, "Host", host) != 0) return -1;
		for (size_t i = 0; i < extra_count; i++) {
			if (strcasecmp(extra[i].name, "Host") == 0) continue;
			if (emit_hdr(out, cap, &pos, extra[i].name, extra[i].value) != 0) return -1;
		}
		if (buf_appendf(out, cap, &pos, "\r\n") != 0) return -1;
		if (out_len) *out_len = pos;
		return 0;
	}

	const char *ua = NULL;
	const char *sec_ch_ua = NULL;
	const char *platform = NULL;
	if (hw_fp_mimic_select_ua(local_cfg.mode, local_cfg.ua_rotation_seed, &ua, &sec_ch_ua, &platform) != 0) return -1;

	uint8_t used[HW_FP_MAX_HEADERS];
	memset(used, 0, sizeof(used));

	const char *accept_default =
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
	const char *v;
	(void)find_extra_header(extra, extra_count, "Host", used);
	if (emit_hdr(out, cap, &pos, "Host", host) != 0) return -1;

	v = find_extra_header(extra, extra_count, "Connection", used);
	if (emit_hdr(out, cap, &pos, "Connection", v ? v : "keep-alive") != 0) return -1;

	v = find_extra_header(extra, extra_count, "sec-ch-ua", used);
	if (emit_hdr(out, cap, &pos, "sec-ch-ua", v ? v : sec_ch_ua) != 0) return -1;

	v = find_extra_header(extra, extra_count, "sec-ch-ua-mobile", used);
	if (emit_hdr(out, cap, &pos, "sec-ch-ua-mobile", v ? v : "?0") != 0) return -1;

	v = find_extra_header(extra, extra_count, "sec-ch-ua-platform", used);
	if (emit_hdr(out, cap, &pos, "sec-ch-ua-platform", v ? v : platform) != 0) return -1;

	v = find_extra_header(extra, extra_count, "Upgrade-Insecure-Requests", used);
	if (emit_hdr(out, cap, &pos, "Upgrade-Insecure-Requests", v ? v : "1") != 0) return -1;

	v = find_extra_header(extra, extra_count, "User-Agent", used);
	if (emit_hdr(out, cap, &pos, "User-Agent", v ? v : ua) != 0) return -1;

	v = find_extra_header(extra, extra_count, "Accept", used);
	if (emit_hdr(out, cap, &pos, "Accept", v ? v : accept_default) != 0) return -1;

	if (local_cfg.include_sec_fetch) {
		v = find_extra_header(extra, extra_count, "Sec-Fetch-Site", used);
		if (emit_hdr(out, cap, &pos, "Sec-Fetch-Site", v ? v : sf_site) != 0) return -1;

		v = find_extra_header(extra, extra_count, "Sec-Fetch-Mode", used);
		if (emit_hdr(out, cap, &pos, "Sec-Fetch-Mode", v ? v : sf_mode) != 0) return -1;

		v = find_extra_header(extra, extra_count, "Sec-Fetch-User", used);
		if (emit_hdr(out, cap, &pos, "Sec-Fetch-User", v ? v : "?1") != 0) return -1;

		v = find_extra_header(extra, extra_count, "Sec-Fetch-Dest", used);
		if (emit_hdr(out, cap, &pos, "Sec-Fetch-Dest", v ? v : sf_dest) != 0) return -1;
	}

	v = find_extra_header(extra, extra_count, "Accept-Encoding", used);
	if (emit_hdr(out, cap, &pos, "Accept-Encoding", v ? v : "gzip, deflate, br, zstd") != 0) return -1;

	v = find_extra_header(extra, extra_count, "Accept-Language", used);
	if (emit_hdr(out, cap, &pos, "Accept-Language", v ? v : accept_lang) != 0) return -1;

	// Append remaining caller-supplied headers (e.g. Cookie, Referer, Content-Type) in caller order.
	for (size_t i = 0; i < extra_count; i++) {
		if (used[i]) continue;
		if (emit_hdr(out, cap, &pos, extra[i].name, extra[i].value) != 0) return -1;
	}

	if (buf_appendf(out, cap, &pos, "\r\n") != 0) return -1;
	if (out_len) *out_len = pos;
	return 0;
}
