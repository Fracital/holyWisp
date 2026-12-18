#!/bin/sh
# Cross-platform POSIX installer for holywisp CLI & MCP server (Linux / macOS / WSL).
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh
set -eu

REPO_SLUG="${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}"
BRANCH="${HOLYWISP_BRANCH:-master}"
RAW_BASE="${HOLYWISP_GITHUB_RAW:-https://raw.githubusercontent.com}"
HOME_DIR="${HOLYWISP_HOME:-$HOME/.holywisp}"
BIN_DIR="${HOLYWISP_BIN_DIR:-$HOME/.local/bin}"
MODIFY_PATH=1
if [ "${HOLYWISP_NO_MODIFY_PATH:-0}" = "1" ]; then
  MODIFY_PATH=0
fi
SOURCE_DIR=""

parse_opt_scan() {
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --home)
        if [ "$#" -ge 2 ]; then
          HOME_DIR="$2"
          shift 2
          continue
        fi
        ;;
      --bin-dir)
        if [ "$#" -ge 2 ]; then
          BIN_DIR="$2"
          shift 2
          continue
        fi
        ;;
      --source)
        if [ "$#" -ge 2 ]; then
          SOURCE_DIR="$2"
          shift 2
          continue
        fi
        ;;
      --no-path)
        MODIFY_PATH=0
        ;;
      --help|-h)
        MODIFY_PATH=0
        ;;
    esac
    shift
  done
}

parse_opt_scan "$@"

node_is_usable() {
  cand="$1"
  [ -x "$cand" ] || return 1
  major=$("$cand" -p 'parseInt(process.versions.node.split(".")[0], 10)' 2>/dev/null || echo 0)
  [ "$major" -ge 20 ] 2>/dev/null
}

find_node() {
  if [ -n "${HOLYWISP_NODE_BIN:-}" ] && node_is_usable "$HOLYWISP_NODE_BIN"; then
    printf '%s\n' "$HOLYWISP_NODE_BIN"
    return 0
  fi
  if command -v node >/dev/null 2>&1; then
    sys_node="$(command -v node)"
    if node_is_usable "$sys_node"; then
      printf '%s\n' "$sys_node"
      return 0
    fi
  fi
  for cand in \
    "$HOME/.local/opt"/node-*/bin/node \
    /opt/homebrew/bin/node \
    /usr/local/bin/node
  do
    if node_is_usable "$cand"; then
      printf '%s\n' "$cand"
      return 0
    fi
  done
  return 1
}

if ! NODE_BIN="$(find_node)"; then
  echo "holywisp install: Node.js >= 20 is required but was not found on PATH." >&2
  echo "Install Node.js 20+ (e.g. https://nodejs.org, brew install node, or apt/dnf nodejs) and re-run." >&2
  exit 1
fi

TMP_SCRIPT=""
cleanup() {
  if [ -n "$TMP_SCRIPT" ] && [ -f "$TMP_SCRIPT" ]; then
    rm -f "$TMP_SCRIPT"
  fi
}
trap cleanup EXIT INT TERM

if [ -n "$SOURCE_DIR" ] && [ -f "$SOURCE_DIR/install.mjs" ]; then
  SCRIPT_TO_RUN="$SOURCE_DIR/install.mjs"
else
  TMP_SCRIPT="$(mktemp "${TMPDIR:-/tmp}/holywisp-install.XXXXXX.mjs")"
  INSTALL_URL="${RAW_BASE%/}/${REPO_SLUG}/${BRANCH}/install.mjs"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL "$INSTALL_URL" -o "$TMP_SCRIPT"
  elif command -v wget >/dev/null 2>&1; then
    wget -qO "$TMP_SCRIPT" "$INSTALL_URL"
  else
    echo "holywisp install: curl or wget is required to download $INSTALL_URL" >&2
    exit 1
  fi
  SCRIPT_TO_RUN="$TMP_SCRIPT"
fi

HOLYWISP_NODE_BIN="$NODE_BIN" "$NODE_BIN" "$SCRIPT_TO_RUN" "$@"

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
