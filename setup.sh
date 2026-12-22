#!/bin/sh
# One-command pure POSIX setup for holyWisp (Linux / macOS).
# Zero Node.js, zero compiler, zero Python.
# Usage:
#   sh setup.sh
#   sh setup.sh [--home DIR] [--bin-dir DIR] [--repo OWNER/REPO]
#               [--release-base URL] [--release-tag TAG] [--source DIR]
#               [--offline] [--no-path] [--help]
set -eu

REPO_SLUG="${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}"
RELEASE_BASE="${HOLYWISP_GITHUB_RELEASE_BASE:-https://github.com}"
RELEASE_TAG="${HOLYWISP_RELEASE_TAG:-latest}"
HOME_DIR="${HOLYWISP_HOME:-$HOME/.holywisp}"
BIN_DIR="${HOLYWISP_BIN_DIR:-$HOME/.local/bin}"
SOURCE_DIR=""
OFFLINE=0
MODIFY_PATH=1
if [ "${HOLYWISP_NO_MODIFY_PATH:-0}" = "1" ]; then
  MODIFY_PATH=0
fi

usage() {
  cat <<'EOF'
holyWisp one-command setup (POSIX sh, zero Node.js)

Usage:
  sh setup.sh [--home DIR] [--bin-dir DIR] [--repo OWNER/REPO]
              [--release-base URL] [--release-tag TAG] [--source DIR]
              [--offline] [--no-path] [--help]
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --home)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --home requires a directory" >&2; exit 2; }
      HOME_DIR="$2"
      shift 2
      ;;
    --bin-dir)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --bin-dir requires a directory" >&2; exit 2; }
      BIN_DIR="$2"
      shift 2
      ;;
    --repo)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --repo requires OWNER/REPO" >&2; exit 2; }
      REPO_SLUG="$2"
      shift 2
      ;;
    --release-base)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --release-base requires a URL" >&2; exit 2; }
      RELEASE_BASE="$2"
      shift 2
      ;;
    --release-tag)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --release-tag requires a tag" >&2; exit 2; }
      RELEASE_TAG="$2"
      shift 2
      ;;
    --source)
      [ "$#" -ge 2 ] || { echo "holywisp setup.sh: --source requires a directory" >&2; exit 2; }
      SOURCE_DIR="$2"
      shift 2
      ;;
    --offline)
      OFFLINE=1
      shift
      ;;
    --no-path)
      MODIFY_PATH=0
      shift
      ;;
    --help|-h)
      usage
      exit 0
      ;;
    *)
      echo "holywisp setup.sh: unknown option '$1'" >&2
      usage >&2
      exit 2
      ;;
  esac
done

detect_target() {
  os_raw="$(uname -s)"
  arch_raw="$(uname -m)"
  case "$os_raw" in
    Linux) os_name="linux" ;;
    Darwin) os_name="darwin" ;;
    *)
      echo "holywisp setup.sh: unsupported OS '$os_raw'" >&2
      exit 1
      ;;
  esac
  case "$arch_raw" in
    x86_64|amd64) arch_name="x64" ;;
    aarch64|arm64) arch_name="arm64" ;;
    *)
      echo "holywisp setup.sh: unsupported architecture '$arch_raw'" >&2
      exit 1
      ;;
  esac
  printf '%s-%s\n' "$os_name" "$arch_name"
}

fetch_file() {
  url="$1"
  out="$2"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL "$url" -o "$out"
  elif command -v wget >/dev/null 2>&1; then
    wget -qO "$out" "$url"
  else
    echo "holywisp setup.sh: curl or wget is required to download $url" >&2
    exit 1
  fi
}

sha256_file() {
  file="$1"
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$file" | awk '{print tolower($1)}'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$file" | awk '{print tolower($1)}'
  elif command -v openssl >/dev/null 2>&1; then
    openssl dgst -sha256 "$file" | awk '{print tolower($NF)}'
  else
    echo "holywisp setup.sh: sha256sum, shasum, or openssl is required to verify downloads" >&2
    exit 1
  fi
}

sh_quote() {
  printf '%s' "$1" | sed "s/'/'\\\\''/g"
}

write_shim() {
  dest="$1"
  extra_arg="$2"
  tmp_shim="$dest.tmp.$$"
  {
    printf '#!/bin/sh\n'
    printf "if [ -z \"\${HOLYWISP_HOME:-}\" ]; then HOLYWISP_HOME='%s'; fi\n" "$HOME_Q"
    printf "if [ -z \"\${HOLYWISP_BIN_DIR:-}\" ]; then HOLYWISP_BIN_DIR='%s'; fi\n" "$BIN_Q"
    printf 'export HOLYWISP_HOME HOLYWISP_BIN_DIR\n'
    if [ -n "$extra_arg" ]; then
      printf "exec '%s' %s \"\$@\"\n" "$NATIVE_Q" "$extra_arg"
    else
      printf "exec '%s' \"\$@\"\n" "$NATIVE_Q"
    fi
  } > "$tmp_shim"
  chmod 755 "$tmp_shim"
  mv "$tmp_shim" "$dest"
}

TARGET="$(detect_target)"
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/holywisp-setup.XXXXXX")"
cleanup() {
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

NATIVE_DIR="$HOME_DIR/bin"
NATIVE_BIN="$NATIVE_DIR/holywisp-bin"
mkdir -p "$NATIVE_DIR" "$BIN_DIR"
chmod 700 "$HOME_DIR" 2>/dev/null || true

STAGED_BIN="$TMP_DIR/holywisp-bin"
ASSET_DESC=""
ASSET_SHA=""

if [ -n "$SOURCE_DIR" ]; then
  FOUND=""
  for cand in \
    "$SOURCE_DIR/holywisp" \
    "$SOURCE_DIR/build/release/holywisp" \
    "$SOURCE_DIR/build/holywisp" \
    "$SOURCE_DIR/node/bin/$TARGET/holywisp"
  do
    if [ -f "$cand" ]; then
      FOUND="$cand"
      break
    fi
  done
  if [ -z "$FOUND" ]; then
    echo "holywisp setup.sh: no native binary found in '$SOURCE_DIR'" >&2
    exit 1
  fi
  cp "$FOUND" "$STAGED_BIN"
  chmod 755 "$STAGED_BIN"
  ASSET_SHA="$(sha256_file "$STAGED_BIN")"
  ASSET_DESC="$FOUND"
else
  BASE_TRIMMED="${RELEASE_BASE%/}"
  if [ "$RELEASE_TAG" = "latest" ]; then
    RELEASE_URL="$BASE_TRIMMED/$REPO_SLUG/releases/latest/download"
  else
    RELEASE_URL="$BASE_TRIMMED/$REPO_SLUG/releases/download/$RELEASE_TAG"
  fi
  SUMS_FILE="$TMP_DIR/SHA256SUMS"
  echo "holywisp setup.sh: fetching $RELEASE_URL/SHA256SUMS"
  fetch_file "$RELEASE_URL/SHA256SUMS" "$SUMS_FILE"

  ASSET_LINE="$(awk -v pat="holywisp-${TARGET}\\.tar\\.gz$" '$0 ~ "^[0-9a-fA-F]{64}[[:space:]]+\\*?" pat {print; exit}' "$SUMS_FILE")"
  EXTRACT_MODE="targz"
  if [ -z "$ASSET_LINE" ]; then
    ASSET_LINE="$(awk '/^[0-9a-fA-F]{64}[[:space:]]+\*?holywisp-.*\.tgz$/ {print; exit}' "$SUMS_FILE")"
    EXTRACT_MODE="tgz"
  fi
  if [ -z "$ASSET_LINE" ]; then
    echo "holywisp setup.sh: no release archive for $TARGET in $RELEASE_URL/SHA256SUMS" >&2
    exit 1
  fi

  EXPECTED_SHA="$(printf '%s\n' "$ASSET_LINE" | awk '{print tolower($1)}')"
  ASSET_NAME="$(printf '%s\n' "$ASSET_LINE" | awk '{sub(/^\*/, "", $2); print $2}')"
  case "$ASSET_NAME" in
    */*|*\\*|.|..)
      echo "holywisp setup.sh: unsafe asset name '$ASSET_NAME' in SHA256SUMS" >&2
      exit 1
      ;;
  esac

  ARCHIVE_FILE="$TMP_DIR/$ASSET_NAME"
  echo "holywisp setup.sh: downloading $ASSET_NAME ($TARGET)"
  fetch_file "$RELEASE_URL/$ASSET_NAME" "$ARCHIVE_FILE"
  ACTUAL_SHA="$(sha256_file "$ARCHIVE_FILE")"
  if [ "$ACTUAL_SHA" != "$EXPECTED_SHA" ]; then
    echo "holywisp setup.sh: SHA-256 mismatch for $ASSET_NAME (expected $EXPECTED_SHA, got $ACTUAL_SHA)" >&2
    exit 1
  fi
  echo "holywisp setup.sh: verified sha256 $ACTUAL_SHA"

  EXTRACT_DIR="$TMP_DIR/extract"
  mkdir -p "$EXTRACT_DIR"
  if [ "$EXTRACT_MODE" = "tgz" ]; then
    ENTRY="package/bin/$TARGET/holywisp"
  else
    ENTRY="holywisp-$TARGET/holywisp"
  fi
  tar -xzf "$ARCHIVE_FILE" -C "$EXTRACT_DIR" "$ENTRY"
  if [ ! -f "$EXTRACT_DIR/$ENTRY" ]; then
    echo "holywisp setup.sh: archive $ASSET_NAME missing '$ENTRY'" >&2
    exit 1
  fi
  cp "$EXTRACT_DIR/$ENTRY" "$STAGED_BIN"
  chmod 755 "$STAGED_BIN"
  ASSET_SHA="$EXPECTED_SHA"
  ASSET_DESC="$ASSET_NAME"
fi

# Atomic swap into $NATIVE_BIN so running processes never hit ETXTBSY.
TMP_INSTALL="$NATIVE_DIR/.holywisp-bin.tmp.$$"
cp "$STAGED_BIN" "$TMP_INSTALL"
chmod 755 "$TMP_INSTALL"
mv "$TMP_INSTALL" "$NATIVE_BIN"

HOME_Q="$(sh_quote "$HOME_DIR")"
BIN_Q="$(sh_quote "$BIN_DIR")"
NATIVE_Q="$(sh_quote "$NATIVE_BIN")"

write_shim "$BIN_DIR/holywisp" ""
write_shim "$BIN_DIR/holywisp-mcp" "mcp"

if [ "$MODIFY_PATH" = "1" ]; then
  case ":${PATH:-}:" in
    *":$BIN_DIR:"*) ;;
    *)
      PROFILE="$HOME/.profile"
      PATH_LINE="export PATH=\"$BIN_DIR:\$PATH\""
      if [ ! -f "$PROFILE" ] || ! grep -Fq "$BIN_DIR" "$PROFILE" 2>/dev/null; then
        printf '\n# Added by holyWisp setup.sh\n%s\n' "$PATH_LINE" >> "$PROFILE"
      fi
      ;;
  esac
fi

echo "holywisp setup.sh: installed $ASSET_DESC (sha256=$ASSET_SHA) into $NATIVE_BIN"
echo "holywisp setup.sh: wrote shims $BIN_DIR/holywisp and $BIN_DIR/holywisp-mcp"

export PATH="$BIN_DIR:$PATH"
export HOLYWISP_HOME="$HOME_DIR"
export HOLYWISP_BIN_DIR="$BIN_DIR"

EXTRA_FLAGS=""
if [ "$OFFLINE" = "1" ]; then
  EXTRA_FLAGS="--offline"
fi

echo "--- holywisp setup ---"
"$BIN_DIR/holywisp" setup --home "$HOME_DIR" --bin-dir "$BIN_DIR" $EXTRA_FLAGS
SETUP_RC=$?

echo "--- holywisp doctor ---"
"$BIN_DIR/holywisp" doctor --home "$HOME_DIR" --bin-dir "$BIN_DIR" $EXTRA_FLAGS
DOCTOR_RC=$?

if [ "$SETUP_RC" -ne 0 ]; then
  exit "$SETUP_RC"
fi
exit "$DOCTOR_RC"
