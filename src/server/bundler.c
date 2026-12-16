/*
 * server/bundler.c - Native C11 frontend build, watch/HMR, and preview engine.
 */
#include "bundler.h"

#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/sha256.h"

#include "dev_hmr.h"
#include "site.h"
#include "tsx.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#ifdef __linux__
#include <sys/inotify.h>
#endif

#define BUNDLE_MAX_FILES 2048

typedef struct bundle_map_entry {
	char orig[256];
	char hashed[288];
	char sha256_hex[65];
	size_t size;
	int is_hashed;
} bundle_map_entry;

void hw_bundle_opts_defaults(hw_bundle_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->src_dir = ".";
	opts->out_dir = "dist";
	opts->minify = 1;
	opts->hash_assets = 1;
	opts->precompress = 1;
	opts->port = 0;
}

int hw_minify_css(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	int in_str = 0;
	int prev_space = 0;
	for (size_t i = 0; i < in_len; i++) {
		uint8_t c = in[i];
		if (in_str) {
			if (o >= out_cap) return -1;
			out[o++] = c;
			if (c == '\\' && i + 1 < in_len) {
				if (o >= out_cap) return -1;
				out[o++] = in[++i];
			} else if (c == (uint8_t)in_str) {
				in_str = 0;
			}
			continue;
		}
		if (c == '"' || c == '\'') {
			in_str = c;
			prev_space = 0;
			if (o >= out_cap) return -1;
			out[o++] = c;
			continue;
		}
		if (c == '/' && i + 1 < in_len && in[i + 1] == '*') {
			i += 2;
			while (i + 1 < in_len && !(in[i] == '*' && in[i + 1] == '/')) i++;
			if (i + 1 < in_len) i++;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
			prev_space = 1;
			continue;
		}
		int punct = (c == '{' || c == '}' || c == ':' || c == ';' || c == ',' || c == '>');
		if (prev_space && o > 0 && !punct) {
			uint8_t last = out[o - 1];
			int last_punct = (last == '{' || last == '}' || last == ':' || last == ';' || last == ',' || last == '>');
			if (!last_punct) {
				if (o >= out_cap) return -1;
				out[o++] = ' ';
			}
		}
		prev_space = 0;
		if (o >= out_cap) return -1;
		out[o++] = c;
	}
	*out_len = o;
	return 0;
}

static int js_is_ident_char(uint8_t c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$';
}

static int js_prev_allows_regex(const uint8_t *out, size_t o) {
	size_t k = o;
	while (k > 0 && (out[k - 1] == ' ' || out[k - 1] == '\t' || out[k - 1] == '\n' || out[k - 1] == '\r')) k--;
	if (k == 0) return 1;
	uint8_t last = out[k - 1];
	if (last == '(' || last == '[' || last == '{' || last == '}' || last == ',' || last == ';' || last == ':' ||
	    last == '=' || last == '!' || last == '?' || last == '&' || last == '|' || last == '^' || last == '~' ||
	    last == '*' || last == '%' || last == '<' || last == '>') {
		return 1;
	}
	if (last == '+' || last == '-') {
		// ++ / -- are postfix or prefix; treat doubled operator as non-regex to avoid misparsing x++ / 2.
		if (k >= 2 && out[k - 2] == last) return 0;
		return 1;
	}
	if (js_is_ident_char(last)) {
		size_t start = k - 1;
		while (start > 0 && js_is_ident_char(out[start - 1])) start--;
		size_t len = k - start;
		const char *tok = (const char *)(out + start);
		static const char *const kws[] = {"return", "case", "throw", "in", "of",    "typeof", "void",
		                                  "delete", "new",  "else",  "do", "yield", "await"};
		for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); i++) {
			if (strlen(kws[i]) == len && memcmp(tok, kws[i], len) == 0) return 1;
		}
		return 0;
	}
	return 0;
}

int hw_minify_js(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	int in_str = 0;
	int line_start = 1;
	for (size_t i = 0; i < in_len; i++) {
		uint8_t c = in[i];
		if (in_str) {
			if (o >= out_cap) return -1;
			out[o++] = c;
			if (c == '\\' && i + 1 < in_len) {
				if (o >= out_cap) return -1;
				out[o++] = in[++i];
			} else if (c == (uint8_t)in_str) {
				in_str = 0;
			}
			continue;
		}
		if (c == '"' || c == '\'' || c == '`') {
			in_str = c;
			line_start = 0;
			if (o >= out_cap) return -1;
			out[o++] = c;
			continue;
		}
		// Block comment /* ... */
		if (c == '/' && i + 1 < in_len && in[i + 1] == '*') {
			i += 2;
			while (i + 1 < in_len && !(in[i] == '*' && in[i + 1] == '/')) i++;
			if (i + 1 < in_len) i++;
			if (o > 0 && out[o - 1] != ' ' && out[o - 1] != '\t' && out[o - 1] != '\n' && out[o - 1] != '\r' &&
			    o < out_cap) {
				out[o++] = ' ';
			}
			continue;
		}
		// Line comment // ... (avoid stripping inside URLs like https://)
		if (c == '/' && i + 1 < in_len && in[i + 1] == '/' && (o == 0 || out[o - 1] != ':')) {
			i += 2;
			while (i < in_len && in[i] != '\n') i++;
			if (i < in_len && in[i] == '\n' && !line_start) {
				if (o >= out_cap) return -1;
				out[o++] = '\n';
				line_start = 1;
			}
			continue;
		}
		// Regex literal /pattern/flags (preserve verbatim, including escaped \/ and [...] classes).
		if (c == '/' && js_prev_allows_regex(out, o)) {
			size_t j = i + 1;
			int in_class = 0;
			int closed = 0;
			while (j < in_len && in[j] != '\n' && in[j] != '\r') {
				if (in[j] == '\\' && j + 1 < in_len) {
					j += 2;
					continue;
				}
				if (in[j] == '[') {
					in_class = 1;
				} else if (in[j] == ']') {
					in_class = 0;
				} else if (in[j] == '/' && !in_class) {
					closed = 1;
					j++;
					break;
				}
				j++;
			}
			if (closed) {
				while (j < in_len && ((in[j] >= 'a' && in[j] <= 'z') || (in[j] >= 'A' && in[j] <= 'Z'))) j++;
				size_t rlen = j - i;
				if (o + rlen > out_cap) return -1;
				memcpy(out + o, in + i, rlen);
				o += rlen;
				i = j - 1;
				line_start = 0;
				continue;
			}
		}
		if (c == '\r') continue;
		if (c == '\n') {
			if (!line_start) {
				while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t')) o--;
				if (o >= out_cap) return -1;
				out[o++] = '\n';
				line_start = 1;
			}
			continue;
		}
		if (line_start && (c == ' ' || c == '\t')) continue;
		line_start = 0;
		if (o >= out_cap) return -1;
		out[o++] = c;
	}
	*out_len = o;
	return 0;
}

static int html_is_ws(uint8_t c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static uint8_t ascii_lower(uint8_t c) {
	return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

static int html_tag_eq(const uint8_t *p, size_t len, const char *name) {
	size_t nlen = strlen(name);
	if (len != nlen) return 0;
	for (size_t i = 0; i < len; i++) {
		if (ascii_lower(p[i]) != (uint8_t)name[i]) return 0;
	}
	return 1;
}

static int html_find_close_tag(const uint8_t *in, size_t in_len, size_t start, const char *tag_name,
                               size_t *close_start, size_t *close_end) {
	size_t tlen = strlen(tag_name);
	for (size_t i = start; i + 2 + tlen < in_len; i++) {
		if (in[i] == '<' && in[i + 1] == '/' && html_tag_eq(in + i + 2, tlen, tag_name)) {
			size_t j = i + 2 + tlen;
			while (j < in_len && html_is_ws(in[j])) j++;
			if (j < in_len && in[j] == '>') {
				*close_start = i;
				*close_end = j + 1;
				return 1;
			}
		}
	}
	return 0;
}

static int html_script_is_js(const uint8_t *tag, size_t tag_len) {
	// Search for a type= attribute (case-insensitive); absent means classic JS.
	for (size_t i = 0; i + 5 < tag_len; i++) {
		if ((i == 0 || html_is_ws(tag[i - 1])) && ascii_lower(tag[i]) == 't' && ascii_lower(tag[i + 1]) == 'y' &&
		    ascii_lower(tag[i + 2]) == 'p' && ascii_lower(tag[i + 3]) == 'e') {
			size_t j = i + 4;
			while (j < tag_len && html_is_ws(tag[j])) j++;
			if (j >= tag_len || tag[j] != '=') continue;
			j++;
			while (j < tag_len && html_is_ws(tag[j])) j++;
			uint8_t quote = 0;
			if (j < tag_len && (tag[j] == '"' || tag[j] == '\'')) quote = tag[j++];
			size_t vstart = j;
			while (j < tag_len && (quote ? tag[j] != quote : (!html_is_ws(tag[j]) && tag[j] != '>'))) j++;
			size_t vlen = j - vstart;
			if (vlen == 0) return 1;
			if (html_tag_eq(tag + vstart, vlen, "module") || html_tag_eq(tag + vstart, vlen, "text/javascript") ||
			    html_tag_eq(tag + vstart, vlen, "application/javascript") ||
			    html_tag_eq(tag + vstart, vlen, "text/ecmascript") ||
			    html_tag_eq(tag + vstart, vlen, "application/ecmascript")) {
				return 1;
			}
			return 0;
		}
	}
	return 1;
}

int hw_minify_html(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out || !out_len) return -1;
	size_t o = 0;
	size_t i = 0;
	while (i < in_len) {
		// HTML comments <!-- ... --> (keep conditional comments <!--[if ...)
		if (i + 4 <= in_len && memcmp(in + i, "<!--", 4) == 0) {
			int is_cond = (i + 7 <= in_len && memcmp(in + i + 4, "[if", 3) == 0);
			size_t end = i + 4;
			while (end + 3 <= in_len && memcmp(in + end, "-->", 3) != 0) end++;
			if (end + 3 <= in_len) {
				end += 3;
			} else {
				end = in_len;
			}
			if (is_cond) {
				size_t clen = end - i;
				if (o + clen > out_cap) return -1;
				memcpy(out + o, in + i, clen);
				o += clen;
			}
			i = end;
			continue;
		}
		// HTML tag <...>
		if (in[i] == '<') {
			size_t tag_start = i;
			size_t j = i + 1;
			uint8_t quote = 0;
			while (j < in_len) {
				if (quote) {
					if (in[j] == quote) quote = 0;
				} else {
					if (in[j] == '"' || in[j] == '\'') {
						quote = in[j];
					} else if (in[j] == '>') {
						break;
					}
				}
				j++;
			}
			if (j >= in_len) {
				size_t rem = in_len - i;
				if (o + rem > out_cap) return -1;
				memcpy(out + o, in + i, rem);
				o += rem;
				break;
			}
			size_t tag_end = j + 1;
			// Identify tag name.
			size_t ns = tag_start + 1;
			int is_close = 0;
			if (ns < tag_end && in[ns] == '/') {
				is_close = 1;
				ns++;
			}
			size_t ne = ns;
			while (ne < tag_end - 1 && !html_is_ws(in[ne]) && in[ne] != '/' && in[ne] != '>') ne++;
			int self_close = (j > tag_start + 1 && in[j - 1] == '/');

			// Emit tag with normalized whitespace outside quoted attributes.
			quote = 0;
			int prev_ws = 0;
			for (size_t k = tag_start; k < tag_end; k++) {
				uint8_t c = in[k];
				if (quote) {
					if (c == quote) quote = 0;
					if (o >= out_cap) return -1;
					out[o++] = c;
					continue;
				}
				if (c == '"' || c == '\'') {
					if (prev_ws && o > 0 && out[o - 1] != '=' && out[o - 1] != '<') {
						if (o >= out_cap) return -1;
						out[o++] = ' ';
					}
					prev_ws = 0;
					quote = c;
					if (o >= out_cap) return -1;
					out[o++] = c;
					continue;
				}
				if (html_is_ws(c)) {
					prev_ws = 1;
					continue;
				}
				if (prev_ws && c != '>' && !(c == '/' && k + 1 < tag_end && in[k + 1] == '>') && o > 0 &&
				    out[o - 1] != '<' && out[o - 1] != '=') {
					if (o >= out_cap) return -1;
					out[o++] = ' ';
				}
				prev_ws = 0;
				if (o >= out_cap) return -1;
				out[o++] = c;
			}
			i = tag_end;

			if (!is_close && !self_close && ne > ns) {
				const uint8_t *tname = in + ns;
				size_t tlen = ne - ns;
				const char *raw_tag = NULL;
				int mode = 0; // 1 = verbatim, 2 = css, 3 = js
				if (html_tag_eq(tname, tlen, "pre")) {
					raw_tag = "pre";
					mode = 1;
				} else if (html_tag_eq(tname, tlen, "textarea")) {
					raw_tag = "textarea";
					mode = 1;
				} else if (html_tag_eq(tname, tlen, "code")) {
					raw_tag = "code";
					mode = 1;
				} else if (html_tag_eq(tname, tlen, "style")) {
					raw_tag = "style";
					mode = 2;
				} else if (html_tag_eq(tname, tlen, "script")) {
					raw_tag = "script";
					mode = html_script_is_js(in + tag_start, tag_end - tag_start) ? 3 : 1;
				}
				if (raw_tag) {
					size_t cs = 0, ce = 0;
					if (html_find_close_tag(in, in_len, i, raw_tag, &cs, &ce)) {
						size_t inner_len = cs - i;
						if (mode == 2 && inner_len > 0) {
							size_t ml = 0;
							if (hw_minify_css(in + i, inner_len, out + o, out_cap - o, &ml) == 0) {
								o += ml;
							} else {
								if (o + inner_len > out_cap) return -1;
								memcpy(out + o, in + i, inner_len);
								o += inner_len;
							}
						} else if (mode == 3 && inner_len > 0) {
							size_t ml = 0;
							if (hw_minify_js(in + i, inner_len, out + o, out_cap - o, &ml) == 0) {
								o += ml;
							} else {
								if (o + inner_len > out_cap) return -1;
								memcpy(out + o, in + i, inner_len);
								o += inner_len;
							}
						} else if (inner_len > 0) {
							if (o + inner_len > out_cap) return -1;
							memcpy(out + o, in + i, inner_len);
							o += inner_len;
						}
						size_t clen = ce - cs;
						if (o + clen > out_cap) return -1;
						memcpy(out + o, in + cs, clen);
						o += clen;
						i = ce;
					}
				}
			}
			continue;
		}
		// Whitespace run outside tags.
		if (html_is_ws(in[i])) {
			int had_nl = 0;
			while (i < in_len && html_is_ws(in[i])) {
				if (in[i] == '\n' || in[i] == '\r') had_nl = 1;
				i++;
			}
			if (o == 0 || i >= in_len) continue;
			if (had_nl && out[o - 1] == '>' && in[i] == '<') continue;
			if (o >= out_cap) return -1;
			out[o++] = ' ';
			continue;
		}
		if (o >= out_cap) return -1;
		out[o++] = in[i++];
	}
	*out_len = o;
	return 0;
}

static int mkdir_p(const char *path) {
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int has_ext(const char *name, const char *ext) {
	size_t nl = strlen(name), el = strlen(ext);
	return nl > el && strcasecmp(name + nl - el, ext) == 0;
}

static int should_skip_name(const char *name) {
	if (name[0] == '.') return 1;
	if (strcmp(name, "node_modules") == 0 || strcmp(name, "dist") == 0) return 1;
	if (has_ext(name, ".map") || has_ext(name, ".d.ts")) return 1;
	return 0;
}

static int should_hash_file(const char *rel) {
	if (strcmp(rel, "sw.js") == 0 || strstr(rel, "/sw.js") != NULL) return 0;
	return has_ext(rel, ".js") || has_ext(rel, ".mjs") || has_ext(rel, ".jsx") || has_ext(rel, ".ts") ||
	       has_ext(rel, ".tsx") || has_ext(rel, ".css") || has_ext(rel, ".wasm");
}

static void sha256_hex(const uint8_t *data, size_t len, char out65[65]) {
	static const char hex[] = "0123456789abcdef";
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out65[i * 2] = hex[digest[i] >> 4];
		out65[i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	out65[64] = '\0';
}

static int read_entire_file(const char *path, uint8_t **buf_out, size_t *len_out) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	long sz = ftell(f);
	if (sz < 0 || sz > 64L * 1024L * 1024L) {
		fclose(f);
		return -1;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return -1;
	}
	uint8_t *buf = calloc((size_t)sz + 1, 1);
	if (!buf) {
		fclose(f);
		return -1;
	}
	size_t rd = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	int ferr = ferror(f);
	fclose(f);
	if (ferr || rd != (size_t)sz) {
		free(buf);
		return -1;
	}
	*buf_out = buf;
	*len_out = (size_t)sz;
	return 0;
}

static int write_entire_file(const char *path, const uint8_t *data, size_t len) {
	char dir[1024];
	snprintf(dir, sizeof(dir), "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash && slash > dir) {
		*slash = '\0';
		(void)mkdir_p(dir);
	}
	FILE *f = fopen(path, "wb");
	if (!f) return -1;
	size_t wr = len > 0 ? fwrite(data, 1, len, f) : 0;
	int rc = fclose(f);
	return (wr == len && rc == 0) ? 0 : -1;
}

static int walk_build(const hw_bundle_opts *opts, const char *rel_dir, bundle_map_entry *entries, size_t *entry_count,
                      hw_bundle_result *res) {
	char full_dir[1024];
	if (rel_dir[0]) {
		snprintf(full_dir, sizeof(full_dir), "%s/%s", opts->src_dir, rel_dir);
	} else {
		snprintf(full_dir, sizeof(full_dir), "%s", opts->src_dir);
	}
	DIR *d = opendir(full_dir);
	if (!d) return -1;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (should_skip_name(de->d_name)) continue;
		char rel[512];
		int rn = rel_dir[0] ? snprintf(rel, sizeof(rel), "%s/%s", rel_dir, de->d_name)
		                    : snprintf(rel, sizeof(rel), "%s", de->d_name);
		if (rn <= 0 || (size_t)rn >= sizeof(entries[0].orig)) continue;
		char src_path[1024];
		snprintf(src_path, sizeof(src_path), "%s/%s", opts->src_dir, rel);
		struct stat st;
		if (stat(src_path, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			(void)walk_build(opts, rel, entries, entry_count, res);
			continue;
		}
		if (!S_ISREG(st.st_mode) || *entry_count >= BUNDLE_MAX_FILES) continue;
		uint8_t *raw = NULL;
		size_t raw_len = 0;
		if (read_entire_file(src_path, &raw, &raw_len) != 0) continue;

		uint8_t *final_buf = raw;
		size_t final_len = raw_len;
		uint8_t *xform_buf = NULL;
		uint8_t *min_buf = NULL;
		int emit_as_js = 0;

		int is_tsx = has_ext(rel, ".tsx");
		int is_jsx = has_ext(rel, ".jsx");
		int is_ts = has_ext(rel, ".ts") && !has_ext(rel, ".d.ts");
		int is_css_mod = has_ext(rel, ".module.css");

		if (is_tsx || is_jsx || is_ts) {
			hw_tsx_opts topts;
			hw_tsx_opts_defaults(&topts);
			topts.is_ts = (is_tsx || is_ts) ? 1 : 0;
			topts.is_jsx = (is_tsx || is_jsx) ? 1 : 0;
			topts.dev_mode = 0;
			topts.filename = rel;
			char *js_out = NULL;
			size_t js_len = 0;
			char terr[256] = "";
			if (hw_tsx_transform((const char *)raw, raw_len, &topts, &js_out, &js_len, terr, sizeof(terr)) == 0 &&
			    js_out) {
				xform_buf = (uint8_t *)js_out;
				final_buf = xform_buf;
				final_len = js_len;
				emit_as_js = 1;
			}
		} else if (is_css_mod) {
			char *scoped_css = NULL;
			size_t scoped_css_len = 0;
			char *js_out = NULL;
			size_t js_len = 0;
			if (hw_css_module_compile(rel, (const char *)raw, raw_len, &scoped_css, &scoped_css_len, &js_out,
			                          &js_len) == 0 &&
			    js_out) {
				free(scoped_css);
				xform_buf = (uint8_t *)js_out;
				final_buf = xform_buf;
				final_len = js_len;
				emit_as_js = 1;
			}
		}

		if (opts->minify && (emit_as_js || has_ext(rel, ".css") || has_ext(rel, ".js") || has_ext(rel, ".mjs") ||
		                     has_ext(rel, ".cjs") || has_ext(rel, ".html") || has_ext(rel, ".htm"))) {
			min_buf = calloc(final_len + 16, 1);
			if (min_buf) {
				size_t ml = 0;
				int mrc = -1;
				if (!emit_as_js && has_ext(rel, ".css")) {
					mrc = hw_minify_css(final_buf, final_len, min_buf, final_len + 16, &ml);
				} else if (!emit_as_js && (has_ext(rel, ".html") || has_ext(rel, ".htm"))) {
					mrc = hw_minify_html(final_buf, final_len, min_buf, final_len + 16, &ml);
				} else {
					mrc = hw_minify_js(final_buf, final_len, min_buf, final_len + 16, &ml);
				}
				if (mrc == 0 && ml <= final_len) {
					final_buf = min_buf;
					final_len = ml;
				}
			}
		}

		bundle_map_entry *e = &entries[(*entry_count)++];
		memset(e, 0, sizeof(*e));
		memcpy(e->orig, rel, (size_t)rn + 1);
		sha256_hex(final_buf, final_len, e->sha256_hex);
		e->size = final_len;
		if (opts->hash_assets && should_hash_file(rel)) {
			const char *dot = strrchr(rel, '.');
			size_t stem = dot ? (size_t)(dot - rel) : strlen(rel);
			const char *out_ext = emit_as_js ? ".js" : (dot ? dot : "");
			if (is_css_mod) {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.%.8s.js", (int)(sizeof(e->hashed) - 16), rel,
				         e->sha256_hex);
			} else {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.%.8s%s", (int)stem, rel, e->sha256_hex, out_ext);
			}
			e->is_hashed = 1;
			res->files_hashed++;
		} else if (emit_as_js) {
			if (is_css_mod) {
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.js", (int)(sizeof(e->hashed) - 4), rel);
			} else {
				const char *dot = strrchr(rel, '.');
				size_t stem = dot ? (size_t)(dot - rel) : strlen(rel);
				snprintf(e->hashed, sizeof(e->hashed), "%.*s.js", (int)stem, rel);
			}
			e->is_hashed = 1;
		} else {
			memcpy(e->hashed, rel, (size_t)rn + 1);
		}

		char out_path[1024];
		snprintf(out_path, sizeof(out_path), "%s/%s", opts->out_dir, e->hashed);
		(void)write_entire_file(out_path, final_buf, final_len);

		res->files_processed++;
		res->bytes_in += raw_len;
		res->bytes_out += final_len;
		free(min_buf);
		free(xform_buf);
		free(raw);
	}
	closedir(d);
	return 0;
}

// Normalize a relative path `base_dir` + `spec` into `out[0..cap)` (POSIX slash-separated,
// resolving `.` and `..` segments). Returns 0 on success, -1 if it escapes root or overflows.
static int resolve_rel_path(const char *base_dir, const char *spec, char *out, size_t cap) {
	char combined[1024];
	int n;
	if (spec[0] == '/') {
		n = snprintf(combined, sizeof(combined), "%s", spec + 1);
	} else if (base_dir && base_dir[0]) {
		n = snprintf(combined, sizeof(combined), "%s/%s", base_dir, spec);
	} else {
		n = snprintf(combined, sizeof(combined), "%s", spec);
	}
	if (n <= 0 || (size_t)n >= sizeof(combined)) return -1;

	const char *segs[64];
	size_t seg_lens[64];
	size_t depth = 0;
	const char *p = combined;
	while (*p) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != '/') p++;
		size_t slen = (size_t)(p - start);
		if (slen == 1 && start[0] == '.') continue;
		if (slen == 2 && start[0] == '.' && start[1] == '.') {
			if (depth == 0) return -1;
			depth--;
			continue;
		}
		if (depth >= 64) return -1;
		segs[depth] = start;
		seg_lens[depth] = slen;
		depth++;
	}
	if (depth == 0) return -1;
	size_t off = 0;
	for (size_t i = 0; i < depth; i++) {
		if (i > 0) {
			if (off + 1 >= cap) return -1;
			out[off++] = '/';
		}
		if (off + seg_lens[i] >= cap) return -1;
		memcpy(out + off, segs[i], seg_lens[i]);
		off += seg_lens[i];
	}
	out[off] = '\0';
	return 0;
}

static const bundle_map_entry *find_any_entry(const bundle_map_entry *entries, size_t count, const char *rel) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(entries[i].orig, rel) == 0) return &entries[i];
	}
	return NULL;
}

static const bundle_map_entry *find_hashed_entry(const bundle_map_entry *entries, size_t count, const char *rel) {
	for (size_t i = 0; i < count; i++) {
		if (entries[i].is_hashed && strcmp(entries[i].orig, rel) == 0) return &entries[i];
	}
	// Extensionless TypeScript/React import fallback (e.g. `./App` -> `App.tsx`, `App.ts`, `App.jsx`, `App.js`)
	static const char *const exts[] = {".tsx",       ".ts",       ".jsx",       ".js",      ".mjs",
	                                   "/index.tsx", "/index.ts", "/index.jsx", "/index.js"};
	for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); k++) {
		char cand[600];
		int n = snprintf(cand, sizeof(cand), "%s%s", rel, exts[k]);
		if (n <= 0 || (size_t)n >= sizeof(cand)) continue;
		for (size_t i = 0; i < count; i++) {
			if (entries[i].is_hashed && strcmp(entries[i].orig, cand) == 0) return &entries[i];
		}
	}
	return NULL;
}

// Compute a relative path from `base_dir` to `target` (preserving `./` when in same dir,
// `../` when ascending, or `/` when `keep_leading_slash` is set).
static int format_rewritten_spec(const char *base_dir, const char *target, int keep_leading_slash, char *out,
                                 size_t cap) {
	if (keep_leading_slash) {
		int n = snprintf(out, cap, "/%s", target);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	if (!base_dir || !base_dir[0]) {
		int n = snprintf(out, cap, "./%s", target);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	// Split base_dir and target into segments to find common prefix.
	const char *bsegs[64], *tsegs[64];
	size_t blens[64], tlens[64];
	size_t bn = 0, tn = 0;
	for (const char *p = base_dir; *p && bn < 64;) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != '/') p++;
		bsegs[bn] = s;
		blens[bn] = (size_t)(p - s);
		bn++;
	}
	for (const char *p = target; *p && tn < 64;) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *s = p;
		while (*p && *p != '/') p++;
		tsegs[tn] = s;
		tlens[tn] = (size_t)(p - s);
		tn++;
	}
	size_t common = 0;
	while (common < bn && common < tn && blens[common] == tlens[common] &&
	       memcmp(bsegs[common], tsegs[common], blens[common]) == 0) {
		common++;
	}
	size_t off = 0;
	if (common == bn) {
		if (off + 2 >= cap) return -1;
		out[off++] = '.';
		out[off++] = '/';
	} else {
		for (size_t i = common; i < bn; i++) {
			if (off + 3 >= cap) return -1;
			memcpy(out + off, "../", 3);
			off += 3;
		}
	}
	for (size_t i = common; i < tn; i++) {
		if (i > common) {
			if (off + 1 >= cap) return -1;
			out[off++] = '/';
		}
		if (off + tlens[i] >= cap) return -1;
		memcpy(out + off, tsegs[i], tlens[i]);
		off += tlens[i];
	}
	out[off] = '\0';
	return 0;
}

#define BUNDLE_MAX_BARE_SPECS 128

typedef struct bare_spec_list {
	char items[BUNDLE_MAX_BARE_SPECS][128];
	size_t count;
} bare_spec_list;

static int is_bare_npm_spec(const char *s, size_t len) {
	if (len == 0 || len >= 128) return 0;
	if (s[0] == '.' || s[0] == '/' || s[0] == '#') return 0;
	if ((len >= 5 && memcmp(s, "http:", 5) == 0) || (len >= 6 && memcmp(s, "https:", 6) == 0) ||
	    (len >= 5 && memcmp(s, "data:", 5) == 0) || (len >= 5 && memcmp(s, "blob:", 5) == 0) ||
	    (len >= 5 && memcmp(s, "node:", 5) == 0) || (len >= 5 && memcmp(s, "file:", 5) == 0)) {
		return 0;
	}
	if (!(s[0] == '@' || (s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'))) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '@' || c == '/' ||
		      c == '-' || c == '_' || c == '.')) {
			return 0;
		}
	}
	return 1;
}

static void bare_spec_add(bare_spec_list *list, const char *s, size_t len) {
	if (!list || !is_bare_npm_spec(s, len)) return;
	for (size_t i = 0; i < list->count; i++) {
		if (strlen(list->items[i]) == len && memcmp(list->items[i], s, len) == 0) return;
	}
	if (list->count < BUNDLE_MAX_BARE_SPECS) {
		memcpy(list->items[list->count], s, len);
		list->items[list->count][len] = '\0';
		list->count++;
	}
}

static int out_ensure(char **out, size_t *cap, size_t need) {
	if (need <= *cap) return 0;
	size_t ncap = (*cap > 0 ? *cap : 256) * 2;
	while (ncap < need) ncap *= 2;
	char *nb = realloc(*out, ncap);
	if (!nb) return -1;
	*out = nb;
	*cap = ncap;
	return 0;
}

// Check if `src[0..pos)` ends with keyword `kw` at a word boundary (not preceded by `.` or ident char).
static int preceded_by_kw(const char *src, size_t pos, const char *kw) {
	size_t k = pos;
	while (k > 0 && (src[k - 1] == ' ' || src[k - 1] == '\t' || src[k - 1] == '\r' || src[k - 1] == '\n')) k--;
	size_t kwlen = strlen(kw);
	if (k < kwlen || memcmp(src + k - kwlen, kw, kwlen) != 0) return 0;
	if (k > kwlen) {
		unsigned char prev = (unsigned char)src[k - kwlen - 1];
		if (js_is_ident_char(prev) || prev == '.') return 0;
	}
	return 1;
}

// Rewrite quoted relative/root-relative ES module specifiers ('./x.js', '../y.mjs', '/z.js'),
// side-effect CSS ESM imports (`import './foo.css'`), and record bare npm specifiers.
static char *rewrite_js_imports(const char *src, size_t src_len, const char *base_dir, const bundle_map_entry *entries,
                                size_t count, bare_spec_list *bare, size_t *css_rewritten_out, size_t *out_len) {
	size_t cap = src_len + 256;
	char *out = calloc(cap, 1);
	if (!out) return NULL;
	size_t o = 0;
	size_t i = 0;
	while (i < src_len) {
		char c = src[i];
		// Side-effect CSS ESM import: `import './foo.css'` (not `.module.css`)
		if (c == 'i' && i + 6 <= src_len && memcmp(src + i, "import", 6) == 0 &&
		    (i == 0 || (!js_is_ident_char((uint8_t)src[i - 1]) && src[i - 1] != '.'))) {
			size_t k = i + 6;
			if (k < src_len && !js_is_ident_char((uint8_t)src[k])) {
				while (k < src_len && (src[k] == ' ' || src[k] == '\t')) k++;
				if (k < src_len && (src[k] == '\'' || src[k] == '"')) {
					char q = src[k];
					size_t sstart = k + 1;
					size_t send = sstart;
					while (send < src_len && src[send] != q && src[send] != '\n' && src[send] != '\r') send++;
					if (send < src_len && src[send] == q) {
						size_t slen = send - sstart;
						if (slen >= 5 && slen < 512 &&
						    (src[sstart] == '/' || (src[sstart] == '.' && src[sstart + 1] == '/') ||
						     (src[sstart] == '.' && src[sstart + 1] == '.' && src[sstart + 2] == '/'))) {
							char spec[512];
							memcpy(spec, src + sstart, slen);
							spec[slen] = '\0';
							char *qmark = strpbrk(spec, "?#");
							char suffix[256] = "";
							if (qmark) {
								snprintf(suffix, sizeof(suffix), "%s", qmark);
								*qmark = '\0';
							}
							if (has_ext(spec, ".css") && !has_ext(spec, ".module.css")) {
								char resolved[1024];
								if (resolve_rel_path(base_dir, spec, resolved, sizeof(resolved)) == 0) {
									const bundle_map_entry *hit = find_any_entry(entries, count, resolved);
									char rewritten[1024];
									const char *target = hit ? hit->hashed : resolved;
									if (format_rewritten_spec(base_dir, target, spec[0] == '/', rewritten,
									                          sizeof(rewritten)) == 0) {
										char inject[1536];
										int in = snprintf(
										    inject, sizeof(inject),
										    "((u)=>{if(typeof document!==\"undefined\"&&"
										    "!document.querySelector('link[rel=\"stylesheet\"][href=\"'+u+'\"]')){"
										    "const l=document.createElement(\"link\");l.rel=\"stylesheet\";"
										    "l.href=u;document.head.appendChild(l);}})"
										    "(new URL(\"%s%s\",import.meta.url).href);",
										    rewritten, suffix);
										if (in > 0 && (size_t)in < sizeof(inject)) {
											if (out_ensure(&out, &cap, o + (size_t)in + 2) != 0) {
												free(out);
												return NULL;
											}
											memcpy(out + o, inject, (size_t)in);
											o += (size_t)in;
											i = send + 1;
											if (i < src_len && src[i] == ';') i++;
											if (css_rewritten_out) (*css_rewritten_out)++;
											continue;
										}
									}
								}
							}
						} else if (is_bare_npm_spec(src + sstart, slen)) {
							bare_spec_add(bare, src + sstart, slen);
						}
					}
				}
			}
		}
		if (c == '\'' || c == '"') {
			char q = c;
			size_t start = i + 1;
			size_t j = start;
			while (j < src_len && src[j] != q && src[j] != '\n' && src[j] != '\r') {
				if (src[j] == '\\' && j + 1 < src_len) {
					j += 2;
					continue;
				}
				j++;
			}
			if (j < src_len && src[j] == q) {
				size_t slen = j - start;
				if (bare && is_bare_npm_spec(src + start, slen) &&
				    (preceded_by_kw(src, i, "from") || preceded_by_kw(src, i, "import"))) {
					bare_spec_add(bare, src + start, slen);
				}
				if (slen >= 3 && slen < 512 &&
				    (src[start] == '/' || (src[start] == '.' && src[start + 1] == '/') ||
				     (src[start] == '.' && src[start + 1] == '.' && src[start + 2] == '/'))) {
					char spec[512];
					memcpy(spec, src + start, slen);
					spec[slen] = '\0';
					// Separate optional ?query or #hash suffix.
					char *qmark = strpbrk(spec, "?#");
					char suffix[256] = "";
					if (qmark) {
						snprintf(suffix, sizeof(suffix), "%s", qmark);
						*qmark = '\0';
					}
					char resolved[1024];
					if (resolve_rel_path(base_dir, spec, resolved, sizeof(resolved)) == 0) {
						const bundle_map_entry *hit = find_hashed_entry(entries, count, resolved);
						if (hit) {
							char rewritten[1024];
							if (format_rewritten_spec(base_dir, hit->hashed, spec[0] == '/', rewritten,
							                          sizeof(rewritten)) == 0) {
								size_t rlen = strlen(rewritten);
								size_t suflen = strlen(suffix);
								size_t need = o + 1 + rlen + suflen + 1 + 1;
								if (out_ensure(&out, &cap, need) != 0) {
									free(out);
									return NULL;
								}
								out[o++] = q;
								memcpy(out + o, rewritten, rlen);
								o += rlen;
								if (suflen > 0) {
									memcpy(out + o, suffix, suflen);
									o += suflen;
								}
								out[o++] = q;
								i = j + 1;
								continue;
							}
						}
					}
				}
				// Copy quoted literal verbatim.
				size_t lit_len = (j + 1) - i;
				if (out_ensure(&out, &cap, o + lit_len + 2) != 0) {
					free(out);
					return NULL;
				}
				memcpy(out + o, src + i, lit_len);
				o += lit_len;
				i = j + 1;
				continue;
			}
		}
		if (out_ensure(&out, &cap, o + 2) != 0) {
			free(out);
			return NULL;
		}
		out[o++] = src[i++];
	}
	out[o] = '\0';
	*out_len = o;
	return out;
}

static char *inject_html_importmap(char *html, const char *importmap_json, size_t importmap_len, int *injected_out) {
	if (!html || !importmap_json || importmap_len == 0) return html;
	if (strstr(html, "type=\"importmap\"") || strstr(html, "type='importmap'")) return html;
	// Insert right after <head ...> or before first <script
	size_t hlen = strlen(html);
	size_t pos = 0;
	int found = 0;
	for (size_t i = 0; i + 5 < hlen; i++) {
		if (html[i] == '<' && ascii_lower((uint8_t)html[i + 1]) == 'h' && ascii_lower((uint8_t)html[i + 2]) == 'e' &&
		    ascii_lower((uint8_t)html[i + 3]) == 'a' && ascii_lower((uint8_t)html[i + 4]) == 'd' &&
		    (html[i + 5] == '>' || html_is_ws((uint8_t)html[i + 5]))) {
			size_t j = i + 5;
			while (j < hlen && html[j] != '>') j++;
			if (j < hlen) {
				pos = j + 1;
				found = 1;
				break;
			}
		}
	}
	if (!found) {
		const char *sc = strstr(html, "<script");
		if (sc) {
			pos = (size_t)(sc - html);
			found = 1;
		}
	}
	if (!found) return html;
	static const char pre[] = "<script type=\"importmap\">";
	static const char suf[] = "</script>";
	size_t pre_len = sizeof(pre) - 1;
	size_t suf_len = sizeof(suf) - 1;
	char *next = calloc(hlen + pre_len + importmap_len + suf_len + 1, 1);
	if (!next) return html;
	memcpy(next, html, pos);
	memcpy(next + pos, pre, pre_len);
	memcpy(next + pos + pre_len, importmap_json, importmap_len);
	memcpy(next + pos + pre_len + importmap_len, suf, suf_len);
	memcpy(next + pos + pre_len + importmap_len + suf_len, html + pos, hlen - pos + 1);
	free(html);
	if (injected_out) *injected_out = 1;
	return next;
}

static void rewrite_hashed_refs(const char *out_dir, bundle_map_entry *entries, size_t count,
                                const char *importmap_json, size_t importmap_len, bare_spec_list *bare,
                                hw_bundle_result *res) {
	for (size_t i = 0; i < count; i++) {
		int is_html = has_ext(entries[i].hashed, ".html") || has_ext(entries[i].hashed, ".htm");
		int is_js = has_ext(entries[i].hashed, ".js") || has_ext(entries[i].hashed, ".mjs") ||
		            has_ext(entries[i].hashed, ".cjs");
		if (!is_html && !is_js) continue;

		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", out_dir, entries[i].hashed);
		uint8_t *buf = NULL;
		size_t len = 0;
		if (read_entire_file(path, &buf, &len) != 0) continue;

		if (is_js) {
			char base_dir[512] = "";
			const char *slash = strrchr(entries[i].orig, '/');
			if (slash && (size_t)(slash - entries[i].orig) < sizeof(base_dir)) {
				size_t dlen = (size_t)(slash - entries[i].orig);
				memcpy(base_dir, entries[i].orig, dlen);
				base_dir[dlen] = '\0';
			}
			size_t new_len = 0;
			size_t css_rew = 0;
			char *rewritten = rewrite_js_imports((const char *)buf, len, base_dir, entries, count, bare, &css_rew,
			                                     &new_len);
			if (res) res->css_imports_rewritten += css_rew;
			if (rewritten) {
				if (new_len != len || memcmp(rewritten, buf, len) != 0) {
					(void)write_entire_file(path, (const uint8_t *)rewritten, new_len);
					entries[i].size = new_len;
					sha256_hex((const uint8_t *)rewritten, new_len, entries[i].sha256_hex);
				}
				free(rewritten);
			}
			free(buf);
			continue;
		}

		// HTML: replace all occurrences of each hashed asset path.
		char *cur = (char *)buf;
		for (size_t j = 0; j < count; j++) {
			if (!entries[j].is_hashed) continue;
			const char *needle = entries[j].orig;
			const char *repl = entries[j].hashed;
			if (strcmp(needle, repl) == 0) continue;
			size_t nlen = strlen(needle), rlen = strlen(repl);
			size_t search_off = 0;
			for (;;) {
				const char *hit = strstr(cur + search_off, needle);
				if (!hit) break;
				size_t cur_len = strlen(cur);
				char *next = calloc(cur_len + rlen + 64, 1);
				if (!next) break;
				size_t pre = (size_t)(hit - cur);
				memcpy(next, cur, pre);
				// NOLINTNEXTLINE(bugprone-not-null-terminated-result) -- suffix memcpy on next line copies the NUL
				memcpy(next + pre, repl, rlen);
				memcpy(next + pre + rlen, hit + nlen, cur_len - pre - nlen + 1);
				free(cur);
				cur = next;
				search_off = pre + rlen;
			}
		}
		if (importmap_json && importmap_len > 0) {
			int inj = 0;
			cur = inject_html_importmap(cur, importmap_json, importmap_len, &inj);
			if (inj && res) res->importmap_injected = 1;
		}
		size_t final_len = strlen(cur);
		(void)write_entire_file(path, (const uint8_t *)cur, final_len);
		entries[i].size = final_len;
		sha256_hex((const uint8_t *)cur, final_len, entries[i].sha256_hex);
		free(cur);
	}
}

int hw_bundle_build(const hw_bundle_opts *opts_in, hw_bundle_result *res_out, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	if (!opts.src_dir || !opts.src_dir[0]) opts.src_dir = ".";
	if (!opts.out_dir || !opts.out_dir[0]) opts.out_dir = "dist";
	if (mkdir_p(opts.out_dir) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot create out_dir '%s'", opts.out_dir);
		return -1;
	}
	bundle_map_entry *entries = calloc(BUNDLE_MAX_FILES, sizeof(*entries));
	if (!entries) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return -1;
	}
	size_t count = 0;
	hw_bundle_result res;
	memset(&res, 0, sizeof(res));
	if (walk_build(&opts, "", entries, &count, &res) != 0) {
		free(entries);
		if (err && err_cap) snprintf(err, err_cap, "cannot read src_dir '%s'", opts.src_dir);
		return -1;
	}
	// Optional <src_dir>/importmap.json injected into HTML entrypoints.
	uint8_t *importmap_buf = NULL;
	size_t importmap_len = 0;
	char im_path[1024];
	snprintf(im_path, sizeof(im_path), "%s/importmap.json", opts.src_dir);
	(void)read_entire_file(im_path, &importmap_buf, &importmap_len);

	bare_spec_list bare;
	memset(&bare, 0, sizeof(bare));
	rewrite_hashed_refs(opts.out_dir, entries, count, (const char *)importmap_buf, importmap_len, &bare, &res);
	res.bare_specifiers = bare.count;
	free(importmap_buf);

	// Emit deterministic manifest.json.
	char mpath[1024];
	snprintf(mpath, sizeof(mpath), "%s/manifest.json", opts.out_dir);
	FILE *mf = fopen(mpath, "wb");
	if (mf) {
		fprintf(mf, "{\"version\":1,\"files\":{");
		for (size_t i = 0; i < count; i++) {
			fprintf(mf, "%s\"%s\":\"%s\"", i ? "," : "", entries[i].orig, entries[i].hashed);
		}
		fprintf(mf, "},\"assets\":{");
		for (size_t i = 0; i < count; i++) {
			fprintf(mf, "%s\"%s\":{\"sha256\":\"%s\",\"size\":%zu,\"immutable\":%s}", i ? "," : "", entries[i].hashed,
			        entries[i].sha256_hex, entries[i].size, entries[i].is_hashed ? "true" : "false");
		}
		fprintf(mf, "}");
		if (bare.count > 0) {
			fprintf(mf, ",\"bare_specifiers\":[");
			for (size_t i = 0; i < bare.count; i++) {
				fprintf(mf, "%s\"%s\"", i ? "," : "", bare.items[i]);
			}
			fprintf(mf, "]");
		}
		fprintf(mf, "}\n");
		fclose(mf);
	}
	free(entries);
	if (res_out) *res_out = res;
	return 0;
}

static int nm_mkdir_p(const char *dir) {
	char tmp[512];
	size_t len = strlen(dir);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, dir, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int nm_hash_file_hex16(const char *path, char out[17]) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint8_t buf[8192];
	for (;;) {
		size_t n = fread(buf, 1, sizeof(buf), f);
		if (n > 0) hw_sha256_update(&ctx, buf, n);
		if (n < sizeof(buf)) break;
	}
	fclose(f);
	uint8_t dig[32];
	hw_sha256_final(&ctx, dig);
	static const char hex[] = "0123456789abcdef";
	for (int i = 0; i < 8; i++) {
		out[i * 2] = hex[(dig[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[dig[i] & 0xf];
	}
	out[16] = '\0';
	return 0;
}

int hw_nm_cache_ensure(const char *project_dir, const char *cache_root, int allow_install, char *key_out,
                       size_t key_cap, int *cache_hit_out, char *err, size_t err_cap) {
	if (cache_hit_out) *cache_hit_out = 0;
	if (key_out && key_cap) key_out[0] = '\0';
	if (!project_dir || !*project_dir) return 0;

	static const char *const lockfiles[] = {"package-lock.json", "pnpm-lock.yaml", "yarn.lock", "bun.lock",
	                                        "package.json"};
	char lock_path[600] = "";
	int has_lock = 0;
	for (size_t i = 0; i < sizeof(lockfiles) / sizeof(lockfiles[0]); i++) {
		int n = snprintf(lock_path, sizeof(lock_path), "%s/%s", project_dir, lockfiles[i]);
		if (n > 0 && (size_t)n < sizeof(lock_path)) {
			struct stat st;
			if (stat(lock_path, &st) == 0 && S_ISREG(st.st_mode)) {
				has_lock = (i < 4);
				break;
			}
		}
		lock_path[0] = '\0';
	}
	if (!lock_path[0]) return 0; // Not a JS/Node project.

	char key[17];
	if (nm_hash_file_hex16(lock_path, key) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot hash %s", lock_path);
		return -1;
	}
	if (key_out && key_cap) snprintf(key_out, key_cap, "%s", key);

	char root_buf[512];
	const char *croot = cache_root;
	if (!croot || !*croot) {
		croot = getenv("HOLYWISP_NM_CACHE_DIR");
		if (!croot || !*croot) {
			const char *home = getenv("HOME");
			snprintf(root_buf, sizeof(root_buf), "%s/.cache/holywisp/nm", (home && *home) ? home : "/tmp");
			croot = root_buf;
		}
	}

	char slot_dir[640], cached_nm[700], proj_nm[640], tmp_link[700];
	if (snprintf(slot_dir, sizeof(slot_dir), "%s/%s", croot, key) >= (int)sizeof(slot_dir) ||
	    snprintf(cached_nm, sizeof(cached_nm), "%s/node_modules", slot_dir) >= (int)sizeof(cached_nm) ||
	    snprintf(proj_nm, sizeof(proj_nm), "%s/node_modules", project_dir) >= (int)sizeof(proj_nm) ||
	    snprintf(tmp_link, sizeof(tmp_link), "%s/.node_modules.hw.%d", project_dir, (int)getpid()) >=
	        (int)sizeof(tmp_link)) {
		if (err && err_cap) snprintf(err, err_cap, "node_modules cache path too long");
		return -1;
	}

	struct stat cst, pst;
	int cache_ready = (stat(cached_nm, &cst) == 0 && S_ISDIR(cst.st_mode));
	int proj_exists = (lstat(proj_nm, &pst) == 0);

	// Fast path: cache slot exists -> atomically symlink project_dir/node_modules if missing or stale symlink.
	if (cache_ready) {
		if (proj_exists && S_ISLNK(pst.st_mode)) {
			char cur[700];
			ssize_t rl = readlink(proj_nm, cur, sizeof(cur) - 1);
			if (rl > 0) {
				cur[rl] = '\0';
				if (strcmp(cur, cached_nm) == 0) {
					if (cache_hit_out) *cache_hit_out = 1;
					return 0;
				}
			}
		}
		if (!proj_exists || S_ISLNK(pst.st_mode)) {
			(void)unlink(tmp_link);
			if (symlink(cached_nm, tmp_link) == 0 && rename(tmp_link, proj_nm) == 0) {
				if (cache_hit_out) *cache_hit_out = 1;
				return 0;
			}
			(void)unlink(tmp_link);
		} else if (S_ISDIR(pst.st_mode)) {
			// Real local node_modules already present; keep it intact.
			if (cache_hit_out) *cache_hit_out = 1;
			return 0;
		}
	}

	// If project already has a real node_modules directory, keep it (and seed cache slot symlink if empty).
	if (proj_exists && S_ISDIR(pst.st_mode)) {
		if (cache_hit_out) *cache_hit_out = 1;
		return 0;
	}

	if (!allow_install) return 0;

	// Cache miss: install dependencies via fork/execvp (no shell) and promote into cache slot.
	if (nm_mkdir_p(slot_dir) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "cannot create node_modules cache dir %s", slot_dir);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		if (err && err_cap) snprintf(err, err_cap, "fork failed for npm install");
		return -1;
	}
	if (pid == 0) {
		if (chdir(project_dir) != 0) _exit(126);
		char *argv_ci[] = {(char *)"npm", (char *)"ci", (char *)"--no-audit", (char *)"--no-fund", NULL};
		char *argv_in[] = {(char *)"npm", (char *)"install", (char *)"--no-audit", (char *)"--no-fund", NULL};
		execvp("npm", has_lock ? argv_ci : argv_in);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (err && err_cap) snprintf(err, err_cap, "npm %s failed", has_lock ? "ci" : "install");
		return -1;
	}
	// Promote freshly installed node_modules into the shared cache and symlink back for instant reuse.
	if (rename(proj_nm, cached_nm) == 0) {
		if (symlink(cached_nm, proj_nm) != 0) {
			(void)rename(cached_nm, proj_nm);
		}
	}
	return 0;
}

int hw_bundle_preview(const hw_bundle_opts *opts_in, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	const char *root = (opts.src_dir && opts.src_dir[0]) ? opts.src_dir : "dist";
	uint16_t port = opts.port ? opts.port : 4173;
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = port;
	cfg.workers = 2;
	char tmp_conf[256];
	snprintf(tmp_conf, sizeof(tmp_conf), "/tmp/holywisp-preview-%d.conf", (int)getpid());
	FILE *f = fopen(tmp_conf, "wb");
	if (!f) {
		if (err && err_cap) snprintf(err, err_cap, "cannot write temp preview config");
		return -1;
	}
	fprintf(
	    f,
	    "server {\n  listen %u;\n  server_name _;\n  site %s { preset auto; }\n  watch_worktree %s debounce=150;\n}\n",
	    (unsigned)port, root, root);
	fclose(f);
	snprintf(cfg.nginx_config, sizeof(cfg.nginx_config), "%s", tmp_conf);
	hw_server *srv = hw_server_new(&cfg);
	(void)unlink(tmp_conf);
	if (!srv) {
		if (err && err_cap) snprintf(err, err_cap, "failed to bind preview server on 127.0.0.1:%u", (unsigned)port);
		return -1;
	}
	HW_INFO("preview", "serving %s at http://127.0.0.1:%u/", root, (unsigned)hw_server_port(srv));
	int rc = hw_server_run(srv);
	hw_server_free(srv);
	return rc;
}

typedef struct dev_watch_ctx {
	char dir[512];
	hw_dev_hmr *hmr;
	_Atomic int stop;
} dev_watch_ctx;

static void *dev_watch_thread(void *arg) {
	dev_watch_ctx *ctx = arg;
#ifdef __linux__
	int ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ifd >= 0) {
		(void)inotify_add_watch(ifd, ctx->dir, IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
		uint8_t buf[4096];
		while (!atomic_load(&ctx->stop)) {
			ssize_t n = read(ifd, buf, sizeof(buf));
			if (n > 0) {
				int css_only = 1;
				size_t off = 0;
				while (off + sizeof(struct inotify_event) <= (size_t)n) {
					const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
					if (ev->len > 0 && !has_ext(ev->name, ".css")) css_only = 0;
					off += sizeof(struct inotify_event) + ev->len;
				}
				uint64_t gen = hw_dev_hmr_bump(ctx->hmr, "dev", css_only ? "css" : "full");
				HW_INFO("dev", "change detected -> HMR gen %llu (%s)", (unsigned long long)gen,
				        css_only ? "css-hot-swap" : "reload");
			}
			usleep(50000);
		}
		close(ifd);
	}
#else
	(void)ctx;
#endif
	return NULL;
}

int hw_bundle_dev(const hw_bundle_opts *opts_in, char *err, size_t err_cap) {
	hw_bundle_opts opts;
	if (opts_in) {
		opts = *opts_in;
	} else {
		hw_bundle_opts_defaults(&opts);
	}
	const char *root = (opts.src_dir && opts.src_dir[0]) ? opts.src_dir : ".";
	uint16_t port = opts.port ? opts.port : 5173;
	char nm_key[17] = "";
	int nm_hit = 0;
	char nm_err[256] = "";
	if (hw_nm_cache_ensure(root, NULL, 1, nm_key, sizeof(nm_key), &nm_hit, nm_err, sizeof(nm_err)) == 0 && nm_key[0]) {
		HW_INFO("dev", "node_modules cache %s (key %s)", nm_hit ? "HIT (<1ms)" : "populated", nm_key);
	} else if (nm_err[0]) {
		HW_WARN("dev", "node_modules cache: %s", nm_err);
	}
	hw_dev_hmr *hmr = hw_dev_hmr_new();
	dev_watch_ctx wctx;
	memset(&wctx, 0, sizeof(wctx));
	snprintf(wctx.dir, sizeof(wctx.dir), "%s", root);
	wctx.hmr = hmr;
	pthread_t wt;
	int wt_started = (hmr && pthread_create(&wt, NULL, dev_watch_thread, &wctx) == 0);
	opts.src_dir = root;
	opts.port = port;
	HW_INFO("dev", "watching %s with live HMR at http://127.0.0.1:%u/", root, (unsigned)port);
	int rc = hw_bundle_preview(&opts, err, err_cap);
	atomic_store(&wctx.stop, 1);
	if (wt_started) pthread_join(wt, NULL);
	hw_dev_hmr_free(hmr);
	return rc;
}
