/*
 * src/env/env_profile.c - Pinned-tab project profiles for holyWisp development environments.
 */
#include "holywisp/env.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

static const hw_env_profile g_profiles[] = {
    {
        .slug = "infra",
        .alias = NULL,
        .rel_src_dir = "infra",
        .toolchain = "ansible",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "ansible-playbook --syntax-check",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "wisp.baby",
        .alias = "wispbaby",
        .rel_src_dir = "wisp.baby",
        .toolchain = "c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "vibeos",
        .alias = "vibeOS",
        .rel_src_dir = "vibeos",
        .toolchain = "rust,node",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "vibe-sess",
        .uses_vibe_sess = 1,
        .uses_agy_host = 1,
    },
    {
        .slug = "fracital",
        .alias = "Fracital",
        .rel_src_dir = "Fracital",
        .toolchain = "node,c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "powerMouse",
        .alias = "powermouse",
        .rel_src_dir = "powerMouse",
        .toolchain = "c11,node",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "holyWisp",
        .alias = "holywisp",
        .rel_src_dir = "holyWisp",
        .toolchain = "c11,zig",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 1,
    },
    {
        .slug = "kewl",
        .alias = NULL,
        .rel_src_dir = "kewl",
        .toolchain = "node,c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "KrunkNative",
        .alias = "krunknative",
        .rel_src_dir = "KrunkNative",
        .toolchain = "c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "make run",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "KrunkRust",
        .alias = "krunkrust",
        .rel_src_dir = "KrunkRust",
        .toolchain = "rust",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "cargo run",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "poppytroppy",
        .alias = NULL,
        .rel_src_dir = "poppytroppy",
        .toolchain = "node,rust",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "FlyingGorilla",
        .alias = "flyinggorilla",
        .rel_src_dir = "FlyingGorilla",
        .toolchain = "c11,node",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "abstractv2",
        .alias = NULL,
        .rel_src_dir = "abstractv2",
        .toolchain = "node",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "holywisp dev",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "estrogen",
        .alias = NULL,
        .rel_src_dir = "estrogen",
        .toolchain = "rust,zig,c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "cargo test",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "holt",
        .alias = NULL,
        .rel_src_dir = "holt",
        .toolchain = "go,c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "go run .",
        .uses_vibe_sess = 0,
        .uses_agy_host = 0,
    },
    {
        .slug = "agentic-patches",
        .alias = "agentic",
        .rel_src_dir = "agentic-patches",
        .toolchain = "node,c11",
        .default_os = "linux",
        .default_arch = "x86_64",
        .dev_cmd = "node tools/ci-firehose.mjs status",
        .uses_vibe_sess = 0,
        .uses_agy_host = 1,
    },
};

static int ascii_eq_ci(const char *a, const char *b) {
	if (!a || !b) return 0;
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

const hw_env_profile *hw_env_profile_all(size_t *count_out) {
	if (count_out) *count_out = sizeof(g_profiles) / sizeof(g_profiles[0]);
	return g_profiles;
}

const hw_env_profile *hw_env_profile_find(const char *slug) {
	if (!slug || !slug[0]) return NULL;
	size_t count = sizeof(g_profiles) / sizeof(g_profiles[0]);
	for (size_t i = 0; i < count; i++) {
		if (ascii_eq_ci(g_profiles[i].slug, slug)) return &g_profiles[i];
		if (g_profiles[i].alias && ascii_eq_ci(g_profiles[i].alias, slug)) return &g_profiles[i];
	}
	return NULL;
}

int hw_env_profile_resolve_path(const hw_env_profile *prof, char *out, size_t cap) {
	if (!prof || !prof->rel_src_dir || !prof->rel_src_dir[0] || !out || cap == 0) return -1;
	const char *home = getenv("HOME");
	if (!home || !home[0]) home = "/home/dev";
	int n = snprintf(out, cap, "%s/src/%s", home, prof->rel_src_dir);
	if (n < 0 || (size_t)n >= cap) {
		out[cap - 1] = '\0';
		return -1;
	}
	return 0;
}
