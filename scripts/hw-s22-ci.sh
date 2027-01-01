#!/bin/sh
# scripts/hw-s22-ci.sh - Cross-build static AArch64 test/bench binaries with zig cc
# (or reuse passed binaries), push to the Galaxy S22 Ultra via local adb or swerble/adb,
# run them, print pass/fail exit codes, and clean up /data/local/tmp/hw-s22-ci-*.
set -eu

HOST="${HW_S22_HOST:-swerble}"
SERIAL="${HW_S22_SERIAL:-R5CT44GP3BE}"
TARGET="${HW_S22_TARGET:-aarch64-linux-musl}"
CC_BIN="${HW_S22_CC:-zig}"
TRANSPORT="${HW_S22_TRANSPORT:-auto}"
REPO_ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
REMOTE_DIR="/data/local/tmp/hw-s22-ci-$$"
LOCAL_STAGE=""
MODE="build"
MODE_ADB=""
RUN_STARTED=0
TESTS=""
BINS=""

usage() {
	cat <<EOF
Usage: $0 [options]
  --repo-dir DIR Source repository/worktree directory (default: script parent)
  --tests LIST   Comma-separated tests to cross-build and run
                 (sha256,ws,ecc,aead,quic_wire,all; default: sha256,ws)
  --bins FILE... Reuse prebuilt static AArch64 binaries instead of building
  --host HOST    SSH host with adb attached when not local (default: $HOST)
  --serial SER   ADB device serial (default: $SERIAL)
  --target TGT   zig cc target (default: $TARGET)
  -h, --help     Show this help
EOF
}

run_with_timeout() {
	secs="$1"
	shift
	if command -v timeout >/dev/null 2>&1; then
		timeout "$secs" "$@"
	else
		"$@"
	fi
}

cleanup() {
	if [ -n "$LOCAL_STAGE" ] && [ -d "$LOCAL_STAGE" ]; then
		rm -rf "$LOCAL_STAGE"
	fi
	if [ "$RUN_STARTED" -eq 1 ]; then
		if [ "$MODE_ADB" = "local" ]; then
			run_with_timeout 5 adb -s "$SERIAL" shell "rm -rf '$REMOTE_DIR'" >/dev/null 2>&1 || true
		elif [ "$MODE_ADB" = "ssh" ]; then
			ssh -o BatchMode=yes -o ConnectTimeout=5 "$HOST" \
				"rm -rf '/tmp/hw-s22-ci-$$' && adb -s '$SERIAL' shell 'rm -rf $REMOTE_DIR' >/dev/null 2>&1" \
				>/dev/null 2>&1 || true
		fi
	fi
}
trap cleanup EXIT INT TERM

while [ $# -gt 0 ]; do
	case "$1" in
		--repo-dir)
			[ $# -ge 2 ] || { echo "error: --repo-dir requires an argument" >&2; exit 2; }
			REPO_ROOT="$2"
			shift 2
			;;
		--tests)
			[ $# -ge 2 ] || { echo "error: --tests requires an argument" >&2; exit 2; }
			MODE="build"
			TESTS="$2"
			shift 2
			;;
		--bins)
			MODE="bins"
			shift
			while [ $# -gt 0 ]; do
				case "$1" in
					-*) break ;;
					*) BINS="$BINS $1"; shift ;;
				esac
			done
			;;
		--host)
			[ $# -ge 2 ] || { echo "error: --host requires an argument" >&2; exit 2; }
			HOST="$2"
			shift 2
			;;
		--serial)
			[ $# -ge 2 ] || { echo "error: --serial requires an argument" >&2; exit 2; }
			SERIAL="$2"
			shift 2
			;;
		--target)
			[ $# -ge 2 ] || { echo "error: --target requires an argument" >&2; exit 2; }
			TARGET="$2"
			shift 2
			;;
		-h|--help)
			usage
			exit 0
			;;
		*)
			echo "error: unknown option: $1" >&2
			usage >&2
			exit 2
			;;
	esac
done

if [ ! -d "$REPO_ROOT" ]; then
	echo "error: repo dir not found: $REPO_ROOT" >&2
	exit 1
fi
REPO_ROOT="$(CDPATH= cd -- "$REPO_ROOT" && pwd)"

local_host_matches() {
	case "$1" in
		""|localhost|127.0.0.1|::1) return 0 ;;
	esac
	my_host="$(uname -n 2>/dev/null || true)"
	my_short="${my_host%%.*}"
	tgt_short="${1%%.*}"
	[ -n "$my_short" ] && [ "$my_short" = "$tgt_short" ]
}

local_adb_ready() {
	command -v adb >/dev/null 2>&1 || return 1
	out="$(run_with_timeout 5 adb devices 2>/dev/null || true)"
	printf '%s\n' "$out" | awk -v ser="$SERIAL" '
		NR > 1 && $2 == "device" && (ser == "" || $1 == ser) { found = 1; exit 0 }
		END { exit(found ? 0 : 1) }
	'
}

case "$TRANSPORT" in
	local)
		if ! local_adb_ready; then
			echo "error: local adb device '$SERIAL' is not attached in state 'device'" >&2
			exit 1
		fi
		MODE_ADB="local"
		;;
	ssh)
		if local_host_matches "$HOST"; then
			echo "error: refusing to SSH to local host '$HOST'; attach device '$SERIAL' locally" >&2
			exit 1
		fi
		MODE_ADB="ssh"
		;;
	auto)
		if local_adb_ready; then
			MODE_ADB="local"
		elif local_host_matches "$HOST"; then
			echo "error: adb device '$SERIAL' not attached locally on '$HOST'" >&2
			exit 1
		else
			MODE_ADB="ssh"
		fi
		;;
	*)
		echo "error: unknown HW_S22_TRANSPORT='$TRANSPORT' (expected auto, local, or ssh)" >&2
		exit 2
		;;
esac

[ -n "$TESTS" ] || TESTS="sha256,ws"
if [ "$TESTS" = "all" ]; then
	TESTS="sha256,ws,ecc,aead,quic_wire"
fi

LOCAL_STAGE="$(mktemp -d "${TMPDIR:-/tmp}/hw-s22-ci.XXXXXX")"
RUN_LIST=""

build_sys_linux() {
	if [ ! -f "$LOCAL_STAGE/sys_linux.o" ]; then
		"$CC_BIN" cc -target "$TARGET" -std=c11 -O2 -D_GNU_SOURCE \
			-ffunction-sections -fdata-sections -Wall -Wextra -Werror \
			-Wno-unused-parameter \
			-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
			-c "$REPO_ROOT/src/common/sys_linux.c" -o "$LOCAL_STAGE/sys_linux.o"
	fi
}

build_one() {
	name="$1"
	out="$LOCAL_STAGE/test_${name}"
	case "$name" in
		sha256)
			"$CC_BIN" cc -target "$TARGET" -static -std=c11 -O2 -D_GNU_SOURCE \
				-ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
				-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
				"$REPO_ROOT/tests/test_sha256.c" \
				"$REPO_ROOT/src/common/sha256.c" \
				"$REPO_ROOT/src/common/asm/sha256_arm64.S" \
				-o "$out"
			;;
		ws)
			"$CC_BIN" cc -target "$TARGET" -static -std=c11 -O2 -D_GNU_SOURCE \
				-ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
				-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
				"$REPO_ROOT/tests/test_ws.c" \
				"$REPO_ROOT/src/common/ws.c" \
				"$REPO_ROOT/src/common/sha1.c" \
				"$REPO_ROOT/src/common/base64.c" \
				"$REPO_ROOT/src/common/asm/ws_unmask_arm64.S" \
				-o "$out"
			;;
		ecc)
			build_sys_linux
			"$CC_BIN" cc -target "$TARGET" -static -std=c11 -O2 -D_GNU_SOURCE \
				-ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
				-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
				"$REPO_ROOT/tests/test_ecc.c" \
				"$REPO_ROOT/src/common/x25519.c" \
				"$REPO_ROOT/src/common/p256.c" \
				"$REPO_ROOT/src/common/sha256.c" \
				"$LOCAL_STAGE/sys_linux.o" \
				"$REPO_ROOT/src/common/asm/x25519_arm64.S" \
				"$REPO_ROOT/src/common/asm/p256_arm64.S" \
				"$REPO_ROOT/src/common/asm/sha256_arm64.S" \
				-o "$out"
			;;
		aead)
			"$CC_BIN" cc -target "$TARGET" -static -std=c11 -O2 -D_GNU_SOURCE \
				-ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
				-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
				"$REPO_ROOT/tests/test_aead.c" \
				"$REPO_ROOT/src/common/aead.c" \
				"$REPO_ROOT/src/common/sha256.c" \
				"$REPO_ROOT/src/common/asm/aes_gcm_arm64.S" \
				"$REPO_ROOT/src/common/asm/chacha20_poly1305_arm64.S" \
				"$REPO_ROOT/src/common/asm/sha256_arm64.S" \
				-o "$out"
			;;
		quic_wire)
			build_sys_linux
			"$CC_BIN" cc -target "$TARGET" -static -std=c11 -O2 -D_GNU_SOURCE \
				-ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
				-I"$REPO_ROOT/include" -I"$REPO_ROOT/src" \
				"$REPO_ROOT/tests/test_quic_wire.c" \
				"$REPO_ROOT/src/quic/quic_wire.c" \
				"$REPO_ROOT/src/common/aead.c" \
				"$REPO_ROOT/src/common/sha256.c" \
				"$LOCAL_STAGE/sys_linux.o" \
				"$REPO_ROOT/src/common/asm/aes_gcm_arm64.S" \
				"$REPO_ROOT/src/common/asm/chacha20_poly1305_arm64.S" \
				"$REPO_ROOT/src/common/asm/sha256_arm64.S" \
				"$REPO_ROOT/src/common/asm/quic_varint_arm64.S" \
				-o "$out"
			;;
		*)
			echo "error: unknown test '$name'" >&2
			exit 2
			;;
	esac
	RUN_LIST="$RUN_LIST $out"
}

if [ "$MODE" = "build" ]; then
	if ! command -v "$CC_BIN" >/dev/null 2>&1; then
		echo "error: $CC_BIN not found in PATH" >&2
		exit 1
	fi
	old_ifs="$IFS"
	IFS=','
	for t in $TESTS; do
		IFS="$old_ifs"
		[ -n "$t" ] || continue
		echo "[build] test_$t ($TARGET)"
		build_one "$t"
	done
	IFS="$old_ifs"
else
	if [ -z "$BINS" ]; then
		echo "error: --bins requires at least one binary path" >&2
		exit 2
	fi
	for b in $BINS; do
		if [ ! -f "$b" ]; then
			echo "error: binary not found: $b" >&2
			exit 1
		fi
		RUN_LIST="$RUN_LIST $b"
	done
fi

RUN_STARTED=1
if [ "$MODE_ADB" = "local" ]; then
	run_with_timeout 15 adb -s "$SERIAL" shell "rm -rf '$REMOTE_DIR' && mkdir -p '$REMOTE_DIR'"
	VIA_LABEL="local adb"
else
	ssh -o BatchMode=yes -o ConnectTimeout=5 "$HOST" \
		"mkdir -p '/tmp/hw-s22-ci-$$' && adb -s '$SERIAL' shell 'rm -rf $REMOTE_DIR && mkdir -p $REMOTE_DIR'"
	VIA_LABEL="$HOST"
fi

PASS=0
FAIL=0
SUMMARY=""

for bin in $RUN_LIST; do
	base="$(basename "$bin")"
	echo "[push] $base -> $VIA_LABEL:$REMOTE_DIR/$base"
	rc=0
	if [ "$MODE_ADB" = "local" ]; then
		run_with_timeout 30 adb -s "$SERIAL" push "$bin" "$REMOTE_DIR/$base" >/dev/null && \
		run_with_timeout 60 adb -s "$SERIAL" shell "chmod +x '$REMOTE_DIR/$base' && '$REMOTE_DIR/$base'" || rc=$?
	else
		scp -q "$bin" "$HOST:/tmp/hw-s22-ci-$$/$base" && \
		ssh -o BatchMode=yes -o ConnectTimeout=5 "$HOST" \
			"adb -s '$SERIAL' push '/tmp/hw-s22-ci-$$/$base' '$REMOTE_DIR/$base' >/dev/null && \
			 rm -f '/tmp/hw-s22-ci-$$/$base' && \
			 adb -s '$SERIAL' shell 'chmod +x $REMOTE_DIR/$base && $REMOTE_DIR/$base'" || rc=$?
	fi
	if [ "$rc" -eq 0 ]; then
		PASS=$((PASS + 1))
		SUMMARY="$SUMMARY\n  PASS  $base (exit 0)"
	else
		FAIL=$((FAIL + 1))
		SUMMARY="$SUMMARY\n  FAIL  $base (exit $rc)"
	fi
done

echo ""
echo "=== Galaxy S22 Ultra ($SERIAL via $VIA_LABEL) summary ==="
printf "%b\n" "$SUMMARY"
echo "Total: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
