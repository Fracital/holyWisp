/*
 * src/env/env_net.c - Deterministic private IP, port, and URL allocation for holyWisp envs.
 */
#include "holywisp/env.h"

#include <stdio.h>
#include <string.h>

static const int FLEET_GUEST_OCTETS[] = {
    1, 3, 6, 10, 11, 47, 62, 63, 64, 65, 206, 208, 217, 221, 222, 223, 224,
};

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

	const char *p = ip + plen;
	if (*p < '0' || *p > '9') return 0;

	int val = 0;
	int digits = 0;
	while (*p >= '0' && *p <= '9') {
		if (digits >= 3) return 0;
		val = val * 10 + (*p - '0');
		digits++;
		p++;
	}
	if (*p != '\0' || val > 255) return 0;

	size_t count = sizeof(FLEET_GUEST_OCTETS) / sizeof(FLEET_GUEST_OCTETS[0]);
	for (size_t i = 0; i < count; i++) {
		if (FLEET_GUEST_OCTETS[i] == val) return 1;
	}
	return 0;
}
