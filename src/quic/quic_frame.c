/*
 * src/quic/quic_frame.c - QUIC frames (RFC 9000 section 19, RFC 9221 section 4): one parser for
 * every type, and the writers the connection sends with. Lengths are checked against the
 * packet; nothing here allocates or keeps state.
 */
#include "quic_internal.h"

#include <string.h>

#define GET(var)                                \
	do {                                        \
		size_t n_ = hw_qc_vget(p, end, &(var)); \
		if (!n_) return 0;                      \
		p += n_;                                \
	} while (0)

// Branchless unaligned varint decode when the caller already proved end - p >= 8.
static inline size_t qc_vget_8(const uint8_t *p, uint64_t *v) {
	uint8_t b0 = p[0];
	unsigned tag = b0 >> 6;
	uint64_t raw;
	memcpy(&raw, p, 8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	raw = __builtin_bswap64(raw);
#endif
	*v = (raw & 0x3fffffffffffffffULL) >> (64u - (8u << tag));
	return (size_t)1u << tag;
}

static inline uint8_t *qc_vput_fast(uint8_t *p, uint64_t v) {
	if (HW_LIKELY(v < 64u)) {
		*p = (uint8_t)v;
		return p + 1;
	}
	if (v < 16384u) {
		uint16_t b = __builtin_bswap16((uint16_t)(v | 0x4000u));
		memcpy(p, &b, 2);
		return p + 2;
	}
	if (v < 1073741824u) {
		uint32_t b = __builtin_bswap32((uint32_t)(v | 0x80000000u));
		memcpy(p, &b, 4);
		return p + 4;
	}
	uint64_t b = __builtin_bswap64(v | 0xc000000000000000ULL);
	memcpy(p, &b, 8);
	return p + 8;
}

static inline int qc_ack_step(uint64_t *smallest, uint64_t gap, uint64_t len) {
	if (HW_UNLIKELY(*smallest < gap + 2)) return 0;
	uint64_t largest = *smallest - gap - 2;
	if (HW_UNLIKELY(largest < len)) return 0;
	*smallest = largest - len;
	return 1;
}

size_t hw_qc_frame_parse(const uint8_t *p, const uint8_t *end, hw_qc_frame *f) {
	const uint8_t *start = p;
	if (HW_UNLIKELY(p >= end)) {
		f->type = UINT64_MAX;
		return 0;
	}
	uint64_t type = *p;
	// Fast path for STREAM frames (0x08..0x0f), the bulk of 1-RTT traffic: avoids zeroing the
	// entire 128-byte hw_qc_frame and bypasses the varint decoder for the 1-byte type.
	if (HW_LIKELY((type & 0xf8u) == 0x08u)) {
		p++;
		f->type = HW_QC_F_STREAM;
		f->fin = (int)(type & 0x01u);
		f->offset = 0;
		if (HW_LIKELY((size_t)(end - p) >= 24)) {
			p += qc_vget_8(p, &f->stream_id);
			if (type & 0x04u) p += qc_vget_8(p, &f->offset);
			if (type & 0x02u) {
				uint64_t len;
				p += qc_vget_8(p, &len);
				if (HW_UNLIKELY(len > (uint64_t)(end - p))) return 0;
				f->len = (size_t)len;
			} else {
				f->len = (size_t)(end - p);
			}
		} else {
			GET(f->stream_id);
			if (type & 0x04u) GET(f->offset);
			if (type & 0x02u) {
				uint64_t len;
				GET(len);
				if (HW_UNLIKELY(len > (uint64_t)(end - p))) return 0;
				f->len = (size_t)len;
			} else {
				f->len = (size_t)(end - p);
			}
		}
		if (HW_UNLIKELY(f->len > HW_QW_VARINT_MAX - f->offset)) return 0;
		f->data = p;
		p += f->len;
		return (size_t)(p - start);
	}
	if (HW_LIKELY(type < 0x40u)) {
		p++;
	} else {
		f->type = UINT64_MAX;
		GET(type);
	}
	f->type = type;
	switch (type) {
	case HW_QC_F_PADDING:
		while (p < end && *p == 0) p++;
		break;
	case HW_QC_F_PING:
	case HW_QC_F_HANDSHAKE_DONE:
		break;
	case HW_QC_F_ACK:
	case HW_QC_F_ACK_ECN: {
		GET(f->ack_largest);
		GET(f->ack_delay);
		GET(f->ack_count);
		GET(f->ack_first);
		if (HW_UNLIKELY(f->ack_first > f->ack_largest)) return 0;
		f->ack_ranges = p;
		if (HW_LIKELY(f->ack_count == 0)) {
			f->ack_ranges_len = 0;
		} else {
			uint64_t smallest = f->ack_largest - f->ack_first;
			uint64_t i = 0;
			// Phase 1a: 4-range (8-byte) burst for contiguous 1-byte gap/len pairs.
			while (i + 4 <= f->ack_count && (size_t)(end - p) >= 8) {
				uint64_t w;
				memcpy(&w, p, 8);
				if ((w & 0xc0c0c0c0c0c0c0c0ULL) != 0) goto ack_mixed;
				if (HW_UNLIKELY(!qc_ack_step(&smallest, p[0], p[1]) || !qc_ack_step(&smallest, p[2], p[3]) ||
				                !qc_ack_step(&smallest, p[4], p[5]) || !qc_ack_step(&smallest, p[6], p[7]))) {
					return 0;
				}
				p += 8;
				i += 4;
			}
			// Phase 1b: finish the trailing 1..3 1-byte ranges without dropping to 8B reloads.
			while (i < f->ack_count && (size_t)(end - p) >= 2 && ((p[0] | p[1]) & 0xc0u) == 0u) {
				if (HW_UNLIKELY(!qc_ack_step(&smallest, p[0], p[1]))) return 0;
				p += 2;
				i++;
			}
		ack_mixed:
			// Phase 2: branchless 8B-window decode for mixed-width ranges (no mispredicted 1B test).
			while (i < f->ack_count && (size_t)(end - p) >= 16) {
				uint64_t gap, len;
				p += qc_vget_8(p, &gap);
				p += qc_vget_8(p, &len);
				if (HW_UNLIKELY(!qc_ack_step(&smallest, gap, len))) return 0;
				i++;
			}
			while (i < f->ack_count) {
				uint64_t gap, len;
				GET(gap);
				GET(len);
				if (HW_UNLIKELY(!qc_ack_step(&smallest, gap, len))) return 0;
				i++;
			}
			f->ack_ranges_len = (size_t)(p - f->ack_ranges);
		}
		if (HW_UNLIKELY(type == HW_QC_F_ACK_ECN)) {
			uint64_t e;
			GET(e);
			GET(e);
			GET(e);
		}
		f->type = HW_QC_F_ACK;
		break;
	}
	case HW_QC_F_RESET_STREAM:
		GET(f->stream_id);
		GET(f->error);
		GET(f->value);
		if (f->value > HW_QW_VARINT_MAX) return 0;
		break;
	case HW_QC_F_STOP_SENDING:
		GET(f->stream_id);
		GET(f->error);
		break;
	case HW_QC_F_CRYPTO: {
		uint64_t len;
		if (HW_LIKELY((size_t)(end - p) >= 16)) {
			p += qc_vget_8(p, &f->offset);
			p += qc_vget_8(p, &len);
		} else {
			GET(f->offset);
			GET(len);
		}
		if (HW_UNLIKELY(len > (uint64_t)(end - p) || len > HW_QW_VARINT_MAX - f->offset)) return 0;
		f->data = p;
		f->len = (size_t)len;
		p += len;
		break;
	}
	case HW_QC_F_NEW_TOKEN: {
		uint64_t len;
		GET(len);
		if (len == 0 || len > (uint64_t)(end - p)) return 0;
		f->data = p;
		f->len = (size_t)len;
		p += len;
		break;
	}
	case HW_QC_F_MAX_DATA:
	case HW_QC_F_DATA_BLOCKED:
		GET(f->value);
		break;
	case HW_QC_F_MAX_STREAMS_BIDI:
	case HW_QC_F_MAX_STREAMS_UNI:
	case HW_QC_F_STREAMS_BLOCKED_BIDI:
	case HW_QC_F_STREAMS_BLOCKED_UNI:
		GET(f->value);
		if (f->value > HW_QC_STREAMS_MAX_VALUE) return 0;
		break;
	case HW_QC_F_MAX_STREAM_DATA:
	case HW_QC_F_STREAM_DATA_BLOCKED:
		GET(f->stream_id);
		GET(f->value);
		break;
	case HW_QC_F_NEW_CONNECTION_ID:
		GET(f->value);
		GET(f->value2);
		if (f->value2 > f->value || p >= end) return 0;
		f->len = *p++;
		if (f->len < 1 || f->len > 20 || (size_t)(end - p) < f->len + HW_QUIC_RESET_LEN) return 0;
		f->data = p;
		p += f->len;
		f->token = p;
		p += HW_QUIC_RESET_LEN;
		break;
	case HW_QC_F_RETIRE_CONNECTION_ID:
		GET(f->value);
		break;
	case HW_QC_F_PATH_CHALLENGE:
	case HW_QC_F_PATH_RESPONSE:
		if (end - p < 8) return 0;
		f->data = p;
		f->len = 8;
		p += 8;
		break;
	case HW_QC_F_CONNECTION_CLOSE:
	case HW_QC_F_CONNECTION_CLOSE_APP: {
		uint64_t len;
		GET(f->error);
		if (type == HW_QC_F_CONNECTION_CLOSE) GET(f->value);
		GET(len);
		if (len > (uint64_t)(end - p)) return 0;
		f->data = p;
		f->len = (size_t)len;
		p += len;
		break;
	}
	case HW_QC_F_DATAGRAM:
	case HW_QC_F_DATAGRAM_LEN:
		if (type == HW_QC_F_DATAGRAM_LEN) {
			uint64_t len;
			GET(len);
			if (len > (uint64_t)(end - p)) return 0;
			f->len = (size_t)len;
		} else {
			f->len = (size_t)(end - p);
		}
		f->data = p;
		p += f->len;
		f->type = HW_QC_F_DATAGRAM;
		break;
	default:
		return 0;
	}
	return (size_t)(p - start);
}

#undef GET

void hw_qc_ack_iter_init(hw_qc_ack_iter *it, const hw_qc_frame *f) {
	it->p = f->ack_ranges;
	it->end = f->ack_ranges + f->ack_ranges_len;
	it->hi = f->ack_largest;
	it->lo = f->ack_largest - f->ack_first;
	it->left = f->ack_count;
}

int hw_qc_ack_iter_next(hw_qc_ack_iter *it) {
	if (HW_UNLIKELY(!it->left)) return 0;
	const uint8_t *p = it->p;
	size_t avail = (size_t)(it->end - p);
	uint64_t gap = 0, len = 0;
	// The parser checked these decode and do not underflow.
	if (HW_LIKELY(avail >= 2 && ((p[0] | p[1]) & 0xc0u) == 0u)) {
		gap = p[0];
		len = p[1];
		p += 2;
	} else if (avail >= 16) {
		p += qc_vget_8(p, &gap);
		p += qc_vget_8(p, &len);
	} else {
		p += hw_qc_vget(p, it->end, &gap);
		p += hw_qc_vget(p, it->end, &len);
	}
	it->p = p;
	it->hi = it->lo - gap - 2;
	it->lo = it->hi - len;
	it->left--;
	return 1;
}

size_t hw_qc_put_ack(uint8_t *p, size_t room, const hw_qc_ranges *recv, uint64_t delay_field, size_t *ranges_out) {
	if (HW_UNLIKELY(!recv->n)) return 0;
	const hw_qc_range *top = &recv->r[recv->n - 1];
	uint64_t largest = top->hi - 1;
	uint64_t first = largest - top->lo;
	if (HW_LIKELY(recv->n == 1 && room >= 26)) {
		uint8_t *q = p;
		*q++ = HW_QC_F_ACK;
		q = qc_vput_fast(q, largest);
		q = qc_vput_fast(q, delay_field);
		*q++ = 0;
		q = qc_vput_fast(q, first);
		if (ranges_out) *ranges_out = 1;
		return (size_t)(q - p);
	}
	uint8_t *q = p;
	uint8_t *end = p + room;
	if (HW_LIKELY(room >= 26)) {
		*q++ = HW_QC_F_ACK;
		q = qc_vput_fast(q, largest);
		q = qc_vput_fast(q, delay_field);
	} else {
		size_t need = 1 + hw_qc_vlen(largest) + hw_qc_vlen(delay_field) + 1 + hw_qc_vlen(first);
		if (need > room) return 0;
		*q++ = HW_QC_F_ACK;
		q = qc_vput_fast(q, largest);
		q = qc_vput_fast(q, delay_field);
	}
	// Single pass: reserve the 1-byte count (at most 63 lower ranges) and fill it once done.
	uint8_t *count_p = q++;
	q = qc_vput_fast(q, first);
	size_t count = 0;
	uint64_t smallest = top->lo;
	const hw_qc_range *r = top;
	size_t max_count = recv->n - 1;
	if (max_count > 63) max_count = 63;
	if (HW_LIKELY((size_t)(end - q) >= max_count * 16)) {
		while (count < max_count) {
			r--;
			q = qc_vput_fast(q, smallest - r->hi - 1);
			q = qc_vput_fast(q, r->hi - 1 - r->lo);
			smallest = r->lo;
			count++;
		}
	} else {
		while (count < max_count) {
			r--;
			uint64_t gap = smallest - r->hi - 1;
			uint64_t len = r->hi - 1 - r->lo;
			size_t avail = (size_t)(end - q);
			if (HW_LIKELY(avail >= 16)) {
				q = qc_vput_fast(q, gap);
				q = qc_vput_fast(q, len);
			} else {
				size_t sz = hw_qc_vlen(gap) + hw_qc_vlen(len);
				if (sz > avail) break;
				q = qc_vput_fast(q, gap);
				q = qc_vput_fast(q, len);
			}
			smallest = r->lo;
			count++;
		}
	}
	*count_p = (uint8_t)count;
	if (ranges_out) *ranges_out = count + 1;
	return (size_t)(q - p);
}

size_t hw_qc_put_stream_header(uint8_t *p, size_t room, uint64_t id, uint64_t off, size_t len, int fin) {
	if (HW_UNLIKELY(room < len)) return 0;
	size_t hdr_room = room - len;
	uint8_t tag = (uint8_t)(HW_QC_F_STREAM | (off ? 0x04 : 0) | 0x02 | (fin ? 0x01 : 0));
	if (HW_UNLIKELY(hdr_room < 25)) {
		size_t need = 1 + hw_qc_vlen(id) + (off ? hw_qc_vlen(off) : 0) + hw_qc_vlen(len);
		if (need > hdr_room) return 0;
	}
	uint8_t *q = p;
	*q++ = tag;
	q = qc_vput_fast(q, id);
	if (off) q = qc_vput_fast(q, off);
	q = qc_vput_fast(q, len);
	return (size_t)(q - p);
}

size_t hw_qc_put_crypto_header(uint8_t *p, size_t room, uint64_t off, size_t len) {
	if (HW_UNLIKELY(room < len)) return 0;
	size_t hdr_room = room - len;
	if (HW_UNLIKELY(hdr_room < 17)) {
		size_t need = 1 + hw_qc_vlen(off) + hw_qc_vlen(len);
		if (need > hdr_room) return 0;
	}
	uint8_t *q = p;
	*q++ = HW_QC_F_CRYPTO;
	q = qc_vput_fast(q, off);
	q = qc_vput_fast(q, len);
	return (size_t)(q - p);
}

size_t hw_qc_put_simple(uint8_t *p, size_t room, uint64_t type, uint64_t a) {
	if (HW_UNLIKELY(room < 16)) {
		size_t need = hw_qc_vlen(type) + hw_qc_vlen(a);
		if (need > room) return 0;
	}
	uint8_t *q = qc_vput_fast(p, type);
	q = qc_vput_fast(q, a);
	return (size_t)(q - p);
}

size_t hw_qc_put_pair(uint8_t *p, size_t room, uint64_t type, uint64_t a, uint64_t b) {
	if (HW_UNLIKELY(room < 24)) {
		size_t need = hw_qc_vlen(type) + hw_qc_vlen(a) + hw_qc_vlen(b);
		if (need > room) return 0;
	}
	uint8_t *q = qc_vput_fast(p, type);
	q = qc_vput_fast(q, a);
	q = qc_vput_fast(q, b);
	return (size_t)(q - p);
}

size_t hw_qc_put_reset_stream(uint8_t *p, size_t room, uint64_t id, uint64_t err, uint64_t final_size) {
	size_t need = 1 + hw_qc_vlen(id) + hw_qc_vlen(err) + hw_qc_vlen(final_size);
	if (need > room) return 0;
	uint8_t *q = p;
	*q++ = HW_QC_F_RESET_STREAM;
	q = qc_vput_fast(q, id);
	q = qc_vput_fast(q, err);
	q = qc_vput_fast(q, final_size);
	return (size_t)(q - p);
}

size_t hw_qc_put_new_cid(uint8_t *p, size_t room, uint64_t seq, uint64_t retire_prior_to, const uint8_t *cid,
                         size_t cid_len, const uint8_t token[HW_QUIC_RESET_LEN]) {
	size_t need = 1 + hw_qc_vlen(seq) + hw_qc_vlen(retire_prior_to) + 1 + cid_len + HW_QUIC_RESET_LEN;
	if (need > room) return 0;
	uint8_t *q = p;
	*q++ = HW_QC_F_NEW_CONNECTION_ID;
	q = qc_vput_fast(q, seq);
	q = qc_vput_fast(q, retire_prior_to);
	*q++ = (uint8_t)cid_len;
	memcpy(q, cid, cid_len);
	q += cid_len;
	memcpy(q, token, HW_QUIC_RESET_LEN);
	q += HW_QUIC_RESET_LEN;
	return (size_t)(q - p);
}

size_t hw_qc_put_path(uint8_t *p, size_t room, uint64_t type, const uint8_t data[8]) {
	if (room < 9) return 0;
	p[0] = (uint8_t)type;
	memcpy(p + 1, data, 8);
	return 9;
}

size_t hw_qc_put_close(uint8_t *p, size_t room, int app, uint64_t err, uint64_t frame_type, const char *reason,
                       size_t reason_len) {
	size_t fixed = 1 + hw_qc_vlen(err) + (app ? 0 : hw_qc_vlen(frame_type));
	if (fixed + 1 > room) return 0;
	// The reason is cut to what fits; the peer gets the code either way.
	size_t max_reason = room - fixed - 1;
	if (max_reason > 63) max_reason = room - fixed - 2 < 16383 ? room - fixed - 2 : 16383;
	if (reason_len > max_reason) reason_len = max_reason;
	if (reason_len > 63 && fixed + 2 + reason_len > room) reason_len = 63;
	uint8_t *q = p;
	*q++ = app ? HW_QC_F_CONNECTION_CLOSE_APP : HW_QC_F_CONNECTION_CLOSE;
	q = qc_vput_fast(q, err);
	if (!app) q = qc_vput_fast(q, frame_type);
	q = qc_vput_fast(q, reason_len);
	if (reason_len) memcpy(q, reason, reason_len);
	q += reason_len;
	return (size_t)(q - p);
}

size_t hw_qc_put_datagram(uint8_t *p, size_t room, const uint8_t *data, size_t len) {
	size_t need = 1 + hw_qc_vlen(len) + len;
	if (need > room) return 0;
	uint8_t *q = p;
	*q++ = HW_QC_F_DATAGRAM_LEN;
	q = qc_vput_fast(q, len);
	memcpy(q, data, len);
	q += len;
	return (size_t)(q - p);
}
