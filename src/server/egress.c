/*
 * Egress policy: which remote addresses a stream may be opened to. Default deny for anything that
 * is not a public unicast address, so a Wisp server on a LAN does not become a door into it.
 */
#include "holywisp/hw.h"

#include "internal.h"

#include <string.h>

#include <netinet/in.h>

static inline uint32_t load_be32_local(const void *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap32(v);
#else
	return v;
#endif
}

static inline uint64_t load_be64_local(const void *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap64(v);
#else
	return v;
#endif
}

// First-octet fast-path LUT matching classify_v4() in src/common/net.c identically:
//   0: unconditionally HW_ADDR_PUBLIC
//   1: HW_ADDR_UNSPECIFIED (0/8)
//   2: HW_ADDR_LOOPBACK (127/8)
//   3: HW_ADDR_PRIVATE (10/8)
//   4: HW_ADDR_MULTICAST (224..239)
//   5: HW_ADDR_RESERVED (240..254)
//   6: inspect full address (100, 169, 172, 192, 198, 203, 255)
static const uint8_t V4_B0_LUT[256] = {
    [0] = 1,   [10] = 3,  [100] = 6, [127] = 2, [169] = 6, [172] = 6, [192] = 6, [198] = 6, [203] = 6,
    [224] = 4, [225] = 4, [226] = 4, [227] = 4, [228] = 4, [229] = 4, [230] = 4, [231] = 4, [232] = 4,
    [233] = 4, [234] = 4, [235] = 4, [236] = 4, [237] = 4, [238] = 4, [239] = 4, [240] = 5, [241] = 5,
    [242] = 5, [243] = 5, [244] = 5, [245] = 5, [246] = 5, [247] = 5, [248] = 5, [249] = 5, [250] = 5,
    [251] = 5, [252] = 5, [253] = 5, [254] = 5, [255] = 6,
};

static inline enum hw_addr_class classify_v4_fast(uint32_t a) {
	uint8_t b0 = (uint8_t)(a >> 24);
	uint8_t tag = V4_B0_LUT[b0];
	if (HW_LIKELY(tag == 0)) return HW_ADDR_PUBLIC;
	switch (tag) {
	case 1:
		return HW_ADDR_UNSPECIFIED;
	case 2:
		return HW_ADDR_LOOPBACK;
	case 3:
		return HW_ADDR_PRIVATE;
	case 4:
		return HW_ADDR_MULTICAST;
	case 5:
		return HW_ADDR_RESERVED;
	default:
		break;
	}
	uint8_t b1 = (uint8_t)(a >> 16), b2 = (uint8_t)(a >> 8);
	if (b0 == 255) return a == 0xFFFFFFFFu ? HW_ADDR_MULTICAST : HW_ADDR_RESERVED;
	// Cloud metadata (IMDS) endpoints are always reserved.
	if (a == 0xA9FEA9FEu || a == 0xA9FEAA02u || a == 0x646464C8u) return HW_ADDR_RESERVED;
	if (b0 == 172) return (b1 & 0xF0u) == 16u ? HW_ADDR_PRIVATE : HW_ADDR_PUBLIC;
	if (b0 == 192) {
		if (b1 == 168) return HW_ADDR_PRIVATE;
		if ((b1 == 0 && (b2 == 0 || b2 == 2)) || (b1 == 88 && b2 == 99)) return HW_ADDR_RESERVED;
		return HW_ADDR_PUBLIC;
	}
	if (b0 == 100) return (b1 & 0xC0u) == 64u ? HW_ADDR_PRIVATE : HW_ADDR_PUBLIC;
	if (b0 == 169) return b1 == 254 ? HW_ADDR_LINK_LOCAL : HW_ADDR_PUBLIC;
	if (b0 == 198) {
		if (b1 == 18 || b1 == 19 || (b1 == 51 && b2 == 100)) return HW_ADDR_RESERVED;
		return HW_ADDR_PUBLIC;
	}
	// b0 == 203
	return (b1 == 0 && b2 == 113) ? HW_ADDR_RESERVED : HW_ADDR_PUBLIC;
}

static inline enum hw_addr_class classify_wrapped_fast(uint32_t v4) {
	enum hw_addr_class c = classify_v4_fast(v4);
	return c == HW_ADDR_PUBLIC ? HW_ADDR_RESERVED : c;
}

static inline enum hw_addr_class classify_v6_fast(const uint8_t *a) {
	uint64_t hi = load_be64_local(a);
	uint64_t lo = load_be64_local(a + 8);
	// Common fast path: global unicast 2000::/3 without ISATAP or special prefixes.
	if (HW_LIKELY(((hi >> 56) & 0xe0u) == 0x20u)) {
		if (HW_UNLIKELY(((lo >> 32) & 0xfdffffffu) == 0x00005efeu)) {
			return classify_wrapped_fast((uint32_t)lo);
		}
		if (HW_UNLIKELY((hi >> 48) == 0x2002u)) return classify_wrapped_fast((uint32_t)(hi >> 16));
		if (HW_UNLIKELY((hi >> 41) == 0x100080u)) return HW_ADDR_RESERVED;   // 2001::/23
		if (HW_UNLIKELY((hi >> 32) == 0x20010db8u)) return HW_ADDR_RESERVED; // 2001:db8::/32
		if (HW_UNLIKELY((hi >> 44) == 0x3fff0u)) return HW_ADDR_RESERVED;    // 3fff::/20
		return HW_ADDR_PUBLIC;
	}
	uint32_t lo_hi = (uint32_t)(lo >> 32);
	if (hi == 0) {
		if ((lo >> 8) == 0) return (lo & 0xffu) == 1u ? HW_ADDR_LOOPBACK : HW_ADDR_UNSPECIFIED;
		if (lo_hi == 0x0000ffffu) return classify_v4_fast((uint32_t)lo);
		if (lo_hi == 0 || lo_hi == 0xffff0000u) return classify_wrapped_fast((uint32_t)lo);
	} else if (hi == 0x0064ff9b00000000ULL && lo_hi == 0) {
		return classify_wrapped_fast((uint32_t)lo);
	}
	if ((hi >> 56) == 0xffu) return HW_ADDR_MULTICAST;
	if ((lo_hi & 0xfdffffffu) == 0x00005efeu) return classify_wrapped_fast((uint32_t)lo);
	if (HW_UNLIKELY((hi == 0xfd000ec200000000ULL && lo == 0x0000000000000254ULL) ||
	                (hi == 0xfe80000000000000ULL && lo == 0x00000000a9fea9feULL))) {
		return HW_ADDR_RESERVED;
	}
	if (((hi >> 56) & 0xfeu) == 0xfcu) return HW_ADDR_PRIVATE;
	if (((hi >> 48) & 0xffc0u) == 0xfe80u) return HW_ADDR_LINK_LOCAL;
	return HW_ADDR_RESERVED;
}

int egress_allowed(const hw_server_config *cfg, const struct sockaddr *sa, enum hw_addr_class *why) {
	enum hw_addr_class c;
	if (HW_LIKELY(sa->sa_family == AF_INET)) {
		c = classify_v4_fast(load_be32_local(&((const struct sockaddr_in *)sa)->sin_addr));
	} else if (sa->sa_family == AF_INET6) {
		c = classify_v6_fast(((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr);
	} else {
		c = HW_ADDR_RESERVED;
	}
	if (why) *why = c;
	if (HW_LIKELY(c == HW_ADDR_PUBLIC)) return 0;
	switch (c) {
	case HW_ADDR_LOOPBACK:
		return cfg->allow_loopback ? 0 : -1;
	case HW_ADDR_PRIVATE:
		return cfg->allow_private ? 0 : -1;
	case HW_ADDR_LINK_LOCAL:
		return cfg->allow_link_local ? 0 : -1;
	case HW_ADDR_PUBLIC:
	case HW_ADDR_UNSPECIFIED:
	case HW_ADDR_MULTICAST:
	case HW_ADDR_RESERVED:
		return -1;
	}
	return -1;
}
