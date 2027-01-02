/*
 * src/npm/pm_site.c - Native C11 static site generator for https://pm.eli.gift/.
 *
 * Run via: holywisp pm-build [out_dir]
 * Zero Node.js required: renders Markdown to semantic HTML with copiable
 * <pre><code> blocks, emits valid 1200x630 PNG Open Graph posters, auto-detects
 * repo icons/screenshots, builds an image grid for the Holt-style fullscreen
 * lightbox, and pulls live public packuments + tarballs from pm.int.eli.gift.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/sha256.h"
#include "holywisp/sha512.h"

#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

extern int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                                   size_t *out_len, long *out_status);
extern int hw_hnpm_cf_pages_deploy(const char *dir, const char *project, const char *domain, const char *account_id,
                                   const char *branch, int dry_run);
extern void hw_hnpm_notify_lil_xan(const char *event, const char *detail);
extern void hw_blake3_hex32(const uint8_t *data, size_t len, char out_hex[33]);
int hw_hnpm_pm_build_cli(int argc, char **argv);
int hw_hnpm_pm_verify_cli(int argc, char **argv);
int hw_hnpm_pm_deploy_cli(int argc, char **argv);
int hw_hnpm_pm_publish_static(const char *name, const char *ver, const char *tag, int is_public, const uint8_t *tgz,
                              size_t tgz_len, const char *sri, const char *sha1_hex, int dry_run);
int hw_pm_packument_upsert_member(const char *doc, const char *section_key, const char *member_key,
                                  const char *raw_value_json, char **out_json, size_t *out_len);
int hw_pm_site_resolve_cache_dir(char *out, size_t cap);
int hw_pm_site_cas_extract_hex(const char *tkey, char out_hex[129]);
int hw_pm_site_file_matches_sha512(const char *path, const char expected_hex[129], size_t *out_size);

typedef struct {
	int active;
	const char *name;
	const char *ver;
	const char *tag;
	int is_public;
	const uint8_t *tgz;
	size_t tgz_len;
	const char *sri;
	const char *sha1_hex;
	char sha512_hex[129];
} pm_publish_overlay;

static pm_publish_overlay g_overlay;

static const char *pm_resolve_src_path(const char *path, char *out, size_t cap) {
	if (!path || !out || cap == 0) return path;
	if (access(path, R_OK) == 0 || strncmp(path, "/home/dev/src/", 14) != 0) {
		snprintf(out, cap, "%s", path);
		return out;
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) {
		snprintf(out, cap, "%s", path);
		return out;
	}
	const char *rel = path + 14;
	snprintf(out, cap, "%s/src/%s", home, rel);
	if (access(out, R_OK) == 0) return out;
	if (strncmp(rel, "powermouse/", 11) == 0) {
		snprintf(out, cap, "%s/src/powerMouse/%s", home, rel + 11);
		if (access(out, R_OK) == 0) return out;
	}
	snprintf(out, cap, "%s/src/%s", home, rel);
	return out;
}

static int pm_b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static int pm_sri_sha512_to_hex(const char *sri, char out_hex[129]) {
	if (!sri || strncmp(sri, "sha512-", 7) != 0) return -1;
	const char *b64 = sri + 7;
	uint8_t raw[64];
	size_t out_n = 0;
	unsigned int acc = 0;
	int bits = 0;
	for (size_t i = 0; b64[i] && b64[i] != '='; i++) {
		int v = pm_b64_val((unsigned char)b64[i]);
		if (v < 0) return -1;
		acc = (acc << 6) | (unsigned int)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (out_n >= sizeof(raw)) return -1;
			raw[out_n++] = (uint8_t)((acc >> bits) & 0xffu);
		}
	}
	if (out_n != 64) return -1;
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < 64; i++) {
		out_hex[i * 2] = HEX[(raw[i] >> 4) & 0x0f];
		out_hex[i * 2 + 1] = HEX[raw[i] & 0x0f];
	}
	out_hex[128] = '\0';
	return 0;
}

#define PM_DEFAULT_ORIGIN "https://pm.int.eli.gift"
#define PM_DEFAULT_PUBLIC "https://pm.eli.gift"
#define PM_DEFAULT_GA4    "G-CK53145SLH"
#define PM_DEFAULT_OUT    "/tmp/pm-pages-dist"
#define PM_MAX_FILES_PKG  64
#define PM_MAX_FILE_BYTES (128u * 1024u)

#define PM_HOLYWISP_ICON_SRC "/home/dev/src/holyWisp/tools/pm-site/brand/holywisp.png"
#define PM_SYSCE_ICON_SRC    "/home/dev/src/holyWisp/src/npm/assets/systemya-blue.svg"
#define PM_VIBEOS_ICON_SRC   "/home/dev/src/holyWisp/src/npm/assets/vibeos-computer.png"
#define PM_MW_ICON_SRC       "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png"
#define PM_ESTROGEN_ICON_SRC "/home/dev/src/holyWisp/tools/pm-site/brand/estrogen.png"
#define PM_JS2WASM_ICON_SRC  "/home/dev/src/holyWisp/tools/pm-site/brand/js2wasm.svg"

const char *hw_pm_site_default_favicon_src(void);
const char *hw_pm_site_resolve_icon_src_buf(const char *pkg_name, char *out, size_t cap);
const char *hw_pm_site_resolve_icon_src(const char *pkg_name);
int hw_pm_site_icon_has_white_bg(const char *pkg_name);
const char *hw_pm_site_icon_css_override(void);

static const char *PM_TOR_ONION_SVG =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 64 64\">"
    "<circle cx=\"32\" cy=\"32\" r=\"30\" fill=\"#7d4698\"/>"
    "<circle cx=\"32\" cy=\"32\" r=\"22\" fill=\"none\" stroke=\"#fff\" stroke-width=\"3.5\" stroke-dasharray=\"69.1 69.1\" transform=\"rotate(-90 32 32)\"/>"
    "<circle cx=\"32\" cy=\"32\" r=\"14\" fill=\"none\" stroke=\"#fff\" stroke-width=\"3.5\" stroke-dasharray=\"44 44\" transform=\"rotate(-90 32 32)\"/>"
    "<circle cx=\"32\" cy=\"32\" r=\"6\" fill=\"#fff\"/>"
    "</svg>\n";

static const char *PM_AD_SETUP =
    "<script data-ad-setup>(function () {\n"
    "window.__reviqRewardedGate = true;\n"
    "window.addEventListener(\"error\", function (e) {\n"
    "var t = e && e.target;\n"
    "if (t && t.tagName === \"SCRIPT\" && t.src && t.src.indexOf(\"rev.iq/\") !== -1) window.__frRevFailed = true;\n"
    "if (t && t.tagName === \"SCRIPT\" && t.src && t.src.indexOf(\"doubleclick.net/tag/js/gpt.js\") !== -1) window.__frGptFailed = true;\n"
    "}, true);\n"
    "var add = EventTarget.prototype.addEventListener;\n"
    "EventTarget.prototype.addEventListener = function (type, fn, opts) {\n"
    "if (type === \"click\" && this instanceof Element && this.hasAttribute(\"data-google-rewarded\") && this.getAttribute(\"data-av-rewarded\") !== \"true\") return;\n"
    "return add.call(this, type, fn, opts);\n"
    "};\n"
    "var hold = function (e) {\n"
    "if (!e || e.__held || typeof e.makeRewardedVisible !== \"function\") return;\n"
    "e.__held = true;\n"
    "var show = e.makeRewardedVisible;\n"
    "e.makeRewardedVisible = function () { return true; };\n"
    "window.__heldRewarded = { slot: e.slot, show: function () { return show.call(e); } };\n"
    "window.dispatchEvent(new Event(\"rewarded-held\"));\n"
    "};\n"
    "var g = (window.googletag = window.googletag || {});\n"
    "g.cmd = g.cmd || [];\n"
    "g.cmd.push(function () {\n"
    "var p = window.googletag.pubads(), on = p.addEventListener, ds = window.googletag.destroySlots;\n"
    "if (typeof ds === \"function\") {\n"
    "window.googletag.destroySlots = function (slots) {\n"
    "var h = window.__heldRewarded;\n"
    "if (h && (!slots || slots.indexOf(h.slot) !== -1)) { window.__heldRewarded = null; window.dispatchEvent(new Event(\"rewarded-held\")); }\n"
    "return ds.apply(this, arguments);\n"
    "};\n"
    "}\n"
    "p.addEventListener = function (type, fn) {\n"
    "if (type === \"rewardedSlotReady\" && typeof fn === \"function\") return on.call(this, type, function (e) { hold(e); return fn.apply(this, arguments); });\n"
    "return on.apply(this, arguments);\n"
    "};\n"
    "on.call(p, \"rewardedSlotReady\", hold);\n"
    "});\n"
    "})();</script>";

typedef struct {
	const char *name;
	const char *repo_dir;
	const char *repo_url;
	const char *npm_url;
	const char *site_url;
	const char *desc;
	const char *icon_src;
	const char *favicon_src;
	const char *inline_svg;
	const char *accent_rgb;
} pm_pkg_meta;

static const pm_pkg_meta PM_META[] = {
    {"holywisp", "/home/dev/src/holyWisp", "https://github.com/Fracital/holyWisp",
     "https://www.npmjs.com/package/holywisp", "https://wisp.baby",
     "C11 Wisp v1/v2 relay, HTTP/3 edge server, native npm registry, and CLI", PM_HOLYWISP_ICON_SRC, NULL, NULL, NULL},
    {"@sysce/stomp", "/home/dev/src/powermouse", "https://github.com/Fracital/powerMouse",
     "https://www.npmjs.com/package/@sysce/stomp", "https://stomp.fracit.al",
     "STomp service-worker web proxy rewriter and native edge module", PM_SYSCE_ICON_SRC, NULL, NULL, NULL},
    {"@sysce/estrogen", "/home/dev/src/estrogen", "https://github.com/Fracital/estrogen",
     "https://www.npmjs.com/package/@sysce/estrogen", "https://estro.help",
     "Rust/WASM JS/HTML/CSS AST toolchain and bundler", PM_ESTROGEN_ICON_SRC, NULL, NULL, NULL},
    {"js2wasm", "/home/dev/src/powerMouse", "https://github.com/Fracital/powerMouse",
     "https://www.npmjs.com/package/js2wasm", NULL,
     "OXC-powered JavaScript-to-WebAssembly AOT compiler and AST scope-lifter CLI and ESM library", PM_JS2WASM_ICON_SRC,
     NULL, NULL, NULL},
    {"@sysce/js2wasm", "/home/dev/src/powerMouse", "https://github.com/Fracital/powerMouse",
     "https://www.npmjs.com/package/@sysce/js2wasm", NULL,
     "OXC-powered JavaScript-to-WebAssembly AOT compiler and AST scope-lifter CLI and ESM library", PM_JS2WASM_ICON_SRC,
     NULL, NULL, NULL},
    {"krunknative", "/home/dev/src/KrunkNative", "https://github.com/Fracital/KrunkNative",
     "https://www.npmjs.com/package/krunknative", "https://krunk.io",
     "Native C/WASM Krunker engine, SDK, and edge bridge", "/home/dev/src/KrunkNative/dist/web/favicon.png", NULL, NULL,
     NULL},
    {"@sysce/vibeos", "/home/dev/src/vibeos", "https://github.com/Fracital/vibeos",
     "https://www.npmjs.com/package/@sysce/vibeos", "https://vibeos.fracit.al",
     "Browser-native retro Windows desktop environment and runtime", PM_SYSCE_ICON_SRC, NULL, NULL, NULL},
    {"@sysce/vibebox", "/home/dev/src/vibeos", "https://github.com/Fracital/vibeos",
     "https://www.npmjs.com/package/@sysce/vibebox", "https://vibeos.fracit.al",
     "Virtual machine and headless inspection tooling for vibeOS", PM_SYSCE_ICON_SRC, NULL, NULL, NULL},
    {"vibeos", "/home/dev/src/vibeos", "https://github.com/Fracital/vibeos", "https://www.npmjs.com/package/vibeos",
     "https://vibeos.fracit.al", "Browser-native retro Windows desktop environment and runtime", PM_VIBEOS_ICON_SRC,
     NULL, NULL, NULL},
    {"vibedos", "/home/dev/src/vibeos", "https://github.com/Fracital/vibeos", "https://www.npmjs.com/package/vibedos",
     "https://vibeos.fracit.al", "DOS/Win16/Win32 execution and snapshot runtime for vibeOS", PM_VIBEOS_ICON_SRC, NULL,
     NULL, NULL},
    {"vibebox", "/home/dev/src/vibeos", "https://github.com/Fracital/vibeos", "https://www.npmjs.com/package/vibebox",
     "https://vibeos.fracit.al", "Virtual machine and headless inspection tooling for vibeOS", PM_VIBEOS_ICON_SRC, NULL,
     NULL, NULL},
    {"@holyunblocker/sdk", NULL, "https://github.com/Fracital/SystemYA",
     "https://www.npmjs.com/package/@holyunblocker/sdk", "https://holyunb.locker", "Holy Unblocker games catalog SDK",
     "/home/dev/src/estrogen/docs/assets/brands/holy-unblocker.svg", NULL, NULL, NULL},
    {"@mercuryworkshop/epoxy-transport", "/home/dev/src/EpoxyTransport", "https://github.com/Fracital/EpoxyTransport",
     "https://www.npmjs.com/package/@mercuryworkshop/epoxy-transport", NULL,
     "Fracital fork of Epoxy encrypted proxy transport",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"tor-js", "/home/dev/src/tor-js", "https://github.com/Fracital/tor-js", "https://www.npmjs.com/package/tor-js",
     NULL, "Fracital fork of Tor-in-JS / WASM transport", NULL, NULL, "tor", NULL},
    {"ultrablue", "/home/dev/src/Ultraviolet-App", "https://github.com/Fracital/UltraBlue",
     "https://www.npmjs.com/package/ultrablue", "https://ub.fracit.al/",
     "High-speed blue web proxy and service-worker rewriter (formerly Ultraviolet Deluxe).",
     "/home/dev/src/holyWisp/tools/pm-site/brand/ultrablue.svg",
     "/home/dev/src/holyWisp/tools/pm-site/brand/ultrablue.svg", NULL, NULL},
    {"@titaniumnetwork-dev/ultraviolet", NULL, "https://github.com/titaniumnetwork-dev/Ultraviolet",
     "https://www.npmjs.com/package/@titaniumnetwork-dev/ultraviolet", NULL,
     "Highly sophisticated web proxy for evading internet censorship using service workers",
     "/home/dev/src/holyWisp/tools/pm-site/brand/ultrablue.svg",
     "/home/dev/src/holyWisp/tools/pm-site/brand/ultrablue.svg", NULL, NULL},
    {"@mercuryworkshop/bare-mux", NULL, "https://github.com/MercuryWorkshop/bare-mux",
     "https://www.npmjs.com/package/@mercuryworkshop/bare-mux", NULL,
     "Multiplexed Bare transport interface for web proxies",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"@mercuryworkshop/scramjet", "/home/dev/src/scramjet", "https://github.com/MercuryWorkshop/scramjet",
     "https://www.npmjs.com/package/@mercuryworkshop/scramjet", NULL, "Scramjet service-worker web proxy rewriter",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"@mercuryworkshop/libcurl-transport", NULL, "https://github.com/MercuryWorkshop/libcurl.js",
     "https://www.npmjs.com/package/@mercuryworkshop/libcurl-transport", NULL,
     "libcurl/WASM encrypted transport for Bare-Mux", "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png",
     NULL, NULL, NULL},
    {"@mercuryworkshop/proxy-transports", NULL, "https://github.com/MercuryWorkshop/proxy-transports",
     "https://www.npmjs.com/package/@mercuryworkshop/proxy-transports", NULL,
     "Shared proxy transport interfaces and helpers", "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png",
     NULL, NULL, NULL},
    {"@mercuryworkshop/scramjet-controller", "/home/dev/src/scramjet", "https://github.com/MercuryWorkshop/scramjet",
     "https://www.npmjs.com/package/@mercuryworkshop/scramjet-controller", NULL,
     "Controller library for Scramjet service-worker registration",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
};

/* ---- Dynamic string buffer ---- */
typedef struct {
	char *data;
	size_t len;
	size_t cap;
} sb;

static void sb_init(sb *b) {
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static void sb_free(sb *b) {
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static int sb_reserve(sb *b, size_t add) {
	size_t need = b->len + add + 1;
	if (need <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap : 512;
	while (ncap < need) ncap *= 2;
	char *p = realloc(b->data, ncap);
	if (!p) return -1;
	b->data = p;
	b->cap = ncap;
	return 0;
}

static void sb_append_n(sb *b, const char *s, size_t n) {
	if (!s || n == 0) return;
	if (sb_reserve(b, n) != 0) return;
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

static void sb_puts(sb *b, const char *s) {
	if (s) sb_append_n(b, s, strlen(s));
}

static void sb_putc(sb *b, char c) {
	sb_append_n(b, &c, 1);
}

static void sb_esc_n(sb *b, const char *s, size_t n) {
	size_t run = 0;
	for (size_t i = 0; i < n; i++) {
		const char *rep = NULL;
		size_t rlen = 0;
		switch (s[i]) {
		case '&':
			rep = "&amp;";
			rlen = 5;
			break;
		case '<':
			rep = "&lt;";
			rlen = 4;
			break;
		case '>':
			rep = "&gt;";
			rlen = 4;
			break;
		case '"':
			rep = "&quot;";
			rlen = 6;
			break;
		default:
			continue;
		}
		if (i > run) sb_append_n(b, s + run, i - run);
		sb_append_n(b, rep, rlen);
		run = i + 1;
	}
	if (n > run) sb_append_n(b, s + run, n - run);
}

static void sb_esc(sb *b, const char *s) {
	if (s) sb_esc_n(b, s, strlen(s));
}

/* ---- Filesystem helpers ---- */
static int mkdir_p(const char *path) {
	char tmp[PATH_MAX];
	size_t n = strlen(path);
	if (n == 0 || n >= sizeof(tmp)) return -1;
	memcpy(tmp, path, n + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int write_file_bytes(const char *path, const void *data, size_t len) {
	char parent[PATH_MAX];
	snprintf(parent, sizeof(parent), "%s", path);
	char *slash = strrchr(parent, '/');
	if (slash && slash != parent) {
		*slash = '\0';
		if (mkdir_p(parent) != 0) return -1;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	close(fd);
	return 0;
}

static uint8_t *read_file_bytes(const char *path, size_t max_bytes, size_t *out_len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > max_bytes) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(fd, buf + off, sz - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR) continue;
			break;
		}
		off += (size_t)r;
	}
	close(fd);
	buf[off] = '\0';
	if (out_len) *out_len = off;
	return buf;
}

static int copy_file_simple(const char *src, const char *dst) {
	size_t len = 0;
	uint8_t *b = read_file_bytes(src, 16u * 1024u * 1024u, &len);
	if (!b) return -1;
	int rc = write_file_bytes(dst, b, len);
	free(b);
	return rc;
}

/* ---- Minimal valid 1200x630 PNG writer (CRC-32 + Adler-32 + stored zlib) ---- */
static uint32_t pm_crc32(const uint8_t *buf, size_t len) {
	static uint32_t tbl[256];
	static int inited = 0;
	if (!inited) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
			tbl[i] = c;
		}
		inited = 1;
	}
	uint32_t c = 0xffffffffu;
	for (size_t i = 0; i < len; i++) c = tbl[(c ^ buf[i]) & 0xffu] ^ (c >> 8);
	return c ^ 0xffffffffu;
}

static uint32_t pm_adler32(const uint8_t *buf, size_t len) {
	uint32_t s1 = 1, s2 = 0;
	for (size_t i = 0; i < len; i++) {
		s1 = (s1 + buf[i]) % 65521u;
		s2 = (s2 + s1) % 65521u;
	}
	return (s2 << 16) | s1;
}

static void put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)((v >> 24) & 0xffu);
	p[1] = (uint8_t)((v >> 16) & 0xffu);
	p[2] = (uint8_t)((v >> 8) & 0xffu);
	p[3] = (uint8_t)(v & 0xffu);
}

static void png_append_chunk(uint8_t **out, size_t *out_len, const char type[4], const uint8_t *data, size_t dlen) {
	size_t need = 12 + dlen;
	uint8_t *n = realloc(*out, *out_len + need);
	if (!n) return;
	*out = n;
	uint8_t *p = n + *out_len;
	put_be32(p, (uint32_t)dlen);
	memcpy(p + 4, type, 4);
	if (dlen > 0 && data) memcpy(p + 8, data, dlen);
	uint32_t crc = pm_crc32(p + 4, 4 + dlen);
	put_be32(p + 8 + dlen, crc);
	*out_len += need;
}

/* Compact 5x7 ASCII bitmap font (0x20..0x7E, 5 column bytes per glyph, LSB = top row). */
static const uint8_t FONT_5X7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5f, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7f, 0x14, 0x7f, 0x14}, /* '#' */
    {0x24, 0x2a, 0x7f, 0x2a, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* '\'' */
    {0x00, 0x1c, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1c, 0x00}, /* ')' */
    {0x14, 0x08, 0x3e, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3e, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, /* '0' */
    {0x00, 0x42, 0x7f, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4b, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7f, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1e}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3e}, /* '@' */
    {0x7e, 0x11, 0x11, 0x11, 0x7e}, /* 'A' */
    {0x7f, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3e, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7f, 0x41, 0x41, 0x22, 0x1c}, /* 'D' */
    {0x7f, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7f, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, /* 'G' */
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, /* 'H' */
    {0x00, 0x41, 0x7f, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3f, 0x01}, /* 'J' */
    {0x7f, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7f, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, /* 'M' */
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, /* 'N' */
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, /* 'O' */
    {0x7f, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, /* 'Q' */
    {0x7f, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7f, 0x01, 0x01}, /* 'T' */
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, /* 'U' */
    {0x1f, 0x20, 0x40, 0x20, 0x1f}, /* 'V' */
    {0x3f, 0x40, 0x38, 0x40, 0x3f}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7f, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\\' */
    {0x00, 0x41, 0x41, 0x7f, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7f, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7f}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7e, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0c, 0x52, 0x52, 0x52, 0x3e}, /* 'g' */
    {0x7f, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7d, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3d, 0x00}, /* 'j' */
    {0x7f, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7f, 0x40, 0x00}, /* 'l' */
    {0x7c, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7c, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7c, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7c}, /* 'q' */
    {0x7c, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3f, 0x44, 0x40, 0x20}, /* 't' */
    {0x3c, 0x40, 0x40, 0x20, 0x7c}, /* 'u' */
    {0x1c, 0x20, 0x40, 0x20, 0x1c}, /* 'v' */
    {0x3c, 0x40, 0x30, 0x40, 0x3c}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0c, 0x50, 0x50, 0x50, 0x3c}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4c, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7f, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x08, 0x04, 0x08, 0x10, 0x08}, /* '~' */
};

static void fill_rect(uint8_t *raw, size_t stride, uint32_t w, uint32_t h, uint32_t x0, uint32_t y0, uint32_t rw,
                      uint32_t rh, uint8_t r, uint8_t g, uint8_t b) {
	uint32_t x1 = (x0 + rw > w) ? w : x0 + rw;
	uint32_t y1 = (y0 + rh > h) ? h : y0 + rh;
	for (uint32_t y = y0; y < y1; y++) {
		uint8_t *row = raw + (size_t)y * stride;
		for (uint32_t x = x0; x < x1; x++) {
			row[1 + x * 3] = r;
			row[1 + x * 3 + 1] = g;
			row[1 + x * 3 + 2] = b;
		}
	}
}

static void draw_text_5x7(uint8_t *raw, size_t stride, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t scale,
                          uint8_t r, uint8_t g, uint8_t b, const char *text) {
	if (!text || scale == 0) return;
	uint32_t cx = x;
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		unsigned char c = *p;
		if (c < 0x20 || c > 0x7e) c = ' ';
		const uint8_t *glyph = FONT_5X7[c - 0x20];
		for (uint32_t col = 0; col < 5; col++) {
			uint8_t bits = glyph[col];
			for (uint32_t row = 0; row < 7; row++) {
				if (bits & (1u << row)) {
					fill_rect(raw, stride, w, h, cx + col * scale, y + row * scale, scale, scale, r, g, b);
				}
			}
		}
		cx += 6 * scale;
		if (cx + 6 * scale >= w - 56) break;
	}
}

static void pkg_accent_rgb(const char *name, uint8_t *r, uint8_t *g, uint8_t *b) {
	*r = 56;
	*g = 189;
	*b = 248;
	if (!name) return;
	if (strcmp(name, "holywisp") == 0) {
		*r = 11;
		*g = 87;
		*b = 208;
	} else if (strcmp(name, "@sysce/stomp") == 0) {
		*r = 59;
		*g = 130;
		*b = 246;
	} else if (strcmp(name, "@sysce/estrogen") == 0) {
		*r = 244;
		*g = 114;
		*b = 182;
	} else if (strcmp(name, "krunknative") == 0) {
		*r = 245;
		*g = 158;
		*b = 11;
	} else if (strcmp(name, "@holyunblocker/sdk") == 0) {
		*r = 16;
		*g = 185;
		*b = 129;
	} else if (strcmp(name, "ultrablue") == 0 || strcmp(name, "@titaniumnetwork-dev/ultraviolet") == 0 ||
	           strcmp(name, "@sysce/ultraviolet") == 0) {
		*r = 37;
		*g = 99;
		*b = 235;
	} else if (strcmp(name, "tor-js") == 0) {
		*r = 125;
		*g = 70;
		*b = 152;
	}
}

static int write_poster_png(const char *path, const char *title, const char *version, const char *desc, const char *cmd,
                            uint8_t ar, uint8_t ag, uint8_t ab) {
	const uint32_t w = 1200, h = 630;
	size_t stride = 1 + (size_t)w * 3;
	size_t raw_len = stride * h;
	uint8_t *raw = calloc(1, raw_len);
	if (!raw) return -1;
	/* Dark-slate background (#14161b) with subtle 40px dot grid. */
	for (uint32_t y = 0; y < h; y++) {
		uint8_t *row = raw + (size_t)y * stride;
		row[0] = 0;
		int gy = (y % 40 == 0);
		for (uint32_t x = 0; x < w; x++) {
			int dot = gy && (x % 40 == 0);
			row[1 + x * 3] = dot ? 42 : 20;
			row[1 + x * 3 + 1] = dot ? 47 : 22;
			row[1 + x * 3 + 2] = dot ? 56 : 27;
		}
	}
	/* Outer frame & top accent stripe. */
	fill_rect(raw, stride, w, h, 40, 40, w - 80, 10, ar, ag, ab);
	fill_rect(raw, stride, w, h, 40, 50, 2, h - 90, 43, 48, 58);
	fill_rect(raw, stride, w, h, w - 42, 50, 2, h - 90, 43, 48, 58);
	fill_rect(raw, stride, w, h, 40, h - 42, w - 80, 2, 43, 48, 58);

	/* Right-side accent geometric bars. */
	fill_rect(raw, stride, w, h, w - 120, 110, 44, 10, ar, ag, ab);
	fill_rect(raw, stride, w, h, w - 150, 134, 74, 6, 43, 48, 58);

	/* Kicker. */
	draw_text_5x7(raw, stride, w, h, 80, 96, 3, 154, 164, 178, "PM.ELI.GIFT  //  HOLYWISP REGISTRY");

	/* Title (auto-scaled so long scoped names fit cleanly). */
	const char *t = (title && title[0]) ? title : "pm.eli.gift";
	size_t tlen = strlen(t);
	uint32_t tscale = (tlen <= 16) ? 8 : (tlen <= 24) ? 6 : 5;
	draw_text_5x7(raw, stride, w, h, 80, 175, tscale, 245, 247, 250, t);

	/* Version badge line. */
	char vline[128];
	snprintf(vline, sizeof(vline), "v%s", (version && version[0]) ? version : "latest");
	draw_text_5x7(raw, stride, w, h, 80, 265, 4, ar, ag, ab, (version && version[0] == 'v') ? version : vline);

	/* Description wrapped up to 2 lines (max ~54 chars/line at scale 3). */
	if (desc && desc[0]) {
		char l1[64] = "", l2[64] = "";
		size_t dlen = strlen(desc);
		size_t cut = (dlen > 54) ? 54 : dlen;
		if (dlen > 54) {
			while (cut > 20 && desc[cut] != ' ') cut--;
		}
		memcpy(l1, desc, cut);
		l1[cut] = '\0';
		draw_text_5x7(raw, stride, w, h, 80, 340, 3, 200, 206, 216, l1);
		if (cut < dlen) {
			const char *p2 = desc + cut;
			while (*p2 == ' ') p2++;
			size_t n2 = strlen(p2);
			if (n2 > 54) n2 = 54;
			memcpy(l2, p2, n2);
			l2[n2] = '\0';
			draw_text_5x7(raw, stride, w, h, 80, 378, 3, 200, 206, 216, l2);
		}
	}

	/* Bottom command box (#1f232b fill, #3c4352 border). */
	fill_rect(raw, stride, w, h, 80, 468, w - 160, 74, 31, 35, 43);
	fill_rect(raw, stride, w, h, 80, 468, w - 160, 2, 60, 67, 82);
	fill_rect(raw, stride, w, h, 80, 540, w - 160, 2, 60, 67, 82);
	fill_rect(raw, stride, w, h, 80, 468, 2, 74, 60, 67, 82);
	fill_rect(raw, stride, w, h, w - 82, 468, 2, 74, 60, 67, 82);
	draw_text_5x7(raw, stride, w, h, 108, 495, 3, 152, 195, 121, (cmd && cmd[0]) ? cmd : "$ holywisp install");

	/* Stored zlib stream: 2-byte header + N * (5 + block) + 4-byte Adler-32. */
	size_t max_blk = 65535;
	size_t nblk = (raw_len + max_blk - 1) / max_blk;
	size_t zlen = 2 + nblk * 5 + raw_len + 4;
	uint8_t *zbuf = malloc(zlen);
	if (!zbuf) {
		free(raw);
		return -1;
	}
	zbuf[0] = 0x78;
	zbuf[1] = 0x01;
	size_t zp = 2, rp = 0;
	while (rp < raw_len) {
		size_t bl = raw_len - rp;
		if (bl > max_blk) bl = max_blk;
		uint8_t bfinal = (rp + bl >= raw_len) ? 1 : 0;
		zbuf[zp++] = bfinal;
		zbuf[zp++] = (uint8_t)(bl & 0xffu);
		zbuf[zp++] = (uint8_t)((bl >> 8) & 0xffu);
		uint16_t nlen = (uint16_t)(~bl);
		zbuf[zp++] = (uint8_t)(nlen & 0xffu);
		zbuf[zp++] = (uint8_t)((nlen >> 8) & 0xffu);
		memcpy(zbuf + zp, raw + rp, bl);
		zp += bl;
		rp += bl;
	}
	put_be32(zbuf + zp, pm_adler32(raw, raw_len));
	zp += 4;
	free(raw);

	static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	uint8_t *png = malloc(8);
	if (!png) {
		free(zbuf);
		return -1;
	}
	memcpy(png, sig, 8);
	size_t plen = 8;
	uint8_t ihdr[13];
	put_be32(ihdr, w);
	put_be32(ihdr + 4, h);
	ihdr[8] = 8;
	ihdr[9] = 2;
	ihdr[10] = 0;
	ihdr[11] = 0;
	ihdr[12] = 0;
	png_append_chunk(&png, &plen, "IHDR", ihdr, 13);
	png_append_chunk(&png, &plen, "IDAT", zbuf, zp);
	png_append_chunk(&png, &plen, "IEND", NULL, 0);
	free(zbuf);
	int rc = write_file_bytes(path, png, plen);
	free(png);
	return rc;
}

static int find_and_copy_repo_poster(const char *repo_dir, const char *dst_path) {
	if (!repo_dir) return -1;
	static const uint8_t PNG_SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	static const char *const cands[] = {"POSTER.png",      "poster.png",        "docs/assets/poster.png",
	                                    "docs/poster.png", "public/poster.png", "public/og.png"};
	for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
		char src[PATH_MAX];
		int sn = snprintf(src, sizeof(src), "%s/%s", repo_dir, cands[i]);
		if (sn < 0 || (size_t)sn >= sizeof(src)) continue;
		size_t len = 0;
		uint8_t *b = read_file_bytes(src, 8u * 1024u * 1024u, &len);
		if (b && len >= 8 && memcmp(b, PNG_SIG, 8) == 0) {
			int rc = write_file_bytes(dst_path, b, len);
			free(b);
			return rc;
		}
		free(b);
	}
	return -1;
}

/* ---- Native C11 Markdown -> HTML renderer (with allowlisted HTML + relative asset rewriting) ---- */
typedef struct {
	const char *repo_dir;
	const char *out_dir;
	const char *slug;
} md_ctx;

typedef struct {
	const char *s;
	uint8_t len;
} pm_lit;

#define PM_LIT(x) {x, (uint8_t)(sizeof(x) - 1)}

static int md_match_lit_ci(const pm_lit *list, size_t count, const char *name, size_t nlen) {
	unsigned char c0 = nlen ? ((unsigned char)name[0] | 0x20u) : 0u;
	for (size_t i = 0; i < count; i++) {
		if (list[i].len == nlen && (nlen == 0 || c0 == (unsigned char)list[i].s[0]) &&
		    strncasecmp(name, list[i].s, nlen) == 0) {
			return 1;
		}
	}
	return 0;
}

static int md_is_allowed_tag(const char *name, size_t nlen) {
	static const pm_lit tags[] = {
	    PM_LIT("div"),        PM_LIT("span"),    PM_LIT("p"),      PM_LIT("br"),   PM_LIT("hr"),      PM_LIT("a"),
	    PM_LIT("img"),        PM_LIT("picture"), PM_LIT("source"), PM_LIT("table"), PM_LIT("thead"),  PM_LIT("tbody"),
	    PM_LIT("tfoot"),      PM_LIT("tr"),      PM_LIT("th"),     PM_LIT("td"),   PM_LIT("details"), PM_LIT("summary"),
	    PM_LIT("code"),       PM_LIT("pre"),     PM_LIT("strong"), PM_LIT("b"),    PM_LIT("em"),      PM_LIT("i"),
	    PM_LIT("sub"),        PM_LIT("sup"),     PM_LIT("ul"),     PM_LIT("ol"),   PM_LIT("li"),      PM_LIT("h1"),
	    PM_LIT("h2"),         PM_LIT("h3"),      PM_LIT("h4"),     PM_LIT("blockquote")};
	return md_match_lit_ci(tags, sizeof(tags) / sizeof(tags[0]), name, nlen);
}

static int md_is_block_tag(const char *name, size_t nlen) {
	static const pm_lit tags[] = {
	    PM_LIT("div"),    PM_LIT("table"),  PM_LIT("thead"),   PM_LIT("tbody"),   PM_LIT("tfoot"),
	    PM_LIT("tr"),     PM_LIT("th"),     PM_LIT("td"),      PM_LIT("picture"), PM_LIT("source"),
	    PM_LIT("details"), PM_LIT("summary"), PM_LIT("p"),     PM_LIT("ul"),      PM_LIT("ol"),
	    PM_LIT("li"),     PM_LIT("hr"),     PM_LIT("br"),      PM_LIT("img"),     PM_LIT("a")};
	return md_match_lit_ci(tags, sizeof(tags) / sizeof(tags[0]), name, nlen);
}

static int md_is_allowed_attr(const char *name, size_t nlen) {
	static const pm_lit attrs[] = {
	    PM_LIT("href"),  PM_LIT("src"),     PM_LIT("srcset"),  PM_LIT("alt"),   PM_LIT("title"),
	    PM_LIT("width"), PM_LIT("height"),  PM_LIT("align"),   PM_LIT("valign"), PM_LIT("colspan"),
	    PM_LIT("rowspan"), PM_LIT("media"), PM_LIT("open")};
	return md_match_lit_ci(attrs, sizeof(attrs) / sizeof(attrs[0]), name, nlen);
}

static int md_url_dangerous(const char *u, size_t ulen) {
	while (ulen > 0 && isspace((unsigned char)*u)) {
		u++;
		ulen--;
	}
	if (ulen == 0) return 0;
	switch ((unsigned char)u[0] | 0x20u) {
	case 'j':
		return ulen >= 11 && strncasecmp(u, "javascript:", 11) == 0;
	case 'd':
		return ulen >= 5 && strncasecmp(u, "data:", 5) == 0;
	case 'v':
		return ulen >= 9 && strncasecmp(u, "vbscript:", 9) == 0;
	default:
		return 0;
	}
}

static int md_rewrite_rel_asset(const md_ctx *ctx, const char *rel, size_t rlen, char *out, size_t cap) {
	if (!ctx || !ctx->repo_dir || !ctx->out_dir || !ctx->slug || rlen == 0 || rlen >= 512) return 0;
	char clean[512];
	size_t s = 0;
	while (s + 1 < rlen && rel[s] == '.' && rel[s + 1] == '/') s += 2;
	size_t n = rlen - s;
	if (n == 0 || n >= sizeof(clean)) return 0;
	memcpy(clean, rel + s, n);
	clean[n] = '\0';
	/* Strip query/fragment when reading from disk. */
	char *q = strpbrk(clean, "?#");
	if (q) *q = '\0';
	if (!clean[0] || clean[0] == '/' || strstr(clean, "://") != NULL || strstr(clean, "..") != NULL) return 0;

	char src[PATH_MAX], dst[PATH_MAX];
	if (snprintf(src, sizeof(src), "%s/%s", ctx->repo_dir, clean) >= (int)sizeof(src)) return 0;
	if (snprintf(dst, sizeof(dst), "%s/assets/%s/repo/%s", ctx->out_dir, ctx->slug, clean) >= (int)sizeof(dst)) {
		return 0;
	}
	struct stat st_dst;
	if (stat(dst, &st_dst) != 0) {
		size_t flen = 0;
		uint8_t *fb = read_file_bytes(src, 8u * 1024u * 1024u, &flen);
		if (!fb) return 0;
		int wrc = write_file_bytes(dst, fb, flen);
		free(fb);
		if (wrc != 0) return 0;
	}
	if (snprintf(out, cap, "/assets/%s/repo/%s", ctx->slug, clean) >= (int)cap) return 0;
	return 1;
}

static size_t md_emit_safe_html_tag(sb *out, const md_ctx *ctx, const char *s, size_t len) {
	if (len < 3 || s[0] != '<') return 0;
	size_t gt = 1;
	int in_q = 0;
	while (gt < len) {
		if (in_q) {
			if (s[gt] == in_q) in_q = 0;
		} else if (s[gt] == '"' || s[gt] == '\'') {
			in_q = s[gt];
		} else if (s[gt] == '>') {
			break;
		}
		gt++;
	}
	if (gt >= len || gt > 1024) return 0;

	size_t p = 1;
	int is_close = 0;
	if (s[p] == '/') {
		is_close = 1;
		p++;
	}
	size_t ns = p;
	while (p < gt && isalnum((unsigned char)s[p])) p++;
	size_t nlen = p - ns;
	if (nlen == 0 || !md_is_allowed_tag(s + ns, nlen)) return 0;

	if (is_close) {
		sb_puts(out, "</");
		for (size_t k = 0; k < nlen; k++) sb_putc(out, (char)tolower((unsigned char)s[ns + k]));
		sb_putc(out, '>');
		return gt + 1;
	}

	sb_putc(out, '<');
	for (size_t k = 0; k < nlen; k++) sb_putc(out, (char)tolower((unsigned char)s[ns + k]));

	while (p < gt) {
		while (p < gt && isspace((unsigned char)s[p])) p++;
		if (p >= gt || s[p] == '/') break;
		size_t as = p;
		while (p < gt && (isalnum((unsigned char)s[p]) || s[p] == '-' || s[p] == '_')) p++;
		size_t alen = p - as;
		if (alen == 0) break;
		while (p < gt && isspace((unsigned char)s[p])) p++;
		const char *vs = NULL;
		size_t vlen = 0;
		if (p < gt && s[p] == '=') {
			p++;
			while (p < gt && isspace((unsigned char)s[p])) p++;
			if (p < gt && (s[p] == '"' || s[p] == '\'')) {
				char q = s[p++];
				vs = s + p;
				while (p < gt && s[p] != q) p++;
				vlen = (size_t)((s + p) - vs);
				if (p < gt && s[p] == q) p++;
			} else {
				vs = s + p;
				while (p < gt && !isspace((unsigned char)s[p]) && s[p] != '/') p++;
				vlen = (size_t)((s + p) - vs);
			}
		}
		if (!md_is_allowed_attr(s + as, alen)) continue;
		unsigned char a0 = alen ? ((unsigned char)s[as] | 0x20u) : 0u;
		int is_href = (alen == 4 && a0 == 'h' && strncasecmp(s + as, "href", 4) == 0);
		int is_src = (alen == 3 && a0 == 's' && strncasecmp(s + as, "src", 3) == 0);
		int is_srcset = (alen == 6 && a0 == 's' && strncasecmp(s + as, "srcset", 6) == 0);
		if (vs && (is_href || is_src || is_srcset) && md_url_dangerous(vs, vlen)) continue;

		sb_putc(out, ' ');
		for (size_t k = 0; k < alen; k++) sb_putc(out, (char)tolower((unsigned char)s[as + k]));
		if (vs) {
			sb_puts(out, "=\"");
			char rew[PATH_MAX];
			if ((is_src || is_srcset) && md_rewrite_rel_asset(ctx, vs, vlen, rew, sizeof(rew))) {
				sb_esc(out, rew);
			} else {
				sb_esc_n(out, vs, vlen);
			}
			sb_putc(out, '"');
		}
	}
	sb_putc(out, '>');
	return gt + 1;
}

static int md_is_ascii_punct(unsigned char c) {
	return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}

static int md_is_word_char(unsigned char c) {
	return isalnum(c) || c == '_';
}

static size_t md_find_code_span_end(const char *s, size_t len, size_t start, size_t bt_len) {
	size_t p = start;
	while (p < len) {
		if (s[p] == '`') {
			size_t run = 0;
			while (p + run < len && s[p + run] == '`') run++;
			if (run == bt_len) return p;
			p += run;
		} else {
			p++;
		}
	}
	return len;
}

static size_t md_find_delim_end(const char *s, size_t len, size_t start, const char *delim, size_t dlen,
                                int word_boundary) {
	size_t p = start;
	while (p + dlen <= len) {
		if (s[p] == '\\' && p + 1 < len) {
			p += 2;
			continue;
		}
		if (s[p] == '`') {
			size_t bt = 0;
			while (p + bt < len && s[p + bt] == '`') bt++;
			size_t end = md_find_code_span_end(s, len, p + bt, bt);
			if (end < len) {
				p = end + bt;
				continue;
			}
			p += bt;
			continue;
		}
		if (memcmp(s + p, delim, dlen) == 0) {
			/* Reject empty or trailing-whitespace-before-close emphasis spans. */
			if (p > start && !isspace((unsigned char)s[p - 1])) {
				int after_ok = 1;
				if (word_boundary && p + dlen < len && md_is_word_char((unsigned char)s[p + dlen])) {
					after_ok = 0;
				}
				/* Avoid consuming part of a longer run of the same marker for single/double delim. */
				if (dlen == 1 && p + 1 < len && s[p + 1] == delim[0]) after_ok = 0;
				if (after_ok) return p;
			}
		}
		p++;
	}
	return len;
}

static int md_parse_link_dest(const char *s, size_t len, size_t start, size_t *url_start, size_t *url_len,
                              size_t *after_paren) {
	size_t p = start;
	while (p < len && (s[p] == ' ' || s[p] == '\t')) p++;
	if (p >= len) return 0;
	if (s[p] == '<') {
		p++;
		size_t us = p;
		while (p < len && s[p] != '>' && s[p] != '\n') p++;
		if (p >= len || s[p] != '>') return 0;
		*url_start = us;
		*url_len = p - us;
		p++;
	} else {
		size_t us = p;
		int depth = 0;
		while (p < len && s[p] != '\n') {
			if (s[p] == '\\' && p + 1 < len) {
				p += 2;
				continue;
			}
			if (s[p] == '(') {
				depth++;
			} else if (s[p] == ')') {
				if (depth == 0) break;
				depth--;
			} else if (s[p] == ' ' || s[p] == '\t') {
				break;
			}
			p++;
		}
		*url_start = us;
		*url_len = p - us;
	}
	while (p < len && (s[p] == ' ' || s[p] == '\t')) p++;
	/* Optional "title" or 'title' */
	if (p < len && (s[p] == '"' || s[p] == '\'')) {
		char q = s[p++];
		while (p < len && s[p] != q && s[p] != '\n') {
			if (s[p] == '\\' && p + 1 < len)
				p += 2;
			else
				p++;
		}
		if (p >= len || s[p] != q) return 0;
		p++;
		while (p < len && (s[p] == ' ' || s[p] == '\t')) p++;
	}
	if (p >= len || s[p] != ')') return 0;
	*after_paren = p + 1;
	return 1;
}

static size_t md_find_link_label_end(const char *s, size_t len, size_t start) {
	size_t p = start;
	int depth = 1;
	while (p < len) {
		if (s[p] == '\\' && p + 1 < len) {
			p += 2;
			continue;
		}
		if (s[p] == '`') {
			size_t bt = 0;
			while (p + bt < len && s[p + bt] == '`') bt++;
			size_t end = md_find_code_span_end(s, len, p + bt, bt);
			if (end < len) {
				p = end + bt;
				continue;
			}
			p += bt;
			continue;
		}
		if (s[p] == '[') {
			depth++;
		} else if (s[p] == ']') {
			depth--;
			if (depth == 0) return p;
		}
		p++;
	}
	return len;
}

static void md_inline(sb *out, const md_ctx *ctx, const char *s, size_t len) {
	size_t i = 0;
	while (i < len) {
		/* Backslash escape for ASCII punctuation. */
		if (s[i] == '\\' && i + 1 < len && md_is_ascii_punct((unsigned char)s[i + 1])) {
			sb_esc_n(out, s + i + 1, 1);
			i += 2;
			continue;
		}
		/* Inline code spans (1 or more backticks, zero Markdown parsing inside). */
		if (s[i] == '`') {
			size_t bt = 0;
			while (i + bt < len && s[i + bt] == '`') bt++;
			size_t e = md_find_code_span_end(s, len, i + bt, bt);
			if (e < len) {
				size_t cs = i + bt;
				size_t ce = e;
				if (ce - cs >= 2 && s[cs] == ' ' && s[ce - 1] == ' ') {
					int all_space = 1;
					for (size_t k = cs; k < ce; k++) {
						if (s[k] != ' ') {
							all_space = 0;
							break;
						}
					}
					if (!all_space) {
						cs++;
						ce--;
					}
				}
				sb_puts(out, "<code>");
				sb_esc_n(out, s + cs, ce - cs);
				sb_puts(out, "</code>");
				i = e + bt;
				continue;
			}
			sb_esc_n(out, s + i, bt);
			i += bt;
			continue;
		}
		/* HTML comments <!-- ... --> */
		if (i + 3 < len && memcmp(s + i, "<!--", 4) == 0) {
			size_t p = i + 4;
			while (p + 2 < len && memcmp(s + p, "-->", 3) != 0) p++;
			if (p + 2 < len) {
				i = p + 3;
				continue;
			}
		}
		/* Autolinks <https://...> or <http://...> */
		if (s[i] == '<' && i + 7 < len && ((unsigned char)s[i + 1] | 0x20u) == 'h' &&
		    ((i + 8 < len && strncasecmp(s + i + 1, "https://", 8) == 0) ||
		     strncasecmp(s + i + 1, "http://", 7) == 0)) {
			size_t p = i + 1;
			while (p < len && s[p] != '>' && !isspace((unsigned char)s[p])) p++;
			if (p < len && s[p] == '>') {
				size_t ulen = p - (i + 1);
				sb_puts(out, "<a href=\"");
				sb_esc_n(out, s + i + 1, ulen);
				sb_puts(out, "\" rel=\"noopener\">");
				sb_esc_n(out, s + i + 1, ulen);
				sb_puts(out, "</a>");
				i = p + 1;
				continue;
			}
		}
		/* Images ![alt](url "title") */
		if (s[i] == '!' && i + 1 < len && s[i + 1] == '[') {
			size_t mid = md_find_link_label_end(s, len, i + 2);
			if (mid + 1 < len && s[mid] == ']' && s[mid + 1] == '(') {
				size_t us = 0, ulen = 0, after = 0;
				if (md_parse_link_dest(s, len, mid + 2, &us, &ulen, &after) && ulen > 0 &&
				    !md_url_dangerous(s + us, ulen)) {
					char rew[PATH_MAX];
					sb_puts(out, "<img src=\"");
					if (md_rewrite_rel_asset(ctx, s + us, ulen, rew, sizeof(rew))) {
						sb_esc(out, rew);
					} else {
						sb_esc_n(out, s + us, ulen);
					}
					sb_puts(out, "\" alt=\"");
					sb_esc_n(out, s + i + 2, mid - (i + 2));
					sb_puts(out, "\">");
					i = after;
					continue;
				}
			}
		}
		/* Links [text](url "title") with nested brackets (e.g. badge images). */
		if (s[i] == '[') {
			size_t mid = md_find_link_label_end(s, len, i + 1);
			if (mid + 1 < len && s[mid] == ']' && s[mid + 1] == '(') {
				size_t us = 0, ulen = 0, after = 0;
				if (md_parse_link_dest(s, len, mid + 2, &us, &ulen, &after) && ulen > 0 &&
				    !md_url_dangerous(s + us, ulen)) {
					sb_puts(out, "<a href=\"");
					sb_esc_n(out, s + us, ulen);
					sb_puts(out, "\" rel=\"noopener\">");
					md_inline(out, ctx, s + i + 1, mid - (i + 1));
					sb_puts(out, "</a>");
					i = after;
					continue;
				}
			}
		}
		/* Bold + Italic ***text*** or ___text___ */
		if (i + 2 < len && ((s[i] == '*' && s[i + 1] == '*' && s[i + 2] == '*') ||
		                    (s[i] == '_' && s[i + 1] == '_' && s[i + 2] == '_' &&
		                     (i == 0 || !md_is_word_char((unsigned char)s[i - 1]))))) {
			const char *dm = (s[i] == '*') ? "***" : "___";
			int wb = (s[i] == '_');
			if (i + 3 < len && !isspace((unsigned char)s[i + 3])) {
				size_t e = md_find_delim_end(s, len, i + 3, dm, 3, wb);
				if (e < len) {
					sb_puts(out, "<strong><em>");
					md_inline(out, ctx, s + i + 3, e - (i + 3));
					sb_puts(out, "</em></strong>");
					i = e + 3;
					continue;
				}
			}
		}
		/* Bold **text** or __text__ (word-boundary guarded for __). */
		if (i + 1 < len &&
		    ((s[i] == '*' && s[i + 1] == '*') ||
		     (s[i] == '_' && s[i + 1] == '_' && (i == 0 || !md_is_word_char((unsigned char)s[i - 1]))))) {
			const char *dm = (s[i] == '*') ? "**" : "__";
			int wb = (s[i] == '_');
			if (i + 2 < len && !isspace((unsigned char)s[i + 2])) {
				size_t e = md_find_delim_end(s, len, i + 2, dm, 2, wb);
				if (e < len) {
					sb_puts(out, "<strong>");
					md_inline(out, ctx, s + i + 2, e - (i + 2));
					sb_puts(out, "</strong>");
					i = e + 2;
					continue;
				}
			}
		}
		/* Strikethrough ~~text~~ */
		if (i + 1 < len && s[i] == '~' && s[i + 1] == '~') {
			if (i + 2 < len && !isspace((unsigned char)s[i + 2])) {
				size_t e = md_find_delim_end(s, len, i + 2, "~~", 2, 0);
				if (e < len) {
					sb_puts(out, "<del>");
					md_inline(out, ctx, s + i + 2, e - (i + 2));
					sb_puts(out, "</del>");
					i = e + 2;
					continue;
				}
			}
		}
		/* Italic *text* or _text_ (word-boundary guarded for _ so foo_bar_baz is untouched). */
		if ((s[i] == '*' || (s[i] == '_' && (i == 0 || !md_is_word_char((unsigned char)s[i - 1])))) && i + 1 < len &&
		    s[i + 1] != s[i] && !isspace((unsigned char)s[i + 1])) {
			const char *dm = (s[i] == '*') ? "*" : "_";
			int wb = (s[i] == '_');
			size_t e = md_find_delim_end(s, len, i + 1, dm, 1, wb);
			if (e < len) {
				sb_puts(out, "<em>");
				md_inline(out, ctx, s + i + 1, e - (i + 1));
				sb_puts(out, "</em>");
				i = e + 1;
				continue;
			}
		}
		/* Allowlisted inline HTML tags. */
		if (s[i] == '<') {
			size_t adv = md_emit_safe_html_tag(out, ctx, s + i, len - i);
			if (adv > 0) {
				i += adv;
				continue;
			}
		}
		sb_esc_n(out, s + i, 1);
		i++;
	}
}

static void append_code_block(sb *out, const char *lang, const char *code, size_t len) {
	const char *lbl = (lang && lang[0]) ? lang : "text";
	sb_puts(out, "<div class=\"code-block\"><div class=\"code-head\"><span>");
	sb_esc(out, lbl);
	sb_puts(
	    out,
	    "</span><button type=\"button\" class=\"copy-btn\" data-copy>Copy</button></div><pre><code class=\"language-");
	sb_esc(out, lbl);
	sb_puts(out, "\">");
	sb_esc_n(out, code, len);
	sb_puts(out, "</code></pre></div>\n");
}

static int md_is_table_sep(const char *line, size_t len) {
	int has_dash = 0, has_pipe = 0;
	for (size_t i = 0; i < len; i++) {
		char c = line[i];
		if (c == '-')
			has_dash = 1;
		else if (c == '|')
			has_pipe = 1;
		else if (c != ' ' && c != '\t' && c != ':')
			return 0;
	}
	return has_dash && has_pipe;
}

static void md_emit_table_row(sb *out, const md_ctx *ctx, const char *line, size_t len, const char *cell_tag) {
	size_t s = 0, e = len;
	while (s < e && (line[s] == ' ' || line[s] == '\t')) s++;
	while (e > s && (line[e - 1] == ' ' || line[e - 1] == '\t')) e--;
	if (s < e && line[s] == '|') s++;
	if (e > s && line[e - 1] == '|' && (e - 1 == s || line[e - 2] != '\\')) e--;
	sb_puts(out, "<tr>");
	size_t p = s;
	while (p <= e) {
		size_t bar = p;
		while (bar < e) {
			if (line[bar] == '\\' && bar + 1 < e) {
				bar += 2;
				continue;
			}
			if (line[bar] == '`') {
				size_t bt = 0;
				while (bar + bt < e && line[bar + bt] == '`') bt++;
				size_t cend = md_find_code_span_end(line, e, bar + bt, bt);
				bar = (cend < e) ? cend + bt : bar + bt;
				continue;
			}
			if (line[bar] == '|') break;
			bar++;
		}
		size_t cs = p, ce = bar;
		while (cs < ce && (line[cs] == ' ' || line[cs] == '\t')) cs++;
		while (ce > cs && (line[ce - 1] == ' ' || line[ce - 1] == '\t')) ce--;
		sb_puts(out, "<");
		sb_puts(out, cell_tag);
		sb_puts(out, ">");
		md_inline(out, ctx, line + cs, ce - cs);
		sb_puts(out, "</");
		sb_puts(out, cell_tag);
		sb_puts(out, ">");
		if (bar >= e) break;
		p = bar + 1;
	}
	sb_puts(out, "</tr>\n");
}

static int md_line_starts_html_block(const char *line, size_t llen) {
	size_t s = 0;
	while (s < llen && (line[s] == ' ' || line[s] == '\t')) s++;
	if (s + 2 >= llen || line[s] != '<') return 0;
	size_t p = s + 1;
	if (line[p] == '/') p++;
	size_t ns = p;
	while (p < llen && isalnum((unsigned char)line[p])) p++;
	size_t nlen = p - ns;
	return (nlen > 0 && md_is_block_tag(line + ns, nlen));
}

static int md_is_hr_line(const char *line, size_t llen) {
	size_t p = 0;
	while (p < llen && line[p] == ' ' && p < 3) p++;
	if (p >= llen || (line[p] != '-' && line[p] != '*' && line[p] != '_')) return 0;
	char ch = line[p];
	size_t count = 0;
	for (; p < llen; p++) {
		if (line[p] == ch)
			count++;
		else if (line[p] != ' ' && line[p] != '\t')
			return 0;
	}
	return count >= 3;
}

static int md_parse_fence(const char *line, size_t llen, char *fch, size_t *flen, size_t *findent, const char **info,
                          size_t *info_len) {
	size_t ind = 0;
	while (ind < llen && ind < 3 && line[ind] == ' ') ind++;
	if (ind >= llen || (line[ind] != '`' && line[ind] != '~')) return 0;
	char ch = line[ind];
	size_t run = 0;
	while (ind + run < llen && line[ind + run] == ch) run++;
	if (run < 3) return 0;
	if (fch) *fch = ch;
	if (flen) *flen = run;
	if (findent) *findent = ind;
	if (info && info_len) {
		*info = line + ind + run;
		*info_len = llen - (ind + run);
	}
	return 1;
}

static void md_flush_para(sb *out, const md_ctx *ctx, sb *p_buf) {
	if (p_buf->len == 0) return;
	sb_puts(out, "<p>");
	md_inline(out, ctx, p_buf->data, p_buf->len);
	sb_puts(out, "</p>\n");
	sb_free(p_buf);
	sb_init(p_buf);
}

static void md_flush_quote(sb *out, const md_ctx *ctx, sb *q_buf) {
	if (q_buf->len == 0) return;
	sb_puts(out, "<blockquote><p>");
	md_inline(out, ctx, q_buf->data, q_buf->len);
	sb_puts(out, "</p></blockquote>\n");
	sb_free(q_buf);
	sb_init(q_buf);
}

static void md_render_html(sb *out, const md_ctx *ctx, const char *md, size_t md_len) {
	sb_puts(out, "<div class=\"md-html\">\n");
	int in_code = 0, in_comment = 0, in_ul = 0, in_ol = 0, in_table = 0;
	char fence_char = 0;
	size_t fence_len = 0, fence_indent = 0;
	char code_lang[64] = "";
	sb code_buf, p_buf, q_buf;
	sb_init(&code_buf);
	sb_init(&p_buf);
	sb_init(&q_buf);

	size_t pos = 0;
	while (pos < md_len) {
		size_t eol = pos;
		while (eol < md_len && md[eol] != '\n') eol++;
		size_t llen = eol - pos;
		if (llen > 0 && md[pos + llen - 1] == '\r') llen--;
		const char *line = md + pos;
		pos = (eol < md_len) ? eol + 1 : md_len;

		/* Strict fenced code block body: never parse Markdown inside. */
		if (in_code) {
			char cch = 0;
			size_t clen = 0, cind = 0;
			const char *cinfo = NULL;
			size_t cinfol = 0;
			int is_close = 0;
			if (md_parse_fence(line, llen, &cch, &clen, &cind, &cinfo, &cinfol) && cch == fence_char &&
			    clen >= fence_len) {
				is_close = 1;
				for (size_t k = 0; k < cinfol; k++) {
					if (cinfo[k] != ' ' && cinfo[k] != '\t') {
						is_close = 0;
						break;
					}
				}
			}
			if (is_close) {
				append_code_block(out, code_lang, code_buf.data ? code_buf.data : "", code_buf.len);
				sb_free(&code_buf);
				sb_init(&code_buf);
				in_code = 0;
				fence_char = 0;
				fence_len = 0;
				fence_indent = 0;
				code_lang[0] = '\0';
			} else {
				size_t strip = 0;
				while (strip < fence_indent && strip < llen && line[strip] == ' ') strip++;
				sb_append_n(&code_buf, line + strip, llen - strip);
				sb_putc(&code_buf, '\n');
			}
			continue;
		}

		/* Multi-line HTML comment skip outside code blocks. */
		if (in_comment) {
			const char *endc = NULL;
			for (size_t k = 0; k + 2 < llen; k++) {
				if (memcmp(line + k, "-->", 3) == 0) {
					endc = line + k + 3;
					break;
				}
			}
			if (endc) {
				in_comment = 0;
				size_t rem = (size_t)((line + llen) - endc);
				while (rem > 0 && (*endc == ' ' || *endc == '\t')) {
					endc++;
					rem--;
				}
				if (rem == 0) continue;
				line = endc;
				llen = rem;
			} else {
				continue;
			}
		}

		/* Opening fenced code block (``` or ~~~). */
		char fch = 0;
		size_t flen = 0, findent = 0, finfol = 0;
		const char *finfo = NULL;
		if (md_parse_fence(line, llen, &fch, &flen, &findent, &finfo, &finfol)) {
			md_flush_para(out, ctx, &p_buf);
			md_flush_quote(out, ctx, &q_buf);
			if (in_ul) {
				sb_puts(out, "</ul>\n");
				in_ul = 0;
			}
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			if (in_table) {
				sb_puts(out, "</tbody></table>\n");
				in_table = 0;
			}
			size_t k = 0;
			while (k < finfol && (finfo[k] == ' ' || finfo[k] == '\t')) k++;
			size_t j = 0;
			while (k < finfol && !isspace((unsigned char)finfo[k]) && j + 1 < sizeof(code_lang)) {
				code_lang[j++] = finfo[k++];
			}
			code_lang[j] = '\0';
			fence_char = fch;
			fence_len = flen;
			fence_indent = findent;
			in_code = 1;
			continue;
		}

		/* Single-line or opening HTML comment at start of line. */
		size_t lead_sp = 0;
		while (lead_sp < llen && (line[lead_sp] == ' ' || line[lead_sp] == '\t')) lead_sp++;
		if (lead_sp + 4 <= llen && memcmp(line + lead_sp, "<!--", 4) == 0) {
			md_flush_para(out, ctx, &p_buf);
			md_flush_quote(out, ctx, &q_buf);
			int closed = 0;
			for (size_t k = lead_sp + 4; k + 2 < llen; k++) {
				if (memcmp(line + k, "-->", 3) == 0) {
					closed = 1;
					break;
				}
			}
			if (!closed) in_comment = 1;
			continue;
		}

		/* Blank line closes open blocks. */
		int is_blank = 1;
		for (size_t k = 0; k < llen; k++) {
			if (line[k] != ' ' && line[k] != '\t') {
				is_blank = 0;
				break;
			}
		}
		if (is_blank) {
			md_flush_para(out, ctx, &p_buf);
			md_flush_quote(out, ctx, &q_buf);
			if (in_ul) {
				sb_puts(out, "</ul>\n");
				in_ul = 0;
			}
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			if (in_table) {
				sb_puts(out, "</tbody></table>\n");
				in_table = 0;
			}
			continue;
		}

		/* GFM pipe table. */
		if (in_table) {
			if (memchr(line, '|', llen) != NULL) {
				md_emit_table_row(out, ctx, line, llen, "td");
				continue;
			}
			sb_puts(out, "</tbody></table>\n");
			in_table = 0;
		} else if (memchr(line, '|', llen) != NULL && pos < md_len) {
			size_t neol = pos;
			while (neol < md_len && md[neol] != '\n') neol++;
			size_t nlen = neol - pos;
			if (nlen > 0 && md[pos + nlen - 1] == '\r') nlen--;
			if (md_is_table_sep(md + pos, nlen)) {
				md_flush_para(out, ctx, &p_buf);
				md_flush_quote(out, ctx, &q_buf);
				if (in_ul) {
					sb_puts(out, "</ul>\n");
					in_ul = 0;
				}
				if (in_ol) {
					sb_puts(out, "</ol>\n");
					in_ol = 0;
				}
				sb_puts(out, "<table><thead>\n");
				md_emit_table_row(out, ctx, line, llen, "th");
				sb_puts(out, "</thead><tbody>\n");
				pos = (neol < md_len) ? neol + 1 : md_len;
				in_table = 1;
				continue;
			}
		}

		/* Allowlisted HTML block lines. */
		if (md_line_starts_html_block(line, llen)) {
			md_flush_para(out, ctx, &p_buf);
			md_flush_quote(out, ctx, &q_buf);
			if (in_ul) {
				sb_puts(out, "</ul>\n");
				in_ul = 0;
			}
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			md_inline(out, ctx, line + lead_sp, llen - lead_sp);
			sb_putc(out, '\n');
			continue;
		}

		/* Horizontal rule (strict ---, ***, ___). */
		if (md_is_hr_line(line, llen)) {
			md_flush_para(out, ctx, &p_buf);
			md_flush_quote(out, ctx, &q_buf);
			if (in_ul) {
				sb_puts(out, "</ul>\n");
				in_ul = 0;
			}
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			sb_puts(out, "<hr>\n");
			continue;
		}

		/* Headings h1..h6 with optional trailing closing hashes. */
		if (lead_sp < llen && line[lead_sp] == '#') {
			size_t lvl = 0;
			while (lead_sp + lvl < llen && lvl < 6 && line[lead_sp + lvl] == '#') lvl++;
			if (lvl > 0 && lead_sp + lvl < llen && line[lead_sp + lvl] == ' ') {
				md_flush_para(out, ctx, &p_buf);
				md_flush_quote(out, ctx, &q_buf);
				if (in_ul) {
					sb_puts(out, "</ul>\n");
					in_ul = 0;
				}
				if (in_ol) {
					sb_puts(out, "</ol>\n");
					in_ol = 0;
				}
				size_t hs = lead_sp + lvl + 1;
				while (hs < llen && line[hs] == ' ') hs++;
				size_t he = llen;
				while (he > hs && (line[he - 1] == ' ' || line[he - 1] == '\t')) he--;
				size_t ht = he;
				while (ht > hs && line[ht - 1] == '#') ht--;
				if (ht < he && (ht == hs || line[ht - 1] == ' ' || line[ht - 1] == '\t')) {
					he = ht;
					while (he > hs && (line[he - 1] == ' ' || line[he - 1] == '\t')) he--;
				}
				char tag[8];
				snprintf(tag, sizeof(tag), "<h%zu>", lvl);
				sb_puts(out, tag);
				md_inline(out, ctx, line + hs, he - hs);
				snprintf(tag, sizeof(tag), "</h%zu>\n", lvl);
				sb_puts(out, tag);
				continue;
			}
		}

		/* Grouped blockquote (> ...). */
		if (lead_sp < llen && line[lead_sp] == '>') {
			md_flush_para(out, ctx, &p_buf);
			if (in_ul) {
				sb_puts(out, "</ul>\n");
				in_ul = 0;
			}
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			size_t qs = lead_sp + 1;
			if (qs < llen && line[qs] == ' ') qs++;
			if (q_buf.len > 0) sb_putc(&q_buf, ' ');
			sb_append_n(&q_buf, line + qs, llen - qs);
			continue;
		}
		md_flush_quote(out, ctx, &q_buf);

		/* Unordered & task list (- , * , + , optionally - [ ] / - [x]). */
		if (lead_sp <= 4 && lead_sp + 2 <= llen &&
		    (line[lead_sp] == '-' || line[lead_sp] == '*' || line[lead_sp] == '+') && line[lead_sp + 1] == ' ') {
			md_flush_para(out, ctx, &p_buf);
			if (in_ol) {
				sb_puts(out, "</ol>\n");
				in_ol = 0;
			}
			if (!in_ul) {
				sb_puts(out, "<ul>\n");
				in_ul = 1;
			}
			size_t ls = lead_sp + 2;
			if (ls + 4 <= llen && line[ls] == '[' &&
			    (line[ls + 1] == ' ' || line[ls + 1] == 'x' || line[ls + 1] == 'X') && line[ls + 2] == ']' &&
			    line[ls + 3] == ' ') {
				int checked = (line[ls + 1] == 'x' || line[ls + 1] == 'X');
				sb_puts(out, checked ? "<li><input type=\"checkbox\" disabled checked> "
				                     : "<li><input type=\"checkbox\" disabled> ");
				ls += 4;
			} else {
				sb_puts(out, "<li>");
			}
			md_inline(out, ctx, line + ls, llen - ls);
			sb_puts(out, "</li>\n");
			continue;
		}

		/* Ordered list (1. , 2) ). */
		if (lead_sp <= 4 && lead_sp < llen && isdigit((unsigned char)line[lead_sp])) {
			size_t dp = lead_sp;
			while (dp < llen && dp - lead_sp < 9 && isdigit((unsigned char)line[dp])) dp++;
			if (dp > lead_sp && dp + 1 < llen && (line[dp] == '.' || line[dp] == ')') && line[dp + 1] == ' ') {
				md_flush_para(out, ctx, &p_buf);
				if (in_ul) {
					sb_puts(out, "</ul>\n");
					in_ul = 0;
				}
				if (!in_ol) {
					sb_puts(out, "<ol>\n");
					in_ol = 1;
				}
				sb_puts(out, "<li>");
				md_inline(out, ctx, line + dp + 2, llen - (dp + 2));
				sb_puts(out, "</li>\n");
				continue;
			}
		}

		if (in_ul) {
			sb_puts(out, "</ul>\n");
			in_ul = 0;
		}
		if (in_ol) {
			sb_puts(out, "</ol>\n");
			in_ol = 0;
		}
		if (p_buf.len > 0) sb_putc(&p_buf, ' ');
		sb_append_n(&p_buf, line, llen);
	}
	if (in_code) append_code_block(out, code_lang, code_buf.data ? code_buf.data : "", code_buf.len);
	md_flush_para(out, ctx, &p_buf);
	md_flush_quote(out, ctx, &q_buf);
	sb_free(&code_buf);
	sb_free(&p_buf);
	sb_free(&q_buf);
	if (in_ul) sb_puts(out, "</ul>\n");
	if (in_ol) sb_puts(out, "</ol>\n");
	if (in_table) sb_puts(out, "</tbody></table>\n");
	sb_puts(out, "</div>\n");
}

/* ---- Helpers ---- */
static const pm_pkg_meta *find_meta(const char *name) {
	for (size_t i = 0; i < sizeof(PM_META) / sizeof(PM_META[0]); i++) {
		if (strcmp(PM_META[i].name, name) == 0) return &PM_META[i];
	}
	return NULL;
}

/* Immutable per-path storage so consecutive callers of hw_pm_site_resolve_icon_src()
 * never alias or overwrite each other's returned pointers across threads or calls. */
static pthread_mutex_t g_pm_icon_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_pm_icon_slots[32][PATH_MAX];
static size_t g_pm_icon_slot_count = 0;

static const char *pm_intern_icon_path(const char *resolved) {
	if (!resolved || !resolved[0]) return NULL;
	pthread_mutex_lock(&g_pm_icon_mu);
	for (size_t i = 0; i < g_pm_icon_slot_count; i++) {
		if (strcmp(g_pm_icon_slots[i], resolved) == 0) {
			const char *p = g_pm_icon_slots[i];
			pthread_mutex_unlock(&g_pm_icon_mu);
			return p;
		}
	}
	if (g_pm_icon_slot_count < sizeof(g_pm_icon_slots) / sizeof(g_pm_icon_slots[0])) {
		size_t idx = g_pm_icon_slot_count++;
		snprintf(g_pm_icon_slots[idx], sizeof(g_pm_icon_slots[idx]), "%s", resolved);
		const char *p = g_pm_icon_slots[idx];
		pthread_mutex_unlock(&g_pm_icon_mu);
		return p;
	}
	pthread_mutex_unlock(&g_pm_icon_mu);
	return NULL;
}

const char *hw_pm_site_default_favicon_src(void) {
	char tmp[PATH_MAX];
	return pm_intern_icon_path(pm_resolve_src_path(PM_HOLYWISP_ICON_SRC, tmp, sizeof(tmp)));
}

const char *hw_pm_site_resolve_icon_src_buf(const char *pkg_name, char *out, size_t cap) {
	if (!pkg_name || !pkg_name[0] || !out || cap == 0) return NULL;
	const char *raw = NULL;
	/* holywisp uses the rounded holyWisp logo. */
	if (strcmp(pkg_name, "holywisp") == 0) raw = PM_HOLYWISP_ICON_SRC;
	/* estrogen has its own mark (a syringe); it must not take the shared SystemYA icon. */
	else if (strcmp(pkg_name, "@sysce/estrogen") == 0) raw = PM_ESTROGEN_ICON_SRC;
	/* js2wasm and ultraviolet have their own marks, scoped or not. */
	else if (strcmp(pkg_name, "@sysce/js2wasm") == 0) raw = PM_JS2WASM_ICON_SRC;
	else if (strcmp(pkg_name, "ultrablue") == 0 || strcmp(pkg_name, "@sysce/ultraviolet") == 0)
		raw = "/home/dev/src/holyWisp/tools/pm-site/brand/ultrablue.svg";
	/* All @sysce/ packages share the original blue SystemYA mark so no entry regresses to a dimmed icon. */
	else if (strncmp(pkg_name, "@sysce/", 7) == 0) raw = PM_SYSCE_ICON_SRC;
	else if (strncmp(pkg_name, "@mercuryworkshop/", 17) == 0) raw = PM_MW_ICON_SRC;
	else if (strcmp(pkg_name, "vibedos") == 0 || strcmp(pkg_name, "vibeos") == 0 || strcmp(pkg_name, "vibebox") == 0) {
		raw = PM_VIBEOS_ICON_SRC;
	} else {
		const pm_pkg_meta *meta = find_meta(pkg_name);
		raw = meta ? meta->icon_src : NULL;
	}
	return raw ? pm_resolve_src_path(raw, out, cap) : NULL;
}

const char *hw_pm_site_resolve_icon_src(const char *pkg_name) {
	char tmp[PATH_MAX];
	return pm_intern_icon_path(hw_pm_site_resolve_icon_src_buf(pkg_name, tmp, sizeof(tmp)));
}

int hw_pm_site_icon_has_white_bg(const char *pkg_name) {
	/* mercuryworkshop.png already has transparent rounded corners around its dark #14161b badge; adding a CSS white
	 * background fills those transparent corners with opaque white. */
	(void)pkg_name;
	return 0;
}

const char *hw_pm_site_icon_css_override(void) {
	/* Strip CSS borders and white backgrounds from all package icons so transparent corners stay transparent on any
	 * surface. */
	return "\n.pkg-icon, .pkg-icon-lg, .e9x-pkg-icon {\n"
	       "  border: none;\n"
	       "  padding: 0;\n"
	       "  background: transparent;\n"
	       "}\n";
}

/* Label shown in package list rows: the repo name, with any "@scope/" stripped.
 * Links, slugs, install commands and registry JSON keep the full name. */
static const char *pkg_list_label(const char *name) {
	if (name && name[0] == '@') {
		const char *slash = strchr(name, '/');
		if (slash && slash[1]) return slash + 1;
	}
	return name;
}

static void make_slug(const char *name, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = name; *p && o + 1 < cap; p++) {
		if (*p == '@') continue;
		if (*p == '/' || (!isalnum((unsigned char)*p) && *p != '.' && *p != '_' && *p != '-')) {
			out[o++] = '-';
		} else {
			out[o++] = (char)tolower((unsigned char)*p);
		}
	}
	out[o] = '\0';
}

static void url_encode_pkg(const char *name, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = name; *p && o + 4 < cap; p++) {
		if (*p == '/') {
			out[o++] = '%';
			out[o++] = '2';
			out[o++] = 'F';
		} else {
			out[o++] = *p;
		}
	}
	out[o] = '\0';
}

static void fmt_bytes(size_t n, char *out, size_t cap) {
	if (n < 1024)
		snprintf(out, cap, "%zu B", n);
	else if (n < 1024 * 1024)
		snprintf(out, cap, "%.1f KB", (double)n / 1024.0);
	else
		snprintf(out, cap, "%.2f MB", (double)n / (1024.0 * 1024.0));
}

static void sb_json_esc(sb *out, const char *s) {
	if (!s) return;
	static const char HEX[] = "0123456789abcdef";
	const char *run = s;
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c >= 0x20 && c != '"' && c != '\\') continue;
		if (s > run) sb_append_n(out, run, (size_t)(s - run));
		switch (c) {
		case '"':
			sb_append_n(out, "\\\"", 2);
			break;
		case '\\':
			sb_append_n(out, "\\\\", 2);
			break;
		case '\n':
			sb_append_n(out, "\\n", 2);
			break;
		case '\r':
			sb_append_n(out, "\\r", 2);
			break;
		case '\t':
			sb_append_n(out, "\\t", 2);
			break;
		default: {
			char buf[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			sb_append_n(out, buf, 6);
			break;
		}
		}
		run = s + 1;
	}
	if (s > run) sb_append_n(out, run, (size_t)(s - run));
}

static const char *pkg_theme_color(const char *name) {
	if (!name || !name[0]) return "#0b57d0";
	if (strcmp(name, "holywisp") == 0) return "#0f766e";
	if (strcmp(name, "@sysce/stomp") == 0) return "#1d4ed8";
	if (strcmp(name, "@sysce/estrogen") == 0) return "#9333ea";
	if (strcmp(name, "krunknative") == 0) return "#b45309";
	if (strcmp(name, "tor-js") == 0) return "#7c3aed";
	if (strcmp(name, "ultrablue") == 0 || strcmp(name, "@titaniumnetwork-dev/ultraviolet") == 0 ||
	    strcmp(name, "@sysce/ultraviolet") == 0)
		return "#1d4ed8";
	if (strncmp(name, "@mercuryworkshop/", 17) == 0) return "#334155";
	if (strcmp(name, "@holyunblocker/sdk") == 0) return "#0369a1";
	return "#0b57d0";
}

static const char *pm_json_skip_ws(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return p;
}

static const char *pm_json_skip_string(const char *p) {
	if (*p != '"') return NULL;
	p++;
	while (*p) {
		if (*p == '\\') {
			p++;
			if (!*p) return NULL;
			p++;
			continue;
		}
		if (*p == '"') return p + 1;
		p++;
	}
	return NULL;
}

static int pm_json_parse_string_dup(const char *p, char **out_str, const char **out_end) {
	if (*p != '"') return -1;
	p++;
	sb tmp;
	sb_init(&tmp);
	const char *run = p;
	while (*p) {
		if (*p == '\\') {
			if (p > run) sb_append_n(&tmp, run, (size_t)(p - run));
			p++;
			if (!*p) {
				sb_free(&tmp);
				return -1;
			}
			switch (*p) {
			case '"':
			case '\\':
			case '/':
				sb_putc(&tmp, *p);
				break;
			case 'b':
				sb_putc(&tmp, '\b');
				break;
			case 'f':
				sb_putc(&tmp, '\f');
				break;
			case 'n':
				sb_putc(&tmp, '\n');
				break;
			case 'r':
				sb_putc(&tmp, '\r');
				break;
			case 't':
				sb_putc(&tmp, '\t');
				break;
			default: {
				char esc[2] = {'\\', *p};
				sb_append_n(&tmp, esc, 2);
				break;
			}
			}
			p++;
			run = p;
			continue;
		}
		if (*p == '"') {
			if (p > run) sb_append_n(&tmp, run, (size_t)(p - run));
			if (!tmp.data) {
				sb_puts(&tmp, "");
			}
			*out_str = tmp.data;
			*out_end = p + 1;
			return 0;
		}
		p++;
	}
	sb_free(&tmp);
	return -1;
}

static const char *pm_json_skip_value(const char *p) {
	p = pm_json_skip_ws(p);
	if (*p == '"') return pm_json_skip_string(p);
	if (*p == '{' || *p == '[') {
		int depth = 0;
		while (*p) {
			if (*p == '"') {
				p = pm_json_skip_string(p);
				if (!p) return NULL;
				continue;
			}
			if (*p == '{' || *p == '[') {
				depth++;
			} else if (*p == '}' || *p == ']') {
				depth--;
				if (depth == 0) return p + 1;
			}
			p++;
		}
		return NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

int hw_pm_packument_upsert_member(const char *doc, const char *section_key, const char *member_key,
                                  const char *raw_value_json, char **out_json, size_t *out_len) {
	if (!doc || !section_key || !member_key || !raw_value_json || !out_json) return -1;
	const char *p = pm_json_skip_ws(doc);
	if (*p != '{') return -1;
	p++;
	const char *obj_open = NULL;
	for (;;) {
		p = pm_json_skip_ws(p);
		if (!*p || *p == '}') break;
		char *k = NULL;
		const char *kend = NULL;
		if (pm_json_parse_string_dup(p, &k, &kend) != 0) return -1;
		p = pm_json_skip_ws(kend);
		if (*p != ':') {
			free(k);
			return -1;
		}
		p = pm_json_skip_ws(p + 1);
		int match = (strcmp(k, section_key) == 0);
		free(k);
		if (match && *p == '{') {
			obj_open = p;
			break;
		}
		const char *vend = pm_json_skip_value(p);
		if (!vend) return -1;
		p = pm_json_skip_ws(vend);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') break;
		return -1;
	}
	if (!obj_open) return -1;

	sb next;
	sb_init(&next);
	sb_append_n(&next, doc, (size_t)((obj_open + 1) - doc));

	p = pm_json_skip_ws(obj_open + 1);
	int emitted = 0;
	while (*p && *p != '}') {
		const char *entry_start = p;
		char *k = NULL;
		const char *kend = NULL;
		if (pm_json_parse_string_dup(p, &k, &kend) != 0) {
			sb_free(&next);
			return -1;
		}
		int is_target = (strcmp(k, member_key) == 0);
		free(k);
		p = pm_json_skip_ws(kend);
		if (*p != ':') {
			sb_free(&next);
			return -1;
		}
		const char *vend = pm_json_skip_value(p + 1);
		if (!vend) {
			sb_free(&next);
			return -1;
		}
		if (!is_target) {
			if (emitted) sb_putc(&next, ',');
			sb_append_n(&next, entry_start, (size_t)(vend - entry_start));
			emitted = 1;
		}
		p = pm_json_skip_ws(vend);
		if (*p == ',') {
			p = pm_json_skip_ws(p + 1);
			continue;
		}
		if (*p != '}') {
			sb_free(&next);
			return -1;
		}
	}
	if (*p != '}') {
		sb_free(&next);
		return -1;
	}
	if (emitted) sb_putc(&next, ',');
	sb_putc(&next, '"');
	sb_json_esc(&next, member_key);
	sb_puts(&next, "\":");
	sb_puts(&next, raw_value_json);
	sb_puts(&next, p);
	if (!next.data) {
		sb_free(&next);
		return -1;
	}
	*out_json = next.data;
	if (out_len) *out_len = next.len;
	return 0;
}

static void append_head(sb *out, const char *title, const char *desc, const char *canon, const char *og_img,
                        const char *favicon_rel, const char *css_name, const char *theme_color, int reviq_on) {
	const char *tc = (theme_color && theme_color[0]) ? theme_color : "#0b57d0";
	sb_puts(out, "<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n");
	sb_puts(out, "<title>");
	sb_esc(out, title);
	sb_puts(out, "</title>\n");
	if (favicon_rel && favicon_rel[0]) {
		size_t flen = strlen(favicon_rel);
		const char *ftype = (flen > 4 && strcasecmp(favicon_rel + flen - 4, ".svg") == 0) ? "image/svg+xml"
		                                                                                  : "image/png";
		sb_puts(out, "<link rel=\"icon\" type=\"");
		sb_puts(out, ftype);
		sb_puts(out, "\" href=\"");
		sb_esc(out, favicon_rel);
		sb_puts(out, "\">\n");
		sb_puts(out, "<link rel=\"apple-touch-icon\" href=\"");
		sb_esc(out, strcmp(ftype, "image/svg+xml") == 0 ? "/assets/favicon.png" : favicon_rel);
		sb_puts(out, "\">\n");
	}
	sb_puts(out, "<meta name=\"robots\" content=\"index, follow, max-image-preview:large, max-snippet:-1\">\n");
	sb_puts(out, "<meta name=\"theme-color\" content=\"");
	sb_esc(out, tc);
	sb_puts(out, "\">\n<meta name=\"description\" content=\"");
	sb_esc(out, desc);
	sb_puts(out, "\">\n<link rel=\"canonical\" href=\"");
	sb_esc(out, canon);
	sb_puts(out, "\">\n<link rel=\"sitemap\" type=\"application/xml\" title=\"Sitemap\" href=\"/sitemap.xml\">\n");
	sb_puts(out,
	        "<link rel=\"alternate\" type=\"application/json\" title=\"Package Catalog\" href=\"/-/v1/catalog\">\n");
	sb_puts(
	    out,
	    "<meta property=\"og:type\" content=\"website\">\n<meta property=\"og:site_name\" content=\"pm.eli.gift\">\n");
	sb_puts(out, "<meta property=\"og:locale\" content=\"en_US\">\n");
	sb_puts(out, "<meta property=\"og:title\" content=\"");
	sb_esc(out, title);
	sb_puts(out, "\">\n<meta property=\"og:description\" content=\"");
	sb_esc(out, desc);
	sb_puts(out, "\">\n<meta property=\"og:url\" content=\"");
	sb_esc(out, canon);
	sb_puts(out, "\">\n<meta property=\"og:image\" content=\"");
	sb_esc(out, og_img);
	sb_puts(out, "\">\n<meta property=\"og:image:secure_url\" content=\"");
	sb_esc(out, og_img);
	sb_puts(
	    out,
	    "\">\n<meta property=\"og:image:type\" content=\"image/png\">\n"
	    "<meta property=\"og:image:width\" content=\"1200\">\n<meta property=\"og:image:height\" content=\"630\">\n");
	sb_puts(out, "<meta property=\"og:image:alt\" content=\"");
	sb_esc(out, title);
	sb_puts(
	    out,
	    "\">\n<meta name=\"twitter:card\" content=\"summary_large_image\">\n<meta name=\"twitter:title\" content=\"");
	sb_esc(out, title);
	sb_puts(out, "\">\n<meta name=\"twitter:description\" content=\"");
	sb_esc(out, desc);
	sb_puts(out, "\">\n<meta name=\"twitter:image\" content=\"");
	sb_esc(out, og_img);
	sb_puts(out, "\">\n<meta name=\"twitter:image:alt\" content=\"");
	sb_esc(out, title);
	sb_puts(out,
	        "\">\n<script async src=\"https://www.googletagmanager.com/gtag/js?id=" PM_DEFAULT_GA4 "\"></script>\n");
	sb_puts(
	    out,
	    "<script>window.dataLayer=window.dataLayer||[];function gtag(){dataLayer.push(arguments);}gtag('js',new Date());gtag('config','" PM_DEFAULT_GA4
	    "');</script>\n");
	sb_puts(out, PM_AD_SETUP);
	(void)reviq_on;
	sb_puts(out, "<link rel=\"stylesheet\" href=\"/assets/");
	sb_esc(out, css_name);
	sb_puts(out, "\">\n");
}

static void append_side_rails(sb *out) {
	sb_puts(out,
	        "<aside class=\"pm-rail pm-rail-l\" data-pm-rail=\"left\">"
	        "<div class=\"pm-rail-bar\"><button class=\"pm-rail-close\" type=\"button\" data-pm-close title=\"Close\">"
	        "<svg width=\"10\" height=\"10\" viewBox=\"0 0 10 10\" aria-hidden=\"true\">"
	        "<path d=\"M2 2l6 6M8 2l-6 6\" stroke=\"currentColor\" stroke-width=\"1.4\" stroke-linecap=\"round\"/>"
	        "</svg><span>Close</span></button></div>"
	        "<div class=\"pm-rail-slot\" data-pm-slot=\"left\"></div>"
	        "</aside>\n"
	        "<aside class=\"pm-rail pm-rail-r\" data-pm-rail=\"right\">"
	        "<div class=\"pm-rail-bar\"><button class=\"pm-rail-close\" type=\"button\" data-pm-close title=\"Close\">"
	        "<svg width=\"10\" height=\"10\" viewBox=\"0 0 10 10\" aria-hidden=\"true\">"
	        "<path d=\"M2 2l6 6M8 2l-6 6\" stroke=\"currentColor\" stroke-width=\"1.4\" stroke-linecap=\"round\"/>"
	        "</svg><span>Close</span></button></div>"
	        "<div class=\"pm-rail-slot\" data-pm-slot=\"right\"></div>"
	        "</aside>\n");
}

static void append_bottom_leader(sb *out) {
	sb_puts(out,
	        "<div class=\"pm-leader\" data-pm-rail=\"bottom\">"
	        "<div class=\"pm-rail-bar\"><button class=\"pm-rail-close\" type=\"button\" data-pm-close title=\"Close\">"
	        "<svg width=\"10\" height=\"10\" viewBox=\"0 0 10 10\" aria-hidden=\"true\">"
	        "<path d=\"M2 2l6 6M8 2l-6 6\" stroke=\"currentColor\" stroke-width=\"1.4\" stroke-linecap=\"round\"/>"
	        "</svg><span>Close</span></button></div>"
	        "<div class=\"pm-leader-slot\" data-pm-slot=\"bottom\"></div>"
	        "</div>\n");
}

static void copy_hashed_brand_asset(const char *src_path, const char *out_dir, const char *subdir, const char *prefix,
                                    char *out_rel, size_t out_cap) {
	out_rel[0] = '\0';
	if (!src_path || access(src_path, R_OK) != 0) return;
	const char *ext = strrchr(src_path, '.');
	if (!ext) ext = ".png";
	size_t len = 0;
	uint8_t *buf = read_file_bytes(src_path, 8u * 1024u * 1024u, &len);
	if (!buf || len == 0) {
		free(buf);
		return;
	}
	char hhex[33];
	hw_blake3_hex32(buf, len, hhex);
	char dst[PATH_MAX];
	snprintf(dst, sizeof(dst), "%s/assets/%s/%s-%.8s%s", out_dir, subdir, prefix, hhex, ext);
	if (write_file_bytes(dst, buf, len) == 0) {
		snprintf(out_rel, out_cap, "/assets/%s/%s-%.8s%s", subdir, prefix, hhex, ext);
	}
	free(buf);
}

static void append_author_chip(sb *out, const char *avatar_rel) {
	sb_puts(out, "<a class=\"author-chip\" href=\"/e9x\">");
	if (avatar_rel && avatar_rel[0]) {
		sb_puts(out, "<img class=\"author-chip-pfp\" src=\"");
		sb_esc(out, avatar_rel);
		sb_puts(out, "\" alt=\"\">");
	}
	sb_puts(out, "@e9x</a>");
}

static void append_pkg_maintainer_chip(sb *out, const char *pkg_name, const char *e9x_avatar_rel,
                                       const char *pkg_icon_rel) {
	if (pkg_name && strncmp(pkg_name, "@mercuryworkshop/", 17) == 0) {
		sb_puts(out,
		        "<a class=\"author-chip\" href=\"https://github.com/MercuryWorkshop\" rel=\"noopener noreferrer\">");
		if (pkg_icon_rel && pkg_icon_rel[0]) {
			sb_puts(out, "<img class=\"author-chip-pfp\" src=\"");
			sb_esc(out, pkg_icon_rel);
			sb_puts(out, "\" alt=\"\">");
		}
		sb_puts(out, "Mercury Workshop</a>");
		return;
	}
	append_author_chip(out, e9x_avatar_rel);
}

static void write_author_profile_pages(const char *out_dir, const char *pub, const char *css_name, const char *js_name,
                                       const char *avatar_rel, const char *banner_rel, const char *dance_rel,
                                       const char *wasm_rel, const char *poster_ver, const char *pkg_cards_html,
                                       size_t pkg_count, int reviq_on) {
	const char *title = "vida\xe2\x88\x9e (@e9x) - pm.eli.gift";
	const char *desc =
	    "darcy / vida (@e9x) - Holy Unblocker, holyWisp, STomp, and Estrogen. Maintained packages on pm.eli.gift.";
	char canon[512], og_img[512];
	snprintf(canon, sizeof(canon), "%s/e9x", pub);
	snprintf(og_img, sizeof(og_img), "%s/assets/e9x/poster.png?v=%s", pub,
	         (poster_ver && poster_ver[0]) ? poster_ver : "1");
	const char *fav = (avatar_rel && avatar_rel[0]) ? avatar_rel : "/assets/favicon.png";

	sb pg;
	sb_init(&pg);
	sb_puts(&pg, "<!doctype html><html lang=\"en\"><head>\n");
	append_head(&pg, title, desc, canon, og_img, fav, css_name, "#0a0a0c", reviq_on);
	sb_puts(
	    &pg,
	    "<meta name=\"referrer\" content=\"no-referrer\">\n"
	    "<link rel=\"preconnect\" href=\"https://fonts.googleapis.com\">\n"
	    "<link rel=\"preconnect\" href=\"https://fonts.gstatic.com\" crossorigin>\n"
	    "<link rel=\"stylesheet\" href=\"https://fonts.googleapis.com/css2?family=Catamaran:wght@400;600;700&amp;family=Lato:wght@400;700&amp;family=Montserrat+Alternates:wght@700;800&amp;display=swap\">\n");
	sb_puts(&pg, "<script type=\"application/ld+json\">{\"@context\":\"https://schema.org\",\"@type\":\"Person\","
	             "\"name\":\"vida\\u221e\",\"alternateName\":[\"@e9x\",\"darcy\",\"@darcyfrvr\"],"
	             "\"url\":\"https://pm.eli.gift/e9x\",\"image\":\"");
	sb_json_esc(&pg, pub);
	sb_json_esc(&pg, fav);
	sb_puts(&pg, "\",\"sameAs\":[\"https://github.com/e9x\",\"https://www.npmjs.com/~e9x\","
	             "\"https://discord.com/users/431190024596226050\",\"https://holyunb.locker\","
	             "\"https://wisp.baby\",\"https://holywisp.fracit.al\",\"https://fracit.al\","
	             "\"https://stomp.fracit.al\",\"https://estro.help\",\"https://vibeos.fracit.al\","
	             "\"https://krunk.io\",\"https://roblox.int.eli.gift\",\"https://fg.fracit.al\","
	             "\"https://systemya.fracit.al\",\"https://pm.eli.gift\"]}</script>\n");
	sb_puts(&pg, "</head><body class=\"e9x-page\">\n"
	             "<canvas id=\"e9x-stars\" class=\"e9x-stars-canvas\" aria-hidden=\"true\"></canvas>\n");
	append_side_rails(&pg);
	sb_puts(&pg, "<div class=\"page-wrap\">\n");
	sb_puts(
	    &pg,
	    "<nav class=\"e9x-topbar\" aria-label=\"Breadcrumb\">"
	    "<span class=\"e9x-topbar-crumb\"><a href=\"/\">pm.eli.gift</a> / <span class=\"e9x-topbar-tag\">e9x</span></span>"
	    "<a href=\"/\">all packages</a></nav>\n");

	/* Monochrome Twitter Lights-Out profile card with dithered banner + transparent dancing Neco-Arc */
	sb_puts(&pg, "<section class=\"e9x-card\" aria-label=\"Maintainer profile\">\n");
	sb_puts(&pg, "<div class=\"e9x-banner-wrap\">");
	if (banner_rel && banner_rel[0]) {
		sb_puts(&pg, "<img class=\"e9x-banner-img\" src=\"");
		sb_esc(&pg, banner_rel);
		sb_puts(&pg, "\" alt=\"\">");
	}
	if (dance_rel && dance_rel[0]) {
		sb_puts(&pg, "<img class=\"e9x-banner-dance\" src=\"");
		sb_esc(&pg, dance_rel);
		sb_puts(&pg, "\" alt=\"Dancing Neco-Arc\">");
	}
	sb_puts(&pg, "</div>\n<div class=\"e9x-dither-strip\" aria-hidden=\"true\"></div>\n"
	             "<div class=\"e9x-card-body\">\n");
	sb_puts(&pg, "<div class=\"e9x-avatar-row\"><div class=\"e9x-avatar-frame\">");
	if (avatar_rel && avatar_rel[0]) {
		sb_puts(&pg, "<img class=\"e9x-avatar-img\" src=\"");
		sb_esc(&pg, avatar_rel);
		sb_puts(&pg, "\" alt=\"vida\xe2\x88\x9e avatar\">");
	}
	sb_puts(&pg, "</div></div>\n");

	sb_puts(&pg, "<div class=\"e9x-identity\">\n"
	             "<div class=\"e9x-display-row\"><h2 class=\"e9x-display-name\">vida\xe2\x88\x9e [WASM]</h2>");
	sb_puts(&pg, "<span class=\"e9x-clan-chip\" title=\"WASM tag\">");
	if (wasm_rel && wasm_rel[0]) {
		sb_puts(&pg, "<img class=\"e9x-clan-badge\" src=\"");
		sb_esc(&pg, wasm_rel);
		sb_puts(&pg, "\" alt=\"WASM badge\">");
	}
	sb_puts(&pg, "<span class=\"e9x-clan-label\">WASM</span></span></div>\n");
	sb_puts(&pg, "<div class=\"e9x-handle-row\">"
	             "<span class=\"e9x-handle-mono\">@darcyfrvr</span>"
	             "<span class=\"e9x-meta-sep\">darcy / vida</span>"
	             "<span class=\"e9x-pronouns\">she/her</span>"
	             "</div>\n</div>\n");

	/* Inset panel (About + Member Since) */
	sb_puts(
	    &pg,
	    "<div class=\"e9x-inset\">\n"
	    "<div class=\"e9x-section-title\">About Me</div>\n"
	    "<p class=\"e9x-bio\">I make Holy Unblocker, holyWisp, STomp, and Estrogen. "
	    "Mostly writing C11, Rust/WASM, TypeScript, and Node.js.</p>\n"
	    "<div class=\"e9x-divider\"></div>\n"
	    "<div class=\"e9x-section-title\">Member Since</div>\n"
	    "<div class=\"e9x-since-grid\">\n"
	    "<a class=\"e9x-since-card\" href=\"https://discord.com/users/431190024596226050\" rel=\"noopener noreferrer\" title=\"Discord account created 2018-04-04\">"
	    "<span class=\"e9x-since-icon\" aria-hidden=\"true\">"
	    "<svg width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"currentColor\">"
	    "<path d=\"M20.32 4.37a19.8 19.8 0 0 0-4.89-1.52.07.07 0 0 0-.08.04c-.21.37-.44.86-.61 1.25a18.27 18.27 0 0 0-5.48 0 12.64 12.64 0 0 0-.62-1.25.08.08 0 0 0-.08-.04A19.74 19.74 0 0 0 3.68 4.37a.07.07 0 0 0-.03.03C.53 9.05-.32 13.58.1 18.06a.08.08 0 0 0 .03.06 19.9 19.9 0 0 0 5.99 3.03.08.08 0 0 0 .08-.03c.46-.63.87-1.3 1.22-2a.08.08 0 0 0-.04-.11 13.1 13.1 0 0 1-1.87-.89.08.08 0 0 1-.01-.13c.13-.09.25-.19.37-.29a.07.07 0 0 1 .08-.01c3.93 1.79 8.18 1.79 12.06 0a.07.07 0 0 1 .08.01c.12.1.25.2.37.29a.08.08 0 0 1-.01.13 12.3 12.3 0 0 1-1.87.89.08.08 0 0 0-.04.11c.36.7.77 1.37 1.22 2a.08.08 0 0 0 .08.03 19.83 19.83 0 0 0 6-3.03.08.08 0 0 0 .03-.06c.5-5.18-.84-9.68-3.55-13.66a.06.06 0 0 0-.03-.03ZM8.02 15.33c-1.18 0-2.16-1.08-2.16-2.42 0-1.33.96-2.42 2.16-2.42 1.21 0 2.18 1.1 2.16 2.42 0 1.34-.96 2.42-2.16 2.42Zm7.97 0c-1.18 0-2.16-1.08-2.16-2.42 0-1.33.96-2.42 2.16-2.42 1.21 0 2.18 1.1 2.16 2.42 0 1.34-.95 2.42-2.16 2.42Z\"/></svg>"
	    "</span><span class=\"e9x-since-body\"><span class=\"e9x-since-label\">Discord</span>"
	    "<span class=\"e9x-age-ticker\" data-snowflake=\"431190024596226050\">2018-04-04</span></span></a>\n"
	    "<a class=\"e9x-since-card\" href=\"https://github.com/e9x\" rel=\"noopener noreferrer\" title=\"GitHub joined 2020-12-22\">"
	    "<span class=\"e9x-since-icon\" aria-hidden=\"true\">"
	    "<svg width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"currentColor\">"
	    "<path d=\"M12 .5C5.65.5.5 5.65.5 12c0 5.08 3.29 9.39 7.86 10.91.58.11.79-.25.79-.56 0-.28-.01-1.02-.02-2-3.2.7-3.88-1.54-3.88-1.54-.52-1.33-1.28-1.69-1.28-1.69-1.05-.72.08-.7.08-.7 1.16.08 1.77 1.19 1.77 1.19 1.03 1.76 2.7 1.25 3.36.96.1-.75.4-1.25.73-1.54-2.55-.29-5.24-1.28-5.24-5.69 0-1.26.45-2.29 1.19-3.09-.12-.29-.52-1.46.11-3.05 0 0 .97-.31 3.18 1.18a11.08 11.08 0 0 1 5.79 0c2.21-1.49 3.18-1.18 3.18-1.18.63 1.59.23 2.76.11 3.05.74.8 1.19 1.83 1.19 3.09 0 4.42-2.69 5.39-5.26 5.68.41.36.78 1.06.78 2.14 0 1.54-.01 2.79-.01 3.17 0 .31.21.68.8.56A11.51 11.51 0 0 0 23.5 12C23.5 5.65 18.35.5 12 .5Z\"/></svg>"
	    "</span><span class=\"e9x-since-body\"><span class=\"e9x-since-label\">GitHub</span>"
	    "<span class=\"e9x-age-ticker\">2020-12-22</span></span></a>\n"
	    "<a class=\"e9x-since-card\" href=\"https://www.npmjs.com/~e9x\" rel=\"noopener noreferrer\" title=\"npm packages by e9x\">"
	    "<span class=\"e9x-since-icon\" aria-hidden=\"true\">"
	    "<svg width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"currentColor\">"
	    "<path d=\"M0 0v24h24V0H0zm19.2 19.2H12v-9.6H7.2v9.6H4.8V4.8h14.4v14.4z\"/></svg>"
	    "</span><span class=\"e9x-since-body\"><span class=\"e9x-since-label\">npm</span>"
	    "<span class=\"e9x-age-ticker\">~e9x</span></span></a>\n"
	    "</div>\n</div>\n");

	/* Strictly public connections row */
	sb_puts(
	    &pg,
	    "<div class=\"e9x-connections\" aria-label=\"Public connections\">\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://discord.com/users/431190024596226050\" rel=\"noopener noreferrer\">Discord</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://www.npmjs.com/~e9x\" rel=\"noopener noreferrer\">npm</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://github.com/e9x\" rel=\"noopener noreferrer\">GitHub</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://holyunb.locker\" rel=\"noopener noreferrer\">holyunb.locker</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://wisp.baby\" rel=\"noopener noreferrer\">wisp.baby</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://holywisp.fracit.al\" rel=\"noopener noreferrer\">holywisp.fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://fracit.al\" rel=\"noopener noreferrer\">fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://stomp.fracit.al\" rel=\"noopener noreferrer\">stomp.fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://estro.help\" rel=\"noopener noreferrer\">estro.help</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://vibeos.fracit.al\" rel=\"noopener noreferrer\">vibeos.fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://krunk.io\" rel=\"noopener noreferrer\">krunk.io</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://roblox.int.eli.gift\" rel=\"noopener noreferrer\">roblox.int.eli.gift</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://fg.fracit.al\" rel=\"noopener noreferrer\">fg.fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://systemya.fracit.al\" rel=\"noopener noreferrer\">systemya.fracit.al</a>\n"
	    "<a class=\"e9x-conn-pill\" href=\"https://pm.eli.gift\" rel=\"noopener noreferrer\">pm.eli.gift</a>\n"
	    "</div>\n");
	sb_puts(&pg, "</div>\n</section>\n");

	/* Maintained packages grid */
	char cnt_buf[64];
	snprintf(cnt_buf, sizeof(cnt_buf), "%zu packages", pkg_count);
	sb_puts(&pg, "<section aria-label=\"Maintained packages\">\n<div class=\"e9x-section-head\">"
	             "<h2>Maintained Packages</h2><span class=\"e9x-section-count\">");
	sb_esc(&pg, cnt_buf);
	sb_puts(&pg, "</span></div>\n<div class=\"e9x-pkg-grid\">\n");
	sb_puts(&pg, pkg_cards_html ? pkg_cards_html : "");
	sb_puts(&pg, "</div>\n</section>\n");

	append_bottom_leader(&pg);
	sb_puts(
	    &pg,
	    "<footer class=\"site-foot\"><span><a href=\"/\">all packages</a> | <a href=\"/-/v1/catalog\">catalog (JSON)</a> | "
	    "<a href=\"/agents.txt\">agents.txt</a> | <a href=\"/sitemap.xml\">sitemap.xml</a></span>"
	    "<span>built by holywisp (C11)</span></footer></div>\n<script src=\"/assets/");
	sb_esc(&pg, js_name);
	sb_puts(&pg, "\" defer></script></body></html>\n");

	char dst[PATH_MAX];
	snprintf(dst, sizeof(dst), "%s/e9x/index.html", out_dir);
	write_file_bytes(dst, pg.data, pg.len);
	sb_free(&pg);

	/* Lightweight canonical redirect pages for legacy /@e9x and /u/e9x links. */
	static const char redir_html[] =
	    "<!doctype html><html lang=\"en\"><head>\n"
	    "<meta charset=\"utf-8\">\n"
	    "<meta http-equiv=\"refresh\" content=\"0; url=/e9x\">\n"
	    "<link rel=\"canonical\" href=\"https://pm.eli.gift/e9x\">\n"
	    "<title>Redirecting to /e9x - pm.eli.gift</title>\n"
	    "</head><body><p>Redirecting to <a href=\"/e9x\">https://pm.eli.gift/e9x</a>...</p></body></html>\n";
	snprintf(dst, sizeof(dst), "%s/@e9x/index.html", out_dir);
	write_file_bytes(dst, redir_html, sizeof(redir_html) - 1);
	snprintf(dst, sizeof(dst), "%s/u/e9x/index.html", out_dir);
	write_file_bytes(dst, redir_html, sizeof(redir_html) - 1);
}

static void str_replace_all(sb *out, const char *src, const char *find, const char *rep) {
	size_t flen = strlen(find);
	const char *p = src;
	while (*p) {
		const char *hit = strstr(p, find);
		if (!hit) {
			sb_puts(out, p);
			break;
		}
		sb_append_n(out, p, (size_t)(hit - p));
		sb_puts(out, rep);
		p = hit + flen;
	}
}

static int json_get_str(const char *obj, const char *key, char *out, size_t cap) {
	char needle[128];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(needle)) return -1;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[1 + klen] = '"';
	needle[2 + klen] = '\0';
	const char *p = strstr(obj, needle);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != ':') return -1;
	p++;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != '"') return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"' && o + 1 < cap) {
		if (*p == '\\' && p[1]) p++;
		out[o++] = *p++;
	}
	out[o] = '\0';
	return 0;
}

static int is_safe_ext(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) return (strcmp(name, "README") == 0 || strcmp(name, "LICENSE") == 0);
	static const char *const exts[] = {".md",   ".txt", ".c",   ".h",   ".js",  ".mjs",  ".cjs",
	                                   ".ts",   ".cts", ".mts", ".jsx", ".tsx", ".json", ".toml",
	                                   ".yaml", ".yml", ".sh",  ".css", ".rs"};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
		if (strcasecmp(dot, exts[i]) == 0) return 1;
	}
	return 0;
}

static int is_forbidden_rel(const char *rel, int allow_dist) {
	static const char *const bad[] = {".git",   "node_modules", "target",   "build",
	                                  ".cache", ".env",         "acl.conf", "audit.jsonl"};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		if (strstr(rel, bad[i]) != NULL) return 1;
	}
	if (!allow_dist && strstr(rel, "dist") != NULL) return 1;
	size_t len = strlen(rel);
	if (len > 4 && (strcasecmp(rel + len - 4, ".pem") == 0 || strcasecmp(rel + len - 4, ".key") == 0)) return 1;
	return 0;
}

typedef struct {
	char rel[256];
	char full[PATH_MAX];
	size_t size;
} file_ent;

static void scan_safe_files(const char *root, const char *rel, file_ent *arr, size_t *count, int allow_dist) {
	if (*count >= PM_MAX_FILES_PKG) return;
	char dir[PATH_MAX];
	if (rel[0])
		snprintf(dir, sizeof(dir), "%s/%s", root, rel);
	else
		snprintf(dir, sizeof(dir), "%s", root);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL && *count < PM_MAX_FILES_PKG) {
		const char *n = ent->d_name;
		if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
		char nrel[256];
		int rn = rel[0] ? snprintf(nrel, sizeof(nrel), "%s/%s", rel, n) : snprintf(nrel, sizeof(nrel), "%s", n);
		if (rn <= 0 || (size_t)rn >= sizeof(nrel)) continue;
		if (is_forbidden_rel(nrel, allow_dist)) continue;
		char full[PATH_MAX];
		int fn = snprintf(full, sizeof(full), "%s/%s", root, nrel);
		if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			scan_safe_files(root, nrel, arr, count, allow_dist);
		} else if (S_ISREG(st.st_mode) && is_safe_ext(n) && (size_t)st.st_size <= PM_MAX_FILE_BYTES) {
			file_ent *fe = &arr[(*count)++];
			snprintf(fe->rel, sizeof(fe->rel), "%s", nrel);
			snprintf(fe->full, sizeof(fe->full), "%s", full);
			fe->size = (size_t)st.st_size;
		}
	}
	closedir(d);
}

typedef struct {
	char name[128];
	char ver[64];
} pkg_dep;

typedef struct {
	char desc[512];
	char license[128];
	char homepage[256];
	char repository[256];
	char main_entry[128];
	char module_type[32];
	char sha256_hex[65];
	char integrity[160];
	char shasum[64];
	size_t unpacked_size;
	size_t file_count;
	char keywords[16][48];
	size_t kw_count;
	pkg_dep deps[32];
	size_t dep_count;
} pkg_rich_meta;

static const char *json_skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *json_skip_string(const char *p) {
	if (!p || *p != '"') return p;
	p++;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1])
			p += 2;
		else
			p++;
	}
	return (*p == '"') ? p + 1 : p;
}

static const char *json_skip_value(const char *p) {
	p = json_skip_ws(p);
	if (!p || !*p) return p;
	if (*p == '"') return json_skip_string(p);
	if (*p == '{' || *p == '[') {
		char open_ch = *p++;
		char close_ch = (open_ch == '{') ? '}' : ']';
		int depth = 1;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = json_skip_string(p);
				continue;
			}
			if (*p == open_ch)
				depth++;
			else if (*p == close_ch)
				depth--;
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

static int json_read_string_at(const char *p, char *out, size_t cap) {
	p = json_skip_ws(p);
	if (!p || *p != '"') return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1]) {
			p++;
			char c = *p++;
			if (o + 1 < cap) {
				if (c == 'n')
					out[o++] = ' ';
				else if (c == 'r' || c == 't')
					out[o++] = ' ';
				else
					out[o++] = c;
			}
		} else {
			if (o + 1 < cap) out[o++] = *p;
			p++;
		}
	}
	out[o] = '\0';
	return (*p == '"') ? 0 : -1;
}

static const char *json_find_obj_key(const char *obj, const char *key) {
	if (!obj || !key) return NULL;
	const char *p = json_skip_ws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	while (*p) {
		p = json_skip_ws(p);
		if (*p == '}' || !*p) return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *ks = p + 1;
		const char *ke = json_skip_string(p);
		if (ke <= ks) return NULL;
		size_t cur_len = (size_t)((ke - 1) - ks);
		p = json_skip_ws(ke);
		if (*p != ':') return NULL;
		p = json_skip_ws(p + 1);
		if (cur_len == klen && memcmp(ks, key, klen) == 0) return p;
		p = json_skip_value(p);
	}
	return NULL;
}

static void normalize_repo_url(const char *raw, char *out, size_t cap) {
	if (!raw || !raw[0] || cap == 0) {
		if (cap > 0) out[0] = '\0';
		return;
	}
	const char *p = raw;
	if (strncmp(p, "git+", 4) == 0) p += 4;
	if (strncmp(p, "git://", 6) == 0) {
		snprintf(out, cap, "https://%s", p + 6);
	} else if (strncmp(p, "ssh://git@github.com/", 21) == 0) {
		snprintf(out, cap, "https://github.com/%s", p + 21);
	} else if (strncmp(p, "github:", 7) == 0) {
		snprintf(out, cap, "https://github.com/%s", p + 7);
	} else {
		snprintf(out, cap, "%s", p);
	}
	size_t n = strlen(out);
	if (n > 4 && strcmp(out + n - 4, ".git") == 0) out[n - 4] = '\0';
}

static void parse_package_json_meta(const char *pj, pkg_rich_meta *rm) {
	if (!pj || !rm) return;
	const char *v = NULL;
	if (!rm->desc[0] && (v = json_find_obj_key(pj, "description")) != NULL) {
		json_read_string_at(v, rm->desc, sizeof(rm->desc));
	}
	if (!rm->license[0] && (v = json_find_obj_key(pj, "license")) != NULL) {
		if (*v == '"') {
			json_read_string_at(v, rm->license, sizeof(rm->license));
		} else if (*v == '{') {
			const char *lt = json_find_obj_key(v, "type");
			if (lt) json_read_string_at(lt, rm->license, sizeof(rm->license));
		}
	}
	if (!rm->homepage[0] && (v = json_find_obj_key(pj, "homepage")) != NULL) {
		json_read_string_at(v, rm->homepage, sizeof(rm->homepage));
	}
	if (!rm->main_entry[0] && (v = json_find_obj_key(pj, "main")) != NULL) {
		json_read_string_at(v, rm->main_entry, sizeof(rm->main_entry));
	}
	if (!rm->module_type[0] && (v = json_find_obj_key(pj, "type")) != NULL) {
		json_read_string_at(v, rm->module_type, sizeof(rm->module_type));
	}
	if (!rm->repository[0] && (v = json_find_obj_key(pj, "repository")) != NULL) {
		char raw_repo[256] = "";
		if (*v == '"') {
			json_read_string_at(v, raw_repo, sizeof(raw_repo));
		} else if (*v == '{') {
			const char *ru = json_find_obj_key(v, "url");
			if (ru) json_read_string_at(ru, raw_repo, sizeof(raw_repo));
		}
		if (raw_repo[0]) normalize_repo_url(raw_repo, rm->repository, sizeof(rm->repository));
	}
	if (rm->kw_count == 0 && (v = json_find_obj_key(pj, "keywords")) != NULL && *v == '[') {
		const char *p = v + 1;
		while (*p && rm->kw_count < 16) {
			p = json_skip_ws(p);
			if (*p == ']' || !*p) break;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == '"') {
				if (json_read_string_at(p, rm->keywords[rm->kw_count], sizeof(rm->keywords[0])) == 0 &&
				    rm->keywords[rm->kw_count][0]) {
					rm->kw_count++;
				}
				p = json_skip_string(p);
			} else {
				p = json_skip_value(p);
			}
		}
	}
	if (rm->dep_count == 0 && (v = json_find_obj_key(pj, "dependencies")) != NULL && *v == '{') {
		const char *p = v + 1;
		while (*p && rm->dep_count < 32) {
			p = json_skip_ws(p);
			if (*p == '}' || !*p) break;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p != '"') break;
			char dn[128] = "", dv[64] = "";
			if (json_read_string_at(p, dn, sizeof(dn)) != 0) break;
			p = json_skip_ws(json_skip_string(p));
			if (*p != ':') break;
			p = json_skip_ws(p + 1);
			if (*p == '"') {
				json_read_string_at(p, dv, sizeof(dv));
				p = json_skip_string(p);
			} else {
				p = json_skip_value(p);
			}
			if (dn[0]) {
				snprintf(rm->deps[rm->dep_count].name, sizeof(rm->deps[0].name), "%s", dn);
				snprintf(rm->deps[rm->dep_count].ver, sizeof(rm->deps[0].ver), "%s", dv[0] ? dv : "*");
				rm->dep_count++;
			}
		}
	}
}

static void infer_license_from_file(const char *dir, char *out, size_t cap) {
	if (!dir || !out || out[0]) return;
	static const char *const cands[] = {"LICENSE", "LICENSE.md", "LICENSE.txt", "license"};
	for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
		char lp[PATH_MAX];
		snprintf(lp, sizeof(lp), "%s/%s", dir, cands[i]);
		size_t ll = 0;
		uint8_t *lb = read_file_bytes(lp, 64u * 1024u, &ll);
		if (!lb || ll == 0) {
			free(lb);
			continue;
		}
		const char *s = (const char *)lb;
		if (strstr(s, "MIT License") || strstr(s, "Permission is hereby granted, free of charge"))
			snprintf(out, cap, "MIT");
		else if (strstr(s, "GNU AFFERO GENERAL PUBLIC LICENSE"))
			snprintf(out, cap, "AGPL-3.0");
		else if (strstr(s, "GNU GENERAL PUBLIC LICENSE") && strstr(s, "Version 3"))
			snprintf(out, cap, "GPL-3.0");
		else if (strstr(s, "Apache License") && strstr(s, "2.0"))
			snprintf(out, cap, "Apache-2.0");
		else if (strstr(s, "ISC License"))
			snprintf(out, cap, "ISC");
		else if (strstr(s, "Mozilla Public License") && strstr(s, "2.0"))
			snprintf(out, cap, "MPL-2.0");
		else if (strstr(s, "BSD 3-Clause") || strstr(s, "Redistribution and use in source and binary forms"))
			snprintf(out, cap, "BSD-3-Clause");
		free(lb);
		if (out[0]) return;
	}
}

static void extract_latest_dist(const char *packument, const char *latest, char *turl, size_t turl_cap, char *integrity,
                                size_t int_cap, char *shasum, size_t sha_cap) {
	turl[0] = '\0';
	integrity[0] = '\0';
	shasum[0] = '\0';
	if (!packument) return;
	const char *dist = NULL;
	const char *vers = json_find_obj_key(packument, "versions");
	if (vers && latest && latest[0]) {
		const char *vobj = json_find_obj_key(vers, latest);
		if (vobj) dist = json_find_obj_key(vobj, "dist");
	}
	if (!dist) {
		const char *p = strstr(packument, "\"dist\"");
		if (p) {
			p = strchr(p + 6, '{');
			if (p) dist = p;
		}
	}
	if (!dist) return;
	const char *v = json_find_obj_key(dist, "tarball");
	if (v) json_read_string_at(v, turl, turl_cap);
	v = json_find_obj_key(dist, "integrity");
	if (v) json_read_string_at(v, integrity, int_cap);
	v = json_find_obj_key(dist, "shasum");
	if (v) json_read_string_at(v, shasum, sha_cap);
}

static void sha256_file_hex(const char *path, char out_hex[65]) {
	out_hex[0] = '\0';
	if (!path || !path[0]) return;
	size_t len = 0;
	uint8_t *buf = read_file_bytes(path, 32u * 1024u * 1024u, &len);
	if (!buf) return;
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(buf, len, digest);
	free(buf);
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out_hex[i * 2] = hex[(digest[i] >> 4) & 0xfu];
		out_hex[i * 2 + 1] = hex[digest[i] & 0xfu];
	}
	out_hex[64] = '\0';
}

static void walk_dir_stats(const char *dir, size_t *file_count, size_t *unpacked_size) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
		char full[PATH_MAX];
		int fn = snprintf(full, sizeof(full), "%s/%s", dir, n);
		if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			walk_dir_stats(full, file_count, unpacked_size);
		} else if (S_ISREG(st.st_mode)) {
			(*file_count)++;
			(*unpacked_size) += (size_t)st.st_size;
		}
	}
	closedir(d);
}

static int extract_tarball_to_tmp(const char *tgz_path, const char *slug, char *tmp_root, size_t tmp_cap,
                                  char *pkg_root, size_t root_cap) {
	tmp_root[0] = '\0';
	pkg_root[0] = '\0';
	if (!tgz_path || !tgz_path[0] || access(tgz_path, R_OK) != 0) return -1;
	snprintf(tmp_root, tmp_cap, "/tmp/pm-pkg-ext-%ld-%s", (long)getpid(), slug);
	char cmd[PATH_MAX * 2 + 64];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s' && tar -xzf '%s' -C '%s' 2>/dev/null", tmp_root, tmp_root,
	         tgz_path, tmp_root);
	if (system(cmd) != 0) {
		snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmp_root);
		int rc = system(cmd);
		(void)rc;
		tmp_root[0] = '\0';
		return -1;
	}
	char probe[PATH_MAX];
	snprintf(probe, sizeof(probe), "%s/package/package.json", tmp_root);
	if (access(probe, R_OK) == 0) {
		snprintf(pkg_root, root_cap, "%s/package", tmp_root);
	} else {
		snprintf(pkg_root, root_cap, "%s", tmp_root);
	}
	return 0;
}

static int find_doc_file(const char *dir, const char *const *cands, size_t ncands, char *out, size_t cap) {
	if (!dir || !dir[0]) return -1;
	for (size_t i = 0; i < ncands; i++) {
		char p[PATH_MAX];
		int pn = snprintf(p, sizeof(p), "%s/%s", dir, cands[i]);
		if (pn < 0 || (size_t)pn >= sizeof(p)) continue;
		if (access(p, R_OK) == 0) {
			int on = snprintf(out, cap, "%s", p);
			if (on < 0 || (size_t)on >= cap) return -1;
			return 0;
		}
	}
	return -1;
}

static void append_packument_releases_table(sb *out, const char *packument, const char *repo_url) {
	const char *tp = packument ? json_find_obj_key(packument, "time") : NULL;
	int rows = 0;
	if (tp && *tp == '{') {
		sb_puts(out, "<table><tr><th>Version</th><th>Published (UTC)</th></tr>\n");
		const char *p = tp + 1;
		while (*p) {
			p = json_skip_ws(p);
			if (*p == '}' || !*p) break;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p != '"') break;
			char ver[64] = "";
			if (json_read_string_at(p, ver, sizeof(ver)) != 0) break;
			p = json_skip_ws(json_skip_string(p));
			if (*p != ':') break;
			p = json_skip_ws(p + 1);
			long long ts = strtoll(p, NULL, 10);
			p = json_skip_value(p);
			if (ver[0] && ts > 1000000000LL) {
				time_t t = (time_t)ts;
				struct tm gmt;
				gmtime_r(&t, &gmt);
				char iso[64];
				strftime(iso, sizeof(iso), "%Y-%m-%d %H:%M UTC", &gmt);
				sb_puts(out, "<tr><td class=\"commit-hash\">");
				sb_esc(out, ver);
				sb_puts(out, "</td><td>");
				sb_esc(out, iso);
				sb_puts(out, "</td></tr>\n");
				rows++;
			}
		}
		sb_puts(out, "</table>\n");
	}
	if (repo_url && repo_url[0]) {
		sb_puts(out, "<p>Full upstream commit history: <a href=\"");
		sb_esc(out, repo_url);
		sb_puts(out, "/commits\" rel=\"noopener\">");
		sb_esc(out, repo_url);
		sb_puts(out, "/commits</a></p>\n");
	} else if (rows == 0) {
		sb_puts(out, "<p>Source: registry tarball.</p>\n");
	}
}

static void append_commits_table(sb *out, const char *repo_dir) {
	if (!repo_dir) {
		sb_puts(out, "<p>Source: registry tarball (no local git history).</p>\n");
		return;
	}
	char cmd[PATH_MAX + 128];
	snprintf(cmd, sizeof(cmd), "git -C '%s' log -n 40 --format='%%h\t%%ad\t%%an\t%%s' --date=short 2>/dev/null",
	         repo_dir);
	FILE *fp = popen(cmd, "r");
	if (!fp) {
		sb_puts(out, "<p>No git history available.</p>\n");
		return;
	}
	sb_puts(out, "<table><tr><th>Commit</th><th>Date</th><th>Author</th><th>Message</th></tr>\n");
	char line[1024];
	int rows = 0;
	while (fgets(line, sizeof(line), fp)) {
		size_t l = strlen(line);
		while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
		char *t1 = strchr(line, '\t');
		if (!t1) continue;
		*t1++ = '\0';
		char *t2 = strchr(t1, '\t');
		if (!t2) continue;
		*t2++ = '\0';
		char *t3 = strchr(t2, '\t');
		if (!t3) continue;
		*t3++ = '\0';
		sb_puts(out, "<tr><td class=\"commit-hash\">");
		sb_esc(out, line);
		sb_puts(out, "</td><td>");
		sb_esc(out, t1);
		sb_puts(out, "</td><td>");
		sb_esc(out, t2);
		sb_puts(out, "</td><td>");
		sb_esc(out, t3);
		sb_puts(out, "</td></tr>\n");
		rows++;
	}
	pclose(fp);
	sb_puts(out, "</table>\n");
	if (rows == 0) sb_puts(out, "<p>No commits found.</p>\n");
}

static size_t collect_gallery_images(const char *repo_dir, const char *asset_dir, const char *slug, char srcs[][256],
                                     char alts[][256], size_t max_imgs) {
	size_t n = 0;
	if (!repo_dir) return 0;
	static const char *const subdirs[] = {"docs/assets", "docs/assets/bench", "bench/charts", "bench/results", "assets",
	                                      "public",      "dist/web"};
	for (size_t i = 0; i < sizeof(subdirs) / sizeof(subdirs[0]) && n < max_imgs; i++) {
		char dir[PATH_MAX];
		snprintf(dir, sizeof(dir), "%s/%s", repo_dir, subdirs[i]);
		DIR *d = opendir(dir);
		if (!d) continue;
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL && n < max_imgs) {
			const char *fn = ent->d_name;
			size_t flen = strlen(fn);
			if (flen < 5) continue;
			const char *ext = strrchr(fn, '.');
			if (!ext ||
			    (strcasecmp(ext, ".png") != 0 && strcasecmp(ext, ".jpg") != 0 && strcasecmp(ext, ".webp") != 0)) {
				continue;
			}
			char full[PATH_MAX];
			int full_n = snprintf(full, sizeof(full), "%s/%s", dir, fn);
			if (full_n < 0 || (size_t)full_n >= sizeof(full)) continue;
			struct stat st;
			if (stat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 4 * 1024 * 1024) continue;
			char dst[PATH_MAX];
			snprintf(dst, sizeof(dst), "%s/shot-%zu%s", asset_dir, n, ext);
			if (copy_file_simple(full, dst) == 0) {
				snprintf(srcs[n], 256, "/assets/%s/shot-%zu%s", slug, n, ext);
				snprintf(alts[n], 256, "%s/%.230s", subdirs[i], fn);
				n++;
			}
		}
		closedir(d);
	}
	return n;
}

static void load_repo_benchmarks_md(const md_ctx *ctx, const char *fallback_dir, sb *out_html) {
	const char *dirs[2] = {ctx ? ctx->repo_dir : NULL, fallback_dir};
	static const char *const cands[] = {"BENCHMARKS.md", "bench/RESULTS.md", "bench/README.md"};
	for (int di = 0; di < 2; di++) {
		const char *dir = dirs[di];
		if (!dir || !dir[0]) continue;
		md_ctx dctx = {dir, ctx ? ctx->out_dir : NULL, ctx ? ctx->slug : NULL};
		for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
			char bp[PATH_MAX];
			snprintf(bp, sizeof(bp), "%s/%s", dir, cands[i]);
			size_t blen = 0;
			uint8_t *bb = read_file_bytes(bp, 128u * 1024u, &blen);
			if (bb && blen > 0) {
				char md_dir[PATH_MAX];
				snprintf(md_dir, sizeof(md_dir), "%s", bp);
				char *slash = strrchr(md_dir, '/');
				if (slash) *slash = '\0';
				md_ctx bctx = {slash ? md_dir : dir, ctx ? ctx->out_dir : NULL, ctx ? ctx->slug : NULL};
				md_render_html(out_html, &bctx, (const char *)bb, blen);
				free(bb);
				return;
			}
			free(bb);
		}
		/* Fall back to extracting ## Benchmarks from README.md. */
		char rp[PATH_MAX];
		snprintf(rp, sizeof(rp), "%s/README.md", dir);
		size_t rlen = 0;
		uint8_t *rb = read_file_bytes(rp, 256u * 1024u, &rlen);
		if (rb && rlen > 0) {
			const char *s = (const char *)rb;
			const char *hit = strstr(s, "\n## Benchmarks");
			if (!hit && strncmp(s, "## Benchmarks", 13) == 0) hit = s;
			if (hit) {
				if (*hit == '\n') hit++;
				const char *next = strstr(hit + 13, "\n## ");
				size_t slen = next ? (size_t)(next - hit) : strlen(hit);
				md_render_html(out_html, &dctx, hit, slen);
				free(rb);
				return;
			}
		}
		free(rb);
	}
	sb_puts(
	    out_html,
	    "<p>No recorded benchmarks yet. Add a root <code>BENCHMARKS.md</code> or a <code>## Benchmarks</code> section in <code>README.md</code>.</p>\n");
}

static void extract_pkg_time_iso(const char *packument, const char *ver, const char *fallback_iso, char *out_iso,
                                 size_t cap) {
	snprintf(out_iso, cap, "%s", fallback_iso);
	if (!packument) return;
	const char *tp = strstr(packument, "\"time\"");
	if (!tp) return;
	tp = strchr(tp + 6, '{');
	if (!tp) return;
	const char *end = strchr(tp, '}');
	if (!end) return;

	long long best = 0;
	if (ver && ver[0]) {
		char needle[160];
		size_t vlen = strlen(ver);
		if (vlen + 3 <= sizeof(needle)) {
			needle[0] = '"';
			memcpy(needle + 1, ver, vlen);
			needle[1 + vlen] = '"';
			needle[2 + vlen] = '\0';
			const char *vp = strstr(tp, needle);
			if (vp && vp < end) {
				const char *col = strchr(vp + vlen + 2, ':');
				if (col && col < end) {
					long long v = strtoll(col + 1, NULL, 10);
					if (v > 1000000000LL) best = v;
				}
			}
		}
	}
	if (best == 0) {
		const char *p = tp + 1;
		while (p < end) {
			const char *col = strchr(p, ':');
			if (!col || col >= end) break;
			long long v = strtoll(col + 1, NULL, 10);
			if (v > best && v > 1000000000LL) best = v;
			p = col + 1;
		}
	}
	if (best > 0) {
		time_t t = (time_t)best;
		struct tm gmt;
		gmtime_r(&t, &gmt);
		strftime(out_iso, cap, "%Y-%m-%dT%H:%M:%SZ", &gmt);
	}
}

static void extract_dist_tag(const char *packument, const char *tag, char *out, size_t cap) {
	out[0] = '\0';
	if (!packument || !tag) return;
	const char *dt = strstr(packument, "\"dist-tags\"");
	if (!dt) return;
	dt = strchr(dt + 11, '{');
	if (!dt) return;
	const char *end = strchr(dt, '}');
	if (!end) return;
	char needle[64];
	size_t tlen = strlen(tag);
	if (tlen + 3 > sizeof(needle)) return;
	needle[0] = '"';
	memcpy(needle + 1, tag, tlen);
	needle[1 + tlen] = '"';
	needle[2 + tlen] = '\0';
	const char *p = strstr(dt, needle);
	if (!p || p >= end) return;
	p = strchr(p + tlen + 2, ':');
	if (!p || p >= end) return;
	p++;
	while (p < end && (*p == ' ' || *p == '\t')) p++;
	if (p >= end || *p != '"') return;
	p++;
	size_t o = 0;
	while (p < end && *p != '"' && o + 1 < cap) out[o++] = *p++;
	out[o] = '\0';
}

static time_t site_inputs_newest_mtime(void) {
	static const char *const inputs[] = {
	    "/home/dev/src/holyWisp/tools/pm-site/style.css",
	    "/home/dev/src/holyWisp/tools/pm-site/app.js",
	    "/home/dev/src/holyWisp/src/npm/pm_site.c",
	};
	time_t best = 0;
	for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
		char rpath[PATH_MAX];
		pm_resolve_src_path(inputs[i], rpath, sizeof(rpath));
		struct stat st;
		if (stat(rpath, &st) == 0 && st.st_mtime > best) best = st.st_mtime;
	}
	if (best == 0) best = 1700000000;
	return best;
}

/* Newest "publishedAt" in the catalog (ISO-8601 UTC sorts as text), or the newest site-input mtime when the catalog
 * names none. Content, never the wall clock: unchanged inputs render byte-identical output. */
static void deploy_stamp_from_catalog(const char *cat, char *out, size_t cap) {
	char best[32] = "";
	const char *p = cat;
	while (p && (p = strstr(p, "\"publishedAt\":\"")) != NULL) {
		p += 15;
		char cur[32];
		size_t n = 0;
		while (p[n] && p[n] != '"' && n + 1 < sizeof(cur)) {
			cur[n] = p[n];
			n++;
		}
		cur[n] = '\0';
		if (n == 20 && strcmp(cur, best) > 0) memcpy(best, cur, n + 1);
	}
	if (best[0]) {
		snprintf(out, cap, "%s", best);
		return;
	}
	time_t t = site_inputs_newest_mtime();
	struct tm gmt;
	gmtime_r(&t, &gmt);
	strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &gmt);
}

int hw_pm_site_resolve_cache_dir(char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	out[0] = '\0';
	const char *env = getenv("PM_CACHE_DIR");
	if (env) {
		if (!env[0] || strcmp(env, "0") == 0 || strcasecmp(env, "none") == 0) return -1;
		int n = snprintf(out, cap, "%s", env);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *xdg = getenv("XDG_CACHE_HOME");
	if (xdg && xdg[0]) {
		int n = snprintf(out, cap, "%s/holywisp/pm-cas", xdg);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	if (home && home[0]) {
		int n = snprintf(out, cap, "%s/.cache/holywisp/pm-cas", home);
		return (n > 0 && (size_t)n < cap) ? 0 : -1;
	}
	return -1;
}

int hw_pm_site_cas_extract_hex(const char *tkey, char out_hex[129]) {
	if (!tkey || !out_hex) return -1;
	out_hex[0] = '\0';
	if (strncmp(tkey, "/sha512/", 8) != 0) return -1;
	if (strstr(tkey, "..") != NULL || strchr(tkey, '\\') != NULL) return -1;
	const char *slash = strrchr(tkey, '/');
	if (!slash || !slash[1]) return -1;
	const char *base = slash + 1;
	size_t blen = strlen(base);
	if (blen != 128 + 4 || strcmp(base + 128, ".tgz") != 0) return -1;
	for (size_t i = 0; i < 128; i++) {
		unsigned char c = (unsigned char)base[i];
		if (!isxdigit(c)) return -1;
		out_hex[i] = (char)tolower(c);
	}
	out_hex[128] = '\0';
	return 0;
}

static void pm_sha512_to_hex(const uint8_t digest[HW_SHA512_LEN], char out_hex[129]) {
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_SHA512_LEN; i++) {
		out_hex[i * 2] = HEX[(digest[i] >> 4) & 0x0fu];
		out_hex[i * 2 + 1] = HEX[digest[i] & 0x0fu];
	}
	out_hex[128] = '\0';
}

int hw_pm_site_file_matches_sha512(const char *path, const char expected_hex[129], size_t *out_size) {
	if (out_size) *out_size = 0;
	if (!path || !path[0] || !expected_hex || strlen(expected_hex) != 128) return 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
		close(fd);
		return 0;
	}
	hw_sha512_ctx ctx;
	hw_sha512_init(&ctx);
	uint8_t buf[65536];
	size_t total = 0;
	for (;;) {
		ssize_t r = read(fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return 0;
		}
		if (r == 0) break;
		hw_sha512_update(&ctx, buf, (size_t)r);
		total += (size_t)r;
	}
	close(fd);
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512_final(&ctx, digest);
	char got_hex[129];
	pm_sha512_to_hex(digest, got_hex);
	if (strcmp(got_hex, expected_hex) != 0) return 0;
	if (out_size) *out_size = total;
	return 1;
}

static int pm_bytes_match_sha512(const uint8_t *data, size_t len, const char expected_hex[129]) {
	if (!data || !expected_hex || strlen(expected_hex) != 128) return 0;
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512(data, len, digest);
	char got_hex[129];
	pm_sha512_to_hex(digest, got_hex);
	return strcmp(got_hex, expected_hex) == 0;
}

static double pm_now_sec(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t g_pm_tmp_seq = 0;

static int pm_make_parent_dir(const char *path) {
	char parent[PATH_MAX];
	int n = snprintf(parent, sizeof(parent), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(parent)) return -1;
	char *slash = strrchr(parent, '/');
	if (slash && slash != parent) {
		*slash = '\0';
		if (mkdir_p(parent) != 0) return -1;
	}
	return 0;
}

static int pm_write_file_atomic(const char *path, const void *data, size_t len) {
	if (!path || !path[0]) return -1;
	if (pm_make_parent_dir(path) != 0) return -1;
	char tmp[PATH_MAX + 64];
	uint64_t seq = __atomic_fetch_add(&g_pm_tmp_seq, 1, __ATOMIC_RELAXED);
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%llu", path, (long)getpid(), (unsigned long long)seq);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	if (close(fd) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int pm_link_or_copy_file(const char *src, const char *dst) {
	if (!src || !dst || !src[0] || !dst[0]) return -1;
	if (strcmp(src, dst) == 0) return 0;
	if (pm_make_parent_dir(dst) != 0) return -1;
	char tmp[PATH_MAX + 64];
	uint64_t seq = __atomic_fetch_add(&g_pm_tmp_seq, 1, __ATOMIC_RELAXED);
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%llu", dst, (long)getpid(), (unsigned long long)seq);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return -1;
	if (link(src, tmp) == 0) {
		if (rename(tmp, dst) == 0) return 0;
		unlink(tmp);
		return -1;
	}
	int in_fd = open(src, O_RDONLY | O_CLOEXEC);
	if (in_fd < 0) return -1;
	int out_fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (out_fd < 0) {
		close(in_fd);
		return -1;
	}
	uint8_t buf[65536];
	int ok = 1;
	for (;;) {
		ssize_t r = read(in_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			ok = 0;
			break;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(out_fd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				ok = 0;
				break;
			}
			off += (size_t)w;
		}
		if (!ok) break;
	}
	close(in_fd);
	if (close(out_fd) != 0 || !ok || rename(tmp, dst) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void pm_rm_tree(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) pm_rm_tree(child);
	}
	closedir(d);
	rmdir(path);
}

static void pm_clean_out_dir_keep_cas(const char *out_dir) {
	DIR *d = opendir(out_dir);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		if (strcmp(ent->d_name, "sha512") == 0) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", out_dir, ent->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) pm_rm_tree(child);
	}
	closedir(d);
}

/* Thread-safe libcurl bootstrap: call curl_global_init once on the main thread before spawning workers
 * and keep the dlopen handle alive for the process lifetime so concurrent worker threads never race. */
typedef void pm_curl_easy;
struct curl_slist;

typedef struct {
	void *dl;
	int (*global_init)(long);
	pm_curl_easy *(*easy_init)(void);
	void (*easy_cleanup)(pm_curl_easy *);
	int (*easy_setopt)(pm_curl_easy *, int, ...);
	int (*easy_perform)(pm_curl_easy *);
	int (*easy_getinfo)(pm_curl_easy *, int, ...);
	struct curl_slist *(*slist_append)(struct curl_slist *, const char *);
	void (*slist_free_all)(struct curl_slist *);
	int ready;
} pm_curl_api;

#define PM_CURL_GLOBAL_DEFAULT     3L
#define PM_CURLOPT_WRITEDATA       10001
#define PM_CURLOPT_URL             10002
#define PM_CURLOPT_TIMEOUT         13
#define PM_CURLOPT_LOW_SPEED_LIMIT 19
#define PM_CURLOPT_LOW_SPEED_TIME  20
#define PM_CURLOPT_HTTPHEADER      10023
#define PM_CURLOPT_FOLLOWLOCATION  52
#define PM_CURLOPT_CONNECTTIMEOUT  78
#define PM_CURLOPT_HTTP_VERSION    84
#define PM_CURLOPT_BUFFERSIZE      98
#define PM_CURLOPT_NOSIGNAL        99
#define PM_CURLOPT_WRITEFUNCTION   20011
#define PM_CURL_HTTP_VERSION_1_1   2L
#define PM_CURLINFO_RESPONSE_CODE  0x200002
#define PM_CURL_RECV_BUF_BYTES     (512L * 1024L)
#define PM_CURL_MAX_BODY_BYTES     (64u * 1024u * 1024u)

static pthread_once_t g_pm_curl_once = PTHREAD_ONCE_INIT;
static pm_curl_api g_pm_curl;

static void pm_curl_init_once(void) {
	void *dl = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!dl) dl = dlopen("libcurl.so", RTLD_LAZY);
	if (!dl) return;
	g_pm_curl.dl = dl;
	void *sym = NULL;
	sym = dlsym(dl, "curl_global_init");
	memcpy(&g_pm_curl.global_init, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_easy_init");
	memcpy(&g_pm_curl.easy_init, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_easy_cleanup");
	memcpy(&g_pm_curl.easy_cleanup, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_easy_setopt");
	memcpy(&g_pm_curl.easy_setopt, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_easy_perform");
	memcpy(&g_pm_curl.easy_perform, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_easy_getinfo");
	memcpy(&g_pm_curl.easy_getinfo, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_slist_append");
	memcpy(&g_pm_curl.slist_append, &sym, sizeof(sym));
	sym = dlsym(dl, "curl_slist_free_all");
	memcpy(&g_pm_curl.slist_free_all, &sym, sizeof(sym));
	if (!g_pm_curl.global_init || !g_pm_curl.easy_init || !g_pm_curl.easy_cleanup || !g_pm_curl.easy_setopt ||
	    !g_pm_curl.easy_perform || !g_pm_curl.easy_getinfo || !g_pm_curl.slist_append ||
	    !g_pm_curl.slist_free_all) {
		return;
	}
	if (g_pm_curl.global_init(PM_CURL_GLOBAL_DEFAULT) == 0) g_pm_curl.ready = 1;
}

static void pm_curl_ensure_init(void) {
	pthread_once(&g_pm_curl_once, pm_curl_init_once);
}

typedef struct {
	uint8_t *data;
	size_t len;
	size_t cap;
} pm_curl_buf;

static size_t pm_curl_write_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	pm_curl_buf *b = (pm_curl_buf *)userdata;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t add = size * nmemb;
	if (add > 64u * 1024u * 1024u || b->len > 64u * 1024u * 1024u - add) return 0;
	if (b->len + add + 1 > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 16384;
		while (ncap < b->len + add + 1) ncap *= 2;
		uint8_t *nd = realloc(b->data, ncap);
		if (!nd) return 0;
		b->data = nd;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, ptr, add);
	b->len += add;
	b->data[b->len] = '\0';
	return add;
}

static int pm_http_get_with_handle(pm_curl_easy *eh, const char *url, const char *accept, size_t size_hint,
                                   uint8_t **out_body, size_t *out_len, long *out_status) {
	if (!url || !out_body || !out_len) return -1;
	*out_body = NULL;
	*out_len = 0;
	if (out_status) *out_status = 0;
	if (!g_pm_curl.ready || !eh) {
		return hw_hnpm_http_get_accept(url, accept, NULL, out_body, out_len, out_status);
	}
	pm_curl_buf buf = {NULL, 0, 0};
	if (size_hint > 0 && size_hint <= PM_CURL_MAX_BODY_BYTES) {
		uint8_t *pre = malloc(size_hint + 1);
		if (pre) {
			pre[0] = '\0';
			buf.data = pre;
			buf.cap = size_hint + 1;
		}
	}
	struct curl_slist *hdrs = NULL;
	if (accept && accept[0]) {
		char hline[192];
		snprintf(hline, sizeof(hline), "Accept: %s", accept);
		hdrs = g_pm_curl.slist_append(hdrs, hline);
	}
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_URL, url);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_WRITEFUNCTION, pm_curl_write_cb);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_WRITEDATA, &buf);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_FOLLOWLOCATION, 1L);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_CONNECTTIMEOUT, 20L);
	/* Tarballs can exceed 12 MB over ~100 KB/s per-stream links; abort only on sustained stalls or 300 s total. */
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_TIMEOUT, 300L);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_LOW_SPEED_LIMIT, 1024L);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_LOW_SPEED_TIME, 30L);
	/* Keep HTTP/1.1: probed on pm.eli.gift 2027-01-02, H1 (417/577 KB/s) beat or matched H2 (306/446 KB/s) and H3
	 * (289 KB/s), and Cloudflare Pages ignores Range headers (returns HTTP 200 with full body). */
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_HTTP_VERSION, PM_CURL_HTTP_VERSION_1_1);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_BUFFERSIZE, PM_CURL_RECV_BUF_BYTES);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_NOSIGNAL, 1L);
	g_pm_curl.easy_setopt(eh, PM_CURLOPT_HTTPHEADER, hdrs);

	int rc = g_pm_curl.easy_perform(eh);
	long status = 0;
	g_pm_curl.easy_getinfo(eh, PM_CURLINFO_RESPONSE_CODE, &status);
	if (out_status) *out_status = status;
	if (hdrs) g_pm_curl.slist_free_all(hdrs);
	if (rc != 0) {
		free(buf.data);
		return -1;
	}
	*out_body = buf.data;
	*out_len = buf.len;
	return 0;
}

static size_t pm_json_get_size_t(const char *obj, const char *key) {
	if (!obj || !key) return 0;
	char needle[64];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(needle)) return 0;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[1 + klen] = '"';
	needle[2 + klen] = '\0';
	const char *p = strstr(obj, needle);
	if (!p) return 0;
	p += klen + 2;
	while (*p == ' ' || *p == '\t') p++;
	if (*p != ':') return 0;
	p++;
	while (*p == ' ' || *p == '\t') p++;
	if (!isdigit((unsigned char)*p)) return 0;
	return (size_t)strtoull(p, NULL, 10);
}

static size_t pm_build_workers(size_t job_count) {
	if (job_count == 0) return 0;
	size_t n = 8;
	const char *env = getenv("PM_BUILD_JOBS");
	if (env && env[0]) {
		long v = strtol(env, NULL, 10);
		if (v >= 1 && v <= 16) n = (size_t)v;
	}
	if (n > job_count) n = job_count;
	return n;
}

static void pm_fmt_mb(size_t bytes, char *out, size_t cap) {
	double mb = (double)bytes / (1024.0 * 1024.0);
	if (bytes > 0 && bytes < 100u * 1024u) {
		snprintf(out, cap, "%.2f MB", mb);
	} else {
		snprintf(out, cap, "%.1f MB", mb);
	}
}

typedef struct {
	char name[160];
	char latest[64];
	char slug[160];
	char enc[200];
	size_t size_hint;
	uint8_t *mraw;
	size_t mlen;
	long mst;
	int fetch_ok;
	sb rewritten;
} pm_build_pkg;

typedef struct {
	char tkey[256];
	char hex[129];
	char label[240];
	char out_path[PATH_MAX];
	char cache_path[PATH_MAX];
	size_t size_hint;
	size_t bytes;
	int status; /* 0 pending, 1 cached, 2 fetched, -1 failed */
	long http_status;
	double secs;
} pm_tgz_job;

typedef struct {
	const char *origin;
	pm_build_pkg *pkgs;
	size_t pkg_count;
	pm_tgz_job *tgzs;
	size_t tgz_count;
	pthread_mutex_t mu;
	size_t next_idx;
	size_t done_count;
	size_t fetched_count;
	size_t cached_count;
	size_t failed_count;
	size_t fetched_bytes;
	size_t cached_bytes;
} pm_pool_ctx;

static void *pm_packument_worker(void *arg) {
	pm_pool_ctx *pool = (pm_pool_ctx *)arg;
	pm_curl_easy *eh = g_pm_curl.ready ? g_pm_curl.easy_init() : NULL;
	for (;;) {
		pthread_mutex_lock(&pool->mu);
		size_t idx = pool->next_idx;
		if (idx >= pool->pkg_count) {
			pthread_mutex_unlock(&pool->mu);
			break;
		}
		pool->next_idx++;
		pthread_mutex_unlock(&pool->mu);

		pm_build_pkg *p = &pool->pkgs[idx];
		char murl[512];
		snprintf(murl, sizeof(murl), "%s/%s", pool->origin, p->enc);
		uint8_t *mraw = NULL;
		size_t mlen = 0;
		long mst = 0;
		int rc = pm_http_get_with_handle(eh, murl, "application/json", 0, &mraw, &mlen, &mst);
		if (rc == 0 && mst == 200 && mraw) {
			p->mraw = mraw;
			p->mlen = mlen;
			p->mst = mst;
			p->fetch_ok = 1;
		} else {
			free(mraw);
			p->mst = mst;
			p->fetch_ok = 0;
		}

		pthread_mutex_lock(&pool->mu);
		pool->done_count++;
		if (p->fetch_ok) {
			pool->fetched_count++;
		} else {
			pool->failed_count++;
			fprintf(stderr, "holywisp pm-build: warning: packument fetch failed %s (HTTP %ld)\n", murl, mst);
			fflush(stderr);
		}
		pthread_mutex_unlock(&pool->mu);
	}
	if (eh) g_pm_curl.easy_cleanup(eh);
	return NULL;
}

static int pm_tgz_job_cmp_desc(const void *a, const void *b) {
	const pm_tgz_job *ja = (const pm_tgz_job *)a;
	const pm_tgz_job *jb = (const pm_tgz_job *)b;
	if (ja->size_hint != jb->size_hint) return (jb->size_hint > ja->size_hint) ? 1 : -1;
	return strcmp(ja->label, jb->label);
}

static void pm_tgz_list_add(pm_tgz_job **list, size_t *count, size_t *cap, const char *out_dir, const char *cache_dir,
                            const char *tkey, const char *label, size_t size_hint) {
	if (!tkey || strncmp(tkey, "/sha512/", 8) != 0) return;
	if (strstr(tkey, "..") != NULL || strchr(tkey, '\\') != NULL) return;
	for (size_t i = 0; i < *count; i++) {
		if (strcmp((*list)[i].tkey, tkey) == 0) {
			if (size_hint > (*list)[i].size_hint) (*list)[i].size_hint = size_hint;
			return;
		}
	}
	if (*count == *cap) {
		size_t ncap = *cap ? *cap * 2 : 32;
		pm_tgz_job *nl = realloc(*list, ncap * sizeof(**list));
		if (!nl) return;
		*list = nl;
		*cap = ncap;
	}
	pm_tgz_job *j = &(*list)[*count];
	memset(j, 0, sizeof(*j));
	if (snprintf(j->tkey, sizeof(j->tkey), "%s", tkey) >= (int)sizeof(j->tkey)) return;
	hw_pm_site_cas_extract_hex(tkey, j->hex);
	snprintf(j->label, sizeof(j->label), "%s", label);
	if (snprintf(j->out_path, sizeof(j->out_path), "%s%s", out_dir, tkey) >= (int)sizeof(j->out_path)) return;
	if (cache_dir && cache_dir[0] && j->hex[0]) {
		if (snprintf(j->cache_path, sizeof(j->cache_path), "%s%s", cache_dir, tkey) >= (int)sizeof(j->cache_path)) {
			j->cache_path[0] = '\0';
		}
	}
	j->size_hint = size_hint;
	(*count)++;
}

static void pm_collect_pkg_tarballs(const pm_build_pkg *p, const char *out_dir, const char *cache_dir,
                                    pm_tgz_job **list, size_t *count, size_t *cap) {
	const char *doc = p->rewritten.data;
	if (!doc) return;
	const char *vers = strstr(doc, "\"versions\"");
	if (vers) {
		const char *vp = strchr(vers + 10, '{');
		if (vp) {
			int depth = 1;
			vp++;
			char cur_ver[64] = "";
			while (*vp && depth > 0) {
				while (*vp && (*vp == ' ' || *vp == '\t' || *vp == '\r' || *vp == '\n' || *vp == ',')) vp++;
				if (!*vp) break;
				if (*vp == '{') {
					depth++;
					vp++;
					continue;
				}
				if (*vp == '}') {
					depth--;
					if (depth == 1) cur_ver[0] = '\0';
					vp++;
					continue;
				}
				if (*vp == '"') {
					const char *kstart = vp + 1;
					vp++;
					while (*vp && *vp != '"') {
						if (*vp == '\\' && vp[1]) vp++;
						vp++;
					}
					size_t klen = (size_t)(vp - kstart);
					if (*vp == '"') vp++;
					while (*vp == ' ' || *vp == '\t' || *vp == '\r' || *vp == '\n') vp++;
					if (depth == 1 && *vp == ':') {
						size_t cp = (klen < sizeof(cur_ver) - 1) ? klen : sizeof(cur_ver) - 1;
						memcpy(cur_ver, kstart, cp);
						cur_ver[cp] = '\0';
						vp++;
						continue;
					}
					if (klen == 7 && memcmp(kstart, "tarball", 7) == 0 && *vp == ':') {
						vp++;
						while (*vp == ' ' || *vp == '\t' || *vp == '\r' || *vp == '\n') vp++;
						if (*vp == '"') {
							vp++;
							char turl_i[512];
							size_t ti = 0;
							while (*vp && *vp != '"' && ti + 1 < sizeof(turl_i)) {
								if (*vp == '\\' && vp[1]) vp++;
								turl_i[ti++] = *vp++;
							}
							turl_i[ti] = '\0';
							if (*vp == '"') vp++;
							const char *tkey = strstr(turl_i, "/sha512/");
							if (tkey) {
								char label[240];
								if (cur_ver[0])
									snprintf(label, sizeof(label), "%s@%s", p->name, cur_ver);
								else
									snprintf(label, sizeof(label), "%s", p->name);
								pm_tgz_list_add(list, count, cap, out_dir, cache_dir, tkey, label, p->size_hint);
							}
						}
					}
					continue;
				}
				vp++;
			}
		}
	}
	/* Fallback scan catches any tarball reference outside a structured "versions" object. */
	const char *tp = doc;
	while (tp && (tp = strstr(tp, "\"tarball\"")) != NULL) {
		tp += 9;
		while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
		if (*tp != ':') continue;
		tp++;
		while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
		if (*tp != '"') continue;
		tp++;
		char turl_i[512];
		size_t ti = 0;
		while (*tp && *tp != '"' && ti + 1 < sizeof(turl_i)) {
			if (*tp == '\\' && tp[1]) tp++;
			turl_i[ti++] = *tp++;
		}
		turl_i[ti] = '\0';
		const char *tkey = strstr(turl_i, "/sha512/");
		if (!tkey) continue;
		char label[240];
		if (p->latest[0])
			snprintf(label, sizeof(label), "%s@%s", p->name, p->latest);
		else
			snprintf(label, sizeof(label), "%s", p->name);
		pm_tgz_list_add(list, count, cap, out_dir, cache_dir, tkey, label, p->size_hint);
	}
}

static void *pm_tgz_worker(void *arg) {
	pm_pool_ctx *pool = (pm_pool_ctx *)arg;
	pm_curl_easy *eh = g_pm_curl.ready ? g_pm_curl.easy_init() : NULL;
	for (;;) {
		pthread_mutex_lock(&pool->mu);
		size_t idx = pool->next_idx;
		if (idx >= pool->tgz_count) {
			pthread_mutex_unlock(&pool->mu);
			break;
		}
		pool->next_idx++;
		pthread_mutex_unlock(&pool->mu);

		pm_tgz_job *j = &pool->tgzs[idx];
		double t0 = pm_now_sec();
		size_t local_sz = 0;
		struct stat st;
		int hit = 0;

		/* 1. Reuse matching file already present in out_dir/sha512. */
		if (stat(j->out_path, &st) == 0 && S_ISREG(st.st_mode)) {
			if (j->hex[0]) {
				if (hw_pm_site_file_matches_sha512(j->out_path, j->hex, &local_sz)) {
					hit = 1;
				} else {
					unlink(j->out_path);
				}
			} else if (st.st_size > 0) {
				local_sz = (size_t)st.st_size;
				hit = 1;
			}
		}
		if (hit && j->cache_path[0] && j->hex[0] && access(j->cache_path, R_OK) != 0) {
			(void)pm_link_or_copy_file(j->out_path, j->cache_path);
		}

		/* 2. Reuse matching file from persistent local CAS cache dir. */
		if (!hit && j->cache_path[0] && j->hex[0] && stat(j->cache_path, &st) == 0 && S_ISREG(st.st_mode)) {
			if (hw_pm_site_file_matches_sha512(j->cache_path, j->hex, &local_sz)) {
				if (pm_link_or_copy_file(j->cache_path, j->out_path) == 0) hit = 1;
			} else {
				unlink(j->cache_path);
			}
		}

		if (hit) {
			j->status = 1;
			j->bytes = local_sz;
			j->secs = pm_now_sec() - t0;
		} else {
			/* 3. Fetch from origin, verify SHA-512 when named by CAS digest, write atomically. */
			char fetch_t[512];
			snprintf(fetch_t, sizeof(fetch_t), "%s%s", pool->origin, j->tkey);
			uint8_t *traw = NULL;
			size_t tlen = 0;
			long tst = 0;
			if (pm_http_get_with_handle(eh, fetch_t, "application/gzip", j->size_hint, &traw, &tlen, &tst) == 0 &&
			    tst == 200 && traw && tlen > 0) {
				if (j->hex[0] && !pm_bytes_match_sha512(traw, tlen, j->hex)) {
					j->status = -1;
					j->http_status = 200;
				} else if (pm_write_file_atomic(j->out_path, traw, tlen) == 0) {
					if (j->cache_path[0] && j->hex[0]) {
						if (pm_link_or_copy_file(j->out_path, j->cache_path) != 0) {
							(void)pm_write_file_atomic(j->cache_path, traw, tlen);
						}
					}
					j->status = 2;
					j->bytes = tlen;
				} else {
					j->status = -1;
					j->http_status = 200;
				}
			} else {
				j->status = -1;
				j->http_status = tst;
			}
			free(traw);
			j->secs = pm_now_sec() - t0;
		}

		pthread_mutex_lock(&pool->mu);
		pool->done_count++;
		char mb_buf[32];
		pm_fmt_mb(j->bytes, mb_buf, sizeof(mb_buf));
		if (j->status == 1) {
			pool->cached_count++;
			pool->cached_bytes += j->bytes;
			fprintf(stderr, "[%zu/%zu] %s (cached %s)\n", pool->done_count, pool->tgz_count, j->label, mb_buf);
		} else if (j->status == 2) {
			pool->fetched_count++;
			pool->fetched_bytes += j->bytes;
			fprintf(stderr, "[%zu/%zu] %s (fetched %s, %.1fs)\n", pool->done_count, pool->tgz_count, j->label, mb_buf,
			        j->secs);
		} else {
			pool->failed_count++;
			fprintf(stderr, "[%zu/%zu] %s (FAILED HTTP %ld, %.1fs)\n", pool->done_count, pool->tgz_count, j->label,
			        j->http_status, j->secs);
		}
		fflush(stderr);
		pthread_mutex_unlock(&pool->mu);
	}
	if (eh) g_pm_curl.easy_cleanup(eh);
	return NULL;
}

static void pm_run_pool(pm_pool_ctx *pool, size_t workers, void *(*fn)(void *)) {
	if (workers == 0) return;
	if (workers == 1) {
		fn(pool);
		return;
	}
	pthread_t th[16];
	if (workers > 16) workers = 16;
	size_t started = 0;
	for (size_t i = 0; i < workers; i++) {
		if (pthread_create(&th[i], NULL, fn, pool) == 0) {
			started++;
		} else {
			break;
		}
	}
	if (started == 0) fn(pool);
	for (size_t i = 0; i < started; i++) pthread_join(th[i], NULL);
}

int hw_hnpm_pm_build_cli(int argc, char **argv) {
	const char *out_dir = (argc >= 2 && argv[1][0] != '-') ? argv[1] : PM_DEFAULT_OUT;
	const char *origin = getenv("PM_ORIGIN_URL");
	if (!origin || !origin[0]) origin = PM_DEFAULT_ORIGIN;
	const char *pub = getenv("PM_PUBLIC_URL");
	if (!pub || !pub[0]) pub = PM_DEFAULT_PUBLIC;
	const char *rev_env = getenv("PM_REVIQ_ENABLED");
	int reviq_on = (rev_env && strcmp(rev_env, "1") == 0);

	char cache_dir[PATH_MAX];
	if (hw_pm_site_resolve_cache_dir(cache_dir, sizeof(cache_dir)) != 0) cache_dir[0] = '\0';

	char deployed_iso[64];

	/* Clean stale generated files while keeping out_dir/sha512 so matching CAS tarballs can be reused. */
	pm_clean_out_dir_keep_cas(out_dir);

	char pbuf[PATH_MAX];
	snprintf(pbuf, sizeof(pbuf), "%s/-/v1", out_dir);
	mkdir_p(pbuf);
	snprintf(pbuf, sizeof(pbuf), "%s/assets", out_dir);
	mkdir_p(pbuf);
	snprintf(pbuf, sizeof(pbuf), "%s/pkg", out_dir);
	mkdir_p(pbuf);

	/* Copy and content-hash style.css and app.js from tools/pm-site/ into /assets/ so deploys bust CDN/browser caches
	 * immediately. */
	char css_name[64] = "style.css";
	char js_name[64] = "app.js";
	{
		char css_src[PATH_MAX], js_src[PATH_MAX];
		pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/style.css", css_src, sizeof(css_src));
		pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/app.js", js_src, sizeof(js_src));
		size_t slen = 0;
		uint8_t *sraw = read_file_bytes(css_src, 4u * 1024u * 1024u, &slen);
		if (sraw) {
			const char *extra_css = hw_pm_site_icon_css_override();
			size_t elen = strlen(extra_css);
			uint8_t *merged = malloc(slen + elen);
			if (merged) {
				memcpy(merged, sraw, slen);
				memcpy(merged + slen, extra_css, elen);
				char hhex[33];
				hw_blake3_hex32(merged, slen + elen, hhex);
				snprintf(css_name, sizeof(css_name), "style-%.8s.css", hhex);
				snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, css_name);
				write_file_bytes(pbuf, merged, slen + elen);
				free(merged);
			}
			free(sraw);
		} else {
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, css_name);
			copy_file_simple(css_src, pbuf);
		}
		size_t jlen = 0;
		uint8_t *jraw = read_file_bytes(js_src, 4u * 1024u * 1024u, &jlen);
		if (jraw) {
			char hhex[33];
			hw_blake3_hex32(jraw, jlen, hhex);
			snprintf(js_name, sizeof(js_name), "app-%.8s.js", hhex);
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, js_name);
			write_file_bytes(pbuf, jraw, jlen);
			free(jraw);
		} else {
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, js_name);
			copy_file_simple(js_src, pbuf);
		}
	}
	snprintf(pbuf, sizeof(pbuf), "%s/assets/poster.png", out_dir);
	if (write_poster_png(pbuf, "pm.eli.gift", "holywisp C11", "Static package registry and product showcase",
	                     "$ holywisp install", 11, 87, 208) != 0) {
		fprintf(stderr, "FAIL pm-build: failed to write %s\n", pbuf);
		return 1;
	}
	char home_poster_ver[16] = "1";
	{
		size_t hplen = 0;
		uint8_t *hpraw = read_file_bytes(pbuf, 8u * 1024u * 1024u, &hplen);
		if (hpraw) {
			char hphex[33];
			hw_blake3_hex32(hpraw, hplen, hphex);
			snprintf(home_poster_ver, sizeof(home_poster_ver), "%.8s", hphex);
			free(hpraw);
		}
	}
	char home_og[512];
	snprintf(home_og, sizeof(home_og), "%s/assets/poster.png?v=%s", pub, home_poster_ver);
	snprintf(pbuf, sizeof(pbuf), "%s/assets/favicon.png", out_dir);
	copy_file_simple(hw_pm_site_default_favicon_src(), pbuf);

	/* Mirror /e9x profile assets locally into /assets/e9x/ (monochrome banner + transparent dance.gif). */
	char e9x_avatar_rel[256] = "", e9x_banner_rel[256] = "", e9x_dance_rel[256] = "", e9x_wasm_rel[256] = "";
	char bsrc[PATH_MAX];
	copy_hashed_brand_asset(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/brand/e9x-avatar.png", bsrc, sizeof(bsrc)), out_dir, "e9x", "avatar",
	                        e9x_avatar_rel, sizeof(e9x_avatar_rel));
	copy_hashed_brand_asset(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/e9x/banner-bg.png", bsrc, sizeof(bsrc)), out_dir, "e9x", "banner-bw",
	                        e9x_banner_rel, sizeof(e9x_banner_rel));
	if (!e9x_banner_rel[0]) {
		copy_hashed_brand_asset(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/brand/e9x-banner.png", bsrc, sizeof(bsrc)), out_dir, "e9x", "banner",
		                        e9x_banner_rel, sizeof(e9x_banner_rel));
	}
	copy_hashed_brand_asset(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/e9x/dance-transparent.gif", bsrc, sizeof(bsrc)), out_dir, "e9x", "dance",
	                        e9x_dance_rel, sizeof(e9x_dance_rel));
	copy_hashed_brand_asset(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/brand/e9x-wasm-badge.png", bsrc, sizeof(bsrc)), out_dir, "e9x", "wasm",
	                        e9x_wasm_rel, sizeof(e9x_wasm_rel));
	snprintf(pbuf, sizeof(pbuf), "%s/assets/e9x/poster.png", out_dir);
	if (copy_file_simple(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/e9x/poster.png", bsrc, sizeof(bsrc)), pbuf) != 0) {
		write_poster_png(pbuf, "vida / e9x", "maintainer", "Holy Unblocker, holyWisp, STomp, Estrogen",
		                 "https://pm.eli.gift/e9x", 18, 18, 22);
	}
	char e9x_poster_ver[16] = "1";
	{
		size_t eplen = 0;
		uint8_t *epraw = read_file_bytes(pbuf, 8u * 1024u * 1024u, &eplen);
		if (epraw) {
			char ephex[33];
			hw_blake3_hex32(epraw, eplen, ephex);
			snprintf(e9x_poster_ver, sizeof(e9x_poster_ver), "%.8s", ephex);
			free(epraw);
		}
	}

	/* Copy STomp DirectLoader runtime assets under neutral filenames so adblockers do not block fallback slots. */
	static const char *const rt_assets[][2] = {
	    {"controller.mjs", "c.mjs"},
	    {"direct.mjs", "d.mjs"},
	    {"holywisp.mjs", "hw.mjs"},
	    {"transportWorker.js", "tw.js"},
	    {"vdomWorker.js", "vd.js"},
	    {"core.wasm", "core.wasm"},
	    {"vdomCore.wasm", "vdomCore.wasm"},
	    {"holywisp_tls.wasm", "holywisp_tls.wasm"},
	    {"holywisp_tls.simd.wasm", "holywisp_tls.simd.wasm"},
	    {"scopedCss.wasm", "scopedCss.wasm"},
	    {"lowerer.wasm", "lowerer.wasm"},
	    {"js2wasm.wasm", "js2wasm.wasm"},
	    {"brotliDec.wasm", "brotliDec.wasm"},
	};
	snprintf(pbuf, sizeof(pbuf), "%s/assets/rt", out_dir);
	mkdir_p(pbuf);
	for (size_t ri = 0; ri < sizeof(rt_assets) / sizeof(rt_assets[0]); ri++) {
		char rraw[PATH_MAX], rsrc[PATH_MAX], rdst[PATH_MAX];
		snprintf(rraw, sizeof(rraw), "/home/dev/src/powermouse/dist/%s", rt_assets[ri][0]);
		pm_resolve_src_path(rraw, rsrc, sizeof(rsrc));
		snprintf(rdst, sizeof(rdst), "%s/assets/rt/%s", out_dir, rt_assets[ri][1]);
		if (access(rsrc, R_OK) == 0) {
			copy_file_simple(rsrc, rdst);
		} else {
			fprintf(stderr, "holywisp pm-build: note: missing STomp runtime asset %s\n", rsrc);
		}
	}

	/* Fetch live catalog from origin; fall back to public pm.eli.gift when internal origin is unreachable or empty. */
	char cat_url[512];
	snprintf(cat_url, sizeof(cat_url), "%s/-/v1/catalog", origin);
	uint8_t *cat_raw = NULL;
	size_t cat_len = 0;
	long cat_st = 0;
	int cat_ok = (hw_hnpm_http_get_accept(cat_url, "application/json", NULL, &cat_raw, &cat_len, &cat_st) == 0 &&
	              cat_st == 200 && cat_raw && strstr((const char *)cat_raw, "\"name\":\"") != NULL);
	if (!cat_ok) {
		const char *orig_env = getenv("PM_ORIGIN_URL");
		if ((!orig_env || !orig_env[0]) && strcmp(origin, pub) != 0) {
			free(cat_raw);
			cat_raw = NULL;
			cat_len = 0;
			cat_st = 0;
			origin = pub;
			snprintf(cat_url, sizeof(cat_url), "%s/-/v1/catalog", origin);
			if (hw_hnpm_http_get_accept(cat_url, "application/json", NULL, &cat_raw, &cat_len, &cat_st) != 0 ||
			    cat_st != 200) {
				fprintf(stderr, "holywisp pm-build: failed to fetch %s (HTTP %ld)\n", cat_url, cat_st);
				free(cat_raw);
				return 1;
			}
		} else if (!cat_raw || cat_st != 200) {
			fprintf(stderr, "holywisp pm-build: failed to fetch %s (HTTP %ld)\n", cat_url, cat_st);
			free(cat_raw);
			return 1;
		}
	}
	if (g_overlay.active && g_overlay.is_public && g_overlay.tgz && g_overlay.tgz_len > 0 && g_overlay.sha512_hex[0]) {
		snprintf(pbuf, sizeof(pbuf), "%s/sha512/%.2s/%.2s", out_dir, g_overlay.sha512_hex, g_overlay.sha512_hex + 2);
		mkdir_p(pbuf);
		snprintf(pbuf, sizeof(pbuf), "%s/sha512/%.2s/%.2s/%s.tgz", out_dir, g_overlay.sha512_hex,
		         g_overlay.sha512_hex + 2, g_overlay.sha512_hex);
		write_file_bytes(pbuf, g_overlay.tgz, g_overlay.tgz_len);
	}
	snprintf(pbuf, sizeof(pbuf), "%s/-/v1/catalog", out_dir);
	write_file_bytes(pbuf, cat_raw, cat_len);

	deploy_stamp_from_catalog((const char *)cat_raw, deployed_iso, sizeof(deployed_iso));

	sb headers_txt, index_rows, e9x_cards, agents_txt, llms_txt, sitemap_xml, cat_out, ld_items;
	sb_init(&headers_txt);
	sb_init(&index_rows);
	sb_init(&e9x_cards);
	sb_init(&agents_txt);
	sb_init(&llms_txt);
	sb_init(&sitemap_xml);
	sb_init(&cat_out);
	sb_init(&ld_items);
	sb_puts(&cat_out, "{\"deployedAt\":\"");
	sb_esc(&cat_out, deployed_iso);
	sb_puts(&cat_out, "\",\"packages\":[");

	sb_puts(&headers_txt, "/*\n  X-Content-Type-Options: nosniff\n  Referrer-Policy: no-referrer\n\n"
	                      "/sitemap.xml\n  Content-Type: application/xml; charset=utf-8\n"
	                      "  Cache-Control: public, max-age=300\n\n"
	                      "/assets/rt/*.wasm\n  Content-Type: application/wasm\n\n"
	                      "/-/v1/catalog\n  Content-Type: application/json; charset=utf-8\n"
	                      "  Cache-Control: public, max-age=30, stale-while-revalidate=300\n\n"
	                      "/sha512/*\n  Content-Type: application/gzip\n"
	                      "  Cache-Control: public, max-age=31536000, immutable\n  Accept-Ranges: bytes\n\n");
	sb_puts(&agents_txt, "# pm.eli.gift - holyWisp package registry\n");
	sb_puts(&agents_txt,
	        "install: curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh\n");
	sb_puts(
	    &agents_txt,
	    "usage: holywisp install\ncatalog: https://pm.eli.gift/-/v1/catalog\nmaintainer: https://pm.eli.gift/e9x\n\npackages:\n");
	sb_puts(&llms_txt, "# pm.eli.gift\n\n");
	sb_puts(
	    &llms_txt,
	    "> Fast C11 npm package registry and project index for holyWisp, STomp, Estrogen, KrunkNative, Tor-JS, and MercuryWorkshop transports.\n\n");
	sb_puts(&llms_txt,
	        "- Install CLI: `curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh`\n");
	sb_puts(&llms_txt, "- Usage: `holywisp install`\n");
	sb_puts(&llms_txt, "- Maintainer: [@e9x](https://pm.eli.gift/e9x)\n");
	sb_puts(&llms_txt, "- JSON catalog: https://pm.eli.gift/-/v1/catalog\n");
	sb_puts(&llms_txt, "- Sitemap: https://pm.eli.gift/sitemap.xml\n\n## Services\n\n");
	sb_puts(&llms_txt, "- [holyunb.locker](https://holyunb.locker)\n"
	                   "- [wisp.baby](https://wisp.baby)\n"
	                   "- [holywisp.fracit.al](https://holywisp.fracit.al)\n"
	                   "- [fracit.al](https://fracit.al)\n"
	                   "- [stomp.fracit.al](https://stomp.fracit.al)\n"
	                   "- [estro.help](https://estro.help)\n"
	                   "- [vibeos.fracit.al](https://vibeos.fracit.al)\n"
	                   "- [krunk.io](https://krunk.io)\n"
	                   "- [roblox.int.eli.gift](https://roblox.int.eli.gift)\n"
	                   "- [fg.fracit.al](https://fg.fracit.al)\n"
	                   "- [systemya.fracit.al](https://systemya.fracit.al)\n\n## Packages\n\n");
	sb_puts(&sitemap_xml, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                      "<urlset xmlns=\"http://www.sitemaps.org/schemas/sitemap/0.9\" "
	                      "xmlns:image=\"http://www.google.com/schemas/sitemap-image/1.1\">\n");
	sb_puts(&sitemap_xml, "  <url><loc>https://pm.eli.gift/</loc><lastmod>");
	sb_esc(&sitemap_xml, deployed_iso);
	sb_puts(&sitemap_xml, "</lastmod><changefreq>hourly</changefreq><priority>1.0</priority>"
	                      "<image:image><image:loc>");
	sb_esc(&sitemap_xml, home_og);
	sb_puts(&sitemap_xml, "</image:loc><image:title>pm.eli.gift</image:title></image:image></url>\n");
	sb_puts(&sitemap_xml, "  <url><loc>https://pm.eli.gift/e9x</loc><lastmod>");
	sb_esc(&sitemap_xml, deployed_iso);
	sb_puts(&sitemap_xml, "</lastmod><changefreq>weekly</changefreq><priority>0.8</priority>"
	                      "<image:image><image:loc>");
	sb_esc(&sitemap_xml, pub);
	sb_puts(&sitemap_xml, "/assets/e9x/poster.png?v=");
	sb_esc(&sitemap_xml, e9x_poster_ver);
	sb_puts(&sitemap_xml, "</image:loc><image:title>vida (@e9x)</image:title></image:image></url>\n");

	/* Append a brand-new overlaid public package to the in-memory catalog so pm-build emits its packument and page. */
	if (g_overlay.active && g_overlay.is_public && g_overlay.name && g_overlay.name[0]) {
		char needle[200];
		snprintf(needle, sizeof(needle), "\"name\":\"%s\"", g_overlay.name);
		if (!strstr((const char *)cat_raw, needle)) {
			sb cat_ext;
			sb_init(&cat_ext);
			const char *arr_end = strrchr((const char *)cat_raw, ']');
			if (arr_end && arr_end > (const char *)cat_raw) {
				size_t prefix_len = (size_t)(arr_end - (const char *)cat_raw);
				sb_append_n(&cat_ext, (const char *)cat_raw, prefix_len);
				if (strstr((const char *)cat_raw, "\"name\":\"")) sb_putc(&cat_ext, ',');
				sb_puts(&cat_ext, "{\"name\":\"");
				sb_json_esc(&cat_ext, g_overlay.name);
				sb_puts(&cat_ext, "\",\"latest\":\"");
				sb_json_esc(&cat_ext, g_overlay.ver);
				sb_puts(&cat_ext, "\",\"visibility\":\"public\"}");
				sb_puts(&cat_ext, arr_end);
				free(cat_raw);
				cat_raw = (uint8_t *)cat_ext.data;
				cat_len = cat_ext.len;
			} else {
				sb_free(&cat_ext);
			}
		}
	}

	/* Walk public packages from catalog JSON, then fetch packuments and unique tarballs in parallel. */
	pm_build_pkg *pkgs = NULL;
	size_t pkg_count = 0, pkg_cap = 0;
	const char *cur = (const char *)cat_raw;
	while ((cur = strstr(cur, "\"name\":\"")) != NULL) {
		char name[160] = "", latest[64] = "", vis[32] = "";
		const char *obj_end = strchr(cur, '}');
		if (!obj_end) break;
		char slice[1024];
		size_t sl = (size_t)(obj_end - cur + 1);
		if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
		memcpy(slice, cur - 1, sl);
		slice[sl] = '\0';
		cur = obj_end + 1;
		if (json_get_str(slice, "name", name, sizeof(name)) != 0) continue;
		json_get_str(slice, "latest", latest, sizeof(latest));
		json_get_str(slice, "visibility", vis, sizeof(vis));
		if (strcmp(vis, "public") != 0) continue;
		if (strcmp(name, "@sysce/ultraviolet") == 0) continue;

		if (pkg_count == pkg_cap) {
			size_t ncap = pkg_cap ? pkg_cap * 2 : 32;
			pm_build_pkg *np = realloc(pkgs, ncap * sizeof(*pkgs));
			if (!np) break;
			pkgs = np;
			pkg_cap = ncap;
		}
		pm_build_pkg *pk = &pkgs[pkg_count++];
		memset(pk, 0, sizeof(*pk));
		snprintf(pk->name, sizeof(pk->name), "%s", name);
		snprintf(pk->latest, sizeof(pk->latest), "%s", latest);
		pk->size_hint = pm_json_get_size_t(slice, "size");
		make_slug(pk->name, pk->slug, sizeof(pk->slug));
		url_encode_pkg(pk->name, pk->enc, sizeof(pk->enc));
		sb_init(&pk->rewritten);
	}

	/* Phase 1: Parallel packument fetch with thread-safe one-time libcurl initialization. */
	pm_curl_ensure_init();
	double t_build_start = pm_now_sec();
	if (pkg_count > 0) {
		size_t pworkers = pm_build_workers(pkg_count);
		fprintf(stderr, "[pm-build] fetching %zu packuments (%zu workers)...\n", pkg_count, pworkers);
		fflush(stderr);
		double t_pack = pm_now_sec();
		pm_pool_ctx pool;
		memset(&pool, 0, sizeof(pool));
		pool.origin = origin;
		pool.pkgs = pkgs;
		pool.pkg_count = pkg_count;
		pthread_mutex_init(&pool.mu, NULL);
		pm_run_pool(&pool, pworkers, pm_packument_worker);
		pthread_mutex_destroy(&pool.mu);
		fprintf(stderr, "[pm-build] packuments: %zu/%zu fetched (%zu failed) in %.1fs\n", pool.fetched_count, pkg_count,
		        pool.failed_count, pm_now_sec() - t_pack);
		fflush(stderr);
	}

	/* Rewrite packuments, apply overlay merge, emit packument files, and collect deduplicated tarball jobs. */
	pm_tgz_job *tgz_jobs = NULL;
	size_t tgz_count = 0, tgz_cap = 0;
	for (size_t pi = 0; pi < pkg_count; pi++) {
		pm_build_pkg *pk = &pkgs[pi];
		if (!pk->fetch_ok) {
			free(pk->mraw);
			pk->mraw = NULL;
			if (g_overlay.active && g_overlay.is_public && strcmp(pk->name, g_overlay.name) == 0) {
				sb seed;
				sb_init(&seed);
				sb_puts(&seed, "{\"name\":\"");
				sb_json_esc(&seed, pk->name);
				sb_puts(&seed, "\",\"dist-tags\":{},\"time\":{},\"versions\":{}}");
				pk->mraw = (uint8_t *)seed.data;
				pk->mlen = seed.len;
				pk->fetch_ok = 1;
			} else {
				continue;
			}
		}
		char find_p[256], rep_p[256];
		snprintf(find_p, sizeof(find_p), "%s/sha512/", origin);
		snprintf(rep_p, sizeof(rep_p), "%s/sha512/", pub);
		str_replace_all(&pk->rewritten, (const char *)pk->mraw, find_p, rep_p);
		free(pk->mraw);
		pk->mraw = NULL;
		if (g_overlay.active && g_overlay.is_public && strcmp(pk->name, g_overlay.name) == 0 && g_overlay.sha512_hex[0]) {
			/* Merge the published version into dist-tags, time, and versions inside the packument JSON. */
			long long now_sec = (long long)time(NULL);
			char turl_new[512];
			snprintf(turl_new, sizeof(turl_new), "%s/sha512/%.2s/%.2s/%s.tgz", pub, g_overlay.sha512_hex,
			         g_overlay.sha512_hex + 2, g_overlay.sha512_hex);
			sb vobj;
			sb_init(&vobj);
			sb_puts(&vobj, "{\"name\":\"");
			sb_esc(&vobj, pk->name);
			sb_puts(&vobj, "\",\"version\":\"");
			sb_esc(&vobj, g_overlay.ver);
			sb_puts(&vobj, "\",\"dist\":{\"shasum\":\"");
			sb_esc(&vobj, g_overlay.sha1_hex ? g_overlay.sha1_hex : "");
			sb_puts(&vobj, "\",\"integrity\":\"");
			sb_esc(&vobj, g_overlay.sri ? g_overlay.sri : "");
			sb_puts(&vobj, "\",\"tarball\":\"");
			sb_esc(&vobj, turl_new);
			sb_puts(&vobj, "\"}}");
			const char *tag_name = (g_overlay.tag && g_overlay.tag[0]) ? g_overlay.tag : "latest";
			/* Replace any existing member in dist-tags, time, and versions instead of duplicating keys. */
			sb tag_val;
			sb_init(&tag_val);
			sb_putc(&tag_val, '"');
			sb_json_esc(&tag_val, g_overlay.ver);
			sb_putc(&tag_val, '"');
			char *up_json = NULL;
			size_t up_len = 0;
			if (tag_val.data &&
			    hw_pm_packument_upsert_member(pk->rewritten.data, "dist-tags", tag_name, tag_val.data, &up_json,
			                                  &up_len) == 0) {
				sb_free(&pk->rewritten);
				pk->rewritten.data = up_json;
				pk->rewritten.len = up_len;
				pk->rewritten.cap = up_len + 1;
			}
			sb_free(&tag_val);

			char tbuf[64];
			snprintf(tbuf, sizeof(tbuf), "%lld", now_sec);
			up_json = NULL;
			up_len = 0;
			if (hw_pm_packument_upsert_member(pk->rewritten.data, "time", g_overlay.ver, tbuf, &up_json, &up_len) ==
			    0) {
				sb_free(&pk->rewritten);
				pk->rewritten.data = up_json;
				pk->rewritten.len = up_len;
				pk->rewritten.cap = up_len + 1;
			}

			up_json = NULL;
			up_len = 0;
			if (vobj.data &&
			    hw_pm_packument_upsert_member(pk->rewritten.data, "versions", g_overlay.ver, vobj.data, &up_json,
			                                  &up_len) == 0) {
				sb_free(&pk->rewritten);
				pk->rewritten.data = up_json;
				pk->rewritten.len = up_len;
				pk->rewritten.cap = up_len + 1;
			}
			sb_free(&vobj);
			if (strcmp(tag_name, "latest") == 0) {
				snprintf(pk->latest, sizeof(pk->latest), "%s", g_overlay.ver);
			}
		}
		snprintf(pbuf, sizeof(pbuf), "%s/%s", out_dir, pk->name);
		write_file_bytes(pbuf, pk->rewritten.data, pk->rewritten.len);

		sb_puts(&headers_txt, "/");
		sb_puts(&headers_txt, pk->name);
		sb_puts(
		    &headers_txt,
		    "\n  Content-Type: application/json; charset=utf-8\n  Cache-Control: public, max-age=30, stale-while-revalidate=300\n\n");

		pm_collect_pkg_tarballs(pk, out_dir, cache_dir, &tgz_jobs, &tgz_count, &tgz_cap);
	}

	/* Phase 2: Parallel tarball sync with local SHA-512 CAS reuse and LPT (largest-first) scheduling. */
	if (tgz_count > 0) {
		qsort(tgz_jobs, tgz_count, sizeof(*tgz_jobs), pm_tgz_job_cmp_desc);
		size_t tworkers = pm_build_workers(tgz_count);
		fprintf(stderr, "[pm-build] syncing %zu tarballs (%zu workers, cache: %s)...\n", tgz_count, tworkers,
		        cache_dir[0] ? cache_dir : "off");
		fflush(stderr);
		double t_tgz = pm_now_sec();
		pm_pool_ctx pool;
		memset(&pool, 0, sizeof(pool));
		pool.origin = origin;
		pool.tgzs = tgz_jobs;
		pool.tgz_count = tgz_count;
		pthread_mutex_init(&pool.mu, NULL);
		pm_run_pool(&pool, tworkers, pm_tgz_worker);
		pthread_mutex_destroy(&pool.mu);
		char fetched_mb[32], cached_mb[32];
		pm_fmt_mb(pool.fetched_bytes, fetched_mb, sizeof(fetched_mb));
		pm_fmt_mb(pool.cached_bytes, cached_mb, sizeof(cached_mb));
		fprintf(stderr, "[pm-build] tarballs: %zu fetched (%s), %zu cached (%s), %zu failed in %.1fs\n",
		        pool.fetched_count, fetched_mb, pool.cached_count, cached_mb, pool.failed_count,
		        pm_now_sec() - t_tgz);
		fflush(stderr);
	}
	free(tgz_jobs);

	/* Phase 3: Build HTML pages, assets, catalog, and indexes from synced local tarballs. */
	size_t built_count = 0;
	for (size_t pi = 0; pi < pkg_count; pi++) {
		pm_build_pkg *pk = &pkgs[pi];
		if (!pk->fetch_ok) continue;
		const char *name = pk->name;
		const char *latest = pk->latest;
		const char *slug = pk->slug;
		sb rewritten = pk->rewritten;
		pk->rewritten.data = NULL;
		pk->rewritten.len = 0;
		pk->rewritten.cap = 0;

		const pm_pkg_meta *meta = find_meta(name);
		char repo_dir_buf[PATH_MAX];
		const char *repo_dir = NULL;
		if (meta && meta->repo_dir) {
			const char *resolved_repo = pm_resolve_src_path(meta->repo_dir, repo_dir_buf, sizeof(repo_dir_buf));
			if (resolved_repo && access(resolved_repo, R_OK) == 0) repo_dir = resolved_repo;
		}
		const char *desc = meta ? meta->desc : "";

		char pkg_iso[64] = "";
		char nightly[64] = "";
		extract_pkg_time_iso(rewritten.data, latest, deployed_iso, pkg_iso, sizeof(pkg_iso));
		extract_dist_tag(rewritten.data, "nightly", nightly, sizeof(nightly));

		/* Measure largest synced tarball referenced in the packument. */
		size_t tsize = 0;
		const char *tp = rewritten.data;
		while (tp && (tp = strstr(tp, "\"tarball\"")) != NULL) {
			tp += 9;
			while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
			if (*tp != ':') continue;
			tp++;
			while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
			if (*tp != '"') continue;
			tp++;
			char turl_i[512];
			size_t ti = 0;
			while (*tp && *tp != '"' && ti + 1 < sizeof(turl_i)) {
				if (*tp == '\\' && tp[1]) tp++;
				turl_i[ti++] = *tp++;
			}
			turl_i[ti] = '\0';
			const char *tkey = strstr(turl_i, "/sha512/");
			if (!tkey) continue;
			snprintf(pbuf, sizeof(pbuf), "%s%s", out_dir, tkey);
			struct stat tst_local;
			if (stat(pbuf, &tst_local) == 0 && S_ISREG(tst_local.st_mode)) {
				if ((size_t)tst_local.st_size > tsize) tsize = (size_t)tst_local.st_size;
			}
		}
		/* Extract latest version dist metadata + compute SHA-256 + extract tarball for rich metadata. */
		pkg_rich_meta rm;
		memset(&rm, 0, sizeof(rm));
		char turl[512] = "";
		extract_latest_dist(rewritten.data, latest, turl, sizeof(turl), rm.integrity, sizeof(rm.integrity), rm.shasum,
		                    sizeof(rm.shasum));
		char latest_tgz_path[PATH_MAX] = "";
		if (turl[0]) {
			const char *ltkey = strstr(turl, "/sha512/");
			if (ltkey) {
				snprintf(latest_tgz_path, sizeof(latest_tgz_path), "%s%s", out_dir, ltkey);
				struct stat ltst;
				if (stat(latest_tgz_path, &ltst) == 0 && S_ISREG(ltst.st_mode)) {
					tsize = (size_t)ltst.st_size;
					sha256_file_hex(latest_tgz_path, rm.sha256_hex);
				}
			}
		}

		char tmp_root[PATH_MAX] = "", pkg_root[PATH_MAX] = "";
		int has_pkg_root = (latest_tgz_path[0] &&
		                    extract_tarball_to_tmp(latest_tgz_path, slug, tmp_root, sizeof(tmp_root), pkg_root,
		                                           sizeof(pkg_root)) == 0);
		if (has_pkg_root) {
			walk_dir_stats(pkg_root, &rm.file_count, &rm.unpacked_size);
			char pjp[PATH_MAX];
			int pjn = snprintf(pjp, sizeof(pjp), "%s/package.json", pkg_root);
			if (pjn > 0 && (size_t)pjn < sizeof(pjp)) {
				size_t pjlen = 0;
				uint8_t *pj = read_file_bytes(pjp, 256u * 1024u, &pjlen);
				if (pj) {
					parse_package_json_meta((const char *)pj, &rm);
					free(pj);
				}
			}
			infer_license_from_file(pkg_root, rm.license, sizeof(rm.license));
		}
		if (repo_dir) {
			static const char *const rp_cands[] = {"package.json", "node/package.json"};
			for (size_t ri = 0; ri < 2; ri++) {
				char pjp[PATH_MAX];
				int pjn = snprintf(pjp, sizeof(pjp), "%s/%s", repo_dir, rp_cands[ri]);
				if (pjn < 0 || (size_t)pjn >= sizeof(pjp)) continue;
				size_t pjlen = 0;
				uint8_t *pj = read_file_bytes(pjp, 256u * 1024u, &pjlen);
				if (pj) {
					parse_package_json_meta((const char *)pj, &rm);
					free(pj);
				}
			}
			infer_license_from_file(repo_dir, rm.license, sizeof(rm.license));
		}
		if (!rm.desc[0] && meta && meta->desc) snprintf(rm.desc, sizeof(rm.desc), "%s", meta->desc);
		if (!rm.repository[0] && meta && meta->repo_url)
			snprintf(rm.repository, sizeof(rm.repository), "%s", meta->repo_url);
		if (!rm.homepage[0] && rm.repository[0]) snprintf(rm.homepage, sizeof(rm.homepage), "%s", rm.repository);
		if (!rm.license[0]) snprintf(rm.license, sizeof(rm.license), "See repository");
		desc = rm.desc;

		char sz_str[32], unpacked_str[32];
		fmt_bytes(tsize, sz_str, sizeof(sz_str));
		fmt_bytes(rm.unpacked_size, unpacked_str, sizeof(unpacked_str));

		/* Assets: poster, icon, gallery grid. */
		char asset_dir[PATH_MAX];
		snprintf(asset_dir, sizeof(asset_dir), "%s/assets/%s", out_dir, slug);
		mkdir_p(asset_dir);
		snprintf(pbuf, sizeof(pbuf), "%s/assets/%s/poster.png", out_dir, slug);
		if (find_and_copy_repo_poster(repo_dir, pbuf) != 0) {
			uint8_t ar = 56, ag = 189, ab = 248;
			pkg_accent_rgb(name, &ar, &ag, &ab);
			char pcmd[256];
			snprintf(pcmd, sizeof(pcmd), "$ holywisp add %s", name);
			write_poster_png(pbuf, name, latest, desc, pcmd, ar, ag, ab);
		}
		char poster_ver[16] = "v1";
		{
			size_t pl = 0;
			uint8_t *pb = read_file_bytes(pbuf, 8u * 1024u * 1024u, &pl);
			if (pb) {
				char phx[33];
				hw_blake3_hex32(pb, pl, phx);
				snprintf(poster_ver, sizeof(poster_ver), "%.8s", phx);
				free(pb);
			}
		}

		char icon_rel[256] = "";
		char icon_src_buf[PATH_MAX];
		const char *resolved_icon_src = hw_pm_site_resolve_icon_src_buf(name, icon_src_buf, sizeof(icon_src_buf));
		if (meta && meta->inline_svg) {
			const char *svg = NULL;
			if (strcmp(meta->inline_svg, "tor") == 0) svg = PM_TOR_ONION_SVG;
			if (svg) {
				size_t slen = strlen(svg);
				char hhex[33];
				hw_blake3_hex32((const uint8_t *)svg, slen, hhex);
				int pn = snprintf(pbuf, sizeof(pbuf), "%s/icon-%.8s.svg", asset_dir, hhex);
				if (pn > 0 && (size_t)pn < sizeof(pbuf) && write_file_bytes(pbuf, svg, slen) == 0) {
					snprintf(icon_rel, sizeof(icon_rel), "/assets/%s/icon-%.8s.svg", slug, hhex);
				}
			}
		} else if (resolved_icon_src && access(resolved_icon_src, R_OK) == 0) {
			const char *ext = strrchr(resolved_icon_src, '.');
			if (!ext) ext = ".png";
			size_t ilen = 0;
			uint8_t *ibuf = read_file_bytes(resolved_icon_src, 16u * 1024u * 1024u, &ilen);
			if (ibuf) {
				char hhex[33];
				hw_blake3_hex32(ibuf, ilen, hhex);
				int pn = snprintf(pbuf, sizeof(pbuf), "%s/icon-%.8s%s", asset_dir, hhex, ext);
				if (pn > 0 && (size_t)pn < sizeof(pbuf) && write_file_bytes(pbuf, ibuf, ilen) == 0) {
					snprintf(icon_rel, sizeof(icon_rel), "/assets/%s/icon-%.8s%s", slug, hhex, ext);
				}
				free(ibuf);
			}
		}

		char fav_rel[256] = "";
		if (meta && meta->favicon_src && access(meta->favicon_src, R_OK) == 0) {
			const char *ext = strrchr(meta->favicon_src, '.');
			if (!ext) ext = ".svg";
			size_t fl = 0;
			uint8_t *fb = read_file_bytes(meta->favicon_src, 4u * 1024u * 1024u, &fl);
			if (fb && fl > 0) {
				char fhhex[33];
				hw_blake3_hex32(fb, fl, fhhex);
				int pn = snprintf(pbuf, sizeof(pbuf), "%s/favicon-%.8s%s", asset_dir, fhhex, ext);
				if (pn > 0 && (size_t)pn < sizeof(pbuf) && write_file_bytes(pbuf, fb, fl) == 0) {
					snprintf(fav_rel, sizeof(fav_rel), "/assets/%s/favicon-%.8s%s", slug, fhhex, ext);
				}
			}
			free(fb);
		}
		if (!fav_rel[0]) {
			snprintf(fav_rel, sizeof(fav_rel), "%s", icon_rel[0] ? icon_rel : "/assets/favicon.png");
		}

		char gsrcs[8][256];
		char galts[8][256];
		size_t gcount = 0;
		if (strcmp(name, "@sysce/stomp") == 0) {
			char rbsrc[PATH_MAX];
			int pn = snprintf(pbuf, sizeof(pbuf), "%s/banner.png", asset_dir);
			if (pn > 0 && (size_t)pn < sizeof(pbuf) &&
			    copy_file_simple(pm_resolve_src_path("/home/dev/src/holyWisp/tools/pm-site/brand/ribbon-banner.png", rbsrc, sizeof(rbsrc)), pbuf) == 0) {
				snprintf(gsrcs[gcount], 256, "/assets/%s/banner.png", slug);
				snprintf(galts[gcount], 256, "%s brand banner", name);
				gcount++;
			}
		}
		snprintf(gsrcs[gcount], 256, "/assets/%s/poster.png?v=%s", slug, poster_ver);
		snprintf(galts[gcount], 256, "%s poster", name);
		gcount++;
		gcount += collect_gallery_images(repo_dir, asset_dir, slug, gsrcs + gcount, galts + gcount, 8 - gcount);
		if (has_pkg_root && gcount < 8) {
			gcount += collect_gallery_images(pkg_root, asset_dir, slug, gsrcs + gcount, galts + gcount, 8 - gcount);
		}

		const char *doc_root = repo_dir ? repo_dir : (has_pkg_root ? pkg_root : NULL);
		md_ctx mctx = {doc_root, out_dir, slug};
		/* README.md & AGENTS.md rendered as native semantic HTML (repo_dir first, then extracted tarball). */
		sb readme_html, agents_html;
		sb_init(&readme_html);
		sb_init(&agents_html);
		{
			static const char *const rm_cands[] = {"README.md", "readme.md", "Readme.md", "README.MD", "README"};
			static const char *const ag_cands[] = {"AGENTS.md", "agents.md", "CLAUDE.md"};
			char rpath[PATH_MAX] = "", apath[PATH_MAX] = "";
			const char *rm_base = NULL, *ag_base = NULL;
			if (repo_dir && find_doc_file(repo_dir, rm_cands, 5, rpath, sizeof(rpath)) == 0)
				rm_base = repo_dir;
			else if (has_pkg_root && find_doc_file(pkg_root, rm_cands, 5, rpath, sizeof(rpath)) == 0)
				rm_base = pkg_root;
			if (repo_dir && find_doc_file(repo_dir, ag_cands, 3, apath, sizeof(apath)) == 0)
				ag_base = repo_dir;
			else if (has_pkg_root && find_doc_file(pkg_root, ag_cands, 3, apath, sizeof(apath)) == 0)
				ag_base = pkg_root;

			size_t rlen = 0;
			uint8_t *rb = rm_base ? read_file_bytes(rpath, 128u * 1024u, &rlen) : NULL;
			if (rb && rlen > 0) {
				md_ctx rctx = {rm_base, out_dir, slug};
				md_render_html(&readme_html, &rctx, (const char *)rb, rlen);
				free(rb);
			} else {
				free(rb);
				md_render_html(&readme_html, &mctx, desc, strlen(desc));
			}

			size_t alen = 0;
			uint8_t *ab = ag_base ? read_file_bytes(apath, 128u * 1024u, &alen) : NULL;
			if (ab && alen > 0) {
				md_ctx actx = {ag_base, out_dir, slug};
				md_render_html(&agents_html, &actx, (const char *)ab, alen);
				free(ab);
			} else {
				free(ab);
				sb_puts(&agents_html, "<div class=\"md-html\"><h3>Agent Integration Reference</h3><p>");
				sb_esc(&agents_html, desc);
				sb_puts(&agents_html, "</p><ul><li><strong>Package:</strong> <code>");
				sb_esc(&agents_html, name);
				sb_puts(&agents_html, "@");
				sb_esc(&agents_html, latest);
				sb_puts(&agents_html, "</code></li><li><strong>Install:</strong> <code>holywisp add ");
				sb_esc(&agents_html, name);
				sb_puts(&agents_html, "</code></li><li><strong>License:</strong> ");
				sb_esc(&agents_html, rm.license);
				sb_puts(&agents_html, "</li>");
				if (rm.main_entry[0]) {
					sb_puts(&agents_html, "<li><strong>Entry point:</strong> <code>");
					sb_esc(&agents_html, rm.main_entry);
					sb_puts(&agents_html, "</code>");
					if (rm.module_type[0]) {
						sb_puts(&agents_html, " (<code>");
						sb_esc(&agents_html, rm.module_type);
						sb_puts(&agents_html, "</code>)");
					}
					sb_puts(&agents_html, "</li>");
				}
				if (rm.sha256_hex[0]) {
					sb_puts(&agents_html, "<li><strong>Tarball SHA-256:</strong> <code>");
					sb_esc(&agents_html, rm.sha256_hex);
					sb_puts(&agents_html, "</code></li>");
				}
				sb_puts(&agents_html, "<li><strong>Packument:</strong> <a href=\"/");
				sb_esc(&agents_html, name);
				sb_puts(&agents_html, "\"><code>https://pm.eli.gift/");
				sb_esc(&agents_html, name);
				sb_puts(&agents_html, "</code></a></li>");
				if (rm.repository[0]) {
					sb_puts(&agents_html, "<li><strong>Repository:</strong> <a href=\"");
					sb_esc(&agents_html, rm.repository);
					sb_puts(&agents_html, "\" rel=\"noopener\">");
					sb_esc(&agents_html, rm.repository);
					sb_puts(&agents_html, "</a></li>");
				}
				sb_puts(&agents_html, "</ul></div>\n");
			}
		}

		/* Safe files & viewer pages with native copiable <pre><code>. */
		file_ent files[PM_MAX_FILES_PKG];
		size_t fcount = 0;
		if (repo_dir) scan_safe_files(repo_dir, "", files, &fcount, 0);
		if (fcount == 0 && has_pkg_root) scan_safe_files(pkg_root, "", files, &fcount, 1);
		sb file_list_html;
		sb_init(&file_list_html);
		for (size_t fi = 0; fi < fcount; fi++) {
			char flat[300];
			size_t o = 0;
			for (const char *c = files[fi].rel; *c && o + 3 < sizeof(flat); c++) {
				if (*c == '/') {
					flat[o++] = '_';
					flat[o++] = '_';
				} else
					flat[o++] = *c;
			}
			flat[o] = '\0';
			size_t flen = 0;
			uint8_t *fraw = read_file_bytes(files[fi].full, PM_MAX_FILE_BYTES, &flen);
			if (!fraw) continue;
			snprintf(pbuf, sizeof(pbuf), "%s/pkg/%s/raw/%s", out_dir, slug, flat);
			write_file_bytes(pbuf, fraw, flen);
			sb vh;
			sb_init(&vh);
			char ftitle[512], fcanon[512], fog[512];
			snprintf(ftitle, sizeof(ftitle), "%.240s - %.200s - pm.eli.gift", files[fi].rel, name);
			snprintf(fcanon, sizeof(fcanon), "%s/pkg/%s/files/%s.html", pub, slug, flat);
			snprintf(fog, sizeof(fog), "%s/assets/%s/poster.png?v=%s", pub, slug, poster_ver);
			const char *fav = fav_rel;
			const char *ptc = pkg_theme_color(name);
			sb_puts(&vh, "<!doctype html><html lang=\"en\"><head>\n");
			append_head(&vh, ftitle, files[fi].rel, fcanon, fog, fav, css_name, ptc, reviq_on);
			sb_puts(&vh, "</head><body>\n");
			append_side_rails(&vh);
			sb_puts(
			    &vh,
			    "<div class=\"page-wrap\"><header class=\"site-head\"><div class=\"head-row\"><h1><a href=\"/\">pm.eli.gift</a> / <a href=\"/pkg/");
			sb_esc(&vh, slug);
			sb_puts(&vh, "/\">");
			sb_esc(&vh, name);
			sb_puts(&vh, "</a> / ");
			sb_esc(&vh, files[fi].rel);
			sb_puts(&vh, "</h1><a href=\"/pkg/");
			sb_esc(&vh, slug);
			sb_puts(&vh, "/raw/");
			sb_esc(&vh, flat);
			sb_puts(&vh, "\">raw</a></div></header>\n");
			const char *dot = strrchr(files[fi].rel, '.');
			append_code_block(&vh, dot ? dot + 1 : "text", (const char *)fraw, flen);
			append_bottom_leader(&vh);
			sb_puts(&vh, "<footer class=\"site-foot\"><a href=\"/pkg/");
			sb_esc(&vh, slug);
			sb_puts(&vh, "/#files\">back to files</a></footer></div>\n<script src=\"/assets/");
			sb_esc(&vh, js_name);
			sb_puts(&vh, "\" defer></script></body></html>\n");
			snprintf(pbuf, sizeof(pbuf), "%s/pkg/%s/files/%s.html", out_dir, slug, flat);
			write_file_bytes(pbuf, vh.data, vh.len);
			sb_free(&vh);
			free(fraw);

			char fsz[32];
			fmt_bytes(files[fi].size, fsz, sizeof(fsz));
			sb_puts(&file_list_html, "<li><a href=\"/pkg/");
			sb_esc(&file_list_html, slug);
			sb_puts(&file_list_html, "/files/");
			sb_esc(&file_list_html, flat);
			sb_puts(&file_list_html, ".html\">");
			sb_esc(&file_list_html, files[fi].rel);
			sb_puts(&file_list_html, "</a><span>");
			sb_esc(&file_list_html, fsz);
			sb_puts(&file_list_html, " <a href=\"/pkg/");
			sb_esc(&file_list_html, slug);
			sb_puts(&file_list_html, "/raw/");
			sb_esc(&file_list_html, flat);
			sb_puts(&file_list_html, "\">raw</a></span></li>\n");

			if (strcasecmp(files[fi].rel, "README.md") == 0 || strcasecmp(files[fi].rel, "BENCHMARKS.md") == 0 ||
			    strcasecmp(files[fi].rel, "AGENTS.md") == 0) {
				sb_puts(&sitemap_xml, "  <url><loc>");
				sb_esc(&sitemap_xml, fcanon);
				sb_puts(&sitemap_xml, "</loc><lastmod>");
				sb_esc(&sitemap_xml, pkg_iso);
				sb_puts(&sitemap_xml, "</lastmod><changefreq>weekly</changefreq><priority>0.5</priority></url>\n");
			}
		}

		/* Assemble package page. */
		sb ph;
		sb_init(&ph);
		char ptitle[256], pdesc[1024], pcanon[512], pog[512];
		snprintf(ptitle, sizeof(ptitle), "%s %s - pm.eli.gift", name, latest);
		snprintf(pdesc, sizeof(pdesc), "%s v%s (%s) - %s Install with holywisp install %s.", name, latest, sz_str, desc,
		         name);
		snprintf(pcanon, sizeof(pcanon), "%s/pkg/%s/", pub, slug);
		snprintf(pog, sizeof(pog), "%s/assets/%s/poster.png?v=%s", pub, slug, poster_ver);
		const char *pfav = fav_rel;
		const char *ptc = pkg_theme_color(name);
		sb_puts(&ph, "<!doctype html><html lang=\"en\"><head>\n");
		append_head(&ph, ptitle, pdesc, pcanon, pog, pfav, css_name, ptc, reviq_on);
		sb_puts(&ph, "<meta name=\"author\" content=\"@e9x\">\n");
		if (rm.kw_count > 0) {
			sb_puts(&ph, "<meta name=\"keywords\" content=\"");
			for (size_t ki = 0; ki < rm.kw_count; ki++) {
				if (ki > 0) sb_puts(&ph, ", ");
				sb_esc(&ph, rm.keywords[ki]);
			}
			sb_puts(&ph, "\">\n");
		}
		sb_puts(
		    &ph,
		    "<script type=\"application/ld+json\">{\"@context\":\"https://schema.org\",\"@graph\":[{\"@type\":\"SoftwareSourceCode\",\"name\":\"");
		sb_json_esc(&ph, name);
		sb_puts(&ph, "\",\"version\":\"");
		sb_json_esc(&ph, latest);
		sb_puts(&ph, "\",\"description\":\"");
		sb_json_esc(&ph, desc);
		sb_puts(&ph, "\",\"url\":\"");
		sb_json_esc(&ph, pcanon);
		if (rm.repository[0]) {
			sb_puts(&ph, "\",\"codeRepository\":\"");
			sb_json_esc(&ph, rm.repository);
		}
		if (rm.homepage[0]) {
			sb_puts(&ph, "\",\"mainEntityOfPage\":\"");
			sb_json_esc(&ph, rm.homepage);
		}
		if (rm.license[0]) {
			sb_puts(&ph, "\",\"license\":\"");
			sb_json_esc(&ph, rm.license);
		}
		sb_puts(&ph, "\",\"contentSize\":\"");
		sb_json_esc(&ph, sz_str);
		if (rm.kw_count > 0) {
			sb_puts(&ph, "\",\"keywords\":[");
			for (size_t ki = 0; ki < rm.kw_count; ki++) {
				if (ki > 0) sb_putc(&ph, ',');
				sb_putc(&ph, '"');
				sb_json_esc(&ph, rm.keywords[ki]);
				sb_putc(&ph, '"');
			}
			sb_puts(&ph, "]");
		} else {
			sb_putc(&ph, '"');
		}
		if (rm.dep_count > 0) {
			sb_puts(&ph, ",\"softwareRequirements\":[");
			for (size_t di = 0; di < rm.dep_count; di++) {
				if (di > 0) sb_putc(&ph, ',');
				sb_putc(&ph, '"');
				sb_json_esc(&ph, rm.deps[di].name);
				sb_putc(&ph, '@');
				sb_json_esc(&ph, rm.deps[di].ver);
				sb_putc(&ph, '"');
			}
			sb_putc(&ph, ']');
		}
		sb_puts(&ph, ",\"dateModified\":\"");
		sb_json_esc(&ph, pkg_iso);
		sb_puts(&ph, "\",\"image\":\"");
		sb_json_esc(&ph, pog);
		sb_puts(
		    &ph,
		    "\",\"author\":{\"@type\":\"Person\",\"name\":\"@e9x\",\"url\":\"https://pm.eli.gift/e9x\"},"
		    "\"publisher\":{\"@type\":\"Organization\",\"name\":\"Fracital\"}},{\"@type\":\"BreadcrumbList\",\"itemListElement\":[{\"@type\":\"ListItem\",\"position\":1,\"name\":\"pm.eli.gift\",\"item\":\"https://pm.eli.gift/\"},{\"@type\":\"ListItem\",\"position\":2,\"name\":\"");
		sb_json_esc(&ph, name);
		sb_puts(&ph, "\",\"item\":\"");
		sb_json_esc(&ph, pcanon);
		sb_puts(&ph, "\"}]}]}</script>\n</head><body>\n");
		append_side_rails(&ph);
		sb_puts(&ph, "<div class=\"page-wrap\"><header class=\"site-head\"><div class=\"head-row\"><h1>");
		if (icon_rel[0]) {
			sb_puts(&ph, hw_pm_site_icon_has_white_bg(name) ? "<img class=\"pkg-icon-lg pkg-icon-mw\" src=\""
			                                                : "<img class=\"pkg-icon-lg\" src=\"");
			sb_esc(&ph, icon_rel);
			sb_puts(&ph, "\" alt=\"\">");
		}
		sb_puts(&ph, "<a href=\"/\">pm.eli.gift</a> / ");
		sb_esc(&ph, name);
		sb_puts(&ph, " <small>");
		sb_esc(&ph, latest);
		sb_puts(&ph, "</small></h1><span class=\"deploy-meta\">published <time datetime=\"");
		sb_esc(&ph, pkg_iso);
		sb_puts(&ph, "\" data-deployed=\"");
		sb_esc(&ph, pkg_iso);
		sb_puts(&ph, "\">just now</time></span></div><p>");
		sb_esc(&ph, desc);
		sb_puts(&ph, "</p><div class=\"links-row\"><a href=\"/");
		sb_esc(&ph, name);
		sb_puts(&ph, "\">packument (JSON)</a>");
		if (turl[0]) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, turl);
			sb_puts(&ph, "\">tarball (");
			sb_esc(&ph, sz_str);
			sb_puts(&ph, ")</a>");
		}
		if (rm.repository[0]) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, rm.repository);
			sb_puts(&ph, "\" rel=\"noopener\">repo</a>");
		}
		if (rm.homepage[0] && strcmp(rm.homepage, rm.repository) != 0) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, rm.homepage);
			sb_puts(&ph, "\" rel=\"noopener\">homepage</a>");
		}
		if (meta && meta->npm_url) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, meta->npm_url);
			sb_puts(&ph, "\" rel=\"noopener\">npm</a>");
		}
		sb_puts(&ph, " ");
		append_pkg_maintainer_chip(&ph, name, e9x_avatar_rel, icon_rel);
		sb_puts(&ph, "</div></header>\n");

		/* Rich Package Metadata Panel (always populated for every package). */
		{
			char fc_buf[32];
			snprintf(fc_buf, sizeof(fc_buf), "%zu", rm.file_count ? rm.file_count : fcount);
			sb_puts(&ph, "<section class=\"pkg-meta-grid\" aria-label=\"Package metadata\">\n");
			sb_puts(
			    &ph,
			    "<div class=\"pkg-meta-item\"><span class=\"pkg-meta-k\">Version</span><span class=\"pkg-meta-v\">");
			sb_esc(&ph, latest);
			if (nightly[0]) {
				sb_puts(&ph, " <small>(nightly: ");
				sb_esc(&ph, nightly);
				sb_puts(&ph, ")</small>");
			}
			sb_puts(&ph, "</span></div>\n");
			sb_puts(
			    &ph,
			    "<div class=\"pkg-meta-item\"><span class=\"pkg-meta-k\">License</span><span class=\"pkg-meta-v\">");
			sb_esc(&ph, rm.license);
			sb_puts(&ph, "</span></div>\n");
			sb_puts(
			    &ph,
			    "<div class=\"pkg-meta-item\"><span class=\"pkg-meta-k\">Unpacked Size</span><span class=\"pkg-meta-v\">");
			sb_esc(&ph, rm.unpacked_size ? unpacked_str : sz_str);
			sb_puts(&ph, " <small>(tarball ");
			sb_esc(&ph, sz_str);
			sb_puts(&ph, ")</small></span></div>\n");
			sb_puts(
			    &ph,
			    "<div class=\"pkg-meta-item\"><span class=\"pkg-meta-k\">Total Files</span><span class=\"pkg-meta-v\">");
			sb_esc(&ph, fc_buf);
			sb_puts(&ph, "</span></div>\n");
			if (rm.sha256_hex[0]) {
				sb_puts(&ph,
				        "<div class=\"pkg-meta-item pkg-meta-wide\"><span class=\"pkg-meta-k\">SHA-256 Integrity</span>"
				        "<span class=\"pkg-meta-v\"><code class=\"pkg-hash\">sha256:");
				sb_esc(&ph, rm.sha256_hex);
				sb_puts(&ph, "</code></span></div>\n");
			}
			if (rm.kw_count > 0) {
				sb_puts(&ph, "<div class=\"pkg-meta-item pkg-meta-wide\"><span class=\"pkg-meta-k\">Keywords</span>"
				             "<div class=\"pkg-tag-list\">");
				for (size_t ki = 0; ki < rm.kw_count; ki++) {
					sb_puts(&ph, "<span class=\"pkg-tag\">");
					sb_esc(&ph, rm.keywords[ki]);
					sb_puts(&ph, "</span>");
				}
				sb_puts(&ph, "</div></div>\n");
			}
			if (rm.dep_count > 0) {
				sb_puts(&ph, "<div class=\"pkg-meta-item pkg-meta-wide\"><span class=\"pkg-meta-k\">Dependencies (");
				char dc_buf[16];
				snprintf(dc_buf, sizeof(dc_buf), "%zu", rm.dep_count);
				sb_puts(&ph, dc_buf);
				sb_puts(&ph, ")</span><div class=\"pkg-tag-list\">");
				for (size_t di = 0; di < rm.dep_count; di++) {
					if (find_meta(rm.deps[di].name) != NULL) {
						char dslug[160];
						make_slug(rm.deps[di].name, dslug, sizeof(dslug));
						sb_puts(&ph, "<a class=\"pkg-dep\" href=\"/pkg/");
						sb_esc(&ph, dslug);
						sb_puts(&ph, "/\">");
						sb_esc(&ph, rm.deps[di].name);
						sb_puts(&ph, "@");
						sb_esc(&ph, rm.deps[di].ver);
						sb_puts(&ph, "</a>");
					} else {
						sb_puts(&ph, "<span class=\"pkg-dep\">");
						sb_esc(&ph, rm.deps[di].name);
						sb_puts(&ph, "@");
						sb_esc(&ph, rm.deps[di].ver);
						sb_puts(&ph, "</span>");
					}
				}
				sb_puts(&ph, "</div></div>\n");
			}
			sb_puts(&ph, "</section>\n");
		}

		char icmd[320];
		snprintf(
		    icmd, sizeof(icmd),
		    "curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh\nholywisp add %s",
		    name);
		append_code_block(&ph, "sh", icmd, strlen(icmd));

		/* Image Grid (Holt-style fullscreen lightbox opens on click). */
		{
			char gc_buf[64];
			snprintf(gc_buf, sizeof(gc_buf), "<div class=\"img-grid\" data-count=\"%zu\">\n", gcount);
			sb_puts(&ph, gc_buf);
		}
		for (size_t gi = 0; gi < gcount; gi++) {
			sb_puts(&ph, "<button type=\"button\" class=\"img-tile\" data-img-src=\"");
			sb_esc(&ph, gsrcs[gi]);
			sb_puts(&ph, "\" data-img-alt=\"");
			sb_esc(&ph, galts[gi]);
			sb_puts(&ph, "\"><img src=\"");
			sb_esc(&ph, gsrcs[gi]);
			sb_puts(&ph, "\" alt=\"");
			sb_esc(&ph, galts[gi]);
			sb_puts(&ph, "\"><span>");
			sb_esc(&ph, galts[gi]);
			sb_puts(&ph, "</span></button>\n");
		}
		sb_puts(&ph, "</div>\n");

		sb_puts(&ph, "<nav class=\"tabs\" data-tabs aria-label=\"Package sections\">"
		             "<a href=\"#readme\" data-tab=\"readme\" class=\"active\">README.md</a>"
		             "<a href=\"#agents\" data-tab=\"agents\">AGENTS.md</a>"
		             "<a href=\"#files\" data-tab=\"files\">Files</a>"
		             "<a href=\"#commits\" data-tab=\"commits\">Commits</a>"
		             "<a href=\"#benchmarks\" data-tab=\"benchmarks\">Benchmarks</a></nav>\n");
		sb_puts(&ph, "<section class=\"tab-panel\" id=\"readme\" data-tab-panel=\"readme\">");
		sb_puts(&ph, readme_html.data ? readme_html.data : "");
		sb_puts(&ph, "</section>\n<section class=\"tab-panel\" id=\"agents\" data-tab-panel=\"agents\">");
		sb_puts(&ph, agents_html.data ? agents_html.data : "");
		sb_puts(&ph, "</section>\n<section class=\"tab-panel\" id=\"files\" data-tab-panel=\"files\">");
		if (fcount > 0) {
			sb_puts(&ph, "<ul class=\"file-list\">\n");
			sb_puts(&ph, file_list_html.data ? file_list_html.data : "");
			sb_puts(&ph, "</ul>\n");
		} else {
			sb_puts(&ph, "<p>Source: registry tarball.</p>\n");
		}
		sb_puts(&ph, "</section>\n<section class=\"tab-panel\" id=\"commits\" data-tab-panel=\"commits\">");
		if (repo_dir)
			append_commits_table(&ph, repo_dir);
		else
			append_packument_releases_table(&ph, rewritten.data, rm.repository);
		sb_puts(&ph, "</section>\n<section class=\"tab-panel\" id=\"benchmarks\" data-tab-panel=\"benchmarks\">");
		load_repo_benchmarks_md(&mctx, has_pkg_root ? pkg_root : NULL, &ph);
		sb_puts(&ph, "</section>\n");
		append_bottom_leader(&ph);
		sb_puts(
		    &ph,
		    "<footer class=\"site-foot\"><span><a href=\"/\">all packages</a> | <a href=\"/agents.txt\">agents.txt</a> | <a href=\"/sitemap.xml\">sitemap.xml</a></span><span>built by holywisp (C11)</span></footer></div>\n<script src=\"/assets/");
		sb_esc(&ph, js_name);
		sb_puts(&ph, "\" defer></script></body></html>\n");

		snprintf(pbuf, sizeof(pbuf), "%s/pkg/%s/index.html", out_dir, slug);
		write_file_bytes(pbuf, ph.data, ph.len);
		sb_free(&ph);
		sb_free(&readme_html);
		sb_free(&agents_html);
		sb_free(&file_list_html);
		sb_free(&rewritten);
		if (tmp_root[0]) {
			char cmd_clean[PATH_MAX + 32];
			snprintf(cmd_clean, sizeof(cmd_clean), "rm -rf '%s'", tmp_root);
			int crc = system(cmd_clean);
			(void)crc;
		}

		/* Landing row + enriched catalog + sitemap + agents.txt. */
		if (built_count > 0) sb_putc(&cat_out, ',');
		char sz_num[32], usz_num[32], fc_num[32];
		snprintf(sz_num, sizeof(sz_num), "%zu", tsize);
		snprintf(usz_num, sizeof(usz_num), "%zu", rm.unpacked_size);
		snprintf(fc_num, sizeof(fc_num), "%zu", rm.file_count ? rm.file_count : fcount);
		sb_puts(&cat_out, "{\"name\":\"");
		sb_json_esc(&cat_out, name);
		sb_puts(&cat_out, "\",\"latest\":\"");
		sb_json_esc(&cat_out, latest);
		if (nightly[0]) {
			sb_puts(&cat_out, "\",\"nightly\":\"");
			sb_json_esc(&cat_out, nightly);
		}
		sb_puts(&cat_out, "\",\"description\":\"");
		sb_json_esc(&cat_out, desc);
		sb_puts(&cat_out, "\",\"license\":\"");
		sb_json_esc(&cat_out, rm.license);
		sb_puts(&cat_out, "\",\"maintainer\":\"@e9x\",\"visibility\":\"public\",\"size\":");
		sb_puts(&cat_out, sz_num);
		sb_puts(&cat_out, ",\"unpackedSize\":");
		sb_puts(&cat_out, usz_num);
		sb_puts(&cat_out, ",\"fileCount\":");
		sb_puts(&cat_out, fc_num);
		if (rm.sha256_hex[0]) {
			sb_puts(&cat_out, ",\"sha256\":\"");
			sb_json_esc(&cat_out, rm.sha256_hex);
			sb_putc(&cat_out, '"');
		}
		if (rm.repository[0]) {
			sb_puts(&cat_out, ",\"repository\":\"");
			sb_json_esc(&cat_out, rm.repository);
			sb_putc(&cat_out, '"');
		}
		if (rm.homepage[0]) {
			sb_puts(&cat_out, ",\"homepage\":\"");
			sb_json_esc(&cat_out, rm.homepage);
			sb_putc(&cat_out, '"');
		}
		sb_puts(&cat_out, ",\"updated\":\"");
		sb_json_esc(&cat_out, pkg_iso);
		sb_puts(&cat_out, "\",\"publishedAt\":\"");
		sb_json_esc(&cat_out, pkg_iso);
		sb_puts(&cat_out, "\"}");

		sb_puts(&index_rows, "<tr data-pkg=\"");
		sb_esc(&index_rows, name);
		sb_puts(&index_rows, "\"><td>");
		if (icon_rel[0]) {
			sb_puts(&index_rows, hw_pm_site_icon_has_white_bg(name) ? "<img class=\"pkg-icon pkg-icon-mw\" src=\""
			                                                        : "<img class=\"pkg-icon\" src=\"");
			sb_esc(&index_rows, icon_rel);
			sb_puts(&index_rows, "\" alt=\"\">");
		}
		sb_puts(&index_rows, "<a href=\"/pkg/");
		sb_esc(&index_rows, slug);
		sb_puts(&index_rows, "/\">");
		sb_esc(&index_rows, pkg_list_label(name));
		sb_puts(&index_rows, "</a></td><td data-pkg-ver>");
		sb_esc(&index_rows, latest);
		sb_puts(&index_rows, "</td><td>");
		const char *site_url = (meta && meta->site_url && meta->site_url[0]) ? meta->site_url : NULL;
		if (site_url && (strncmp(site_url, "https://", 8) == 0 || strncmp(site_url, "http://", 7) == 0)) {
			const char *label = strstr(site_url, "://");
			label = label ? label + 3 : site_url;
			size_t llen = strlen(label);
			while (llen > 0 && label[llen - 1] == '/') llen--;
			char label_buf[256];
			if (llen >= sizeof(label_buf)) llen = sizeof(label_buf) - 1;
			memcpy(label_buf, label, llen);
			label_buf[llen] = '\0';
			sb_puts(&index_rows, "<a href=\"");
			sb_esc(&index_rows, site_url);
			sb_puts(&index_rows, "\" rel=\"noopener noreferrer\">");
			sb_esc(&index_rows, label_buf);
			sb_puts(&index_rows, "</a>");
		}
		sb_puts(&index_rows, "</td><td>");
		append_pkg_maintainer_chip(&index_rows, name, e9x_avatar_rel, icon_rel);
		sb_puts(&index_rows, "</td><td data-pkg-size>");
		sb_esc(&index_rows, sz_str);
		sb_puts(&index_rows, "</td><td data-pkg-deployed><time datetime=\"");
		sb_esc(&index_rows, pkg_iso);
		sb_puts(&index_rows, "\" data-deployed=\"");
		sb_esc(&index_rows, pkg_iso);
		sb_puts(&index_rows, "\">just now</time></td><td>");
		sb_esc(&index_rows, desc);
		sb_puts(&index_rows, "</td></tr>\n");

		/* Maintained package card for /e9x profile grid. */
		sb_puts(&e9x_cards, "<a class=\"e9x-pkg-card\" href=\"/pkg/");
		sb_esc(&e9x_cards, slug);
		sb_puts(&e9x_cards, "/\" data-pkg=\"");
		sb_esc(&e9x_cards, name);
		sb_puts(&e9x_cards, "\"><div class=\"e9x-pkg-top\"><span class=\"e9x-pkg-title\">");
		if (icon_rel[0]) {
			sb_puts(&e9x_cards, hw_pm_site_icon_has_white_bg(name) ? "<img class=\"e9x-pkg-icon pkg-icon-mw\" src=\""
			                                                       : "<img class=\"e9x-pkg-icon\" src=\"");
			sb_esc(&e9x_cards, icon_rel);
			sb_puts(&e9x_cards, "\" alt=\"\">");
		}
		sb_puts(&e9x_cards, "<span>");
		sb_esc(&e9x_cards, pkg_list_label(name));
		sb_puts(&e9x_cards, "</span></span><span class=\"e9x-pkg-ver\" data-pkg-ver>");
		sb_esc(&e9x_cards, latest);
		sb_puts(&e9x_cards, "</span></div><p class=\"e9x-pkg-desc\">");
		sb_esc(&e9x_cards, desc);
		sb_puts(&e9x_cards, "</p><div class=\"e9x-pkg-meta\"><span data-pkg-size>");
		sb_esc(&e9x_cards, sz_str);
		sb_puts(&e9x_cards, "</span><span data-pkg-deployed><time datetime=\"");
		sb_esc(&e9x_cards, pkg_iso);
		sb_puts(&e9x_cards, "\" data-deployed=\"");
		sb_esc(&e9x_cards, pkg_iso);
		sb_puts(&e9x_cards, "\">just now</time></span></div></a>\n");

		sb_puts(&sitemap_xml, "  <url><loc>https://pm.eli.gift/pkg/");
		sb_esc(&sitemap_xml, slug);
		sb_puts(&sitemap_xml, "/</loc><lastmod>");
		sb_esc(&sitemap_xml, pkg_iso);
		sb_puts(&sitemap_xml, "</lastmod><changefreq>daily</changefreq><priority>0.9</priority>"
		                      "<image:image><image:loc>");
		sb_esc(&sitemap_xml, pog);
		sb_puts(&sitemap_xml, "</image:loc><image:title>");
		sb_esc(&sitemap_xml, name);
		sb_puts(&sitemap_xml, "</image:title></image:image></url>\n");
		sb_puts(&agents_txt, "- ");
		sb_puts(&agents_txt, name);
		sb_puts(&agents_txt, "@");
		sb_puts(&agents_txt, latest);
		sb_puts(&agents_txt, ": https://pm.eli.gift/pkg/");
		sb_puts(&agents_txt, slug);
		sb_puts(&agents_txt, "/\n");
		sb_puts(&llms_txt, "- [");
		sb_puts(&llms_txt, name);
		sb_puts(&llms_txt, "](https://pm.eli.gift/pkg/");
		sb_puts(&llms_txt, slug);
		sb_puts(&llms_txt, "/) (`");
		sb_puts(&llms_txt, latest);
		sb_puts(&llms_txt, "`): ");
		sb_puts(&llms_txt, desc);
		if (meta && meta->repo_url && meta->repo_url[0]) {
			sb_puts(&llms_txt, " (");
			sb_puts(&llms_txt, meta->repo_url);
			sb_puts(&llms_txt, ")");
		}
		sb_puts(&llms_txt, "\n");
		if (built_count > 0) sb_putc(&ld_items, ',');
		char pos_num[32];
		snprintf(pos_num, sizeof(pos_num), "%zu", built_count + 1);
		sb_puts(&ld_items, "{\"@type\":\"ListItem\",\"position\":");
		sb_puts(&ld_items, pos_num);
		sb_puts(&ld_items, ",\"name\":\"");
		sb_json_esc(&ld_items, name);
		sb_puts(&ld_items, "\",\"url\":\"");
		sb_json_esc(&ld_items, pcanon);
		sb_puts(&ld_items, "\"}");
		built_count++;
	}
	free(pkgs);
	free(cat_raw);
	fprintf(stderr, "[pm-build] built %zu package pages in %.1fs\n", built_count, pm_now_sec() - t_build_start);
	fflush(stderr);
	sb_puts(&cat_out, "]}\n");
	snprintf(pbuf, sizeof(pbuf), "%s/-/v1/catalog", out_dir);
	write_file_bytes(pbuf, cat_out.data, cat_out.len);
	sb_free(&cat_out);

	/* Landing index.html. */
	const char *home_title = "pm.eli.gift - holyWisp Package Registry & Project Index";
	const char *home_desc =
	    "Fast C11 npm package registry and project index for holyWisp, STomp, Estrogen, KrunkNative, Tor-JS, and MercuryWorkshop transports.";
	sb idx;
	sb_init(&idx);
	sb_puts(&idx, "<!doctype html><html lang=\"en\"><head>\n");
	append_head(&idx, home_title, home_desc, "https://pm.eli.gift/", home_og, "/assets/favicon.png", css_name,
	            "#0b57d0", reviq_on);
	char cnt_num[32];
	snprintf(cnt_num, sizeof(cnt_num), "%zu", built_count);
	sb_puts(
	    &idx,
	    "<script type=\"application/ld+json\">{\"@context\":\"https://schema.org\",\"@graph\":[{\"@type\":\"WebSite\",\"name\":\"pm.eli.gift\",\"url\":\"https://pm.eli.gift/\",\"description\":\"");
	sb_json_esc(&idx, home_desc);
	sb_puts(
	    &idx,
	    "\",\"publisher\":{\"@type\":\"Organization\",\"name\":\"Fracital\"}},{\"@type\":\"ItemList\",\"name\":\"holyWisp Packages\",\"numberOfItems\":");
	sb_puts(&idx, cnt_num);
	sb_puts(&idx, ",\"itemListElement\":[");
	sb_puts(&idx, ld_items.data ? ld_items.data : "");
	sb_puts(&idx, "]}]}</script>\n</head><body>\n");
	append_side_rails(&idx);
	sb_puts(
	    &idx,
	    "<div class=\"page-wrap\"><header class=\"site-head\"><div class=\"head-row\"><h1>pm.eli.gift</h1><span class=\"deploy-meta\">deployed <time datetime=\"");
	sb_esc(&idx, deployed_iso);
	sb_puts(&idx, "\" data-deployed=\"");
	sb_esc(&idx, deployed_iso);
	sb_puts(
	    &idx,
	    "\">just now</time></span></div><div class=\"sub-row\"><span>holyWisp package registry and project index.</span><span class=\"sub-links\">");
	append_author_chip(&idx, e9x_avatar_rel);
	sb_puts(&idx, "<a href=\"https://github.com/Fracital\" rel=\"noopener\">GitHub</a></span></div></header>\n");
	const char *root_cmd =
	    "curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh\nholywisp install";
	append_code_block(&idx, "sh", root_cmd, strlen(root_cmd));
	sb_puts(
	    &idx,
	    "<table><tr><th>Package</th><th>Latest</th><th>Website</th><th>Maintainer</th><th>Size</th><th>Deployed</th><th>Summary</th></tr>\n");
	sb_puts(&idx, index_rows.data ? index_rows.data : "");
	sb_puts(&idx, "</table>\n");
	append_bottom_leader(&idx);
	sb_puts(
	    &idx,
	    "<footer class=\"site-foot\"><span><a href=\"/e9x\">@e9x</a> | <a href=\"/-/v1/catalog\">catalog (JSON)</a> | <a href=\"/agents.txt\">agents.txt</a> | <a href=\"/robots.txt\">robots.txt</a> | <a href=\"/sitemap.xml\">sitemap.xml</a></span><span>built by holywisp (C11)</span></footer></div>\n<script src=\"/assets/");
	sb_esc(&idx, js_name);
	sb_puts(&idx, "\" defer></script></body></html>\n");
	snprintf(pbuf, sizeof(pbuf), "%s/index.html", out_dir);
	write_file_bytes(pbuf, idx.data, idx.len);
	sb_free(&idx);

	/* Author profile page (/e9x/index.html) and legacy redirects (/@e9x, /u/e9x). */
	write_author_profile_pages(out_dir, pub, css_name, js_name, e9x_avatar_rel, e9x_banner_rel, e9x_dance_rel,
	                           e9x_wasm_rel, e9x_poster_ver, e9x_cards.data ? e9x_cards.data : "", built_count,
	                           reviq_on);

	/* UltraBlue canonical redirect stubs and Cloudflare Pages _redirects HTTP 301 rules. */
	static const char ub_redir_html[] =
	    "<!doctype html><html lang=\"en\"><head>\n"
	    "<meta charset=\"utf-8\">\n"
	    "<meta http-equiv=\"refresh\" content=\"0; url=/pkg/ultrablue\">\n"
	    "<link rel=\"canonical\" href=\"https://pm.eli.gift/pkg/ultrablue\">\n"
	    "<title>Redirecting to ultrablue - pm.eli.gift</title>\n"
	    "</head><body><p>Redirecting to <a href=\"/pkg/ultrablue\">https://pm.eli.gift/pkg/ultrablue</a>...</p></body></html>\n";
	static const char *const ub_stubs[] = {
	    "ultraviolet/index.html",
	    "pkg/@titaniumnetwork-dev/ultraviolet/index.html",
	    "pkg/@sysce/ultraviolet/index.html",
	    "pkg/sysce-ultraviolet/index.html",
	};
	for (size_t i = 0; i < sizeof(ub_stubs) / sizeof(ub_stubs[0]); i++) {
		snprintf(pbuf, sizeof(pbuf), "%s/%s", out_dir, ub_stubs[i]);
		write_file_bytes(pbuf, ub_redir_html, sizeof(ub_redir_html) - 1);
	}
	static const char cf_redirects[] =
	    "/ultraviolet /pkg/ultrablue 301\n"
	    "/ultraviolet/ /pkg/ultrablue 301\n"
	    "/pkg/@titaniumnetwork-dev/ultraviolet /pkg/ultrablue 301\n"
	    "/pkg/@titaniumnetwork-dev/ultraviolet/ /pkg/ultrablue 301\n"
	    "/pkg/@sysce/ultraviolet /pkg/ultrablue 301\n"
	    "/pkg/@sysce/ultraviolet/ /pkg/ultrablue 301\n"
	    "/pkg/sysce-ultraviolet /pkg/ultrablue 301\n"
	    "/pkg/sysce-ultraviolet/ /pkg/ultrablue 301\n";
	snprintf(pbuf, sizeof(pbuf), "%s/_redirects", out_dir);
	write_file_bytes(pbuf, cf_redirects, sizeof(cf_redirects) - 1);

	sb_puts(&sitemap_xml, "</urlset>\n");
	snprintf(pbuf, sizeof(pbuf), "%s/sitemap.xml", out_dir);
	write_file_bytes(pbuf, sitemap_xml.data, sitemap_xml.len);
	snprintf(pbuf, sizeof(pbuf), "%s/agents.txt", out_dir);
	write_file_bytes(pbuf, agents_txt.data, agents_txt.len);
	snprintf(pbuf, sizeof(pbuf), "%s/llms.txt", out_dir);
	write_file_bytes(pbuf, llms_txt.data, llms_txt.len);
	const char *robots = "User-agent: *\nAllow: /\nDisallow: /assets/rt/\nSitemap: https://pm.eli.gift/sitemap.xml\n";
	snprintf(pbuf, sizeof(pbuf), "%s/robots.txt", out_dir);
	write_file_bytes(pbuf, robots, strlen(robots));
	const char *adstxt = "# Add RevIQ seller lines for pm.eli.gift once approved.\n";
	snprintf(pbuf, sizeof(pbuf), "%s/ads.txt", out_dir);
	write_file_bytes(pbuf, adstxt, strlen(adstxt));
	sb h404;
	sb_init(&h404);
	sb_puts(
	    &h404,
	    "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><meta name=\"robots\" content=\"noindex\"><title>404 - pm.eli.gift</title><link rel=\"stylesheet\" href=\"/assets/");
	sb_esc(&h404, css_name);
	sb_puts(
	    &h404,
	    "\"></head><body><div class=\"page-wrap\"><h1>404 Not Found</h1><p><a href=\"/\">back to pm.eli.gift</a></p></div></body></html>\n");
	snprintf(pbuf, sizeof(pbuf), "%s/404.html", out_dir);
	write_file_bytes(pbuf, h404.data, h404.len);
	sb_free(&h404);
	snprintf(pbuf, sizeof(pbuf), "%s/_headers", out_dir);
	write_file_bytes(pbuf, headers_txt.data, headers_txt.len);

	sb_free(&headers_txt);
	sb_free(&index_rows);
	sb_free(&e9x_cards);
	sb_free(&agents_txt);
	sb_free(&llms_txt);
	sb_free(&sitemap_xml);
	sb_free(&ld_items);

	printf("holywisp pm-build: built %zu package pages natively in C11 -> %s\n", built_count, out_dir);
	return 0;
}

/* ---- Native C11 pm-site verifier (replaces tools/pm-site/test.mjs) ---- */
static int pm_verify_is_forbidden(const char *rel) {
	static const char *const bad_names[] = {".env", "acl.conf", "audit.jsonl", ".git", "node_modules"};
	const char *p = rel;
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t slen = slash ? (size_t)(slash - p) : strlen(p);
		for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
			if (strlen(bad_names[i]) == slen && strncmp(p, bad_names[i], slen) == 0) return 1;
		}
		if (!slash) break;
		p = slash + 1;
	}
	size_t len = strlen(rel);
	if (len > 4 && (strcasecmp(rel + len - 4, ".pem") == 0 || strcasecmp(rel + len - 4, ".key") == 0)) return 1;
	return 0;
}

static int pm_verify_walk(const char *root, const char *rel, size_t *total_files, size_t *max_bytes) {
	char dir[PATH_MAX];
	if (rel[0])
		snprintf(dir, sizeof(dir), "%s/%s", root, rel);
	else
		snprintf(dir, sizeof(dir), "%s", root);
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
		char nrel[512];
		int rn = rel[0] ? snprintf(nrel, sizeof(nrel), "%s/%s", rel, n) : snprintf(nrel, sizeof(nrel), "%s", n);
		if (rn <= 0 || (size_t)rn >= sizeof(nrel)) continue;
		if (pm_verify_is_forbidden(nrel)) {
			fprintf(stderr, "FAIL pm-verify: forbidden file leaked: %s\n", nrel);
			rc = -1;
			break;
		}
		char full[PATH_MAX];
		snprintf(full, sizeof(full), "%s/%s", root, nrel);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (pm_verify_walk(root, nrel, total_files, max_bytes) != 0) {
				rc = -1;
				break;
			}
		} else if (S_ISREG(st.st_mode)) {
			(*total_files)++;
			size_t sz = (size_t)st.st_size;
			if (sz > *max_bytes) *max_bytes = sz;
			if (sz > 20u * 1024u * 1024u) {
				fprintf(stderr, "FAIL pm-verify: file exceeds 20 MiB: %s (%zu bytes)\n", nrel, sz);
				rc = -1;
				break;
			}
		}
	}
	closedir(d);
	return rc;
}

static int pm_check_png_sig(const char *path) {
	static const uint8_t PNG_SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	size_t len = 0;
	uint8_t *b = read_file_bytes(path, 16u * 1024u * 1024u, &len);
	int ok = (b && len >= 8 && memcmp(b, PNG_SIG, 8) == 0);
	free(b);
	return ok ? 0 : -1;
}

int hw_hnpm_pm_verify_cli(int argc, char **argv) {
	const char *out_dir = (argc >= 2 && argv[1][0] != '-') ? argv[1] : PM_DEFAULT_OUT;
	size_t total_files = 0, max_bytes = 0;
	if (pm_verify_walk(out_dir, "", &total_files, &max_bytes) != 0) return 1;
	if (total_files > 18000u) {
		fprintf(stderr, "FAIL pm-verify: too many files: %zu\n", total_files);
		return 1;
	}

	char pbuf[PATH_MAX];
	static const char *const req_root[] = {"index.html",   "404.html",       "agents.txt",      "llms.txt",
	                                       "robots.txt",   "sitemap.xml",    "ads.txt",         "_headers",
	                                       "-/v1/catalog", "e9x/index.html", "@e9x/index.html", "u/e9x/index.html"};
	for (size_t i = 0; i < sizeof(req_root) / sizeof(req_root[0]); i++) {
		snprintf(pbuf, sizeof(pbuf), "%s/%s", out_dir, req_root[i]);
		if (access(pbuf, R_OK) != 0) {
			fprintf(stderr, "FAIL pm-verify: missing %s\n", req_root[i]);
			return 1;
		}
	}

	snprintf(pbuf, sizeof(pbuf), "%s/index.html", out_dir);
	size_t ilen = 0;
	uint8_t *idx = read_file_bytes(pbuf, 4u * 1024u * 1024u, &ilen);
	if (!idx) {
		fprintf(stderr, "FAIL pm-verify: cannot read index.html\n");
		return 1;
	}
	static const char *const req_idx[] = {"G-CK53145SLH",        "twitter:card",
	                                      "summary_large_image", "twitter:description",
	                                      "theme-color",         "application/ld+json",
	                                      "og:image:alt",        "data-deployed=",
	                                      "data-pm-rail",        "<link rel=\"icon",
	                                      "href=\"/e9x\"",       "https://github.com/Fracital",
	                                      "<th>Website</th>",    "https://stomp.fracit.al",
	                                      "https://estro.help",  "https://vibeos.fracit.al",
	                                      "https://krunk.io"};
	for (size_t i = 0; i < sizeof(req_idx) / sizeof(req_idx[0]); i++) {
		if (!strstr((const char *)idx, req_idx[i])) {
			fprintf(stderr, "FAIL pm-verify: index.html missing '%s'\n", req_idx[i]);
			free(idx);
			return 1;
		}
	}
	free(idx);

	snprintf(pbuf, sizeof(pbuf), "%s/sitemap.xml", out_dir);
	size_t smlen = 0;
	uint8_t *sm = read_file_bytes(pbuf, 4u * 1024u * 1024u, &smlen);
	if (!sm || !strstr((const char *)sm, "<lastmod>") || !strstr((const char *)sm, "xmlns:image") ||
	    !strstr((const char *)sm, "https://pm.eli.gift/e9x")) {
		fprintf(stderr, "FAIL pm-verify: sitemap.xml missing <lastmod>, xmlns:image, or https://pm.eli.gift/e9x\n");
		free(sm);
		return 1;
	}
	free(sm);

	snprintf(pbuf, sizeof(pbuf), "%s/assets/poster.png", out_dir);
	if (pm_check_png_sig(pbuf) != 0) {
		fprintf(stderr, "FAIL pm-verify: invalid PNG signature on assets/poster.png\n");
		return 1;
	}

	/* Verify /e9x profile page & privacy/self-hosting invariants. */
	snprintf(pbuf, sizeof(pbuf), "%s/e9x/index.html", out_dir);
	size_t elen = 0;
	uint8_t *ehtml = read_file_bytes(pbuf, 4u * 1024u * 1024u, &elen);
	if (!ehtml) {
		fprintf(stderr, "FAIL pm-verify: cannot read e9x/index.html\n");
		return 1;
	}
	static const char *const req_e9x[] = {"@e9x",
	                                      "https://pm.eli.gift/e9x",
	                                      "@darcyfrvr",
	                                      "she/her",
	                                      "WASM",
	                                      "data-snowflake=\"431190024596226050\"",
	                                      "2018-04-04",
	                                      "https://github.com/e9x",
	                                      "https://holyunb.locker",
	                                      "https://wisp.baby",
	                                      "https://holywisp.fracit.al",
	                                      "https://fracit.al",
	                                      "https://stomp.fracit.al",
	                                      "https://estro.help",
	                                      "https://vibeos.fracit.al",
	                                      "https://krunk.io",
	                                      "https://roblox.int.eli.gift",
	                                      "https://pm.eli.gift",
	                                      "e9x-pkg-card",
	                                      "twitter:card",
	                                      "og:image"};
	for (size_t i = 0; i < sizeof(req_e9x) / sizeof(req_e9x[0]); i++) {
		if (!strstr((const char *)ehtml, req_e9x[i])) {
			fprintf(stderr, "FAIL pm-verify: e9x/index.html missing '%s'\n", req_e9x[i]);
			free(ehtml);
			return 1;
		}
	}
	static const char *const bad_e9x[] = {"cdn.discordapp.com", "1568402496848666636", "/home/dev", "GitHub @e9x"};
	for (size_t i = 0; i < sizeof(bad_e9x) / sizeof(bad_e9x[0]); i++) {
		if (strstr((const char *)ehtml, bad_e9x[i])) {
			fprintf(stderr, "FAIL pm-verify: e9x/index.html leaked forbidden token '%s'\n", bad_e9x[i]);
			free(ehtml);
			return 1;
		}
	}
	free(ehtml);

	/* Verify legacy /@e9x and /u/e9x redirect stubs. */
	static const char *const legacy_e9x[] = {"@e9x/index.html", "u/e9x/index.html"};
	for (size_t i = 0; i < sizeof(legacy_e9x) / sizeof(legacy_e9x[0]); i++) {
		snprintf(pbuf, sizeof(pbuf), "%s/%s", out_dir, legacy_e9x[i]);
		size_t rlen = 0;
		uint8_t *rhtml = read_file_bytes(pbuf, 64u * 1024u, &rlen);
		if (!rhtml || !strstr((const char *)rhtml, "url=/e9x") ||
		    !strstr((const char *)rhtml, "https://pm.eli.gift/e9x")) {
			fprintf(stderr, "FAIL pm-verify: %s missing canonical redirect to /e9x\n", legacy_e9x[i]);
			free(rhtml);
			return 1;
		}
		free(rhtml);
	}
	snprintf(pbuf, sizeof(pbuf), "%s/assets/e9x/poster.png", out_dir);
	if (pm_check_png_sig(pbuf) != 0) {
		fprintf(stderr, "FAIL pm-verify: invalid PNG signature on assets/e9x/poster.png\n");
		return 1;
	}

	snprintf(pbuf, sizeof(pbuf), "%s/pkg", out_dir);
	DIR *pd = opendir(pbuf);
	if (!pd) {
		fprintf(stderr, "FAIL pm-verify: missing pkg/ dir\n");
		return 1;
	}
	size_t pkg_count = 0;
	struct dirent *ent;
	while ((ent = readdir(pd)) != NULL) {
		const char *slug = ent->d_name;
		if (strcmp(slug, ".") == 0 || strcmp(slug, "..") == 0) continue;
		if (strcmp(slug, "sysce-ultraviolet") == 0) continue; // redirect stub to /pkg/ultrablue
		char hp[PATH_MAX];
		snprintf(hp, sizeof(hp), "%s/pkg/%s/index.html", out_dir, slug);
		size_t hlen = 0;
		uint8_t *html = read_file_bytes(hp, 4u * 1024u * 1024u, &hlen);
		if (!html) continue;
		static const char *const req_pkg[] = {"data-tab-panel=\"readme\"",
		                                      "data-tab-panel=\"agents\"",
		                                      "data-tab-panel=\"files\"",
		                                      "data-tab-panel=\"commits\"",
		                                      "data-tab-panel=\"benchmarks\"",
		                                      "pkg-meta-grid",
		                                      "SoftwareSourceCode",
		                                      "sha256:",
		                                      "<link rel=\"icon",
		                                      "img-grid",
		                                      "data-copy",
		                                      "<pre><code"};
		for (size_t i = 0; i < sizeof(req_pkg) / sizeof(req_pkg[0]); i++) {
			if (!strstr((const char *)html, req_pkg[i])) {
				fprintf(stderr, "FAIL pm-verify: %s missing '%s'\n", slug, req_pkg[i]);
				free(html);
				closedir(pd);
				return 1;
			}
		}
		if (strncmp(slug, "mercuryworkshop-", 16) == 0) {
			if (!strstr((const char *)html, "https://github.com/MercuryWorkshop")) {
				fprintf(stderr, "FAIL pm-verify: %s missing 'https://github.com/MercuryWorkshop'\n", slug);
				free(html);
				closedir(pd);
				return 1;
			}
		} else if (!strstr((const char *)html, "href=\"/e9x\"")) {
			fprintf(stderr, "FAIL pm-verify: %s missing 'href=\"/e9x\"'\n", slug);
			free(html);
			closedir(pd);
			return 1;
		}
		free(html);
		char pp[PATH_MAX];
		snprintf(pp, sizeof(pp), "%s/assets/%s/poster.png", out_dir, slug);
		if (pm_check_png_sig(pp) != 0) {
			fprintf(stderr, "FAIL pm-verify: invalid PNG signature on assets/%s/poster.png\n", slug);
			closedir(pd);
			return 1;
		}
		pkg_count++;
	}
	closedir(pd);
	if (pkg_count < 9) {
		fprintf(stderr, "FAIL pm-verify: expected >=9 package pages, got %zu\n", pkg_count);
		return 1;
	}
	printf("PASS pm-site verification (C11): %zu package pages, %zu files, max=%zu bytes\n", pkg_count, total_files,
	       max_bytes);
	return 0;
}

int hw_hnpm_pm_deploy_cli(int argc, char **argv) {
	int dry_run = 0;
	char default_out[128];
	snprintf(default_out, sizeof(default_out), "/tmp/pm-pages-dist-%ld", (long)getpid());
	const char *out_dir = default_out;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dry-run") == 0)
			dry_run = 1;
		else if (argv[i][0] != '-')
			out_dir = argv[i];
	}
	char *b_argv[2] = {(char *)"pm-build", (char *)out_dir};
	if (hw_hnpm_pm_build_cli(2, b_argv) != 0) return 1;
	char *v_argv[2] = {(char *)"pm-verify", (char *)out_dir};
	if (hw_hnpm_pm_verify_cli(2, v_argv) != 0) return 1;
	int rc = hw_hnpm_cf_pages_deploy(out_dir, "pm-eli-gift", "pm.eli.gift", "b8f73a75c87e179944b503ca5450860c", "main",
	                                 dry_run);
	/* No separate pm-deploy ping: cf_pages sends the one per-deploy event (deduped, never for a no-op). */
	char cmd_rm[PATH_MAX + 32];
	snprintf(cmd_rm, sizeof(cmd_rm), "rm -rf '%s'", out_dir);
	int rm_rc = system(cmd_rm);
	(void)rm_rc;
	return rc;
}

int hw_hnpm_pm_publish_static(const char *name, const char *ver, const char *tag, int is_public, const uint8_t *tgz,
                              size_t tgz_len, const char *sri, const char *sha1_hex, int dry_run) {
	if (!name || !name[0] || !ver || !ver[0] || !tgz || tgz_len == 0 || !sri || !sri[0]) return 1;
	memset(&g_overlay, 0, sizeof(g_overlay));
	if (pm_sri_sha512_to_hex(sri, g_overlay.sha512_hex) != 0) return 1;
	g_overlay.active = 1;
	g_overlay.name = name;
	g_overlay.ver = ver;
	g_overlay.tag = (tag && tag[0]) ? tag : "latest";
	g_overlay.is_public = is_public;
	g_overlay.tgz = tgz;
	g_overlay.tgz_len = tgz_len;
	g_overlay.sri = sri;
	g_overlay.sha1_hex = sha1_hex;
	char out_dir[128];
	snprintf(out_dir, sizeof(out_dir), "/tmp/pm-pages-dist-%ld", (long)getpid());
	char *b_argv[2] = {(char *)"pm-build", out_dir};
	int rc = hw_hnpm_pm_build_cli(2, b_argv);
	if (rc == 0) {
		char *v_argv[2] = {(char *)"pm-verify", out_dir};
		rc = hw_hnpm_pm_verify_cli(2, v_argv);
	}
	if (rc == 0) {
		rc = hw_hnpm_cf_pages_deploy(out_dir, "pm-eli-gift", "pm.eli.gift", "b8f73a75c87e179944b503ca5450860c", "main",
		                             dry_run);
	}
	memset(&g_overlay, 0, sizeof(g_overlay));
	char cmd_rm[PATH_MAX + 32];
	snprintf(cmd_rm, sizeof(cmd_rm), "rm -rf '%s'", out_dir);
	int rm_rc = system(cmd_rm);
	(void)rm_rc;
	return rc;
}
