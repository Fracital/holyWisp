/*
 * src/env/env_net.c - Deterministic private IP, port, and URL allocation for holyWisp envs.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const int DEFAULT_FLEET_GUEST_OCTETS[] = {
    1, 3, 6, 10, 11, 47, 62, 63, 64, 65, 206, 208, 217, 221, 222, 223, 224,
};

static void default_node_id(hw_env_record *rec) {
	const char *env_node = getenv("HOLYWISP_ENV_NODE_ID");
	if (env_node && hw_env_valid_ident(env_node, HW_ENV_HOST_MAX - 1)) {
		snprintf(rec->node_id, sizeof(rec->node_id), "%s", env_node);
		return;
	}
	char host[HW_ENV_HOST_MAX];
	if (gethostname(host, sizeof(host)) == 0) {
		host[sizeof(host) - 1] = '\0';
		if (hw_env_valid_ident(host, HW_ENV_HOST_MAX - 1)) {
			snprintf(rec->node_id, sizeof(rec->node_id), "%s", host);
			return;
		}
	}
	if (rec->host[0] && hw_env_valid_ident(rec->host, HW_ENV_HOST_MAX - 1)) {
		snprintf(rec->node_id, sizeof(rec->node_id), "%s", rec->host);
		return;
	}
	snprintf(rec->node_id, sizeof(rec->node_id), "local");
}

static int parse_octet(const char *s, const char **end_out) {
	if (!s || *s < '0' || *s > '9') return -1;
	int val = 0;
	int digits = 0;
	while (*s >= '0' && *s <= '9') {
		if (digits >= 3) return -1;
		val = val * 10 + (*s - '0');
		digits++;
		s++;
	}
	if (val > 255) return -1;
	if (end_out) *end_out = s;
	return val;
}

static int env_octet_list_contains(const char *spec, int target) {
	const char *p = spec;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *end = NULL;
		int val = parse_octet(p, &end);
		if (val >= 0 && (*end == '\0' || *end == ',' || *end == ' ' || *end == '\t')) {
			if (val == target) return 1;
			p = end;
		} else {
			while (*p && *p != ',') p++;
		}
	}
	return 0;
}

int hw_env_net_format_urls(const char *id, char *int_url, size_t int_cap, char *vibeos_url, size_t vibeos_cap) {
	if (!hw_env_valid_ident(id, HW_ENV_ID_MAX - 1)) return -1;

	if (int_url && int_cap > 0) {
		int n = snprintf(int_url, int_cap, "https://%s.env.int.eli.gift/", id);
		if (n < 0 || (size_t)n >= int_cap) return -1;
	}
	if (vibeos_url && vibeos_cap > 0) {
		int n = snprintf(vibeos_url, vibeos_cap, "https://vibeos.fracit.al/env/%s", id);
		if (n < 0 || (size_t)n >= vibeos_cap) return -1;
	}
	return 0;
}

int hw_env_net_assign_slot(int slot, hw_env_record *rec) {
	if (!rec) return -1;
	if (slot < HW_ENV_SLOT_MIN || slot > HW_ENV_SLOT_MAX) return -1;

	rec->slot = slot;
	int n = snprintf(rec->private_ip, sizeof(rec->private_ip), "127.0.10.%d", slot);
	if (n < 0 || (size_t)n >= sizeof(rec->private_ip)) return -1;

	rec->ssh_port = (uint16_t)(HW_ENV_SSH_PORT_0 + slot);
	rec->dev_port = (uint16_t)(HW_ENV_DEV_PORT_0 + slot);

	if (rec->node_id[0] == '\0') default_node_id(rec);

	if (rec->id[0] != '\0') {
		if (hw_env_net_format_urls(rec->id, rec->int_url, sizeof(rec->int_url), rec->vibeos_url,
		                           sizeof(rec->vibeos_url)) != 0) {
			return -1;
		}
	}
	return 0;
}

int hw_env_net_is_fleet_guest_ip(const char *ip) {
	static const char prefix[] = "172.16.5.";
	const size_t plen = sizeof(prefix) - 1;
	if (!ip || strncmp(ip, prefix, plen) != 0) return 0;

	const char *end = NULL;
	int val = parse_octet(ip + plen, &end);
	if (val < 0 || !end || *end != '\0') return 0;

	const char *override = getenv("HOLYWISP_ENV_FLEET_OCTETS");
	if (override && override[0]) return env_octet_list_contains(override, val);

	size_t count = sizeof(DEFAULT_FLEET_GUEST_OCTETS) / sizeof(DEFAULT_FLEET_GUEST_OCTETS[0]);
	for (size_t i = 0; i < count; i++) {
		if (DEFAULT_FLEET_GUEST_OCTETS[i] == val) return 1;
	}
	return 0;
}
