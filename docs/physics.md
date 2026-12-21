# Deterministic Physics Core (`src/engine/physics.{h,c}`)

Standalone, allocation-free, fixed-timestep 3D rigid-body physics engine for holyWisp's
server-authoritative Roblox place hosting.

## Design

1. **Deterministic fixed-timestep simulation**
   - Default fixed step `fixed_dt = 1/60 s` (`HW_PHYSICS_DEFAULT_FIXED_DT`).
   - Simulation time is derived strictly from the integer tick counter (`sim_time = tick * fixed_dt`)
     and never reads the wall clock.
   - `hw_physics_world_advance(world, elapsed_s, max_substeps)` feeds variable frame intervals into
     a `double` accumulator and invokes `hw_physics_world_step(world, tick + 1)` for each complete
     `fixed_dt` slice. Stepping at 30 Hz vs 120 Hz for the same simulated duration executes the exact
     same tick sequence and produces bit-for-bit identical body state.
   - Pure C11 with no `libm` dependency (`sqrt`, `fabs`, and `floor` are implemented in-tree),
     eliminating cross-platform `libm` drift and extra linker dependencies.

2. **Rigid bodies**
   - Motion types: `HW_PHYSICS_BODY_STATIC`, `HW_PHYSICS_BODY_DYNAMIC`, `HW_PHYSICS_BODY_KINEMATIC`.
   - Shapes: `HW_PHYSICS_SHAPE_AABB` (`half_extents`) and `HW_PHYSICS_SHAPE_SPHERE` (`radius`).
   - Symplectic Euler integration of gravity (`gravity_scale`), external forces/torques, linear and
     angular velocity, diagonal inertia tensor, quaternion orientation (`dq/dt = 0.5 * omega * q`),
     and linear/angular damping.

3. **Collision pipeline & resting-contact settling**
   - **Broadphase**: 3D spatial hash grid (Teschner prime hash over power-of-two buckets) with O(1)
     generation-stamped clearing (`grid_stamp`) and O(1) per-body pair deduplication (`seen_stamp`).
     Oversized bodies spanning more than 64 cells (such as a `512 x 2 x 512` Roblox Baseplate) route
     to a dedicated sentinel bucket so they never exhaust the cell node pool.
   - **Narrowphase**: exact AABB-AABB, Sphere-Sphere, and AABB-Sphere contact generation.
   - **Resolution**: iterative sequential impulse solver (`solver_iterations = 8`) with accumulated
     normal impulse clamping, combined restitution (`max(eA, eB)`), Coulomb friction
     (`sqrt(muA * muB)`), and linear positional correction with penetration slop (`0.0005`).
   - **Resting-contact rule**: when closing normal speed is below `rest_vel_threshold` (default
     `2 * |g| * fixed_dt`), effective restitution is zeroed so gravity micro-impacts never rebound.
     Grounded dynamic bodies below sleep thresholds for 6 consecutive ticks zero residual velocities
     and enter `sleeping = 1` (automatically woken by impulses, forces, removals, or moving contacts).

4. **Allocation-free steady state**
   - All slabs (`bodies`, `free_stack`, `cell_heads`, `cell_stamps`, `grid_nodes`, `seen_stamp`,
     `pairs`, `contacts`) are allocated once in `hw_physics_world_init()` and freed in
     `hw_physics_world_free()`.
   - Steady-state `hw_physics_world_step()`, `hw_physics_world_advance()`,
     `hw_physics_world_add_body()`, `hw_physics_world_remove_body()`, and
     `hw_physics_world_query_aabb()` perform **zero** heap allocations.

## Orchestrator & AOI API

```c
hw_physics_config cfg;
hw_physics_config_default(&cfg);

hw_physics_world world;
hw_physics_world_init(&world, &cfg);

hw_physics_body_desc desc;
hw_physics_body_desc_default(&desc);
desc.entity_id = entity_id;
desc.pos = (hw_vec3){0.0f, 10.0f, 0.0f};
uint32_t body_id = 0;
hw_physics_world_add_body(&world, &desc, &body_id);

// Advance one fixed tick (or use hw_physics_world_advance for variable deltas):
hw_physics_world_step(&world, tick);

// AOI fan-out query for nearby entities:
uint32_t nearby[128];
size_t n = hw_physics_world_query_aabb(&world, aoi_region, nearby, 128);

hw_physics_world_free(&world);
```

## Verification

- `clang-format --dry-run --Werror src/engine/physics.h src/engine/physics.c tests/test_physics.c`
- `cmake --build build/release -j --target holywisp test_physics`
- `ctest --test-dir build/release --output-on-failure -R "physics"`
