# holywisp-roblox-studio-mcp

Roblox Studio-parity MCP server for holyWisp (`stdio` JSON-RPC 2.0), covering both local/in-page Web Studio DataModel tooling and authenticated live RCC server jack-in against `/rcc/internal/debug/*`.

## Studio tools
- `search_game_tree`
- `get_instance_properties`
- `set_instance_property`
- `set_cframe`
- `insert_model`
- `script_read`
- `multi_edit`
- `run_code` / `execute_luau`
- `get_console_output`
- `start_stop_play` / `get_studio_mode`

## Live RCC debug tools (requires `HW_RCC_DEBUG_TOKEN >= 24 chars`)
- `list_live_rooms`
- `list_live_players`
- `inspect_live_room`
- `verify_player_tool`
- `live_equip_tool`

## Run tests
```bash
node --test mcp/roblox-studio/test/studio_mcp.test.mjs
```
