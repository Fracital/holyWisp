/*
 * tests/test_luau_vm.c - unit and integration tests for the sandboxed Luau-subset runtime
 * and Roblox API surface.
 */
#include "apps/rcc_rooms.h"
#include "engine/luau_roblox_api.h"
#include "engine/luau_vm.h"
#include "engine/physics.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static int approx_eq(double a, double b, double eps) {
	double d = a - b;
	if (d < 0.0) d = -d;
	return d <= eps;
}

static void test_print_and_math(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");

	const char *src =
	    "local x: number = 10\n"
	    "x += 5\n"
	    "local function add(a: number, b: number): number\n"
	    "    return a + b\n"
	    "end\n"
	    "local sum = 0\n"
	    "for i = 1, 10 do\n"
	    "    if i % 2 == 0 then continue end\n"
	    "    sum += i\n"
	    "end\n"
	    "local msg = if sum == 25 then 'ok' else 'bad'\n"
	    "local parts = string.split('a,b,c', ',')\n"
	    "table.insert(parts, 'd')\n"
	    "print(add(x, 7), math.floor(math.sqrt(81)), math.clamp(15, 0, 10), msg, table.concat(parts, '-'))\n"
	    "RES_SIN = math.sin(math.pi / 2)\n"
	    "RES_COS = math.cos(0)\n"
	    "RES_POW = 2 ^ 10\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_STR(hw_luau_vm_output(vm), "22\t9\t10\tok\ta-b-c-d\n");

	hw_luau_val vsin = hw_luau_vm_get_global(vm, "RES_SIN");
	hw_luau_val vcos = hw_luau_vm_get_global(vm, "RES_COS");
	hw_luau_val vpow = hw_luau_vm_get_global(vm, "RES_POW");
	CHECK(vsin.type == HW_LUAU_NUM && approx_eq(vsin.as.n, 1.0, 1e-6), "sin(pi/2) ~= 1");
	CHECK(vcos.type == HW_LUAU_NUM && approx_eq(vcos.as.n, 1.0, 1e-6), "cos(0) ~= 1");
	CHECK(vpow.type == HW_LUAU_NUM && approx_eq(vpow.as.n, 1024.0, 1e-9), "2^10 == 1024");

	hw_luau_vm_free(vm);
	printf("ok print_and_math\n");
	fflush(stdout);
}

static void test_sandbox_runaway_loop(void) {
	hw_luau_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.step_budget = 500;
	hw_luau_vm *vm = hw_luau_vm_new(&cfg);
	CHECK(vm != NULL, "vm created");

	// Direct runaway infinite loop must be killed by CPU step budget.
	const char *loop_src = "while true do end";
	hw_luau_err rc = hw_luau_vm_exec(vm, loop_src, strlen(loop_src));
	CHECK_EQ(rc, HW_LUAU_ERR_STEP_BUDGET);
	CHECK(hw_luau_vm_steps_used(vm) > 500, "steps exceeded budget");

	// pcall MUST NOT swallow step-budget termination.
	const char *pcall_loop = "local ok = pcall(function() while true do end end)\nREACHED = ok\n";
	rc = hw_luau_vm_exec(vm, pcall_loop, strlen(pcall_loop));
	CHECK_EQ(rc, HW_LUAU_ERR_STEP_BUDGET);
	CHECK_EQ(hw_luau_vm_get_global(vm, "REACHED").type, HW_LUAU_NIL);

	// Infinite recursion must hit call depth limit cleanly, never stack overflow.
	hw_luau_vm_set_step_budget(vm, 100000);
	const char *rec_src = "local function f() return f() end\nf()\n";
	rc = hw_luau_vm_exec(vm, rec_src, strlen(rec_src));
	CHECK_EQ(rc, HW_LUAU_ERR_DEPTH);

	// Syntax errors are reported non-fatally.
	const char *bad_src = "if then end";
	rc = hw_luau_vm_exec(vm, bad_src, strlen(bad_src));
	CHECK_EQ(rc, HW_LUAU_ERR_SYNTAX);
	CHECK(strlen(hw_luau_vm_last_error(vm)) > 0, "syntax error reported");

	hw_luau_vm_free(vm);
	printf("ok sandbox_runaway_loop\n");
	fflush(stdout);
}

static void test_sandbox_mem_cap(void) {
	hw_luau_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.step_budget = 100000;
	cfg.mem_limit = 64 * 1024; // 64 KiB cap
	hw_luau_vm *vm = hw_luau_vm_new(&cfg);
	CHECK(vm != NULL, "vm created");

	// Grow a string exponentially until it breaches the 64 KiB cap.
	const char *oom_src = "local s = '0123456789abcdef'\n"
	                      "for i = 1, 30 do\n"
	                      "    s = s .. s\n"
	                      "end\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, oom_src, strlen(oom_src));
	CHECK_EQ(rc, HW_LUAU_ERR_OOM);
	CHECK(hw_luau_vm_mem_used(vm) <= cfg.mem_limit, "mem_used stayed within cap");

	hw_luau_vm_free(vm);
	printf("ok sandbox_mem_cap\n");
	fflush(stdout);
}

static void test_sandbox_absent_globals(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "HAS_OS = (os ~= nil)\n"
	                  "HAS_IO = (io ~= nil)\n"
	                  "HAS_REQUIRE = (require ~= nil)\n"
	                  "HAS_DOFILE = (dofile ~= nil)\n"
	                  "HAS_LOADFILE = (loadfile ~= nil)\n"
	                  "HAS_DEBUG = (debug ~= nil)\n"
	                  "HAS_PACKAGE = (package ~= nil)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_OS").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_IO").as.b, 0);
	// Roblox require(ModuleScript) is available while string-path require remains blocked.
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_REQUIRE").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_DOFILE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_LOADFILE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_DEBUG").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_PACKAGE").as.b, 0);

	// Calling require with a string path must error safely.
	const char *req_src = "require('os')";
	rc = hw_luau_vm_exec(vm, req_src, strlen(req_src));
	CHECK_EQ(rc, HW_LUAU_ERR_RUNTIME);

	hw_luau_vm_free(vm);
	printf("ok sandbox_absent_globals\n");
	fflush(stdout);
}

static void test_part_touched_and_hierarchy(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "local model = Instance.new('Model', workspace)\n"
	                  "model.Name = 'Arena'\n"
	                  "local pad = Instance.new('Part', workspace)\n"
	                  "pad.Name = 'KillBrick'\n"
	                  "pad.Position = Vector3.new(1, 2, 3)\n"
	                  "TOUCH_COUNT = 0\n"
	                  "LAST_HIT = ''\n"
	                  "local conn\n"
	                  "conn = pad.Touched:Connect(function(hit)\n"
	                  "    TOUCH_COUNT += 1\n"
	                  "    LAST_HIT = hit.Name\n"
	                  "    if TOUCH_COUNT >= 2 then conn:Disconnect() end\n"
	                  "end)\n"
	                  "FOUND_SAME = (workspace:FindFirstChild('KillBrick') == pad)\n"
	                  "IS_BASEPART = pad:IsA('BasePart')\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "FOUND_SAME").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "IS_BASEPART").as.b, 1);

	hw_luau_val ws = hw_luau_roblox_workspace(vm);
	hw_luau_val pad = hw_luau_roblox_find_child(ws, "KillBrick");
	CHECK_EQ(pad.type, HW_LUAU_TABLE);
	double xyz[3] = {0.0, 0.0, 0.0};
	CHECK_EQ(hw_luau_roblox_get_part_pos(pad, xyz), 0);
	CHECK(approx_eq(xyz[0], 1.0, 1e-9) && approx_eq(xyz[1], 2.0, 1e-9) && approx_eq(xyz[2], 3.0, 1e-9), "part pos");

	hw_luau_val player_part = hw_luau_roblox_create_part(vm, "HumanoidRootPart");
	CHECK_EQ(hw_luau_roblox_fire_touched(vm, pad, player_part), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_fire_touched(vm, pad, player_part), HW_LUAU_OK);
	// Third touch should not fire because listener disconnected on 2nd touch.
	CHECK_EQ(hw_luau_roblox_fire_touched(vm, pad, player_part), HW_LUAU_OK);

	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TOUCH_COUNT").as.n, 2.0, 1e-9), "touch count == 2");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "LAST_HIT").as.s), "HumanoidRootPart");

	hw_luau_vm_free(vm);
	printf("ok part_touched_and_hierarchy\n");
	fflush(stdout);
}

static void test_roblox_datatypes(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "local a = Vector3.new(3, 4, 0)\n"
	                  "local b = Vector3.new(1, 0, 0)\n"
	                  "V_MAG = a.Magnitude\n"
	                  "V_DOT = a:Dot(b)\n"
	                  "local c = (a + b) * 2\n"
	                  "V_CX = c.X\n"
	                  "local cf = CFrame.new(1, 2, 3) * CFrame.new(4, 5, 6)\n"
	                  "CF_X = cf.Position.X\n"
	                  "local col = Color3.fromRGB(255, 0, 128)\n"
	                  "COL_R = col.R\n"
	                  "local u = UDim2.new(0.5, 10, 1, -20)\n"
	                  "U_XS = u.X.Scale\n"
	                  "T_V3 = typeof(a)\n"
	                  "T_CF = typeof(cf)\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "V_MAG").as.n, 5.0, 1e-9), "magnitude == 5");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "V_DOT").as.n, 3.0, 1e-9), "dot == 3");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "V_CX").as.n, 8.0, 1e-9), "(3+1)*2 == 8");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CF_X").as.n, 5.0, 1e-9), "cf.Position.X == 5");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "COL_R").as.n, 1.0, 1e-9), "Color3 R == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "U_XS").as.n, 0.5, 1e-9), "UDim2.X.Scale == 0.5");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "T_V3").as.s), "Vector3");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "T_CF").as.s), "CFrame");

	hw_luau_vm_free(vm);
	printf("ok roblox_datatypes\n");
	fflush(stdout);
}

static void test_runservice_tween_remote_tasks(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "local RunService = game:GetService('RunService')\n"
	                  "local TweenService = game:GetService('TweenService')\n"
	                  "local part = Instance.new('Part', workspace)\n"
	                  "part.Name = 'Mover'\n"
	                  "part.Position = Vector3.new(0, 0, 0)\n"
	                  "HB_TICKS = 0\n"
	                  "STEP_TICKS = 0\n"
	                  "TWEEN_DONE = false\n"
	                  "DELAY_FIRED = false\n"
	                  "REMOTE_VAL = 0\n"
	                  "RunService.Heartbeat:Connect(function(dt) HB_TICKS += 1 end)\n"
	                  "RunService.Stepped:Connect(function(t, dt) STEP_TICKS += 1 end)\n"
	                  "local tw = TweenService:Create(part, TweenInfo.new(0.5), { Position = Vector3.new(10, 0, 0) })\n"
	                  "tw.Completed:Connect(function() TWEEN_DONE = true end)\n"
	                  "tw:Play()\n"
	                  "task.delay(0.25, function() DELAY_FIRED = true end)\n"
	                  "local re = Instance.new('RemoteEvent', workspace)\n"
	                  "re.OnServerEvent:Connect(function(v) REMOTE_VAL = v end)\n"
	                  "re:FireServer(42)\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "REMOTE_VAL").as.n, 42.0, 1e-9), "remote fired");

	// Step 10 ticks at 1/20 s = 0.5 s total.
	for (uint64_t t = 1; t <= 10; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm, t, 0.05), HW_LUAU_OK);
	}
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "HB_TICKS").as.n, 10.0, 1e-9), "10 heartbeats");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "STEP_TICKS").as.n, 10.0, 1e-9), "10 stepped");
	CHECK_EQ(hw_luau_vm_get_global(vm, "TWEEN_DONE").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "DELAY_FIRED").as.b, 1);

	hw_luau_val mover = hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "Mover");
	double xyz[3] = {0.0, 0.0, 0.0};
	CHECK_EQ(hw_luau_roblox_get_part_pos(mover, xyz), 0);
	CHECK(approx_eq(xyz[0], 10.0, 1e-6), "tween reached X=10");

	hw_luau_vm_free(vm);
	printf("ok runservice_tween_remote_tasks\n");
	fflush(stdout);
}

static void test_determinism_no_wall_clock(void) {
	const char *src = "local RunService = game:GetService('RunService')\n"
	                  "local p = Instance.new('Part', workspace)\n"
	                  "p.Name = 'Ball'\n"
	                  "RunService.Stepped:Connect(function(t, dt)\n"
	                  "    local cur = time() + tick() + elapsedTime() + workspace.DistributedGameTime\n"
	                  "    local r = math.random()\n"
	                  "    p.Position = p.Position + Vector3.new(cur * dt, r, math.sin(t))\n"
	                  "    print(string.format('%.6f %.6f', cur, r))\n"
	                  "end)\n";

	hw_luau_vm *vm1 = hw_luau_vm_new(NULL);
	hw_luau_vm *vm2 = hw_luau_vm_new(NULL);
	CHECK(vm1 && vm2, "both VMs created");
	CHECK_EQ(hw_luau_roblox_register(vm1), 0);
	CHECK_EQ(hw_luau_roblox_register(vm2), 0);
	CHECK_EQ(hw_luau_vm_exec(vm1, src, strlen(src)), HW_LUAU_OK);
	CHECK_EQ(hw_luau_vm_exec(vm2, src, strlen(src)), HW_LUAU_OK);

	// Step VM1 first, then VM2 later (different wall-clock instants, identical tick sequence).
	for (uint64_t t = 1; t <= 30; t++) CHECK_EQ(hw_luau_roblox_tick(vm1, t, 1.0 / 30.0), HW_LUAU_OK);
	for (uint64_t t = 1; t <= 30; t++) CHECK_EQ(hw_luau_roblox_tick(vm2, t, 1.0 / 30.0), HW_LUAU_OK);

	CHECK_STR(hw_luau_vm_output(vm1), hw_luau_vm_output(vm2));

	double p1[3], p2[3];
	CHECK_EQ(hw_luau_roblox_get_part_pos(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm1), "Ball"), p1), 0);
	CHECK_EQ(hw_luau_roblox_get_part_pos(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm2), "Ball"), p2), 0);
	CHECK(p1[0] == p2[0] && p1[1] == p2[1] && p1[2] == p2[2], "bit-exact deterministic part position");

	hw_luau_vm_free(vm1);
	hw_luau_vm_free(vm2);
	printf("ok determinism_no_wall_clock\n");
	fflush(stdout);
}

static void test_script_handle_api(void) {
	hw_luau_vm *vm = hw_luau_vm_create(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *good = "SCORE = 123";
	hw_luau_script *s_good = hw_luau_load_source(vm, "GameLoop", good, strlen(good));
	CHECK(s_good != NULL, "loaded good script");
	CHECK_STR(hw_luau_script_name(s_good), "GameLoop");
	CHECK_EQ(hw_luau_step(vm, s_good, 10000), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "SCORE").as.n, 123.0, 1e-9), "SCORE == 123");

	const char *bad = "while true do end";
	hw_luau_script *s_bad = hw_luau_load_source(vm, "Runaway", bad, strlen(bad));
	CHECK(s_bad != NULL, "loaded bad script");
	CHECK_EQ(hw_luau_step(vm, s_bad, 200), HW_LUAU_ERR_STEP_BUDGET);
	CHECK_EQ(hw_luau_script_status(s_bad), HW_LUAU_ERR_STEP_BUDGET);
	CHECK(strlen(hw_luau_script_error(s_bad)) > 0, "error recorded on script");
	// Subsequent steps on a failed script are skipped immediately (non-fatal).
	CHECK_EQ(hw_luau_step(vm, s_bad, 200), HW_LUAU_ERR_STEP_BUDGET);

	hw_luau_script_free(s_good);
	hw_luau_script_free(s_bad);
	hw_luau_vm_destroy(vm);
	printf("ok script_handle_api\n");
	fflush(stdout);
}

static void test_upstream_luau_features(void) {
#ifdef HW_WITH_LUAU_UPSTREAM
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "type Vec = { x: number, y: number }\n"
	                  "local x: number = 1\n"
	                  "x += 41\n"
	                  "INTERP = `v={x}, double={x * 2}`\n"
	                  "local total: number = 0\n"
	                  "local nums: { number } = { 10, 20, 30, 40 }\n"
	                  "for _, v in nums do\n"
	                  "    if v == 20 then continue end\n"
	                  "    total += v\n"
	                  "end\n"
	                  "GEN_SUM = total\n"
	                  "SPAWNED = 0\n"
	                  "task.spawn(function(a: number, b: number)\n"
	                  "    SPAWNED = a + b\n"
	                  "end, 17, 25)\n"
	                  "BIT_RES = bit32.band(0xFF, 0x0F)\n"
	                  "local ypok, ypval = ypcall(function() return 99 end)\n"
	                  "YP_MULTI_OK = ypok and ypval == 99\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "upstream luau features failed: %s", hw_luau_vm_last_error(vm));
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "INTERP").as.s), "v=42, double=84");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "GEN_SUM").as.n, 80.0, 1e-9), "generalized iter + continue == 80");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "SPAWNED").as.n, 42.0, 1e-9), "task.spawn ran");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BIT_RES").as.n, 15.0, 1e-9), "bit32.band == 15");
	CHECK_EQ(hw_luau_vm_get_global(vm, "YP_MULTI_OK").as.b, 1);

	hw_luau_vm_free(vm);
	printf("ok upstream_luau_features\n");
	fflush(stdout);
#endif
}

static void test_legacy_2006_2017_roblox_api(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "SAME_GAME = (Game == game)\n"
	                  "SAME_WS = (Workspace == workspace)\n"
	                  "VER_NONEMPTY = (#Version() > 0)\n"
	                  "HAS_SETTINGS = (settings().Rendering ~= nil)\n"
	                  "YP_RAN = 0\n"
	                  "local ok = ypcall(function() YP_RAN = 99 end)\n"
	                  "YPCALL_OK = ok and YP_RAN == 99\n"
	                  "local RbxUtility = LoadLibrary('RbxUtility')\n"
	                  "local RbxGui = LoadLibrary('RbxGui')\n"
	                  "local RbxStamper = LoadLibrary('RbxStamper')\n"
	                  "HAS_LEGACY_LIBS = (RbxUtility ~= nil and RbxGui ~= nil and RbxStamper ~= nil)\n"
	                  "local brick = RbxUtility.Create('Part'){\n"
	                  "    Name = 'ClassicBrick',\n"
	                  "    BrickColor = BrickColor.new('Bright red'),\n"
	                  "    Parent = Workspace\n"
	                  "}\n"
	                  "local hint = Instance.new('Hint', Workspace)\n"
	                  "hint.Text = 'Welcome to 2008!'\n"
	                  "local model = Instance.new('Model', Workspace)\n"
	                  "model.Name = 'Tower'\n"
	                  "local p1 = Instance.new('Part', model)\n"
	                  "p1.Name = 'Base'\n"
	                  "model.PrimaryPart = p1\n"
	                  "model:makeJoints()\n"
	                  "model:MoveTo(Vector3.new(5, 10, 15))\n"
	                  "MOVED_Y = p1.Position.Y\n"
	                  "model:PivotTo(CFrame.new(20, 30, 40))\n"
	                  "PIVOT_X = model:GetPivot().Position.X\n"
	                  "local kids = Workspace:children()\n"
	                  "KIDS_COUNT = #kids\n"
	                  "FOUND_CLASSIC = (Workspace:findFirstChild('ClassicBrick') == brick)\n"
	                  "FOUND_BY_CLASS = (Workspace:FindFirstChildOfClass('Hint') == hint)\n"
	                  "FOUND_WHICH = (model:FindFirstChildWhichIsA('BasePart') == p1)\n"
	                  "IS_DESC = p1:IsDescendantOf(Workspace)\n"
	                  "local hum = Instance.new('Humanoid', model)\n"
	                  "DIED_FIRED = false\n"
	                  "hum.Died:connect(function() DIED_FIRED = true end)\n"
	                  "hum:TakeDamage(100)\n"
	                  "local bv = Instance.new('BodyVelocity', p1)\n"
	                  "BV_ISA = bv:IsA('BodyMover')\n"
	                  "local tool = Instance.new('HopperBin')\n"
	                  "TOOL_ISA = tool:IsA('BackpackItem')\n"
	                  "local iv = Instance.new('IntValue', model)\n"
	                  "iv.Value = 7\n"
	                  "IV_ISA = iv:IsA('ValueBase')\n"
	                  "local be = Instance.new('BindableEvent')\n"
	                  "BE_GOT = 0\n"
	                  "be.Event:connect(function(n) BE_GOT = n end)\n"
	                  "be:Fire(123)\n"
	                  "local bf = Instance.new('BindableFunction')\n"
	                  "bf.OnInvoke = function(a, b) return a * b end\n"
	                  "BF_GOT = bf:Invoke(6, 7)\n"
	                  "local cl = brick:clone()\n"
	                  "CLONE_NAME = cl.Name\n"
	                  "hint:remove()\n"
	                  "HINT_REMOVED = (hint.Parent == nil)\n"
	                  "model:ClearAllChildren()\n"
	                  "CLEARED_COUNT = #model:GetChildren()\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "legacy roblox api failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "SAME_GAME").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "SAME_WS").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "VER_NONEMPTY").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_SETTINGS").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "YPCALL_OK").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_LEGACY_LIBS").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOVED_Y").as.n, 10.0, 1e-9), "MoveTo Y == 10");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "PIVOT_X").as.n, 20.0, 1e-9), "PivotTo X == 20");
	CHECK(hw_luau_vm_get_global(vm, "KIDS_COUNT").as.n >= 3.0, "Workspace:children() populated");
	CHECK_EQ(hw_luau_vm_get_global(vm, "FOUND_CLASSIC").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "FOUND_BY_CLASS").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "FOUND_WHICH").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "IS_DESC").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "DIED_FIRED").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "BV_ISA").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "TOOL_ISA").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "IV_ISA").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BE_GOT").as.n, 123.0, 1e-9), "BindableEvent fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BF_GOT").as.n, 42.0, 1e-9), "BindableFunction invoked");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "CLONE_NAME").as.s), "ClassicBrick");
	CHECK_EQ(hw_luau_vm_get_global(vm, "HINT_REMOVED").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CLEARED_COUNT").as.n, 0.0, 1e-9), "ClearAllChildren emptied model");

	hw_luau_vm_free(vm);
	printf("ok legacy_2006_2017_roblox_api\n");
	fflush(stdout);
}

static void test_modern_services_and_datatypes(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src =
	    "local CS = game:GetService('CollectionService')\n"
	    "local DSS = game:GetService('DataStoreService')\n"
	    "local HS = game:GetService('HttpService')\n"
	    "local Debris = game:GetService('Debris')\n"
	    "local RS = game:GetService('RunService')\n"
	    "local Players = game:GetService('Players')\n"
	    "local Lighting = game:GetService('Lighting')\n"
	    "IS_SRV = RS:IsServer() and not RS:IsClient()\n"
	    "HAS_SVCS = (Players ~= nil and Lighting ~= nil and game:GetService('ReplicatedStorage') ~= nil and game:GetService('ServerStorage') ~= nil)\n"
	    "local p = Instance.new('Part', workspace)\n"
	    "p.Name = 'TaggedPart'\n"
	    "p:SetAttribute('Power', 9001)\n"
	    "ATTR_VAL = p:GetAttribute('Power')\n"
	    "ATTRS_POWER = p:GetAttributes().Power\n"
	    "CS:AddTag(p, 'Lava')\n"
	    "HAS_TAG = CS:HasTag(p, 'Lava')\n"
	    "TAGGED_LEN = #CS:GetTagged('Lava')\n"
	    "CS:RemoveTag(p, 'Lava')\n"
	    "HAS_TAG_AFTER = CS:HasTag(p, 'Lava')\n"
	    "local ds = DSS:GetDataStore('Scores')\n"
	    "ds:SetAsync('p1', 100)\n"
	    "DS_VAL = ds:IncrementAsync('p1', 50)\n"
	    "local enc = HS:JSONEncode({ a = 1, b = 'hi' })\n"
	    "local dec = HS:JSONDecode(enc)\n"
	    "JSON_OK = (dec.a == 1 and dec.b == 'hi')\n"
	    "GUID_LEN = #HS:GenerateGUID(false)\n"
	    "local http_ok = pcall(function() HS:GetAsync('https://example.com') end)\n"
	    "HTTP_BLOCKED = not http_ok\n"
	    "local v2 = Vector2.new(3, 4)\n"
	    "V2_MAG = v2.Magnitude\n"
	    "local bc = BrickColor.new('Bright blue')\n"
	    "BC_NUM = bc.Number\n"
	    "local r = Rect.new(0, 0, 10, 20)\n"
	    "RECT_W = r.Width\n"
	    "local nr = NumberRange.new(2, 8)\n"
	    "NR_MAX = nr.Max\n"
	    "local ns = NumberSequence.new(0, 1)\n"
	    "NS_KPS = #ns.Keypoints\n"
	    "local rp = RaycastParams.new()\n"
	    "RP_TYPE = typeof(rp)\n"
	    "ENUM_NAME = Enum.Material.Neon.Name\n"
	    "ENUM_STR = tostring(Enum.EasingStyle.Quad)\n"
	    "local tmp = Instance.new('Part', workspace)\n"
	    "tmp.Name = 'TempDebris'\n"
	    "Debris:AddItem(tmp, 0.1)\n";

	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "modern services failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "IS_SRV").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_SVCS").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_VAL").as.n, 9001.0, 1e-9), "GetAttribute == 9001");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTRS_POWER").as.n, 9001.0, 1e-9), "GetAttributes().Power == 9001");
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_TAG").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TAGGED_LEN").as.n, 1.0, 1e-9), "GetTagged len == 1");
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_TAG_AFTER").as.b, 0);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "DS_VAL").as.n, 150.0, 1e-9), "DataStore IncrementAsync == 150");
	CHECK_EQ(hw_luau_vm_get_global(vm, "JSON_OK").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "GUID_LEN").as.n, 36.0, 1e-9), "GUID length == 36");
	CHECK_EQ(hw_luau_vm_get_global(vm, "HTTP_BLOCKED").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "V2_MAG").as.n, 5.0, 1e-9), "Vector2 magnitude == 5");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BC_NUM").as.n, 23.0, 1e-9), "BrickColor Bright blue == 23");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RECT_W").as.n, 10.0, 1e-9), "Rect.Width == 10");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "NR_MAX").as.n, 8.0, 1e-9), "NumberRange.Max == 8");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "NS_KPS").as.n, 2.0, 1e-9), "NumberSequence has 2 keypoints");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "RP_TYPE").as.s), "RaycastParams");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "ENUM_NAME").as.s), "Neon");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "ENUM_STR").as.s), "Enum.EasingStyle.Quad");

	// Tick past 0.1s so Debris:AddItem destroys TempDebris.
	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.05), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "TempDebris").type, HW_LUAU_TABLE);
	CHECK_EQ(hw_luau_roblox_tick(vm, 2, 0.05), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "TempDebris").type, HW_LUAU_NIL);

	hw_luau_vm_free(vm);
	printf("ok modern_services_and_datatypes\n");
	fflush(stdout);
}

static void test_add_rcc_prop(hw_rcc_instance *in, const char *name, uint8_t type, const void *raw, size_t len) {
	in->props = (hw_rcc_prop *)realloc(in->props, (in->prop_count + 1) * sizeof(hw_rcc_prop));
	CHECK(in->props != NULL, "realloc props");
	hw_rcc_prop *p = &in->props[in->prop_count++];
	p->name = (char *)malloc(strlen(name) + 1);
	CHECK(p->name != NULL, "malloc prop name");
	memcpy(p->name, name, strlen(name) + 1);
	p->type = type;
	p->raw = (uint8_t *)malloc(len ? len : 1);
	CHECK(p->raw != NULL, "malloc prop raw");
	if (len) memcpy(p->raw, raw, len);
	p->raw_len = len;
}

static void test_require_yield_and_hydrate(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	// 1. Hydrate a minimal .rbxl place with a Part, ModuleScript, and ObjectValue ref.
	hw_rcc_class classes[5] = {
	    {0, (char *)"Workspace", 1, 1},
	    {1, (char *)"ReplicatedStorage", 1, 1},
	    {2, (char *)"Part", 0, 1},
	    {3, (char *)"ModuleScript", 0, 1},
	    {4, (char *)"ObjectValue", 0, 1},
	};
	hw_rcc_instance insts[5];
	memset(insts, 0, sizeof(insts));
	insts[0].ref = 1;
	insts[0].parent = -1;
	insts[0].class_id = 0;
	test_add_rcc_prop(&insts[0], "Name", HW_RCC_PT_STRING, "Workspace", 9);

	insts[1].ref = 2;
	insts[1].parent = -1;
	insts[1].class_id = 1;
	test_add_rcc_prop(&insts[1], "Name", HW_RCC_PT_STRING, "ReplicatedStorage", 17);

	insts[2].ref = 3;
	insts[2].parent = 1;
	insts[2].class_id = 2;
	float cf[12] = {0.0f, 5.0f, 20.0f, 1, 0, 0, 0, 1, 0, 0, 0, 1};
	float sz[3] = {10.0f, 10.0f, 2.0f};
	uint8_t anch = 1;
	test_add_rcc_prop(&insts[2], "Name", HW_RCC_PT_STRING, "Wall", 4);
	test_add_rcc_prop(&insts[2], "CFrame", HW_RCC_PT_CFRAME, cf, sizeof(cf));
	test_add_rcc_prop(&insts[2], "Size", HW_RCC_PT_VECTOR3, sz, sizeof(sz));
	test_add_rcc_prop(&insts[2], "Anchored", HW_RCC_PT_BOOL, &anch, 1);

	insts[3].ref = 4;
	insts[3].parent = 2;
	insts[3].class_id = 3;
	const char *msrc = "local cnt = game.ReplicatedStorage:FindFirstChild('LoadCount')\n"
	                   "if not cnt then cnt = Instance.new('NumberValue', game.ReplicatedStorage); "
	                   "cnt.Name = 'LoadCount' end\n"
	                   "cnt.Value = cnt.Value + 1\n"
	                   "return { val = 41, name = script.Name }";
	test_add_rcc_prop(&insts[3], "Name", HW_RCC_PT_STRING, "Cfg", 3);
	test_add_rcc_prop(&insts[3], "Source", HW_RCC_PT_STRING, msrc, strlen(msrc));

	insts[4].ref = 5;
	insts[4].parent = 1;
	insts[4].class_id = 4;
	int32_t wall_ref = 3;
	test_add_rcc_prop(&insts[4], "Name", HW_RCC_PT_STRING, "WallRef", 7);
	test_add_rcc_prop(&insts[4], "Value", HW_RCC_PT_REF, &wall_ref, 4);

	hw_rcc_place place;
	memset(&place, 0, sizeof(place));
	place.classes = classes;
	place.class_count = 5;
	place.instances = insts;
	place.instance_count = 5;

	CHECK_EQ(hw_luau_roblox_hydrate_place(vm, &place), 5);
	CHECK_EQ(hw_luau_roblox_find_by_ref(vm, 3).type, HW_LUAU_TABLE);

	// 2. Verify require(ModuleScript) caching, script binding, Raycast, and yielding wait() loop.
	const char *src = "local c1 = require(game.ReplicatedStorage.Cfg)\n"
	                  "local c2 = require(game.ReplicatedStorage.Cfg)\n"
	                  "MOD_VAL = c1.val + (c2 == c1 and 1 or 0)\n"
	                  "MOD_NAME = c1.name\n"
	                  "MOD_LOADS = game.ReplicatedStorage.LoadCount.Value\n"
	                  "REF_NAME = workspace.WallRef.Value.Name\n"
	                  "local hit = workspace:Raycast(Vector3.new(0, 5, 0), Vector3.new(0, 0, 50))\n"
	                  "RAY_HIT = hit and hit.Instance.Name or 'MISS'\n"
	                  "LOOP_COUNT = 0\n"
	                  "task.spawn(function()\n"
	                  "  while LOOP_COUNT < 3 do\n"
	                  "    wait(0.05)\n"
	                  "    LOOP_COUNT = LOOP_COUNT + 1\n"
	                  "  end\n"
	                  "end)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "require/yield exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOD_VAL").as.n, 42.0, 1e-9), "module cached value");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "MOD_NAME").as.s), "Cfg");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOD_LOADS").as.n, 1.0, 1e-9), "module ran once");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "REF_NAME").as.s), "Wall");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "RAY_HIT").as.s), "Wall");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LOOP_COUNT").as.n, 0.0, 1e-9), "yielded before first tick");

	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.05), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LOOP_COUNT").as.n, 1.0, 1e-9), "tick 1");
	CHECK_EQ(hw_luau_roblox_tick(vm, 2, 0.05), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LOOP_COUNT").as.n, 2.0, 1e-9), "tick 2");
	CHECK_EQ(hw_luau_roblox_tick(vm, 3, 0.05), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LOOP_COUNT").as.n, 3.0, 1e-9), "tick 3");

	for (size_t i = 0; i < 5; i++) {
		for (size_t j = 0; j < insts[i].prop_count; j++) {
			free(insts[i].props[j].name);
			free(insts[i].props[j].raw);
		}
		free(insts[i].props);
	}
	hw_luau_vm_free(vm);
	printf("ok require_yield_and_hydrate\n");
	fflush(stdout);
}

typedef struct layer3_mut_log {
	int name_writes;
	int pos_writes;
	int health_writes;
	int32_t create_ref;
	int32_t name_ref;
	int32_t destroy_ref;
} layer3_mut_log;

static void layer3_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)val;
	(void)args;
	(void)nargs;
	layer3_mut_log *ml = (layer3_mut_log *)ctx;
	int32_t ref = -1;
	if (inst.type == HW_LUAU_TABLE && inst.as.t) {
		hw_luau_val rv = hw_luau_table_get_str(inst.as.t, "_ref");
		if (rv.type == HW_LUAU_NUM) ref = (int32_t)rv.as.n;
	}
	if (kind == HW_LUAU_MUT_CREATE && ml->create_ref == 0) ml->create_ref = ref;
	if (kind == HW_LUAU_MUT_DESTROY && ml->destroy_ref == 0) ml->destroy_ref = ref;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	if (strcmp(prop_name, "Name") == 0) {
		ml->name_writes++;
		ml->name_ref = ref;
	}
	if (strcmp(prop_name, "Position") == 0) ml->pos_writes++;
	if (strcmp(prop_name, "Health") == 0) ml->health_writes++;
}

static void test_props_backing_damage_and_invoke(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	layer3_mut_log ml;
	memset(&ml, 0, sizeof(ml));
	hw_luau_roblox_set_mutation_cb(vm, layer3_on_mut, &ml);

	const char *src = "local p = Instance.new('Part', workspace)\n"
	                  "p.Name = 'RenamedPart'\n"
	                  "p.Position = Vector3.new(3, 4, 5)\n"
	                  "CF_X = p.CFrame.Position.X\n"
	                  "p:Destroy()\n"
	                  "local h = Instance.new('Humanoid', workspace)\n"
	                  "DIED = false\n"
	                  "h.Died:Connect(function() DIED = true end)\n"
	                  "h:TakeDamage(100)\n"
	                  "RF = Instance.new('RemoteFunction', game.ReplicatedStorage)\n"
	                  "RF.OnServerInvoke = function(x, y) return x + y end\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "layer3 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(ml.create_ref > 0, "Instance.new assigns positive _ref");
	CHECK_EQ(ml.name_ref, ml.create_ref);
	CHECK_EQ(ml.destroy_ref, ml.create_ref);
	CHECK(hw_luau_roblox_find_by_ref(vm, ml.create_ref).type == HW_LUAU_TABLE, "dynamic _ref in by_ref");
	CHECK_EQ(ml.name_writes, 1);
	CHECK_EQ(ml.pos_writes, 1);
	CHECK_EQ(ml.health_writes, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CF_X").as.n, 3.0, 1e-9), "CFrame synced from Position");
	CHECK_EQ(hw_luau_vm_get_global(vm, "DIED").as.b, 1);

	hw_luau_val args[2] = {hw_luau_num(19.0), hw_luau_num(23.0)};
	hw_luau_val out = hw_luau_nil();
	CHECK_EQ(hw_luau_roblox_invoke_remote_func(vm, hw_luau_vm_get_global(vm, "RF"), args, 2, &out), HW_LUAU_OK);
	CHECK(approx_eq(out.as.n, 42.0, 1e-9), "RemoteFunction.OnServerInvoke returned 42");

	hw_luau_vm_free(vm);
	printf("ok props_backing_damage_and_invoke\n");
	fflush(stdout);
}

static void test_wave4_gameplay_apis(void) {
	(void)remove("/tmp/holywisp-badges/42.json");
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *setup = "local sp = game:GetService('StarterPack')\n"
	                    "local sw = Instance.new('Tool', sp); sw.Name = 'Sword'\n"
	                    "local sg = game:GetService('StarterGui')\n"
	                    "local hud = Instance.new('ScreenGui', sg); hud.Name = 'HUD'\n"
	                    "local spawn = Instance.new('SpawnLocation', workspace)\n"
	                    "spawn.Position = Vector3.new(20, 1, 30)\n"
	                    "local b1 = Instance.new('Part', workspace); b1.Name = 'BoxHit'\n"
	                    "b1.Position = Vector3.new(5, 5, 5); b1.Size = Vector3.new(4, 4, 4)\n"
	                    "local b2 = Instance.new('Part', workspace); b2.Name = 'BoxFar'\n"
	                    "b2.Position = Vector3.new(100, 5, 100); b2.Size = Vector3.new(2, 2, 2)\n"
	                    "local hits = workspace:GetPartBoundsInBox(CFrame.new(5, 5, 5), Vector3.new(6, 6, 6))\n"
	                    "BOX_HITS = #hits\n"
	                    "local rhits = workspace:GetPartBoundsInRadius(Vector3.new(5, 5, 5), 5)\n"
	                    "RAD_HITS = #rhits\n"
	                    "b1:AddTag('Hazard')\n"
	                    "HAS_TAG = b1:HasTag('Hazard')\n"
	                    "TAG_COUNT = #b1:GetTags()\n"
	                    "CS_TAG_COUNT = #game:GetService('CollectionService'):GetTags(b1)\n"
	                    "b1:RemoveTag('Hazard')\n"
	                    "REM_TAG = b1:HasTag('Hazard')\n"
	                    "ATTR_SIG = 0\n"
	                    "b1:GetAttributeChangedSignal('Score'):Connect(function() ATTR_SIG = ATTR_SIG + 1 end)\n"
	                    "b1:SetAttribute('Score', 99)\n"
	                    "local bs = game:GetService('BadgeService')\n"
	                    "BADGE_BEFORE = bs:UserHasBadgeAsync(42, 777)\n"
	                    "bs:AwardBadge(42, 777)\n"
	                    "BADGE_AFTER = bs:UserHasBadgeAsync(42, 777)\n"
	                    "RED_TEAM = Instance.new('Team', game:GetService('Teams'))\n"
	                    "RED_TEAM.Name = 'Red'\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, setup, strlen(setup));
	CHECK(rc == HW_LUAU_OK, "wave4 setup failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BOX_HITS").as.n, 1.0, 1e-9), "GetPartBoundsInBox hit 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RAD_HITS").as.n, 1.0, 1e-9), "GetPartBoundsInRadius hit 1");
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_TAG").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TAG_COUNT").as.n, 1.0, 1e-9), "Instance:GetTags == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CS_TAG_COUNT").as.n, 1.0, 1e-9), "CollectionService:GetTags == 1");
	CHECK_EQ(hw_luau_vm_get_global(vm, "REM_TAG").as.b, 0);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_SIG").as.n, 1.0, 1e-9), "GetAttributeChangedSignal fired");
	CHECK_EQ(hw_luau_vm_get_global(vm, "BADGE_BEFORE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "BADGE_AFTER").as.b, 1);

	// Player join clones StarterPack + StarterGui and sets spawn at SpawnLocation.
	hw_luau_val plr = hw_luau_roblox_add_player(vm, 42, "Zed");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);
	const char *chk = "local z = game.Players:FindFirstChild('Zed')\n"
	                  "HAS_SW = (z.Backpack:FindFirstChild('Sword') ~= nil)\n"
	                  "HAS_HUD = (z.PlayerGui:FindFirstChild('HUD') ~= nil)\n"
	                  "SPAWN_X = z.Character.HumanoidRootPart.Position.X\n"
	                  "z.Team = RED_TEAM\n"
	                  "TEAM_CNT = #RED_TEAM:GetPlayers()\n"
	                  "RESP_ADDED = 0\n"
	                  "RESP_REM = 0\n"
	                  "z.CharacterAdded:Connect(function() RESP_ADDED = RESP_ADDED + 1 end)\n"
	                  "z.CharacterRemoving:Connect(function() RESP_REM = RESP_REM + 1 end)\n";
	rc = hw_luau_vm_exec(vm, chk, strlen(chk));
	CHECK(rc == HW_LUAU_OK, "wave4 player check failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_SW").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_HUD").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "SPAWN_X").as.n, 20.0, 1e-9), "spawned at SpawnLocation X=20");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TEAM_CNT").as.n, 1.0, 1e-9), "Team:GetPlayers == 1");

	// Respawn fires CharacterRemoving + CharacterAdded and re-clones StarterPack/StarterGui.
	CHECK_EQ(hw_luau_roblox_respawn_player(vm, 42), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RESP_REM").as.n, 1.0, 1e-9), "CharacterRemoving fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RESP_ADDED").as.n, 1.0, 1e-9), "CharacterAdded fired");

	hw_luau_vm_free(vm);
	(void)remove("/tmp/holywisp-badges/42.json");
	printf("ok wave4_gameplay_apis\n");
	fflush(stdout);
}

typedef struct wave6_mut_log {
	int kick_count;
	int clock_count;
	int coins_count;
	int occ_count;
	int sit_count;
} wave6_mut_log;

static void wave6_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                         const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)val;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave6_mut_log *wl = (wave6_mut_log *)ctx;
	if (strcmp(prop_name, "Kick") == 0) wl->kick_count++;
	if (strcmp(prop_name, "ClockTime") == 0) wl->clock_count++;
	if (strcmp(prop_name, "Value") == 0) wl->coins_count++;
	if (strcmp(prop_name, "Occupant") == 0) wl->occ_count++;
	if (strcmp(prop_name, "Sit") == 0) wl->sit_count++;
}

static void test_wave6_gameplay_apis(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	wave6_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave6_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 77, "Neo");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "game.Players.RespawnTime = 0.2\n"
	                  "local p = game.Players:FindFirstChild('Neo')\n"
	                  "DIED_CNT = 0\n"
	                  "RESPAWN_CNT = 0\n"
	                  "p.CharacterAdded:Connect(function() RESPAWN_CNT = RESPAWN_CNT + 1 end)\n"
	                  "local ls = Instance.new('Folder', p); ls.Name = 'leaderstats'\n"
	                  "local coins = Instance.new('IntValue', ls); coins.Name = 'Coins'\n"
	                  "coins.Value = coins.Value + 10\n"
	                  "game.Lighting.ClockTime = 20\n"
	                  "local seat = Instance.new('Seat', workspace)\n"
	                  "seat:Sit(p.Character.Humanoid)\n"
	                  "SEATED = p.Character.Humanoid.Sit\n"
	                  "local tool = Instance.new('Tool', p.Backpack)\n"
	                  "EQ = 0; UNEQ = 0; ACT = 0\n"
	                  "tool.Equipped:Connect(function() EQ = EQ + 1 end)\n"
	                  "tool.Unequipped:Connect(function() UNEQ = UNEQ + 1 end)\n"
	                  "tool.Activated:Connect(function() ACT = ACT + 1 end)\n"
	                  "tool.Parent = p.Character\n"
	                  "tool:Activate()\n"
	                  "tool.Parent = p.Backpack\n"
	                  "p:Kick('bye')\n"
	                  "p.Character.Humanoid.Died:Connect(function() DIED_CNT = DIED_CNT + 1 end)\n"
	                  "p.Character.Humanoid:TakeDamage(100)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "wave6 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "SEATED").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "EQ").as.n, 1.0, 1e-9), "Tool.Equipped fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "UNEQ").as.n, 1.0, 1e-9), "Tool.Unequipped fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ACT").as.n, 1.0, 1e-9), "Tool:Activate fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "DIED_CNT").as.n, 1.0, 1e-9), "Humanoid.Died fired");
	CHECK_EQ(wl.kick_count, 1);
	CHECK_EQ(wl.clock_count, 1);
	CHECK_EQ(wl.coins_count, 1);
	CHECK_EQ(wl.occ_count, 1);
	CHECK_EQ(wl.sit_count, 1);

	// Tick before RespawnTime (0.2s): not respawned yet.
	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.1), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RESPAWN_CNT").as.n, 0.0, 1e-9), "not respawned at 0.1s");
	// Tick at RespawnTime (0.2s): auto-respawn fires CharacterAdded.
	CHECK_EQ(hw_luau_roblox_tick(vm, 2, 0.1), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RESPAWN_CNT").as.n, 1.0, 1e-9), "auto-respawned at 0.2s");

	// Explicit Player:LoadCharacter().
	const char *lc = "game.Players:FindFirstChild('Neo'):LoadCharacter()\n";
	CHECK_EQ(hw_luau_vm_exec(vm, lc, strlen(lc)), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RESPAWN_CNT").as.n, 2.0, 1e-9), "LoadCharacter respawned");

	hw_luau_vm_free(vm);
	printf("ok wave6_gameplay_apis\n");
	fflush(stdout);
}

typedef struct wave10_mut_log {
	int playing_true;
	int playing_false;
} wave10_mut_log;

static void wave10_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name || strcmp(prop_name, "Playing") != 0) return;
	wave10_mut_log *wl = (wave10_mut_log *)ctx;
	if (val.type == HW_LUAU_BOOL && val.as.b)
		wl->playing_true++;
	else if (val.type == HW_LUAU_BOOL && !val.as.b)
		wl->playing_false++;
}

static void test_wave10_waitforchild_and_equip(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	wave10_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave10_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 1010, "W10");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	// 1. WaitForChild yields until matching child arrives, or returns nil after timeout.
	const char *wfc = "GOT_LATER = nil\n"
	                  "TIMED_OUT = 'pending'\n"
	                  "task.spawn(function()\n"
	                  "  local c = game.ReplicatedStorage:WaitForChild('Remotes')\n"
	                  "  GOT_LATER = c and c.Name or 'nil'\n"
	                  "end)\n"
	                  "task.spawn(function()\n"
	                  "  local c = game.ReplicatedStorage:WaitForChild('Missing', 0.1)\n"
	                  "  TIMED_OUT = (c == nil) and 'nil' or 'bad'\n"
	                  "end)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, wfc, strlen(wfc));
	CHECK(rc == HW_LUAU_OK, "w10 wfc failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "GOT_LATER").type, HW_LUAU_NIL);
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "TIMED_OUT").as.s), "pending");

	// Reparent after Name is set -> wakes WaitForChild('Remotes').
	const char *add = "local f = Instance.new('Folder')\n"
	                  "f.Name = 'Remotes'\n"
	                  "f.Parent = game.ReplicatedStorage\n";
	CHECK_EQ(hw_luau_vm_exec(vm, add, strlen(add)), HW_LUAU_OK);
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "GOT_LATER").as.s), "Remotes");

	// Advance past timeout 0.1s -> wakes WaitForChild('Missing', 0.1) with nil.
	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.1), HW_LUAU_OK);
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "TIMED_OUT").as.s), "nil");

	// 2. Humanoid:EquipTool / UnequipTools + Sound:Play / Stop / Pause.
	const char *eq = "local p = game.Players:FindFirstChild('W10')\n"
	                 "local h = p.Character.Humanoid\n"
	                 "local t1 = Instance.new('Tool', p.Backpack); t1.Name = 'T1'\n"
	                 "local t2 = Instance.new('Tool', p.Backpack); t2.Name = 'T2'\n"
	                 "EQ1 = 0; UNEQ1 = 0; EQ2 = 0; UNEQ2 = 0\n"
	                 "t1.Equipped:Connect(function() EQ1 = EQ1 + 1 end)\n"
	                 "t1.Unequipped:Connect(function() UNEQ1 = UNEQ1 + 1 end)\n"
	                 "t2.Equipped:Connect(function() EQ2 = EQ2 + 1 end)\n"
	                 "t2.Unequipped:Connect(function() UNEQ2 = UNEQ2 + 1 end)\n"
	                 "h:EquipTool(t1)\n"
	                 "h:EquipTool(t2)\n"
	                 "T1_BP = (t1.Parent == p.Backpack)\n"
	                 "T2_CH = (t2.Parent == p.Character)\n"
	                 "h:UnequipTools()\n"
	                 "T2_BP = (t2.Parent == p.Backpack)\n"
	                 "local s = Instance.new('Sound', workspace)\n"
	                 "s:Play()\n"
	                 "S_ON = (s.Playing and s.IsPlaying)\n"
	                 "s:Pause()\n"
	                 "S_OFF = (not s.Playing and not s.IsPlaying)\n";
	rc = hw_luau_vm_exec(vm, eq, strlen(eq));
	CHECK(rc == HW_LUAU_OK, "w10 equip/sound failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "EQ1").as.n, 1.0, 1e-9), "t1 Equipped");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "UNEQ1").as.n, 1.0, 1e-9), "t1 Unequipped on swap");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "EQ2").as.n, 1.0, 1e-9), "t2 Equipped on swap");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "UNEQ2").as.n, 1.0, 1e-9), "t2 Unequipped");
	CHECK_EQ(hw_luau_vm_get_global(vm, "T1_BP").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "T2_CH").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "T2_BP").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "S_ON").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "S_OFF").as.b, 1);
	CHECK_EQ(wl.playing_true, 1);
	CHECK_EQ(wl.playing_false, 1);

	hw_luau_vm_free(vm);
	printf("ok wave10_waitforchild_and_equip\n");
	fflush(stdout);
}

static void test_wave13_features(void) {
	// 1. Write DataStore in VM1, destroy VM1, verify reload in VM2.
	const uint64_t test_place_id = 999913ULL;
	hw_luau_vm *vm1 = hw_luau_vm_new(NULL);
	CHECK(vm1 != NULL, "vm1 created");
	CHECK_EQ(hw_luau_roblox_register(vm1), 0);
	hw_luau_roblox_set_place_id(vm1, test_place_id);

	const char *ds_write = "local ds = game:GetService('DataStoreService'):GetDataStore('Wave13Coins')\n"
	                       "ds:SetAsync('p1', 100)\n"
	                       "ds:IncrementAsync('p1', 25)\n"
	                       "ds:SetAsync('name', 'Alice')\n"
	                       "ds:SetAsync('rm', 7)\n"
	                       "ds:RemoveAsync('rm')\n";
	hw_luau_err rc = hw_luau_vm_exec(vm1, ds_write, strlen(ds_write));
	CHECK(rc == HW_LUAU_OK, "w13 ds_write failed: %s", hw_luau_vm_last_error(vm1));
	hw_luau_vm_free(vm1);

	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm2 created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	hw_luau_roblox_set_place_id(vm, test_place_id);

	const char *ds_read = "local ds = game:GetService('DataStoreService'):GetDataStore('Wave13Coins')\n"
	                      "DS_COINS = ds:GetAsync('p1')\n"
	                      "DS_NAME = ds:GetAsync('name')\n"
	                      "DS_RM = ds:GetAsync('rm')\n";
	rc = hw_luau_vm_exec(vm, ds_read, strlen(ds_read));
	CHECK(rc == HW_LUAU_OK, "w13 ds_read failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "DS_COINS").as.n, 125.0, 1e-9), "DataStore coins persisted");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "DS_NAME").as.s), "Alice");
	CHECK_EQ(hw_luau_vm_get_global(vm, "DS_RM").type, HW_LUAU_NIL);

	// 2. SpawnLocation TeamColor + Neutral matching, Backpack ClassName, UnequipTools, ForceField, Chatted.
	const char *setup = "local spN = Instance.new('SpawnLocation', workspace)\n"
	                    "spN.Neutral = true; spN.Position = Vector3.new(10, 0, 0)\n"
	                    "local spR = Instance.new('SpawnLocation', workspace)\n"
	                    "spR.Neutral = false; spR.TeamColor = BrickColor.new('Bright red')\n"
	                    "spR.Position = Vector3.new(50, 0, 0)\n";
	CHECK_EQ(hw_luau_vm_exec(vm, setup, strlen(setup)), HW_LUAU_OK);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 1301, "ChatUser");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *checks = "local p = game.Players:FindFirstChild('ChatUser')\n"
	                     "BP_CLS = p:FindFirstChildOfClass('Backpack') and 'Backpack' or 'nil'\n"
	                     "PG_CLS = p:FindFirstChildOfClass('PlayerGui') and 'PlayerGui' or 'nil'\n"
	                     "local bp = p:FindFirstChildOfClass('Backpack')\n"
	                     "local tool = Instance.new('Tool', bp)\n"
	                     "p.Character.Humanoid:EquipTool(tool)\n"
	                     "p.Character.Humanoid:UnequipTools()\n"
	                     "BACK_IN_BP = (tool.Parent == bp)\n"
	                     "p.TeamColor = BrickColor.new('Bright red')\n"
	                     "p:LoadCharacter()\n"
	                     "RED_SPAWN_X = p.Character.HumanoidRootPart.Position.X\n"
	                     "local ff = Instance.new('ForceField', p.Character)\n"
	                     "p.Character.Humanoid:TakeDamage(80)\n"
	                     "HP_WITH_FF = p.Character.Humanoid.Health\n"
	                     "ff:Destroy()\n"
	                     "p.Character.Humanoid:TakeDamage(80)\n"
	                     "HP_NO_FF = p.Character.Humanoid.Health\n"
	                     "CHAT_GOT = ''\n"
	                     "p.Chatted:Connect(function(m) CHAT_GOT = m end)\n";
	rc = hw_luau_vm_exec(vm, checks, strlen(checks));
	CHECK(rc == HW_LUAU_OK, "w13 checks failed: %s", hw_luau_vm_last_error(vm));
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "BP_CLS").as.s), "Backpack");
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "PG_CLS").as.s), "PlayerGui");
	CHECK_EQ(hw_luau_vm_get_global(vm, "BACK_IN_BP").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RED_SPAWN_X").as.n, 50.0, 1e-9), "spawned at Bright red spawn");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "HP_WITH_FF").as.n, 100.0, 1e-9), "ForceField blocked damage");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "HP_NO_FF").as.n, 20.0, 1e-9), "damage applied after FF destroyed");

	CHECK_EQ(hw_luau_roblox_fire_chatted(vm, 1301, "hello world"), HW_LUAU_OK);
	CHECK_STR(hw_luau_str_data(hw_luau_vm_get_global(vm, "CHAT_GOT").as.s), "hello world");

	hw_luau_vm_free(vm);
	(void)remove("/tmp/holywisp-datastores/999913/Wave13Coins.json");
	printf("ok wave13_features\n");
	fflush(stdout);
}

static void test_wave14_cs_tween_debris(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *src = "local cs = game:GetService('CollectionService')\n"
	                  "CS_ADD = 0; CS_REM = 0\n"
	                  "cs:GetInstanceAddedSignal('Coin'):Connect(function() CS_ADD = CS_ADD + 1 end)\n"
	                  "cs:GetInstanceRemovedSignal('Coin'):Connect(function() CS_REM = CS_REM + 1 end)\n"
	                  "local p = Instance.new('Part', workspace); p.Name = 'TPart'\n"
	                  "p.Position = Vector3.new(0, 0, 0)\n"
	                  "cs:AddTag(p, 'Coin'); cs:AddTag(p, 'Coin'); cs:RemoveTag(p, 'Coin')\n"
	                  "TW_DONE = 0\n"
	                  "local ts = game:GetService('TweenService')\n"
	                  "local ti = TweenInfo.new(0.1, Enum.EasingStyle.Quad, Enum.EasingDirection.Out, 0, true)\n"
	                  "local tw = ts:Create(p, ti, { Position = Vector3.new(10, 0, 0) })\n"
	                  "tw.Completed:Connect(function() TW_DONE = TW_DONE + 1 end)\n"
	                  "tw:Play()\n"
	                  "local deb = Instance.new('Part', workspace); deb.Name = 'DebrisPart'\n"
	                  "game:GetService('Debris'):AddItem(deb, 0.15)\n"
	                  "local be = Instance.new('BindableEvent')\n"
	                  "BE_GOT = 0\n"
	                  "be.Event:Connect(function(v) BE_GOT = v end)\n"
	                  "be:Fire(77)\n"
	                  "local bf = Instance.new('BindableFunction')\n"
	                  "bf.OnInvoke = function(x) return x * 3 end\n"
	                  "BF_GOT = bf:Invoke(14)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w14 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CS_ADD").as.n, 1.0, 1e-9), "CS added fired once");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CS_REM").as.n, 1.0, 1e-9), "CS removed fired once");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BE_GOT").as.n, 77.0, 1e-9), "BindableEvent fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BF_GOT").as.n, 42.0, 1e-9), "BindableFunction invoked");

	// Step forward to peak (0.1s), then reverse back to 0 (0.2s) -> Completed fires.
	hw_luau_val p = hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "TPart");
	double xyz[3] = {0};
	CHECK_EQ(hw_luau_roblox_step_tweens(vm, 0.1), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_get_part_pos(p, xyz), 0);
	CHECK(approx_eq(xyz[0], 10.0, 1e-6), "tween reached peak 10");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TW_DONE").as.n, 0.0, 1e-9), "not done before reverse");
	CHECK_EQ(hw_luau_roblox_step_tweens(vm, 0.1), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_get_part_pos(p, xyz), 0);
	CHECK(approx_eq(xyz[0], 0.0, 1e-6), "tween reversed back to 0");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TW_DONE").as.n, 1.0, 1e-9), "Completed fired after reverse");

	// Step debris independently: alive at 0.10s, destroyed at 0.15s.
	CHECK_EQ(hw_luau_roblox_step_debris(vm, 0.10), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "DebrisPart").type, HW_LUAU_TABLE);
	CHECK_EQ(hw_luau_roblox_step_debris(vm, 0.05), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_find_child(hw_luau_roblox_workspace(vm), "DebrisPart").type, HW_LUAU_NIL);

	hw_luau_vm_free(vm);
	printf("ok wave14_cs_tween_debris\n");
	fflush(stdout);
}

typedef struct wave15_mut_log {
	int pos_muts;
	int tp_place;
} wave15_mut_log;

static void wave15_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave15_mut_log *wl = (wave15_mut_log *)ctx;
	if (strcmp(prop_name, "Position") == 0) wl->pos_muts++;
	if (strcmp(prop_name, "teleport_place") == 0 && val.type == HW_LUAU_NUM) wl->tp_place = (int)val.as.n;
}

static void test_wave15_gameplay(void) {
	(void)remove("/tmp/holywisp-badges/555.json");
	hw_luau_vm *vm1 = hw_luau_vm_new(NULL);
	CHECK(vm1 != NULL, "vm1 created");
	CHECK_EQ(hw_luau_roblox_register(vm1), 0);
	wave15_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm1, wave15_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm1, 555, "W15");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "local p = game.Players:FindFirstChild('W15')\n"
	                  "local bp = p:FindFirstChildOfClass('Backpack')\n"
	                  "local tool = Instance.new('Tool', bp)\n"
	                  "local h = p.Character:FindFirstChildOfClass('Humanoid')\n"
	                  "h:EquipTool(tool)\n"
	                  "h:UnequipTools()\n"
	                  "BACK_IN_BP = (tool.Parent == bp)\n"
	                  "p.Character.HumanoidRootPart.Position = Vector3.new(0, 5, 0)\n"
	                  "h.WalkSpeed = 20\n"
	                  "MOVED_OK = nil\n"
	                  "h.MoveToFinished:Connect(function(ok) MOVED_OK = ok end)\n"
	                  "h:MoveTo(Vector3.new(20, 5, 0))\n"
	                  "game:GetService('BadgeService'):AwardBadge(555, 888)\n"
	                  "local mp = game:GetService('MarketplaceService')\n"
	                  "PASS_BEFORE = mp:UserOwnsGamePassAsync(555, 999)\n"
	                  "PASS_FIRED = false\n"
	                  "mp.PromptGamePassPurchaseFinished:Connect(function(_, pid, ok) "
	                  "PASS_FIRED = (pid == 999 and ok == true) end)\n"
	                  "mp:PromptGamePassPurchase(p, 999)\n"
	                  "PASS_AFTER = mp:UserOwnsGamePassAsync(555, 999)\n"
	                  "game:GetService('TeleportService'):Teleport(1818, p)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm1, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w15 exec failed: %s", hw_luau_vm_last_error(vm1));
	CHECK_EQ(hw_luau_vm_get_global(vm1, "BACK_IN_BP").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PASS_BEFORE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PASS_FIRED").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PASS_AFTER").as.b, 1);
	CHECK_EQ(wl.tp_place, 1818);

	// Step 1.0s at WalkSpeed=20 -> reaches (20, 5, 0), emits Position muts, fires MoveToFinished(true).
	int pre_pos = wl.pos_muts;
	for (uint64_t t = 1; t <= 10; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm1, t, 0.1), HW_LUAU_OK);
	}
	CHECK(wl.pos_muts > pre_pos, "MoveTo emitted Position mutations");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "MOVED_OK").type, HW_LUAU_BOOL);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "MOVED_OK").as.b, 1);
	hw_luau_vm_free(vm1);

	// Verify badge persistence across VM restart.
	hw_luau_vm *vm2 = hw_luau_vm_new(NULL);
	CHECK(vm2 != NULL, "vm2 created");
	CHECK_EQ(hw_luau_roblox_register(vm2), 0);
	const char *bchk = "HAS_B = game:GetService('BadgeService'):UserHasBadgeAsync(555, 888)\n";
	CHECK_EQ(hw_luau_vm_exec(vm2, bchk, strlen(bchk)), HW_LUAU_OK);
	CHECK_EQ(hw_luau_vm_get_global(vm2, "HAS_B").as.b, 1);
	hw_luau_vm_free(vm2);
	(void)remove("/tmp/holywisp-badges/555.json");
	printf("ok wave15_gameplay\n");
	fflush(stdout);
}

typedef struct wave16_mut_log {
	int exp_count;
	char exp_val[128];
} wave16_mut_log;

static void wave16_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave16_mut_log *wl = (wave16_mut_log *)ctx;
	if (strcmp(prop_name, "explosion") == 0 && val.type == HW_LUAU_STR) {
		wl->exp_count++;
		snprintf(wl->exp_val, sizeof(wl->exp_val), "%s", hw_luau_str_data(val.as.s));
	}
}

static void test_wave16_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	wave16_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave16_on_mut, &wl);

	hw_physics_config pcfg;
	hw_physics_config_default(&pcfg);
	hw_physics_world pw;
	memset(&pw, 0, sizeof(pw));
	CHECK_EQ(hw_physics_world_init(&pw, &pcfg), 0);
	hw_luau_roblox_set_physics_world(vm, &pw);

	const char *src = "local p1 = Instance.new('Part', workspace)\n"
	                  "p1.Name = 'A'\n"
	                  "p1.Position = Vector3.new(0, 5, 0)\n"
	                  "p1.Size = Vector3.new(2, 2, 2)\n"
	                  "local p2 = Instance.new('Part', workspace)\n"
	                  "p2.Name = 'B'\n"
	                  "p2.Position = Vector3.new(1, 5, 0)\n"
	                  "p2.Size = Vector3.new(2, 2, 2)\n"
	                  "ATTR_FIRES = 0\n"
	                  "p1:GetAttributeChangedSignal('Score'):Connect(function() ATTR_FIRES = ATTR_FIRES + 1 end)\n"
	                  "p1:SetAttribute('Score', 10)\n"
	                  "p1:SetAttribute('Score', 10)\n"
	                  "ATTR_GET = p1:GetAttribute('Score')\n"
	                  "ATTR_CNT1 = 0\n"
	                  "for _ in pairs(p1:GetAttributes()) do ATTR_CNT1 = ATTR_CNT1 + 1 end\n"
	                  "p1:SetAttribute('Score', nil)\n"
	                  "ATTR_NIL = (p1:GetAttribute('Score') == nil)\n"
	                  "ATTR_CNT2 = 0\n"
	                  "for _ in pairs(p1:GetAttributes()) do ATTR_CNT2 = ATTR_CNT2 + 1 end\n"
	                  "local op_ex = OverlapParams.new()\n"
	                  "op_ex.FilterType = Enum.RaycastFilterType.Exclude\n"
	                  "op_ex.FilterDescendantsInstances = {p2}\n"
	                  "local op_in = OverlapParams.new()\n"
	                  "op_in.FilterType = Enum.RaycastFilterType.Include\n"
	                  "op_in.FilterDescendantsInstances = {p2}\n"
	                  "BOX_EX = #workspace:GetPartBoundsInBox(CFrame.new(0, 5, 0), Vector3.new(6, 6, 6), op_ex)\n"
	                  "BOX_IN = #workspace:GetPartBoundsInBox(CFrame.new(0, 5, 0), Vector3.new(6, 6, 6), op_in)\n"
	                  "RAD_EX = #workspace:GetPartBoundsInRadius(Vector3.new(0, 5, 0), 5, op_ex)\n"
	                  "RAD_IN = #workspace:GetPartBoundsInRadius(Vector3.new(0, 5, 0), 5, op_in)\n"
	                  "p1:ApplyImpulse(Vector3.new(3, 4, 5))\n"
	                  "p1:ApplyAngularImpulse(Vector3.new(1, 2, 3))\n"
	                  "IMP_X = p1.Velocity.X\n"
	                  "ANG_Y = p1.AssemblyAngularVelocity.Y\n"
	                  "local m1 = Instance.new('Model', workspace)\n"
	                  "local h1 = Instance.new('Humanoid', m1)\n"
	                  "local bp1 = Instance.new('Part', m1); bp1.Position = Vector3.new(0, 5, 0)\n"
	                  "local m2 = Instance.new('Model', workspace)\n"
	                  "local h2 = Instance.new('Humanoid', m2)\n"
	                  "local bp2 = Instance.new('Part', m2); bp2.Position = Vector3.new(0, 5, 0)\n"
	                  "Instance.new('ForceField', m2)\n"
	                  "EXP_HITS = 0\n"
	                  "local e = Instance.new('Explosion')\n"
	                  "e.Position = Vector3.new(0, 5, 0)\n"
	                  "e.BlastRadius = 10\n"
	                  "e.BlastPressure = 500000\n"
	                  "e.Hit:Connect(function() EXP_HITS = EXP_HITS + 1 end)\n"
	                  "e.Parent = workspace\n"
	                  "H1_HP = h1.Health\n"
	                  "H2_HP = h2.Health\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w16 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_FIRES").as.n, 2.0, 1e-9), "SetAttribute no-op on same val");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_GET").as.n, 10.0, 1e-9), "GetAttribute == 10");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_CNT1").as.n, 1.0, 1e-9), "GetAttributes count 1");
	CHECK_EQ(hw_luau_vm_get_global(vm, "ATTR_NIL").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ATTR_CNT2").as.n, 0.0, 1e-9), "GetAttributes count 0 after nil");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BOX_EX").as.n, 1.0, 1e-9), "Box Exclude == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BOX_IN").as.n, 1.0, 1e-9), "Box Include == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RAD_EX").as.n, 1.0, 1e-9), "Radius Exclude == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "RAD_IN").as.n, 1.0, 1e-9), "Radius Include == 1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "IMP_X").as.n, 3.0, 1e-9), "ApplyImpulse Velocity.X == 3");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ANG_Y").as.n, 2.0, 1e-9), "ApplyAngularImpulse AngVel.Y == 2");
	CHECK(hw_luau_vm_get_global(vm, "EXP_HITS").as.n >= 4.0, "Explosion.Hit fired on parts");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "H1_HP").as.n, 0.0, 1e-9), "unprotected Humanoid damaged");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "H2_HP").as.n, 100.0, 1e-9), "ForceField Humanoid spared");
	CHECK_EQ(wl.exp_count, 1);
	CHECK(strcmp(wl.exp_val, "0.000,5.000,0.000,10.000") == 0, "explosion mut val: %s", wl.exp_val);

	hw_luau_roblox_set_physics_world(vm, NULL);
	hw_physics_world_free(&pw);
	hw_luau_vm_free(vm);
	printf("ok wave16_gameplay\n");
	fflush(stdout);
}

static void test_wave17_gameplay(void) {
	hw_luau_vm *vm1 = hw_luau_vm_new(NULL);
	hw_luau_vm *vm2 = hw_luau_vm_new(NULL);
	CHECK(vm1 != NULL && vm2 != NULL, "vms created");
	CHECK_EQ(hw_luau_roblox_register(vm1), 0);
	CHECK_EQ(hw_luau_roblox_register(vm2), 0);

	hw_luau_val plr = hw_luau_roblox_add_player(vm1, 7777, "PathTester");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *s1 = "local wall = Instance.new('Part', workspace)\n"
	                 "wall.Name = 'Wall'\n"
	                 "wall.Anchored = true\n"
	                 "wall.CanCollide = true\n"
	                 "wall.Position = Vector3.new(0, 5, 0)\n"
	                 "wall.Size = Vector3.new(2, 10, 16)\n"
	                 "local pfs = game:GetService('PathfindingService')\n"
	                 "local path = pfs:CreatePath({AgentRadius = 2, AgentHeight = 5})\n"
	                 "path:ComputeAsync(Vector3.new(-10, 2, 0), Vector3.new(10, 2, 0))\n"
	                 "PF_OK = (path.Status == Enum.PathStatus.Success)\n"
	                 "local wps = path:GetWaypoints()\n"
	                 "PF_COUNT = #wps\n"
	                 "PF_AVOID = true\n"
	                 "for i = 1, #wps do\n"
	                 "  local pos = wps[i].Position\n"
	                 "  if pos.X > -0.9 and pos.X < 0.9 and pos.Z > -7.9 and pos.Z < 7.9 then\n"
	                 "    PF_AVOID = false\n"
	                 "  end\n"
	                 "end\n"
	                 "PF_ACT_OK = (wps[1].Action == Enum.PathWaypointAction.Walk)\n"
	                 "local ts = game:GetService('TextService')\n"
	                 "local fr = ts:FilterStringAsync('hi\\x01\\x07there', 7777)\n"
	                 "TF_OUT = fr:GetNonChatStringForBroadcastAsync()\n"
	                 "TF_CHAT = fr:GetChatForUserAsync(7777)\n"
	                 "UID_LIVE = game.Players:GetUserIdFromNameAsync('PathTester')\n"
	                 "NAME_LIVE = game.Players:GetNameFromUserIdAsync(7777)\n"
	                 "UID_MISS = game.Players:GetUserIdFromNameAsync('NobodyHere')\n"
	                 "NAME_MISS = game.Players:GetNameFromUserIdAsync(987654)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm1, s1, strlen(s1));
	CHECK(rc == HW_LUAU_OK, "w17 vm1 exec failed: %s", hw_luau_vm_last_error(vm1));
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PF_OK").as.b, 1);
	CHECK(hw_luau_vm_get_global(vm1, "PF_COUNT").as.n > 2.0, "path routed around wall");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PF_AVOID").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PF_ACT_OK").as.b, 1);
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "TF_OUT").as.s), "hithere") == 0,
	      "TextService stripped control chars");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "TF_CHAT").as.s), "hithere") == 0,
	      "GetChatForUserAsync matched");
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "UID_LIVE").as.n, 7777.0, 1e-9), "live UserId lookup");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "NAME_LIVE").as.s), "PathTester") == 0,
	      "live Name lookup");
	CHECK(hw_luau_vm_get_global(vm1, "UID_MISS").as.n > 0.0, "fallback UserId > 0");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "NAME_MISS").as.s), "Player_987654") == 0,
	      "fallback Name format");

	// Cross-VM MessagingService pub/sub + Disconnect.
	const char *s2 = "MSG_GOT = ''\n"
	                 "MSG_CNT = 0\n"
	                 "CONN = game:GetService('MessagingService'):SubscribeAsync('match_evt', function(m)\n"
	                 "  MSG_GOT = m.Data\n"
	                 "  MSG_CNT = MSG_CNT + 1\n"
	                 "end)\n";
	CHECK_EQ(hw_luau_vm_exec(vm2, s2, strlen(s2)), HW_LUAU_OK);
	const char *pub = "game:GetService('MessagingService'):PublishAsync('match_evt', 'hello_room2')\n";
	CHECK_EQ(hw_luau_vm_exec(vm1, pub, strlen(pub)), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm2, "MSG_CNT").as.n, 1.0, 1e-9), "vm2 received message");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm2, "MSG_GOT").as.s), "hello_room2") == 0,
	      "vm2 message payload matched");
	const char *disc = "CONN:Disconnect()\n";
	CHECK_EQ(hw_luau_vm_exec(vm2, disc, strlen(disc)), HW_LUAU_OK);
	CHECK_EQ(hw_luau_vm_exec(vm1, pub, strlen(pub)), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm2, "MSG_CNT").as.n, 1.0, 1e-9), "disconnected sub skipped");

	hw_luau_vm_free(vm2);
	hw_luau_vm_free(vm1);
	printf("ok wave17_gameplay\n");
	fflush(stdout);
}

static void test_wave18_gameplay(void) {
	(void)remove("/tmp/holywisp-datastores/99918/ordered_W18LB__global.json");
	(void)remove("/tmp/holywisp-datastores/99918/ordered_W18LB.json");
	hw_luau_vm *vm1 = hw_luau_vm_new(NULL);
	CHECK(vm1 != NULL, "vm1 created");
	CHECK_EQ(hw_luau_roblox_register(vm1), 0);
	hw_luau_roblox_set_place_id(vm1, 99918);

	const char *s1 = "local dss = game:GetService('DataStoreService')\n"
	                 "local lb = dss:GetOrderedDataStore('W18LB')\n"
	                 "lb:SetAsync('alice', 50)\n"
	                 "lb:SetAsync('bob', 120)\n"
	                 "lb:SetAsync('carol', 80)\n"
	                 "local pages = lb:GetSortedAsync(false, 2)\n"
	                 "local p1 = pages:GetCurrentPage()\n"
	                 "P1_LEN = #p1\n"
	                 "P1_1K = p1[1].key\n"
	                 "P1_1V = p1[1].value\n"
	                 "P1_2K = p1[2].key\n"
	                 "P1_DONE1 = pages.IsFinished\n"
	                 "pages:AdvanceToNextPageAsync()\n"
	                 "local p2 = pages:GetCurrentPage()\n"
	                 "P2_LEN = #p2\n"
	                 "P2_1K = p2[1].key\n"
	                 "P2_DONE2 = pages.IsFinished\n"
	                 "local mss = game:GetService('MemoryStoreService')\n"
	                 "SMAP = mss:GetSortedMap('W18Match')\n"
	                 "SMAP:SetAsync('k1', 'v1', 10)\n"
	                 "SMAP:SetAsync('k2', 'v2', 2)\n"
	                 "SMAP_G1 = SMAP:GetAsync('k1')\n"
	                 "SMAP_R1 = #SMAP:GetRangeAsync(Enum.SortDirection.Ascending, 10)\n"
	                 "SMAP:RemoveAsync('k1')\n"
	                 "SMAP_G1_AFTER = (SMAP:GetAsync('k1') == nil)\n"
	                 "local q = mss:GetQueue('W18Q')\n"
	                 "local qid = q:AddAsync('jobA', 10)\n"
	                 "Q_READ1 = q:ReadAsync(1)[1]\n"
	                 "q:RemoveAsync(qid)\n"
	                 "Q_READ2 = #q:ReadAsync(1)\n"
	                 "local ps = game:GetService('PhysicsService')\n"
	                 "local pt = Instance.new('Part', workspace)\n"
	                 "PART_CG = pt.CollisionGroup\n"
	                 "ps:RegisterCollisionGroup('Players')\n"
	                 "PS_REG = ps:IsCollisionGroupRegistered('Players')\n"
	                 "PS_CNT = #ps:GetRegisteredCollisionGroups()\n"
	                 "ps:CollisionGroupSetCollidable('Players', 'Players', false)\n"
	                 "PS_COL_PP = ps:CollisionGroupsAreCollidable('Players', 'Players')\n"
	                 "PS_COL_PD = ps:CollisionGroupsAreCollidable('Players', 'Default')\n"
	                 "ps:UnregisterCollisionGroup('Players')\n"
	                 "PS_UNREG = ps:IsCollisionGroupRegistered('Players')\n";
	hw_luau_err rc = hw_luau_vm_exec(vm1, s1, strlen(s1));
	CHECK(rc == HW_LUAU_OK, "w18 vm1 exec failed: %s", hw_luau_vm_last_error(vm1));
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "P1_LEN").as.n, 2.0, 1e-9), "page 1 len == 2");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "P1_1K").as.s), "bob") == 0, "top1 == bob");
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "P1_1V").as.n, 120.0, 1e-9), "top1 val == 120");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "P1_2K").as.s), "carol") == 0, "top2 == carol");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "P1_DONE1").as.b, 0);
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "P2_LEN").as.n, 1.0, 1e-9), "page 2 len == 1");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "P2_1K").as.s), "alice") == 0, "top3 == alice");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "P2_DONE2").as.b, 1);
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "SMAP_G1").as.s), "v1") == 0, "sortedmap get k1");
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "SMAP_R1").as.n, 2.0, 1e-9), "sortedmap range == 2");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "SMAP_G1_AFTER").as.b, 1);
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "Q_READ1").as.s), "jobA") == 0, "queue read jobA");
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "Q_READ2").as.n, 0.0, 1e-9), "queue empty after remove");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm1, "PART_CG").as.s), "Default") == 0,
	      "BasePart.CollisionGroup == Default");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PS_REG").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm1, "PS_CNT").as.n, 2.0, 1e-9), "2 collision groups registered");
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PS_COL_PP").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PS_COL_PD").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "PS_UNREG").as.b, 0);

	// Advance sim time past k2's 2s TTL and confirm expiry.
	CHECK_EQ(hw_luau_roblox_tick(vm1, 1, 2.5), HW_LUAU_OK);
	const char *exp_chk = "SMAP_K2_EXP = (SMAP:GetAsync('k2') == nil)\n";
	CHECK_EQ(hw_luau_vm_exec(vm1, exp_chk, strlen(exp_chk)), HW_LUAU_OK);
	CHECK_EQ(hw_luau_vm_get_global(vm1, "SMAP_K2_EXP").as.b, 1);
	hw_luau_vm_free(vm1);

	// Confirm OrderedDataStore survives VM restart.
	hw_luau_vm *vm2 = hw_luau_vm_new(NULL);
	CHECK(vm2 != NULL, "vm2 created");
	CHECK_EQ(hw_luau_roblox_register(vm2), 0);
	hw_luau_roblox_set_place_id(vm2, 99918);
	const char *rchk = "local lb = game:GetService('DataStoreService'):GetOrderedDataStore('W18LB')\n"
	                   "local p = lb:GetSortedAsync(false, 1):GetCurrentPage()\n"
	                   "PERSIST_KEY = p[1].key\n"
	                   "PERSIST_VAL = p[1].value\n";
	CHECK_EQ(hw_luau_vm_exec(vm2, rchk, strlen(rchk)), HW_LUAU_OK);
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm2, "PERSIST_KEY").as.s), "bob") == 0,
	      "OrderedDataStore persisted bob");
	CHECK(approx_eq(hw_luau_vm_get_global(vm2, "PERSIST_VAL").as.n, 120.0, 1e-9),
	      "OrderedDataStore persisted 120");
	hw_luau_vm_free(vm2);

	(void)remove("/tmp/holywisp-datastores/99918/ordered_W18LB__global.json");
	(void)remove("/tmp/holywisp-datastores/99918/ordered_W18LB.json");
	printf("ok wave18_gameplay\n");
	fflush(stdout);
}

static void test_wave19_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *setup = "local teams = game:GetService('Teams')\n"
	                    "local red = Instance.new('Team', teams)\n"
	                    "red.Name = 'Red'\n"
	                    "red.TeamColor = BrickColor.new('Bright red')\n"
	                    "red.AutoAssignable = true\n"
	                    "local blue = Instance.new('Team', teams)\n"
	                    "blue.Name = 'Blue'\n"
	                    "blue.TeamColor = BrickColor.new('Bright blue')\n"
	                    "blue.AutoAssignable = true\n"
	                    "local hs = game:GetService('HttpService')\n"
	                    "GUID_W = hs:GenerateGUID(true)\n"
	                    "GUID_B = hs:GenerateGUID(false)\n"
	                    "local s1 = Instance.new('Sound', workspace)\n"
	                    "s1.SoundId = 'rbxassetid://1234'\n"
	                    "s1.TimeLength = 0.15\n"
	                    "SND_ENDED = ''\n"
	                    "s1.Ended:Connect(function(id) SND_ENDED = id end)\n"
	                    "s1:Play()\n"
	                    "local s2 = Instance.new('Sound', workspace)\n"
	                    "s2.TimeLength = 0.15\n"
	                    "SND2_FIRED = false\n"
	                    "s2.Ended:Connect(function() SND2_FIRED = true end)\n"
	                    "s2:Play()\n"
	                    "s2:Stop()\n"
	                    "local box = Instance.new('Part', workspace)\n"
	                    "box.Position = Vector3.new(0, 5, 0)\n"
	                    "CD = Instance.new('ClickDetector', box)\n"
	                    "CD.MaxActivationDistance = 10\n"
	                    "CD_HITS = 0\n"
	                    "CD.MouseClick:Connect(function() CD_HITS = CD_HITS + 1 end)\n"
	                    "PP = Instance.new('ProximityPrompt', box)\n"
	                    "PP.MaxActivationDistance = 8\n"
	                    "PP_HITS = 0\n"
	                    "PP.Triggered:Connect(function() PP_HITS = PP_HITS + 1 end)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, setup, strlen(setup));
	CHECK(rc == HW_LUAU_OK, "w19 setup failed: %s", hw_luau_vm_last_error(vm));

	// GUID format check
	const char *gw = hw_luau_str_data(hw_luau_vm_get_global(vm, "GUID_W").as.s);
	const char *gb = hw_luau_str_data(hw_luau_vm_get_global(vm, "GUID_B").as.s);
	CHECK_EQ(strlen(gw), 38);
	CHECK(gw[0] == '{' && gw[37] == '}', "wrapped GUID braces");
	CHECK_EQ(strlen(gb), 36);
	CHECK(gb[14] == '4', "UUID v4 version nibble");

	// Teams auto-assign & balance
	hw_luau_val p1 = hw_luau_roblox_add_player(vm, 1001, "T1");
	hw_luau_val p2 = hw_luau_roblox_add_player(vm, 1002, "T2");
	CHECK(p1.type == HW_LUAU_TABLE && p2.type == HW_LUAU_TABLE, "players added");
	const char *tchk = "local p1 = game.Players:FindFirstChild('T1')\n"
	                   "local p2 = game.Players:FindFirstChild('T2')\n"
	                   "T1_NAME = p1.Team and p1.Team.Name or ''\n"
	                   "T2_NAME = p2.Team and p2.Team.Name or ''\n"
	                   "T1_SYNC = (p1.TeamColor.Name == p1.Team.TeamColor.Name)\n"
	                   "T2_SYNC = (p2.TeamColor.Name == p2.Team.TeamColor.Name)\n";
	CHECK_EQ(hw_luau_vm_exec(vm, tchk, strlen(tchk)), HW_LUAU_OK);
	const char *t1 = hw_luau_str_data(hw_luau_vm_get_global(vm, "T1_NAME").as.s);
	const char *t2 = hw_luau_str_data(hw_luau_vm_get_global(vm, "T2_NAME").as.s);
	CHECK(strcmp(t1, t2) != 0, "auto-balanced onto different teams");
	CHECK_EQ(hw_luau_vm_get_global(vm, "T1_SYNC").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "T2_SYNC").as.b, 1);

	// Sound.Ended timer & Stop cancellation
	for (uint64_t t = 1; t <= 4; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm, t, 0.05), HW_LUAU_OK);
	}
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "SND_ENDED").as.s), "rbxassetid://1234") == 0,
	      "Sound.Ended fired with SoundId");
	CHECK_EQ(hw_luau_vm_get_global(vm, "SND2_FIRED").as.b, 0);

	// ClickDetector & ProximityPrompt range checks
	hw_luau_val cd = hw_luau_vm_get_global(vm, "CD");
	hw_luau_val pp = hw_luau_vm_get_global(vm, "PP");
	CHECK_EQ(hw_luau_roblox_move_player(vm, 1001, 50.0, 5.0, 0.0), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_fire_click_detector(vm, cd, 1001), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_fire_proximity_prompt(vm, pp, 1001), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CD_HITS").as.n, 0.0, 1e-9), "far ClickDetector rejected");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "PP_HITS").as.n, 0.0, 1e-9), "far ProximityPrompt rejected");
	CHECK_EQ(hw_luau_roblox_move_player(vm, 1001, 3.0, 5.0, 0.0), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_fire_click_detector(vm, cd, 1001), HW_LUAU_OK);
	CHECK_EQ(hw_luau_roblox_fire_proximity_prompt(vm, pp, 1001), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CD_HITS").as.n, 1.0, 1e-9), "near ClickDetector accepted");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "PP_HITS").as.n, 1.0, 1e-9), "near ProximityPrompt accepted");

	hw_luau_vm_free(vm);
	printf("ok wave19_gameplay\n");
	fflush(stdout);
}

typedef struct wave20_mut_log {
	int kick_count;
	char kick_reason[64];
} wave20_mut_log;

static void wave20_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave20_mut_log *wl = (wave20_mut_log *)ctx;
	if (strcmp(prop_name, "kick_player") == 0 && val.type == HW_LUAU_STR) {
		wl->kick_count++;
		snprintf(wl->kick_reason, sizeof(wl->kick_reason), "%s", hw_luau_str_data(val.as.s));
	}
}

static void test_wave20_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	wave20_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave20_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 2020, "W20");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "local s = Instance.new('Sound', workspace)\n"
	                  "s.SoundId = 'rbxassetid://999'\n"
	                  "s.TimeLength = 0.08\n"
	                  "s.Looped = true\n"
	                  "LOOPS = 0\n"
	                  "LAST_LOOP = 0\n"
	                  "s.DidLoop:Connect(function(_, cnt) LOOPS = LOOPS + 1; LAST_LOOP = cnt end)\n"
	                  "SND = s\n"
	                  "s:Play()\n"
	                  "local loc = game:GetService('LocalizationService')\n"
	                  "SYS_LOC = loc.SystemLocaleId\n"
	                  "local tr = loc:GetTranslatorForLocaleAsync('fr-fr')\n"
	                  "TR_LOC = tr.LocaleId\n"
	                  "TR_TXT = tr:Translate(workspace, 'Hello')\n"
	                  "TR_KEY = tr:FormatByKey('UI_OK')\n"
	                  "REM_FIRED = false\n"
	                  "game.Players.PlayerRemoving:Connect(function() REM_FIRED = true end)\n"
	                  "local p = game.Players:FindFirstChild('W20')\n"
	                  "p:Kick('bye w20')\n"
	                  "local pp = Instance.new('ProximityPrompt', workspace)\n"
	                  "pp.HoldDuration = 0.1\n"
	                  "HB_CNT = 0; HE_CNT = 0; TR_CNT = 0\n"
	                  "pp.PromptButtonHoldBegan:Connect(function() HB_CNT = HB_CNT + 1 end)\n"
	                  "pp.PromptButtonHoldEnded:Connect(function() HE_CNT = HE_CNT + 1 end)\n"
	                  "pp.Triggered:Connect(function() TR_CNT = TR_CNT + 1 end)\n"
	                  "pp:InputHoldBegin(p)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w20 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "SYS_LOC").as.s), "en-us") == 0, "SystemLocaleId");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "TR_LOC").as.s), "fr-fr") == 0, "Translator LocaleId");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "TR_TXT").as.s), "Hello") == 0, "Translate passthrough");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "TR_KEY").as.s), "UI_OK") == 0, "FormatByKey");
	CHECK_EQ(hw_luau_vm_get_global(vm, "REM_FIRED").as.b, 1);
	CHECK_EQ(wl.kick_count, 1);
	CHECK(strcmp(wl.kick_reason, "bye w20") == 0, "kick_player reason");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "HB_CNT").as.n, 1.0, 1e-9), "HoldBegan fired");

	for (uint64_t t = 1; t <= 4; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm, t, 0.05), HW_LUAU_OK);
	}
	CHECK(hw_luau_vm_get_global(vm, "LOOPS").as.n >= 2.0, "Sound.DidLoop fired >= 2");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LAST_LOOP").as.n, hw_luau_vm_get_global(vm, "LOOPS").as.n, 1e-9),
	      "loopCount increments");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "HE_CNT").as.n, 1.0, 1e-9), "HoldEnded fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TR_CNT").as.n, 1.0, 1e-9), "Triggered fired after hold");

	const char *stop_s = "SND:Stop()\nPREV_LOOPS = LOOPS\n";
	CHECK_EQ(hw_luau_vm_exec(vm, stop_s, strlen(stop_s)), HW_LUAU_OK);
	for (uint64_t t = 5; t <= 8; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm, t, 0.05), HW_LUAU_OK);
	}
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "LOOPS").as.n, hw_luau_vm_get_global(vm, "PREV_LOOPS").as.n, 1e-9),
	      "Stop() ended looping");

	hw_luau_vm_free(vm);
	printf("ok wave20_gameplay\n");
	fflush(stdout);
}

typedef struct wave21_mut_log {
	int pos_muts;
} wave21_mut_log;

static void wave21_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)val;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave21_mut_log *wl = (wave21_mut_log *)ctx;
	if (strcmp(prop_name, "Position") == 0) wl->pos_muts++;
}

static void test_wave21_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	wave21_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave21_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 2121, "W21");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "local p = game.Players:FindFirstChild('W21')\n"
	                  "local hrp = p.Character.HumanoidRootPart\n"
	                  "local hum = p.Character:FindFirstChildOfClass('Humanoid')\n"
	                  "hrp.Position = Vector3.new(0, 5, 0)\n"
	                  "hum.WalkSpeed = 40\n"
	                  "local pad = Instance.new('Part', workspace)\n"
	                  "pad.Name = 'Pad'\n"
	                  "pad.Position = Vector3.new(10, 5, 0)\n"
	                  "pad.Size = Vector3.new(6, 6, 6)\n"
	                  "TOUCHED_CNT = 0; ENDED_CNT = 0\n"
	                  "pad.Touched:Connect(function() TOUCHED_CNT = TOUCHED_CNT + 1 end)\n"
	                  "pad.TouchEnded:Connect(function() ENDED_CNT = ENDED_CNT + 1 end)\n"
	                  "hum:MoveTo(Vector3.new(25, 5, 0))\n"
	                  "local m = Instance.new('Model', workspace)\n"
	                  "local a = Instance.new('Part', m); a.Name = 'A'; a.Position = Vector3.new(0, 0, 0)\n"
	                  "local b = Instance.new('Part', m); b.Name = 'B'; b.Position = Vector3.new(4, 2, 0)\n"
	                  "m.PrimaryPart = a\n"
	                  "m:PivotTo(CFrame.new(50, 10, 0))\n"
	                  "MOV_AX = a.Position.X\n"
	                  "MOV_BX = b.Position.X\n"
	                  "MOV_BY = b.Position.Y\n"
	                  "local bb = m:GetBoundingBox()\n"
	                  "BB_X = bb.X\n"
	                  "local orig = Instance.new('Part', workspace)\n"
	                  "orig:SetAttribute('TagVal', 42)\n"
	                  "orig:AddTag('Coin')\n"
	                  "local keep = Instance.new('StringValue', orig); keep.Name = 'Keep'; keep.Value = 'ok'\n"
	                  "local skip = Instance.new('StringValue', orig); skip.Name = 'Skip'; skip.Archivable = false\n"
	                  "local cl = orig:Clone()\n"
	                  "CL_ATTR = cl:GetAttribute('TagVal')\n"
	                  "CL_TAG = cl:HasTag('Coin')\n"
	                  "CL_KEEP = (cl:FindFirstChild('Keep') ~= nil)\n"
	                  "CL_SKIP = (cl:FindFirstChild('Skip') == nil)\n"
	                  "local t1 = Instance.new('Part', workspace)\n"
	                  "t1.Position = Vector3.new(100, 5, 0); t1.Size = Vector3.new(4, 4, 4)\n"
	                  "local t2 = Instance.new('Part', workspace)\n"
	                  "t2.Position = Vector3.new(102, 5, 0); t2.Size = Vector3.new(4, 4, 4)\n"
	                  "TOUCH_LIST_LEN = #t1:GetTouchingParts()\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w21 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOV_AX").as.n, 50.0, 1e-9), "PivotTo moved A");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOV_BX").as.n, 54.0, 1e-9), "PivotTo preserved B X offset");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOV_BY").as.n, 12.0, 1e-9), "PivotTo preserved B Y offset");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "BB_X").as.n, 52.0, 1e-9), "GetBoundingBox center X");
	CHECK(wl.pos_muts >= 2, "PivotTo emitted Position mutations");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "CL_ATTR").as.n, 42.0, 1e-9), "Clone preserved attr");
	CHECK_EQ(hw_luau_vm_get_global(vm, "CL_TAG").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "CL_KEEP").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "CL_SKIP").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "TOUCH_LIST_LEN").as.n, 1.0, 1e-9), "GetTouchingParts == 1");

	// Walk from X=0 past pad at X=10 (width 6 -> [7,13]) to X=25 at WalkSpeed=40.
	for (uint64_t t = 1; t <= 10; t++) {
		CHECK_EQ(hw_luau_roblox_tick(vm, t, 0.1), HW_LUAU_OK);
	}
	CHECK(hw_luau_vm_get_global(vm, "TOUCHED_CNT").as.n >= 1.0, "Touched fired while walking into pad");
	CHECK(hw_luau_vm_get_global(vm, "ENDED_CNT").as.n >= 1.0, "TouchEnded fired after leaving pad");

	hw_luau_vm_free(vm);
	printf("ok wave21_gameplay\n");
	fflush(stdout);
}

static void test_wave22_gameplay(void) {
	(void)remove("/tmp/holywisp-datastores/99922/W22Store.json");
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	hw_luau_roblox_set_place_id(vm, 99922);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 2222, "W22");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "local p = game.Players:GetPlayerByUserId(2222)\n"
	                  "BY_UID_OK = (p ~= nil and p.Name == 'W22')\n"
	                  "BY_CHR_OK = (game.Players:GetPlayerFromCharacter(p.Character) == p)\n"
	                  "FPDH = workspace.FallenPartsDestroyHeight\n"
	                  "Instance.new('ForceField', p.Character)\n"
	                  "DIED_CNT = 0\n"
	                  "p.Character:FindFirstChildOfClass('Humanoid').Died:Connect(function() "
	                  "DIED_CNT = DIED_CNT + 1 end)\n"
	                  "p.Character.HumanoidRootPart.Position = Vector3.new(0, -600, 0)\n"
	                  "local dss = game:GetService('DataStoreService')\n"
	                  "local st = dss:GetDataStore('W22Store')\n"
	                  "st:SetAsync('alpha', 1)\n"
	                  "st:SetAsync('beta', 2)\n"
	                  "local ds_page = dss:ListDataStoresAsync('W22'):GetCurrentPage()\n"
	                  "DS_CNT = #ds_page\n"
	                  "DS_NAME = ds_page[1] and ds_page[1].Name or ''\n"
	                  "local k_page = st:ListKeysAsync('a'):GetCurrentPage()\n"
	                  "KEY_CNT = #k_page\n"
	                  "KEY_NAME = k_page[1] and k_page[1].KeyName or ''\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w22 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "BY_UID_OK").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "BY_CHR_OK").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "FPDH").as.n, -500.0, 1e-9), "FallenPartsDestroyHeight == -500");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "DS_CNT").as.n, 1.0, 1e-9), "ListDataStoresAsync == 1");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "DS_NAME").as.s), "W22Store") == 0,
	      "ListDataStoresAsync name");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "KEY_CNT").as.n, 1.0, 1e-9), "ListKeysAsync('a') == 1");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "KEY_NAME").as.s), "alpha") == 0,
	      "ListKeysAsync name");

	// Tick triggers void kill even with ForceField.
	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.05), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "DIED_CNT").as.n, 1.0, 1e-9), "void kill fired Died");

	// LoadCharacter replaces character with full health.
	const char *lchk = "local p = game.Players:GetPlayerByUserId(2222)\n"
	                   "REM_CNT = 0; ADD_CNT = 0\n"
	                   "p.CharacterRemoving:Connect(function() REM_CNT = REM_CNT + 1 end)\n"
	                   "p.CharacterAdded:Connect(function() ADD_CNT = ADD_CNT + 1 end)\n"
	                   "p:LoadCharacter()\n"
	                   "NEW_HP = p.Character:FindFirstChildOfClass('Humanoid').Health\n";
	CHECK_EQ(hw_luau_vm_exec(vm, lchk, strlen(lchk)), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "REM_CNT").as.n, 1.0, 1e-9), "LoadCharacter fired CharacterRemoving");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "ADD_CNT").as.n, 1.0, 1e-9), "LoadCharacter fired CharacterAdded");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "NEW_HP").as.n, 100.0, 1e-9), "LoadCharacter restored Health=100");

	// Guest negative UserId lookup + LoadCharacter regression (Probe #36).
	hw_luau_val guest = hw_luau_roblox_add_player(vm, (uint64_t)(int64_t)-1234, "Guest 1234");
	CHECK_EQ(guest.type, HW_LUAU_TABLE);
	const char *gchk = "local g = game.Players:FindFirstChild('Guest 1234')\n"
	                   "g.UserId = -1234\n"
	                   "G_BY_UID = (game.Players:GetPlayerByUserId(-1234) == g)\n"
	                   "G_ADDED = 0\n"
	                   "g.CharacterAdded:Connect(function() G_ADDED = G_ADDED + 1 end)\n"
	                   "g:LoadCharacter()\n";
	CHECK_EQ(hw_luau_vm_exec(vm, gchk, strlen(gchk)), HW_LUAU_OK);
	CHECK_EQ(hw_luau_vm_get_global(vm, "G_BY_UID").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "G_ADDED").as.n, 1.0, 1e-9), "guest LoadCharacter fired");

	hw_luau_vm_free(vm);
	(void)remove("/tmp/holywisp-datastores/99922/W22Store.json");
	printf("ok wave22_gameplay\n");
	fflush(stdout);
}

typedef struct wave23_mut_log {
	int proj_muts;
} wave23_mut_log;

static void wave23_on_mut(void *ctx, hw_luau_mut_kind kind, hw_luau_val inst, const char *prop_name, hw_luau_val val,
                          const hw_luau_val *args, int nargs) {
	(void)inst;
	(void)val;
	(void)args;
	(void)nargs;
	if (kind != HW_LUAU_MUT_PROP || !prop_name) return;
	wave23_mut_log *wl = (wave23_mut_log *)ctx;
	if (strcmp(prop_name, "Position") == 0) wl->proj_muts++;
}

static void test_wave23_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);
	wave23_mut_log wl;
	memset(&wl, 0, sizeof(wl));
	hw_luau_roblox_set_mutation_cb(vm, wave23_on_mut, &wl);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 2323, "W23");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *src = "local ms = Instance.new('ModuleScript', game:GetService('ReplicatedStorage'))\n"
	                  "ms.Name = 'Shared'\n"
	                  "ms.Source = 'local T = {count = 0}; return T'\n"
	                  "local a = require(ms); a.count = a.count + 1\n"
	                  "local b = require(ms); b.count = b.count + 1\n"
	                  "MOD_SAME = (a == b)\n"
	                  "MOD_CNT = a.count\n"
	                  "local rf = Instance.new('RemoteFunction', game:GetService('ReplicatedStorage'))\n"
	                  "rf.Name = 'DoubleFn'\n"
	                  "rf.OnServerInvoke = function(p, x) return x * 2 end\n"
	                  "local light = game:GetService('Lighting')\n"
	                  "light:SetMinutesAfterMidnight(720)\n"
	                  "MAM = light:GetMinutesAfterMidnight()\n"
	                  "STN = workspace:GetServerTimeNow()\n"
	                  "PRE_CNT = 0; POST_CNT = 0\n"
	                  "game:GetService('RunService').PreSimulation:Connect(function() PRE_CNT = PRE_CNT + 1 end)\n"
	                  "game:GetService('RunService').PostSimulation:Connect(function() POST_CNT = POST_CNT + 1 end)\n"
	                  "local vs = Instance.new('VehicleSeat', workspace)\n"
	                  "local hum = game.Players:FindFirstChild('W23').Character:FindFirstChildOfClass('Humanoid')\n"
	                  "vs:Sit(hum)\n"
	                  "VS_OCC = (vs.Occupant == hum)\n"
	                  "HUM_SEAT = (hum.SeatPart == vs)\n"
	                  "PROJ = Instance.new('Part', workspace)\n"
	                  "PROJ.Anchored = false\n"
	                  "PROJ.Position = Vector3.new(0, 5, 0)\n"
	                  "PROJ.AssemblyLinearVelocity = Vector3.new(30, 0, 0)\n"
	                  "BTC_RAN = false\n"
	                  "game:BindToClose(function() BTC_RAN = true end)\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, src, strlen(src));
	CHECK(rc == HW_LUAU_OK, "w23 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK_EQ(hw_luau_vm_get_global(vm, "MOD_SAME").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MOD_CNT").as.n, 2.0, 1e-9), "ModuleScript cached shared table");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "MAM").as.n, 720.0, 1e-9), "MinutesAfterMidnight == 720");
	CHECK(hw_luau_vm_get_global(vm, "STN").as.n > 0.0, "GetServerTimeNow > 0");
	CHECK_EQ(hw_luau_vm_get_global(vm, "VS_OCC").as.b, 1);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HUM_SEAT").as.b, 1);

	// RemoteFunction server invoke JSON entrypoint.
	char out_json[128];
	CHECK_EQ(hw_luau_roblox_invoke_remote_server(vm, 2323, "DoubleFn", "[21]", out_json, sizeof(out_json)), 0);
	CHECK(strcmp(out_json, "42") == 0, "invoke_remote_server returned 42, got %s", out_json);

	// Step velocity + RunService Pre/PostSimulation + DistributedGameTime.
	int pre_m = wl.proj_muts;
	CHECK_EQ(hw_luau_roblox_tick(vm, 1, 0.5), HW_LUAU_OK);
	CHECK(wl.proj_muts > pre_m, "unanchored projectile emitted Position mut");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "PRE_CNT").as.n, 1.0, 1e-9), "PreSimulation fired");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "POST_CNT").as.n, 1.0, 1e-9), "PostSimulation fired");
	const char *pchk = "PROJ_X = PROJ.Position.X; DGT = workspace.DistributedGameTime\n";
	CHECK_EQ(hw_luau_vm_exec(vm, pchk, strlen(pchk)), HW_LUAU_OK);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "PROJ_X").as.n, 15.0, 1e-6), "projectile moved to X=15");
	CHECK(hw_luau_vm_get_global(vm, "DGT").as.n > 0.0, "DistributedGameTime > 0");

	// BindToClose execution.
	hw_luau_roblox_run_bind_to_close(vm);
	CHECK_EQ(hw_luau_vm_get_global(vm, "BTC_RAN").as.b, 1);

	hw_luau_vm_free(vm);
	printf("ok wave23_gameplay\n");
	fflush(stdout);
}

static void test_wave24_gameplay(void) {
	hw_luau_vm *vm = hw_luau_vm_new(NULL);
	CHECK(vm != NULL, "vm created");
	CHECK_EQ(hw_luau_roblox_register(vm), 0);

	const char *setup = "local sp = game:GetService('StarterPlayer')\n"
	                    "sp.CharacterWalkSpeed = 28\n"
	                    "sp.CharacterJumpPower = 75\n"
	                    "sp.CharacterJumpHeight = 11.5\n"
	                    "sp.CharacterUseJumpPower = false\n"
	                    "sp.AutoJumpEnabled = false\n";
	CHECK_EQ(hw_luau_vm_exec(vm, setup, strlen(setup)), HW_LUAU_OK);

	hw_luau_val plr = hw_luau_roblox_add_player(vm, 2424, "W24");
	CHECK_EQ(plr.type, HW_LUAU_TABLE);

	const char *chk = "local p = game.Players:FindFirstChild('W24')\n"
	                  "local hum = p.Character:FindFirstChildOfClass('Humanoid')\n"
	                  "WS = hum.WalkSpeed\n"
	                  "JP = hum.JumpPower\n"
	                  "JH = hum.JumpHeight\n"
	                  "UJP = hum.UseJumpPower\n"
	                  "AJ = hum.AutoJumpEnabled\n"
	                  "local d = Instance.new('HumanoidDescription')\n"
	                  "d.HeightScale = 1.4\n"
	                  "d.HeadColor = Color3.new(1, 0, 0)\n"
	                  "d.Shirt = 12345\n"
	                  "d.HatAccessory = '999'\n"
	                  "hum:ApplyDescription(d)\n"
	                  "local d2 = hum:GetAppliedDescription()\n"
	                  "D_HS = d2.HeightScale\n"
	                  "D_HR = d2.HeadColor.R\n"
	                  "D_SH = d2.Shirt\n"
	                  "D_HAT = d2.HatAccessory\n"
	                  "local m = game.Players:CreateHumanoidModelFromDescription(d, Enum.HumanoidRigType.R6)\n"
	                  "M_OK = (m ~= nil and m:FindFirstChildOfClass('Humanoid') ~= nil)\n"
	                  "M_HS = m:FindFirstChildOfClass('Humanoid'):GetAppliedDescription().HeightScale\n";
	hw_luau_err rc = hw_luau_vm_exec(vm, chk, strlen(chk));
	CHECK(rc == HW_LUAU_OK, "w24 exec failed: %s", hw_luau_vm_last_error(vm));
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "WS").as.n, 28.0, 1e-9), "StarterPlayer WalkSpeed propagated");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "JP").as.n, 75.0, 1e-9), "StarterPlayer JumpPower propagated");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "JH").as.n, 11.5, 1e-9), "StarterPlayer JumpHeight propagated");
	CHECK_EQ(hw_luau_vm_get_global(vm, "UJP").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "AJ").as.b, 0);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "D_HS").as.n, 1.4, 1e-9), "GetAppliedDescription HeightScale");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "D_HR").as.n, 1.0, 1e-9), "GetAppliedDescription HeadColor.R");
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "D_SH").as.n, 12345.0, 1e-9), "GetAppliedDescription Shirt");
	CHECK(strcmp(hw_luau_str_data(hw_luau_vm_get_global(vm, "D_HAT").as.s), "999") == 0,
	      "GetAppliedDescription HatAccessory");
	CHECK_EQ(hw_luau_vm_get_global(vm, "M_OK").as.b, 1);
	CHECK(approx_eq(hw_luau_vm_get_global(vm, "M_HS").as.n, 1.4, 1e-9), "CreateHumanoidModel applied desc");

	hw_luau_vm_free(vm);
	printf("ok wave24_gameplay\n");
	fflush(stdout);
}

int main(void) {
	test_print_and_math();
	test_sandbox_runaway_loop();
	test_sandbox_mem_cap();
	test_sandbox_absent_globals();
	test_part_touched_and_hierarchy();
	test_roblox_datatypes();
	test_runservice_tween_remote_tasks();
	test_determinism_no_wall_clock();
	test_script_handle_api();
	test_upstream_luau_features();
	test_legacy_2006_2017_roblox_api();
	test_modern_services_and_datatypes();
	test_require_yield_and_hydrate();
	test_props_backing_damage_and_invoke();
	test_wave4_gameplay_apis();
	test_wave6_gameplay_apis();
	test_wave10_waitforchild_and_equip();
	test_wave13_features();
	test_wave14_cs_tween_debris();
	test_wave15_gameplay();
	test_wave16_gameplay();
	test_wave17_gameplay();
	test_wave18_gameplay();
	test_wave19_gameplay();
	test_wave20_gameplay();
	test_wave21_gameplay();
	test_wave22_gameplay();
	test_wave23_gameplay();
	test_wave24_gameplay();
	CHECK(g_checks > 0, "ran checks");
	printf("all %d checks passed\n", g_checks);
	return 0;
}
