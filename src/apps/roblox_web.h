/*
 * apps/roblox_web.h - Private-URL Roblox web frontend and bounded STomp rewrite proxy
 * (`use roblox_web [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Deployment target:
 *   Private vhost `roblox.int.eli.gift` (no public DNS, no public ACME, protected by CIDR ACL).
 *   Register `use roblox_web;` LAST in the vhost so dedicated API modules (`estrogen_gate`,
 *   `roblox_accounts`, `roblox_catalog`, `roblox_market`, `rcc_rooms`, `stomp`) dispatch first.
 *
 * Mount paths (served dynamically based on `private_url`, default `/rbx`):
 *   - GET  /, /index.html, /games/start, <private_url>, <private_url>/,
 *          /home, /charts, /discover, /login, /signup, /games/<id>, /catalog, /catalog/<id>,
 *          /inventory, /trades, /transactions, /users/<id>/profile, /users/friends,
 *          /my/account, /my/avatar, /my/messages, /communities, /groups, /create
 *          Renders the Roblox web shell HTML with COOP/COEP headers.
 *   - GET  /roblox-web/<asset>, <private_url>/assets/<asset>
 *          Serves static shell assets from `static_dir` with canonical path containment.
 *   - GET  /roblox-web/config, <private_url>/config
 *          Returns single-origin runtime configuration JSON (zero secrets).
 *   - GET  /roblox-web/health, <private_url>/health
 *          Returns module health, request/error/telemetry counters, STomp edge state, proxy status.
 *   - /stomp/up/<rule>/<path>, <private_url>/<rule>/<path>, and /stomp/<rule>/<path>
 *          Proxies allowlisted backend requests to fixed upstream hosts via the rewrite table,
 *          or locally blackholes telemetry rules (`ecsv2`, `ephemeralcounters`, `tracing`) with 200 {}.
 *
 * Explicit bounded rewrite table (37 rules, no open proxy, no user-supplied target host):
 *   rule                     | category  | methods                  | default upstream host
 *   -------------------------+-----------+--------------------------+-------------------------------------
 *   auth                     | auth      | GET,POST,HEAD            | auth.roblox.com
 *   users                    | auth      | GET,POST,HEAD            | users.roblox.com
 *   accountsettings          | auth      | GET,POST,PATCH,HEAD      | accountsettings.roblox.com
 *   api                      | api       | GET,POST,PATCH,PUT,DEL,H | apis.roblox.com
 *   legacyapi                | api       | GET,HEAD                 | api.roblox.com
 *   games                    | api       | GET,POST,PATCH,HEAD      | games.roblox.com
 *   clientsettings           | api       | GET,HEAD                 | clientsettings.roblox.com
 *   clientsettingscdn        | cdn       | GET,HEAD (local CDN)     | clientsettingscdn.roblox.com
 *   locale                   | api       | GET,HEAD                 | locale.roblox.com
 *   gameinternationalization | api       | GET,HEAD                 | gameinternationalization.roblox.com
 *   cdn                      | cdn       | GET,HEAD (local CDN)     | setup.rbxcdn.com
 *   rbxcdn                   | cdn       | GET,HEAD (local CDN)     | cdn.rbxcdn.com
 *   fts                      | cdn       | GET,HEAD (local CDN)     | fts.rbxcdn.com
 *   assetdelivery            | cdn       | GET,POST,HEAD            | assetdelivery.roblox.com
 *   contentdelivery          | cdn       | GET,HEAD                 | contentdelivery.roblox.com
 *   thumb                    | thumb     | GET,HEAD                 | thumbnails.rbxcdn.com
 *   thumbnails               | thumb     | GET,POST,HEAD            | thumbnails.roblox.com
 *   tr                       | thumb     | GET,HEAD                 | tr.rbxcdn.com
 *   join                     | join      | POST,GET                 | gamejoin.roblox.com
 *   avatar                   | api       | GET,POST,PATCH,PUT,DEL,H | avatar.roblox.com
 *   catalog                  | api       | GET,POST,HEAD            | catalog.roblox.com
 *   develop                  | api       | GET,POST,PATCH,PUT,DEL,H | develop.roblox.com
 *   economy                  | api       | GET,POST,HEAD            | economy.roblox.com
 *   friends                  | api       | GET,POST,DELETE,HEAD     | friends.roblox.com
 *   groups                   | api       | GET,POST,PATCH,DELETE,H  | groups.roblox.com
 *   voice                    | api       | GET,POST,HEAD            | voice.roblox.com
 *   inventory                | api       | GET,HEAD                 | inventory.roblox.com
 *   trades                   | api       | GET,POST,HEAD            | trades.roblox.com
 *   presence                 | api       | GET,POST,HEAD            | presence.roblox.com
 *   chat                     | api       | GET,POST,HEAD            | chat.roblox.com
 *   privatemessages          | api       | GET,POST,PATCH,HEAD      | privatemessages.roblox.com
 *   notifications            | api       | GET,POST,HEAD            | notifications.roblox.com
 *   badges                   | api       | GET,HEAD                 | badges.roblox.com
 *   publish                  | api       | GET,POST,HEAD            | publish.roblox.com
 *   ecsv2                    | telemetry | GET,POST,HEAD (blackhole)| ecsv2.roblox.com
 *   ephemeralcounters        | telemetry | GET,POST,HEAD (blackhole)| ephemeralcounters.api.roblox.com
 *   tracing                  | telemetry | GET,POST,HEAD (blackhole)| tracing.roblox.com
 *
 * Cookie and credential rules:
 *   1. Client `Cookie`, `Authorization`, and `Proxy-Authorization` headers are NEVER forwarded
 *      to upstream hosts. Session cookies (`hw_roblox_sid`, `__estrogen_fw`, `.ROBLOSECURITY`)
 *      remain strictly same-origin to the frontend host and are never echoed into URLs or logs.
 *   2. Upstream `Set-Cookie` headers are rewritten to strip `Domain=...` and enforce
 *      `Path=/; HttpOnly; SameSite=Lax; Secure`.
 *   3. Upstream redirects (`Location`) are never followed automatically and are stripped.
 */
#ifndef HOLYWISP_APPS_ROBLOX_WEB_H
#define HOLYWISP_APPS_ROBLOX_WEB_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_ROBLOX_WEB_METHOD_GET    (1U << 0)
#define HW_ROBLOX_WEB_METHOD_HEAD   (1U << 1)
#define HW_ROBLOX_WEB_METHOD_POST   (1U << 2)
#define HW_ROBLOX_WEB_METHOD_PATCH  (1U << 3)
#define HW_ROBLOX_WEB_METHOD_PUT    (1U << 4)
#define HW_ROBLOX_WEB_METHOD_DELETE (1U << 5)

#define HW_ROBLOX_WEB_MAX_RULES     40U
#define HW_ROBLOX_WEB_MAX_REQ_BODY  (2U * 1024U * 1024U)
#define HW_ROBLOX_WEB_MAX_RESP_BODY (16U * 1024U * 1024U)

typedef struct hw_roblox_web_rule {
	const char *name;         // Path segment after prefix (e.g. "api", "cdn", "thumb", "join")
	const char *category;     // "auth", "api", "cdn", "thumb", "join", "telemetry"
	const char *stomp_target; // e.g. "stomp auth", "stomp api", "stomp cdn", "stomp thumb", "stomp join"
	const char *owner;        // Owning module ("roblox-web", "roblox-accounts", "rcc-rooms")
	const char *default_host; // Fixed default upstream host (never taken from client request)
	const char *config_key;   // Config key overriding default_host (e.g. "upstream_api")
	uint32_t allowed_methods; // Bitmask of HW_ROBLOX_WEB_METHOD_*
	int local_cdn_fallback;   // Nonzero if `cdn_dir` may satisfy GET/HEAD before upstream fetch
	int telemetry_blackhole;  // Nonzero if handled locally with 200 {} without dialing upstream
} hw_roblox_web_rule;

// Return the static bounded rewrite rule table and its entry count.
const hw_roblox_web_rule *hw_roblox_web_rules(size_t *count_out);

// Look up a rewrite rule by its path segment name (case-sensitive, exact match). Returns NULL if unlisted.
const hw_roblox_web_rule *hw_roblox_web_find_rule(const char *name, size_t name_len);

// Built-in holyWisp app module entry point.
const hw_app_module *hw_app_roblox_web_v1(void);

#ifdef __cplusplus
}
#endif

#endif
