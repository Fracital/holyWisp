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
extern uint32_t rbx_ui_driver_add_node(uint32_t parent_id, const char *name, const char *class_name,
                                       float x, float y, float z,
                                       float sx, float sy, float sz,
                                       uint8_t r, uint8_t g, uint8_t b,
                                       float transparency,
                                       uint8_t anchored, uint8_t can_collide);
extern void rbx_ui_driver_select(uint32_t id);
extern void rbx_ui_driver_log(const char *msg);
extern void rbx_ui_driver_set_dirty(void);
extern uint32_t rbx_ui_driver_part_capacity_left(void);

/* Freestanding libc provided by wasm_host_api.c */
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern int memcmp(const void *a, const void *b, size_t n);
extern size_t strlen(const char *s);
extern int strcmp(const char *a, const char *b);
extern int snprintf(char *buf, size_t cap, const char *fmt, ...);

/* ---- Limits ---- */
#define INS_MAX_NODES   512u
#define INS_MAX_CLASSES 128u
#define INS_NAME_LEN    48u
#define INS_CLASS_LEN   24u
#define INS_XML_DEPTH   64u
#define ID_WORKSPACE    1u

typedef struct InsNode {
    int32_t ref;
    int32_t parent_ref;
    uint32_t inserted_id;
    char name[INS_NAME_LEN];
    char class_name[INS_CLASS_LEN];
    float x, y, z;
    float sx, sy, sz;
    uint8_t r, g, b;
    float transparency;
    uint8_t anchored;
    uint8_t can_collide;
    uint8_t has_pos;
    uint8_t has_size;
    uint8_t has_color;
} InsNode;

typedef struct InsClassEntry {
    uint32_t class_index;
    uint32_t node_start;
    uint32_t node_count;
} InsClassEntry;

typedef struct InsCtx {
    InsNode nodes[INS_MAX_NODES];
    uint32_t node_count;
    InsClassEntry classes[INS_MAX_CLASSES];
    uint32_t class_count;
    uint8_t seen_zstd;
    uint8_t truncated;
} InsCtx;

/* Static scratch context to avoid blowing the WASM stack. */
static InsCtx g_ins;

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
        {157, 255, 246, 123},  {158, 225, 164, 194},  {192, 105, 64, 40},    {194, 163, 162, 165},
        {199, 99, 95, 98},     {208, 229, 228, 223},  {217, 124, 92, 70},    {226, 253, 234, 141},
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
    for (uint32_t i = 0u; i < count; ++i) {
        if ((int32_t)k_palette[i].id == id) {
            *r = k_palette[i].r;
            *g = k_palette[i].g;
            *b = k_palette[i].b;
            return;
        }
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
    return (strcmp(cls, "Part") == 0 ||
            strcmp(cls, "WedgePart") == 0 ||
            strcmp(cls, "CornerWedgePart") == 0 ||
            strcmp(cls, "TrussPart") == 0 ||
            strcmp(cls, "MeshPart") == 0 ||
            strcmp(cls, "SpawnLocation") == 0 ||
            strcmp(cls, "Seat") == 0 ||
            strcmp(cls, "VehicleSeat") == 0 ||
            strcmp(cls, "UnionOperation") == 0 ||
            strcmp(cls, "NegateOperation") == 0) ? 1u : 0u;
}

static void init_node_defaults(InsNode *n, int32_t ref, const char *cls, size_t cls_len) {
    memset(n, 0, sizeof(*n));
    n->ref = ref;
    n->parent_ref = -1;
    ins_copy_n(n->class_name, INS_CLASS_LEN, cls, cls_len);
    ins_copy_n(n->name, INS_NAME_LEN, cls, cls_len);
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
    if (v < 0.0f) return 0u;
    if (v > 1.0f) return 255u;
    return (uint8_t)(v * 255.0f + 0.5f);
}

/* ---- Freestanding LZ4 block decompressor ---- */
static size_t rbx_lz4_decompress(void *ctx, const uint8_t *src, size_t src_len,
                                 uint8_t *dst, size_t dst_len) {
    (void)ctx;
    size_t sp = 0u;
    size_t dp = 0u;
    while (sp < src_len) {
        uint8_t token = src[sp++];
        size_t lit_len = (size_t)(token >> 4);
        if (lit_len == 15u) {
            uint8_t b;
            do {
                if (sp >= src_len) return 0u;
                b = src[sp++];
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
        if ((token & 0x0Fu) == 15u) {
            uint8_t b;
            do {
                if (sp >= src_len) return 0u;
                b = src[sp++];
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

static size_t rbx_zstd_reject(void *ctx, const uint8_t *src, size_t src_len,
                              uint8_t *dst, size_t dst_len) {
    (void)src; (void)src_len; (void)dst; (void)dst_len;
    InsCtx *ic = (InsCtx *)ctx;
    if (ic) ic->seen_zstd = 1u;
    return 0u;
}

/* ---- Binary RBXM helpers ---- */
static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float read_interleaved_f32(const uint8_t *base, uint32_t count, uint32_t i) {
    uint32_t raw = ((uint32_t)base[i] << 24) |
                   ((uint32_t)base[count + i] << 16) |
                   ((uint32_t)base[2u * count + i] << 8) |
                   (uint32_t)base[3u * count + i];
    uint32_t bits = (raw >> 1) | (raw << 31);
    float v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static uint32_t read_interleaved_u32(const uint8_t *base, uint32_t count, uint32_t i) {
    return ((uint32_t)base[i] << 24) |
           ((uint32_t)base[count + i] << 16) |
           ((uint32_t)base[2u * count + i] << 8) |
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

static void ins_ms_clear(void *ctx) { (void)ctx; }

static InsClassEntry *find_class_entry(InsCtx *ic, uint32_t class_index) {
    for (uint32_t i = 0u; i < ic->class_count; ++i) {
        if (ic->classes[i].class_index == class_index) return &ic->classes[i];
    }
    return NULL;
}

static InsNode *find_node_by_ref(InsCtx *ic, int32_t ref) {
    for (uint32_t i = 0u; i < ic->node_count; ++i) {
        if (ic->nodes[i].ref == ref) return &ic->nodes[i];
    }
    return NULL;
}

static bool ins_on_inst(void *ctx, uint32_t class_index, const char *class_name,
                        size_t class_name_len, uint8_t format,
                        const int32_t *referents, uint32_t count,
                        const uint8_t *is_service, hw_serializer_error_t *err) {
    (void)format; (void)is_service; (void)err;
    InsCtx *ic = (InsCtx *)ctx;
    if (ic->class_count >= INS_MAX_CLASSES) return true;

    uint32_t start = ic->node_count;
    uint32_t added = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (ic->node_count >= INS_MAX_NODES) {
            ic->truncated = 1u;
            break;
        }
        init_node_defaults(&ic->nodes[ic->node_count], referents[i], class_name, class_name_len);
        ic->node_count++;
        added++;
    }
    InsClassEntry *ce = &ic->classes[ic->class_count++];
    ce->class_index = class_index;
    ce->node_start = start;
    ce->node_count = added;
    return true;
}

static bool ins_on_prop(void *ctx, uint32_t class_index, const char *prop_name,
                        size_t prop_name_len, const uint8_t *payload,
                        size_t payload_len, hw_serializer_error_t *err) {
    (void)err;
    InsCtx *ic = (InsCtx *)ctx;
    InsClassEntry *ce = find_class_entry(ic, class_index);
    if (!ce || ce->node_count == 0u || payload_len < 1u) return true;

    uint8_t ptype = payload[0];
    const uint8_t *p = payload + 1u;
    size_t rem = payload_len - 1u;
    uint32_t n = ce->node_count;

    if (ptype == 0x01u && ins_eq_n(prop_name, prop_name_len, "Name")) {
        size_t off = 0u;
        for (uint32_t i = 0u; i < n; ++i) {
            if (rem - off < 4u) break;
            uint32_t slen = read_u32_le(p + off);
            off += 4u;
            if (slen > rem - off) break;
            ins_copy_n(ic->nodes[ce->node_start + i].name, INS_NAME_LEN,
                       (const char *)(p + off), slen);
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
    } else if (ptype == 0x03u && ins_eq_n(prop_name, prop_name_len, "BrickColor")) {
        if (rem >= (size_t)n * 4u) {
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                if (!nd->has_color) {
                    int32_t bc = read_interleaved_i32_zigzag(p, n, i);
                    brickcolor_to_rgb(bc, &nd->r, &nd->g, &nd->b);
                }
            }
        }
    } else if (ptype == 0x0Bu && ins_eq_n(prop_name, prop_name_len, "BrickColor")) {
        if (rem >= (size_t)n * 4u) {
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                if (!nd->has_color) {
                    uint32_t bc = read_interleaved_u32(p, n, i);
                    brickcolor_to_rgb((int32_t)bc, &nd->r, &nd->g, &nd->b);
                }
            }
        }
    } else if (ptype == 0x04u && ins_eq_n(prop_name, prop_name_len, "Transparency")) {
        if (rem >= (size_t)n * 4u) {
            for (uint32_t i = 0u; i < n; ++i) {
                float tr = read_interleaved_f32(p, n, i);
                if (tr < 0.0f) tr = 0.0f;
                if (tr > 1.0f) tr = 1.0f;
                ic->nodes[ce->node_start + i].transparency = tr;
            }
        }
    } else if (ptype == 0x0Cu &&
               (ins_eq_n(prop_name, prop_name_len, "Color") ||
                ins_eq_n(prop_name, prop_name_len, "Color3"))) {
        size_t plane = (size_t)n * 4u;
        if (rem >= plane * 3u) {
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                nd->r = clamp_u8_f(read_interleaved_f32(p, n, i));
                nd->g = clamp_u8_f(read_interleaved_f32(p + plane, n, i));
                nd->b = clamp_u8_f(read_interleaved_f32(p + plane * 2u, n, i));
                nd->has_color = 1u;
            }
        }
    } else if (ptype == 0x1Au && ins_eq_n(prop_name, prop_name_len, "Color3uint8")) {
        if (rem >= (size_t)n * 3u) {
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                nd->r = p[i];
                nd->g = p[n + i];
                nd->b = p[2u * n + i];
                nd->has_color = 1u;
            }
        }
    } else if (ptype == 0x0Eu && ins_eq_ci_n(prop_name, prop_name_len, "size")) {
        size_t plane = (size_t)n * 4u;
        if (rem >= plane * 3u) {
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                float sx = read_interleaved_f32(p, n, i);
                float sy = read_interleaved_f32(p + plane, n, i);
                float sz = read_interleaved_f32(p + plane * 2u, n, i);
                if (sx > 0.0f && sy > 0.0f && sz > 0.0f) {
                    nd->sx = sx;
                    nd->sy = sy;
                    nd->sz = sz;
                    nd->has_size = 1u;
                }
            }
        }
    } else if (ptype == 0x10u && ins_eq_n(prop_name, prop_name_len, "CFrame")) {
        size_t off = 0u;
        for (uint32_t i = 0u; i < n; ++i) {
            if (off >= rem) return true;
            uint8_t oid = p[off++];
            if (oid == 0u) {
                if (rem - off < 36u) return true;
                off += 36u;
            }
        }
        size_t plane = (size_t)n * 4u;
        if (rem - off >= plane * 3u) {
            const uint8_t *xyz = p + off;
            for (uint32_t i = 0u; i < n; ++i) {
                InsNode *nd = &ic->nodes[ce->node_start + i];
                nd->x = read_interleaved_f32(xyz, n, i);
                nd->y = read_interleaved_f32(xyz + plane, n, i);
                nd->z = read_interleaved_f32(xyz + plane * 2u, n, i);
                nd->has_pos = 1u;
            }
        }
    }
    return true;
}

static bool ins_on_prnt(void *ctx, uint8_t format, const int32_t *child_ids,
                        const int32_t *parent_ids, uint32_t count,
                        hw_serializer_error_t *err) {
    (void)format; (void)err;
    InsCtx *ic = (InsCtx *)ctx;
    for (uint32_t i = 0u; i < count; ++i) {
        InsNode *child = find_node_by_ref(ic, child_ids[i]);
        if (child) child->parent_ref = parent_ids[i];
    }
    return true;
}

/* ---- XML RBXMX parser ---- */
static int xml_is_ws(char c) {
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

static int xml_parse_float_range(const char *s, size_t len, float *out) {
    size_t i = 0u;
    while (i < len && xml_is_ws(s[i])) i++;
    if (i >= len) return 0;
    float sign = 1.0f;
    if (s[i] == '-') { sign = -1.0f; i++; }
    else if (s[i] == '+') { i++; }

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
        if (i < len && s[i] == '-') { esign = -1; i++; }
        else if (i < len && s[i] == '+') { i++; }
        int exp = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            if (exp < 38) exp = exp * 10 + (s[i] - '0');
            i++;
        }
        double factor = 1.0;
        for (int e = 0; e < exp; ++e) factor *= 10.0;
        if (esign > 0) val *= factor;
        else val /= factor;
    }
    *out = (float)(val * (double)sign);
    return 1;
}

static int xml_parse_u32_range(const char *s, size_t len, uint32_t *out) {
    size_t i = 0u;
    while (i < len && xml_is_ws(s[i])) i++;
    if (i >= len) return 0;
    int neg = 0;
    if (s[i] == '-') { neg = 1; i++; }
    uint32_t v = 0u;
    int any = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        v = v * 10u + (uint32_t)(s[i] - '0');
        any = 1;
        i++;
    }
    if (!any) return 0;
    *out = neg ? (uint32_t)(-(int32_t)v) : v;
    return 1;
}

static int xml_get_attr(const char *attrs, size_t attrs_len, const char *key,
                        const char **val_out, size_t *val_len_out) {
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

static size_t xml_unescape(char *dst, size_t cap, const char *src, size_t len) {
    size_t o = 0u;
    for (size_t i = 0u; i < len && o + 1u < cap; ) {
        if (src[i] == '&') {
            if (len - i >= 5u && memcmp(src + i, "&amp;", 5u) == 0) { dst[o++] = '&'; i += 5u; continue; }
            if (len - i >= 4u && memcmp(src + i, "&lt;", 4u) == 0) { dst[o++] = '<'; i += 4u; continue; }
            if (len - i >= 4u && memcmp(src + i, "&gt;", 4u) == 0) { dst[o++] = '>'; i += 4u; continue; }
            if (len - i >= 6u && memcmp(src + i, "&quot;", 6u) == 0) { dst[o++] = '"'; i += 6u; continue; }
            if (len - i >= 6u && memcmp(src + i, "&apos;", 6u) == 0) { dst[o++] = '\''; i += 6u; continue; }
        }
        dst[o++] = src[i++];
    }
    dst[o] = '\0';
    return o;
}

static void xml_skip_to_tag_end(const char *s, size_t len, size_t *pos) {
    while (*pos < len && s[*pos] != '>') (*pos)++;
    if (*pos < len) (*pos)++;
}

static int parse_rbxmx(InsCtx *ic, const uint8_t *data, uint32_t len) {
    const char *s = (const char *)data;
    size_t n = (size_t)len;
    size_t pos = 0u;

    int32_t stack[INS_XML_DEPTH];
    uint32_t depth = 0u;
    int32_t next_ref = 1;
    int in_props = 0;

    /* Current property context inside <Properties> */
    char prop_tag[24];
    char prop_name[40];
    int prop_active = 0;
    float vec_x = 0.0f, vec_y = 0.0f, vec_z = 0.0f;
    float col_r = 0.0f, col_g = 0.0f, col_b = 0.0f;
    int saw_x = 0, saw_y = 0, saw_z = 0;
    int saw_r = 0, saw_g = 0, saw_b = 0;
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
        while (pos < n && s[pos] != '>') pos++;
        size_t ae = pos;
        if (ae > as && s[ae - 1u] == '/') {
            self_close = 1;
            ae--;
        }
        if (pos < n) pos++; /* skip '>' */

        if (is_close) {
            if (ins_eq_n(tag, tlen, "Item")) {
                if (depth > 0u) depth--;
                in_props = 0;
                prop_active = 0;
            } else if (ins_eq_n(tag, tlen, "Properties")) {
                in_props = 0;
                prop_active = 0;
            } else if (in_props && prop_active && ins_eq_n(tag, tlen, prop_tag)) {
                InsNode *cur = (depth > 0u && stack[depth - 1u] >= 0)
                                   ? &ic->nodes[stack[depth - 1u]]
                                   : NULL;
                if (cur) {
                    if (ins_eq_n(prop_tag, strlen(prop_tag), "Vector3") &&
                        ins_eq_ci_n(prop_name, strlen(prop_name), "size") &&
                        saw_x && saw_y && saw_z) {
                        if (vec_x > 0.0f && vec_y > 0.0f && vec_z > 0.0f) {
                            cur->sx = vec_x; cur->sy = vec_y; cur->sz = vec_z;
                            cur->has_size = 1u;
                        }
                    } else if (ins_eq_n(prop_tag, strlen(prop_tag), "CoordinateFrame") &&
                               ins_eq_n(prop_name, strlen(prop_name), "CFrame") &&
                               saw_x && saw_y && saw_z) {
                        cur->x = vec_x; cur->y = vec_y; cur->z = vec_z;
                        cur->has_pos = 1u;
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
            }
            continue;
        }

        if (ins_eq_n(tag, tlen, "Item")) {
            const char *cls = NULL;
            size_t cls_len = 0u;
            if (xml_get_attr(s + as, ae - as, "class", &cls, &cls_len)) {
                int32_t idx = -1;
                if (ic->class_count == 0u && ic->node_count < INS_MAX_NODES) {
                    idx = (int32_t)ic->node_count;
                    InsNode *nd = &ic->nodes[ic->node_count++];
                    init_node_defaults(nd, next_ref++, cls, cls_len);
                    if (depth > 0u && stack[depth - 1u] >= 0) {
                        nd->parent_ref = ic->nodes[stack[depth - 1u]].ref;
                    }
                } else {
                    ic->truncated = 1u;
                }
                if (!self_close && depth < INS_XML_DEPTH) {
                    stack[depth++] = idx;
                }
            } else if (!self_close && depth < INS_XML_DEPTH) {
                stack[depth++] = -1;
            }
            continue;
        }

        if (ins_eq_n(tag, tlen, "Properties")) {
            in_props = self_close ? 0 : 1;
            prop_active = 0;
            continue;
        }

        if (!in_props || depth == 0u || stack[depth - 1u] < 0) continue;
        InsNode *cur = &ic->nodes[stack[depth - 1u]];

        if (!prop_active) {
            const char *pn = NULL;
            size_t pn_len = 0u;
            if (!xml_get_attr(s + as, ae - as, "name", &pn, &pn_len)) continue;

            if (ins_eq_n(tag, tlen, "Vector3") ||
                ins_eq_n(tag, tlen, "CoordinateFrame") ||
                ins_eq_n(tag, tlen, "Color3")) {
                if (!self_close) {
                    ins_copy_n(prop_tag, sizeof(prop_tag), tag, tlen);
                    ins_copy_n(prop_name, sizeof(prop_name), pn, pn_len);
                    prop_active = 1;
                    saw_x = saw_y = saw_z = 0;
                    saw_r = saw_g = saw_b = 0;
                    vec_x = vec_y = vec_z = 0.0f;
                    col_r = col_g = col_b = 0.0f;
                }
                continue;
            }

            if (self_close) continue;
            /* Read simple text content up to next '<'. */
            size_t vs = pos;
            while (pos < n && s[pos] != '<') pos++;
            size_t vlen = pos - vs;
            const char *val = s + vs;

            if (ins_eq_n(tag, tlen, "string") && ins_eq_n(pn, pn_len, "Name")) {
                (void)xml_unescape(cur->name, INS_NAME_LEN, val, vlen);
            } else if (ins_eq_n(tag, tlen, "bool") && ins_eq_n(pn, pn_len, "Anchored")) {
                cur->anchored = (vlen >= 4u && memcmp(val, "true", 4u) == 0) ? 1u : 0u;
            } else if (ins_eq_n(tag, tlen, "bool") && ins_eq_n(pn, pn_len, "CanCollide")) {
                cur->can_collide = (vlen >= 4u && memcmp(val, "true", 4u) == 0) ? 1u : 0u;
            } else if (ins_eq_n(tag, tlen, "float") && ins_eq_n(pn, pn_len, "Transparency")) {
                float tr = 0.0f;
                if (xml_parse_float_range(val, vlen, &tr)) {
                    if (tr < 0.0f) tr = 0.0f;
                    if (tr > 1.0f) tr = 1.0f;
                    cur->transparency = tr;
                }
            } else if (ins_eq_n(tag, tlen, "int") && ins_eq_n(pn, pn_len, "BrickColor")) {
                uint32_t bc = 0u;
                if (!cur->has_color && xml_parse_u32_range(val, vlen, &bc)) {
                    brickcolor_to_rgb((int32_t)bc, &cur->r, &cur->g, &cur->b);
                }
            } else if (ins_eq_n(tag, tlen, "Color3uint8") && ins_eq_n(pn, pn_len, "Color3uint8")) {
                uint32_t argb = 0u;
                if (xml_parse_u32_range(val, vlen, &argb)) {
                    cur->r = (uint8_t)((argb >> 16) & 0xFFu);
                    cur->g = (uint8_t)((argb >> 8) & 0xFFu);
                    cur->b = (uint8_t)(argb & 0xFFu);
                    cur->has_color = 1u;
                }
            }
        } else {
            if (self_close) continue;
            size_t vs = pos;
            while (pos < n && s[pos] != '<') pos++;
            size_t vlen = pos - vs;
            float fv = 0.0f;
            if (!xml_parse_float_range(s + vs, vlen, &fv)) continue;
            if (ins_eq_n(tag, tlen, "X")) { vec_x = fv; saw_x = 1; }
            else if (ins_eq_n(tag, tlen, "Y")) { vec_y = fv; saw_y = 1; }
            else if (ins_eq_n(tag, tlen, "Z")) { vec_z = fv; saw_z = 1; }
            else if (ins_eq_n(tag, tlen, "R")) { col_r = fv; saw_r = 1; }
            else if (ins_eq_n(tag, tlen, "G")) { col_g = fv; saw_g = 1; }
            else if (ins_eq_n(tag, tlen, "B")) { col_b = fv; saw_b = 1; }
        }
    }
    return (ic->node_count > 0u) ? 1 : 0;
}

/* ---- Exported entry point ---- */
uint32_t rbx_studio_wasm_insert_rbxm(const uint8_t *data, uint32_t len,
                                     float drop_x, float drop_y, float drop_z) {
    if (!rbx_wasm_host_is_initialized()) {
        (void)rbx_studio_wasm_init();
    }
    rbx_wasm_host_set_last_error("");

    if (!data || len < 8u) {
        rbx_wasm_host_set_last_error("Empty or truncated RBXM/RBXMX buffer");
        return 0u;
    }

    memset(&g_ins, 0, sizeof(g_ins));

    if (memcmp(data, HW_RBXM_MAGIC, HW_RBXM_MAGIC_LEN) == 0) {
        InsMemStream ms = { data, len, 0u };
        hw_serializer_stream_t stream = {
            .ctx = &ms,
            .read = ins_ms_read,
            .seek_set = ins_ms_seek_set,
            .clear_error = ins_ms_clear,
        };
        hw_binary_callbacks_t cb = {
            .ctx = &g_ins,
            .decompress_zstd = rbx_zstd_reject,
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
            if (g_ins.seen_zstd) {
                rbx_wasm_host_set_last_error("Zstd-compressed RBXM chunks are not yet supported");
            } else {
                rbx_wasm_host_set_last_error(err.has_error ? err.message : "Failed to parse binary RBXM");
            }
            return 0u;
        }
    } else if (data[0] == '<') {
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

    if (rbx_ui_driver_part_capacity_left() == 0u) {
        rbx_wasm_host_set_last_error("Scene instance limit reached (512)");
        return 0u;
    }

    /* Compute bounding box across parsed part nodes. */
    uint8_t has_bb = 0u;
    float min_x = 0.0f, min_y = 0.0f, min_z = 0.0f;
    float max_x = 0.0f, max_y = 0.0f, max_z = 0.0f;
    uint32_t part_total = 0u;
    for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
        const InsNode *nd = &g_ins.nodes[i];
        if (!is_part_class(nd->class_name)) continue;
        part_total++;
        float hx = nd->sx * 0.5f;
        float hy = nd->sy * 0.5f;
        float hz = nd->sz * 0.5f;
        float lx = nd->x - hx, rx = nd->x + hx;
        float ly = nd->y - hy, ry = nd->y + hy;
        float lz = nd->z - hz, rz = nd->z + hz;
        if (!has_bb) {
            min_x = lx; max_x = rx;
            min_y = ly; max_y = ry;
            min_z = lz; max_z = rz;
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

    float off_x = 0.0f, off_y = 0.0f, off_z = 0.0f;
    if (has_bb) {
        off_x = drop_x - (min_x + max_x) * 0.5f;
        off_y = drop_y - min_y;
        off_z = drop_z - (min_z + max_z) * 0.5f;
    }

    rbx_ui_driver_push_undo();

    /* Topological insertion: parents before children, roots attached to Workspace. */
    uint32_t root_id = 0u;
    uint32_t inserted = 0u;
    const char *root_name = g_ins.nodes[0].name;

    for (uint32_t pass = 0u; pass < g_ins.node_count && inserted < g_ins.node_count; ++pass) {
        uint32_t progress = 0u;
        for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
            InsNode *nd = &g_ins.nodes[i];
            if (nd->inserted_id != 0u) continue;

            uint32_t pid = ID_WORKSPACE;
            if (nd->parent_ref >= 0) {
                InsNode *par = find_node_by_ref(&g_ins, nd->parent_ref);
                if (par) {
                    if (par->inserted_id == 0u) continue; /* wait for parent */
                    pid = par->inserted_id;
                }
            }
            float px = is_part_class(nd->class_name) ? (nd->x + off_x) : drop_x;
            float py = is_part_class(nd->class_name) ? (nd->y + off_y) : drop_y;
            float pz = is_part_class(nd->class_name) ? (nd->z + off_z) : drop_z;
            uint32_t id = rbx_ui_driver_add_node(pid, nd->name, nd->class_name,
                                                 px, py, pz,
                                                 nd->sx, nd->sy, nd->sz,
                                                 nd->r, nd->g, nd->b,
                                                 nd->transparency,
                                                 nd->anchored, nd->can_collide);
            if (!id) {
                g_ins.truncated = 1u;
                inserted = g_ins.node_count;
                break;
            }
            nd->inserted_id = id;
            inserted++;
            progress++;
            if (root_id == 0u && pid == ID_WORKSPACE) {
                root_id = id;
                root_name = nd->name;
            }
        }
        if (progress == 0u) break;
    }

    /* Insert any remaining nodes whose parent links had cycles/missing refs under Workspace. */
    for (uint32_t i = 0u; i < g_ins.node_count; ++i) {
        InsNode *nd = &g_ins.nodes[i];
        if (nd->inserted_id != 0u) continue;
        float px = is_part_class(nd->class_name) ? (nd->x + off_x) : drop_x;
        float py = is_part_class(nd->class_name) ? (nd->y + off_y) : drop_y;
        float pz = is_part_class(nd->class_name) ? (nd->z + off_z) : drop_z;
        uint32_t id = rbx_ui_driver_add_node(ID_WORKSPACE, nd->name, nd->class_name,
                                             px, py, pz,
                                             nd->sx, nd->sy, nd->sz,
                                             nd->r, nd->g, nd->b,
                                             nd->transparency,
                                             nd->anchored, nd->can_collide);
        if (!id) {
            g_ins.truncated = 1u;
            break;
        }
        nd->inserted_id = id;
        inserted++;
        if (root_id == 0u) {
            root_id = id;
            root_name = nd->name;
        }
    }

    if (root_id == 0u) {
        rbx_wasm_host_set_last_error("Failed to insert any instances into Workspace");
        return 0u;
    }

    rbx_ui_driver_select(root_id);
    rbx_ui_driver_set_dirty();

    char msg[160];
    snprintf(msg, sizeof(msg), "Inserted %s (%u instances, %u parts)%s",
             root_name, inserted, part_total,
             g_ins.truncated ? " [truncated]" : "");
    rbx_ui_driver_log(msg);
    return root_id;
}
