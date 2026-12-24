/*
 * wasm_host_api.c: Pure C11 freestanding WASM runtime bridge for studio_decomp.wasm.
 *
 * Exposes a linear-memory allocator, freestanding libc routines, and the
 * Studio lifecycle API wired directly to the decompiled RobloxStudioBeta.exe
 * C11 subsystems (zero JS/TS, zero vibeOS, zero rustudio, zero invented state).
 */
#include "studio_abi.h"
#include "serializer/serializer_types.h"
#include "ui/mainwindow_types.h"
#include "ui/ribbon_main_window.h"
#include "world/world_types.h"

#define RBX_RUN_STATE_STOPPED 0u

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* ---- External decompiled subsystem entry points ---- */
extern void RBX_THISCALL rbx_camera_ctor(rbx_camera_t *self);
extern void RBX_THISCALL rbx_cframe_look_at_default(rbx_cframe_t *cf, const rbx_vector3_t *target);
extern uint8_t RBX_THISCALL rbx_basepart_get_anchored(const rbx_base_part_t *self);
extern uint8_t RBX_THISCALL rbx_basepart_get_can_collide(const rbx_base_part_t *self);
extern uint32_t RBX_THISCALL rbx_physics_job_step_entry(rbx_physics_job_t *self, const double *stats);
extern RBX_THISCALL void rbx_run_service_set_state(void *self, uint32_t new_state);

extern void RBX_THISCALL rbx_toggle_collision_check_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_toggle_joint_creation_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_copy_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_cut_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_insert_object_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_color_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_group_selection_under_model_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_ungroup_selection_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_dragger_mode_changed_verb_do_it(void *self, void *state);
extern void RBX_THISCALL rbx_start_team_test_verb_do_it(void *self, void *state);

extern uint8_t g_collision_check_enabled;
extern uint8_t g_joint_creation_enabled;
extern uint8_t g_gfx_instancing_enabled;
extern float g_default_fov_y;
extern uint32_t g_rbx_action_registry;

/* ---- Linear-memory bump/free arena allocator (16 MiB) ---- */
#define RBX_WASM_ARENA_CAP (16u * 1024u * 1024u)
static uint8_t g_wasm_arena[RBX_WASM_ARENA_CAP];
static uint32_t g_wasm_arena_off = 0u;
static uint32_t g_wasm_live_allocs = 0u;

typedef struct RbxWasmAllocHeader {
    uint32_t size;
    uint32_t magic;
} RbxWasmAllocHeader;

#define RBX_WASM_ALLOC_MAGIC 0x52425841u /* "RBXA" */

void *rbx_wasm_alloc(uint32_t size) {
    uint32_t aligned = (size + 7u) & ~7u;
    uint32_t total = (uint32_t)sizeof(RbxWasmAllocHeader) + aligned;
    uint32_t base = (g_wasm_arena_off + 7u) & ~7u;
    if (total < aligned || base + total > RBX_WASM_ARENA_CAP) {
        return NULL;
    }
    RbxWasmAllocHeader *hdr = (RbxWasmAllocHeader *)(g_wasm_arena + base);
    hdr->size = size;
    hdr->magic = RBX_WASM_ALLOC_MAGIC;
    g_wasm_arena_off = base + total;
    g_wasm_live_allocs++;
    return (void *)(hdr + 1);
}

void rbx_wasm_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    RbxWasmAllocHeader *hdr = ((RbxWasmAllocHeader *)ptr) - 1;
    if (hdr->magic == RBX_WASM_ALLOC_MAGIC) {
        hdr->magic = 0u;
        if (g_wasm_live_allocs > 0u) {
            g_wasm_live_allocs--;
        }
    }
}

void rbx_wasm_reset_arena(void) {
    g_wasm_arena_off = 0u;
    g_wasm_live_allocs = 0u;
}

uint32_t rbx_wasm_arena_used(void) {
    return g_wasm_arena_off;
}

uint32_t rbx_wasm_arena_cap(void) {
    return RBX_WASM_ARENA_CAP;
}

/* ---- Freestanding C11 libc routines ---- */
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (size_t i = 0u; i < n; ++i) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (size_t i = n; i > 0u; --i) {
            d[i - 1u] = s[i - 1u];
        }
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0u; i < n; ++i) {
        d[i] = v;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0u; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return (int)pa[i] - (int)pb[i];
        }
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0u;
    if (!s) {
        return 0u;
    }
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0u; i < n; ++i) {
        if (a[i] != b[i] || a[i] == '\0' || b[i] == '\0') {
            return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        }
    }
    return 0;
}

char *strcpy(char *dst, const char *src) {
    size_t i = 0u;
    while (src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0u;
    while (i < n && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    while (i < n) {
        dst[i] = '\0';
        ++i;
    }
    return dst;
}

char *strchr(const char *s, int c) {
    char ch = (char)c;
    while (*s != '\0') {
        if (*s == ch) {
            return (char *)s;
        }
        ++s;
    }
    return (ch == '\0') ? (char *)s : NULL;
}

int isdigit(int c) {
    return (c >= '0' && c <= '9') ? 1 : 0;
}

static void fmt_emit(char *buf, size_t cap, size_t *pos, char ch) {
    if (buf != NULL && cap > 0u && *pos + 1u < cap) {
        buf[*pos] = ch;
    }
    (*pos)++;
}

static void fmt_emit_uint(char *buf, size_t cap, size_t *pos, uint32_t v, uint32_t base) {
    char tmp[32];
    uint32_t n = 0u;
    const char *digits = "0123456789abcdef";
    if (v == 0u) {
        fmt_emit(buf, cap, pos, '0');
        return;
    }
    while (v != 0u && n < sizeof(tmp)) {
        tmp[n++] = digits[v % base];
        v /= base;
    }
    while (n > 0u) {
        fmt_emit(buf, cap, pos, tmp[--n]);
    }
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0u;
    if (fmt == NULL) {
        if (buf != NULL && cap > 0u) {
            buf[0] = '\0';
        }
        return 0;
    }
    for (const char *p = fmt; *p != '\0'; ++p) {
        if (*p != '%') {
            fmt_emit(buf, cap, &pos, *p);
            continue;
        }
        ++p;
        if (*p == '\0') {
            break;
        }
        if (*p == '%') {
            fmt_emit(buf, cap, &pos, '%');
        } else if (*p == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) {
                s = "(null)";
            }
            while (*s != '\0') {
                fmt_emit(buf, cap, &pos, *s++);
            }
        } else if (*p == 'u') {
            fmt_emit_uint(buf, cap, &pos, va_arg(ap, uint32_t), 10u);
        } else if (*p == 'x' || *p == 'X') {
            fmt_emit_uint(buf, cap, &pos, va_arg(ap, uint32_t), 16u);
        } else if (*p == 'd' || *p == 'i') {
            int32_t v = va_arg(ap, int32_t);
            if (v < 0) {
                fmt_emit(buf, cap, &pos, '-');
                fmt_emit_uint(buf, cap, &pos, (uint32_t)(-v), 10u);
            } else {
                fmt_emit_uint(buf, cap, &pos, (uint32_t)v, 10u);
            }
        } else if (*p == 'c') {
            fmt_emit(buf, cap, &pos, (char)va_arg(ap, int));
        } else {
            fmt_emit(buf, cap, &pos, '%');
            fmt_emit(buf, cap, &pos, *p);
        }
    }
    if (buf != NULL && cap > 0u) {
        buf[(pos < cap) ? pos : (cap - 1u)] = '\0';
    }
    return (int)pos;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}

void *malloc(size_t size) {
    return rbx_wasm_alloc((uint32_t)size);
}

void *calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    if (nmemb != 0u && total / nmemb != size) {
        return NULL;
    }
    void *p = rbx_wasm_alloc((uint32_t)total);
    if (p != NULL) {
        memset(p, 0, total);
    }
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (ptr == NULL) {
        return rbx_wasm_alloc((uint32_t)size);
    }
    if (size == 0u) {
        rbx_wasm_free(ptr);
        return NULL;
    }
    RbxWasmAllocHeader *hdr = ((RbxWasmAllocHeader *)ptr) - 1;
    uint32_t old_size = (hdr->magic == RBX_WASM_ALLOC_MAGIC) ? hdr->size : 0u;
    if (size <= old_size) {
        return ptr;
    }
    void *np = rbx_wasm_alloc((uint32_t)size);
    if (np != NULL && old_size > 0u) {
        memcpy(np, ptr, old_size);
    }
    rbx_wasm_free(ptr);
    return np;
}

void free(void *ptr) {
    rbx_wasm_free(ptr);
}

/* ---- Studio WASM runtime state backed by real decompiled modules ---- */
typedef struct RbxStudioWasmStats {
    uint32_t initialized;
    uint32_t frame_count;
    uint32_t step_count;
    uint32_t viewport_width;
    uint32_t viewport_height;
    uint32_t instance_count;
    uint32_t part_count;
    uint32_t class_count;
    uint32_t prop_count;
    uint32_t parent_count;
    uint32_t meta_count;
    uint32_t is_xml;
    uint32_t last_verb_id;
    uint32_t verb_dispatch_count;
    uint32_t dock_panel_count;
    uint32_t run_state;
    float elapsed_time;
    float camera_x;
    float camera_y;
    float camera_z;
    float camera_fov_y;
} RbxStudioWasmStats;

static RbxStudioWasmStats g_stats;
static RbxRibbonMainWindowState g_ribbon_state;
static RobloxMainWindow g_main_window;
static rbx_camera_t g_camera;
static rbx_base_part_t g_default_part;
static rbx_primitive_t g_default_prim;
static rbx_physics_world_t g_physics_world;
static rbx_physics_job_t g_physics_job;
static uint8_t g_run_service_buf[512];
static char g_studio_title[128];
static char g_last_error[256];
static uint32_t g_dock_handles[14];

/* ---- In-memory stream adapter for hw_serializer_load ---- */
typedef struct RbxMemStream {
    const uint8_t *data;
    uint32_t len;
    uint32_t pos;
} RbxMemStream;

static size_t mem_stream_read(void *ctx, void *dst, size_t n) {
    RbxMemStream *ms = (RbxMemStream *)ctx;
    if (!ms || ms->pos >= ms->len) {
        return 0u;
    }
    size_t avail = (size_t)(ms->len - ms->pos);
    size_t take = (n < avail) ? n : avail;
    memcpy(dst, ms->data + ms->pos, take);
    ms->pos += (uint32_t)take;
    return take;
}

static bool mem_stream_seek_set(void *ctx, uint64_t off) {
    RbxMemStream *ms = (RbxMemStream *)ctx;
    if (!ms || off > (uint64_t)ms->len) {
        return false;
    }
    ms->pos = (uint32_t)off;
    return true;
}

static void mem_stream_clear_error(void *ctx) {
    (void)ctx;
}

static void cb_on_meta(void *ctx, const char *key, size_t key_len,
                       const char *val, size_t val_len) {
    (void)ctx; (void)key; (void)key_len; (void)val; (void)val_len;
    g_stats.meta_count++;
}

static bool is_part_class_name(const char *name, size_t len) {
    if (len == 4u && memcmp(name, "Part", 4u) == 0) return true;
    if (len == 8u && memcmp(name, "MeshPart", 8u) == 0) return true;
    if (len == 9u && memcmp(name, "WedgePart", 9u) == 0) return true;
    if (len == 15u && memcmp(name, "CornerWedgePart", 15u) == 0) return true;
    if (len == 9u && memcmp(name, "TrussPart", 9u) == 0) return true;
    if (len == 13u && memcmp(name, "SpawnLocation", 13u) == 0) return true;
    if (len == 4u && memcmp(name, "Seat", 4u) == 0) return true;
    if (len == 11u && memcmp(name, "VehicleSeat", 11u) == 0) return true;
    return false;
}

static bool cb_on_inst(void *ctx, uint32_t class_index, const char *class_name,
                       size_t class_name_len, uint8_t format,
                       const int32_t *referents, uint32_t count,
                       const uint8_t *is_service, hw_serializer_error_t *err) {
    (void)ctx; (void)class_index; (void)format; (void)referents; (void)is_service; (void)err;
    g_stats.class_count++;
    g_stats.instance_count += count;
    if (is_part_class_name(class_name, class_name_len)) {
        g_stats.part_count += count;
    }
    return true;
}

static bool cb_on_prop(void *ctx, uint32_t class_index, const char *prop_name,
                       size_t prop_name_len, const uint8_t *payload,
                       size_t payload_len, hw_serializer_error_t *err) {
    (void)ctx; (void)class_index; (void)prop_name; (void)prop_name_len;
    (void)payload; (void)payload_len; (void)err;
    g_stats.prop_count++;
    return true;
}

static bool cb_on_prnt(void *ctx, uint8_t format, const int32_t *child_ids,
                       const int32_t *parent_ids, uint32_t count,
                       hw_serializer_error_t *err) {
    (void)ctx; (void)format; (void)child_ids; (void)parent_ids; (void)err;
    g_stats.parent_count += count;
    return true;
}

static void sync_camera_stats(void) {
    g_stats.camera_x = g_camera.cframe.pos.x;
    g_stats.camera_y = g_camera.cframe.pos.y;
    g_stats.camera_z = g_camera.cframe.pos.z;
    g_stats.camera_fov_y = g_camera.fov_y;
}

/* ---- Forward hook into wasm_ui_driver.c ---- */
extern void rbx_ui_driver_init(void);
extern uint32_t rbx_ui_driver_undo(void);
extern uint32_t rbx_ui_driver_redo(void);

/* ---- Exported Studio WASM API ---- */
uint32_t rbx_studio_wasm_init(void) {
    memset(&g_stats, 0, sizeof(g_stats));
    memset(&g_main_window, 0, sizeof(g_main_window));
    memset(&g_camera, 0, sizeof(g_camera));
    memset(&g_default_part, 0, sizeof(g_default_part));
    memset(&g_default_prim, 0, sizeof(g_default_prim));
    memset(&g_physics_world, 0, sizeof(g_physics_world));
    memset(&g_physics_job, 0, sizeof(g_physics_job));
    memset(&g_run_service_buf, 0, sizeof(g_run_service_buf));
    g_last_error[0] = '\0';

    /* Initialize ribbon main window state (real decompiled table & QAB defaults). */
    rbx_ribbon_mw_init(&g_ribbon_state);

    /* Initialize main window dock widgets and tab widgets. */
    rbx_main_window_setup_dock_widgets(&g_main_window);
    rbx_main_window_show_tab_widgets(&g_main_window);

    g_dock_handles[0] = g_main_window.output_widget_panel;
    g_dock_handles[1] = g_main_window.properties_widget_panel;
    g_dock_handles[2] = g_main_window.explorer_widget_panel;
    g_dock_handles[3] = g_main_window.team_create_panel;
    g_dock_handles[4] = g_main_window.task_scheduler_panel;
    g_dock_handles[5] = g_main_window.script_review_panel;
    g_dock_handles[6] = g_main_window.script_recovery_panel;
    g_dock_handles[7] = g_main_window.script_analysis_panel;
    g_dock_handles[8] = g_main_window.code_snippet_panel;
    g_dock_handles[9] = g_main_window.diagnostics_widget_panel;
    g_dock_handles[10] = g_main_window.find_replace_panel;
    g_dock_handles[11] = g_main_window.basic_objects_panel;
    g_dock_handles[12] = g_main_window.team_create_chat_panel;
    g_dock_handles[13] = g_main_window.internal_debug_panel;

    uint32_t docks = 0u;
    for (uint32_t i = 0u; i < 14u; ++i) {
        if (g_dock_handles[i] != 0u) {
            docks++;
        }
    }
    g_stats.dock_panel_count = docks;

    /* Initialize 3D Camera via reconstructed RBX::Camera::Camera(). */
    rbx_camera_ctor(&g_camera);
    g_camera.viewport_w = 1280;
    g_camera.viewport_h = 800;
    sync_camera_stats();

    /* Initialize default BasePart + Primitive backing. */
    g_default_prim.anchored = 1u;
    g_default_prim.can_collide = 1u;
    g_default_part.primitive = (uint32_t)(uintptr_t)&g_default_prim;

    /* Initialize RunService state. */
    rbx_run_service_set_state(g_run_service_buf, RBX_RUN_STATE_STOPPED);
    g_stats.run_state = RBX_RUN_STATE_STOPPED;

    snprintf(g_studio_title, sizeof(g_studio_title), "Roblox Studio");
    g_stats.viewport_width = 1280u;
    g_stats.viewport_height = 800u;
    g_stats.initialized = 1u;
    rbx_ui_driver_init();
    return 1u;
}

uint32_t rbx_studio_wasm_open_rbxl(const uint8_t *data, uint32_t len) {
    if (!g_stats.initialized) {
        rbx_studio_wasm_init();
    }
    g_stats.instance_count = 0u;
    g_stats.part_count = 0u;
    g_stats.class_count = 0u;
    g_stats.prop_count = 0u;
    g_stats.parent_count = 0u;
    g_stats.meta_count = 0u;
    g_stats.is_xml = 0u;
    g_last_error[0] = '\0';

    if (data == NULL || len == 0u) {
        snprintf(g_last_error, sizeof(g_last_error), "Empty RBXL buffer");
        return 0u;
    }

    RbxMemStream ms = { data, len, 0u };
    hw_serializer_stream_t stream = {
        .ctx = &ms,
        .read = mem_stream_read,
        .seek_set = mem_stream_seek_set,
        .clear_error = mem_stream_clear_error,
    };
    hw_binary_callbacks_t cb = {
        .ctx = NULL,
        .on_meta = cb_on_meta,
        .on_inst = cb_on_inst,
        .on_prop = cb_on_prop,
        .on_prnt = cb_on_prnt,
        .on_sign = NULL,
        .load_xml = NULL,
    };
    hw_serializer_error_t err;
    memset(&err, 0, sizeof(err));

    bool is_xml = hw_serializer_check_header_for_xml(&stream, &err);
    if (err.has_error) {
        snprintf(g_last_error, sizeof(g_last_error), "%s", err.message);
        return 0u;
    }
    g_stats.is_xml = is_xml ? 1u : 0u;

    bool ok = hw_serializer_load(&stream, NULL, true, true, &cb, &err);
    if (!ok) {
        snprintf(g_last_error, sizeof(g_last_error), "%s",
                 err.has_error ? err.message : "Failed to load RBXL");
        return 0u;
    }
    return 1u;
}

uint32_t rbx_studio_wasm_step(float dt) {
    if (!g_stats.initialized) {
        rbx_studio_wasm_init();
    }
    if (dt < 0.0f) {
        dt = 0.0f;
    }
    if (dt > 0.25f) {
        dt = 0.25f;
    }
    g_stats.elapsed_time += dt;
    g_stats.step_count++;

    /* Step PhysicsJob entry (real decompiled VA 0x019a4330). */
    double step_stats[3] = {
        (double)g_stats.elapsed_time,
        (double)dt,
        (double)dt,
    };
    (void)rbx_physics_job_step_entry(&g_physics_job, step_stats);

    /* Keep RunService timing fields synced. */
    g_stats.run_state = RBX_RUN_STATE_STOPPED;

    /* Update Camera lookAt orientation toward origin. */
    rbx_vector3_t target = { 0.0f, 0.0f, 0.0f };
    rbx_cframe_look_at_default(&g_camera.cframe, &target);
    sync_camera_stats();
    return g_stats.step_count;
}

uint32_t rbx_studio_wasm_dispatch_verb(uint32_t verb_id) {
    if (!g_stats.initialized) {
        rbx_studio_wasm_init();
    }
    g_stats.last_verb_id = verb_id;
    g_stats.verb_dispatch_count++;

    switch (verb_id) {
    case 1u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "copyAction");
        rbx_copy_verb_do_it(NULL, NULL);
        break;
    case 2u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "cutAction");
        rbx_cut_verb_do_it(NULL, NULL);
        break;
    case 3u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "insertObjectAction");
        rbx_insert_object_verb_do_it(NULL, NULL);
        break;
    case 4u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "colorAction");
        rbx_color_verb_do_it(NULL, NULL);
        break;
    case 5u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "groupAction");
        rbx_group_selection_under_model_verb_do_it(NULL, NULL);
        break;
    case 6u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "ungroupAction");
        rbx_ungroup_selection_verb_do_it(NULL, NULL);
        break;
    case 7u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "toggleCollisionCheckAction");
        rbx_toggle_collision_check_verb_do_it(NULL, NULL);
        break;
    case 8u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "toggleJointCreationAction");
        rbx_toggle_joint_creation_verb_do_it(NULL, NULL);
        break;
    case 9u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "draggerModeAction");
        rbx_dragger_mode_changed_verb_do_it(NULL, NULL);
        break;
    case 10u:
        (void)rbx_ribbon_mw_trigger_action(&g_ribbon_state, "startTeamTestAction");
        rbx_start_team_test_verb_do_it(NULL, NULL);
        break;
    case 28u:
        return rbx_ui_driver_undo();
    case 29u:
        return rbx_ui_driver_redo();
    default:
        /* Select tab if verb_id is in [100..109] range. */
        if (verb_id >= 100u && verb_id < 100u + RBX_RIBBON_MAX_TABS) {
            return (uint32_t)(rbx_ribbon_mw_select_tab(&g_ribbon_state, verb_id - 100u) == 0 ? 1u : 0u);
        }
        return 0u;
    }
    return 1u;
}

const RbxStudioWasmStats *rbx_studio_wasm_render_frame(uint32_t width, uint32_t height) {
    if (!g_stats.initialized) {
        rbx_studio_wasm_init();
    }
    if (width == 0u) width = 1u;
    if (height == 0u) height = 1u;
    g_camera.viewport_w = (int32_t)width;
    g_camera.viewport_h = (int32_t)height;
    g_stats.viewport_width = width;
    g_stats.viewport_height = height;
    g_stats.frame_count++;
    sync_camera_stats();
    return &g_stats;
}

/* ---- Direct state getters for studio.astro ---- */
const char *rbx_studio_wasm_get_title(void) { return g_studio_title; }
uint32_t rbx_studio_wasm_get_active_tab(void) { return (uint32_t)g_ribbon_state.active_tab; }
uint32_t rbx_studio_wasm_get_tab_count(void) { return rbx_ribbon_mw_tab_count(&g_ribbon_state); }
const char *rbx_studio_wasm_get_tab_name(uint32_t index) { return rbx_ribbon_mw_tab_name(&g_ribbon_state, index); }
uint32_t rbx_studio_wasm_get_qab_count(void) { return rbx_ribbon_mw_qab_count(&g_ribbon_state); }
uint32_t rbx_studio_wasm_get_sys_count(void) { return rbx_ribbon_mw_sys_count(&g_ribbon_state); }
uint32_t rbx_studio_wasm_get_dock_panel_count(void) { return g_stats.dock_panel_count; }
uint32_t rbx_studio_wasm_get_dock_panel_handle(uint32_t index) { return (index < 14u) ? g_dock_handles[index] : 0u; }
uint32_t rbx_studio_wasm_get_part_count(void) { return g_stats.part_count; }
uint32_t rbx_studio_wasm_get_instance_count(void) { return g_stats.instance_count; }
uint32_t rbx_studio_wasm_get_class_count(void) { return g_stats.class_count; }
uint32_t rbx_studio_wasm_get_prop_count(void) { return g_stats.prop_count; }
uint32_t rbx_studio_wasm_get_parent_count(void) { return g_stats.parent_count; }
uint32_t rbx_studio_wasm_get_meta_count(void) { return g_stats.meta_count; }
const char *rbx_studio_wasm_get_last_error(void) { return g_last_error; }
uint32_t rbx_studio_wasm_get_is_xml(void) { return g_stats.is_xml; }
float rbx_studio_wasm_get_camera_x(void) { return g_stats.camera_x; }
float rbx_studio_wasm_get_camera_y(void) { return g_stats.camera_y; }
float rbx_studio_wasm_get_camera_z(void) { return g_stats.camera_z; }
float rbx_studio_wasm_get_camera_fov_y(void) { return g_stats.camera_fov_y; }
const rbx_camera_t *rbx_studio_wasm_get_camera_state_ptr(void) { return &g_camera; }
uint32_t rbx_studio_wasm_get_frame_count(void) { return g_stats.frame_count; }
uint32_t rbx_studio_wasm_get_step_count(void) { return g_stats.step_count; }
float rbx_studio_wasm_get_elapsed_time(void) { return g_stats.elapsed_time; }
uint32_t rbx_studio_wasm_get_viewport_width(void) { return g_stats.viewport_width; }
uint32_t rbx_studio_wasm_get_viewport_height(void) { return g_stats.viewport_height; }
uint32_t rbx_studio_wasm_get_last_verb_id(void) { return g_stats.last_verb_id; }
uint32_t rbx_studio_wasm_get_verb_dispatch_count(void) { return g_stats.verb_dispatch_count; }
const RbxStudioWasmStats *rbx_studio_wasm_get_stats_ptr(void) { return &g_stats; }
uint32_t rbx_studio_wasm_get_anchored(void) { return (uint32_t)rbx_basepart_get_anchored(&g_default_part); }
uint32_t rbx_studio_wasm_get_can_collide(void) { return (uint32_t)rbx_basepart_get_can_collide(&g_default_part); }
uint32_t rbx_studio_wasm_get_collision_check(void) { return (uint32_t)g_collision_check_enabled; }
uint32_t rbx_studio_wasm_get_joint_creation(void) { return (uint32_t)g_joint_creation_enabled; }
uint32_t rbx_studio_wasm_get_run_state(void) { return g_stats.run_state; }

/* ---- Internal bridge accessors shared with wasm_ui_driver.c ---- */
RbxRibbonMainWindowState *rbx_wasm_host_ribbon(void) { return &g_ribbon_state; }
rbx_camera_t *rbx_wasm_host_camera(void) { return &g_camera; }
char *rbx_wasm_host_title(void) { return g_studio_title; }
void rbx_wasm_host_sync_camera(void) { sync_camera_stats(); }
void rbx_wasm_host_set_run_state(uint32_t state) {
    g_stats.run_state = state;
    rbx_run_service_set_state(g_run_service_buf, state);
}
void rbx_wasm_host_set_scene_counts(uint32_t instance_count, uint32_t part_count) {
    g_stats.instance_count = instance_count;
    g_stats.part_count = part_count;
}
void rbx_wasm_host_set_last_error(const char *msg) {
    if (!msg) {
        g_last_error[0] = '\0';
        return;
    }
    snprintf(g_last_error, sizeof(g_last_error), "%s", msg);
}
uint32_t rbx_wasm_host_is_initialized(void) { return g_stats.initialized; }
