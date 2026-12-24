/*
 * client_abi.h: Cross-target ABI macros, target branch flags, and
 * freestanding math/string helpers for reconstructed RobloxPlayerBeta.exe
 * (PE32+ x86-64, ImageBase 0x140000000) C11 subsystems.
 *
 * Targets:
 *   - Desktop (RBX_TARGET_DESKTOP=1): x86_64-w64-mingw32-gcc and host gcc.
 *   - WASM    (RBX_TARGET_WASM=1):    zig cc -target wasm32-freestanding.
 */
#ifndef CLIENT_DECOMP_CLIENT_ABI_H
#define CLIENT_DECOMP_CLIENT_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(__wasm__) || defined(__wasm32__) || defined(__wasm64__)
#ifndef RBX_TARGET_WASM
#define RBX_TARGET_WASM 1
#endif
#ifndef RBX_TARGET_DESKTOP
#define RBX_TARGET_DESKTOP 0
#endif
#else
#ifndef RBX_TARGET_WASM
#define RBX_TARGET_WASM 0
#endif
#ifndef RBX_TARGET_DESKTOP
#define RBX_TARGET_DESKTOP 1
#endif
#endif

/* PE32+ x86-64 uses the Microsoft x64 ABI on Windows targets. */
#if defined(_WIN64) && defined(__x86_64__)
#define RBX_MSABI __attribute__((ms_abi))
#else
#define RBX_MSABI
#endif

#if defined(__GNUC__) || defined(__clang__)
#define RBX_NOINLINE __attribute__((noinline))
#define RBX_UNUSED   __attribute__((unused))
#else
#define RBX_NOINLINE
#define RBX_UNUSED
#endif

#if RBX_TARGET_WASM
#define RBX_EXPORT __attribute__((visibility("default")))
#else
#define RBX_EXPORT
#endif

/* Common status codes shared across client subsystems. */
typedef enum rbx_result {
    RBX_OK = 0,
    RBX_ERR_INVALID = -1,
    RBX_ERR_FULL = -2,
    RBX_ERR_NOT_FOUND = -3,
    RBX_ERR_STATE = -4,
    RBX_ERR_BUFFER = -5,
    RBX_ERR_UNSUPPORTED = -6
} rbx_result_t;

typedef struct rbx_vec3 {
    float x;
    float y;
    float z;
} rbx_vec3_t;

static inline float rbx_fabsf(float x) {
    return (x < 0.0f) ? -x : x;
}

static inline float rbx_clampf(float x, float lo, float hi) {
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}

static inline float rbx_sqrtf(float x) {
    if (x <= 0.0f) {
        return 0.0f;
    }
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_sqrtf(x);
#else
    float g = x;
    int i;
    for (i = 0; i < 12; ++i) {
        g = 0.5f * (g + x / g);
    }
    return g;
#endif
}

/* Pure C11 powf approximation for small non-negative exponents (rolloff curves). */
static inline float rbx_pow_positive(float base, float exp) {
    if (base <= 0.0f) {
        return 0.0f;
    }
    if (exp == 0.0f) {
        return 1.0f;
    }
    if (exp == 1.0f) {
        return base;
    }
    if (exp == 2.0f) {
        return base * base;
    }
    /* ln(base) via range reduction + atanh series, then exp(exp * ln(base)). */
    float m = base;
    int k = 0;
    while (m >= 2.0f) {
        m *= 0.5f;
        k++;
    }
    while (m < 0.5f) {
        m *= 2.0f;
        k--;
    }
    float t = (m - 1.0f) / (m + 1.0f);
    float t2 = t * t;
    float ln_m = 2.0f * (t + (t * t2) / 3.0f + (t * t2 * t2) / 5.0f +
                         (t * t2 * t2 * t2) / 7.0f + (t * t2 * t2 * t2 * t2) / 9.0f);
    float ln_base = ln_m + (float)k * 0.6931471805599453f;
    float y = exp * ln_base;

    /* Clamp to avoid overflow/underflow in freestanding mode. */
    y = rbx_clampf(y, -40.0f, 40.0f);
    int n = (int)(y * 1.4426950408889634f);
    float r = y - (float)n * 0.6931471805599453f;
    float term = 1.0f;
    float sum = 1.0f;
    int i;
    for (i = 1; i <= 10; ++i) {
        term *= r / (float)i;
        sum += term;
    }
    float scale = 1.0f;
    if (n > 0) {
        for (i = 0; i < n; ++i) {
            scale *= 2.0f;
        }
    } else if (n < 0) {
        for (i = 0; i < -n; ++i) {
            scale *= 0.5f;
        }
    }
    return sum * scale;
}

static inline rbx_vec3_t rbx_vec3_make(float x, float y, float z) {
    rbx_vec3_t v;
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

static inline rbx_vec3_t rbx_vec3_sub(rbx_vec3_t a, rbx_vec3_t b) {
    return rbx_vec3_make(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline float rbx_vec3_dot(rbx_vec3_t a, rbx_vec3_t b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline rbx_vec3_t rbx_vec3_cross(rbx_vec3_t a, rbx_vec3_t b) {
    return rbx_vec3_make(
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x);
}

static inline float rbx_vec3_len(rbx_vec3_t v) {
    return rbx_sqrtf(rbx_vec3_dot(v, v));
}

static inline rbx_vec3_t rbx_vec3_normalize(rbx_vec3_t v) {
    float len = rbx_vec3_len(v);
    if (len <= 1e-6f) {
        return rbx_vec3_make(0.0f, 0.0f, 0.0f);
    }
    float inv = 1.0f / len;
    return rbx_vec3_make(v.x * inv, v.y * inv, v.z * inv);
}

/* Freestanding-safe string copy and equality helpers (no libc externs required). */
static inline void rbx_str_copy(char *dst, size_t dst_size, const char *src) {
    size_t i = 0;
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    while (i + 1u < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static inline int rbx_str_eq(const char *a, const char *b) {
    size_t i = 0;
    if (a == NULL || b == NULL) {
        return a == b;
    }
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return 0;
        }
        i++;
    }
    return a[i] == b[i];
}

static inline void rbx_mem_zero(void *ptr, size_t n) {
    uint8_t *p = (uint8_t *)ptr;
    size_t i;
    if (p == NULL) {
        return;
    }
    for (i = 0; i < n; ++i) {
        p[i] = 0u;
    }
}

static inline void rbx_mem_copy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;
    if (d == NULL || s == NULL) {
        return;
    }
    for (i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

/* Target query helpers exported to WASM and desktop callers. */
RBX_EXPORT int rbx_client_is_wasm_target(void);
RBX_EXPORT int rbx_client_is_desktop_target(void);

#endif /* CLIENT_DECOMP_CLIENT_ABI_H */
