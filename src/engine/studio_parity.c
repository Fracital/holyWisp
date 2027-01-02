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
	if (gl_disable_on_windows && mode == HW_STUDIO_GFX_OPENGL) {
		mode = HW_STUDIO_GFX_AUTOMATIC;
	}
	switch (mode) {
	case HW_STUDIO_GFX_NO_GRAPHICS:
		return 0;
	case HW_STUDIO_GFX_D3D11:
	case HW_STUDIO_GFX_OPENGL:
	case HW_STUDIO_GFX_VULKAN:
		out[0] = mode;
		return 1;
	case HW_STUDIO_GFX_AUTOMATIC:
	case HW_STUDIO_GFX_METAL:
	default: {
		size_t n = 0;
		out[n++] = HW_STUDIO_GFX_D3D11;
		if (!gl_disable_on_windows && n < max_out) {
			out[n++] = HW_STUDIO_GFX_OPENGL;
		}
		return n;
	}
	}
}

int hw_studio_graphics_mode_to_device_api(int mode) {
	switch (mode) {
	case 2: // Direct3D11
	case 3:
		return 2;
	case 4: // OpenGL
		return 0;
	case 5: // Metal
		return 3;
	case 6: // Vulkan
		return 4;
	case 7:
		return 5;
	case 8:
		return 6;
	default:
		return -1;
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

int hw_studio_oauth_pipe_name(uint32_t pid, int win32_prefix, char *out, size_t out_cap) {
	if (pid == 0 || !out || out_cap == 0) return -1;
	int n = win32_prefix ? snprintf(out, out_cap, "\\\\.\\pipe\\RBX_STUDIO_NS-%u", (unsigned int)pid)
	                     : snprintf(out, out_cap, "RBX_STUDIO_NS-%u", (unsigned int)pid);
	return (n < 0 || (size_t)n >= out_cap) ? -1 : 0;
}

int hw_studio_dock_layout_key(int mode, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	const char *suffix = NULL;
	switch (mode) {
	case 0:
		suffix = "edit_";
		break;
	case 1:
		suffix = "play_";
		break;
	case 2:
		suffix = "pserv_";
		break;
	default:
		return -1;
	}
	int n = snprintf(out, out_cap, "LayoutSettings/Docking/0/%s", suffix);
	return (n < 0 || (size_t)n >= out_cap) ? -1 : 0;
}

const char *hw_studio_dock_action_name(int dock_id) {
	switch (dock_id) {
	case 0:
		return "toggleBasicObjectsDockAction";
	case 1:
		return "toggleObjectExplorerDockAction";
	case 2:
		return "togglePropertiesDockAction";
	case 3:
		return "toggleOutputWindowDockAction";
	case 4:
		return "toggleScriptPerformanceDockAction";
	case 5:
		return "toggleTaskSchedulerDockAction";
	case 6:
		return "toggleDiagnosticsDockAction";
	case 7:
		return "toggleFindReplaceWidgetAction";
	case 9:
		return "toggleScriptAnalysisDockAction";
	case 10:
		return "toggleCodeSnippetsDockAction";
	case 11:
		return "toggleTeamCreateDockAction";
	case 12:
		return "toggleScriptRecoveryDockAction";
	case 14:
		return "toggleChatDockAction";
	default:
		return NULL;
	}
}

const char *hw_studio_file_type_glob(int file_type_id) {
	switch (file_type_id) {
	case 0:
		return "*.*";
	case 2:
	case 9:
		return "*.rbxl *.rbxlx";
	case 5:
		return "*.rbxl";
	case 6:
		return "*.rbxlx";
	case 10:
		return "*.rbxp";
	case 11:
		return "*.config";
	default:
		return NULL;
	}
}

const char *hw_studio_file_type_key(int file_type_id) {
	switch (file_type_id) {
	case 0:
		return "Studio.App.FileType.AllFiles";
	case 1:
		return "Studio.App.FileType.RobloxAllFiles";
	case 2:
		return "Studio.App.FileType.RobloxAllPlaceFiles";
	case 5:
		return "Studio.App.FileType.RobloxPlaceFiles";
	case 6:
		return "Studio.App.FileType.RobloxXMLPlaceFiles";
	case 9:
		return "Studio.App.FileType.RobloxProjectFiles";
	case 10:
		return "Studio.App.FileType.RobloxInternalProjectFiles";
	case 11:
		return "Studio.App.FileType.RobloxWorkspaceFiles";
	default:
		return NULL;
	}
}

int hw_studio_is_project_path(const char *path) {
	if (!path) return 0;
	size_t n = strlen(path);
	if (n < 5) return 0;
	const char *s = path + n - 5;
	return s[0] == '.' && tolower((unsigned char)s[1]) == 'r' && tolower((unsigned char)s[2]) == 'b' &&
	       tolower((unsigned char)s[3]) == 'x' && tolower((unsigned char)s[4]) == 'p';
}

int hw_studio_textdoc_available_undo_steps(int undo_enabled, int undo_state) {
	if (!undo_enabled || undo_state <= 0) return 0;
	return undo_state;
}

int hw_studio_textdoc_available_redo_steps(int undo_enabled, int stack_size, int undo_state) {
	if (!undo_enabled) return 0;
	int rem = stack_size - undo_state - 1;
	return rem > 0 ? rem : 0;
}

int hw_studio_inactive_viewport_should_render(uint32_t frame_counter) {
	return ((frame_counter + 1u) & 3u) == 0u;
}

int hw_studio_dock_relative_area(int default_area, int has_sibling) {
	if (!has_sibling) return default_area;
	return (default_area == 4 || default_area == 8) ? 2 : 8;
}

int hw_studio_office_theme_valid(int theme_id) {
	return theme_id == 1 || theme_id == 3;
}

static int bounded_strlen(const char *s, size_t cap, size_t *out_len) {
	const char *nul = memchr(s, '\0', cap);
	if (!nul) return -1;
	*out_len = (size_t)(nul - s);
	return 0;
}

static uint32_t read_u32_le(const uint8_t *p);
static void write_u32_le(uint8_t *p, uint32_t v);
static float read_f32_le(const uint8_t *p);
static void write_f32_le(uint8_t *p, float f);

static double read_f64_le(const uint8_t *p) {
	uint64_t bits = (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
	double d = 0.0;
	memcpy(&d, &bits, sizeof(double));
	return d;
}

static void write_f64_le(uint8_t *p, double d) {
	uint64_t bits = 0;
	memcpy(&bits, &d, sizeof(uint64_t));
	for (size_t b = 0; b < 8; b++) {
		p[b] = (uint8_t)((bits >> (b * 8u)) & 0xffu);
	}
}

int hw_studio_decode_attributes(const uint8_t *buf, size_t len, hw_studio_attr_entry *out, size_t max_out,
                                size_t *out_count, char *err, size_t err_cap) {
	if (out_count) *out_count = 0;
	if (!buf || len < 4) {
		set_err(err, err_cap, "AttributesSerialize truncated before count");
		return -1;
	}
	uint32_t count = read_u32_le(buf);
	if (out && max_out < count) {
		set_err(err, err_cap, "AttributesSerialize output buffer too small");
		return -1;
	}
	size_t off = 4;
	for (uint32_t i = 0; i < count; i++) {
		if (len - off < 4) {
			set_err(err, err_cap, "AttributesSerialize truncated reading name length");
			return -1;
		}
		uint32_t nlen = read_u32_le(buf + off);
		off += 4;
		if (nlen > len - off || len - off - nlen < 1) {
			set_err(err, err_cap, "AttributesSerialize truncated reading name/type");
			return -1;
		}
		hw_studio_attr_entry entry;
		memset(&entry, 0, sizeof(entry));
		size_t nc = nlen < sizeof(entry.name) - 1 ? nlen : sizeof(entry.name) - 1;
		if (nc > 0) memcpy(entry.name, buf + off, nc);
		entry.name[nc] = '\0';
		off += nlen;
		entry.type = buf[off++];

		switch (entry.type) {
		case HW_STUDIO_ATTR_STRING: {
			if (len - off < 4) {
				set_err(err, err_cap, "AttributesSerialize truncated reading string length");
				return -1;
			}
			uint32_t slen = read_u32_le(buf + off);
			off += 4;
			if (slen > len - off) {
				set_err(err, err_cap, "AttributesSerialize truncated reading string bytes");
				return -1;
			}
			size_t sc = slen < sizeof(entry.str_val) - 1 ? slen : sizeof(entry.str_val) - 1;
			if (sc > 0) memcpy(entry.str_val, buf + off, sc);
			entry.str_val[sc] = '\0';
			off += slen;
			break;
		}
		case HW_STUDIO_ATTR_BOOL:
			if (len - off < 1) return -1;
			entry.bool_val = buf[off++] ? 1u : 0u;
			break;
		case HW_STUDIO_ATTR_DOUBLE:
			if (len - off < 8) return -1;
			entry.double_val = read_f64_le(buf + off);
			off += 8;
			break;
		case HW_STUDIO_ATTR_UDIM:
			if (len - off < 8) return -1;
			entry.floats[0] = read_f32_le(buf + off);
			entry.ints[0] = (int32_t)read_u32_le(buf + off + 4);
			off += 8;
			break;
		case HW_STUDIO_ATTR_UDIM2:
			if (len - off < 16) return -1;
			entry.floats[0] = read_f32_le(buf + off + 0);
			entry.ints[0] = (int32_t)read_u32_le(buf + off + 4);
			entry.floats[1] = read_f32_le(buf + off + 8);
			entry.ints[1] = (int32_t)read_u32_le(buf + off + 12);
			off += 16;
			break;
		case HW_STUDIO_ATTR_BRICK_COLOR:
			if (len - off < 4) return -1;
			entry.u32_val = read_u32_le(buf + off);
			off += 4;
			break;
		case HW_STUDIO_ATTR_COLOR3:
		case HW_STUDIO_ATTR_VECTOR3:
			if (len - off < 12) return -1;
			entry.floats[0] = read_f32_le(buf + off + 0);
			entry.floats[1] = read_f32_le(buf + off + 4);
			entry.floats[2] = read_f32_le(buf + off + 8);
			off += 12;
			break;
		case HW_STUDIO_ATTR_VECTOR2:
		case HW_STUDIO_ATTR_NUMBER_RANGE:
			if (len - off < 8) return -1;
			entry.floats[0] = read_f32_le(buf + off + 0);
			entry.floats[1] = read_f32_le(buf + off + 4);
			off += 8;
			break;
		case HW_STUDIO_ATTR_RECT:
			if (len - off < 16) return -1;
			entry.floats[0] = read_f32_le(buf + off + 0);
			entry.floats[1] = read_f32_le(buf + off + 4);
			entry.floats[2] = read_f32_le(buf + off + 8);
			entry.floats[3] = read_f32_le(buf + off + 12);
			off += 16;
			break;
		default:
			set_err(err, err_cap, "unknown AttributesSerialize type 0x%02x", (unsigned int)entry.type);
			return -1;
		}
		if (out) out[i] = entry;
	}
	if (out_count) *out_count = count;
	return 0;
}

int hw_studio_encode_attributes(const hw_studio_attr_entry *entries, size_t count, uint8_t *out, size_t out_cap,
                                size_t *out_written, char *err, size_t err_cap) {
	if (out_written) *out_written = 0;
	if (!out || out_cap < 4) {
		set_err(err, err_cap, "AttributesSerialize output buffer too small");
		return -1;
	}
	if (count > 0 && !entries) {
		set_err(err, err_cap, "null AttributesSerialize entries");
		return -1;
	}
	if (count > UINT32_MAX) {
		set_err(err, err_cap, "AttributesSerialize count exceeds uint32_t");
		return -1;
	}
	write_u32_le(out, (uint32_t)count);
	size_t off = 4;
	for (size_t i = 0; i < count; i++) {
		size_t nlen = 0;
		if (bounded_strlen(entries[i].name, sizeof(entries[i].name), &nlen) != 0) {
			set_err(err, err_cap, "AttributesSerialize entry name not NUL-terminated");
			return -1;
		}
		if (out_cap - off < 5 || nlen > out_cap - off - 5) return -1;
		write_u32_le(out + off, (uint32_t)nlen);
		off += 4;
		if (nlen > 0) memcpy(out + off, entries[i].name, nlen);
		off += nlen;
		out[off++] = entries[i].type;

		switch (entries[i].type) {
		case HW_STUDIO_ATTR_STRING: {
			size_t slen = 0;
			if (bounded_strlen(entries[i].str_val, sizeof(entries[i].str_val), &slen) != 0) {
				set_err(err, err_cap, "AttributesSerialize string value not NUL-terminated");
				return -1;
			}
			if (out_cap - off < 4 || slen > out_cap - off - 4) return -1;
			write_u32_le(out + off, (uint32_t)slen);
			off += 4;
			if (slen > 0) memcpy(out + off, entries[i].str_val, slen);
			off += slen;
			break;
		}
		case HW_STUDIO_ATTR_BOOL:
			if (out_cap - off < 1) return -1;
			out[off++] = entries[i].bool_val ? 1u : 0u;
			break;
		case HW_STUDIO_ATTR_DOUBLE:
			if (out_cap - off < 8) return -1;
			write_f64_le(out + off, entries[i].double_val);
			off += 8;
			break;
		case HW_STUDIO_ATTR_UDIM:
			if (out_cap - off < 8) return -1;
			write_f32_le(out + off + 0, entries[i].floats[0]);
			write_u32_le(out + off + 4, (uint32_t)entries[i].ints[0]);
			off += 8;
			break;
		case HW_STUDIO_ATTR_UDIM2:
			if (out_cap - off < 16) return -1;
			write_f32_le(out + off + 0, entries[i].floats[0]);
			write_u32_le(out + off + 4, (uint32_t)entries[i].ints[0]);
			write_f32_le(out + off + 8, entries[i].floats[1]);
			write_u32_le(out + off + 12, (uint32_t)entries[i].ints[1]);
			off += 16;
			break;
		case HW_STUDIO_ATTR_BRICK_COLOR:
			if (out_cap - off < 4) return -1;
			write_u32_le(out + off, entries[i].u32_val);
			off += 4;
			break;
		case HW_STUDIO_ATTR_COLOR3:
		case HW_STUDIO_ATTR_VECTOR3:
			if (out_cap - off < 12) return -1;
			write_f32_le(out + off + 0, entries[i].floats[0]);
			write_f32_le(out + off + 4, entries[i].floats[1]);
			write_f32_le(out + off + 8, entries[i].floats[2]);
			off += 12;
			break;
		case HW_STUDIO_ATTR_VECTOR2:
		case HW_STUDIO_ATTR_NUMBER_RANGE:
			if (out_cap - off < 8) return -1;
			write_f32_le(out + off + 0, entries[i].floats[0]);
			write_f32_le(out + off + 4, entries[i].floats[1]);
			off += 8;
			break;
		case HW_STUDIO_ATTR_RECT:
			if (out_cap - off < 16) return -1;
			write_f32_le(out + off + 0, entries[i].floats[0]);
			write_f32_le(out + off + 4, entries[i].floats[1]);
			write_f32_le(out + off + 8, entries[i].floats[2]);
			write_f32_le(out + off + 12, entries[i].floats[3]);
			off += 16;
			break;
		default:
			set_err(err, err_cap, "unknown AttributesSerialize type 0x%02x", (unsigned int)entries[i].type);
			return -1;
		}
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_decode_tags(const uint8_t *buf, size_t len, char (*out_tags)[64], size_t max_tags, size_t *out_count) {
	if (out_count) *out_count = 0;
	if (!buf && len > 0) return -1;
	size_t count = 0;
	size_t start = 0;
	while (start < len) {
		size_t end = start;
		while (end < len && buf[end] != '\0') end++;
		if (end > start) {
			if (out_tags && count < max_tags) {
				size_t tlen = end - start;
				if (tlen > 63) tlen = 63;
				memcpy(out_tags[count], buf + start, tlen);
				out_tags[count][tlen] = '\0';
			}
			count++;
		}
		start = end + 1;
	}
	if (out_count) *out_count = count;
	return 0;
}

int hw_studio_encode_tags(const char *const *tags, size_t count, uint8_t *out, size_t out_cap, size_t *out_written) {
	if (out_written) *out_written = 0;
	if (count == 0) return 0;
	if (!tags || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		if (!tags[i] || !tags[i][0]) continue;
		size_t tlen = strlen(tags[i]);
		if (off > 0) {
			if (off >= out_cap) return -1;
			out[off++] = '\0';
		}
		if (tlen > out_cap - off) return -1;
		memcpy(out + off, tags[i], tlen);
		off += tlen;
	}
	if (out_written) *out_written = off;
	return 0;
}

static int path_starts_with(const char *path, const char *prefix) {
	return strncmp(path, prefix, strlen(prefix)) == 0;
}

const char *hw_studio_api_route_classify(const char *path) {
	if (!path || path[0] != '/') return NULL;
	if (path_starts_with(path, "/oauth/")) return "oauth2";
	if (path_starts_with(path, "/datastores/") || path_starts_with(path, "/ordered-data-stores/")) return "datastores";
	if (path_starts_with(path, "/messaging-service/")) return "messaging";
	if (path_starts_with(path, "/badges/") || path_starts_with(path, "/v1/badges/")) return "badges";
	if (path_starts_with(path, "/game-passes/") || path_starts_with(path, "/developer-products/") ||
	    path_starts_with(path, "/marketplace-items/")) {
		return "marketplace";
	}
	if (path_starts_with(path, "/teleport/") || path_starts_with(path, "/v1/teleport/")) return "teleport";
	if (path_starts_with(path, "/v2/text/filter") || path_starts_with(path, "/studio-moderation/")) {
		return "text_filter";
	}
	if (path_starts_with(path, "/v1/assets/batch") || path_starts_with(path, "/v2/assets/batch") ||
	    path_starts_with(path, "/asset-delivery-api/") || path_starts_with(path, "/v1/assetId/") ||
	    path_starts_with(path, "/v2/assetId/")) {
		return "asset_delivery";
	}
	if (path_starts_with(path, "/game-join-api/") || path_starts_with(path, "/v1/join-game")) return "gamejoin";
	if (path_starts_with(path, "/toolbox-service/") || path_starts_with(path, "/creator-store-api/")) return "toolbox";
	if (path_starts_with(path, "/develop/") || path_starts_with(path, "/universes/") ||
	    path_starts_with(path, "/cloud/v2/universes/")) {
		return "develop";
	}
	if (path_starts_with(path, "/team-create-api/")) return "team_create";
	if (path_starts_with(path, "/v1/presence/")) return "presence";
	if (path_starts_with(path, "/v1/avatar") || (path_starts_with(path, "/v1/users/") && strstr(path, "/avatar"))) {
		return "avatar";
	}
	return NULL;
}

int hw_studio_cookie_cred_target(const char *base_url, const char *key, char *out, size_t out_cap) {
	if (!base_url || !base_url[0] || !key || !key[0] || !out || out_cap == 0) return -1;
	int n = snprintf(out, out_cap, "%s:RobloxStudioAuth%s", base_url, key);
	return (n < 0 || (size_t)n >= out_cap) ? -1 : 0;
}

int hw_studio_app_settings_plugin_dir(const char *content_folder, int standalone, char *out, size_t out_cap) {
	if (!content_folder || !content_folder[0] || !out || out_cap == 0) return -1;
	const char *hit = strstr(content_folder, "content");
	if (!hit) return -1;
	const char *rep = standalone ? "BuiltInStandalonePlugins" : "BuiltInPlugins";
	size_t prefix_len = (size_t)(hit - content_folder);
	int n = snprintf(out, out_cap, "%.*s%s%s", (int)prefix_len, content_folder, rep, hit + 7);
	return (n < 0 || (size_t)n >= out_cap) ? -1 : 0;
}

static uint16_t read_u16_le(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32_le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int hw_studio_rbxm_classify_format(const uint8_t *data, size_t len) {
	if (!data || len < 8) return -1;
	if (memcmp(data, "<roblox!", 8) == 0) return 1;
	if (data[0] == '<') return 0;
	return -1;
}

int hw_studio_rbxm_parse_header(const uint8_t *data, size_t len, hw_studio_rbxm_header *out, char *err,
                                size_t err_cap) {
	static const uint8_t k_magic[14] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n'};
	if (!data || !out) {
		set_err(err, err_cap, "invalid arguments to RBXM header parser");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (len < 32) {
		set_err(err, err_cap, "RBXM header truncated (%zu < 32 bytes)", len);
		return -1;
	}
	if (memcmp(data, k_magic, sizeof(k_magic)) != 0) {
		set_err(err, err_cap, "invalid RBXM binary magic");
		return -1;
	}
	uint16_t ver = read_u16_le(data + 14);
	if (ver != 0) {
		set_err(err, err_cap, "Unrecognized version %u", (unsigned int)ver);
		return -1;
	}
	out->version = ver;
	out->class_count = read_u32_le(data + 16);
	out->instance_count = read_u32_le(data + 20);
	return 0;
}

static int rbxm_known_chunk_tag(const uint8_t tag[4]) {
	return memcmp(tag, "META", 4) == 0 || memcmp(tag, "SSTR", 4) == 0 || memcmp(tag, "INST", 4) == 0 ||
	       memcmp(tag, "PROP", 4) == 0 || memcmp(tag, "PRNT", 4) == 0 || memcmp(tag, "SIGN", 4) == 0 ||
	       memcmp(tag, "END\0", 4) == 0;
}

static void write_u16_le(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void write_u32_le(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

int hw_studio_rbxm_encode_header(const hw_studio_rbxm_header *hdr, uint8_t out[32]) {
	static const uint8_t k_magic[14] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xff, '\r', '\n', 0x1a, '\n'};
	if (!hdr || !out || hdr->version != 0) return -1;
	memset(out, 0, 32);
	memcpy(out, k_magic, sizeof(k_magic));
	write_u16_le(out + 14, hdr->version);
	write_u32_le(out + 16, hdr->class_count);
	write_u32_le(out + 20, hdr->instance_count);
	return 0;
}

int hw_studio_rbxm_encode_chunk_header(const char tag[4], uint32_t compressed_len, uint32_t uncompressed_len,
                                       uint32_t reserved, uint8_t out[16]) {
	if (!tag || !out || !rbxm_known_chunk_tag((const uint8_t *)tag)) return -1;
	memcpy(out, tag, 4);
	write_u32_le(out + 4, compressed_len);
	write_u32_le(out + 8, uncompressed_len);
	write_u32_le(out + 12, reserved);
	return 0;
}

int hw_studio_rbxm_parse_chunk_header(const uint8_t *data, size_t len, hw_studio_rbxm_chunk_header *out, char *err,
                                      size_t err_cap) {
	if (!data || !out) {
		set_err(err, err_cap, "invalid arguments to RBXM chunk header parser");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (len < 16) {
		set_err(err, err_cap, "RBXM chunk header truncated (%zu < 16 bytes)", len);
		return -1;
	}
	if (!rbxm_known_chunk_tag(data)) {
		set_err(err, err_cap, "unknown RBXM chunk 4CC");
		return -1;
	}
	memcpy(out->tag, data, 4);
	out->tag[4] = '\0';
	out->compressed_len = read_u32_le(data + 4);
	out->uncompressed_len = read_u32_le(data + 8);
	out->reserved = read_u32_le(data + 12);
	out->payload_len = out->compressed_len == 0 ? out->uncompressed_len : out->compressed_len;
	return 0;
}

hw_studio_rbxm_compression hw_studio_rbxm_detect_compression(uint32_t compressed_len, const uint8_t *payload,
                                                             size_t payload_len) {
	if (compressed_len == 0) return HW_STUDIO_RBXM_COMP_NONE;
	if (compressed_len > 4 && payload && payload_len >= 4 && read_u32_le(payload) == 0xFD2FB528u) {
		return HW_STUDIO_RBXM_COMP_ZSTD;
	}
	return HW_STUDIO_RBXM_COMP_LZ4;
}

int hw_studio_rbxm_decode_referents(const uint8_t *buf, size_t len, int32_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 4) return -1;
	uint32_t acc = 0;
	for (size_t i = 0; i < count; i++) {
		uint32_t u = ((uint32_t)buf[i] << 24) | ((uint32_t)buf[count + i] << 16) |
		             ((uint32_t)buf[2 * count + i] << 8) | (uint32_t)buf[3 * count + i];
		uint32_t delta = (u >> 1) ^ (0u - (u & 1u));
		acc += delta;
		out[i] = (int32_t)acc;
	}
	return 0;
}

int hw_studio_rbxm_encode_referents(const int32_t *refs, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!refs || !out || count > out_cap / 4) return -1;
	uint32_t prev = 0;
	for (size_t i = 0; i < count; i++) {
		uint32_t cur = (uint32_t)refs[i];
		uint32_t delta = cur - prev;
		prev = cur;
		uint32_t zz = (delta << 1) ^ (0u - (delta >> 31));
		out[i] = (uint8_t)(zz >> 24);
		out[count + i] = (uint8_t)((zz >> 16) & 0xffu);
		out[2 * count + i] = (uint8_t)((zz >> 8) & 0xffu);
		out[3 * count + i] = (uint8_t)(zz & 0xffu);
	}
	return 0;
}

int hw_studio_rbxm_decode_int32s(const uint8_t *buf, size_t len, int32_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		uint32_t u = ((uint32_t)buf[i] << 24) | ((uint32_t)buf[count + i] << 16) |
		             ((uint32_t)buf[2 * count + i] << 8) | (uint32_t)buf[3 * count + i];
		uint32_t val = (u >> 1) ^ (0u - (u & 1u));
		out[i] = (int32_t)val;
	}
	return 0;
}

int hw_studio_rbxm_encode_int32s(const int32_t *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		uint32_t v = (uint32_t)vals[i];
		uint32_t zz = (v << 1) ^ (0u - (v >> 31));
		out[i] = (uint8_t)(zz >> 24);
		out[count + i] = (uint8_t)((zz >> 16) & 0xffu);
		out[2 * count + i] = (uint8_t)((zz >> 8) & 0xffu);
		out[3 * count + i] = (uint8_t)(zz & 0xffu);
	}
	return 0;
}

int hw_studio_rbxm_decode_int64s(const uint8_t *buf, size_t len, int64_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		uint64_t u = 0;
		for (size_t b = 0; b < 8; b++) {
			u = (u << 8) | (uint64_t)buf[b * count + i];
		}
		uint64_t val = (u >> 1) ^ (0ULL - (u & 1ULL));
		out[i] = (int64_t)val;
	}
	return 0;
}

int hw_studio_rbxm_encode_int64s(const int64_t *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		uint64_t v = (uint64_t)vals[i];
		uint64_t zz = (v << 1) ^ (0ULL - (v >> 63));
		for (size_t b = 0; b < 8; b++) {
			out[b * count + i] = (uint8_t)((zz >> (56u - b * 8u)) & 0xffu);
		}
	}
	return 0;
}

int hw_studio_rbxm_parse_inst(const uint8_t *payload, size_t len, hw_studio_rbxm_inst_chunk *out,
                              int32_t *out_referents, size_t max_referents, uint8_t *out_service_markers,
                              size_t max_markers, char *err, size_t err_cap) {
	if (!payload || !out) {
		set_err(err, err_cap, "invalid arguments to RBXM INST parser");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (len < 8) {
		set_err(err, err_cap, "INST chunk truncated before class name length");
		return -1;
	}
	size_t off = 0;
	out->class_id = read_u32_le(payload + off);
	off += 4;
	uint32_t name_len = read_u32_le(payload + off);
	off += 4;
	if (name_len == 0 || name_len >= sizeof(out->class_name) || name_len > len - off) {
		set_err(err, err_cap, "INST className length invalid (%u)", (unsigned int)name_len);
		return -1;
	}
	memcpy(out->class_name, payload + off, name_len);
	out->class_name[name_len] = '\0';
	off += name_len;

	if (len - off < 5) {
		set_err(err, err_cap, "INST chunk truncated before objectFormat/instanceCount");
		return -1;
	}
	uint8_t obj_fmt = payload[off++];
	if (obj_fmt != 0 && obj_fmt != 1) {
		set_err(err, err_cap, "Unrecognized object format %u (expected 0 or 1)", (unsigned int)obj_fmt);
		return -1;
	}
	out->object_format = obj_fmt;
	uint32_t count = read_u32_le(payload + off);
	off += 4;
	out->instance_count = count;

	if ((size_t)count > (len - off) / 4) {
		set_err(err, err_cap, "INST referent array truncated (count=%u)", (unsigned int)count);
		return -1;
	}
	if (out_referents) {
		if (max_referents < count) {
			set_err(err, err_cap, "INST referent output buffer too small");
			return -1;
		}
		if (hw_studio_rbxm_decode_referents(payload + off, len - off, out_referents, count) != 0) {
			set_err(err, err_cap, "INST referent decode failed");
			return -1;
		}
	}
	off += (size_t)count * 4;

	if (obj_fmt == 1) {
		if (count > len - off) {
			set_err(err, err_cap, "INST service marker bytes truncated");
			return -1;
		}
		if (out_service_markers) {
			if (max_markers < count) {
				set_err(err, err_cap, "INST service marker buffer too small");
				return -1;
			}
			if (count > 0) memcpy(out_service_markers, payload + off, count);
		}
	}
	return 0;
}

int hw_studio_rbxm_encode_inst(const hw_studio_rbxm_inst_chunk *inst, const int32_t *referents,
                               const uint8_t *service_markers, uint8_t *out, size_t out_cap, size_t *out_written) {
	if (out_written) *out_written = 0;
	if (!inst || !out || (inst->object_format != 0 && inst->object_format != 1)) return -1;
	size_t nlen = 0;
	if (bounded_strlen(inst->class_name, sizeof(inst->class_name), &nlen) != 0 || nlen == 0) return -1;
	if (inst->instance_count > 0 && !referents) return -1;
	if (inst->object_format == 1 && inst->instance_count > 0 && !service_markers) return -1;
	size_t fixed = 8 + nlen + 5;
	if (fixed > out_cap) return -1;
	size_t rem = out_cap - fixed;
	size_t per_inst = (inst->object_format == 1) ? 5u : 4u;
	if ((size_t)inst->instance_count > rem / per_inst) return -1;

	size_t off = 0;
	write_u32_le(out + off, inst->class_id);
	off += 4;
	write_u32_le(out + off, (uint32_t)nlen);
	off += 4;
	memcpy(out + off, inst->class_name, nlen);
	off += nlen;
	out[off++] = inst->object_format;
	write_u32_le(out + off, inst->instance_count);
	off += 4;
	if (inst->instance_count > 0) {
		if (hw_studio_rbxm_encode_referents(referents, inst->instance_count, out + off, out_cap - off) != 0) {
			return -1;
		}
		off += (size_t)inst->instance_count * 4;
		if (inst->object_format == 1) {
			memcpy(out + off, service_markers, inst->instance_count);
			off += inst->instance_count;
		}
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_parse_prnt(const uint8_t *payload, size_t len, hw_studio_rbxm_prnt_chunk *out,
                              int32_t *out_child_refs, int32_t *out_parent_refs, size_t max_links, char *err,
                              size_t err_cap) {
	if (!payload || !out) {
		set_err(err, err_cap, "invalid arguments to RBXM PRNT parser");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (len < 5) {
		set_err(err, err_cap, "PRNT chunk truncated before format/linkCount");
		return -1;
	}
	uint8_t fmt = payload[0];
	if (fmt != 0) {
		set_err(err, err_cap, "Unrecognized parent link format %u (expected 0)", (unsigned int)fmt);
		return -1;
	}
	out->format = fmt;
	uint32_t count = read_u32_le(payload + 1);
	out->link_count = count;

	size_t off = 5;
	if ((size_t)count > (len - off) / 8) {
		set_err(err, err_cap, "PRNT referent arrays truncated (count=%u)", (unsigned int)count);
		return -1;
	}
	if ((out_child_refs || out_parent_refs) && max_links < count) {
		set_err(err, err_cap, "PRNT output buffer too small");
		return -1;
	}
	if (out_child_refs) {
		if (hw_studio_rbxm_decode_referents(payload + off, (size_t)count * 4, out_child_refs, count) != 0) {
			set_err(err, err_cap, "PRNT child referent decode failed");
			return -1;
		}
	}
	off += (size_t)count * 4;
	if (out_parent_refs) {
		if (hw_studio_rbxm_decode_referents(payload + off, (size_t)count * 4, out_parent_refs, count) != 0) {
			set_err(err, err_cap, "PRNT parent referent decode failed");
			return -1;
		}
	}
	return 0;
}

int hw_studio_rbxm_encode_prnt(const int32_t *child_refs, const int32_t *parent_refs, uint32_t link_count,
                               uint8_t *out, size_t out_cap, size_t *out_written) {
	if (out_written) *out_written = 0;
	if (!out || out_cap < 5) return -1;
	if (link_count > 0 && (!child_refs || !parent_refs)) return -1;
	if ((size_t)link_count > (out_cap - 5) / 8) return -1;

	size_t off = 0;
	out[off++] = 0; // format = 0
	write_u32_le(out + off, link_count);
	off += 4;
	if (link_count > 0) {
		if (hw_studio_rbxm_encode_referents(child_refs, link_count, out + off, out_cap - off) != 0) return -1;
		off += (size_t)link_count * 4;
		if (hw_studio_rbxm_encode_referents(parent_refs, link_count, out + off, out_cap - off) != 0) return -1;
		off += (size_t)link_count * 4;
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_meta_find(const uint8_t *payload, size_t len, const char *key, char *out_val, size_t val_cap,
                             int *out_found, uint32_t *out_entry_count, char *err, size_t err_cap) {
	if (out_found) *out_found = 0;
	if (out_entry_count) *out_entry_count = 0;
	if (!payload || len < 4) {
		set_err(err, err_cap, "META chunk truncated before entryCount");
		return -1;
	}
	uint32_t count = read_u32_le(payload);
	if (out_entry_count) *out_entry_count = count;
	size_t off = 4;
	size_t want_len = key ? strlen(key) : 0;

	for (uint32_t i = 0; i < count; i++) {
		if (len - off < 4) {
			set_err(err, err_cap, "META truncated reading key length");
			return -1;
		}
		uint32_t klen = read_u32_le(payload + off);
		off += 4;
		if (klen > len - off) {
			set_err(err, err_cap, "META truncated reading key bytes");
			return -1;
		}
		const uint8_t *kptr = payload + off;
		off += klen;

		if (len - off < 4) {
			set_err(err, err_cap, "META truncated reading value length");
			return -1;
		}
		uint32_t vlen = read_u32_le(payload + off);
		off += 4;
		if (vlen > len - off) {
			set_err(err, err_cap, "META truncated reading value bytes");
			return -1;
		}
		const uint8_t *vptr = payload + off;
		off += vlen;

		if (key && klen == want_len && memcmp(kptr, key, want_len) == 0) {
			if (out_found) *out_found = 1;
			if (out_val && val_cap > 0) {
				size_t n = vlen < val_cap - 1 ? vlen : val_cap - 1;
				memcpy(out_val, vptr, n);
				out_val[n] = '\0';
			}
		}
	}
	return 0;
}

int hw_studio_rbxm_sstr_inspect(const uint8_t *payload, size_t len, uint32_t want_index, uint32_t *out_count,
                                uint8_t out_md5[16], const uint8_t **out_data, size_t *out_data_len, char *err,
                                size_t err_cap) {
	if (out_count) *out_count = 0;
	if (out_data) *out_data = NULL;
	if (out_data_len) *out_data_len = 0;
	if (!payload || len < 8) {
		set_err(err, err_cap, "SSTR chunk truncated before version/count");
		return -1;
	}
	uint32_t ver = read_u32_le(payload);
	if (ver != 0) {
		set_err(err, err_cap, "unsupported SSTR version %u", (unsigned int)ver);
		return -1;
	}
	uint32_t count = read_u32_le(payload + 4);
	if (out_count) *out_count = count;
	size_t off = 8;

	for (uint32_t i = 0; i < count; i++) {
		if (len - off < 20) {
			set_err(err, err_cap, "SSTR entry %u truncated before MD5/length", (unsigned int)i);
			return -1;
		}
		const uint8_t *md5 = payload + off;
		off += 16;
		uint32_t dlen = read_u32_le(payload + off);
		off += 4;
		if (dlen > len - off) {
			set_err(err, err_cap, "SSTR entry %u data truncated", (unsigned int)i);
			return -1;
		}
		if (i == want_index) {
			if (out_md5) memcpy(out_md5, md5, 16);
			if (out_data) *out_data = payload + off;
			if (out_data_len) *out_data_len = dlen;
		}
		off += dlen;
	}
	return 0;
}

int hw_studio_rbxm_parse_prop_header(const uint8_t *payload, size_t len, hw_studio_rbxm_prop_header *out, char *err,
                                     size_t err_cap) {
	if (!payload || !out) {
		set_err(err, err_cap, "invalid arguments to RBXM PROP header parser");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	if (len < 8) {
		set_err(err, err_cap, "PROP chunk truncated before property name length");
		return -1;
	}
	out->class_id = read_u32_le(payload);
	uint32_t nlen = read_u32_le(payload + 4);
	size_t off = 8;
	if (nlen == 0 || nlen >= sizeof(out->prop_name) || nlen > len - off) {
		set_err(err, err_cap, "PROP name length invalid (%u)", (unsigned int)nlen);
		return -1;
	}
	memcpy(out->prop_name, payload + off, nlen);
	out->prop_name[nlen] = '\0';
	off += nlen;
	if (len - off < 1) {
		set_err(err, err_cap, "PROP chunk truncated before typeId");
		return -1;
	}
	out->type_id = payload[off++];
	out->data_offset = off;
	return 0;
}

int hw_studio_rbxm_encode_prop_header(uint32_t class_id, const char *prop_name, uint8_t type_id, uint8_t *out,
                                      size_t out_cap, size_t *out_written) {
	if (out_written) *out_written = 0;
	if (!prop_name || !prop_name[0] || !out) return -1;
	size_t nlen = strlen(prop_name);
	if (nlen >= 128 || out_cap < 9 || nlen > out_cap - 9) return -1;
	size_t off = 0;
	write_u32_le(out + off, class_id);
	off += 4;
	write_u32_le(out + off, (uint32_t)nlen);
	off += 4;
	memcpy(out + off, prop_name, nlen);
	off += nlen;
	out[off++] = type_id;
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_floats(const uint8_t *buf, size_t len, float *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		uint32_t u = ((uint32_t)buf[i] << 24) | ((uint32_t)buf[count + i] << 16) |
		             ((uint32_t)buf[2 * count + i] << 8) | (uint32_t)buf[3 * count + i];
		uint32_t bits = (u >> 1) | (u << 31);
		memcpy(&out[i], &bits, sizeof(float));
	}
	return 0;
}

int hw_studio_rbxm_encode_floats(const float *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		uint32_t bits = 0;
		memcpy(&bits, &vals[i], sizeof(uint32_t));
		uint32_t rot = (bits << 1) | (bits >> 31);
		out[i] = (uint8_t)(rot >> 24);
		out[count + i] = (uint8_t)((rot >> 16) & 0xffu);
		out[2 * count + i] = (uint8_t)((rot >> 8) & 0xffu);
		out[3 * count + i] = (uint8_t)(rot & 0xffu);
	}
	return 0;
}

static float rbxm_decode_float_at(const uint8_t *plane, size_t count, size_t i) {
	uint32_t u = ((uint32_t)plane[i] << 24) | ((uint32_t)plane[count + i] << 16) |
	             ((uint32_t)plane[2 * count + i] << 8) | (uint32_t)plane[3 * count + i];
	uint32_t bits = (u >> 1) | (u << 31);
	float f = 0.0f;
	memcpy(&f, &bits, sizeof(float));
	return f;
}

int hw_studio_rbxm_decode_vector3s(const uint8_t *buf, size_t len, float *out_xyz, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out_xyz || count > len / 12) return -1;
	const uint8_t *px = buf;
	const uint8_t *py = buf + count * 4;
	const uint8_t *pz = buf + count * 8;
	for (size_t i = 0; i < count; i++) {
		out_xyz[3 * i + 0] = rbxm_decode_float_at(px, count, i);
		out_xyz[3 * i + 1] = rbxm_decode_float_at(py, count, i);
		out_xyz[3 * i + 2] = rbxm_decode_float_at(pz, count, i);
	}
	return 0;
}

static void rbxm_encode_float_at(uint8_t *plane, size_t count, size_t i, float f) {
	uint32_t bits = 0;
	memcpy(&bits, &f, sizeof(uint32_t));
	uint32_t rot = (bits << 1) | (bits >> 31);
	plane[i] = (uint8_t)(rot >> 24);
	plane[count + i] = (uint8_t)((rot >> 16) & 0xffu);
	plane[2 * count + i] = (uint8_t)((rot >> 8) & 0xffu);
	plane[3 * count + i] = (uint8_t)(rot & 0xffu);
}

int hw_studio_rbxm_encode_vector3s(const float *xyz, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!xyz || !out || count > out_cap / 12) return -1;
	uint8_t *px = out;
	uint8_t *py = out + count * 4;
	uint8_t *pz = out + count * 8;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(px, count, i, xyz[3 * i + 0]);
		rbxm_encode_float_at(py, count, i, xyz[3 * i + 1]);
		rbxm_encode_float_at(pz, count, i, xyz[3 * i + 2]);
	}
	return 0;
}

int hw_studio_rbxm_decode_color3uint8(const uint8_t *buf, size_t len, uint8_t *out_rgb, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out_rgb || count > len / 3) return -1;
	for (size_t i = 0; i < count; i++) {
		out_rgb[3 * i + 0] = buf[i];
		out_rgb[3 * i + 1] = buf[count + i];
		out_rgb[3 * i + 2] = buf[2 * count + i];
	}
	return 0;
}

int hw_studio_rbxm_encode_color3uint8(const uint8_t *rgb, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!rgb || !out || count > out_cap / 3) return -1;
	for (size_t i = 0; i < count; i++) {
		out[i] = rgb[3 * i + 0];
		out[count + i] = rgb[3 * i + 1];
		out[2 * count + i] = rgb[3 * i + 2];
	}
	return 0;
}

int hw_studio_rbxm_decode_string_at(const uint8_t *buf, size_t len, size_t count, size_t index, const uint8_t **out_ptr,
                                    size_t *out_len) {
	if (out_ptr) *out_ptr = NULL;
	if (out_len) *out_len = 0;
	if (!buf || index >= count) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		if (len - off < 4) return -1;
		uint32_t slen = read_u32_le(buf + off);
		off += 4;
		if (slen > len - off) return -1;
		if (i == index) {
			if (out_ptr) *out_ptr = buf + off;
			if (out_len) *out_len = slen;
		}
		off += slen;
	}
	return 0;
}

int hw_studio_rbxm_encode_strings(const char *const *strs, size_t count, uint8_t *out, size_t out_cap,
                                  size_t *out_written) {
	if (out_written) *out_written = 0;
	if (count == 0) return 0;
	if (!strs || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		const char *s = strs[i] ? strs[i] : "";
		size_t slen = strlen(s);
		if (out_cap - off < 4 || slen > out_cap - off - 4) return -1;
		write_u32_le(out + off, (uint32_t)slen);
		off += 4;
		if (slen > 0) {
			memcpy(out + off, s, slen);
			off += slen;
		}
	}
	if (out_written) *out_written = off;
	return 0;
}

static int32_t rbxm_decode_i32_at(const uint8_t *plane, size_t count, size_t i) {
	uint32_t u = ((uint32_t)plane[i] << 24) | ((uint32_t)plane[count + i] << 16) |
	             ((uint32_t)plane[2 * count + i] << 8) | (uint32_t)plane[3 * count + i];
	uint32_t val = (u >> 1) ^ (0u - (u & 1u));
	return (int32_t)val;
}

static float read_f32_le(const uint8_t *p) {
	uint32_t bits = read_u32_le(p);
	float f = 0.0f;
	memcpy(&f, &bits, sizeof(float));
	return f;
}

static void write_f32_le(uint8_t *p, float f) {
	uint32_t bits = 0;
	memcpy(&bits, &f, sizeof(uint32_t));
	p[0] = (uint8_t)(bits & 0xffu);
	p[1] = (uint8_t)((bits >> 8) & 0xffu);
	p[2] = (uint8_t)((bits >> 16) & 0xffu);
	p[3] = (uint8_t)((bits >> 24) & 0xffu);
}

static void rbxm_encode_i32_at(uint8_t *plane, size_t count, size_t i, int32_t v) {
	uint32_t u = (uint32_t)v;
	uint32_t zz = (u << 1) ^ (0u - (u >> 31));
	plane[i] = (uint8_t)(zz >> 24);
	plane[count + i] = (uint8_t)((zz >> 16) & 0xffu);
	plane[2 * count + i] = (uint8_t)((zz >> 8) & 0xffu);
	plane[3 * count + i] = (uint8_t)(zz & 0xffu);
}

int hw_studio_rbxm_decode_udims(const uint8_t *buf, size_t len, hw_studio_rbxm_udim *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 8) return -1;
	const uint8_t *ps = buf;
	const uint8_t *po = buf + count * 4;
	for (size_t i = 0; i < count; i++) {
		out[i].scale = rbxm_decode_float_at(ps, count, i);
		out[i].offset = rbxm_decode_i32_at(po, count, i);
	}
	return 0;
}

int hw_studio_rbxm_encode_udims(const hw_studio_rbxm_udim *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 8) return -1;
	uint8_t *ps = out;
	uint8_t *po = out + count * 4;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(ps, count, i, vals[i].scale);
		rbxm_encode_i32_at(po, count, i, vals[i].offset);
	}
	return 0;
}

int hw_studio_rbxm_decode_udim2s(const uint8_t *buf, size_t len, hw_studio_rbxm_udim2 *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 16) return -1;
	const uint8_t *psx = buf;
	const uint8_t *psy = buf + count * 4;
	const uint8_t *pox = buf + count * 8;
	const uint8_t *poy = buf + count * 12;
	for (size_t i = 0; i < count; i++) {
		out[i].x_scale = rbxm_decode_float_at(psx, count, i);
		out[i].y_scale = rbxm_decode_float_at(psy, count, i);
		out[i].x_offset = rbxm_decode_i32_at(pox, count, i);
		out[i].y_offset = rbxm_decode_i32_at(poy, count, i);
	}
	return 0;
}

int hw_studio_rbxm_encode_udim2s(const hw_studio_rbxm_udim2 *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 16) return -1;
	uint8_t *psx = out;
	uint8_t *psy = out + count * 4;
	uint8_t *pox = out + count * 8;
	uint8_t *poy = out + count * 12;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(psx, count, i, vals[i].x_scale);
		rbxm_encode_float_at(psy, count, i, vals[i].y_scale);
		rbxm_encode_i32_at(pox, count, i, vals[i].x_offset);
		rbxm_encode_i32_at(poy, count, i, vals[i].y_offset);
	}
	return 0;
}

int hw_studio_rbxm_decode_number_ranges(const uint8_t *buf, size_t len, hw_studio_rbxm_number_range *out,
                                        size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		out[i].min_val = read_f32_le(buf + i * 8);
		out[i].max_val = read_f32_le(buf + i * 8 + 4);
	}
	return 0;
}

int hw_studio_rbxm_encode_number_ranges(const hw_studio_rbxm_number_range *vals, size_t count, uint8_t *out,
                                        size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		write_f32_le(out + i * 8, vals[i].min_val);
		write_f32_le(out + i * 8 + 4, vals[i].max_val);
	}
	return 0;
}

int hw_studio_rbxm_decode_phys_props(const uint8_t *buf, size_t len, hw_studio_rbxm_phys_props *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		if (off >= len) return -1;
		uint8_t flag = buf[off++];
		memset(&out[i], 0, sizeof(out[i]));
		if (flag == 0) {
			out[i].custom = 0;
		} else if (flag == 1) {
			if (len - off < 20) return -1;
			out[i].custom = 1;
			out[i].density = read_f32_le(buf + off);
			out[i].friction = read_f32_le(buf + off + 4);
			out[i].elasticity = read_f32_le(buf + off + 8);
			out[i].friction_weight = read_f32_le(buf + off + 12);
			out[i].elasticity_weight = read_f32_le(buf + off + 16);
			off += 20;
		} else {
			return -1;
		}
	}
	return 0;
}

int hw_studio_rbxm_encode_phys_props(const hw_studio_rbxm_phys_props *vals, size_t count, uint8_t *out, size_t out_cap,
                                     size_t *out_written) {
	if (out_written) *out_written = 0;
	if (count == 0) return 0;
	if (!vals || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		if (off >= out_cap) return -1;
		if (!vals[i].custom) {
			out[off++] = 0;
		} else {
			if (out_cap - off < 21) return -1;
			out[off++] = 1;
			write_f32_le(out + off, vals[i].density);
			write_f32_le(out + off + 4, vals[i].friction);
			write_f32_le(out + off + 8, vals[i].elasticity);
			write_f32_le(out + off + 12, vals[i].friction_weight);
			write_f32_le(out + off + 16, vals[i].elasticity_weight);
			off += 20;
		}
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_u32s(const uint8_t *buf, size_t len, uint32_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		out[i] = ((uint32_t)buf[i] << 24) | ((uint32_t)buf[count + i] << 16) |
		         ((uint32_t)buf[2 * count + i] << 8) | (uint32_t)buf[3 * count + i];
	}
	return 0;
}

int hw_studio_rbxm_encode_u32s(const uint32_t *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 4) return -1;
	for (size_t i = 0; i < count; i++) {
		uint32_t v = vals[i];
		out[i] = (uint8_t)(v >> 24);
		out[count + i] = (uint8_t)((v >> 16) & 0xffu);
		out[2 * count + i] = (uint8_t)((v >> 8) & 0xffu);
		out[3 * count + i] = (uint8_t)(v & 0xffu);
	}
	return 0;
}

int hw_studio_rbxm_decode_cframe_orient(uint8_t orient_id, float out_rot[9]) {
	static const float k_normals[6][3] = {
	    {1.0f, 0.0f, 0.0f},  // 0: +X
	    {0.0f, 1.0f, 0.0f},  // 1: +Y
	    {0.0f, 0.0f, 1.0f},  // 2: +Z
	    {-1.0f, 0.0f, 0.0f}, // 3: -X
	    {0.0f, -1.0f, 0.0f}, // 4: -Y
	    {0.0f, 0.0f, -1.0f}, // 5: -Z
	};
	if (!out_rot || orient_id == 0 || orient_id > 36) return -1;
	uint8_t idx = (uint8_t)(orient_id - 1);
	uint8_t c0 = idx / 6;
	uint8_t c1 = idx % 6;
	if ((c0 % 3) == (c1 % 3)) return -1; // collinear axes cannot form an orthonormal basis
	const float *r = k_normals[c0];
	const float *u = k_normals[c1];
	float b[3] = {
	    r[1] * u[2] - r[2] * u[1],
	    r[2] * u[0] - r[0] * u[2],
	    r[0] * u[1] - r[1] * u[0],
	};
	out_rot[0] = r[0];
	out_rot[1] = u[0];
	out_rot[2] = b[0];
	out_rot[3] = r[1];
	out_rot[4] = u[1];
	out_rot[5] = b[1];
	out_rot[6] = r[2];
	out_rot[7] = u[2];
	out_rot[8] = b[2];
	return 0;
}

int hw_studio_rbxm_decode_cframes(const uint8_t *buf, size_t len, hw_studio_rbxm_cframe *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		if (off >= len) return -1;
		uint8_t orient = buf[off++];
		if (orient == 0) {
			if (len - off < 36) return -1;
			for (int k = 0; k < 9; k++) {
				out[i].rot[k] = read_f32_le(buf + off + (size_t)k * 4);
			}
			off += 36;
		} else {
			if (hw_studio_rbxm_decode_cframe_orient(orient, out[i].rot) != 0) return -1;
		}
	}
	if (count > (len - off) / 12) return -1;
	const uint8_t *px = buf + off;
	const uint8_t *py = px + count * 4;
	const uint8_t *pz = py + count * 4;
	for (size_t i = 0; i < count; i++) {
		out[i].pos[0] = rbxm_decode_float_at(px, count, i);
		out[i].pos[1] = rbxm_decode_float_at(py, count, i);
		out[i].pos[2] = rbxm_decode_float_at(pz, count, i);
	}
	return 0;
}

int hw_studio_rbxm_encode_cframes(const hw_studio_rbxm_cframe *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 49) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		out[off++] = 0; // raw 9-float matrix
		for (int k = 0; k < 9; k++) {
			write_f32_le(out + off, vals[i].rot[k]);
			off += 4;
		}
	}
	uint8_t *px = out + off;
	uint8_t *py = px + count * 4;
	uint8_t *pz = py + count * 4;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(px, count, i, vals[i].pos[0]);
		rbxm_encode_float_at(py, count, i, vals[i].pos[1]);
		rbxm_encode_float_at(pz, count, i, vals[i].pos[2]);
	}
	return 0;
}

int hw_studio_rbxm_decode_opt_cframes(const uint8_t *buf, size_t len, hw_studio_rbxm_opt_cframe *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || len < 2 || buf[0] != 0x10) return -1;
	size_t off = 1;
	for (size_t i = 0; i < count; i++) {
		if (off >= len) return -1;
		uint8_t orient = buf[off++];
		if (orient == 0) {
			if (len - off < 36) return -1;
			for (int k = 0; k < 9; k++) {
				out[i].value.rot[k] = read_f32_le(buf + off + (size_t)k * 4);
			}
			off += 36;
		} else {
			if (hw_studio_rbxm_decode_cframe_orient(orient, out[i].value.rot) != 0) return -1;
		}
	}
	if (count > (len - off) / 12) return -1;
	const uint8_t *px = buf + off;
	const uint8_t *py = px + count * 4;
	const uint8_t *pz = py + count * 4;
	for (size_t i = 0; i < count; i++) {
		out[i].value.pos[0] = rbxm_decode_float_at(px, count, i);
		out[i].value.pos[1] = rbxm_decode_float_at(py, count, i);
		out[i].value.pos[2] = rbxm_decode_float_at(pz, count, i);
	}
	off += count * 12;
	if (len - off < 1 + count || buf[off] != 0x02) return -1;
	off++;
	for (size_t i = 0; i < count; i++) {
		out[i].present = buf[off + i] ? 1u : 0u;
	}
	return 0;
}

int hw_studio_rbxm_encode_opt_cframes(const hw_studio_rbxm_opt_cframe *vals, size_t count, uint8_t *out,
                                      size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || out_cap < 2 || count > (out_cap - 2) / 50) return -1;
	size_t off = 0;
	out[off++] = 0x10;
	for (size_t i = 0; i < count; i++) {
		out[off++] = 0;
		for (int k = 0; k < 9; k++) {
			write_f32_le(out + off, vals[i].value.rot[k]);
			off += 4;
		}
	}
	uint8_t *px = out + off;
	uint8_t *py = px + count * 4;
	uint8_t *pz = py + count * 4;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(px, count, i, vals[i].value.pos[0]);
		rbxm_encode_float_at(py, count, i, vals[i].value.pos[1]);
		rbxm_encode_float_at(pz, count, i, vals[i].value.pos[2]);
	}
	off += count * 12;
	out[off++] = 0x02;
	for (size_t i = 0; i < count; i++) {
		out[off++] = vals[i].present ? 1u : 0u;
	}
	return 0;
}

int hw_studio_rbxm_decode_vector2s(const uint8_t *buf, size_t len, float *out_xy, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out_xy || count > len / 8) return -1;
	const uint8_t *px = buf;
	const uint8_t *py = buf + count * 4;
	for (size_t i = 0; i < count; i++) {
		out_xy[2 * i + 0] = rbxm_decode_float_at(px, count, i);
		out_xy[2 * i + 1] = rbxm_decode_float_at(py, count, i);
	}
	return 0;
}

int hw_studio_rbxm_encode_vector2s(const float *xy, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!xy || !out || count > out_cap / 8) return -1;
	uint8_t *px = out;
	uint8_t *py = out + count * 4;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(px, count, i, xy[2 * i + 0]);
		rbxm_encode_float_at(py, count, i, xy[2 * i + 1]);
	}
	return 0;
}

int hw_studio_rbxm_decode_color3s(const uint8_t *buf, size_t len, float *out_rgb, size_t count) {
	return hw_studio_rbxm_decode_vector3s(buf, len, out_rgb, count);
}

int hw_studio_rbxm_encode_color3s(const float *rgb, size_t count, uint8_t *out, size_t out_cap) {
	return hw_studio_rbxm_encode_vector3s(rgb, count, out, out_cap);
}

int hw_studio_rbxm_decode_u64s(const uint8_t *buf, size_t len, uint64_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		uint64_t u = 0;
		for (size_t b = 0; b < 8; b++) {
			u = (u << 8) | (uint64_t)buf[b * count + i];
		}
		out[i] = u;
	}
	return 0;
}

int hw_studio_rbxm_encode_u64s(const uint64_t *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		uint64_t v = vals[i];
		for (size_t b = 0; b < 8; b++) {
			out[b * count + i] = (uint8_t)((v >> (56u - b * 8u)) & 0xffu);
		}
	}
	return 0;
}

int hw_studio_rbxm_decode_float64s(const uint8_t *buf, size_t len, double *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		const uint8_t *p = buf + i * 8;
		uint64_t bits = (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
		memcpy(&out[i], &bits, sizeof(double));
	}
	return 0;
}

int hw_studio_rbxm_encode_float64s(const double *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 8) return -1;
	for (size_t i = 0; i < count; i++) {
		uint64_t bits = 0;
		memcpy(&bits, &vals[i], sizeof(uint64_t));
		uint8_t *p = out + i * 8;
		for (size_t b = 0; b < 8; b++) {
			p[b] = (uint8_t)((bits >> (b * 8u)) & 0xffu);
		}
	}
	return 0;
}

int hw_studio_rbxm_decode_rects(const uint8_t *buf, size_t len, hw_studio_rbxm_rect *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 16) return -1;
	const uint8_t *p0 = buf;
	const uint8_t *p1 = buf + count * 4;
	const uint8_t *p2 = buf + count * 8;
	const uint8_t *p3 = buf + count * 12;
	for (size_t i = 0; i < count; i++) {
		out[i].min_x = rbxm_decode_float_at(p0, count, i);
		out[i].min_y = rbxm_decode_float_at(p1, count, i);
		out[i].max_x = rbxm_decode_float_at(p2, count, i);
		out[i].max_y = rbxm_decode_float_at(p3, count, i);
	}
	return 0;
}

int hw_studio_rbxm_encode_rects(const hw_studio_rbxm_rect *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 16) return -1;
	uint8_t *p0 = out;
	uint8_t *p1 = out + count * 4;
	uint8_t *p2 = out + count * 8;
	uint8_t *p3 = out + count * 12;
	for (size_t i = 0; i < count; i++) {
		rbxm_encode_float_at(p0, count, i, vals[i].min_x);
		rbxm_encode_float_at(p1, count, i, vals[i].min_y);
		rbxm_encode_float_at(p2, count, i, vals[i].max_x);
		rbxm_encode_float_at(p3, count, i, vals[i].max_y);
	}
	return 0;
}

int hw_studio_rbxm_decode_unique_ids(const uint8_t *buf, size_t len, uint8_t (*out_ids)[16], size_t count) {
	if (count == 0) return 0;
	if (!buf || !out_ids || count > len / 16) return -1;
	for (size_t i = 0; i < count; i++) {
		for (size_t b = 0; b < 16; b++) {
			out_ids[i][b] = buf[b * count + i];
		}
	}
	return 0;
}

int hw_studio_rbxm_encode_unique_ids(const uint8_t (*ids)[16], size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!ids || !out || count > out_cap / 16) return -1;
	for (size_t i = 0; i < count; i++) {
		for (size_t b = 0; b < 16; b++) {
			out[b * count + i] = ids[i][b];
		}
	}
	return 0;
}

int hw_studio_rbxm_decode_fonts(const uint8_t *buf, size_t len, hw_studio_rbxm_font *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		memset(&out[i], 0, sizeof(out[i]));
		if (len - off < 4) return -1;
		uint32_t flen = read_u32_le(buf + off);
		off += 4;
		if (flen > len - off) return -1;
		size_t fcopy = flen < sizeof(out[i].family) - 1 ? flen : sizeof(out[i].family) - 1;
		if (fcopy > 0) memcpy(out[i].family, buf + off, fcopy);
		out[i].family[fcopy] = '\0';
		off += flen;

		if (len - off < 7) return -1; // u16 weight + u8 style + u32 cachedFaceLen
		out[i].weight = read_u16_le(buf + off);
		off += 2;
		out[i].style = buf[off++];
		uint32_t clen = read_u32_le(buf + off);
		off += 4;
		if (clen > len - off) return -1;
		size_t ccopy = clen < sizeof(out[i].cached_face_id) - 1 ? clen : sizeof(out[i].cached_face_id) - 1;
		if (ccopy > 0) memcpy(out[i].cached_face_id, buf + off, ccopy);
		out[i].cached_face_id[ccopy] = '\0';
		off += clen;
	}
	return 0;
}

int hw_studio_rbxm_encode_fonts(const hw_studio_rbxm_font *vals, size_t count, uint8_t *out, size_t out_cap,
                                size_t *out_written) {
	if (out_written) *out_written = 0;
	if (count == 0) return 0;
	if (!vals || !out) return -1;
	size_t off = 0;
	for (size_t i = 0; i < count; i++) {
		size_t flen = 0;
		size_t clen = 0;
		if (bounded_strlen(vals[i].family, sizeof(vals[i].family), &flen) != 0 ||
		    bounded_strlen(vals[i].cached_face_id, sizeof(vals[i].cached_face_id), &clen) != 0) {
			return -1;
		}
		if (flen > out_cap - off || out_cap - off - flen < 11 || clen > out_cap - off - flen - 11) {
			return -1;
		}
		write_u32_le(out + off, (uint32_t)flen);
		off += 4;
		if (flen > 0) memcpy(out + off, vals[i].family, flen);
		off += flen;
		write_u16_le(out + off, vals[i].weight);
		off += 2;
		out[off++] = vals[i].style;
		write_u32_le(out + off, (uint32_t)clen);
		off += 4;
		if (clen > 0) memcpy(out + off, vals[i].cached_face_id, clen);
		off += clen;
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_rays(const uint8_t *buf, size_t len, hw_studio_rbxm_ray *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 24) return -1;
	for (size_t i = 0; i < count; i++) {
		const uint8_t *p = buf + i * 24;
		out[i].origin[0] = read_f32_le(p + 0);
		out[i].origin[1] = read_f32_le(p + 4);
		out[i].origin[2] = read_f32_le(p + 8);
		out[i].direction[0] = read_f32_le(p + 12);
		out[i].direction[1] = read_f32_le(p + 16);
		out[i].direction[2] = read_f32_le(p + 20);
	}
	return 0;
}

int hw_studio_rbxm_encode_rays(const hw_studio_rbxm_ray *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 24) return -1;
	for (size_t i = 0; i < count; i++) {
		uint8_t *p = out + i * 24;
		write_f32_le(p + 0, vals[i].origin[0]);
		write_f32_le(p + 4, vals[i].origin[1]);
		write_f32_le(p + 8, vals[i].origin[2]);
		write_f32_le(p + 12, vals[i].direction[0]);
		write_f32_le(p + 16, vals[i].direction[1]);
		write_f32_le(p + 20, vals[i].direction[2]);
	}
	return 0;
}

int hw_studio_rbxm_decode_vec3i16s(const uint8_t *buf, size_t len, hw_studio_rbxm_vec3i16 *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 6) return -1;
	for (size_t i = 0; i < count; i++) {
		const uint8_t *p = buf + i * 6;
		out[i].x = (int16_t)read_u16_le(p + 0);
		out[i].y = (int16_t)read_u16_le(p + 2);
		out[i].z = (int16_t)read_u16_le(p + 4);
	}
	return 0;
}

int hw_studio_rbxm_encode_vec3i16s(const hw_studio_rbxm_vec3i16 *vals, size_t count, uint8_t *out, size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 6) return -1;
	for (size_t i = 0; i < count; i++) {
		uint8_t *p = out + i * 6;
		uint16_t x = (uint16_t)vals[i].x;
		uint16_t y = (uint16_t)vals[i].y;
		uint16_t z = (uint16_t)vals[i].z;
		p[0] = (uint8_t)(x & 0xffu);
		p[1] = (uint8_t)(x >> 8);
		p[2] = (uint8_t)(y & 0xffu);
		p[3] = (uint8_t)(y >> 8);
		p[4] = (uint8_t)(z & 0xffu);
		p[5] = (uint8_t)(z >> 8);
	}
	return 0;
}

int hw_studio_rbxm_decode_contents(const uint8_t *buf, size_t len, hw_studio_rbxm_content *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || !out || count > len / 4) return -1;
	size_t off = count * 4;
	uint32_t expected_uris = 0;
	uint32_t expected_objs = 0;
	for (size_t i = 0; i < count; i++) {
		memset(&out[i], 0, sizeof(out[i]));
		out[i].object_ref = -1;
		uint32_t st = ((uint32_t)buf[i] << 24) | ((uint32_t)buf[count + i] << 16) |
		              ((uint32_t)buf[2 * count + i] << 8) | (uint32_t)buf[3 * count + i];
		out[i].source_type = st;
		if (st == 1) {
			expected_uris++;
		} else if (st == 2) {
			expected_objs++;
		} else if (st != 0) {
			return -1;
		}
	}
	if (len - off < 4) return -1;
	uint32_t uri_count = read_u32_le(buf + off);
	off += 4;
	if (uri_count != expected_uris) return -1;
	size_t ui = 0;
	for (uint32_t k = 0; k < uri_count; k++) {
		if (len - off < 4) return -1;
		uint32_t slen = read_u32_le(buf + off);
		off += 4;
		if (slen > len - off) return -1;
		while (ui < count && out[ui].source_type != 1) ui++;
		if (ui >= count) return -1;
		size_t n = slen < sizeof(out[ui].uri) - 1 ? slen : sizeof(out[ui].uri) - 1;
		if (n > 0) memcpy(out[ui].uri, buf + off, n);
		out[ui].uri[n] = '\0';
		ui++;
		off += slen;
	}
	if (len - off < 4) return -1;
	uint32_t obj_count = read_u32_le(buf + off);
	off += 4;
	if (obj_count != expected_objs || (size_t)obj_count > (len - off) / 4) return -1;
	if (obj_count > 0) {
		int32_t *refs = malloc((size_t)obj_count * sizeof(int32_t));
		if (!refs) return -1;
		int rc = hw_studio_rbxm_decode_referents(buf + off, len - off, refs, obj_count);
		if (rc == 0) {
			size_t oi = 0;
			for (uint32_t k = 0; k < obj_count; k++) {
				while (oi < count && out[oi].source_type != 2) oi++;
				if (oi < count) out[oi++].object_ref = refs[k];
			}
		}
		free(refs);
		if (rc != 0) return -1;
	}
	return 0;
}

int hw_studio_rbxm_encode_contents(const hw_studio_rbxm_content *vals, size_t count, uint8_t *out, size_t out_cap,
                                   size_t *out_written) {
	if (out_written) *out_written = 0;
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap / 4) return -1;
	uint32_t uri_count = 0;
	uint32_t obj_count = 0;
	for (size_t i = 0; i < count; i++) {
		uint32_t st = vals[i].source_type;
		if (st == 1) {
			uri_count++;
		} else if (st == 2) {
			obj_count++;
		} else if (st != 0) {
			return -1;
		}
		out[i] = (uint8_t)(st >> 24);
		out[count + i] = (uint8_t)((st >> 16) & 0xffu);
		out[2 * count + i] = (uint8_t)((st >> 8) & 0xffu);
		out[3 * count + i] = (uint8_t)(st & 0xffu);
	}
	size_t off = count * 4;
	if (out_cap - off < 4) return -1;
	write_u32_le(out + off, uri_count);
	off += 4;
	for (size_t i = 0; i < count; i++) {
		if (vals[i].source_type != 1) continue;
		size_t ulen = 0;
		if (bounded_strlen(vals[i].uri, sizeof(vals[i].uri), &ulen) != 0) return -1;
		if (out_cap - off < 4 || ulen > out_cap - off - 4) return -1;
		write_u32_le(out + off, (uint32_t)ulen);
		off += 4;
		if (ulen > 0) {
			memcpy(out + off, vals[i].uri, ulen);
			off += ulen;
		}
	}
	if (out_cap - off < 4) return -1;
	write_u32_le(out + off, obj_count);
	off += 4;
	if (obj_count > 0) {
		if ((size_t)obj_count > (out_cap - off) / 4) return -1;
		int32_t *refs = malloc((size_t)obj_count * sizeof(int32_t));
		if (!refs) return -1;
		size_t k = 0;
		for (size_t i = 0; i < count; i++) {
			if (vals[i].source_type == 2) refs[k++] = vals[i].object_ref;
		}
		int rc = hw_studio_rbxm_encode_referents(refs, obj_count, out + off, out_cap - off);
		free(refs);
		if (rc != 0) return -1;
		off += (size_t)obj_count * 4;
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_number_seq(const uint8_t *buf, size_t len, hw_studio_rbxm_num_seq_kp *out, size_t max_kps,
                                     size_t *out_count, size_t *out_consumed) {
	if (out_count) *out_count = 0;
	if (out_consumed) *out_consumed = 0;
	if (!buf || len < 4) return -1;
	uint32_t kps = read_u32_le(buf);
	if ((size_t)kps > (len - 4) / 12) return -1;
	if (out && max_kps < kps) return -1;
	for (uint32_t i = 0; i < kps; i++) {
		const uint8_t *p = buf + 4 + (size_t)i * 12;
		if (out) {
			out[i].time = read_f32_le(p + 0);
			out[i].value = read_f32_le(p + 4);
			out[i].envelope = read_f32_le(p + 8);
		}
	}
	if (out_count) *out_count = kps;
	if (out_consumed) *out_consumed = 4 + (size_t)kps * 12;
	return 0;
}

int hw_studio_rbxm_encode_number_seq(const hw_studio_rbxm_num_seq_kp *kps, size_t count, uint8_t *out, size_t out_cap,
                                     size_t *out_written) {
	if (out_written) *out_written = 0;
	if (!out || out_cap < 4) return -1;
	if (count > 0 && !kps) return -1;
	if (count > (out_cap - 4) / 12) return -1;
	write_u32_le(out, (uint32_t)count);
	size_t off = 4;
	for (size_t i = 0; i < count; i++) {
		write_f32_le(out + off + 0, kps[i].time);
		write_f32_le(out + off + 4, kps[i].value);
		write_f32_le(out + off + 8, kps[i].envelope);
		off += 12;
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_color_seq(const uint8_t *buf, size_t len, hw_studio_rbxm_col_seq_kp *out, size_t max_kps,
                                    size_t *out_count, size_t *out_consumed) {
	if (out_count) *out_count = 0;
	if (out_consumed) *out_consumed = 0;
	if (!buf || len < 4) return -1;
	uint32_t kps = read_u32_le(buf);
	if ((size_t)kps > (len - 4) / 20) return -1;
	if (out && max_kps < kps) return -1;
	for (uint32_t i = 0; i < kps; i++) {
		const uint8_t *p = buf + 4 + (size_t)i * 20;
		if (out) {
			out[i].time = read_f32_le(p + 0);
			out[i].r = read_f32_le(p + 4);
			out[i].g = read_f32_le(p + 8);
			out[i].b = read_f32_le(p + 12);
			out[i].envelope = read_f32_le(p + 16);
		}
	}
	if (out_count) *out_count = kps;
	if (out_consumed) *out_consumed = 4 + (size_t)kps * 20;
	return 0;
}

int hw_studio_rbxm_encode_color_seq(const hw_studio_rbxm_col_seq_kp *kps, size_t count, uint8_t *out, size_t out_cap,
                                    size_t *out_written) {
	if (out_written) *out_written = 0;
	if (!out || out_cap < 4) return -1;
	if (count > 0 && !kps) return -1;
	if (count > (out_cap - 4) / 20) return -1;
	write_u32_le(out, (uint32_t)count);
	size_t off = 4;
	for (size_t i = 0; i < count; i++) {
		write_f32_le(out + off + 0, kps[i].time);
		write_f32_le(out + off + 4, kps[i].r);
		write_f32_le(out + off + 8, kps[i].g);
		write_f32_le(out + off + 12, kps[i].b);
		write_f32_le(out + off + 16, kps[i].envelope);
		off += 20;
	}
	if (out_written) *out_written = off;
	return 0;
}

int hw_studio_rbxm_decode_bitmasks(const uint8_t *buf, size_t len, uint8_t valid_mask, uint8_t *out, size_t count) {
	if (count == 0) return 0;
	if (!buf || count > len) return -1;
	for (size_t i = 0; i < count; i++) {
		if ((buf[i] & (uint8_t)~valid_mask) != 0) return -1;
		if (out) out[i] = buf[i];
	}
	return 0;
}

int hw_studio_rbxm_encode_bitmasks(const uint8_t *vals, size_t count, uint8_t valid_mask, uint8_t *out,
                                   size_t out_cap) {
	if (count == 0) return 0;
	if (!vals || !out || count > out_cap) return -1;
	for (size_t i = 0; i < count; i++) {
		if ((vals[i] & (uint8_t)~valid_mask) != 0) return -1;
		out[i] = vals[i];
	}
	return 0;
}

const char *hw_studio_rbxm_prop_type_name(uint8_t type_id) {
	switch (type_id) {
	case 0x01:
		return "String";
	case 0x02:
		return "Bool";
	case 0x03:
		return "Int32";
	case 0x04:
		return "Float32";
	case 0x05:
		return "Float64";
	case 0x06:
		return "UDim";
	case 0x07:
		return "UDim2";
	case 0x08:
		return "Ray";
	case 0x09:
		return "Faces";
	case 0x0a:
		return "Axes";
	case 0x0b:
		return "BrickColor";
	case 0x0c:
		return "Color3";
	case 0x0d:
		return "Vector2";
	case 0x0e:
		return "Vector3";
	case 0x10:
		return "CFrame";
	case 0x12:
		return "Enum";
	case 0x13:
		return "Ref";
	case 0x14:
		return "Vector3int16";
	case 0x15:
		return "NumberSequence";
	case 0x16:
		return "ColorSequence";
	case 0x17:
		return "NumberRange";
	case 0x18:
		return "Rect";
	case 0x19:
		return "PhysicalProperties";
	case 0x1a:
		return "Color3uint8";
	case 0x1b:
		return "Int64";
	case 0x1c:
		return "SharedString";
	case 0x1d:
		return "Bytecode";
	case 0x1e:
		return "OptionalCFrame";
	case 0x1f:
		return "UniqueId";
	case 0x20:
		return "Font";
	case 0x21:
		return "SecurityCapabilities";
	case 0x22:
		return "Content";
	case 0x23:
		return "ContentMap";
	default:
		return NULL;
	}
}

int hw_studio_security_identity_level(const char *name) {
	if (!name) return -1;
	if (strcmp(name, "GameScript") == 0) return 2;
	if (strcmp(name, "CommandBar") == 0) return 4;
	if (strcmp(name, "ElevatedStudioPlugin") == 0) return 6;
	return -1;
}

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_json_escape_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"') {
			if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
		} else if (c == '\\') {
			if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
		} else if (c == '\b') {
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
		} else if (c == '\f') {
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, esc, 6) != 0) return -1;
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
		const char *run = c->p;
		while (c->p < c->end && (unsigned char)*c->p >= 0x20u && *c->p != '"' && *c->p != '\\') c->p++;
		if (c->p > run && hw_buf_append(out, run, (size_t)(c->p - run)) != 0) return -1;
		if (c->p >= c->end) return -1;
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
					uint8_t u8b[2] = {(uint8_t)(0xC0 | (cp >> 6)), (uint8_t)(0x80 | (cp & 0x3F))};
					if (hw_buf_append(out, u8b, 2) != 0) return -1;
				} else {
					uint8_t u8b[3] = {(uint8_t)(0xE0 | (cp >> 12)), (uint8_t)(0x80 | ((cp >> 6) & 0x3F)),
					                  (uint8_t)(0x80 | (cp & 0x3F))};
					if (hw_buf_append(out, u8b, 3) != 0) return -1;
				}
				break;
			}
			default:
				return -1;
			}
		} else {
			return -1;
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

int hw_studio_oauth_validate_launch_mode1(const char *msg_json, size_t msg_len, int64_t *out_userid, char *err,
                                          size_t err_cap) {
	if (!msg_json || msg_len == 0) {
		set_err(err, err_cap, "empty LaunchAuthConfig mode 1 JSON");
		return -1;
	}
	jp_cur c = {msg_json, msg_json + msg_len};
	jp_skip_ws(&c);
	if (c.p >= c.end || *c.p != '{') {
		set_err(err, err_cap, "LaunchAuthConfig mode 1 must be a JSON object");
		return -1;
	}
	c.p++;

	int has_userid = 0;
	int has_code_or_state = 0;
	char uid_buf[64] = "";

	hw_buf key, val;
	hw_buf_init(&key);
	hw_buf_init(&val);

	int first = 1;
	int rc = 0;
	for (;;) {
		jp_skip_ws(&c);
		if (c.p >= c.end) {
			set_err(err, err_cap, "unterminated LaunchAuthConfig mode 1 JSON");
			rc = -1;
			break;
		}
		if (*c.p == '}') {
			c.p++;
			break;
		}
		if (!first) {
			if (*c.p != ',') {
				set_err(err, err_cap, "expected comma in LaunchAuthConfig mode 1");
				rc = -1;
				break;
			}
			c.p++;
		}
		first = 0;
		if (jp_parse_string(&c, &key) != 0) {
			set_err(err, err_cap, "invalid key in LaunchAuthConfig mode 1");
			rc = -1;
			break;
		}
		jp_skip_ws(&c);
		if (c.p >= c.end || *c.p != ':') {
			set_err(err, err_cap, "expected colon in LaunchAuthConfig mode 1");
			rc = -1;
			break;
		}
		c.p++;
		if (jp_parse_string(&c, &val) != 0) {
			set_err(err, err_cap, "LaunchAuthConfig mode 1 values must be strings");
			rc = -1;
			break;
		}
		const char *k = (const char *)hw_buf_head(&key);
		const char *v = (const char *)hw_buf_head(&val);
		if (strcmp(k, "userid") == 0) {
			has_userid = 1;
			snprintf(uid_buf, sizeof(uid_buf), "%s", v);
		} else if (strcmp(k, "code") == 0 || strcmp(k, "state") == 0) {
			has_code_or_state = 1;
		} else {
			set_err(err, err_cap, "unknown key '%s' in LaunchAuthConfig mode 1", k);
			rc = -1;
			break;
		}
	}

	hw_buf_free(&key);
	hw_buf_free(&val);
	if (rc != 0) return -1;

	jp_skip_ws(&c);
	if (c.p != c.end) {
		set_err(err, err_cap, "trailing bytes in LaunchAuthConfig mode 1");
		return -1;
	}
	if (has_code_or_state) {
		set_err(err, err_cap, "LaunchAuthConfig mode 1 forbids code/state");
		return -1;
	}
	if (!has_userid || !is_decimal_str(uid_buf)) {
		set_err(err, err_cap, "LaunchAuthConfig mode 1 requires decimal userid");
		return -1;
	}
	errno = 0;
	char *ep = NULL;
	long long uid = strtoll(uid_buf, &ep, 10);
	if (errno != 0 || !ep || *ep != '\0') {
		set_err(err, err_cap, "LaunchAuthConfig mode 1 userid out of range");
		return -1;
	}
	if (out_userid) *out_userid = (int64_t)uid;
	return 0;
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
		} else if (channel > UINT32_MAX) {
			set_err(err, err_cap, "Channel exceeds uint32_t range");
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

static int xml_attr_extract(const char *p, const char *end, const char *attr_name, char *dst, size_t dst_cap) {
	size_t alen = strlen(attr_name);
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

		if (nlen == alen && memcmp(ns, attr_name, alen) == 0) {
			if (dst && dst_cap > 0) {
				size_t n = vlen < dst_cap - 1 ? vlen : dst_cap - 1;
				memcpy(dst, vs, n);
				dst[n] = '\0';
			}
			return 1;
		}
	}
	return 0;
}

static int xml_attr_equals(const char *p, const char *end, const char *attr_name, const char *want_val) {
	char val[256];
	if (!xml_attr_extract(p, end, attr_name, val, sizeof(val))) return 0;
	return strcmp(val, want_val) == 0;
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
			} else if (tag_matches(ns, nlen, "Expansion")) {
				out->expansions++;
			} else if (tag_matches(ns, nlen, "ActionGroup")) {
				out->action_groups++;
			}
			if (xml_attr_extract(ne, gt, "fflag", NULL, 0)) out->fflag_gated++;
			if (xml_attr_equals(ne, gt, "internal", "true")) out->internal_items++;
			if (xml_attr_equals(ne, gt, "isWindowsOnly", "true")) out->windows_only++;
			if (xml_attr_equals(ne, gt, "debugOnly", "true")) out->debug_only++;
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


int hw_studio_system_menu_find_action_xml(const char *path, const char *action_name,
                                          hw_studio_system_menu_action_info *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !action_name || !action_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to system menu action lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	char cur_menu[64] = "";
	char cur_submenu[64] = "";
	char cur_menu_enabled[64] = "";
	char cur_menu_visible[64] = "";
	char cur_sub_enabled[64] = "";
	char cur_sub_visible[64] = "";
	int submenu_depth = 0;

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Menu")) {
				cur_menu[0] = '\0';
				cur_submenu[0] = '\0';
				cur_menu_enabled[0] = '\0';
				cur_menu_visible[0] = '\0';
				cur_sub_enabled[0] = '\0';
				cur_sub_visible[0] = '\0';
				submenu_depth = 0;
			} else if (tag_matches(ns, nlen, "SubMenu")) {
				if (submenu_depth > 0) submenu_depth--;
				if (submenu_depth == 0) {
					cur_submenu[0] = '\0';
					cur_sub_enabled[0] = '\0';
					cur_sub_visible[0] = '\0';
				}
			}
		} else {
			if (tag_matches(ns, nlen, "Menu")) {
				if (!self_close) {
					cur_menu[0] = '\0';
					cur_menu_enabled[0] = '\0';
					cur_menu_visible[0] = '\0';
					xml_attr_extract(ne, gt, "name", cur_menu, sizeof(cur_menu));
					xml_attr_extract(ne, gt, "isEnabledIf", cur_menu_enabled, sizeof(cur_menu_enabled));
					xml_attr_extract(ne, gt, "isVisibleIf", cur_menu_visible, sizeof(cur_menu_visible));
				}
			} else if (tag_matches(ns, nlen, "SubMenu")) {
				if (!self_close) {
					if (submenu_depth == 0) {
						cur_submenu[0] = '\0';
						cur_sub_enabled[0] = '\0';
						cur_sub_visible[0] = '\0';
						xml_attr_extract(ne, gt, "name", cur_submenu, sizeof(cur_submenu));
						xml_attr_extract(ne, gt, "isEnabledIf", cur_sub_enabled, sizeof(cur_sub_enabled));
						xml_attr_extract(ne, gt, "isVisibleIf", cur_sub_visible, sizeof(cur_sub_visible));
					}
					submenu_depth++;
				}
			} else if (tag_matches(ns, nlen, "Action")) {
				if (xml_attr_equals(ne, gt, "name", action_name)) {
					out->found = 1;
					snprintf(out->menu_name, sizeof(out->menu_name), "%s", cur_menu);
					snprintf(out->submenu_name, sizeof(out->submenu_name), "%s", cur_submenu);
					const char *en = cur_sub_enabled[0] ? cur_sub_enabled : cur_menu_enabled;
					const char *vis = cur_sub_visible[0] ? cur_sub_visible : cur_menu_visible;
					snprintf(out->menu_enabled_if, sizeof(out->menu_enabled_if), "%s", en);
					snprintf(out->menu_visible_if, sizeof(out->menu_visible_if), "%s", vis);
					xml_attr_extract(ne, gt, "fflag", out->fflag, sizeof(out->fflag));
					out->internal_only = xml_attr_equals(ne, gt, "internal", "true");
					out->windows_only = xml_attr_equals(ne, gt, "isWindowsOnly", "true");
					out->debug_only = xml_attr_equals(ne, gt, "debugOnly", "true");
					break;
				}
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


static int parse_oauth2_distributor_entry(jp_cur *c, const char *dist_name, char *client_id_out, size_t client_id_cap,
                                          char *metadata_url_out, size_t metadata_url_cap, int *got_client,
                                          int *got_meta, char *err, size_t err_cap) {
	jp_skip_ws(c);
	if (c->p >= c->end || *c->p != '{') {
		set_err(err, err_cap, "OAuth2Config %s distributor must be a JSON object", dist_name);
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
			set_err(err, err_cap, "unterminated %s distributor object", dist_name);
			rc = -1;
			break;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		if (!first) {
			if (*c->p != ',') {
				set_err(err, err_cap, "expected comma in %s distributor object", dist_name);
				rc = -1;
				break;
			}
			c->p++;
		}
		first = 0;
		if (jp_parse_string(c, &key) != 0) {
			set_err(err, err_cap, "invalid key in %s distributor object", dist_name);
			rc = -1;
			break;
		}
		jp_skip_ws(c);
		if (c->p >= c->end || *c->p != ':') {
			set_err(err, err_cap, "expected colon in %s distributor object", dist_name);
			rc = -1;
			break;
		}
		c->p++;

		const char *k = (const char *)hw_buf_head(&key);
		if (strcmp(k, "clientId") == 0) {
			if (jp_parse_string(c, &val) != 0) {
				set_err(err, err_cap, "%s.clientId must be a string", dist_name);
				rc = -1;
				break;
			}
			const char *v = (const char *)hw_buf_head(&val);
			if (strlen(v) >= client_id_cap) {
				set_err(err, err_cap, "%s.clientId exceeds buffer", dist_name);
				rc = -1;
				break;
			}
			snprintf(client_id_out, client_id_cap, "%s", v);
			if (got_client) *got_client = 1;
		} else if (strcmp(k, "metadataUrl") == 0) {
			if (jp_parse_string(c, &val) != 0) {
				set_err(err, err_cap, "%s.metadataUrl must be a string", dist_name);
				rc = -1;
				break;
			}
			const char *v = (const char *)hw_buf_head(&val);
			if (strlen(v) >= metadata_url_cap) {
				set_err(err, err_cap, "%s.metadataUrl exceeds buffer", dist_name);
				rc = -1;
				break;
			}
			snprintf(metadata_url_out, metadata_url_cap, "%s", v);
			if (got_meta) *got_meta = 1;
		} else if (jp_skip_value(c, 0) != 0) {
			set_err(err, err_cap, "invalid value for %s.%s", dist_name, k);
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
		out->distributor_count++;
		if (strcmp(k, "Global") == 0) {
			*got_global = 1;
			if (parse_oauth2_distributor_entry(c, "Global", out->client_id, sizeof(out->client_id), out->metadata_url,
			                                   sizeof(out->metadata_url), got_client, got_meta, err, err_cap) != 0) {
				rc = -1;
				break;
			}
		} else if (strcmp(k, "ChinaJointVenture") == 0) {
			if (parse_oauth2_distributor_entry(c, "ChinaJointVenture", out->china_client_id,
			                                   sizeof(out->china_client_id), out->china_metadata_url,
			                                   sizeof(out->china_metadata_url), NULL, NULL, err, err_cap) != 0) {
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
	int item_depth = 0;
	int class_depth = 0;
	int in_class_props = 0;
	int reading_browsable = 0;
	const char *browsable_start = NULL;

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Item")) {
				if (class_depth > 0 && item_depth == class_depth) {
					class_depth = 0;
					in_class_props = 0;
					reading_browsable = 0;
				}
				if (item_depth > 0) item_depth--;
			} else if (in_class_props && tag_matches(ns, nlen, "Properties")) {
				in_class_props = 0;
				reading_browsable = 0;
			} else if (reading_browsable && browsable_start) {
				const char *ts = browsable_start;
				const char *te = lt;
				while (ts < te && isspace((unsigned char)*ts)) ts++;
				while (te > ts && isspace((unsigned char)te[-1])) te--;
				if ((size_t)(te - ts) == 5 && memcmp(ts, "false", 5) == 0) {
					out->non_browsable_classes++;
				}
				reading_browsable = 0;
				browsable_start = NULL;
			}
		} else {
			if (tag_matches(ns, nlen, "Item")) {
				if (!self_close) item_depth++;
				char cls[64] = "";
				if (xml_attr_extract(ne, gt, "class", cls, sizeof(cls))) {
					if (strcmp(cls, "ReflectionMetadataClass") == 0) {
						out->classes++;
						if (!self_close && class_depth == 0) class_depth = item_depth;
					} else if (strcmp(cls, "ReflectionMetadataMember") == 0) {
						out->members++;
					} else if (strcmp(cls, "ReflectionMetadataEnum") == 0) {
						out->enums++;
					} else if (strcmp(cls, "ReflectionMetadataEnumItem") == 0) {
						out->enum_items++;
					} else if (strcmp(cls, "ReflectionMetadataProperties") == 0) {
						out->property_containers++;
					} else if (strcmp(cls, "ReflectionMetadataFunctions") == 0) {
						out->function_containers++;
					} else if (strcmp(cls, "ReflectionMetadataEvents") == 0) {
						out->event_containers++;
					} else if (strcmp(cls, "ReflectionMetadataYieldFunctions") == 0) {
						out->yield_function_containers++;
					} else if (strcmp(cls, "ReflectionMetadataCallbacks") == 0) {
						out->callback_containers++;
					}
				}
			} else if (class_depth > 0 && item_depth == class_depth && tag_matches(ns, nlen, "Properties")) {
				if (!self_close) in_class_props = 1;
			} else if (xml_attr_equals(ne, gt, "name", "ExplorerImageIndex")) {
				out->explorer_image_indices++;
			} else if (xml_attr_equals(ne, gt, "name", "PreferredParent")) {
				out->preferred_parents++;
			} else if (in_class_props && !self_close && xml_attr_equals(ne, gt, "name", "Browsable")) {
				reading_browsable = 1;
				browsable_start = gt + 1;
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


static int copy_trimmed(const char *start, const char *end, char *dst, size_t dst_cap) {
	while (start < end && isspace((unsigned char)*start)) start++;
	while (end > start && isspace((unsigned char)end[-1])) end--;
	size_t n = (size_t)(end - start);
	if (n == 0 || n >= dst_cap) return -1;
	memcpy(dst, start, n);
	dst[n] = '\0';
	return 0;
}

static int parse_int_trimmed(const char *start, const char *end, int *out_val) {
	char tmp[32];
	if (copy_trimmed(start, end, tmp, sizeof(tmp)) != 0) return -1;
	char *ep = NULL;
	long v = strtol(tmp, &ep, 10);
	if (!ep || *ep != '\0') return -1;
	*out_val = (int)v;
	return 0;
}

static int parse_bool_trimmed(const char *start, const char *end) {
	char tmp[16];
	if (copy_trimmed(start, end, tmp, sizeof(tmp)) != 0) return -1;
	if (strcmp(tmp, "true") == 0) return 1;
	if (strcmp(tmp, "false") == 0) return 0;
	return -1;
}

int hw_studio_reflection_find_class_xml(const char *path, const char *class_name, hw_studio_reflection_class_info *out,
                                        char *err, size_t err_cap) {
	if (!path || !path[0] || !class_name || !class_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ReflectionMetadata class lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	out->browsable = -1;
	out->insertable = -1;
	out->deprecated = -1;

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int item_depth = 0;
	int class_item_depth = 0; // >0 when inside a ReflectionMetadataClass <Item>
	int in_class_props = 0;   // 1 when inside the direct <Properties> of that class
	int cur_prop_kind = 0;    // 1=Name, 2=ExplorerImageIndex, 3=ExplorerOrder, 4=ClassCategory,
	                          // 5=PreferredParent, 6=Browsable, 7=Insertable, 8=Deprecated
	const char *text_start = NULL;

	hw_studio_reflection_class_info cur;
	char cur_name[128] = "";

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Item")) {
				if (class_item_depth > 0 && item_depth == class_item_depth) {
					class_item_depth = 0;
					in_class_props = 0;
					cur_prop_kind = 0;
				}
				if (item_depth > 0) item_depth--;
			} else if (in_class_props && tag_matches(ns, nlen, "Properties")) {
				in_class_props = 0;
				cur_prop_kind = 0;
				if (strcmp(cur_name, class_name) == 0) {
					*out = cur;
					out->found = 1;
					break;
				}
			} else if (in_class_props && cur_prop_kind != 0 && text_start) {
				if (cur_prop_kind == 1) {
					(void)copy_trimmed(text_start, lt, cur_name, sizeof(cur_name));
				} else if (cur_prop_kind == 2) {
					if (parse_int_trimmed(text_start, lt, &cur.explorer_image_index) == 0) {
						cur.has_explorer_image_index = 1;
					}
				} else if (cur_prop_kind == 3) {
					if (parse_int_trimmed(text_start, lt, &cur.explorer_order) == 0) {
						cur.has_explorer_order = 1;
					}
				} else if (cur_prop_kind == 4) {
					(void)copy_trimmed(text_start, lt, cur.class_category, sizeof(cur.class_category));
				} else if (cur_prop_kind == 5) {
					(void)copy_trimmed(text_start, lt, cur.preferred_parent, sizeof(cur.preferred_parent));
				} else if (cur_prop_kind == 6) {
					cur.browsable = parse_bool_trimmed(text_start, lt);
				} else if (cur_prop_kind == 7) {
					cur.insertable = parse_bool_trimmed(text_start, lt);
				} else if (cur_prop_kind == 8) {
					cur.deprecated = parse_bool_trimmed(text_start, lt);
				} else if (cur_prop_kind == 9) {
					(void)copy_trimmed(text_start, lt, cur.preferred_parents, sizeof(cur.preferred_parents));
				}
				cur_prop_kind = 0;
				text_start = NULL;
			}
		} else {
			if (tag_matches(ns, nlen, "Item")) {
				if (!self_close) {
					item_depth++;
					if (class_item_depth == 0 && xml_attr_equals(ne, gt, "class", "ReflectionMetadataClass")) {
						class_item_depth = item_depth;
						memset(&cur, 0, sizeof(cur));
						cur.browsable = -1;
						cur.insertable = -1;
						cur.deprecated = -1;
						cur_name[0] = '\0';
					}
				}
			} else if (class_item_depth > 0 && item_depth == class_item_depth && tag_matches(ns, nlen, "Properties")) {
				if (!self_close) in_class_props = 1;
			} else if (in_class_props && !self_close) {
				char pname[64] = "";
				if (xml_attr_extract(ne, gt, "name", pname, sizeof(pname))) {
					if (strcmp(pname, "Name") == 0) {
						cur_prop_kind = 1;
						text_start = gt + 1;
					} else if (strcmp(pname, "ExplorerImageIndex") == 0) {
						cur_prop_kind = 2;
						text_start = gt + 1;
					} else if (strcmp(pname, "ExplorerOrder") == 0) {
						cur_prop_kind = 3;
						text_start = gt + 1;
					} else if (strcmp(pname, "ClassCategory") == 0) {
						cur_prop_kind = 4;
						text_start = gt + 1;
					} else if (strcmp(pname, "PreferredParent") == 0) {
						cur_prop_kind = 5;
						text_start = gt + 1;
					} else if (strcmp(pname, "Browsable") == 0) {
						cur_prop_kind = 6;
						text_start = gt + 1;
					} else if (strcmp(pname, "Insertable") == 0) {
						cur_prop_kind = 7;
						text_start = gt + 1;
					} else if (strcmp(pname, "Deprecated") == 0) {
						cur_prop_kind = 8;
						text_start = gt + 1;
					} else if (strcmp(pname, "PreferredParents") == 0) {
						cur_prop_kind = 9;
						text_start = gt + 1;
					}
				}
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


int hw_studio_reflection_find_enum_xml(const char *path, const char *enum_name, hw_studio_reflection_enum_info *out,
                                       char *err, size_t err_cap) {
	if (!path || !path[0] || !enum_name || !enum_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ReflectionMetadata enum lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int item_depth = 0;
	int enum_depth = 0;      // >0 when inside a ReflectionMetadataEnum <Item>
	int enum_matched = 0;    // 1 when current enum's Name == enum_name
	int in_enum_props = 0;   // 1 when inside enum's direct <Properties>
	int in_item_props = 0;   // 1 when inside direct ReflectionMetadataEnumItem's <Properties>
	int enum_item_depth = 0; // depth of current ReflectionMetadataEnumItem
	int reading_name = 0;    // 1=enum Name, 2=enum item Name
	const char *text_start = NULL;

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Item")) {
				if (enum_item_depth > 0 && item_depth == enum_item_depth) {
					enum_item_depth = 0;
					in_item_props = 0;
				}
				if (enum_depth > 0 && item_depth == enum_depth) {
					if (enum_matched) break;
					enum_depth = 0;
					enum_matched = 0;
					in_enum_props = 0;
				}
				if (item_depth > 0) item_depth--;
			} else if (tag_matches(ns, nlen, "Properties")) {
				in_enum_props = 0;
				in_item_props = 0;
				reading_name = 0;
			} else if (reading_name != 0 && text_start) {
				char name_buf[128] = "";
				if (copy_trimmed(text_start, lt, name_buf, sizeof(name_buf)) == 0) {
					if (reading_name == 1) {
						if (strcmp(name_buf, enum_name) == 0) {
							enum_matched = 1;
							out->found = 1;
						}
					} else if (reading_name == 2 && enum_matched) {
						size_t n = strlen(name_buf);
						if (out->item_count == 1) {
							size_t c = n < sizeof(out->first_item) - 1 ? n : sizeof(out->first_item) - 1;
							memcpy(out->first_item, name_buf, c);
							out->first_item[c] = '\0';
						}
						size_t c = n < sizeof(out->last_item) - 1 ? n : sizeof(out->last_item) - 1;
						memcpy(out->last_item, name_buf, c);
						out->last_item[c] = '\0';
					}
				}
				reading_name = 0;
				text_start = NULL;
			}
		} else {
			if (tag_matches(ns, nlen, "Item")) {
				if (!self_close) {
					item_depth++;
					if (enum_depth == 0 && xml_attr_equals(ne, gt, "class", "ReflectionMetadataEnum")) {
						enum_depth = item_depth;
						enum_matched = 0;
					} else if (enum_matched && item_depth == enum_depth + 1 &&
					           xml_attr_equals(ne, gt, "class", "ReflectionMetadataEnumItem")) {
						enum_item_depth = item_depth;
						out->item_count++;
					}
				}
			} else if (tag_matches(ns, nlen, "Properties") && !self_close) {
				if (enum_depth > 0 && item_depth == enum_depth) {
					in_enum_props = 1;
				} else if (enum_matched && enum_item_depth > 0 && item_depth == enum_item_depth) {
					in_item_props = 1;
				}
			} else if ((in_enum_props || in_item_props) && !self_close &&
			           xml_attr_equals(ne, gt, "name", "Name")) {
				reading_name = in_enum_props ? 1 : 2;
				text_start = gt + 1;
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


int hw_studio_reflection_find_member_xml(const char *path, const char *class_name, const char *member_name,
                                         hw_studio_reflection_member_info *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !class_name || !class_name[0] || !member_name || !member_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ReflectionMetadata member lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	out->deprecated = -1;
	out->browsable = -1;

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int item_depth = 0;
	int class_depth = 0;
	int class_matched = 0;
	int in_class_props = 0;
	int member_depth = 0;
	int in_member_props = 0;
	int prop_kind = 0; // 1=class Name, 2=member Name, 3=PropertyOrder, 4=Deprecated, 5=Browsable,
	                   // 6=SliderScaling, 7=Constraint, 8=FFlag
	const char *text_start = NULL;

	hw_studio_reflection_member_info cur;
	char cur_mname[128] = "";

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Item")) {
				if (member_depth > 0 && item_depth == member_depth) {
					member_depth = 0;
					in_member_props = 0;
					prop_kind = 0;
				}
				if (class_depth > 0 && item_depth == class_depth) {
					if (class_matched) break;
					class_depth = 0;
					class_matched = 0;
					in_class_props = 0;
					prop_kind = 0;
				}
				if (item_depth > 0) item_depth--;
			} else if (tag_matches(ns, nlen, "Properties")) {
				if (in_member_props && class_matched && strcmp(cur_mname, member_name) == 0) {
					*out = cur;
					out->found = 1;
					break;
				}
				in_class_props = 0;
				in_member_props = 0;
				prop_kind = 0;
			} else if (prop_kind != 0 && text_start) {
				if (prop_kind == 1) {
					char cname[128] = "";
					if (copy_trimmed(text_start, lt, cname, sizeof(cname)) == 0 && strcmp(cname, class_name) == 0) {
						class_matched = 1;
					}
				} else if (prop_kind == 2) {
					(void)copy_trimmed(text_start, lt, cur_mname, sizeof(cur_mname));
				} else if (prop_kind == 3) {
					if (parse_int_trimmed(text_start, lt, &cur.property_order) == 0) {
						cur.has_property_order = 1;
					}
				} else if (prop_kind == 4) {
					cur.deprecated = parse_bool_trimmed(text_start, lt);
				} else if (prop_kind == 5) {
					cur.browsable = parse_bool_trimmed(text_start, lt);
				} else if (prop_kind == 6) {
					(void)copy_trimmed(text_start, lt, cur.slider_scaling, sizeof(cur.slider_scaling));
				} else if (prop_kind == 7) {
					(void)copy_trimmed(text_start, lt, cur.constraint, sizeof(cur.constraint));
				} else if (prop_kind == 8) {
					(void)copy_trimmed(text_start, lt, cur.fflag, sizeof(cur.fflag));
				}
				prop_kind = 0;
				text_start = NULL;
			}
		} else {
			if (tag_matches(ns, nlen, "Item")) {
				if (!self_close) {
					item_depth++;
					if (class_depth == 0 && xml_attr_equals(ne, gt, "class", "ReflectionMetadataClass")) {
						class_depth = item_depth;
						class_matched = 0;
					} else if (class_matched && member_depth == 0 &&
					           xml_attr_equals(ne, gt, "class", "ReflectionMetadataMember")) {
						member_depth = item_depth;
						memset(&cur, 0, sizeof(cur));
						cur.deprecated = -1;
						cur.browsable = -1;
						cur_mname[0] = '\0';
					}
				}
			} else if (tag_matches(ns, nlen, "Properties") && !self_close) {
				if (class_depth > 0 && item_depth == class_depth) {
					in_class_props = 1;
				} else if (member_depth > 0 && item_depth == member_depth) {
					in_member_props = 1;
				}
			} else if (in_class_props && !self_close && xml_attr_equals(ne, gt, "name", "Name")) {
				prop_kind = 1;
				text_start = gt + 1;
			} else if (in_member_props && !self_close) {
				char pname[64] = "";
				if (xml_attr_extract(ne, gt, "name", pname, sizeof(pname))) {
					if (strcmp(pname, "Name") == 0) {
						prop_kind = 2;
						text_start = gt + 1;
					} else if (strcmp(pname, "PropertyOrder") == 0) {
						prop_kind = 3;
						text_start = gt + 1;
					} else if (strcmp(pname, "Deprecated") == 0) {
						prop_kind = 4;
						text_start = gt + 1;
					} else if (strcmp(pname, "Browsable") == 0) {
						prop_kind = 5;
						text_start = gt + 1;
					} else if (strcmp(pname, "SliderScaling") == 0) {
						prop_kind = 6;
						text_start = gt + 1;
					} else if (strcmp(pname, "Constraint") == 0) {
						prop_kind = 7;
						text_start = gt + 1;
					} else if (strcmp(pname, "FFlag") == 0) {
						prop_kind = 8;
						text_start = gt + 1;
					}
				}
			}
		}
		p = gt + 1;
	}

	free(buf);
	return 0;
}


int hw_studio_app_settings_inspect_xml(const char *path, hw_studio_app_settings *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to AppSettings XML inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 1 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int in_settings = 0;
	int active_field = 0; // 1 = ContentFolder, 2 = BaseUrl
	const char *text_start = NULL;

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
		int self_close = (!is_close && gt > ne && gt[-1] == '/');

		if (is_close) {
			if (tag_matches(ns, nlen, "Settings")) {
				in_settings = 0;
				active_field = 0;
			} else if (active_field == 1 && tag_matches(ns, nlen, "ContentFolder")) {
				if (text_start && copy_trimmed(text_start, lt, out->content_folder, sizeof(out->content_folder)) != 0) {
					free(buf);
					set_err(err, err_cap, "AppSettings ContentFolder empty or exceeds buffer");
					return -1;
				}
				active_field = 0;
				text_start = NULL;
			} else if (active_field == 2 && tag_matches(ns, nlen, "BaseUrl")) {
				if (text_start && copy_trimmed(text_start, lt, out->base_url, sizeof(out->base_url)) != 0) {
					free(buf);
					set_err(err, err_cap, "AppSettings BaseUrl empty or exceeds buffer");
					return -1;
				}
				active_field = 0;
				text_start = NULL;
			}
		} else {
			if (tag_matches(ns, nlen, "Settings")) {
				if (!self_close) in_settings = 1;
			} else if (in_settings && !self_close && tag_matches(ns, nlen, "ContentFolder")) {
				active_field = 1;
				text_start = gt + 1;
			} else if (in_settings && !self_close && tag_matches(ns, nlen, "BaseUrl")) {
				active_field = 2;
				text_start = gt + 1;
			}
		}
		p = gt + 1;
	}

	free(buf);
	if (!out->content_folder[0] || !out->base_url[0]) {
		set_err(err, err_cap, "AppSettings.xml missing ContentFolder or BaseUrl");
		return -1;
	}
	return 0;
}

static int luau_ident_char(char ch) {
	return isalnum((unsigned char)ch) || ch == '_';
}

static int luau_parse_component_types(const char *path, const char *find_extern, hw_studio_component_types_stats *stats,
                                      hw_studio_component_extern_info *ext_info, char *err, size_t err_cap) {
	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int in_block_comment = 0;
	int in_extern = 0;
	int cur_match = 0;
	size_t cur_methods = 0;
	size_t cur_signals = 0;

	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *line_end = nl ? nl : end;
		const char *le = line_end;
		if (le > p && le[-1] == '\r') le--;

		const char *s = p;
		if (in_block_comment) {
			const char *close = NULL;
			for (const char *q = s; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) {
				p = nl ? (nl + 1) : end;
				continue;
			}
			in_block_comment = 0;
			s = close;
		}

		// Strip leading spaces/tabs for top-level checks, but keep indentation check for members.
		const char *ws = s;
		while (ws < le && (*ws == ' ' || *ws == '\t')) ws++;
		int indented = (ws > s);

		if (le - ws >= 4 && memcmp(ws, "--[[", 4) == 0) {
			const char *close = NULL;
			for (const char *q = ws + 4; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) in_block_comment = 1;
			p = nl ? (nl + 1) : end;
			continue;
		}
		if (le - ws >= 2 && ws[0] == '-' && ws[1] == '-') {
			p = nl ? (nl + 1) : end;
			continue;
		}

		if (!indented) {
			if (le - ws >= 12 && memcmp(ws, "export type ", 12) == 0) {
				if (stats) stats->export_types++;
			} else if (le - ws >= 20 && memcmp(ws, "declare extern type ", 20) == 0) {
				if (stats) stats->extern_types++;
				const char *ns = ws + 20;
				const char *ne = ns;
				while (ne < le && luau_ident_char(*ne)) ne++;
				in_extern = 1;
				cur_methods = 0;
				cur_signals = 0;
				cur_match = (find_extern != NULL && (size_t)(ne - ns) == strlen(find_extern) &&
				             memcmp(ns, find_extern, (size_t)(ne - ns)) == 0);
			} else if (in_extern && le - ws >= 3 && memcmp(ws, "end", 3) == 0 &&
			           (ws + 3 == le || isspace((unsigned char)ws[3]))) {
				if (cur_match && ext_info) {
					ext_info->found = 1;
					ext_info->methods = cur_methods;
					ext_info->signals = cur_signals;
				}
				in_extern = 0;
				cur_match = 0;
			}
		} else if (in_extern) {
			if (le - ws >= 9 && memcmp(ws, "function ", 9) == 0) {
				const char *fn = ws + 9;
				const char *fe = fn;
				while (fe < le && luau_ident_char(*fe)) fe++;
				if (fe > fn && fe < le && *fe == '(') {
					if (stats) stats->methods++;
					cur_methods++;
				}
			} else {
				const char *id = ws;
				while (id < le && luau_ident_char(*id)) id++;
				if (id > ws && id < le && *id == ':') {
					const char *ty = id + 1;
					while (ty < le && (*ty == ' ' || *ty == '\t')) ty++;
					if (le - ty >= 22 && memcmp(ty, "ComponentScriptSignal<", 22) == 0) {
						if (stats) stats->signals++;
						cur_signals++;
					}
				}
			}
		}

		p = nl ? (nl + 1) : end;
	}

	free(buf);
	return 0;
}


int hw_studio_component_types_inspect_luau(const char *path, hw_studio_component_types_stats *out, char *err,
                                           size_t err_cap) {
	if (!path || !path[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ComponentTypes Luau inspector");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	return luau_parse_component_types(path, NULL, out, NULL, err, err_cap);
}

int hw_studio_component_types_find_extern_luau(const char *path, const char *type_name,
                                               hw_studio_component_extern_info *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !type_name || !type_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ComponentTypes extern lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));
	return luau_parse_component_types(path, type_name, NULL, out, err, err_cap);
}

int hw_studio_component_types_find_export_luau(const char *path, const char *type_name,
                                               hw_studio_component_export_info *out, char *err, size_t err_cap) {
	if (!path || !path[0] || !type_name || !type_name[0] || !out) {
		set_err(err, err_cap, "invalid arguments to ComponentTypes export lookup");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int in_block_comment = 0;
	int in_export = 0;
	int cur_match = 0;
	size_t cur_fields = 0;
	size_t cur_optional = 0;
	size_t tlen = strlen(type_name);

	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *line_end = nl ? nl : end;
		const char *le = line_end;
		if (le > p && le[-1] == '\r') le--;

		const char *s = p;
		if (in_block_comment) {
			const char *close = NULL;
			for (const char *q = s; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) {
				p = nl ? (nl + 1) : end;
				continue;
			}
			in_block_comment = 0;
			s = close;
		}

		const char *ws = s;
		while (ws < le && (*ws == ' ' || *ws == '\t')) ws++;
		int indented = (ws > s);

		if (le - ws >= 4 && memcmp(ws, "--[[", 4) == 0) {
			const char *close = NULL;
			for (const char *q = ws + 4; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) in_block_comment = 1;
			p = nl ? (nl + 1) : end;
			continue;
		}
		if (le - ws >= 2 && ws[0] == '-' && ws[1] == '-') {
			p = nl ? (nl + 1) : end;
			continue;
		}

		if (!indented) {
			if (le - ws >= 12 && memcmp(ws, "export type ", 12) == 0) {
				const char *ns = ws + 12;
				const char *ne = ns;
				while (ne < le && luau_ident_char(*ne)) ne++;
				int has_open = (memchr(ne, '{', (size_t)(le - ne)) != NULL);
				int has_close = (memchr(ne, '}', (size_t)(le - ne)) != NULL);
				if (has_open && !has_close) {
					in_export = 1;
					cur_fields = 0;
					cur_optional = 0;
					cur_match = ((size_t)(ne - ns) == tlen && memcmp(ns, type_name, tlen) == 0);
				}
			} else if (in_export && ws < le && *ws == '}') {
				if (cur_match) {
					out->found = 1;
					out->fields = cur_fields;
					out->optional_fields = cur_optional;
					break;
				}
				in_export = 0;
				cur_match = 0;
			}
		} else if (in_export && cur_match) {
			const char *colon = memchr(ws, ':', (size_t)(le - ws));
			if (colon && colon > ws) {
				cur_fields++;
				const char *te = le;
				while (te > colon + 1 && (te[-1] == ' ' || te[-1] == '\t' || te[-1] == ',')) te--;
				if (te > colon + 1 && te[-1] == '?') cur_optional++;
			}
		}

		p = nl ? (nl + 1) : end;
	}

	free(buf);
	return 0;
}

int hw_studio_component_types_find_method_luau(const char *path, const char *extern_type, const char *method_name,
                                               char *out_sig, size_t sig_cap, int *out_found, char *err,
                                               size_t err_cap) {
	if (out_found) *out_found = 0;
	if (out_sig && sig_cap > 0) out_sig[0] = '\0';
	if (!path || !path[0] || !extern_type || !extern_type[0] || !method_name || !method_name[0]) {
		set_err(err, err_cap, "invalid arguments to ComponentTypes method lookup");
		return -1;
	}

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int in_block_comment = 0;
	int in_target_extern = 0;
	size_t elen = strlen(extern_type);
	size_t mlen = strlen(method_name);

	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *line_end = nl ? nl : end;
		const char *le = line_end;
		if (le > p && le[-1] == '\r') le--;

		const char *s = p;
		if (in_block_comment) {
			const char *close = NULL;
			for (const char *q = s; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) {
				p = nl ? (nl + 1) : end;
				continue;
			}
			in_block_comment = 0;
			s = close;
		}

		const char *ws = s;
		while (ws < le && (*ws == ' ' || *ws == '\t')) ws++;
		int indented = (ws > s);

		if (le - ws >= 4 && memcmp(ws, "--[[", 4) == 0) {
			const char *close = NULL;
			for (const char *q = ws + 4; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) in_block_comment = 1;
			p = nl ? (nl + 1) : end;
			continue;
		}
		if (le - ws >= 2 && ws[0] == '-' && ws[1] == '-') {
			p = nl ? (nl + 1) : end;
			continue;
		}

		if (!indented) {
			if (le - ws >= 20 && memcmp(ws, "declare extern type ", 20) == 0) {
				const char *ns = ws + 20;
				const char *ne = ns;
				while (ne < le && luau_ident_char(*ne)) ne++;
				in_target_extern = ((size_t)(ne - ns) == elen && memcmp(ns, extern_type, elen) == 0);
			} else if (in_target_extern && le - ws >= 3 && memcmp(ws, "end", 3) == 0 &&
			           (ws + 3 == le || isspace((unsigned char)ws[3]))) {
				break;
			}
		} else if (in_target_extern && le - ws >= 9 && memcmp(ws, "function ", 9) == 0) {
			const char *fn = ws + 9;
			const char *fe = fn;
			while (fe < le && luau_ident_char(*fe)) fe++;
			if ((size_t)(fe - fn) == mlen && memcmp(fn, method_name, mlen) == 0 && fe < le && *fe == '(') {
				if (out_found) *out_found = 1;
				if (out_sig && sig_cap > 0) {
					(void)copy_trimmed(fe, le, out_sig, sig_cap);
				}
				break;
			}
		}

		p = nl ? (nl + 1) : end;
	}

	free(buf);
	return 0;
}

int hw_studio_component_types_find_signal_luau(const char *path, const char *extern_type, const char *signal_name,
                                               char *out_type, size_t type_cap, int *out_found, char *err,
                                               size_t err_cap) {
	if (out_found) *out_found = 0;
	if (out_type && type_cap > 0) out_type[0] = '\0';
	if (!path || !path[0] || !extern_type || !extern_type[0] || !signal_name || !signal_name[0]) {
		set_err(err, err_cap, "invalid arguments to ComponentTypes signal lookup");
		return -1;
	}

	size_t got = 0;
	char *buf = read_file_all(path, 16 * 1024 * 1024, &got, err, err_cap);
	if (!buf) return -1;

	const char *p = buf;
	const char *end = buf + got;
	int in_block_comment = 0;
	int in_target_extern = 0;
	size_t elen = strlen(extern_type);
	size_t slen = strlen(signal_name);

	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *line_end = nl ? nl : end;
		const char *le = line_end;
		if (le > p && le[-1] == '\r') le--;

		const char *s = p;
		if (in_block_comment) {
			const char *close = NULL;
			for (const char *q = s; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) {
				p = nl ? (nl + 1) : end;
				continue;
			}
			in_block_comment = 0;
			s = close;
		}

		const char *ws = s;
		while (ws < le && (*ws == ' ' || *ws == '\t')) ws++;
		int indented = (ws > s);

		if (le - ws >= 4 && memcmp(ws, "--[[", 4) == 0) {
			const char *close = NULL;
			for (const char *q = ws + 4; q + 1 < le; q++) {
				if (q[0] == ']' && q[1] == ']') {
					close = q + 2;
					break;
				}
			}
			if (!close) in_block_comment = 1;
			p = nl ? (nl + 1) : end;
			continue;
		}
		if (le - ws >= 2 && ws[0] == '-' && ws[1] == '-') {
			p = nl ? (nl + 1) : end;
			continue;
		}

		if (!indented) {
			if (le - ws >= 20 && memcmp(ws, "declare extern type ", 20) == 0) {
				const char *ns = ws + 20;
				const char *ne = ns;
				while (ne < le && luau_ident_char(*ne)) ne++;
				in_target_extern = ((size_t)(ne - ns) == elen && memcmp(ns, extern_type, elen) == 0);
			} else if (in_target_extern && le - ws >= 3 && memcmp(ws, "end", 3) == 0 &&
			           (ws + 3 == le || isspace((unsigned char)ws[3]))) {
				break;
			}
		} else if (in_target_extern) {
			const char *id = ws;
			while (id < le && luau_ident_char(*id)) id++;
			if ((size_t)(id - ws) == slen && memcmp(ws, signal_name, slen) == 0 && id < le && *id == ':') {
				const char *ty = id + 1;
				while (ty < le && (*ty == ' ' || *ty == '\t')) ty++;
				if (le - ty >= 22 && memcmp(ty, "ComponentScriptSignal<", 22) == 0) {
					if (out_found) *out_found = 1;
					if (out_type && type_cap > 0) {
						(void)copy_trimmed(ty, le, out_type, type_cap);
					}
					break;
				}
			}
		}

		p = nl ? (nl + 1) : end;
	}

	free(buf);
	return 0;
}
