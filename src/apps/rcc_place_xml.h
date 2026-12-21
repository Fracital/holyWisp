/*
 * apps/rcc_place_xml.h - Pure-C11 streaming XML loader for Roblox place/model files
 * (.rbxlx, .rbxmx, and legacy 2004-2013 XML-format .rbxl/.rbxm).
 *
 * Populates `hw_rcc_place` identically to the binary loader in rcc_rooms.c so all
 * downstream consumers (join-batch replicator, legacy_client script extractor, lobby
 * orchestrator, HTTP upload validator) work transparently across binary and XML files.
 */
#ifndef HOLYWISP_RCC_PLACE_XML_H
#define HOLYWISP_RCC_PLACE_XML_H

#include "rcc_rooms.h"

#include <stddef.h>
#include <stdint.h>

// Returns 1 if buf[0..len) begins with a Roblox XML document (`<roblox` after optional
// UTF-8 BOM, whitespace, XML declarations `<?...?>`, or XML comments `<!--...-->`) and
// is NOT a binary `.rbxl`/`.rbxm` (`<roblox!`).
int hw_rcc_place_is_xml(const uint8_t *buf, size_t len);

// Parse a Roblox XML place/model from an in-memory buffer into `out`.
// Returns 0 on success, -1 on error (writing a human-readable message to `err`).
int hw_rcc_place_load_xml_mem(const uint8_t *data, size_t len, hw_rcc_place *out, char *err, size_t err_cap);

// Stream-parse a Roblox XML place/model directly from `path` into `out` using a fixed
// 64 KiB I/O buffer. Returns 0 on success, -1 on error.
int hw_rcc_place_load_xml_file(const char *path, hw_rcc_place *out, char *err, size_t err_cap);

#endif
