/*
 * holywisp/npm_core.h - SemVer 2.0.0 parsing, comparison, range matching, and overrides.
 */
#include "holywisp/npm_core.h"

#include <ctype.h>
#include <limits.h>
#include <string.h>

static int is_ident_char(unsigned char c) {
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
}

static int parse_u64_part(const char **p, uint64_t *out) {
	const char *s = *p;
	if (*s < '0' || *s > '9') return -1;
	uint64_t v = 0;
	while (*s >= '0' && *s <= '9') {
		uint64_t d = (uint64_t)(*s - '0');
		if (v > (UINT64_MAX - d) / 10) return -1;
		v = v * 10 + d;
		s++;
	}
	*out = v;
	*p = s;
	return 0;
}

static int is_wildcard(const char *s, size_t len) {
	return len == 1 && (s[0] == '*' || s[0] == 'x' || s[0] == 'X');
}

static void skip_ws(const char **p) {
	while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') {
		(*p)++;
	}
}

static int ident_all_digits(const char *s, size_t len) {
	if (len == 0) return 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return 0;
	}
	return 1;
}

static int cmp_ident(const char *a, size_t alen, const char *b, size_t blen) {
	int anum = ident_all_digits(a, alen);
	int bnum = ident_all_digits(b, blen);
	if (anum && bnum) {
		// Strip leading zeros for numeric comparison.
		while (alen > 1 && *a == '0') {
			a++;
			alen--;
		}
		while (blen > 1 && *b == '0') {
			b++;
			blen--;
		}
		if (alen != blen) return alen < blen ? -1 : 1;
		int c = memcmp(a, b, alen);
		return c < 0 ? -1 : (c > 0 ? 1 : 0);
	}
	if (anum != bnum) return anum ? -1 : 1;
	size_t minlen = alen < blen ? alen : blen;
	int c = memcmp(a, b, minlen);
	if (c != 0) return c < 0 ? -1 : 1;
	if (alen != blen) return alen < blen ? -1 : 1;
	return 0;
}

static int cmp_pre(const char *a, int a_has, const char *b, int b_has) {
	if (!a_has && !b_has) return 0;
	if (a_has && !b_has) return -1;
	if (!a_has && b_has) return 1;

	const char *pa = a;
	const char *pb = b;
	for (;;) {
		const char *da = strchr(pa, '.');
		const char *db = strchr(pb, '.');
		size_t alen = da ? (size_t)(da - pa) : strlen(pa);
		size_t blen = db ? (size_t)(db - pb) : strlen(pb);
		int c = cmp_ident(pa, alen, pb, blen);
		if (c != 0) return c;
		if (!da && !db) return 0;
		if (!da) return -1;
		if (!db) return 1;
		pa = da + 1;
		pb = db + 1;
	}
}

int hw_semver_parse(const char *str, hw_semver *out) {
	if (!str || !out) return -1;
	memset(out, 0, sizeof(*out));
	const char *p = str;
	skip_ws(&p);
	if (*p == '=' || *p == 'v' || *p == 'V') p++;

	if (parse_u64_part(&p, &out->major) != 0) return -1;
	if (*p != '.') return -1;
	p++;
	if (parse_u64_part(&p, &out->minor) != 0) return -1;
	if (*p != '.') return -1;
	p++;
	if (parse_u64_part(&p, &out->patch) != 0) return -1;

	if (*p == '-') {
		p++;
		const char *start = p;
		size_t part_len = 0;
		while (*p && *p != '+') {
			if (*p == '.') {
				if (part_len == 0) return -1;
				part_len = 0;
				p++;
				continue;
			}
			if (!is_ident_char((unsigned char)*p)) return -1;
			part_len++;
			p++;
		}
		if (part_len == 0) return -1;
		size_t len = (size_t)(p - start);
		if (len >= HW_SEMVER_TAG_MAX) return -1;
		memcpy(out->pre, start, len);
		out->pre[len] = '\0';
		out->has_pre = 1;
	}

	if (*p == '+') {
		p++;
		const char *start = p;
		size_t part_len = 0;
		while (*p && !isspace((unsigned char)*p)) {
			if (*p == '.') {
				if (part_len == 0) return -1;
				part_len = 0;
				p++;
				continue;
			}
			if (!is_ident_char((unsigned char)*p)) return -1;
			part_len++;
			p++;
		}
		if (part_len == 0) return -1;
		size_t len = (size_t)(p - start);
		if (len >= HW_SEMVER_TAG_MAX) return -1;
		memcpy(out->build, start, len);
		out->build[len] = '\0';
	}

	skip_ws(&p);
	return *p == '\0' ? 0 : -1;
}

int hw_semver_cmp(const hw_semver *a, const hw_semver *b) {
	if (a->major != b->major) return a->major < b->major ? -1 : 1;
	if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
	if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
	return cmp_pre(a->pre, a->has_pre, b->pre, b->has_pre);
}

typedef struct {
	int has_major;
	int has_minor;
	int has_patch;
	uint64_t major;
	uint64_t minor;
	uint64_t patch;
	int has_pre;
	char pre[HW_SEMVER_TAG_MAX];
} partial_ver;

static int parse_partial(const char *s, size_t len, partial_ver *out) {
	memset(out, 0, sizeof(*out));
	if (len == 0) return -1;
	size_t i = 0;
	if (s[i] == 'v' || s[i] == 'V') i++;
	if (i >= len) return -1;

	// Split off +build metadata (ignored in ranges).
	size_t plus = len;
	for (size_t k = i; k < len; k++) {
		if (s[k] == '+') {
			plus = k;
			break;
		}
	}
	len = plus;

	// Split off -prerelease.
	size_t dash = len;
	for (size_t k = i; k < len; k++) {
		if (s[k] == '-') {
			dash = k;
			break;
		}
	}

	// Parse up to 3 dot-separated numeric or wildcard segments.
	const char *seg_start = s + i;
	size_t seg_rem = dash - i;
	if (seg_rem == 0) return -1;

	int seg_idx = 0;
	while (seg_rem > 0 && seg_idx < 3) {
		const char *dot = (const char *)memchr(seg_start, '.', seg_rem);
		size_t slen = dot ? (size_t)(dot - seg_start) : seg_rem;
		if (slen == 0) return -1;
		if (is_wildcard(seg_start, slen)) {
			// Leave has_* = 0; remaining segments are also wildcards.
			if (seg_idx == 0) {
				out->has_major = 0;
				out->has_minor = 0;
				out->has_patch = 0;
			} else if (seg_idx == 1) {
				out->has_minor = 0;
				out->has_patch = 0;
			} else {
				out->has_patch = 0;
			}
			break;
		}
		if (!ident_all_digits(seg_start, slen)) return -1;
		uint64_t val = 0;
		for (size_t k = 0; k < slen; k++) {
			uint64_t d = (uint64_t)(seg_start[k] - '0');
			if (val > (UINT64_MAX - d) / 10) return -1;
			val = val * 10 + d;
		}
		if (seg_idx == 0) {
			out->has_major = 1;
			out->major = val;
		} else if (seg_idx == 1) {
			out->has_minor = 1;
			out->minor = val;
		} else {
			out->has_patch = 1;
			out->patch = val;
		}
		seg_idx++;
		if (!dot) break;
		seg_start = dot + 1;
		seg_rem = (size_t)((s + dash) - seg_start);
	}

	if (dash < len) {
		size_t plen = len - dash - 1;
		if (plen == 0 || plen >= HW_SEMVER_TAG_MAX) return -1;
		for (size_t k = 0; k < plen; k++) {
			char c = s[dash + 1 + k];
			if (c != '.' && !is_ident_char((unsigned char)c)) return -1;
		}
		memcpy(out->pre, s + dash + 1, plen);
		out->pre[plen] = '\0';
		out->has_pre = 1;
	}
	return 0;
}

static hw_semver make_ver(uint64_t maj, uint64_t min, uint64_t pat, const char *pre, int has_pre) {
	hw_semver v;
	memset(&v, 0, sizeof(v));
	v.major = maj;
	v.minor = min;
	v.patch = pat;
	if (has_pre && pre) {
		size_t len = strlen(pre);
		if (len >= HW_SEMVER_TAG_MAX) len = HW_SEMVER_TAG_MAX - 1;
		memcpy(v.pre, pre, len);
		v.pre[len] = '\0';
		v.has_pre = 1;
	}
	return v;
}

enum op_kind {
	OP_EQ,
	OP_GT,
	OP_GE,
	OP_LT,
	OP_LE,
	OP_TILDE,
	OP_CARET,
};

typedef struct {
	int has_low;
	int low_inc;
	hw_semver low;
	int has_high;
	int high_inc;
	hw_semver high;
	int any;
} comp_bounds;

static void partial_to_bounds(enum op_kind op, const partial_ver *pv, comp_bounds *b, int *allows_pre_match) {
	memset(b, 0, sizeof(*b));
	if (!pv->has_major) {
		b->any = 1;
		return;
	}

	if (pv->has_pre) {
		*allows_pre_match = 1;
	}

	if (op == OP_CARET) {
		b->has_low = 1;
		b->low_inc = 1;
		b->low = make_ver(pv->major, pv->has_minor ? pv->minor : 0, pv->has_patch ? pv->patch : 0, pv->pre,
		                  pv->has_pre);
		b->has_high = 1;
		b->high_inc = 0;
		if (pv->major > 0) {
			b->high = make_ver(pv->major + 1, 0, 0, "0", 1);
		} else if (!pv->has_minor) {
			b->high = make_ver(1, 0, 0, "0", 1);
		} else if (pv->minor > 0) {
			b->high = make_ver(0, pv->minor + 1, 0, "0", 1);
		} else if (!pv->has_patch) {
			b->high = make_ver(0, 1, 0, "0", 1);
		} else {
			b->high = make_ver(0, 0, pv->patch + 1, "0", 1);
		}
		return;
	}

	if (op == OP_TILDE) {
		b->has_low = 1;
		b->low_inc = 1;
		b->low = make_ver(pv->major, pv->has_minor ? pv->minor : 0, pv->has_patch ? pv->patch : 0, pv->pre,
		                  pv->has_pre);
		b->has_high = 1;
		b->high_inc = 0;
		if (!pv->has_minor) {
			b->high = make_ver(pv->major + 1, 0, 0, "0", 1);
		} else {
			b->high = make_ver(pv->major, pv->minor + 1, 0, "0", 1);
		}
		return;
	}

	if (op == OP_EQ) {
		if (!pv->has_minor) {
			b->has_low = 1;
			b->low_inc = 1;
			b->low = make_ver(pv->major, 0, 0, NULL, 0);
			b->has_high = 1;
			b->high_inc = 0;
			b->high = make_ver(pv->major + 1, 0, 0, "0", 1);
		} else if (!pv->has_patch) {
			b->has_low = 1;
			b->low_inc = 1;
			b->low = make_ver(pv->major, pv->minor, 0, NULL, 0);
			b->has_high = 1;
			b->high_inc = 0;
			b->high = make_ver(pv->major, pv->minor + 1, 0, "0", 1);
		} else {
			b->has_low = 1;
			b->low_inc = 1;
			b->low = make_ver(pv->major, pv->minor, pv->patch, pv->pre, pv->has_pre);
			b->has_high = 1;
			b->high_inc = 1;
			b->high = b->low;
		}
		return;
	}

	if (op == OP_GE) {
		b->has_low = 1;
		b->low_inc = 1;
		b->low = make_ver(pv->major, pv->has_minor ? pv->minor : 0, pv->has_patch ? pv->patch : 0, pv->pre,
		                  pv->has_pre);
		return;
	}

	if (op == OP_GT) {
		b->has_low = 1;
		b->low_inc = 0;
		if (!pv->has_minor) {
			b->low = make_ver(pv->major + 1, 0, 0, "0", 1);
			b->low_inc = 1;
		} else if (!pv->has_patch) {
			b->low = make_ver(pv->major, pv->minor + 1, 0, "0", 1);
			b->low_inc = 1;
		} else {
			b->low = make_ver(pv->major, pv->minor, pv->patch, pv->pre, pv->has_pre);
		}
		return;
	}

	if (op == OP_LT) {
		b->has_high = 1;
		b->high_inc = 0;
		b->high = make_ver(pv->major, pv->has_minor ? pv->minor : 0, pv->has_patch ? pv->patch : 0,
		                   pv->has_pre ? pv->pre : "0", 1);
		return;
	}

	// OP_LE
	if (!pv->has_minor) {
		b->has_high = 1;
		b->high_inc = 0;
		b->high = make_ver(pv->major + 1, 0, 0, "0", 1);
	} else if (!pv->has_patch) {
		b->has_high = 1;
		b->high_inc = 0;
		b->high = make_ver(pv->major, pv->minor + 1, 0, "0", 1);
	} else {
		b->has_high = 1;
		b->high_inc = 1;
		b->high = make_ver(pv->major, pv->minor, pv->patch, pv->pre, pv->has_pre);
	}
}

static int check_bounds(const hw_semver *v, const comp_bounds *b) {
	if (b->any) return 1;
	if (b->has_low) {
		int c = hw_semver_cmp(v, &b->low);
		if (b->low_inc ? (c < 0) : (c <= 0)) return 0;
	}
	if (b->has_high) {
		int c = hw_semver_cmp(v, &b->high);
		if (b->high_inc ? (c > 0) : (c >= 0)) return 0;
	}
	return 1;
}

static int same_tuple(const hw_semver *v, const partial_ver *pv) {
	return pv->has_major && pv->has_minor && pv->has_patch && pv->has_pre && v->major == pv->major &&
	       v->minor == pv->minor && v->patch == pv->patch;
}

// Evaluate a single AND-clause (no '||'). Returns 1 if matched, 0 if not, -1 on syntax error.
static int eval_clause(const hw_semver *v, const char *s, size_t len) {
	// Trim whitespace.
	while (len > 0 && isspace((unsigned char)*s)) {
		s++;
		len--;
	}
	while (len > 0 && isspace((unsigned char)s[len - 1])) {
		len--;
	}
	if (len == 0) return 1; // empty range matches any non-prerelease (npm convention)

	// Tokenize clause by whitespace (handles operators separated from version, e.g. ">= 1.2.3").
	const char *toks[64];
	size_t tlens[64];
	size_t ntoks = 0;
	size_t pos = 0;
	while (pos < len) {
		while (pos < len && isspace((unsigned char)s[pos])) pos++;
		if (pos >= len) break;
		if (ntoks >= 64) return -1;
		size_t start = pos;
		while (pos < len && !isspace((unsigned char)s[pos])) pos++;
		toks[ntoks] = s + start;
		tlens[ntoks] = pos - start;
		ntoks++;
	}

	int matched = 1;
	int pre_allowed = 0;
	int has_any_comparator = 0;

	for (size_t i = 0; i < ntoks; i++) {
		// Hyphen range: A - B
		if (i + 2 < ntoks && tlens[i + 1] == 1 && toks[i + 1][0] == '-') {
			partial_ver pa, pb;
			if (parse_partial(toks[i], tlens[i], &pa) != 0) return -1;
			if (parse_partial(toks[i + 2], tlens[i + 2], &pb) != 0) return -1;
			comp_bounds ba, bb;
			int p1 = 0, p2 = 0;
			partial_to_bounds(OP_GE, &pa, &ba, &p1);
			partial_to_bounds(OP_LE, &pb, &bb, &p2);
			if (p1 && same_tuple(v, &pa)) pre_allowed = 1;
			if (p2 && same_tuple(v, &pb)) pre_allowed = 1;
			if (!check_bounds(v, &ba) || !check_bounds(v, &bb)) matched = 0;
			has_any_comparator = 1;
			i += 2;
			continue;
		}

		const char *t = toks[i];
		size_t tl = tlens[i];
		enum op_kind op = OP_EQ;
		size_t op_len = 0;

		if (tl >= 2 && t[0] == '>' && t[1] == '=') {
			op = OP_GE;
			op_len = 2;
		} else if (tl >= 2 && t[0] == '<' && t[1] == '=') {
			op = OP_LE;
			op_len = 2;
		} else if (tl >= 1 && t[0] == '>') {
			op = OP_GT;
			op_len = 1;
		} else if (tl >= 1 && t[0] == '<') {
			op = OP_LT;
			op_len = 1;
		} else if (tl >= 1 && t[0] == '=') {
			op = OP_EQ;
			op_len = 1;
		} else if (tl >= 1 && t[0] == '^') {
			op = OP_CARET;
			op_len = 1;
		} else if (tl >= 1 && t[0] == '~') {
			op = OP_TILDE;
			op_len = 1;
		}

		const char *vstr = t + op_len;
		size_t vlen = tl - op_len;
		if (vlen == 0) {
			if (i + 1 >= ntoks) return -1;
			i++;
			vstr = toks[i];
			vlen = tlens[i];
		}

		partial_ver pv;
		if (parse_partial(vstr, vlen, &pv) != 0) return -1;
		comp_bounds b;
		int pflag = 0;
		partial_to_bounds(op, &pv, &b, &pflag);
		if (pflag && same_tuple(v, &pv)) pre_allowed = 1;
		if (!check_bounds(v, &b)) matched = 0;
		has_any_comparator = 1;
	}

	if (!has_any_comparator) return 0;
	if (!matched) return 0;
	if (v->has_pre && !pre_allowed) return 0;
	return 1;
}

int hw_semver_satisfies(const hw_semver *v, const char *range) {
	if (!v || !range) return -1;
	const char *p = range;
	int any_ok = 0;
	for (;;) {
		const char *sep = strstr(p, "||");
		size_t clen = sep ? (size_t)(sep - p) : strlen(p);
		int rc = eval_clause(v, p, clen);
		if (rc < 0) return -1;
		if (rc == 1) any_ok = 1;
		if (!sep) break;
		p = sep + 2;
	}
	return any_ok;
}

int hw_semver_satisfies_str(const char *ver, const char *range) {
	hw_semver v;
	if (hw_semver_parse(ver, &v) != 0) return -1;
	return hw_semver_satisfies(&v, range);
}

const char *hw_semver_override_lookup(const hw_semver_override *rules, size_t nrules, const char *pkg_name,
                                      const char *req_range) {
	if (!rules || nrules == 0 || !pkg_name) return NULL;
	for (size_t i = 0; i < nrules; i++) {
		const hw_semver_override *r = &rules[i];
		if (!r->name || !r->version) continue;
		if (strcmp(r->name, "*") != 0 && strcmp(r->name, pkg_name) != 0) continue;
		if (!r->range || r->range[0] == '\0' || strcmp(r->range, "*") == 0) return r->version;
		if (req_range && strcmp(r->range, req_range) == 0) return r->version;
	}
	return NULL;
}
