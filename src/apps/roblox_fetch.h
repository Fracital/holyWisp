/*
 * src/apps/roblox_fetch.h - Pure C11 resumable, rate-limited harvester for public,
 * unauthenticated Roblox catalog, toolbox, and developer-item API endpoints.
 */
#ifndef HOLYWISP_ROBLOX_FETCH_H
#define HOLYWISP_ROBLOX_FETCH_H

/*
 * CLI dispatcher for `holywisp roblox-fetch ...`.
 * Returns -1 when argv[1] is not "roblox-fetch", or a process exit code (>= 0) when handled.
 */
int hw_rbx_fetch_dispatch(int argc, char **argv);

#endif
