#!/usr/bin/env bash
# Live receipts: a real holywisp server on loopback with the rcc_rooms module, two real network
# players (rcc_live_peer over WebSocket), and the Roblox MCP tools pointed at it.
# Usage: live_run.sh <holywisp-binary> <live-peer-binary> <real-data-dir>
set -eu
HW=$1; PEER=$2; DATA=$3
ROOT=$(cd "$(dirname "$0")" && pwd)
L=/tmp/hwv/live; PORT=18860
export HW_RCC_DEBUG_TOKEN=holywisp-live-token-0123456789abcdef
BASE="http://127.0.0.1:$PORT"
R=$(curl -s -m 3 -X POST -H 'Content-Type: application/json' -d '{"place":"200001"}' $BASE/rcc/rooms | sed 's/.*"id":"\([0-9a-f]*\)".*/\1/')
echo "room=$R"
tk() { curl -s -m 3 -X POST -H "Cookie: hw_roblox_sid=test-session-token" $BASE/rcc/rooms/$R/join | sed 's/.*"joinUrl":"\([^"]*\)".*/\1/'; }
$PEER $PORT "$(tk)" 46 > $L/peerA.log 2>&1 &
sleep 0.3
$PEER $PORT "$(tk)" 45 > $L/peerB.log 2>&1 &
sleep 3
B="\"baseUrl\":\"$BASE\",\"roomId\":\"$R\""
{
printf 'list_live_rooms\t{"baseUrl":"%s"}\n' "$BASE"
printf 'inspect_live_room\t{%s}\n' "$B"
printf 'list_live_players\t{%s}\n' "$B"
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":1}\n' "$B"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":1}\n' "$B"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":1}\n' "$B"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":1,"hand":"left"}\n' "$B"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":1,"hand":"right"}\n' "$B"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_set_arms\t{%s,"sessionId":1,"arm":"right","shoulder":1.2,"elbow":0.5}\n' "$B"
printf 'SLEEP\t1.5\n'
printf 'list_live_players\t{%s}\n' "$B"
printf 'live_set_arms\t{%s,"sessionId":1,"arm":"right","clear":true}\n' "$B"
printf 'live_equip_tool\t{%s,"slot":0,"sessionId":1}\n' "$B"
printf 'SLEEP\t1.5\n'
printf 'verify_player_tool\t{%s,"toolName":"Sword","sessionId":1}\n' "$B"
printf 'list_live_players\t{%s}\n' "$B"
printf 'inspect_live_room\t{%s}\n' "$B"
# sweep: 40 samples of the live room 0.4 s apart while both players keep walking
printf 'live_equip_tool\t{%s,"slot":1,"sessionId":1,"hand":"right"}\n' "$B"
for i in $(seq 1 40); do printf 'list_live_players\t{%s}\n' "$B"; printf 'SLEEP\t0.4\n'; done
} > $L/calls.txt
HW_MCP_BIN="$HW mcp" MAXW=${MAXW:-6000} "$ROOT/mcp_session.sh" < $L/calls.txt
wait
echo "--- peer A"; cat $L/peerA.log; echo "--- peer B"; cat $L/peerB.log
