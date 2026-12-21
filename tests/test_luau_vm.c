/*
 * tests/test_luau_vm.c - unit and integration tests for the sandboxed Luau-subset runtime
 * and Roblox API surface.
 */
#include "engine/luau_roblox_api.h"
#include "engine/luau_vm.h"
#include "test.h"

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
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_REQUIRE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_DOFILE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_LOADFILE").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_DEBUG").as.b, 0);
	CHECK_EQ(hw_luau_vm_get_global(vm, "HAS_PACKAGE").as.b, 0);

	// Calling require must error safely.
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
	CHECK(g_checks > 0, "ran checks");
	printf("all %d checks passed\n", g_checks);
	return 0;
}
