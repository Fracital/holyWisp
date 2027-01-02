/*
 * src/env/env_cli.c - CLI dispatch for `holywisp env <subcmd> [args...]`.
 */
#include "holywisp/env.h"
#include "../npm/edge_tui.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

static void print_usage(void) {
	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, 0, NULL, stdout);
	char brand[192], title[128];
	hw_etui_frvr_wordmark(&t, brand, sizeof(brand));
	hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, "holyWisp Environments", title, sizeof(title));
	printf("%s \xe2\xac\xa2 %s\n\n", brand, title);

	static const char *const cmds[][2] = {
	    {"profiles", "[--json]"},
	    {"up", "<repo-or-name>"},
	    {"enter", "<name> [-- <cmd...>]"},
	    {"create", "[--id ID] [--os linux|windows|macos] [--repo SLUG] [--isolated-net] [--json]"},
	    {"list", "[--json]"},
	    {"exec", "[--kind interactive|compile|test] [--host NODE] [--no-cache] <id> [--] <cmd...>"},
	    {"pool", "[status|probe] [--json]"},
	    {"capacity", "[--kind interactive|compile|test] [--refresh] [--json]"},
	    {"ssh", "<id> [--jump] [--] [cmd...]"},
	    {"url", "<id> [--json]"},
	    {"destroy", "<id>"},
	    {"snapshot", "<create|restore> <id> <name>"},
	    {"export", "<id> <out.tar.zst>"},
	    {"import", "<in.tar.zst> [--id <new-id>]"},
	};
	for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
		char cb[96];
		hw_etui_paint(&t, HW_ETUI_TONE_FRVR_CYAN, cmds[i][0], cb, sizeof(cb));
		printf("  %s", cb);
		size_t pad = strlen(cmds[i][0]) < 10 ? (10 - strlen(cmds[i][0])) : 1;
		for (size_t p = 0; p < pad; p++) putchar(' ');
		printf("%s\n", cmds[i][1]);
	}
}

static int sanitize_env_id(const char *src, char *out, size_t cap) {
	if (!src || !src[0] || !out || cap < 2) return -1;
	size_t w = 0;
	for (size_t i = 0; src[i] != '\0' && w + 1 < cap; i++) {
		unsigned char c = (unsigned char)src[i];
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			out[w++] = (char)c;
		} else if (c >= 'A' && c <= 'Z') {
			out[w++] = (char)tolower(c);
		} else {
			if (w > 0 && out[w - 1] != '-') out[w++] = '-';
		}
	}
	while (w > 0 && (out[w - 1] == '-' || out[w - 1] == '_')) w--;
	out[w] = '\0';
	if (w == 0 || !hw_env_valid_ident(out, cap - 1)) return -1;
	return 0;
}

static int join_args(int argc, char **argv, int start, char *out, size_t cap) {
	if (!out || cap == 0 || start >= argc) return -1;
	size_t pos = 0;
	out[0] = '\0';
	for (int i = start; i < argc; i++) {
		size_t len = strlen(argv[i]);
		if (i > start) {
			if (pos + 1 >= cap) return -1;
			out[pos++] = ' ';
		}
		if (pos + len >= cap) return -1;
		memcpy(out + pos, argv[i], len);
		pos += len;
		out[pos] = '\0';
	}
	return 0;
}

static int join_args_quoted_buf(int argc, char **argv, int start, hw_buf *out) {
	if (!out || start >= argc) return -1;
	// A single argument is passed verbatim so `holywisp env exec id -- 'echo a; echo b'` works.
	if (argc - start == 1) {
		size_t len = strlen(argv[start]);
		if (hw_buf_append(out, argv[start], len) != 0 || hw_buf_append_u8(out, '\0') != 0) return -1;
		return 0;
	}
	for (int i = start; i < argc; i++) {
		if (i > start) {
			if (hw_buf_append_u8(out, ' ') != 0) return -1;
		}
		if (hw_buf_append_u8(out, '\'') != 0) return -1;
		for (const char *p = argv[i]; *p;) {
			const char *run = p;
			while (*p && *p != '\'') p++;
			if (p > run && hw_buf_append(out, run, (size_t)(p - run)) != 0) return -1;
			if (*p == '\'') {
				if (hw_buf_append(out, "'\\''", 4) != 0) return -1;
				p++;
			}
		}
		if (hw_buf_append_u8(out, '\'') != 0) return -1;
	}
	if (hw_buf_append_u8(out, '\0') != 0) return -1;
	return 0;
}

static int cmd_create(int argc, char **argv) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	int as_json = 0;

	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
			req.id = argv[++i];
		} else if (strcmp(argv[i], "--owner") == 0 && i + 1 < argc) {
			req.owner = argv[++i];
		} else if (strcmp(argv[i], "--device") == 0 && i + 1 < argc) {
			req.device = argv[++i];
		} else if (strcmp(argv[i], "--os") == 0 && i + 1 < argc) {
			req.os = argv[++i];
		} else if (strcmp(argv[i], "--arch") == 0 && i + 1 < argc) {
			req.arch = argv[++i];
		} else if (strcmp(argv[i], "--preset") == 0 && i + 1 < argc) {
			req.preset = argv[++i];
		} else if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc) {
			req.repo = argv[++i];
		} else if (strcmp(argv[i], "--repo-path") == 0 && i + 1 < argc) {
			req.repo_path = argv[++i];
		} else if (strcmp(argv[i], "--toolchain") == 0 && i + 1 < argc) {
			req.toolchain = argv[++i];
		} else if (strcmp(argv[i], "--rootfs") == 0 && i + 1 < argc) {
			req.rootfs_dir = argv[++i];
		} else if (strcmp(argv[i], "--isolated-net") == 0) {
			req.isolated_net = 1;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else {
			fprintf(stderr, "holywisp env create: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_create(&req, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env create: %s\n", err);
		return 1;
	}
	if (hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env create: warning: %s\n", err);
	}
	if (hw_env_ssh_write_config(&rec, NULL, 0, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env create: warning: %s\n", err);
	}

	if (as_json) {
		hw_buf b;
		hw_buf_init(&b);
		hw_env_record_to_json(&rec, &b);
		printf("%.*s\n", (int)hw_buf_avail(&b), (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
	} else {
		printf("created %s (slot=%d ip=%s ssh=%u dev=%u)\n", rec.id, rec.slot, rec.private_ip,
		       (unsigned int)rec.ssh_port, (unsigned int)rec.dev_port);
		printf("  int_url:    %s\n", rec.int_url);
		printf("  vibeos_url: %s\n", rec.vibeos_url);
	}
	return 0;
}

static int cmd_list(int argc, char **argv) {
	int as_json = 0;
	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else {
			fprintf(stderr, "holywisp env list: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	hw_env_record *recs = calloc(HW_ENV_MAX_RECORDS, sizeof(hw_env_record));
	if (!recs) {
		fprintf(stderr, "holywisp env list: out of memory\n");
		return 1;
	}
	size_t count = 0;
	if (hw_env_registry_list(recs, HW_ENV_MAX_RECORDS, &count) != 0) {
		free(recs);
		fprintf(stderr, "holywisp env list: failed to read registry\n");
		return 1;
	}

	if (as_json) {
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_append_u8(&b, '[');
		for (size_t i = 0; i < count; i++) {
			if (i > 0) (void)hw_buf_append_u8(&b, ',');
			hw_env_record_to_json(&recs[i], &b);
		}
		(void)hw_buf_append_u8(&b, ']');
		printf("%.*s\n", (int)hw_buf_avail(&b), (const char *)hw_buf_head(&b));
		hw_buf_free(&b);
	} else if (count == 0) {
		hw_etui_theme t;
		hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
		char l1[192], l2[192];
		hw_etui_paint(&t, HW_ETUI_TONE_WHITE, "No sandboxed environments registered yet.", l1, sizeof(l1));
		hw_etui_paint(&t, HW_ETUI_TONE_GRAY, "Quick start: holywisp env up <repo-or-profile>", l2, sizeof(l2));
		const char *lines[2] = {l1, l2};
		hw_etui_render_box(stdout, &t, "holyWisp Environments", "0 active", lines, 2, HW_ETUI_TONE_FRVR_VIOLET);
	} else {
		hw_etui_theme t;
		hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
		static const hw_etui_col cols[7] = {
		    {"ID", HW_ETUI_ALIGN_LEFT, 1, 10, 32},
		    {"OS", HW_ETUI_ALIGN_LEFT, 2, 5, 10},
		    {"State", HW_ETUI_ALIGN_LEFT, 1, 7, 14},
		    {"IP", HW_ETUI_ALIGN_LEFT, 3, 7, 18},
		    {"SSH", HW_ETUI_ALIGN_RIGHT, 3, 4, 6},
		    {"Dev", HW_ETUI_ALIGN_RIGHT, 3, 4, 6},
		    {"URL", HW_ETUI_ALIGN_LEFT, 4, 8, 44},
		};
		char (*cells)[7][192] = calloc(count, sizeof(*cells));
		const char *(*row_ptrs)[7] = calloc(count, sizeof(*row_ptrs));
		const char *const **table_rows = calloc(count, sizeof(*table_rows));
		if (cells && row_ptrs && table_rows) {
			for (size_t i = 0; i < count; i++) {
				hw_etui_container_label(&t, recs[i].id, recs[i].host[0] ? recs[i].host : NULL, cells[i][0],
				                        sizeof(cells[i][0]));
				snprintf(cells[i][1], sizeof(cells[i][1]), "%s", recs[i].os);
				int running = (strcmp(recs[i].state, "running") == 0 || strcmp(recs[i].state, "ready") == 0 ||
				               strcmp(recs[i].state, "active") == 0);
				hw_etui_badge(&t, recs[i].state[0] ? recs[i].state : "unknown",
				              running ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_GRAY, cells[i][2],
				              sizeof(cells[i][2]));
				snprintf(cells[i][3], sizeof(cells[i][3]), "%s", recs[i].private_ip);
				snprintf(cells[i][4], sizeof(cells[i][4]), "%u", (unsigned int)recs[i].ssh_port);
				snprintf(cells[i][5], sizeof(cells[i][5]), "%u", (unsigned int)recs[i].dev_port);
				snprintf(cells[i][6], sizeof(cells[i][6]), "%.*s", (int)(sizeof(cells[i][6]) - 1), recs[i].int_url);
				for (size_t c = 0; c < 7; c++) row_ptrs[i][c] = cells[i][c];
				table_rows[i] = row_ptrs[i];
			}
			hw_etui_table tbl = {
			    .out = stdout,
			    .theme = &t,
			    .cols = cols,
			    .n_cols = 7,
			    .rows = table_rows,
			    .n_rows = count,
			    .total_row = NULL,
			    .border_tone = HW_ETUI_TONE_FRVR_VIOLET,
			};
			hw_etui_render_table(&tbl);
		}
		free(cells);
		free(row_ptrs);
		free(table_rows);
	}
	free(recs);
	return 0;
}

static int parse_work_kind(const char *s, hw_env_work_kind *out) {
	if (!s || !out) return -1;
	if (strcmp(s, "interactive") == 0) {
		*out = HW_ENV_WORK_INTERACTIVE;
		return 0;
	}
	if (strcmp(s, "compile") == 0) {
		*out = HW_ENV_WORK_COMPILE;
		return 0;
	}
	if (strcmp(s, "test") == 0) {
		*out = HW_ENV_WORK_TEST;
		return 0;
	}
	return -1;
}

static void cli_stream_cb(int is_stderr, const uint8_t *data, size_t len, void *ctx) {
	(void)ctx;
	FILE *stream = is_stderr ? stderr : stdout;
	if (data && len > 0) {
		fwrite(data, 1, len, stream);
		fflush(stream);
	}
}

static int is_remote_pool_host(const char *host) {
	if (!host || !host[0]) return 0;
	return strcmp(host, "local") != 0 && strcmp(host, "devbox") != 0 && strcmp(host, "laptop") != 0;
}

static int exec_remote_pool(const hw_env_record *rec, const char *cmd) {
	char ssh_cmd[8192];
	int n = snprintf(ssh_cmd, sizeof(ssh_cmd),
	                 "ssh -o BatchMode=yes -o ConnectTimeout=5 %s "
	                 "\"mkdir -p ~/hw-envs/%s && cd ~/hw-envs/%s && %s\"",
	                 rec->host, rec->id, rec->id, cmd);
	if (n < 0 || (size_t)n >= sizeof(ssh_cmd)) {
		fprintf(stderr, "holywisp env exec: remote command too long\n");
		return 1;
	}
	int status = system(ssh_cmd);
	if (status == -1) return 1;
	if (WIFEXITED(status)) return WEXITSTATUS(status);
	return 1;
}

static int cmd_exec(int argc, char **argv) {
	const char *id = NULL;
	const char *host_override = NULL;
	hw_env_work_kind kind = HW_ENV_WORK_INTERACTIVE;
	int no_cache = 0;
	int timeout_ms = 0;
	int cmd_start = 3;

	while (cmd_start < argc) {
		if (strcmp(argv[cmd_start], "--") == 0) {
			cmd_start++;
			break;
		}
		if (strcmp(argv[cmd_start], "--kind") == 0) {
			if (cmd_start + 1 >= argc) {
				fprintf(stderr, "holywisp env exec: --kind requires a value\n");
				return 1;
			}
			if (parse_work_kind(argv[cmd_start + 1], &kind) != 0) {
				fprintf(stderr, "holywisp env exec: invalid kind '%s'\n", argv[cmd_start + 1]);
				return 1;
			}
			cmd_start += 2;
			continue;
		}
		if (strcmp(argv[cmd_start], "--host") == 0) {
			if (cmd_start + 1 >= argc) {
				fprintf(stderr, "holywisp env exec: --host requires a value\n");
				return 1;
			}
			host_override = argv[cmd_start + 1];
			cmd_start += 2;
			continue;
		}
		if (strcmp(argv[cmd_start], "--no-cache") == 0) {
			no_cache = 1;
			cmd_start++;
			continue;
		}
		if (strcmp(argv[cmd_start], "--timeout") == 0) {
			if (cmd_start + 1 >= argc) {
				fprintf(stderr, "holywisp env exec: --timeout requires a value\n");
				return 1;
			}
			timeout_ms = atoi(argv[cmd_start + 1]);
			cmd_start += 2;
			continue;
		}
		if (!id) {
			id = argv[cmd_start++];
			continue;
		}
		break;
	}
	if (!id || cmd_start >= argc) {
		fprintf(stderr,
		        "usage: holywisp env exec [--kind interactive|compile|test] [--host NODE] [--no-cache] [--timeout MS] "
		        "<id> [--] <cmd...>\n");
		return 1;
	}

	hw_buf cmd_buf;
	hw_buf_init(&cmd_buf);
	if (join_args_quoted_buf(argc, argv, cmd_start, &cmd_buf) != 0) {
		hw_buf_free(&cmd_buf);
		fprintf(stderr, "holywisp env exec: out of memory building command\n");
		return 1;
	}
	const char *cmd = (const char *)hw_buf_head(&cmd_buf);

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		hw_buf_free(&cmd_buf);
		fprintf(stderr, "holywisp env exec: %s\n", err);
		return 1;
	}

	hw_env_capacity_decision dec;
	hw_env_capacity_route(kind, no_cache, &dec);
	if (host_override && host_override[0]) {
		snprintf(rec.host, sizeof(rec.host), "%s", host_override);
	} else if (dec.target_host[0]) {
		snprintf(rec.host, sizeof(rec.host), "%s", dec.target_host);
	}

	if (is_remote_pool_host(rec.host) && hw_env_valid_ident(rec.host, HW_ENV_HOST_MAX - 1)) {
		int remote_rc = exec_remote_pool(&rec, cmd);
		hw_buf_free(&cmd_buf);
		return remote_rc;
	}

	hw_env_exec_result res;
	int rc = hw_env_sandbox_exec_stream(&rec, cmd, timeout_ms, cli_stream_cb, NULL, NULL, &res, err, sizeof(err));
	hw_buf_free(&cmd_buf);

	if (rc != 0) {
		fprintf(stderr, "holywisp env exec: %s\n", err);
		return res.exit_code > 0 ? res.exit_code : 1;
	}
	return res.exit_code;
}

static int cmd_ssh(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env ssh <id> [--jump] [--] [cmd...]\n");
		return 1;
	}
	const char *id = argv[3];
	int via_jump = 0;
	int cmd_start = 4;

	while (cmd_start < argc) {
		if (strcmp(argv[cmd_start], "--") == 0) {
			cmd_start++;
			break;
		}
		if (strcmp(argv[cmd_start], "--jump") == 0) {
			via_jump = 1;
			cmd_start++;
			continue;
		}
		break;
	}

	char remote_cmd[2048];
	remote_cmd[0] = '\0';
	if (cmd_start < argc) {
		if (join_args(argc, argv, cmd_start, remote_cmd, sizeof(remote_cmd)) != 0) {
			fprintf(stderr, "holywisp env ssh: remote command too long\n");
			return 1;
		}
	}

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env ssh: %s\n", err);
		return 1;
	}
	(void)hw_env_ssh_sync_client_config(NULL, 0, NULL, 0);

	char cmd_out[4096];
	if (hw_env_ssh_format_cmd(&rec, via_jump, remote_cmd[0] ? remote_cmd : NULL, cmd_out, sizeof(cmd_out)) != 0) {
		fprintf(stderr, "holywisp env ssh: failed to format ssh command\n");
		return 1;
	}
	printf("%s\n", cmd_out);
	return 0;
}

static int cmd_url(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env url <id> [--json]\n");
		return 1;
	}
	const char *id = argv[3];
	int as_json = (argc > 4 && strcmp(argv[4], "--json") == 0);

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env url: %s\n", err);
		return 1;
	}

	if (as_json) {
		printf("{\"id\":\"%s\",\"int_url\":\"%s\",\"vibeos_url\":\"%s\"}\n", rec.id, rec.int_url, rec.vibeos_url);
	} else {
		printf("int_url:    %s\n", rec.int_url);
		printf("vibeos_url: %s\n", rec.vibeos_url);
	}
	return 0;
}

static int cmd_destroy(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env destroy <id>\n");
		return 1;
	}
	const char *id = argv[3];
	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env destroy: %s\n", err);
		return 1;
	}
	(void)hw_env_overlay_unmount(&rec, err, sizeof(err));
	if (hw_env_registry_delete(id, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env destroy: %s\n", err);
		return 1;
	}
	printf("destroyed %s\n", id);
	return 0;
}

static int cmd_snapshot(int argc, char **argv) {
	if (argc < 6) {
		fprintf(stderr, "usage: holywisp env snapshot <create|restore> <id> <name>\n");
		return 1;
	}
	const char *action = argv[3];
	const char *id = argv[4];
	const char *snap_name = argv[5];

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env snapshot: %s\n", err);
		return 1;
	}

	if (strcmp(action, "create") == 0) {
		char snap_path[HW_ENV_PATH_MAX];
		uint64_t bytes = 0;
		if (hw_env_overlay_snapshot_create(&rec, snap_name, snap_path, sizeof(snap_path), &bytes, err, sizeof(err)) !=
		    0) {
			fprintf(stderr, "holywisp env snapshot create: %s\n", err);
			return 1;
		}
		printf("snapshot %s created (%s, %" PRIu64 " bytes)\n", snap_name, snap_path, bytes);
		return 0;
	}
	if (strcmp(action, "restore") == 0) {
		if (hw_env_overlay_snapshot_restore(&rec, snap_name, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp env snapshot restore: %s\n", err);
			return 1;
		}
		printf("snapshot %s restored into %s\n", snap_name, rec.upper_dir);
		return 0;
	}
	fprintf(stderr, "holywisp env snapshot: unknown action '%s' (expected create or restore)\n", action);
	return 1;
}

static int cmd_capacity(int argc, char **argv) {
	hw_env_work_kind kind = HW_ENV_WORK_COMPILE;
	int refresh = 0;
	int as_json = 0;

	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--kind") == 0 && i + 1 < argc) {
			const char *k = argv[++i];
			if (strcmp(k, "interactive") == 0) {
				kind = HW_ENV_WORK_INTERACTIVE;
			} else if (strcmp(k, "compile") == 0) {
				kind = HW_ENV_WORK_COMPILE;
			} else if (strcmp(k, "test") == 0) {
				kind = HW_ENV_WORK_TEST;
			} else {
				fprintf(stderr, "holywisp env capacity: invalid kind '%s'\n", k);
				return 1;
			}
		} else if (strcmp(argv[i], "--refresh") == 0) {
			refresh = 1;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else {
			fprintf(stderr, "holywisp env capacity: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	hw_env_capacity_decision dec;
	hw_env_capacity_route(kind, refresh, &dec);

	if (as_json) {
		printf("{\"target_host\":\"%s\",\"bench_state\":\"%s\",\"bench_load1\":%.2f,"
		       "\"bench_mem_avail_gib\":%.2f,\"bench_disk_free_gib\":%.2f,"
		       "\"devbox_saturated\":%d,\"deferred\":%d,\"reason\":\"%s\"}\n",
		       dec.target_host, hw_ci_bench_state_name(dec.bench_state), dec.bench_load1, dec.bench_mem_avail_gib,
		       dec.bench_disk_free_gib, dec.devbox_saturated, dec.deferred, dec.reason);
	} else {
		hw_etui_theme t;
		hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
		char l1[256], l2[256], l3[320];
		char tgt_p[96], st_p[64];
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, dec.target_host, tgt_p, sizeof(tgt_p));
		hw_etui_paint_bold(&t, dec.devbox_saturated ? HW_ETUI_TONE_FRVR_GOLD : HW_ETUI_TONE_FRVR_EMERALD,
		                   hw_ci_bench_state_name(dec.bench_state), st_p, sizeof(st_p));
		snprintf(l1, sizeof(l1), "Target: %s  (deferred: %s)", tgt_p, dec.deferred ? "yes" : "no");
		snprintf(l2, sizeof(l2), "Bench:  %s  load1=%.2f  mem_avail=%.1f GiB  disk_free=%.1f GiB", st_p,
		         dec.bench_load1, dec.bench_mem_avail_gib, dec.bench_disk_free_gib);
		snprintf(l3, sizeof(l3), "Reason: %s", dec.reason);
		const char *lines[3] = {l1, l2, l3};
		hw_etui_render_box(stdout, &t, "Environment Capacity", NULL, lines, 3, HW_ETUI_TONE_FRVR_CYAN);
	}
	return 0;
}

static int cmd_profiles(int argc, char **argv) {
	int as_json = 0;
	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else {
			fprintf(stderr, "holywisp env profiles: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	size_t count = 0;
	const hw_env_profile *profs = hw_env_profile_all(&count);
	if (as_json) {
		printf("[");
		for (size_t i = 0; i < count; i++) {
			char path[HW_ENV_PATH_MAX];
			if (hw_env_profile_resolve_path(&profs[i], path, sizeof(path)) != 0) path[0] = '\0';
			if (i > 0) printf(",");
			printf("{\"slug\":\"%s\",\"toolchain\":\"%s\",\"path\":\"%s\",\"uses_vibe_sess\":%d,\"uses_agy_host\":%d}",
			       profs[i].slug, profs[i].toolchain, path, profs[i].uses_vibe_sess, profs[i].uses_agy_host);
		}
		printf("]\n");
		return 0;
	}

	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	static const hw_etui_col cols[5] = {
	    {"Profile", HW_ETUI_ALIGN_LEFT, 1, 10, 24},
	    {"Toolchain", HW_ETUI_ALIGN_LEFT, 2, 8, 16},
	    {"Workspace Path", HW_ETUI_ALIGN_LEFT, 3, 12, 48},
	    {"Vibe", HW_ETUI_ALIGN_CENTER, 3, 4, 8},
	    {"Agy", HW_ETUI_ALIGN_CENTER, 4, 4, 8},
	};
	char (*cells)[5][HW_ENV_PATH_MAX + 64] = calloc(count, sizeof(*cells));
	const char *(*row_ptrs)[5] = calloc(count, sizeof(*row_ptrs));
	const char *const **table_rows = calloc(count, sizeof(*table_rows));
	if (cells && row_ptrs && table_rows) {
		for (size_t i = 0; i < count; i++) {
			char path[HW_ENV_PATH_MAX];
			struct stat st;
			int exists = 0;
			if (hw_env_profile_resolve_path(&profs[i], path, sizeof(path)) != 0) {
				snprintf(path, sizeof(path), "-");
			} else if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
				exists = 1;
			}
			hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, profs[i].slug, cells[i][0], sizeof(cells[i][0]));
			hw_etui_paint(&t, HW_ETUI_TONE_FRVR_VIOLET, profs[i].toolchain, cells[i][1], sizeof(cells[i][1]));
			if (exists) {
				char mark[48];
				hw_etui_paint(&t, HW_ETUI_TONE_FRVR_EMERALD, "\xe2\x9c\x93", mark, sizeof(mark));
				snprintf(cells[i][2], sizeof(cells[i][2]), "%s %s", mark, path);
			} else {
				hw_etui_paint(&t, HW_ETUI_TONE_GRAY, path, cells[i][2], sizeof(cells[i][2]));
			}
			hw_etui_paint(&t, profs[i].uses_vibe_sess ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_DARK_GRAY,
			              profs[i].uses_vibe_sess ? "yes" : "-", cells[i][3], sizeof(cells[i][3]));
			hw_etui_paint(&t, profs[i].uses_agy_host ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_DARK_GRAY,
			              profs[i].uses_agy_host ? "yes" : "-", cells[i][4], sizeof(cells[i][4]));
			for (size_t c = 0; c < 5; c++) row_ptrs[i][c] = cells[i][c];
			table_rows[i] = row_ptrs[i];
		}
		hw_etui_table tbl = {
		    .out = stdout,
		    .theme = &t,
		    .cols = cols,
		    .n_cols = 5,
		    .rows = table_rows,
		    .n_rows = count,
		    .total_row = NULL,
		    .border_tone = HW_ETUI_TONE_FRVR_VIOLET,
		};
		hw_etui_render_table(&tbl);
	}
	free(cells);
	free(row_ptrs);
	free(table_rows);
	return 0;
}

static int cmd_up(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env up <repo-or-name>\n");
		return 1;
	}
	const char *arg = argv[3];
	const hw_env_profile *prof = hw_env_profile_find(arg);

	char san_id[HW_ENV_ID_MAX];
	const char *id_src = prof ? prof->slug : arg;
	if (sanitize_env_id(id_src, san_id, sizeof(san_id)) != 0) {
		fprintf(stderr, "holywisp env up: invalid environment name '%s'\n", arg);
		return 1;
	}

	hw_env_record rec;
	char err[256];
	int found = 0;
	if (hw_env_registry_load(arg, &rec, NULL, 0) == 0) {
		found = 1;
	} else if (strcmp(san_id, arg) != 0 && hw_env_registry_load(san_id, &rec, NULL, 0) == 0) {
		found = 1;
	}

	if (found) {
		if (hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp env up: warning: %s\n", err);
		}
		char ssh_cmd[1024];
		if (hw_env_ssh_format_cmd(&rec, 0, NULL, ssh_cmd, sizeof(ssh_cmd)) != 0) {
			snprintf(ssh_cmd, sizeof(ssh_cmd), "-");
		}
		printf("env:        %s\n", rec.id);
		printf("int_url:    %s\n", rec.int_url);
		printf("vibeos_url: %s\n", rec.vibeos_url);
		if (rec.vibe_sess_url[0]) printf("vibe_sess:  %s\n", rec.vibe_sess_url);
		if (rec.agy_host_url[0]) printf("agy_host:   %s\n", rec.agy_host_url);
		printf("ssh:        %s\n", ssh_cmd);
		return 0;
	}

	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = san_id;
	if (prof) req.repo = prof->slug;

	if (hw_env_registry_create(&req, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env up: %s\n", err);
		return 1;
	}
	if (hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env up: warning: %s\n", err);
	}
	if (hw_env_ssh_write_config(&rec, NULL, 0, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env up: warning: %s\n", err);
	}

	hw_buf b;
	hw_buf_init(&b);
	hw_env_record_to_json(&rec, &b);
	printf("%.*s\n", (int)hw_buf_avail(&b), (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 0;
}

static int cmd_enter(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env enter <name> [-- <cmd...>]\n");
		return 1;
	}
	const char *name = argv[3];
	int cmd_start = 4;
	if (cmd_start < argc && strcmp(argv[cmd_start], "--") == 0) {
		cmd_start++;
	}

	char cmd[4096];
	if (cmd_start < argc) {
		if (join_args(argc, argv, cmd_start, cmd, sizeof(cmd)) != 0) {
			fprintf(stderr, "holywisp env enter: command too long\n");
			return 1;
		}
	} else {
		snprintf(cmd, sizeof(cmd), "id; pwd; ls /tmp/hw-bin");
	}

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(name, &rec, err, sizeof(err)) != 0) {
		const hw_env_profile *prof = hw_env_profile_find(name);
		char san_id[HW_ENV_ID_MAX];
		if (!prof || sanitize_env_id(prof->slug, san_id, sizeof(san_id)) != 0 ||
		    hw_env_registry_load(san_id, &rec, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp env enter: %s\n", err);
			return 1;
		}
	}

	hw_buf out;
	hw_buf_init(&out);
	hw_env_exec_result res;
	int rc = hw_env_sandbox_exec(&rec, cmd, 0, &out, &res, err, sizeof(err));
	if (hw_buf_avail(&out) > 0) {
		fwrite(hw_buf_head(&out), 1, hw_buf_avail(&out), stdout);
	}
	hw_buf_free(&out);

	if (rc != 0) {
		fprintf(stderr, "holywisp env enter: %s\n", err);
		return res.exit_code > 0 ? res.exit_code : 1;
	}
	return res.exit_code;
}

static int cmd_export(int argc, char **argv) {
	if (argc < 5) {
		fprintf(stderr, "usage: holywisp env export <id> <out.tar.zst>\n");
		return 1;
	}
	const char *id = argv[3];
	const char *out_path = argv[4];

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env export: %s\n", err);
		return 1;
	}

	uint64_t bytes = 0;
	if (hw_env_export_bundle(&rec, out_path, &bytes, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env export: %s\n", err);
		return 1;
	}
	printf("exported %s -> %s (%" PRIu64 " bytes)\n", rec.id, out_path, bytes);
	return 0;
}

static int cmd_import(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: holywisp env import <in.tar.zst> [--id <new-id>]\n");
		return 1;
	}
	const char *in_path = argv[3];
	const char *override_id = NULL;

	for (int i = 4; i < argc; i++) {
		if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) {
			override_id = argv[++i];
		} else {
			fprintf(stderr, "holywisp env import: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	hw_env_record rec;
	char err[256];
	if (hw_env_import_bundle(in_path, override_id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env import: %s\n", err);
		return 1;
	}

	hw_buf b;
	hw_buf_init(&b);
	hw_env_record_to_json(&rec, &b);
	printf("%.*s\n", (int)hw_buf_avail(&b), (const char *)hw_buf_head(&b));
	hw_buf_free(&b);
	return 0;
}

static const char *role_name(hw_env_node_role role) {
	switch (role) {
	case HW_ENV_ROLE_COORDINATOR:
		return "coord";
	case HW_ENV_ROLE_BUILDER:
		return "builder";
	case HW_ENV_ROLE_EDGE:
		return "edge";
	case HW_ENV_ROLE_LAPTOP:
		return "laptop";
	}
	return "unknown";
}

static const char *node_state_name(hw_env_node_state st) {
	switch (st) {
	case HW_ENV_NODE_OK:
		return "OK";
	case HW_ENV_NODE_SUSPECT:
		return "SUSPECT";
	case HW_ENV_NODE_DEAD:
		return "DEAD";
	}
	return "UNKNOWN";
}

static int cmd_pool(int argc, char **argv) {
	int as_json = 0;
	for (int i = 3; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (strcmp(argv[i], "status") == 0 || strcmp(argv[i], "probe") == 0) {
			continue;
		} else {
			fprintf(stderr, "holywisp env pool: unknown option '%s'\n", argv[i]);
			return 1;
		}
	}

	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int64_t now_ms = (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);

	hw_env_pool pool;
	memset(&pool, 0, sizeof(pool));
	char err[256] = "";
	if (hw_env_pool_probe_hosts(&pool, now_ms, err, sizeof(err)) < 0) {
		fprintf(stderr, "holywisp env pool: %s\n", err[0] ? err : "probe failed");
		return 1;
	}

	int total_threads = 0;
	for (size_t i = 0; i < pool.node_count; i++) {
		total_threads += pool.nodes[i].nproc;
	}

	char c_reason[128] = "";
	char t_reason[128] = "";
	const hw_env_node *sel_compile = hw_env_pool_select(&pool, HW_ENV_WORK_COMPILE, c_reason, sizeof(c_reason));
	const hw_env_node *sel_test = hw_env_pool_select(&pool, HW_ENV_WORK_TEST, t_reason, sizeof(t_reason));

	if (as_json) {
		printf("{\"boot_gen\":%u,\"total_threads\":%d,\"selected_compile\":\"%s\",\"selected_test\":\"%s\",\"nodes\":[",
		       pool.boot_gen, total_threads, sel_compile ? sel_compile->node_id : "",
		       sel_test ? sel_test->node_id : "");
		for (size_t i = 0; i < pool.node_count; i++) {
			const hw_env_node *n = &pool.nodes[i];
			double score = hw_env_pool_score_node(n, HW_ENV_WORK_COMPILE);
			printf("%s{\"node_id\":\"%s\",\"role\":\"%s\",\"state\":\"%s\",\"nproc\":%d,\"load1\":%.2f,"
			       "\"psi_cpu_avg10\":%.2f,\"mem_avail_mib\":%" PRIu64 ",\"disk_free_gib\":%" PRIu64
			       ",\"temp_mc\":%d,\"on_ac\":%d,\"score\":%.4f}",
			       i > 0 ? "," : "", n->node_id, role_name(n->role), node_state_name(n->state), n->nproc, n->load1,
			       n->psi_cpu_avg10, n->mem_avail_mib, n->disk_free_gib, n->temp_mc, n->on_ac, score);
		}
		printf("]}\n");
		return 0;
	}

	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	char sub[96], sum1[512], sum2[512];
	snprintf(sub, sizeof(sub), "%zu nodes | %d threads | gen %u", pool.node_count, total_threads, pool.boot_gen);
	char cs_p[128], ts_p[128];
	if (sel_compile && strcmp(sel_compile->node_id, "frvr") == 0)
		hw_etui_frvr_wordmark(&t, cs_p, sizeof(cs_p));
	else
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, sel_compile ? sel_compile->node_id : "none", cs_p, sizeof(cs_p));
	if (sel_test && strcmp(sel_test->node_id, "frvr") == 0)
		hw_etui_frvr_wordmark(&t, ts_p, sizeof(ts_p));
	else
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, sel_test ? sel_test->node_id : "none", ts_p, sizeof(ts_p));
	snprintf(sum1, sizeof(sum1), "Compile target: %s (%s)", cs_p, c_reason);
	snprintf(sum2, sizeof(sum2), "Test target:    %s (%s)", ts_p, t_reason);
	const char *slines[2] = {sum1, sum2};
	hw_etui_render_box(stdout, &t, "holyWisp Compute Pool", sub, slines, 2, HW_ETUI_TONE_FRVR_CYAN);

	static const hw_etui_col cols[10] = {
	    {"Node", HW_ETUI_ALIGN_LEFT, 1, 8, 22},
	    {"Role", HW_ETUI_ALIGN_LEFT, 2, 6, 10},
	    {"Cores", HW_ETUI_ALIGN_RIGHT, 1, 5, 7},
	    {"Load1", HW_ETUI_ALIGN_RIGHT, 2, 5, 8},
	    {"PSI%", HW_ETUI_ALIGN_RIGHT, 3, 5, 8},
	    {"Mem MiB", HW_ETUI_ALIGN_RIGHT, 2, 7, 10},
	    {"Temp C", HW_ETUI_ALIGN_RIGHT, 4, 6, 8},
	    {"AC", HW_ETUI_ALIGN_CENTER, 4, 3, 4},
	    {"Score", HW_ETUI_ALIGN_RIGHT, 1, 6, 9},
	    {"State", HW_ETUI_ALIGN_LEFT, 1, 6, 12},
	};
	char (*cells)[10][192] = pool.node_count > 0 ? calloc(pool.node_count, sizeof(*cells)) : NULL;
	const char *(*row_ptrs)[10] = pool.node_count > 0 ? calloc(pool.node_count, sizeof(*row_ptrs)) : NULL;
	const char *const **table_rows = pool.node_count > 0 ? calloc(pool.node_count, sizeof(*table_rows)) : NULL;
	if (cells && row_ptrs && table_rows) {
		for (size_t i = 0; i < pool.node_count; i++) {
			const hw_env_node *n = &pool.nodes[i];
			double score = hw_env_pool_score_node(n, HW_ENV_WORK_COMPILE);
			char np[128];
			if (strcmp(n->node_id, "frvr") == 0) {
				hw_etui_frvr_wordmark(&t, cells[i][0], sizeof(cells[i][0]));
			} else if (strcmp(n->node_id, "swerble") == 0) {
				hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_GOLD, n->node_id, cells[i][0], sizeof(cells[i][0]));
			} else if (strcmp(n->node_id, "laptop") == 0 || strcmp(n->node_id, "host") == 0 ||
			           strcmp(n->node_id, "local") == 0) {
				hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, n->node_id, np, sizeof(np));
				snprintf(cells[i][0], sizeof(cells[i][0]), "%s", np);
			} else {
				hw_etui_container_label(&t, n->node_id, NULL, cells[i][0], sizeof(cells[i][0]));
			}
			hw_etui_paint(&t, HW_ETUI_TONE_GRAY, role_name(n->role), cells[i][1], sizeof(cells[i][1]));
			snprintf(cells[i][2], sizeof(cells[i][2]), "%d", n->nproc);
			snprintf(cells[i][3], sizeof(cells[i][3]), "%.2f", n->load1);
			char psi_s[16];
			snprintf(psi_s, sizeof(psi_s), "%.2f", n->psi_cpu_avg10);
			hw_etui_paint(&t, hw_etui_pct_tone(n->psi_cpu_avg10, 20.0, 50.0), psi_s, cells[i][4], sizeof(cells[i][4]));
			snprintf(cells[i][5], sizeof(cells[i][5]), "%" PRIu64, n->mem_avail_mib);
			if (n->temp_mc >= 0) {
				snprintf(cells[i][6], sizeof(cells[i][6]), "%.1f", (double)n->temp_mc / 1000.0);
			} else {
				snprintf(cells[i][6], sizeof(cells[i][6]), "-");
			}
			snprintf(cells[i][7], sizeof(cells[i][7]), "%s", n->on_ac ? "ac" : "bat");
			char sc_s[24];
			snprintf(sc_s, sizeof(sc_s), "%.3f", score);
			hw_etui_paint(&t, score >= 0.5 ? HW_ETUI_TONE_FRVR_EMERALD : (score > 0.15 ? HW_ETUI_TONE_FRVR_GOLD : HW_ETUI_TONE_FRVR_CRIMSON),
			              sc_s, cells[i][8], sizeof(cells[i][8]));
			hw_etui_tone st_tone = (n->state == HW_ENV_NODE_OK)
			                           ? HW_ETUI_TONE_FRVR_EMERALD
			                           : (n->state == HW_ENV_NODE_SUSPECT ? HW_ETUI_TONE_FRVR_GOLD : HW_ETUI_TONE_FRVR_CRIMSON);
			hw_etui_badge(&t, node_state_name(n->state), st_tone, cells[i][9], sizeof(cells[i][9]));
			for (size_t c = 0; c < 10; c++) row_ptrs[i][c] = cells[i][c];
			table_rows[i] = row_ptrs[i];
		}
		hw_etui_table tbl = {
		    .out = stdout,
		    .theme = &t,
		    .cols = cols,
		    .n_cols = 10,
		    .rows = table_rows,
		    .n_rows = pool.node_count,
		    .total_row = NULL,
		    .border_tone = HW_ETUI_TONE_FRVR_VIOLET,
		};
		hw_etui_render_table(&tbl);
	}
	free(cells);
	free(row_ptrs);
	free(table_rows);
	return 0;
}

int hw_env_cli_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "env") != 0) return -1;
	if (argc < 3 || strcmp(argv[2], "help") == 0 || strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0) {
		print_usage();
		return 0;
	}

	const char *sub = argv[2];
	if (strcmp(sub, "profiles") == 0) return cmd_profiles(argc, argv);
	if (strcmp(sub, "up") == 0) return cmd_up(argc, argv);
	if (strcmp(sub, "enter") == 0) return cmd_enter(argc, argv);
	if (strcmp(sub, "create") == 0) return cmd_create(argc, argv);
	if (strcmp(sub, "list") == 0) return cmd_list(argc, argv);
	if (strcmp(sub, "exec") == 0) return cmd_exec(argc, argv);
	if (strcmp(sub, "ssh") == 0) return cmd_ssh(argc, argv);
	if (strcmp(sub, "url") == 0) return cmd_url(argc, argv);
	if (strcmp(sub, "destroy") == 0) return cmd_destroy(argc, argv);
	if (strcmp(sub, "snapshot") == 0) return cmd_snapshot(argc, argv);
	if (strcmp(sub, "export") == 0) return cmd_export(argc, argv);
	if (strcmp(sub, "import") == 0) return cmd_import(argc, argv);
	if (strcmp(sub, "capacity") == 0) return cmd_capacity(argc, argv);
	if (strcmp(sub, "pool") == 0) return cmd_pool(argc, argv);

	fprintf(stderr, "holywisp env: unknown subcommand '%s'\n", sub);
	print_usage();
	return 1;
}
