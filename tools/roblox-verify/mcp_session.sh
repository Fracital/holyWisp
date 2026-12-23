#!/usr/bin/env bash
# Drive one holywisp MCP stdio session from a call list on stdin and print each real response.
# Line format: toolName<TAB>argsJson   or   SLEEP<TAB>seconds   (a pause between calls).
# Studio state (insert_model, set_cframe, start_stop_play, ...) lives in the MCP process, so every
# call that must see another's effect has to be in the same session.
# HW_MCP_BIN picks the binary and its argument, e.g. "/tmp/sinterp/holywisp mcp" for a fresh build;
# the default is the installed holywisp-mcp. MAXW caps the printed width of each response.
set -u
BIN=${HW_MCP_BIN:-holywisp-mcp}
mapfile -t L
FIFO=$(mktemp -u); mkfifo "$FIFO"
{
  echo '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"roblox-verify","version":"1"}}}'
  echo '{"jsonrpc":"2.0","method":"notifications/initialized"}'
  i=10
  for l in "${L[@]}"; do
    n=${l%%$'\t'*}; a=${l#*$'\t'}
    if [ "$n" = SLEEP ]; then sleep "$a"; continue; fi
    echo "{\"jsonrpc\":\"2.0\",\"id\":$i,\"method\":\"tools/call\",\"params\":{\"name\":\"$n\",\"arguments\":$a}}"
    i=$((i+1))
    sleep 0.15
  done
  sleep 1
} | timeout 300 $BIN > "$FIFO" 2>/dev/null &
exec 3< "$FIFO"
read -r _init <&3
for l in "${L[@]}"; do
  n=${l%%$'\t'*}
  [ "$n" = SLEEP ] && { echo "SLEEP ${l#*$'\t'}s"; continue; }
  read -r r <&3
  echo "CALL ${l/$'\t'/ }"; echo "  -> $r" | cut -c1-${MAXW:-1200}
done
exec 3<&-; rm -f "$FIFO"
