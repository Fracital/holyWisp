/*
 * Reconstructed C11: HTTP / ContentProvider / HttpRbxApiService.
 * Source binary: RobloxStudioBeta.exe (PE32 i386, ImageBase 0x00400000).
 */
#include "engine_surfaces_types.h"

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* External engine helpers referenced by exact verified IDA VA. */
extern void *rbx_msvc_new(uint32_t size);                                       /* 0x02d35500 */
extern void rbx_msvc_delete(void *ptr, uint32_t size);                          /* 0x02d355b0 */
extern void RBX_THISCALL
rbx_string_assign(rbx_msvc_string_t *dst, const char *s, uint32_t len);         /* 0x0078ffe0 */
extern rbx_msvc_string_t *RBX_THISCALL
rbx_string_insert(rbx_msvc_string_t *dst, uint32_t pos,
                  const char *s, uint32_t len);                                 /* 0x007bf3f0 */
extern void *rbx_content_provider_class_desc(void);                             /* 0x01945180 */
extern void *rbx_string_type_desc(void);                                        /* 0x02154b50 */
extern void RBX_THISCALL
rbx_prop_desc_ctor_meta(void *desc, void *cls, void *type_desc,
                        const char *name, const char *category,
                        rbx_desc_meta16_t meta, uint32_t a,
                        uint32_t b, uint32_t c);                                /* 0x02a029b0 */
extern void rbx_crt_atexit(void (*fn)(void));                                   /* 0x02d66d10 */

extern void rbx_init_thread_header(int32_t *guard);                             /* 0x02d66e58 */
extern void rbx_init_thread_footer(int32_t *guard);                             /* 0x02d66e0e */
extern void *rbx_instance_class_desc(void);                                     /* 0x01c20410 */
extern void RBX_THISCALL
rbx_class_desc_ctor(void *self, void *base_cls, const char *name,
                    uint32_t flag_a, rbx_desc_meta16_t meta,
                    uint32_t flag_b, uint32_t flag_c);                          /* 0x02a00400 */
extern void RBX_CDECL
rbx_class_desc_register_factory(void *desc, void *vftable_slot);                /* 0x02a01e30 */

/* Global data symbols referenced by exact verified IDA VA. */
extern uint32_t g_tls_index;                         /* 0x05f64004 */
extern rbx_prop_desc_full_t g_base_url_prop_desc;    /* 0x05bfd1d4 */

extern void *g_http_rbx_api_desc_ptr;                /* 0x05c22be0 */
extern uint8_t g_http_rbx_api_desc_storage[0x230];   /* 0x05c22be8 */
extern void *g_http_rbx_api_vftable_slot;            /* 0x05c22e18 */
extern int32_t g_http_rbx_api_desc_guard;            /* 0x05c22e20 */

static int32_t msvc_tls_init_epoch(void) {
    void **tls_array = rbx_abi_get_tls_array();
    uint8_t *tls_block = (uint8_t *)tls_array[g_tls_index];
    return *(int32_t *)(tls_block + 0xd8);
}

/*
 * VA 0x00d3c390 (362 bytes): ContentProvider asset URL normalizer.
 * Strips "http://www.roblox.com/asset/?id=" prefix (32 bytes, VA 0x03f4ec88),
 * reads leading ASCII digits, and prepends "rbxassetid://" (VA 0x03f4ec58).
 */
rbx_msvc_string_t *rbx_content_provider_normalize_asset_url(
    rbx_msvc_string_t *out, const char *input) {
    if (input == NULL || input[0] == '\0') {
        memset(out->data.buf, 0, sizeof(out->data.buf));
        out->size = 0;
        out->capacity = 15u;
        return out;
    }

    static const char k_legacy_prefix[33] = "http://www.roblox.com/asset/?id=";
    const char *p = input;
    uint32_t i = 0;
    while (i < 32u && p[i] == k_legacy_prefix[i]) {
        i++;
    }
    if (i == 32u) {
        p += 32u;
    }

    const char *end = p;
    while (*end != '\0' && isdigit((unsigned char)*end)) {
        end++;
    }

    rbx_msvc_string_t tmp;
    tmp.data.ptr = NULL;
    tmp.size = 0;
    tmp.capacity = 15u;
    tmp.data.buf[0] = '\0';

    rbx_string_assign(&tmp, p, (uint32_t)(end - p));
    rbx_msvc_string_t *prefixed = rbx_string_insert(&tmp, 0u, "rbxassetid://", 13u);

    *out = *prefixed;
    prefixed->size = 0;
    prefixed->capacity = 15u;
    prefixed->data.buf[0] = '\0';

    if (tmp.capacity >= 16u) {
        rbx_msvc_delete(tmp.data.ptr, tmp.capacity + 1u);
    }
    return out;
}

/*
 * VA 0x0195bea0 (7 bytes): ContentProvider::getBaseUrl().
 * Returns pointer to std::string BaseUrl at offset +0x3aae8.
 */
rbx_msvc_string_t *RBX_THISCALL
rbx_content_provider_base_url_getter(rbx_content_provider_t *self) {
    return &self->base_url;
}

/*
 * VA 0x00613cc0 (302 bytes): static initializer registering
 * ContentProvider.BaseUrl property descriptor (global 0x05bfd1d4).
 * String VAs: "BaseUrl" (0x03f5a99c), "Data" (0x03e3c3c4).
 * Adapter vftable 0x04a671b0, getter 0x0195bea0.
 * Property vftables 0x03e3c708 -> 0x04a66678. Atexit dtor 0x034b1ea0.
 */
void rbx_content_provider_base_url_reg(void) {
    typedef uint8_t(RBX_THISCALL * cap_fn_t)(void *);

    rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 0x1fu};
    void *cls = rbx_content_provider_class_desc();
    rbx_prop_getset_adapter_t *adapter =
        (rbx_prop_getset_adapter_t *)rbx_msvc_new(sizeof(rbx_prop_getset_adapter_t));
    if (adapter != NULL) {
        adapter->vftable = 0x04a671b0u;
        adapter->getter_fn = 0x0195bea0u;
        adapter->setter_fn = 0u;
        adapter->name = "BaseUrl";
    }
    void *type_desc = rbx_string_type_desc();
    rbx_prop_desc_ctor_meta(&g_base_url_prop_desc, cls, type_desc,
                            "BaseUrl", "Data", meta, 0u, 0u, 0u);
    g_base_url_prop_desc.vftable = (uint32_t *)0x03e3c708u;
    g_base_url_prop_desc.class_desc_30 = adapter;

    if (adapter != NULL) {
        uint32_t *avt = (uint32_t *)(uintptr_t)adapter->vftable;
        if (((cap_fn_t)avt[2])(adapter) != 0) {
            g_base_url_prop_desc.flags_20 &= 0xffffffebu;
        }
        uint32_t fn2 = g_base_url_prop_desc.vftable[2];
        uint8_t r2;
        if (fn2 == 0x007f0600u) {
            r2 = ((cap_fn_t)avt[1])(g_base_url_prop_desc.class_desc_30);
        } else {
            r2 = ((cap_fn_t)fn2)(&g_base_url_prop_desc);
        }
        if (r2 != 0) {
            g_base_url_prop_desc.flags_20 &= 0xfffffff3u;
        }
    }

    g_base_url_prop_desc.vftable = (uint32_t *)0x04a66678u;
    rbx_crt_atexit((void (*)(void))0x034b1ea0u);
}

/*
 * VA 0x01c5d240 (243 bytes): HttpRbxApiService class descriptor singleton initializer.
 * Thread-safe MSVC magic-static initialization of global 0x05c22be8.
 * String VA 0x04aae8f4: "HttpRbxApiService". Vftable VA 0x04aaeed8. Dtor VA 0x034c61c0.
 */
void *rbx_http_rbx_api_service_desc_init(void) {
    if (g_http_rbx_api_desc_ptr != NULL) {
        return g_http_rbx_api_desc_ptr;
    }
    if (g_http_rbx_api_desc_guard > msvc_tls_init_epoch()) {
        rbx_init_thread_header(&g_http_rbx_api_desc_guard);
        if (g_http_rbx_api_desc_guard == -1) {
            void *base = rbx_instance_class_desc();
            rbx_desc_meta16_t meta = {0, {0, 0, 0}, 0u, 0u, 3u};
            rbx_class_desc_ctor(g_http_rbx_api_desc_storage, base,
                                "HttpRbxApiService", 1u, meta, 0u, 0u);
            g_http_rbx_api_vftable_slot = (void *)0x04aaeed8u;
            rbx_class_desc_register_factory(g_http_rbx_api_desc_storage,
                                            &g_http_rbx_api_vftable_slot);
            rbx_crt_atexit((void (*)(void))0x034c61c0u);
            rbx_init_thread_footer(&g_http_rbx_api_desc_guard);
        }
    }
    g_http_rbx_api_desc_ptr = g_http_rbx_api_desc_storage;
    return g_http_rbx_api_desc_storage;
}
