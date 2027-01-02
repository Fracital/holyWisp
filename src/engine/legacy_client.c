/*
 * engine/legacy_client.c - Legacy Roblox client playback, era validation, asset indexing,
 * isolated offline sandbox launcher, build discovery, and Luau script extraction fallback.
 */
#include "legacy_client.h"

#include "holywisp/hw.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#ifdef __linux__
#include <sched.h>

#include <sys/prctl.h>
#endif

#define HW_LEGACY_MAX_ASSET_DEPTH 16
#define HW_LEGACY_MAX_BUILD_DEPTH 8
#define HW_LEGACY_COPY_BUF_BYTES  16384u

static _Atomic uint64_t g_sandbox_seq = 0;

// ---- Small string & error helpers -------------------------------------------------------------

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

static int has_suffix_ci(const char *s, const char *suffix) {
	if (!s || !suffix) return 0;
	size_t slen = strlen(s);
	size_t suflen = strlen(suffix);
	if (slen < suflen) return 0;
	if (suflen == 0) return 1;
	unsigned char a = (unsigned char)s[slen - 1];
	unsigned char b = (unsigned char)suffix[suflen - 1];
	if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
	if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
	if (a != b) return 0;
	return strcasecmp(s + slen - suflen, suffix) == 0;
}

static int contains_ci(const char *haystack, const char *needle) {
	if (!haystack || !needle || !*needle) return 0;
	size_t nlen = strlen(needle);
	unsigned char n0 = (unsigned char)needle[0];
	unsigned char fl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (const char *p = haystack; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if (c == fl && strncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static const char *path_basename(const char *path) {
	if (!path) return "";
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

static int mkdir_p(const char *path, mode_t mode) {
	char tmp[HW_LEGACY_PATH_MAX];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, path, len + 1);
	for (size_t i = 1; i < len; i++) {
		if (tmp[i] == '/') {
			tmp[i] = '\0';
			if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
			tmp[i] = '/';
		}
	}
	if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int write_text_file(const char *path, const char *content) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) return -1;
	size_t len = strlen(content);
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, content + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		off += (size_t)n;
	}
	return close(fd);
}

static int copy_file_mode(const char *src, const char *dst, mode_t mode) {
	int in_fd = open(src, O_RDONLY | O_CLOEXEC);
	if (in_fd < 0) return -1;
	int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (out_fd < 0) {
		close(in_fd);
		return -1;
	}
	uint8_t buf[HW_LEGACY_COPY_BUF_BYTES];
	for (;;) {
		ssize_t r = read(in_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			close(in_fd);
			close(out_fd);
			return -1;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(out_fd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				close(in_fd);
				close(out_fd);
				return -1;
			}
			off += (size_t)w;
		}
	}
	close(in_fd);
	return close(out_fd);
}

static int copy_dir_recursive(const char *src_dir, const char *dst_dir, int depth) {
	if (depth > HW_LEGACY_MAX_ASSET_DEPTH) return 0;
	if (mkdir_p(dst_dir, 0700) != 0) return -1;
	DIR *d = opendir(src_dir);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char src_path[HW_LEGACY_PATH_MAX];
		char dst_path[HW_LEGACY_PATH_MAX];
		int sn = snprintf(src_path, sizeof(src_path), "%s/%s", src_dir, ent->d_name);
		int dn = snprintf(dst_path, sizeof(dst_path), "%s/%s", dst_dir, ent->d_name);
		if (sn < 0 || (size_t)sn >= sizeof(src_path) || dn < 0 || (size_t)dn >= sizeof(dst_path)) continue;

		struct stat st;
		if (lstat(src_path, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (copy_dir_recursive(src_path, dst_path, depth + 1) != 0) {
				rc = -1;
				break;
			}
		} else if (S_ISREG(st.st_mode)) {
			mode_t mode = (st.st_mode & 0111) ? 0700 : 0600;
			if (copy_file_mode(src_path, dst_path, mode) != 0) {
				rc = -1;
				break;
			}
		}
	}
	closedir(d);
	return rc;
}

static int rm_rf_sandbox_inner(const char *path, int depth) {
	if (depth > 32) return -1;
	struct stat st;
	if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);

	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char child[HW_LEGACY_PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		if (n < 0 || (size_t)n >= sizeof(child)) {
			rc = -1;
			continue;
		}
		if (rm_rf_sandbox_inner(child, depth + 1) != 0) rc = -1;
	}
	closedir(d);
	if (rmdir(path) != 0 && errno != ENOENT) rc = -1;
	return rc;
}

static int rm_rf_sandbox(const char *sandbox_path) {
	// Hard safety guard: never delete outside /tmp/holywisp-legacy-*.
	size_t plen = strlen(HW_LEGACY_SANDBOX_PREFIX);
	if (!sandbox_path || strncmp(sandbox_path, HW_LEGACY_SANDBOX_PREFIX, plen) != 0 ||
	    sandbox_path[plen] == '\0' || strchr(sandbox_path + plen, '/') != NULL) {
		errno = EINVAL;
		return -1;
	}
	if (strstr(sandbox_path, "..") != NULL) {
		errno = EINVAL;
		return -1;
	}
	return rm_rf_sandbox_inner(sandbox_path, 0);
}

// ---- Version & Era model ----------------------------------------------------------------------

const char *hw_legacy_era_name(hw_legacy_era era) {
	switch (era) {
	case HW_LEGACY_ERA_2006_2007:
		return "2006-2007";
	case HW_LEGACY_ERA_2008_2009:
		return "2008-2009";
	case HW_LEGACY_ERA_2010_2011:
		return "2010-2011";
	case HW_LEGACY_ERA_2012_2013:
		return "2012-2013";
	case HW_LEGACY_ERA_2014_PLUS:
		return "2014+";
	case HW_LEGACY_ERA_UNKNOWN:
	default:
		return "unknown";
	}
}

hw_legacy_era hw_legacy_era_from_year(uint16_t year) {
	if (year == 0) return HW_LEGACY_ERA_UNKNOWN;
	if (year <= 2007) return HW_LEGACY_ERA_2006_2007;
	if (year <= 2009) return HW_LEGACY_ERA_2008_2009;
	if (year <= 2011) return HW_LEGACY_ERA_2010_2011;
	if (year <= 2013) return HW_LEGACY_ERA_2012_2013;
	return HW_LEGACY_ERA_2014_PLUS;
}

hw_legacy_era hw_legacy_era_from_version(const hw_legacy_version *ver) {
	if (!ver || !ver->valid) return HW_LEGACY_ERA_UNKNOWN;
	if (ver->year != 0) return hw_legacy_era_from_year(ver->year);
	if (!ver->has_tuple) return HW_LEGACY_ERA_UNKNOWN;

	if (ver->major == 0) {
		if (ver->minor <= 3) {
			if (ver->patch < 600) return HW_LEGACY_ERA_2006_2007;
			return HW_LEGACY_ERA_2008_2009;
		}
		if (ver->minor <= 69) return HW_LEGACY_ERA_2010_2011;
		if (ver->minor <= 140) return HW_LEGACY_ERA_2012_2013;
		return HW_LEGACY_ERA_2014_PLUS;
	}
	return HW_LEGACY_ERA_2014_PLUS;
}

static uint16_t infer_year_from_tuple(const hw_legacy_version *ver) {
	if (!ver->has_tuple) return 0;
	if (ver->major == 0) {
		if (ver->minor <= 3) return ver->patch < 600 ? 2007 : 2008;
		if (ver->minor <= 69) return 2010;
		if (ver->minor <= 140) return 2013;
	}
	return 2014;
}

int hw_legacy_version_parse(const char *str, hw_legacy_version *out) {
	if (!str || !out) return -1;
	memset(out, 0, sizeof(*out));

	// Scan for dotted version tuple A.B.C[.D] and standalone 4-digit year 2004..2029.
	size_t len = strlen(str);
	for (size_t i = 0; i < len; i++) {
		if (!isdigit((unsigned char)str[i])) continue;
		if (i > 0 && isdigit((unsigned char)str[i - 1])) continue;

		// Try dotted version tuple first (requires at least 3 dot-separated components).
		if (!out->has_tuple) {
			const char *p = str + i;
			char *end = NULL;
			unsigned long parts[4] = {0, 0, 0, 0};
			int nparts = 0;
			for (int k = 0; k < 4; k++) {
				if (!isdigit((unsigned char)*p)) break;
				unsigned long v = strtoul(p, &end, 10);
				if (end == p || v > 999999UL) break;
				parts[k] = v;
				nparts++;
				p = end;
				if (*p == '.' && k < 3 && isdigit((unsigned char)p[1])) {
					p++;
				} else {
					break;
				}
			}
			if (nparts >= 3 && parts[0] <= 10UL) {
				out->major = (uint32_t)parts[0];
				out->minor = (uint32_t)parts[1];
				out->patch = (uint32_t)parts[2];
				out->build = (uint32_t)(nparts == 4 ? parts[3] : 0);
				out->has_tuple = 1;
				out->valid = 1;
				i = (size_t)(p - str);
				if (i > 0) i--;
				continue;
			}
		}

		// Try standalone 4-digit year (2004..2029), not immediately followed by a digit or dot-digit.
		if (out->year == 0 && i + 4 <= len && isdigit((unsigned char)str[i + 1]) &&
		    isdigit((unsigned char)str[i + 2]) && isdigit((unsigned char)str[i + 3])) {
			int next_is_digit = (i + 4 < len) && isdigit((unsigned char)str[i + 4]);
			if (!next_is_digit) {
				unsigned yr = (unsigned)(str[i] - '0') * 1000u + (unsigned)(str[i + 1] - '0') * 100u +
				              (unsigned)(str[i + 2] - '0') * 10u + (unsigned)(str[i + 3] - '0');
				if (yr >= 2004u && yr <= 2029u) {
					out->year = (uint16_t)yr;
					out->valid = 1;
				}
			}
		}
	}

	if (out->valid && out->year == 0 && out->has_tuple) out->year = infer_year_from_tuple(out);
	return out->valid ? 0 : -1;
}

int hw_legacy_version_cmp(const hw_legacy_version *a, const hw_legacy_version *b) {
	if (!a && !b) return 0;
	if (!a || !a->valid) return (b && b->valid) ? 1 : 0;
	if (!b || !b->valid) return -1;

	if (a->year != b->year) return a->year < b->year ? -1 : 1;
	if (a->has_tuple != b->has_tuple) return a->has_tuple ? -1 : 1;
	if (a->has_tuple && b->has_tuple) {
		if (a->major != b->major) return a->major < b->major ? -1 : 1;
		if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
		if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
		if (a->build != b->build) return a->build < b->build ? -1 : 1;
	}
	return 0;
}

// ---- Place property reading & era validation --------------------------------------------------

static int prop_read_i64(const hw_rcc_prop *prop, int64_t *out) {
	if (!prop || !prop->raw || prop->raw_len == 0) return -1;
	if (prop->type == HW_RCC_PT_INT32 && prop->raw_len >= 4) {
		int32_t v = 0;
		memcpy(&v, prop->raw, 4);
		*out = (int64_t)v;
		return 0;
	}
	if (prop->type == HW_RCC_PT_INT64 && prop->raw_len >= 8) {
		int64_t v = 0;
		memcpy(&v, prop->raw, 8);
		*out = v;
		return 0;
	}
	if ((prop->type == HW_RCC_PT_STRING || prop->type == HW_RCC_PT_CONTENT) && prop->raw_len < 32) {
		char buf[32];
		memcpy(buf, prop->raw, prop->raw_len);
		buf[prop->raw_len] = '\0';
		char *end = NULL;
		long long v = strtoll(buf, &end, 10);
		if (end != buf && *end == '\0') {
			*out = (int64_t)v;
			return 0;
		}
	}
	return -1;
}

static int prop_read_string(const hw_rcc_place *place, const hw_rcc_prop *prop, const char **data_out,
                            size_t *len_out) {
	if (!prop) return -1;
	if (prop->type == HW_RCC_PT_STRING || prop->type == HW_RCC_PT_CONTENT) {
		if (prop->raw_len > 0 && !prop->raw) return -1;
		*data_out = prop->raw ? (const char *)prop->raw : "";
		*len_out = prop->raw_len;
		return 0;
	}
	if (prop->type == HW_RCC_PT_SHAREDSTRING && place && prop->raw && prop->raw_len >= 4) {
		uint32_t idx = 0;
		memcpy(&idx, prop->raw, 4);
		if (idx < place->shared_string_count && place->shared_strings && place->shared_string_lens) {
			if (place->shared_string_lens[idx] > 0 && !place->shared_strings[idx]) return -1;
			*data_out = place->shared_strings[idx] ? place->shared_strings[idx] : "";
			*len_out = place->shared_string_lens[idx];
			return 0;
		}
	}
	return -1;
}

static int is_script_class(const char *cname, hw_legacy_script_kind *kind_out) {
	if (!cname) return 0;
	if (strcmp(cname, "Script") == 0) {
		if (kind_out) *kind_out = HW_LEGACY_SCRIPT_SERVER;
		return 1;
	}
	if (strcmp(cname, "LocalScript") == 0) {
		if (kind_out) *kind_out = HW_LEGACY_SCRIPT_LOCAL;
		return 1;
	}
	if (strcmp(cname, "ModuleScript") == 0) {
		if (kind_out) *kind_out = HW_LEGACY_SCRIPT_MODULE;
		return 1;
	}
	return 0;
}

static int mem_contains_ci(const char *buf, size_t len, const char *needle) {
	size_t nlen = strlen(needle);
	if (!buf || nlen == 0 || len < nlen) return 0;
	for (size_t i = 0; i <= len - nlen; i++) {
		if (strncasecmp(buf + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

static hw_legacy_era era_from_place_id(int64_t place_id, uint16_t *year_out) {
	if (place_id <= 0) return HW_LEGACY_ERA_UNKNOWN;
	if (place_id < 100000LL) {
		if (year_out) *year_out = 2007;
		return HW_LEGACY_ERA_2006_2007;
	}
	if (place_id < 2000000LL) {
		if (year_out) *year_out = 2009;
		return HW_LEGACY_ERA_2008_2009;
	}
	if (place_id < 20000000LL) {
		if (year_out) *year_out = 2011;
		return HW_LEGACY_ERA_2010_2011;
	}
	if (place_id < 140000000LL) {
		if (year_out) *year_out = 2013;
		return HW_LEGACY_ERA_2012_2013;
	}
	if (year_out) *year_out = 2015;
	return HW_LEGACY_ERA_2014_PLUS;
}

int hw_legacy_client_validate_place_obj(const hw_rcc_place *place, const char *place_path,
                                        const hw_legacy_version *client_ver, hw_legacy_validation *out) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	out->place_info.place_version = -1;
	out->place_info.roblox_place_id = -1;
	out->client_era = hw_legacy_era_from_version(client_ver);

	int modern_source = 0;
	int classic_source = 0;

	if (place) {
		for (size_t i = 0; i < place->class_count; i++) {
			const char *cn = place->classes[i].name;
			if (!cn) continue;
			if (strcmp(cn, "HopperBin") == 0 || strcmp(cn, "Hint") == 0 || strcmp(cn, "Message") == 0 ||
			    strcmp(cn, "FlagStand") == 0) {
				out->place_info.has_classic_classes = 1;
			}
			if (strcmp(cn, "ModuleScript") == 0 || strcmp(cn, "RemoteEvent") == 0 ||
			    strcmp(cn, "RemoteFunction") == 0 || strcmp(cn, "UnreliableRemoteEvent") == 0 ||
			    strcmp(cn, "ReplicatedStorage") == 0 || strcmp(cn, "MeshPart") == 0 ||
			    strcmp(cn, "StarterPlayer") == 0 || strcmp(cn, "TextChatService") == 0 ||
			    strcmp(cn, "ProximityPrompt") == 0) {
				out->place_info.has_modern_classes = 1;
			}
		}

		for (size_t i = 0; i < place->instance_count; i++) {
			const hw_rcc_instance *inst = &place->instances[i];
			if (inst->ref < 0) continue;

			const hw_rcc_prop *pv = hw_rcc_instance_prop(inst, "PlaceVersion");
			if (pv && out->place_info.place_version <= 0) {
				int64_t v = -1;
				if (prop_read_i64(pv, &v) == 0 && (out->place_info.place_version < 0 || v > 0)) {
					out->place_info.place_version = v;
				}
			}

			const hw_rcc_prop *pid = hw_rcc_instance_prop(inst, "RobloxPlaceId");
			if (!pid) pid = hw_rcc_instance_prop(inst, "PlaceId");
			if (pid && out->place_info.roblox_place_id <= 0) {
				int64_t v = -1;
				if (prop_read_i64(pid, &v) == 0 && (out->place_info.roblox_place_id < 0 || v > 0)) {
					out->place_info.roblox_place_id = v;
				}
			}

			const hw_rcc_class *cls = hw_rcc_place_class(place, inst->class_id);
			if (cls && is_script_class(cls->name, NULL)) {
				const hw_rcc_prop *src = hw_rcc_instance_prop(inst, "Source");
				const char *sdata = NULL;
				size_t slen = 0;
				if (src && prop_read_string(place, src, &sdata, &slen) == 0) {
					out->place_info.script_count++;
					out->place_info.source_bytes += slen;
					if (mem_contains_ci(sdata, slen, "RemoteEvent") ||
					    mem_contains_ci(sdata, slen, "RemoteFunction") ||
					    mem_contains_ci(sdata, slen, "UnreliableRemoteEvent") ||
					    mem_contains_ci(sdata, slen, "ReplicatedStorage") ||
					    mem_contains_ci(sdata, slen, "TextChatService") ||
					    mem_contains_ci(sdata, slen, "UserInputService") ||
					    mem_contains_ci(sdata, slen, "TweenService") || mem_contains_ci(sdata, slen, "task.wait")) {
						modern_source = 1;
					}
					if (mem_contains_ci(sdata, slen, "HopperBin") ||
					    mem_contains_ci(sdata, slen, "Instance.new(\"Hint\")") ||
					    mem_contains_ci(sdata, slen, "Instance.new(\"Message\")") ||
					    mem_contains_ci(sdata, slen, "LoadLibrary")) {
						classic_source = 1;
					}
				}
			}
		}
	}

	// Infer place era in priority order: PlaceVersion year > RobloxPlaceId > classes/source > filename.
	if (out->place_info.place_version >= 2004 && out->place_info.place_version <= 2029) {
		out->place_info.inferred_year = (uint16_t)out->place_info.place_version;
		out->place_info.era = hw_legacy_era_from_year(out->place_info.inferred_year);
	} else if (out->place_info.roblox_place_id > 0) {
		out->place_info.era = era_from_place_id(out->place_info.roblox_place_id, &out->place_info.inferred_year);
	} else if ((out->place_info.has_modern_classes || modern_source) && !out->place_info.has_classic_classes &&
	           !classic_source) {
		out->place_info.inferred_year = 2013;
		out->place_info.era = HW_LEGACY_ERA_2012_2013;
	} else if ((out->place_info.has_classic_classes || classic_source) && !out->place_info.has_modern_classes &&
	           !modern_source) {
		out->place_info.inferred_year = 2007;
		out->place_info.era = HW_LEGACY_ERA_2006_2007;
	} else if (place_path && *place_path) {
		hw_legacy_version pv;
		if (hw_legacy_version_parse(path_basename(place_path), &pv) == 0 && pv.year != 0) {
			out->place_info.inferred_year = pv.year;
			out->place_info.era = hw_legacy_era_from_year(pv.year);
		}
	}

	out->place_era = out->place_info.era;

	if (out->place_era == HW_LEGACY_ERA_UNKNOWN || out->client_era == HW_LEGACY_ERA_UNKNOWN) {
		out->compat = HW_LEGACY_COMPAT_UNKNOWN;
		set_err(out->reason, sizeof(out->reason), "insufficient era metadata (place=%s, client=%s)",
		        hw_legacy_era_name(out->place_era), hw_legacy_era_name(out->client_era));
		return 0;
	}

	if (out->place_era == out->client_era) {
		out->compat = HW_LEGACY_COMPAT_EXACT;
		set_err(out->reason, sizeof(out->reason), "exact era match (%s)", hw_legacy_era_name(out->place_era));
		return 0;
	}

	int diff = (int)out->client_era - (int)out->place_era;
	if (diff == 1) {
		out->compat = HW_LEGACY_COMPAT_WARN;
		set_err(out->reason, sizeof(out->reason),
		        "adjacent era warning: place is %s (PlaceVersion=%lld, RobloxPlaceId=%lld) on %s client",
		        hw_legacy_era_name(out->place_era), (long long)out->place_info.place_version,
		        (long long)out->place_info.roblox_place_id, hw_legacy_era_name(out->client_era));
		return 0;
	}

	out->compat = HW_LEGACY_COMPAT_MISMATCH;
	set_err(out->reason, sizeof(out->reason),
	        "era mismatch: place is %s (PlaceVersion=%lld, RobloxPlaceId=%lld) but client build is %s",
	        hw_legacy_era_name(out->place_era), (long long)out->place_info.place_version,
	        (long long)out->place_info.roblox_place_id, hw_legacy_era_name(out->client_era));
	return 0;
}

int hw_legacy_client_validate_place(const hw_legacy_client *c, hw_legacy_validation *out) {
	if (!c || !out) return -1;
	return hw_legacy_client_validate_place_obj(c->has_place ? &c->place : NULL, c->place_path, &c->client_ver, out);
}

// ---- Asset enumeration (*.dll, *.pak, *.xml, *.dat) -------------------------------------------

static int classify_asset_ext(const char *name, hw_legacy_asset_kind *kind_out) {
	if (has_suffix_ci(name, ".dll")) {
		*kind_out = HW_LEGACY_ASSET_DLL;
		return 1;
	}
	if (has_suffix_ci(name, ".pak")) {
		*kind_out = HW_LEGACY_ASSET_PAK;
		return 1;
	}
	if (has_suffix_ci(name, ".xml")) {
		*kind_out = HW_LEGACY_ASSET_XML;
		return 1;
	}
	if (has_suffix_ci(name, ".dat")) {
		*kind_out = HW_LEGACY_ASSET_DAT;
		return 1;
	}
	return 0;
}

static int asset_index_push(hw_legacy_asset_index *idx, const char *name, const char *rel_path, uint64_t size,
                            int64_t mtime, hw_legacy_asset_kind kind) {
	if (!name || !rel_path) return -1;
	if (idx->count == idx->cap) {
		if (idx->cap > SIZE_MAX / 2 / sizeof(*idx->items)) return -1;
		size_t ncap = idx->cap ? idx->cap * 2 : 32;
		hw_legacy_asset *ni = realloc(idx->items, ncap * sizeof(*ni));
		if (!ni) return -1;
		idx->items = ni;
		idx->cap = ncap;
	}
	hw_legacy_asset *a = &idx->items[idx->count];
	a->name = strdup(name);
	a->rel_path = strdup(rel_path);
	if (!a->name || !a->rel_path) {
		free(a->name);
		free(a->rel_path);
		return -1;
	}
	a->size = size;
	a->mtime = mtime;
	a->kind = kind;
	idx->count++;
	idx->total_bytes += size;
	return 0;
}

static int cmp_asset(const void *pa, const void *pb) {
	const hw_legacy_asset *a = (const hw_legacy_asset *)pa;
	const hw_legacy_asset *b = (const hw_legacy_asset *)pb;
	int c = strcasecmp(a->name, b->name);
	if (c != 0) return c;
	return strcmp(a->rel_path, b->rel_path);
}

static int scan_assets_dir(const char *root, const char *rel_prefix, hw_legacy_asset_index *idx, int depth) {
	if (depth > HW_LEGACY_MAX_ASSET_DEPTH) return 0;
	char cur_dir[HW_LEGACY_PATH_MAX];
	int n = rel_prefix[0] ? snprintf(cur_dir, sizeof(cur_dir), "%s/%s", root, rel_prefix)
	                      : snprintf(cur_dir, sizeof(cur_dir), "%s", root);
	if (n < 0 || (size_t)n >= sizeof(cur_dir)) return 0;

	DIR *d = opendir(cur_dir);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char rel[HW_LEGACY_PATH_MAX];
		char full[HW_LEGACY_PATH_MAX];
		int rn = rel_prefix[0] ? snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name)
		                       : snprintf(rel, sizeof(rel), "%s", ent->d_name);
		int fn = snprintf(full, sizeof(full), "%s/%s", cur_dir, ent->d_name);
		if (rn < 0 || (size_t)rn >= sizeof(rel) || fn < 0 || (size_t)fn >= sizeof(full)) continue;

		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (scan_assets_dir(root, rel, idx, depth + 1) != 0) {
				rc = -1;
				break;
			}
		} else if (S_ISREG(st.st_mode)) {
			hw_legacy_asset_kind kind;
			if (classify_asset_ext(ent->d_name, &kind)) {
				if (asset_index_push(idx, ent->d_name, rel, (uint64_t)st.st_size, (int64_t)st.st_mtime, kind) != 0) {
					rc = -1;
					break;
				}
			}
		}
	}
	closedir(d);
	return rc;
}

void hw_legacy_asset_index_free(hw_legacy_asset_index *idx) {
	if (!idx) return;
	for (size_t i = 0; i < idx->count; i++) {
		free(idx->items[i].name);
		free(idx->items[i].rel_path);
	}
	free(idx->items);
	memset(idx, 0, sizeof(*idx));
}

const hw_legacy_asset *hw_legacy_asset_index_find(const hw_legacy_asset_index *idx, const char *name) {
	if (!idx || !name || idx->count == 0) return NULL;
	size_t lo = 0;
	size_t hi = idx->count;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int c = strcasecmp(idx->items[mid].name, name);
		if (c == 0) {
			// Walk back so duplicate basenames return the lexicographically first rel_path.
			while (mid > 0 && strcasecmp(idx->items[mid - 1].name, name) == 0) mid--;
			return &idx->items[mid];
		}
		if (c < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return NULL;
}

int hw_legacy_client_scan_assets(hw_legacy_client *c) {
	if (!c || !c->client_dir[0]) return -1;
	hw_legacy_asset_index_free(&c->assets);
	c->has_assets = 0;
	if (scan_assets_dir(c->client_dir, "", &c->assets, 0) != 0) {
		hw_legacy_asset_index_free(&c->assets);
		return -1;
	}
	if (c->assets.count > 1) qsort(c->assets.items, c->assets.count, sizeof(c->assets.items[0]), cmp_asset);
	c->has_assets = 1;
	return 0;
}

// ---- Build discovery (hw_legacy_client_find_build) --------------------------------------------

static int is_archive_name(const char *name) {
	return has_suffix_ci(name, ".zip") || has_suffix_ci(name, ".7z") || has_suffix_ci(name, ".tar") ||
	       has_suffix_ci(name, ".tar.gz") || has_suffix_ci(name, ".tgz");
}

static int dir_looks_like_client_build(const char *dir_path) {
	DIR *d = opendir(dir_path);
	if (!d) return 0;
	struct dirent *ent;
	int found = 0;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		if (strcasecmp(ent->d_name, "AppSettings.xml") == 0 || strcasecmp(ent->d_name, "RobloxPlayer.exe") == 0 ||
		    strcasecmp(ent->d_name, "RobloxPlayerBeta.exe") == 0 || strcasecmp(ent->d_name, "Roblox.exe") == 0 ||
		    strcasecmp(ent->d_name, "RobloxApp.exe") == 0 || strcasecmp(ent->d_name, "RobloxStudio.exe") == 0 ||
		    strcasecmp(ent->d_name, "RobloxStudioBeta.exe") == 0 || strcasecmp(ent->d_name, "RobloxPlayer") == 0 ||
		    strcasecmp(ent->d_name, "RobloxStudio") == 0 || strcasecmp(ent->d_name, "roblox-client") == 0 ||
		    has_suffix_ci(ent->d_name, ".dll")) {
			found = 1;
			break;
		}
	}
	closedir(d);
	return found;
}

static int build_list_push(hw_legacy_build_list *list, const char *path, const char *name, const hw_legacy_version *ver,
                           int is_archive, uint64_t size_bytes) {
	if (!path || !name || !ver) return -1;
	if (list->count == list->cap) {
		if (list->cap > SIZE_MAX / 2 / sizeof(*list->builds)) return -1;
		size_t ncap = list->cap ? list->cap * 2 : 16;
		hw_legacy_build *nb = realloc(list->builds, ncap * sizeof(*nb));
		if (!nb) return -1;
		list->builds = nb;
		list->cap = ncap;
	}
	hw_legacy_build *b = &list->builds[list->count];
	b->path = strdup(path);
	b->name = strdup(name);
	if (!b->path || !b->name) {
		free(b->path);
		free(b->name);
		return -1;
	}
	b->ver = *ver;
	b->era = hw_legacy_era_from_version(ver);
	b->is_archive = is_archive;
	b->size_bytes = size_bytes;
	list->count++;
	return 0;
}

static int cmp_build(const void *pa, const void *pb) {
	const hw_legacy_build *a = (const hw_legacy_build *)pa;
	const hw_legacy_build *b = (const hw_legacy_build *)pb;
	int c = hw_legacy_version_cmp(&a->ver, &b->ver);
	if (c != 0) return c;
	c = strcasecmp(a->name, b->name);
	if (c != 0) return c;
	return strcmp(a->path, b->path);
}

static void walk_builds(const char *dir_path, hw_legacy_build_list *list, int depth) {
	if (depth > HW_LEGACY_MAX_BUILD_DEPTH) return;
	DIR *d = opendir(dir_path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char full[HW_LEGACY_PATH_MAX];
		int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
		if (n < 0 || (size_t)n >= sizeof(full)) continue;

		struct stat st;
		if (lstat(full, &st) != 0) continue;

		if (S_ISREG(st.st_mode)) {
			if (!is_archive_name(ent->d_name)) continue;
			hw_legacy_version ver;
			if (hw_legacy_version_parse(ent->d_name, &ver) == 0) {
				(void)build_list_push(list, full, ent->d_name, &ver, 1, (uint64_t)st.st_size);
			}
		} else if (S_ISDIR(st.st_mode)) {
			hw_legacy_version ver;
			int parsed = hw_legacy_version_parse(ent->d_name, &ver) == 0;
			int has_markers = dir_looks_like_client_build(full);
			if (has_markers) {
				if (!parsed) memset(&ver, 0, sizeof(ver));
				(void)build_list_push(list, full, ent->d_name, &ver, 0, 0);
				// Do not descend into an extracted build's internal content/ subdirs.
			} else {
				walk_builds(full, list, depth + 1);
			}
		}
	}
	closedir(d);
}

hw_legacy_build_list *hw_legacy_client_find_build(const char *root) {
	if (!root || !*root) return NULL;
	struct stat st;
	if (stat(root, &st) != 0 || !S_ISDIR(st.st_mode)) return NULL;

	hw_legacy_build_list *list = calloc(1, sizeof(*list));
	if (!list) return NULL;

	walk_builds(root, list, 0);
	if (list->count > 1) qsort(list->builds, list->count, sizeof(list->builds[0]), cmp_build);
	return list;
}

void hw_legacy_build_list_free(hw_legacy_build_list *list) {
	if (!list) return;
	for (size_t i = 0; i < list->count; i++) {
		free(list->builds[i].path);
		free(list->builds[i].name);
	}
	free(list->builds);
	free(list);
}

const hw_legacy_build *hw_legacy_build_list_pick_for_era(const hw_legacy_build_list *list, hw_legacy_era era) {
	if (!list || list->count == 0) return NULL;
	const hw_legacy_build *best = NULL;
	int best_score = -100000;
	for (size_t i = 0; i < list->count; i++) {
		const hw_legacy_build *b = &list->builds[i];
		int score = 0;
		if (era != HW_LEGACY_ERA_UNKNOWN && b->era == era) {
			score += 1000;
		} else if (era != HW_LEGACY_ERA_UNKNOWN && b->era != HW_LEGACY_ERA_UNKNOWN) {
			int diff = (int)b->era - (int)era;
			if (diff == 1) {
				score += 500;
			} else {
				int dist = diff < 0 ? -diff : diff;
				score -= dist * 200;
			}
		}
		if (!b->is_archive) score += 50; // Prefer extracted directory over raw archive.
		if (score > best_score) {
			best_score = score;
			best = b;
		}
	}
	return best;
}

// ---- Script source extraction & Luau VM handoff -----------------------------------------------

static int script_list_push(hw_legacy_script_list *list, const char *name, const char *src, size_t src_len,
                            hw_legacy_script_kind kind, int32_t ref, int32_t parent, int disabled) {
	if (src_len == SIZE_MAX || (src_len > 0 && !src)) return -1;
	if (list->count == list->cap) {
		if (list->cap > SIZE_MAX / 2 / sizeof(*list->scripts)) return -1;
		size_t ncap = list->cap ? list->cap * 2 : 16;
		hw_legacy_script *ns = realloc(list->scripts, ncap * sizeof(*ns));
		if (!ns) return -1;
		list->scripts = ns;
		list->cap = ncap;
	}
	hw_legacy_script *s = &list->scripts[list->count];
	s->name = strdup(name ? name : "Script");
	s->source = malloc(src_len + 1);
	if (!s->name || !s->source) {
		free(s->name);
		free(s->source);
		return -1;
	}
	if (src_len > 0) memcpy(s->source, src, src_len);
	s->source[src_len] = '\0';
	s->source_len = src_len;
	s->kind = kind;
	s->instance_ref = ref;
	s->parent_ref = parent;
	s->disabled = disabled ? 1 : 0;
	list->count++;
	list->total_source_bytes += src_len;
	return 0;
}

int hw_legacy_client_extract_scripts(const hw_rcc_place *place, hw_legacy_script_list *out) {
	if (!place || !out) return -1;
	memset(out, 0, sizeof(*out));

	for (size_t i = 0; i < place->instance_count; i++) {
		const hw_rcc_instance *inst = &place->instances[i];
		if (inst->ref < 0) continue;
		const hw_rcc_class *cls = hw_rcc_place_class(place, inst->class_id);
		hw_legacy_script_kind kind;
		if (!cls || !is_script_class(cls->name, &kind)) continue;

		const hw_rcc_prop *src_prop = hw_rcc_instance_prop(inst, "Source");
		const char *sdata = NULL;
		size_t slen = 0;
		if (!src_prop || prop_read_string(place, src_prop, &sdata, &slen) != 0) continue;

		char name_buf[128];
		hw_rcc_instance_name(inst, name_buf, sizeof(name_buf));
		if (!name_buf[0]) snprintf(name_buf, sizeof(name_buf), "%s", cls->name);

		if (kind == HW_LEGACY_SCRIPT_SERVER) {
			// Modern Script with RunContext = Client (2) runs as a client script.
			const hw_rcc_prop *rc_prop = hw_rcc_instance_prop(inst, "RunContext");
			if (rc_prop && rc_prop->type == HW_RCC_PT_ENUM && rc_prop->raw && rc_prop->raw_len >= 4) {
				uint32_t rc_val = 0;
				memcpy(&rc_val, rc_prop->raw, 4);
				if (rc_val == 2u) kind = HW_LEGACY_SCRIPT_LOCAL;
			}
		}

		int disabled = 0;
		const hw_rcc_prop *dis_prop = hw_rcc_instance_prop(inst, "Disabled");
		if (dis_prop && dis_prop->type == HW_RCC_PT_BOOL && dis_prop->raw && dis_prop->raw_len >= 1) {
			disabled = dis_prop->raw[0] != 0;
		} else {
			// Post-2022 .rbxl places store Enabled instead of Disabled.
			const hw_rcc_prop *en_prop = hw_rcc_instance_prop(inst, "Enabled");
			if (en_prop && en_prop->type == HW_RCC_PT_BOOL && en_prop->raw && en_prop->raw_len >= 1) {
				disabled = en_prop->raw[0] == 0;
			}
		}

		if (script_list_push(out, name_buf, sdata, slen, kind, inst->ref, inst->parent, disabled) != 0) {
			hw_legacy_script_list_free(out);
			return -1;
		}
	}
	return 0;
}

void hw_legacy_script_list_free(hw_legacy_script_list *list) {
	if (!list) return;
	for (size_t i = 0; i < list->count; i++) {
		free(list->scripts[i].name);
		free(list->scripts[i].source);
	}
	free(list->scripts);
	memset(list, 0, sizeof(*list));
}

int hw_legacy_client_run_scripts(const hw_rcc_place *place, hw_luau_vm *vm, hw_legacy_luau_exec_fn exec_fn,
                                 unsigned flags, hw_legacy_script_run_result *out) {
	if (!place || !exec_fn) return -1;
	if (flags == 0) flags = HW_LEGACY_RUN_DEFAULT;

	hw_legacy_script_run_result res;
	memset(&res, 0, sizeof(res));
	res.first_err = HW_LUAU_OK;

	hw_legacy_script_list list;
	if (hw_legacy_client_extract_scripts(place, &list) != 0) return -1;
	res.extracted = list.count;

	for (size_t i = 0; i < list.count; i++) {
		const hw_legacy_script *s = &list.scripts[i];
		if (s->disabled && !(flags & HW_LEGACY_RUN_INCLUDE_DISABLED)) {
			res.skipped_disabled++;
			continue;
		}
		int want = 0;
		if (s->kind == HW_LEGACY_SCRIPT_SERVER && (flags & HW_LEGACY_RUN_SERVER_SCRIPTS)) want = 1;
		if (s->kind == HW_LEGACY_SCRIPT_LOCAL && (flags & HW_LEGACY_RUN_LOCAL_SCRIPTS)) want = 1;
		if (s->kind == HW_LEGACY_SCRIPT_MODULE && (flags & HW_LEGACY_RUN_MODULE_SCRIPTS)) want = 1;
		if (!want) {
			res.skipped_kind++;
			continue;
		}

		hw_luau_err err = exec_fn(vm, s->source, s->source_len);
		res.executed++;
		if (err != HW_LUAU_OK) {
			res.failed++;
			if (res.first_err == HW_LUAU_OK) {
				res.first_err = err;
				snprintf(res.first_err_script, sizeof(res.first_err_script), "%s", s->name ? s->name : "");
			}
		}
	}

	hw_legacy_script_list_free(&list);
	if (out) *out = res;
	return res.failed == 0 ? 0 : -1;
}

// ---- hw_legacy_client lifecycle ---------------------------------------------------------------

void hw_legacy_launch_opts_default(hw_legacy_launch_opts *opts) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->timeout_ms = HW_LEGACY_DEFAULT_TIMEOUT_S * 1000u;
	opts->keep_sandbox = 0;
	opts->allow_era_mismatch = 0;
	opts->offline_only = 1;
}

static int file_is_xml_place(const char *path) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	char head[64];
	ssize_t n = read(fd, head, sizeof(head) - 1);
	close(fd);
	if (n <= 0) return 0;
	head[n] = '\0';
	const char *p = head;
	// Skip optional UTF-8 BOM and leading whitespace in classic XML .rbxl/.rbxm files.
	if (n >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return strncmp(p, "<roblox", 7) == 0 || strncmp(p, "<?xml", 5) == 0;
}

int hw_legacy_client_init(hw_legacy_client *c, const char *place_path, const char *client_dir, char *err,
                          size_t err_cap) {
	if (!c || !client_dir || !*client_dir) {
		set_err(err, err_cap, "invalid arguments");
		return -1;
	}
	memset(c, 0, sizeof(*c));

	struct stat st;
	if (stat(client_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		set_err(err, err_cap, "client build directory not found");
		return -1;
	}
	int len = snprintf(c->client_dir, sizeof(c->client_dir), "%s", client_dir);
	if (len < 0 || (size_t)len >= sizeof(c->client_dir)) {
		set_err(err, err_cap, "client_dir path too long");
		return -1;
	}
	// Strip trailing slashes so path_basename() reads the build directory name, not "".
	while (len > 1 && c->client_dir[len - 1] == '/') {
		c->client_dir[--len] = '\0';
	}

	(void)hw_legacy_version_parse(path_basename(c->client_dir), &c->client_ver);
	if (!c->client_ver.valid) (void)hw_legacy_version_parse(c->client_dir, &c->client_ver);
	c->client_era = hw_legacy_era_from_version(&c->client_ver);

	if (place_path && *place_path) {
		if (stat(place_path, &st) != 0 || !S_ISREG(st.st_mode)) {
			set_err(err, err_cap, "place file not found");
			return -1;
		}
		int plen = snprintf(c->place_path, sizeof(c->place_path), "%s", place_path);
		if (plen < 0 || (size_t)plen >= sizeof(c->place_path)) {
			set_err(err, err_cap, "place_path too long");
			return -1;
		}
		char perr[128] = {0};
		if (hw_rcc_place_load(place_path, &c->place, perr, sizeof(perr)) == 0) {
			c->has_place = 1;
		} else if (!file_is_xml_place(place_path)) {
			set_err(err, err_cap, "failed to load place: %s", perr[0] ? perr : "invalid place");
			return -1;
		}
	}
	return 0;
}

void hw_legacy_client_free(hw_legacy_client *c) {
	if (!c) return;
	if (c->has_place) hw_rcc_place_free(&c->place);
	hw_legacy_asset_index_free(&c->assets);
	memset(c, 0, sizeof(*c));
}

// ---- Isolated offline sandbox & launch --------------------------------------------------------

static void tail_append(char *dst, size_t dst_cap, size_t *len, const char *data, size_t n) {
	if (dst_cap <= 1 || n == 0) return;
	size_t max_chars = dst_cap - 1;
	if (n >= max_chars) {
		memcpy(dst, data + (n - max_chars), max_chars);
		*len = max_chars;
		dst[*len] = '\0';
		return;
	}
	if (*len + n > max_chars) {
		size_t drop = (*len + n) - max_chars;
		memmove(dst, dst + drop, *len - drop);
		*len -= drop;
	}
	memcpy(dst + *len, data, n);
	*len += n;
	dst[*len] = '\0';
}

static int text_has_join_marker(const char *s) {
	if (!s || !*s) return 0;
	return contains_ci(s, "stage=join") || contains_ci(s, "JOIN_READY") || contains_ci(s, "Connection accepted") ||
	       contains_ci(s, "NetworkClient") || contains_ci(s, "Replicator") || contains_ci(s, "JoinScript") ||
	       contains_ci(s, "GameJoin") || contains_ci(s, "Loading place");
}

static int logs_have_join_marker(const char *logs_dir) {
	DIR *d = opendir(logs_dir);
	if (!d) return 0;
	struct dirent *ent;
	int found = 0;
	while (!found && (ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char p[HW_LEGACY_PATH_MAX];
		int n = snprintf(p, sizeof(p), "%s/%s", logs_dir, ent->d_name);
		if (n < 0 || (size_t)n >= sizeof(p)) continue;
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		char buf[4096];
		size_t carry = 0;
		size_t total = 0;
		const size_t max_scan = 1024u * 1024u;
		while (!found && total < max_scan) {
			ssize_t r = read(fd, buf + carry, sizeof(buf) - 1 - carry);
			if (r < 0) {
				if (errno == EINTR) continue;
				break;
			}
			if (r == 0) break;
			size_t avail = carry + (size_t)r;
			buf[avail] = '\0';
			total += (size_t)r;
			if (text_has_join_marker(buf)) {
				found = 1;
				break;
			}
			carry = avail > 63u ? 63u : avail;
			memmove(buf, buf + (avail - carry), carry);
		}
		close(fd);
	}
	closedir(d);
	return found;
}

static int find_executable_in_dir(const char *dir, char *out, size_t cap, int *is_windows_exe) {
	static const char *native_candidates[] = {"roblox-client", "RobloxPlayer", "RobloxStudio"};
	static const char *win_candidates[] = {"RobloxPlayerBeta.exe", "RobloxPlayer.exe", "RobloxApp.exe", "Roblox.exe",
	                                       "RobloxStudioBeta.exe", "RobloxStudio.exe"};
	for (size_t i = 0; i < HW_ARRAY_LEN(native_candidates); i++) {
		char p[HW_LEGACY_PATH_MAX];
		int n = snprintf(p, sizeof(p), "%s/%s", dir, native_candidates[i]);
		if (n > 0 && (size_t)n < sizeof(p) && access(p, X_OK) == 0) {
			if (snprintf(out, cap, "%s", p) < 0 || (size_t)n >= cap) return -1;
			*is_windows_exe = 0;
			return 0;
		}
	}
	for (size_t i = 0; i < HW_ARRAY_LEN(win_candidates); i++) {
		char p[HW_LEGACY_PATH_MAX];
		int n = snprintf(p, sizeof(p), "%s/%s", dir, win_candidates[i]);
		if (n > 0 && (size_t)n < sizeof(p) && access(p, F_OK) == 0) {
			if (snprintf(out, cap, "%s", p) < 0 || (size_t)n >= cap) return -1;
			*is_windows_exe = 1;
			return 0;
		}
	}
	return -1;
}

static int find_in_path(const char *prog, char *out, size_t cap) {
	const char *path_env = getenv("PATH");
	if (!path_env || !prog || !out || cap == 0) return -1;
	size_t plen = strlen(prog);
	if (plen >= cap) return -1;
	const char *p = path_env;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen <= (size_t)INT_MAX && dlen < cap - plen - 1) {
			int wn = snprintf(out, cap, "%.*s/%s", (int)dlen, p, prog);
			if (wn > 0 && (size_t)wn < cap && access(out, X_OK) == 0) return 0;
		}
		if (!colon) break;
		p = colon + 1;
	}
	return -1;
}

static int join_path(char *dst, size_t cap, const char *base, const char *rel) {
	int n = snprintf(dst, cap, "%s/%s", base, rel);
	return (n >= 0 && (size_t)n < cap) ? 0 : -1;
}

int hw_legacy_client_launch(hw_legacy_client *c, const hw_legacy_launch_opts *opts, hw_legacy_launch_result *out) {
	if (!c || !out) return -1;
	memset(out, 0, sizeof(*out));
	out->exit_code = -1;

	hw_legacy_launch_opts eff;
	if (opts) {
		eff = *opts;
		if (eff.timeout_ms == 0) eff.timeout_ms = HW_LEGACY_DEFAULT_TIMEOUT_S * 1000u;
	} else {
		hw_legacy_launch_opts_default(&eff);
	}

	// 1. Validate era before launching unless explicitly overridden.
	hw_legacy_validation val;
	if (hw_legacy_client_validate_place(c, &val) == 0 && val.compat == HW_LEGACY_COMPAT_MISMATCH &&
	    !eff.allow_era_mismatch) {
		out->fallback_recommended = 1;
		set_err(out->error, sizeof(out->error), "%s", val.reason);
		return -1;
	}

	// 2. Build isolated sandbox directory under /tmp/holywisp-legacy-<pid>-<seq>.
	uint64_t seq = atomic_fetch_add(&g_sandbox_seq, 1u) + 1u;
	char sb_root[HW_LEGACY_PATH_MAX];
	int sn = snprintf(sb_root, sizeof(sb_root), "%s%ld-%llu", HW_LEGACY_SANDBOX_PREFIX, (long)getpid(),
	                  (unsigned long long)seq);
	if (sn < 0 || (size_t)sn >= sizeof(sb_root)) {
		set_err(out->error, sizeof(out->error), "sandbox path overflow");
		return -1;
	}
	snprintf(out->sandbox_path, sizeof(out->sandbox_path), "%s", sb_root);

	char sb_client[HW_LEGACY_PATH_MAX];
	char sb_place_dir[HW_LEGACY_PATH_MAX];
	char sb_place_file[HW_LEGACY_PATH_MAX];
	char sb_appdata_roblox[HW_LEGACY_PATH_MAX];
	char sb_versions[HW_LEGACY_PATH_MAX];
	char sb_logs[HW_LEGACY_PATH_MAX];
	char sb_roaming[HW_LEGACY_PATH_MAX];
	char sb_home[HW_LEGACY_PATH_MAX];
	char sb_tmp[HW_LEGACY_PATH_MAX];
	char sb_wine[HW_LEGACY_PATH_MAX];
	char sb_appsettings[HW_LEGACY_PATH_MAX];
	char sb_global_settings[HW_LEGACY_PATH_MAX];

	if (join_path(sb_client, sizeof(sb_client), sb_root, "client") != 0 ||
	    join_path(sb_place_dir, sizeof(sb_place_dir), sb_root, "place") != 0 ||
	    join_path(sb_appdata_roblox, sizeof(sb_appdata_roblox), sb_root, "AppData/Local/Roblox") != 0 ||
	    join_path(sb_versions, sizeof(sb_versions), sb_root, "AppData/Local/Roblox/Versions") != 0 ||
	    join_path(sb_logs, sizeof(sb_logs), sb_root, "AppData/Local/Roblox/logs") != 0 ||
	    join_path(sb_roaming, sizeof(sb_roaming), sb_root, "AppData/Roaming") != 0 ||
	    join_path(sb_home, sizeof(sb_home), sb_root, "home") != 0 ||
	    join_path(sb_tmp, sizeof(sb_tmp), sb_root, "tmp") != 0 ||
	    join_path(sb_wine, sizeof(sb_wine), sb_root, "wine") != 0 ||
	    join_path(sb_appsettings, sizeof(sb_appsettings), sb_client, "AppSettings.xml") != 0 ||
	    join_path(sb_global_settings, sizeof(sb_global_settings), sb_appdata_roblox, "GlobalBasicSettings_13.xml") !=
	        0) {
		set_err(out->error, sizeof(out->error), "sandbox path overflow");
		return -1;
	}
	sb_place_file[0] = '\0';

	if (mkdir_p(sb_root, 0700) != 0 || mkdir_p(sb_place_dir, 0700) != 0 || mkdir_p(sb_versions, 0700) != 0 ||
	    mkdir_p(sb_logs, 0700) != 0 || mkdir_p(sb_roaming, 0700) != 0 || mkdir_p(sb_home, 0700) != 0 ||
	    mkdir_p(sb_tmp, 0700) != 0 || mkdir_p(sb_wine, 0700) != 0) {
		set_err(out->error, sizeof(out->error), "failed to create sandbox directories: %s", strerror(errno));
		goto cleanup;
	}

	if (copy_dir_recursive(c->client_dir, sb_client, 0) != 0) {
		set_err(out->error, sizeof(out->error), "failed to stage client dir into sandbox");
		goto cleanup;
	}

	// Generate offline AppSettings.xml inside the staged client directory.
	static const char appsettings_offline[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                                          "<Settings>\n"
	                                          "\t<ContentFolder>content</ContentFolder>\n"
	                                          "\t<BaseUrl>http://127.0.0.1:0/</BaseUrl>\n"
	                                          "\t<OfflineMode>true</OfflineMode>\n"
	                                          "\t<DisableNetwork>true</DisableNetwork>\n"
	                                          "</Settings>\n";
	if (write_text_file(sb_appsettings, appsettings_offline) != 0) {
		set_err(out->error, sizeof(out->error), "failed to write AppSettings.xml");
		goto cleanup;
	}

	static const char global_settings_xml[] = "<roblox version=\"4\">\n"
	                                          "\t<Item class=\"UserGameSettings\">\n"
	                                          "\t\t<Properties>\n"
	                                          "\t\t\t<bool name=\"Fullscreen\">false</bool>\n"
	                                          "\t\t</Properties>\n"
	                                          "\t</Item>\n"
	                                          "</roblox>\n";
	if (write_text_file(sb_global_settings, global_settings_xml) != 0) {
		set_err(out->error, sizeof(out->error), "failed to write GlobalBasicSettings_13.xml");
		goto cleanup;
	}

	if (c->place_path[0]) {
		int pn = snprintf(sb_place_file, sizeof(sb_place_file), "%s/%s", sb_place_dir, path_basename(c->place_path));
		if (pn < 0 || (size_t)pn >= sizeof(sb_place_file) || copy_file_mode(c->place_path, sb_place_file, 0400) != 0) {
			set_err(out->error, sizeof(out->error), "failed to stage place file into sandbox");
			goto cleanup;
		}
	}

	// 3. Resolve executable to invoke.
	char exec_path[HW_LEGACY_PATH_MAX];
	char wine_path[HW_LEGACY_PATH_MAX];
	int is_win_exe = 0;
	int use_wine = 0;

	if (eff.executable && *eff.executable) {
		int en;
		if (eff.executable[0] == '/') {
			en = snprintf(exec_path, sizeof(exec_path), "%s", eff.executable);
		} else {
			en = snprintf(exec_path, sizeof(exec_path), "%s/%s", sb_client, eff.executable);
		}
		if (en < 0 || (size_t)en >= sizeof(exec_path)) {
			set_err(out->error, sizeof(out->error), "executable path overflow");
			goto cleanup;
		}
		if (has_suffix_ci(exec_path, ".exe")) {
			if (access(exec_path, F_OK) != 0) {
				out->fallback_recommended = 1;
				set_err(out->error, sizeof(out->error), "executable not found: %s", exec_path);
				goto cleanup;
			}
			if (find_in_path("wine", wine_path, sizeof(wine_path)) != 0) {
				out->fallback_recommended = 1;
				set_err(out->error, sizeof(out->error),
				        "Windows client executable requires wine; use Luau + physics fallback");
				goto cleanup;
			}
			is_win_exe = 1;
			use_wine = 1;
		} else if (access(exec_path, X_OK) != 0) {
			out->fallback_recommended = 1;
			set_err(out->error, sizeof(out->error), "executable not runnable: %s", exec_path);
			goto cleanup;
		}
	} else {
		if (find_executable_in_dir(sb_client, exec_path, sizeof(exec_path), &is_win_exe) != 0) {
			out->fallback_recommended = 1;
			set_err(out->error, sizeof(out->error),
			        "no client executable found in build dir; use Luau + physics fallback");
			goto cleanup;
		}
		if (is_win_exe) {
			if (find_in_path("wine", wine_path, sizeof(wine_path)) != 0) {
				out->fallback_recommended = 1;
				set_err(out->error, sizeof(out->error),
				        "Windows client executable requires wine; use Luau + physics fallback");
				goto cleanup;
			}
			use_wine = 1;
		}
	}

	// 4. Spawn isolated child process with scrubbed environment & optional network namespace.
	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	int meta_pipe[2] = {-1, -1};
	if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 || pipe(meta_pipe) != 0) {
		set_err(out->error, sizeof(out->error), "pipe failed: %s", strerror(errno));
		if (out_pipe[0] >= 0) close(out_pipe[0]);
		if (out_pipe[1] >= 0) close(out_pipe[1]);
		if (err_pipe[0] >= 0) close(err_pipe[0]);
		if (err_pipe[1] >= 0) close(err_pipe[1]);
		if (meta_pipe[0] >= 0) close(meta_pipe[0]);
		if (meta_pipe[1] >= 0) close(meta_pipe[1]);
		goto cleanup;
	}
	(void)hw_set_cloexec(out_pipe[0]);
	(void)hw_set_cloexec(out_pipe[1]);
	(void)hw_set_cloexec(err_pipe[0]);
	(void)hw_set_cloexec(err_pipe[1]);
	(void)hw_set_cloexec(meta_pipe[0]);
	(void)hw_set_cloexec(meta_pipe[1]);

	uint64_t t0 = hw_now_ms();
	pid_t pid = fork();
	if (pid < 0) {
		set_err(out->error, sizeof(out->error), "fork failed: %s", strerror(errno));
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		close(meta_pipe[0]);
		close(meta_pipe[1]);
		goto cleanup;
	}

	if (pid == 0) {
		close(out_pipe[0]);
		close(err_pipe[0]);
		close(meta_pipe[0]);

		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			if (devnull > 2) close(devnull);
		}
		(void)dup2(out_pipe[1], STDOUT_FILENO);
		(void)dup2(err_pipe[1], STDERR_FILENO);
		if (out_pipe[1] > 2) close(out_pipe[1]);
		if (err_pipe[1] > 2) close(err_pipe[1]);

		(void)setsid();
		uint8_t netns_ok = 0;
#ifdef __linux__
		(void)prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
		if (eff.offline_only) {
			if (unshare(CLONE_NEWUSER | CLONE_NEWNET) == 0) netns_ok = 1;
		}
#endif
		ssize_t nw = write(meta_pipe[1], &netns_ok, 1);
		(void)nw;
		close(meta_pipe[1]);

		if (chdir(sb_client) != 0) _exit(126);

		char e_home[HW_LEGACY_PATH_MAX + 16];
		char e_userprofile[HW_LEGACY_PATH_MAX + 24];
		char e_localappdata[HW_LEGACY_PATH_MAX + 32];
		char e_appdata[HW_LEGACY_PATH_MAX + 24];
		char e_tmpdir[HW_LEGACY_PATH_MAX + 16];
		char e_wineprefix[HW_LEGACY_PATH_MAX + 24];
		char e_sbdir[HW_LEGACY_PATH_MAX + 32];
		char e_place[HW_LEGACY_PATH_MAX + 32];

		snprintf(e_home, sizeof(e_home), "HOME=%s", sb_home);
		snprintf(e_userprofile, sizeof(e_userprofile), "USERPROFILE=%s", sb_root);
		snprintf(e_localappdata, sizeof(e_localappdata), "LOCALAPPDATA=%s/AppData/Local", sb_root);
		snprintf(e_appdata, sizeof(e_appdata), "APPDATA=%s", sb_roaming);
		snprintf(e_tmpdir, sizeof(e_tmpdir), "TMPDIR=%s", sb_tmp);
		snprintf(e_wineprefix, sizeof(e_wineprefix), "WINEPREFIX=%s", sb_wine);
		snprintf(e_sbdir, sizeof(e_sbdir), "HW_LEGACY_SANDBOX_DIR=%s", sb_root);
		snprintf(e_place, sizeof(e_place), "HW_LEGACY_PLACE_FILE=%s", sb_place_file);

		char *envp[16];
		int ei = 0;
		envp[ei++] = (char *)"PATH=/usr/bin:/bin";
		envp[ei++] = (char *)"LANG=C";
		envp[ei++] = e_home;
		envp[ei++] = e_userprofile;
		envp[ei++] = e_localappdata;
		envp[ei++] = e_appdata;
		envp[ei++] = e_tmpdir;
		envp[ei++] = e_wineprefix;
		envp[ei++] = e_sbdir;
		envp[ei++] = e_place;
		if (eff.offline_only) {
			envp[ei++] = (char *)"ROBLOX_OFFLINE=1";
			envp[ei++] = (char *)"http_proxy=http://127.0.0.1:0";
			envp[ei++] = (char *)"https_proxy=http://127.0.0.1:0";
			envp[ei++] = (char *)"NO_PROXY=";
		}
		envp[ei] = NULL;

		char *argv[5];
		int ai = 0;
		const char *prog = use_wine ? wine_path : exec_path;
		if (use_wine) argv[ai++] = wine_path;
		argv[ai++] = exec_path;
		if (sb_place_file[0]) argv[ai++] = sb_place_file;
		argv[ai] = NULL;

		execve(prog, argv, envp);
		_exit(127);
	}

	// Parent: capture stdout/stderr tails until EOF or deadline.
	close(out_pipe[1]);
	close(err_pipe[1]);
	close(meta_pipe[1]);

	uint8_t netns_ok = 0;
	ssize_t mr;
	do {
		mr = read(meta_pipe[0], &netns_ok, 1);
	} while (mr < 0 && errno == EINTR);
	if (mr == 1) out->used_netns = netns_ok ? 1 : 0;
	close(meta_pipe[0]);

	(void)hw_set_nonblock(out_pipe[0]);
	(void)hw_set_nonblock(err_pipe[0]);

	size_t out_len = 0;
	size_t err_len = 0;
	uint64_t deadline = t0 + eff.timeout_ms;
	int open_fds = 2;

	while (open_fds > 0) {
		uint64_t now = hw_now_ms();
		int wait_ms = 0;
		if (now >= deadline) {
			out->timed_out = 1;
			if (kill(-pid, SIGKILL) != 0) (void)kill(pid, SIGKILL);
			break;
		}
		uint64_t rem = deadline - now;
		wait_ms = rem > 200u ? 200 : (int)rem;

		struct pollfd pfds[2];
		pfds[0].fd = out_pipe[0];
		pfds[0].events = POLLIN;
		pfds[0].revents = 0;
		pfds[1].fd = err_pipe[0];
		pfds[1].events = POLLIN;
		pfds[1].revents = 0;

		int pr = poll(pfds, 2, wait_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int k = 0; k < 2; k++) {
			if (pfds[k].fd < 0 || !(pfds[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			char buf[1024];
			ssize_t r = read(pfds[k].fd, buf, sizeof(buf));
			if (r > 0) {
				if (k == 0) {
					tail_append(out->stdout_tail, sizeof(out->stdout_tail), &out_len, buf, (size_t)r);
				} else {
					tail_append(out->stderr_tail, sizeof(out->stderr_tail), &err_len, buf, (size_t)r);
				}
			} else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
				close(pfds[k].fd);
				if (k == 0) {
					out_pipe[0] = -1;
				} else {
					err_pipe[0] = -1;
				}
				open_fds--;
			}
		}
	}

	if (out_pipe[0] >= 0) close(out_pipe[0]);
	if (err_pipe[0] >= 0) close(err_pipe[0]);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}
	out->launched = 1;
	out->elapsed_ms = hw_now_ms() - t0;
	if (WIFEXITED(status)) {
		out->exit_code = WEXITSTATUS(status);
	} else if (WIFSIGNALED(status)) {
		out->exit_code = -WTERMSIG(status);
	}

	if (text_has_join_marker(out->stdout_tail) || text_has_join_marker(out->stderr_tail) ||
	    logs_have_join_marker(sb_logs)) {
		out->reached_join = 1;
	}

cleanup:
	if (!eff.keep_sandbox && sb_root[0]) {
		(void)rm_rf_sandbox(sb_root);
		struct stat chk;
		if (stat(sb_root, &chk) != 0 && errno == ENOENT) out->sandbox_cleaned = 1;
	}
	return out->launched ? 0 : -1;
}
