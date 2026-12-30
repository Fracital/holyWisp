/*
 * src/engine/luau_roblox_api.h - Roblox API surface (game, workspace, script, Instance, Part,
 * Model, Vector3, CFrame, Color3, UDim2, RunService, TweenService, RemoteEvent, task/wait/spawn/
 * delay) bound onto a sandboxed hw_luau_vm. All time and scheduling come from the lobby tick.
 */
#ifndef HOLYWISP_ENGINE_LUAU_ROBLOX_API_H
#define HOLYWISP_ENGINE_LUAU_ROBLOX_API_H

#include "luau_vm.h"

#include <stdint.h>

struct hw_rcc_place;
struct hw_physics_world;

typedef void (*hw_luau_remote_fn)(void *ctx, const char *event_name, const hw_luau_val *args, int nargs);

typedef enum hw_luau_mut_kind {
	HW_LUAU_MUT_CREATE = 1,
	HW_LUAU_MUT_DESTROY = 2,
	HW_LUAU_MUT_PROP = 3,
	HW_LUAU_MUT_PARENT = 4,
	HW_LUAU_MUT_REMOTE_CLIENT = 5,
	HW_LUAU_MUT_REMOTE_ALL = 6
} hw_luau_mut_kind;

typedef void (*hw_luau_mut_fn)(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name,
                               hw_luau_val val, const hw_luau_val *args, int nargs);

typedef enum hw_luau_era {
	HW_LUAU_ERA_CLASSIC = 0, // 2006-2012: LoadLibrary, FilteringEnabled=false, 1/30s wait(), Tool/HopperBin
	HW_LUAU_ERA_LEGACY = 1,  // 2013-2017: FilteringEnabled compat, CollectionService basics
	HW_LUAU_ERA_MODERN = 2   // 2018+: task library, FilteringEnabled=true
} hw_luau_era;

// Install all Roblox globals and services into vm. Returns 0 on success, -1 on failure.
int hw_luau_roblox_register(hw_luau_vm *vm);

// Configure place-era globals and compatibility quirks on a registered VM.
void hw_luau_roblox_set_era(hw_luau_vm *vm, hw_luau_era era);
hw_luau_era hw_luau_roblox_get_era(const hw_luau_vm *vm);

// Map a numeric Roblox place ID to its default compatibility era.
hw_luau_era hw_luau_era_for_place(uint64_t place_id);

// Advance deterministic simulation to (tick, dt): resets per-tick step budget, fires due
// task.delay/spawn callbacks, advances active TweenService tweens, and fires RunService.Stepped
// and RunService.Heartbeat. Returns HW_LUAU_OK or the first error encountered.
hw_luau_err hw_luau_roblox_tick(hw_luau_vm *vm, uint64_t tick, double dt);

// Step only TweenService active tweens or Debris scheduled destructions by dt seconds.
hw_luau_err hw_luau_roblox_step_tweens(hw_luau_vm *vm, double dt);
hw_luau_err hw_luau_roblox_step_debris(hw_luau_vm *vm, double dt);

// Optional host callback invoked when a script calls RemoteEvent:FireClient / FireAllClients / FireServer.
void hw_luau_roblox_set_remote_cb(hw_luau_vm *vm, hw_luau_remote_fn cb, void *ctx);

// Optional host callback invoked on server->client DataModel mutations and RemoteEvent sends.
void hw_luau_roblox_set_mutation_cb(hw_luau_vm *vm, hw_luau_mut_fn cb, void *ctx);

// Populate the VM's DataModel from a parsed .rbxl place. Returns hydrated instance count or -1.
int hw_luau_roblox_hydrate_place(hw_luau_vm *vm, const struct hw_rcc_place *place);

// Look up a hydrated instance by its .rbxl ref ID, or nil if not found.
hw_luau_val hw_luau_roblox_find_by_ref(hw_luau_vm *vm, int32_t ref);

// Bind the global `script` variable to the given Script/ModuleScript instance.
void hw_luau_roblox_bind_script(hw_luau_vm *vm, hw_luau_val script_inst);

// Host helpers to interact with the workspace / instances.
hw_luau_val hw_luau_roblox_workspace(hw_luau_vm *vm);
hw_luau_val hw_luau_roblox_create_part(hw_luau_vm *vm, const char *name);
hw_luau_val hw_luau_roblox_find_child(hw_luau_val parent, const char *name);

// Player lifecycle helpers (fire Players.PlayerAdded / CharacterAdded / PlayerRemoving).
hw_luau_val hw_luau_roblox_add_player(hw_luau_vm *vm, uint64_t user_id, const char *name);
hw_luau_err hw_luau_roblox_respawn_player(hw_luau_vm *vm, uint64_t user_id);
hw_luau_err hw_luau_roblox_remove_player(hw_luau_vm *vm, uint64_t user_id);
hw_luau_val hw_luau_roblox_find_player(hw_luau_vm *vm, uint64_t user_id);

// Update a player's Character HumanoidRootPart position and check Workspace BasePart overlaps
// to fire BasePart.Touched(hrp) / BasePart.TouchEnded(hrp) deterministically.
hw_luau_err hw_luau_roblox_move_player(hw_luau_vm *vm, uint64_t user_id, double x, double y, double z);

// Configure the numeric PlaceId (also used to namespace DataStoreService disk persistence).
void hw_luau_roblox_set_place_id(hw_luau_vm *vm, uint64_t place_id);

// Optionally bind a live hw_physics_world so Workspace:Raycast() queries real physics bodies.
void hw_luau_roblox_set_physics_world(hw_luau_vm *vm, struct hw_physics_world *world);

// Publish a JSON-encoded message to all in-process MessagingService subscribers for `topic`.
// Returns the number of subscribers notified.
int hw_luau_messaging_publish(const char *topic, const char *data_json);

// Interactive object signal triggers.
hw_luau_err hw_luau_roblox_fire_chatted(hw_luau_vm *vm, uint64_t user_id, const char *msg);
hw_luau_err hw_luau_roblox_fire_click_detector(hw_luau_vm *vm, hw_luau_val detector, uint64_t user_id);
hw_luau_err hw_luau_roblox_fire_proximity_prompt(hw_luau_vm *vm, hw_luau_val prompt, uint64_t user_id);
hw_luau_err hw_luau_roblox_fire_tool_activated(hw_luau_vm *vm, hw_luau_val tool);

// Fire part.Touched(other) signal listeners.
hw_luau_err hw_luau_roblox_fire_touched(hw_luau_vm *vm, hw_luau_val part, hw_luau_val other);

// Fire RemoteEvent.OnServerEvent(args...) listeners.
hw_luau_err hw_luau_roblox_fire_remote_server(hw_luau_vm *vm, hw_luau_val remote, const hw_luau_val *args, int nargs);

// Invoke RemoteFunction.OnServerInvoke(args...) callback and write return value to *out.
hw_luau_err hw_luau_roblox_invoke_remote_func(hw_luau_vm *vm, hw_luau_val remote, const hw_luau_val *args, int nargs,
                                              hw_luau_val *out);

// Run callbacks registered via game:BindToClose(fn) (e.g. DataStore flush on room shutdown).
void hw_luau_roblox_run_bind_to_close(hw_luau_vm *vm);

// Locate a RemoteFunction by name, invoke OnServerInvoke(player, args...), and serialize the
// return value as JSON into out_json. Returns 0 on success, -1 if not found or error.
int hw_luau_roblox_invoke_remote_server(hw_luau_vm *vm, uint64_t user_id, const char *remote_name,
                                        const char *args_json, char *out_json, size_t out_cap);

// Read/write a Part's Position Vector3 from host C code.
int hw_luau_roblox_get_part_pos(hw_luau_val part, double out_xyz[3]);
int hw_luau_roblox_set_part_pos(hw_luau_vm *vm, hw_luau_val part, double x, double y, double z);

#endif
