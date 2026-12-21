#!/usr/bin/env bash
# Produce the canonical experimental version string for the KrunkNative-based
# Roblox rewrite:
#   0.0.0-experimental.<short-sha>
#
# Usage:
#   scripts/krunk-experimental-version.sh              # prints 0.0.0-experimental.<7-char-sha>
#   scripts/krunk-experimental-version.sh --short-sha  # prints <7-char-sha>
#   scripts/krunk-experimental-version.sh --sha <sha>  # override commit SHA

set -euo pipefail

mode="full"
explicit_sha="${KRUNK_EXPERIMENTAL_SHA:-}"

while [ $# -gt 0 ]; do
  case "$1" in
    --short-sha)
      mode="short"
      shift
      ;;
    --sha)
      if [ $# -lt 2 ] || [ -z "${2:-}" ]; then
        echo "error: --sha requires a commit hash argument" >&2
        exit 2
      fi
      explicit_sha="$2"
      shift 2
      ;;
    -h|--help)
      cat <<'EOF'
Usage: scripts/krunk-experimental-version.sh [--short-sha] [--sha <commit>]

Prints the experimental build version in the format:
  0.0.0-experimental.<short-sha>

Resolution order for <short-sha>:
  1. --sha <commit>
  2. KRUNK_EXPERIMENTAL_SHA environment variable
  3. GITHUB_SHA environment variable
  4. git rev-parse --short=7 HEAD
EOF
      exit 0
      ;;
    *)
      echo "error: unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

raw_sha="$explicit_sha"
if [ -z "$raw_sha" ] && [ -n "${GITHUB_SHA:-}" ]; then
  raw_sha="$GITHUB_SHA"
fi
if [ -z "$raw_sha" ]; then
  if ! raw_sha="$(git rev-parse --verify HEAD 2>/dev/null)"; then
    echo "error: unable to resolve git HEAD SHA (pass --sha <commit>)" >&2
    exit 1
  fi
fi

# Normalize to lowercase and take 7 hex characters.
short_sha="$(printf '%s' "$raw_sha" | tr '[:upper:]' '[:lower:]' | cut -c1-7)"

if ! printf '%s' "$short_sha" | grep -Eq '^[0-9a-f]{7}$'; then
  echo "error: invalid commit SHA '$raw_sha' (expected at least 7 hex characters)" >&2
  exit 1
fi

if [ "$mode" = "short" ]; then
  printf '%s\n' "$short_sha"
else
  printf '0.0.0-experimental.%s\n' "$short_sha"
fi
