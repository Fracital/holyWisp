# Procedural Captcha Tile Generator

`src/apps/captcha_gen.h` and `src/apps/captcha_gen.c` implement a deterministic, dependency-free
procedural tile generator, 3x3 challenge grid composer, tile atlas packer, and PNG encoder for
holyWisp.

## Design Goals

- **Zero stored corpus**: Every tile is deterministically derived from a 64-bit seed. Storing a
  tile reference takes 8 bytes, the corpus is effectively unbounded, and external clients cannot
  enumerate or scrape a fixed dataset.
- **Zero external dependencies**: Pure C11 with no `-lm`, no `libpng`, no `zlib`, and no C++.
  All geometry uses integer and Q14 fixed-point arithmetic with a 64-entry sine lookup table.
- **Deliberately soft anti-bot rendering**: Each tile combines a directional background gradient,
  a low-alpha distractor stripe, a rotated/jittered primary shape with contrast-controlled palette
  separation, deterministic per-pixel grain, and an optional separable `[1, 2, 1] / 4` box blur
  pass (stack-allocated scratch, 3 KiB max, zero heap allocations).

## Counter-Based Seeding

`hw_captcha_gen_next_seed(gen)` derives seeds from a server secret and an atomic monotonic
counter:

```c
ctr = atomic_fetch_add_explicit(&gen->counter, 1, memory_order_relaxed);
seed = splitmix64(gen->secret ^ splitmix64(ctr));
```

Because `splitmix64` is a bijection on `uint64_t`, this generator produces $2^{64}$ unique seeds
with zero collisions and zero per-seed state, suitable for a continuous background conveyor belt.

## Object Semantics and Decoy Similarity

Each tile carries an exact ground-truth `hw_captcha_class` label (server-side only; never sent
to the client) and a `difficulty` score (`1..100`):

| Enum | Name | Visually Similar Decoys |
| --- | --- | --- |
| `HW_CAPTCHA_CLASS_CIRCLE` | `circle` | `ring`, `dot`, `arc` |
| `HW_CAPTCHA_CLASS_RING` | `ring` | `circle`, `arc`, `dot` |
| `HW_CAPTCHA_CLASS_SQUARE` | `square` | `bar`, `triangle`, `cross` |
| `HW_CAPTCHA_CLASS_TRIANGLE` | `triangle` | `square`, `arc`, `cross` |
| `HW_CAPTCHA_CLASS_CROSS` | `cross` | `bar`, `square`, `triangle` |
| `HW_CAPTCHA_CLASS_ARC` | `arc` | `ring`, `circle`, `bar` |
| `HW_CAPTCHA_CLASS_BAR` | `bar` | `cross`, `square`, `arc` |
| `HW_CAPTCHA_CLASS_DOT` | `dot` | `circle`, `ring`, `square` |

### Control Knobs

- `match_count`: `HW_CAPTCHA_MATCH_AUTO` (`-1`, picks 1..6 matches from the challenge seed) or
  an explicit `0..9` (including zero-match `0` and all-match `9`).
- `decoy_similarity` (`0..100`): probability that each non-matching tile is drawn from the
  visually similar neighbor table above rather than uniformly from the other 7 classes.
- `contrast` (`1..100`, default `70`): luminance separation between foreground shape and
  background gradient. Lower values increase difficulty.
- `noise_level` (`0..100`, default `25`): per-pixel xorshift32 grain amplitude.
- `blur_passes` (`0..3`, default `1`; set `blur_disable = 1` for crisp 0-pass output).

## API Summary

- `hw_captcha_gen_cfg_default()` — returns default configuration (`tile_size=64`, `grid_gap=2`).
- `hw_captcha_gen_init(cfg)` / `hw_captcha_gen_free(gen)` — create and destroy a generator.
- `hw_captcha_gen_next_seed(gen)` — thread-safe counter-based seed source.
- `hw_captcha_gen_tile(gen, seed, out_tile)` — render one deterministic tile. Callers may
  pre-supply `out_tile->rgba` and `out_tile->rgba_cap` to run with zero heap allocations.
- `hw_captcha_gen_tile_class(gen, seed, forced_class, out_tile)` — render a tile with a forced
  class.
- `hw_captcha_gen_challenge(gen, seed, query_class, out_challenge)` — compose a 3x3 RGBA grid
  with exact ground truth (`labels[9]`, `match_mask`, `match_count`, `match_indices[]`,
  `difficulty`).
- `hw_captcha_gen_atlas(gen, w, h, out_atlas)` — pack `w * h` counter-seeded tiles into a
  single RGBA sheet with per-tile `(seed, label, difficulty, x, y)` metadata.
- `hw_captcha_gen_png(rgba, w, h, out_png, out_len)` — dependency-free RGBA8 PNG encoder using
  IEEE 802.3 CRC-32, RFC 1950 zlib framing with Adler-32, and RFC 1951 stored deflate blocks.

## Measured Performance (`build/release`, single core)

Measured via `tests/test_captcha_gen.c` (default 64x64 tiles, 1-pass blur, 2px challenge gap):

- **Single-tile throughput**: ~13,100 tiles/sec/core (~76 us/tile), exceeding the 5,000
  tiles/sec/core floor by >2.6x.
- **3x3 challenge throughput**: ~2,270 challenges/sec/core (~439 us per 196x196 RGBA challenge).
- **1,000-tile atlas (40x25 tiles)**: `2560 x 1600 px`, `16,384,000` bytes (`15.62 MiB`) raw
  RGBA, `16,386,918` bytes (`15.63 MiB`) stored PNG.
