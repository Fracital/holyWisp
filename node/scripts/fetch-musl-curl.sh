#!/usr/bin/env bash
# Fetch official Alpine edge static libcurl + TLS/HTTP2/HTTP3 archives for musl cross-builds.
# Usage: bash node/scripts/fetch-musl-curl.sh <x86_64|aarch64> <outdir>
set -euo pipefail

ARCH="${1:?usage: fetch-musl-curl.sh <x86_64|aarch64> <outdir>}"
OUTDIR="${2:?usage: fetch-musl-curl.sh <x86_64|aarch64> <outdir>}"
MIRROR="${ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine/edge/main}"

mkdir -p "$OUTDIR"
OUTDIR="$(cd "$OUTDIR" && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

curl -fsSL "$MIRROR/$ARCH/APKINDEX.tar.gz" | tar -xzO APKINDEX > "$TMP/APKINDEX"

PKGS=(
  curl-dev
  curl-static
  openssl-libs-static
  nghttp2-static
  brotli-static
  c-ares-dev
  libidn2-static
  libunistring-static
  libpsl-static
  zlib-static
  zstd-static
)

for pkg in "${PKGS[@]}"; do
  ver=$(awk -v p="$pkg" '
    $0 == "P:" p { f = 1; next }
    f && /^V:/ { print substr($0, 3); exit }
    /^$/ { f = 0 }
  ' "$TMP/APKINDEX")
  if [ -z "$ver" ]; then
    echo "fetch-musl-curl: optional package $pkg not found for $ARCH, skipping" >&2
    continue
  fi
  apk="${pkg}-${ver}.apk"
  echo "fetch-musl-curl: $ARCH/$apk" >&2
  curl -fsSL "$MIRROR/$ARCH/$apk" | tar -xz -C "$OUTDIR" --warning=no-unknown-keyword 2>/dev/null || \
    curl -fsSL "$MIRROR/$ARCH/$apk" | tar -xz -C "$OUTDIR"
done

# Emit ordered static archive list from libcurl.pc (resolved to absolute .a paths in $OUTDIR/usr/lib).
PC="$OUTDIR/usr/lib/pkgconfig/libcurl.pc"
if [ ! -f "$PC" ]; then
  echo "fetch-musl-curl: missing $PC" >&2
  exit 1
fi

LIBDIR="$OUTDIR/usr/lib"
LIBS=("$LIBDIR/libcurl.a")

# Parse Libs.private and map each -l<name> to $LIBDIR/lib<name>.a if present.
libs_priv=$(awk -F': ' '/^Libs\.private:/ { print $2 }' "$PC")
for tok in $libs_priv; do
  case "$tok" in
    -l*)
      name="${tok#-l}"
      # Skip libc/pthread/dl (provided by musl).
      case "$name" in
        c|pthread|dl|rt|m) continue ;;
      esac
      if [ -f "$LIBDIR/lib${name}.a" ]; then
        LIBS+=("$LIBDIR/lib${name}.a")
      fi
      ;;
  esac
done

# Ensure transitive deps of libidn2 (libunistring), libbrotlidec (libbrotlicommon),
# libngtcp2_crypto_ossl, and openssl (libssl -> libcrypto -> libz) are always ordered after callers.
for extra in nghttp3 ngtcp2_crypto_ossl ngtcp2_crypto_quictls ngtcp2 nghttp2 idn2 unistring psl cares brotlidec brotlicommon zstd ssl crypto z; do
  if [ -f "$LIBDIR/lib${extra}.a" ]; then
    LIBS+=("$LIBDIR/lib${extra}.a")
  fi
done

printf '%s\n' "${LIBS[@]}" > "$OUTDIR/libs.txt"
echo "fetch-musl-curl: ready in $OUTDIR ($(wc -l < "$OUTDIR/libs.txt") archives)" >&2
