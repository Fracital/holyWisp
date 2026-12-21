/*
 * apps/roblox_tix.h - First-party Roblox Tix wallet app module (`use roblox_tix;`).
 *
 * Manages per-account Tix wallets, UTC daily claims, append-only Tix ledger entries, and
 * atomic Tix-to-Robux exchanges against `roblox_market_balances` and `roblox_market_ledger`.
 *
 * Threading: `hw_roblox_tix_set_session_lookup()` must be called during server startup
 * before worker threads dispatch HTTP requests. All HTTP handlers are thread-safe and share
 * the host Postgres pool (`host->pg`).
 */
#ifndef HOLYWISP_ROBLOX_TIX_H
#define HOLYWISP_ROBLOX_TIX_H

#include "holywisp/app.h"
#include "holywisp/roblox_session.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Unit scale: 1 internal Tix unit equals 1 whole Tix (matches `roblox_market_balances.balance_units`
// which is 1 unit = 1 whole Robux).
#define HW_ROBLOX_TIX_UNITS_PER_TIX    1
#define HW_ROBLOX_TIX_DAILY_GRANT_TIX  250
#define HW_ROBLOX_TIX_PER_ROBUX        10
#define HW_ROBLOX_TIX_MIN_EXCHANGE_TIX 100

#define HW_ROBLOX_TIX_DEFAULT_LIMIT   30
#define HW_ROBLOX_TIX_MAX_LIMIT       100
#define HW_ROBLOX_TIX_MAX_BODY        (16u * 1024u)
#define HW_ROBLOX_TIX_MAX_IDEMPOTENCY 128

// Result of validating and computing a Tix-to-Robux exchange.
typedef struct hw_roblox_tix_exchange_calc {
	int64_t requested_tix; // Caller-requested Tix units.
	int64_t debited_tix;   // Exact Tix units debited (robux_units * tix_per_robux).
	int64_t remainder_tix; // Remainder Tix units left untouched in the user's wallet.
	int64_t robux_units;   // Whole Robux units credited to `roblox_market_balances`.
} hw_roblox_tix_exchange_calc;

// Validate `tix_units` against `min_exchange_tix` and compute whole Robux at `tix_per_robux`.
// Returns 0 on success and populates `*out`, or -1 on invalid input with `err` populated.
int hw_roblox_tix_calc_exchange(int64_t tix_units, int64_t tix_per_robux, int64_t min_exchange_tix,
                                hw_roblox_tix_exchange_calc *out, char *err, size_t err_cap);

// Format the next UTC midnight (00:00:00Z after `now_sec`) as ISO-8601 into `out`.
// Returns 0 on success, -1 on invalid arguments or buffer too small.
int hw_roblox_tix_next_claim_utc(int64_t now_sec, char *out, size_t out_cap);

// Register a custom session lookup callback (optional; defaults to `hw_roblox_market_default_session_lookup`).
void hw_roblox_tix_set_session_lookup(hw_roblox_session_lookup_fn fn);

// Module entry point for `include/holywisp/app.h` and `src/server/nginx_conf.c`.
const hw_app_module *hw_app_roblox_tix_v1(void);

#ifdef __cplusplus
}
#endif

#endif
