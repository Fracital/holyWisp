/*
 * apps/captcha_app.h - Live HTTP Captcha & Fingerprinting service (`captcha_app`) for holyWisp.
 *
 * Wires procedural tile generation (`captcha_gen.h`), challenge issuance & verification
 * (`captcha_challenge.h`), the single-threaded <=128 MiB background conveyor belt
 * (`captcha_conveyor.h`), and server-side HTTP/TLS bot fingerprinting (`fingerprint.h`)
 * into a first-party holyWisp app module (`use captcha_app;` or `captcha_app on;`).
 *
 * Endpoints:
 *   POST /captcha/challenge          - issue challenge from conveyor + server-side fp score
 *   GET  /captcha/image/<id>?exp=&sig= - single-use signed PNG image endpoint
 *   POST /captcha/verify             - verify answer + PoW + server-side bot score -> clearance token
 *   GET  /captcha/stats              - conveyor stats, RAM/thread caps, and counters
 *   POST /captcha/conveyor/mode      - toggle conveyor idle/active pacing mode
 *
 * Loopback-only MCP control endpoints (`/_captcha/...`):
 *   GET  /_captcha/status
 *   GET  /_captcha/audit
 *   POST /_captcha/challenge
 *   POST /_captcha/verify
 *   POST /_captcha/tiles/generate
 *   POST /_captcha/sheet
 */
#ifndef HOLYWISP_APPS_CAPTCHA_APP_H
#define HOLYWISP_APPS_CAPTCHA_APP_H

#include "holywisp/app.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HW_CAPTCHA_APP_DEFAULT_CLEARANCE_TTL_S 3600
#define HW_CAPTCHA_APP_PENDING_CAP             2048u

// Built-in holyWisp app module entry point.
const hw_app_module *hw_app_captcha_v1(void);

// Verify a clearance token returned by POST /captcha/verify against the caller's server-computed
// fingerprint hash (`fp_hash`, 64 lowercase hex chars) and current Unix epoch seconds `now_sec`.
// Returns 0 when valid and bound to `fp_hash`, -1 otherwise.
int hw_captcha_app_verify_clearance(const void *state, const char *token, const char *fp_hash, int64_t now_sec);

#ifdef __cplusplus
}
#endif

#endif
