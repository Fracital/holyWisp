/*
 * src/apps/roblox_catalog_seed.h - Pure C11 seeder for harvested Roblox catalog,
 * toolbox, marketplace, game-pass, developer-product, and badge JSON files.
 */
#ifndef HOLYWISP_ROBLOX_CATALOG_SEED_H
#define HOLYWISP_ROBLOX_CATALOG_SEED_H

/*
 * CLI dispatcher for `holywisp roblox-seed ...`.
 * Returns -1 when argv[1] is not "roblox-seed", or a process exit code (>= 0) when handled.
 */
int hw_rbx_seed_dispatch(int argc, char **argv);

#endif
