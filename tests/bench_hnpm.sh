#!/usr/bin/env bash
# tests/bench_hnpm.sh - Measure cold scan + warm hnpm.lock.bin parity on real v3 lockfiles.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMPDIR_B="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_B"' EXIT

cat > "$TMPDIR_B/bench.c" <<'EOF'
#define _POSIX_C_SOURCE 200809L
#include "holywisp/sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { char *p, *n, *v, *r, *i; unsigned f; } entry_t;
typedef struct {
    unsigned char ls[32], ps[32];
    char *rn, *rv;
    unsigned lv;
    entry_t *e;
    size_t c, cap;
} lock_t;

extern void hw_hnpm_lock_free(lock_t *lk);
extern int hw_hnpm_lock_load_cached(const char *l, const char *p, const char *b, lock_t *out, int *hit);

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const char *label = argv[1];
    const char *lock_path = argv[2];
    const char *bin_path = argv[3];
    lock_t lk;
    int hit = 0;

    double t0 = now_ms();
    if (hw_hnpm_lock_load_cached(lock_path, NULL, bin_path, &lk, &hit) != 0) {
        fprintf(stderr, "fail cold %s\n", label);
        return 1;
    }
    double cold_ms = now_ms() - t0;
    size_t cold_count = lk.c;
    hw_hnpm_lock_free(&lk);

    double t1 = now_ms();
    if (hw_hnpm_lock_load_cached(lock_path, NULL, bin_path, &lk, &hit) != 0 || !hit) {
        fprintf(stderr, "fail warm %s (hit=%d)\n", label, hit);
        return 1;
    }
    double warm_ms = now_ms() - t1;
    size_t warm_count = lk.c;
    hw_hnpm_lock_free(&lk);

    if (cold_count != warm_count) {
        fprintf(stderr, "parity mismatch %s: %zu != %zu\n", label, cold_count, warm_count);
        return 1;
    }
    printf("%-10s  pkgs=%4zu  cold=%.2fms  warm=%.2fms  parity=OK\n", label, cold_count, cold_ms, warm_ms);
    return 0;
}
EOF

cc -std=c11 -O2 -Wall -Wextra -Werror \
    -I"$ROOT/include" -I"$ROOT/src" \
    "$TMPDIR_B/bench.c" "$ROOT/src/npm/lock_v3.c" "$ROOT/src/common/sha256.c" \
    -o "$TMPDIR_B/bench"

for pair in \
    "powermouse:/home/dev/src/powermouse/package-lock.json" \
    "Fracital:/home/dev/src/Fracital/package-lock.json" \
    "SystemYA:/home/dev/src/SystemYA/package-lock.json"; do
    name="${pair%%:*}"
    path="${pair#*:}"
    if [[ -f "$path" ]]; then
        "$TMPDIR_B/bench" "$name" "$path" "$TMPDIR_B/$name.hnpm.lock.bin"
    else
        echo "skip $name (not found: $path)"
    fi
done
