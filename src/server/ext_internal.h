/*
 * src/server/ext_internal.h - internal compiled DNR rule helpers shared by ext_dnr.c and ext_runtime.c.
 */
#ifndef HOLYWISP_EXT_INTERNAL_H
#define HOLYWISP_EXT_INTERNAL_H

#include "holywisp/ext_runtime.h"

#include <regex.h>

typedef struct hw_ext_compiled_rule {
	hw_ext_dnr_rule spec;
	int has_fast_domain;
	char fast_domain[HW_EXT_MAX_DOMAIN_LEN];
	size_t fast_domain_len;
	uint8_t request_domain_len[HW_EXT_MAX_RULE_DOMAINS];
	uint8_t excluded_request_domain_len[HW_EXT_MAX_RULE_DOMAINS];
	uint8_t initiator_domain_len[HW_EXT_MAX_RULE_DOMAINS];
	uint8_t excluded_initiator_domain_len[HW_EXT_MAX_RULE_DOMAINS];
	int has_url_re;
	regex_t url_re;
	int has_regex_re;
	regex_t regex_re;
} hw_ext_compiled_rule;

int hw_ext_dnr_compile_rule(const hw_ext_dnr_rule *spec, hw_ext_compiled_rule *out, char *err, size_t err_cap);
void hw_ext_dnr_free_compiled_rule(hw_ext_compiled_rule *cr);

// Convert Chrome DNR urlFilter to a POSIX ERE string (exposed for regex equivalence tests).
int hw_ext_dnr_url_filter_to_ere(const char *filter, char *out, size_t cap);

// Returns 1 if rule matches url + initiator_host + method_mask + resource_type, 0 otherwise.
int hw_ext_dnr_rule_matches_ex(const hw_ext_compiled_rule *cr, const char *url, const char *host,
                               const char *initiator_host, uint32_t method_mask, uint32_t resource_type);

// Wrapper around hw_ext_dnr_rule_matches_ex with no initiator or method filter.
int hw_ext_dnr_rule_matches(const hw_ext_compiled_rule *cr, const char *url, const char *host, uint32_t resource_type);

// Chrome DNR precedence: higher priority wins; at equal priority lower rank wins.
int hw_ext_dnr_action_rank(enum hw_ext_dnr_action_type action);

// Extract lowercased hostname (without port) from URL into out[0..cap-1]. Returns 0 or -1.
int hw_ext_extract_host(const char *url, char *out, size_t cap);

// Compare two compiled rules; returns <0 if `a` beats `b`.
int hw_ext_dnr_rule_cmp(const hw_ext_dnr_rule *a, const hw_ext_dnr_rule *b);

#endif /* HOLYWISP_EXT_INTERNAL_H */
