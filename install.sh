#!/bin/sh
# Pure POSIX installer for the native C11 holywisp CLI and MCP server (Linux / macOS / WSL).
# Requires no Node.js or JavaScript runtime.
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
set -eu

REPO_SLUG="${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}"
RELEASE_BASE="${HOLYWISP_GITHUB_RELEASE_BASE:-https://github.com}"
RELEASE_TAG="${HOLYWISP_RELEASE_TAG:-latest}"
HOME_DIR="${HOLYWISP_HOME:-$HOME/.holywisp}"
BIN_DIR="${HOLYWISP_BIN_DIR:-$HOME/.local/bin}"
MODIFY_PATH=1
if [ "${HOLYWISP_NO_MODIFY_PATH:-0}" = "1" ]; then
  MODIFY_PATH=0
fi
SOURCE_DIR=""

usage() {
  cat <<'EOF'
holyWisp native C11 CLI installer (Linux, macOS, WSL)

Usage:
  sh install.sh [--home DIR] [--bin-dir DIR] [--repo OWNER/REPO]
                [--release-base URL] [--release-tag TAG]
                [--source DIR] [--no-path] [--help]
EOF
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --home)
      [ "$#" -ge 2 ] || { echo "holywisp install: --home requires a path" >&2; exit 2; }
      HOME_DIR="$2"
      shift 2
      ;;
    --bin-dir)
      [ "$#" -ge 2 ] || { echo "holywisp install: --bin-dir requires a path" >&2; exit 2; }
      BIN_DIR="$2"
      shift 2
      ;;
    --repo)
      [ "$#" -ge 2 ] || { echo "holywisp install: --repo requires OWNER/REPO" >&2; exit 2; }
      REPO_SLUG="$2"
      shift 2
      ;;
    --release-base)
      [ "$#" -ge 2 ] || { echo "holywisp install: --release-base requires a URL" >&2; exit 2; }
      RELEASE_BASE="$2"
      shift 2
      ;;
    --release-tag)
      [ "$#" -ge 2 ] || { echo "holywisp install: --release-tag requires a tag" >&2; exit 2; }
      RELEASE_TAG="$2"
      shift 2
      ;;
    --source)
      [ "$#" -ge 2 ] || { echo "holywisp install: --source requires a directory" >&2; exit 2; }
      SOURCE_DIR="$2"
      shift 2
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
      shift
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
      echo "holywisp install: unsupported OS '$os_raw'" >&2
      exit 1
      ;;
  esac
  case "$arch_raw" in
    x86_64|amd64) arch_name="x64" ;;
    aarch64|arm64) arch_name="arm64" ;;
    *)
      echo "holywisp install: unsupported architecture '$arch_raw'" >&2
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
    echo "holywisp install: curl or wget is required to download $url" >&2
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
    echo "holywisp install: sha256sum, shasum, or openssl is required to verify downloads" >&2
    exit 1
  fi
}

sh_quote() {
  printf '%s' "$1" | sed "s/'/'\\\\''/g"
}

TARGET="$(detect_target)"
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/holywisp-install.XXXXXX")"
cleanup() {
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

NATIVE_DIR="$HOME_DIR/bin"
NATIVE_BIN="$NATIVE_DIR/holywisp-bin"
mkdir -p "$NATIVE_DIR" "$BIN_DIR"

ASSET_DESC=""
ASSET_SHA=""
STAGED_BIN="$TMP_DIR/holywisp-bin"

if [ -n "$SOURCE_DIR" ]; then
  FOUND=""
  for cand in \
    "$SOURCE_DIR/build/release/holywisp" \
    "$SOURCE_DIR/node/bin/$TARGET/holywisp"
  do
    if [ -f "$cand" ]; then
      FOUND="$cand"
      break
    fi
  done
  if [ -z "$FOUND" ]; then
    echo "holywisp install: no native binary found in '$SOURCE_DIR' (checked build/release/holywisp and node/bin/$TARGET/holywisp)" >&2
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
  fetch_file "$RELEASE_URL/SHA256SUMS" "$SUMS_FILE"

  # Prefer the multi-platform .tgz (static musl on Linux, ad-hoc signed on macOS),
  # falling back to holywisp-<target>.tar.gz when only platform tarballs exist.
  ASSET_LINE="$(awk '/^[0-9a-fA-F]{64}[[:space:]]+\*?holywisp-.*\.tgz$/ {print; exit}' "$SUMS_FILE")"
  EXTRACT_MODE="tgz"
  if [ -z "$ASSET_LINE" ]; then
    ASSET_LINE="$(awk -v pat="holywisp-${TARGET}\\.tar\\.gz$" '$0 ~ "^[0-9a-fA-F]{64}[[:space:]]+\\*?" pat {print; exit}' "$SUMS_FILE")"
    EXTRACT_MODE="targz"
  fi
  if [ -z "$ASSET_LINE" ]; then
    echo "holywisp install: no release archive for $TARGET in $RELEASE_URL/SHA256SUMS" >&2
    exit 1
  fi

  EXPECTED_SHA="$(printf '%s\n' "$ASSET_LINE" | awk '{print tolower($1)}')"
  ASSET_NAME="$(printf '%s\n' "$ASSET_LINE" | awk '{sub(/^\*/, "", $2); print $2}')"
  case "$ASSET_NAME" in
    */*|*\\*|.|..)
      echo "holywisp install: unsafe asset name '$ASSET_NAME' in SHA256SUMS" >&2
      exit 1
      ;;
  esac

  ARCHIVE_FILE="$TMP_DIR/$ASSET_NAME"
  fetch_file "$RELEASE_URL/$ASSET_NAME" "$ARCHIVE_FILE"
  ACTUAL_SHA="$(sha256_file "$ARCHIVE_FILE")"
  if [ "$ACTUAL_SHA" != "$EXPECTED_SHA" ]; then
    echo "holywisp install: SHA-256 mismatch for $ASSET_NAME (expected $EXPECTED_SHA, got $ACTUAL_SHA)" >&2
    exit 1
  fi

  EXTRACT_DIR="$TMP_DIR/extract"
  mkdir -p "$EXTRACT_DIR"
  if [ "$EXTRACT_MODE" = "tgz" ]; then
    ENTRY="package/bin/$TARGET/holywisp"
  else
    ENTRY="holywisp-$TARGET/holywisp"
  fi
  tar -xzf "$ARCHIVE_FILE" -C "$EXTRACT_DIR" "$ENTRY"
  if [ ! -f "$EXTRACT_DIR/$ENTRY" ]; then
    echo "holywisp install: archive $ASSET_NAME missing '$ENTRY'" >&2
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

write_shim() {
  dest="$1"
  extra_arg="$2"
  if [ -e "$dest" ] || [ -L "$dest" ]; then
    if ! grep -Fqs "exec '$NATIVE_Q'" "$dest" 2>/dev/null; then
      bak_ts="$(date -u +%Y%m%d%H%M%S)"
      bak_path="${dest}.bak-${bak_ts}"
      cp -P "$dest" "$bak_path" 2>/dev/null || true
      echo "holywisp install: replaced existing $dest (backup: $bak_path)"
    fi
  fi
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

write_shim "$BIN_DIR/holywisp" ""
write_shim "$BIN_DIR/holywisp-mcp" "mcp"

INSTALLED_VER="$("$NATIVE_BIN" --version 2>/dev/null || printf 'unknown')"
cat > "$HOME_DIR/version.json.tmp.$$" <<EOF
{
  "repo": "$REPO_SLUG",
  "releaseTag": "$RELEASE_TAG",
  "target": "$TARGET",
  "version": "$INSTALLED_VER",
  "binaryAsset": "$ASSET_DESC",
  "binarySha256": "$ASSET_SHA",
  "binaryPath": "$NATIVE_BIN"
}
EOF
mv "$HOME_DIR/version.json.tmp.$$" "$HOME_DIR/version.json"

if [ "$MODIFY_PATH" = "1" ]; then
  case ":${PATH:-}:" in
    *":$BIN_DIR:"*)
      ;;
    *)
      EXPORT_LINE="export PATH=\"$BIN_DIR:\$PATH\""
      ADDED_TO=""
      for rc in "$HOME/.zshrc" "$HOME/.bashrc" "$HOME/.profile"; do
        if [ -f "$rc" ] && grep -Fqs "$BIN_DIR" "$rc"; then
          ADDED_TO="$rc"
          break
        fi
      done
      if [ -z "$ADDED_TO" ]; then
        for rc in "$HOME/.zshrc" "$HOME/.bashrc" "$HOME/.profile"; do
          if [ -f "$rc" ] || [ "$rc" = "$HOME/.profile" ]; then
            printf '\n# Added by holywisp installer\n%s\n' "$EXPORT_LINE" >> "$rc"
            echo "Updated PATH in $rc (open a new shell or run: $EXPORT_LINE)"
            break
          fi
        done
      fi
      ;;
  esac
fi

echo "Installed $INSTALLED_VER ($TARGET)"
echo "  Home:   $HOME_DIR"
echo "  Bin:    $BIN_DIR"
echo "  Shims:  holywisp, holywisp-mcp"
echo "  Native: $NATIVE_BIN ($ASSET_DESC)"
