/*
 * src/engine/luau_roblox_api.h - Roblox API surface (game, workspace, script, Instance, Part,
 * Model, Vector3, CFrame, Color3, UDim2, RunService, TweenService, RemoteEvent, task/wait/spawn/
 * delay) bound onto a sandboxed hw_luau_vm. All time and scheduling come from the lobby tick.
 */
#ifndef HOLYWISP_ENGINE_LUAU_ROBLOX_API_H
#define HOLYWISP_ENGINE_LUAU_ROBLOX_API_H

#include "luau_vm.h"

#include <stdint.h>

typedef void (*hw_luau_remote_fn)(void *ctx, const char *event_name, const hw_luau_val *args, int nargs);

// Install all Roblox globals and services into vm. Returns 0 on success, -1 on failure.
int hw_luau_roblox_register(hw_luau_vm *vm);

// Advance deterministic simulation to (tick, dt): resets per-tick step budget, fires due
// task.delay/spawn callbacks, advances active TweenService tweens, and fires RunService.Stepped
// and RunService.Heartbeat. Returns HW_LUAU_OK or the first error encountered.
hw_luau_err hw_luau_roblox_tick(hw_luau_vm *vm, uint64_t tick, double dt);

// Optional host callback invoked when a script calls RemoteEvent:FireClient / FireAllClients / FireServer.
void hw_luau_roblox_set_remote_cb(hw_luau_vm *vm, hw_luau_remote_fn cb, void *ctx);

// Host helpers to interact with the workspace / instances.
hw_luau_val hw_luau_roblox_workspace(hw_luau_vm *vm);
hw_luau_val hw_luau_roblox_create_part(hw_luau_vm *vm, const char *name);
hw_luau_val hw_luau_roblox_find_child(hw_luau_val parent, const char *name);

// Fire part.Touched(other) signal listeners.
hw_luau_err hw_luau_roblox_fire_touched(hw_luau_vm *vm, hw_luau_val part, hw_luau_val other);

// Fire RemoteEvent.OnServerEvent(args...) listeners.
hw_luau_err hw_luau_roblox_fire_remote_server(hw_luau_vm *vm, hw_luau_val remote, const hw_luau_val *args, int nargs);

// Read/write a Part's Position Vector3 from host C code.
int hw_luau_roblox_get_part_pos(hw_luau_val part, double out_xyz[3]);
int hw_luau_roblox_set_part_pos(hw_luau_vm *vm, hw_luau_val part, double x, double y, double z);

#endif
