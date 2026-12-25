#include "luau_bc.h"
#include "luau_lift.h"
#include "luau_lift_abi.h"
#include "luau_print.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
	*out_len = 0;
	FILE *fp = fopen(path, "rb");
	if (!fp) return NULL;
	size_t cap = 65536;
	size_t len = 0;
	uint8_t *buf = (uint8_t *)malloc(cap);
	if (!buf) {
		fclose(fp);
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			cap *= 2;
			uint8_t *nb = (uint8_t *)realloc(buf, cap);
			if (!nb) {
				free(buf);
				fclose(fp);
				return NULL;
			}
			buf = nb;
		}
		size_t n = fread(buf + len, 1, cap - len, fp);
		len += n;
		if (n == 0) break;
	}
	fclose(fp);
	*out_len = len;
	return buf;
}

static void print_usage(const char *prog) {
	fprintf(stderr,
	        "Usage: %s [options] <file.luau|file.rbxm>\n"
	        "Options:\n"
	        "  --stats           Print coverage and proto stats to stderr\n"
	        "  --stats-only      Print stats JSON to stdout and exit\n"
	        "  --proto-dump      Print proto table JSON (for differential checks)\n"
	        "  --json            Print full JSON (source + stats + protos)\n"
	        "  --rbxm-list       List scripts inside a .rbxm container\n"
	        "  --rbxm-script N   Lift script index N from a .rbxm container\n"
	        "  --rbxm-all        Emit all scripts from a .rbxm container\n"
	        "  --version         Print version and exit\n",
	        prog);
}

static int is_rbxm_buffer(const uint8_t *buf, size_t len) {
	static const uint8_t magic[14] = {'<', 'r', 'o', 'b', 'l', 'o', 'x', '!', 0x89, 0xFF, '\r', '\n', 0x1A, '\n'};
	return len >= 32 && memcmp(buf, magic, 14) == 0;
}

static int lift_and_emit(const uint8_t *raw, size_t raw_len, const char *label, int opt_stats, int opt_stats_only,
                         int opt_proto_dump, int opt_json) {
	LuauBytecode bc;
	if (luau_bc_parse(raw, raw_len, &bc) != 0) {
		if (opt_json || opt_stats_only) {
			LuauStrBuf sb;
			luau_sb_init(&sb);
			luau_sb_append(&sb, "{\"error\":");
			luau_sb_append_json_str(&sb, bc.error);
			if (label) {
				luau_sb_append(&sb, ",\"path\":");
				luau_sb_append_json_str(&sb, label);
			}
			luau_sb_append(&sb, "}\n");
			fputs(sb.data ? sb.data : "", stdout);
			luau_sb_free(&sb);
		} else {
			fprintf(stderr, "error parsing %s: %s\n", label ? label : "bytecode", bc.error);
		}
		return 1;
	}

	if (opt_proto_dump && !opt_json) {
		LuauStrBuf sb;
		luau_sb_init(&sb);
		luau_sb_append(&sb, "{\"version\":");
		luau_sb_printf(&sb,
		               "%u,\"types_version\":%u,\"opcode_mode\":\"%s\",\"mainid\":%u,"
		               "\"bytes_consumed\":%zu,\"bytes_total\":%zu,\"protos\":",
		               bc.version, bc.types_version, bc.opcode_mode == LUAU_OPCODE_MODE_MUL227 ? "mul227" : "standard",
		               bc.mainid, bc.bytes_consumed, bc.bytes_total);
		luau_print_proto_dump_json(&bc, &sb);
		luau_sb_append(&sb, "}\n");
		fputs(sb.data ? sb.data : "", stdout);
		luau_sb_free(&sb);
		luau_bc_free(&bc);
		return 0;
	}

	LuauLiftResult res;
	if (luau_lift_bytecode(&bc, &res) != 0) {
		fprintf(stderr, "error lifting %s: %s\n", label ? label : "bytecode", res.error);
		luau_lift_free_result(&res);
		luau_bc_free(&bc);
		return 1;
	}

	LuauStrBuf sb;
	luau_sb_init(&sb);
	if (opt_stats_only) {
		luau_print_stats_json(&res, &sb);
		luau_sb_append(&sb, "\n");
		fputs(sb.data ? sb.data : "", stdout);
	} else if (opt_json) {
		luau_print_full_json(&bc, &res, 1, &sb);
		luau_sb_append(&sb, "\n");
		fputs(sb.data ? sb.data : "", stdout);
	} else {
		if (label) luau_sb_printf(&sb, "-- Script: %s\n", label);
		luau_print_source(&res, 1, &sb);
		fputs(sb.data ? sb.data : "", stdout);
	}
	luau_sb_free(&sb);

	if (opt_stats) {
		double cov = res.total_insns > 0 ? (100.0 * (double)res.covered_insns / (double)res.total_insns) : 100.0;
		fprintf(stderr,
		        "[stats] %s: v%u/t%u mode=%s protos=%u bytes=%zu/%zu "
		        "insns=%zu covered=%zu partial=%zu uncovered=%zu coverage=%.2f%% status=%s\n",
		        label ? label : "input", res.version, res.types_version,
		        res.opcode_mode == LUAU_OPCODE_MODE_MUL227 ? "mul227" : "standard", res.proto_count, res.bytes_consumed,
		        res.bytes_total, res.total_insns, res.covered_insns, res.partial_insns, res.uncovered_insns, cov,
		        res.is_partial ? "partial" : "full");
	}

	luau_lift_free_result(&res);
	luau_bc_free(&bc);
	return 0;
}

int main(int argc, char **argv) {
	int opt_stats = 0;
	int opt_stats_only = 0;
	int opt_proto_dump = 0;
	int opt_json = 0;
	int opt_rbxm_list = 0;
	int opt_rbxm_all = 0;
	int rbxm_script_idx = -1;
	const char *path = NULL;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--stats") == 0)
			opt_stats = 1;
		else if (strcmp(argv[i], "--stats-only") == 0)
			opt_stats_only = 1;
		else if (strcmp(argv[i], "--proto-dump") == 0)
			opt_proto_dump = 1;
		else if (strcmp(argv[i], "--json") == 0)
			opt_json = 1;
		else if (strcmp(argv[i], "--rbxm-list") == 0)
			opt_rbxm_list = 1;
		else if (strcmp(argv[i], "--rbxm-all") == 0)
			opt_rbxm_all = 1;
		else if (strcmp(argv[i], "--rbxm-script") == 0 && i + 1 < argc)
			rbxm_script_idx = atoi(argv[++i]);
		else if (strcmp(argv[i], "--version") == 0) {
			puts(luau_lift_version());
			return 0;
		} else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			print_usage(argv[0]);
			return 0;
		} else if (!path) {
			path = argv[i];
		} else {
			fprintf(stderr, "unexpected argument: %s\n", argv[i]);
			return 2;
		}
	}

	if (!path) {
		print_usage(argv[0]);
		return 2;
	}

	size_t len = 0;
	uint8_t *buf = read_entire_file(path, &len);
	if (!buf) {
		fprintf(stderr, "failed to read %s\n", path);
		return 1;
	}

	int rc = 0;
	if (is_rbxm_buffer(buf, len)) {
		LuauRbxmContainer cont;
		if (luau_rbxm_parse(buf, len, &cont) != 0) {
			fprintf(stderr, "failed to parse RBXM %s: %s\n", path, cont.error);
			free(buf);
			return 1;
		}
		if (opt_rbxm_list) {
			for (size_t i = 0; i < cont.count; i++) {
				printf("%zu\t%s\t%s\t%zu\t%s\n", i, cont.scripts[i].class_name,
				       cont.scripts[i].is_bytecode ? "bc" : "src", cont.scripts[i].raw_len,
				       cont.scripts[i].path ? cont.scripts[i].path : "");
			}
		} else if (opt_rbxm_all) {
			for (size_t i = 0; i < cont.count; i++) {
				const LuauRbxmScript *sc = &cont.scripts[i];
				if (sc->is_bytecode) {
					lift_and_emit(sc->raw, sc->raw_len, sc->path, opt_stats, opt_stats_only, opt_proto_dump, opt_json);
				} else {
					printf("-- Script: %s (plain source)\n%.*s\n", sc->path ? sc->path : "", (int)sc->raw_len,
					       (const char *)sc->raw);
				}
			}
		} else {
			size_t idx = rbxm_script_idx >= 0 ? (size_t)rbxm_script_idx : 0;
			if (idx >= cont.count) {
				fprintf(stderr, "script index %zu out of range (count=%zu)\n", idx, cont.count);
				rc = 1;
			} else {
				const LuauRbxmScript *sc = &cont.scripts[idx];
				if (sc->is_bytecode) {
					rc = lift_and_emit(sc->raw, sc->raw_len, sc->path, opt_stats, opt_stats_only, opt_proto_dump,
					                   opt_json);
				} else {
					fwrite(sc->raw, 1, sc->raw_len, stdout);
					fputc('\n', stdout);
				}
			}
		}
		luau_rbxm_free(&cont);
	} else {
		rc = lift_and_emit(buf, len, path, opt_stats, opt_stats_only, opt_proto_dump, opt_json);
	}

	free(buf);
	return rc;
}
