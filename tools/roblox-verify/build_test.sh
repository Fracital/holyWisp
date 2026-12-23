#!/usr/bin/env bash
# Build tests/test_rcc_verify.c outside CMake against an existing build dir's libraries.
# Usage: build_test.sh <build-dir> <out-binary> <src-root>
# <src-root> is a source tree whose src/apps/rcc_rooms.c (and rcc_motion.c when present) are compiled
# and linked ahead of the archive, so the harness measures exactly that tree's server code. Use a
# `git archive HEAD` export for the "before" run and the working tree for the "after" run.
set -eu
B=${1:?build dir}; OUT=${2:?out}; ROOT=${3:?src root}
SRC=$(cd "$(dirname "$0")/../.." && pwd)
WARN="-Wall -Wextra -Wpedantic -Wshadow -Wvla -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wwrite-strings -Wundef -Werror -Wno-unused-parameter"
DEFS="-DHW_CURL_DLOPEN=1 -DHW_HAVE_CURL=1 -DHW_HAVE_OPENSSL=1 -DHW_VERSION=\"0.5.8\" -D_GNU_SOURCE"
CF_ROOT="$DEFS -I$B/generated -I$ROOT/src -I$ROOT/include -I$ROOT/src/quic -O2 -g -std=c11 -fPIC $WARN"
CF_TEST="$DEFS -I$B/generated -I$ROOT/src -I$ROOT/include -I$SRC/src -I$ROOT/src/quic -O2 -g -std=c11 $WARN"
OBJS=""
# SKIP_ROOT_OBJS=1 links the build dir archive as it is (its rcc_rooms.o), compiling nothing from <src-root>.
for f in rcc_rooms rcc_motion; do
  if [ "${SKIP_ROOT_OBJS:-0}" != 1 ] && [ -f "$ROOT/src/apps/$f.c" ]; then
    cc $CF_ROOT -c "$ROOT/src/apps/$f.c" -o "$OUT.$f.o"; OBJS="$OBJS $OUT.$f.o"
  fi
done
cc $CF_TEST -c "$SRC/tests/${TEST_SRC:-test_rcc_verify.c}" -o "$OUT.t.o"
c++ -O2 "$OUT.t.o" $OBJS -o "$OUT" "$B/libholywisp-server.a" "$B/libholywisp-client.a" -lssl -lcrypto -ldl "$B/libholywisp-luau.a" "$B/libholywisp-luau-upstream.a" "$B/libhw_wt.a" "$B/libhw_quic.a" "$B/libhw_quic_wire.a" "$B/libhw_tls.a" "$B/libhw_crypto_asym.a" "$B/libhw_crypto_sym.a" "$B/libholywisp.a" -lutil -lrt -lm -lpthread
rm -f "$OUT.t.o" $OBJS
# The live peer (a network client for a running server) builds the same way when asked for.
if [ "${BUILD_LIVE_PEER:-0}" = 1 ]; then
  cc $CF_TEST -c "$SRC/tools/roblox-verify/rcc_live_peer.c" -o "$OUT.lp.o"
  c++ -O2 "$OUT.lp.o" -o "${OUT}_live_peer" "$B/libholywisp-server.a" "$B/libholywisp-client.a" -lssl -lcrypto -ldl "$B/libholywisp-luau.a" "$B/libholywisp-luau-upstream.a" "$B/libhw_wt.a" "$B/libhw_quic.a" "$B/libhw_quic_wire.a" "$B/libhw_tls.a" "$B/libhw_crypto_asym.a" "$B/libhw_crypto_sym.a" "$B/libholywisp.a" -lutil -lrt -lm -lpthread
  rm -f "$OUT.lp.o"
fi
