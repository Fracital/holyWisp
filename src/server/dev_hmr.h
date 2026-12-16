/*
 * server/dev_hmr.h - Pure-C11 multi-project full-site live-reload & HMR helper injector.
 *
 * Active in explicit dev mode (--dev / dev_mode on) or on sites with `hmr = on`.
 * Production responses never inject helpers or disclose holyWisp. All client helper JS lives
 * as compact C string constants.
 */
#ifndef HOLYWISP_SERVER_DEV_HMR_H
#define HOLYWISP_SERVER_DEV_HMR_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define HW_DEV_HMR_MAX_SITES     64
#define HW_DEV_HMR_MAX_LISTENERS 32

typedef void (*hw_hmr_listener_cb)(const char *site_name, const char *kind, const char *target_path,
                                   const char *build_id, uint64_t gen, void *ud);

typedef struct hw_dev_hmr_listener {
	hw_hmr_listener_cb cb;
	void *ud;
} hw_dev_hmr_listener;

typedef struct hw_dev_site_rev {
	char site[64];
	uint64_t gen;
	char kind[16];         // "css", "full", "sw", "module", "nextjs", "ci"
	char target_path[256]; // updated asset/module/route path (when applicable)
	char build_id[64];     // updated Next.js BUILD_ID or commit SHA (when applicable)
	uint64_t updated_ms;
} hw_dev_site_rev;

typedef struct hw_dev_hmr {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	hw_dev_site_rev sites[HW_DEV_HMR_MAX_SITES];
	int count;
	hw_dev_hmr_listener listeners[HW_DEV_HMR_MAX_LISTENERS];
	int listener_count;
	_Atomic int stopping;
} hw_dev_hmr;

hw_dev_hmr *hw_dev_hmr_new(void);
void hw_dev_hmr_free(hw_dev_hmr *h);

// Bump a site's live-reload generation after a rebuild and wake any waiting SSE/poll listeners.
uint64_t hw_dev_hmr_bump(hw_dev_hmr *h, const char *site_name, const char *kind);

// Broadcast a full-site reload (e.g. after Next.js atomic reload or CI git_sync hot-update).
uint64_t hw_hmr_broadcast_reload(hw_dev_hmr *h, const char *site_name, const char *kind, const char *build_id);

// Broadcast a targeted module/asset/route invalidation event.
uint64_t hw_hmr_invalidate_module(hw_dev_hmr *h, const char *site_name, const char *module_path);

// Register or remove an in-process HMR listener callback (invoked outside the HMR mutex).
int hw_dev_hmr_subscribe(hw_dev_hmr *h, hw_hmr_listener_cb cb, void *ud);
void hw_dev_hmr_unsubscribe(hw_dev_hmr *h, hw_hmr_listener_cb cb, void *ud);

// Read a site's current generation (0 if never bumped).
uint64_t hw_dev_hmr_gen(hw_dev_hmr *h, const char *site_name, char kind_out[16]);

// Format the latest SSE event payload (`data: {...}\n\n`) for `site_name`. Returns bytes written.
size_t hw_dev_hmr_format_event(hw_dev_hmr *h, const char *site_name, char *buf, size_t cap);

// Return the compact C-embedded browser HMR helper script (served at /__holywisp_hmr.js).
const char *hw_dev_hmr_client_js(size_t *len_out);

// Inject `<script src="/__holywisp_hmr.js" data-site="<site>"></script>` before `</body>`.
// Returns 0 on success with `*out_len` set, or -1 if `out_cap` is too small.
int hw_dev_hmr_inject_html(const uint8_t *html, size_t html_len, const char *site_name, uint8_t *out, size_t out_cap,
                           size_t *out_len);

#endif
