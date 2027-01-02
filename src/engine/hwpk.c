/*
 * engine/hwpk.c - HWPK v1 ultra-compressed game & community asset pack codec.
 *
 * Implements:
 *   - Lazy runtime dlopen() of libzstd (dictionary training + LDM windowLog<=27 + raw fallback)
 *   - Global String Table with varint IDs
 *   - Global SHA-256 Content-Addressed Store (CAS) for scripts, SharedStrings, meshes, textures
 *   - Columnar SoA + domain-aware coding (delta-varint parents/refs, 5-bit CFrame orientations,
 *     bit-exact 1/16-stud quantized positions, bit-packed bools, palette colors, byte transpose)
 *   - Fixed 80-byte header/footer, 64-byte CAS index, 112-byte Entry TOC, O(1) hash lookups,
 *     and pre-decompression + post-decompression SHA-256 integrity verification.
 */
#include "hwpk.h"

#include "holywisp/buf.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- Wire endian helpers ----------------------------------------------------------------------

static void put_u16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_u32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void put_u64(uint8_t *p, uint64_t v) {
	put_u32(p, (uint32_t)(v & 0xffffffffu));
	put_u32(p + 4, (uint32_t)(v >> 32));
}

static uint16_t get_u16(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p) {
	return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

static int varint_put(hw_buf *b, uint64_t v) {
	uint8_t tmp[10];
	size_t n = 0;
	do {
		uint8_t byte = (uint8_t)(v & 0x7fu);
		v >>= 7;
		if (v) byte |= 0x80u;
		tmp[n++] = byte;
	} while (v);
	return hw_buf_append(b, tmp, n);
}

static int varint_get(const uint8_t *p, size_t len, size_t *pos, uint64_t *out) {
	uint64_t v = 0;
	for (unsigned shift = 0; shift < 64; shift += 7) {
		if (*pos >= len) return -1;
		uint8_t b = p[(*pos)++];
		if (shift == 63 && (b & 0xfeu) != 0) return -1;
		v |= (uint64_t)(b & 0x7fu) << shift;
		if (!(b & 0x80u)) {
			*out = v;
			return 0;
		}
	}
	return -1;
}

static uint64_t zigzag_enc(int64_t v) {
	uint64_t uv = (uint64_t)v;
	return v < 0 ? ((~uv << 1) | 1u) : (uv << 1);
}

static int64_t zigzag_dec(uint64_t u) {
	uint64_t mask = (~(u & 1u)) + 1u; // 0 if even, all-1s if odd
	return (int64_t)((u >> 1) ^ mask);
}

static int buf_put_u8(hw_buf *b, uint8_t v) {
	return hw_buf_append(b, &v, 1);
}

static void set_err(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap > 0) snprintf(err, err_cap, "%s", msg);
}

// ---- Lazy runtime dlopen() of libzstd (no hard link dependency) -------------------------------

// Stable Zstd ABI parameter IDs (from zstd.h).
#define HW_ZSTD_C_COMPRESSION_LEVEL 100
#define HW_ZSTD_C_WINDOW_LOG        101
#define HW_ZSTD_C_ENABLE_LDM        160
#define HW_ZSTD_D_WINDOW_LOG_MAX    100
#define HW_ZSTD_RESET_SESSION_ONLY  1

typedef struct hwpk_zstd_api {
	void *dl;
	size_t (*compress)(void *dst, size_t dst_cap, const void *src, size_t src_size, int level);
	size_t (*compress_bound)(size_t src_size);
	size_t (*decompress)(void *dst, size_t dst_cap, const void *src, size_t comp_size);
	unsigned (*is_error)(size_t code);
	void *(*create_cctx)(void);
	size_t (*free_cctx)(void *cctx);
	size_t (*cctx_reset)(void *cctx, int reset);
	size_t (*cctx_set_param)(void *cctx, int param, int value);
	size_t (*cctx_ref_cdict)(void *cctx, const void *cdict);
	size_t (*compress2)(void *cctx, void *dst, size_t dst_cap, const void *src, size_t src_size);
	void *(*create_cdict)(const void *dict, size_t dict_size, int level);
	size_t (*free_cdict)(void *cdict);
	void *(*create_dctx)(void);
	size_t (*free_dctx)(void *dctx);
	size_t (*dctx_reset)(void *dctx, int reset);
	size_t (*dctx_set_param)(void *dctx, int param, int value);
	size_t (*decompress_dctx)(void *dctx, void *dst, size_t dst_cap, const void *src, size_t src_size);
	void *(*create_ddict)(const void *dict, size_t dict_size);
	size_t (*free_ddict)(void *ddict);
	size_t (*decompress_using_ddict)(void *dctx, void *dst, size_t dst_cap, const void *src, size_t src_size,
	                                 const void *ddict);
	size_t (*train_from_buffer)(void *dict_buf, size_t dict_cap, const void *samples_buf, const size_t *sample_sizes,
	                            unsigned nb_samples);
	int ready;
	int have_advanced;
	int have_dict;
} hwpk_zstd_api;

static pthread_once_t g_hwpk_zstd_once = PTHREAD_ONCE_INIT;
static hwpk_zstd_api g_hwpk_zstd;

static int load_sym(void *dl, const char *name, void *fn_out) {
	void *sym = hw_sys_dlsym(dl, name);
	if (!sym) return -1;
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

static void hwpk_zstd_init_once(void) {
	void *dl = hw_sys_dlopen("libzstd.so.1");
	if (!dl) dl = hw_sys_dlopen("libzstd.so");
	if (!dl) return;
	if (load_sym(dl, "ZSTD_compress", &g_hwpk_zstd.compress) != 0 ||
	    load_sym(dl, "ZSTD_compressBound", &g_hwpk_zstd.compress_bound) != 0 ||
	    load_sym(dl, "ZSTD_decompress", &g_hwpk_zstd.decompress) != 0 ||
	    load_sym(dl, "ZSTD_isError", &g_hwpk_zstd.is_error) != 0) {
		hw_sys_dlclose(dl);
		memset(&g_hwpk_zstd, 0, sizeof(g_hwpk_zstd));
		return;
	}
	g_hwpk_zstd.dl = dl;
	g_hwpk_zstd.ready = 1;

	if (load_sym(dl, "ZSTD_createCCtx", &g_hwpk_zstd.create_cctx) == 0 &&
	    load_sym(dl, "ZSTD_freeCCtx", &g_hwpk_zstd.free_cctx) == 0 &&
	    load_sym(dl, "ZSTD_CCtx_reset", &g_hwpk_zstd.cctx_reset) == 0 &&
	    load_sym(dl, "ZSTD_CCtx_setParameter", &g_hwpk_zstd.cctx_set_param) == 0 &&
	    load_sym(dl, "ZSTD_compress2", &g_hwpk_zstd.compress2) == 0 &&
	    load_sym(dl, "ZSTD_createDCtx", &g_hwpk_zstd.create_dctx) == 0 &&
	    load_sym(dl, "ZSTD_freeDCtx", &g_hwpk_zstd.free_dctx) == 0 &&
	    load_sym(dl, "ZSTD_DCtx_reset", &g_hwpk_zstd.dctx_reset) == 0 &&
	    load_sym(dl, "ZSTD_DCtx_setParameter", &g_hwpk_zstd.dctx_set_param) == 0 &&
	    load_sym(dl, "ZSTD_decompressDCtx", &g_hwpk_zstd.decompress_dctx) == 0) {
		g_hwpk_zstd.have_advanced = 1;
	}

	if (g_hwpk_zstd.have_advanced && load_sym(dl, "ZSTD_CCtx_refCDict", &g_hwpk_zstd.cctx_ref_cdict) == 0 &&
	    load_sym(dl, "ZSTD_createCDict", &g_hwpk_zstd.create_cdict) == 0 &&
	    load_sym(dl, "ZSTD_freeCDict", &g_hwpk_zstd.free_cdict) == 0 &&
	    load_sym(dl, "ZSTD_createDDict", &g_hwpk_zstd.create_ddict) == 0 &&
	    load_sym(dl, "ZSTD_freeDDict", &g_hwpk_zstd.free_ddict) == 0 &&
	    load_sym(dl, "ZSTD_decompress_usingDDict", &g_hwpk_zstd.decompress_using_ddict) == 0 &&
	    load_sym(dl, "ZDICT_trainFromBuffer", &g_hwpk_zstd.train_from_buffer) == 0) {
		g_hwpk_zstd.have_dict = 1;
	}
}

static const hwpk_zstd_api *hwpk_zstd(void) {
	pthread_once(&g_hwpk_zstd_once, hwpk_zstd_init_once);
	return g_hwpk_zstd.ready ? &g_hwpk_zstd : NULL;
}

int hw_hwpk_zstd_available(void) {
	return hwpk_zstd() != NULL ? 1 : 0;
}

static int zstd_compress_block(void *cctx, const void *cdict, const uint8_t *src, size_t src_len, int level,
                               int enable_ldm, int window_log, int force_raw, uint8_t **out_buf, size_t *out_len,
                               uint8_t *out_codec) {
	const hwpk_zstd_api *z = force_raw ? NULL : hwpk_zstd();
	if (!z || src_len < 32) {
		uint8_t *raw = malloc(src_len ? src_len : 1);
		if (!raw) return -1;
		if (src_len) memcpy(raw, src, src_len);
		*out_buf = raw;
		*out_len = src_len;
		*out_codec = HW_HWPK_CODEC_RAW;
		return 0;
	}

	size_t bound = z->compress_bound(src_len);
	uint8_t *dst = malloc(bound ? bound : 1);
	if (!dst) return -1;

	size_t csz = 0;
	uint8_t used_codec = HW_HWPK_CODEC_ZSTD;

	if (cdict && cctx && z->have_dict && src_len <= (256u << 10)) {
		z->cctx_reset(cctx, HW_ZSTD_RESET_SESSION_ONLY);
		z->cctx_ref_cdict(cctx, cdict);
		csz = z->compress2(cctx, dst, bound, src, src_len);
		used_codec = HW_HWPK_CODEC_ZSTD_DICT;
	} else if (cctx && z->have_advanced) {
		z->cctx_reset(cctx, HW_ZSTD_RESET_SESSION_ONLY);
		if (z->have_dict) z->cctx_ref_cdict(cctx, NULL);
		z->cctx_set_param(cctx, HW_ZSTD_C_COMPRESSION_LEVEL, level);
		if (enable_ldm) {
			z->cctx_set_param(cctx, HW_ZSTD_C_ENABLE_LDM, 1);
		}
		if (window_log >= 10) {
			int wlog = window_log > HW_HWPK_MAX_WINDOW_LOG ? HW_HWPK_MAX_WINDOW_LOG : window_log;
			z->cctx_set_param(cctx, HW_ZSTD_C_WINDOW_LOG, wlog);
		}
		csz = z->compress2(cctx, dst, bound, src, src_len);
		used_codec = HW_HWPK_CODEC_ZSTD;
	} else {
		csz = z->compress(dst, bound, src, src_len, level);
		used_codec = HW_HWPK_CODEC_ZSTD;
	}

	if (z->is_error(csz) || csz >= src_len) {
		free(dst);
		uint8_t *raw = malloc(src_len);
		if (!raw) return -1;
		memcpy(raw, src, src_len);
		*out_buf = raw;
		*out_len = src_len;
		*out_codec = HW_HWPK_CODEC_RAW;
		return 0;
	}

	*out_buf = dst;
	*out_len = csz;
	*out_codec = used_codec;
	return 0;
}

static int zstd_decompress_block(void *dctx, const void *ddict, const uint8_t *src, size_t comp_len, size_t raw_len,
                                 uint8_t codec, uint8_t **out_buf, char *err, size_t err_cap) {
	uint8_t *dst = malloc(raw_len ? raw_len : 1);
	if (!dst) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (codec == HW_HWPK_CODEC_RAW) {
		if (comp_len != raw_len) {
			free(dst);
			set_err(err, err_cap, "raw block length mismatch");
			return -1;
		}
		if (raw_len) memcpy(dst, src, raw_len);
		*out_buf = dst;
		return 0;
	}

	const hwpk_zstd_api *z = hwpk_zstd();
	if (!z) {
		free(dst);
		set_err(err, err_cap, "libzstd unavailable for compressed block");
		return -1;
	}

	size_t dsz = 0;
	if (codec == HW_HWPK_CODEC_ZSTD_DICT) {
		if (!z->have_dict || !dctx || !ddict) {
			free(dst);
			set_err(err, err_cap, "zstd dictionary unavailable");
			return -1;
		}
		z->dctx_reset(dctx, HW_ZSTD_RESET_SESSION_ONLY);
		z->dctx_set_param(dctx, HW_ZSTD_D_WINDOW_LOG_MAX, HW_HWPK_MAX_WINDOW_LOG);
		dsz = z->decompress_using_ddict(dctx, dst, raw_len, src, comp_len, ddict);
	} else if (codec == HW_HWPK_CODEC_ZSTD) {
		if (dctx && z->have_advanced) {
			z->dctx_reset(dctx, HW_ZSTD_RESET_SESSION_ONLY);
			z->dctx_set_param(dctx, HW_ZSTD_D_WINDOW_LOG_MAX, HW_HWPK_MAX_WINDOW_LOG);
			dsz = z->decompress_dctx(dctx, dst, raw_len, src, comp_len);
		} else {
			dsz = z->decompress(dst, raw_len, src, comp_len);
		}
	} else {
		free(dst);
		set_err(err, err_cap, "unknown block codec");
		return -1;
	}

	if (z->is_error(dsz) || dsz != raw_len) {
		free(dst);
		set_err(err, err_cap, "zstd decompression failed");
		return -1;
	}
	*out_buf = dst;
	return 0;
}

// ---- Wire encode/decode for fixed records -----------------------------------------------------

static void header_encode(const hw_hwpk_header *h, uint8_t out[HW_HWPK_HEADER_SIZE]) {
	memset(out, 0, HW_HWPK_HEADER_SIZE);
	memcpy(out, HW_HWPK_MAGIC, HW_HWPK_MAGIC_LEN);
	put_u16(out + 8, h->version);
	put_u16(out + 10, h->header_size);
	put_u32(out + 12, h->flags);
	put_u64(out + 16, h->strtab_offset);
	put_u32(out + 24, h->strtab_comp_len);
	put_u32(out + 28, h->strtab_raw_len);
	put_u64(out + 32, h->dict_offset);
	put_u32(out + 40, h->dict_len);
	put_u32(out + 44, h->strtab_count);
	put_u64(out + 48, h->cas_index_offset);
	put_u32(out + 56, h->cas_count);
	put_u32(out + 60, h->toc_count);
	put_u64(out + 64, h->toc_offset);
	put_u64(out + 72, h->file_size);
}

int hw_hwpk_header_decode(const uint8_t buf[HW_HWPK_HEADER_SIZE], hw_hwpk_header *out) {
	if (!buf || !out) return -1;
	if (memcmp(buf, HW_HWPK_MAGIC, HW_HWPK_MAGIC_LEN) != 0) return -1;
	out->version = get_u16(buf + 8);
	out->header_size = get_u16(buf + 10);
	if (out->version != HW_HWPK_VERSION || out->header_size != HW_HWPK_HEADER_SIZE) return -1;
	out->flags = get_u32(buf + 12);
	out->strtab_offset = get_u64(buf + 16);
	out->strtab_comp_len = get_u32(buf + 24);
	out->strtab_raw_len = get_u32(buf + 28);
	out->dict_offset = get_u64(buf + 32);
	out->dict_len = get_u32(buf + 40);
	out->strtab_count = get_u32(buf + 44);
	out->cas_index_offset = get_u64(buf + 48);
	out->cas_count = get_u32(buf + 56);
	out->toc_count = get_u32(buf + 60);
	out->toc_offset = get_u64(buf + 64);
	out->file_size = get_u64(buf + 72);
	return 0;
}

static void footer_encode(const hw_hwpk_footer *f, uint8_t out[HW_HWPK_FOOTER_SIZE]) {
	memset(out, 0, HW_HWPK_FOOTER_SIZE);
	memcpy(out, HW_HWPK_FOOTER_MAGIC, HW_HWPK_FOOTER_MAGIC_LEN);
	put_u64(out + 8, f->cas_index_offset);
	put_u32(out + 16, f->cas_count);
	put_u32(out + 20, f->toc_count);
	put_u64(out + 24, f->toc_offset);
	put_u64(out + 32, f->strtab_offset);
	put_u32(out + 40, f->strtab_comp_len);
	put_u32(out + 44, f->strtab_raw_len);
	memcpy(out + 48, f->index_sha256, HW_SHA256_LEN);
}

int hw_hwpk_footer_decode(const uint8_t buf[HW_HWPK_FOOTER_SIZE], hw_hwpk_footer *out) {
	if (!buf || !out) return -1;
	if (memcmp(buf, HW_HWPK_FOOTER_MAGIC, HW_HWPK_FOOTER_MAGIC_LEN) != 0) return -1;
	out->cas_index_offset = get_u64(buf + 8);
	out->cas_count = get_u32(buf + 16);
	out->toc_count = get_u32(buf + 20);
	out->toc_offset = get_u64(buf + 24);
	out->strtab_offset = get_u64(buf + 32);
	out->strtab_comp_len = get_u32(buf + 40);
	out->strtab_raw_len = get_u32(buf + 44);
	memcpy(out->index_sha256, buf + 48, HW_SHA256_LEN);
	return 0;
}

static void cas_encode(const hw_hwpk_cas_entry *e, uint8_t out[HW_HWPK_CAS_RECORD_SIZE]) {
	memset(out, 0, HW_HWPK_CAS_RECORD_SIZE);
	memcpy(out, e->sha256, HW_SHA256_LEN);
	put_u64(out + 32, e->offset);
	put_u32(out + 40, e->comp_len);
	put_u32(out + 44, e->raw_len);
	out[48] = e->codec;
	out[49] = e->kind;
	put_u32(out + 52, e->ref_count);
}

int hw_hwpk_cas_decode(const uint8_t buf[HW_HWPK_CAS_RECORD_SIZE], hw_hwpk_cas_entry *out) {
	if (!buf || !out) return -1;
	memcpy(out->sha256, buf, HW_SHA256_LEN);
	out->offset = get_u64(buf + 32);
	out->comp_len = get_u32(buf + 40);
	out->raw_len = get_u32(buf + 44);
	out->codec = buf[48];
	out->kind = buf[49];
	out->ref_count = get_u32(buf + 52);
	if (out->codec > HW_HWPK_CODEC_ZSTD_DICT || out->kind > HW_HWPK_CAS_TEXTURE) return -1;
	return 0;
}

static void toc_encode(const hw_hwpk_toc_entry *e, uint8_t out[HW_HWPK_TOC_RECORD_SIZE]) {
	memset(out, 0, HW_HWPK_TOC_RECORD_SIZE);
	put_u64(out + 0, e->place_id);
	put_u64(out + 8, e->offset);
	put_u32(out + 16, e->comp_len);
	put_u32(out + 20, e->raw_len);
	out[24] = e->kind;
	out[25] = e->codec;
	put_u16(out + 26, e->flags);
	put_u32(out + 28, e->name_str_id);
	memcpy(out + 32, e->block_sha256, HW_SHA256_LEN);
	memcpy(out + 64, e->content_sha256, HW_SHA256_LEN);
	put_u32(out + 96, e->meta0);
	put_u32(out + 100, e->meta1);
	put_u32(out + 104, e->meta2);
	put_u32(out + 108, e->meta3);
}

int hw_hwpk_toc_decode(const uint8_t buf[HW_HWPK_TOC_RECORD_SIZE], hw_hwpk_toc_entry *out) {
	if (!buf || !out) return -1;
	out->place_id = get_u64(buf + 0);
	out->offset = get_u64(buf + 8);
	out->comp_len = get_u32(buf + 16);
	out->raw_len = get_u32(buf + 20);
	out->kind = buf[24];
	out->codec = buf[25];
	if ((out->kind != HW_HWPK_ENTRY_PLACE && out->kind != HW_HWPK_ENTRY_ASSET) ||
	    out->codec > HW_HWPK_CODEC_ZSTD_DICT) {
		return -1;
	}
	out->flags = get_u16(buf + 26);
	out->name_str_id = get_u32(buf + 28);
	memcpy(out->block_sha256, buf + 32, HW_SHA256_LEN);
	memcpy(out->content_sha256, buf + 64, HW_SHA256_LEN);
	out->meta0 = get_u32(buf + 96);
	out->meta1 = get_u32(buf + 100);
	out->meta2 = get_u32(buf + 104);
	out->meta3 = get_u32(buf + 108);
	return 0;
}

// ---- 24 axis-aligned CFrame orientations (5-bit codes 1..24, 0 = custom) ----------------------

static pthread_once_t g_orient24_once = PTHREAD_ONCE_INIT;
static float g_orient24_mat[24][9];

static void orient24_init_once(void) {
	size_t n = 0;
	for (uint8_t id = 1; id <= 36 && n < 24; id++) {
		float m[9];
		if (hw_rcc_rot_from_id(id, m) != 0) continue;
		// Valid right-handed orthonormal axis-aligned matrix has |c2| == 1 (non-zero cross product).
		float c2_l1 = fabsf(m[2]) + fabsf(m[5]) + fabsf(m[8]);
		if (c2_l1 > 0.5f) {
			memcpy(g_orient24_mat[n], m, sizeof(m));
			n++;
		}
	}
}

static uint8_t orient24_encode_exact(const float rot[9]) {
	pthread_once(&g_orient24_once, orient24_init_once);
	for (size_t i = 0; i < 24; i++) {
		if (memcmp(rot, g_orient24_mat[i], 36) == 0) return (uint8_t)(i + 1);
	}
	return 0;
}

static int orient24_decode(uint8_t code, float rot[9]) {
	if (code < 1 || code > 24) return -1;
	pthread_once(&g_orient24_once, orient24_init_once);
	memcpy(rot, g_orient24_mat[code - 1], 36);
	return 0;
}

// ---- Byte transposition & float column coding -------------------------------------------------

static void byte_transpose(const uint8_t *src, uint8_t *dst, size_t count, size_t elem_size) {
	if (elem_size == 4) {
		uint8_t *p0 = dst;
		uint8_t *p1 = dst + count;
		uint8_t *p2 = dst + count * 2u;
		uint8_t *p3 = dst + count * 3u;
		for (size_t i = 0; i < count; i++) {
			const uint8_t *e = src + i * 4u;
			p0[i] = e[0];
			p1[i] = e[1];
			p2[i] = e[2];
			p3[i] = e[3];
		}
		return;
	}
	for (size_t base = 0; base < count; base += 64u) {
		size_t end = (count - base < 64u) ? count : base + 64u;
		for (size_t b = 0; b < elem_size; b++) {
			uint8_t *plane = dst + b * count;
			for (size_t i = base; i < end; i++) plane[i] = src[i * elem_size + b];
		}
	}
}

static void byte_untranspose(const uint8_t *src, uint8_t *dst, size_t count, size_t elem_size) {
	if (elem_size == 4) {
		const uint8_t *p0 = src;
		const uint8_t *p1 = src + count;
		const uint8_t *p2 = src + count * 2u;
		const uint8_t *p3 = src + count * 3u;
		for (size_t i = 0; i < count; i++) {
			uint8_t *e = dst + i * 4u;
			e[0] = p0[i];
			e[1] = p1[i];
			e[2] = p2[i];
			e[3] = p3[i];
		}
		return;
	}
	for (size_t base = 0; base < count; base += 64u) {
		size_t end = (count - base < 64u) ? count : base + 64u;
		for (size_t b = 0; b < elem_size; b++) {
			const uint8_t *plane = src + b * count;
			for (size_t i = base; i < end; i++) dst[i * elem_size + b] = plane[i];
		}
	}
}

// Float column modes:
//   0 = byte-transposed raw IEEE-754 floats (exact for all bit patterns)
//   1 = exact 1/16-stud quantized delta-zigzag-varint (bit-exact verified)
//   2 = constant (all m floats have identical bit pattern)
static int encode_float_col(hw_buf *out, const float *vals, size_t m) {
	if (m == 0) return buf_put_u8(out, 2);

	int all_same = 1;
	for (size_t i = 1; i < m; i++) {
		if (memcmp(&vals[i], &vals[0], 4) != 0) {
			all_same = 0;
			break;
		}
	}
	if (all_same) {
		if (buf_put_u8(out, 2) != 0) return -1;
		return hw_buf_append(out, &vals[0], 4);
	}

	int all_quant16 = 1;
	for (size_t i = 0; i < m; i++) {
		float v = vals[i];
		if (!isfinite(v) || v < -1000000.0f || v > 1000000.0f) {
			all_quant16 = 0;
			break;
		}
		int64_t q = llroundf(v * 16.0f);
		float back = (float)q * 0.0625f;
		if (memcmp(&back, &v, 4) != 0) {
			all_quant16 = 0;
			break;
		}
	}

	if (all_quant16) {
		if (buf_put_u8(out, 1) != 0) return -1;
		int64_t prev = 0;
		for (size_t i = 0; i < m; i++) {
			int64_t q = llroundf(vals[i] * 16.0f);
			if (varint_put(out, zigzag_enc(q - prev)) != 0) return -1;
			prev = q;
		}
		return 0;
	}

	if (buf_put_u8(out, 0) != 0) return -1;
	uint8_t *trans = malloc(m * 4);
	if (!trans) return -1;
	byte_transpose((const uint8_t *)vals, trans, m, 4);
	int rc = hw_buf_append(out, trans, m * 4);
	free(trans);
	return rc;
}

static int decode_float_col(const uint8_t *p, size_t len, size_t *pos, float *vals, size_t m) {
	if (*pos >= len) return -1;
	uint8_t mode = p[(*pos)++];
	if (m == 0) return 0;

	if (mode == 2) {
		if (*pos + 4 > len) return -1;
		float v;
		memcpy(&v, p + *pos, 4);
		*pos += 4;
		for (size_t i = 0; i < m; i++) vals[i] = v;
		return 0;
	}
	if (mode == 1) {
		int64_t prev = 0;
		for (size_t i = 0; i < m; i++) {
			uint64_t zz = 0;
			if (varint_get(p, len, pos, &zz) != 0) return -1;
			// Unsigned addition avoids signed-overflow UB on crafted archives.
			int64_t q = (int64_t)((uint64_t)prev + (uint64_t)zigzag_dec(zz));
			vals[i] = (float)q * 0.0625f;
			prev = q;
		}
		return 0;
	}
	if (mode == 0) {
		if (m > SIZE_MAX / 4 || *pos + m * 4 > len) return -1;
		byte_untranspose(p + *pos, (uint8_t *)vals, m, 4);
		*pos += m * 4;
		return 0;
	}
	return -1;
}

// ---- Hash helpers -----------------------------------------------------------------------------

static uint64_t fnv1a_bytes(const void *data, size_t len) {
	const uint8_t *p = (const uint8_t *)data;
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static uint64_t mix_u64(uint64_t x) {
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ULL;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	x ^= x >> 31;
	return x;
}

// ---- Writer structures ------------------------------------------------------------------------

typedef struct hwpk_str_item {
	char *data;
	size_t len;
	uint64_t hash;
} hwpk_str_item;

typedef struct hwpk_cas_item {
	uint8_t sha256[HW_SHA256_LEN];
	uint8_t *raw;
	size_t raw_len;
	uint8_t kind;
	uint32_t ref_count;
	// Populated at finish():
	uint64_t offset;
	uint32_t comp_len;
	uint8_t codec;
	uint8_t block_sha256[HW_SHA256_LEN];
} hwpk_cas_item;

typedef struct hwpk_pending_entry {
	uint64_t place_id;
	uint8_t kind;
	uint16_t flags;
	uint32_t name_str_id;
	uint8_t *payload;
	size_t payload_len;
	uint32_t meta0;
	uint32_t meta1;
	uint32_t meta2;
	uint32_t meta3;
} hwpk_pending_entry;

struct hw_hwpk_writer {
	hw_hwpk_pack_opts opts;

	// Global String Table
	hwpk_str_item *strs;
	size_t str_count;
	size_t str_cap;
	uint32_t *str_ht; // open-addressed, 0 = empty, id+1 = occupied
	size_t str_ht_cap;

	// Global CAS
	hwpk_cas_item *cas;
	size_t cas_count;
	size_t cas_cap;
	uint32_t *cas_ht; // open-addressed, 0 = empty, id+1 = occupied
	size_t cas_ht_cap;

	// Pending entries
	hwpk_pending_entry *entries;
	size_t entry_count;
	size_t entry_cap;

	hw_hwpk_stats stats;
};

static int strtab_grow_ht(hw_hwpk_writer *w, size_t new_cap) {
	uint32_t *ht = calloc(new_cap, sizeof(uint32_t));
	if (!ht) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < w->str_count; i++) {
		size_t slot = (size_t)(w->strs[i].hash & mask);
		while (ht[slot] != 0) slot = (slot + 1) & mask;
		ht[slot] = (uint32_t)(i + 1);
	}
	free(w->str_ht);
	w->str_ht = ht;
	w->str_ht_cap = new_cap;
	return 0;
}

static int strtab_intern(hw_hwpk_writer *w, const char *data, size_t len, uint32_t *id_out) {
	if (w->str_count * 2 >= w->str_ht_cap) {
		size_t ncap = w->str_ht_cap ? w->str_ht_cap * 2 : 256;
		if (strtab_grow_ht(w, ncap) != 0) return -1;
	}
	uint64_t h = fnv1a_bytes(data, len);
	size_t mask = w->str_ht_cap - 1;
	size_t slot = (size_t)(h & mask);
	while (w->str_ht[slot] != 0) {
		uint32_t idx = w->str_ht[slot] - 1;
		if (w->strs[idx].hash == h && w->strs[idx].len == len &&
		    (len == 0 || memcmp(w->strs[idx].data, data, len) == 0)) {
			*id_out = idx;
			return 0;
		}
		slot = (slot + 1) & mask;
	}
	if (w->str_count == w->str_cap) {
		size_t ncap = w->str_cap ? w->str_cap * 2 : 128;
		hwpk_str_item *ns = realloc(w->strs, ncap * sizeof(*ns));
		if (!ns) return -1;
		w->strs = ns;
		w->str_cap = ncap;
	}
	char *copy = malloc(len + 1);
	if (!copy) return -1;
	if (len) memcpy(copy, data, len);
	copy[len] = '\0';
	uint32_t id = (uint32_t)w->str_count++;
	w->strs[id].data = copy;
	w->strs[id].len = len;
	w->strs[id].hash = h;
	w->str_ht[slot] = id + 1;
	w->stats.string_count = w->str_count;
	*id_out = id;
	return 0;
}

static int cas_grow_ht(hw_hwpk_writer *w, size_t new_cap) {
	uint32_t *ht = calloc(new_cap, sizeof(uint32_t));
	if (!ht) return -1;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < w->cas_count; i++) {
		uint64_t h = get_u64(w->cas[i].sha256);
		size_t slot = (size_t)(h & mask);
		while (ht[slot] != 0) slot = (slot + 1) & mask;
		ht[slot] = (uint32_t)(i + 1);
	}
	free(w->cas_ht);
	w->cas_ht = ht;
	w->cas_ht_cap = new_cap;
	return 0;
}

static int cas_intern(hw_hwpk_writer *w, const void *data, size_t len, uint8_t kind, uint32_t *id_out) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);

	if (w->cas_count * 2 >= w->cas_ht_cap) {
		size_t ncap = w->cas_ht_cap ? w->cas_ht_cap * 2 : 128;
		if (cas_grow_ht(w, ncap) != 0) return -1;
	}
	uint64_t h = get_u64(digest);
	size_t mask = w->cas_ht_cap - 1;
	size_t slot = (size_t)(h & mask);
	while (w->cas_ht[slot] != 0) {
		uint32_t idx = w->cas_ht[slot] - 1;
		if (memcmp(w->cas[idx].sha256, digest, HW_SHA256_LEN) == 0) {
			w->cas[idx].ref_count++;
			w->stats.cas_total_refs++;
			w->stats.cas_dedup_saved_bytes += len;
			*id_out = idx;
			return 0;
		}
		slot = (slot + 1) & mask;
	}
	if (w->cas_count == w->cas_cap) {
		size_t ncap = w->cas_cap ? w->cas_cap * 2 : 64;
		hwpk_cas_item *nc = realloc(w->cas, ncap * sizeof(*nc));
		if (!nc) return -1;
		w->cas = nc;
		w->cas_cap = ncap;
	}
	uint8_t *copy = malloc(len ? len : 1);
	if (!copy) return -1;
	if (len) memcpy(copy, data, len);
	uint32_t id = (uint32_t)w->cas_count++;
	memset(&w->cas[id], 0, sizeof(w->cas[id]));
	memcpy(w->cas[id].sha256, digest, HW_SHA256_LEN);
	w->cas[id].raw = copy;
	w->cas[id].raw_len = len;
	w->cas[id].kind = kind;
	w->cas[id].ref_count = 1;
	w->cas_ht[slot] = id + 1;
	w->stats.cas_unique_blobs = w->cas_count;
	w->stats.cas_total_refs++;
	w->stats.cas_raw_bytes += len;
	*id_out = id;
	return 0;
}

hw_hwpk_writer *hw_hwpk_writer_new(const hw_hwpk_pack_opts *opts) {
	hw_hwpk_writer *w = calloc(1, sizeof(*w));
	if (!w) return NULL;
	if (opts) {
		w->opts = *opts;
	} else {
		w->opts.compression_level = 12;
		w->opts.train_dict = 1;
		w->opts.dict_max_bytes = 65536;
		w->opts.enable_ldm = 1;
		w->opts.window_log = 24;
	}
	if (w->opts.compression_level == 0) w->opts.compression_level = 12;
	if (w->opts.dict_max_bytes == 0) w->opts.dict_max_bytes = 65536;
	if (w->opts.window_log > HW_HWPK_MAX_WINDOW_LOG) w->opts.window_log = HW_HWPK_MAX_WINDOW_LOG;
	return w;
}

void hw_hwpk_writer_free(hw_hwpk_writer *w) {
	if (!w) return;
	for (size_t i = 0; i < w->str_count; i++) free(w->strs[i].data);
	free(w->strs);
	free(w->str_ht);
	for (size_t i = 0; i < w->cas_count; i++) free(w->cas[i].raw);
	free(w->cas);
	free(w->cas_ht);
	for (size_t i = 0; i < w->entry_count; i++) free(w->entries[i].payload);
	free(w->entries);
	free(w);
}

void hw_hwpk_writer_stats(const hw_hwpk_writer *w, hw_hwpk_stats *out) {
	if (!w || !out) return;
	*out = w->stats;
}

// ---- Columnar SoA encoder for hw_rcc_place ----------------------------------------------------

#define HWPK_PLACE_PAYLOAD_VER 1u

enum hwpk_col_enc {
	ENC_CONST_RAW = 0,
	ENC_BOOL_BITS = 1,
	ENC_CFRAME = 2,
	ENC_FLOAT_VEC = 3,
	ENC_PALETTE = 4,
	ENC_DELTA_I32 = 5,
	ENC_TRANSPOSED = 6,
	ENC_STR_MIXED = 7,
	ENC_VAR_RAW = 8
};

typedef struct prop_col_build {
	uint32_t class_idx;
	uint32_t name_str_id;
	uint8_t prop_type;
	uint8_t cas_kind;
	uint8_t force_cas;
	const hw_rcc_prop **vals; // length = class_inst_count, NULL if absent on that instance
	size_t slot_count;
	size_t present_count;
} prop_col_build;

static uint8_t classify_prop_cas_kind(const char *name, uint8_t *force_cas_out) {
	if (force_cas_out) *force_cas_out = 0;
	if (!name) return HW_HWPK_CAS_BINARY_STRING;
	if (strcmp(name, "Source") == 0 || strcmp(name, "LinkedSource") == 0) {
		if (force_cas_out) *force_cas_out = 1;
		return HW_HWPK_CAS_SCRIPT;
	}
	if (strcmp(name, "MeshData") == 0 || strcmp(name, "PhysicalConfigData") == 0 || strcmp(name, "ChildData") == 0 ||
	    strcmp(name, "SolidMeshHolder") == 0 || strcmp(name, "PhysicsGrid") == 0 || strcmp(name, "SmoothGrid") == 0) {
		return HW_HWPK_CAS_MESH;
	}
	if (strcmp(name, "TextureData") == 0 || strcmp(name, "MaterialColors") == 0 || strcmp(name, "ImageData") == 0) {
		return HW_HWPK_CAS_TEXTURE;
	}
	return HW_HWPK_CAS_BINARY_STRING;
}

static int encode_palette_col(hw_buf *out, const hw_rcc_prop *const *vals, size_t m, size_t elem_size) {
	uint8_t pal[256 * 12]; // max elem_size = 12 (Color3 = 3 floats)
	size_t pal_len = 0;
	uint8_t *idxs = malloc(m ? m : 1);
	if (!idxs) return -1;

	int overflow = 0;
	for (size_t i = 0; i < m; i++) {
		const uint8_t *raw = vals[i]->raw;
		size_t found = pal_len;
		for (size_t k = 0; k < pal_len; k++) {
			if (memcmp(pal + k * elem_size, raw, elem_size) == 0) {
				found = k;
				break;
			}
		}
		if (found == pal_len) {
			if (pal_len >= 256) {
				overflow = 1;
				break;
			}
			memcpy(pal + pal_len * elem_size, raw, elem_size);
			pal_len++;
		}
		idxs[i] = (uint8_t)found;
	}

	if (overflow) {
		free(idxs);
		return 1; // caller falls back to ENC_TRANSPOSED
	}

	int rc = buf_put_u8(out, ENC_PALETTE);
	rc |= buf_put_u8(out, (uint8_t)elem_size);
	rc |= varint_put(out, pal_len);
	rc |= hw_buf_append(out, pal, pal_len * elem_size);
	if (rc == 0 && pal_len > 1) {
		if (pal_len <= 2) {
			size_t nb = (m + 7) / 8;
			uint8_t *packed = calloc(nb ? nb : 1, 1);
			if (!packed) {
				free(idxs);
				return -1;
			}
			for (size_t i = 0; i < m; i++) packed[i >> 3] |= (uint8_t)((idxs[i] & 1u) << (i & 7));
			rc = hw_buf_append(out, packed, nb);
			free(packed);
		} else if (pal_len <= 4) {
			size_t nb = (m + 3) / 4;
			uint8_t *packed = calloc(nb ? nb : 1, 1);
			if (!packed) {
				free(idxs);
				return -1;
			}
			for (size_t i = 0; i < m; i++) packed[i >> 2] |= (uint8_t)((idxs[i] & 3u) << ((i & 3) * 2));
			rc = hw_buf_append(out, packed, nb);
			free(packed);
		} else if (pal_len <= 16) {
			size_t nb = (m + 1) / 2;
			uint8_t *packed = calloc(nb ? nb : 1, 1);
			if (!packed) {
				free(idxs);
				return -1;
			}
			for (size_t i = 0; i < m; i++) packed[i >> 1] |= (uint8_t)((idxs[i] & 0xfu) << ((i & 1) * 4));
			rc = hw_buf_append(out, packed, nb);
			free(packed);
		} else {
			rc = hw_buf_append(out, idxs, m);
		}
	}
	free(idxs);
	return rc;
}

static int encode_column(hw_hwpk_writer *w, hw_buf *out, const prop_col_build *col, int *used_cas) {
	if (varint_put(out, col->class_idx) != 0 || varint_put(out, col->name_str_id) != 0 ||
	    buf_put_u8(out, col->prop_type) != 0) {
		return -1;
	}

	// Presence bitmap
	if (col->present_count == col->slot_count) {
		if (buf_put_u8(out, 1) != 0) return -1;
	} else {
		if (buf_put_u8(out, 0) != 0) return -1;
		size_t nb = (col->slot_count + 7) / 8;
		uint8_t *bm = calloc(nb ? nb : 1, 1);
		if (!bm) return -1;
		for (size_t i = 0; i < col->slot_count; i++) {
			if (col->vals[i]) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
		}
		int rc = hw_buf_append(out, bm, nb);
		free(bm);
		if (rc != 0) return -1;
	}

	size_t m = col->present_count;
	const hw_rcc_prop **pv = malloc((m ? m : 1) * sizeof(*pv));
	if (!pv) return -1;
	size_t k = 0;
	for (size_t i = 0; i < col->slot_count; i++) {
		if (col->vals[i]) pv[k++] = col->vals[i];
	}

	int rc = 0;
	// Check if all present values have identical raw length and bytes
	int fixed_len = 1;
	int all_same = (m > 0);
	size_t len0 = m > 0 ? pv[0]->raw_len : 0;
	for (size_t i = 1; i < m; i++) {
		if (pv[i]->raw_len != len0) {
			fixed_len = 0;
			all_same = 0;
			break;
		}
		if (all_same && len0 > 0 && memcmp(pv[i]->raw, pv[0]->raw, len0) != 0) all_same = 0;
	}

	// String-like types go through Global String Table / Global CAS (even when all_same)
	if (col->prop_type == HW_RCC_PT_STRING || col->prop_type == HW_RCC_PT_CONTENT || col->prop_type == HW_RCC_PT_FONT) {
		rc |= buf_put_u8(out, ENC_STR_MIXED);
		if (all_same && m > 0) {
			rc |= buf_put_u8(out, 1);
			int use_cas = (col->force_cas || len0 >= 64);
			uint32_t id = 0;
			if (use_cas) {
				rc |= cas_intern(w, pv[0]->raw ? pv[0]->raw : (const uint8_t *)"", len0, col->cas_kind, &id);
				*used_cas = 1;
			} else {
				rc |= strtab_intern(w, pv[0]->raw ? (const char *)pv[0]->raw : "", len0, &id);
			}
			rc |= buf_put_u8(out, (uint8_t)use_cas);
			rc |= varint_put(out, id);
		} else {
			rc |= buf_put_u8(out, 0);
			size_t nb = (m + 7) / 8;
			uint8_t *is_cas = calloc(nb ? nb : 1, 1);
			uint32_t *ids = malloc((m ? m : 1) * sizeof(uint32_t));
			if (!is_cas || !ids) {
				free(is_cas);
				free(ids);
				free(pv);
				return -1;
			}
			for (size_t i = 0; i < m && rc == 0; i++) {
				int use_cas = (col->force_cas || pv[i]->raw_len >= 64);
				if (use_cas) {
					is_cas[i >> 3] |= (uint8_t)(1u << (i & 7));
					rc |= cas_intern(w, pv[i]->raw ? pv[i]->raw : (const uint8_t *)"", pv[i]->raw_len, col->cas_kind,
					                 &ids[i]);
					*used_cas = 1;
				} else {
					rc |= strtab_intern(w, pv[i]->raw ? (const char *)pv[i]->raw : "", pv[i]->raw_len, &ids[i]);
				}
			}
			if (rc == 0) rc |= hw_buf_append(out, is_cas, nb);
			for (size_t i = 0; i < m && rc == 0; i++) rc |= varint_put(out, ids[i]);
			free(is_cas);
			free(ids);
		}
		free(pv);
		return rc;
	}

	// Constant shortcut for all other types (and empty columns)
	if (m == 0) {
		rc |= buf_put_u8(out, ENC_CONST_RAW);
		rc |= varint_put(out, 0);
		free(pv);
		return rc;
	}
	if (all_same) {
		rc |= buf_put_u8(out, ENC_CONST_RAW);
		rc |= varint_put(out, len0);
		if (len0 > 0) rc |= hw_buf_append(out, pv[0]->raw, len0);
		free(pv);
		return rc;
	}

	// Domain-aware coding by property type
	if (col->prop_type == HW_RCC_PT_BOOL && fixed_len && len0 == 1) {
		int all_bit = 1;
		for (size_t i = 0; i < m; i++) {
			if (pv[i]->raw[0] > 1) {
				all_bit = 0;
				break;
			}
		}
		if (all_bit) {
			rc |= buf_put_u8(out, ENC_BOOL_BITS);
			size_t nb = (m + 7) / 8;
			uint8_t *bits = calloc(nb ? nb : 1, 1);
			if (!bits) {
				free(pv);
				return -1;
			}
			for (size_t i = 0; i < m; i++) {
				if (pv[i]->raw[0]) bits[i >> 3] |= (uint8_t)(1u << (i & 7));
			}
			rc |= hw_buf_append(out, bits, nb);
			free(bits);
			free(pv);
			return rc;
		}
	}

	if (col->prop_type == HW_RCC_PT_CFRAME && fixed_len && len0 == 48) {
		rc |= buf_put_u8(out, ENC_CFRAME);
		size_t obytes = (m * 5 + 7) / 8;
		uint8_t *obits = calloc(obytes ? obytes : 1, 1);
		float *px = malloc((m ? m : 1) * sizeof(float));
		float *py = malloc((m ? m : 1) * sizeof(float));
		float *pz = malloc((m ? m : 1) * sizeof(float));
		hw_buf custom_rots;
		hw_buf_init(&custom_rots);
		size_t custom_count = 0;
		if (!obits || !px || !py || !pz) {
			free(obits);
			free(px);
			free(py);
			free(pz);
			hw_buf_free(&custom_rots);
			free(pv);
			return -1;
		}
		for (size_t i = 0; i < m && rc == 0; i++) {
			float v[12];
			memcpy(v, pv[i]->raw, 48);
			px[i] = v[0];
			py[i] = v[1];
			pz[i] = v[2];
			uint8_t code = orient24_encode_exact(v + 3);
			size_t bitpos = i * 5;
			for (unsigned b = 0; b < 5; b++) {
				if ((code >> b) & 1u) obits[(bitpos + b) >> 3] |= (uint8_t)(1u << ((bitpos + b) & 7));
			}
			if (code == 0) {
				rc |= hw_buf_append(&custom_rots, v + 3, 36);
				custom_count++;
			}
		}
		if (rc == 0) rc |= hw_buf_append(out, obits, obytes);
		if (rc == 0) rc |= varint_put(out, custom_count);
		if (rc == 0 && custom_count > 0) {
			uint8_t *tr = malloc(custom_count * 36);
			if (!tr) {
				rc = -1;
			} else {
				byte_transpose(custom_rots.data, tr, custom_count * 9, 4);
				rc |= hw_buf_append(out, tr, custom_count * 36);
				free(tr);
			}
		}
		if (rc == 0) rc |= encode_float_col(out, px, m);
		if (rc == 0) rc |= encode_float_col(out, py, m);
		if (rc == 0) rc |= encode_float_col(out, pz, m);
		free(obits);
		free(px);
		free(py);
		free(pz);
		hw_buf_free(&custom_rots);
		free(pv);
		return rc;
	}

	if ((col->prop_type == HW_RCC_PT_VECTOR3 || col->prop_type == HW_RCC_PT_VECTOR2 ||
	     col->prop_type == HW_RCC_PT_FLOAT) &&
	    fixed_len && (len0 == 4 || len0 == 8 || len0 == 12)) {
		size_t comps = len0 / 4;
		rc |= buf_put_u8(out, ENC_FLOAT_VEC);
		rc |= buf_put_u8(out, (uint8_t)comps);
		float *axis = malloc((m ? m : 1) * sizeof(float));
		if (!axis) {
			free(pv);
			return -1;
		}
		for (size_t c = 0; c < comps && rc == 0; c++) {
			for (size_t i = 0; i < m; i++) memcpy(&axis[i], pv[i]->raw + c * 4, 4);
			rc |= encode_float_col(out, axis, m);
		}
		free(axis);
		free(pv);
		return rc;
	}

	if ((col->prop_type == HW_RCC_PT_BRICKCOLOR && fixed_len && len0 == 4) ||
	    (col->prop_type == HW_RCC_PT_COLOR3 && fixed_len && len0 == 12) ||
	    (col->prop_type == HW_RCC_PT_COLOR3U8 && fixed_len && len0 == 3)) {
		int prc = encode_palette_col(out, pv, m, len0);
		if (prc <= 0) {
			free(pv);
			return prc;
		}
		// Fall through to ENC_TRANSPOSED if >256 unique colors
	}

	if (col->prop_type == HW_RCC_PT_REF && fixed_len && len0 == 4) {
		rc |= buf_put_u8(out, ENC_DELTA_I32);
		int32_t prev = 0;
		for (size_t i = 0; i < m && rc == 0; i++) {
			int32_t v;
			memcpy(&v, pv[i]->raw, 4);
			rc |= varint_put(out, zigzag_enc((int64_t)v - (int64_t)prev));
			prev = v;
		}
		free(pv);
		return rc;
	}

	// Fixed-size numeric/struct types: byte-transposed planes
	if (fixed_len && m > 0 && len0 > 0 && len0 <= 255) {
		if (m > SIZE_MAX / len0) {
			free(pv);
			return -1;
		}
		rc |= buf_put_u8(out, ENC_TRANSPOSED);
		rc |= buf_put_u8(out, (uint8_t)len0);
		uint8_t *flat = malloc(m * len0);
		uint8_t *tr = malloc(m * len0);
		if (!flat || !tr) {
			free(flat);
			free(tr);
			free(pv);
			return -1;
		}
		for (size_t i = 0; i < m; i++) memcpy(flat + i * len0, pv[i]->raw, len0);
		byte_transpose(flat, tr, m, len0);
		rc |= hw_buf_append(out, tr, m * len0);
		free(flat);
		free(tr);
		free(pv);
		return rc;
	}

	// Generic variable-length fallback
	rc |= buf_put_u8(out, ENC_VAR_RAW);
	for (size_t i = 0; i < m && rc == 0; i++) {
		rc |= varint_put(out, pv[i]->raw_len);
		if (pv[i]->raw_len > 0) rc |= hw_buf_append(out, pv[i]->raw, pv[i]->raw_len);
	}
	free(pv);
	return rc;
}

int hw_hwpk_pack_place(hw_hwpk_writer *w, uint64_t place_id, const char *name, const hw_rcc_place *place) {
	if (!w || !place) return -1;
	if (place->class_count > UINT32_MAX || place->instance_count > UINT32_MAX ||
	    place->shared_string_count > UINT32_MAX) {
		return -1;
	}
	if (place->shared_string_count > 0 && (!place->shared_strings || !place->shared_string_lens)) return -1;
	if (place->class_count > 0 && !place->classes) return -1;
	if (place->instance_count > 0 && !place->instances) return -1;

	uint32_t name_str_id = HW_HWPK_STR_NONE;
	if (name && name[0]) {
		if (strtab_intern(w, name, strlen(name), &name_str_id) != 0) return -1;
	}

	hw_buf payload;
	hw_buf_init(&payload);
	int used_cas = 0;
	int rc = 0;

	rc |= buf_put_u8(&payload, HWPK_PLACE_PAYLOAD_VER);

	// 1. SharedStrings -> Global CAS
	rc |= varint_put(&payload, place->shared_string_count);
	for (size_t i = 0; i < place->shared_string_count && rc == 0; i++) {
		uint32_t cid = 0;
		const void *sdata = place->shared_strings[i] ? (const void *)place->shared_strings[i] : (const void *)"";
		rc |= cas_intern(w, sdata, place->shared_string_lens[i], HW_HWPK_CAS_SHARED_STRING, &cid);
		rc |= varint_put(&payload, cid);
		used_cas = 1;
	}

	// 2. Classes
	rc |= varint_put(&payload, place->class_count);
	size_t is_svc_bytes = (place->class_count + 7) / 8;
	uint8_t *is_svc = calloc(is_svc_bytes ? is_svc_bytes : 1, 1);
	if (!is_svc) {
		hw_buf_free(&payload);
		return -1;
	}
	for (size_t i = 0; i < place->class_count && rc == 0; i++) {
		const char *cname = place->classes[i].name ? place->classes[i].name : "";
		uint32_t cname_id = 0;
		rc |= strtab_intern(w, cname, strlen(cname), &cname_id);
		rc |= varint_put(&payload, place->classes[i].id);
		rc |= varint_put(&payload, cname_id);
		rc |= varint_put(&payload, place->classes[i].instance_count);
		if (place->classes[i].is_service) is_svc[i >> 3] |= (uint8_t)(1u << (i & 7));
	}
	if (rc == 0) rc |= hw_buf_append(&payload, is_svc, is_svc_bytes);
	free(is_svc);

	// Map class_id -> class_idx
	size_t n_cls = place->class_count;
	size_t n_inst = place->instance_count;
	size_t *cls_inst_counts = calloc(n_cls ? n_cls : 1, sizeof(size_t));
	uint32_t *inst_cls_idx = malloc((n_inst ? n_inst : 1) * sizeof(uint32_t));
	size_t *inst_cls_slot = malloc((n_inst ? n_inst : 1) * sizeof(size_t));
	size_t std_bm_bytes = (n_inst + 7) / 8;
	uint8_t *std_bm = calloc(std_bm_bytes ? std_bm_bytes : 1, 1);
	if (!cls_inst_counts || !inst_cls_idx || !inst_cls_slot || !std_bm) {
		free(cls_inst_counts);
		free(inst_cls_idx);
		free(inst_cls_slot);
		free(std_bm);
		hw_buf_free(&payload);
		return -1;
	}

	// 3. Instances header: standard_ref bitmap + special refs + RLE class_idx + delta-varint parent
	size_t active_count = 0;
	size_t special_count = 0;
	for (size_t i = 0; i < n_inst; i++) {
		int32_t ref = place->instances[i].ref;
		if (ref == (int32_t)i) {
			std_bm[i >> 3] |= (uint8_t)(1u << (i & 7));
		} else if (ref >= 0) {
			special_count++;
		}
		if (ref >= 0) {
			uint32_t cidx = 0;
			int found_cls = 0;
			for (size_t c = 0; c < n_cls; c++) {
				if (place->classes[c].id == place->instances[i].class_id) {
					cidx = (uint32_t)c;
					found_cls = 1;
					break;
				}
			}
			if (!found_cls) {
				free(cls_inst_counts);
				free(inst_cls_idx);
				free(inst_cls_slot);
				free(std_bm);
				hw_buf_free(&payload);
				return -1;
			}
			inst_cls_idx[i] = cidx;
			inst_cls_slot[i] = n_cls ? cls_inst_counts[cidx]++ : 0;
			active_count++;
		} else {
			inst_cls_idx[i] = UINT32_MAX;
			inst_cls_slot[i] = 0;
		}
	}

	rc |= varint_put(&payload, n_inst);
	rc |= hw_buf_append(&payload, std_bm, std_bm_bytes);
	rc |= varint_put(&payload, special_count);
	for (size_t i = 0; i < n_inst && rc == 0; i++) {
		int32_t ref = place->instances[i].ref;
		if (ref >= 0 && ref != (int32_t)i) {
			rc |= varint_put(&payload, i);
			rc |= varint_put(&payload, zigzag_enc(ref));
		}
	}
	rc |= varint_put(&payload, active_count);

	// RLE class_idx stream for active instances
	{
		size_t run_len = 0;
		uint32_t run_cls = 0;
		for (size_t i = 0; i < n_inst && rc == 0; i++) {
			if (place->instances[i].ref < 0) continue;
			uint32_t cidx = inst_cls_idx[i];
			if (run_len == 0) {
				run_cls = cidx;
				run_len = 1;
			} else if (cidx == run_cls) {
				run_len++;
			} else {
				rc |= varint_put(&payload, run_cls);
				rc |= varint_put(&payload, run_len);
				run_cls = cidx;
				run_len = 1;
			}
		}
		if (run_len > 0 && rc == 0) {
			rc |= varint_put(&payload, run_cls);
			rc |= varint_put(&payload, run_len);
		}
	}

	// Delta-zigzag-varint parent indices for active instances
	{
		int64_t prev_parent = -1;
		for (size_t i = 0; i < n_inst && rc == 0; i++) {
			if (place->instances[i].ref < 0) continue;
			int64_t par = place->instances[i].parent;
			rc |= varint_put(&payload, zigzag_enc(par - prev_parent));
			prev_parent = par;
		}
	}

	// 4. Group properties into Columnar SoA columns per (class_idx, name_str_id, prop_type)
	prop_col_build *cols = NULL;
	size_t col_count = 0;
	size_t col_cap = 0;

	for (size_t i = 0; i < n_inst && rc == 0; i++) {
		if (place->instances[i].ref < 0) continue;
		uint32_t cidx = inst_cls_idx[i];
		size_t slot = inst_cls_slot[i];
		const hw_rcc_instance *in = &place->instances[i];
		for (size_t p = 0; p < in->prop_count && rc == 0; p++) {
			const hw_rcc_prop *pr = &in->props[p];
			const char *pname = pr->name ? pr->name : "";
			uint32_t pname_id = 0;
			if (strtab_intern(w, pname, strlen(pname), &pname_id) != 0) {
				rc = -1;
				break;
			}
			// Find existing column where slot is still empty
			size_t found = col_count;
			for (size_t ci = 0; ci < col_count; ci++) {
				if (cols[ci].class_idx == cidx && cols[ci].name_str_id == pname_id && cols[ci].prop_type == pr->type &&
				    cols[ci].vals[slot] == NULL) {
					found = ci;
					break;
				}
			}
			if (found == col_count) {
				if (col_count == col_cap) {
					size_t ncap = col_cap ? col_cap * 2 : 64;
					prop_col_build *nc = realloc(cols, ncap * sizeof(*nc));
					if (!nc) {
						rc = -1;
						break;
					}
					cols = nc;
					col_cap = ncap;
				}
				size_t sc = n_cls ? cls_inst_counts[cidx] : 1;
				const hw_rcc_prop **v = calloc(sc ? sc : 1, sizeof(*v));
				if (!v) {
					rc = -1;
					break;
				}
				cols[col_count].class_idx = cidx;
				cols[col_count].name_str_id = pname_id;
				cols[col_count].prop_type = pr->type;
				cols[col_count].cas_kind = classify_prop_cas_kind(pname, &cols[col_count].force_cas);
				cols[col_count].vals = v;
				cols[col_count].slot_count = sc;
				cols[col_count].present_count = 0;
				found = col_count++;
			}
			cols[found].vals[slot] = pr;
			cols[found].present_count++;
		}
	}

	if (rc == 0) rc |= varint_put(&payload, col_count);
	for (size_t ci = 0; ci < col_count && rc == 0; ci++) {
		rc |= encode_column(w, &payload, &cols[ci], &used_cas);
	}

	for (size_t ci = 0; ci < col_count; ci++) free((void *)cols[ci].vals);
	free(cols);
	free(cls_inst_counts);
	free(inst_cls_idx);
	free(inst_cls_slot);
	free(std_bm);

	if (rc != 0) {
		hw_buf_free(&payload);
		return -1;
	}

	// Queue pending entry
	if (w->entry_count == w->entry_cap) {
		size_t ncap = w->entry_cap ? w->entry_cap * 2 : 32;
		hwpk_pending_entry *ne = realloc(w->entries, ncap * sizeof(*ne));
		if (!ne) {
			hw_buf_free(&payload);
			return -1;
		}
		w->entries = ne;
		w->entry_cap = ncap;
	}
	hwpk_pending_entry *e = &w->entries[w->entry_count++];
	memset(e, 0, sizeof(*e));
	e->place_id = place_id;
	e->kind = HW_HWPK_ENTRY_PLACE;
	e->flags = (uint16_t)(HW_HWPK_EFLAG_COLUMNAR_SOA | (used_cas ? HW_HWPK_EFLAG_USES_CAS : 0));
	e->name_str_id = name_str_id;
	e->payload = payload.data;
	e->payload_len = payload.len;
	e->meta0 = (uint32_t)place->class_count;
	e->meta1 = (uint32_t)place->instance_count;
	e->meta2 = (uint32_t)place->shared_string_count;

	w->stats.entry_count++;
	w->stats.place_count++;
	w->stats.entry_raw_bytes += payload.len;
	return 0;
}

int hw_hwpk_pack_asset(hw_hwpk_writer *w, uint64_t asset_id, const char *name, const char *mime, uint8_t cas_kind,
                       const void *data, size_t len) {
	if (!w || (!data && len > 0) || len > UINT32_MAX) return -1;

	uint32_t name_str_id = HW_HWPK_STR_NONE;
	if (name && name[0]) {
		if (strtab_intern(w, name, strlen(name), &name_str_id) != 0) return -1;
	}
	uint32_t mime_str_id = HW_HWPK_STR_NONE;
	if (mime && mime[0]) {
		if (strtab_intern(w, mime, strlen(mime), &mime_str_id) != 0) return -1;
	}

	uint32_t cas_id = 0;
	if (cas_intern(w, data ? data : (const void *)"", len, cas_kind, &cas_id) != 0) return -1;

	if (w->entry_count == w->entry_cap) {
		size_t ncap = w->entry_cap ? w->entry_cap * 2 : 32;
		hwpk_pending_entry *ne = realloc(w->entries, ncap * sizeof(*ne));
		if (!ne) return -1;
		w->entries = ne;
		w->entry_cap = ncap;
	}
	hwpk_pending_entry *e = &w->entries[w->entry_count++];
	memset(e, 0, sizeof(*e));
	e->place_id = asset_id;
	e->kind = HW_HWPK_ENTRY_ASSET;
	e->flags = HW_HWPK_EFLAG_USES_CAS;
	e->name_str_id = name_str_id;
	e->payload = NULL;
	e->payload_len = len;
	e->meta0 = mime_str_id;
	e->meta1 = cas_id;
	e->meta2 = cas_kind;

	w->stats.entry_count++;
	w->stats.asset_count++;
	return 0;
}

// ---- Archive finalization (dict training + compression + TOC + Footer) ------------------------

static int train_zstd_dict(const hw_hwpk_writer *w, uint8_t **dict_out, size_t *dict_len_out) {
	*dict_out = NULL;
	*dict_len_out = 0;
	if (w->opts.force_raw || !w->opts.train_dict) return 0;
	const hwpk_zstd_api *z = hwpk_zstd();
	if (!z || !z->have_dict) return 0;

	// Collect samples from place payloads and medium CAS blobs (scripts/shared strings)
	const size_t max_sample_total = 8u << 20;
	const size_t max_single_sample = 64u << 10;
	size_t nb_samples = 0;
	size_t total_bytes = 0;

	for (size_t i = 0; i < w->entry_count && total_bytes < max_sample_total; i++) {
		if (w->entries[i].kind != HW_HWPK_ENTRY_PLACE || w->entries[i].payload_len < 64) continue;
		size_t sl = w->entries[i].payload_len;
		if (sl > max_single_sample) sl = max_single_sample;
		total_bytes += sl;
		nb_samples++;
	}
	for (size_t i = 0; i < w->cas_count && total_bytes < max_sample_total; i++) {
		if (w->cas[i].raw_len < 64 || w->cas[i].raw_len > (256u << 10)) continue;
		size_t sl = w->cas[i].raw_len;
		if (sl > max_single_sample) sl = max_single_sample;
		total_bytes += sl;
		nb_samples++;
	}
	if (nb_samples < 5 || total_bytes < 32768) return 0;

	uint8_t *sbuf = malloc(total_bytes);
	size_t *ssizes = malloc(nb_samples * sizeof(size_t));
	if (!sbuf || !ssizes) {
		free(sbuf);
		free(ssizes);
		return -1;
	}
	size_t off = 0;
	size_t si = 0;
	for (size_t i = 0; i < w->entry_count && si < nb_samples; i++) {
		if (w->entries[i].kind != HW_HWPK_ENTRY_PLACE || w->entries[i].payload_len < 64) continue;
		size_t sl = w->entries[i].payload_len;
		if (sl > max_single_sample) sl = max_single_sample;
		if (off + sl > total_bytes) break;
		memcpy(sbuf + off, w->entries[i].payload, sl);
		ssizes[si++] = sl;
		off += sl;
	}
	for (size_t i = 0; i < w->cas_count && si < nb_samples; i++) {
		if (w->cas[i].raw_len < 64 || w->cas[i].raw_len > (256u << 10)) continue;
		size_t sl = w->cas[i].raw_len;
		if (sl > max_single_sample) sl = max_single_sample;
		if (off + sl > total_bytes) break;
		memcpy(sbuf + off, w->cas[i].raw, sl);
		ssizes[si++] = sl;
		off += sl;
	}

	size_t dcap = w->opts.dict_max_bytes;
	if (dcap > total_bytes / 10) dcap = total_bytes / 10;
	if (dcap < 4096) dcap = 4096;
	uint8_t *dbuf = malloc(dcap);
	if (!dbuf) {
		free(sbuf);
		free(ssizes);
		return -1;
	}
	size_t dsz = z->train_from_buffer(dbuf, dcap, sbuf, ssizes, (unsigned)si);
	free(sbuf);
	free(ssizes);
	if (z->is_error(dsz) || dsz == 0) {
		free(dbuf);
		return 0;
	}
	*dict_out = dbuf;
	*dict_len_out = dsz;
	return 0;
}

int hw_hwpk_writer_finish_buf(hw_hwpk_writer *w, hw_buf *out) {
	if (!w || !out) return -1;

	const hwpk_zstd_api *z = w->opts.force_raw ? NULL : hwpk_zstd();
	void *cctx = (z && z->have_advanced) ? z->create_cctx() : NULL;
	uint8_t *dict_buf = NULL;
	size_t dict_len = 0;
	void *cdict = NULL;

	hw_buf strtab_raw;
	hw_buf_init(&strtab_raw);
	uint8_t *strtab_comp = NULL;
	size_t strtab_comp_len = 0;
	uint8_t strtab_codec = HW_HWPK_CODEC_RAW;

	hw_hwpk_toc_entry *toc = NULL;
	int rc = 0;

	// 1. Serialize & compress Global String Table
	if (varint_put(&strtab_raw, w->str_count) != 0) goto fail;
	for (size_t i = 0; i < w->str_count; i++) {
		if (varint_put(&strtab_raw, w->strs[i].len) != 0) goto fail;
		if (w->strs[i].len > 0 && hw_buf_append(&strtab_raw, w->strs[i].data, w->strs[i].len) != 0) goto fail;
	}
	if (strtab_raw.len > UINT32_MAX || w->str_count > UINT32_MAX) goto fail;
	if (zstd_compress_block(cctx, NULL, strtab_raw.data, strtab_raw.len, w->opts.compression_level, 0, 0,
	                        w->opts.force_raw, &strtab_comp, &strtab_comp_len, &strtab_codec) != 0) {
		goto fail;
	}
	if (strtab_comp_len > UINT32_MAX) goto fail;

	// 2. Optional Zstd dictionary training
	if (train_zstd_dict(w, &dict_buf, &dict_len) != 0) goto fail;
	if (dict_buf && dict_len > 0 && z && z->have_dict) {
		cdict = z->create_cdict(dict_buf, dict_len, w->opts.compression_level);
		if (!cdict) {
			free(dict_buf);
			dict_buf = NULL;
			dict_len = 0;
		}
	}

	// 3. Reserve 80-byte Header
	size_t start_off = out->len;
	uint8_t hdr_bytes[HW_HWPK_HEADER_SIZE];
	memset(hdr_bytes, 0, sizeof(hdr_bytes));
	if (hw_buf_append(out, hdr_bytes, sizeof(hdr_bytes)) != 0) goto fail;

	// 4. Write Global String Table
	hw_hwpk_header hdr;
	memset(&hdr, 0, sizeof(hdr));
	hdr.version = HW_HWPK_VERSION;
	hdr.header_size = HW_HWPK_HEADER_SIZE;
	if (dict_len > 0) hdr.flags |= HW_HWPK_FLAG_HAS_DICT;
	if (w->opts.enable_ldm && !w->opts.force_raw && z && z->have_advanced) hdr.flags |= HW_HWPK_FLAG_LDM;
	if (strtab_codec == HW_HWPK_CODEC_ZSTD) hdr.flags |= HW_HWPK_FLAG_STRTAB_ZSTD;

	hdr.strtab_offset = (uint64_t)(out->len - start_off);
	hdr.strtab_comp_len = (uint32_t)strtab_comp_len;
	hdr.strtab_raw_len = (uint32_t)strtab_raw.len;
	hdr.strtab_count = (uint32_t)w->str_count;
	if (strtab_comp_len > 0 && hw_buf_append(out, strtab_comp, strtab_comp_len) != 0) goto fail;
	w->stats.strtab_comp_bytes = strtab_comp_len;

	// 5. Write Zstd Dictionary
	if (dict_len > 0) {
		hdr.dict_offset = (uint64_t)(out->len - start_off);
		hdr.dict_len = (uint32_t)dict_len;
		if (hw_buf_append(out, dict_buf, dict_len) != 0) goto fail;
		w->stats.dict_bytes = dict_len;
	}

	// 6. Write Global CAS blobs
	if (w->cas_count > UINT32_MAX || w->entry_count > UINT32_MAX) goto fail;
	w->stats.cas_comp_bytes = 0;
	for (size_t i = 0; i < w->cas_count; i++) {
		if (w->cas[i].raw_len > UINT32_MAX) goto fail;
		uint8_t *cbuf = NULL;
		size_t clen = 0;
		uint8_t codec = HW_HWPK_CODEC_RAW;
		if (zstd_compress_block(cctx, cdict, w->cas[i].raw, w->cas[i].raw_len, w->opts.compression_level,
		                        w->opts.enable_ldm, w->opts.window_log, w->opts.force_raw, &cbuf, &clen, &codec) != 0) {
			goto fail;
		}
		if (clen > UINT32_MAX) {
			free(cbuf);
			goto fail;
		}
		w->cas[i].offset = (uint64_t)(out->len - start_off);
		w->cas[i].comp_len = (uint32_t)clen;
		w->cas[i].codec = codec;
		hw_sha256(cbuf, clen, w->cas[i].block_sha256);
		int arc = clen > 0 ? hw_buf_append(out, cbuf, clen) : 0;
		free(cbuf);
		if (arc != 0) goto fail;
		w->stats.cas_comp_bytes += clen;
	}

	// 7. Write Entry blocks & populate TOC records
	toc = calloc(w->entry_count ? w->entry_count : 1, sizeof(*toc));
	if (!toc) goto fail;
	w->stats.entry_comp_bytes = 0;
	for (size_t i = 0; i < w->entry_count; i++) {
		const hwpk_pending_entry *pe = &w->entries[i];
		toc[i].place_id = pe->place_id;
		toc[i].kind = pe->kind;
		toc[i].flags = pe->flags;
		toc[i].name_str_id = pe->name_str_id;
		toc[i].meta0 = pe->meta0;
		toc[i].meta1 = pe->meta1;
		toc[i].meta2 = pe->meta2;
		toc[i].meta3 = pe->meta3;

		if (pe->kind == HW_HWPK_ENTRY_ASSET) {
			uint32_t cid = pe->meta1;
			toc[i].offset = w->cas[cid].offset;
			toc[i].comp_len = w->cas[cid].comp_len;
			toc[i].raw_len = (uint32_t)w->cas[cid].raw_len;
			toc[i].codec = w->cas[cid].codec;
			memcpy(toc[i].block_sha256, w->cas[cid].block_sha256, HW_SHA256_LEN);
			memcpy(toc[i].content_sha256, w->cas[cid].sha256, HW_SHA256_LEN);
		} else {
			if (pe->payload_len > UINT32_MAX) goto fail;
			uint8_t *cbuf = NULL;
			size_t clen = 0;
			uint8_t codec = HW_HWPK_CODEC_RAW;
			if (zstd_compress_block(cctx, cdict, pe->payload, pe->payload_len, w->opts.compression_level,
			                        w->opts.enable_ldm, w->opts.window_log, w->opts.force_raw, &cbuf, &clen,
			                        &codec) != 0) {
				goto fail;
			}
			if (clen > UINT32_MAX) {
				free(cbuf);
				goto fail;
			}
			toc[i].offset = (uint64_t)(out->len - start_off);
			toc[i].comp_len = (uint32_t)clen;
			toc[i].raw_len = (uint32_t)pe->payload_len;
			toc[i].codec = codec;
			hw_sha256(cbuf, clen, toc[i].block_sha256);
			hw_sha256(pe->payload, pe->payload_len, toc[i].content_sha256);
			int arc = clen > 0 ? hw_buf_append(out, cbuf, clen) : 0;
			free(cbuf);
			if (arc != 0) goto fail;
			w->stats.entry_comp_bytes += clen;
		}
	}

	// 8. Write CAS Index Table
	hdr.cas_index_offset = (uint64_t)(out->len - start_off);
	hdr.cas_count = (uint32_t)w->cas_count;
	for (size_t i = 0; i < w->cas_count; i++) {
		hw_hwpk_cas_entry ce;
		memcpy(ce.sha256, w->cas[i].sha256, HW_SHA256_LEN);
		ce.offset = w->cas[i].offset;
		ce.comp_len = w->cas[i].comp_len;
		ce.raw_len = (uint32_t)w->cas[i].raw_len;
		ce.codec = w->cas[i].codec;
		ce.kind = w->cas[i].kind;
		ce.ref_count = w->cas[i].ref_count;
		uint8_t rec[HW_HWPK_CAS_RECORD_SIZE];
		cas_encode(&ce, rec);
		if (hw_buf_append(out, rec, sizeof(rec)) != 0) goto fail;
	}

	// 9. Write Entry TOC Table
	hdr.toc_offset = (uint64_t)(out->len - start_off);
	hdr.toc_count = (uint32_t)w->entry_count;
	for (size_t i = 0; i < w->entry_count; i++) {
		uint8_t rec[HW_HWPK_TOC_RECORD_SIZE];
		toc_encode(&toc[i], rec);
		if (hw_buf_append(out, rec, sizeof(rec)) != 0) goto fail;
	}

	// 10. Patch Header, compute index_sha256, and append Footer
	hdr.file_size = (uint64_t)(out->len - start_off) + HW_HWPK_FOOTER_SIZE;
	header_encode(&hdr, hdr_bytes);
	memcpy(out->data + start_off, hdr_bytes, HW_HWPK_HEADER_SIZE);

	hw_hwpk_footer ftr;
	memset(&ftr, 0, sizeof(ftr));
	ftr.cas_index_offset = hdr.cas_index_offset;
	ftr.cas_count = hdr.cas_count;
	ftr.toc_count = hdr.toc_count;
	ftr.toc_offset = hdr.toc_offset;
	ftr.strtab_offset = hdr.strtab_offset;
	ftr.strtab_comp_len = hdr.strtab_comp_len;
	ftr.strtab_raw_len = hdr.strtab_raw_len;

	hw_sha256_ctx sha;
	hw_sha256_init(&sha);
	hw_sha256_update(&sha, out->data + start_off, HW_HWPK_HEADER_SIZE);
	hw_sha256_update(&sha, out->data + start_off + hdr.cas_index_offset,
	                 (size_t)hdr.cas_count * HW_HWPK_CAS_RECORD_SIZE);
	hw_sha256_update(&sha, out->data + start_off + hdr.toc_offset, (size_t)hdr.toc_count * HW_HWPK_TOC_RECORD_SIZE);
	hw_sha256_final(&sha, ftr.index_sha256);

	uint8_t ftr_bytes[HW_HWPK_FOOTER_SIZE];
	footer_encode(&ftr, ftr_bytes);
	if (hw_buf_append(out, ftr_bytes, sizeof(ftr_bytes)) != 0) goto fail;

	w->stats.archive_bytes = hdr.file_size;
	goto done;

fail:
	rc = -1;
done:
	free(toc);
	free(strtab_comp);
	hw_buf_free(&strtab_raw);
	if (cdict && z) z->free_cdict(cdict);
	free(dict_buf);
	if (cctx && z) z->free_cctx(cctx);
	return rc;
}

int hw_hwpk_writer_finish_file(hw_hwpk_writer *w, const char *path) {
	if (!w || !path) return -1;
	hw_buf buf;
	hw_buf_init(&buf);
	if (hw_hwpk_writer_finish_buf(w, &buf) != 0) {
		hw_buf_free(&buf);
		return -1;
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		hw_buf_free(&buf);
		return -1;
	}
	int rc = (fwrite(buf.data, 1, buf.len, f) == buf.len) ? 0 : -1;
	if (fclose(f) != 0) rc = -1;
	hw_buf_free(&buf);
	return rc;
}

// ---- Reader implementation (O(1) random access) -----------------------------------------------

typedef struct hwpk_rstr {
	char *data;
	size_t len;
} hwpk_rstr;

struct hw_hwpk_reader {
	int fd;
	const uint8_t *mem;
	size_t mem_len;

	hw_hwpk_header hdr;
	hw_hwpk_footer ftr;

	hwpk_rstr *strs;
	size_t str_count;

	uint8_t *dict_buf;
	size_t dict_len;
	void *dctx;
	void *ddict;

	hw_hwpk_cas_entry *cas;
	size_t cas_count;
	uint32_t *cas_ht; // 0 = empty, id+1 = occupied
	size_t cas_ht_cap;

	hw_hwpk_toc_entry *toc;
	size_t toc_count;
	uint32_t *place_ht; // place_id -> toc_index+1
	size_t place_ht_cap;
	uint32_t *sha_ht; // content_sha256 -> toc_index+1
	size_t sha_ht_cap;
};

static int reader_pread(const hw_hwpk_reader *r, uint64_t off, void *dst, size_t len) {
	if (len == 0) return 0;
	if (off > r->hdr.file_size || len > r->hdr.file_size - off) return -1;
	if (r->mem) {
		if (off + len > r->mem_len) return -1;
		memcpy(dst, r->mem + off, len);
		return 0;
	}
	uint8_t *p = (uint8_t *)dst;
	size_t got = 0;
	while (got < len) {
		ssize_t n = pread(r->fd, p + got, len - got, (off_t)(off + got));
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (n == 0) return -1;
		got += (size_t)n;
	}
	return 0;
}

static size_t next_pow2(size_t n) {
	size_t p = 16;
	size_t max_p = (size_t)1u << (sizeof(size_t) * 8 - 1);
	while (p < n) {
		if (p >= max_p) return 0;
		p <<= 1;
	}
	return p;
}

static int reader_init_common(hw_hwpk_reader *r, uint64_t total_size, char *err, size_t err_cap) {
	if (total_size < HW_HWPK_HEADER_SIZE + HW_HWPK_FOOTER_SIZE) {
		set_err(err, err_cap, "file too small for HWPK header/footer");
		return -1;
	}
	r->hdr.file_size = total_size;

	uint8_t hdr_raw[HW_HWPK_HEADER_SIZE];
	uint8_t ftr_raw[HW_HWPK_FOOTER_SIZE];
	if (reader_pread(r, 0, hdr_raw, sizeof(hdr_raw)) != 0 ||
	    reader_pread(r, total_size - HW_HWPK_FOOTER_SIZE, ftr_raw, sizeof(ftr_raw)) != 0) {
		set_err(err, err_cap, "failed to read HWPK header/footer");
		return -1;
	}
	if (hw_hwpk_header_decode(hdr_raw, &r->hdr) != 0) {
		set_err(err, err_cap, "invalid HWPK header");
		return -1;
	}
	if (hw_hwpk_footer_decode(ftr_raw, &r->ftr) != 0) {
		set_err(err, err_cap, "invalid HWPK footer");
		return -1;
	}
	if (r->hdr.file_size != total_size || r->hdr.toc_offset != r->ftr.toc_offset ||
	    r->hdr.toc_count != r->ftr.toc_count || r->hdr.cas_index_offset != r->ftr.cas_index_offset ||
	    r->hdr.cas_count != r->ftr.cas_count || r->hdr.strtab_offset != r->ftr.strtab_offset ||
	    r->hdr.strtab_comp_len != r->ftr.strtab_comp_len || r->hdr.strtab_raw_len != r->ftr.strtab_raw_len) {
		set_err(err, err_cap, "HWPK header/footer mismatch");
		return -1;
	}
	if ((r->hdr.strtab_comp_len > 0 && r->hdr.strtab_offset < HW_HWPK_HEADER_SIZE) ||
	    (r->hdr.dict_len > 0 && r->hdr.dict_offset < HW_HWPK_HEADER_SIZE)) {
		set_err(err, err_cap, "HWPK section offset overlaps header");
		return -1;
	}

	// Read CAS index + Entry TOC and verify index_sha256
	if ((uint64_t)r->hdr.cas_count > total_size / HW_HWPK_CAS_RECORD_SIZE ||
	    (uint64_t)r->hdr.toc_count > total_size / HW_HWPK_TOC_RECORD_SIZE) {
		set_err(err, err_cap, "HWPK index table size exceeds archive");
		return -1;
	}
	if (r->hdr.strtab_comp_len == 0 && (r->hdr.strtab_raw_len > 0 || r->hdr.strtab_count > 0)) {
		set_err(err, err_cap, "HWPK string table metadata inconsistent");
		return -1;
	}
	size_t cas_bytes = (size_t)r->hdr.cas_count * HW_HWPK_CAS_RECORD_SIZE;
	size_t toc_bytes = (size_t)r->hdr.toc_count * HW_HWPK_TOC_RECORD_SIZE;
	uint8_t *cas_raw = malloc(cas_bytes ? cas_bytes : 1);
	uint8_t *toc_raw = malloc(toc_bytes ? toc_bytes : 1);
	if (!cas_raw || !toc_raw) {
		free(cas_raw);
		free(toc_raw);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (reader_pread(r, r->hdr.cas_index_offset, cas_raw, cas_bytes) != 0 ||
	    reader_pread(r, r->hdr.toc_offset, toc_raw, toc_bytes) != 0) {
		free(cas_raw);
		free(toc_raw);
		set_err(err, err_cap, "failed to read HWPK index tables");
		return -1;
	}

	uint8_t expected_sha[HW_SHA256_LEN];
	hw_sha256_ctx sha;
	hw_sha256_init(&sha);
	hw_sha256_update(&sha, hdr_raw, sizeof(hdr_raw));
	hw_sha256_update(&sha, cas_raw, cas_bytes);
	hw_sha256_update(&sha, toc_raw, toc_bytes);
	hw_sha256_final(&sha, expected_sha);
	if (memcmp(expected_sha, r->ftr.index_sha256, HW_SHA256_LEN) != 0) {
		free(cas_raw);
		free(toc_raw);
		set_err(err, err_cap, "HWPK index SHA-256 verification failed");
		return -1;
	}

	// Decode CAS index & build O(1) CAS hash table
	r->cas_count = r->hdr.cas_count;
	if (r->cas_count > (SIZE_MAX - 16) / 2) {
		free(cas_raw);
		free(toc_raw);
		set_err(err, err_cap, "HWPK CAS count overflow");
		return -1;
	}
	r->cas = calloc(r->cas_count ? r->cas_count : 1, sizeof(*r->cas));
	r->cas_ht_cap = next_pow2(r->cas_count * 2 + 16);
	r->cas_ht = r->cas_ht_cap ? calloc(r->cas_ht_cap, sizeof(uint32_t)) : NULL;
	if (!r->cas || !r->cas_ht) {
		free(cas_raw);
		free(toc_raw);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	size_t cmask = r->cas_ht_cap - 1;
	for (size_t i = 0; i < r->cas_count; i++) {
		if (hw_hwpk_cas_decode(cas_raw + i * HW_HWPK_CAS_RECORD_SIZE, &r->cas[i]) != 0) {
			free(cas_raw);
			free(toc_raw);
			set_err(err, err_cap, "invalid HWPK CAS record");
			return -1;
		}
		size_t slot = (size_t)(get_u64(r->cas[i].sha256) & cmask);
		while (r->cas_ht[slot] != 0) slot = (slot + 1) & cmask;
		r->cas_ht[slot] = (uint32_t)(i + 1);
	}
	free(cas_raw);

	// Decode Entry TOC & build O(1) place_id + content_sha256 hash tables
	r->toc_count = r->hdr.toc_count;
	if (r->toc_count > (SIZE_MAX - 16) / 2) {
		free(toc_raw);
		set_err(err, err_cap, "HWPK TOC count overflow");
		return -1;
	}
	r->toc = calloc(r->toc_count ? r->toc_count : 1, sizeof(*r->toc));
	r->place_ht_cap = next_pow2(r->toc_count * 2 + 16);
	r->place_ht = r->place_ht_cap ? calloc(r->place_ht_cap, sizeof(uint32_t)) : NULL;
	r->sha_ht_cap = next_pow2(r->toc_count * 2 + 16);
	r->sha_ht = r->sha_ht_cap ? calloc(r->sha_ht_cap, sizeof(uint32_t)) : NULL;
	if (!r->toc || !r->place_ht || !r->sha_ht) {
		free(toc_raw);
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	size_t pmask = r->place_ht_cap - 1;
	size_t smask = r->sha_ht_cap - 1;
	for (size_t i = 0; i < r->toc_count; i++) {
		if (hw_hwpk_toc_decode(toc_raw + i * HW_HWPK_TOC_RECORD_SIZE, &r->toc[i]) != 0) {
			free(toc_raw);
			set_err(err, err_cap, "invalid HWPK TOC record");
			return -1;
		}
		size_t pslot = (size_t)(mix_u64(r->toc[i].place_id) & pmask);
		while (r->place_ht[pslot] != 0) pslot = (pslot + 1) & pmask;
		r->place_ht[pslot] = (uint32_t)(i + 1);

		size_t sslot = (size_t)(get_u64(r->toc[i].content_sha256) & smask);
		while (r->sha_ht[sslot] != 0) sslot = (sslot + 1) & smask;
		r->sha_ht[sslot] = (uint32_t)(i + 1);
	}
	free(toc_raw);

	// Init Zstd DCtx & optional DDict
	const hwpk_zstd_api *z = hwpk_zstd();
	if (z && z->have_advanced) r->dctx = z->create_dctx();
	if (r->hdr.dict_len > 0) {
		r->dict_buf = malloc(r->hdr.dict_len);
		if (!r->dict_buf || reader_pread(r, r->hdr.dict_offset, r->dict_buf, r->hdr.dict_len) != 0) {
			set_err(err, err_cap, "failed to read HWPK zstd dictionary");
			return -1;
		}
		r->dict_len = r->hdr.dict_len;
		if (z && z->have_dict) r->ddict = z->create_ddict(r->dict_buf, r->dict_len);
	}

	// Load Global String Table
	if (r->hdr.strtab_comp_len > 0) {
		uint8_t *sc = malloc(r->hdr.strtab_comp_len);
		if (!sc || reader_pread(r, r->hdr.strtab_offset, sc, r->hdr.strtab_comp_len) != 0) {
			free(sc);
			set_err(err, err_cap, "failed to read HWPK string table");
			return -1;
		}
		uint8_t scodec = (r->hdr.flags & HW_HWPK_FLAG_STRTAB_ZSTD) ? HW_HWPK_CODEC_ZSTD : HW_HWPK_CODEC_RAW;
		uint8_t *sraw = NULL;
		int drc = zstd_decompress_block(r->dctx, NULL, sc, r->hdr.strtab_comp_len, r->hdr.strtab_raw_len, scodec, &sraw,
		                                err, err_cap);
		free(sc);
		if (drc != 0) return -1;

		size_t pos = 0;
		uint64_t scount = 0;
		if (varint_get(sraw, r->hdr.strtab_raw_len, &pos, &scount) != 0 || scount != r->hdr.strtab_count ||
		    scount > r->hdr.strtab_raw_len) {
			free(sraw);
			set_err(err, err_cap, "corrupt HWPK string table");
			return -1;
		}
		r->strs = calloc(scount ? (size_t)scount : 1, sizeof(*r->strs));
		if (!r->strs) {
			free(sraw);
			set_err(err, err_cap, "out of memory");
			return -1;
		}
		r->str_count = (size_t)scount;
		for (size_t i = 0; i < r->str_count; i++) {
			uint64_t sl = 0;
			if (varint_get(sraw, r->hdr.strtab_raw_len, &pos, &sl) != 0 || sl > r->hdr.strtab_raw_len - pos) {
				free(sraw);
				set_err(err, err_cap, "truncated HWPK string table");
				return -1;
			}
			r->strs[i].data = malloc((size_t)sl + 1);
			if (!r->strs[i].data) {
				free(sraw);
				set_err(err, err_cap, "out of memory");
				return -1;
			}
			if (sl > 0) memcpy(r->strs[i].data, sraw + pos, (size_t)sl);
			r->strs[i].data[sl] = '\0';
			r->strs[i].len = (size_t)sl;
			pos += (size_t)sl;
		}
		free(sraw);
	}
	return 0;
}

hw_hwpk_reader *hw_hwpk_reader_open_file(const char *path, char *err, size_t err_cap) {
	if (!path) {
		set_err(err, err_cap, "null path");
		return NULL;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		set_err(err, err_cap, "failed to open HWPK file");
		return NULL;
	}
	off_t sz = lseek(fd, 0, SEEK_END);
	if (sz < 0) {
		close(fd);
		set_err(err, err_cap, "failed to stat HWPK file");
		return NULL;
	}
	hw_hwpk_reader *r = calloc(1, sizeof(*r));
	if (!r) {
		close(fd);
		set_err(err, err_cap, "out of memory");
		return NULL;
	}
	r->fd = fd;
	if (reader_init_common(r, (uint64_t)sz, err, err_cap) != 0) {
		hw_hwpk_reader_close(r);
		return NULL;
	}
	return r;
}

hw_hwpk_reader *hw_hwpk_reader_open_mem(const uint8_t *data, size_t len, char *err, size_t err_cap) {
	if (!data) {
		set_err(err, err_cap, "null buffer");
		return NULL;
	}
	hw_hwpk_reader *r = calloc(1, sizeof(*r));
	if (!r) {
		set_err(err, err_cap, "out of memory");
		return NULL;
	}
	r->fd = -1;
	r->mem = data;
	r->mem_len = len;
	if (reader_init_common(r, (uint64_t)len, err, err_cap) != 0) {
		hw_hwpk_reader_close(r);
		return NULL;
	}
	return r;
}

void hw_hwpk_reader_close(hw_hwpk_reader *r) {
	if (!r) return;
	if (r->fd >= 0) close(r->fd);
	if (r->strs) {
		for (size_t i = 0; i < r->str_count; i++) free(r->strs[i].data);
		free(r->strs);
	}
	const hwpk_zstd_api *z = hwpk_zstd();
	if (r->ddict && z && z->free_ddict) z->free_ddict(r->ddict);
	if (r->dctx && z && z->free_dctx) z->free_dctx(r->dctx);
	free(r->dict_buf);
	free(r->cas);
	free(r->cas_ht);
	free(r->toc);
	free(r->place_ht);
	free(r->sha_ht);
	free(r);
}

const hw_hwpk_header *hw_hwpk_reader_header(const hw_hwpk_reader *r) {
	return r ? &r->hdr : NULL;
}

size_t hw_hwpk_reader_entry_count(const hw_hwpk_reader *r) {
	return r ? r->toc_count : 0;
}

size_t hw_hwpk_reader_cas_count(const hw_hwpk_reader *r) {
	return r ? r->cas_count : 0;
}

const hw_hwpk_toc_entry *hw_hwpk_reader_entry(const hw_hwpk_reader *r, size_t index) {
	if (!r || index >= r->toc_count) return NULL;
	return &r->toc[index];
}

const hw_hwpk_cas_entry *hw_hwpk_reader_cas_entry(const hw_hwpk_reader *r, uint32_t cas_id) {
	if (!r || cas_id >= r->cas_count) return NULL;
	return &r->cas[cas_id];
}

const char *hw_hwpk_reader_string(const hw_hwpk_reader *r, uint32_t str_id, size_t *len_out) {
	if (!r || str_id >= r->str_count) return NULL;
	if (len_out) *len_out = r->strs[str_id].len;
	return r->strs[str_id].data;
}

int hw_hwpk_reader_find_place(const hw_hwpk_reader *r, uint64_t place_id, size_t *index_out) {
	if (!r || !index_out || r->toc_count == 0) return -1;
	size_t mask = r->place_ht_cap - 1;
	size_t slot = (size_t)(mix_u64(place_id) & mask);
	while (r->place_ht[slot] != 0) {
		size_t idx = r->place_ht[slot] - 1;
		if (r->toc[idx].place_id == place_id) {
			*index_out = idx;
			return 0;
		}
		slot = (slot + 1) & mask;
	}
	return -1;
}

int hw_hwpk_reader_find_sha256(const hw_hwpk_reader *r, const uint8_t sha256[HW_SHA256_LEN], size_t *index_out) {
	if (!r || !sha256 || !index_out || r->toc_count == 0) return -1;
	size_t mask = r->sha_ht_cap - 1;
	size_t slot = (size_t)(get_u64(sha256) & mask);
	while (r->sha_ht[slot] != 0) {
		size_t idx = r->sha_ht[slot] - 1;
		if (memcmp(r->toc[idx].content_sha256, sha256, HW_SHA256_LEN) == 0) {
			*index_out = idx;
			return 0;
		}
		slot = (slot + 1) & mask;
	}
	return -1;
}

int hw_hwpk_reader_find_cas(const hw_hwpk_reader *r, const uint8_t sha256[HW_SHA256_LEN], uint32_t *cas_id_out) {
	if (!r || !sha256 || !cas_id_out || r->cas_count == 0) return -1;
	size_t mask = r->cas_ht_cap - 1;
	size_t slot = (size_t)(get_u64(sha256) & mask);
	while (r->cas_ht[slot] != 0) {
		uint32_t idx = r->cas_ht[slot] - 1;
		if (memcmp(r->cas[idx].sha256, sha256, HW_SHA256_LEN) == 0) {
			*cas_id_out = idx;
			return 0;
		}
		slot = (slot + 1) & mask;
	}
	return -1;
}

int hw_hwpk_unpack_cas(hw_hwpk_reader *r, uint32_t cas_id, uint8_t **data_out, size_t *len_out, char *err,
                       size_t err_cap) {
	if (!r || !data_out || !len_out || cas_id >= r->cas_count) {
		set_err(err, err_cap, "invalid CAS id");
		return -1;
	}
	const hw_hwpk_cas_entry *ce = &r->cas[cas_id];
	uint8_t *comp = malloc(ce->comp_len ? ce->comp_len : 1);
	if (!comp) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (reader_pread(r, ce->offset, comp, ce->comp_len) != 0) {
		free(comp);
		set_err(err, err_cap, "failed to read CAS blob");
		return -1;
	}
	uint8_t *raw = NULL;
	int rc = zstd_decompress_block(r->dctx, r->ddict, comp, ce->comp_len, ce->raw_len, ce->codec, &raw, err, err_cap);
	free(comp);
	if (rc != 0) return -1;

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(raw, ce->raw_len, digest);
	if (memcmp(digest, ce->sha256, HW_SHA256_LEN) != 0) {
		free(raw);
		set_err(err, err_cap, "CAS blob SHA-256 mismatch");
		return -1;
	}
	*data_out = raw;
	*len_out = ce->raw_len;
	return 0;
}

int hw_hwpk_unpack_asset(hw_hwpk_reader *r, size_t toc_index, uint8_t **data_out, size_t *len_out, char *err,
                         size_t err_cap) {
	if (!r || !data_out || !len_out || toc_index >= r->toc_count) {
		set_err(err, err_cap, "invalid TOC index");
		return -1;
	}
	const hw_hwpk_toc_entry *te = &r->toc[toc_index];
	if (te->kind != HW_HWPK_ENTRY_ASSET) {
		set_err(err, err_cap, "TOC entry is not an asset");
		return -1;
	}
	uint8_t *comp = malloc(te->comp_len ? te->comp_len : 1);
	if (!comp) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (reader_pread(r, te->offset, comp, te->comp_len) != 0) {
		free(comp);
		set_err(err, err_cap, "failed to read asset block");
		return -1;
	}
	uint8_t bsha[HW_SHA256_LEN];
	hw_sha256(comp, te->comp_len, bsha);
	if (memcmp(bsha, te->block_sha256, HW_SHA256_LEN) != 0) {
		free(comp);
		set_err(err, err_cap, "asset block SHA-256 mismatch");
		return -1;
	}
	uint8_t *raw = NULL;
	int rc = zstd_decompress_block(r->dctx, r->ddict, comp, te->comp_len, te->raw_len, te->codec, &raw, err, err_cap);
	free(comp);
	if (rc != 0) return -1;

	uint8_t csha[HW_SHA256_LEN];
	hw_sha256(raw, te->raw_len, csha);
	if (memcmp(csha, te->content_sha256, HW_SHA256_LEN) != 0) {
		free(raw);
		set_err(err, err_cap, "asset content SHA-256 mismatch");
		return -1;
	}
	*data_out = raw;
	*len_out = te->raw_len;
	return 0;
}

// ---- Columnar SoA decoder for hw_rcc_place ----------------------------------------------------

static int inst_append_prop(hw_rcc_instance *in, const char *name, size_t name_len, uint8_t type, const void *raw,
                            size_t raw_len) {
	hw_rcc_prop *np = realloc(in->props, (in->prop_count + 1) * sizeof(*np));
	if (!np) return -1;
	in->props = np;
	hw_rcc_prop *pr = &in->props[in->prop_count];
	pr->name = malloc(name_len + 1);
	pr->raw = malloc(raw_len + 1);
	if (!pr->name || !pr->raw) {
		free(pr->name);
		free(pr->raw);
		return -1;
	}
	if (name_len) memcpy(pr->name, name, name_len);
	pr->name[name_len] = '\0';
	pr->type = type;
	if (raw_len && raw) memcpy(pr->raw, raw, raw_len);
	pr->raw[raw_len] = 0;
	pr->raw_len = raw_len;
	in->prop_count++;
	return 0;
}

int hw_hwpk_unpack_place(hw_hwpk_reader *r, size_t toc_index, hw_rcc_place *out, char *err, size_t err_cap) {
	if (!r || !out || toc_index >= r->toc_count) {
		set_err(err, err_cap, "invalid TOC index");
		return -1;
	}
	const hw_hwpk_toc_entry *te = &r->toc[toc_index];
	if (te->kind != HW_HWPK_ENTRY_PLACE) {
		set_err(err, err_cap, "TOC entry is not a place");
		return -1;
	}
	memset(out, 0, sizeof(*out));

	uint8_t *comp = malloc(te->comp_len ? te->comp_len : 1);
	if (!comp) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	if (reader_pread(r, te->offset, comp, te->comp_len) != 0) {
		free(comp);
		set_err(err, err_cap, "failed to read place block");
		return -1;
	}
	uint8_t bsha[HW_SHA256_LEN];
	hw_sha256(comp, te->comp_len, bsha);
	if (memcmp(bsha, te->block_sha256, HW_SHA256_LEN) != 0) {
		free(comp);
		set_err(err, err_cap, "place block SHA-256 mismatch");
		return -1;
	}

	uint8_t *p = NULL;
	int drc = zstd_decompress_block(r->dctx, r->ddict, comp, te->comp_len, te->raw_len, te->codec, &p, err, err_cap);
	free(comp);
	if (drc != 0) return -1;

	uint8_t csha[HW_SHA256_LEN];
	hw_sha256(p, te->raw_len, csha);
	if (memcmp(csha, te->content_sha256, HW_SHA256_LEN) != 0) {
		free(p);
		set_err(err, err_cap, "place content SHA-256 mismatch");
		return -1;
	}

	size_t plen = te->raw_len;
	size_t pos = 0;
	size_t **cls_insts = NULL;
	size_t *cls_counts = NULL;
	size_t n_cls = 0;

	if (pos >= plen || p[pos++] != HWPK_PLACE_PAYLOAD_VER) {
		set_err(err, err_cap, "unsupported place payload version");
		goto fail;
	}

	// 1. SharedStrings
	uint64_t ss_count = 0;
	if (varint_get(p, plen, &pos, &ss_count) != 0 || ss_count > plen) goto fail;
	if (ss_count > 0) {
		out->shared_strings = calloc((size_t)ss_count, sizeof(char *));
		out->shared_string_lens = calloc((size_t)ss_count, sizeof(size_t));
		if (!out->shared_strings || !out->shared_string_lens) goto fail;
		out->shared_string_count = (size_t)ss_count;
		for (size_t i = 0; i < (size_t)ss_count; i++) {
			uint64_t cid = 0;
			if (varint_get(p, plen, &pos, &cid) != 0 || cid >= r->cas_count || cid > UINT32_MAX) goto fail;
			uint8_t *blob = NULL;
			size_t blen = 0;
			if (hw_hwpk_unpack_cas(r, (uint32_t)cid, &blob, &blen, err, err_cap) != 0) goto fail;
			out->shared_strings[i] = (char *)blob;
			out->shared_string_lens[i] = blen;
		}
	}

	// 2. Classes
	uint64_t cls_u64 = 0;
	if (varint_get(p, plen, &pos, &cls_u64) != 0 || cls_u64 > plen) goto fail;
	n_cls = (size_t)cls_u64;
	if (n_cls > 0) {
		out->classes = calloc(n_cls, sizeof(*out->classes));
		if (!out->classes) goto fail;
		out->class_count = n_cls;
		for (size_t i = 0; i < n_cls; i++) {
			uint64_t cid = 0, name_id = 0, icnt = 0;
			if (varint_get(p, plen, &pos, &cid) != 0 || varint_get(p, plen, &pos, &name_id) != 0 ||
			    varint_get(p, plen, &pos, &icnt) != 0 || cid > UINT32_MAX || name_id >= r->str_count ||
			    name_id > UINT32_MAX) {
				goto fail;
			}
			size_t nlen = 0;
			const char *ns = hw_hwpk_reader_string(r, (uint32_t)name_id, &nlen);
			if (!ns) goto fail;
			out->classes[i].id = (uint32_t)cid;
			out->classes[i].name = malloc(nlen + 1);
			if (!out->classes[i].name) goto fail;
			memcpy(out->classes[i].name, ns, nlen + 1);
			out->classes[i].instance_count = (size_t)icnt;
		}
		size_t is_svc_bytes = (n_cls + 7) / 8;
		if (pos + is_svc_bytes > plen) goto fail;
		for (size_t i = 0; i < n_cls; i++) {
			out->classes[i].is_service = (p[pos + (i >> 3)] >> (i & 7)) & 1;
		}
		pos += is_svc_bytes;
	}

	// 3. Instances
	uint64_t n_inst_u64 = 0;
	if (varint_get(p, plen, &pos, &n_inst_u64) != 0 || n_inst_u64 > plen) goto fail;
	size_t n_inst = (size_t)n_inst_u64;
	size_t std_bm_bytes = (n_inst + 7) / 8;
	if (std_bm_bytes > plen - pos) goto fail;
	if (n_inst > 0) {
		out->instances = calloc(n_inst, sizeof(*out->instances));
		if (!out->instances) goto fail;
		out->instance_count = n_inst;
		for (size_t i = 0; i < n_inst; i++) {
			if ((p[pos + (i >> 3)] >> (i & 7)) & 1) {
				out->instances[i].ref = (int32_t)i;
			} else {
				out->instances[i].ref = -1;
			}
			out->instances[i].parent = -1;
		}
	}
	pos += std_bm_bytes;

	uint64_t special_count = 0;
	if (varint_get(p, plen, &pos, &special_count) != 0 || special_count > n_inst) goto fail;
	for (size_t i = 0; i < (size_t)special_count; i++) {
		uint64_t idx = 0, zz = 0;
		if (varint_get(p, plen, &pos, &idx) != 0 || varint_get(p, plen, &pos, &zz) != 0 || idx >= n_inst) goto fail;
		out->instances[idx].ref = (int32_t)zigzag_dec(zz);
	}

	uint64_t active_u64 = 0;
	if (varint_get(p, plen, &pos, &active_u64) != 0 || active_u64 > n_inst) goto fail;
	size_t active_count = (size_t)active_u64;

	cls_insts = calloc(n_cls ? n_cls : 1, sizeof(size_t *));
	cls_counts = calloc(n_cls ? n_cls : 1, sizeof(size_t));
	size_t *cls_caps = calloc(n_cls ? n_cls : 1, sizeof(size_t));
	if (!cls_insts || !cls_counts || !cls_caps) {
		free(cls_caps);
		goto fail;
	}

	// Decode RLE class_idx stream
	size_t cur_inst = 0;
	size_t decoded_active = 0;
	while (decoded_active < active_count) {
		uint64_t cidx = 0, rlen = 0;
		if (varint_get(p, plen, &pos, &cidx) != 0 || varint_get(p, plen, &pos, &rlen) != 0 || rlen == 0 ||
		    rlen > active_count - decoded_active) {
			free(cls_caps);
			goto fail;
		}
		if (n_cls > 0 && cidx >= n_cls) {
			free(cls_caps);
			goto fail;
		}
		for (size_t r_i = 0; r_i < (size_t)rlen; r_i++) {
			while (cur_inst < n_inst && out->instances[cur_inst].ref < 0) cur_inst++;
			if (cur_inst >= n_inst) {
				free(cls_caps);
				goto fail;
			}
			if (n_cls > 0) {
				out->instances[cur_inst].class_id = out->classes[cidx].id;
				if (cls_counts[cidx] == cls_caps[cidx]) {
					size_t ncap = cls_caps[cidx] ? cls_caps[cidx] * 2 : 16;
					size_t *arr = realloc(cls_insts[cidx], ncap * sizeof(size_t));
					if (!arr) {
						free(cls_caps);
						goto fail;
					}
					cls_insts[cidx] = arr;
					cls_caps[cidx] = ncap;
				}
				cls_insts[cidx][cls_counts[cidx]++] = cur_inst;
			}
			cur_inst++;
			decoded_active++;
		}
	}
	free(cls_caps);

	// Decode delta-zigzag-varint parent stream
	int64_t prev_parent = -1;
	for (size_t i = 0; i < n_inst; i++) {
		if (out->instances[i].ref < 0) continue;
		uint64_t zz = 0;
		if (varint_get(p, plen, &pos, &zz) != 0) goto fail;
		prev_parent = (int64_t)((uint64_t)prev_parent + (uint64_t)zigzag_dec(zz));
		out->instances[i].parent = (int32_t)prev_parent;
	}

	// 4. Decode Property Columns
	uint64_t col_count = 0;
	if (varint_get(p, plen, &pos, &col_count) != 0 || col_count > plen) goto fail;

	for (size_t ci = 0; ci < (size_t)col_count; ci++) {
		uint64_t cidx = 0, name_id = 0;
		if (varint_get(p, plen, &pos, &cidx) != 0 || varint_get(p, plen, &pos, &name_id) != 0 || pos + 2 > plen ||
		    name_id >= r->str_count || name_id > UINT32_MAX) {
			goto fail;
		}
		uint8_t ptype = p[pos++];
		uint8_t pres_mode = p[pos++];
		if (cidx >= n_cls) goto fail;
		size_t nlen = 0;
		const char *pname = hw_hwpk_reader_string(r, (uint32_t)name_id, &nlen);
		if (!pname) goto fail;

		size_t slot_count = cls_counts[cidx];
		size_t *targets = malloc((slot_count ? slot_count : 1) * sizeof(size_t));
		if (!targets) goto fail;
		size_t m = 0;
		if (pres_mode == 1) {
			for (size_t s = 0; s < slot_count; s++) targets[m++] = cls_insts[cidx][s];
		} else if (pres_mode == 0) {
			size_t nb = (slot_count + 7) / 8;
			if (pos + nb > plen) {
				free(targets);
				goto fail;
			}
			for (size_t s = 0; s < slot_count; s++) {
				if ((p[pos + (s >> 3)] >> (s & 7)) & 1) targets[m++] = cls_insts[cidx][s];
			}
			pos += nb;
		} else {
			free(targets);
			goto fail;
		}

		if (pos >= plen) {
			free(targets);
			goto fail;
		}
		uint8_t enc = p[pos++];

		if (enc == ENC_CONST_RAW) {
			uint64_t elen = 0;
			if (varint_get(p, plen, &pos, &elen) != 0 || elen > plen - pos) {
				free(targets);
				goto fail;
			}
			const uint8_t *raw = p + pos;
			pos += (size_t)elen;
			for (size_t i = 0; i < m; i++) {
				if (inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, raw, (size_t)elen) != 0) {
					free(targets);
					goto fail;
				}
			}
		} else if (enc == ENC_BOOL_BITS) {
			size_t nb = (m + 7) / 8;
			if (nb > plen - pos) {
				free(targets);
				goto fail;
			}
			for (size_t i = 0; i < m; i++) {
				uint8_t v = (uint8_t)((p[pos + (i >> 3)] >> (i & 7)) & 1u);
				if (inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, &v, 1) != 0) {
					free(targets);
					goto fail;
				}
			}
			pos += nb;
		} else if (enc == ENC_CFRAME) {
			size_t obytes = (m * 5 + 7) / 8;
			if (obytes > plen - pos) {
				free(targets);
				goto fail;
			}
			const uint8_t *obits = p + pos;
			pos += obytes;
			uint64_t custom_count = 0;
			if (varint_get(p, plen, &pos, &custom_count) != 0 || custom_count > m || custom_count > (plen - pos) / 36) {
				free(targets);
				goto fail;
			}
			float *custom_rots = malloc((size_t)(custom_count ? custom_count * 9 : 1) * sizeof(float));
			float *px = malloc((m ? m : 1) * sizeof(float));
			float *py = malloc((m ? m : 1) * sizeof(float));
			float *pz = malloc((m ? m : 1) * sizeof(float));
			if (!custom_rots || !px || !py || !pz) {
				free(custom_rots);
				free(px);
				free(py);
				free(pz);
				free(targets);
				goto fail;
			}
			if (custom_count > 0) {
				byte_untranspose(p + pos, (uint8_t *)custom_rots, (size_t)custom_count * 9, 4);
				pos += (size_t)custom_count * 36;
			}
			int frc = decode_float_col(p, plen, &pos, px, m) | decode_float_col(p, plen, &pos, py, m) |
			          decode_float_col(p, plen, &pos, pz, m);
			size_t c_idx = 0;
			for (size_t i = 0; i < m && frc == 0; i++) {
				uint8_t code = 0;
				size_t bitpos = i * 5;
				for (unsigned b = 0; b < 5; b++) {
					if ((obits[(bitpos + b) >> 3] >> ((bitpos + b) & 7)) & 1u) code |= (uint8_t)(1u << b);
				}
				float v[12];
				v[0] = px[i];
				v[1] = py[i];
				v[2] = pz[i];
				if (code == 0) {
					if (c_idx >= custom_count) {
						frc = -1;
						break;
					}
					memcpy(v + 3, custom_rots + c_idx * 9, 36);
					c_idx++;
				} else if (orient24_decode(code, v + 3) != 0) {
					frc = -1;
					break;
				}
				frc |= inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, v, 48);
			}
			free(custom_rots);
			free(px);
			free(py);
			free(pz);
			if (frc != 0) {
				free(targets);
				goto fail;
			}
		} else if (enc == ENC_FLOAT_VEC) {
			if (pos >= plen) {
				free(targets);
				goto fail;
			}
			uint8_t comps = p[pos++];
			if (comps < 1 || comps > 4 || m > (SIZE_MAX / sizeof(float) - 1) / comps) {
				free(targets);
				goto fail;
			}
			float *buf = malloc((m * comps + 1) * sizeof(float));
			float *axis = malloc((m ? m : 1) * sizeof(float));
			if (!buf || !axis) {
				free(buf);
				free(axis);
				free(targets);
				goto fail;
			}
			int frc = 0;
			for (size_t c = 0; c < comps && frc == 0; c++) {
				frc = decode_float_col(p, plen, &pos, axis, m);
				for (size_t i = 0; i < m; i++) buf[i * comps + c] = axis[i];
			}
			for (size_t i = 0; i < m && frc == 0; i++) {
				frc |= inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, &buf[i * comps], comps * 4);
			}
			free(buf);
			free(axis);
			if (frc != 0) {
				free(targets);
				goto fail;
			}
		} else if (enc == ENC_PALETTE) {
			if (pos >= plen) {
				free(targets);
				goto fail;
			}
			uint8_t esz = p[pos++];
			uint64_t pal_len = 0;
			if (esz == 0 || varint_get(p, plen, &pos, &pal_len) != 0 || pal_len == 0 || pal_len > 256 ||
			    pal_len * esz > plen - pos) {
				free(targets);
				goto fail;
			}
			const uint8_t *pal = p + pos;
			pos += (size_t)(pal_len * esz);
			size_t idx_bytes = 0;
			if (pal_len == 1) {
				idx_bytes = 0;
			} else if (pal_len <= 2) {
				idx_bytes = (m + 7) / 8;
			} else if (pal_len <= 4) {
				idx_bytes = (m + 3) / 4;
			} else if (pal_len <= 16) {
				idx_bytes = (m + 1) / 2;
			} else {
				idx_bytes = m;
			}
			if (idx_bytes > plen - pos) {
				free(targets);
				goto fail;
			}
			const uint8_t *ib = p + pos;
			pos += idx_bytes;
			for (size_t i = 0; i < m; i++) {
				size_t idx = 0;
				if (pal_len == 1) {
					idx = 0;
				} else if (pal_len <= 2) {
					idx = (ib[i >> 3] >> (i & 7)) & 1u;
				} else if (pal_len <= 4) {
					idx = (ib[i >> 2] >> ((i & 3) * 2)) & 3u;
				} else if (pal_len <= 16) {
					idx = (ib[i >> 1] >> ((i & 1) * 4)) & 0xfu;
				} else {
					idx = ib[i];
				}
				if (idx >= pal_len ||
				    inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, pal + idx * esz, esz) != 0) {
					free(targets);
					goto fail;
				}
			}
		} else if (enc == ENC_DELTA_I32) {
			int32_t prev = 0;
			for (size_t i = 0; i < m; i++) {
				uint64_t zz = 0;
				if (varint_get(p, plen, &pos, &zz) != 0) {
					free(targets);
					goto fail;
				}
				// Unsigned addition avoids signed-overflow UB on crafted archives.
				prev = (int32_t)((uint32_t)prev + (uint32_t)zigzag_dec(zz));
				if (inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, &prev, 4) != 0) {
					free(targets);
					goto fail;
				}
			}
		} else if (enc == ENC_TRANSPOSED) {
			if (pos >= plen) {
				free(targets);
				goto fail;
			}
			uint8_t esz = p[pos++];
			if (esz == 0 || m > SIZE_MAX / esz || m * esz > plen - pos) {
				free(targets);
				goto fail;
			}
			uint8_t *flat = malloc(m * esz);
			if (!flat) {
				free(targets);
				goto fail;
			}
			byte_untranspose(p + pos, flat, m, esz);
			pos += m * esz;
			int frc = 0;
			for (size_t i = 0; i < m && frc == 0; i++) {
				frc |= inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, flat + i * esz, esz);
			}
			free(flat);
			if (frc != 0) {
				free(targets);
				goto fail;
			}
		} else if (enc == ENC_STR_MIXED) {
			if (pos >= plen) {
				free(targets);
				goto fail;
			}
			uint8_t same = p[pos++];
			if (same == 1) {
				if (pos >= plen) {
					free(targets);
					goto fail;
				}
				uint8_t use_cas = p[pos++];
				uint64_t id = 0;
				if (use_cas > 1 || varint_get(p, plen, &pos, &id) != 0 || id > UINT32_MAX) {
					free(targets);
					goto fail;
				}
				uint8_t *cas_blob = NULL;
				const void *sptr = NULL;
				size_t slen = 0;
				if (use_cas) {
					if (id >= r->cas_count ||
					    hw_hwpk_unpack_cas(r, (uint32_t)id, &cas_blob, &slen, err, err_cap) != 0) {
						free(targets);
						goto fail;
					}
					sptr = cas_blob;
				} else {
					if (id >= r->str_count) {
						free(targets);
						goto fail;
					}
					sptr = hw_hwpk_reader_string(r, (uint32_t)id, &slen);
					if (!sptr) {
						free(targets);
						goto fail;
					}
				}
				int frc = 0;
				for (size_t i = 0; i < m && frc == 0; i++) {
					frc |= inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, sptr, slen);
				}
				free(cas_blob);
				if (frc != 0) {
					free(targets);
					goto fail;
				}
			} else if (same == 0) {
				size_t nb = (m + 7) / 8;
				if (pos + nb > plen) {
					free(targets);
					goto fail;
				}
				const uint8_t *is_cas = p + pos;
				pos += nb;
				for (size_t i = 0; i < m; i++) {
					uint64_t id = 0;
					if (varint_get(p, plen, &pos, &id) != 0 || id > UINT32_MAX) {
						free(targets);
						goto fail;
					}
					if ((is_cas[i >> 3] >> (i & 7)) & 1u) {
						uint8_t *cas_blob = NULL;
						size_t blen = 0;
						if (id >= r->cas_count ||
						    hw_hwpk_unpack_cas(r, (uint32_t)id, &cas_blob, &blen, err, err_cap) != 0) {
							free(targets);
							goto fail;
						}
						int frc = inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, cas_blob, blen);
						free(cas_blob);
						if (frc != 0) {
							free(targets);
							goto fail;
						}
					} else {
						size_t slen = 0;
						const char *s = id < r->str_count ? hw_hwpk_reader_string(r, (uint32_t)id, &slen) : NULL;
						if (!s || inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, s, slen) != 0) {
							free(targets);
							goto fail;
						}
					}
				}
			} else {
				free(targets);
				goto fail;
			}
		} else if (enc == ENC_VAR_RAW) {
			for (size_t i = 0; i < m; i++) {
				uint64_t elen = 0;
				if (varint_get(p, plen, &pos, &elen) != 0 || elen > plen - pos) {
					free(targets);
					goto fail;
				}
				if (inst_append_prop(&out->instances[targets[i]], pname, nlen, ptype, p + pos, (size_t)elen) != 0) {
					free(targets);
					goto fail;
				}
				pos += (size_t)elen;
			}
		} else {
			free(targets);
			goto fail;
		}
		free(targets);
	}

	for (size_t c = 0; c < n_cls; c++) free(cls_insts[c]);
	free(cls_insts);
	free(cls_counts);
	free(p);
	return 0;

fail:
	if (cls_insts) {
		for (size_t c = 0; c < n_cls; c++) free(cls_insts[c]);
		free(cls_insts);
	}
	free(cls_counts);
	free(p);
	hw_rcc_place_free(out);
	if (err && err_cap > 0 && err[0] == '\0') set_err(err, err_cap, "corrupt HWPK place payload");
	return -1;
}

int hw_hwpk_unpack_place_by_id(hw_hwpk_reader *r, uint64_t place_id, hw_rcc_place *out, char *err, size_t err_cap) {
	size_t idx = 0;
	if (hw_hwpk_reader_find_place(r, place_id, &idx) != 0) {
		set_err(err, err_cap, "place_id not found in HWPK TOC");
		return -1;
	}
	return hw_hwpk_unpack_place(r, idx, out, err, err_cap);
}

// ---- Referenced asset-ID manifest extractor ---------------------------------------------------

static int is_ascii_digit(unsigned char c) {
	return c >= '0' && c <= '9';
}

static unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int mem_ieq(const uint8_t *a, const char *lit, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (ascii_lower(a[i]) != ascii_lower((unsigned char)lit[i])) return 0;
	}
	return 1;
}

static int parse_u64_digits(const uint8_t *p, size_t len, size_t pos, uint64_t *id_out, size_t *end_out) {
	size_t start = pos;
	uint64_t val = 0;
	while (pos < len && is_ascii_digit(p[pos])) {
		uint64_t d = (uint64_t)(p[pos] - '0');
		if (val > (UINT64_MAX - d) / 10u) return -1;
		val = val * 10u + d;
		pos++;
	}
	if (pos == start || val == 0) return -1;
	*id_out = val;
	if (end_out) *end_out = pos;
	return 0;
}

static int is_asset_ref_prop(const char *name) {
	static const char *const k_props[] = {
	    "MeshId",       "MeshContent",         "TextureID",        "TextureId",       "Texture",
	    "TextureContent", "AssetId",           "AssetID",          "SoundId",         "AnimationId",
	    "SkyboxBk",     "SkyboxDn",            "SkyboxFt",         "SkyboxLf",        "SkyboxRt",
	    "SkyboxUp",     "ShirtTemplate",       "PantsTemplate",    "Graphic",         "BaseTextureId",
	    "OverlayTextureId", "Image",           "HoverImage",       "PressedImage",    "CursorIcon",
	    "Icon",         "TopImage",            "MidImage",         "BottomImage",     "ColorMap",
	    "MetalnessMap", "NormalMap",           "RoughnessMap",     "EmissiveMaskContent",
	    "StudsTexture", "InletTexture",        "WeldTexture",      "GlueTexture",
	};
	if (!name || !name[0]) return 0;
	for (size_t i = 0; i < sizeof(k_props) / sizeof(k_props[0]); i++) {
		if (strcmp(name, k_props[i]) == 0) return 1;
	}
	return 0;
}

static int asset_refs_push(hw_hwpk_asset_refs *refs, uint64_t id) {
	if (id == 0) return 0;
	if (refs->count == refs->cap) {
		size_t ncap = refs->cap ? refs->cap * 2 : 64;
		if (ncap < refs->cap || ncap > SIZE_MAX / sizeof(uint64_t)) return -1;
		uint64_t *nids = realloc(refs->ids, ncap * sizeof(uint64_t));
		if (!nids) return -1;
		refs->ids = nids;
		refs->cap = ncap;
	}
	refs->ids[refs->count++] = id;
	return 0;
}

static int scan_asset_ids_in_bytes(const uint8_t *p, size_t len, hw_hwpk_asset_refs *out) {
	const char *const k_pfx_asset = "rbxassetid://";
	const size_t k_pfx_asset_len = 13u;
	const char *const k_pfx_id = "id=";
	const size_t k_pfx_id_len = 3u;
	const char *const k_pfx_thumb = "rbxthumb://";
	const size_t k_pfx_thumb_len = 11u;

	// Support bare positive numeric IDs (e.g. legacy MeshId/SoundId/TextureID = "123456").
	if (len > 0) {
		size_t start = 0;
		size_t end = len;
		while (start < end && (p[start] == ' ' || p[start] == '\t' || p[start] == '\r' || p[start] == '\n')) start++;
		while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t' || p[end - 1] == '\r' || p[end - 1] == '\n')) {
			end--;
		}
		if (start < end && is_ascii_digit(p[start])) {
			uint64_t id = 0;
			size_t parsed_end = start;
			if (parse_u64_digits(p, end, start, &id, &parsed_end) == 0 && parsed_end == end) {
				return asset_refs_push(out, id);
			}
		}
	}

	for (size_t i = 0; i < len; i++) {
		if (len - i > k_pfx_asset_len && mem_ieq(p + i, k_pfx_asset, k_pfx_asset_len)) {
			uint64_t id = 0;
			size_t end = i + k_pfx_asset_len;
			if (parse_u64_digits(p, len, end, &id, &end) == 0) {
				if (asset_refs_push(out, id) != 0) return -1;
				i = end - 1;
			}
			continue;
		}
		// Match ?id=<n> or &id=<n> (covers roblox.com/asset/?id=... and rbxthumb://...&id=...)
		if (len - i > 1 + k_pfx_id_len && (p[i] == '?' || p[i] == '&') && mem_ieq(p + i + 1, k_pfx_id, k_pfx_id_len)) {
			uint64_t id = 0;
			size_t end = i + 1 + k_pfx_id_len;
			if (parse_u64_digits(p, len, end, &id, &end) == 0) {
				if (asset_refs_push(out, id) != 0) return -1;
				i = end - 1;
			}
			continue;
		}
		// Skip past rbxthumb:// prefix so its &id= param is scanned directly.
		if (len - i > k_pfx_thumb_len && mem_ieq(p + i, k_pfx_thumb, k_pfx_thumb_len)) {
			i += k_pfx_thumb_len - 1;
		}
	}
	return 0;
}

static int cmp_u64_asc(const void *a, const void *b) {
	uint64_t va = *(const uint64_t *)a;
	uint64_t vb = *(const uint64_t *)b;
	return (va > vb) - (va < vb);
}

void hw_hwpk_asset_refs_free(hw_hwpk_asset_refs *refs) {
	if (!refs) return;
	free(refs->ids);
	refs->ids = NULL;
	refs->count = 0;
	refs->cap = 0;
}

int hw_hwpk_extract_asset_refs(const hw_rcc_place *place, hw_hwpk_asset_refs *out) {
	if (!place || !out) return -1;
	memset(out, 0, sizeof(*out));
	if (place->instance_count > 0 && !place->instances) return -1;

	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *in = &place->instances[i];
		if (in->ref < 0) continue;
		if (in->prop_count > 0 && !in->props) {
			hw_hwpk_asset_refs_free(out);
			return -1;
		}
		for (size_t p = 0; p < in->prop_count; p++) {
			const hw_rcc_prop *pr = &in->props[p];
			if (!pr->raw || pr->raw_len == 0) continue;
			if (pr->type != HW_RCC_PT_CONTENT && pr->type != HW_RCC_PT_STRING) continue;
			if (!is_asset_ref_prop(pr->name)) continue;
			if (scan_asset_ids_in_bytes(pr->raw, pr->raw_len, out) != 0) {
				hw_hwpk_asset_refs_free(out);
				return -1;
			}
		}
	}

	if (out->count > 1) {
		qsort(out->ids, out->count, sizeof(uint64_t), cmp_u64_asc);
		size_t w = 1;
		for (size_t r = 1; r < out->count; r++) {
			if (out->ids[r] != out->ids[w - 1]) out->ids[w++] = out->ids[r];
		}
		out->count = w;
	}
	return 0;
}
