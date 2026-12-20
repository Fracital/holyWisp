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

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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

#define PM_DEFAULT_ORIGIN "https://pm.int.eli.gift"
#define PM_DEFAULT_PUBLIC "https://pm.eli.gift"
#define PM_DEFAULT_GA4    "G-CK53145SLH"
#define PM_DEFAULT_OUT    "/tmp/pm-pages-dist"
#define PM_MAX_FILES_PKG  64
#define PM_MAX_FILE_BYTES (128u * 1024u)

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
	const char *desc;
	const char *icon_src;
	const char *favicon_src;
	const char *inline_svg;
	const char *accent_rgb;
} pm_pkg_meta;

static const pm_pkg_meta PM_META[] = {
    {"holywisp", "/home/dev/src/holyWisp", "https://github.com/Fracital/holyWisp",
     "https://www.npmjs.com/package/holywisp", "C11 Wisp v1/v2 relay, HTTP/3 edge server, native npm registry, and CLI",
     "/home/dev/src/holyWisp/tools/pm-site/brand/chevron-grey.png", NULL, NULL, NULL},
    {"@sysce/stomp", "/home/dev/src/powermouse", "https://github.com/Fracital/powerMouse",
     "https://www.npmjs.com/package/@sysce/stomp", "STomp service-worker web proxy rewriter and native edge module",
     "/home/dev/src/holyWisp/tools/pm-site/brand/stomp-black.png", NULL, NULL, NULL},
    {"@sysce/estrogen", "/home/dev/src/estrogen", "https://github.com/Fracital/estrogen",
     "https://www.npmjs.com/package/@sysce/estrogen", "Rust/WASM JS/HTML/CSS AST toolchain and bundler",
     "/home/dev/src/estrogen/docs/assets/estrogen.png", NULL, NULL, NULL},
    {"krunknative", "/home/dev/src/KrunkNative", "https://github.com/Fracital/KrunkNative",
     "https://www.npmjs.com/package/krunknative", "Native C/WASM Krunker engine, SDK, and edge bridge",
     "/home/dev/src/KrunkNative/dist/web/favicon.png", NULL, NULL, NULL},
    {"@holyunblocker/sdk", NULL, "https://github.com/Fracital/SystemYA",
     "https://www.npmjs.com/package/@holyunblocker/sdk", "Holy Unblocker games catalog SDK",
     "/home/dev/src/estrogen/docs/assets/brands/holy-unblocker.svg", NULL, NULL, NULL},
    {"@mercuryworkshop/epoxy-transport", "/home/dev/src/EpoxyTransport", "https://github.com/Fracital/EpoxyTransport",
     "https://www.npmjs.com/package/@mercuryworkshop/epoxy-transport",
     "Fracital fork of Epoxy encrypted proxy transport",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"tor-js", "/home/dev/src/tor-js", "https://github.com/Fracital/tor-js", "https://www.npmjs.com/package/tor-js",
     "Fracital fork of Tor-in-JS / WASM transport", NULL, NULL, "tor", NULL},
    {"@titaniumnetwork-dev/ultraviolet", NULL, "https://github.com/titaniumnetwork-dev/Ultraviolet",
     "https://www.npmjs.com/package/@titaniumnetwork-dev/ultraviolet", "Ultraviolet proxy headers package (v3.2.10)",
     "/home/dev/src/holyWisp/tools/pm-site/brand/uv.png", "/home/dev/src/holyWisp/tools/pm-site/brand/ultraviolet.svg",
     NULL, NULL},
    {"@mercuryworkshop/bare-mux", NULL, "https://github.com/MercuryWorkshop/bare-mux",
     "https://www.npmjs.com/package/@mercuryworkshop/bare-mux", "Multiplexed Bare transport interface for web proxies",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"@mercuryworkshop/scramjet", NULL, "https://github.com/MercuryWorkshop/scramjet",
     "https://www.npmjs.com/package/@mercuryworkshop/scramjet", "Scramjet service-worker web proxy rewriter",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"@mercuryworkshop/libcurl-transport", NULL, "https://github.com/MercuryWorkshop/libcurl.js",
     "https://www.npmjs.com/package/@mercuryworkshop/libcurl-transport",
     "libcurl/WASM encrypted transport for Bare-Mux", "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png",
     NULL, NULL, NULL},
    {"@mercuryworkshop/proxy-transports", NULL, "https://github.com/MercuryWorkshop/proxy-transports",
     "https://www.npmjs.com/package/@mercuryworkshop/proxy-transports", "Shared proxy transport interfaces and helpers",
     "/home/dev/src/holyWisp/tools/pm-site/brand/mercuryworkshop.png", NULL, NULL, NULL},
    {"@mercuryworkshop/scramjet-controller", NULL, "https://github.com/MercuryWorkshop/scramjet",
     "https://www.npmjs.com/package/@mercuryworkshop/scramjet-controller",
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
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '&')
			sb_puts(b, "&amp;");
		else if (c == '<')
			sb_puts(b, "&lt;");
		else if (c == '>')
			sb_puts(b, "&gt;");
		else if (c == '"')
			sb_puts(b, "&quot;");
		else
			sb_putc(b, c);
	}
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
	uint32_t c = 0xffffffffu;
	for (size_t i = 0; i < len; i++) {
		c ^= buf[i];
		for (int k = 0; k < 8; k++) c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
	}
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
	} else if (strcmp(name, "@titaniumnetwork-dev/ultraviolet") == 0) {
		*r = 108;
		*g = 92;
		*b = 231;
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
		snprintf(src, sizeof(src), "%s/%s", repo_dir, cands[i]);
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

static int md_is_allowed_tag(const char *name, size_t nlen) {
	static const char *const tags[] = {
	    "div",   "span", "p",  "br", "hr",      "a",       "img",  "picture", "source", "table",     "thead", "tbody",
	    "tfoot", "tr",   "th", "td", "details", "summary", "code", "pre",     "strong", "b",         "em",    "i",
	    "sub",   "sup",  "ul", "ol", "li",      "h1",      "h2",   "h3",      "h4",     "blockquote"};
	for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		if (strlen(tags[i]) == nlen && strncasecmp(name, tags[i], nlen) == 0) return 1;
	}
	return 0;
}

static int md_is_block_tag(const char *name, size_t nlen) {
	static const char *const tags[] = {"div", "table",   "thead",  "tbody",   "tfoot",   "tr", "th",
	                                   "td",  "picture", "source", "details", "summary", "p",  "ul",
	                                   "ol",  "li",      "hr",     "br",      "img",     "a"};
	for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
		if (strlen(tags[i]) == nlen && strncasecmp(name, tags[i], nlen) == 0) return 1;
	}
	return 0;
}

static int md_is_allowed_attr(const char *name, size_t nlen) {
	static const char *const attrs[] = {"href",  "src",    "srcset",  "alt",     "title", "width", "height",
	                                    "align", "valign", "colspan", "rowspan", "media", "open"};
	for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++) {
		if (strlen(attrs[i]) == nlen && strncasecmp(name, attrs[i], nlen) == 0) return 1;
	}
	return 0;
}

static int md_url_dangerous(const char *u, size_t ulen) {
	while (ulen > 0 && isspace((unsigned char)*u)) {
		u++;
		ulen--;
	}
	if (ulen >= 11 && strncasecmp(u, "javascript:", 11) == 0) return 1;
	if (ulen >= 5 && strncasecmp(u, "data:", 5) == 0) return 1;
	if (ulen >= 9 && strncasecmp(u, "vbscript:", 9) == 0) return 1;
	return 0;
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
		int is_href = (alen == 4 && strncasecmp(s + as, "href", 4) == 0);
		int is_src = (alen == 3 && strncasecmp(s + as, "src", 3) == 0);
		int is_srcset = (alen == 6 && strncasecmp(s + as, "srcset", 6) == 0);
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
		if (s[i] == '<' && ((i + 8 < len && strncasecmp(s + i + 1, "https://", 8) == 0) ||
		                    (i + 7 < len && strncasecmp(s + i + 1, "http://", 7) == 0))) {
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
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		switch (c) {
		case '"':
			sb_puts(out, "\\\"");
			break;
		case '\\':
			sb_puts(out, "\\\\");
			break;
		case '\n':
			sb_puts(out, "\\n");
			break;
		case '\r':
			sb_puts(out, "\\r");
			break;
		case '\t':
			sb_puts(out, "\\t");
			break;
		default:
			if (c < 0x20) {
				char buf[8];
				snprintf(buf, sizeof(buf), "\\u%04x", c);
				sb_puts(out, buf);
			} else {
				sb_putc(out, (char)c);
			}
			break;
		}
	}
}

static const char *pkg_theme_color(const char *name) {
	if (!name || !name[0]) return "#0b57d0";
	if (strcmp(name, "holywisp") == 0) return "#0f766e";
	if (strcmp(name, "@sysce/stomp") == 0) return "#1d4ed8";
	if (strcmp(name, "@sysce/estrogen") == 0) return "#9333ea";
	if (strcmp(name, "krunknative") == 0) return "#b45309";
	if (strcmp(name, "tor-js") == 0) return "#7c3aed";
	if (strcmp(name, "@titaniumnetwork-dev/ultraviolet") == 0) return "#4f46e5";
	if (strncmp(name, "@mercuryworkshop/", 17) == 0) return "#334155";
	if (strcmp(name, "@holyunblocker/sdk") == 0) return "#0369a1";
	return "#0b57d0";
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
	snprintf(needle, sizeof(needle), "\"%s\"", key);
	const char *p = strstr(obj, needle);
	if (!p) return -1;
	p += strlen(needle);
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
	static const char *const exts[] = {".md", ".txt",  ".c",    ".h",  ".js",  ".mjs",
	                                   ".ts", ".json", ".toml", ".sh", ".css", ".rs"};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
		if (strcasecmp(dot, exts[i]) == 0) return 1;
	}
	return 0;
}

static int is_forbidden_rel(const char *rel) {
	static const char *const bad[] = {".git",   "node_modules", "target",   "build",      "dist",
	                                  ".cache", ".env",         "acl.conf", "audit.jsonl"};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		if (strstr(rel, bad[i]) != NULL) return 1;
	}
	size_t len = strlen(rel);
	if (len > 4 && (strcasecmp(rel + len - 4, ".pem") == 0 || strcasecmp(rel + len - 4, ".key") == 0)) return 1;
	return 0;
}

typedef struct {
	char rel[256];
	char full[PATH_MAX];
	size_t size;
} file_ent;

static void scan_safe_files(const char *root, const char *rel, file_ent *arr, size_t *count) {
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
		if (is_forbidden_rel(nrel)) continue;
		char full[PATH_MAX];
		int fn = snprintf(full, sizeof(full), "%s/%s", root, nrel);
		if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			scan_safe_files(root, nrel, arr, count);
		} else if (S_ISREG(st.st_mode) && is_safe_ext(n) && (size_t)st.st_size <= PM_MAX_FILE_BYTES) {
			file_ent *fe = &arr[(*count)++];
			snprintf(fe->rel, sizeof(fe->rel), "%s", nrel);
			snprintf(fe->full, sizeof(fe->full), "%s", full);
			fe->size = (size_t)st.st_size;
		}
	}
	closedir(d);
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
	static const char *const subdirs[] = {"docs/assets", "docs/assets/bench", "bench/charts", "bench/results",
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
			snprintf(full, sizeof(full), "%s/%s", dir, fn);
			struct stat st;
			if (stat(full, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > 4 * 1024 * 1024) continue;
			char dst[PATH_MAX];
			snprintf(dst, sizeof(dst), "%s/shot-%zu%s", asset_dir, n, ext);
			if (copy_file_simple(full, dst) == 0) {
				snprintf(srcs[n], 256, "/assets/%s/shot-%zu%s", slug, n, ext);
				snprintf(alts[n], 256, "%s/%s", subdirs[i], fn);
				n++;
			}
		}
		closedir(d);
	}
	return n;
}

static void load_repo_benchmarks_md(const md_ctx *ctx, sb *out_html) {
	const char *repo_dir = ctx ? ctx->repo_dir : NULL;
	if (!repo_dir) {
		sb_puts(
		    out_html,
		    "<p>No recorded benchmarks yet. Add a root <code>BENCHMARKS.md</code> or a <code>## Benchmarks</code> section in <code>README.md</code>.</p>\n");
		return;
	}
	static const char *const cands[] = {"BENCHMARKS.md", "bench/RESULTS.md", "bench/README.md"};
	for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
		char bp[PATH_MAX];
		snprintf(bp, sizeof(bp), "%s/%s", repo_dir, cands[i]);
		size_t blen = 0;
		uint8_t *bb = read_file_bytes(bp, 128u * 1024u, &blen);
		if (bb && blen > 0) {
			md_render_html(out_html, ctx, (const char *)bb, blen);
			free(bb);
			return;
		}
		free(bb);
	}
	/* Fall back to extracting ## Benchmarks from README.md. */
	char rp[PATH_MAX];
	snprintf(rp, sizeof(rp), "%s/README.md", repo_dir);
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
			md_render_html(out_html, ctx, hit, slen);
			free(rb);
			return;
		}
	}
	free(rb);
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
		snprintf(needle, sizeof(needle), "\"%s\"", ver);
		const char *vp = strstr(tp, needle);
		if (vp && vp < end) {
			const char *col = strchr(vp + strlen(needle), ':');
			if (col && col < end) {
				long long v = strtoll(col + 1, NULL, 10);
				if (v > 1000000000LL) best = v;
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
	snprintf(needle, sizeof(needle), "\"%s\"", tag);
	const char *p = strstr(dt, needle);
	if (!p || p >= end) return;
	p = strchr(p + strlen(needle), ':');
	if (!p || p >= end) return;
	p++;
	while (p < end && (*p == ' ' || *p == '\t')) p++;
	if (p >= end || *p != '"') return;
	p++;
	size_t o = 0;
	while (p < end && *p != '"' && o + 1 < cap) out[o++] = *p++;
	out[o] = '\0';
}

int hw_hnpm_pm_build_cli(int argc, char **argv) {
	const char *out_dir = (argc >= 2 && argv[1][0] != '-') ? argv[1] : PM_DEFAULT_OUT;
	const char *origin = getenv("PM_ORIGIN_URL");
	if (!origin || !origin[0]) origin = PM_DEFAULT_ORIGIN;
	const char *pub = getenv("PM_PUBLIC_URL");
	if (!pub || !pub[0]) pub = PM_DEFAULT_PUBLIC;
	const char *rev_env = getenv("PM_REVIQ_ENABLED");
	int reviq_on = (rev_env && strcmp(rev_env, "1") == 0);

	time_t now = time(NULL);
	struct tm gmt;
	gmtime_r(&now, &gmt);
	char deployed_iso[64];
	strftime(deployed_iso, sizeof(deployed_iso), "%Y-%m-%dT%H:%M:%SZ", &gmt);

	char cmd_rm[PATH_MAX + 32];
	snprintf(cmd_rm, sizeof(cmd_rm), "rm -rf '%s'", out_dir);
	int rm_rc = system(cmd_rm);
	(void)rm_rc;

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
		size_t slen = 0;
		uint8_t *sraw = read_file_bytes("/home/dev/src/holyWisp/tools/pm-site/style.css", 4u * 1024u * 1024u, &slen);
		if (sraw) {
			char hhex[33];
			hw_blake3_hex32(sraw, slen, hhex);
			snprintf(css_name, sizeof(css_name), "style-%.8s.css", hhex);
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, css_name);
			write_file_bytes(pbuf, sraw, slen);
			free(sraw);
		} else {
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, css_name);
			copy_file_simple("/home/dev/src/holyWisp/tools/pm-site/style.css", pbuf);
		}
		size_t jlen = 0;
		uint8_t *jraw = read_file_bytes("/home/dev/src/holyWisp/tools/pm-site/app.js", 4u * 1024u * 1024u, &jlen);
		if (jraw) {
			char hhex[33];
			hw_blake3_hex32(jraw, jlen, hhex);
			snprintf(js_name, sizeof(js_name), "app-%.8s.js", hhex);
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, js_name);
			write_file_bytes(pbuf, jraw, jlen);
			free(jraw);
		} else {
			snprintf(pbuf, sizeof(pbuf), "%s/assets/%s", out_dir, js_name);
			copy_file_simple("/home/dev/src/holyWisp/tools/pm-site/app.js", pbuf);
		}
	}
	snprintf(pbuf, sizeof(pbuf), "%s/assets/poster.png", out_dir);
	write_poster_png(pbuf, "pm.eli.gift", "holywisp C11", "Static package registry and product showcase",
	                 "$ holywisp install", 11, 87, 208);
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
	copy_file_simple("/home/dev/src/holyWisp/tools/pm-site/brand/stomp-black.png", pbuf);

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
		char rsrc[PATH_MAX], rdst[PATH_MAX];
		snprintf(rsrc, sizeof(rsrc), "/home/dev/src/powermouse/dist/%s", rt_assets[ri][0]);
		snprintf(rdst, sizeof(rdst), "%s/assets/rt/%s", out_dir, rt_assets[ri][1]);
		if (access(rsrc, R_OK) == 0) {
			copy_file_simple(rsrc, rdst);
		} else {
			fprintf(stderr, "holywisp pm-build: note: missing STomp runtime asset %s\n", rsrc);
		}
	}

	/* Fetch live catalog from origin. */
	char cat_url[512];
	snprintf(cat_url, sizeof(cat_url), "%s/-/v1/catalog", origin);
	uint8_t *cat_raw = NULL;
	size_t cat_len = 0;
	long cat_st = 0;
	if (hw_hnpm_http_get_accept(cat_url, "application/json", NULL, &cat_raw, &cat_len, &cat_st) != 0 || cat_st != 200) {
		fprintf(stderr, "holywisp pm-build: failed to fetch %s (HTTP %ld)\n", cat_url, cat_st);
		free(cat_raw);
		return 1;
	}
	snprintf(pbuf, sizeof(pbuf), "%s/-/v1/catalog", out_dir);
	write_file_bytes(pbuf, cat_raw, cat_len);

	sb headers_txt, index_rows, agents_txt, llms_txt, sitemap_xml, cat_out, ld_items;
	sb_init(&headers_txt);
	sb_init(&index_rows);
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
	sb_puts(&agents_txt, "usage: holywisp install\ncatalog: https://pm.eli.gift/-/v1/catalog\n\npackages:\n");
	sb_puts(&llms_txt, "# pm.eli.gift\n\n");
	sb_puts(
	    &llms_txt,
	    "> Fast C11 npm package registry and project index for holyWisp, STomp, Estrogen, KrunkNative, Tor-JS, and MercuryWorkshop transports.\n\n");
	sb_puts(&llms_txt,
	        "- Install CLI: `curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh`\n");
	sb_puts(&llms_txt, "- Usage: `holywisp install`\n");
	sb_puts(&llms_txt, "- JSON catalog: https://pm.eli.gift/-/v1/catalog\n");
	sb_puts(&llms_txt, "- Sitemap: https://pm.eli.gift/sitemap.xml\n\n## Packages\n\n");
	sb_puts(&sitemap_xml, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                      "<urlset xmlns=\"http://www.sitemaps.org/schemas/sitemap/0.9\" "
	                      "xmlns:image=\"http://www.google.com/schemas/sitemap-image/1.1\">\n");
	sb_puts(&sitemap_xml, "  <url><loc>https://pm.eli.gift/</loc><lastmod>");
	sb_esc(&sitemap_xml, deployed_iso);
	sb_puts(&sitemap_xml, "</lastmod><changefreq>hourly</changefreq><priority>1.0</priority>"
	                      "<image:image><image:loc>");
	sb_esc(&sitemap_xml, home_og);
	sb_puts(&sitemap_xml, "</image:loc><image:title>pm.eli.gift</image:title></image:image></url>\n");

	/* Walk public packages from catalog JSON. */
	size_t built_count = 0;
	const char *cur = (const char *)cat_raw;
	while ((cur = strstr(cur, "\"name\":\"")) != NULL) {
		char name[160] = "", latest[64] = "", vis[32] = "";
		const char *obj_end = strchr(cur, '}');
		if (!obj_end) break;
		char slice[512];
		size_t sl = (size_t)(obj_end - cur + 1);
		if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
		memcpy(slice, cur - 1, sl);
		slice[sl] = '\0';
		cur = obj_end + 1;
		if (json_get_str(slice, "name", name, sizeof(name)) != 0) continue;
		json_get_str(slice, "latest", latest, sizeof(latest));
		json_get_str(slice, "visibility", vis, sizeof(vis));
		if (strcmp(vis, "public") != 0) continue;

		const pm_pkg_meta *meta = find_meta(name);
		const char *repo_dir = (meta && meta->repo_dir && access(meta->repo_dir, R_OK) == 0) ? meta->repo_dir : NULL;
		const char *desc = meta ? meta->desc : "";
		char slug[160], enc[200];
		make_slug(name, slug, sizeof(slug));
		url_encode_pkg(name, enc, sizeof(enc));

		/* Fetch & rewrite packument. */
		char murl[512];
		snprintf(murl, sizeof(murl), "%s/%s", origin, enc);
		uint8_t *mraw = NULL;
		size_t mlen = 0;
		long mst = 0;
		if (hw_hnpm_http_get_accept(murl, "application/json", NULL, &mraw, &mlen, &mst) != 0 || mst != 200) {
			free(mraw);
			continue;
		}
		sb rewritten;
		sb_init(&rewritten);
		char find_p[256], rep_p[256];
		snprintf(find_p, sizeof(find_p), "%s/sha512/", origin);
		snprintf(rep_p, sizeof(rep_p), "%s/sha512/", pub);
		str_replace_all(&rewritten, (const char *)mraw, find_p, rep_p);
		free(mraw);
		snprintf(pbuf, sizeof(pbuf), "%s/%s", out_dir, name);
		write_file_bytes(pbuf, rewritten.data, rewritten.len);

		sb_puts(&headers_txt, "/");
		sb_puts(&headers_txt, name);
		sb_puts(
		    &headers_txt,
		    "\n  Content-Type: application/json; charset=utf-8\n  Cache-Control: public, max-age=30, stale-while-revalidate=300\n\n");

		char pkg_iso[64] = "";
		char nightly[64] = "";
		extract_pkg_time_iso(rewritten.data, latest, deployed_iso, pkg_iso, sizeof(pkg_iso));
		extract_dist_tag(rewritten.data, "nightly", nightly, sizeof(nightly));

		/* Fetch ALL tarballs referenced in the packument (multi-version packages). */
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
				continue;
			}
			char fetch_t[512];
			snprintf(fetch_t, sizeof(fetch_t), "%s%s", origin, tkey);
			uint8_t *traw = NULL;
			size_t tlen = 0;
			long tst = 0;
			if (hw_hnpm_http_get_accept(fetch_t, "application/gzip", NULL, &traw, &tlen, &tst) == 0 && tst == 200) {
				snprintf(pbuf, sizeof(pbuf), "%s%s", out_dir, tkey);
				write_file_bytes(pbuf, traw, tlen);
				if (tlen > tsize) tsize = tlen;
			} else {
				fprintf(stderr, "holywisp pm-build: warning: tarball fetch failed %s (HTTP %ld)\n", fetch_t, tst);
			}
			free(traw);
		}
		/* Keep first tarball URL for the package header download link. */
		char turl[512] = "";
		json_get_str(rewritten.data, "tarball", turl, sizeof(turl));
		sb_free(&rewritten);

		char sz_str[32];
		fmt_bytes(tsize, sz_str, sizeof(sz_str));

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
		if (meta && meta->inline_svg) {
			const char *svg = NULL;
			if (strcmp(meta->inline_svg, "tor") == 0) svg = PM_TOR_ONION_SVG;
			if (svg) {
				size_t slen = strlen(svg);
				char hhex[33];
				hw_blake3_hex32((const uint8_t *)svg, slen, hhex);
				snprintf(pbuf, sizeof(pbuf), "%s/icon-%.8s.svg", asset_dir, hhex);
				if (write_file_bytes(pbuf, svg, slen) == 0) {
					snprintf(icon_rel, sizeof(icon_rel), "/assets/%s/icon-%.8s.svg", slug, hhex);
				}
			}
		} else if (meta && meta->icon_src && access(meta->icon_src, R_OK) == 0) {
			const char *ext = strrchr(meta->icon_src, '.');
			if (!ext) ext = ".png";
			size_t ilen = 0;
			uint8_t *ibuf = read_file_bytes(meta->icon_src, 16u * 1024u * 1024u, &ilen);
			if (ibuf) {
				char hhex[33];
				hw_blake3_hex32(ibuf, ilen, hhex);
				snprintf(pbuf, sizeof(pbuf), "%s/icon-%.8s%s", asset_dir, hhex, ext);
				if (write_file_bytes(pbuf, ibuf, ilen) == 0) {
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
				snprintf(pbuf, sizeof(pbuf), "%s/favicon-%.8s%s", asset_dir, fhhex, ext);
				if (write_file_bytes(pbuf, fb, fl) == 0) {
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
			snprintf(pbuf, sizeof(pbuf), "%s/banner.png", asset_dir);
			if (copy_file_simple("/home/dev/src/holyWisp/tools/pm-site/brand/ribbon-banner.png", pbuf) == 0) {
				snprintf(gsrcs[gcount], 256, "/assets/%s/banner.png", slug);
				snprintf(galts[gcount], 256, "%s brand banner", name);
				gcount++;
			}
		}
		snprintf(gsrcs[gcount], 256, "/assets/%s/poster.png?v=%s", slug, poster_ver);
		snprintf(galts[gcount], 256, "%s poster", name);
		gcount++;
		gcount += collect_gallery_images(repo_dir, asset_dir, slug, gsrcs + gcount, galts + gcount, 8 - gcount);

		md_ctx mctx = {repo_dir, out_dir, slug};
		/* README.md & AGENTS.md rendered as native semantic HTML. */
		sb readme_html, agents_html;
		sb_init(&readme_html);
		sb_init(&agents_html);
		if (repo_dir) {
			char rpath[PATH_MAX], apath[PATH_MAX];
			snprintf(rpath, sizeof(rpath), "%s/README.md", repo_dir);
			snprintf(apath, sizeof(apath), "%s/AGENTS.md", repo_dir);
			size_t rlen = 0, alen = 0;
			uint8_t *rb = read_file_bytes(rpath, 96u * 1024u, &rlen);
			if (rb) {
				md_render_html(&readme_html, &mctx, (const char *)rb, rlen);
				free(rb);
			} else {
				md_render_html(&readme_html, &mctx, desc, strlen(desc));
			}
			uint8_t *ab = read_file_bytes(apath, 96u * 1024u, &alen);
			if (ab) {
				md_render_html(&agents_html, &mctx, (const char *)ab, alen);
				free(ab);
			} else {
				sb_puts(&agents_html, "<p>No AGENTS.md present in this repository.</p>\n");
			}
		} else {
			sb_puts(&readme_html, "<p>");
			sb_esc(&readme_html, desc);
			sb_puts(&readme_html, "</p><p>Source: registry tarball.</p>\n");
			sb_puts(&agents_html, "<p>Source: registry tarball.</p>\n");
		}

		/* Safe files & viewer pages with native copiable <pre><code>. */
		file_ent files[PM_MAX_FILES_PKG];
		size_t fcount = 0;
		if (repo_dir) scan_safe_files(repo_dir, "", files, &fcount);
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
			char ftitle[320], fcanon[512], fog[512];
			snprintf(ftitle, sizeof(ftitle), "%s - %s - pm.eli.gift", files[fi].rel, name);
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
		char ptitle[256], pdesc[640], pcanon[512], pog[512];
		snprintf(ptitle, sizeof(ptitle), "%s %s - pm.eli.gift", name, latest);
		snprintf(pdesc, sizeof(pdesc), "%s v%s (%s) - %s Install with holywisp install %s.", name, latest, sz_str, desc,
		         name);
		snprintf(pcanon, sizeof(pcanon), "%s/pkg/%s/", pub, slug);
		snprintf(pog, sizeof(pog), "%s/assets/%s/poster.png?v=%s", pub, slug, poster_ver);
		const char *pfav = fav_rel;
		const char *ptc = pkg_theme_color(name);
		sb_puts(&ph, "<!doctype html><html lang=\"en\"><head>\n");
		append_head(&ph, ptitle, pdesc, pcanon, pog, pfav, css_name, ptc, reviq_on);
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
		if (meta && meta->repo_url && meta->repo_url[0]) {
			sb_puts(&ph, "\",\"codeRepository\":\"");
			sb_json_esc(&ph, meta->repo_url);
		}
		sb_puts(&ph, "\",\"dateModified\":\"");
		sb_json_esc(&ph, pkg_iso);
		sb_puts(&ph, "\",\"image\":\"");
		sb_json_esc(&ph, pog);
		sb_puts(
		    &ph,
		    "\",\"publisher\":{\"@type\":\"Organization\",\"name\":\"Fracital\"}},{\"@type\":\"BreadcrumbList\",\"itemListElement\":[{\"@type\":\"ListItem\",\"position\":1,\"name\":\"pm.eli.gift\",\"item\":\"https://pm.eli.gift/\"},{\"@type\":\"ListItem\",\"position\":2,\"name\":\"");
		sb_json_esc(&ph, name);
		sb_puts(&ph, "\",\"item\":\"");
		sb_json_esc(&ph, pcanon);
		sb_puts(&ph, "\"}]}]}</script>\n</head><body>\n");
		append_side_rails(&ph);
		sb_puts(&ph, "<div class=\"page-wrap\"><header class=\"site-head\"><div class=\"head-row\"><h1>");
		if (icon_rel[0]) {
			sb_puts(&ph, "<img class=\"pkg-icon-lg\" src=\"");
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
		if (meta && meta->repo_url) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, meta->repo_url);
			sb_puts(&ph, "\" rel=\"noopener\">repo</a>");
		}
		if (meta && meta->npm_url) {
			sb_puts(&ph, " <a href=\"");
			sb_esc(&ph, meta->npm_url);
			sb_puts(&ph, "\" rel=\"noopener\">npm</a>");
		}
		sb_puts(&ph, "</div></header>\n");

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
		append_commits_table(&ph, repo_dir);
		sb_puts(&ph, "</section>\n<section class=\"tab-panel\" id=\"benchmarks\" data-tab-panel=\"benchmarks\">");
		load_repo_benchmarks_md(&mctx, &ph);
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

		/* Landing row + enriched catalog + sitemap + agents.txt. */
		if (built_count > 0) sb_putc(&cat_out, ',');
		char sz_num[32];
		snprintf(sz_num, sizeof(sz_num), "%zu", tsize);
		sb_puts(&cat_out, "{\"name\":\"");
		sb_esc(&cat_out, name);
		sb_puts(&cat_out, "\",\"latest\":\"");
		sb_esc(&cat_out, latest);
		if (nightly[0]) {
			sb_puts(&cat_out, "\",\"nightly\":\"");
			sb_esc(&cat_out, nightly);
		}
		sb_puts(&cat_out, "\",\"visibility\":\"public\",\"size\":");
		sb_puts(&cat_out, sz_num);
		sb_puts(&cat_out, ",\"updated\":\"");
		sb_esc(&cat_out, pkg_iso);
		sb_puts(&cat_out, "\",\"publishedAt\":\"");
		sb_esc(&cat_out, pkg_iso);
		sb_puts(&cat_out, "\"}");

		sb_puts(&index_rows, "<tr data-pkg=\"");
		sb_esc(&index_rows, name);
		sb_puts(&index_rows, "\"><td>");
		if (icon_rel[0]) {
			sb_puts(&index_rows, "<img class=\"pkg-icon\" src=\"");
			sb_esc(&index_rows, icon_rel);
			sb_puts(&index_rows, "\" alt=\"\">");
		}
		sb_puts(&index_rows, "<a href=\"/pkg/");
		sb_esc(&index_rows, slug);
		sb_puts(&index_rows, "/\">");
		sb_esc(&index_rows, name);
		sb_puts(&index_rows, "</a></td><td data-pkg-ver>");
		sb_esc(&index_rows, latest);
		sb_puts(&index_rows, "</td><td data-pkg-size>");
		sb_esc(&index_rows, sz_str);
		sb_puts(&index_rows, "</td><td data-pkg-deployed><time datetime=\"");
		sb_esc(&index_rows, pkg_iso);
		sb_puts(&index_rows, "\" data-deployed=\"");
		sb_esc(&index_rows, pkg_iso);
		sb_puts(&index_rows, "\">just now</time></td><td>");
		sb_esc(&index_rows, desc);
		sb_puts(&index_rows, "</td></tr>\n");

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
	free(cat_raw);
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
	    "\">just now</time></span></div><div class=\"sub-row\"><span>holyWisp package registry and project index.</span><a href=\"https://github.com/Fracital\" rel=\"noopener\">GitHub</a></div></header>\n");
	const char *root_cmd =
	    "curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh\nholywisp install";
	append_code_block(&idx, "sh", root_cmd, strlen(root_cmd));
	sb_puts(&idx, "<table><tr><th>Package</th><th>Latest</th><th>Size</th><th>Deployed</th><th>Summary</th></tr>\n");
	sb_puts(&idx, index_rows.data ? index_rows.data : "");
	sb_puts(&idx, "</table>\n");
	append_bottom_leader(&idx);
	sb_puts(
	    &idx,
	    "<footer class=\"site-foot\"><span><a href=\"/-/v1/catalog\">catalog (JSON)</a> | <a href=\"/agents.txt\">agents.txt</a> | <a href=\"/robots.txt\">robots.txt</a> | <a href=\"/sitemap.xml\">sitemap.xml</a></span><span>built by holywisp (C11)</span></footer></div>\n<script src=\"/assets/");
	sb_esc(&idx, js_name);
	sb_puts(&idx, "\" defer></script></body></html>\n");
	snprintf(pbuf, sizeof(pbuf), "%s/index.html", out_dir);
	write_file_bytes(pbuf, idx.data, idx.len);
	sb_free(&idx);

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
	static const char *const req_root[] = {"index.html",  "404.html", "agents.txt", "llms.txt",    "robots.txt",
	                                       "sitemap.xml", "ads.txt",  "_headers",   "-/v1/catalog"};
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
	static const char *const req_idx[] = {"G-CK53145SLH",
	                                      "twitter:card",
	                                      "summary_large_image",
	                                      "twitter:description",
	                                      "theme-color",
	                                      "application/ld+json",
	                                      "og:image:alt",
	                                      "data-deployed=",
	                                      "data-pm-rail",
	                                      "<link rel=\"icon",
	                                      "https://github.com/Fracital"};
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
	if (!sm || !strstr((const char *)sm, "<lastmod>") || !strstr((const char *)sm, "xmlns:image")) {
		fprintf(stderr, "FAIL pm-verify: sitemap.xml missing <lastmod> or xmlns:image\n");
		free(sm);
		return 1;
	}
	free(sm);

	snprintf(pbuf, sizeof(pbuf), "%s/assets/poster.png", out_dir);
	if (pm_check_png_sig(pbuf) != 0) {
		fprintf(stderr, "FAIL pm-verify: invalid PNG signature on assets/poster.png\n");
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
	const char *out_dir = PM_DEFAULT_OUT;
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
	if (rc == 0 && !dry_run) {
		hw_hnpm_notify_lil_xan("pm-deploy", "pm.eli.gift rebuilt, verified, and deployed natively in C11");
	}
	char cmd_rm[PATH_MAX + 32];
	snprintf(cmd_rm, sizeof(cmd_rm), "rm -rf '%s'", out_dir);
	int rm_rc = system(cmd_rm);
	(void)rm_rc;
	return rc;
}
