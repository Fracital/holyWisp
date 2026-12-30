/*
 * rbxm_insert.c: Real RBXM (binary) and RBXMX (XML) model inserter for
 * studio_decomp.wasm. Pure freestanding C11, zero external dependencies.
 *
 * Exports:
 *   uint32_t rbx_studio_wasm_insert_rbxm(const uint8_t *data, uint32_t len,
 *                                        float drop_x, float drop_y, float drop_z);
 */
#include "serializer/serializer_types.h"

#include <stddef.h>
#include <stdint.h>

/* ---- External bridge hooks from wasm_host_api.c / wasm_ui_driver.c ---- */
extern void rbx_wasm_host_set_last_error(const char *msg);
extern uint32_t rbx_studio_wasm_init(void);
extern uint32_t rbx_wasm_host_is_initialized(void);

extern void rbx_ui_driver_push_undo(void);
extern uint32_t rbx_ui_driver_add_node(uint32_t parent_id, const char *name, const char *class_name, float x, float y,
                                       float z, float sx, float sy, float sz, uint8_t r, uint8_t g, uint8_t b,
                                       float transparency, uint8_t anchored, uint8_t can_collide);
extern void rbx_ui_driver_set_part_props(uint32_t id, float rx, float ry, float rz, const char *material);
extern void rbx_ui_driver_select(uint32_t id);
extern void rbx_ui_driver_log(const char *msg);
extern void rbx_ui_driver_set_dirty(void);
extern uint32_t rbx_ui_driver_part_capacity_left(void);
extern void rbx_ui_driver_clear_scene(void);
extern uint32_t rbx_ui_driver_service_id(const char *class_name);
void rbx_rbxm_reset_skybox(void);
const char *rbx_studio_wasm_get_last_skybox_json(void);

/* Freestanding libc provided by wasm_host_api.c */
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern size_t strlen(const char *s);
extern int strcmp(const char *a, const char *b);
extern int snprintf(char *buf, size_t cap, const char *fmt, ...);

/* Real Zstd decompressor exported from zstd_decompress_wasm.zig */
extern size_t rbx_zstd_decompress(void *ctx, const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len);

/* ---- Limits ---- */
#define INS_MAX_NODES     16384u
#define INS_REF_HASH_SIZE 32768u /* power of 2, 2x INS_MAX_NODES */
#define INS_REF_HASH_MASK (INS_REF_HASH_SIZE - 1u)
#define INS_MAX_CLASSES   1024u
#define INS_NAME_LEN      128u
#define INS_CLASS_LEN     64u
#define INS_XML_DEPTH     64u
#define INS_SKIP_ID       0xFFFFFFFFu
#define ID_WORKSPACE      1u
#define ID_CAMERA         2u
#define ID_TERRAIN        3u

typedef struct InsNode {
	int32_t ref;
	int32_t parent_ref;
	uint32_t inserted_id;
	char name[INS_NAME_LEN];
	char class_name[INS_CLASS_LEN];
	const char *material;
	float x, y, z;
	float sx, sy, sz;
	float rx, ry, rz;
	uint8_t r, g, b;
	float transparency;
	uint8_t anchored;
	uint8_t can_collide;
	uint8_t has_pos;
	uint8_t has_rot;
	uint8_t has_size;
	uint8_t has_color;
} InsNode;

typedef struct InsClassEntry {
	uint32_t class_index;
	uint32_t node_start;
	uint32_t node_count;
	uint32_t raw_count;
} InsClassEntry;

/* Worst-case JSON escaping (\u00xx = 6x) for 8 x 255-byte URLs plus syntax is ~12.4 KiB. */
#define INS_SKY_URL_LEN  256u
#define INS_SKY_JSON_CAP 16384u

typedef struct InsSkyInfo {
	uint8_t present;
	char bk[INS_SKY_URL_LEN];
	char dn[INS_SKY_URL_LEN];
	char ft[INS_SKY_URL_LEN];
	char lf[INS_SKY_URL_LEN];
	char rt[INS_SKY_URL_LEN];
	char up[INS_SKY_URL_LEN];
	char sun[INS_SKY_URL_LEN];
	char moon[INS_SKY_URL_LEN];
	uint8_t celestial_shown;
	int32_t star_count;
} InsSkyInfo;

typedef struct InsCtx {
	InsNode nodes[INS_MAX_NODES];
	uint32_t node_count;
	uint32_t ref_hash[INS_REF_HASH_SIZE]; /* 0 = empty, else node_idx + 1 */
	InsClassEntry classes[INS_MAX_CLASSES];
	uint32_t class_count;
	uint8_t truncated;
	InsSkyInfo sky;
} InsCtx;

/* Static scratch context to avoid blowing the WASM stack. */
static InsCtx g_ins;
static char g_last_skybox_json[INS_SKY_JSON_CAP];

void rbx_rbxm_reset_skybox(void) {
	g_last_skybox_json[0] = '\0';
}

const char *rbx_studio_wasm_get_last_skybox_json(void) {
	return g_last_skybox_json;
}

static void ins_sky_init_defaults(InsSkyInfo *sky) {
	memset(sky, 0, sizeof(*sky));
	sky->celestial_shown = 1u;
	sky->star_count = 3000;
}

static uint8_t ins_jb_putc(char *buf, size_t cap, size_t *pos, char c) {
	if (*pos + 1u < cap) {
		buf[*pos] = c;
		(*pos)++;
		return 1u;
	}
	return 0u;
}

static uint8_t ins_jb_raw(char *buf, size_t cap, size_t *pos, const char *s) {
	while (*s != '\0') {
		if (!ins_jb_putc(buf, cap, pos, *s++)) return 0u;
	}
	return 1u;
}

static uint8_t ins_jb_str(char *buf, size_t cap, size_t *pos, const char *s) {
	static const char k_hex[] = "0123456789abcdef";
	if (!ins_jb_putc(buf, cap, pos, '"')) return 0u;
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p != '\0'; ++p) {
		unsigned char c = *p;
		if (c == '"') {
			if (!ins_jb_raw(buf, cap, pos, "\\\"")) return 0u;
		} else if (c == '\\') {
			if (!ins_jb_raw(buf, cap, pos, "\\\\")) return 0u;
		} else if (c == '\b') {
			if (!ins_jb_raw(buf, cap, pos, "\\b")) return 0u;
		} else if (c == '\f') {
			if (!ins_jb_raw(buf, cap, pos, "\\f")) return 0u;
		} else if (c == '\n') {
			if (!ins_jb_raw(buf, cap, pos, "\\n")) return 0u;
		} else if (c == '\r') {
			if (!ins_jb_raw(buf, cap, pos, "\\r")) return 0u;
		} else if (c == '\t') {
			if (!ins_jb_raw(buf, cap, pos, "\\t")) return 0u;
		} else if (c < 0x20u) {
			if (!ins_jb_raw(buf, cap, pos, "\\u00") || !ins_jb_putc(buf, cap, pos, k_hex[(c >> 4) & 0x0Fu]) ||
			    !ins_jb_putc(buf, cap, pos, k_hex[c & 0x0Fu])) {
				return 0u;
			}
		} else if (!ins_jb_putc(buf, cap, pos, (char)c)) {
			return 0u;
		}
	}
	return ins_jb_putc(buf, cap, pos, '"');
}

static uint8_t ins_jb_i32(char *buf, size_t cap, size_t *pos, int32_t v) {
	char tmp[16];
	snprintf(tmp, sizeof(tmp), "%d", (int)v);
	return ins_jb_raw(buf, cap, pos, tmp);
}

static void ins_build_skybox_json(const InsSkyInfo *sky) {
	if (!sky || !sky->present) {
		g_last_skybox_json[0] = '\0';
		return;
	}
	size_t pos = 0u;
	uint8_t ok = ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, "{\"bk\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->bk) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"dn\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->dn) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"ft\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->ft) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"lf\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->lf) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"rt\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->rt) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"up\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->up) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"sun\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->sun) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"moon\":") &&
	             ins_jb_str(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->moon) &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"celestial\":") &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->celestial_shown ? "true" : "false") &&
	             ins_jb_raw(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, ",\"stars\":") &&
	             ins_jb_i32(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, sky->star_count) &&
	             ins_jb_putc(g_last_skybox_json, INS_SKY_JSON_CAP, &pos, '}');
	if (!ok) {
		g_last_skybox_json[0] = '\0';
		return;
	}
	g_last_skybox_json[pos] = '\0';
}

static uint32_t root_service_parent_for_class(const char *cls) {
	if (!cls) return ID_WORKSPACE;
	if (strcmp(cls, "Sky") == 0 || strcmp(cls, "Atmosphere") == 0 || strcmp(cls, "Clouds") == 0 ||
	    strcmp(cls, "BloomEffect") == 0 || strcmp(cls, "BlurEffect") == 0 ||
	    strcmp(cls, "ColorCorrectionEffect") == 0 || strcmp(cls, "SunRaysEffect") == 0 ||
	    strcmp(cls, "DepthOfFieldEffect") == 0) {
		uint32_t id = rbx_ui_driver_service_id("Lighting");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "ScreenGui") == 0 || strcmp(cls, "BillboardGui") == 0 || strcmp(cls, "SurfaceGui") == 0) {
		uint32_t id = rbx_ui_driver_service_id("StarterGui");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "Tool") == 0 || strcmp(cls, "HopperBin") == 0) {
		uint32_t id = rbx_ui_driver_service_id("StarterPack");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "Team") == 0) {
		uint32_t id = rbx_ui_driver_service_id("Teams");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "SoundGroup") == 0) {
		uint32_t id = rbx_ui_driver_service_id("SoundService");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "MaterialVariant") == 0) {
		uint32_t id = rbx_ui_driver_service_id("MaterialService");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "TextChannel") == 0 || strcmp(cls, "TextChatCommand") == 0) {
		uint32_t id = rbx_ui_driver_service_id("TextChatService");
		return id ? id : ID_WORKSPACE;
	}
	if (strcmp(cls, "StarterPlayerScripts") == 0 || strcmp(cls, "StarterCharacterScripts") == 0) {
		uint32_t id = rbx_ui_driver_service_id("StarterPlayer");
		return id ? id : ID_WORKSPACE;
	}
	return ID_WORKSPACE;
}

/* ---- Standard Roblox BrickColor RGB table (matching src/apps/rcc_rooms.c) ---- */
static void brickcolor_to_rgb(int32_t id, uint8_t *r, uint8_t *g, uint8_t *b) {
	static const struct {
		int16_t id;
		uint8_t r, g, b;
	} k_palette[] = {
	    {1, 242, 243, 243},    {2, 161, 165, 162},    {3, 249, 233, 153},    {5, 215, 197, 154},
	    {6, 194, 218, 184},    {9, 232, 186, 200},    {11, 128, 187, 219},   {12, 203, 132, 66},
	    {18, 204, 142, 105},   {21, 196, 40, 28},     {22, 196, 112, 160},   {23, 13, 105, 172},
	    {24, 245, 205, 48},    {25, 98, 71, 50},      {26, 27, 42, 53},      {27, 109, 110, 108},
	    {28, 40, 127, 71},     {29, 161, 196, 140},   {36, 243, 207, 155},   {37, 75, 151, 75},
	    {38, 160, 95, 53},     {39, 193, 202, 222},   {40, 236, 236, 236},   {41, 205, 84, 75},
	    {42, 193, 223, 240},   {43, 123, 182, 232},   {44, 247, 241, 141},   {45, 180, 210, 228},
	    {47, 217, 133, 108},   {48, 132, 182, 141},   {49, 248, 241, 132},   {50, 236, 232, 222},
	    {100, 238, 196, 182},  {101, 218, 134, 122},  {102, 110, 153, 202},  {103, 199, 193, 183},
	    {104, 107, 50, 124},   {105, 226, 155, 64},   {106, 218, 133, 65},   {107, 0, 143, 156},
	    {108, 104, 92, 67},    {110, 67, 84, 147},    {111, 191, 183, 177},  {112, 104, 116, 172},
	    {113, 229, 173, 200},  {115, 199, 210, 60},   {116, 85, 165, 175},   {118, 183, 215, 213},
	    {119, 164, 189, 71},   {120, 217, 228, 167},  {121, 231, 172, 88},   {123, 211, 111, 76},
	    {124, 146, 57, 120},   {125, 234, 184, 146},  {126, 165, 165, 203},  {127, 220, 188, 129},
	    {128, 174, 122, 89},   {131, 156, 163, 168},  {133, 213, 115, 61},   {134, 216, 221, 86},
	    {135, 116, 134, 157},  {136, 135, 124, 98},   {137, 224, 152, 100},  {138, 149, 138, 115},
	    {140, 32, 58, 86},     {141, 39, 70, 45},     {143, 207, 226, 247},  {145, 121, 136, 161},
	    {146, 149, 142, 163},  {147, 147, 135, 103},  {148, 87, 88, 87},     {149, 22, 29, 50},
	    {150, 171, 173, 172},  {151, 120, 144, 130},  {153, 149, 121, 119},  {154, 123, 46, 47},
	    {157, 255, 246, 123},  {158, 225, 164, 194},  {168, 117, 108, 98},   {176, 151, 105, 91},
	    {178, 180, 132, 85},   {179, 137, 135, 136},  {180, 215, 169, 75},   {190, 249, 214, 46},
	    {191, 232, 171, 45},   {192, 105, 64, 40},    {193, 207, 96, 36},    {194, 163, 162, 165},
	    {195, 70, 103, 164},   {196, 35, 71, 139},    {198, 142, 66, 133},   {199, 99, 95, 98},
	    {200, 130, 138, 93},   {208, 229, 228, 223},  {209, 176, 142, 68},   {210, 112, 149, 120},
	    {211, 121, 181, 181},  {212, 159, 195, 233},  {213, 108, 129, 183},  {216, 144, 76, 42},
	    {217, 124, 92, 70},    {218, 150, 112, 159},  {219, 107, 98, 155},   {220, 167, 169, 206},
	    {221, 205, 98, 152},   {222, 228, 173, 200},  {223, 220, 144, 149},  {224, 240, 213, 160},
	    {225, 235, 184, 127},  {226, 253, 234, 141},  {232, 125, 187, 221},  {268, 52, 43, 117},
	    {301, 80, 109, 84},    {302, 91, 93, 105},    {303, 0, 16, 176},     {304, 44, 101, 29},
	    {305, 82, 124, 174},   {306, 51, 88, 130},    {307, 16, 42, 220},    {308, 61, 21, 133},
	    {309, 52, 142, 64},    {310, 91, 154, 76},    {311, 159, 161, 172},  {312, 89, 34, 89},
	    {313, 31, 128, 29},    {314, 159, 173, 192},  {315, 9, 137, 207},    {316, 123, 0, 123},
	    {317, 124, 156, 107},  {318, 138, 171, 133},  {319, 185, 196, 177},  {320, 202, 203, 209},
	    {321, 167, 94, 155},   {322, 123, 47, 123},   {323, 148, 190, 129},  {324, 168, 189, 153},
	    {325, 223, 223, 222},  {327, 121, 181, 181},  {328, 201, 201, 201},  {329, 4, 175, 236},
	    {330, 248, 217, 109},  {331, 255, 148, 148},  {332, 117, 0, 0},      {333, 105, 102, 92},
	    {334, 86, 66, 54},     {335, 108, 88, 75},    {336, 199, 172, 120},  {337, 215, 169, 75},
	    {338, 175, 148, 131},  {339, 143, 76, 42},    {340, 218, 134, 122},  {341, 170, 85, 0},
	    {342, 170, 0, 170},    {343, 170, 0, 0},      {344, 0, 255, 255},    {345, 0, 170, 0},
	    {346, 0, 0, 170},      {347, 255, 102, 204},  {348, 177, 167, 255},  {349, 180, 128, 255},
	    {350, 98, 37, 209},    {351, 255, 176, 0},    {352, 255, 89, 89},    {353, 177, 229, 166},
	    {354, 143, 76, 42},    {355, 110, 153, 202},  {356, 204, 142, 105},  {357, 199, 212, 228},
	    {358, 180, 210, 228},  {359, 175, 221, 255},  {360, 163, 162, 165},  {361, 86, 36, 36},
	    {362, 118, 104, 70},   {363, 178, 158, 115},  {364, 90, 76, 66},     {365, 124, 92, 70},
	    {1001, 248, 248, 248}, {1002, 205, 205, 205}, {1003, 17, 17, 17},    {1004, 255, 0, 0},
	    {1005, 255, 176, 0},   {1006, 180, 128, 255}, {1007, 163, 75, 75},   {1008, 193, 190, 66},
	    {1009, 255, 255, 0},   {1010, 0, 0, 255},     {1011, 0, 32, 96},     {1012, 33, 84, 185},
	    {1013, 4, 175, 236},   {1014, 170, 85, 0},    {1015, 170, 0, 170},   {1016, 255, 102, 204},
	    {1017, 255, 175, 0},   {1018, 18, 238, 212},  {1019, 0, 255, 255},   {1020, 0, 255, 0},
	    {1021, 58, 125, 21},   {1022, 127, 142, 100}, {1023, 140, 91, 159},  {1024, 175, 221, 255},
	    {1025, 255, 201, 201}, {1026, 177, 167, 255}, {1027, 159, 243, 233}, {1028, 204, 255, 204},
	    {1029, 255, 255, 204}, {1030, 255, 204, 153}, {1031, 98, 37, 209},   {1032, 255, 0, 191},
	};
	const uint32_t count = (uint32_t)(sizeof(k_palette) / sizeof(k_palette[0]));
	uint32_t lo = 0u;
	uint32_t hi = count;
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2u;
		int32_t mid_id = (int32_t)k_palette[mid].id;
		if (mid_id == id) {
			*r = k_palette[mid].r;
			*g = k_palette[mid].g;
			*b = k_palette[mid].b;
			return;
		}
		if (mid_id < id)
			lo = mid + 1u;
		else
			hi = mid;
	}
	*r = 163u;
	*g = 162u;
	*b = 165u;
}

static void ins_copy_n(char *dst, size_t cap, const char *src, size_t len) {
	if (!dst || cap == 0u) return;
	size_t n = (len < cap - 1u) ? len : (cap - 1u);
	if (src && n > 0u) memcpy(dst, src, n);
	dst[n] = '\0';
}

static int ins_ascii_lower(int c) {
	if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
	return c;
}

static int ins_eq_ci_n(const char *a, size_t alen, const char *b) {
	size_t blen = strlen(b);
	if (alen != blen) return 0;
	for (size_t i = 0u; i < alen; ++i) {
		if (ins_ascii_lower((unsigned char)a[i]) != ins_ascii_lower((unsigned char)b[i])) {
			return 0;
		}
	}
	return 1;
}

static int ins_eq_n(const char *a, size_t alen, const char *b) {
	size_t blen = strlen(b);
	if (alen != blen) return 0;
	return (memcmp(a, b, alen) == 0) ? 1 : 0;
}

static uint32_t is_part_class(const char *cls) {
	if (!cls) return 0u;
	return (strcmp(cls, "Part") == 0 || strcmp(cls, "WedgePart") == 0 || strcmp(cls, "CornerWedgePart") == 0 ||
	        strcmp(cls, "TrussPart") == 0 || strcmp(cls, "MeshPart") == 0 || strcmp(cls, "SpawnLocation") == 0 ||
	        strcmp(cls, "Seat") == 0 || strcmp(cls, "VehicleSeat") == 0 || strcmp(cls, "UnionOperation") == 0 ||
	        strcmp(cls, "NegateOperation") == 0 || strcmp(cls, "IntersectOperation") == 0 ||
	        strcmp(cls, "PartOperation") == 0 || strcmp(cls, "BasePart") == 0 || strcmp(cls, "FlagStand") == 0 ||
	        strcmp(cls, "SkateboardPlatform") == 0)
	           ? 1u
	           : 0u;
}

/* ---- Roblox Studio 0.751 Enum.Material numeric ID -> string name ---- */
static const char *material_id_to_name(uint32_t id) {
	switch (id) {
	case 256u:
		return "Plastic";
	case 272u:
		return "SmoothPlastic";
	case 288u:
		return "Neon";
	case 512u:
		return "Wood";
	case 528u:
		return "WoodPlanks";
	case 784u:
		return "Marble";
	case 788u:
		return "Basalt";
	case 800u:
		return "Slate";
	case 804u:
		return "CrackedLava";
	case 816u:
		return "Concrete";
	case 820u:
		return "Limestone";
	case 832u:
		return "Granite";
	case 836u:
		return "Pavement";
	case 848u:
		return "Brick";
	case 864u:
		return "Pebble";
	case 880u:
		return "Cobblestone";
	case 896u:
		return "Rock";
	case 912u:
		return "Sandstone";
	case 1040u:
		return "CorrodedMetal";
	case 1056u:
		return "DiamondPlate";
	case 1072u:
		return "Foil";
	case 1088u:
		return "Metal";
	case 1280u:
		return "Grass";
	case 1284u:
		return "LeafyGrass";
	case 1296u:
		return "Sand";
	case 1312u:
		return "Fabric";
	case 1328u:
		return "Snow";
	case 1344u:
		return "Mud";
	case 1360u:
		return "Ground";
	case 1376u:
		return "Asphalt";
	case 1392u:
		return "Salt";
	case 1536u:
		return "Ice";
	case 1552u:
		return "Glacier";
	case 1568u:
		return "Glass";
	case 1584u:
		return "ForceField";
	case 1792u:
		return "Air";
	case 2048u:
		return "Water";
	case 2304u:
		return "Cardboard";
	case 2305u:
		return "Carpet";
	case 2306u:
		return "CeramicTiles";
	case 2307u:
		return "ClayRoofTiles";
	case 2308u:
		return "RoofShingles";
	case 2309u:
		return "Leather";
	case 2310u:
		return "Plaster";
	case 2311u:
		return "Rubber";
	default:
		return "Plastic";
	}
}

static const char *material_name_canonical(const char *s, size_t len) {
	static const char *const k_mats[] = {
	    "Plastic",     "SmoothPlastic", "Neon",          "Wood",        "WoodPlanks",  "Marble",      "Basalt",
	    "Slate",       "CrackedLava",   "Concrete",      "Limestone",   "Granite",     "Pavement",    "Brick",
	    "Pebble",      "Cobblestone",   "Rock",          "Sandstone",   "CorrodedMetal", "DiamondPlate", "Foil",
	    "Metal",       "Grass",         "LeafyGrass",    "Sand",        "Fabric",      "Snow",        "Mud",
	    "Ground",      "Asphalt",       "Salt",          "Ice",         "Glacier",     "Glass",       "ForceField",
	    "Air",         "Water",         "Cardboard",     "Carpet",      "CeramicTiles", "ClayRoofTiles", "RoofShingles",
	    "Leather",     "Plaster",       "Rubber",
	};
	while (len > 0u && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
		s++;
		len--;
	}
	while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r' || s[len - 1u] == '\n')) {
		len--;
	}
	for (uint32_t i = 0u; i < (uint32_t)(sizeof(k_mats) / sizeof(k_mats[0])); ++i) {
		if (ins_eq_ci_n(s, len, k_mats[i])) return k_mats[i];
	}
	return NULL;
}

/* ---- Freestanding math for 3x3 rotation matrix -> YXZ Euler degrees ---- */
static double ins_fabs(double x) {
	return (x < 0.0) ? -x : x;
}

static double ins_sqrt(double x) {
	if (x <= 0.0) return 0.0;
	double g = (x >= 1.0) ? x : 1.0;
	for (int i = 0; i < 24; ++i) {
		double ng = 0.5 * (g + x / g);
		if (ins_fabs(ng - g) <= 1e-12 * g) break;
		g = ng;
	}
	return g;
}

static double ins_atan_unit(double x) {
	static const double k_pi_6 = 0.52359877559829887308;
	static const double k_tan_pi_12 = 0.26794919243112270647;
	static const double k_sqrt3 = 1.73205080756887729353;
	int sign = 1;
	if (x < 0.0) {
		sign = -1;
		x = -x;
	}
	int shifted = 0;
	if (x > k_tan_pi_12) {
		x = (x * k_sqrt3 - 1.0) / (k_sqrt3 + x);
		shifted = 1;
	}
	double x2 = x * x;
	double term = x;
	double sum = x;
	for (int k = 1; k <= 9; ++k) {
		term = -term * x2;
		sum += term / (double)(2 * k + 1);
	}
	if (shifted) sum += k_pi_6;
	return (sign < 0) ? -sum : sum;
}

static double ins_atan2(double y, double x) {
	static const double k_pi = 3.14159265358979323846;
	static const double k_pi_2 = 1.57079632679489661923;
	if (x == 0.0) {
		if (y > 0.0) return k_pi_2;
		if (y < 0.0) return -k_pi_2;
		return 0.0;
	}
	if (ins_fabs(y) <= ins_fabs(x)) {
		double a = ins_atan_unit(y / x);
		if (x < 0.0) a += (y >= 0.0) ? k_pi : -k_pi;
		return a;
	}
	double a = ins_atan_unit(x / y);
	return (y > 0.0) ? (k_pi_2 - a) : (-k_pi_2 - a);
}

static double ins_asin(double x) {
	static const double k_pi_2 = 1.57079632679489661923;
	if (x >= 1.0) return k_pi_2;
	if (x <= -1.0) return -k_pi_2;
	return ins_atan2(x, ins_sqrt(1.0 - x * x));
}

static float ins_clean_deg(double rad) {
	static const double k_rad_to_deg = 57.2957795130823208768;
	if (!(rad == rad)) return 0.0f;
	double d = rad * k_rad_to_deg;
	if (ins_fabs(d) < 1e-4) return 0.0f;
	return (float)d;
}

/* Roblox CFrame:ToEulerAnglesYXZ() convention: R = Ry(ry) * Rx(rx) * Rz(rz). */
static void mat3_to_yxz_deg(float r00, float r01, float r02, float r10, float r11, float r12, float r20, float r21,
                            float r22, float *rx_deg, float *ry_deg, float *rz_deg) {
	(void)r01;
	(void)r21;
	double sy = -(double)r12;
	if (sy > 1.0) sy = 1.0;
	if (sy < -1.0) sy = -1.0;
	double rx = ins_asin(sy);
	double ry = 0.0;
	double rz = 0.0;
	if (ins_fabs((double)r12) < 0.999999) {
		ry = ins_atan2((double)r02, (double)r22);
		rz = ins_atan2((double)r10, (double)r11);
	} else {
		ry = ins_atan2(-(double)r20, (double)r00);
		rz = 0.0;
	}
	*rx_deg = ins_clean_deg(rx);
	*ry_deg = ins_clean_deg(ry);
	*rz_deg = ins_clean_deg(rz);
}

/* All 24 standard Roblox RBXM CFrame orient_id rotation matrices (row-major). */
static int orient_id_to_mat3(uint8_t oid, float m[9]) {
	static const float k_axis[6][3] = {
	    {1.0f, 0.0f, 0.0f},  /* Right  (+X) */
	    {0.0f, 1.0f, 0.0f},  /* Top    (+Y) */
	    {0.0f, 0.0f, 1.0f},  /* Back   (+Z) */
	    {-1.0f, 0.0f, 0.0f}, /* Left   (-X) */
	    {0.0f, -1.0f, 0.0f}, /* Bottom (-Y) */
	    {0.0f, 0.0f, -1.0f}, /* Front  (-Z) */
	};
	if (oid < 0x02u || oid > 0x24u) return 0;
	uint32_t k = (uint32_t)oid - 1u;
	uint32_t ix = k / 6u;
	uint32_t iy = k % 6u;
	if (ix >= 6u || iy >= 6u || ix == iy || (ix + 3u) % 6u == iy) return 0;
	const float *cx = k_axis[ix];
	const float *cy = k_axis[iy];
	float cz0 = cx[1] * cy[2] - cx[2] * cy[1];
	float cz1 = cx[2] * cy[0] - cx[0] * cy[2];
	float cz2 = cx[0] * cy[1] - cx[1] * cy[0];
	/* Columns are (cx, cy, cz); store row-major. */
	m[0] = cx[0];
	m[1] = cy[0];
	m[2] = cz0;
	m[3] = cx[1];
	m[4] = cy[1];
	m[5] = cz1;
	m[6] = cx[2];
	m[7] = cy[2];
	m[8] = cz2;
	return 1;
}

static uint32_t is_priority_class(const char *cls) {
	if (!cls) return 0u;
	return (is_part_class(cls) || strcmp(cls, "Model") == 0 || strcmp(cls, "WorldModel") == 0 ||
	        strcmp(cls, "Actor") == 0 || strcmp(cls, "Folder") == 0 || strcmp(cls, "Tool") == 0 ||
	        strcmp(cls, "Accessory") == 0 || strcmp(cls, "Hat") == 0 || strcmp(cls, "Accoutrement") == 0 ||
	        strcmp(cls, "Sky") == 0 || strcmp(cls, "Atmosphere") == 0 || strcmp(cls, "Clouds") == 0 ||
	        strcmp(cls, "StarterPlayerScripts") == 0 || strcmp(cls, "StarterCharacterScripts") == 0)
	           ? 1u
	           : 0u;
}

static uint32_t is_nonvisual_leaf_class(const char *cls) {
	if (!cls) return 0u;
	return (strcmp(cls, "Script") == 0 || strcmp(cls, "LocalScript") == 0 || strcmp(cls, "ModuleScript") == 0 ||
	        strcmp(cls, "Attachment") == 0 || strcmp(cls, "Weld") == 0 || strcmp(cls, "WeldConstraint") == 0 ||
	        strcmp(cls, "Snap") == 0 || strcmp(cls, "Motor6D") == 0 || strcmp(cls, "Motor") == 0 ||
	        strcmp(cls, "Glue") == 0 || strcmp(cls, "ManualWeld") == 0 || strcmp(cls, "ManualGlue") == 0 ||
	        strcmp(cls, "IntValue") == 0 || strcmp(cls, "StringValue") == 0 || strcmp(cls, "BoolValue") == 0 ||
	        strcmp(cls, "NumberValue") == 0 || strcmp(cls, "ObjectValue") == 0 || strcmp(cls, "Vector3Value") == 0 ||
	        strcmp(cls, "CFrameValue") == 0 || strcmp(cls, "Color3Value") == 0 || strcmp(cls, "BrickColorValue") == 0 ||
	        strcmp(cls, "SpecialMesh") == 0 || strcmp(cls, "BlockMesh") == 0 || strcmp(cls, "CylinderMesh") == 0 ||
	        strcmp(cls, "TouchTransmitter") == 0 || strcmp(cls, "ClickDetector") == 0 ||
	        strcmp(cls, "ParticleEmitter") == 0 || strcmp(cls, "Smoke") == 0 || strcmp(cls, "Fire") == 0 ||
	        strcmp(cls, "Sparkles") == 0 || strcmp(cls, "BodyVelocity") == 0 || strcmp(cls, "BodyForce") == 0 ||
	        strcmp(cls, "BodyGyro") == 0 || strcmp(cls, "BodyPosition") == 0 || strcmp(cls, "BodyThrust") == 0 ||
	        strcmp(cls, "BillboardGui") == 0 || strcmp(cls, "SurfaceGui") == 0)
	           ? 1u
	           : 0u;
}

static uint32_t is_skipped_joint_class(const char *cls) {
	if (!cls) return 0u;
	return (strcmp(cls, "Snap") == 0 || strcmp(cls, "Weld") == 0) ? 1u : 0u;
}

static void init_node_defaults(InsNode *n, int32_t ref, const char *cls, size_t cls_len) {
	memset(n, 0, sizeof(*n));
	n->ref = ref;
	n->parent_ref = -1;
	ins_copy_n(n->class_name, INS_CLASS_LEN, cls, cls_len);
	ins_copy_n(n->name, INS_NAME_LEN, cls, cls_len);
	n->material = "Plastic";
	if (is_part_class(n->class_name)) {
		n->sx = 4.0f;
		n->sy = 1.0f;
		n->sz = 2.0f;
	} else {
		n->sx = 1.0f;
		n->sy = 1.0f;
		n->sz = 1.0f;
	}
	n->r = 163u;
	n->g = 162u;
	n->b = 165u;
	n->transparency = 0.0f;
	n->anchored = 0u;
	n->can_collide = 1u;
}

static uint8_t clamp_u8_f(float v) {
	if (!(v == v) || v <= 0.0f) return 0u;
	if (v >= 1.0f) return 255u;
	return (uint8_t)(v * 255.0f + 0.5f);
}

/* ---- Freestanding LZ4 block decompressor ---- */
size_t rbx_lz4_decompress(void *ctx, const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
	(void)ctx;
	if ((src_len > 0u && !src) || (dst_len > 0u && !dst)) return 0u;
	size_t sp = 0u;
	size_t dp = 0u;
	while (sp < src_len) {
		uint8_t token = src[sp++];
		size_t lit_len = (size_t)(token >> 4);
		if (lit_len > dst_len - dp) return 0u;
		if (lit_len == 15u) {
			uint8_t b;
			do {
				if (sp >= src_len) return 0u;
				b = src[sp++];
				if ((size_t)b > dst_len - dp - lit_len) return 0u;
				lit_len += (size_t)b;
			} while (b == 255u);
		}
		if (lit_len > src_len - sp || lit_len > dst_len - dp) return 0u;
		if (lit_len > 0u) {
			memcpy(dst + dp, src + sp, lit_len);
			sp += lit_len;
			dp += lit_len;
		}
		if (sp >= src_len) break;

		if (src_len - sp < 2u) return 0u;
		uint32_t offset = (uint32_t)src[sp] | ((uint32_t)src[sp + 1u] << 8);
		sp += 2u;
		if (offset == 0u || offset > dp) return 0u;

		size_t match_len = (size_t)(token & 0x0Fu) + 4u;
		if (match_len > dst_len - dp) return 0u;
		if ((token & 0x0Fu) == 15u) {
			uint8_t b;
			do {
				if (sp >= src_len) return 0u;
				b = src[sp++];
				if ((size_t)b > dst_len - dp - match_len) return 0u;
				match_len += (size_t)b;
			} while (b == 255u);
		}
		if (match_len > dst_len - dp) return 0u;
		for (size_t i = 0u; i < match_len; ++i) {
			dst[dp] = dst[dp - offset];
			dp++;
		}
	}
	return dp;
}

/* ---- Binary RBXM helpers ---- */
static uint32_t read_u32_le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float read_f32_le(const uint8_t *p) {
	uint32_t bits = read_u32_le(p);
	float v;
	memcpy(&v, &bits, sizeof(v));
	return v;
}

static float read_interleaved_f32(const uint8_t *base, uint32_t count, uint32_t i) {
	uint32_t raw = ((uint32_t)base[i] << 24) | ((uint32_t)base[count + i] << 16) |
	               ((uint32_t)base[2u * count + i] << 8) | (uint32_t)base[3u * count + i];
	uint32_t bits = (raw >> 1) | (raw << 31);
	float v;
	memcpy(&v, &bits, sizeof(v));
	return v;
}

static uint32_t read_interleaved_u32(const uint8_t *base, uint32_t count, uint32_t i) {
	return ((uint32_t)base[i] << 24) | ((uint32_t)base[count + i] << 16) | ((uint32_t)base[2u * count + i] << 8) |
	       (uint32_t)base[3u * count + i];
}

static int32_t read_interleaved_i32_zigzag(const uint8_t *base, uint32_t count, uint32_t i) {
	uint32_t raw = read_interleaved_u32(base, count, i);
	return (int32_t)((raw >> 1) ^ (uint32_t)-(int32_t)(raw & 1u));
}

typedef struct InsMemStream {
	const uint8_t *data;
	uint32_t len;
	uint32_t pos;
} InsMemStream;

static size_t ins_ms_read(void *ctx, void *dst, size_t n) {
	InsMemStream *ms = (InsMemStream *)ctx;
	if (!ms || ms->pos >= ms->len) return 0u;
	size_t avail = (size_t)(ms->len - ms->pos);
	size_t take = (n < avail) ? n : avail;
	memcpy(dst, ms->data + ms->pos, take);
	ms->pos += (uint32_t)take;
	return take;
}

static bool ins_ms_seek_set(void *ctx, uint64_t off) {
	InsMemStream *ms = (InsMemStream *)ctx;
	if (!ms || off > (uint64_t)ms->len) return false;
	ms->pos = (uint32_t)off;
	return true;
}

static void ins_ms_clear(void *ctx) {
	(void)ctx;
}

static int quat_to_mat3(float qx, float qy, float qz, float qw, float m[9]);

static InsClassEntry *find_class_entry(InsCtx *ic, uint32_t class_index) {
	if (class_index < ic->class_count && ic->classes[class_index].class_index == class_index) {
		return &ic->classes[class_index];
	}
	for (uint32_t i = 0u; i < ic->class_count; ++i) {
		if (ic->classes[i].class_index == class_index) return &ic->classes[i];
	}
	return NULL;
}

static uint32_t ins_ref_hash(int32_t ref) {
	uint32_t h = (uint32_t)ref;
	h ^= h >> 16;
	h *= 0x85EBCA6Bu;
	h ^= h >> 13;
	h *= 0xC2B2AE35u;
	h ^= h >> 16;
	return h & INS_REF_HASH_MASK;
}

static void ins_ref_hash_insert(InsCtx *ic, int32_t ref, uint32_t node_idx) {
	uint32_t slot = ins_ref_hash(ref);
	for (uint32_t probe = 0u; probe < INS_REF_HASH_SIZE; ++probe) {
		uint32_t existing = ic->ref_hash[slot];
		if (existing == 0u) {
			ic->ref_hash[slot] = node_idx + 1u;
			return;
		}
		if (ic->nodes[existing - 1u].ref == ref) {
			return;
		}
		slot = (slot + 1u) & INS_REF_HASH_MASK;
	}
}

static InsNode *find_node_by_ref(InsCtx *ic, int32_t ref) {
	uint32_t slot = ins_ref_hash(ref);
	for (uint32_t probe = 0u; probe < INS_REF_HASH_SIZE; ++probe) {
		uint32_t entry = ic->ref_hash[slot];
		if (entry == 0u) return NULL;
		InsNode *nd = &ic->nodes[entry - 1u];
		if (nd->ref == ref) return nd;
		slot = (slot + 1u) & INS_REF_HASH_MASK;
	}
	return NULL;
}

static void ins_sky_set_url(InsSkyInfo *sky, const char *prop_name, size_t prop_name_len, const char *sv, size_t slen) {
	if (ins_eq_n(prop_name, prop_name_len, "SkyboxBk") || ins_eq_n(prop_name, prop_name_len, "SkyboxBkContent")) {
		ins_copy_n(sky->bk, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SkyboxDn") ||
	           ins_eq_n(prop_name, prop_name_len, "SkyboxDnContent")) {
		ins_copy_n(sky->dn, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SkyboxFt") ||
	           ins_eq_n(prop_name, prop_name_len, "SkyboxFtContent")) {
		ins_copy_n(sky->ft, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SkyboxLf") ||
	           ins_eq_n(prop_name, prop_name_len, "SkyboxLfContent")) {
		ins_copy_n(sky->lf, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SkyboxRt") ||
	           ins_eq_n(prop_name, prop_name_len, "SkyboxRtContent")) {
		ins_copy_n(sky->rt, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SkyboxUp") ||
	           ins_eq_n(prop_name, prop_name_len, "SkyboxUpContent")) {
		ins_copy_n(sky->up, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "SunTextureId") ||
	           ins_eq_n(prop_name, prop_name_len, "SunTextureContent")) {
		ins_copy_n(sky->sun, INS_SKY_URL_LEN, sv, slen);
	} else if (ins_eq_n(prop_name, prop_name_len, "MoonTextureId") ||
	           ins_eq_n(prop_name, prop_name_len, "MoonTextureContent")) {
		ins_copy_n(sky->moon, INS_SKY_URL_LEN, sv, slen);
	}
}

static bool ins_on_inst(void *ctx, uint32_t class_index, const char *class_name, size_t class_name_len, uint8_t format,
                        const int32_t *referents, uint32_t count, const uint8_t *is_service,
                        hw_serializer_error_t *err) {
	(void)format;
	(void)is_service;
	(void)err;
	InsCtx *ic = (InsCtx *)ctx;
	if (ic->class_count >= INS_MAX_CLASSES) {
		ic->truncated = 1u;
		return true;
	}
	if (count > 0u && !referents) return true;

	uint32_t start = ic->node_count;
	uint32_t added = 0u;
	if (ins_eq_n(class_name, class_name_len, "Sky") && count > 0u) {
		ic->sky.present = 1u;
	}
	for (uint32_t i = 0u; i < count; ++i) {
		if (ic->node_count >= INS_MAX_NODES) {
			ic->truncated = 1u;
			break;
		}
		uint32_t idx = ic->node_count++;
		init_node_defaults(&ic->nodes[idx], referents[i], class_name, class_name_len);
		if (referents[i] >= 0) {
			ins_ref_hash_insert(ic, referents[i], idx);
		}
		added++;
	}
	InsClassEntry *ce = &ic->classes[ic->class_count++];
	ce->class_index = class_index;
	ce->node_start = start;
	ce->node_count = added;
	ce->raw_count = count;
	return true;
}

static int ins_is_sane_float(float v) {
	return (v == v) && (v >= -1.0e6f) && (v <= 1.0e6f);
}

static int quat_to_mat3(float qx, float qy, float qz, float qw, float m[9]) {
	if (!ins_is_sane_float(qx) || !ins_is_sane_float(qy) || !ins_is_sane_float(qz) || !ins_is_sane_float(qw)) {
		return 0;
	}
	double x = (double)qx;
	double y = (double)qy;
	double z = (double)qz;
	double w = (double)qw;
	double n2 = x * x + y * y + z * z + w * w;
	if (n2 <= 1e-12) return 0;
	double inv_n = 1.0 / ins_sqrt(n2);
	x *= inv_n;
	y *= inv_n;
	z *= inv_n;
	w *= inv_n;

	double xx = x * x, yy = y * y, zz = z * z;
	double xy = x * y, xz = x * z, yz = y * z;
	double wx = w * x, wy = w * y, wz = w * z;

	m[0] = (float)(1.0 - 2.0 * (yy + zz));
	m[1] = (float)(2.0 * (xy - wz));
	m[2] = (float)(2.0 * (xz + wy));
	m[3] = (float)(2.0 * (xy + wz));
	m[4] = (float)(1.0 - 2.0 * (xx + zz));
	m[5] = (float)(2.0 * (yz - wx));
	m[6] = (float)(2.0 * (xz - wy));
	m[7] = (float)(2.0 * (yz + wx));
	m[8] = (float)(1.0 - 2.0 * (xx + yy));
	return 1;
}

static bool ins_on_prop(void *ctx, uint32_t class_index, const char *prop_name, size_t prop_name_len,
                        const uint8_t *payload, size_t payload_len, hw_serializer_error_t *err) {
	(void)err;
	InsCtx *ic = (InsCtx *)ctx;
	InsClassEntry *ce = find_class_entry(ic, class_index);
	if (!ce || ce->node_count == 0u || payload_len < 1u) return true;

	uint8_t ptype = payload[0];
	const uint8_t *p = payload + 1u;
	size_t rem = payload_len - 1u;
	uint32_t n = ce->node_count;
	uint32_t stride = (ce->raw_count >= n) ? ce->raw_count : n;

	if (strcmp(ic->nodes[ce->node_start].class_name, "Sky") == 0) {
		ic->sky.present = 1u;
		if (ptype == 0x01u) {
			size_t off = 0u;
			for (uint32_t i = 0u; i < n; ++i) {
				if (rem - off < 4u) break;
				uint32_t slen = read_u32_le(p + off);
				off += 4u;
				if (slen > rem - off) break;
				if (slen > 0u) {
					ins_sky_set_url(&ic->sky, prop_name, prop_name_len, (const char *)(p + off), slen);
					break;
				}
				off += slen;
			}
		} else if (ptype == 0x22u && rem >= 4u && stride <= (rem - 4u) / 4u) {
			/* Modern Roblox binary Content (0x22):
			 * source_types(interleaved zigzag i32[stride]), uri_cnt(u32 LE),
			 * uris(u32 len + bytes)[uri_cnt], objects, external_objects.
			 */
			size_t off = (size_t)stride * 4u;
			uint32_t uri_cnt = read_u32_le(p + off);
			off += 4u;
			uint32_t uri_idx = 0u;
			for (uint32_t i = 0u; i < n && uri_idx < uri_cnt; ++i) {
				int32_t stype = read_interleaved_i32_zigzag(p, stride, i);
				if (stype == 1) {
					if (rem - off < 4u) break;
					uint32_t slen = read_u32_le(p + off);
					off += 4u;
					if (slen > rem - off) break;
					if (slen > 0u) {
						ins_sky_set_url(&ic->sky, prop_name, prop_name_len, (const char *)(p + off), slen);
						break;
					}
					off += slen;
					uri_idx++;
				}
			}
		} else if (ptype == 0x02u && rem >= 1u && ins_eq_n(prop_name, prop_name_len, "CelestialBodiesShown")) {
			ic->sky.celestial_shown = (p[0] != 0u) ? 1u : 0u;
		} else if (ptype == 0x03u && stride <= rem / 4u && ins_eq_n(prop_name, prop_name_len, "StarCount")) {
			ic->sky.star_count = read_interleaved_i32_zigzag(p, stride, 0u);
		}
	}

	if (ptype == 0x01u && ins_eq_n(prop_name, prop_name_len, "Name")) {
		size_t off = 0u;
		for (uint32_t i = 0u; i < n; ++i) {
			if (rem - off < 4u) break;
			uint32_t slen = read_u32_le(p + off);
			off += 4u;
			if (slen > rem - off) break;
			ins_copy_n(ic->nodes[ce->node_start + i].name, INS_NAME_LEN, (const char *)(p + off), slen);
			off += slen;
		}
	} else if (ptype == 0x01u && ins_eq_n(prop_name, prop_name_len, "Material")) {
		size_t off = 0u;
		for (uint32_t i = 0u; i < n; ++i) {
			if (rem - off < 4u) break;
			uint32_t slen = read_u32_le(p + off);
			off += 4u;
			if (slen > rem - off) break;
			const char *mname = material_name_canonical((const char *)(p + off), slen);
			if (mname) ic->nodes[ce->node_start + i].material = mname;
			off += slen;
		}
	} else if (ptype == 0x02u) {
		if (ins_eq_n(prop_name, prop_name_len, "Anchored")) {
			for (uint32_t i = 0u; i < n && i < rem; ++i) {
				ic->nodes[ce->node_start + i].anchored = (p[i] != 0u) ? 1u : 0u;
			}
		} else if (ins_eq_n(prop_name, prop_name_len, "CanCollide")) {
			for (uint32_t i = 0u; i < n && i < rem; ++i) {
				ic->nodes[ce->node_start + i].can_collide = (p[i] != 0u) ? 1u : 0u;
			}
		}
	} else if (ptype == 0x03u && ins_eq_ci_n(prop_name, prop_name_len, "brickcolor")) {
		if (stride <= rem / 4u) {
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				if (!nd->has_color) {
					int32_t bc = read_interleaved_i32_zigzag(p, stride, i);
					brickcolor_to_rgb(bc, &nd->r, &nd->g, &nd->b);
				}
			}
		}
	} else if (ptype == 0x03u && ins_eq_n(prop_name, prop_name_len, "Material")) {
		if (stride <= rem / 4u) {
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				int32_t mid = read_interleaved_i32_zigzag(p, stride, i);
				nd->material = material_id_to_name((uint32_t)mid);
			}
		}
	} else if (ptype == 0x0Bu && ins_eq_ci_n(prop_name, prop_name_len, "brickcolor")) {
		if (stride <= rem / 4u) {
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				if (!nd->has_color) {
					uint32_t bc = read_interleaved_u32(p, stride, i);
					brickcolor_to_rgb((int32_t)bc, &nd->r, &nd->g, &nd->b);
				}
			}
		}
	} else if (ptype == 0x12u && ins_eq_n(prop_name, prop_name_len, "Material")) {
		if (stride <= rem / 4u) {
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				uint32_t mid = read_interleaved_u32(p, stride, i);
				nd->material = material_id_to_name(mid);
			}
		}
	} else if (ptype == 0x05u && ins_eq_n(prop_name, prop_name_len, "Transparency")) {
		if (stride <= rem / 8u) {
			for (uint32_t i = 0u; i < n; ++i) {
				uint64_t bits = 0u;
				for (uint32_t k = 0u; k < 8u; ++k) {
					bits |= ((uint64_t)p[(size_t)i * 8u + k]) << (k * 8u);
				}
				double dv = 0.0;
				memcpy(&dv, &bits, sizeof(dv));
				float tr = (dv == dv) ? (float)dv : 0.0f;
				if (!(tr == tr) || tr < 0.0f) tr = 0.0f;
				if (tr > 1.0f) tr = 1.0f;
				ic->nodes[ce->node_start + i].transparency = tr;
			}
		}
	} else if (ptype == 0x04u && ins_eq_n(prop_name, prop_name_len, "Transparency")) {
		if (stride <= rem / 4u) {
			for (uint32_t i = 0u; i < n; ++i) {
				float tr = read_interleaved_f32(p, stride, i);
				if (!(tr == tr) || tr < 0.0f) tr = 0.0f;
				if (tr > 1.0f) tr = 1.0f;
				ic->nodes[ce->node_start + i].transparency = tr;
			}
		}
	} else if (ptype == 0x0Cu &&
	           (ins_eq_ci_n(prop_name, prop_name_len, "color") || ins_eq_n(prop_name, prop_name_len, "Color3"))) {
		if (stride <= rem / 12u) {
			size_t plane = (size_t)stride * 4u;
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				nd->r = clamp_u8_f(read_interleaved_f32(p, stride, i));
				nd->g = clamp_u8_f(read_interleaved_f32(p + plane, stride, i));
				nd->b = clamp_u8_f(read_interleaved_f32(p + plane * 2u, stride, i));
				nd->has_color = 1u;
			}
		}
	} else if (ptype == 0x1Au &&
	           (ins_eq_n(prop_name, prop_name_len, "Color3uint8") || ins_eq_ci_n(prop_name, prop_name_len, "color") ||
	            ins_eq_n(prop_name, prop_name_len, "Color3"))) {
		if (stride <= rem / 3u) {
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				nd->r = p[i];
				nd->g = p[(size_t)stride + i];
				nd->b = p[2u * (size_t)stride + i];
				nd->has_color = 1u;
			}
		}
	} else if (ptype == 0x0Eu && ins_eq_ci_n(prop_name, prop_name_len, "size")) {
		if (stride <= rem / 12u) {
			size_t plane = (size_t)stride * 4u;
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				float sx = read_interleaved_f32(p, stride, i);
				float sy = read_interleaved_f32(p + plane, stride, i);
				float sz = read_interleaved_f32(p + plane * 2u, stride, i);
				if (ins_is_sane_float(sx) && ins_is_sane_float(sy) && ins_is_sane_float(sz) && sx > 0.0f && sy > 0.0f &&
				    sz > 0.0f) {
					nd->sx = sx;
					nd->sy = sy;
					nd->sz = sz;
					nd->has_size = 1u;
				}
			}
		}
	} else if (ptype == 0x0Eu && ins_eq_n(prop_name, prop_name_len, "InitialSize")) {
		if (stride <= rem / 12u) {
			size_t plane = (size_t)stride * 4u;
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				if (nd->has_size) continue;
				float sx = read_interleaved_f32(p, stride, i);
				float sy = read_interleaved_f32(p + plane, stride, i);
				float sz = read_interleaved_f32(p + plane * 2u, stride, i);
				if (ins_is_sane_float(sx) && ins_is_sane_float(sy) && ins_is_sane_float(sz) && sx > 0.0f && sy > 0.0f &&
				    sz > 0.0f) {
					nd->sx = sx;
					nd->sy = sy;
					nd->sz = sz;
					nd->has_size = 1u;
				}
			}
		}
	} else if (ptype == 0x0Eu && ins_eq_n(prop_name, prop_name_len, "Position")) {
		if (stride <= rem / 12u) {
			size_t plane = (size_t)stride * 4u;
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				if (nd->has_pos) continue;
				float px = read_interleaved_f32(p, stride, i);
				float py = read_interleaved_f32(p + plane, stride, i);
				float pz = read_interleaved_f32(p + plane * 2u, stride, i);
				if (ins_is_sane_float(px) && ins_is_sane_float(py) && ins_is_sane_float(pz)) {
					nd->x = px;
					nd->y = py;
					nd->z = pz;
					nd->has_pos = 1u;
				}
			}
		}
	} else if (ptype == 0x0Eu && ins_eq_n(prop_name, prop_name_len, "Orientation")) {
		if (stride <= rem / 12u) {
			size_t plane = (size_t)stride * 4u;
			for (uint32_t i = 0u; i < n; ++i) {
				InsNode *nd = &ic->nodes[ce->node_start + i];
				if (nd->has_rot) continue;
				float ox = read_interleaved_f32(p, stride, i);
				float oy = read_interleaved_f32(p + plane, stride, i);
				float oz = read_interleaved_f32(p + plane * 2u, stride, i);
				if (ins_is_sane_float(ox) && ins_is_sane_float(oy) && ins_is_sane_float(oz)) {
					nd->rx = ox;
					nd->ry = oy;
					nd->rz = oz;
					nd->has_rot = 1u;
				}
			}
		}
	} else if ((ptype == 0x10u || ptype == 0x11u) && ins_eq_n(prop_name, prop_name_len, "CFrame")) {
		size_t off = 0u;
		for (uint32_t i = 0u; i < stride; ++i) {
			if (off >= rem) return true;
			uint8_t oid = p[off++];
			float m[9];
			int has_mat = 0;
			if (oid == 0u) {
				if (ptype == 0x10u) {
					if (rem - off < 36u) return true;
					if (i < n) {
						for (uint32_t k = 0u; k < 9u; ++k) {
							m[k] = read_f32_le(p + off + k * 4u);
						}
						has_mat = 1;
					}
					off += 36u;
				} else {
					if (rem - off < 16u) return true;
					if (i < n) {
						float q[4];
						for (uint32_t k = 0u; k < 4u; ++k) {
							q[k] = read_f32_le(p + off + k * 4u);
						}
						has_mat = quat_to_mat3(q[0], q[1], q[2], q[3], m);
					}
					off += 16u;
				}
			} else if (i < n) {
				has_mat = orient_id_to_mat3(oid, m);
			}
			if (has_mat && i < n) {
				int sane = 1;
				for (uint32_t k = 0u; k < 9u; ++k) {
					if (!ins_is_sane_float(m[k])) {
						sane = 0;
						break;
					}
				}
				if (sane) {
					InsNode *nd = &ic->nodes[ce->node_start + i];
					mat3_to_yxz_deg(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], &nd->rx, &nd->ry, &nd->rz);
					nd->has_rot = 1u;
				}
			}
		}
		if (stride <= (rem - off) / 12u) {
			size_t plane = (size_t)stride * 4u;
			const uint8_t *xyz = p + off;
			for (uint32_t i = 0u; i < n; ++i) {
				float px = read_interleaved_f32(xyz, stride, i);
				float py = read_interleaved_f32(xyz + plane, stride, i);
				float pz = read_interleaved_f32(xyz + plane * 2u, stride, i);
				if (ins_is_sane_float(px) && ins_is_sane_float(py) && ins_is_sane_float(pz)) {
					InsNode *nd = &ic->nodes[ce->node_start + i];
					nd->x = px;
					nd->y = py;
					nd->z = pz;
					nd->has_pos = 1u;
				}
			}
		}
	} else if (ptype == 0x1Eu && rem >= 2u && ins_eq_n(prop_name, prop_name_len, "WorldPivotData")) {
		/* OptionalCoordinateFrame (0x1E): inner_type(0x10|0x11) + CFrame[stride] + 0x02 + present[stride]. */
		uint8_t inner = p[0];
		if (inner == 0x10u || inner == 0x11u) {
			const uint8_t *cf = p + 1u;
			size_t cf_rem = rem - 1u;
			size_t off = 0u;
			size_t rot_bytes = (inner == 0x10u) ? 36u : 16u;
			/* First pass over rotations to locate XYZ and presence flags. */
			for (uint32_t i = 0u; i < stride; ++i) {
				if (off >= cf_rem) return true;
				uint8_t oid = cf[off++];
				if (oid == 0u) {
					if (cf_rem - off < rot_bytes) return true;
					off += rot_bytes;
				}
			}
			if (stride <= (cf_rem - off) / 12u) {
				size_t xyz_off = off;
				size_t plane = (size_t)stride * 4u;
				size_t after_xyz = xyz_off + plane * 3u;
				if (after_xyz < cf_rem && cf[after_xyz] == 0x02u && stride <= cf_rem - (after_xyz + 1u)) {
					const uint8_t *present = cf + after_xyz + 1u;
					const uint8_t *xyz = cf + xyz_off;
					size_t roff = 0u;
					for (uint32_t i = 0u; i < n; ++i) {
						uint8_t oid = cf[roff++];
						float m[9];
						int has_mat = 0;
						if (oid == 0u) {
							if (inner == 0x10u) {
								for (uint32_t k = 0u; k < 9u; ++k) m[k] = read_f32_le(cf + roff + k * 4u);
								has_mat = 1;
							} else {
								float q[4];
								for (uint32_t k = 0u; k < 4u; ++k) q[k] = read_f32_le(cf + roff + k * 4u);
								has_mat = quat_to_mat3(q[0], q[1], q[2], q[3], m);
							}
							roff += rot_bytes;
						} else {
							has_mat = orient_id_to_mat3(oid, m);
						}
						if (present[i] == 0u) continue;
						InsNode *nd = &ic->nodes[ce->node_start + i];
						if (nd->has_pos) continue;
						if (has_mat) {
							int sane = 1;
							for (uint32_t k = 0u; k < 9u; ++k) {
								if (!ins_is_sane_float(m[k])) {
									sane = 0;
									break;
								}
							}
							if (sane) {
								mat3_to_yxz_deg(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], &nd->rx, &nd->ry,
								                &nd->rz);
								nd->has_rot = 1u;
							}
						}
						float px = read_interleaved_f32(xyz, stride, i);
						float py = read_interleaved_f32(xyz + plane, stride, i);
						float pz = read_interleaved_f32(xyz + plane * 2u, stride, i);
						if (ins_is_sane_float(px) && ins_is_sane_float(py) && ins_is_sane_float(pz)) {
							nd->x = px;
							nd->y = py;
							nd->z = pz;
							nd->has_pos = 1u;
						}
					}
				}
			}
		}
	}
	return true;
}

static void ins_break_parent_cycles(InsCtx *ic) {
	for (uint32_t i = 0u; i < ic->node_count; ++i) {
		InsNode *nd = &ic->nodes[i];
		if (nd->parent_ref < 0) continue;
		InsNode *slow = nd;
		InsNode *fast = nd;
		for (;;) {
			if (fast->parent_ref < 0) break;
			fast = find_node_by_ref(ic, fast->parent_ref);
			if (!fast || fast->parent_ref < 0) break;
			fast = find_node_by_ref(ic, fast->parent_ref);
			if (!fast) break;
			slow = find_node_by_ref(ic, slow->parent_ref);
			if (!slow) break;
			if (slow == fast) {
				fast->parent_ref = -1;
				break;
			}
		}
	}
}

static bool ins_on_prnt(void *ctx, uint8_t format, const int32_t *child_ids, const int32_t *parent_ids, uint32_t count,
                        hw_serializer_error_t *err) {
	(void)format;
	(void)err;
	if (!child_ids || !parent_ids) return true;
	InsCtx *ic = (InsCtx *)ctx;
	for (uint32_t i = 0u; i < count; ++i) {
		InsNode *child = find_node_by_ref(ic, child_ids[i]);
		if (child) {
			child->parent_ref = (child_ids[i] == parent_ids[i]) ? -1 : parent_ids[i];
		}
	}
	return true;
}

/* ---- XML RBXMX parser ---- */
static int xml_is_ws(char c) {
	return (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v');
}

static size_t skip_xml_bom_and_ws(const uint8_t *data, uint32_t len) {
	size_t off = 0u;
	size_t n = (size_t)len;
	if (n >= 3u && data[0] == 0xEFu && data[1] == 0xBBu && data[2] == 0xBFu) {
		off = 3u;
	}
	while (off < n && xml_is_ws((char)data[off])) {
		off++;
	}
	return off;
}

static int is_xml_buffer(const uint8_t *data, uint32_t len) {
	if (!data || len == 0u) return 0;
	size_t off = skip_xml_bom_and_ws(data, len);
	return (off < (size_t)len && data[off] == '<') ? 1 : 0;
}

static int xml_parse_float_range(const char *s, size_t len, float *out) {
	size_t i = 0u;
	while (i < len && xml_is_ws(s[i])) i++;
	if (i >= len) return 0;
	float sign = 1.0f;
	if (s[i] == '-') {
		sign = -1.0f;
		i++;
	} else if (s[i] == '+') {
		i++;
	}

	double val = 0.0;
	int any = 0;
	while (i < len && s[i] >= '0' && s[i] <= '9') {
		val = val * 10.0 + (double)(s[i] - '0');
		any = 1;
		i++;
	}
	if (i < len && s[i] == '.') {
		i++;
		double scale = 0.1;
		while (i < len && s[i] >= '0' && s[i] <= '9') {
			val += (double)(s[i] - '0') * scale;
			scale *= 0.1;
			any = 1;
			i++;
		}
	}
	if (!any) return 0;
	if (i < len && (s[i] == 'e' || s[i] == 'E')) {
		i++;
		int esign = 1;
		if (i < len && s[i] == '-') {
			esign = -1;
			i++;
		} else if (i < len && s[i] == '+') {
			i++;
		}
		int exp = 0;
		int exp_digits = 0;
		while (i < len && s[i] >= '0' && s[i] <= '9') {
			if (exp < 308) {
				exp = exp * 10 + (s[i] - '0');
				if (exp > 308) exp = 308;
			}
			exp_digits = 1;
			i++;
		}
		if (!exp_digits) return 0;
		if (esign > 0) {
			if (exp > 38 && val != 0.0) return 0;
			double factor = 1.0;
			for (int e = 0; e < exp; ++e) factor *= 10.0;
			val *= factor;
		} else {
			if (exp > 308) {
				val = 0.0;
			} else {
				double factor = 1.0;
				for (int e = 0; e < exp; ++e) factor *= 10.0;
				val /= factor;
			}
		}
	}
	while (i < len && xml_is_ws(s[i])) i++;
	if (i != len) return 0;
	double res = val * (double)sign;
	if (!(res == res) || res > 3.4028234e38 || res < -3.4028234e38) return 0;
	*out = (float)res;
	return 1;
}

static uint8_t xml_parse_bool_range(const char *s, size_t len) {
	size_t i = 0u;
	while (i < len && xml_is_ws(s[i])) i++;
	size_t end = len;
	while (end > i && xml_is_ws(s[end - 1u])) end--;
	size_t tlen = end - i;
	if (tlen == 4u && ins_eq_ci_n(s + i, 4u, "true")) return 1u;
	if (tlen == 1u && s[i] == '1') return 1u;
	return 0u;
}

static int xml_parse_u32_range(const char *s, size_t len, uint32_t *out) {
	size_t i = 0u;
	while (i < len && xml_is_ws(s[i])) i++;
	if (i >= len) return 0;
	int neg = 0;
	if (s[i] == '-') {
		neg = 1;
		i++;
	}
	uint32_t v = 0u;
	int any = 0;
	while (i < len && s[i] >= '0' && s[i] <= '9') {
		v = v * 10u + (uint32_t)(s[i] - '0');
		any = 1;
		i++;
	}
	if (!any) return 0;
	while (i < len && xml_is_ws(s[i])) i++;
	if (i != len) return 0;
	*out = neg ? (0u - v) : v;
	return 1;
}

static int xml_get_attr(const char *attrs, size_t attrs_len, const char *key, const char **val_out,
                        size_t *val_len_out) {
	size_t klen = strlen(key);
	size_t i = 0u;
	while (i < attrs_len) {
		while (i < attrs_len && xml_is_ws(attrs[i])) i++;
		size_t ks = i;
		while (i < attrs_len && attrs[i] != '=' && !xml_is_ws(attrs[i])) i++;
		size_t ke = i;
		while (i < attrs_len && xml_is_ws(attrs[i])) i++;
		if (i >= attrs_len || attrs[i] != '=') break;
		i++;
		while (i < attrs_len && xml_is_ws(attrs[i])) i++;
		if (i >= attrs_len) break;
		char q = attrs[i];
		if (q != '"' && q != '\'') break;
		i++;
		size_t vs = i;
		while (i < attrs_len && attrs[i] != q) i++;
		size_t ve = i;
		if (i < attrs_len) i++;
		if (ke - ks == klen && memcmp(attrs + ks, key, klen) == 0) {
			*val_out = attrs + vs;
			*val_len_out = ve - vs;
			return 1;
		}
	}
	return 0;
}

static size_t xml_append_utf8(char *dst, size_t cap, size_t o, uint32_t cp) {
	if (cp == 0u || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
		return o;
	}
	if (cp <= 0x7Fu) {
		if (o + 1u < cap) dst[o++] = (char)cp;
	} else if (cp <= 0x7FFu) {
		if (o + 2u < cap) {
			dst[o++] = (char)(0xC0u | (cp >> 6));
			dst[o++] = (char)(0x80u | (cp & 0x3Fu));
		}
	} else if (cp <= 0xFFFFu) {
		if (o + 3u < cap) {
			dst[o++] = (char)(0xE0u | (cp >> 12));
			dst[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
			dst[o++] = (char)(0x80u | (cp & 0x3Fu));
		}
	} else {
		if (o + 4u < cap) {
			dst[o++] = (char)(0xF0u | (cp >> 18));
			dst[o++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
			dst[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
			dst[o++] = (char)(0x80u | (cp & 0x3Fu));
		}
	}
	return o;
}

static size_t xml_unescape(char *dst, size_t cap, const char *src, size_t len) {
	if (!dst || cap == 0u) return 0u;
	size_t o = 0u;
	for (size_t i = 0u; i < len && o + 1u < cap;) {
		if (src[i] == '&') {
			if (len - i >= 5u && memcmp(src + i, "&amp;", 5u) == 0) {
				dst[o++] = '&';
				i += 5u;
				continue;
			}
			if (len - i >= 4u && memcmp(src + i, "&lt;", 4u) == 0) {
				dst[o++] = '<';
				i += 4u;
				continue;
			}
			if (len - i >= 4u && memcmp(src + i, "&gt;", 4u) == 0) {
				dst[o++] = '>';
				i += 4u;
				continue;
			}
			if (len - i >= 6u && memcmp(src + i, "&quot;", 6u) == 0) {
				dst[o++] = '"';
				i += 6u;
				continue;
			}
			if (len - i >= 6u && memcmp(src + i, "&apos;", 6u) == 0) {
				dst[o++] = '\'';
				i += 6u;
				continue;
			}
			if (len - i >= 4u && src[i + 1u] == '#') {
				size_t j = i + 2u;
				int is_hex = 0;
				if (j < len && (src[j] == 'x' || src[j] == 'X')) {
					is_hex = 1;
					j++;
				}
				uint32_t cp = 0u;
				int digits = 0;
				while (j < len && src[j] != ';') {
					char c = src[j];
					uint32_t d = 0u;
					if (c >= '0' && c <= '9') {
						d = (uint32_t)(c - '0');
					} else if (is_hex && c >= 'a' && c <= 'f') {
						d = (uint32_t)(c - 'a' + 10);
					} else if (is_hex && c >= 'A' && c <= 'F') {
						d = (uint32_t)(c - 'A' + 10);
					} else {
						digits = -1;
						break;
					}
					if (cp <= 0x10FFFFu) {
						cp = is_hex ? (cp * 16u + d) : (cp * 10u + d);
					}
					digits++;
					j++;
				}
				if (digits > 0 && j < len && src[j] == ';' && cp > 0u && cp <= 0x10FFFFu &&
				    !(cp >= 0xD800u && cp <= 0xDFFFu)) {
					o = xml_append_utf8(dst, cap, o, cp);
					i = j + 1u;
					continue;
				}
			}
		}
		dst[o++] = src[i++];
	}
	dst[o] = '\0';
	return o;
}

static size_t xml_read_text(const char *s, size_t n, size_t *pos, char *dst, size_t cap, int unescape) {
	size_t o = 0u;
	while (*pos < n) {
		if (s[*pos] == '<') {
			if (n - *pos >= 4u && memcmp(s + *pos, "<!--", 4u) == 0) {
				*pos += 4u;
				while (n - *pos >= 3u && memcmp(s + *pos, "-->", 3u) != 0) (*pos)++;
				*pos = (n - *pos >= 3u) ? *pos + 3u : n;
				continue;
			}
			if (n - *pos >= 9u && memcmp(s + *pos, "<![CDATA[", 9u) == 0) {
				*pos += 9u;
				size_t cs = *pos;
				while (n - *pos >= 3u && memcmp(s + *pos, "]]>", 3u) != 0) (*pos)++;
				size_t clen = *pos - cs;
				if (dst && cap > 0u && o + 1u < cap) {
					size_t take = (clen < (cap - 1u - o)) ? clen : (cap - 1u - o);
					if (take > 0u) memcpy(dst + o, s + cs, take);
					o += take;
				}
				*pos = (n - *pos >= 3u) ? *pos + 3u : n;
				continue;
			}
			break;
		}
		size_t ts = *pos;
		while (*pos < n && s[*pos] != '<') (*pos)++;
		size_t tlen = *pos - ts;
		if (dst && cap > 0u && o + 1u < cap) {
			if (unescape) {
				o += xml_unescape(dst + o, cap - o, s + ts, tlen);
			} else {
				size_t take = (tlen < (cap - 1u - o)) ? tlen : (cap - 1u - o);
				if (take > 0u) memcpy(dst + o, s + ts, take);
				o += take;
			}
		}
	}
	if (dst && cap > 0u) dst[o] = '\0';
	return o;
}

static void xml_skip_to_tag_end(const char *s, size_t len, size_t *pos) {
	char in_quote = 0;
	while (*pos < len) {
		char c = s[*pos];
		if (in_quote) {
			if (c == in_quote) in_quote = 0;
		} else if (c == '"' || c == '\'') {
			in_quote = c;
		} else if (c == '>') {
			(*pos)++;
			return;
		}
		(*pos)++;
	}
}

static int parse_rbxmx(InsCtx *ic, const uint8_t *data, uint32_t len) {
	const char *s = (const char *)data;
	size_t n = (size_t)len;
	size_t pos = skip_xml_bom_and_ws(data, len);

	int32_t stack[INS_XML_DEPTH];
	uint32_t depth = 0u;
	uint32_t overflow_depth = 0u;
	int32_t next_ref = 1;
	int in_props = 0;

	/* Current property context inside <Properties> */
	char prop_tag[32];
	char prop_name[48];
	int prop_active = 0;
	int prop_nested_cframe = 0;
	float vec_x = 0.0f, vec_y = 0.0f, vec_z = 0.0f;
	float col_r = 0.0f, col_g = 0.0f, col_b = 0.0f;
	float rot_m[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
	int saw_x = 0, saw_y = 0, saw_z = 0;
	int saw_r = 0, saw_g = 0, saw_b = 0;
	int saw_rot = 0;
	prop_tag[0] = '\0';
	prop_name[0] = '\0';

	while (pos < n) {
		if (s[pos] != '<') {
			pos++;
			continue;
		}
		if (n - pos >= 4u && memcmp(s + pos, "<!--", 4u) == 0) {
			pos += 4u;
			while (n - pos >= 3u && memcmp(s + pos, "-->", 3u) != 0) pos++;
			pos = (n - pos >= 3u) ? pos + 3u : n;
			continue;
		}
		if (n - pos >= 9u && memcmp(s + pos, "<![CDATA[", 9u) == 0) {
			pos += 9u;
			while (n - pos >= 3u && memcmp(s + pos, "]]>", 3u) != 0) pos++;
			pos = (n - pos >= 3u) ? pos + 3u : n;
			continue;
		}
		if (pos + 1u < n && (s[pos + 1u] == '?' || s[pos + 1u] == '!')) {
			xml_skip_to_tag_end(s, n, &pos);
			continue;
		}

		pos++; /* skip '<' */
		int is_close = 0;
		if (pos < n && s[pos] == '/') {
			is_close = 1;
			pos++;
		}
		size_t ts = pos;
		while (pos < n && !xml_is_ws(s[pos]) && s[pos] != '>' && s[pos] != '/') pos++;
		size_t tlen = pos - ts;
		const char *tag = s + ts;

		size_t as = pos;
		int self_close = 0;
		char in_quote = 0;
		while (pos < n) {
			char c = s[pos];
			if (in_quote) {
				if (c == in_quote) in_quote = 0;
			} else if (c == '"' || c == '\'') {
				in_quote = c;
			} else if (c == '>') {
				break;
			}
			pos++;
		}
		size_t ae = pos;
		if (ae > as && s[ae - 1u] == '/') {
			self_close = 1;
			ae--;
		}
		if (pos < n) pos++; /* skip '>' */

		if (is_close) {
			if (ins_eq_n(tag, tlen, "Item")) {
				if (overflow_depth > 0u) {
					overflow_depth--;
				} else if (depth > 0u) {
					depth--;
				}
				in_props = 0;
				prop_active = 0;
			} else if (ins_eq_n(tag, tlen, "Properties")) {
				in_props = 0;
				prop_active = 0;
				prop_nested_cframe = 0;
			} else if (in_props && prop_active && prop_nested_cframe && ins_eq_n(tag, tlen, "CFrame")) {
				prop_nested_cframe = 0;
			} else if (in_props && prop_active && ins_eq_n(tag, tlen, prop_tag)) {
				InsNode *cur = (overflow_depth == 0u && depth > 0u && stack[depth - 1u] >= 0)
				                   ? &ic->nodes[stack[depth - 1u]]
				                   : NULL;
				if (cur) {
					if (ins_eq_n(prop_tag, strlen(prop_tag), "Vector3") &&
					    (ins_eq_ci_n(prop_name, strlen(prop_name), "size") ||
					     (ins_eq_n(prop_name, strlen(prop_name), "InitialSize") && !cur->has_size)) &&
					    saw_x && saw_y && saw_z) {
						if (ins_is_sane_float(vec_x) && ins_is_sane_float(vec_y) && ins_is_sane_float(vec_z) &&
						    vec_x > 0.0f && vec_y > 0.0f && vec_z > 0.0f) {
							cur->sx = vec_x;
							cur->sy = vec_y;
							cur->sz = vec_z;
							cur->has_size = 1u;
						}
					} else if (ins_eq_n(prop_tag, strlen(prop_tag), "Vector3") &&
					           ins_eq_n(prop_name, strlen(prop_name), "Position") && !cur->has_pos && saw_x && saw_y &&
					           saw_z) {
						if (ins_is_sane_float(vec_x) && ins_is_sane_float(vec_y) && ins_is_sane_float(vec_z)) {
							cur->x = vec_x;
							cur->y = vec_y;
							cur->z = vec_z;
							cur->has_pos = 1u;
						}
					} else if (ins_eq_n(prop_tag, strlen(prop_tag), "Vector3") &&
					           ins_eq_n(prop_name, strlen(prop_name), "Orientation") && !cur->has_rot && saw_x &&
					           saw_y && saw_z) {
						if (ins_is_sane_float(vec_x) && ins_is_sane_float(vec_y) && ins_is_sane_float(vec_z)) {
							cur->rx = vec_x;
							cur->ry = vec_y;
							cur->rz = vec_z;
							cur->has_rot = 1u;
						}
					} else if ((ins_eq_n(prop_tag, strlen(prop_tag), "CoordinateFrame") &&
					            ins_eq_n(prop_name, strlen(prop_name), "CFrame")) ||
					           (ins_eq_n(prop_tag, strlen(prop_tag), "OptionalCoordinateFrame") &&
					            ins_eq_n(prop_name, strlen(prop_name), "WorldPivotData") && !cur->has_pos)) {
						if (saw_x && saw_y && saw_z && ins_is_sane_float(vec_x) && ins_is_sane_float(vec_y) &&
						    ins_is_sane_float(vec_z)) {
							cur->x = vec_x;
							cur->y = vec_y;
							cur->z = vec_z;
							cur->has_pos = 1u;
						}
						if (saw_rot) {
							int sane = 1;
							for (uint32_t k = 0u; k < 9u; ++k) {
								if (!ins_is_sane_float(rot_m[k])) {
									sane = 0;
									break;
								}
							}
							if (sane) {
								mat3_to_yxz_deg(rot_m[0], rot_m[1], rot_m[2], rot_m[3], rot_m[4], rot_m[5], rot_m[6],
								                rot_m[7], rot_m[8], &cur->rx, &cur->ry, &cur->rz);
								cur->has_rot = 1u;
							}
						}
					} else if (ins_eq_n(prop_tag, strlen(prop_tag), "Color3") &&
					           (ins_eq_n(prop_name, strlen(prop_name), "Color") ||
					            ins_eq_n(prop_name, strlen(prop_name), "Color3")) &&
					           saw_r && saw_g && saw_b) {
						cur->r = clamp_u8_f(col_r);
						cur->g = clamp_u8_f(col_g);
						cur->b = clamp_u8_f(col_b);
						cur->has_color = 1u;
					}
				}
				prop_active = 0;
				prop_nested_cframe = 0;
			}
			continue;
		}

		if (ins_eq_n(tag, tlen, "Item")) {
			const char *cls = NULL;
			size_t cls_len = 0u;
			if (overflow_depth > 0u || depth >= INS_XML_DEPTH) {
				if (!self_close) overflow_depth++;
				ic->truncated = 1u;
				continue;
			}
			if (xml_get_attr(s + as, ae - as, "class", &cls, &cls_len)) {
				int32_t idx = -1;
				if (ic->class_count == 0u && ic->node_count < INS_MAX_NODES) {
					idx = (int32_t)ic->node_count;
					InsNode *nd = &ic->nodes[ic->node_count++];
					init_node_defaults(nd, next_ref++, cls, cls_len);
					ins_ref_hash_insert(ic, nd->ref, (uint32_t)idx);
					if (strcmp(nd->class_name, "Sky") == 0) {
						ic->sky.present = 1u;
					}
					if (depth > 0u && stack[depth - 1u] >= 0) {
						nd->parent_ref = ic->nodes[stack[depth - 1u]].ref;
					}
				} else {
					ic->truncated = 1u;
				}
				if (!self_close) {
					stack[depth++] = idx;
				}
			} else if (!self_close) {
				stack[depth++] = -1;
			}
			continue;
		}

		if (ins_eq_n(tag, tlen, "Properties")) {
			in_props = (self_close || overflow_depth > 0u) ? 0 : 1;
			prop_active = 0;
			continue;
		}

		if (!in_props || overflow_depth > 0u || depth == 0u || stack[depth - 1u] < 0) continue;
		InsNode *cur = &ic->nodes[stack[depth - 1u]];

		if (!prop_active) {
			const char *pn = NULL;
			size_t pn_len = 0u;
			if (!xml_get_attr(s + as, ae - as, "name", &pn, &pn_len)) continue;

			if (ins_eq_n(tag, tlen, "Vector3") || ins_eq_n(tag, tlen, "CoordinateFrame") ||
			    ins_eq_n(tag, tlen, "OptionalCoordinateFrame") || ins_eq_n(tag, tlen, "Color3") ||
			    ins_eq_n(tag, tlen, "Content") || ins_eq_n(tag, tlen, "ContentId")) {
				if (!self_close) {
					/* Legacy XML <Color3 name="Color">4288914085</Color3> packed ARGB uint32. */
					if (ins_eq_n(tag, tlen, "Color3") &&
					    (ins_eq_n(pn, pn_len, "Color") || ins_eq_n(pn, pn_len, "Color3"))) {
						size_t peek = pos;
						while (peek < n && xml_is_ws(s[peek])) peek++;
						if (peek < n && s[peek] >= '0' && s[peek] <= '9') {
							char cbuf[32];
							size_t clen = xml_read_text(s, n, &pos, cbuf, sizeof(cbuf), 1);
							uint32_t argb = 0u;
							if (xml_parse_u32_range(cbuf, clen, &argb)) {
								cur->r = (uint8_t)((argb >> 16) & 0xFFu);
								cur->g = (uint8_t)((argb >> 8) & 0xFFu);
								cur->b = (uint8_t)(argb & 0xFFu);
								cur->has_color = 1u;
							}
							continue;
						}
					}
					ins_copy_n(prop_tag, sizeof(prop_tag), tag, tlen);
					ins_copy_n(prop_name, sizeof(prop_name), pn, pn_len);
					prop_active = 1;
					saw_x = saw_y = saw_z = 0;
					saw_r = saw_g = saw_b = 0;
					saw_rot = 0;
					vec_x = vec_y = vec_z = 0.0f;
					col_r = col_g = col_b = 0.0f;
					rot_m[0] = 1.0f;
					rot_m[1] = 0.0f;
					rot_m[2] = 0.0f;
					rot_m[3] = 0.0f;
					rot_m[4] = 1.0f;
					rot_m[5] = 0.0f;
					rot_m[6] = 0.0f;
					rot_m[7] = 0.0f;
					rot_m[8] = 1.0f;
				}
				continue;
			}

			if (self_close) continue;
			if (ins_eq_n(tag, tlen, "string") && ins_eq_n(pn, pn_len, "Name")) {
				(void)xml_read_text(s, n, &pos, cur->name, INS_NAME_LEN, 1);
			} else if (strcmp(cur->class_name, "Sky") == 0 && ins_eq_n(tag, tlen, "string")) {
				char url_buf[INS_SKY_URL_LEN];
				size_t ulen = xml_read_text(s, n, &pos, url_buf, INS_SKY_URL_LEN, 1);
				ins_sky_set_url(&ic->sky, pn, pn_len, url_buf, ulen);
			} else {
				char val_buf[64];
				size_t vlen = xml_read_text(s, n, &pos, val_buf, sizeof(val_buf), 1);
				const char *val = val_buf;
				if (strcmp(cur->class_name, "Sky") == 0 && ins_eq_n(tag, tlen, "bool") &&
				    ins_eq_n(pn, pn_len, "CelestialBodiesShown")) {
					ic->sky.celestial_shown = xml_parse_bool_range(val, vlen);
				} else if (strcmp(cur->class_name, "Sky") == 0 && ins_eq_n(tag, tlen, "int") &&
				           ins_eq_n(pn, pn_len, "StarCount")) {
					uint32_t sc = 0u;
					if (xml_parse_u32_range(val, vlen, &sc)) {
						ic->sky.star_count = (int32_t)sc;
					}
				} else if (ins_eq_n(tag, tlen, "bool") && ins_eq_n(pn, pn_len, "Anchored")) {
					cur->anchored = xml_parse_bool_range(val, vlen);
				} else if (ins_eq_n(tag, tlen, "bool") && ins_eq_n(pn, pn_len, "CanCollide")) {
					cur->can_collide = xml_parse_bool_range(val, vlen);
				} else if ((ins_eq_n(tag, tlen, "float") || ins_eq_n(tag, tlen, "double")) &&
				           ins_eq_n(pn, pn_len, "Transparency")) {
					float tr = 0.0f;
					if (xml_parse_float_range(val, vlen, &tr)) {
						if (!(tr == tr) || tr < 0.0f) tr = 0.0f;
						if (tr > 1.0f) tr = 1.0f;
						cur->transparency = tr;
					}
				} else if ((ins_eq_n(tag, tlen, "token") || ins_eq_n(tag, tlen, "int") ||
				            ins_eq_n(tag, tlen, "string")) &&
				           ins_eq_n(pn, pn_len, "Material")) {
					uint32_t mid = 0u;
					if (xml_parse_u32_range(val, vlen, &mid)) {
						cur->material = material_id_to_name(mid);
					} else {
						const char *mname = material_name_canonical(val, vlen);
						if (mname) cur->material = mname;
					}
				} else if ((ins_eq_n(tag, tlen, "int") || ins_eq_n(tag, tlen, "BrickColor")) &&
				           ins_eq_ci_n(pn, pn_len, "brickcolor")) {
					uint32_t bc = 0u;
					if (!cur->has_color && xml_parse_u32_range(val, vlen, &bc)) {
						brickcolor_to_rgb((int32_t)bc, &cur->r, &cur->g, &cur->b);
					}
				} else if (ins_eq_n(tag, tlen, "Color3uint8") &&
				           (ins_eq_n(pn, pn_len, "Color3uint8") || ins_eq_ci_n(pn, pn_len, "color") ||
				            ins_eq_n(pn, pn_len, "Color3"))) {
					uint32_t argb = 0u;
					if (xml_parse_u32_range(val, vlen, &argb)) {
						cur->r = (uint8_t)((argb >> 16) & 0xFFu);
						cur->g = (uint8_t)((argb >> 8) & 0xFFu);
						cur->b = (uint8_t)(argb & 0xFFu);
						cur->has_color = 1u;
					}
				}
			}
		} else {
			if (self_close) continue;
			if (strcmp(prop_tag, "OptionalCoordinateFrame") == 0 && ins_eq_n(tag, tlen, "CFrame")) {
				prop_nested_cframe = 1;
				continue;
			}
			if (strcmp(prop_tag, "Content") == 0 || strcmp(prop_tag, "ContentId") == 0) {
				if (strcmp(cur->class_name, "Sky") == 0 && (ins_eq_n(tag, tlen, "url") || ins_eq_n(tag, tlen, "uri"))) {
					char url_buf[INS_SKY_URL_LEN];
					size_t ulen = xml_read_text(s, n, &pos, url_buf, INS_SKY_URL_LEN, 1);
					ins_sky_set_url(&ic->sky, prop_name, strlen(prop_name), url_buf, ulen);
				} else {
					(void)xml_read_text(s, n, &pos, NULL, 0u, 0);
				}
				continue;
			}
			char val_buf[64];
			size_t vlen = xml_read_text(s, n, &pos, val_buf, sizeof(val_buf), 1);
			float fv = 0.0f;
			if (!xml_parse_float_range(val_buf, vlen, &fv)) continue;
			if (ins_eq_n(tag, tlen, "X") || ins_eq_n(tag, tlen, "x")) {
				vec_x = fv;
				saw_x = 1;
			} else if (ins_eq_n(tag, tlen, "Y") || ins_eq_n(tag, tlen, "y")) {
				vec_y = fv;
				saw_y = 1;
			} else if (ins_eq_n(tag, tlen, "Z") || ins_eq_n(tag, tlen, "z")) {
				vec_z = fv;
				saw_z = 1;
			} else if (ins_eq_n(tag, tlen, "R") || ins_eq_n(tag, tlen, "r")) {
				col_r = fv;
				saw_r = 1;
			} else if (ins_eq_n(tag, tlen, "G") || ins_eq_n(tag, tlen, "g")) {
				col_g = fv;
				saw_g = 1;
			} else if (ins_eq_n(tag, tlen, "B") || ins_eq_n(tag, tlen, "b")) {
				col_b = fv;
				saw_b = 1;
			} else if (ins_eq_n(tag, tlen, "R00")) {
				rot_m[0] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R01")) {
				rot_m[1] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R02")) {
				rot_m[2] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R10")) {
				rot_m[3] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R11")) {
				rot_m[4] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R12")) {
				rot_m[5] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R20")) {
				rot_m[6] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R21")) {
				rot_m[7] = fv;
				saw_rot = 1;
			} else if (ins_eq_n(tag, tlen, "R22")) {
				rot_m[8] = fv;
				saw_rot = 1;
			}
		}
	}
	return (ic->node_count > 0u) ? 1 : 0;
}

/* ---- Exported entry point ---- */
uint32_t rbx_studio_wasm_insert_rbxm(const uint8_t *data, uint32_t len, float drop_x, float drop_y, float drop_z) {
	if (!rbx_wasm_host_is_initialized()) {
		(void)rbx_studio_wasm_init();
	}
	rbx_wasm_host_set_last_error("");
	rbx_rbxm_reset_skybox();

	if (!data || len < 8u) {
		rbx_wasm_host_set_last_error("Empty or truncated RBXM/RBXMX buffer");
		return 0u;
	}

	memset(&g_ins, 0, sizeof(g_ins));
	ins_sky_init_defaults(&g_ins.sky);

	if (memcmp(data, HW_RBXM_MAGIC, HW_RBXM_MAGIC_LEN) == 0) {
		InsMemStream ms = {data, len, 0u};
		hw_serializer_stream_t stream = {
		    .ctx = &ms,
		    .read = ins_ms_read,
		    .seek_set = ins_ms_seek_set,
		    .clear_error = ins_ms_clear,
		};
		hw_binary_callbacks_t cb = {
		    .ctx = &g_ins,
		    .decompress_zstd = rbx_zstd_decompress,
		    .decompress_lz4 = rbx_lz4_decompress,
		    .on_meta = NULL,
		    .on_inst = ins_on_inst,
		    .on_prop = ins_on_prop,
		    .on_prnt = ins_on_prnt,
		    .on_sign = NULL,
		    .on_sstr = NULL,
		    .load_xml = NULL,
		};
		hw_serializer_error_t err;
		memset(&err, 0, sizeof(err));
		if (!hw_serializer_binary_deserialize(&stream, &cb, &err)) {
			rbx_wasm_host_set_last_error(err.has_error ? err.message : "Failed to parse binary RBXM");
			return 0u;
		}
	} else if (is_xml_buffer(data, len)) {
		if (!parse_rbxmx(&g_ins, data, len)) {
			rbx_wasm_host_set_last_error("No instances found in RBXMX");
			return 0u;
		}
	} else {
		rbx_wasm_host_set_last_error("Unrecognized model format (expected RBXM or RBXMX)");
		return 0u;
	}

	if (g_ins.node_count == 0u) {
		rbx_wasm_host_set_last_error("Model contained no instances");
		return 0u;
	}

	ins_break_parent_cycles(&g_ins);

	if (rbx_ui_driver_part_capacity_left() == 0u) {
		rbx_wasm_host_set_last_error("Scene instance limit reached (4096)");
		return 0u;
	}

	/* Compute bounding box across parsed part nodes. */
	uint8_t has_bb = 0u;
	float min_x = 0.0f, min_y = 0.0f, min_z = 0.0f;
	float max_x = 0.0f, max_y = 0.0f, max_z = 0.0f;
	for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
		const InsNode *nd = &g_ins.nodes[i];
		if (!is_part_class(nd->class_name)) continue;
		float hx = nd->sx * 0.5f;
		float hy = nd->sy * 0.5f;
		float hz = nd->sz * 0.5f;
		float lx = nd->x - hx, rx = nd->x + hx;
		float ly = nd->y - hy, ry = nd->y + hy;
		float lz = nd->z - hz, rz = nd->z + hz;
		if (!has_bb) {
			min_x = lx;
			max_x = rx;
			min_y = ly;
			max_y = ry;
			min_z = lz;
			max_z = rz;
			has_bb = 1u;
		} else {
			if (lx < min_x) min_x = lx;
			if (rx > max_x) max_x = rx;
			if (ly < min_y) min_y = ly;
			if (ry > max_y) max_y = ry;
			if (lz < min_z) min_z = lz;
			if (rz > max_z) max_z = rz;
		}
	}

	if (!ins_is_sane_float(drop_x)) drop_x = 0.0f;
	if (!ins_is_sane_float(drop_y)) drop_y = 0.0f;
	if (!ins_is_sane_float(drop_z)) drop_z = 0.0f;

	float off_x = 0.0f, off_y = 0.0f, off_z = 0.0f;
	if (has_bb) {
		off_x = drop_x - (min_x + max_x) * 0.5f;
		off_y = drop_y - min_y;
		off_z = drop_z - (min_z + max_z) * 0.5f;
	}

	rbx_ui_driver_push_undo();

	/* Topological insertion: parents before children; roots use smart service parenting. */
	uint32_t root_id = 0u;
	uint32_t inserted = 0u;

	for (uint32_t pass = 0u; pass < g_ins.node_count && inserted < g_ins.node_count; ++pass) {
		uint32_t progress = 0u;
		for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
			InsNode *nd = &g_ins.nodes[i];
			if (nd->inserted_id != 0u) continue;

			uint8_t is_root = 1u;
			uint32_t pid = ID_WORKSPACE;
			if (nd->parent_ref >= 0) {
				InsNode *par = find_node_by_ref(&g_ins, nd->parent_ref);
				if (par) {
					if (par->inserted_id == 0u) continue; /* wait for parent */
					pid = par->inserted_id;
					is_root = 0u;
				}
			}
			if (is_root) {
				pid = root_service_parent_for_class(nd->class_name);
			}
			float px = is_part_class(nd->class_name) ? (nd->x + off_x) : drop_x;
			float py = is_part_class(nd->class_name) ? (nd->y + off_y) : drop_y;
			float pz = is_part_class(nd->class_name) ? (nd->z + off_z) : drop_z;
			uint32_t id = rbx_ui_driver_add_node(pid, nd->name, nd->class_name, px, py, pz, nd->sx, nd->sy, nd->sz,
			                                     nd->r, nd->g, nd->b, nd->transparency, nd->anchored, nd->can_collide);
			if (!id) {
				g_ins.truncated = 1u;
				inserted = g_ins.node_count;
				break;
			}
			rbx_ui_driver_set_part_props(id, nd->rx, nd->ry, nd->rz, nd->material);
			nd->inserted_id = id;
			inserted++;
			progress++;
			if (root_id == 0u && is_root) {
				root_id = id;
			}
		}
		if (progress == 0u) break;
	}

	/* Insert any remaining true top-level roots using smart service parenting.
	 * Never dump child nodes (parent_ref >= 0) whose parent was skipped/truncated under Workspace. */
	for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
		InsNode *nd = &g_ins.nodes[i];
		if (nd->inserted_id != 0u) continue;
		if (nd->parent_ref >= 0) continue;
		uint32_t pid = root_service_parent_for_class(nd->class_name);
		float px = is_part_class(nd->class_name) ? (nd->x + off_x) : drop_x;
		float py = is_part_class(nd->class_name) ? (nd->y + off_y) : drop_y;
		float pz = is_part_class(nd->class_name) ? (nd->z + off_z) : drop_z;
		uint32_t id = rbx_ui_driver_add_node(pid, nd->name, nd->class_name, px, py, pz, nd->sx, nd->sy, nd->sz, nd->r,
		                                     nd->g, nd->b, nd->transparency, nd->anchored, nd->can_collide);
		if (!id) {
			g_ins.truncated = 1u;
			break;
		}
		rbx_ui_driver_set_part_props(id, nd->rx, nd->ry, nd->rz, nd->material);
		nd->inserted_id = id;
		inserted++;
		if (root_id == 0u) {
			root_id = id;
		}
	}

	if (root_id == 0u) {
		rbx_wasm_host_set_last_error("Failed to insert any instances into Workspace");
		return 0u;
	}

	ins_build_skybox_json(&g_ins.sky);
	rbx_ui_driver_select(root_id);
	rbx_ui_driver_set_dirty();
	return root_id;
}

bool rbx_rbxm_parse_xml_stats(const uint8_t *data, uint32_t len, uint32_t *out_instances, uint32_t *out_parts,
                              uint32_t *out_classes, uint32_t *out_parents, hw_serializer_error_t *err) {
	if (!data || len == 0u) {
		if (err) {
			err->has_error = true;
			snprintf(err->message, sizeof(err->message), "Empty XML buffer");
		}
		return false;
	}
	memset(&g_ins, 0, sizeof(g_ins));
	if (!parse_rbxmx(&g_ins, data, len)) {
		if (err) {
			err->has_error = true;
			snprintf(err->message, sizeof(err->message), "No instances found in XML");
		}
		return false;
	}
	uint32_t parts = 0u;
	uint32_t parents = 0u;
	uint32_t unique_classes = 0u;
	for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
		const InsNode *nd = &g_ins.nodes[i];
		if (is_part_class(nd->class_name)) {
			parts++;
		}
		if (nd->parent_ref >= 0) {
			parents++;
		}
		uint8_t seen = 0u;
		for (uint32_t j = 0u; j < i; ++j) {
			if (strcmp(g_ins.nodes[j].class_name, nd->class_name) == 0) {
				seen = 1u;
				break;
			}
		}
		if (!seen) {
			unique_classes++;
		}
	}
	if (out_instances) *out_instances = g_ins.node_count;
	if (out_parts) *out_parts = parts;
	if (out_classes) *out_classes = unique_classes;
	if (out_parents) *out_parents = parents;
	return true;
}

uint32_t rbx_rbxm_load_place(const uint8_t *data, uint32_t len) {
	if (!rbx_wasm_host_is_initialized()) {
		(void)rbx_studio_wasm_init();
	}
	if (!data || len < 8u) {
		return 0u;
	}

	rbx_rbxm_reset_skybox();
	memset(&g_ins, 0, sizeof(g_ins));
	ins_sky_init_defaults(&g_ins.sky);

	if (memcmp(data, HW_RBXM_MAGIC, HW_RBXM_MAGIC_LEN) == 0) {
		InsMemStream ms = {data, len, 0u};
		hw_serializer_stream_t stream = {
		    .ctx = &ms,
		    .read = ins_ms_read,
		    .seek_set = ins_ms_seek_set,
		    .clear_error = ins_ms_clear,
		};
		hw_binary_callbacks_t cb = {
		    .ctx = &g_ins,
		    .decompress_zstd = rbx_zstd_decompress,
		    .decompress_lz4 = rbx_lz4_decompress,
		    .on_meta = NULL,
		    .on_inst = ins_on_inst,
		    .on_prop = ins_on_prop,
		    .on_prnt = ins_on_prnt,
		    .on_sign = NULL,
		    .on_sstr = NULL,
		    .load_xml = NULL,
		};
		hw_serializer_error_t err;
		memset(&err, 0, sizeof(err));
		if (!hw_serializer_binary_deserialize(&stream, &cb, &err)) {
			return 0u;
		}
	} else if (is_xml_buffer(data, len)) {
		if (!parse_rbxmx(&g_ins, data, len)) {
			return 0u;
		}
	} else {
		return 0u;
	}

	if (g_ins.node_count == 0u) {
		return 0u;
	}

	ins_break_parent_cycles(&g_ins);
	rbx_ui_driver_clear_scene();

	/* First pass: if the file contains DataModel services, map them onto existing IDs and skip internal services. */
	uint8_t has_services = 0u;
	for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
		const InsNode *nd = &g_ins.nodes[i];
		if (nd->parent_ref < 0 && rbx_ui_driver_service_id(nd->class_name) != 0u) {
			has_services = 1u;
			break;
		}
	}
	if (has_services) {
		for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
			InsNode *nd = &g_ins.nodes[i];
			if (nd->parent_ref < 0) {
				uint32_t svc_id = rbx_ui_driver_service_id(nd->class_name);
				if (svc_id != 0u) {
					nd->inserted_id = svc_id;
				} else if (is_priority_class(nd->class_name)) {
					/* Keep top-level non-service geometry/models/skyboxes if present alongside services. */
					nd->inserted_id = 0u;
				} else {
					nd->inserted_id = INS_SKIP_ID;
				}
			}
		}
	}

	/* Pass 1: priority geometry (BasePart, Model, Folder, SpawnLocation, etc.) before non-visual leaf nodes. */
	uint32_t inserted = 0u;
	for (uint32_t tier = 0u; tier < 2u; ++tier) {
		for (uint32_t pass = 0u; pass < g_ins.node_count; ++pass) {
			uint32_t progress = 0u;
			uint8_t full = 0u;
			for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
				InsNode *nd = &g_ins.nodes[i];
				if (nd->inserted_id != 0u) continue;
				if (tier == 0u && !is_priority_class(nd->class_name)) continue;

				uint32_t pid = (nd->parent_ref < 0) ? root_service_parent_for_class(nd->class_name) : ID_WORKSPACE;
				if (nd->parent_ref >= 0) {
					InsNode *par = find_node_by_ref(&g_ins, nd->parent_ref);
					if (par) {
						if (par->inserted_id == 0u) {
							/* In priority tier, wait only for another priority parent; otherwise attach to Workspace.
							 */
							if (tier == 0u && !is_priority_class(par->class_name)) {
								pid = ID_WORKSPACE;
							} else {
								continue;
							}
						} else if (par->inserted_id == INS_SKIP_ID) {
							nd->inserted_id = INS_SKIP_ID;
							progress++;
							continue;
						} else {
							pid = par->inserted_id;
						}
					}
				}

				/* Skip duplicate Camera/Terrain shells under Workspace. */
				if (pid == ID_WORKSPACE) {
					if (strcmp(nd->class_name, "Camera") == 0) {
						nd->inserted_id = ID_CAMERA;
						progress++;
						continue;
					}
					if (strcmp(nd->class_name, "Terrain") == 0) {
						nd->inserted_id = ID_TERRAIN;
						progress++;
						continue;
					}
				}

				/* Skip leaf joint connectors and in tier 1 skip non-visual leaves if capacity is tight. */
				if (is_skipped_joint_class(nd->class_name)) {
					nd->inserted_id = INS_SKIP_ID;
					progress++;
					continue;
				}
				if (tier == 1u && is_nonvisual_leaf_class(nd->class_name) &&
				    rbx_ui_driver_part_capacity_left() <= 64u) {
					nd->inserted_id = INS_SKIP_ID;
					progress++;
					continue;
				}

				uint32_t id = rbx_ui_driver_add_node(pid, nd->name, nd->class_name, nd->x, nd->y, nd->z, nd->sx, nd->sy,
				                                     nd->sz, nd->r, nd->g, nd->b, nd->transparency, nd->anchored,
				                                     nd->can_collide);
				if (!id) {
					g_ins.truncated = 1u;
					full = 1u;
					break;
				}
				rbx_ui_driver_set_part_props(id, nd->rx, nd->ry, nd->rz, nd->material);
				nd->inserted_id = id;
				inserted++;
				progress++;
			}
			if (full || progress == 0u) break;
		}
	}

	/* Insert any remaining true top-level roots using smart service parenting.
	 * Never dump child nodes (parent_ref >= 0) whose parent was skipped/truncated under Workspace. */
	if (!g_ins.truncated) {
		for (uint32_t tier = 0u; tier < 2u; ++tier) {
			for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
				InsNode *nd = &g_ins.nodes[i];
				if (nd->inserted_id != 0u) continue;
				if (nd->parent_ref >= 0) continue;
				if (tier == 0u && !is_priority_class(nd->class_name)) continue;
				if (strcmp(nd->class_name, "Camera") == 0 || strcmp(nd->class_name, "Terrain") == 0 ||
				    is_skipped_joint_class(nd->class_name)) {
					continue;
				}
				uint32_t pid = root_service_parent_for_class(nd->class_name);
				uint32_t id = rbx_ui_driver_add_node(pid, nd->name, nd->class_name, nd->x, nd->y, nd->z, nd->sx, nd->sy,
				                                     nd->sz, nd->r, nd->g, nd->b, nd->transparency, nd->anchored,
				                                     nd->can_collide);
				if (!id) {
					g_ins.truncated = 1u;
					break;
				}
				rbx_ui_driver_set_part_props(id, nd->rx, nd->ry, nd->rz, nd->material);
				nd->inserted_id = id;
				inserted++;
			}
		}
	}

	ins_build_skybox_json(&g_ins.sky);
	rbx_ui_driver_select(0u);
	return inserted;
}
