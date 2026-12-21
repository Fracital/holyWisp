/*
 * apps/roblox_framework.c - Pure-C11 Roblox SSR <meta> injector, bundle manifest generator,
 * and window.__ROBLOX_BOOTSTRAP__ serializer.
 */
#include "roblox_framework.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Small buffer helpers ---------------------------------------------------------------------

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_put_bool(hw_buf *b, bool v) {
	return v ? hw_buf_append(b, "true", 4) : hw_buf_append(b, "false", 5);
}

static int buf_put_u64(hw_buf *b, uint64_t v) {
	char tmp[32];
	int n = snprintf(tmp, sizeof(tmp), "%" PRIu64, v);
	if (n < 0) return -1;
	return hw_buf_append(b, tmp, (size_t)n);
}

static int buf_put_attr(hw_buf *b, const char *name, const char *val) {
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (buf_puts(b, name) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (val && val[0] != '\0') {
		if (hw_rbx_html_escape(b, val, strlen(val)) != 0) return -1;
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_put_attr_bool(hw_buf *b, const char *name, bool val) {
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (buf_puts(b, name) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (buf_put_bool(b, val) != 0) return -1;
	return hw_buf_append_u8(b, '"');
}

static int buf_put_attr_u64(hw_buf *b, const char *name, uint64_t val) {
	if (hw_buf_append_u8(b, ' ') != 0) return -1;
	if (buf_puts(b, name) != 0) return -1;
	if (hw_buf_append(b, "=\"", 2) != 0) return -1;
	if (buf_put_u64(b, val) != 0) return -1;
	return hw_buf_append_u8(b, '"');
}

static int buf_put_json_str(hw_buf *b, const char *s) {
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	if (s && s[0] != '\0') {
		if (hw_rbx_json_escape(b, s, strlen(s)) != 0) return -1;
	}
	return hw_buf_append_u8(b, '"');
}

static const char *str_or(const char *s, const char *fallback) {
	return (s && s[0] != '\0') ? s : fallback;
}

static bool ascii_contains_ci(const char *haystack, const char *needle) {
	if (!haystack || !needle || needle[0] == '\0') return false;
	size_t nlen = strlen(needle);
	for (const char *p = haystack; *p != '\0'; p++) {
		size_t i = 0;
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
		const char *rep = NULL;
		size_t rep_len = 0;
		char ubuf[7];

		// Handle UTF-8 U+2028 (E2 80 A8) and U+2029 (E2 80 A9) line separators which break
		// legacy JS parsers inside inline <script> blocks.
		if (c == 0xE2 && i + 2 < len && (unsigned char)s[i + 1] == 0x80 &&
		    ((unsigned char)s[i + 2] == 0xA8 || (unsigned char)s[i + 2] == 0xA9)) {
			if (i > seg && hw_buf_append(out, s + seg, i - seg) != 0) return -1;
			const char *ls = ((unsigned char)s[i + 2] == 0xA8) ? "\\u2028" : "\\u2029";
			if (hw_buf_append(out, ls, 6) != 0) return -1;
			i += 2;
			seg = i + 1;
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

	if (ascii_contains_ci(user_agent, "robloxapp") || ascii_contains_ci(user_agent, "roblox/")) {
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
	    ascii_contains_ci(user_agent, "mobile")) {
		out->device_type = "phone";
		out->is_phone = true;
		out->is_touch = true;
		out->is_desktop = false;
		if (ascii_contains_ci(user_agent, "iphone") || ascii_contains_ci(user_agent, "ipod")) {
			out->os_name = "ios";
		} else if (ascii_contains_ci(user_agent, "android")) {
			out->os_name = "android";
		}
		return;
	}

	if (ascii_contains_ci(user_agent, "windows")) {
		out->os_name = "windows";
	} else if (ascii_contains_ci(user_agent, "mac os x") || ascii_contains_ci(user_agent, "macintosh")) {
		out->os_name = "macos";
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

size_t hw_rbx_default_page_bundles(const char *internal_page_name, hw_rbx_bundle_dep *out, size_t max_out) {
	if (!out || max_out == 0) return 0;
	size_t n = 0;

	for (size_t i = 0; i < sizeof(BASE_BUNDLES) / sizeof(BASE_BUNDLES[0]) && n < max_out; i++) {
		out[n++] = BASE_BUNDLES[i];
	}
	if (!internal_page_name || internal_page_name[0] == '\0') return n;

	if (strcmp(internal_page_name, "Home") == 0) {
		if (n < max_out) out[n++] = PAGE_HOME_BUNDLE;
	} else if (strcmp(internal_page_name, "GameCarousel") == 0 || strcmp(internal_page_name, "Charts") == 0) {
		if (n < max_out) out[n++] = PAGE_CHARTS_BUNDLE;
	} else if (strcmp(internal_page_name, "Catalog") == 0) {
		if (n < max_out) out[n++] = PAGE_CATALOG_BUNDLE;
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
	} else if (strcmp(internal_page_name, "GameDetail") == 0) {
		if (n < max_out) out[n++] = PAGE_GAME_DETAIL_BUNDLE;
		if (n < max_out) out[n++] = PAGE_WASM_PLAYER_BUNDLE;
	} else if (strcmp(internal_page_name, "Profile") == 0) {
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
		if (n < max_out) out[n++] = PAGE_PROFILE_BUNDLE;
	} else if (strcmp(internal_page_name, "Avatar") == 0) {
		if (n < max_out) out[n++] = PAGE_AVATAR_3D_BUNDLE;
	} else if (strcmp(internal_page_name, "GroupSearch") == 0 || strcmp(internal_page_name, "Communities") == 0) {
		if (n < max_out) out[n++] = PAGE_COMMUNITIES_BUNDLE;
	} else if (strcmp(internal_page_name, "Admin") == 0) {
		if (n < max_out) out[n++] = PAGE_ADMIN_BUNDLE;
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
		if (buf_puts(out, "<meta name=\"user-data\"") != 0) return -1;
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
		if (buf_puts(out, ">\n") != 0) return -1;
	} else {
		if (buf_puts(out, "<meta name=\"user-data\" data-authenticated=\"false\">\n") != 0) return -1;
	}

	// 2. environment-meta
	if (buf_puts(out, "<meta name=\"environment-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-domain", str_or(ctx->env.domain, "roblox.com")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-testing-site", ctx->env.is_testing_site) != 0) return -1;
	if (buf_puts(out, ">\n") != 0) return -1;

	// 3. page-meta
	if (buf_puts(out, "<meta name=\"page-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-internal-page-name", str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (buf_put_attr(out, "data-route", str_or(ctx->page.route_path, "/")) != 0) return -1;
	if (buf_puts(out, ">\n") != 0) return -1;

	// 4. device-meta
	if (buf_puts(out, "<meta name=\"device-meta\"") != 0) return -1;
	if (buf_put_attr(out, "data-device-type", str_or(ctx->device.device_type, "computer")) != 0) return -1;
	if (buf_put_attr(out, "data-operating-system", str_or(ctx->device.os_name, "unknown")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-in-app", ctx->device.is_in_app) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-desktop", ctx->device.is_desktop) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-phone", ctx->device.is_phone) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-tablet", ctx->device.is_tablet) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-console", ctx->device.is_console) != 0) return -1;
	if (buf_put_attr_bool(out, "data-is-touch", ctx->device.is_touch) != 0) return -1;
	if (buf_puts(out, ">\n") != 0) return -1;

	// 5. locale-data & core-content-data
	if (buf_puts(out, "<meta name=\"locale-data\"") != 0) return -1;
	if (buf_put_attr(out, "data-language-code", str_or(ctx->env.locale, "en_us")) != 0) return -1;
	if (buf_put_attr(out, "data-country-code", str_or(ctx->env.country_code, "US")) != 0) return -1;
	if (buf_puts(out, ">\n") != 0) return -1;

	if (buf_puts(out, "<meta name=\"core-content-data\"") != 0) return -1;
	if (buf_put_attr(out, "data-app-mode", str_or(ctx->page.app_mode, "Roblox")) != 0) return -1;
	if (buf_put_attr_bool(out, "data-retry-header-enabled", ctx->page.retry_header_enabled) != 0) return -1;
	if (buf_puts(out, ">\n") != 0) return -1;

	// 6. csrf-token (only emitted when provided)
	if (ctx->csrf_token && ctx->csrf_token[0] != '\0') {
		if (buf_puts(out, "<meta name=\"csrf-token\"") != 0) return -1;
		if (buf_put_attr(out, "data-token", ctx->csrf_token) != 0) return -1;
		if (buf_puts(out, ">\n") != 0) return -1;
	}

	return 0;
}

// ---- JSON manifest & bootstrap serializer -----------------------------------------------------

static int render_env_urls_json(const hw_rbx_env_meta *env, hw_buf *out) {
	const char *api = str_or(env->api_base, "/roblox");
	const char *cdn = str_or(env->cdn_base, "");
	const char *ws = str_or(env->ws_base, "");
	const char *domain = str_or(env->domain, "roblox.com");

	if (buf_puts(out, "{\"domain\":") != 0) return -1;
	if (buf_put_json_str(out, domain) != 0) return -1;
	if (buf_puts(out, ",\"apiBase\":") != 0) return -1;
	if (buf_put_json_str(out, api) != 0) return -1;
	if (buf_puts(out, ",\"cdnBase\":") != 0) return -1;
	if (buf_put_json_str(out, cdn) != 0) return -1;
	if (buf_puts(out, ",\"wsBase\":") != 0) return -1;
	if (buf_put_json_str(out, ws) != 0) return -1;
	if (buf_puts(out, ",\"omniBundleUrl\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/omni-bundle\",\"gamesApi\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/games\",\"catalogApi\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/catalog\",\"thumbnailsApi\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/thumbnails\",\"usersApi\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/users\",\"chatWsUrl\":") != 0) return -1;
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (hw_rbx_json_escape(out, api, strlen(api)) != 0) return -1;
	if (buf_puts(out, "\\/chat\\/ws\"}") != 0) return -1;
	return 0;
}

static int render_bundles_map_json(const hw_rbx_bundle_dep *bundles, size_t count, hw_buf *out) {
	if (hw_buf_append_u8(out, '{') != 0) return -1;
	for (size_t i = 0; i < count; i++) {
		const hw_rbx_bundle_dep *b = &bundles[i];
		if (!b->name || !b->src) continue;
		if (i > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
		if (buf_put_json_str(out, b->name) != 0) return -1;
		if (buf_puts(out, ":{\"src\":") != 0) return -1;
		if (buf_put_json_str(out, b->src) != 0) return -1;
		if (buf_puts(out, ",\"type\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(b->type, "js")) != 0) return -1;
		if (buf_puts(out, ",\"critical\":") != 0) return -1;
		if (buf_put_bool(out, b->critical) != 0) return -1;
		if (buf_puts(out, ",\"lazy\":") != 0) return -1;
		if (buf_put_bool(out, b->lazy) != 0) return -1;
		if (b->integrity && b->integrity[0] != '\0') {
			if (buf_puts(out, ",\"integrity\":") != 0) return -1;
			if (buf_put_json_str(out, b->integrity) != 0) return -1;
		}
		if (buf_puts(out, ",\"deps\":[") != 0) return -1;
		size_t emitted = 0;
		for (size_t j = 0; j < b->dep_count && j < HW_RBX_MAX_BUNDLE_DEPS; j++) {
			if (!b->deps[j]) continue;
			if (emitted > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
			if (buf_put_json_str(out, b->deps[j]) != 0) return -1;
			emitted++;
		}
		if (buf_puts(out, "]}") != 0) return -1;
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

	if (buf_puts(out, "{\"page\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (buf_puts(out, ",\"environmentUrls\":") != 0) return -1;
	if (render_env_urls_json(&ctx->env, out) != 0) return -1;
	if (buf_puts(out, ",\"bundles\":") != 0) return -1;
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

	if (buf_puts(out, "{\"version\":1,\"requestId\":") != 0) return -1;
	if (buf_put_u64(out, ctx->request_id) != 0) return -1;

	// user
	if (buf_puts(out, ",\"user\":") != 0) return -1;
	if (ctx->user.is_authenticated) {
		if (buf_puts(out, "{\"userId\":") != 0) return -1;
		if (buf_put_u64(out, ctx->user.user_id) != 0) return -1;
		if (buf_puts(out, ",\"name\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.name, "")) != 0) return -1;
		if (buf_puts(out, ",\"displayName\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.display_name, str_or(ctx->user.name, ""))) != 0) return -1;
		if (buf_puts(out, ",\"isAuthenticated\":true,\"isUnder13\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_under13) != 0) return -1;
		if (buf_puts(out, ",\"isPremium\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_premium) != 0) return -1;
		if (buf_puts(out, ",\"isAdmin\":") != 0) return -1;
		if (buf_put_bool(out, ctx->user.is_admin) != 0) return -1;
		if (buf_puts(out, ",\"created\":") != 0) return -1;
		if (buf_put_json_str(out, str_or(ctx->user.created_iso, "")) != 0) return -1;
		if (hw_buf_append_u8(out, '}') != 0) return -1;
	} else {
		if (buf_puts(out, "null") != 0) return -1;
	}

	// environment
	if (buf_puts(out, ",\"environment\":{\"domain\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.domain, "roblox.com")) != 0) return -1;
	if (buf_puts(out, ",\"isTestingSite\":") != 0) return -1;
	if (buf_put_bool(out, ctx->env.is_testing_site) != 0) return -1;
	if (buf_puts(out, ",\"locale\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.locale, "en_us")) != 0) return -1;
	if (buf_puts(out, ",\"countryCode\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->env.country_code, "US")) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// environmentUrls
	if (buf_puts(out, ",\"environmentUrls\":") != 0) return -1;
	if (render_env_urls_json(&ctx->env, out) != 0) return -1;

	// page
	if (buf_puts(out, ",\"page\":{\"internalPageName\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.internal_page_name, "Home")) != 0) return -1;
	if (buf_puts(out, ",\"route\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.route_path, "/")) != 0) return -1;
	if (buf_puts(out, ",\"title\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.title, "")) != 0) return -1;
	if (buf_puts(out, ",\"appMode\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->page.app_mode, "Roblox")) != 0) return -1;
	if (buf_puts(out, ",\"retryHeaderEnabled\":") != 0) return -1;
	if (buf_put_bool(out, ctx->page.retry_header_enabled) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// device
	if (buf_puts(out, ",\"device\":{\"deviceType\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->device.device_type, "computer")) != 0) return -1;
	if (buf_puts(out, ",\"operatingSystem\":") != 0) return -1;
	if (buf_put_json_str(out, str_or(ctx->device.os_name, "unknown")) != 0) return -1;
	if (buf_puts(out, ",\"isInApp\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_in_app) != 0) return -1;
	if (buf_puts(out, ",\"isDesktop\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_desktop) != 0) return -1;
	if (buf_puts(out, ",\"isPhone\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_phone) != 0) return -1;
	if (buf_puts(out, ",\"isTablet\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_tablet) != 0) return -1;
	if (buf_puts(out, ",\"isConsole\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_console) != 0) return -1;
	if (buf_puts(out, ",\"isTouch\":") != 0) return -1;
	if (buf_put_bool(out, ctx->device.is_touch) != 0) return -1;
	if (hw_buf_append_u8(out, '}') != 0) return -1;

	// csrfToken
	if (buf_puts(out, ",\"csrfToken\":") != 0) return -1;
	if (ctx->csrf_token && ctx->csrf_token[0] != '\0') {
		if (buf_put_json_str(out, ctx->csrf_token) != 0) return -1;
	} else {
		if (buf_puts(out, "null") != 0) return -1;
	}

	// bundles
	if (buf_puts(out, ",\"bundles\":") != 0) return -1;
	if (render_bundles_map_json(bundles, bundle_count, out) != 0) return -1;
	return hw_buf_append_u8(out, '}');
}

int hw_rbx_render_bootstrap_script(const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out) {
		errno = EINVAL;
		return -1;
	}
	if (buf_puts(out, "<script id=\"rbx-bootstrap\">window.__ROBLOX_BOOTSTRAP__=") != 0) return -1;
	if (render_bootstrap_json(ctx, out) != 0) return -1;
	return buf_puts(out, ";</script>\n");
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
		if (!b->name || !b->src || b->lazy) continue;
		const char *type = str_or(b->type, "js");
		if (strcmp(type, "css") == 0) {
			if (buf_puts(out, "<link rel=\"stylesheet\"") != 0) return -1;
			if (buf_put_attr(out, "data-bundlename", b->name) != 0) return -1;
			if (buf_put_attr(out, "href", b->src) != 0) return -1;
			if (b->integrity && b->integrity[0] != '\0') {
				if (buf_put_attr(out, "integrity", b->integrity) != 0) return -1;
				if (buf_put_attr(out, "crossorigin", "anonymous") != 0) return -1;
			}
			if (buf_puts(out, ">\n") != 0) return -1;
		} else {
			if (buf_puts(out, "<script type=\"module\"") != 0) return -1;
			if (buf_put_attr(out, "data-bundlename", b->name) != 0) return -1;
			if (buf_put_attr(out, "src", b->src) != 0) return -1;
			if (b->integrity && b->integrity[0] != '\0') {
				if (buf_put_attr(out, "integrity", b->integrity) != 0) return -1;
				if (buf_put_attr(out, "crossorigin", "anonymous") != 0) return -1;
			}
			if (buf_puts(out, "></script>\n") != 0) return -1;
		}
	}
	return 0;
}

static size_t find_close_head(const char *html, size_t len) {
	if (len < 7) return len;
	for (size_t i = 0; i + 7 <= len; i++) {
		if (html[i] == '<' && html[i + 1] == '/' && tolower((unsigned char)html[i + 2]) == 'h' &&
		    tolower((unsigned char)html[i + 3]) == 'e' && tolower((unsigned char)html[i + 4]) == 'a' &&
		    tolower((unsigned char)html[i + 5]) == 'd' && html[i + 6] == '>') {
			return i;
		}
	}
	return len;
}

int hw_rbx_inject_head(const char *html, size_t html_len, const hw_rbx_ssr_ctx *ctx, hw_buf *out) {
	if (!ctx || !out || (!html && html_len > 0)) {
		errno = EINVAL;
		return -1;
	}

	// Single upfront reservation keeps typical per-request injection to one allocation.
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

	if (hw_rbx_render_meta_tags(ctx, out) != 0) return -1;
	if (ctx->emit_bundle_tags && render_bundle_tags(ctx, out) != 0) return -1;
	if (hw_rbx_render_bootstrap_script(ctx, out) != 0) return -1;
	if (html_len > 0 && hw_buf_append(out, html, html_len) != 0) return -1;
	return 0;
}

// ---- Optional holyWisp app module -------------------------------------------------------------

static const char *find_req_header(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	size_t nlen = strlen(name);
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn || strlen(hn) != nlen) continue;
		size_t j = 0;
		while (j < nlen && tolower((unsigned char)hn[j]) == tolower((unsigned char)name[j])) j++;
		if (j == nlen) return req->headers[i].value;
	}
	return NULL;
}

static void extract_query_param(const char *query, const char *key, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	dst[0] = '\0';
	if (!query || !key) return;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p != '\0') {
		const char *amp = strchr(p, '&');
		size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
		if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			size_t vlen = seg_len - klen - 1;
			if (vlen >= cap) vlen = cap - 1;
			memcpy(dst, p + klen + 1, vlen);
			dst[vlen] = '\0';
			return;
		}
		if (!amp) break;
		p = amp + 1;
	}
}

static int framework_handle_http(void *inst, const hw_app_http_req *req, hw_app_http_resp *resp) {
	(void)inst;
	if (!req || !req->path || !req->method || strcmp(req->method, "GET") != 0) return 0;

	bool is_manifest = strcmp(req->path, "/roblox/framework/manifest") == 0;
	bool is_bootstrap = strcmp(req->path, "/roblox/framework/bootstrap") == 0;
	if (!is_manifest && !is_bootstrap) return 0;

	char page_buf[64];
	char route_buf[128];
	extract_query_param(req->query, "page", page_buf, sizeof(page_buf));
	extract_query_param(req->query, "route", route_buf, sizeof(route_buf));

	hw_rbx_ssr_ctx ctx;
	hw_rbx_ssr_ctx_init(&ctx);
	if (page_buf[0] != '\0') ctx.page.internal_page_name = page_buf;
	if (route_buf[0] != '\0') ctx.page.route_path = route_buf;
	hw_rbx_detect_device(find_req_header(req, "User-Agent"), &ctx.device);

	hw_buf body;
	hw_buf_init(&body);
	int rc = is_manifest ? hw_rbx_render_bundle_manifest_json(&ctx, &body) : render_bootstrap_json(&ctx, &body);
	if (rc != 0) {
		hw_buf_free(&body);
		hw_app_http_resp_set_json(resp, 500, "{\"error\":\"oom\"}");
		return 1;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Cache-Control: public, max-age=60");
	}
	hw_app_http_resp_set_body(resp, hw_buf_head(&body), hw_buf_avail(&body));
	hw_buf_free(&body);
	return 1;
}

static const hw_app_module ROBLOX_FRAMEWORK_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_framework",
    .default_mounts = {"/roblox/framework/manifest", "/roblox/framework/bootstrap"},
    .default_mount_count = 2,
    .on_http = framework_handle_http,
};

const hw_app_module *hw_app_roblox_framework_v1(void) {
	return &ROBLOX_FRAMEWORK_MODULE;
}
