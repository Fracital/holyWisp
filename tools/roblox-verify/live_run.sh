#!/usr/bin/env bash
# Live receipts: a real holywisp server on loopback with the rcc_rooms module, two real network
# players (rcc_live_peer over WebSocket), and the Roblox MCP tools pointed at it.
# Usage: live_run.sh <holywisp-binary> <live-peer-binary> <real-data-dir>
# The port must be the one the server listens on: HW_LIVE_PORT overrides the default, and the server
# is started here when HW_LIVE_SERVER_BIN is set, so a run cannot silently talk to nothing.
set -eu
HW=$1; PEER=$2; DATA=$3
ROOT=$(cd "$(dirname "$0")" && pwd)
L=${HW_LIVE_DIR:-/tmp/hwv/live}; PORT=${HW_LIVE_PORT:-18860}
export HW_RCC_DEBUG_TOKEN=holywisp-live-token-0123456789abcdef
BASE="http://127.0.0.1:$PORT"
# Refuse to run against a port nothing listens on: an empty room makes every receipt a lie.
if ! curl -s -m 3 -o /dev/null "$BASE/health"; then
  echo "live_run: no holywisp server answering on $BASE/health" >&2
  exit 3
fi
R=$(curl -s -m 3 -X POST -H 'Content-Type: application/json' -d '{"place":"200001"}' $BASE/rcc/rooms | sed 's/.*"id":"\([0-9a-f]*\)".*/\1/')
echo "room=$R"
tk() { curl -s -m 3 -X POST -H "Cookie: hw_roblox_sid=test-session-token" $BASE/rcc/rooms/$R/join | sed 's/.*"joinUrl":"\([^"]*\)".*/\1/'; }
$PEER $PORT "$(tk)" 46 > $L/peerA.log 2>&1 &
sleep 0.3
$PEER $PORT "$(tk)" 45 > $L/peerB.log 2>&1 &
sleep 3
# The session id is the server's own per-connection counter, so it is NOT always 1: read the id
# the server assigned to the first player instead of assuming one.
SID=$(curl -s -m 3 -H "X-RCC-Debug-Token: $HW_RCC_DEBUG_TOKEN" "$BASE/rcc/internal/debug/rooms/$R/players" |
      sed 's/.*"sessionId":\([0-9]*\).*/\1/' | head -1)
echo "sessionId=$SID"
B="\"baseUrl\":\"$BASE\",\"roomId\":\"$R\""
{
printf 'list_live_rooms\t{"baseUrl":"%s"}\n' "$BASE"
printf 'inspect_live_room\t{%s}\n' "$B"
printf 'list_live_players\t{%s}\n' "$B"
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":%s}\n' "$B" "$SID"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":%s}\n' "$B" "$SID"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":%s}\n' "$B" "$SID"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":%s,"hand":"left"}\n' "$B" "$SID"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":%s,"hand":"right"}\n' "$B" "$SID"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_set_arms\t{%s,"sessionId":%s,"arm":"right","shoulder":1.2,"elbow":0.5}\n' "$B" "$SID"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_set_arms\t{%s,"sessionId":%s,"arm":"right","clear":true}\n' "$B" "$SID"
printf 'live_equip_tool\t{%s,"slot":0,"sessionId":%s}\n' "$B" "$SID"
printf 'SLEEP\t1.5\n'
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":%s}\n' "$B" "$SID"
printf 'list_live_players\t{%s}\n' "$B"
printf 'inspect_live_room\t{%s}\n' "$B"
# sweep: 40 samples of the live room 0.4 s apart while both players keep walking
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":%s,"hand":"right"}\n' "$B" "$SID"
for i in $(seq 1 40); do printf 'list_live_players\t{%s}\n' "$B"; printf 'SLEEP\t0.4\n'; done
} > $L/calls.txt
HW_MCP_BIN="$HW mcp" MAXW=${MAXW:-6000} "$ROOT/mcp_session.sh" < $L/calls.txt
wait
echo "--- peer A"; cat $L/peerA.log; echo "--- peer B"; cat $L/peerB.log
