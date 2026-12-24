/*
 * verify_match.c: Pure C11 PE32 vs i386 COFF (.o) byte-for-byte comparator.
 *
 * Parses PE32 section headers to map target VAs -> file offsets, parses an
 * emitted i386 COFF object file's .text section, symbol table, and relocations,
 * and compares each matching function symbol against the original PE32 .text
 * bytes both raw and with relocation-target bytes masked.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SECTIONS 64
#define MAX_FUNCS    256

typedef struct pe_section {
    char name[9];
    uint32_t va;
    uint32_t vsize;
    uint32_t raw_off;
    uint32_t raw_size;
} pe_section_t;

typedef struct pe_image {
    uint8_t *buf;
    size_t size;
    uint32_t image_base;
    uint16_t num_sections;
    pe_section_t sections[MAX_SECTIONS];
} pe_image_t;

typedef struct func_spec {
    char name[128];
    uint32_t va;
    uint32_t length;
} func_spec_t;

typedef struct coff_section_hdr {
    char name[8];
    uint32_t vsize;
    uint32_t vaddr;
    uint32_t raw_size;
    uint32_t raw_ptr;
    uint32_t reloc_ptr;
    uint32_t line_ptr;
    uint16_t num_relocs;
    uint16_t num_lines;
    uint32_t chars;
} coff_section_hdr_t;

typedef struct coff_reloc {
    uint32_t vaddr;
    uint32_t sym_index;
    uint16_t type;
} coff_reloc_t;

typedef struct coff_sym {
    char name[8];
    uint32_t value;
    int16_t section;
    uint16_t type;
    uint8_t storage_class;
    uint8_t num_aux;
} coff_sym_t;

static uint16_t read_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t read_i16(const uint8_t *p) {
    return (int16_t)read_u16(p);
}

static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint8_t *load_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot open %s\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long len = ftell(f);
    if (len < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)len);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_size = (size_t)len;
    return buf;
}

static int parse_pe32(const char *path, pe_image_t *img) {
    memset(img, 0, sizeof(*img));
    img->buf = load_file(path, &img->size);
    if (img->buf == NULL || img->size < 0x40) {
        return -1;
    }
    if (img->buf[0] != 'M' || img->buf[1] != 'Z') {
        fprintf(stderr, "error: %s is not MZ/PE32\n", path);
        return -1;
    }
    uint32_t pe_off = read_u32(img->buf + 0x3c);
    if (pe_off + 24 > img->size) {
        return -1;
    }
    if (memcmp(img->buf + pe_off, "PE\0\0", 4) != 0) {
        fprintf(stderr, "error: missing PE signature\n");
        return -1;
    }
    uint16_t machine = read_u16(img->buf + pe_off + 4);
    if (machine != 0x014c) {
        fprintf(stderr, "error: expected i386 (0x014c), got 0x%04x\n", machine);
        return -1;
    }
    uint16_t nsec = read_u16(img->buf + pe_off + 6);
    uint16_t optsz = read_u16(img->buf + pe_off + 20);
    if (optsz < 32 || nsec > MAX_SECTIONS) {
        return -1;
    }
    img->image_base = read_u32(img->buf + pe_off + 24 + 28);
    img->num_sections = nsec;
    uint32_t sec_off = pe_off + 24 + optsz;
    if (sec_off + (uint32_t)nsec * 40u > img->size) {
        return -1;
    }
    for (uint16_t i = 0; i < nsec; i++) {
        const uint8_t *s = img->buf + sec_off + (size_t)i * 40u;
        memcpy(img->sections[i].name, s, 8);
        img->sections[i].name[8] = '\0';
        img->sections[i].vsize = read_u32(s + 8);
        img->sections[i].va = img->image_base + read_u32(s + 12);
        img->sections[i].raw_size = read_u32(s + 16);
        img->sections[i].raw_off = read_u32(s + 20);
    }
    return 0;
}

static int pe_va_to_offset(const pe_image_t *img, uint32_t va, uint32_t *out_off) {
    for (uint16_t i = 0; i < img->num_sections; i++) {
        const pe_section_t *s = &img->sections[i];
        uint32_t span = (s->vsize > s->raw_size) ? s->vsize : s->raw_size;
        if (va >= s->va && va < s->va + span) {
            uint32_t delta = va - s->va;
            if (delta < s->raw_size) {
                *out_off = s->raw_off + delta;
                return 0;
            }
        }
    }
    return -1;
}

static void get_coff_sym_name(const coff_sym_t *sym, const uint8_t *strtab,
                              size_t strtab_size, char *out, size_t out_sz) {
    if (read_u32((const uint8_t *)sym->name) == 0) {
        uint32_t off = read_u32((const uint8_t *)sym->name + 4);
        if (off < strtab_size) {
            snprintf(out, out_sz, "%.*s", (int)(strtab_size - off),
                     (const char *)(strtab + off));
            return;
        }
    }
    snprintf(out, out_sz, "%.8s", sym->name);
}

static int reloc_width_i386(uint16_t type) {
    switch (type) {
    case 0x0006: /* IMAGE_REL_I386_DIR32 */
    case 0x0007: /* IMAGE_REL_I386_DIR32NB */
    case 0x0014: /* IMAGE_REL_I386_REL32 */
        return 4;
    case 0x000a: /* IMAGE_REL_I386_SECTION */
        return 2;
    default:
        return 4;
    }
}

static const func_spec_t *find_spec(const func_spec_t *specs, size_t count,
                                    const char *sym_name) {
    const char *norm = sym_name;
    if (norm[0] == '_') {
        norm++;
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(specs[i].name, sym_name) == 0 || strcmp(specs[i].name, norm) == 0) {
            return &specs[i];
        }
    }
    return NULL;
}

typedef struct sym_span {
    char name[128];
    uint32_t offset;
    uint32_t size;
} sym_span_t;

static int cmp_sym_span(const void *a, const void *b) {
    const sym_span_t *sa = (const sym_span_t *)a;
    const sym_span_t *sb = (const sym_span_t *)b;
    if (sa->offset < sb->offset) return -1;
    if (sa->offset > sb->offset) return 1;
    return 0;
}

static int compare_coff_object(const pe_image_t *pe, const char *obj_path,
                               const func_spec_t *specs, size_t spec_count,
                               int *matched_count) {
    size_t obj_sz = 0;
    uint8_t *obj = load_file(obj_path, &obj_sz);
    if (obj == NULL || obj_sz < 20) {
        free(obj);
        return -1;
    }
    uint16_t machine = read_u16(obj);
    if (machine != 0x014c) {
        fprintf(stderr, "error: %s is not i386 COFF (machine=0x%04x)\n", obj_path, machine);
        free(obj);
        return -1;
    }
    uint16_t nsec = read_u16(obj + 2);
    uint32_t symtab_ptr = read_u32(obj + 8);
    uint32_t nsyms = read_u32(obj + 12);
    uint16_t opt_hdr_sz = read_u16(obj + 16);

    uint32_t sec_table_off = 20u + opt_hdr_sz;
    if (sec_table_off + (uint32_t)nsec * 40u > obj_sz) {
        free(obj);
        return -1;
    }

    int text_idx = -1;
    coff_section_hdr_t text_hdr;
    memset(&text_hdr, 0, sizeof(text_hdr));
    for (uint16_t i = 0; i < nsec; i++) {
        const uint8_t *s = obj + sec_table_off + (size_t)i * 40u;
        coff_section_hdr_t h;
        memcpy(h.name, s, 8);
        h.vsize = read_u32(s + 8);
        h.vaddr = read_u32(s + 12);
        h.raw_size = read_u32(s + 16);
        h.raw_ptr = read_u32(s + 20);
        h.reloc_ptr = read_u32(s + 24);
        h.line_ptr = read_u32(s + 28);
        h.num_relocs = read_u16(s + 32);
        h.num_lines = read_u16(s + 34);
        h.chars = read_u32(s + 36);
        if (memcmp(h.name, ".text\0\0\0", 8) == 0) {
            text_idx = (int)i + 1; /* COFF sections are 1-indexed */
            text_hdr = h;
            break;
        }
    }
    if (text_idx < 0 || text_hdr.raw_ptr + text_hdr.raw_size > obj_sz) {
        fprintf(stderr, "error: no .text section in %s\n", obj_path);
        free(obj);
        return -1;
    }

    const uint8_t *text_bytes = obj + text_hdr.raw_ptr;
    uint32_t text_len = text_hdr.raw_size;

    uint8_t *reloc_mask = (uint8_t *)calloc(text_len > 0 ? text_len : 1, 1);
    if (reloc_mask == NULL) {
        free(obj);
        return -1;
    }
    if (text_hdr.num_relocs > 0 &&
        text_hdr.reloc_ptr + (uint32_t)text_hdr.num_relocs * 10u <= obj_sz) {
        for (uint16_t r = 0; r < text_hdr.num_relocs; r++) {
            const uint8_t *rp = obj + text_hdr.reloc_ptr + (size_t)r * 10u;
            uint32_t rvaddr = read_u32(rp);
            uint16_t rtype = read_u16(rp + 8);
            int width = reloc_width_i386(rtype);
            for (int k = 0; k < width; k++) {
                if (rvaddr + (uint32_t)k < text_len) {
                    reloc_mask[rvaddr + (uint32_t)k] = 1;
                }
            }
        }
    }

    uint32_t strtab_off = symtab_ptr + nsyms * 18u;
    const uint8_t *strtab = (strtab_off < obj_sz) ? (obj + strtab_off) : (obj + obj_sz);
    size_t strtab_sz = (strtab_off < obj_sz) ? (obj_sz - strtab_off) : 0;

    sym_span_t spans[MAX_FUNCS];
    size_t span_count = 0;

    for (uint32_t i = 0; i < nsyms; i++) {
        const uint8_t *sp = obj + symtab_ptr + (size_t)i * 18u;
        if (sp + 18 > obj + obj_sz) {
            break;
        }
        coff_sym_t sym;
        memcpy(sym.name, sp, 8);
        sym.value = read_u32(sp + 8);
        sym.section = read_i16(sp + 12);
        sym.type = read_u16(sp + 14);
        sym.storage_class = sp[16];
        sym.num_aux = sp[17];

        /* Function symbol in .text: C_EXT (2) or C_STAT (3), type 0x20 or non-label. */
        if (sym.section == text_idx && (sym.storage_class == 2 || sym.storage_class == 3) &&
            span_count < MAX_FUNCS) {
            char name[128];
            get_coff_sym_name(&sym, strtab, strtab_sz, name, sizeof(name));
            if (name[0] != '.' && name[0] != '\0') {
                snprintf(spans[span_count].name, sizeof(spans[span_count].name), "%s", name);
                spans[span_count].offset = sym.value;
                spans[span_count].size = 0;
                span_count++;
            }
        }
        i += sym.num_aux;
    }

    qsort(spans, span_count, sizeof(spans[0]), cmp_sym_span);
    for (size_t i = 0; i < span_count; i++) {
        uint32_t next_off = (i + 1 < span_count) ? spans[i + 1].offset : text_len;
        if (next_off > spans[i].offset) {
            spans[i].size = next_off - spans[i].offset;
        }
    }

    for (size_t i = 0; i < span_count; i++) {
        const func_spec_t *spec = find_spec(specs, spec_count, spans[i].name);
        if (spec == NULL) {
            continue;
        }
        uint32_t pe_off = 0;
        if (pe_va_to_offset(pe, spec->va, &pe_off) != 0 ||
            pe_off + spec->length > pe->size) {
            printf("%-38s 0x%08x  %5u  ERR(va_map)\n", spec->name, spec->va, spec->length);
            continue;
        }
        const uint8_t *orig = pe->buf + pe_off;
        const uint8_t *got = text_bytes + spans[i].offset;
        const uint8_t *mask = reloc_mask + spans[i].offset;

        uint32_t cmp_len = spec->length;
        if (spans[i].size < cmp_len) {
            cmp_len = spans[i].size;
        }

        size_t raw_match = 0;
        size_t masked_match = 0;
        size_t masked_total = 0;
        int first_raw_mismatch = -1;
        int first_masked_mismatch = -1;
        uint32_t reloc_bytes = 0;

        for (uint32_t b = 0; b < cmp_len; b++) {
            if (orig[b] == got[b]) {
                raw_match++;
            } else if (first_raw_mismatch < 0) {
                first_raw_mismatch = (int)b;
            }
            if (mask[b] != 0) {
                reloc_bytes++;
            } else {
                masked_total++;
                if (orig[b] == got[b]) {
                    masked_match++;
                } else if (first_masked_mismatch < 0) {
                    first_masked_mismatch = (int)b;
                }
            }
        }

        double raw_pct = (spec->length > 0) ? (100.0 * (double)raw_match / (double)spec->length) : 0.0;
        double masked_pct =
            (masked_total > 0) ? (100.0 * (double)masked_match / (double)masked_total) : 0.0;

        printf("%-38s 0x%08x  %5u  %5u  %6.2f%%  %6.2f%%  ",
               spec->name, spec->va, spec->length, spans[i].size, raw_pct, masked_pct);
        if (first_raw_mismatch < 0 && spans[i].size == spec->length) {
            printf("exact\n");
        } else {
            printf("raw+0x%x / mask+0x%x (reloc=%uB)\n",
                   (unsigned)(first_raw_mismatch >= 0 ? first_raw_mismatch : (int)cmp_len),
                   (unsigned)(first_masked_mismatch >= 0 ? first_masked_mismatch : (int)cmp_len),
                   reloc_bytes);
        }
        (*matched_count)++;
    }

    free(reloc_mask);
    free(obj);
    return 0;
}

static const func_spec_t g_default_auth_specs[] = {
    {"rbx_main_window_login_gate", 0x00ebd930u, 249u},
    {"rbx_main_window_on_login_success", 0x00ec53a0u, 1163u},
    {"rbx_app_init_default_font", 0x00bfe2a0u, 599u},
    {"rbx_studio_embedded_auth_dialog_ctor", 0x00908dc0u, 842u},
};

static int parse_func_arg(const char *arg, func_spec_t *out) {
    /* Format: name=0xVA:len */
    const char *eq = strchr(arg, '=');
    const char *colon = strchr(arg, ':');
    if (eq == NULL || colon == NULL || colon <= eq + 1) {
        return -1;
    }
    size_t nlen = (size_t)(eq - arg);
    if (nlen == 0 || nlen >= sizeof(out->name)) {
        return -1;
    }
    memcpy(out->name, arg, nlen);
    out->name[nlen] = '\0';
    out->va = (uint32_t)strtoul(eq + 1, NULL, 0);
    out->length = (uint32_t)strtoul(colon + 1, NULL, 0);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr,
                "usage: %s <pe32.exe> [--map name=0xVA:len ...] <obj1.o> [obj2.o ...]\n",
                argv[0]);
        return 2;
    }

    const char *pe_path = argv[1];
    pe_image_t pe;
    if (parse_pe32(pe_path, &pe) != 0) {
        free(pe.buf);
        return 1;
    }

    func_spec_t custom_specs[MAX_FUNCS];
    size_t custom_count = 0;
    const char *obj_paths[MAX_FUNCS];
    size_t obj_count = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            if (custom_count >= MAX_FUNCS || parse_func_arg(argv[++i], &custom_specs[custom_count]) != 0) {
                fprintf(stderr, "error: invalid --map argument: %s\n", argv[i]);
                free(pe.buf);
                return 2;
            }
            custom_count++;
        } else if (obj_count < MAX_FUNCS) {
            obj_paths[obj_count++] = argv[i];
        }
    }

    const func_spec_t *specs =
        (custom_count > 0) ? custom_specs : g_default_auth_specs;
    size_t spec_count =
        (custom_count > 0) ? custom_count : (sizeof(g_default_auth_specs) / sizeof(g_default_auth_specs[0]));

    printf("PE32: %s (ImageBase=0x%08x, sections=%u)\n",
           pe_path, pe.image_base, pe.num_sections);
    printf("%-38s %-10s  %5s  %5s  %7s  %7s  %s\n",
           "Function", "VA", "Orig", "Obj", "Raw%", "Mask%", "First Mismatch");
    printf("--------------------------------------------------------------------------------------------------------\n");

    int matched = 0;
    for (size_t i = 0; i < obj_count; i++) {
        if (compare_coff_object(&pe, obj_paths[i], specs, spec_count, &matched) != 0) {
            free(pe.buf);
            return 1;
        }
    }
    printf("--------------------------------------------------------------------------------------------------------\n");
    printf("Matched symbols: %d\n", matched);

    free(pe.buf);
    return (matched > 0) ? 0 : 1;
}
