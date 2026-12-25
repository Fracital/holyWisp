/*
 * src/mcp/hw_cli_tui.h - Pure C11 CLI dispatch for help, auth, deploy-static,
 * and completion install, with full TUI/NO_COLOR/FORCE_COLOR parity.
 */
#ifndef HOLYWISP_HW_CLI_TUI_H
#define HOLYWISP_HW_CLI_TUI_H

#include <stdio.h>

/*
 * Intercept non-backup CLI subcommands not handled by hw_edge_cli_dispatch:
 *   help / --help / -h
 *   auth [--reset] [--host H] [-i|--identity KEY] [--json] [--color|--no-color]
 *   deploy-static <site> <dir> [--host H] [-i|--identity KEY] [--json] [--color|--no-color]
 *   completion install [--dir DIR] [--home DIR] [--json]
 *
 * Returns -1 when argv[1] is not owned by this module, else the exit code.
 */
int hw_cli_tui_dispatch(int argc, char **argv);

/* Individual testable entrypoints (out == NULL defaults to stdout). */
int hw_cli_cmd_help(int argc, char **argv, FILE *out);
int hw_cli_cmd_auth(int argc, char **argv, FILE *out);
int hw_cli_cmd_deploy_static(int argc, char **argv, FILE *out);
int hw_cli_cmd_completion_install(int argc, char **argv, FILE *out);

/* Helpers exported for unit tests. */
int hw_cli_is_safe_site_name(const char *s);
int hw_cli_auth_cache_path(char *out, size_t cap);
int hw_cli_default_completion_dir(const char *home_override, char *out, size_t cap);

#endif /* HOLYWISP_HW_CLI_TUI_H */
