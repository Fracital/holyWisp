#ifndef HOLYWISP_NPM_WORKSPACE_H
#define HOLYWISP_NPM_WORKSPACE_H

#include <stddef.h>
#include <stdio.h>

typedef struct hw_ws_dep {
	char *name;
	char *spec;
} hw_ws_dep;

typedef struct hw_ws_pkg {
	char *name;
	char *version;
	char *dir;     /* absolute or normalized path to package dir */
	char *rel_dir; /* path relative to workspace root */
	hw_ws_dep *ws_deps;
	size_t ws_dep_count;
	size_t ws_dep_cap;
} hw_ws_pkg;

typedef struct hw_ws_graph {
	char *root_dir;
	char **patterns;
	size_t pattern_count;
	size_t pattern_cap;
	hw_ws_pkg *pkgs;
	size_t pkg_count;
	size_t pkg_cap;
} hw_ws_graph;

/* Discover workspace packages from root_dir/package.json ("workspaces") and/or
 * root_dir/pnpm-workspace.yaml ("packages:"). Returns 0 on success, -1 on error. */
int hw_ws_discover(const char *root_dir, hw_ws_graph *out);

/* Free all memory owned by graph g. */
void hw_ws_free(hw_ws_graph *g);

/* Return 1 if pkg matches filter (exact name, short unscoped name, rel_dir, or glob '*'). */
int hw_ws_filter_match(const hw_ws_pkg *pkg, const char *filter);

/* Link all workspace packages into <root>/node_modules/<name> and link every
 * workspace:* dependency into <pkg>/node_modules/<dep>. Writes link count to *out_linked.
 * Returns 0 on success, -1 on fatal error. */
int hw_ws_link(const hw_ws_graph *g, int *out_linked);

/* Check whether a package directory defines script_name in package.json "scripts". */
int hw_ws_pkg_has_script(const hw_ws_pkg *pkg, const char *script_name);

/* Print workspace list as table or JSON. */
void hw_ws_print_table(const hw_ws_graph *g, FILE *out);
void hw_ws_print_json(const hw_ws_graph *g, FILE *out);

#endif
