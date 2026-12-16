/*
 * holywisp/hosts.h - Unified thread-safe hosts table shared by holyWisp, STomp, and vibeOS.
 *
 * Precedence: vibeos > holywisp (dynamic) > os (/etc/hosts or Windows hosts).
 * Only enabled in opt-in local-runtime mode (strictly off on public edge relays).
 */
#ifndef HOLYWISP_HOSTS_H
#define HOLYWISP_HOSTS_H

#include <stddef.h>
#include <stdint.h>

typedef enum hw_host_source {
	HW_HOST_SRC_OS = 0,       // "os" (/etc/hosts or Windows hosts)
	HW_HOST_SRC_HOLYWISP = 1, // "holywisp" (dynamic/overlay)
	HW_HOST_SRC_VIBEOS = 2,   // "vibeos" (highest precedence)
} hw_host_source;

typedef struct hw_hosts hw_hosts;

hw_hosts *hw_hosts_new(void);
void hw_hosts_free(hw_hosts *h);

// Load OS hosts file (path NULL -> hw_sys_hosts_path()). Replaces previous HW_HOST_SRC_OS entries.
// Returns number of entries loaded, or -1 on error (missing file returns 0).
int hw_hosts_load_file(hw_hosts *h, const char *path);

// Upsert a mapping. Validates hostname and IP literal (IPv4 or IPv6 via inet_pton).
// Returns 0 on success, -1 on invalid input or capacity limit.
int hw_hosts_upsert(hw_hosts *h, const char *host, const char *ip, hw_host_source source);

// Remove all non-OS (or matching source) dynamic entries for `host`. Returns 1 if removed, 0 if not found.
int hw_hosts_remove(hw_hosts *h, const char *host);

// Resolve `host` using precedence vibeos > holywisp > os.
// Returns 1 if found (writing NUL-terminated IP to ip_out), 0 if not found.
int hw_hosts_lookup(const hw_hosts *h, const char *host, char ip_out[64]);

// Monotonic version counter incremented on every mutation.
uint64_t hw_hosts_version(const hw_hosts *h);

// Serialize to JSON: {"entries":[{"host":"...","ip":"...","source":"vibeos|holywisp|os"}],"version":N}
// Returns malloc'd NUL-terminated string (length in *len_out), or NULL on OOM.
char *hw_hosts_to_json(const hw_hosts *h, size_t *len_out);

// Parse source string ("vibeos", "holywisp"/"dynamic", "os"/"system"). Returns -1 if unknown.
int hw_hosts_parse_source(const char *s, hw_host_source *out);

#endif
