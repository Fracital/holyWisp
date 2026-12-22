/*
 * tests/test_hw_ops_worktree.c - Unit tests for pure C11 hw_worktree_* MCP tools.
 * Uses a temporary git repository under /tmp and never touches /home/dev/src/holyWisp.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_worktree.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_reg_count = 0;

static int count_schema_cb(const char *schema_json, void *ud) {
	(void)ud;
	if (!schema_json || !strstr(schema_json, "\"name\":\"hw_worktree_")) return -1;
	g_reg_count++;
	return 0;
}

static void test_worktree_register(void) {
	g_reg_count = 0;
	CHECK_EQ(hw_ops_worktree_register(count_schema_cb, NULL), 0);
	CHECK_EQ(g_reg_count, 4);
	size_t n = 0;
	const char *const *schemas = hw_ops_worktree_schemas(&n);
	CHECK(schemas != NULL, "schemas non-null");
	CHECK_EQ((int)n, 4);
}

static void test_worktree_lifecycle_and_guards(void) {
	char tmp_root[128], repo[160], bare[160], wt[256], cmd[4096], args[1024];
	snprintf(tmp_root, sizeof(tmp_root), "/tmp/hw_ops_wt_test_%ld", (long)getpid());
	snprintf(repo, sizeof(repo), "%s/repo", tmp_root);
	snprintf(bare, sizeof(bare), "%s/origin.git", tmp_root);
	snprintf(wt, sizeof(wt), "%s/repo/.worktrees/feat-a", tmp_root);

	snprintf(cmd, sizeof(cmd),
	         "rm -rf %s && mkdir -p %s && git init -b main %s >/dev/null && "
	         "git -C %s config user.email test@example.com && "
	         "git -C %s config user.name Test && "
	         "echo hello > %s/README.txt && "
	         "git -C %s add README.txt && "
	         "git -C %s commit -m init >/dev/null && "
	         "git init --bare %s >/dev/null && "
	         "git -C %s remote add origin %s && "
	         "git -C %s push -u origin main >/dev/null 2>&1",
	         tmp_root, repo, repo, repo, repo, repo, repo, repo, bare, repo, bare, repo);
	CHECK_EQ(system(cmd), 0);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;

	// Create worktree.
	snprintf(args, sizeof(args), "{\"repoPath\":\"%s\",\"name\":\"feat-a\"}", repo);
	CHECK_EQ(hw_ops_worktree_create(args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"ok\":true") != NULL, "create returns ok:true");
	CHECK(strstr((const char *)out.data, "\"branch\":\"feat-a\"") != NULL, "create returns branch");

	// Status of clean worktree.
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\"}", wt);
	CHECK_EQ(hw_ops_worktree_status(args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"clean\":true") != NULL, "status reports clean:true");
	CHECK(strstr((const char *)out.data, "\"buildDirsMb\":") != NULL, "status includes buildDirsMb");

	// Status of nonexistent path fails cleanly.
	hw_buf_clear(&out);
	CHECK(hw_ops_worktree_status("{\"path\":\"/tmp/no-such-hw-wt-path\"}", &out, &is_err) != 0, "missing path fails");
	CHECK_EQ(is_err, 1);

	// Sync (fetch mode against local bare origin).
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\",\"mode\":\"fetch\"}", wt);
	CHECK_EQ(hw_ops_worktree_sync(args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"mode\":\"fetch\"") != NULL, "sync returns mode:fetch");

	// Invalid sync mode fails cleanly.
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\",\"mode\":\"bogus\"}", wt);
	CHECK(hw_ops_worktree_sync(args, &out, &is_err) != 0, "invalid sync mode fails");
	CHECK_EQ(is_err, 1);

	// Refuse cleanup of primary checkout.
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\",\"force\":true}", repo);
	CHECK(hw_ops_worktree_cleanup(args, &out, &is_err) != 0, "refuses primary checkout");
	CHECK(strstr((const char *)out.data, "primary repository") != NULL, "primary checkout error message");

	// Clean up dirty worktree: refused without force, succeeds with force.
	snprintf(cmd, sizeof(cmd), "echo dirty > %s/dirty.txt", wt);
	CHECK_EQ(system(cmd), 0);
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\",\"force\":false}", wt);
	CHECK(hw_ops_worktree_cleanup(args, &out, &is_err) != 0, "dirty worktree refused without force");

	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"path\":\"%s\",\"force\":true,\"removeBranch\":true}", wt);
	CHECK_EQ(hw_ops_worktree_cleanup(args, &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)out.data, "\"ok\":true") != NULL, "force cleanup succeeds");
	CHECK(strstr((const char *)out.data, "\"branchDeleted\":true") != NULL, "cleanup deleted branch");
	CHECK(strstr((const char *)out.data, "\"noteForLilXan\":") != NULL, "cleanup includes noteForLilXan");

	// Dispatch test.
	hw_buf_clear(&out);
	CHECK_EQ(hw_ops_worktree_exec("hw_worktree_status", "{\"path\":\"/tmp/no-such\"}", &out, &is_err), 1);
	CHECK_EQ(hw_ops_worktree_exec("hw_unknown", "{}", &out, &is_err), 0);

	// Reject github2 remote.
	snprintf(cmd, sizeof(cmd), "git -C %s remote set-url origin git@github2:e9x/test.git", repo);
	CHECK_EQ(system(cmd), 0);
	hw_buf_clear(&out);
	snprintf(args, sizeof(args), "{\"repoPath\":\"%s\",\"name\":\"bad-wt\"}", repo);
	CHECK(hw_ops_worktree_create(args, &out, &is_err) != 0, "rejects github2 remote");
	CHECK(strstr((const char *)out.data, "github2") != NULL, "github2 error message");

	snprintf(cmd, sizeof(cmd), "rm -rf %s", tmp_root);
	CHECK_EQ(system(cmd), 0);
	hw_buf_free(&out);
}

int main(void) {
	RUN(test_worktree_register);
	RUN(test_worktree_lifecycle_and_guards);
	return 0;
}
