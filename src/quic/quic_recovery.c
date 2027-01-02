/*
 * src/quic/quic_recovery.c - RFC 9002's arithmetic: the RTT estimator, NewReno congestion
 * control with its recovery period and persistent congestion, the undoing of a recovery period
 * whose every loss proved spurious, the pacer (section 7.7), and the ring of sent packets loss
 * detection walks. BBR replaces NewReno's window where the connection asks for it: delivery
 * rate samples, the bandwidth and min-RTT model, and the pacing rate and window it sets, in
 * version 1 or (bbr2) with version 3's response to loss. The decisions that need the
 * connection (which packets are lost, what to send again, the adaptive loss thresholds) are quic.c's.
 */
#include "quic_internal.h"

#include <stdlib.h>
#include <string.h>

// ---- RTT (section 5) -----------------------------------------------------------------------

void hw_qc_rtt_init(hw_qc_rtt *r) {
	memset(r, 0, sizeof(*r));
	r->smoothed = HW_QC_INITIAL_RTT_US;
	r->var = HW_QC_INITIAL_RTT_US / 2;
}

void hw_qc_rtt_sample(hw_qc_rtt *r, uint64_t latest, uint64_t ack_delay, uint64_t now) {
	r->latest = latest;
	if (!r->has_sample) {
		r->has_sample = 1;
		r->first_sample_time = now;
		r->min = latest;
		r->smoothed = latest;
		r->var = latest / 2;
		return;
	}
	if (latest < r->min) r->min = latest;
	// The ack delay comes off only when that does not take the sample under min_rtt.
	uint64_t adjusted = latest;
	if (latest >= r->min + ack_delay) adjusted = latest - ack_delay;
	uint64_t diff = r->smoothed > adjusted ? r->smoothed - adjusted : adjusted - r->smoothed;
	r->var = (3 * r->var + diff) / 4;
	r->smoothed = (7 * r->smoothed + adjusted) / 8;
}

uint64_t hw_qc_rtt_pto(const hw_qc_rtt *r) {
	return r->smoothed + HW_MAX(4 * r->var, (uint64_t)HW_QC_GRANULARITY_US);
}

uint64_t hw_qc_rtt_loss_delay(const hw_qc_rtt *r, unsigned shift) {
	uint64_t d = HW_MAX(r->latest, r->smoothed);
	d += d >> shift;
	return HW_MAX(d, (uint64_t)HW_QC_GRANULARITY_US);
}

// ---- NewReno (section 7, appendix B) -------------------------------------------------------

#define CC_CWND_MAX (256ull << 20) // a bound so that nothing overflows; far past any real window

static uint64_t cc_min_window(const hw_qc_cc *c) {
	return 2 * c->mds;
}

void hw_qc_cc_init(hw_qc_cc *c, uint64_t mds, uint64_t now) {
	memset(c, 0, sizeof(*c));
	c->mds = mds;
	c->cwnd = HW_MIN(10 * mds, HW_MAX(14720u, 2 * mds));
	c->ssthresh = UINT64_MAX;
	c->tokens = c->cwnd;
	c->last_refill = now;
	c->tick_us = HW_QC_GRANULARITY_US;
}

void hw_qc_cc_on_sent(hw_qc_cc *c, uint64_t bytes) {
	c->in_flight += bytes;
	if (c->in_flight >= c->cwnd) c->b.cwnd_limited_round = 1;
}

void hw_qc_cc_remove(hw_qc_cc *c, uint64_t bytes) {
	c->in_flight = c->in_flight > bytes ? c->in_flight - bytes : 0;
}

void hw_qc_cc_on_acked(hw_qc_cc *c, uint64_t bytes, uint64_t time_sent, int limited) {
	hw_qc_cc_remove(c, bytes);
	if (c->bbr) {
		c->rs.acked += bytes; // the window moves in hw_qc_cc_on_ack_done
		return;
	}
	if (limited) return;
	if (c->in_recovery_valid && time_sent <= c->recovery_start) return;
	if (c->cwnd >= CC_CWND_MAX) return;
	if (c->cwnd < c->ssthresh) {
		c->cwnd += bytes;
		c->pacer_fast = 0;
		return;
	}
	// Congestion avoidance: one datagram per window acknowledged.
	c->ca_acked += bytes;
	if (c->ca_acked >= c->cwnd) {
		c->ca_acked -= c->cwnd;
		c->cwnd += c->mds;
		c->pacer_fast = 0;
	}
}

static void bbr2_on_loss_batch(hw_qc_cc *c, uint64_t now);

void hw_qc_cc_congestion_event(hw_qc_cc *c, uint64_t time_sent, uint64_t nlost, uint64_t now) {
	c->rs.lost += nlost;
	if (c->in_recovery_valid && time_sent <= c->recovery_start) {
		c->undo_lost += nlost;
		if (c->b.v2) bbr2_on_loss_batch(c, now);
		return;
	}
	c->epoch++;
	c->undo_cwnd = c->cwnd;
	c->undo_ssthresh = c->ssthresh;
	c->undo_lost = nlost;
	c->undo_ok = 1;
	c->in_recovery_valid = 1;
	c->recovery_start = now;
	// BBR does not take a loss for congestion: its model is the delivery rate, which random
	// loss does not move (the reason it is here: NewReno halved its window on every one of a
	// path's 0.3% and ran at a tenth of the same path's TCP). bbr2 takes a loss rate over 2%
	// for one, and bounds what it keeps in flight to where that began.
	if (c->b.v2) {
		c->b.undo_inflight_hi = c->b.inflight_hi;
		bbr2_on_loss_batch(c, now);
	}
	if (c->bbr) return;
	c->ssthresh = HW_MAX(c->cwnd / 2, cc_min_window(c));
	c->cwnd = c->ssthresh;
	c->ca_acked = 0;
	c->pacer_fast = 0;
}

void hw_qc_cc_persistent(hw_qc_cc *c) {
	c->cwnd = c->bbr ? 4 * c->mds : cc_min_window(c);
	c->ca_acked = 0;
	c->undo_ok = 0;
	c->pacer_fast = 0;
}

// Only the current period is undone, and only when every packet it declared lost came back:
// one that never does was lost, and the reduction stands. An older period's packet proves
// nothing about the current one.
int hw_qc_cc_spurious(hw_qc_cc *c, uint16_t epoch) {
	if (!c->undo_ok || epoch != c->epoch || !c->undo_lost) return 0;
	if (--c->undo_lost) return 0;
	c->undo_ok = 0;
	c->cwnd = HW_MAX(c->cwnd, c->undo_cwnd);
	c->ssthresh = c->undo_ssthresh;
	c->in_recovery_valid = 0;
	c->ca_acked = 0;
	c->pacer_fast = 0;
	if (c->b.v2) {
		// Reordering, not loss: the bounds it set go.
		c->b.inflight_hi = HW_MAX(c->b.inflight_hi, c->b.undo_inflight_hi);
		c->b.bw_lo = c->b.inflight_lo = UINT64_MAX;
	}
	return 1;
}

// ---- Delivery rate estimation -------------------------------------------------------------

void hw_qc_rs_on_sent(hw_qc_cc *c, hw_qc_sent *s, uint64_t now) {
	if (c->in_flight == 0) c->first_sent_time = c->delivered_time = now;
	s->delivered = c->delivered;
	s->delivered_time = c->delivered_time;
	s->first_sent_time = c->first_sent_time;
	s->rs_app_limited = c->app_limited != 0;
	s->tx_in_flight = c->in_flight + s->size;
}

void hw_qc_rs_on_acked(hw_qc_cc *c, const hw_qc_sent *s, uint64_t now) {
	c->delivered += s->size;
	c->delivered_time = now;
	// The sample is the newest packet's: the one sent with the most delivered before it.
	if (!c->rs.has || s->delivered >= c->rs.prior_delivered) {
		c->rs.has = 1;
		c->rs.prior_delivered = s->delivered;
		c->rs.is_app_limited = s->rs_app_limited;
		c->rs.send_elapsed = s->time > s->first_sent_time ? s->time - s->first_sent_time : 0;
		c->rs.ack_elapsed = now > s->delivered_time ? now - s->delivered_time : 0;
		c->rs.tx_in_flight = s->tx_in_flight;
		c->first_sent_time = s->time;
	}
}

void hw_qc_cc_app_limited(hw_qc_cc *c) {
	uint64_t mark = c->delivered + c->in_flight;
	c->app_limited = mark ? mark : 1;
	if (c->in_flight == 0) c->b.idle_restart = 1;
}

// ---- BBR -----------------------------------------------------------------------------------
// Version 1 with Linux's constants: gains in 1/256, a bandwidth filter over 10 rounds, a min
// RTT that expires after 10 s and is measured again with 4 packets in flight for 200 ms.

#define BBR_UNIT              256u
#define BBR_HIGH_GAIN         739u // 2/ln(2): startup doubles the delivery rate each round
#define BBR_DRAIN_GAIN        88u  // its inverse, to empty the queue startup built
#define BBR_CWND_GAIN         512u
#define BBR_BW_ROUNDS         10u
#define BBR_MIN_RTT_US        (10ull * 1000000)
#define BBR_PROBE_RTT_US      (200ull * 1000)
#define BBR_FULL_BW_THRESH    320u // 1.25: startup goes on while the bandwidth grows this much
#define BBR_FULL_BW_CNT       3u   // in a round, for this many rounds
#define BBR_MIN_CWND_PACKETS  4u
#define BBR_PACING_MARGIN_PCT 1u // pace 1% under the estimate, so a queue does not build

#define BBR_EXTRA_ACKED_ROUNDS 5u
#define BBR_EXTRA_ACKED_MAX_US (100ull * 1000) // never more than 100 ms of the rate

static const unsigned BBR_CYCLE_GAIN[8] = {320, 192, 256, 256, 256, 256, 256, 256};

static uint64_t bbr_min_cwnd(const hw_qc_cc *c) {
	return BBR_MIN_CWND_PACKETS * c->mds;
}

// The windowed max filter: three samples, each the best of a third of the window or newer.
static void bbr_bw_reset(hw_qc_cc *c, uint64_t t, uint64_t v) {
	for (int i = 0; i < 3; i++) {
		c->b.bw_s[i] = v;
		c->b.bw_t[i] = t;
	}
}

static void bbr_bw_update(hw_qc_cc *c, uint64_t t, uint64_t v) {
	uint64_t *s = c->b.bw_s, *ts = c->b.bw_t;
	const uint64_t win = BBR_BW_ROUNDS;
	if (v >= s[0] || t - ts[2] > win) {
		bbr_bw_reset(c, t, v);
		return;
	}
	if (v >= s[1]) {
		s[1] = s[2] = v;
		ts[1] = ts[2] = t;
	} else if (v >= s[2]) {
		s[2] = v;
		ts[2] = t;
	}
	// The best expired: the second takes its place, and so on.
	uint64_t dt = t - ts[0];
	if (dt > win) {
		s[0] = s[1];
		ts[0] = ts[1];
		s[1] = s[2];
		ts[1] = ts[2];
		s[2] = v;
		ts[2] = t;
		if (t - ts[0] > win) {
			s[0] = s[1];
			ts[0] = ts[1];
			s[1] = s[2];
			ts[1] = ts[2];
		}
	} else if (ts[1] == ts[0] && dt > win / 4) {
		s[1] = s[2] = v;
		ts[1] = ts[2] = t;
	} else if (ts[2] == ts[1] && dt > win / 2) {
		s[2] = v;
		ts[2] = t;
	}
}

// bw * min_rtt * gain, in bytes; the initial window while either is unknown.
static uint64_t bbr_bdp(const hw_qc_cc *c, unsigned gain) {
	if (!c->b.bw || c->b.min_rtt == UINT64_MAX) return c->b.init_cwnd;
	uint64_t bdp = c->b.bw * c->b.min_rtt / 1000000;
	return bdp * gain / BBR_UNIT;
}

void hw_qc_cc_use_bbr(hw_qc_cc *c, uint64_t now) {
	c->bbr = 1;
	memset(&c->b, 0, sizeof(c->b));
	c->b.init_cwnd = c->cwnd;
	c->b.min_rtt = c->b.min_rtt_raw = UINT64_MAX;
	c->b.min_rtt_stamp = now;
	c->b.mode = HW_QC_BBR_STARTUP;
	c->b.pacing_gain = c->b.cwnd_gain = BBR_HIGH_GAIN;
	c->ssthresh = UINT64_MAX;
}

static void bbr_enter_probe_bw(hw_qc_cc *c, uint64_t now) {
	c->b.mode = HW_QC_BBR_PROBE_BW;
	// Any phase but the one that drains, so that flows started together do not probe together.
	unsigned r = (unsigned)((c->delivered ^ (now >> 3)) % 7u);
	c->b.cycle_idx = r == 0 ? 0 : r + 1;
	c->b.cycle_stamp = now;
}

static void bbr_update_cycle(hw_qc_cc *c, uint64_t now) {
	if (c->b.mode != HW_QC_BBR_PROBE_BW) return;
	unsigned gain = BBR_CYCLE_GAIN[c->b.cycle_idx];
	int elapsed = c->b.min_rtt != UINT64_MAX && now - c->b.cycle_stamp > c->b.min_rtt;
	int next;
	if (gain > BBR_UNIT) {
		next = elapsed && (c->rs.lost || c->in_flight >= bbr_bdp(c, gain));
	} else if (gain < BBR_UNIT) {
		next = elapsed || c->in_flight <= bbr_bdp(c, BBR_UNIT);
	} else {
		next = elapsed;
	}
	if (next) {
		c->b.cycle_idx = (c->b.cycle_idx + 1) & 7u;
		c->b.cycle_stamp = now;
	}
}

static void bbr_check_full_bw(hw_qc_cc *c) {
	if (c->b.full_bw_reached || !c->b.round_start || c->rs.is_app_limited) return;
	if (c->b.bw >= c->b.full_bw * BBR_FULL_BW_THRESH / BBR_UNIT) {
		c->b.full_bw = c->b.bw;
		c->b.full_bw_cnt = 0;
		return;
	}
	if (++c->b.full_bw_cnt >= BBR_FULL_BW_CNT) c->b.full_bw_reached = 1;
}

// ---- bbr2 ----------------------------------------------------------------------------------
// Version 1's model and machinery with version 3's answer to loss (draft-cardwell-ccwg-bbr). A
// round's loss is counted against what was in flight when the round began; more than
// BBR2_LOSS_THRESH_PCT of it, and BBR2_LOSS_MIN_PACKETS at least, is too much. Too much ends
// startup and a probe and bounds the flight (inflight_hi) to where the loss began. PROBE_BW is
// DOWN, CRUISE under that bound less a headroom, then every 2 to 3 s REFILL and UP, which raises
// the bound slowly until the loss comes back. BBR2_LOSS_ROUNDS rounds in a row of too much loss
// outside a probe cut the short-term bounds (bw_lo, inflight_lo) by beta, and the next probe
// starts from bw_lo. A loss rate under the threshold changes nothing.
// Where this is not the draft: its short-term bounds answer any loss at all, and the random 0.3%
// of the edge's long path would cut them every round. Its test is made at every loss, over the
// loss since that packet was sent, and a test made at a loss always counts one, so random loss
// well under the threshold crossed it every few rounds on a small window. On 40 Mbit/s, 40 ms
// and 1% random loss the draft's test kept 79% of the path, one round of too much loss 81%, and
// two rounds 95%. Startup's loss ends it only with a queue standing (bbr2_on_loss_batch), which
// the draft does not ask.
// Sharing a path, the draft is slow to make room for a newcomer. Its startup meets the queue
// another flow keeps full and ends at a sixth of the path (440 Mbit/s, 30 ms, a 5 ms queue),
// bounded there until it probes 2 to 3 s later. The flow already there cruises at its bound less
// the headroom, about the BDP, and gives up room only when it probes itself: its new bound is the
// path less what the newcomer cruises at, about 15% of the difference each time, and PROBE_RTT
// restarted its wait. The draft's short-term bounds, floored at what the round delivered, moved
// it by 3%. A newcomer had 0.13 to 0.26 of the path for 10 to 30 s. So here:
// - a probe that raised inflight_hi by more than BBR2_GAIN_PCT, and startup's bound, are
//   followed by another after BBR2_SOON_ROUNDS to twice as many rounds: a flow that found room
//   looks again while it is finding it;
// - PROBE_RTT does not restart the wait for the next probe;
// - another flow's overflow is answered as Reno answers loss: BBR2_LOSS_ROUNDS rounds in a row of
//   too much loss of packets this flow sent since it last probed, with a queue standing (the
//   round's largest RTT more than BBR2_QUEUE_PCT over the minimum), cut inflight_lo to
//   BBR2_YIELD_PCT of the flight, so that the larger flow gives up more. The cut lasts until this
//   flow's next probe. Random loss at 0.3% is not too much, and without the queue test the
//   simulator's 1% path (test_bbr2_random_loss) kept 84% where it keeps 95%.
// In the simulator (test_bbr2_fairness, --cc-fair-sweep), over 24 start times of the newcomer,
// its share in the fifth second was within 0.4 to 0.6 of the path in 15 and 14 of them on the
// two 5 ms paths (none before), in the tenth second in 21 and 12 (5 and 1). Each of the three
// changes is needed for that. All of it rests on drops shared between the flows as their
// sending is: behind a queue that drops at the instant a slot frees and ACKs that come back
// exactly on time (netem without jitter), the flow clocked by its ACKs takes every slot and the
// paced newcomer every drop, and nothing here helps it.

#define BBR2_STARTUP_GAIN      709u // 4 ln 2
#define BBR2_DRAIN_GAIN        90u  // 0.35: startup's queue drains in about a round
#define BBR2_CWND_GAIN         512u
#define BBR2_UP_CWND_GAIN      576u // 2.25
#define BBR2_UP_GAIN           320u // 1.25
#define BBR2_DOWN_GAIN         230u // 0.9
#define BBR2_LOSS_THRESH_PCT   2u
#define BBR2_LOSS_MIN_PACKETS  3u // and never fewer lost than this, so that one loss in a small window is not 2%
#define BBR2_BETA_PCT          70u
#define BBR2_HEADROOM_PCT      15u
#define BBR2_STARTUP_LOSS_EVTS 6u               // discontiguous losses in a round, with too much loss, end startup
#define BBR2_LOSS_ROUNDS       2u               // rounds in a row of too much loss that lower the short-term bounds
#define BBR2_PROBE_WAIT_US     (2ull * 1000000) // and up to a second more, at random
#define BBR2_RENO_ROUNDS_MAX   63u
#define BBR2_PROBE_RTT_US      (5ull * 1000000)
#define BBR2_GAIN_PCT          5u  // a probe that raised inflight_hi by more than this found room
#define BBR2_SOON_ROUNDS       4u  // and the next probe follows after this many rounds, up to twice as many
#define BBR2_QUEUE_PCT         5u  // a round's largest RTT this far over the minimum: a queue stands
#define BBR2_YIELD_PCT         80u // another flow's overflow leaves this much of the flight

enum {
	ACKS_INIT = 0,
	ACKS_REFILLING,
	ACKS_PROBE_STARTING,
	ACKS_PROBE_FEEDBACK,
	ACKS_PROBE_STOPPING
};

static uint64_t bbr2_rand(hw_qc_cc *c) {
	c->b.rng ^= c->b.rng << 13;
	c->b.rng ^= c->b.rng >> 7;
	c->b.rng ^= c->b.rng << 17;
	return c->b.rng;
}

static void bbr2_start_round(hw_qc_cc *c) {
	c->b.next_round_delivered = c->delivered;
}

// bw * min_rtt * gain plus the pacer's bursts, in bytes; the initial window while either is unknown.
static uint64_t bbr2_inflight(const hw_qc_cc *c, uint64_t bw, unsigned gain) {
	if (!bw || c->b.min_rtt == UINT64_MAX) return c->b.init_cwnd;
	return bw * c->b.min_rtt / 1000000 * gain / BBR_UNIT + 3 * c->mds;
}

static uint64_t bbr2_target_inflight(const hw_qc_cc *c) {
	return HW_MIN(bbr_bdp(c, BBR_UNIT), c->cwnd);
}

// Room under inflight_hi that a probe of the other flows on the path may fill.
static uint64_t bbr2_inflight_with_headroom(const hw_qc_cc *c) {
	if (c->b.inflight_hi == UINT64_MAX) return UINT64_MAX;
	uint64_t room = HW_MAX(c->mds, c->b.inflight_hi * BBR2_HEADROOM_PCT / 100);
	return c->b.inflight_hi > room + bbr_min_cwnd(c) ? c->b.inflight_hi - room : bbr_min_cwnd(c);
}

static uint64_t bbr2_probe_rtt_cwnd(const hw_qc_cc *c) {
	return HW_MAX(bbr_bdp(c, BBR_UNIT / 2), bbr_min_cwnd(c));
}

// Too much loss: more than the threshold of what was in flight, and a few packets at least.
static int bbr2_too_much_loss(const hw_qc_cc *c, uint64_t lost, uint64_t in_flight) {
	return lost >= BBR2_LOSS_MIN_PACKETS * c->mds && lost * 100 > in_flight * BBR2_LOSS_THRESH_PCT;
}

// A queue stands: the round's largest RTT is more than BBR2_QUEUE_PCT over the minimum.
static int bbr2_queue_standing(const hw_qc_cc *c) {
	return c->b.min_rtt_raw != UINT64_MAX && c->b.round_max_rtt * 100 > c->b.min_rtt_raw * (100 + BBR2_QUEUE_PCT);
}

static int bbr2_cwnd_limited(const hw_qc_cc *c) {
	return c->b.cwnd_limited || c->b.cwnd_limited_round;
}

static void bbr2_reset_lower_bounds(hw_qc_cc *c) {
	c->b.bw_lo = c->b.inflight_lo = UINT64_MAX;
}

static void bbr2_reset_full_bw(hw_qc_cc *c, uint64_t rate) {
	c->b.full_bw = rate;
	c->b.full_bw_cnt = 0;
	c->b.full_bw_now = 0;
}

static void bbr2_raise_slope(hw_qc_cc *c) {
	uint64_t growth = 1ull << c->b.probe_up_rounds; // packets this round
	if (c->b.probe_up_rounds < 30) c->b.probe_up_rounds++;
	c->b.probe_up_cnt = HW_MAX(c->cwnd / growth, c->mds);
}

// Startup is over. What it measured as ACK aggregation (bbr_update_ack_aggregation) was mostly its
// own growth, ACKs running ahead of an estimate a round behind a rate that doubles, and that is
// not room the rounds after it need.
static void bbr2_end_startup(hw_qc_cc *c, uint64_t now) {
	c->b.mode = HW_QC_BBR_DRAIN;
	c->b.extra_acked[0] = c->b.extra_acked[1] = 0;
	c->b.extra_acked_rounds = 0;
	c->b.ack_epoch_start = now;
	c->b.ack_epoch_acked = 0;
}

// DOWN after startup, a probe or PROBE_RTT. After PROBE_RTT the wait for the next probe goes on.
static void bbr2_start_down(hw_qc_cc *c, uint64_t now) {
	if (c->b.mode != HW_QC_BBR_PROBE_RTT) {
		uint64_t hi = c->b.inflight_hi, last = c->b.last_probe_hi;
		int found = hi != UINT64_MAX && (last == UINT64_MAX || hi * 100 > last * (100 + BBR2_GAIN_PCT));
		c->b.probe_rounds_max = found ? BBR2_SOON_ROUNDS + bbr2_rand(c) % BBR2_SOON_ROUNDS : UINT64_MAX;
		c->b.last_probe_hi = hi;
		c->b.probe_end_delivered = c->delivered;
		// Flows that started together should not probe together.
		c->b.rounds_since_probe = bbr2_rand(c) & 1;
		c->b.probe_wait = BBR2_PROBE_WAIT_US + bbr2_rand(c) % 1000000;
		c->b.cycle_stamp = now;
	}
	c->b.loss_in_round = 0;
	c->b.round_lost = 0;
	c->b.bw_latest = c->b.inflight_latest = 0;
	c->b.probe_up_cnt = UINT64_MAX;
	c->b.ack_phase = ACKS_PROBE_STOPPING;
	bbr2_start_round(c);
	c->b.mode = HW_QC_BBR_PROBE_BW;
	c->b.phase = HW_QC_BBR2_DOWN;
}

// The short-term bounds end where a probe begins. One still in force says the path carries less
// than the max filter remembers, so the filter takes it: the probe starts from what the path
// delivers now. (The draft lets the filter keep the old rate for two cycles, and after a drop
// in capacity every probe and every PROBE_RTT until then refilled at it: a thousand packets
// lost each time, at 440 Mbit/s halved.)
static void bbr2_end_lower_bounds(hw_qc_cc *c) {
	if (c->b.bw_lo < c->b.max_bw) {
		c->b.bw_hi[0] = 0;
		c->b.bw_hi[1] = c->b.max_bw = c->b.bw_lo;
	}
	bbr2_reset_lower_bounds(c);
}

static void bbr2_start_refill(hw_qc_cc *c) {
	bbr2_end_lower_bounds(c);
	c->b.probe_up_rounds = 0;
	c->b.probe_up_acks = 0;
	c->b.ack_phase = ACKS_REFILLING;
	bbr2_start_round(c);
	c->b.phase = HW_QC_BBR2_REFILL;
}

static void bbr2_start_up(hw_qc_cc *c, uint64_t rate) {
	c->b.ack_phase = ACKS_PROBE_STARTING;
	bbr2_start_round(c);
	bbr2_reset_full_bw(c, rate);
	c->b.phase = HW_QC_BBR2_UP;
	bbr2_raise_slope(c);
}

static void bbr2_set_inflight_hi(hw_qc_cc *c, uint64_t v) {
	c->b.inflight_hi = v;
	c->b.hi_cut_delivered = c->delivered;
}

// A probe met too much loss: the flight is bounded where the loss began.
static void bbr2_inflight_too_high(hw_qc_cc *c, uint64_t in_flight, int app_limited, uint64_t now) {
	c->b.bw_probe_samples = 0;
	if (!app_limited) bbr2_set_inflight_hi(c, HW_MAX(in_flight, bbr2_target_inflight(c) * BBR2_BETA_PCT / 100));
	if (c->b.mode == HW_QC_BBR_PROBE_BW && c->b.phase == HW_QC_BBR2_UP) bbr2_start_down(c, now);
}

void hw_qc_cc_on_lost(hw_qc_cc *c, const hw_qc_sent *s, uint64_t pn) {
	if (!c->b.v2) return;
	if (pn != c->b.last_lost_pn + 1 || !c->b.loss_events) c->b.loss_events++;
	c->b.last_lost_pn = pn;
	c->b.round_lost += s->size;
	if (s->delivered >= c->b.probe_end_delivered) c->b.round_lost_since_probe += s->size;
	if (c->b.loss_in_round || !bbr2_too_much_loss(c, c->b.round_lost, c->b.round_in_flight)) return;
	// Where the loss began: what was in flight when this packet went, less what the round lost,
	// which that flight still counted (lost, not yet known to be). The draft's estimate from the
	// loss since each packet was sent does not apply to a round's sum, and the round's first
	// loss is as often a random one, sent with less in flight: on the long lossy path every probe
	// then lowered the bound.
	c->b.loss_in_round = 1;
	c->b.pend = 1;
	c->b.pend_hi = s->tx_in_flight > c->b.round_lost ? s->tx_in_flight - c->b.round_lost : 0;
	c->b.pend_app_limited = s->rs_app_limited;
}

// After a batch of losses: startup ends on too much of it, in enough places, with a queue standing,
// and a probe stops at it. Startup's bound is where the loss began, or the path's BDP if that is
// more. The queue is what says the loss is the overflow startup looks for: a burst of loss with no
// queue behind it (a policer, a receive buffer, a radio) ended startup at the rate it had reached,
// 15 Mbit/s of a gigabit path in the simulator (test_bbr2_startup_burst), and the probes took 1.7 s
// to climb from there. Behind a buffer of less than BBR2_QUEUE_PCT of the RTT no queue shows
// either, and startup ends as version 1's does, when the bandwidth stops growing.
static void bbr2_on_loss_batch(hw_qc_cc *c, uint64_t now) {
	if (c->b.mode == HW_QC_BBR_STARTUP) {
		if (c->b.full_bw_reached || !c->b.pend || c->b.loss_events < BBR2_STARTUP_LOSS_EVTS) return;
		if (!bbr2_queue_standing(c)) return;
		c->b.pend = 0;
		c->b.full_bw_reached = 1;
		bbr2_set_inflight_hi(c, HW_MAX(bbr_bdp(c, BBR_UNIT), c->b.pend_hi));
		bbr2_end_startup(c, now);
		return;
	}
	if (!c->b.pend) return;
	c->b.pend = 0;
	if (c->b.bw_probe_samples) bbr2_inflight_too_high(c, c->b.pend_hi, c->b.pend_app_limited, now);
}

static void bbr2_check_full_bw(hw_qc_cc *c, uint64_t rate) {
	if (c->b.full_bw_now || !c->rs.has || c->rs.is_app_limited) return;
	if (rate && rate >= c->b.full_bw * BBR_FULL_BW_THRESH / BBR_UNIT) {
		bbr2_reset_full_bw(c, rate);
		return;
	}
	if (!c->b.round_start) return;
	if (++c->b.full_bw_cnt >= BBR_FULL_BW_CNT) c->b.full_bw_now = c->b.full_bw_reached = 1;
}

static void bbr2_probe_inflight_hi_upward(hw_qc_cc *c) {
	if (!bbr2_cwnd_limited(c) || c->cwnd < c->b.inflight_hi) return;
	c->b.probe_up_acks += c->rs.acked;
	if (c->b.probe_up_acks >= c->b.probe_up_cnt) {
		uint64_t cnt = c->b.probe_up_cnt;
		uint64_t delta = c->b.probe_up_acks < cnt * 2 ? 1 : c->b.probe_up_acks / cnt;
		c->b.probe_up_acks -= delta * cnt;
		c->b.inflight_hi += delta * c->mds;
	}
	if (c->b.round_start) bbr2_raise_slope(c);
}

static void bbr2_adapt_upper_bounds(hw_qc_cc *c) {
	if (!c->rs.has) return;
	if (c->b.ack_phase == ACKS_PROBE_STARTING && c->b.round_start) c->b.ack_phase = ACKS_PROBE_FEEDBACK;
	if (c->b.ack_phase == ACKS_PROBE_STOPPING && c->b.round_start) {
		// What the probe sent has been acknowledged: its samples move into the older half of
		// the filter.
		c->b.bw_probe_samples = 0;
		c->b.ack_phase = ACKS_INIT;
		if (c->b.mode == HW_QC_BBR_PROBE_BW && !c->rs.is_app_limited && c->b.bw_hi[1]) {
			c->b.bw_hi[0] = c->b.bw_hi[1];
			c->b.bw_hi[1] = 0;
		}
	}
	// In a round of too much loss the bound does not rise, nor for what was sent before the loss
	// lowered it.
	if (c->b.loss_in_round || c->b.inflight_hi == UINT64_MAX) return;
	if (c->rs.tx_in_flight > c->b.inflight_hi && c->rs.prior_delivered >= c->b.hi_cut_delivered) {
		c->b.inflight_hi = c->rs.tx_in_flight;
	}
	if (c->b.mode == HW_QC_BBR_PROBE_BW && c->b.phase == HW_QC_BBR2_UP) bbr2_probe_inflight_hi_upward(c);
}

static int bbr2_time_to_probe(hw_qc_cc *c, uint64_t now) {
	if (now - c->b.cycle_stamp > c->b.probe_wait || c->b.rounds_since_probe >= BBR2_RENO_ROUNDS_MAX ||
	    c->b.rounds_since_probe >= c->b.probe_rounds_max) {
		bbr2_start_refill(c);
		return 1;
	}
	uint64_t target = bbr2_target_inflight(c);
	// rounds_since_probe < 63 here, so (rounds + 1) * mds cannot overflow for real MTUs.
	if ((c->b.rounds_since_probe + 1) * c->mds > target) {
		bbr2_start_refill(c);
		return 1;
	}
	return 0;
}

static void bbr2_update_cycle(hw_qc_cc *c, uint64_t rate, uint64_t now) {
	if (!c->b.full_bw_reached) return;
	bbr2_adapt_upper_bounds(c);
	if (c->b.mode != HW_QC_BBR_PROBE_BW) return;
	switch (c->b.phase) {
	case HW_QC_BBR2_DOWN:
		if (bbr2_time_to_probe(c, now)) break;
		// The queue the probe built has drained, and what is in flight leaves the headroom.
		if (c->in_flight <= bbr2_inflight_with_headroom(c) && c->in_flight <= bbr2_inflight(c, c->b.max_bw, BBR_UNIT)) {
			c->b.phase = HW_QC_BBR2_CRUISE;
		}
		break;
	case HW_QC_BBR2_CRUISE:
		bbr2_time_to_probe(c, now);
		break;
	case HW_QC_BBR2_REFILL:
		// A round at the bound, so that the probe's samples measure the path, not the refilling.
		if (c->b.round_start) {
			c->b.bw_probe_samples = 1;
			bbr2_start_up(c, rate);
		}
		break;
	default:
		// UP until loss (bbr2_inflight_too_high) or a plateau not of inflight_hi's making.
		if (bbr2_cwnd_limited(c) && c->cwnd >= c->b.inflight_hi) {
			bbr2_reset_full_bw(c, rate);
		} else if (c->b.full_bw_now) {
			bbr2_start_down(c, now);
		}
		break;
	}
}

static int bbr2_probing(const hw_qc_cc *c) {
	return c->b.mode == HW_QC_BBR_STARTUP ||
	       (c->b.mode == HW_QC_BBR_PROBE_BW && (c->b.phase == HW_QC_BBR2_REFILL || c->b.phase == HW_QC_BBR2_UP));
}

// The round's signals: the best rate and delivery it saw, the max filter, and at the end of a
// round of too much loss outside a probe, the short-term bounds.
static void bbr2_update_signals(hw_qc_cc *c, uint64_t rate, uint64_t delivered) {
	c->b.loss_round_start = 0;
	if (c->rs.has) {
		c->b.bw_latest = HW_MAX(c->b.bw_latest, rate);
		c->b.inflight_latest = HW_MAX(c->b.inflight_latest, delivered);
		if (c->rs.prior_delivered >= c->b.loss_round_delivered) {
			c->b.loss_round_delivered = c->delivered;
			c->b.loss_round_start = 1;
		}
	}
	if (rate && (!c->rs.is_app_limited || rate >= c->b.max_bw)) {
		if (rate > c->b.bw_hi[1]) c->b.bw_hi[1] = rate;
		c->b.max_bw = HW_MAX(c->b.bw_hi[0], c->b.bw_hi[1]);
	}
	if (!c->b.loss_round_start) return;
	c->b.loss_rounds = c->b.loss_in_round ? c->b.loss_rounds + 1 : 0;
	if (c->b.loss_rounds >= BBR2_LOSS_ROUNDS && !bbr2_probing(c)) {
		if (c->b.bw_lo == UINT64_MAX) c->b.bw_lo = c->b.max_bw;
		if (c->b.inflight_lo == UINT64_MAX) c->b.inflight_lo = c->cwnd;
		c->b.bw_lo = HW_MAX(c->b.bw_latest, c->b.bw_lo * BBR2_BETA_PCT / 100);
		c->b.inflight_lo = HW_MAX(c->b.inflight_latest, c->b.inflight_lo * BBR2_BETA_PCT / 100);
	}
	// Another flow's overflow: the loss is of what this one sent since its own probe, and a queue
	// stands behind it.
	int overflow = !bbr2_probing(c) && bbr2_queue_standing(c) &&
	               bbr2_too_much_loss(c, c->b.round_lost_since_probe, c->b.round_in_flight);
	c->b.overflow_rounds = overflow ? c->b.overflow_rounds + 1 : 0;
	if (c->b.overflow_rounds == BBR2_LOSS_ROUNDS) {
		c->b.inflight_lo = HW_MIN(c->b.inflight_lo, c->in_flight) * BBR2_YIELD_PCT / 100;
	}
	c->b.round_lost_since_probe = 0;
	c->b.round_max_rtt = 0;
	c->b.loss_in_round = 0;
	c->b.loss_events = 0;
	c->b.round_lost = 0;
	c->b.round_in_flight = c->in_flight;
	c->b.pend = 0;
}

void hw_qc_cc_use_bbr2(hw_qc_cc *c, uint64_t now) {
	hw_qc_cc_use_bbr(c, now);
	c->b.v2 = 1;
	c->b.pacing_gain = BBR2_STARTUP_GAIN;
	c->b.cwnd_gain = BBR2_CWND_GAIN;
	c->b.inflight_hi = c->b.undo_inflight_hi = c->b.last_probe_hi = UINT64_MAX;
	c->b.probe_rounds_max = c->b.probe_end_delivered = UINT64_MAX;
	bbr2_reset_lower_bounds(c);
	c->b.probe_up_cnt = UINT64_MAX;
	c->b.rng = (now ^ 0x9e3779b97f4a7c15ull) | 1;
}

// rtt_raw is the sample as measured; the model's min RTT is never under a tick of the timers,
// which pace and probe no finer than that (at 0 a loopback window was 4 packets).
// bbr2 probes every 5 s, with half the BDP in flight rather than four packets (version 3).
static void bbr_update_min_rtt(hw_qc_cc *c, uint64_t rtt_raw, uint64_t now) {
	int expired = now > c->b.min_rtt_stamp + (c->b.v2 ? BBR2_PROBE_RTT_US : BBR_MIN_RTT_US);
	uint64_t probe_cwnd = c->b.v2 ? bbr2_probe_rtt_cwnd(c) : bbr_min_cwnd(c);
	uint64_t rtt_us = rtt_raw ? HW_MAX(rtt_raw, (uint64_t)HW_QC_GRANULARITY_US) : 0;
	if (rtt_raw && (rtt_raw < c->b.min_rtt_raw || expired)) c->b.min_rtt_raw = rtt_raw;
	if (rtt_us && (rtt_us < c->b.min_rtt || expired)) {
		c->b.min_rtt = rtt_us;
		c->b.min_rtt_stamp = now;
	}
	if (expired && !c->b.idle_restart && c->b.mode != HW_QC_BBR_PROBE_RTT) {
		c->b.mode = HW_QC_BBR_PROBE_RTT;
		c->b.prior_cwnd = HW_MAX(c->b.prior_cwnd, c->cwnd);
		c->b.probe_rtt_done = 0;
		if (c->b.v2) {
			c->b.ack_phase = ACKS_PROBE_STOPPING;
			bbr2_start_round(c);
		}
	}
	if (c->b.mode == HW_QC_BBR_PROBE_RTT) {
		// Its samples measure four packets, not the path, and so do those that span its end: the
		// connection counts as app-limited until what is in flight now is delivered, as in Linux.
		// They may raise the estimate, never replace it: after an app-limited stretch longer than
		// the filter's window one of them did, whole, and the window after the probe was twice the
		// BDP of four packets.
		uint64_t mark = c->delivered + c->in_flight;
		c->app_limited = mark ? mark : 1;
		if (!c->b.probe_rtt_done && c->in_flight <= probe_cwnd) {
			c->b.probe_rtt_done = now + BBR_PROBE_RTT_US;
			c->b.probe_rtt_round_done = 0;
			c->b.next_round_delivered = c->delivered;
		} else if (c->b.probe_rtt_done) {
			if (c->b.round_start) c->b.probe_rtt_round_done = 1;
			if (c->b.probe_rtt_round_done && now > c->b.probe_rtt_done) {
				c->b.min_rtt_stamp = now;
				c->cwnd = HW_MAX(c->cwnd, c->b.prior_cwnd);
				c->b.prior_cwnd = 0;
				if (c->b.v2) bbr2_end_lower_bounds(c);
				if (c->b.full_bw_reached && c->b.v2) {
					bbr2_start_down(c, now);
					c->b.phase = HW_QC_BBR2_CRUISE;
				} else if (c->b.full_bw_reached) {
					bbr_enter_probe_bw(c, now);
				} else {
					c->b.mode = HW_QC_BBR_STARTUP;
				}
			}
		}
	}
	if (rtt_us) c->b.idle_restart = 0;
}

static void bbr_update_ack_aggregation(hw_qc_cc *c, uint64_t acked, uint64_t now) {
	if (!acked || !c->b.bw) return;
	if (c->b.round_start && ++c->b.extra_acked_rounds >= BBR_EXTRA_ACKED_ROUNDS) {
		c->b.extra_acked_rounds = 0;
		c->b.extra_acked_idx ^= 1u;
		c->b.extra_acked[c->b.extra_acked_idx] = 0;
	}
	uint64_t expected = c->b.bw * (now - c->b.ack_epoch_start) / 1000000;
	if (c->b.ack_epoch_acked <= expected) {
		c->b.ack_epoch_acked = 0;
		c->b.ack_epoch_start = now;
		expected = 0;
	}
	c->b.ack_epoch_acked += acked;
	uint64_t extra = HW_MIN(c->b.ack_epoch_acked - expected, c->cwnd);
	if (extra > c->b.extra_acked[c->b.extra_acked_idx]) c->b.extra_acked[c->b.extra_acked_idx] = extra;
}

// The room for ACKs that come late or in clumps. Version 1 has it once startup is over; bbr2 has it
// in startup too, as version 3 does, whose window there is only twice a BDP that lags a rate
// doubling each round: with an ACK every 5 ms the sender waited at that window and reached the
// path two rounds after BBR (test_bbr2_startup_acks).
static uint64_t bbr_ack_aggregation_cwnd(const hw_qc_cc *c) {
	if (!c->b.full_bw_reached && !c->b.v2) return 0;
	uint64_t a = HW_MAX(c->b.extra_acked[0], c->b.extra_acked[1]);
	return HW_MIN(a, c->b.bw * BBR_EXTRA_ACKED_MAX_US / 1000000);
}

static void bbr2_update_gains(hw_qc_cc *c) {
	unsigned pacing = BBR_UNIT, cwnd = BBR2_CWND_GAIN;
	switch (c->b.mode) {
	case HW_QC_BBR_STARTUP:
		pacing = BBR2_STARTUP_GAIN;
		break;
	case HW_QC_BBR_DRAIN:
		pacing = BBR2_DRAIN_GAIN;
		break;
	case HW_QC_BBR_PROBE_BW:
		if (c->b.phase == HW_QC_BBR2_UP) {
			pacing = BBR2_UP_GAIN;
			cwnd = BBR2_UP_CWND_GAIN;
		} else if (c->b.phase == HW_QC_BBR2_DOWN) {
			pacing = BBR2_DOWN_GAIN;
		}
		break;
	default:
		cwnd = BBR_UNIT;
		break;
	}
	c->b.pacing_gain = pacing;
	c->b.cwnd_gain = cwnd;
}

static void bbr_update_gains(hw_qc_cc *c) {
	if (c->b.v2) {
		bbr2_update_gains(c);
		return;
	}
	switch (c->b.mode) {
	case HW_QC_BBR_STARTUP:
		c->b.pacing_gain = c->b.cwnd_gain = BBR_HIGH_GAIN;
		break;
	case HW_QC_BBR_DRAIN:
		c->b.pacing_gain = BBR_DRAIN_GAIN;
		c->b.cwnd_gain = BBR_HIGH_GAIN;
		break;
	case HW_QC_BBR_PROBE_BW:
		c->b.pacing_gain = BBR_CYCLE_GAIN[c->b.cycle_idx];
		c->b.cwnd_gain = BBR_CWND_GAIN;
		break;
	default:
		c->b.pacing_gain = c->b.cwnd_gain = BBR_UNIT;
		break;
	}
}

// bbr2's model from an ACK's sample (version 3's BBRUpdateModelAndState). delivered: the bytes
// the sample spans.
static void bbr2_update(hw_qc_cc *c, uint64_t rate, uint64_t delivered, uint64_t rtt_us, uint64_t now) {
	c->b.round_max_rtt = HW_MAX(c->b.round_max_rtt, rtt_us);
	if (c->b.round_start) {
		c->b.rounds_since_probe++;
		c->b.cwnd_limited = c->b.cwnd_limited_round;
		c->b.cwnd_limited_round = 0;
	}
	bbr2_update_signals(c, rate, delivered);
	bbr_update_ack_aggregation(c, c->rs.acked, now);
	bbr2_check_full_bw(c, rate);
	if (c->b.mode == HW_QC_BBR_STARTUP && c->b.full_bw_reached) bbr2_end_startup(c, now);
	if (c->b.mode == HW_QC_BBR_DRAIN && c->in_flight <= bbr_bdp(c, BBR_UNIT)) bbr2_start_down(c, now);
	bbr2_update_cycle(c, rate, now);
	bbr_update_min_rtt(c, rtt_us, now);
	if (c->b.loss_round_start) {
		c->b.bw_latest = rate;
		c->b.inflight_latest = delivered;
	}
	c->b.bw = HW_MIN(c->b.max_bw, c->b.bw_lo);
}

// The window within the model: inflight_hi while probing or about to, less the headroom in
// CRUISE and PROBE_RTT, inflight_lo always, never under four packets; PROBE_RTT's own limit.
static void bbr2_bound_cwnd(hw_qc_cc *c) {
	uint64_t cap = UINT64_MAX;
	if (c->b.mode == HW_QC_BBR_PROBE_BW && c->b.phase != HW_QC_BBR2_CRUISE) {
		cap = c->b.inflight_hi;
	} else if (c->b.mode == HW_QC_BBR_PROBE_RTT || c->b.mode == HW_QC_BBR_PROBE_BW) {
		cap = bbr2_inflight_with_headroom(c);
	}
	cap = HW_MAX(HW_MIN(cap, c->b.inflight_lo), bbr_min_cwnd(c));
	if (c->b.mode == HW_QC_BBR_PROBE_RTT) cap = HW_MIN(cap, bbr2_probe_rtt_cwnd(c));
	if (c->cwnd > cap) c->cwnd = cap;
}

void hw_qc_cc_on_ack_done(hw_qc_cc *c, uint64_t rtt_us, uint64_t now) {
	if (c->app_limited && c->delivered > c->app_limited) c->app_limited = 0;
	if (!c->bbr) {
		c->rs.has = 0;
		c->rs.is_app_limited = 0;
		c->rs.acked = 0;
		c->rs.lost = 0;
		return;
	}
	// The sample: bytes delivered over the longer of its send and ack intervals. One shorter
	// than the min RTT is a burst of ACKs, not the path: the RTT as measured, not the model's,
	// which is floored to a tick. Against the tick, a path shorter than one kept only the samples
	// that spanned a stall, and a loopback session ran at a fifth of its speed.
	uint64_t rate = 0, delivered = 0;
	if (c->rs.has) {
		delivered = c->delivered - c->rs.prior_delivered;
		uint64_t interval = HW_MAX(c->rs.send_elapsed, c->rs.ack_elapsed);
		uint64_t floor = c->b.min_rtt_raw != UINT64_MAX ? c->b.min_rtt_raw : rtt_us;
		if (delivered && interval && interval >= floor) rate = delivered * 1000000 / interval;
		// A round ends when a packet sent after the previous round began is acknowledged.
		c->b.round_start = 0;
		if (c->rs.prior_delivered >= c->b.next_round_delivered) {
			c->b.next_round_delivered = c->delivered;
			c->b.round_count++;
			c->b.round_start = 1;
		}
	} else {
		c->b.round_start = 0;
	}
	if (c->b.v2) {
		bbr2_update(c, rate, delivered, rtt_us, now);
	} else {
		if (rate && (!c->rs.is_app_limited || rate >= c->b.bw)) {
			bbr_bw_update(c, c->b.round_count, rate);
			c->b.bw = c->b.bw_s[0];
		}
		bbr_update_ack_aggregation(c, c->rs.acked, now);
		bbr_update_cycle(c, now);
		bbr_check_full_bw(c);
		if (c->b.mode == HW_QC_BBR_STARTUP && c->b.full_bw_reached) c->b.mode = HW_QC_BBR_DRAIN;
		if (c->b.mode == HW_QC_BBR_DRAIN && c->in_flight <= bbr_bdp(c, BBR_UNIT)) bbr_enter_probe_bw(c, now);
		bbr_update_min_rtt(c, rtt_us, now);
	}
	bbr_update_gains(c);
	// Pacing: the gain over the estimate, never lowered before startup has found the path.
	if (c->b.bw) {
		uint64_t r = c->b.bw * c->b.pacing_gain / BBR_UNIT;
		r = r / 100 * (100 - BBR_PACING_MARGIN_PCT);
		if (c->b.full_bw_reached || r > c->b.pacing_rate) c->b.pacing_rate = r;
	}
	// The window: twice the estimated BDP (startup's gain while starting), with room for the
	// bursts the pacer allows and for ACKs that arrive in clumps; it grows by what was
	// acknowledged until it reaches that.
	uint64_t target = bbr_bdp(c, c->b.cwnd_gain) + 3 * c->mds + bbr_ack_aggregation_cwnd(c);
	int up = c->b.v2 ? c->b.phase == HW_QC_BBR2_UP : c->b.cycle_idx == 0;
	if (c->b.mode == HW_QC_BBR_PROBE_BW && up) target += 2 * c->mds;
	uint64_t acked = c->rs.acked;
	if (c->b.full_bw_reached) {
		c->cwnd = HW_MIN(c->cwnd + acked, target);
	} else if (c->cwnd < target || c->delivered < c->b.init_cwnd) {
		c->cwnd += acked;
	}
	if (c->cwnd > CC_CWND_MAX) c->cwnd = CC_CWND_MAX;
	if (c->cwnd < bbr_min_cwnd(c)) c->cwnd = bbr_min_cwnd(c);
	if (c->b.v2) {
		bbr2_bound_cwnd(c);
	} else if (c->b.mode == HW_QC_BBR_PROBE_RTT && c->cwnd > bbr_min_cwnd(c)) {
		c->cwnd = bbr_min_cwnd(c);
	}
	c->pacer_fast = 0;
	c->rs.has = 0;
	c->rs.is_app_limited = 0;
	c->rs.acked = 0;
	c->rs.lost = 0;
}

// ---- Pacer (section 7.7) -------------------------------------------------------------------
// A token bucket at rate 5/4 * cwnd / smoothed_rtt (NewReno) or BBR's pacing rate, never letting
// more than the window go at once. What a burst may be depends on how late the caller's timers
// fire (tick_us): the bucket must hold what comes in over a timer's lateness, or a late timer caps
// the rate rather than smoothing it.
//
// On a millisecond's tick a burst is two ticks of the rate, at least ten datagrams: 250 KB at a
// gigabit, sent back to back. A browser's UDP receive buffer is often 208 KB (Linux's rmem_max,
// counted double), and Chrome's lost datagrams on a fast path were its receive buffer's errors,
// in runs of 50 to 340, one for each of the server's losses. On a fine tick (the listener and the
// client wait in microseconds) a burst is two ticks of the rate within two and
// HW_QC_PACER_BURST_MAX datagrams, and a sender held back waits until the bucket is a tick's worth
// short of full rather than for one datagram: a timer that fires up to a tick late then finds a
// burst and wastes none of the rate, a few datagrams per wakeup. Where a tick's worth is a whole
// burst or more (past about 1.5 Gbit/s on a tick of 100 us) it waits for one datagram, and the
// timer's lateness fills the bucket: the rate a session can be paced at is then a burst per
// wakeup, about 0.4 GB/s when wakeups are 100 us apart. Before the first RTT sample there is no
// rate to pace at, and the initial window goes as one burst (RFC 9002 7.7).

static int pacer_fine(const hw_qc_cc *c) {
	return c->tick_us < HW_QC_GRANULARITY_US;
}

static uint64_t pacer_rate(const hw_qc_cc *c, const hw_qc_rtt *r) {
	if (HW_LIKELY(c->bbr && c->b.pacing_rate)) return c->b.pacing_rate;
	uint64_t floor = pacer_fine(c) ? (c->tick_us ? c->tick_us : 1u) : (uint64_t)HW_QC_GRANULARITY_US;
	uint64_t srtt = HW_MAX(r->smoothed, floor);
	if (c->bbr) {
		// No bandwidth sample yet: the startup gain over the window and the RTT there is.
		return c->cwnd * (c->b.v2 ? BBR2_STARTUP_GAIN : BBR_HIGH_GAIN) / BBR_UNIT * 1000000 / srtt;
	}
	// bytes per second
	return (c->cwnd * 5 / 4) * 1000000 / srtt;
}

// How late a wakeup is to be expected: the tick the caller promised, or on a fine tick what it has
// been, as an RTO is the RTT and four times its deviation (here twice). The tick alone was a
// promise a busy host breaks: with the thread off the CPU for a millisecond at a time, the bucket
// held 200 us of the rate, a client sent at 60 to 75% of its pacing rate, and BBR, whose estimate
// is what was delivered, took that for the path's rate, round after round: 121 MB/s fell to 13 in
// 3 s on a path that had no limit at all (test_bbr_late_timers).
static uint64_t pacer_tick(const hw_qc_cc *c) {
	if (!pacer_fine(c)) return c->tick_us;
	return HW_MAX(c->tick_us, c->late_avg + 2 * c->late_var);
}

static uint64_t pacer_burst(const hw_qc_cc *c, const hw_qc_rtt *r, uint64_t rate, uint64_t tick) {
	uint64_t burst = rate * 2 * tick / 1000000;
	if (!pacer_fine(c) || !r->has_sample) {
		burst = HW_MAX(burst, 10 * c->mds);
	} else {
		burst = HW_MIN(burst, (uint64_t)HW_QC_PACER_BURST_MAX * c->mds);
		burst = HW_MAX(burst, 2 * c->mds);
	}
	if (burst > c->cwnd) burst = HW_MAX(c->cwnd, 2 * c->mds);
	return burst;
}

void hw_qc_pacer_set_tick(hw_qc_cc *c, uint64_t tick_us) {
	c->tick_us = tick_us ? tick_us : 1;
	c->pacer_fast = 0;
}

#define PACER_LATE_MAX_US (100ull * 1000) // a sample past this (a stopped process) counts as this

void hw_qc_pacer_on_late(hw_qc_cc *c, uint64_t late_us) {
	if (late_us > PACER_LATE_MAX_US) late_us = PACER_LATE_MAX_US;
	uint64_t diff = late_us > c->late_avg ? late_us - c->late_avg : c->late_avg - late_us;
	c->late_var = (3 * c->late_var + diff) / 4;
	c->late_avg = (7 * c->late_avg + late_us) / 8;
	c->pacer_fast = 0;
}

uint64_t hw_qc_pacer_next(hw_qc_cc *c, const hw_qc_rtt *r, uint64_t now) {
	// Within the same timestamp burst with unchanged pacing parameters, tokens only decrease and
	// were already clamped to burst when now was first seen.
	if (HW_LIKELY(c->pacer_fast && now == c->last_refill && c->tokens >= c->mds)) return now;
	uint64_t rate = pacer_rate(c, r);
	uint64_t tick = pacer_tick(c);
	uint64_t burst = pacer_burst(c, r, rate, tick);
	if (now > c->last_refill) {
		uint64_t add = (now - c->last_refill) * rate / 1000000;
		if (add) {
			c->tokens = HW_MIN(c->tokens + add, burst);
			c->last_refill = now;
		}
	} else if (now < c->last_refill) {
		c->last_refill = now;
	}
	if (c->tokens > burst) c->tokens = burst;
	if (c->tokens >= c->mds) {
		c->pacer_fast = 1;
		return now;
	}
	c->pacer_fast = 0;
	uint64_t want = c->mds;
	if (pacer_fine(c) && r->has_sample) {
		// A tick short of full: a wakeup that is a tick late finds the bucket full, never past it.
		uint64_t late = rate * tick / 1000000;
		want = burst > late + c->mds ? burst - late : c->mds;
	}
	uint64_t wait = (want - c->tokens) * 1000000 / (rate ? rate : 1) + 1;
	return c->last_refill + wait;
}

void hw_qc_pacer_on_sent(hw_qc_cc *c, uint64_t bytes) {
	c->tokens = c->tokens > bytes ? c->tokens - bytes : 0;
}

// ---- Sent packet ring ----------------------------------------------------------------------

void hw_qc_ring_init(hw_qc_ring *r) {
	memset(r, 0, sizeof(*r));
}

void hw_qc_ring_clear(hw_qc_ring *r) {
	free(r->pk);
	free(r->fr);
	uint64_t next = r->next;
	memset(r, 0, sizeof(*r));
	r->base = r->next = next;
}

int hw_qc_ring_grow(hw_qc_ring *r, size_t nframes) {
	if (r->next - r->base + 1 > r->pcap) {
		size_t cap = r->pcap ? r->pcap * 2 : 64;
		hw_qc_sent *pk = malloc(cap * sizeof(*pk));
		if (!pk) return -1;
		size_t count = (size_t)(r->next - r->base);
		if (count > 0) {
			size_t old_mask = r->pcap - 1;
			size_t new_mask = cap - 1;
			size_t src = (size_t)(r->base & old_mask);
			size_t dst = (size_t)(r->base & new_mask);
			size_t rem = count;
			while (rem > 0) {
				size_t s_chunk = HW_MIN(rem, r->pcap - src);
				size_t d_chunk = HW_MIN(s_chunk, cap - dst);
				memcpy(pk + dst, r->pk + src, d_chunk * sizeof(*pk));
				rem -= d_chunk;
				src = (src + d_chunk) & old_mask;
				dst = (dst + d_chunk) & new_mask;
			}
		}
		free(r->pk);
		r->pk = pk;
		r->pcap = cap;
	}
	if (r->fhead - r->ftail + nframes > r->fcap) {
		size_t cap = r->fcap ? r->fcap : 256;
		while (cap < r->fhead - r->ftail + nframes) cap *= 2;
		hw_qc_frec *fr = malloc(cap * sizeof(*fr));
		if (!fr) return -1;
		size_t count = (size_t)(r->fhead - r->ftail);
		if (count > 0) {
			size_t old_mask = r->fcap - 1;
			size_t new_mask = cap - 1;
			size_t src = (size_t)(r->ftail & old_mask);
			size_t dst = (size_t)(r->ftail & new_mask);
			size_t rem = count;
			while (rem > 0) {
				size_t s_chunk = HW_MIN(rem, r->fcap - src);
				size_t d_chunk = HW_MIN(s_chunk, cap - dst);
				memcpy(fr + dst, r->fr + src, d_chunk * sizeof(*fr));
				rem -= d_chunk;
				src = (src + d_chunk) & old_mask;
				dst = (dst + d_chunk) & new_mask;
			}
		}
		free(r->fr);
		r->fr = fr;
		r->fcap = cap;
	}
	return 0;
}

void hw_qc_ring_trim(hw_qc_ring *r, uint64_t keep_since) {
	uint64_t base = r->base, next = r->next;
	if (base >= next) return;
	const hw_qc_sent *pk = r->pk;
	size_t mask = r->pcap - 1;
	while (base < next) {
		const hw_qc_sent *s = &pk[base & mask];
		uint8_t flags = s->flags;
		if (HW_LIKELY(flags & HW_QC_SENT_ACKED)) {
			base++;
			continue;
		}
		// A packet nothing waits for (ACK-only, not in flight) may be forgotten once the ring
		// is long: the peer never has to acknowledge those.
		if (!((flags & HW_QC_SENT_LOST) && s->time < keep_since) &&
		    ((flags & HW_QC_SENT_IN_FLIGHT) || next - base <= HW_QC_SENT_RING_MAX)) {
			break;
		}
		base++;
	}
	if (base != r->base) {
		r->base = base;
		r->ftail = base < next ? pk[base & mask].frame0 : r->fhead;
	}
}
