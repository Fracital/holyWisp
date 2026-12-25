#!/bin/sh
# Pure POSIX installer for the native C11 holywisp CLI and MCP server (Linux / macOS / WSL).
# Needs no Node.js, no npm and no JavaScript runtime. It installs the native binary and two
# small sh shims that exec it; nothing it writes ever starts node.
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
set -eu

PROG="holywisp install"
RUN_SETUP=0
REPO_SLUG="${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}"
RELEASE_BASE="${HOLYWISP_GITHUB_RELEASE_BASE:-https://github.com}"
RELEASE_TAG="${HOLYWISP_RELEASE_TAG:-latest}"
PREFIX_DIR="${HOLYWISP_PREFIX:-${PREFIX:-$HOME/.local}}"
HOME_DIR="${HOLYWISP_HOME:-$HOME/.holywisp}"
BIN_DIR="${HOLYWISP_BIN_DIR:-$PREFIX_DIR/bin}"
BIN_DIR_EXPLICIT=0
if [ -n "${HOLYWISP_BIN_DIR:-}" ]; then
  BIN_DIR_EXPLICIT=1
fi
MODIFY_PATH=1
if [ "${HOLYWISP_NO_MODIFY_PATH:-0}" = "1" ]; then
  MODIFY_PATH=0
fi
SOURCE_DIR=""
OFFLINE=0

usage() {
  cat <<'EOF'
holyWisp native C11 installer (Linux, macOS, WSL). No Node.js needed.

Usage:
  sh install.sh [--prefix DIR] [--home DIR] [--bin-dir DIR] [--repo OWNER/REPO]
                [--release-base URL] [--release-tag TAG]
                [--source DIR] [--offline] [--no-path] [--help]

Installs the native binary to DIR/bin/holywisp-bin (default ~/.holywisp) and sh shims
holywisp and holywisp-mcp into PREFIX/bin (default ~/.local/bin, override with
PREFIX, HOLYWISP_PREFIX, --prefix, HOLYWISP_BIN_DIR, or --bin-dir). A non-native
holywisp already there (for example a Node shim) is moved to holywisp.bak-<timestamp>.
EOF
}

die() {
  echo "$PROG: $*" >&2
  exit 1
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --prefix)
      [ "$#" -ge 2 ] || { echo "$PROG: --prefix requires a path" >&2; exit 2; }
      PREFIX_DIR="$2"
      if [ "$BIN_DIR_EXPLICIT" = "0" ]; then
        BIN_DIR="$PREFIX_DIR/bin"
      fi
      shift 2
      ;;
    --home)
      [ "$#" -ge 2 ] || { echo "$PROG: --home requires a path" >&2; exit 2; }
      HOME_DIR="$2"
      shift 2
      ;;
    --bin-dir)
      [ "$#" -ge 2 ] || { echo "$PROG: --bin-dir requires a path" >&2; exit 2; }
      BIN_DIR="$2"
      BIN_DIR_EXPLICIT=1
      shift 2
      ;;
    --repo)
      [ "$#" -ge 2 ] || { echo "$PROG: --repo requires OWNER/REPO" >&2; exit 2; }
      REPO_SLUG="$2"
      shift 2
      ;;
    --release-base)
      [ "$#" -ge 2 ] || { echo "$PROG: --release-base requires a URL" >&2; exit 2; }
      RELEASE_BASE="$2"
      shift 2
      ;;
    --release-tag)
      [ "$#" -ge 2 ] || { echo "$PROG: --release-tag requires a tag" >&2; exit 2; }
      RELEASE_TAG="$2"
      shift 2
      ;;
    --source)
      [ "$#" -ge 2 ] || { echo "$PROG: --source requires a directory" >&2; exit 2; }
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
      echo "$PROG: unknown option '$1'" >&2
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
    MINGW*|MSYS*|CYGWIN*)
      die "on Windows run: irm https://raw.githubusercontent.com/$REPO_SLUG/master/install.ps1 | iex"
      ;;
    *) die "unsupported OS '$os_raw'" ;;
  esac
  case "$arch_raw" in
    x86_64|amd64) arch_name="x64" ;;
    aarch64|arm64) arch_name="arm64" ;;
    *) die "unsupported architecture '$arch_raw'" ;;
  esac
  printf '%s-%s\n' "$os_name" "$arch_name"
}

fetch_file() {
  url="$1"
  out="$2"
  case "$url" in
    file://*)
      src="${url#file://}"
      [ -f "$src" ] || return 1
      cp "$src" "$out"
      return $?
      ;;
  esac
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL "$url" -o "$out"
  elif command -v wget >/dev/null 2>&1; then
    wget -qO "$out" "$url"
  else
    die "curl or wget is required to download $url"
  fi
}

# Locate the holywisp binary member inside a .tar.gz archive by listing it first.
# Prefers canonical holywisp-<target>/holywisp, then flat holywisp, then */holywisp
# (rejecting directories, absolute paths, and '..' traversal components).
find_archive_binary() {
  archive="$1"
  target="$2"
  tar -tzf "$archive" 2>/dev/null | awk -v target="$target" '
    {
      raw = $0
      sub(/\r$/, "", raw)
      if (raw == "" || raw ~ /\/$/) next
      norm = raw
      sub(/^\.\//, "", norm)
      if (norm ~ /^\// || norm ~ /(^|\/)\.\.(\/|$)/) next
      if (norm == "holywisp-" target "/holywisp") {
        best1 = raw
      } else if (norm == "holywisp") {
        if (best2 == "") best2 = raw
      } else if (norm ~ /(^|\/)holywisp$/) {
        if (best3 == "") best3 = raw
      }
    }
    END {
      if (best1 != "") print best1
      else if (best2 != "") print best2
      else if (best3 != "") print best3
    }
  '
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
    die "sha256sum, shasum, or openssl is required to verify downloads"
  fi
}

sh_quote() {
  printf '%s' "$1" | sed "s/'/'\\\\''/g"
}

# Prints "elf", "macho" or "other" from the first four bytes of a regular file.
magic_kind() {
  [ -f "$1" ] || { echo other; return 0; }
  m="$(od -An -tx1 -N4 "$1" 2>/dev/null | tr -d ' \n')"
  case "$m" in
    7f454c46) echo elf ;;
    cffaedfe|cafebabe|feedfacf) echo macho ;;
    *) echo other ;;
  esac
}

# MAJOR.MINOR.PATCH out of "holywisp version 0.5.8+abc123" (or "v0.5.8", "0.5.8-nightly"), empty if none.
ver_of() {
  printf '%s\n' "$1" | awk '{for (i = 1; i <= NF; i++) if ($i ~ /^v?[0-9]+\.[0-9]+\.[0-9]+/) {
    v = $i; sub(/^v/, "", v); match(v, /^[0-9]+\.[0-9]+\.[0-9]+/); print substr(v, 1, RLENGTH); exit } }'
}

# Prints 1 when version $1 is older than $2 (numeric, major then minor then patch), else 0.
ver_lt() {
  awk -v a="$1" -v b="$2" 'BEGIN {
    split(a, x, "."); split(b, y, ".")
    for (i = 1; i <= 3; i++) {
      if (x[i] + 0 < y[i] + 0) { print 1; exit }
      if (x[i] + 0 > y[i] + 0) { print 0; exit }
    }
    print 0 }'
}

# The version the release being installed must report: from --release-tag vX.Y.Z, else from where
# /releases/latest redirects. Empty when it cannot be resolved (a --source install, or no curl).
resolve_expected_ver() {
  if [ -n "$SOURCE_DIR" ]; then
    return 0
  fi
  if [ "$RELEASE_TAG" != "latest" ]; then
    ver_of "$RELEASE_TAG"
    return 0
  fi
  if command -v curl >/dev/null 2>&1; then
    final="$(curl -fsSLI -o /dev/null -w '%{url_effective}' "${RELEASE_BASE%/}/$REPO_SLUG/releases/latest" 2>/dev/null || true)"
    ver_of "${final##*/}"
  fi
}

TARGET="$(detect_target)"
EXPECTED_VER="$(resolve_expected_ver || true)"
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/holywisp-install.XXXXXX")"
cleanup() {
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

NATIVE_DIR="$HOME_DIR/bin"
NATIVE_BIN="$NATIVE_DIR/holywisp-bin"
STAGED_BIN="$TMP_DIR/holywisp-bin"
ASSET_DESC=""
ASSET_SHA=""

if [ -n "$SOURCE_DIR" ]; then
  FOUND=""
  for cand in \
    "$SOURCE_DIR/holywisp" \
    "$SOURCE_DIR/build/release/holywisp" \
    "$SOURCE_DIR/build/holywisp"
  do
    if [ -f "$cand" ]; then
      FOUND="$cand"
      break
    fi
  done
  [ -n "$FOUND" ] || die "no native binary found in '$SOURCE_DIR' (checked holywisp, build/release/holywisp, build/holywisp)"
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
  echo "$PROG: fetching $RELEASE_URL/SHA256SUMS"
  fetch_file "$RELEASE_URL/SHA256SUMS" "$SUMS_FILE" ||
    die "could not download $RELEASE_URL/SHA256SUMS. The release may not be published yet. Nothing was installed or changed."

  ASSET_NAME="holywisp-$TARGET.tar.gz"
  ASSET_LINE="$(awk -v name="$ASSET_NAME" '
    {
      sub(/\r$/, "")
      if ($0 ~ /^[[:space:]]*$/ || $0 ~ /^[[:space:]]*#/) next
      f = $2
      sub(/^\*/, "", f)
      sub(/^\.\//, "", f)
      if (f == name) { print; exit }
    }
  ' "$SUMS_FILE")"
  [ -n "$ASSET_LINE" ] ||
    die "$RELEASE_URL/SHA256SUMS lists no $ASSET_NAME. The native release for $TARGET is not published yet. Nothing was installed or changed."

  EXPECTED_SHA="$(printf '%s\n' "$ASSET_LINE" | awk '{print tolower($1)}')"
  if ! printf '%s\n' "$EXPECTED_SHA" | awk '/^[0-9a-f]{64}$/ { ok = 1 } END { exit(ok ? 0 : 1) }'; then
    die "$RELEASE_URL/SHA256SUMS has an invalid SHA-256 entry for $ASSET_NAME ('$EXPECTED_SHA'). Nothing was installed or changed."
  fi
  ARCHIVE_FILE="$TMP_DIR/$ASSET_NAME"
  echo "$PROG: downloading $ASSET_NAME ($TARGET)"
  fetch_file "$RELEASE_URL/$ASSET_NAME" "$ARCHIVE_FILE" ||
    die "could not download $RELEASE_URL/$ASSET_NAME. Nothing was installed or changed."
  ACTUAL_SHA="$(sha256_file "$ARCHIVE_FILE")"
  [ "$ACTUAL_SHA" = "$EXPECTED_SHA" ] ||
    die "SHA-256 mismatch for $ASSET_NAME (expected $EXPECTED_SHA, got $ACTUAL_SHA). Nothing was installed or changed."
  echo "$PROG: verified sha256 $ACTUAL_SHA"

  EXTRACT_DIR="$TMP_DIR/extract"
  mkdir -p "$EXTRACT_DIR"
  ENTRY="$(find_archive_binary "$ARCHIVE_FILE" "$TARGET")"
  if [ -z "$ENTRY" ]; then
    LISTING="$(tar -tzf "$ARCHIVE_FILE" 2>/dev/null | head -n 10 | tr '\n' ' ' || true)"
    die "archive $ASSET_NAME contains no 'holywisp' binary (entries: ${LISTING:-unreadable}). Nothing was installed or changed."
  fi
  tar -xzf "$ARCHIVE_FILE" -C "$EXTRACT_DIR" "$ENTRY" ||
    die "failed to extract '$ENTRY' from $ASSET_NAME. Nothing was installed or changed."
  EXTRACTED_BIN="$EXTRACT_DIR/${ENTRY#./}"
  [ -f "$EXTRACTED_BIN" ] || die "extracted member '$ENTRY' from $ASSET_NAME is not a regular file. Nothing was installed or changed."
  cp "$EXTRACTED_BIN" "$STAGED_BIN"
  chmod 755 "$STAGED_BIN"
  ASSET_SHA="$EXPECTED_SHA"
  ASSET_DESC="$ASSET_NAME ($ENTRY)"
fi

# Refuse to install anything that is not a native executable that has the CLI verbs
# (an old release answers `version` with "unexpected argument").
[ "$(magic_kind "$STAGED_BIN")" != "other" ] ||
  die "$ASSET_DESC is not a native executable (no ELF or Mach-O header). Nothing was installed or changed."
"$STAGED_BIN" version >/dev/null 2>&1 ||
  die "$ASSET_DESC does not understand 'holywisp version', so it is too old for this installer (no add, doctor or setup). Publish a newer release. Nothing was installed or changed."

if [ -n "$EXPECTED_VER" ]; then
  STAGED_VER="$(ver_of "$("$STAGED_BIN" version 2>&1 | sed -n '1p' || true)")"
  if [ -z "$STAGED_VER" ] || [ "$(ver_lt "$STAGED_VER" "$EXPECTED_VER")" = "1" ]; then
    die "the downloaded binary ($ASSET_DESC) reports ${STAGED_VER:-no version}, older than the release $EXPECTED_VER. Nothing was installed or changed."
  fi
fi

# Clean install: the whole previous $HOME_DIR is moved aside to $HOME_DIR.bak-<UTC timestamp> and a
# fresh one is created, so an ELF left by an older release (one that still needs libcrypt.so.1, say)
# can never survive a "successful" install. Nothing is deleted; the old tree is kept whole.
# This runs only after the new binary was downloaded, verified and answered `version`, so a failed
# download never leaves the box without its previous install.
if [ -e "$HOME_DIR" ] || [ -L "$HOME_DIR" ]; then
  OLD_LINE=""
  if [ -f "$HOME_DIR/bin/holywisp-bin" ] && [ ! -L "$HOME_DIR/bin/holywisp-bin" ]; then
    OLD_LINE="$("$HOME_DIR/bin/holywisp-bin" version 2>&1 | sed -n '1p' || true)"
    [ -n "$OLD_LINE" ] || OLD_LINE="does not run"
  fi
  ASIDE="$HOME_DIR.bak-$(date -u +%Y%m%d%H%M%S)"
  mv "$HOME_DIR" "$ASIDE" || die "cannot move $HOME_DIR aside to $ASIDE. Nothing was changed."
  echo "$PROG: moved the previous install aside (clean install)"
  echo "$PROG:   from: $HOME_DIR${OLD_LINE:+ (holywisp-bin: $OLD_LINE)}"
  echo "$PROG:   to:   $ASIDE"
  echo "$PROG:   nothing was deleted; remove $ASIDE yourself when you no longer need it"
fi

mkdir -p "$NATIVE_DIR" "$BIN_DIR"
chmod 700 "$HOME_DIR" 2>/dev/null || true

# Atomic swap into $NATIVE_BIN so running processes never hit ETXTBSY.
TMP_INSTALL="$NATIVE_DIR/.holywisp-bin.tmp.$$"
cp "$STAGED_BIN" "$TMP_INSTALL"
chmod 755 "$TMP_INSTALL"
mv "$TMP_INSTALL" "$NATIVE_BIN"

HOME_Q="$(sh_quote "$HOME_DIR")"
BIN_Q="$(sh_quote "$BIN_DIR")"
NATIVE_Q="$(sh_quote "$NATIVE_BIN")"

# Moves a pre-existing $dest out of the way unless it is a shim this installer wrote.
# A Node shim (HOLYWISP_NODE_BIN, cli.mjs, server.mjs, exec node) or a native binary or
# anything else is kept as $dest.bak-<timestamp> and reported; it never wins silently.
backup_stale() {
  dest="$1"
  [ -e "$dest" ] || [ -L "$dest" ] || return 0
  if [ -f "$dest" ] && [ ! -L "$dest" ] && grep -Fqs "exec '$NATIVE_Q'" "$dest" 2>/dev/null &&
    ! grep -Eqs 'HOLYWISP_NODE_BIN|cli\.mjs|server\.mjs|exec "?node' "$dest" 2>/dev/null; then
    return 0
  fi
  if [ -L "$dest" ]; then
    why="symlink to $(readlink "$dest" 2>/dev/null || echo '?')"
  elif [ "$(magic_kind "$dest")" != "other" ]; then
    why="native binary"
  elif grep -Eqs 'HOLYWISP_NODE_BIN|cli\.mjs|server\.mjs|exec "?node' "$dest" 2>/dev/null; then
    why="Node.js shim"
  else
    why="not a native holywisp shim"
  fi
  size="$(wc -c <"$dest" 2>/dev/null | tr -d ' ' || echo '?')"
  bak_path="${dest}.bak-$(date -u +%Y%m%d%H%M%S)"
  mv "$dest" "$bak_path"
  echo "$PROG: replaced $dest ($why, $size bytes)"
  echo "$PROG:   backup: $bak_path"
}

write_shim() {
  dest="$1"
  extra_arg="$2"
  backup_stale "$dest"
  tmp_shim="$dest.tmp.$$"
  {
    printf '#!/bin/sh\n'
    printf "if [ -z \"\${HOLYWISP_HOME:-}\" ]; then HOLYWISP_HOME='%s'; fi\n" "$HOME_Q"
    printf "if [ -z \"\${HOLYWISP_BIN_DIR:-}\" ]; then HOLYWISP_BIN_DIR='%s'; fi\n" "$BIN_Q"
    printf 'export HOLYWISP_HOME HOLYWISP_BIN_DIR\n'
    if [ -z "$extra_arg" ]; then
      printf "hw_bin='%s'\n" "$NATIVE_Q"
      cat <<'GUARD'
case "${1:-}" in update|self-update|self-install)
  if ! "$hw_bin" version >/dev/null 2>&1; then
    hw_err="$("$hw_bin" version 2>&1 | sed -n '1p')"
    hw_so="$(echo "$hw_err" | sed -n 's/.*loading shared libraries: \([^:]*\):.*/\1/p')"
    if [ -n "$hw_so" ]; then hw_why="missing $hw_so"; else hw_why="$hw_err"; fi
    echo "holywisp: your installed binary cannot run on this system ($hw_why); reinstalling from the published release" >&2
    hw_tmp="$(mktemp "${TMPDIR:-/tmp}/holywisp-install.XXXXXX")" || exit 1
    hw_url="https://raw.githubusercontent.com/${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}/master/install.sh"
    if command -v curl >/dev/null 2>&1; then curl -fsSL "$hw_url" -o "$hw_tmp" || exit 1;
    else wget -qO "$hw_tmp" "$hw_url" || exit 1; fi
    sh "$hw_tmp"; hw_rc=$?; rm -f "$hw_tmp"; exit "$hw_rc"
  fi ;;
esac
GUARD
    fi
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

# The old npm-era install left a Node entry point behind in $HOME_DIR/mcp (cli.mjs,
# server.mjs, lib/). Nothing in a native install reads it, so when it holds one of those
# entry points the whole tree is reported and removed.
STALE_MCP="$HOME_DIR/mcp"
if [ -e "$STALE_MCP/cli.mjs" ] || [ -e "$STALE_MCP/server.mjs" ]; then
  echo "$PROG: found stale Node-era tree $STALE_MCP ($(find "$STALE_MCP" -type f 2>/dev/null | wc -l | tr -d ' ') files)"
  rm -rf "$STALE_MCP"
  echo "$PROG:   removed $STALE_MCP (cli.mjs, server.mjs and lib/ are gone, no Node entry point is left)"
fi

INSTALLED_VER="$("$NATIVE_BIN" version 2>/dev/null | sed -n '1p' || true)"
[ -n "$INSTALLED_VER" ] || INSTALLED_VER="unknown"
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
            echo "$PROG: updated PATH in $rc (open a new shell or run: $EXPORT_LINE)"
            break
          fi
        done
      fi
      ;;
  esac
fi

INSTALLED_NUM="$(ver_of "$INSTALLED_VER")"
if [ -n "$EXPECTED_VER" ] && { [ -z "$INSTALLED_NUM" ] || [ "$(ver_lt "$INSTALLED_NUM" "$EXPECTED_VER")" = "1" ]; }; then
  echo "$PROG: installed $NATIVE_BIN is version ${INSTALLED_NUM:-unknown}, expected at least $EXPECTED_VER, run install.sh again" >&2
  exit 1
fi

echo "$PROG: installed $INSTALLED_VER ($TARGET)"
echo "  Home:    $HOME_DIR"
echo "  Bin:     $BIN_DIR"
echo "  Shims:   $BIN_DIR/holywisp, $BIN_DIR/holywisp-mcp (sh, exec the native binary)"
echo "  Native:  $NATIVE_BIN ($ASSET_DESC)"
echo "  sha256:  $ASSET_SHA"
if command -v file >/dev/null 2>&1; then
  echo "  file:    $(file -b "$NATIVE_BIN")"
else
  echo "  file:    $(magic_kind "$NATIVE_BIN") executable (header check; the file(1) tool is not installed)"
fi
echo "  Version: $INSTALLED_VER"

# Audit of every other holywisp on this box. Nothing is deleted. For each candidate that exists it
# prints the path, whether it is a shell shim or an ELF, the version it reports, and whether that is
# NEWER or OLDER than what was just installed. A holywisp earlier on PATH than the one just installed
# wins silently, which is how a stale binary keeps running after an upgrade, so that one is named
# loudly with the exact fix command, and the script fails when it is older (or does not run).
AUDITED=""
AUD_STATUS=""
audit_one() {
  p="$1"
  [ -n "$p" ] && [ -f "$p" ] || return 0
  if printf '%s\n' "$AUDITED" | grep -Fxq -- "$p"; then
    return 0
  fi
  AUDITED="$AUDITED
$p"
  rp="$(readlink -f "$p" 2>/dev/null || true)"
  [ -n "$rp" ] || rp="$p"
  line=""
  if [ "$(magic_kind "$rp")" != "other" ]; then
    kind="ELF/native binary"
  elif [ "$(head -c2 "$rp" 2>/dev/null)" = "#!" ]; then
    kind="shell shim"
  else
    kind="unknown file"
  fi
  if [ "$kind" = "shell shim" ] && grep -Eqs 'HOLYWISP_NODE_BIN|cli\.mjs|server\.mjs|exec "?node' "$rp" 2>/dev/null; then
    kind="Node.js shim"
    AUD_STATUS="OLDER (a Node.js shim, not run)"
  else
    line="$("$p" version 2>&1 | sed -n '1p' || true)"
    num="$(ver_of "$line")"
    if [ -z "$num" ]; then
      AUD_STATUS="DOES NOT RUN (${line:-no output})"
    elif [ -z "$INSTALLED_NUM" ]; then
      AUD_STATUS="version $num (installed version unknown, not compared)"
    elif [ "$(ver_lt "$num" "$INSTALLED_NUM")" = "1" ]; then
      AUD_STATUS="OLDER than $INSTALLED_NUM"
    elif [ "$(ver_lt "$INSTALLED_NUM" "$num")" = "1" ]; then
      AUD_STATUS="NEWER than $INSTALLED_NUM"
    else
      AUD_STATUS="same version as the install ($INSTALLED_NUM)"
    fi
  fi
  echo "$PROG: audit: $p"
  [ "$rp" = "$p" ] || echo "$PROG:   resolves to: $rp"
  echo "$PROG:   kind:    $kind"
  echo "$PROG:   reports: ${line:-n/a}"
  echo "$PROG:   status:  $AUD_STATUS"
}

SHADOW="$(command -v holywisp 2>/dev/null || true)"
INSTALLED_SHIM="$BIN_DIR/holywisp"
SHADOW_STATUS=""
echo "$PROG: auditing every holywisp on this box (nothing is deleted)"
if [ -n "$SHADOW" ]; then
  audit_one "$SHADOW"
  SHADOW_STATUS="$AUD_STATUS"
fi
audit_one "$HOME/.local/bin/holywisp"
audit_one "$INSTALLED_SHIM"
audit_one "$NATIVE_BIN"
audit_one "$HOME/.holywisp/bin/holywisp"
audit_one "$HOME/.holywisp/bin/holywisp-bin"
audit_one "$HOME/.local/libexec/holywisp"
audit_one "$HOME/.local/libexec/holywisp-bin"
audit_one "$HOME/.local/libexec/holywisp/holywisp"
audit_one "$HOME/.local/libexec/holywisp/holywisp-bin"
audit_one "/usr/local/bin/holywisp"
audit_one "/usr/local/libexec/holywisp"
audit_one "$HOME/bin/holywisp"
audit_one "/usr/bin/holywisp"
OLD_IFS="$IFS"
IFS=':'
for pdir in ${PATH:-}; do
  [ -n "$pdir" ] || continue
  audit_one "$pdir/holywisp"
done
IFS="$OLD_IFS"

if [ -n "$SHADOW" ] && [ "$SHADOW" != "$INSTALLED_SHIM" ] &&
  [ "$(readlink -f "$SHADOW" 2>/dev/null || echo "$SHADOW")" != "$(readlink -f "$INSTALLED_SHIM" 2>/dev/null || echo "$INSTALLED_SHIM")" ]; then
  echo "$PROG: WARNING: 'holywisp' on your PATH is $SHADOW, not $INSTALLED_SHIM, so it shadows this install." >&2
  case "$SHADOW_STATUS" in
    OLDER*|"DOES NOT RUN"*)
      if [ -w "$(dirname "$SHADOW")" ]; then
        FIX_CMD="rm -f '$(sh_quote "$SHADOW")' && hash -r"
      else
        FIX_CMD="sudo rm -f '$(sh_quote "$SHADOW")' && hash -r"
      fi
      echo "$PROG: WARNING: $SHADOW is OLDER than the version just installed or cannot run: $SHADOW_STATUS" >&2
      echo "$PROG: WARNING: 'holywisp' will NOT be the version you just installed. Fix it with exactly:" >&2
      echo "$PROG: WARNING:   $FIX_CMD" >&2
      echo "$PROG: WARNING: or put $BIN_DIR before $(dirname "$SHADOW") in PATH, then run: hash -r" >&2
      SHADOWED=1
      ;;
    *)
      echo "$PROG: WARNING: remove it or put $BIN_DIR first in PATH, then run: hash -r" >&2
      ;;
  esac
fi

if [ "${SHADOWED:-0}" = "1" ] && [ "$RUN_SETUP" != "1" ]; then
  exit 1
fi

if [ "$RUN_SETUP" = "1" ]; then
  export PATH="$BIN_DIR:$PATH"
  export HOLYWISP_HOME="$HOME_DIR"
  export HOLYWISP_BIN_DIR="$BIN_DIR"
  EXTRA_FLAGS=""
  if [ "$OFFLINE" = "1" ]; then
    EXTRA_FLAGS="--offline"
  fi
  echo "--- holywisp setup ---"
  SETUP_RC=0
  "$NATIVE_BIN" setup --home "$HOME_DIR" --bin-dir "$BIN_DIR" $EXTRA_FLAGS || SETUP_RC=$?
  echo "--- holywisp doctor ---"
  DOCTOR_RC=0
  "$NATIVE_BIN" doctor --home "$HOME_DIR" --bin-dir "$BIN_DIR" $EXTRA_FLAGS || DOCTOR_RC=$?
  if [ "$SETUP_RC" -ne 0 ]; then
    exit "$SETUP_RC"
  fi
  exit "$DOCTOR_RC"
fi
