#!/usr/bin/env bash
# bench/host_bench_game_lobby.sh
#
# Reproducible 100-lobby x 1,000-player stress benchmark runner for holyWisp
# Round 11 Track G4. Syncs bench/lobby_stress.c to host-bench (or runs locally),
# compiles with strict warnings (-O2 -Wall -Wextra -Werror) and linker malloc
# wrapping for steady-state allocation verification, runs paired rotated rounds,
# records /proc/loadavg before/after, and cleans up /tmp scratch.
#
# Usage:
#   ./bench/host_bench_game_lobby.sh [--remote host-bench] [--rounds 2] [--lobbies 100] [--players 1000]
#
# Environment overrides:
#   LOBBIES    (default: 100)
#   PLAYERS    (default: 1000)
#   TICKS      (default: 300)
#   THREADS    (default: 14)
#   MOVE_PCT   (default: 25)
#   UDP_SECS   (default: 2)
#   ROUNDS     (default: 2)     # paired rotated rounds: aoi,udp,udp,aoi for ROUNDS=2
#   CC_BIN     (default: gcc)
#   REMOTE_DIR (default: /tmp/hw-lobby-bench)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

REMOTE_HOST=""
LOBBIES="${LOBBIES:-100}"
PLAYERS="${PLAYERS:-1000}"
TICKS="${TICKS:-300}"
THREADS="${THREADS:-14}"
MOVE_PCT="${MOVE_PCT:-25}"
UDP_SECS="${UDP_SECS:-2}"
ROUNDS="${ROUNDS:-2}"
CC_BIN="${CC_BIN:-gcc}"
REMOTE_DIR="${REMOTE_DIR:-/tmp/hw-lobby-bench}"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --remote)
            REMOTE_HOST="${2:?missing host for --remote}"
            shift 2
            ;;
        --rounds)
            ROUNDS="${2:?missing value for --rounds}"
            shift 2
            ;;
        --lobbies)
            LOBBIES="${2:?missing value for --lobbies}"
            shift 2
            ;;
        --players)
            PLAYERS="${2:?missing value for --players}"
            shift 2
            ;;
        --ticks)
            TICKS="${2:?missing value for --ticks}"
            shift 2
            ;;
        --threads)
            THREADS="${2:?missing value for --threads}"
            shift 2
            ;;
        *)
            echo "usage: $0 [--remote <ssh-host>] [--rounds N] [--lobbies N] [--players N] [--ticks N] [--threads N]" >&2
            exit 2
            ;;
    esac
done

if [[ -n "$REMOTE_HOST" ]]; then
    ssh -o BatchMode=yes "$REMOTE_HOST" "mkdir -p '$REMOTE_DIR'"
    scp -q "$SCRIPT_DIR/lobby_stress.c" "$SCRIPT_DIR/host_bench_game_lobby.sh" "$REMOTE_HOST:$REMOTE_DIR/"
    cleanup_remote() {
        ssh -o BatchMode=yes "$REMOTE_HOST" "rm -rf '$REMOTE_DIR'" >/dev/null 2>&1 || true
    }
    trap cleanup_remote EXIT
    ssh -o BatchMode=yes "$REMOTE_HOST" \
        "chmod +x '$REMOTE_DIR/host_bench_game_lobby.sh' && \
         LOBBIES='$LOBBIES' PLAYERS='$PLAYERS' TICKS='$TICKS' THREADS='$THREADS' \
         MOVE_PCT='$MOVE_PCT' UDP_SECS='$UDP_SECS' ROUNDS='$ROUNDS' CC_BIN='$CC_BIN' \
         bash '$REMOTE_DIR/host_bench_game_lobby.sh'"
    exit $?
fi

WORKDIR="$(mktemp -d "/tmp/hw-lobby-run.XXXXXX")"
cleanup_local() {
    rm -rf "$WORKDIR"
}
trap cleanup_local EXIT INT TERM

SRC="$SCRIPT_DIR/lobby_stress.c"
BIN="$WORKDIR/lobby_stress"

echo "=== Environment ==="
echo "host=$(hostname)"
echo "kernel=$(uname -r)"
echo "nproc=$(nproc)"
echo "cc=$($CC_BIN --version | head -n1)"
echo "loadavg_before=$(cat /proc/loadavg)"
echo "mem_before=$(free -m | awk '/^Mem:/ {print "used="$3"MiB avail="$7"MiB total="$2"MiB"}')"
echo ""

echo "=== Compiling $SRC ==="
"$CC_BIN" -O2 -Wall -Wextra -Werror -std=c11 -D_GNU_SOURCE -pthread \
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free \
    "$SRC" -o "$BIN"
echo "compile_status=OK"
echo ""

# Paired rotated rounds: for ROUNDS=2 -> round 1 (aoi then udp), round 2 (udp then aoi)
echo "=== Paired Rotated Rounds (ROUNDS=$ROUNDS, LOBBIES=$LOBBIES, PLAYERS=$PLAYERS, TICKS=$TICKS, THREADS=$THREADS) ==="
for r in $(seq 1 "$ROUNDS"); do
    if (( r % 2 == 1 )); then
        "$BIN" --mode=aoi --lobbies="$LOBBIES" --players="$PLAYERS" --ticks="$TICKS" \
            --threads="$THREADS" --move-pct="$MOVE_PCT" --round="$r"
        "$BIN" --mode=udp --udp-secs="$UDP_SECS" --round="$r"
    else
        "$BIN" --mode=udp --udp-secs="$UDP_SECS" --round="$r"
        "$BIN" --mode=aoi --lobbies="$LOBBIES" --players="$PLAYERS" --ticks="$TICKS" \
            --threads="$THREADS" --move-pct="$MOVE_PCT" --round="$r"
    fi
done
echo ""

echo "=== Max Concurrent Lobbies Sweep ==="
"$BIN" --mode=sweep --players="$PLAYERS" --threads="$THREADS" --move-pct="$MOVE_PCT"
echo ""

echo "=== Post-Run State ==="
echo "loadavg_after=$(cat /proc/loadavg)"
echo "mem_after=$(free -m | awk '/^Mem:/ {print "used="$3"MiB avail="$7"MiB total="$2"MiB"}')"
