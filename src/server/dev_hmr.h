/*
 * server/dev_hmr.h - Pure-C11 multi-project dev live-reload & HMR helper injector.
 *
 * Active ONLY in explicit dev mode (--dev / dev_mode on). Production responses never inject
 * helpers or disclose holyWisp. All client helper JS lives as compact C string constants.
 */
#ifndef HOLYWISP_SERVER_DEV_HMR_H
#define HOLYWISP_SERVER_DEV_HMR_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define HW_DEV_HMR_MAX_SITES 64

typedef struct hw_dev_site_rev {
	char site[64];
	uint64_t gen;
	char kind[16]; // "css", "full", "sw"
} hw_dev_site_rev;

typedef struct hw_dev_hmr {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	hw_dev_site_rev sites[HW_DEV_HMR_MAX_SITES];
	int count;
	_Atomic int stopping;
} hw_dev_hmr;

hw_dev_hmr *hw_dev_hmr_new(void);
void hw_dev_hmr_free(hw_dev_hmr *h);

// Bump a site's live-reload generation after a rebuild and wake any waiting SSE/poll listeners.
uint64_t hw_dev_hmr_bump(hw_dev_hmr *h, const char *site_name, const char *kind);

// Read a site's current generation (0 if never bumped).
uint64_t hw_dev_hmr_gen(hw_dev_hmr *h, const char *site_name, char kind_out[16]);

// Return the compact C-embedded browser HMR helper script (served at /__holywisp_hmr.js in dev mode).
const char *hw_dev_hmr_client_js(size_t *len_out);

// Inject `<script src="/__holywisp_hmr.js" data-site="<site>"></script>` before `</body>` (dev mode
// only). Returns 0 on success with `*out_len` set, or -1 if `out_cap` is too small.
int hw_dev_hmr_inject_html(const uint8_t *html, size_t html_len, const char *site_name, uint8_t *out, size_t out_cap,
                           size_t *out_len);

#endif
