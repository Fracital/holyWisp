#!/usr/bin/env bash
# Fetch official Alpine edge PLAIN_ELF static TLS/HTTP2/HTTP3 libraries and build a clean static
# HTTP-only libcurl.a with zig cc for Linux musl npm targets (x86_64 and aarch64).
# Usage: bash node/scripts/fetch-musl-curl.sh <x86_64|aarch64> <outdir>
set -euo pipefail

ARCH="${1:?usage: fetch-musl-curl.sh <x86_64|aarch64> <outdir>}"
OUTDIR="${2:?usage: fetch-musl-curl.sh <x86_64|aarch64> <outdir>}"
MIRROR="${ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine/edge/main}"
CURL_VERSION="${HW_CURL_VERSION:-8.14.1}"
REPO="$(cd "$(dirname "$0")/../.." && pwd)"

ZIG="${ZIG:-}"
if [ -z "$ZIG" ]; then
  if command -v zig >/dev/null 2>&1; then
    ZIG="zig"
  elif command -v python-zig >/dev/null 2>&1; then
    ZIG="python-zig"
  else
    echo "fetch-musl-curl: zig not found (set ZIG or install ziglang)" >&2
    exit 1
  fi
fi

mkdir -p "$OUTDIR"
OUTDIR="$(cd "$OUTDIR" && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# 1. Fetch PLAIN_ELF Alpine edge static libs (OpenSSL 3.5, nghttp2, nghttp3, ngtcp2, zlib).
curl -fsSL "$MIRROR/$ARCH/APKINDEX.tar.gz" | tar -xzO APKINDEX > "$TMP/APKINDEX"

PKGS=(
  openssl-dev
  openssl-libs-static
  nghttp2-dev
  nghttp2-static
  nghttp3-dev
  nghttp3-static
  ngtcp2-dev
  ngtcp2-static
  zlib-dev
  zlib-static
)

for pkg in "${PKGS[@]}"; do
  ver=$(awk -v p="$pkg" '
    $0 == "P:" p { f = 1; next }
    f && /^V:/ { print substr($0, 3); exit }
    /^$/ { f = 0 }
  ' "$TMP/APKINDEX")
  if [ -z "$ver" ]; then
    echo "fetch-musl-curl: missing $pkg for $ARCH" >&2
    exit 1
  fi
  apk="${pkg}-${ver}.apk"
  echo "fetch-musl-curl: $ARCH/$apk" >&2
  curl -fsSL "$MIRROR/$ARCH/$apk" | tar -xz -C "$OUTDIR" --warning=no-unknown-keyword 2>/dev/null || \
    curl -fsSL "$MIRROR/$ARCH/$apk" | tar -xz -C "$OUTDIR"
done

# 2. Download curl source tarball (cached under build/ so x86_64 and aarch64 reuse it).
CACHE_DIR="$REPO/build/curl-src"
mkdir -p "$CACHE_DIR"
TARBALL="$CACHE_DIR/curl-${CURL_VERSION}.tar.xz"
if [ ! -f "$TARBALL" ]; then
  echo "fetch-musl-curl: downloading curl-${CURL_VERSION}.tar.xz" >&2
  curl -fsSL "https://curl.se/download/curl-${CURL_VERSION}.tar.xz" -o "$TARBALL.tmp"
  mv "$TARBALL.tmp" "$TARBALL"
fi
tar -xJf "$TARBALL" -C "$TMP"

# 3. Build static HTTP-only libcurl.a with OpenSSL 3.5 + HTTP/2 (nghttp2) + HTTP/3 (nghttp3 + ngtcp2).
INC="$OUTDIR/usr/include"
LIB="$OUTDIR/usr/lib"
GEN=()
if command -v ninja >/dev/null 2>&1; then
  GEN=(-G Ninja)
fi

NGTCP2_CRYPTO_LIB=""
for cand in libngtcp2_crypto_ossl.a libngtcp2_crypto_quictls.a; do
  if [ -f "$LIB/$cand" ]; then
    NGTCP2_CRYPTO_LIB="$LIB/$cand"
    break
  fi
done

H3_FLAGS=(-DUSE_NGHTTP3=OFF -DUSE_NGTCP2=OFF)
if [ -n "$NGTCP2_CRYPTO_LIB" ] && [ -f "$LIB/libnghttp3.a" ] && [ -f "$LIB/libngtcp2.a" ]; then
  H3_FLAGS=(
    -DUSE_NGHTTP3=ON
    -DNGHTTP3_INCLUDE_DIR="$INC"
    -DNGHTTP3_LIBRARY="$LIB/libnghttp3.a"
    -DUSE_NGTCP2=ON
    -DNGTCP2_INCLUDE_DIR="$INC"
    -DNGTCP2_LIBRARY="$LIB/libngtcp2.a"
    -DNGTCP2_CRYPTO_OSSL_LIBRARY="$NGTCP2_CRYPTO_LIB"
  )
fi

cmake -S "$TMP/curl-${CURL_VERSION}" -B "$TMP/build" "${GEN[@]}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/zig-toolchain.cmake" \
  -DHW_ZIG="$ZIG" \
  -DHW_ZIG_TARGET="${ARCH}-linux-musl" \
  -DCMAKE_C_FLAGS="-fPIE -DNGHTTP2_STATICLIB -DNGHTTP3_STATICLIB -DNGTCP2_STATICLIB" \
  -DCMAKE_INSTALL_PREFIX="$OUTDIR/usr" \
  -DBUILD_CURL_EXE=OFF \
  -DBUILD_SHARED_LIBS=OFF \
  -DBUILD_STATIC_LIBS=ON \
  -DBUILD_TESTING=OFF \
  -DBUILD_LIBCURL_DOCS=OFF \
  -DBUILD_MISC_DOCS=OFF \
  -DENABLE_CURL_MANUAL=OFF \
  -DHTTP_ONLY=ON \
  -DCURL_USE_OPENSSL=ON \
  -DOPENSSL_ROOT_DIR="$OUTDIR/usr" \
  -DOPENSSL_INCLUDE_DIR="$INC" \
  -DOPENSSL_SSL_LIBRARY="$LIB/libssl.a" \
  -DOPENSSL_CRYPTO_LIBRARY="$LIB/libcrypto.a" \
  -DZLIB_INCLUDE_DIR="$INC" \
  -DZLIB_LIBRARY="$LIB/libz.a" \
  -DUSE_NGHTTP2=ON \
  -DNGHTTP2_INCLUDE_DIR="$INC" \
  -DNGHTTP2_LIBRARY="$LIB/libnghttp2.a" \
  "${H3_FLAGS[@]}" \
  -DCURL_BROTLI=OFF \
  -DCURL_ZSTD=OFF \
  -DCURL_USE_LIBPSL=OFF \
  -DCURL_USE_LIBIDN2=OFF \
  -DENABLE_ARES=OFF \
  -DUSE_LIBIDN2=OFF \
  -DCURL_USE_PKGCONFIG=OFF \
  -DCURL_CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt \
  -DCURL_CA_PATH=/etc/ssl/certs

cmake --build "$TMP/build" --target libcurl_static -j
cp "$TMP/build/lib/libcurl.a" "$LIB/libcurl.a"
rm -rf "$INC/curl"
cp -r "$TMP/curl-${CURL_VERSION}/include/curl" "$INC/curl"

LIBS=("$LIB/libcurl.a")
if [ -n "$NGTCP2_CRYPTO_LIB" ] && [ -f "$LIB/libnghttp3.a" ] && [ -f "$LIB/libngtcp2.a" ]; then
  LIBS+=("$LIB/libnghttp3.a" "$NGTCP2_CRYPTO_LIB" "$LIB/libngtcp2.a")
fi
LIBS+=("$LIB/libnghttp2.a" "$LIB/libssl.a" "$LIB/libcrypto.a" "$LIB/libz.a")

printf '%s\n' "${LIBS[@]}" > "$OUTDIR/libs.txt"
echo "fetch-musl-curl: built static libcurl ${CURL_VERSION} in $OUTDIR ($(wc -l < "$OUTDIR/libs.txt") archives)" >&2
