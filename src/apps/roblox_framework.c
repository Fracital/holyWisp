/*
 * apps/roblox_framework.c - Pure-C11 Roblox SSR <meta> injector, bundle manifest generator,
 * and window.__ROBLOX_BOOTSTRAP__ serializer.
 */
#include "roblox_framework.h"

#include "holywisp/roblox_session.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

// ---- Small buffer helpers ---------------------------------------------------------------------

#define BUF_LIT(b, lit) hw_buf_append((b), (lit), sizeof(lit) - 1)

static const uint8_t HTML_ESC_LUT[256] = {
    ['&'] = 1, ['<'] = 1, ['>'] = 1, ['"'] = 1, ['\''] = 1,
};

static int buf_put_bool(hw_buf *b, bool v) {
	return v ? hw_buf_append(b, "true", 4) : hw_buf_append(b, "false", 5);
}

static int buf_put_u64(hw_buf *b, uint64_t v) {
	char tmp[24];
	size_t i = sizeof(tmp);
	do {
		tmp[--i] = (char)('0' + (v % 10));
		v /= 10;
	} while (v != 0);
	return hw_buf_append(b, tmp + i, sizeof(tmp) - i);
}

static int buf_put_attr(hw_buf *b, const char *name, const char *val) {
	size_t nlen = strlen(name);
	size_t vlen = (val && val[0] != '\0') ? strlen(val) : 0;
	if (nlen + vlen + 4 <= 96) {
		bool clean = true;
		for (size_t i = 0; i < vlen; i++) {
			if (HTML_ESC_LUT[(unsigned char)val[i]]) {
				clean = false;
				break;
			}
		}
		if (clean) {
			char tmp[96];
			size_t pos = 0;
			tmp[pos++] = ' ';
			memcpy(tmp + pos, name, nlen);
			pos += nlen;
			tmp[pos++] = '=';
			tmp[pos++] = '"';
			if (vlen > 0) {
				memcpy(tmp + pos, val, vlen);
				pos += vlen;
			}
			tmp[pos++] = '"';
			return hw_buf_append(b, tmp, pos);
		}
	}
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (hw_buf_append(b, name, nlen) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (vlen > 0) {
		if (hw_rbx_html_escape(b, val, vlen) != 0) return -1;
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_put_attr_bool(hw_buf *b, const char *name, bool val) {
	size_t nlen = strlen(name);
	const char *v = val ? "true" : "false";
	size_t vlen = val ? 4 : 5;
	if (nlen + vlen + 4 <= 64) {
		char tmp[64];
		size_t pos = 0;
		tmp[pos++] = ' ';
		memcpy(tmp + pos, name, nlen);
		pos += nlen;
		tmp[pos++] = '=';
		tmp[pos++] = '"';
		memcpy(tmp + pos, v, vlen);
		pos += vlen;
		tmp[pos++] = '"';
		return hw_buf_append(b, tmp, pos);
	}
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (hw_buf_append(b, name, nlen) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (hw_buf_append(b, v, vlen) != 0) return -1;
	return hw_buf_append_u8(b, '"');
}

static int buf_put_attr_u64(hw_buf *b, const char *name, uint64_t val) {
	char num[24];
	size_t ni = sizeof(num);
	do {
		num[--ni] = (char)('0' + (val % 10));
		val /= 10;
	} while (val != 0);
	size_t num_len = sizeof(num) - ni;
	size_t nlen = strlen(name);
	if (nlen + num_len + 4 <= 64) {
		char tmp[64];
		size_t pos = 0;
		tmp[pos++] = ' ';
		memcpy(tmp + pos, name, nlen);
		pos += nlen;
		tmp[pos++] = '=';
		tmp[pos++] = '"';
		memcpy(tmp + pos, num + ni, num_len);
		pos += num_len;
		tmp[pos++] = '"';
		return hw_buf_append(b, tmp, pos);
	}
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (hw_buf_append(b, name, nlen) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (hw_buf_append(b, num + ni, num_len) != 0) return -1;
	return hw_buf_append_u8(b, '"');
}

static const uint8_t JSON_ESC_LUT[256] = {
    [0x00] = 1, [0x01] = 1, [0x02] = 1, [0x03] = 1, [0x04] = 1, [0x05] = 1, [0x06] = 1, [0x07] = 1,
    [0x08] = 1, [0x09] = 1, [0x0A] = 1, [0x0B] = 1, [0x0C] = 1, [0x0D] = 1, [0x0E] = 1, [0x0F] = 1,
    [0x10] = 1, [0x11] = 1, [0x12] = 1, [0x13] = 1, [0x14] = 1, [0x15] = 1, [0x16] = 1, [0x17] = 1,
    [0x18] = 1, [0x19] = 1, [0x1A] = 1, [0x1B] = 1, [0x1C] = 1, [0x1D] = 1, [0x1E] = 1, [0x1F] = 1,
    ['"'] = 1,  ['&'] = 1,  ['/'] = 1,  ['<'] = 1,  ['>'] = 1,  ['\\'] = 1, [0xE2] = 1,
};

static int buf_put_json_str(hw_buf *b, const char *s) {
	size_t slen = (s && s[0] != '\0') ? strlen(s) : 0;
	if (slen + 2 <= 96) {
		bool clean = true;
		for (size_t i = 0; i < slen; i++) {
			if (JSON_ESC_LUT[(unsigned char)s[i]]) {
				clean = false;
				break;
			}
		}
		if (clean) {
			char tmp[96];
			tmp[0] = '"';
			if (slen > 0) memcpy(tmp + 1, s, slen);
			tmp[slen + 1] = '"';
			return hw_buf_append(b, tmp, slen + 2);
		}
	}
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	if (slen > 0) {
		if (hw_rbx_json_escape(b, s, slen) != 0) return -1;
	}
	return hw_buf_append_u8(b, '"');
}

static const char *str_or(const char *s, const char *fallback) {
	return (s && s[0] != '\0') ? s : fallback;
}

static bool ascii_contains_ci(const char *haystack, const char *needle) {
	if (!haystack || !needle || needle[0] == '\0') return false;
	int n0 = tolower((unsigned char)needle[0]);
	size_t nlen = strlen(needle);
	for (const char *p = haystack; *p != '\0'; p++) {
		if (tolower((unsigned char)*p) != n0) continue;
		size_t i = 1;
		while (i < nlen && p[i] != '\0' && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
			i++;
		}
		if (i == nlen) return true;
	}
	return false;
}

// ---- Escaping ---------------------------------------------------------------------------------

int hw_rbx_html_escape(hw_buf *out, const char *s, size_t len) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	if (!s || len == 0) return 0;

	size_t seg = 0;
	for (size_t i = 0; i < len; i++) {
		if (!HTML_ESC_LUT[(unsigned char)s[i]]) continue;
		const char *rep = NULL;
		size_t rep_len = 0;
		switch (s[i]) {
		case '&':
			rep = "&amp;";
			rep_len = 5;
			break;
		case '<':
			rep = "&lt;";
			rep_len = 4;
			break;
		case '>':
			rep = "&gt;";
			rep_len = 4;
			break;
		case '"':
			rep = "&quot;";
			rep_len = 6;
			break;
		case '\'':
			rep = "&#39;";
			rep_len = 5;
			break;
		default:
			break;
		}
		if (rep) {
			if (i > seg && hw_buf_append(out, s + seg, i - seg) != 0) return -1;
			if (hw_buf_append(out, rep, rep_len) != 0) return -1;
			seg = i + 1;
		}
	}
	if (len > seg && hw_buf_append(out, s + seg, len - seg) != 0) return -1;
	return 0;
}

int hw_rbx_json_escape(hw_buf *out, const char *s, size_t len) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	if (!s || len == 0) return 0;

	static const char hex[] = "0123456789abcdef";
	size_t seg = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!JSON_ESC_LUT[c]) continue;
		const char *rep = NULL;
		size_t rep_len = 0;
		char ubuf[7];

		// Handle UTF-8 U+2028 (E2 80 A8) and U+2029 (E2 80 A9) line separators which break
		// legacy JS parsers inside inline <script> blocks.
		if (c == 0xE2) {
			if (i + 2 < len && (unsigned char)s[i + 1] == 0x80 &&
			    ((unsigned char)s[i + 2] == 0xA8 || (unsigned char)s[i + 2] == 0xA9)) {
				if (i > seg && hw_buf_append(out, s + seg, i - seg) != 0) return -1;
				const char *ls = ((unsigned char)s[i + 2] == 0xA8) ? "\\u2028" : "\\u2029";
				if (hw_buf_append(out, ls, 6) != 0) return -1;
				i += 2;
				seg = i + 1;
			}
			continue;
		}

		switch (c) {
		case '"':
			rep = "\\\"";
			rep_len = 2;
			break;
		case '\\':
			rep = "\\\\";
			rep_len = 2;
			break;
		case '\b':
			rep = "\\b";
			rep_len = 2;
			break;
		case '\f':
			rep = "\\f";
			rep_len = 2;
			break;
		case '\n':
			rep = "\\n";
			rep_len = 2;
			break;
		case '\r':
			rep = "\\r";
			rep_len = 2;
			break;
		case '\t':
			rep = "\\t";
			rep_len = 2;
			break;
		case '<':
			rep = "\\u003c";
			rep_len = 6;
			break;
		case '>':
			rep = "\\u003e";
			rep_len = 6;
			break;
		case '&':
			rep = "\\u0026";
			rep_len = 6;
			break;
		case '/':
			rep = "\\/";
			rep_len = 2;
			break;
		default:
			if (c < 0x20) {
				ubuf[0] = '\\';
				ubuf[1] = 'u';
				ubuf[2] = '0';
				ubuf[3] = '0';
				ubuf[4] = hex[(c >> 4) & 0x0F];
				ubuf[5] = hex[c & 0x0F];
				ubuf[6] = '\0';
				rep = ubuf;
				rep_len = 6;
			}
			break;
		}

		if (rep) {
			if (i > seg && hw_buf_append(out, s + seg, i - seg) != 0) return -1;
			if (hw_buf_append(out, rep, rep_len) != 0) return -1;
			seg = i + 1;
		}
	}
	if (len > seg && hw_buf_append(out, s + seg, len - seg) != 0) return -1;
	return 0;
}

// ---- Initialization & device detection --------------------------------------------------------

void hw_rbx_ssr_ctx_init(hw_rbx_ssr_ctx *ctx) {
	if (!ctx) return;
	memset(ctx, 0, sizeof(*ctx));
	ctx->env.domain = "roblox.com";
	ctx->env.api_base = "/roblox";
	ctx->env.cdn_base = "";
	ctx->env.ws_base = "";
	ctx->env.locale = "en_us";
	ctx->env.country_code = "US";
	ctx->page.internal_page_name = "Home";
	ctx->page.route_path = "/";
	ctx->page.app_mode = "Roblox";
	ctx->page.retry_header_enabled = true;
	ctx->device.device_type = "computer";
	ctx->device.os_name = "unknown";
	ctx->device.is_desktop = true;
}

void hw_rbx_detect_device(const char *user_agent, hw_rbx_device_meta *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));
	out->device_type = "computer";
	out->os_name = "unknown";
	out->is_desktop = true;

	if (!user_agent || user_agent[0] == '\0') return;

	if (ascii_contains_ci(user_agent, "robloxapp") || ascii_contains_ci(user_agent, "roblox/") ||
	    ascii_contains_ci(user_agent, "robloxstudio") || ascii_contains_ci(user_agent, "robloxmobile")) {
		out->is_in_app = true;
	}

	if (ascii_contains_ci(user_agent, "xbox") || ascii_contains_ci(user_agent, "playstation") ||
	    ascii_contains_ci(user_agent, "nintendo")) {
		out->device_type = "console";
		out->os_name = "console";
		out->is_console = true;
		out->is_desktop = false;
		return;
	}

	if (ascii_contains_ci(user_agent, "ipad") ||
	    (ascii_contains_ci(user_agent, "android") && !ascii_contains_ci(user_agent, "mobile"))) {
		out->device_type = "tablet";
		out->os_name = ascii_contains_ci(user_agent, "ipad") ? "ios" : "android";
		out->is_tablet = true;
		out->is_touch = true;
		out->is_desktop = false;
		return;
	}

	if (ascii_contains_ci(user_agent, "iphone") || ascii_contains_ci(user_agent, "ipod") ||
	    ascii_contains_ci(user_agent, "mobile") || ascii_contains_ci(user_agent, "roblox/ios")) {
		out->device_type = "phone";
		out->is_phone = true;
		out->is_touch = true;
		out->is_desktop = false;
		if (ascii_contains_ci(user_agent, "iphone") || ascii_contains_ci(user_agent, "ipod") ||
		    ascii_contains_ci(user_agent, "roblox/ios")) {
			out->os_name = "ios";
		} else if (ascii_contains_ci(user_agent, "android")) {
			out->os_name = "android";
		} else if (ascii_contains_ci(user_agent, "windows")) {
			out->os_name = "windows";
		}
		return;
	}

	if (ascii_contains_ci(user_agent, "windows") || ascii_contains_ci(user_agent, "wininet")) {
		out->os_name = "windows";
	} else if (ascii_contains_ci(user_agent, "mac os x") || ascii_contains_ci(user_agent, "macintosh") ||
	           ascii_contains_ci(user_agent, "darwin")) {
		out->os_name = "macos";
	} else if (ascii_contains_ci(user_agent, "cros")) {
		out->os_name = "chromeos";
	} else if (ascii_contains_ci(user_agent, "linux")) {
		out->os_name = "linux";
	}
}

// ---- Default bundle dependency graph ----------------------------------------------------------

static const hw_rbx_bundle_dep BASE_BUNDLES[] = {
    {
        .name = "ShellRuntime",
        .src = "/assets/rbx-shell.js",
        .type = "js",
        .deps = {NULL},
        .dep_count = 0,
        .critical = true,
        .lazy = false,
    },
    {
        .name = "ShellCss",
        .src = "/assets/rbx-shell.css",
        .type = "css",
        .deps = {NULL},
        .dep_count = 0,
        .critical = true,
        .lazy = false,
    },
};

static const hw_rbx_bundle_dep PAGE_HOME_BUNDLE = {
    .name = "HomePage",
    .src = "/assets/page-home.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_CHARTS_BUNDLE = {
    .name = "ChartsPage",
    .src = "/assets/page-charts.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_CATALOG_BUNDLE = {
    .name = "CatalogPage",
    .src = "/assets/page-catalog.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_GAME_DETAIL_BUNDLE = {
    .name = "GameDetailPage",
    .src = "/assets/page-game-detail.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_WASM_PLAYER_BUNDLE = {
    .name = "WasmPlayerIsland",
    .src = "/assets/island-wasm-player.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = false,
    .lazy = true,
};

static const hw_rbx_bundle_dep PAGE_AVATAR_3D_BUNDLE = {
    .name = "Avatar3DIsland",
    .src = "/assets/island-avatar-3d.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = false,
    .lazy = true,
};

static const hw_rbx_bundle_dep PAGE_PROFILE_BUNDLE = {
    .name = "ProfilePage",
    .src = "/assets/page-profile.js",
    .type = "js",
    .deps = {"ShellRuntime", "Avatar3DIsland"},
    .dep_count = 2,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_COMMUNITIES_BUNDLE = {
    .name = "CommunitiesPage",
    .src = "/assets/page-communities.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_ADMIN_BUNDLE = {
    .name = "AdminPage",
    .src = "/assets/page-admin.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

static const hw_rbx_bundle_dep PAGE_STUDIO_BUNDLE = {
    .name = "StudioPage",
    .src = "/assets/page-studio.js",
    .type = "js",
    .deps = {"ShellRuntime"},
    .dep_count = 1,
    .critical = true,
    .lazy = false,
};

size_t hw_rbx_default_page_bundles(const char *internal_page_name, hw_rbx_bundle_dep *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	size_t n = 0;

	for (size_t i = 0; i < sizeof(BASE_BUNDLES) / sizeof(BASE_BUNDLES[0]) && n < max_out; i++) {
		out[n++] = BASE_BUNDLES[i];
	}
	if (!internal_page_name || internal_page_name[0] == '\0') return n;

	if (strcasecmp(internal_page_name, "Home") == 0) {
		if (n < max_out) out[n++] = PAGE_HOME_BUNDLE;
	} else if (strcasecmp(internal_page_name, "GameCarousel") == 0 || strcasecmp(internal_page_name, "Charts") == 0 ||
	           strcasecmp(internal_page_name, "Discover") == 0 || strcasecmp(internal_page_name, "Games") == 0) {
		if (n < max_out) out[n++] = PAGE_CHARTS_BUNDLE;
	} else if (strcasecmp(internal_page_name, "Catalog") == 0 || strcasecmp(internal_page_name, "Marketplace") == 0 ||
	           strcasecmp(internal_page_name, "AvatarShop") == 0) {
		if (n < max_out) out[n++] = PAGE_CATALOG_BUNDLE;
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
	} else if (strcasecmp(internal_page_name, "GameDetail") == 0 ||
	           strcasecmp(internal_page_name, "ExperienceDetail") == 0 ||
	           strcasecmp(internal_page_name, "PlaceDetail") == 0) {
		if (n < max_out) out[n++] = PAGE_GAME_DETAIL_BUNDLE;
		if (n < max_out) out[n++] = PAGE_WASM_PLAYER_BUNDLE;
	} else if (strcasecmp(internal_page_name, "Profile") == 0) {
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
		if (n < max_out) out[n++] = PAGE_PROFILE_BUNDLE;
	} else if (strcasecmp(internal_page_name, "Avatar") == 0) {
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
	} else if (strcasecmp(internal_page_name, "GroupSearch") == 0 ||
	           strcasecmp(internal_page_name, "Communities") == 0 || strcasecmp(internal_page_name, "Groups") == 0) {
		if (n < max_out) out[n++] = PAGE_COMMUNITIES_BUNDLE;
	} else if (strcasecmp(internal_page_name, "Admin") == 0) {
		if (n < max_out) out[n++] = PAGE_ADMIN_BUNDLE;
	} else if (strcasecmp(internal_page_name, "Studio") == 0 || strcasecmp(internal_page_name, "Create") == 0 ||
	           strcasecmp(internal_page_name, "Creator") == 0) {
		if (n < max_out) out[n++] = PAGE_STUDIO_BUNDLE;
	}
	return n;
}

// ---- <meta> tag rendering ---------------------------------------------------------------------

int hw_rbx_render_meta_tags(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out) {
		errno = EINVAL;
		return -1;
	}

	// 1. user-data
	if (ctx->user.is_authenticated) {
		if (BUF_LIT(out, "<meta name=\"user-data\" data-authenticated=\"true\"") != 0) return -1;
		if (buf_put_attr_u64(out, "data-userid", ctx->user.user_id) != 0) return -1;
		if (buf_put_attr(out, "data-name", str_or(ctx->user.name, "")) != 0) return -1;
		if (buf_put_attr(out, "data-displayname", str_or(ctx->user.display_name, str_or(ctx->user.name, ""))) != 0) {
			return -1;
		}
		if (buf_put_attr_bool(out, "data-isunder13", ctx->user.is_under13) != 0) return -1;
		if (buf_put_attr_bool(out, "data-ispremiumuser", ctx->user.is_premium) != 0) return -1;
		if (buf_put_attr_bool(out, "data-isadmin", ctx->user.is_admin) != 0) return -1;
		if (ctx->user.created_iso && ctx->user.created_iso[0] != '\0') {
			if (buf_put_attr(out, "data-created", ctx->user.created_iso) != 0) return -1;
		}
		if (BUF_LIT(out, ">\n") != 0) return -1;
	} else {
		if (BUF_LIT(out, "<meta name=\"user-data\" data-authenticated=\"false\">\n") != 0) return -1;
	}

	// 2. environment-meta
	if (BUF_LIT(out, "<meta name=\"environment-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-domain", str_or(ctx->env.domain, "roblox.com")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-testing-site", ctx->env.is_testing_site) != 0) return -1;
	if (BUF_LIT(out, ">\n") != 0) return -1;

	// 3. page-meta
	if (BUF_LIT(out, "<meta name=\"page-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-internal-page-name", str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (buf_put_attr(out, "data-route", str_or(ctx->page.route_path, "/")) != 0) return -1;
	if (BUF_LIT(out, ">\n") != 0) return -1;

	// 4. device-meta
	if (BUF_LIT(out, "<meta name=\"device-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-device-type", str_or(ctx->device.device_type, "computer")) != 0) return -1;
	if (buf_put_attr(out, "data-operating-system", str_or(ctx->device.os_name, "unknown")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-in-app", ctx->device.is_in_app) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-desktop", ctx->device.is_desktop) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-phone", ctx->device.is_phone) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-tablet", ctx->device.is_tablet) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-console", ctx->device.is_console) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-touch", ctx->device.is_touch) != 0) return -1;
	if (BUF_LIT(out, ">\n") != 0) return -1;

	// 5. locale-data & core-content-data
	if (BUF_LIT(out, "<meta name=\"locale-data\"") != 0) return -1;
	if (buf_put_attr(out, "data-language-code", str_or(ctx->env.locale, "en_us")) != 0) return -1;
	if (buf_put_attr(out, "data-country-code", str_or(ctx->env.country_code, "US")) != 0) return -1;
	if (BUF_LIT(out, ">\n") != 0) return -1;

	if (BUF_LIT(out, "<meta name=\"core-content-data\"") != 0) return -1;
	if (buf_put_attr(out, "data-app-mode", str_or(ctx->page.app_mode, "Roblox")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-retry-header-enabled", ctx->page.retry_header_enabled) != 0) return -1;
	if (BUF_LIT(out, ">\n") != 0) return -1;

	// 6. csrf-token (only emitted when provided)
	if (ctx->csrf_token && ctx->csrf_token[0] != '\0') {
		if (BUF_LIT(out, "<meta name=\"csrf-token\"") != 0) return -1;
		if (buf_put_attr(out, "data-token", ctx->csrf_token) != 0) return -1;
		if (BUF_LIT(out, ">\n") != 0) return -1;
	}

	return 0;
}

// ---- JSON manifest & bootstrap serializer -----------------------------------------------------

static bool json_escape_api_fast(const char *api, size_t api_len, char *dst, size_t dst_cap, size_t *out_len) {
	size_t pos = 0;
	for (size_t i = 0; i < api_len; i++) {
		unsigned char c = (unsigned char)api[i];
		if (c == '/') {
			if (pos + 2 > dst_cap) return false;
			dst[pos++] = '\\';
			dst[pos++] = '/';
		} else if (!JSON_ESC_LUT[c]) {
			if (pos + 1 > dst_cap) return false;
			dst[pos++] = (char)c;
		} else {
			return false;
		}
	}
	*out_len = pos;
	return true;
}

static int render_env_urls_json(const hw_rbx_env_meta *env, hw_buf *out) {
	const char *api = str_or(env->api_base, "/roblox");
	size_t api_len = strlen(api);
	while (api_len > 0 && api[api_len - 1] == '/') api_len--;
	const char *cdn = str_or(env->cdn_base, "");
	const char *ws = str_or(env->ws_base, "");
	const char *domain = str_or(env->domain, "roblox.com");

	// Pre-escape the normalized API base once (zero-malloc stack fast path for typical URLs).
	char api_stack[256];
	hw_buf api_esc;
	bool used_heap = false;
	const uint8_t *ae = NULL;
	size_t ae_len = 0;
	if (api_len > 0) {
		if (json_escape_api_fast(api, api_len, api_stack, sizeof(api_stack), &ae_len)) {
			ae = (const uint8_t *)api_stack;
		} else {
			hw_buf_init(&api_esc);
			if (hw_rbx_json_escape(&api_esc, api, api_len) != 0) {
				hw_buf_free(&api_esc);
				return -1;
			}
			used_heap = true;
			ae = hw_buf_head(&api_esc);
			ae_len = hw_buf_avail(&api_esc);
		}
	}

	int rc = 0;
	if (BUF_LIT(out, "{\"domain\":") != 0 || buf_put_json_str(out, domain) != 0 ||
	    BUF_LIT(out, ",\"apiBase\":") != 0 || buf_put_json_str(out, api) != 0 ||
	    BUF_LIT(out, ",\"cdnBase\":") != 0 || buf_put_json_str(out, cdn) != 0 ||
	    BUF_LIT(out, ",\"wsBase\":") != 0 || buf_put_json_str(out, ws) != 0) {
		rc = -1;
		goto done;
	}

	static const struct {
		const char *key;
		size_t key_len;
		const char *path;
		size_t path_len;
	} endpoints[] = {
	    {"omniBundleUrl", 13, "\\/omni-bundle", 13},
	    {"gamesApi", 8, "\\/games", 7},
	    {"gameJoinApi", 11, "\\/gamejoin", 10},
	    {"catalogApi", 10, "\\/catalog", 9},
	    {"assetDeliveryApi", 16, "\\/assetdelivery", 15},
	    {"thumbnailsApi", 13, "\\/thumbnails", 12},
	    {"usersApi", 8, "\\/users", 7},
	    {"authApi", 7, "\\/auth", 6},
	    {"avatarApi", 9, "\\/avatar", 8},
	    {"economyApi", 10, "\\/economy", 9},
	    {"marketplaceApi", 14, "\\/marketplace", 13},
	    {"friendsApi", 10, "\\/friends", 9},
	    {"groupsApi", 9, "\\/groups", 8},
	    {"presenceApi", 11, "\\/presence", 10},
	    {"badgesApi", 9, "\\/badges", 8},
	    {"inventoryApi", 12, "\\/inventory", 11},
	    {"developApi", 10, "\\/develop", 9},
	    {"publishApi", 10, "\\/publish", 9},
	    {"textFilterApi", 13, "\\/textfilter", 12},
	    {"voiceApi", 8, "\\/voice", 7},
	    {"chatWsUrl", 9, "\\/chat\\/ws", 10},
	};

	for (size_t i = 0; i < sizeof(endpoints) / sizeof(endpoints[0]); i++) {
		if (BUF_LIT(out, ",\"") != 0 || hw_buf_append(out, endpoints[i].key, endpoints[i].key_len) != 0 ||
		    BUF_LIT(out, "\":\"") != 0 || (ae_len > 0 && hw_buf_append(out, ae, ae_len) != 0) ||
		    hw_buf_append(out, endpoints[i].path, endpoints[i].path_len) != 0 ||
		    hw_buf_append_u8(out, '"') != 0) {
			rc = -1;
			goto done;
		}
	}
	if (hw_buf_append_u8(out, '}') != 0) rc = -1;

done:
	if (used_heap) hw_buf_free(&api_esc);
	return rc;
}

static bool bundle_src_is_safe(const char *src) {
	if (!src || src[0] == '\0') return false;
	// Skip leading C0 controls and space (browsers strip them before scheme parsing).
	while (*src != '\0' && (unsigned char)*src <= 0x20) src++;
	if (*src == '\0') return false;
	if (strncasecmp(src, "javascript:", 11) == 0 || strncasecmp(src, "data:", 5) == 0 ||
	    strncasecmp(src, "vbscript:", 9) == 0 || strncasecmp(src, "blob:", 5) == 0 ||
	    strncasecmp(src, "file:", 5) == 0) {
		return false;
	}
	return true;
}

static bool bundle_name_seen(const hw_rbx_bundle_dep *bundles, size_t idx, const char *name) {
	for (size_t k = 0; k < idx; k++) {
		if (bundles[k].name && bundle_src_is_safe(bundles[k].src) && strcmp(bundles[k].name, name) == 0) {
			return true;
		}
	}
	return false;
}

static int render_bundles_map_json(const hw_rbx_bundle_dep *bundles, size_t count, hw_buf *out) {
	if (hw_buf_append_u8(out, '{') != 0) return -1;
	size_t emitted_bundles = 0;
	for (size_t i = 0; i < count; i++) {
		const hw_rbx_bundle_dep *b = &bundles[i];
		if (!b->name || b->name[0] == '\0' || !bundle_src_is_safe(b->src)) continue;
		if (bundle_name_seen(bundles, i, b->name)) continue;
		if (emitted_bundles > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
		emitted_bundles++;
		if (buf_put_json_str(out, b->name) != 0) return -1;
		if (BUF_LIT(out, ":{\"src\":") != 0) return -1;
		if (buf_put_json_str(out, b->src) != 0) return -1;
		if (BUF_LIT(out, ",\"type\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(b->type, "js")) != 0) return -1;
		if (BUF_LIT(out, ",\"critical\":") != 0) return -1;
		if (buf_put_bool(out, b->critical) != 0) return -1;
		if (BUF_LIT(out, ",\"lazy\":") != 0) return -1;
		if (buf_put_bool(out, b->lazy) != 0) return -1;
		if (b->integrity && b->integrity[0] != '\0') {
			if (BUF_LIT(out, ",\"integrity\":") != 0) return -1;
			if (buf_put_json_str(out, b->integrity) != 0) return -1;
		}
		if (BUF_LIT(out, ",\"deps\":[") != 0) return -1;
		size_t emitted = 0;
		for (size_t j = 0; j < b->dep_count && j < HW_RBX_MAX_BUNDLE_DEPS; j++) {
			if (!b->deps[j] || b->deps[j][0] == '\0') continue;
			bool dup_dep = false;
			for (size_t k = 0; k < j; k++) {
				if (b->deps[k] && strcmp(b->deps[k], b->deps[j]) == 0) {
					dup_dep = true;
					break;
				}
			}
			if (dup_dep) continue;
			if (emitted > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
			if (buf_put_json_str(out, b->deps[j]) != 0) return -1;
			emitted++;
		}
		if (BUF_LIT(out, "]}") != 0) return -1;
	}
	return hw_buf_append_u8(out, '}');
}

int hw_rbx_render_bundle_manifest_json(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out) {
		errno = EINVAL;
		return -1;
	}
	hw_rbx_bundle_dep defaults[HW_RBX_MAX_PAGE_BUNDLES];
	const hw_rbx_bundle_dep *bundles = ctx->bundles;
	size_t bundle_count = ctx->bundle_count;
	if (!bundles || bundle_count == 0) {
		bundle_count = hw_rbx_default_page_bundles(ctx->page.internal_page_name, defaults, HW_RBX_MAX_PAGE_BUNDLES);
		bundles = defaults;
	}

	if (BUF_LIT(out, "{\"page\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (BUF_LIT(out, ",\"environmentUrls\":") != 0) return -1;
	if (render_env_urls_json(&ctx->env, out) != 0) return -1;
	if (BUF_LIT(out, ",\"bundles\":") != 0) return -1;
	if (render_bundles_map_json(bundles, bundle_count, out) != 0) return -1;
	return hw_buf_append_u8(out, '}');
}

static int render_bootstrap_json(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	hw_rbx_bundle_dep defaults[HW_RBX_MAX_PAGE_BUNDLES];
	const hw_rbx_bundle_dep *bundles = ctx->bundles;
	size_t bundle_count = ctx->bundle_count;
	if (!bundles || bundle_count == 0) {
		bundle_count = hw_rbx_default_page_bundles(ctx->page.internal_page_name, defaults, HW_RBX_MAX_PAGE_BUNDLES);
		bundles = defaults;
	}

	if (BUF_LIT(out, "{\"version\":1,\"requestId\":") != 0) return -1;
	if (buf_put_u64(out, ctx->request_id) != 0) return -1;

	// user
	if (BUF_LIT(out, ",\"user\":") != 0) return -1;
	if (ctx->user.is_authenticated) {
		if (BUF_LIT(out, "{\"userId\":") != 0) return -1;
		if (buf_put_u64(out, ctx->user.user_id) != 0) return -1;
		if (BUF_LIT(out, ",\"name\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.name, "")) != 0) return -1;
		if (BUF_LIT(out, ",\"displayName\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.display_name, str_or(ctx->user.name, ""))) != 0) return -1;
		if (BUF_LIT(out, ",\"isAuthenticated\":true,\"isUnder13\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_under13) != 0) return -1;
		if (BUF_LIT(out, ",\"isPremium\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_premium) != 0) return -1;
		if (BUF_LIT(out, ",\"isAdmin\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_admin) != 0) return -1;
		if (BUF_LIT(out, ",\"created\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.created_iso, "")) != 0) return -1;
		if (hw_buf_append_u8(out, '}') != 0) return -1;
	} else {
		if (BUF_LIT(out, "null") != 0) return -1;
	}

	// environment
	if (BUF_LIT(out, ",\"environment\":{\"domain\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.domain, "roblox.com")) != 0) return -1;
	if (BUF_LIT(out, ",\"isTestingSite\":") != 0) return -1;
	if (buf_put_bool(out, ctx->env.is_testing_site) != 0) return -1;
	if (BUF_LIT(out, ",\"locale\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.locale, "en_us")) != 0) return -1;
	if (BUF_LIT(out, ",\"countryCode\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.country_code, "US")) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// environmentUrls
	if (BUF_LIT(out, ",\"environmentUrls\":") != 0) return -1;
	if (render_env_urls_json(&ctx->env, out) != 0) return -1;

	// page
	if (BUF_LIT(out, ",\"page\":{\"internalPageName\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (BUF_LIT(out, ",\"route\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.route_path, "/")) != 0) return -1;
	if (BUF_LIT(out, ",\"title\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.title, "")) != 0) return -1;
	if (BUF_LIT(out, ",\"appMode\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.app_mode, "Roblox")) != 0) return -1;
	if (BUF_LIT(out, ",\"retryHeaderEnabled\":") != 0) return -1;
	if (buf_put_bool(out, ctx->page.retry_header_enabled) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// device
	if (BUF_LIT(out, ",\"device\":{\"deviceType\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->device.device_type, "computer")) != 0) return -1;
	if (BUF_LIT(out, ",\"operatingSystem\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->device.os_name, "unknown")) != 0) return -1;
	if (BUF_LIT(out, ",\"isInApp\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_in_app) != 0) return -1;
	if (BUF_LIT(out, ",\"isDesktop\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_desktop) != 0) return -1;
	if (BUF_LIT(out, ",\"isPhone\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_phone) != 0) return -1;
	if (BUF_LIT(out, ",\"isTablet\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_tablet) != 0) return -1;
	if (BUF_LIT(out, ",\"isConsole\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_console) != 0) return -1;
	if (BUF_LIT(out, ",\"isTouch\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_touch) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// csrfToken
	if (BUF_LIT(out, ",\"csrfToken\":") != 0) return -1;
	if (ctx->csrf_token && ctx->csrf_token[0] != '\0') {
		if (buf_put_json_str(out, ctx->csrf_token) != 0) return -1;
	} else {
		if (BUF_LIT(out, "null") != 0) return -1;
	}

	// bundles
	if (BUF_LIT(out, ",\"bundles\":") != 0) return -1;
	if (render_bundles_map_json(bundles, bundle_count, out) != 0) return -1;
	return hw_buf_append_u8(out, '}');
}

int hw_rbx_render_bootstrap_script(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out) {
		errno = EINVAL;
		return -1;
	}
	if (BUF_LIT(out, "<script id=\"rbx-bootstrap\">window.__ROBLOX_BOOTSTRAP__=") != 0) return -1;
	if (render_bootstrap_json(ctx, out) != 0) return -1;
	return BUF_LIT(out, ";</script>\n");
}

// ---- Optional <link>/<script> bundle tags & single-pass </head> injection ---------------------

static int render_bundle_tags(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	hw_rbx_bundle_dep defaults[HW_RBX_MAX_PAGE_BUNDLES];
	const hw_rbx_bundle_dep *bundles = ctx->bundles;
	size_t bundle_count = ctx->bundle_count;
	if (!bundles || bundle_count == 0) {
		bundle_count = hw_rbx_default_page_bundles(ctx->page.internal_page_name, defaults, HW_RBX_MAX_PAGE_BUNDLES);
		bundles = defaults;
	}

	for (size_t i = 0; i < bundle_count; i++) {
		const hw_rbx_bundle_dep *b = &bundles[i];
		if (!b->name || b->name[0] == '\0' || !bundle_src_is_safe(b->src) || b->lazy) continue;
		if (bundle_name_seen(bundles, i, b->name)) continue;
		const char *type = str_or(b->type, "js");
		if (strcasecmp(type, "css") == 0) {
			if (BUF_LIT(out, "<link rel=\"stylesheet\"") != 0) return -1;
			if (buf_put_attr(out, "data-bundlename", b->name) != 0) return -1;
			if (buf_put_attr(out, "href", b->src) != 0) return -1;
			if (b->integrity && b->integrity[0] != '\0') {
				if (buf_put_attr(out, "integrity", b->integrity) != 0) return -1;
				if (buf_put_attr(out, "crossorigin", "anonymous") != 0) return -1;
			}
			if (BUF_LIT(out, ">\n") != 0) return -1;
		} else {
			if (BUF_LIT(out, "<script type=\"module\"") != 0) return -1;
			if (buf_put_attr(out, "data-bundlename", b->name) != 0) return -1;
			if (buf_put_attr(out, "src", b->src) != 0) return -1;
			if (b->integrity && b->integrity[0] != '\0') {
				if (buf_put_attr(out, "integrity", b->integrity) != 0) return -1;
				if (buf_put_attr(out, "crossorigin", "anonymous") != 0) return -1;
			}
			if (BUF_LIT(out, "></script>\n") != 0) return -1;
		}
	}
	return 0;
}

static bool tag_name_eq_ci(const char *p, size_t rem, const char *name, size_t nlen) {
	if (rem <= nlen) return false;
	for (size_t i = 0; i < nlen; i++) {
		if (tolower((unsigned char)p[i]) != name[i]) return false;
	}
	char next = p[nlen];
	return next == '>' || next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '/';
}

static size_t skip_raw_text_element(const char *html, size_t len, size_t start, const char *tag, size_t tlen) {
	// Advance past the opening tag '>' respecting quoted attribute values.
	size_t p = start;
	char quote = '\0';
	while (p < len) {
		char c = html[p];
		if (quote != '\0') {
			if (c == quote) quote = '\0';
		} else if (c == '"' || c == '\'') {
			quote = c;
		} else if (c == '>') {
			break;
		}
		p++;
	}
	if (p >= len) return len;
	size_t j = p + 1;
	while (j + tlen + 3 <= len) {
		const char *lt = memchr(html + j, '<', len - j);
		if (!lt) return len;
		j = (size_t)(lt - html);
		if (j + tlen + 3 <= len && html[j + 1] == '/' && tag_name_eq_ci(html + j + 2, len - (j + 2), tag, tlen)) {
			const char *close_gt = memchr(html + j + 2 + tlen, '>', len - (j + 2 + tlen));
			return close_gt ? (size_t)(close_gt - html) + 1 : len;
		}
		j++;
	}
	return len;
}

static size_t find_close_head(const char *html, size_t len) {
	if (len < 7) return len;
	size_t i = 0;
	while (i + 7 <= len) {
		const char *lt = memchr(html + i, '<', len - i);
		if (!lt) return len;
		i = (size_t)(lt - html);
		if (i + 4 <= len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
			// Skip HTML comment (including HTML5 abrupt-closing <!--> and <!--->) so
			// commented-out </head> is ignored.
			if (i + 5 <= len && html[i + 4] == '>') {
				i += 5;
				continue;
			}
			if (i + 6 <= len && html[i + 4] == '-' && html[i + 5] == '>') {
				i += 6;
				continue;
			}
			size_t j = i + 4;
			bool closed = false;
			while (j + 3 <= len) {
				const char *dash = memchr(html + j, '-', len - j);
				if (!dash) return len;
				j = (size_t)(dash - html);
				if (j + 3 <= len && html[j + 1] == '-' && html[j + 2] == '>') {
					i = j + 3;
					closed = true;
					break;
				}
				j++;
			}
			if (!closed) return len;
			continue;
		}
		if (i + 7 <= len && html[i + 1] == '/' && tolower((unsigned char)html[i + 2]) == 'h' &&
		    tolower((unsigned char)html[i + 3]) == 'e' && tolower((unsigned char)html[i + 4]) == 'a' &&
		    tolower((unsigned char)html[i + 5]) == 'd') {
			size_t k = i + 6;
			while (k < len && (html[k] == ' ' || html[k] == '\t' || html[k] == '\r' || html[k] == '\n')) k++;
			if (k < len && html[k] == '>') return i;
		}
		// Skip raw-text / escapable-raw-text elements so literal "</head>" inside <script>,
		// <style>, or <title> cannot trigger premature injection.
		if (i + 2 < len && html[i + 1] != '/') {
			size_t rem = len - (i + 1);
			if (tag_name_eq_ci(html + i + 1, rem, "script", 6)) {
				i = skip_raw_text_element(html, len, i + 7, "script", 6);
				continue;
			}
			if (tag_name_eq_ci(html + i + 1, rem, "style", 5)) {
				i = skip_raw_text_element(html, len, i + 6, "style", 5);
				continue;
			}
			if (tag_name_eq_ci(html + i + 1, rem, "title", 5)) {
				i = skip_raw_text_element(html, len, i + 6, "title", 5);
				continue;
			}
		}
		i++;
	}
	return len;
}

int hw_rbx_inject_head(const char *html, size_t html_len, const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out || (!html && html_len > 0)) {
		errno = EINVAL;
		return -1;
	}

	// Single upfront reservation keeps typical per-request injection to one allocation.
	if (html_len > SIZE_MAX - 4096) {
		errno = EOVERFLOW;
		return -1;
	}
	if (hw_buf_reserve(out, html_len + 4096) != 0) return -1;

	size_t pos = find_close_head(html, html_len);
	if (pos < html_len) {
		if (hw_buf_append(out, html, pos) != 0) return -1;
		if (hw_rbx_render_meta_tags(ctx, out) != 0) return -1;
		if (ctx->emit_bundle_tags && render_bundle_tags(ctx, out) != 0) return -1;
		if (hw_rbx_render_bootstrap_script(ctx, out) != 0) return -1;
		if (hw_buf_append(out, html + pos, html_len - pos) != 0) return -1;
		return 0;
	}

	size_t bom = 0;
	if (html_len >= 3 && (unsigned char)html[0] == 0xEF && (unsigned char)html[1] == 0xBB &&
	    (unsigned char)html[2] == 0xBF) {
		bom = 3;
		if (hw_buf_append(out, html, 3) != 0) return -1;
	}
	if (hw_rbx_render_meta_tags(ctx, out) != 0) return -1;
	if (ctx->emit_bundle_tags && render_bundle_tags(ctx, out) != 0) return -1;
	if (hw_rbx_render_bootstrap_script(ctx, out) != 0) return -1;
	if (html_len > bom && hw_buf_append(out, html + bom, html_len - bom) != 0) return -1;
	return 0;
}

// ---- Optional holyWisp app module -------------------------------------------------------------

static const char *find_req_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (hn && strcasecmp(hn, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static int hex_nibble(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

static void extract_query_param(const char *query, const char *key, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	dst[0] = '\0';
	if (!query || !key || key[0] == '\0') return;
	if (*query == '?') query++;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p != '\0' && *p != '#') {
		const char *end = p;
		while (*end != '\0' && *end != '&' && *end != '#') end++;
		size_t seg_len = (size_t)(end - p);
		if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			const char *val = p + klen + 1;
			size_t vlen = seg_len - klen - 1;
			size_t out_len = 0;
			for (size_t i = 0; i < vlen && out_len + 1 < cap; i++) {
				unsigned char ch = (unsigned char)val[i];
				if (ch == '+') {
					ch = ' ';
				} else if (ch == '%' && i + 2 < vlen) {
					int hi = hex_nibble(val[i + 1]);
					int lo = hex_nibble(val[i + 2]);
					if (hi >= 0 && lo >= 0) {
						ch = (unsigned char)((hi << 4) | lo);
						i += 2;
					}
				}
				if (ch < 0x20 || ch == 0x7F) continue;
				dst[out_len++] = (char)ch;
			}
			dst[out_len] = '\0';
			return;
		}
		if (*end != '&') break;
		p = end + 1;
	}
}

static void resp_add_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	size_t len = strlen(line);
	if (len >= HW_APP_MAX_HDR_LINE) return;
	char *dst = resp->extra_headers[resp->extra_header_count++];
	memcpy(dst, line, len);
	dst[len] = '\0';
}

static bool header_value_safe(const char *s, size_t max_len) {
	if (!s || s[0] == '\0') return false;
	size_t n = 0;
	for (; s[n] != '\0'; n++) {
		unsigned char c = (unsigned char)s[n];
		if (c < 0x20 || c == 0x7F) return false;
		if (n >= max_len) return false;
	}
	return n > 0;
}

static bool host_matches_suffix_ci(const char *host, size_t host_len, const char *suffix) {
	size_t slen = strlen(suffix);
	if (host_len < slen) return false;
	if (host_len > slen && host[host_len - slen - 1] != '.') return false;
	for (size_t i = 0; i < slen; i++) {
		if (tolower((unsigned char)host[host_len - slen + i]) != tolower((unsigned char)suffix[i])) return false;
	}
	return true;
}

static bool valid_port_suffix(const char *p) {
	if (*p == '\0') return true;
	if (*p != ':') return false;
	p++;
	if (*p == '\0' || *p == '0') return false;
	uint32_t port = 0;
	size_t digits = 0;
	for (; *p != '\0'; p++) {
		if (*p < '0' || *p > '9') return false;
		if (++digits > 5) return false;
		port = port * 10U + (uint32_t)(*p - '0');
	}
	return port >= 1U && port <= 65535U;
}

static bool sanitize_domain(const char *raw, char *dst, size_t cap) {
	if (!raw || !dst || cap < 2) return false;
	if (raw[0] == '[') {
		const char *rb = strchr(raw, ']');
		if (!rb || !valid_port_suffix(rb + 1)) return false;
		size_t n = (size_t)(rb - raw) + 1;
		if (n < 4 || n >= cap) return false;
		bool has_colon = false;
		for (size_t i = 1; i + 1 < n; i++) {
			unsigned char c = (unsigned char)raw[i];
			if (c == ':') has_colon = true;
			if (!isxdigit(c) && c != ':' && c != '.') return false;
		}
		if (!has_colon) return false;
		memcpy(dst, raw, n);
		dst[n] = '\0';
		return true;
	}
	size_t n = 0;
	size_t label_len = 0;
	const char *p = raw;
	for (; *p != '\0' && *p != ':'; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '.' || c == '-') {
			if (c == '.') {
				if (n == 0 || dst[n - 1] == '.' || dst[n - 1] == '-') return false;
				label_len = 0;
			} else {
				if (c == '-' && (n == 0 || dst[n - 1] == '.')) return false;
				if (++label_len > 63) return false;
			}
			if (n + 1 >= cap || n >= 253) return false;
			dst[n++] = (char)tolower(c);
		} else {
			return false;
		}
	}
	if (!valid_port_suffix(p)) return false;
	if (n == 0 || dst[n - 1] == '.' || dst[n - 1] == '-') return false;
	dst[n] = '\0';
	return true;
}

static bool origin_is_allowed(const char *origin, const char *req_host) {
	if (!header_value_safe(origin, 512)) return false;
	const char *p = NULL;
	bool is_https = false;
	if (strncasecmp(origin, "https://", 8) == 0) {
		p = origin + 8;
		is_https = true;
	} else if (strncasecmp(origin, "http://", 7) == 0) {
		p = origin + 7;
	} else {
		return false;
	}
	char host_buf[256];
	if (!sanitize_domain(p, host_buf, sizeof(host_buf))) return false;
	size_t host_len = strlen(host_buf);

	// Require HTTPS for production Roblox/edge origins to prevent plaintext CORS credential downgrade.
	if (is_https && (host_matches_suffix_ci(host_buf, host_len, "roblox.com") ||
	                 host_matches_suffix_ci(host_buf, host_len, "rbxcdn.com") ||
	                 host_matches_suffix_ci(host_buf, host_len, "fracit.al"))) {
		return true;
	}
	if (strcmp(host_buf, "localhost") == 0 || strcmp(host_buf, "127.0.0.1") == 0 || strcmp(host_buf, "[::1]") == 0) {
		return true;
	}
	if (req_host && req_host[0] != '\0') {
		char req_host_buf[256];
		if (sanitize_domain(req_host, req_host_buf, sizeof(req_host_buf)) && strcmp(host_buf, req_host_buf) == 0) {
			return true;
		}
	}
	return false;
}

static void apply_framework_headers(const hw_app_http_req *req, hw_app_http_resp *resp, bool is_preflight,
                                    bool vary_cookie) {
	const char *origin = find_req_header(req, "Origin");
	const char *req_host = (req->host && req->host[0] != '\0') ? req->host : find_req_header(req, "Host");
	if (origin && origin_is_allowed(origin, req_host) && resp->extra_header_count < HW_APP_MAX_HEADERS) {
		int n = snprintf(resp->extra_headers[resp->extra_header_count], HW_APP_MAX_HDR_LINE,
		                 "Access-Control-Allow-Origin: %s", origin);
		if (n >= 0 && (size_t)n < HW_APP_MAX_HDR_LINE) {
			resp->extra_header_count++;
			resp_add_header(resp, "Access-Control-Allow-Credentials: true");
			if (!is_preflight) {
				resp_add_header(resp, "Access-Control-Expose-Headers: X-Request-Id, X-CSRF-TOKEN");
			}
		}
	}
	if (is_preflight) {
		resp_add_header(resp, "Access-Control-Allow-Methods: GET, HEAD, OPTIONS");
		resp_add_header(resp, "Access-Control-Allow-Headers: Content-Type, Authorization, X-CSRF-TOKEN, "
		                      "Roblox-Place-Id, Roblox-Universe-Id, Roblox-Studio-Version, Roblox-Session-Id");
		resp_add_header(resp, "Access-Control-Max-Age: 86400");
		resp_add_header(resp, "Vary: Origin, Access-Control-Request-Method, Access-Control-Request-Headers");
	} else if (vary_cookie) {
		resp_add_header(resp, "Vary: Origin, User-Agent, Accept-Language, Cookie");
	} else {
		resp_add_header(resp, "Vary: Origin, User-Agent");
	}
	resp_add_header(resp, "X-Content-Type-Options: nosniff");
	resp_add_header(resp, "X-Frame-Options: SAMEORIGIN");
	resp_add_header(resp, "Referrer-Policy: strict-origin-when-cross-origin");
}

static bool path_matches_endpoint(const char *path, const char *endpoint) {
	size_t elen = strlen(endpoint);
	if (strncmp(path, endpoint, elen) != 0) return false;
	return path[elen] == '\0' || (path[elen] == '/' && path[elen + 1] == '\0');
}

typedef struct rbx_framework_state {
	hw_app_pg_pool *pg;
	_Atomic uint64_t next_request_id;
} rbx_framework_state;

static void *framework_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	rbx_framework_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap > 0) snprintf(err, err_cap, "roblox_framework: out of memory");
		return NULL;
	}
	st->pg = host ? host->pg : NULL;
	atomic_init(&st->next_request_id, 1);
	return st;
}

static void framework_destroy(void *inst) {
	free(inst);
}

static bool sanitize_locale(const char *raw, char *dst, size_t cap) {
	if (!raw || !dst || cap < 3) return false;
	while (*raw == ' ' || *raw == '\t') raw++;
	size_t n = 0;
	bool seen_sep = false;
	for (const char *p = raw; *p != '\0' && *p != ',' && *p != ';' && *p != ' '; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalpha(c) || (seen_sep && isdigit(c))) {
			if (n + 1 >= cap) return false;
			dst[n++] = (char)tolower(c);
		} else if (c == '-' || c == '_') {
			if (n < 2 || dst[n - 1] == '_' || n + 1 >= cap) return false;
			dst[n++] = '_';
			seen_sep = true;
		} else {
			return false;
		}
	}
	if (n < 2 || dst[n - 1] == '_') return false;
	dst[n] = '\0';
	return true;
}

static bool sanitize_country(const char *raw, char dst[3]) {
	if (!raw) return false;
	while (*raw == ' ' || *raw == '\t') raw++;
	if (!isalpha((unsigned char)raw[0]) || !isalpha((unsigned char)raw[1])) return false;
	const char *tail = raw + 2;
	while (*tail == ' ' || *tail == '\t') tail++;
	if (*tail != '\0') return false;
	char a = (char)toupper((unsigned char)raw[0]);
	char b = (char)toupper((unsigned char)raw[1]);
	if ((a == 'X' && b == 'X') || (a == 'T' && b == '1')) return false;
	dst[0] = a;
	dst[1] = b;
	dst[2] = '\0';
	return true;
}

static bool domain_is_testing_site(const char *domain) {
	if (!domain || domain[0] == '\0') return false;
	size_t dlen = strlen(domain);
	if (strcmp(domain, "localhost") == 0 || strcmp(domain, "127.0.0.1") == 0 || strcmp(domain, "[::1]") == 0) {
		return true;
	}
	return host_matches_suffix_ci(domain, dlen, "robloxlabs.com") || ascii_contains_ci(domain, "sitetest") ||
	       ascii_contains_ci(domain, "gametest");
}

static uint64_t fnv1a_64(const uint8_t *data, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)data[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static bool etag_matches_if_none_match(const char *inm, const char *etag) {
	if (!inm || !etag || inm[0] == '\0') return false;
	size_t elen = strlen(etag);
	// Strip optional leading W/ from our etag for weak comparison per RFC 9110 §8.8.3.2.
	const char *e_core = (elen > 2 && etag[0] == 'W' && etag[1] == '/') ? etag + 2 : etag;
	size_t e_core_len = strlen(e_core);
	const char *p = inm;
	while (*p != '\0') {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (*p == '\0') break;
		const char *tok = p;
		bool in_quotes = false;
		while (*p != '\0' && (in_quotes || *p != ',')) {
			if (*p == '"') in_quotes = !in_quotes;
			p++;
		}
		const char *end = p;
		while (end > tok && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t tlen = (size_t)(end - tok);
		if (tlen == 1 && tok[0] == '*') return true;
		if (tlen > 2 && tok[0] == 'W' && tok[1] == '/') {
			tok += 2;
			tlen -= 2;
		}
		if (tlen == e_core_len && memcmp(tok, e_core, e_core_len) == 0) return true;
	}
	return false;
}

static bool route_is_safe_relative(const char *route) {
	if (!route || route[0] != '/') return false;
	if (route[1] == '/' || strchr(route, '\\') != NULL) return false;
	return true;
}

static int parse_q_milli(const char *s, const char *end) {
	// Parse optional ";q=0.xxx" parameter in [0..1000]. Default is 1000.
	while (s < end) {
		while (s < end && (*s == ';' || *s == ' ' || *s == '\t')) s++;
		if (s + 2 <= end && (s[0] == 'q' || s[0] == 'Q') && s[1] == '=') {
			const char *v = s + 2;
			if (v < end && *v == '1') {
				v++;
				if (v == end || *v == ';' || *v == ' ' || *v == '\t') return 1000;
				if (*v == '.') {
					v++;
					size_t frac = 0;
					while (v < end && *v == '0') {
						frac++;
						v++;
					}
					if (frac <= 3 && (v == end || *v == ';' || *v == ' ' || *v == '\t')) return 1000;
				}
				return 0;
			}
			if (v < end && *v == '0') {
				v++;
				if (v == end || *v == ';' || *v == ' ' || *v == '\t') return 0;
				if (*v != '.') return 0;
				v++;
				int q = 0;
				int scale = 100;
				size_t frac = 0;
				while (v < end && *v >= '0' && *v <= '9') {
					if (scale > 0) {
						q += (*v - '0') * scale;
						scale /= 10;
					}
					frac++;
					v++;
				}
				if (frac > 3 || (v < end && *v != ';' && *v != ' ' && *v != '\t')) return 0;
				return q;
			}
			return 0;
		}
		while (s < end && *s != ';') s++;
	}
	return 1000;
}

static bool negotiate_accept_language(const char *hdr, char *dst, size_t cap) {
	if (!hdr || !dst || cap < 3) return false;
	int best_q = 0;
	char best[24];
	best[0] = '\0';
	const char *p = hdr;
	while (*p != '\0') {
		const char *comma = strchr(p, ',');
		const char *end = comma ? comma : p + strlen(p);
		const char *semi = p;
		while (semi < end && *semi != ';') semi++;
		int q = (semi < end) ? parse_q_milli(semi, end) : 1000;
		if (q > best_q) {
			char cand[24];
			if (sanitize_locale(p, cand, sizeof(cand))) {
				best_q = q;
				snprintf(best, sizeof(best), "%s", cand);
			}
		}
		if (!comma) break;
		p = comma + 1;
	}
	if (best[0] == '\0') return false;
	size_t blen = strlen(best);
	if (blen + 1 > cap) return false;
	memcpy(dst, best, blen + 1);
	return true;
}

static bool cookie_has_name(const char *cookie, const char *name) {
	if (!cookie || !name || name[0] == '\0') return false;
	size_t nlen = strlen(name);
	const char *p = cookie;
	while (*p != '\0') {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (*p == '\0') break;
		if (strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			// Ensure non-empty, non-whitespace cookie value (not just "hw_roblox_sid= ;").
			const char *val = p + nlen + 1;
			while (*val == ' ' || *val == '\t') val++;
			if (*val != '\0' && *val != ';') return true;
		}
		const char *semi = strchr(p, ';');
		if (!semi) break;
		p = semi + 1;
	}
	return false;
}

static bool req_has_auth_credentials(const hw_app_http_req *req) {
	if (!req || !req->headers) return false;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		const char *hv = req->headers[i].value;
		if (!hn || !hv || hv[0] == '\0') continue;
		if (strcasecmp(hn, "Authorization") == 0) {
			const char *p = hv;
			while (*p == ' ' || *p == '\t') p++;
			if (*p != '\0') return true;
			continue;
		}
		if (strcasecmp(hn, "Cookie") == 0) {
			if (cookie_has_name(hv, HW_ROBLOX_SESSION_COOKIE) || cookie_has_name(hv, ".ROBLOSECURITY")) {
				return true;
			}
		}
	}
	return false;
}

static bool req_if_none_match_hits(const hw_app_http_req *req, const char *etag) {
	if (!req || !req->headers || !etag) return false;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		const char *hv = req->headers[i].value;
		if (!hn || !hv || hv[0] == '\0') continue;
		if (strcasecmp(hn, "If-None-Match") == 0 && etag_matches_if_none_match(hv, etag)) {
			return true;
		}
	}
	return false;
}

static void apply_client_hints(const hw_app_http_req *req, hw_rbx_device_meta *dev) {
	if (!req || !dev) return;
	const char *ch_mobile = find_req_header(req, "Sec-CH-UA-Mobile");
	if (ch_mobile) {
		while (*ch_mobile == ' ' || *ch_mobile == '\t') ch_mobile++;
		if (strncmp(ch_mobile, "?1", 2) == 0 &&
		    (ch_mobile[2] == '\0' || ch_mobile[2] == ' ' || ch_mobile[2] == '\t') && dev->is_desktop) {
			dev->device_type = "phone";
			dev->is_phone = true;
			dev->is_touch = true;
			dev->is_desktop = false;
		}
	}
	if (strcmp(dev->os_name, "unknown") == 0) {
		const char *ch_plat = find_req_header(req, "Sec-CH-UA-Platform");
		if (ch_plat) {
			if (ascii_contains_ci(ch_plat, "windows")) {
				dev->os_name = "windows";
			} else if (ascii_contains_ci(ch_plat, "macos")) {
				dev->os_name = "macos";
			} else if (ascii_contains_ci(ch_plat, "android")) {
				dev->os_name = "android";
			} else if (ascii_contains_ci(ch_plat, "ios")) {
				dev->os_name = "ios";
			} else if (ascii_contains_ci(ch_plat, "chrome os")) {
				dev->os_name = "chromeos";
			} else if (ascii_contains_ci(ch_plat, "linux")) {
				dev->os_name = "linux";
			}
		}
	}
}

static void format_iso8601_utc(int64_t unix_sec, char dst[32]) {
	dst[0] = '\0';
	if (unix_sec <= 0) return;
	time_t t = (time_t)unix_sec;
	struct tm tm_utc;
	if (!gmtime_r(&t, &tm_utc)) return;
	if (strftime(dst, 32, "%Y-%m-%dT%H:%M:%SZ", &tm_utc) == 0) dst[0] = '\0';
}

static void resp_add_request_id(hw_app_http_resp *resp, uint64_t req_id) {
	if (!resp || req_id == 0 || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	int n = snprintf(resp->extra_headers[resp->extra_header_count], HW_APP_MAX_HDR_LINE, "X-Request-Id: %" PRIu64,
	                 req_id);
	if (n >= 0 && (size_t)n < HW_APP_MAX_HDR_LINE) resp->extra_header_count++;
}

static bool has_nonempty_header_val(const char *v) {
	if (!v) return false;
	while (*v == ' ' || *v == '\t') v++;
	return *v != '\0';
}

static int framework_handle_http(void *inst, const hw_app_http_req *req, hw_app_http_resp *resp) {
	rbx_framework_state *st = (rbx_framework_state *)inst;
	if (!req || !resp || !req->path || !req->method) return 0;

	bool is_manifest = path_matches_endpoint(req->path, "/roblox/framework/manifest");
	bool is_bootstrap = path_matches_endpoint(req->path, "/roblox/framework/bootstrap");
	if (!is_manifest && !is_bootstrap) return 0;

	uint64_t req_id = st ? atomic_fetch_add_explicit(&st->next_request_id, 1, memory_order_relaxed) : 0;

	if (strcmp(req->method, "OPTIONS") == 0) {
		resp->status = 204;
		apply_framework_headers(req, resp, true, false);
		resp_add_request_id(resp, req_id);
		return 1;
	}

	bool is_head = strcmp(req->method, "HEAD") == 0;
	if (!is_head && strcmp(req->method, "GET") != 0) {
		apply_framework_headers(req, resp, false, is_bootstrap);
		resp_add_request_id(resp, req_id);
		resp_add_header(resp, "Allow: GET, HEAD, OPTIONS");
		resp_add_header(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 405, "{\"errors\":[{\"code\":0,\"message\":\"Method not allowed.\"}]}");
		return 1;
	}

	char page_buf[64];
	char route_buf[128];
	char title_buf[128];
	char app_mode_q[32];
	char locale_q[24];
	char locale_buf[24];
	char country_buf[3];
	char domain_buf[128];
	char created_buf[32];
	extract_query_param(req->query, "page", page_buf, sizeof(page_buf));
	extract_query_param(req->query, "route", route_buf, sizeof(route_buf));
	extract_query_param(req->query, "title", title_buf, sizeof(title_buf));
	extract_query_param(req->query, "appMode", app_mode_q, sizeof(app_mode_q));
	extract_query_param(req->query, "locale", locale_q, sizeof(locale_q));

	hw_rbx_ssr_ctx ctx;
	hw_rbx_ssr_ctx_init(&ctx);
	ctx.request_id = req_id;
	char *page_trimmed = page_buf;
	while (*page_trimmed == ' ' || *page_trimmed == '\t') page_trimmed++;
	size_t plen = strlen(page_trimmed);
	while (plen > 0 && (page_trimmed[plen - 1] == ' ' || page_trimmed[plen - 1] == '\t')) page_trimmed[--plen] = '\0';
	if (page_trimmed[0] != '\0') ctx.page.internal_page_name = page_trimmed;
	if (route_is_safe_relative(route_buf)) ctx.page.route_path = route_buf;
	if (title_buf[0] != '\0') ctx.page.title = title_buf;

	const char *ua = find_req_header(req, "User-Agent");
	hw_rbx_detect_device(ua, &ctx.device);
	apply_client_hints(req, &ctx.device);
	const char *studio_ver = find_req_header(req, "Roblox-Studio-Version");
	if ((ua && ascii_contains_ci(ua, "robloxstudio")) || has_nonempty_header_val(studio_ver)) {
		ctx.page.app_mode = "RobloxStudio";
	} else if (strcasecmp(app_mode_q, "RobloxStudio") == 0) {
		ctx.page.app_mode = "RobloxStudio";
	} else if (strcasecmp(app_mode_q, "Mobile") == 0) {
		ctx.page.app_mode = "Mobile";
	} else if (strcasecmp(app_mode_q, "Roblox") == 0) {
		ctx.page.app_mode = "Roblox";
	}

	if (locale_q[0] != '\0' && sanitize_locale(locale_q, locale_buf, sizeof(locale_buf))) {
		ctx.env.locale = locale_buf;
	} else {
		const char *accept_lang = find_req_header(req, "Accept-Language");
		if (accept_lang && negotiate_accept_language(accept_lang, locale_buf, sizeof(locale_buf))) {
			ctx.env.locale = locale_buf;
		}
	}

	const char *cf_country = find_req_header(req, "CF-IPCountry");
	const char *x_country = find_req_header(req, "X-Country-Code");
	if (cf_country && sanitize_country(cf_country, country_buf)) {
		ctx.env.country_code = country_buf;
	} else if (x_country && sanitize_country(x_country, country_buf)) {
		ctx.env.country_code = country_buf;
	}

	const char *req_host = (req->host && req->host[0] != '\0') ? req->host : find_req_header(req, "Host");
	if (req_host && sanitize_domain(req_host, domain_buf, sizeof(domain_buf))) {
		ctx.env.domain = domain_buf;
		ctx.env.is_testing_site = domain_is_testing_site(domain_buf);
	}

	bool has_auth = req_has_auth_credentials(req);
	hw_roblox_account_session sess;
	memset(&sess, 0, sizeof(sess));
	created_buf[0] = '\0';
	if (is_bootstrap && st && st->pg && has_auth) {
		hw_roblox_session_lookup_fn lookup = hw_roblox_account_session_lookup();
		char err[128];
		err[0] = '\0';
		if (lookup && lookup(req, st->pg, &sess, err, sizeof(err)) == 1 && sess.account_id > 0) {
			sess.username[sizeof(sess.username) - 1] = '\0';
			sess.display_name[sizeof(sess.display_name) - 1] = '\0';
			ctx.user.is_authenticated = true;
			ctx.user.user_id = (uint64_t)sess.account_id;
			ctx.user.name = sess.username;
			ctx.user.display_name = sess.display_name[0] != '\0' ? sess.display_name : sess.username;
			ctx.user.is_admin = (sess.is_admin != 0);
			format_iso8601_utc(sess.created_at, created_buf);
			if (created_buf[0] != '\0') ctx.user.created_iso = created_buf;
		}
	}

	hw_buf body;
	hw_buf_init(&body);
	int rc = is_manifest ? hw_rbx_render_bundle_manifest_json(&ctx, &body) : render_bootstrap_json(&ctx, &body);
	if (rc != 0) {
		hw_buf_free(&body);
		apply_framework_headers(req, resp, false, is_bootstrap);
		resp_add_request_id(resp, ctx.request_id);
		resp_add_header(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 500, "{\"errors\":[{\"code\":0,\"message\":\"InternalServerError\"}]}");
		return 1;
	}

	if (is_manifest) {
		char etag[32];
		uint64_t hash = fnv1a_64(hw_buf_head(&body), hw_buf_avail(&body));
		snprintf(etag, sizeof(etag), "W/\"%016" PRIx64 "\"", hash);
		if (req_if_none_match_hits(req, etag)) {
			resp->status = 304;
			apply_framework_headers(req, resp, false, false);
			resp_add_request_id(resp, ctx.request_id);
			if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
				snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "ETag: %s",
				         etag);
			}
			resp_add_header(resp, "Cache-Control: public, max-age=60");
			hw_buf_free(&body);
			return 1;
		}
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		apply_framework_headers(req, resp, false, false);
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "ETag: %s", etag);
		}
	} else {
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		apply_framework_headers(req, resp, false, true);
	}
	resp_add_request_id(resp, ctx.request_id);
	if (ctx.csrf_token && header_value_safe(ctx.csrf_token, 512) && resp->extra_header_count < HW_APP_MAX_HEADERS) {
		int n = snprintf(resp->extra_headers[resp->extra_header_count], HW_APP_MAX_HDR_LINE, "X-CSRF-TOKEN: %s",
		                 ctx.csrf_token);
		if (n >= 0 && (size_t)n < HW_APP_MAX_HDR_LINE) resp->extra_header_count++;
	}
	if (is_bootstrap && (ctx.user.is_authenticated || has_auth)) {
		resp_add_header(resp, "Cache-Control: private, no-store");
	} else {
		resp_add_header(resp, "Cache-Control: public, max-age=60");
	}
	if (is_head) {
		resp->head_content_length = hw_buf_avail(&body);
		resp->has_head_len = 1;
	} else if (hw_app_http_resp_set_body(resp, hw_buf_head(&body), hw_buf_avail(&body)) != 0) {
		hw_buf_free(&body);
		resp->extra_header_count = 0;
		apply_framework_headers(req, resp, false, is_bootstrap);
		resp_add_request_id(resp, ctx.request_id);
		resp_add_header(resp, "Cache-Control: no-store");
		hw_app_http_resp_set_json(resp, 500, "{\"errors\":[{\"code\":0,\"message\":\"InternalServerError\"}]}");
		return 1;
	}
	hw_buf_free(&body);
	return 1;
}

static const hw_app_module ROBLOX_FRAMEWORK_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_framework",
    .default_mounts = {"/roblox/framework/manifest", "/roblox/framework/bootstrap"},
    .default_mount_count = 2,
    .init = framework_init,
    .on_http = framework_handle_http,
    .destroy = framework_destroy,
};

const hw_app_module *hw_app_roblox_framework_v1(void) {
	return &ROBLOX_FRAMEWORK_MODULE;
}
