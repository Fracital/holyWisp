/*
 * src/apps/roblox_toolbox.h - Pure C11 Roblox Toolbox API and searchable ClientToolbox UI.
 *
 * Serves:
 *   GET /toolbox-service/v1/marketplace/:assetTypeId
 *   GET /toolbox-service/v1/items/details
 *   GET /toolbox-service/v1/items/:id
 *   GET /toolbox-service/v1/search/items/details
 *   GET /ide/ClientToolbox.aspx
 */
#ifndef HOLYWISP_ROBLOX_TOOLBOX_H
#define HOLYWISP_ROBLOX_TOOLBOX_H

#include "holywisp/app.h"

#ifdef __cplusplus
extern "C" {
#endif

const hw_app_module *hw_app_roblox_toolbox_v1(void);

#ifdef __cplusplus
}
#endif

#endif
