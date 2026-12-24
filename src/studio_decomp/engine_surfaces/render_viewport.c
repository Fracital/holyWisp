/*
 * Reconstructed C11: Render / GraphicsMode / Camera.
 * Source binary: RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */
#include "engine_surfaces_types.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* External engine helpers referenced by exact verified IDA VA. */
extern void RBX_THISCALL
rbx_enum_desc_base_ctor(void *self, const char *name);                          /* 0x029fef70 */
extern void RBX_THISCALL
rbx_enum_desc_set_items(void *self, const void *items, uint32_t count);         /* 0x029ff9b0 */
extern void *rbx_render_settings_class_desc(void);                              /* 0x00bfa230 */
extern void *rbx_graphics_mode_enum_desc(void);                                 /* 0x00caf680 */
extern void RBX_THISCALL
rbx_prop_desc_ctor_meta(void *desc, void *enum_desc, void *cls,
                        const char *name, const char *category,
                        rbx_desc_meta16_t meta, uint32_t a,
                        uint32_t b, uint32_t c);                                /* 0x02a029b0 */
extern void *rbx_msvc_new(uint32_t size);                                       /* 0x02d35500 */
extern void rbx_crt_atexit(void (*fn)(void));                                   /* 0x02d66d10 */

extern uint32_t RBX_THISCALL
rbx_string_find(const rbx_msvc_string_t *s, const char *needle, uint32_t pos);  /* 0x008c8620 */
extern void RBX_THISCALL
rbx_string_copy_ctor(rbx_msvc_string_t *dst, const rbx_msvc_string_t *src);     /* 0x0078ad10 */
extern void RBX_THISCALL
rbx_string_dtor(rbx_msvc_string_t *s);                                          /* 0x0078be70 */
extern void rbx_flog(uint16_t level, const char *fmt, ...);                     /* 0x02d378d0 */

extern void RBX_THISCALL rbx_instance_ctor(void *self);            /* 0x02141dc0 */
extern uint32_t rbx_camera_class_desc(void);                                    /* 0x01af0f20 */
extern void RBX_THISCALL rbx_camera_subobj_ctor(void *self);       /* 0x01a83d40 */

/* Global graphics feature flags and descriptors from .data (ImageBase 0x00400000). */
extern rbx_prop_desc_full_t g_graphics_mode_prop_desc; /* 0x05b7d924 */
extern uint8_t g_gfx_instancing_enabled;               /* 0x0584d884 */
extern uint8_t g_gfx_instancing_d3d10;                 /* 0x0584d8ac */
extern uint8_t g_gfx_instancing_d3d11;                 /* 0x0584d8a4 */
extern uint8_t g_gfx_instancing_vulkan;                /* 0x0584d8b4 */
extern uint8_t g_gfx_instancing_metal;                 /* 0x0584d8bc */
extern rbx_msvc_string_t g_gfx_dev_blacklist;          /* 0x0584d88c */
extern uint16_t g_flog_graphics;                       /* 0x0584f474 */

static const char *msvc_cstr(const rbx_msvc_string_t *s) {
    return (s->capacity >= 16u) ? s->data.ptr : s->data.buf;
}

/*
 * VA 0x00caf7c0 (85 bytes): GraphicsMode EnumDescriptor constructor.
 * Registers the 6 enum items (Automatic, Direct3D11, OpenGL, Vulkan, Metal, NoGraphics).
 * String VA 0x03f4747c: "GraphicsMode". Vftable VA 0x03f37444. Items VA 0x03f47868.
 */
void *RBX_THISCALL rbx_graphics_mode_desc_ctor(void *self) {
    rbx_enum_desc_base_ctor(self, "GraphicsMode");
    *(uint32_t *)self = 0x03f37444u;
    rbx_enum_desc_set_items(self, (const void *)0x03f47868u, 6u);
    return self;
}

/*
 * VA 0x010fbd30 (638 bytes): Checks whether global instancing can run on `dev`
 * for the active GraphicsMode backend (D3D10/D3D11/Vulkan/Metal) and verifies
 * device blacklist + caps bytes (+5, +6).
 */
uint8_t rbx_graphics_can_use_global_instancing(rbx_gfx_device_t *dev) {
    if (g_gfx_instancing_enabled == 0) {
        return 0;
    }

    rbx_msvc_string_t api_name;
    typedef rbx_msvc_string_t *(RBX_THISCALL * get_name_fn)(
        rbx_gfx_device_t *, rbx_msvc_string_t *);
    ((get_name_fn)dev->vftable[12])(dev, &api_name);

    uint8_t backend_ok = 0;
    if (rbx_string_find(&api_name, "D3D10", 0) != 0xffffffffu) {
        backend_ok = g_gfx_instancing_d3d10;
    } else if (rbx_string_find(&api_name, "D3D11", 0) != 0xffffffffu) {
        backend_ok = g_gfx_instancing_d3d11;
    } else if (rbx_string_find(&api_name, "Vulkan", 0) != 0xffffffffu) {
        backend_ok = g_gfx_instancing_vulkan;
    } else if (rbx_string_find(&api_name, "Metal", 0) != 0xffffffffu) {
        backend_ok = g_gfx_instancing_metal;
    }

    uint8_t result = 0;
    if (backend_ok != 0) {
        rbx_msvc_string_t dev_name;
        rbx_string_copy_ctor(&dev_name, &dev->device_name);

        const char *dn = msvc_cstr(&dev_name);
        const char *bl = msvc_cstr(&g_gfx_dev_blacklist);
        uint8_t blacklisted = 0;

        if (dev_name.size != 0 && g_gfx_dev_blacklist.size > 0) {
            uint8_t seen[256];
            memset(seen, 0, sizeof(seen));
            for (uint32_t i = 0; i < dev_name.size; i++) {
                seen[(uint8_t)dn[i]] = 1;
            }
            for (uint32_t j = 0; j < g_gfx_dev_blacklist.size; j++) {
                if (seen[(uint8_t)bl[j]] != 0) {
                    blacklisted = 1;
                    break;
                }
            }
        }
        rbx_string_dtor(&dev_name);

        if (blacklisted != 0) {
            if ((uint8_t)g_flog_graphics != 0) {
                rbx_flog(g_flog_graphics,
                         "[FLog::Graphics] NOTE: device blacklisted from global instancing (%s).",
                         msvc_cstr(&dev->device_name));
            }
        } else {
            typedef const rbx_gfx_device_caps_t *(RBX_THISCALL * get_caps_fn)(
                rbx_gfx_device_t *);
            rbx_gfx_device_caps_t caps;
            memcpy(&caps, ((get_caps_fn)dev->vftable[17])(dev), sizeof(caps));
            if (caps.instancing_flag_5 != 0 && caps.instancing_flag_6 != 0) {
                result = 1;
            }
        }
    }

    rbx_string_dtor(&api_name);
    return result;
}

/*
 * VA 0x0051a850 (315 bytes): GraphicsMode property descriptor registration.
 * Registers RenderSettings.GraphicsMode (string VAs 0x03f4747c, 0x03f08560),
 * allocates 16-byte GetSet adapter (vftable 0x03f47c58, get 0x00909980, set 0x00cb07e0),
 * applies virtual capability flag masks at +0x20 (0x05b7d944), and schedules dtor 0x03479db0.
 */
void rbx_graphics_mode_prop_reg(void) {
    typedef uint8_t(RBX_THISCALL * cap_fn_t)(void *);

    rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 0x1fu};
    void *cls = rbx_render_settings_class_desc();
    void *enum_desc = rbx_graphics_mode_enum_desc();
    rbx_prop_desc_ctor_meta(&g_graphics_mode_prop_desc, enum_desc, cls,
                            "GraphicsMode", "General", meta, 0u, 0u, 1u);
    g_graphics_mode_prop_desc.class_desc_30 = cls;
    g_graphics_mode_prop_desc.vftable = (uint32_t *)0x03f47974u;

    rbx_gfx_mode_adapter_t *adapter =
        (rbx_gfx_mode_adapter_t *)rbx_msvc_new(sizeof(rbx_gfx_mode_adapter_t));
    if (adapter != NULL) {
        adapter->vftable = 0x03f47c58u;
        adapter->getter_fn = 0x00909980u;
        adapter->setter_fn = 0x00cb07e0u;
        adapter->pad_0c = 0u;
    }
    g_graphics_mode_prop_desc.adapter_34 = adapter;
    g_graphics_mode_prop_desc.class_desc_38 = rbx_render_settings_class_desc();

    uint32_t fn3 = g_graphics_mode_prop_desc.vftable[3];
    uint8_t r3;
    if (fn3 == 0x007f0620u) {
        uint32_t *avt = *(uint32_t **)g_graphics_mode_prop_desc.adapter_34;
        r3 = ((cap_fn_t)avt[2])(g_graphics_mode_prop_desc.adapter_34);
    } else {
        r3 = ((cap_fn_t)fn3)(&g_graphics_mode_prop_desc);
    }
    if (r3 != 0) {
        g_graphics_mode_prop_desc.flags_20 &= 0xffffffebu;
    }

    uint32_t fn2 = g_graphics_mode_prop_desc.vftable[2];
    uint8_t r2;
    if (fn2 == 0x007f05f0u) {
        uint32_t *avt = *(uint32_t **)g_graphics_mode_prop_desc.adapter_34;
        r2 = ((cap_fn_t)avt[1])(g_graphics_mode_prop_desc.adapter_34);
    } else {
        r2 = ((cap_fn_t)fn2)(&g_graphics_mode_prop_desc);
    }
    if (r2 != 0) {
        g_graphics_mode_prop_desc.flags_20 &= 0xfffffff3u;
    }

    rbx_crt_atexit((void (*)(void))0x03479db0u);
}

/*
 * VA 0x01af1d20 (1933 bytes): Camera::Camera() constructor.
 * Initializes base Instance, ClassDescriptor (+0x0c), sub-interface (+0x64/+0x6c),
 * identity CFrame/Focus rotation matrices, and default focus position (0, 0, -5).
 */
rbx_camera_t *RBX_THISCALL rbx_camera_ctor_minimal(rbx_camera_t *self) {
    rbx_instance_ctor(self);
    self->vftable = 0x04a86d98u;
    self->class_desc = rbx_camera_class_desc();
    rbx_camera_subobj_ctor(&self->sub_vftable_64);
    self->vftable = 0x04a86e6cu;
    self->sub_vftable_64 = 0x04a86f40u;
    self->sub_vftable_6c = 0x04a86f4cu;
    self->origin_70.x = 0.0f;
    self->origin_70.y = 0.0f;
    self->origin_70.z = 0.0f;
    self->camera_type = 2u;

    memset(&self->cframe_rot, 0, sizeof(self->cframe_rot));
    self->cframe_rot.m[0] = 1.0f;
    self->cframe_rot.m[4] = 1.0f;
    self->cframe_rot.m[8] = 1.0f;
    self->cframe_pos.x = 0.0f;
    self->cframe_pos.y = 0.0f;
    self->cframe_pos.z = 0.0f;

    memset(&self->focus_rot, 0, sizeof(self->focus_rot));
    self->focus_rot.m[0] = 1.0f;
    self->focus_rot.m[4] = 1.0f;
    self->focus_rot.m[8] = 1.0f;
    self->focus_pos.x = 0.0f;
    self->focus_pos.y = 0.0f;
    self->focus_pos.z = -5.0f;

    memset(&self->proj_rot, 0, sizeof(self->proj_rot));
    self->proj_rot.m[0] = 1.0f;
    self->proj_rot.m[4] = 1.0f;
    self->proj_rot.m[8] = 1.0f;
    return self;
}
