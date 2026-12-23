/*
 * src/env/env_cli.c - CLI dispatch for `holywisp env <subcmd> [args...]`.
 */
#include "holywisp/env.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(void) {
	printf("Usage: holywisp env <subcommand> [options]\n"
	       "\n"
	       "Subcommands:\n"
	       "  profiles [--json]\n"
	       "  up       <repo-or-name>\n"
	       "  enter    <name> [-- <cmd...>]\n"
	       "  create   [--id ID] [--owner USER] [--device DEV] [--os linux|windows|macos]\n"
	       "           [--arch ARCH] [--preset PRESET] [--repo SLUG] [--repo-path DIR]\n"
	       "           [--toolchain TC] [--rootfs DIR] [--isolated-net] [--json]\n"
	       "  list     [--json]\n"
	       "  exec     <id> [--timeout MS] [--] <cmd...>\n"
	       "  ssh      <id> [--jump] [--] [cmd...]\n"
	       "  url      <id> [--json]\n"
	       "  destroy  <id>\n"
	       "  snapshot <create|restore> <id> <name>\n"
	       "  export   <id> <out.tar.zst>\n"
	       "  import   <in.tar.zst> [--id <new-id>]\n"
	       "  capacity [--kind interactive|compile|test] [--refresh] [--json]\n");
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

static int join_args_quoted(int argc, char **argv, int start, char *out, size_t cap) {
	if (!out || cap == 0 || start >= argc) return -1;
	// A single argument is passed verbatim so `holywisp env exec id -- 'echo a; echo b'` works.
	if (argc - start == 1) {
		size_t len = strlen(argv[start]);
		if (len >= cap) return -1;
		memcpy(out, argv[start], len + 1);
		return 0;
	}
	size_t pos = 0;
	out[0] = '\0';
	for (int i = start; i < argc; i++) {
		if (i > start) {
			if (pos + 1 >= cap) return -1;
			out[pos++] = ' ';
		}
		if (pos + 1 >= cap) return -1;
		out[pos++] = '\'';
		for (const char *p = argv[i]; *p; p++) {
			if (*p == '\'') {
				if (pos + 4 >= cap) return -1;
				memcpy(out + pos, "'\\''", 4);
				pos += 4;
			} else {
				if (pos + 1 >= cap) return -1;
				out[pos++] = *p;
			}
		}
		if (pos + 1 >= cap) return -1;
		out[pos++] = '\'';
		out[pos] = '\0';
	}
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
		printf("no environments\n");
	} else {
		printf("%-20s %-8s %-8s %-14s %-6s %-6s %s\n", "ID", "OS", "STATE", "IP", "SSH", "DEV", "INT_URL");
		for (size_t i = 0; i < count; i++) {
			printf("%-20s %-8s %-8s %-14s %-6u %-6u %s\n", recs[i].id, recs[i].os, recs[i].state, recs[i].private_ip,
			       (unsigned int)recs[i].ssh_port, (unsigned int)recs[i].dev_port, recs[i].int_url);
		}
	}
	free(recs);
	return 0;
}

static int cmd_exec(int argc, char **argv) {
	if (argc < 5) {
		fprintf(stderr, "usage: holywisp env exec <id> [--timeout MS] [--] <cmd...>\n");
		return 1;
	}
	const char *id = argv[3];
	int timeout_ms = 0;
	int cmd_start = 4;

	while (cmd_start < argc) {
		if (strcmp(argv[cmd_start], "--") == 0) {
			cmd_start++;
			break;
		}
		if (strcmp(argv[cmd_start], "--timeout") == 0 && cmd_start + 1 < argc) {
			timeout_ms = atoi(argv[cmd_start + 1]);
			cmd_start += 2;
			continue;
		}
		break;
	}
	if (cmd_start >= argc) {
		fprintf(stderr, "holywisp env exec: missing command\n");
		return 1;
	}

	char cmd[4096];
	if (join_args_quoted(argc, argv, cmd_start, cmd, sizeof(cmd)) != 0) {
		fprintf(stderr, "holywisp env exec: command too long\n");
		return 1;
	}

	hw_env_record rec;
	char err[256];
	if (hw_env_registry_load(id, &rec, err, sizeof(err)) != 0) {
		fprintf(stderr, "holywisp env exec: %s\n", err);
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	hw_env_exec_result res;
	int rc = hw_env_sandbox_exec(&rec, cmd, timeout_ms, &out, &res, err, sizeof(err));
	if (hw_buf_avail(&out) > 0) {
		fwrite(hw_buf_head(&out), 1, hw_buf_avail(&out), stdout);
	}
	hw_buf_free(&out);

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
		printf("target: %s (deferred=%d)\n", dec.target_host, dec.deferred);
		printf("bench:  state=%s load1=%.2f mem_avail=%.1fGiB disk_free=%.1fGiB\n",
		       hw_ci_bench_state_name(dec.bench_state), dec.bench_load1, dec.bench_mem_avail_gib,
		       dec.bench_disk_free_gib);
		printf("reason: %s\n", dec.reason);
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

	printf("%-18s %-14s %-34s %-9s %s\n", "SLUG", "TOOLCHAIN", "PATH", "VIBE_SESS", "AGY_HOST");
	for (size_t i = 0; i < count; i++) {
		char path[HW_ENV_PATH_MAX];
		if (hw_env_profile_resolve_path(&profs[i], path, sizeof(path)) != 0) snprintf(path, sizeof(path), "-");
		printf("%-18s %-14s %-34s %-9d %d\n", profs[i].slug, profs[i].toolchain, path, profs[i].uses_vibe_sess,
		       profs[i].uses_agy_host);
	}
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

	fprintf(stderr, "holywisp env: unknown subcommand '%s'\n", sub);
	print_usage();
	return 1;
}
