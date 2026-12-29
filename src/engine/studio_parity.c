/*
 * src/engine/studio_parity.c - Pure C11 parity helpers matching RobloxStudioBeta.exe
 * (0.578.0.5780566) decompiled contracts from vibeOS's 5 IDA spec documents.
 */
#include "holywisp/studio_parity.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t err_cap, const char *fmt, ...) {
	if (!err || err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, err_cap, fmt, ap);
	va_end(ap);
}

size_t hw_studio_select_graphics_backends(hw_studio_graphics_mode mode, int gl_disable_on_windows,
                                          hw_studio_graphics_mode *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	switch (mode) {
	case HW_STUDIO_GFX_NO_GRAPHICS:
		return 0;
	case HW_STUDIO_GFX_AUTOMATIC: {
		size_t n = 0;
		out[n++] = HW_STUDIO_GFX_D3D11;
		if (!gl_disable_on_windows && n < max_out) {
			out[n++] = HW_STUDIO_GFX_OPENGL;
		}
		return n;
	}
	case HW_STUDIO_GFX_D3D11:
	case HW_STUDIO_GFX_OPENGL:
	case HW_STUDIO_GFX_METAL:
	case HW_STUDIO_GFX_VULKAN:
		out[0] = mode;
		return 1;
	default:
		return 0;
	}
}

void hw_studio_embedded_auth_dialog_size(int parent_w, int parent_h, int *out_w, int *out_h) {
	(void)parent_w;
	int h = (parent_h / 10) * 8;
	if (h < 614) h = 614;
	int w = (h / 10) * 6;
	if (w < 500) w = 500;
	if (out_w) *out_w = w;
	if (out_h) *out_h = h;
}

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_json_escape_str(hw_buf *b, const char *s) {
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (c == '"') {
			if (buf_puts(b, "\\\"") != 0) return -1;
		} else if (c == '\\') {
			if (buf_puts(b, "\\\\") != 0) return -1;
		} else if (c == '\b') {
			if (buf_puts(b, "\\b") != 0) return -1;
		} else if (c == '\f') {
			if (buf_puts(b, "\\f") != 0) return -1;
		} else if (c == '\n') {
			if (buf_puts(b, "\\n") != 0) return -1;
		} else if (c == '\r') {
			if (buf_puts(b, "\\r") != 0) return -1;
		} else if (c == '\t') {
			if (buf_puts(b, "\\t") != 0) return -1;
		} else if (c < 0x20) {
			char esc[8];
			snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
			if (buf_puts(b, esc) != 0) return -1;
		} else {
			if (hw_buf_append_u8(b, c) != 0) return -1;
		}
	}
	return hw_buf_append_u8(b, '"');
}

int hw_studio_oauth_build_envelope(const char *base_url, const char *app_name, uint32_t pid, const char *code,
                                   const char *state, hw_buf *out, char *err, size_t err_cap) {
	if (!base_url || !base_url[0] || !app_name || !app_name[0] || pid == 0 || !code || !code[0] || !state ||
	    !state[0] || !out) {
		set_err(err, err_cap, "invalid arguments to oauth envelope builder");
		return -1;
	}

	char build_id[512];
	int bn = snprintf(build_id, sizeof(build_id), "%s-%s", base_url, app_name);
	if (bn < 0 || (size_t)bn >= sizeof(build_id)) {
		set_err(err, err_cap, "BuildIdentifier too long");
		return -1;
	}

	char pid_str[32];
	snprintf(pid_str, sizeof(pid_str), "%u", (unsigned int)pid);

	hw_buf inner;
	hw_buf_init(&inner);
	if (buf_puts(&inner, "{\"code\":") != 0 || buf_json_escape_str(&inner, code) != 0 ||
	    buf_puts(&inner, ",\"state\":") != 0 || buf_json_escape_str(&inner, state) != 0 ||
	    hw_buf_append_u8(&inner, '}') != 0 || hw_buf_append_u8(&inner, '\0') != 0) {
		hw_buf_free(&inner);
		set_err(err, err_cap, "out of memory building inner Message JSON");
		return -1;
	}

	hw_buf_clear(out);
	int rc = 0;
	if (buf_puts(out, "{\"SchemaVersion\":1,\"BuildIdentifier\":") != 0 || buf_json_escape_str(out, build_id) != 0 ||
	    buf_puts(out, ",\"Event\":\"ExternalLoginFlow\",\"Message\":") != 0 ||
	    buf_json_escape_str(out, (const char *)hw_buf_head(&inner)) != 0 ||
	    buf_puts(out, ",\"ProcessContext\":2,\"Channel\":0,\"ProcessId\":") != 0 ||
	    buf_json_escape_str(out, pid_str) != 0 || hw_buf_append_u8(out, '}') != 0) {
		rc = -1;
		set_err(err, err_cap, "out of memory building outer OAuth envelope");
	}
	hw_buf_free(&inner);
	return rc;
}

typedef struct jp_cur {
	const char *p;
	const char *end;
} jp_cur;

static void jp_skip_ws(jp_cur *c) {
	while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n')) c->p++;
}

static int jp_hex_digit(char ch) {
	if (ch >= '0' && ch <= '9') return ch - '0';
	if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
	return -1;
}

static int jp_parse_string(jp_cur *c, hw_buf *out) {
	jp_skip_ws(c);
	if (c->p >= c->end || *c->p != '"') return -1;
	c->p++;
	hw_buf_clear(out);
	while (c->p < c->end) {
		char ch = *c->p++;
		if (ch == '"') {
			return hw_buf_append_u8(out, '\0');
		}
		if (ch == '\\') {
			if (c->p >= c->end) return -1;
			char esc = *c->p++;
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				if (hw_buf_append_u8(out, (uint8_t)esc) != 0) return -1;
				break;
			case 'b':
				if (hw_buf_append_u8(out, '\b') != 0) return -1;
				break;
			case 'f':
				if (hw_buf_append_u8(out, '\f') != 0) return -1;
				break;
			case 'n':
				if (hw_buf_append_u8(out, '\n') != 0) return -1;
				break;
			case 'r':
				if (hw_buf_append_u8(out, '\r') != 0) return -1;
				break;
			case 't':
				if (hw_buf_append_u8(out, '\t') != 0) return -1;
				break;
			case 'u': {
				if (c->end - c->p < 4) return -1;
				int d0 = jp_hex_digit(c->p[0]);
				int d1 = jp_hex_digit(c->p[1]);
				int d2 = jp_hex_digit(c->p[2]);
				int d3 = jp_hex_digit(c->p[3]);
				if (d0 < 0 || d1 < 0 || d2 < 0 || d3 < 0) return -1;
				c->p += 4;
				uint32_t cp = (uint32_t)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
				if (cp < 0x80) {
					if (hw_buf_append_u8(out, (uint8_t)cp) != 0) return -1;
				} else if (cp < 0x800) {
					if (hw_buf_append_u8(out, (uint8_t)(0xC0 | (cp >> 6))) != 0 ||
					    hw_buf_append_u8(out, (uint8_t)(0x80 | (cp & 0x3F))) != 0) {
						return -1;
					}
				} else {
					if (hw_buf_append_u8(out, (uint8_t)(0xE0 | (cp >> 12))) != 0 ||
					    hw_buf_append_u8(out, (uint8_t)(0x80 | ((cp >> 6) & 0x3F))) != 0 ||
					    hw_buf_append_u8(out, (uint8_t)(0x80 | (cp & 0x3F))) != 0) {
						return -1;
					}
				}
				break;
			}
			default:
				return -1;
			}
		} else if ((unsigned char)ch < 0x20) {
			return -1;
		} else {
			if (hw_buf_append_u8(out, (uint8_t)ch) != 0) return -1;
		}
	}
	return -1;
}

static int jp_parse_uint(jp_cur *c, uint64_t *val_out) {
	jp_skip_ws(c);
	if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
	uint64_t v = 0;
	const char *start = c->p;
	while (c->p < c->end && isdigit((unsigned char)*c->p)) {
		uint64_t d = (uint64_t)(*c->p - '0');
		if (v > (UINT64_MAX - d) / 10) return -1;
		v = v * 10 + d;
		c->p++;
	}
	if (c->p == start) return -1;
	if (c->p < c->end && (*c->p == '.' || *c->p == 'e' || *c->p == 'E')) return -1;
	*val_out = v;
	return 0;
}

static int parse_inner_launch_auth_config(const char *msg_json, size_t msg_len, const char *expected_state,
                                          char *out_code, size_t code_cap, char *err, size_t err_cap) {
	jp_cur c = {msg_json, msg_json + msg_len};
	jp_skip_ws(&c);
	if (c.p >= c.end || *c.p != '{') {
		set_err(err, err_cap, "inner Message must be a JSON object");
		return -1;
	}
	c.p++;

	int has_code = 0;
	int has_state = 0;
	int has_userid = 0;
	char code_buf[512] = "";
	char state_buf[512] = "";

	hw_buf key, val;
	hw_buf_init(&key);
	hw_buf_init(&val);

	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(&c);
		if (c.p >= c.end) {
			set_err(err, err_cap, "unterminated inner Message JSON");
			rc = -1;
			break;
		}
		if (*c.p == '}') {
			c.p++;
			break;
		}
		if (!first) {
			if (*c.p != ',') {
				set_err(err, err_cap, "expected comma in inner Message JSON");
				rc = -1;
				break;
			}
			c.p++;
		}
		first = 0;
		if (jp_parse_string(&c, &key) != 0) {
			set_err(err, err_cap, "invalid key in inner Message JSON");
			rc = -1;
			break;
		}
		jp_skip_ws(&c);
		if (c.p >= c.end || *c.p != ':') {
			set_err(err, err_cap, "expected colon in inner Message JSON");
			rc = -1;
			break;
		}
		c.p++;
		if (jp_parse_string(&c, &val) != 0) {
			set_err(err, err_cap, "inner Message values must be strings");
			rc = -1;
			break;
		}
		const char *k = (const char *)hw_buf_head(&key);
		const char *v = (const char *)hw_buf_head(&val);
		if (strcmp(k, "code") == 0) {
			has_code = 1;
			snprintf(code_buf, sizeof(code_buf), "%s", v);
		} else if (strcmp(k, "state") == 0) {
			has_state = 1;
			snprintf(state_buf, sizeof(state_buf), "%s", v);
		} else if (strcmp(k, "userid") == 0) {
			has_userid = 1;
		} else {
			set_err(err, err_cap, "unknown key '%s' in LaunchAuthConfig", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	hw_buf_free(&val);
	if (rc != 0) return -1;

	jp_skip_ws(&c);
	if (c.p != c.end) {
		set_err(err, err_cap, "trailing bytes in inner Message JSON");
		return -1;
	}
	if (has_userid && (has_code || has_state)) {
		set_err(err, err_cap, "LaunchAuthConfig mismatch: userid cannot be combined with code/state");
		return -1;
	}
	if (!has_code || !has_state || !code_buf[0] || !state_buf[0]) {
		set_err(err, err_cap, "LaunchAuthConfig mode 2 requires non-empty code and state");
		return -1;
	}
	if (expected_state && strcmp(state_buf, expected_state) != 0) {
		set_err(err, err_cap, "OAuth state mismatch");
		return -1;
	}
	if (out_code && code_cap > 0) snprintf(out_code, code_cap, "%s", code_buf);
	return 0;
}

static int is_decimal_str(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		if (!isdigit((unsigned char)*p)) return 0;
	}
	return 1;
}

int hw_studio_oauth_validate_envelope(const char *json, size_t len, const char *expected_build_id,
                                      const char *expected_state, char *out_code, size_t code_cap, char *err,
                                      size_t err_cap) {
	if (!json || len == 0) {
		set_err(err, err_cap, "empty OAuth envelope");
		return -1;
	}
	jp_cur c = {json, json + len};
	jp_skip_ws(&c);
	if (c.p >= c.end || *c.p != '{') {
		set_err(err, err_cap, "OAuth envelope must be a JSON object");
		return -1;
	}
	c.p++;

	int seen_schema = 0, seen_build = 0, seen_event = 0, seen_msg = 0;
	int seen_ctx = 0, seen_chan = 0, seen_pid = 0;
	uint64_t schema_ver = 0, proc_ctx = 0, channel = 0;
	char build_id[512] = "";
	char event_name[128] = "";
	char pid_str[64] = "";
	hw_buf msg_str;
	hw_buf_init(&msg_str);

	hw_buf key, val;
	hw_buf_init(&key);
	hw_buf_init(&val);

	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(&c);
		if (c.p >= c.end) {
			set_err(err, err_cap, "unterminated OAuth envelope JSON");
			rc = -1;
			break;
		}
		if (*c.p == '}') {
			c.p++;
			break;
		}
		if (!first) {
			if (*c.p != ',') {
				set_err(err, err_cap, "expected comma in OAuth envelope");
				rc = -1;
				break;
			}
			c.p++;
		}
		first = 0;
		if (jp_parse_string(&c, &key) != 0) {
			set_err(err, err_cap, "invalid key in OAuth envelope");
			rc = -1;
			break;
		}
		jp_skip_ws(&c);
		if (c.p >= c.end || *c.p != ':') {
			set_err(err, err_cap, "expected colon in OAuth envelope");
			rc = -1;
			break;
		}
		c.p++;

		const char *k = (const char *)hw_buf_head(&key);
		if (strcmp(k, "SchemaVersion") == 0) {
			if (jp_parse_uint(&c, &schema_ver) != 0) {
				set_err(err, err_cap, "SchemaVersion must be an integer");
				rc = -1;
				break;
			}
			seen_schema = 1;
		} else if (strcmp(k, "ProcessContext") == 0) {
			if (jp_parse_uint(&c, &proc_ctx) != 0) {
				set_err(err, err_cap, "ProcessContext must be an integer");
				rc = -1;
				break;
			}
			seen_ctx = 1;
		} else if (strcmp(k, "Channel") == 0) {
			if (jp_parse_uint(&c, &channel) != 0) {
				set_err(err, err_cap, "Channel must be an integer");
				rc = -1;
				break;
			}
			seen_chan = 1;
		} else if (strcmp(k, "BuildIdentifier") == 0) {
			if (jp_parse_string(&c, &val) != 0) {
				set_err(err, err_cap, "BuildIdentifier must be a string");
				rc = -1;
				break;
			}
			snprintf(build_id, sizeof(build_id), "%s", (const char *)hw_buf_head(&val));
			seen_build = 1;
		} else if (strcmp(k, "Event") == 0) {
			if (jp_parse_string(&c, &val) != 0) {
				set_err(err, err_cap, "Event must be a string");
				rc = -1;
				break;
			}
			snprintf(event_name, sizeof(event_name), "%s", (const char *)hw_buf_head(&val));
			seen_event = 1;
		} else if (strcmp(k, "Message") == 0) {
			if (jp_parse_string(&c, &msg_str) != 0) {
				set_err(err, err_cap, "Message must be a JSON string");
				rc = -1;
				break;
			}
			seen_msg = 1;
		} else if (strcmp(k, "ProcessId") == 0) {
			if (jp_parse_string(&c, &val) != 0) {
				set_err(err, err_cap, "ProcessId must be a string");
				rc = -1;
				break;
			}
			snprintf(pid_str, sizeof(pid_str), "%s", (const char *)hw_buf_head(&val));
			seen_pid = 1;
		} else {
			set_err(err, err_cap, "unexpected envelope key '%s'", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	hw_buf_free(&val);

	if (rc == 0) {
		jp_skip_ws(&c);
		if (c.p != c.end) {
			set_err(err, err_cap, "trailing bytes in OAuth envelope");
			rc = -1;
		} else if (!seen_schema || !seen_build || !seen_event || !seen_msg || !seen_ctx || !seen_chan || !seen_pid) {
			set_err(err, err_cap, "missing required envelope key");
			rc = -1;
		} else if (schema_ver != 1) {
			set_err(err, err_cap, "SchemaVersion must equal 1");
			rc = -1;
		} else if (expected_build_id && strcmp(build_id, expected_build_id) != 0) {
			set_err(err, err_cap, "BuildIdentifier mismatch");
			rc = -1;
		} else if (strcmp(event_name, "ExternalLoginFlow") != 0) {
			set_err(err, err_cap, "Event must equal ExternalLoginFlow");
			rc = -1;
		} else if (proc_ctx != 2) {
			set_err(err, err_cap, "ProcessContext must equal 2");
			rc = -1;
		} else if (!is_decimal_str(pid_str)) {
			set_err(err, err_cap, "ProcessId must be a base-10 integer string");
			rc = -1;
		} else {
			size_t mlen = hw_buf_avail(&msg_str);
			if (mlen > 0) mlen--; // exclude NUL terminator added by jp_parse_string
			rc = parse_inner_launch_auth_config((const char *)hw_buf_head(&msg_str), mlen, expected_state, out_code,
			                                    code_cap, err, err_cap);
		}
	}
	hw_buf_free(&msg_str);
	return rc;
}

static int tag_matches(const char *name, size_t nlen, const char *want) {
	size_t wlen = strlen(want);
	return nlen == wlen && memcmp(name, want, wlen) == 0;
}

static char *read_file_all(const char *path, size_t max_bytes, size_t *out_len, char *err, size_t err_cap) {
	FILE *f = fopen(path, "rb");
	if (!f) {
		set_err(err, err_cap, "open %s failed: %s", path, strerror(errno));
		return NULL;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		set_err(err, err_cap, "fseek failed on %s", path);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > max_bytes || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		set_err(err, err_cap, "invalid file size for %s", path);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		set_err(err, err_cap, "out of memory reading %s", path);
		return NULL;
	}
	size_t got = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[got] = '\0';
	if (out_len) *out_len = got;
	return buf;
}

static const char *xml_find_tag_end(const char *p, const char *end) {
	char quote = 0;
	while (p < end) {
		char ch = *p;
		if (quote) {
			if (ch == quote) quote = 0;
		} else if (ch == '"' || ch == '\'') {
			quote = ch;
		} else if (ch == '>') {
			return p;
		}
		p++;
	}
	return NULL;
}

static int xml_attr_equals(const char *p, const char *end, const char *attr_name, const char *want_val) {
	size_t alen = strlen(attr_name);
	size_t wlen = strlen(want_val);
	while (p < end) {
		while (p < end && isspace((unsigned char)*p)) p++;
		if (p >= end || *p == '/' || *p == '>') break;

		const char *ns = p;
		while (p < end && !isspace((unsigned char)*p) && *p != '=' && *p != '/' && *p != '>') p++;
		size_t nlen = (size_t)(p - ns);

		while (p < end && isspace((unsigned char)*p)) p++;
		if (p >= end || *p != '=') continue;
		p++;
		while (p < end && isspace((unsigned char)*p)) p++;
		if (p >= end || (*p != '"' && *p != '\'')) continue;

		char q = *p++;
		const char *vs = p;
		while (p < end && *p != q) p++;
		size_t vlen = (size_t)(p - vs);
		if (p < end && *p == q) p++;

		if (nlen == alen && memcmp(ns, attr_name, alen) == 0 && vlen == wlen && memcmp(vs, want_val, wlen) == 0) {
			return 1;
		}
	}
	return 0;
}

static int jp_skip_value(jp_cur *c, int depth) {
	if (depth > 64) return -1;
	jp_skip_ws(c);
	if (c->p >= c->end) return -1;
	char ch = *c->p;
	if (ch == '"') {
		hw_buf tmp;
		hw_buf_init(&tmp);
		int rc = jp_parse_string(c, &tmp);
		hw_buf_free(&tmp);
		return rc;
	}
	if (ch == '{') {
		c->p++;
		int first = 1;
		hw_buf key;
		hw_buf_init(&key);
		for (;;) {
			jp_skip_ws(c);
			if (c->p >= c->end) {
				hw_buf_free(&key);
				return -1;
			}
			if (*c->p == '}') {
				c->p++;
				hw_buf_free(&key);
				return 0;
			}
			if (!first) {
				if (*c->p != ',') {
					hw_buf_free(&key);
					return -1;
				}
				c->p++;
			}
			first = 0;
			if (jp_parse_string(c, &key) != 0) {
				hw_buf_free(&key);
				return -1;
			}
			jp_skip_ws(c);
			if (c->p >= c->end || *c->p != ':') {
				hw_buf_free(&key);
				return -1;
			}
			c->p++;
			if (jp_skip_value(c, depth + 1) != 0) {
				hw_buf_free(&key);
				return -1;
			}
		}
	}
	if (ch == '[') {
		c->p++;
		int first = 1;
		for (;;) {
			jp_skip_ws(c);
			if (c->p >= c->end) return -1;
			if (*c->p == ']') {
				c->p++;
				return 0;
			}
			if (!first) {
				if (*c->p != ',') return -1;
				c->p++;
			}
			first = 0;
			if (jp_skip_value(c, depth + 1) != 0) return -1;
		}
	}
	if (c->end - c->p >= 4 && memcmp(c->p, "true", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (c->end - c->p >= 5 && memcmp(c->p, "false", 5) == 0) {
		c->p += 5;
		return 0;
	}
	if (c->end - c->p >= 4 && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		return 0;
	}
	if (ch == '-' || isdigit((unsigned char)ch)) {
		if (*c->p == '-') c->p++;
		if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
		while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
		if (c->p < c->end && *c->p == '.') {
			c->p++;
			if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
			while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
		}
		if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
			c->p++;
			if (c->p < c->end && (*c->p == '+' || *c->p == '-')) c->p++;
			if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return -1;
			while (c->p < c->end && isdigit((unsigned char)*c->p)) c->p++;
		}
		return 0;
	}
	return -1;
}

int hw_studio_ribbon_inspect_xml(const char *xml_path, hw_studio_ribbon_stats *out, char *err, size_t err_cap) {
	if (!xml_path || !xml_path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ribbon XML inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(xml_path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	int in_qab = 0;
	int in_sys_popup = 0;
	int sys_popup_depth = 0;
	const char *p = buf;
	const char *end = buf + got;

	while (p < end) {
		const char *lt = memchr(p, '<', (size_t)(end - p));
		if (!lt) break;
		if (end - lt >= 4 && memcmp(lt, "<!--", 4) == 0) {
			const char *ce = strstr(lt + 4, "-->");
			p = ce ? (ce + 3) : end;
			continue;
		}
		if (lt + 1 >= end) break;
		if (lt[1] == '?' || lt[1] == '!') {
			const char *gt = memchr(lt + 2, '>', (size_t)(end - (lt + 2)));
			p = gt ? (gt + 1) : end;
			continue;
		}
		int is_close = (lt[1] == '/');
		const char *ns = is_close ? (lt + 2) : (lt + 1);
		const char *ne = ns;
		while (ne < end && (isalnum((unsigned char)*ne) || *ne == '_' || *ne == ':' || *ne == '-')) ne++;
		size_t nlen = (size_t)(ne - ns);

		const char *gt = xml_find_tag_end(ne, end);
		if (!gt) break;
		int self_close = (gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "QuickAccessBar")) in_qab = 0;
			if (tag_matches(ns, nlen, "SystemPopup")) {
				in_sys_popup = 0;
				sys_popup_depth = 0;
			} else if (in_sys_popup && sys_popup_depth > 0) {
				sys_popup_depth--;
			}
		} else {
			if (tag_matches(ns, nlen, "TabPage")) {
				out->tabs++;
			} else if (tag_matches(ns, nlen, "Group")) {
				out->groups++;
			} else if (tag_matches(ns, nlen, "QuickAccessBar")) {
				if (!self_close) in_qab = 1;
			} else if (tag_matches(ns, nlen, "SystemPopup")) {
				if (!self_close) {
					in_sys_popup = 1;
					sys_popup_depth = 0;
				}
			} else if (in_qab && tag_matches(ns, nlen, "addaction")) {
				out->quick_access_items++;
			} else if (in_sys_popup) {
				if (sys_popup_depth == 0) out->system_button_items++;
				if (!self_close) sys_popup_depth++;
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}

int hw_studio_system_menu_inspect_xml(const char *path, hw_studio_system_menu_stats *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to system menu XML inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;

	while (p < end) {
		const char *lt = memchr(p, '<', (size_t)(end - p));
		if (!lt) break;
		if (end - lt >= 4 && memcmp(lt, "<!--", 4) == 0) {
			const char *ce = strstr(lt + 4, "-->");
			p = ce ? (ce + 3) : end;
			continue;
		}
		if (end - lt >= 9 && memcmp(lt, "<![CDATA[", 9) == 0) {
			const char *ce = strstr(lt + 9, "]]>");
			p = ce ? (ce + 3) : end;
			continue;
		}
		if (lt + 1 >= end) break;
		if (lt[1] == '?' || lt[1] == '!') {
			const char *gt = xml_find_tag_end(lt + 2, end);
			p = gt ? (gt + 1) : end;
			continue;
		}
		int is_close = (lt[1] == '/');
		const char *ns = is_close ? (lt + 2) : (lt + 1);
		const char *ne = ns;
		while (ne < end && (isalnum((unsigned char)*ne) || *ne == '_' || *ne == ':' || *ne == '-')) ne++;
		size_t nlen = (size_t)(ne - ns);

		const char *gt = xml_find_tag_end(ne, end);
		if (!gt) break;

		if (!is_close) {
			if (tag_matches(ns, nlen, "Menu")) {
				out->menus++;
			} else if (tag_matches(ns, nlen, "SubMenu")) {
				out->submenus++;
			} else if (tag_matches(ns, nlen, "Action")) {
				out->actions++;
			} else if (tag_matches(ns, nlen, "Separator")) {
				out->separators++;
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}

static int parse_oauth2_global_object(jp_cur *c, hw_studio_oauth2_config *out, int *got_client, int *got_meta,
                                      char *err, size_t err_cap) {
	jp_skip_ws(c);
	if (c->p >= c->end || *c->p != '{') {
		set_err(err, err_cap, "OAuth2Config Global distributor must be a JSON object");
		return -1;
	}
	c->p++;

	hw_buf key, val;
	hw_buf_init(&key);
	hw_buf_init(&val);

	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(c);
		if (c->p >= c->end) {
			set_err(err, err_cap, "unterminated Global distributor object");
			rc = -1;
			break;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		if (!first) {
			if (*c->p != ',') {
				set_err(err, err_cap, "expected comma in Global distributor object");
				rc = -1;
				break;
			}
			c->p++;
		}
		first = 0;
		if (jp_parse_string(c, &key) != 0) {
			set_err(err, err_cap, "invalid key in Global distributor object");
			rc = -1;
			break;
		}
		jp_skip_ws(c);
		if (c->p >= c->end || *c->p != ':') {
			set_err(err, err_cap, "expected colon in Global distributor object");
			rc = -1;
			break;
		}
		c->p++;

		const char *k = (const char *)hw_buf_head(&key);
		if (strcmp(k, "clientId") == 0) {
			if (jp_parse_string(c, &val) != 0) {
				set_err(err, err_cap, "Global.clientId must be a string");
				rc = -1;
				break;
			}
			const char *v = (const char *)hw_buf_head(&val);
			if (strlen(v) >= sizeof(out->client_id)) {
				set_err(err, err_cap, "Global.clientId exceeds buffer");
				rc = -1;
				break;
			}
			snprintf(out->client_id, sizeof(out->client_id), "%s", v);
			*got_client = 1;
		} else if (strcmp(k, "metadataUrl") == 0) {
			if (jp_parse_string(c, &val) != 0) {
				set_err(err, err_cap, "Global.metadataUrl must be a string");
				rc = -1;
				break;
			}
			const char *v = (const char *)hw_buf_head(&val);
			if (strlen(v) >= sizeof(out->metadata_url)) {
				set_err(err, err_cap, "Global.metadataUrl exceeds buffer");
				rc = -1;
				break;
			}
			snprintf(out->metadata_url, sizeof(out->metadata_url), "%s", v);
			*got_meta = 1;
		} else if (jp_skip_value(c, 0) != 0) {
			set_err(err, err_cap, "invalid value for Global.%s", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	hw_buf_free(&val);
	return rc;
}

static int parse_oauth2_distributors_object(jp_cur *c, hw_studio_oauth2_config *out, int *got_global, int *got_client,
                                            int *got_meta, char *err, size_t err_cap) {
	jp_skip_ws(c);
	if (c->p >= c->end || *c->p != '{') {
		set_err(err, err_cap, "OAuth2Config distributors must be a JSON object");
		return -1;
	}
	c->p++;

	hw_buf key;
	hw_buf_init(&key);

	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(c);
		if (c->p >= c->end) {
			set_err(err, err_cap, "unterminated distributors object");
			rc = -1;
			break;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		if (!first) {
			if (*c->p != ',') {
				set_err(err, err_cap, "expected comma in distributors object");
				rc = -1;
				break;
			}
			c->p++;
		}
		first = 0;
		if (jp_parse_string(c, &key) != 0) {
			set_err(err, err_cap, "invalid key in distributors object");
			rc = -1;
			break;
		}
		jp_skip_ws(c);
		if (c->p >= c->end || *c->p != ':') {
			set_err(err, err_cap, "expected colon in distributors object");
			rc = -1;
			break;
		}
		c->p++;

		const char *k = (const char *)hw_buf_head(&key);
		if (strcmp(k, "Global") == 0) {
			*got_global = 1;
			if (parse_oauth2_global_object(c, out, got_client, got_meta, err, err_cap) != 0) {
				rc = -1;
				break;
			}
		} else if (jp_skip_value(c, 0) != 0) {
			set_err(err, err_cap, "invalid distributor '%s'", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	return rc;
}

int hw_studio_oauth2_config_inspect_json(const char *path, hw_studio_oauth2_config *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to OAuth2Config JSON inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 1 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	jp_cur c = {buf, buf + got};
	jp_skip_ws(&c);
	if (c.p >= c.end || *c.p != '{') {
		free(buf);
		set_err(err, err_cap, "OAuth2Config must be a JSON object");
		return -1;
	}
	c.p++;

	hw_buf key;
	hw_buf_init(&key);

	int got_dist = 0;
	int got_global = 0;
	int got_client = 0;
	int got_meta = 0;
	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(&c);
		if (c.p >= c.end) {
			set_err(err, err_cap, "unterminated OAuth2Config JSON");
			rc = -1;
			break;
		}
		if (*c.p == '}') {
			c.p++;
			break;
		}
		if (!first) {
			if (*c.p != ',') {
				set_err(err, err_cap, "expected comma in OAuth2Config JSON");
				rc = -1;
				break;
			}
			c.p++;
		}
		first = 0;
		if (jp_parse_string(&c, &key) != 0) {
			set_err(err, err_cap, "invalid key in OAuth2Config JSON");
			rc = -1;
			break;
		}
		jp_skip_ws(&c);
		if (c.p >= c.end || *c.p != ':') {
			set_err(err, err_cap, "expected colon in OAuth2Config JSON");
			rc = -1;
			break;
		}
		c.p++;

		const char *k = (const char *)hw_buf_head(&key);
		if (strcmp(k, "distributors") == 0) {
			got_dist = 1;
			if (parse_oauth2_distributors_object(&c, out, &got_global, &got_client, &got_meta, err, err_cap) != 0) {
				rc = -1;
				break;
			}
		} else if (jp_skip_value(&c, 0) != 0) {
			set_err(err, err_cap, "invalid value for OAuth2Config.%s", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	if (rc == 0) {
		jp_skip_ws(&c);
		if (c.p != c.end) {
			set_err(err, err_cap, "trailing bytes in OAuth2Config JSON");
			rc = -1;
		} else if (!got_dist || !got_global) {
			set_err(err, err_cap, "OAuth2Config missing distributors.Global");
			rc = -1;
		} else if (!got_client || !out->client_id[0] || !got_meta || !out->metadata_url[0]) {
			set_err(err, err_cap, "OAuth2Config distributors.Global missing clientId or metadataUrl");
			rc = -1;
		}
	}
	free(buf);
	return rc;
}

int hw_studio_reflection_metadata_inspect_xml(const char *path, hw_studio_reflection_stats *out, char *err,
                                              size_t err_cap) {
	if (!path || !path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ReflectionMetadata XML inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;

	while (p < end) {
		const char *lt = memchr(p, '<', (size_t)(end - p));
		if (!lt) break;
		if (end - lt >= 4 && memcmp(lt, "<!--", 4) == 0) {
			const char *ce = strstr(lt + 4, "-->");
			p = ce ? (ce + 3) : end;
			continue;
		}
		if (end - lt >= 9 && memcmp(lt, "<![CDATA[", 9) == 0) {
			const char *ce = strstr(lt + 9, "]]>");
			p = ce ? (ce + 3) : end;
			continue;
		}
		if (lt + 1 >= end) break;
		if (lt[1] == '?' || lt[1] == '!') {
			const char *gt = xml_find_tag_end(lt + 2, end);
			p = gt ? (gt + 1) : end;
			continue;
		}
		int is_close = (lt[1] == '/');
		const char *ns = is_close ? (lt + 2) : (lt + 1);
		const char *ne = ns;
		while (ne < end && (isalnum((unsigned char)*ne) || *ne == '_' || *ne == ':' || *ne == '-')) ne++;
		size_t nlen = (size_t)(ne - ns);

		const char *gt = xml_find_tag_end(ne, end);
		if (!gt) break;

		if (!is_close) {
			if (tag_matches(ns, nlen, "Item")) {
				if (xml_attr_equals(ne, gt, "class", "ReflectionMetadataClass")) {
					out->classes++;
				}
			} else if (xml_attr_equals(ne, gt, "name", "ExplorerImageIndex")) {
				out->explorer_image_indices++;
			} else if (xml_attr_equals(ne, gt, "name", "PreferredParent")) {
				out->preferred_parents++;
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}
