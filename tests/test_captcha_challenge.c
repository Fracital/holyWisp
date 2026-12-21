/*
 * tests/test_captcha_challenge.c - unit tests for captcha challenge families, envelope,
 * anti-scraping signed image references, adaptive difficulty, and constant-time verification
 * (src/apps/captcha_challenge.{h,c}).
 */
#include "holywisp/sha256.h"

#include "apps/captcha_challenge.h"
#include "test.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int64_t g_fake_now = 1700000000LL;

static int64_t fake_clock(void *ud) {
	(void)ud;
	return g_fake_now;
}

static hw_captcha_store *make_store(void) {
	static const uint8_t secret[] = "test-captcha-secret-key-32-bytes!";
	hw_captcha_store_config cfg;
	hw_captcha_store_config_default(&cfg);
	cfg.secret = secret;
	cfg.secret_len = sizeof(secret) - 1;
	cfg.clock_sec = fake_clock;
	hw_captcha_store *st = hw_captcha_store_create(&cfg);
	CHECK(st != NULL, "hw_captcha_store_create failed");
	return st;
}

// Derive the exact ground truth from the server-only render spec (never from payload).
static void derive_truth(const hw_captcha_challenge *ch, hw_captcha_answer *out) {
	memset(out, 0, sizeof(*out));
	if (ch->family == HW_CAPTCHA_FAMILY_SEQUENCE) {
		for (uint8_t s = 0; s < ch->render.sequence_len; s++) {
			uint8_t want = ch->render.sequence_shapes[s];
			for (uint8_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
				if (ch->render.tile_classes[i] == want) {
					out->indices[out->count++] = i;
					break;
				}
			}
		}
		return;
	}
	for (uint8_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
		if (ch->render.tile_classes[i] == ch->render.target_shape) {
			out->indices[out->count++] = i;
		}
	}
}

static uint64_t solve_pow(const char *ray_id, const char *nonce, uint32_t bits) {
	char msg[128];
	uint8_t digest[HW_SHA256_LEN];
	uint32_t full_bytes = bits / 8u;
	uint32_t rem_bits = bits % 8u;
	uint8_t mask = rem_bits > 0 ? (uint8_t)(0xffu << (8u - rem_bits)) : 0;

	for (uint64_t counter = 0; counter < 5000000ULL; counter++) {
		int n = snprintf(msg, sizeof(msg), "%s:%s:%llu", ray_id, nonce, (unsigned long long)counter);
		hw_sha256(msg, (size_t)n, digest);
		int ok = 1;
		for (uint32_t i = 0; i < full_bytes; i++) {
			if (digest[i] != 0) {
				ok = 0;
				break;
			}
		}
		if (ok && rem_bits > 0 && (digest[full_bytes] & mask) != 0) ok = 0;
		if (ok) return counter;
	}
	CHECK(0, "failed to solve PoW in 5M iterations");
	return 0;
}

static void test_all_families_accept_and_reject(void) {
	g_fake_now = 1700000000LL;
	hw_captcha_store *st = make_store();

	// 1. grid-select across match counts 0..9 (including 0-match and 9-match), plus unordered clicks.
	for (uint32_t m = 0; m <= HW_CAPTCHA_GRID_TILES; m++) {
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_GRID_SELECT;
		opts.has_match_count = 1;
		opts.match_count = m;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		CHECK_EQ(ch.payload.expected_count, m);
		CHECK_EQ(ch.payload.ordered, 0);
		CHECK_EQ(ch.expires_at - ch.created_at, HW_CAPTCHA_DEFAULT_TTL_S);

		hw_captcha_answer truth;
		derive_truth(&ch, &truth);
		CHECK_EQ(truth.count, m);

		// Reverse the order to prove grid-select is order-independent.
		hw_captcha_answer reversed = truth;
		for (size_t i = 0; i < reversed.count / 2; i++) {
			uint8_t tmp = reversed.indices[i];
			reversed.indices[i] = reversed.indices[reversed.count - 1 - i];
			reversed.indices[reversed.count - 1 - i] = tmp;
		}

		// First submit a wrong answer.
		hw_captcha_answer wrong = {0};
		if (m == 0) {
			wrong.indices[0] = 0;
			wrong.count = 1;
		} else {
			wrong.count = 0;
		}
		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &wrong, NULL, &res), -1);
		CHECK_EQ(res.accepted, 0);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_WRONG_ANSWER);
		CHECK_EQ(res.attempts_used, 1u);
		CHECK_EQ(res.attempts_remaining, 2u);

		// Now submit the valid (reversed) answer.
		CHECK_EQ(hw_captcha_verify(&ch, &reversed, NULL, &res), 0);
		CHECK_EQ(res.accepted, 1);
		CHECK_EQ(res.reason, HW_CAPTCHA_OK);
	}

	// 2. dot-target: 1 target among 8 similar decoys.
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_DOT_TARGET;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		CHECK_EQ(ch.payload.expected_count, 1u);
		hw_captcha_answer truth;
		derive_truth(&ch, &truth);
		CHECK_EQ(truth.count, 1u);

		hw_captcha_answer wrong = {.indices = {(uint8_t)((truth.indices[0] + 1u) % 9u)}, .count = 1};
		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &wrong, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_WRONG_ANSWER);

		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), 0);
		CHECK_EQ(res.accepted, 1);
		CHECK_EQ(res.reason, HW_CAPTCHA_OK);
	}

	// 3. odd-one-out: 1 differing tile among 8 uniform tiles.
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_ODD_ONE_OUT;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		CHECK_EQ(ch.payload.expected_count, 1u);
		CHECK_STR(ch.payload.query, "Select the tile that differs");
		hw_captcha_answer truth;
		derive_truth(&ch, &truth);
		CHECK_EQ(truth.count, 1u);

		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), 0);
		CHECK_EQ(res.accepted, 1);
		CHECK_EQ(res.reason, HW_CAPTCHA_OK);
	}

	// 4. sequence: ordered 2-4 step interaction; wrong order must be rejected.
	uint32_t seq_diffs[3] = {10u, 50u, 90u};
	uint32_t expected_lens[3] = {2u, 3u, 4u};
	for (size_t k = 0; k < 3; k++) {
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_SEQUENCE;
		opts.has_difficulty = 1;
		opts.difficulty = seq_diffs[k];
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		CHECK_EQ(ch.payload.ordered, 1u);
		CHECK_EQ(ch.payload.expected_count, expected_lens[k]);

		hw_captcha_answer truth;
		derive_truth(&ch, &truth);
		CHECK_EQ(truth.count, expected_lens[k]);

		// Swap first two steps -> wrong order must fail.
		hw_captcha_answer swapped = truth;
		uint8_t tmp = swapped.indices[0];
		swapped.indices[0] = swapped.indices[1];
		swapped.indices[1] = tmp;

		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &swapped, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_WRONG_ANSWER);

		// Correct order succeeds.
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), 0);
		CHECK_EQ(res.accepted, 1);
		CHECK_EQ(res.reason, HW_CAPTCHA_OK);
	}

	hw_captcha_store_free(st);
}

static void test_expiry_replay_and_attempts(void) {
	g_fake_now = 1700001000LL;
	hw_captcha_store *st = make_store();

	// Expiry check.
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_DOT_TARGET;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		hw_captcha_answer truth;
		derive_truth(&ch, &truth);

		g_fake_now += HW_CAPTCHA_DEFAULT_TTL_S + 1;
		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), -1);
		CHECK_EQ(res.accepted, 0);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_EXPIRED);
	}

	// Replay check (one-shot, remembered even if caller replays a copied challenge struct).
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_ODD_ONE_OUT;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		hw_captcha_challenge copy = ch;
		hw_captcha_answer truth;
		derive_truth(&ch, &truth);

		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), 0);
		CHECK_EQ(res.accepted, 1);
		CHECK_EQ(hw_captcha_is_replayed(st, ch.id), 1);

		// Replaying on original struct fails.
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_REPLAY);

		// Replaying on un-mutated copy of the struct ALSO fails because store remembers solved ID.
		CHECK_EQ(hw_captcha_verify(&copy, &truth, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_REPLAY);
	}

	// Attempts exhausted check (max 3).
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_DOT_TARGET;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
		hw_captcha_answer truth;
		derive_truth(&ch, &truth);
		hw_captcha_answer wrong = {.indices = {(uint8_t)((truth.indices[0] + 1u) % 9u)}, .count = 1};

		hw_captcha_verify_result res;
		for (uint32_t i = 0; i < HW_CAPTCHA_DEFAULT_MAX_ATTEMPTS; i++) {
			CHECK_EQ(hw_captcha_verify(&ch, &wrong, NULL, &res), -1);
			CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_WRONG_ANSWER);
			CHECK_EQ(res.attempts_used, i + 1u);
		}
		CHECK_EQ(res.attempts_remaining, 0u);

		// Even the correct answer is now rejected with ATTEMPTS_EXHAUSTED.
		CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &res), -1);
		CHECK_EQ(res.accepted, 0);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED);
	}

	// Malformed answers (out-of-range index, duplicate index).
	{
		hw_captcha_issue_opts opts = {0};
		opts.family = HW_CAPTCHA_FAMILY_GRID_SELECT;
		hw_captcha_challenge ch;
		CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);

		hw_captcha_answer bad_idx = {.indices = {9}, .count = 1};
		hw_captcha_verify_result res;
		CHECK_EQ(hw_captcha_verify(&ch, &bad_idx, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_MALFORMED_ANSWER);

		hw_captcha_answer dup_idx = {.indices = {2, 2}, .count = 2};
		CHECK_EQ(hw_captcha_verify(&ch, &dup_idx, NULL, &res), -1);
		CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_MALFORMED_ANSWER);
	}

	hw_captcha_store_free(st);
}

static void test_payload_never_leaks_secrets_or_answers(void) {
	g_fake_now = 1700002000LL;
	hw_captcha_store *st = make_store();

	hw_captcha_issue_opts opts = {0};
	opts.family = HW_CAPTCHA_FAMILY_GRID_SELECT;
	opts.has_match_count = 1;
	opts.match_count = 4;
	hw_captcha_challenge ch;
	CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);

	char json[1024];
	int n = hw_captcha_payload_to_json(&ch, json, sizeof(json));
	CHECK(n > 0 && (size_t)n < sizeof(json), "payload JSON serialization failed");
	CHECK(hw_test_json_valid(json), "payload JSON is not valid JSON: %s", json);

	// Must never contain secret field names or values.
	CHECK(strstr(json, "solution") == NULL, "payload leaked solution field");
	CHECK(strstr(json, "seed") == NULL, "payload leaked seed field");
	CHECK(strstr(json, "tile_classes") == NULL, "payload leaked tile_classes");
	CHECK(strstr(json, "answer") == NULL, "payload leaked answer field");

	// Must not contain the numeric tile_seed (decimal or hex).
	char seed_dec[32];
	char seed_hex[32];
	snprintf(seed_dec, sizeof(seed_dec), "%llu", (unsigned long long)ch.render.tile_seed);
	snprintf(seed_hex, sizeof(seed_hex), "%016llx", (unsigned long long)ch.render.tile_seed);
	CHECK(strstr(json, seed_dec) == NULL, "payload leaked decimal tile_seed");
	CHECK(strstr(json, seed_hex) == NULL, "payload leaked hex tile_seed");

	// Must contain the signed image_ref and expected_count.
	CHECK(strstr(json, ch.payload.image_ref) != NULL, "payload missing image_ref");
	CHECK(strstr(json, "\"expected_count\":4") != NULL, "payload missing expected_count");

	hw_captcha_store_free(st);
}

static void test_signed_image_ref_anti_scraping(void) {
	g_fake_now = 1700003000LL;
	hw_captcha_store *st = make_store();

	hw_captcha_issue_opts opts = {0};
	opts.family = HW_CAPTCHA_FAMILY_DOT_TARGET;
	hw_captcha_challenge ch;
	CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);

	// Valid signed URL passes.
	char parsed_id[HW_CAPTCHA_ID_HEX_LEN];
	hw_captcha_reason reason = HW_CAPTCHA_REJECT_INVALID_INPUT;
	CHECK_EQ(hw_captcha_verify_image_url(st, ch.payload.image_ref, parsed_id, &reason), 0);
	CHECK_EQ(reason, HW_CAPTCHA_OK);
	CHECK_STR(parsed_id, ch.id_hex);

	// Tampered signature rejected.
	char bad_sig[HW_CAPTCHA_IMAGE_REF_MAX];
	snprintf(bad_sig, sizeof(bad_sig), "%s", ch.payload.image_ref);
	size_t len = strlen(bad_sig);
	bad_sig[len - 1] = (bad_sig[len - 1] == 'a') ? 'b' : 'a';
	CHECK_EQ(hw_captcha_verify_image_url(st, bad_sig, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_BAD_SIGNATURE);

	// Enumerated / tampered challenge ID rejected.
	char bad_id[HW_CAPTCHA_IMAGE_REF_MAX];
	snprintf(bad_id, sizeof(bad_id), "%s", ch.payload.image_ref);
	bad_id[15] = (bad_id[15] == '0') ? '1' : '0';
	CHECK_EQ(hw_captcha_verify_image_url(st, bad_id, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_BAD_SIGNATURE);

	// Unsigned static path rejected.
	char unsigned_url[128];
	snprintf(unsigned_url, sizeof(unsigned_url), "/captcha/image/%s", ch.id_hex);
	CHECK_EQ(hw_captcha_verify_image_url(st, unsigned_url, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_BAD_SIGNATURE);

	// Wrong secret store rejects the signature.
	static const uint8_t other_secret[] = "completely-different-secret-key!";
	hw_captcha_store_config ocfg;
	hw_captcha_store_config_default(&ocfg);
	ocfg.secret = other_secret;
	ocfg.secret_len = sizeof(other_secret) - 1;
	ocfg.clock_sec = fake_clock;
	hw_captcha_store *other_st = hw_captcha_store_create(&ocfg);
	CHECK(other_st != NULL, "other store create failed");
	CHECK_EQ(hw_captcha_verify_image_url(other_st, ch.payload.image_ref, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_BAD_SIGNATURE);
	hw_captcha_store_free(other_st);

	// Single-purpose: once solved, the image URL is no longer valid (replay).
	hw_captcha_answer truth;
	derive_truth(&ch, &truth);
	hw_captcha_verify_result vres;
	CHECK_EQ(hw_captcha_verify(&ch, &truth, NULL, &vres), 0);
	CHECK_EQ(hw_captcha_verify_image_url(st, ch.payload.image_ref, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_REPLAY);

	// Expired image URL rejected.
	hw_captcha_challenge ch2;
	CHECK_EQ(hw_captcha_issue(st, &opts, &ch2), 0);
	g_fake_now += HW_CAPTCHA_DEFAULT_TTL_S + 10;
	CHECK_EQ(hw_captcha_verify_image_url(st, ch2.payload.image_ref, NULL, &reason), -1);
	CHECK_EQ(reason, HW_CAPTCHA_REJECT_EXPIRED);

	hw_captcha_store_free(st);
}

static void test_adaptive_difficulty_and_client_facts(void) {
	g_fake_now = 1700004000LL;
	hw_captcha_store *st = make_store();
	const char *client = "203.0.113.42";

	uint32_t d0 = hw_captcha_difficulty_for_client(st, client);
	hw_captcha_difficulty_params p0;
	hw_captcha_difficulty_params_for(d0, &p0);

	// Simulate repeated failures -> difficulty, decoy_similarity, match_count, pow_bits rise; tile_size shrinks.
	for (int i = 0; i < 6; i++) {
		hw_captcha_record_outcome(st, client, 0);
	}
	uint32_t d1 = hw_captcha_difficulty_for_client(st, client);
	hw_captcha_difficulty_params p1;
	hw_captcha_difficulty_params_for(d1, &p1);

	CHECK(d1 > d0, "difficulty did not increase after failures (%u <= %u)", d1, d0);
	CHECK(p1.decoy_similarity > p0.decoy_similarity, "decoy_similarity did not increase");
	CHECK(p1.match_count >= p0.match_count, "match_count did not increase");
	CHECK(p1.tile_size_px < p0.tile_size_px, "tile_size_px did not shrink (%u >= %u)", p1.tile_size_px,
	      p0.tile_size_px);
	CHECK(p1.pow_bits >= p0.pow_bits, "pow_bits did not increase");

	hw_captcha_client_stats stats;
	CHECK_EQ(hw_captcha_client_stats_get(st, client, &stats), 0);
	CHECK_EQ(stats.failures, 6u);
	CHECK_EQ(stats.consecutive_failures, 6u);
	CHECK_EQ(stats.failure_rate_pct, 100u);

	// Server-derived bot score (client_reported_score is ALWAYS ignored), timing, PoW, and lockout.
	hw_captcha_issue_opts opts = {0};
	opts.family = HW_CAPTCHA_FAMILY_DOT_TARGET;
	opts.has_difficulty = 1;
	opts.difficulty = 10u; // 16-bit PoW hardened baseline
	hw_captcha_challenge ch;
	CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
	CHECK_EQ(ch.payload.pow_bits, 16u);
	CHECK(strlen(ch.payload.envelope_sig) == 64u, "envelope signature missing");
	hw_captcha_answer truth;
	derive_truth(&ch, &truth);

	hw_captcha_client_facts facts = {0};
	facts.client_key = "198.51.100.7";
	facts.check_server_bot_score = 1;
	facts.server_bot_score = 50u;    // exceeds max_bot_score (45)
	facts.client_reported_score = 0; // client claims "human" (0) — MUST be ignored!
	facts.elapsed_ms = 1200u;
	hw_captcha_verify_result res;
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &facts, &res), -1);
	CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_BOT_SCORE);

	// Too fast (inhuman solve time).
	facts.server_bot_score = 10u;
	facts.elapsed_ms = 50u; // < 150ms
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &facts, &res), -1);
	CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_TOO_FAST);

	// Valid server bot score & timing, bad PoW.
	facts.elapsed_ms = 1500u;
	facts.check_pow = 1;
	facts.pow_ray_id = "ray-0123456789ab";
	facts.pow_nonce = "0123456789abcdef";
	facts.pow_bits = 16u;
	uint64_t good_counter = solve_pow(facts.pow_ray_id, facts.pow_nonce, 16u);
	facts.pow_counter = good_counter + 1u;
	// Re-issue fresh challenge so we have attempts left.
	CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
	derive_truth(&ch, &truth);
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &facts, &res), -1);
	CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_BAD_POW);

	// Valid 16-bit PoW + valid server bot score + valid timing + valid image answer -> accepted!
	facts.pow_counter = good_counter;
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &facts, &res), 0);
	CHECK_EQ(res.accepted, 1);
	CHECK_EQ(res.reason, HW_CAPTCHA_OK);

	// Exponential backoff lockout after 10 consecutive failures for a client.
	const char *abuser = "203.0.113.99";
	for (uint32_t i = 0; i < HW_CAPTCHA_DEFAULT_LOCKOUT_FAILS; i++) {
		hw_captcha_record_outcome(st, abuser, 0);
	}
	hw_captcha_client_stats ab_stats;
	CHECK_EQ(hw_captcha_client_stats_get(st, abuser, &ab_stats), 0);
	CHECK(ab_stats.locked_until > g_fake_now, "abuser was not locked out");

	CHECK_EQ(hw_captcha_issue(st, &opts, &ch), 0);
	derive_truth(&ch, &truth);
	hw_captcha_client_facts ab_facts = {0};
	ab_facts.client_key = abuser;
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &ab_facts, &res), -1);
	CHECK_EQ(res.reason, HW_CAPTCHA_REJECT_LOCKED_OUT);

	// After lockout expires, valid solve succeeds and clears lockout.
	g_fake_now = ab_stats.locked_until + 1;
	CHECK_EQ(hw_captcha_verify(&ch, &truth, &ab_facts, &res), 0);
	CHECK_EQ(res.accepted, 1);
	CHECK_EQ(hw_captcha_client_stats_get(st, abuser, &ab_stats), 0);
	CHECK_EQ(ab_stats.locked_until, 0);

	hw_captcha_store_free(st);
}

int main(void) {
	RUN(test_all_families_accept_and_reject);
	RUN(test_expiry_replay_and_attempts);
	RUN(test_payload_never_leaks_secrets_or_answers);
	RUN(test_signed_image_ref_anti_scraping);
	RUN(test_adaptive_difficulty_and_client_facts);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
