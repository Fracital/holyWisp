# Browser API for luau_lift.wasm and Luau VM

This document describes the C ABI exported by `luau_lift.wasm` (built with Emscripten `emcc` from `src/studio_decomp/Makefile.lift`, staged at `tools/roblox-astro/public/studio-wasm/luau_lift.wasm` with glue `luau_lift.js`).

## Loading the module

```ts
import createLuauLift from '/studio-wasm/luau_lift.js';
const mod = await createLuauLift();
```

Build settings:

- `MODULARIZE=1`, `EXPORT_NAME=createLuauLift`, `EXPORT_ES6=1`
- `ALLOW_MEMORY_GROWTH=1`, `INITIAL_MEMORY=16777216`, `STACK_SIZE=1048576`
- `ENVIRONMENT=web,worker,node`

## Lifter exports

| Export | Signature | Description |
| --- | --- | --- |
| `_luau_lift_alloc` | `(size: number) => number` | Allocate bytes in WASM heap for input bytecode. |
| `_luau_lift_free` | `(ptr: number) => void` | Free input buffers or returned strings. |
| `_luau_lift_bytes` | `(ptr: number, len: number, flags: number) => number` | Lift bytecode to NUL-terminated UTF-8 string. Flags: `1` = JSON, `2` = stats header, `4` = proto dump. |
| `_luau_lift_string` | `(ptr: number, len: number) => number` | Convenience wrapper calling `luau_lift_bytes(ptr, len, 2)` (lifted Luau source with header). |
| `_luau_lift_stats_json` | `(ptr: number, len: number) => number` | Return JSON coverage summary only (`total_insns`, `covered_insns`, `partial_insns`, `uncovered_insns`, `coverage_pct`, `lift_status`, `reasons`). |
| `_luau_lift_version` | `() => number` | Return static version string (`luau_lift/1.0.0`). |

## VM exports

| Export | Signature | Description |
| --- | --- | --- |
| `_luau_vm_new` | `() => number` | Allocate a new register-based Luau VM instance with Roblox Studio host API bindings. |
| `_luau_vm_free` | `(vm: number) => void` | Free VM instance and owned state. |
| `_luau_vm_load` | `(vm: number, ptr: number, len: number) => number` | Parse and load Luau bytecode (v3-v10, incl. v7/t3 and constant tag 8). Returns main proto id or `-1`. |
| `_luau_vm_call` | `(vm: number, protoId: number, argsJsonPtr: number) => number` | Execute proto and return JSON `{ ok, steps, result, output, dom_ops }`. |
| `_luau_vm_string` | `(vm: number, ptr: number, len: number) => number` | Load and run main proto in one call. |
| `_luau_vm_drain_dom_ops` | `(vm: number) => number` | Drain recorded DOM command JSON array and reset buffer. |
| `_luau_vm_eval_source` | `(vm: number, ptr: number, len: number) => number` | Source-mode loader: scan and execute core Roblox API calls (`GetService`, `Instance.new`, `Define/GetFast*`) from plaintext Luau source. |
| `_luau_vm_instances_json` | `(vm: number) => number` | Return JSON array of live instances: `[{ id, parentId, className, name, props: { ... } }]` for Explorer, Properties, and Viewport. |
| `_luau_vm_services_json` | `(vm: number) => number` | Return JSON array of unique service names requested via `GetService`. |
| `_luau_vm_output_json` | `(vm: number) => number` | Return JSON array of `print` / `warn` output lines for the Output console. |
| `_luau_vm_error` | `(vm: number) => number` | Return last error string pointer. |
| `_luau_vm_free_str` | `(ptr: number) => void` | Free a string returned by VM exports. |
| `_luau_vm_version` | `() => number` | Return static version string (`luau_vm/1.0.0`). |
| `_luau_vm_dom_op_count` | `(vm: number) => number` | Lifetime count of DOM operations emitted by executed bytecode. |

## DOM op schema

Each element in `dom_ops` is produced directly by executed Luau bytecode calls:

- `{"op":"createInstance","id":1,"className":"Frame"}`
- `{"op":"setProp","id":1,"key":"Name","value":"VmFrame"}`
- `{"op":"setParent","id":1,"parentId":0}`
- `{"op":"getService","name":"CoreGui"}`
- `{"op":"methodCall","method":"FindFirstChild"}`

The host page (`tools/roblox-astro/src/lib/luau-vm-bridge.ts`) replays each op into real DOM nodes tagged with `data-luau-vm="1"`.
