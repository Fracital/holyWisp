#!/usr/bin/env bash
# Zero-downtime blue/green replacement deploy for holywisp on edge.
# Uses SO_REUSEPORT overlap between abulxt-edge-wisp.service (blue) and
# abulxt-edge-wisp-green.service (green), health-probing :6001/health and
# :443 TLS for wisp.baby and roblox.int.eli.gift before stopping the old slot.
set -euo pipefail

HOST="edge"
DEST="/opt/abulxt-wisp/holywisp"
CONFIG="/etc/abulxt/holywisp.conf"
LOCAL_BIN=""
DRY_RUN=0
ROLLBACK=0
CHECK_TIMEOUT_S=25
READY_ATTEMPTS=120
HEALTH_HOSTS=("wisp.baby" "roblox.int.eli.gift")

usage() {
  cat <<EOF
Usage: $0 [options] [local-binary]
Options:
  --host <ssh-host>      Target SSH host (default: edge)
  --dest <remote-path>   Remote holywisp binary path (default: /opt/abulxt-wisp/holywisp)
  --config <path>        Remote config path (default: /etc/abulxt/holywisp.conf)
  --dry-run              Stage and validate config check only; do not swap or restart
  --rollback             Restore <dest>.prev via zero-downtime blue/green swap
  -h, --help             Show this help
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --host) HOST="$2"; shift 2 ;;
    --dest) DEST="$2"; shift 2 ;;
    --config) CONFIG="$2"; shift 2 ;;
    --dry-run) DRY_RUN=1; shift ;;
    --rollback) ROLLBACK=1; shift ;;
    -h|--help) usage; exit 0 ;;
    -*) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    *) LOCAL_BIN="$1"; shift ;;
  esac
done

if [ "$ROLLBACK" -eq 0 ]; then
  if [ -z "$LOCAL_BIN" ]; then
    if [ -x "build/release/holywisp" ]; then
      LOCAL_BIN="build/release/holywisp"
    elif [ -x "build-release/holywisp" ]; then
      LOCAL_BIN="build-release/holywisp"
    else
      echo "ERROR: no local holywisp binary found (pass path or build build/release/holywisp)" >&2
      exit 1
    fi
  fi
  if [ ! -f "$LOCAL_BIN" ]; then
    echo "ERROR: binary not found: $LOCAL_BIN" >&2
    exit 1
  fi
fi

REMOTE_TMP="${DEST}.new"
REMOTE_PREV="${DEST}.prev"

if [ "$ROLLBACK" -eq 0 ]; then
  echo "[deploy] uploading $LOCAL_BIN -> $HOST:$REMOTE_TMP"
  scp -q -o ConnectTimeout=10 "$LOCAL_BIN" "${HOST}:${REMOTE_TMP}"
fi

HOSTS_STR="${HEALTH_HOSTS[*]}"

echo "[deploy] running zero-downtime blue/green replace on $HOST (dry_run=$DRY_RUN rollback=$ROLLBACK)"
ssh -o ConnectTimeout=10 "$HOST" \
  "DEST='$DEST' TMP='$REMOTE_TMP' PREV='$REMOTE_PREV' CONFIG='$CONFIG' DRY_RUN='$DRY_RUN' ROLLBACK='$ROLLBACK' CHECK_TIMEOUT_S='$CHECK_TIMEOUT_S' READY_ATTEMPTS='$READY_ATTEMPTS' HOSTS_STR='$HOSTS_STR' bash -s" <<'REMOTE_EOF'
set -euo pipefail

run_check() {
  if command -v timeout >/dev/null 2>&1; then
    timeout -k 5 "$CHECK_TIMEOUT_S" "$@"
  else
    "$@"
  fi
}

BLUE="abulxt-edge-wisp.service"
GREEN="abulxt-edge-wisp-green.service"

# Ensure both blue and green slots have TimeoutStopSec=60s drop-in: drain-timeout-s (15s) plus slow
# app module teardown (holt ~2s, fracital_bot up to ~25s) exceeded the old 25s cap and triggered SIGKILL.
RELOAD_SYSTEMD=0
for U in "$BLUE" "$GREEN"; do
  DROP_DIR="/etc/systemd/system/${U}.d"
  DROP_FILE="${DROP_DIR}/10-fast-stop.conf"
  if [ -f "/etc/systemd/system/${U}" ]; then
    if [ ! -f "$DROP_FILE" ] || ! grep -q "TimeoutStopSec=60s" "$DROP_FILE"; then
      mkdir -p "$DROP_DIR"
      printf "[Service]\nTimeoutStopSec=60s\n" > "$DROP_FILE"
      RELOAD_SYSTEMD=1
    fi
  fi
done
if [ "$RELOAD_SYSTEMD" -eq 1 ]; then
  systemctl daemon-reload
fi

if [ "$ROLLBACK" -eq 1 ]; then
  test -f "$PREV"
  if [ "$DRY_RUN" -eq 1 ]; then
    run_check "$PREV" -t --config "$CONFIG" >/dev/null
    echo "[deploy] dry-run rollback check passed for $PREV"
    exit 0
  fi
  mv "$PREV" "$DEST"
else
  chmod 0755 "$TMP"
  echo "[deploy] validating $TMP -t --config $CONFIG (timeout ${CHECK_TIMEOUT_S}s)"
  run_check "$TMP" -t --config "$CONFIG" >/dev/null
  if [ "$DRY_RUN" -eq 1 ]; then
    rm -f "$TMP"
    echo "[deploy] dry-run validation passed; live service untouched"
    exit 0
  fi
  if [ -f "$DEST" ]; then
    cp -a "$DEST" "$PREV"
  fi
  mv "$TMP" "$DEST"
fi

if [ ! -f "/etc/systemd/system/$GREEN" ]; then
  echo "ERROR: $GREEN is not installed; refusing non-overlapping restart" >&2
  exit 1
fi

BLUE_ACT=0
GREEN_ACT=0
systemctl is-active --quiet "$BLUE" && BLUE_ACT=1 || true
systemctl is-active --quiet "$GREEN" && GREEN_ACT=1 || true
if [ "$BLUE_ACT" -eq 1 ] && [ "$GREEN_ACT" -eq 1 ]; then
  systemctl stop "$GREEN" || true
  GREEN_ACT=0
fi

if [ "$BLUE_ACT" -eq 1 ] && [ "$GREEN_ACT" -eq 0 ]; then
  OLD_UNIT="$BLUE"
  NEW_UNIT="$GREEN"
  NEW_READY="/run/holywisp/ready-green.pid"
  OLD_READY="/run/holywisp/ready-blue.pid"
else
  OLD_UNIT="$GREEN"
  NEW_UNIT="$BLUE"
  NEW_READY="/run/holywisp/ready-blue.pid"
  OLD_READY="/run/holywisp/ready-green.pid"
fi

OLD_PID=$(systemctl show "$OLD_UNIT" -p MainPID --value 2>/dev/null || true)
echo "[deploy] saving RCC room checkpoint on OLD=$OLD_UNIT (pid=${OLD_PID:-none})"
curl -sf -m 3 -X POST -H "Host: roblox.int.eli.gift" http://127.0.0.1:6001/rcc/internal/checkpoint >/dev/null 2>&1 || true
echo "[deploy] overlap: OLD=$OLD_UNIT (pid=${OLD_PID:-none}) -> NEW=$NEW_UNIT"
rm -f "$NEW_READY"
systemctl start "$NEW_UNIT"

READY_OK=0
NEW_PID=""
for _i in $(seq 1 "$READY_ATTEMPTS"); do
  if systemctl is-active --quiet "$NEW_UNIT"; then
    NEW_PID=$(systemctl show "$NEW_UNIT" -p MainPID --value 2>/dev/null || true)
    if [ -n "$NEW_PID" ] && [ "$NEW_PID" != "0" ] && [ -f "$NEW_READY" ] && [ "$(cat "$NEW_READY" 2>/dev/null || true)" = "$NEW_PID" ]; then
      LISTEN_6001=0
      LISTEN_443=0
      ss -tlnp 2>/dev/null | grep -E "pid=$NEW_PID(,|\\))" | grep -q ":6001 " && LISTEN_6001=1 || true
      ss -tlnp 2>/dev/null | grep -E "pid=$NEW_PID(,|\\))" | grep -q ":443 " && LISTEN_443=1 || true
      if [ "$LISTEN_6001" -eq 1 ] && [ "$LISTEN_443" -eq 1 ] && curl -sf --max-time 3 http://127.0.0.1:6001/health >/dev/null; then
        HOSTS_OK=1
        for H in $HOSTS_STR; do
          CODE=$(curl -s -o /dev/null -w "%{http_code}" --max-time 3 --resolve "${H}:443:127.0.0.1" "https://${H}/" || true)
          if [ "$CODE" != "200" ]; then
            HOSTS_OK=0
            break
          fi
        done
        if [ "$HOSTS_OK" -eq 1 ]; then
          READY_OK=1
          break
        fi
      fi
    fi
  else
    break
  fi
  sleep 0.25
done

if [ "$READY_OK" -ne 1 ]; then
  echo "[deploy] FAILED: $NEW_UNIT did not pass health probes; aborting and keeping $OLD_UNIT running" >&2
  journalctl -u "$NEW_UNIT" -n 25 --no-pager >&2 || true
  systemctl stop "$NEW_UNIT" || true
  if [ "$ROLLBACK" -eq 0 ] && [ -f "$PREV" ]; then
    mv "$PREV" "$DEST"
  fi
  exit 1
fi

printf "%s\n" "$NEW_PID" > /run/holywisp/holywisp.pid.tmp
chmod 0644 /run/holywisp/holywisp.pid.tmp
mv /run/holywisp/holywisp.pid.tmp /run/holywisp/holywisp.pid

echo "[deploy] verified NEW=$NEW_UNIT (pid=$NEW_PID) HTTP 200 on :6001/health and :443 ($HOSTS_STR)"
if [ "$OLD_UNIT" != "$NEW_UNIT" ] && systemctl is-active --quiet "$OLD_UNIT"; then
  # SIGTERM triggers rcc_rooms_destroy(), sending WS close 1012 so connected clients resume on NEW_UNIT.
  echo "[deploy] draining and stopping OLD=$OLD_UNIT (pid=${OLD_PID:-none})"
  systemctl stop "$OLD_UNIT"
fi
rm -f "$OLD_READY"
systemctl show "$NEW_UNIT" -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts
REMOTE_EOF
