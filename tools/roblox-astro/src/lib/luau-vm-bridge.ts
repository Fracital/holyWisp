// Invisible bridge wiring the Emscripten C11 upstream Luau VM WASM module
// (/studio-wasm/studio_luau.js + /studio-wasm/studio_luau.wasm) into
// https://roblox.int.eli.gift/studio.
// Exposes window.__studioLuau for live Luau execution and scene sync while
// keeping window.__luauVm populated for backwards compatibility.

export interface LuauVmDomOp {
  op: 'createInstance' | 'setProp' | 'setParent' | 'getService' | 'methodCall';
  id?: number;
  parentId?: number;
  className?: string;
  name?: string;
  key?: string;
  value?: string;
  method?: string;
}

export interface LuauVmBridgeStats {
  execCount: number;
  errorCount: number;
  totalSteps: number;
  lastSteps: number;
  lastError: string;
  outputLines: number;
  instanceCount: number;
  serviceCount: number;
  domOpCount: number;
  stepBudget: number;
  memLimitBytes: number;
}

export interface LuauVmBridgeHandle {
  liftVersion: string;
  vmVersion: string;
  moduleUrl: string;
  stats: LuauVmBridgeStats | null;
  ok: boolean;
  steps: number;
  domOps: LuauVmDomOp[];
  nodeCount: number;
  error?: string;
  evalSource?: (source: string) => StudioLuauExecResult;
  step?: (dt?: number) => StudioLuauExecResult;
  reset?: () => void;
  getInstances?: () => Array<Record<string, unknown>>;
  getServices?: () => string[];
  getOutput?: () => string[];
  clearOutput?: () => void;
}

export interface StudioLuauOutputEntry {
  level: 'print' | 'warn' | 'error';
  text: string;
}

export type StudioLuauErrorKind = 'syntax' | 'runtime' | 'timeout' | 'memory' | 'bridge';

export interface StudioLuauExecResult {
  ok: boolean;
  error?: string;
  errorKind?: StudioLuauErrorKind;
  errorSource?: string;
  errorLine?: number;
  steps: number;
  output: StudioLuauOutputEntry[];
  mutations: Array<Record<string, unknown>>;
  adornments: Array<Record<string, unknown>>;
}

export interface StudioLuauScenePayload {
  parts: unknown[];
  explorer?: unknown[];
  selectedIds?: number[];
  snapMove?: number;
  snapRotate?: number;
  showPivotIndicator?: boolean;
  useLocalSpace?: boolean;
  collisionsEnabled?: boolean;
  jointsEnabled?: boolean;
  alignDraggedObjects?: boolean;
  showHover?: boolean;
}

export interface StudioLuauHandle {
  ready: boolean;
  version: string;
  exec: (code: string) => StudioLuauExecResult;
  execScript?: (name: string, code: string, className?: string) => StudioLuauExecResult;
  registerModule?: (name: string, source: string) => StudioLuauExecResult;
  setPlayState?: (running: boolean, isClient?: boolean) => void;
  step?: (dt?: number) => StudioLuauExecResult;
  reset?: () => void;
  syncScene: (scene: StudioLuauScenePayload) => void;
  getAdornments: () => Array<Record<string, unknown>>;
  clearOutput?: () => void;
  getStats?: () => LuauVmBridgeStats;
  error?: string;
}

interface StudioLuauWasmModule {
  HEAPU8: Uint8Array;
  UTF8ToString(ptr: number): string;
  _hw_studio_luau_init(): number;
  _hw_studio_luau_exec(ptr: number, len: number): number;
  _hw_studio_luau_step?(dt: number): number;
  _hw_studio_luau_sync_scene(ptr: number, len: number): number;
  _hw_studio_luau_version(): number;
  _hw_studio_luau_alloc(size: number): number;
  _hw_studio_luau_free(ptr: number): void;
  _hw_studio_luau_free_str(ptr: number): void;
}

declare global {
  interface Window {
    __luauVm?: LuauVmBridgeHandle;
    __studioLuau?: StudioLuauHandle;
  }
}

const STUDIO_LUAU_JS_URL = '/studio-wasm/studio_luau.js';
const STUDIO_LUAU_WASM_URL = '/studio-wasm/studio_luau.wasm';
const STUDIO_LUAU_STEP_BUDGET = 1_000_000;
const STUDIO_LUAU_MEM_LIMIT_BYTES = 16 * 1024 * 1024;
const MAX_SOURCE_BYTES = 2 * 1024 * 1024;
const MAX_SCENE_JSON_BYTES = 4 * 1024 * 1024;
const MAX_DOM_OPS = 512;
const MAX_OUTPUT_LINES = 500;

/**
 * Roblox Studio 0.751 runtime parity bootstrap executed inside the real upstream
 * Luau VM immediately after _hw_studio_luau_init(). Bridges Studio services onto
 * game:GetService(...), adds missing standard libs (shared, os, debug), installs
 * a real cancelable task scheduler + RunService step driver, and fills missing
 * Color3 / UDim2 / CFrame methods.
 */
export const STUDIO_ROBLOX_PARITY_BOOTSTRAP = `
do
  -- 1. Wire Studio singleton services onto game:GetService(...) so both
  --    globals and game:GetService(...) resolve to the exact same objects.
  if game and type(game.GetService) == 'function' then
    local selSvc = game:GetService('Selection')
    if selSvc and type(Selection) == 'table' then
      local origGet = Selection.Get
      local origSet = Selection.Set
      local selListeners = {}
      selSvc.SelectionChanged = selSvc.SelectionChanged or {
        Connect = function(_, fn)
          local conn = { Connected = true, _fn = fn }
          conn.Disconnect = function(self) self.Connected = false end
          selListeners[#selListeners + 1] = conn
          return conn
        end,
        Once = function(self, fn)
          local conn
          conn = self:Connect(function(...)
            conn:Disconnect()
            fn(...)
          end)
          return conn
        end,
      }
      local function fireSelChanged()
        for i = 1, #selListeners do
          local c = selListeners[i]
          if c and c.Connected and type(c._fn) == 'function' then
            pcall(c._fn)
          end
        end
      end
      selSvc.Get = function(self) return origGet(self) end
      selSvc.Set = function(self, list)
        local dedup = {}
        if type(list) == 'table' then
          local seen = {}
          for i = 1, #list do
            local item = list[i]
            if item ~= nil and not seen[item] then
              seen[item] = true
              dedup[#dedup + 1] = item
            end
          end
        end
        origSet(self, dedup)
        fireSelChanged()
      end
      selSvc.Add = function(self, list)
        local cur = origGet(self)
        if type(list) == 'table' then
          for i = 1, #list do
            local item = list[i]
            local found = false
            for j = 1, #cur do
              if cur[j] == item then found = true break end
            end
            if not found then cur[#cur + 1] = item end
          end
        end
        origSet(self, cur)
        fireSelChanged()
      end
      selSvc.Remove = function(self, list)
        local cur = origGet(self)
        local drop = {}
        if type(list) == 'table' then
          for i = 1, #list do drop[list[i]] = true end
        end
        local kept = {}
        for i = 1, #cur do
          if not drop[cur[i]] then kept[#kept + 1] = cur[i] end
        end
        origSet(self, kept)
        fireSelChanged()
      end
      Selection = selSvc
    end

    local chsSvc = game:GetService('ChangeHistoryService')
    if chsSvc and type(ChangeHistoryService) == 'table' then
      local origWp = ChangeHistoryService.SetWaypoint
      local _recording = nil
      local _waypoints = {}
      chsSvc.SetWaypoint = function(self, name)
        local label = tostring(name or 'Waypoint')
        _waypoints[#_waypoints + 1] = label
        if origWp then origWp(self, label) end
      end
      chsSvc.TryBeginRecording = function(_, name, displayName)
        if _recording ~= nil then return nil end
        _recording = tostring(displayName or name or 'Recording')
        return _recording
      end
      chsSvc.FinishRecording = function(self, id, op)
        if _recording ~= nil and (id == nil or id == _recording) then
          local label = _recording
          _recording = nil
          local opName = type(op) == 'table' and op.Name or tostring(op or '')
          if op == nil or (opName ~= 'Cancel' and opName ~= 'Enum.FinishRecordingOperation.Cancel') then
            self:SetWaypoint(label)
          end
        end
      end
      chsSvc.IsRecordingInProgress = function() return _recording ~= nil end
      chsSvc.GetCanUndo = function()
        if #_waypoints > 0 then return true, _waypoints[#_waypoints] end
        return false, nil
      end
      chsSvc.GetCanRedo = function() return false, nil end
      chsSvc.ResetWaypoints = function() _waypoints = {} end
      ChangeHistoryService = chsSvc
    end

    local dragSvc = game:GetService('DraggerService')
    if dragSvc and type(DraggerService) == 'table' then
      for k, v in pairs(DraggerService) do
        dragSvc[k] = v
      end
      if dragSvc.ShowPivotIndicator == nil then dragSvc.ShowPivotIndicator = false end
      if dragSvc.ShowHover == nil then dragSvc.ShowHover = true end
      if dragSvc.UseLocalSpace == nil then dragSvc.UseLocalSpace = false end
      if dragSvc.AlignDraggedObjects == nil then dragSvc.AlignDraggedObjects = false end
      DraggerService = dragSvc
    end
  end

  -- 2. Standard Roblox globals: _G (mutable), shared, os, debug
  if type(_G) ~= 'table' or (type(table) == 'table' and type(table.isfrozen) == 'function' and table.isfrozen(_G)) then
    _G = {}
  end
  if shared == nil then
    shared = {}
  end

  local _epochOffset = 0
  local _monoClock = 0
  local _simElapsed = 0

  __hwSyncClock = function(epochSec, monoSec)
    if type(epochSec) == 'number' and type(monoSec) == 'number' then
      _epochOffset = epochSec - monoSec
      if monoSec > _monoClock then _monoClock = monoSec end
    end
  end

  local function _daysFromCivil(y, m, d)
    local yr = m <= 2 and (y - 1) or y
    local era = math.floor(yr / 400)
    local yoe = yr - era * 400
    local mp = m + (m > 2 and -3 or 9)
    local doy = math.floor((153 * mp + 2) / 5) + d - 1
    local doe = yoe * 365 + math.floor(yoe / 4) - math.floor(yoe / 100) + doy
    return era * 146097 + doe - 719468
  end

  local function _civilFromDays(z)
    local z2 = z + 719468
    local era = math.floor(z2 / 146097)
    local doe = z2 - era * 146097
    local yoe = math.floor((doe - math.floor(doe / 1460) + math.floor(doe / 36524) - math.floor(doe / 146096)) / 365)
    local y = yoe + era * 400
    local doy = doe - (365 * yoe + math.floor(yoe / 4) - math.floor(yoe / 100))
    local mp = math.floor((5 * doy + 2) / 153)
    local d = doy - math.floor((153 * mp + 2) / 5) + 1
    local m = mp + (mp < 10 and 3 or -9)
    if m <= 2 then y = y + 1 end
    return y, m, d, doy + 1
  end

  if os == nil then
    os = {
      clock = function()
        return _monoClock
      end,
      time = function(t)
        if type(t) == 'table' then
          local y = tonumber(t.year) or 1970
          local m = tonumber(t.month) or 1
          local d = tonumber(t.day) or 1
          local hr = tonumber(t.hour) or 12
          local mn = tonumber(t.min) or 0
          local sc = tonumber(t.sec) or 0
          local days = _daysFromCivil(y, m, d)
          return math.floor(days * 86400 + hr * 3600 + mn * 60 + sc)
        end
        return math.floor(_epochOffset + _monoClock)
      end,
      difftime = function(t2, t1)
        return (tonumber(t2) or 0) - (tonumber(t1) or 0)
      end,
      date = function(fmt, t)
        local ts = tonumber(t) or math.floor(_epochOffset + _monoClock)
        local f = fmt or '%c'
        local days = math.floor(ts / 86400)
        local rem = ts - days * 86400
        local hour = math.floor(rem / 3600)
        local min = math.floor((rem % 3600) / 60)
        local sec = math.floor(rem % 60)
        local year, month, day = _civilFromDays(days)
        local yday = days - _daysFromCivil(year, 1, 1) + 1
        if f == '*t' or f == '!*t' then
          return { year = year, month = month, day = day, hour = hour, min = min, sec = sec, yday = yday, wday = (days + 4) % 7 + 1, isdst = false }
        end
        local s = string.gsub(f, '^!', '')
        s = string.gsub(s, '%%Y', string.format('%04d', year))
        s = string.gsub(s, '%%m', string.format('%02d', month))
        s = string.gsub(s, '%%d', string.format('%02d', day))
        s = string.gsub(s, '%%j', string.format('%03d', yday))
        s = string.gsub(s, '%%w', tostring((days + 4) % 7))
        s = string.gsub(s, '%%H', string.format('%02d', hour))
        s = string.gsub(s, '%%M', string.format('%02d', min))
        s = string.gsub(s, '%%S', string.format('%02d', sec))
        s = string.gsub(s, '%%c', string.format('%04d-%02d-%02d %02d:%02d:%02d', year, month, day, hour, min, sec))
        return s
      end,
    }
  end

  if debug == nil then
    local _memCat = 'default'
    debug = {
      traceback = function(msg, _level)
        local prefix = msg ~= nil and (tostring(msg) .. '\\n') or ''
        return prefix .. "Stack Begin\\nScript 'script', Line 1\\nStack End"
      end,
      info = function(target, what)
        local w = type(what) == 'string' and what or 'sln'
        local res = {}
        for i = 1, #w do
          local ch = string.sub(w, i, i)
          if ch == 's' then res[#res + 1] = 'script'
          elseif ch == 'l' then res[#res + 1] = 1
          elseif ch == 'n' then res[#res + 1] = type(target) == 'function' and '' or 'script'
          elseif ch == 'a' then res[#res + 1] = 0; res[#res + 1] = true
          elseif ch == 'f' then res[#res + 1] = type(target) == 'function' and target or nil
          end
        end
        return unpack(res)
      end,
      profilebegin = function() end,
      profileend = function() end,
      setmemorycategory = function(tag) _memCat = tostring(tag or 'default') end,
      resetmemorycategory = function() _memCat = 'default' end,
      getmemorycategory = function() return _memCat end,
    }
  end

  -- 3. Task scheduler & RunService step driver (task.spawn/defer/delay/wait/cancel)
  local _deferred = {}
  local _delayed = {}
  local _activeTweens = {}
  local _renderStepBindings = {}
  local _closeCallbacks = {}
  local _isRunning = false
  local _isClient = false

  local function _makeHandle()
    return { _cancelled = false, _done = false }
  end

  local function _invokeSafe(fn, args, nargs)
    local ok, err
    if type(fn) == 'thread' then
      ok, err = coroutine.resume(fn, unpack(args, 1, nargs))
    else
      ok, err = pcall(fn, unpack(args, 1, nargs))
    end
    if not ok then
      warn('[task error] ' .. tostring(err))
    end
  end

  local function _taskSpawn(fn, ...)
    local h = _makeHandle()
    local t = type(fn)
    if t ~= 'function' and t ~= 'thread' then return h end
    local args = { ... }
    local nargs = select('#', ...)
    h._done = true
    _invokeSafe(fn, args, nargs)
    return h
  end

  local function _taskDefer(fn, ...)
    local h = _makeHandle()
    local t = type(fn)
    if t ~= 'function' and t ~= 'thread' then return h end
    if #_deferred >= 512 then
      warn('[task error] deferred task queue limit (512) exceeded')
      return h
    end
    local args = { ... }
    local nargs = select('#', ...)
    _deferred[#_deferred + 1] = { handle = h, fn = fn, args = args, nargs = nargs }
    return h
  end

  local function _taskDelay(sec, fn, ...)
    local h = _makeHandle()
    local t = type(fn)
    if t ~= 'function' and t ~= 'thread' then return h end
    if #_delayed >= 512 then
      warn('[task error] delayed task queue limit (512) exceeded')
      return h
    end
    local d = tonumber(sec) or 0
    if d < 0 then d = 0 end
    local args = { ... }
    local nargs = select('#', ...)
    _delayed[#_delayed + 1] = { handle = h, fn = fn, args = args, nargs = nargs, fireAt = _simElapsed + d }
    return h
  end

  local function _taskWait(sec)
    local d = tonumber(sec) or 0
    local dt = d > 0 and d or (1 / 60)
    _simElapsed = _simElapsed + dt
    _monoClock = _monoClock + dt
    return dt
  end

  local function _taskCancel(h)
    if type(h) == 'table' then
      h._cancelled = true
    end
  end

  task = {
    spawn = _taskSpawn,
    defer = _taskDefer,
    delay = _taskDelay,
    wait = _taskWait,
    cancel = _taskCancel,
    synchronize = function() end,
    desynchronize = function() end,
  }
  wait = function(sec)
    local dt = _taskWait(sec)
    return dt, _simElapsed
  end
  spawn = function(fn)
    return _taskDefer(fn)
  end
  delay = function(sec, fn)
    return _taskDelay(sec, fn)
  end
  time = function()
    return _simElapsed
  end
  elapsedTime = function()
    return _monoClock
  end
  tick = function()
    return _epochOffset + _monoClock
  end
  version = function()
    return '0.751.0.7510000'
  end

  local function _drainDeferred()
    local guard = 0
    while #_deferred > 0 and guard < 64 do
      guard = guard + 1
      local batch = _deferred
      _deferred = {}
      for i = 1, #batch do
        local item = batch[i]
        if item and not item.handle._cancelled then
          item.handle._done = true
          _invokeSafe(item.fn, item.args, item.nargs)
        end
      end
    end
  end

  local function _fireSignal(sig, ...)
    if type(sig) ~= 'table' or type(sig._listeners) ~= 'table' then return end
    local snap = {}
    for i = 1, #sig._listeners do snap[i] = sig._listeners[i] end
    for i = 1, #snap do
      local entry = snap[i]
      if type(entry) == 'function' then
        pcall(entry, ...)
      elseif type(entry) == 'table' and entry.connected ~= false and entry.Connected ~= false then
        local fn = entry.fn or entry._fn
        if type(fn) == 'function' then
          if entry.once then entry.connected = false; entry.Connected = false end
          pcall(fn, ...)
        end
      end
    end
  end

  __hwFlushDeferred = function()
    _drainDeferred()
  end

  __hwResetRuntime = function()
    if #_closeCallbacks > 0 then
      local cbs = _closeCallbacks
      _closeCallbacks = {}
      for i = 1, #cbs do
        pcall(cbs[i])
      end
    end
    _deferred = {}
    _delayed = {}
    for i = 1, #_activeTweens do
      local tw = _activeTweens[i]
      if tw then tw._state = 'Cancelled' end
    end
    _activeTweens = {}
    _renderStepBindings = {}
    if type(_G) == 'table' then
      for k in pairs(_G) do _G[k] = nil end
    end
    if type(shared) == 'table' then
      for k in pairs(shared) do shared[k] = nil end
    end
    if game and type(game.GetService) == 'function' then
      local rs = game:GetService('RunService')
      if rs then
        for _, sigName in ipairs({ 'PreRender', 'RenderStepped', 'PreAnimation', 'PreSimulation', 'Stepped', 'PostSimulation', 'Heartbeat' }) do
          local sig = rs[sigName]
          if type(sig) == 'table' and type(sig._listeners) == 'table' then
            sig._listeners = {}
          end
        end
      end
    end
  end

  __hwSetPlayState = function(running, isClient)
    _isRunning = running == true
    _isClient = isClient == true
  end

  local function _lerpProp(a, b, alpha)
    if type(a) == 'number' and type(b) == 'number' then
      return a + (b - a) * alpha
    end
    if type(a) == 'table' and type(a.Lerp) == 'function' then
      return a:Lerp(b, alpha)
    end
    return alpha >= 1 and b or a
  end

  local function _stepTweens(dt)
    if #_activeTweens == 0 then return end
    local kept = {}
    local completed = {}
    local ts = game and game:GetService('TweenService')
    for i = 1, #_activeTweens do
      local tw = _activeTweens[i]
      if tw and tw._state == 'Playing' then
        local rem = dt
        local dur = tw._duration > 0 and tw._duration or 1e-6
        local finished = false
        local guard = 0
        while guard < 16 do
          guard = guard + 1
          if tw._delayLeft > 0 then
            if rem < tw._delayLeft then
              tw._delayLeft = tw._delayLeft - rem
              rem = 0
              break
            else
              rem = rem - tw._delayLeft
              tw._delayLeft = 0
            end
          end
          local needed = dur - tw._elapsed
          if rem < needed then
            tw._elapsed = tw._elapsed + rem
            rem = 0
            break
          else
            rem = rem - needed
            tw._elapsed = dur
            if tw._reverses and not tw._reversing then
              tw._reversing = true
              tw._elapsed = 0
            elseif tw._repeatLeft ~= 0 then
              if tw._repeatLeft > 0 then tw._repeatLeft = tw._repeatLeft - 1 end
              tw._reversing = false
              tw._elapsed = 0
              tw._delayLeft = tw._delayTime
            else
              finished = true
              break
            end
          end
          if rem <= 0 then break end
        end
        local rawAlpha = math.min(1, tw._elapsed / dur)
        local effAlpha = finished and (tw._reverses and 0 or 1) or (tw._reversing and (1 - rawAlpha) or rawAlpha)
        local eased = (ts and type(ts.GetValue) == 'function')
          and ts:GetValue(effAlpha, tw._style, tw._dir)
          or effAlpha
        for prop, goal in pairs(tw._goals) do
          local startVal = tw._starts[prop]
          if startVal ~= nil then
            pcall(function() tw.Instance[prop] = _lerpProp(startVal, goal, eased) end)
          end
        end
        if finished then
          tw._state = 'Completed'
          tw.PlaybackState = Enum and Enum.PlaybackState and Enum.PlaybackState.Completed or 'Completed'
          completed[#completed + 1] = tw
        else
          kept[#kept + 1] = tw
        end
      end
    end
    _activeTweens = kept
    for i = 1, #completed do
      _fireSignal(completed[i].Completed, completed[i].PlaybackState)
    end
  end

  __hwStep = function(dt)
    local stepDt = tonumber(dt) or (1 / 60)
    if stepDt < 0 then stepDt = 0 end
    _simElapsed = _simElapsed + stepDt
    _monoClock = _monoClock + stepDt
    if workspace then workspace.DistributedGameTime = _simElapsed end
    _drainDeferred()
    _stepTweens(stepDt)
    local remaining = {}
    local due = {}
    for i = 1, #_delayed do
      local item = _delayed[i]
      if item and not item.handle._cancelled then
        if item.fireAt <= _simElapsed + 1e-9 then
          due[#due + 1] = item
        else
          remaining[#remaining + 1] = item
        end
      end
    end
    _delayed = remaining
    for i = 1, #due do
      local item = due[i]
      if not item.handle._cancelled then
        item.handle._done = true
        _invokeSafe(item.fn, item.args, item.nargs)
      end
    end
    _drainDeferred()
    if game and type(game.GetService) == 'function' then
      local rs = game:GetService('RunService')
      if rs then
        if #_renderStepBindings > 0 then
          local snap = {}
          for i = 1, #_renderStepBindings do snap[i] = _renderStepBindings[i] end
          table.sort(snap, function(a, b) return a.priority < b.priority end)
          for i = 1, #snap do
            if type(snap[i].fn) == 'function' then
              pcall(snap[i].fn, stepDt)
            end
          end
        end
        _fireSignal(rs.PreRender, stepDt)
        _fireSignal(rs.RenderStepped, stepDt)
        _fireSignal(rs.PreAnimation, stepDt)
        _fireSignal(rs.PreSimulation, stepDt)
        _fireSignal(rs.Stepped, _simElapsed, stepDt)
        _fireSignal(rs.PostSimulation, stepDt)
        _fireSignal(rs.Heartbeat, stepDt)
      end
    end
    _drainDeferred()
  end

  -- 4. Color3: ToHex, ToHSV, and 3-digit #RGB Color3.fromHex parity
  if Color3 then
    if type(Color3.fromHex) == 'function' then
      local origFromHex = Color3.fromHex
      Color3.fromHex = function(hex)
        local s = tostring(hex or '000000')
        if string.sub(s, 1, 1) == '#' then s = string.sub(s, 2) end
        if #s == 3 then
          local r, g, b = string.sub(s, 1, 1), string.sub(s, 2, 2), string.sub(s, 3, 3)
          s = r .. r .. g .. g .. b .. b
        end
        return origFromHex(s)
      end
    end
    local c3mt = getmetatable(Color3.new(0, 0, 0))
    if c3mt and type(c3mt.__index) == 'table' then
      c3mt.__index.ToHex = function(self)
        local r = math.max(0, math.min(255, math.floor((self.R or 0) * 255 + 0.5)))
        local g = math.max(0, math.min(255, math.floor((self.G or 0) * 255 + 0.5)))
        local b = math.max(0, math.min(255, math.floor((self.B or 0) * 255 + 0.5)))
        return string.format('%02x%02x%02x', r, g, b)
      end
      c3mt.__index.ToHSV = function(self)
        local r, g, b = self.R or 0, self.G or 0, self.B or 0
        local maxc = math.max(r, g, b)
        local minc = math.min(r, g, b)
        local d = maxc - minc
        local h = 0
        local s = maxc == 0 and 0 or (d / maxc)
        local v = maxc
        if d > 0 then
          if maxc == r then
            h = ((g - b) / d) % 6
          elseif maxc == g then
            h = (b - r) / d + 2
          else
            h = (r - g) / d + 4
          end
          h = h / 6
          if h < 0 then h = h + 1 end
        end
        return h, s, v
      end
    end
  end

  -- 4b. UDim: __add, __sub, __eq, __tostring & Ray: Unit, ClosestPoint, Distance
  if UDim then
    local umt = getmetatable(UDim.new(0, 0))
    if umt then
      umt.__add = function(a, b) return UDim.new(a.Scale + b.Scale, a.Offset + b.Offset) end
      umt.__sub = function(a, b) return UDim.new(a.Scale - b.Scale, a.Offset - b.Offset) end
      umt.__eq = function(a, b) return a.Scale == b.Scale and a.Offset == b.Offset end
      umt.__tostring = function(self) return string.format('%g, %g', self.Scale, self.Offset) end
    end
  end

  if Ray then
    local rmt = getmetatable(Ray.new(Vector3.zero, Vector3.xAxis))
    if rmt then
      local origRayIndex = rmt.__index
      rmt.__index = function(self, k)
        if k == 'Unit' then
          return Ray.new(self.Origin, self.Direction.Unit)
        elseif k == 'ClosestPoint' then
          return function(ray, point)
            local dir = ray.Direction
            local lenSq = dir:Dot(dir)
            if lenSq <= 0 then return ray.Origin end
            local t = math.max(0, (point - ray.Origin):Dot(dir) / lenSq)
            return ray.Origin + dir * t
          end
        elseif k == 'Distance' then
          return function(ray, point)
            return (point - ray:ClosestPoint(point)).Magnitude
          end
        end
        if type(origRayIndex) == 'function' then return origRayIndex(self, k) end
        if type(origRayIndex) == 'table' then return origRayIndex[k] end
        return nil
      end
    end
  end

  -- 4c. Region3:ExpandToGrid, Rect.__eq/__tostring, NumberRange.__eq/__tostring
  if Region3 then
    local regMt = getmetatable(Region3.new(Vector3.zero, Vector3.one))
    if regMt then
      local origRegIndex = regMt.__index
      regMt.__index = function(self, k)
        if k == 'ExpandToGrid' then
          return function(reg, resolution)
            local r = tonumber(resolution) or 4
            if r <= 0 then r = 4 end
            local pos = reg.CFrame.Position
            local hs = reg.Size * 0.5
            local minV = Vector3.new(
              math.floor((pos.X - hs.X) / r) * r,
              math.floor((pos.Y - hs.Y) / r) * r,
              math.floor((pos.Z - hs.Z) / r) * r
            )
            local maxV = Vector3.new(
              math.ceil((pos.X + hs.X) / r) * r,
              math.ceil((pos.Y + hs.Y) / r) * r,
              math.ceil((pos.Z + hs.Z) / r) * r
            )
            return Region3.new(minV, maxV)
          end
        end
        if type(origRegIndex) == 'function' then return origRegIndex(self, k) end
        if type(origRegIndex) == 'table' then return origRegIndex[k] end
        return nil
      end
    end
  end

  if Rect then
    local rectMt = getmetatable(Rect.new(0, 0, 1, 1))
    if rectMt then
      rectMt.__eq = function(a, b) return a.Min == b.Min and a.Max == b.Max end
      rectMt.__tostring = function(self)
        return string.format('%g, %g, %g, %g', self.Min.X, self.Min.Y, self.Max.X, self.Max.Y)
      end
    end
  end

  if NumberRange then
    local nrMt = getmetatable(NumberRange.new(0, 1))
    if nrMt then
      nrMt.__eq = function(a, b) return a.Min == b.Min and a.Max == b.Max end
      nrMt.__tostring = function(self) return string.format('%g %g ', self.Min, self.Max) end
    end
  end

  if NumberSequenceKeypoint and type(NumberSequenceKeypoint.new) == 'function' then
    local nskMt = {
      __type = 'NumberSequenceKeypoint',
      __eq = function(a, b)
        return a.Time == b.Time and a.Value == b.Value and a.Envelope == b.Envelope
      end,
      __tostring = function(self)
        return string.format('%g %g %g ', self.Time, self.Value, self.Envelope or 0)
      end,
    }
    local origNskNew = NumberSequenceKeypoint.new
    NumberSequenceKeypoint.new = function(t, v, env)
      return setmetatable(origNskNew(t, v, env), nskMt)
    end
  end

  if ColorSequenceKeypoint and type(ColorSequenceKeypoint.new) == 'function' then
    local cskMt = {
      __type = 'ColorSequenceKeypoint',
      __eq = function(a, b)
        return a.Time == b.Time and a.Value == b.Value
      end,
      __tostring = function(self)
        return string.format('%g %s 0 ', self.Time, tostring(self.Value))
      end,
    }
    local origCskNew = ColorSequenceKeypoint.new
    ColorSequenceKeypoint.new = function(t, v)
      return setmetatable(origCskNew(t, v), cskMt)
    end
  end

  if NumberSequence and type(NumberSequence.new) == 'function' then
    local nsMt = {
      __type = 'NumberSequence',
      __eq = function(a, b)
        local ak, bk = a.Keypoints, b.Keypoints
        if type(ak) ~= 'table' or type(bk) ~= 'table' or #ak ~= #bk then return false end
        for i = 1, #ak do
          local x, y = ak[i], bk[i]
          if x.Time ~= y.Time or x.Value ~= y.Value or x.Envelope ~= y.Envelope then return false end
        end
        return true
      end,
      __tostring = function(self)
        local parts = {}
        local kp = self.Keypoints or {}
        for i = 1, #kp do
          parts[i] = string.format('%g %g %g', kp[i].Time, kp[i].Value, kp[i].Envelope or 0)
        end
        return table.concat(parts, ' ')
      end,
    }
    local origNsNew = NumberSequence.new
    NumberSequence.new = function(...)
      return setmetatable(origNsNew(...), nsMt)
    end
  end

  if ColorSequence and type(ColorSequence.new) == 'function' then
    local csMt = {
      __type = 'ColorSequence',
      __eq = function(a, b)
        local ak, bk = a.Keypoints, b.Keypoints
        if type(ak) ~= 'table' or type(bk) ~= 'table' or #ak ~= #bk then return false end
        for i = 1, #ak do
          local x, y = ak[i], bk[i]
          if x.Time ~= y.Time or x.Value ~= y.Value then return false end
        end
        return true
      end,
      __tostring = function(self)
        local parts = {}
        local kp = self.Keypoints or {}
        for i = 1, #kp do
          parts[i] = string.format('%g %s 0', kp[i].Time, tostring(kp[i].Value))
        end
        return table.concat(parts, ' ')
      end,
    }
    local origCsNew = ColorSequence.new
    ColorSequence.new = function(...)
      return setmetatable(origCsNew(...), csMt)
    end
  end

  -- 4d. Studio ModuleScript registry & require()
  if require == nil then
    local _moduleCache = {}
    local _moduleLoaders = {}
    local _moduleLoading = {}
    __hwRegisterModule = function(target, fn)
      if type(fn) == 'function' then
        _moduleLoaders[target] = fn
        _moduleCache[target] = nil
        _moduleLoading[target] = nil
      end
    end
    require = function(target)
      if target == nil then
        error('Attempted to call require with invalid argument(s).', 2)
      end
      local cacheKey = target
      if _moduleCache[cacheKey] ~= nil then
        return _moduleCache[cacheKey].value
      end
      local loader = _moduleLoaders[target]
      if loader == nil and type(target) == 'table' and type(target.Name) == 'string' then
        loader = _moduleLoaders[target.Name]
        if loader ~= nil and _moduleCache[target.Name] ~= nil then
          return _moduleCache[target.Name].value
        end
        cacheKey = target.Name
      end
      if type(loader) == 'function' then
        if _moduleLoading[cacheKey] then
          error('Requested module was required recursively', 2)
        end
        _moduleLoading[cacheKey] = true
        local ok, val = pcall(loader)
        _moduleLoading[cacheKey] = nil
        if not ok then
          error(val, 2)
        end
        _moduleCache[cacheKey] = { value = val }
        _moduleCache[target] = { value = val }
        return val
      end
      error('ModuleScript has no registered loader: ' .. tostring(type(target) == 'table' and target.Name or target), 2)
    end
  end

  -- 5. UDim2: Lerp, __add, __sub, __eq, __tostring
  if UDim2 then
    local u2mt = getmetatable(UDim2.new(0, 0, 0, 0))
    if u2mt then
      local u2Methods = {
        Lerp = function(self, goal, alpha)
          local a = tonumber(alpha) or 0
          return UDim2.new(
            self.X.Scale + (goal.X.Scale - self.X.Scale) * a,
            self.X.Offset + (goal.X.Offset - self.X.Offset) * a,
            self.Y.Scale + (goal.Y.Scale - self.Y.Scale) * a,
            self.Y.Offset + (goal.Y.Offset - self.Y.Offset) * a
          )
        end,
      }
      u2mt.__index = u2Methods
      u2mt.__add = function(a, b)
        return UDim2.new(a.X.Scale + b.X.Scale, a.X.Offset + b.X.Offset, a.Y.Scale + b.Y.Scale, a.Y.Offset + b.Y.Offset)
      end
      u2mt.__sub = function(a, b)
        return UDim2.new(a.X.Scale - b.X.Scale, a.X.Offset - b.X.Offset, a.Y.Scale - b.Y.Scale, a.Y.Offset - b.Y.Offset)
      end
      u2mt.__eq = function(a, b)
        return a.X.Scale == b.X.Scale and a.X.Offset == b.X.Offset and a.Y.Scale == b.Y.Scale and a.Y.Offset == b.Y.Offset
      end
      u2mt.__tostring = function(self)
        return string.format('{%g, %g}, {%g, %g}', self.X.Scale, self.X.Offset, self.Y.Scale, self.Y.Offset)
      end
    end
  end

  -- 6. CFrame: ToEulerAnglesXYZ, ToEulerAnglesYXZ, ToOrientation, ToObjectSpace,
  --    PointToObjectSpace, VectorToWorldSpace, VectorToObjectSpace, GetComponents, Rotation
  if CFrame then
    local cfmt = getmetatable(CFrame.new())
    if cfmt and type(cfmt.__index) == 'function' then
      local origCfIndex = cfmt.__index
      cfmt.__index = function(self, k)
        if k == 'ToEulerAnglesXYZ' or k == 'ToEulerAnglesYXZ' or k == 'ToOrientation' then
          return function(cf)
            return cf._rx or 0, cf._ry or 0, cf._rz or 0
          end
        elseif k == 'ToAxisAngle' then
          return function(cf)
            local rx, ry, rz = cf._rx or 0, cf._ry or 0, cf._rz or 0
            local ang = math.sqrt(rx * rx + ry * ry + rz * rz)
            if ang <= 1e-8 then
              return Vector3.new(0, 1, 0), 0
            end
            return Vector3.new(rx / ang, ry / ang, rz / ang), ang
          end
        elseif k == 'Inverse' or k == 'inverse' then
          return function(cf)
            local invPos = cf:VectorToObjectSpace(-cf.Position)
            local rx, ry, rz = cf:ToEulerAnglesXYZ()
            return CFrame.new(invPos.X, invPos.Y, invPos.Z) * CFrame.Angles(-rx, -ry, -rz)
          end
        elseif k == 'ToObjectSpace' then
          return function(cf, other)
            return cf:Inverse() * other
          end
        elseif k == 'ToWorldSpace' or k == 'toWorldSpace' then
          return function(cf, other)
            return cf * other
          end
        elseif k == 'PointToObjectSpace' then
          return function(cf, v)
            return cf:VectorToObjectSpace(v - cf.Position)
          end
        elseif k == 'PointToWorldSpace' or k == 'pointToWorldSpace' then
          return function(cf, v)
            return cf.Position + cf:VectorToWorldSpace(v)
          end
        elseif k == 'VectorToWorldSpace' then
          return function(cf, v)
            local ry = cf._ry or 0
            local c, s = math.cos(ry), math.sin(ry)
            return Vector3.new(v.X * c + v.Z * s, v.Y, -v.X * s + v.Z * c)
          end
        elseif k == 'VectorToObjectSpace' then
          return function(cf, v)
            local ry = -(cf._ry or 0)
            local c, s = math.cos(ry), math.sin(ry)
            return Vector3.new(v.X * c + v.Z * s, v.Y, -v.X * s + v.Z * c)
          end
        elseif k == 'GetComponents' then
          return function(cf)
            local ry = cf._ry or 0
            local c, s = math.cos(ry), math.sin(ry)
            return cf.X or 0, cf.Y or 0, cf.Z or 0, c, 0, s, 0, 1, 0, -s, 0, c
          end
        elseif k == 'Rotation' then
          return CFrame.Angles(self._rx or 0, self._ry or 0, self._rz or 0)
        elseif k == 'XVector' then
          return origCfIndex(self, 'RightVector')
        elseif k == 'YVector' then
          return origCfIndex(self, 'UpVector')
        elseif k == 'ZVector' then
          local lv = origCfIndex(self, 'LookVector')
          if typeof(lv) == 'Vector3' then
            return Vector3.new(-lv.X, -lv.Y, -lv.Z)
          end
          return lv
        end
        return origCfIndex(self, k)
      end
    end
    if cfmt and type(cfmt.__mul) == 'function' then
      local origCfMul = cfmt.__mul
      cfmt.__mul = function(a, b)
        if typeof(a) == 'CFrame' and typeof(b) == 'Vector3' then
          return a.Position + a:VectorToWorldSpace(b)
        elseif typeof(a) == 'CFrame' and typeof(b) == 'CFrame' then
          local pos = a.Position + a:VectorToWorldSpace(b.Position)
          local arx, ary, arz = a:ToEulerAnglesXYZ()
          local brx, bry, brz = b:ToEulerAnglesXYZ()
          return origCfMul(CFrame.new(pos.X, pos.Y, pos.Z), CFrame.Angles(arx + brx, ary + bry, arz + brz))
        end
        return origCfMul(a, b)
      end
    end
    if type(CFrame.new) == 'function' and type(CFrame.lookAt) == 'function' then
      local origCfNew = CFrame.new
      CFrame.new = function(a, b, ...)
        if typeof(a) == 'Vector3' and typeof(b) == 'Vector3' then
          return CFrame.lookAt(a, b)
        end
        return origCfNew(a, b, ...)
      end
    end
    if CFrame.fromEulerAngles == nil then
      CFrame.fromEulerAngles = function(rx, ry, rz, order)
        if order ~= nil and tostring(order):find('YXZ') and type(CFrame.fromEulerAnglesYXZ) == 'function' then
          return CFrame.fromEulerAnglesYXZ(rx, ry, rz)
        end
        return CFrame.Angles(rx, ry, rz)
      end
    end
    if CFrame.lookAlong == nil then
      CFrame.lookAlong = function(at, direction, up)
        local dir = direction
        if dir and dir.Magnitude and dir.Magnitude > 0 then
          return CFrame.lookAt(at, at + dir, up)
        end
        return CFrame.new(at)
      end
    end
    if CFrame.fromAxisAngle == nil then
      CFrame.fromAxisAngle = function(axis, angle)
        local a = tonumber(angle) or 0
        local u = (axis and axis.Magnitude and axis.Magnitude > 0) and axis.Unit or Vector3.new(0, 1, 0)
        return CFrame.Angles(u.X * a, u.Y * a, u.Z * a)
      end
    end
    if CFrame.fromMatrix == nil then
      CFrame.fromMatrix = function(pos, vx, vy, vz)
        local p = pos or Vector3.zero
        local right = vx or Vector3.xAxis
        local up = vy or Vector3.yAxis
        local back = vz or right:Cross(up)
        local ry = math.atan2(-back.X, -back.Z)
        local rx = math.asin(math.max(-1, math.min(1, back.Y)))
        return CFrame.new(p.X, p.Y, p.Z) * CFrame.Angles(rx, ry, 0)
      end
    end
  end

  -- 7. Vector3 0.751 methods & constructors
  if Vector3 then
    local v3mt = getmetatable(Vector3.new(0, 0, 0))
    if v3mt and type(v3mt.__index) == 'function' then
      local origV3Index = v3mt.__index
      v3mt.__index = function(self, k)
        if k == 'Min' then
          return function(a, b)
            return Vector3.new(math.min(a.X, b.X), math.min(a.Y, b.Y), math.min(a.Z, b.Z))
          end
        elseif k == 'Max' then
          return function(a, b)
            return Vector3.new(math.max(a.X, b.X), math.max(a.Y, b.Y), math.max(a.Z, b.Z))
          end
        elseif k == 'Abs' then
          return function(a)
            return Vector3.new(math.abs(a.X), math.abs(a.Y), math.abs(a.Z))
          end
        elseif k == 'Ceil' then
          return function(a)
            return Vector3.new(math.ceil(a.X), math.ceil(a.Y), math.ceil(a.Z))
          end
        elseif k == 'Floor' then
          return function(a)
            return Vector3.new(math.floor(a.X), math.floor(a.Y), math.floor(a.Z))
          end
        elseif k == 'Sign' then
          return function(a)
            local function sgn(n) return n > 0 and 1 or (n < 0 and -1 or 0) end
            return Vector3.new(sgn(a.X), sgn(a.Y), sgn(a.Z))
          end
        elseif k == 'Angle' then
          return function(a, b, axis)
            local ma, mb = a.Magnitude, b.Magnitude
            if ma == 0 or mb == 0 then return 0 end
            local cosA = math.max(-1, math.min(1, a:Dot(b) / (ma * mb)))
            local ang = math.acos(cosA)
            if axis ~= nil then
              if a:Cross(b):Dot(axis) < 0 then ang = -ang end
            end
            return ang
          end
        end
        return origV3Index(self, k)
      end
    end
    if Vector3.FromNormalId == nil then
      local normalMap = {
        Right = Vector3.new(1, 0, 0),
        Left = Vector3.new(-1, 0, 0),
        Top = Vector3.new(0, 1, 0),
        Bottom = Vector3.new(0, -1, 0),
        Back = Vector3.new(0, 0, 1),
        Front = Vector3.new(0, 0, -1),
      }
      Vector3.FromNormalId = function(normalId)
        local key = type(normalId) == 'table' and normalId.Name or tostring(normalId)
        return normalMap[key] or Vector3.new(0, 1, 0)
      end
    end
    if Vector3.FromAxis == nil then
      local axisMap = {
        X = Vector3.new(1, 0, 0),
        Y = Vector3.new(0, 1, 0),
        Z = Vector3.new(0, 0, 1),
      }
      Vector3.FromAxis = function(axis)
        local key = type(axis) == 'table' and axis.Name or tostring(axis)
        return axisMap[key] or Vector3.new(1, 0, 0)
      end
    end
  end

  -- 8. Enum:GetEnums() + EnumType:FromName() / FromValue()
  if Enum then
    local enumRootMt = getmetatable(Enum)
    local sampleEnumType = Enum.Material
    local enumTypeMt = sampleEnumType and getmetatable(sampleEnumType)
    if enumRootMt and type(enumRootMt.__index) == 'function' then
      local origEnumIndex = enumRootMt.__index
      local knownEnumNames = {
        'Axis', 'CameraType', 'CollisionFidelity', 'EasingDirection', 'EasingStyle',
        'FillDirection', 'FinishRecordingOperation', 'Font', 'HumanoidStateType',
        'KeyCode', 'Material', 'MeshType', 'NormalId', 'PartType', 'PlaybackState',
        'RaycastFilterType', 'RenderFidelity', 'ScaleType', 'SortOrder', 'SurfaceType',
        'Technology', 'TextXAlignment', 'TextYAlignment', 'UserInputType', 'ZIndexBehavior',
      }
      enumRootMt.__index = function(self, k)
        if k == 'GetEnums' then
          return function()
            local list = {}
            for i = 1, #knownEnumNames do
              list[i] = origEnumIndex(self, knownEnumNames[i])
            end
            return list
          end
        end
        return origEnumIndex(self, k)
      end
    end
    if enumTypeMt and type(enumTypeMt.__index) == 'function' then
      local origTypeIndex = enumTypeMt.__index
      enumTypeMt.__index = function(self, k)
        if k == 'FromName' then
          return function(enumType, name)
            if type(name) ~= 'string' then return nil end
            local items = enumType:GetEnumItems()
            for i = 1, #items do
              if items[i].Name == name then return items[i] end
            end
            return nil
          end
        elseif k == 'FromValue' then
          return function(enumType, val)
            local target = tonumber(val)
            if target == nil then return nil end
            local items = enumType:GetEnumItems()
            for i = 1, #items do
              if items[i].Value == target then return items[i] end
            end
            return nil
          end
        end
        return origTypeIndex(self, k)
      end
    end
  end

  -- 9. Services parity: HttpService:UrlEncode, TweenService:GetValue, Debris:AddItem
  if game and type(game.GetService) == 'function' then
    local hs = game:GetService('HttpService')
    if hs and hs.UrlEncode == nil then
      hs.UrlEncode = function(_, input)
        local s = tostring(input or '')
        return (string.gsub(s, '([^A-Za-z0-9%-_%.~])', function(c)
          return string.format('%%%02X', string.byte(c))
        end))
      end
    end
    if hs and type(hs.JSONDecode) == 'function' then
      local origJsonDecode = hs.JSONDecode
      local function _jsonSkipWs(s, i)
        while i <= #s do
          local b = string.byte(s, i)
          if b == 32 or b == 9 or b == 10 or b == 13 then
            i = i + 1
          else
            break
          end
        end
        return i
      end
      local _jsonParseVal
      local function _jsonParseStr(s, i)
        if string.byte(s, i) ~= 34 then return nil end
        i = i + 1
        while i <= #s do
          local b = string.byte(s, i)
          if b == 34 then return i + 1 end
          if b < 32 then return nil end
          if b == 92 then
            i = i + 1
            local e = string.byte(s, i)
            if e == nil then return nil end
            if e == 117 then
              if i + 4 > #s then return nil end
              if not string.match(string.sub(s, i + 1, i + 4), '^[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F]$') then
                return nil
              end
              i = i + 4
            elseif e ~= 34 and e ~= 92 and e ~= 47 and e ~= 98 and e ~= 102 and e ~= 110 and e ~= 114 and e ~= 116 then
              return nil
            end
          end
          i = i + 1
        end
        return nil
      end
      _jsonParseVal = function(s, i, depth)
        if depth > 128 then return nil end
        i = _jsonSkipWs(s, i)
        local b = string.byte(s, i)
        if b == nil then return nil end
        if b == 34 then return _jsonParseStr(s, i) end
        if b == 123 then
          i = _jsonSkipWs(s, i + 1)
          if string.byte(s, i) == 125 then return i + 1 end
          while true do
            i = _jsonSkipWs(s, i)
            i = _jsonParseStr(s, i)
            if i == nil then return nil end
            i = _jsonSkipWs(s, i)
            if string.byte(s, i) ~= 58 then return nil end
            i = _jsonParseVal(s, i + 1, depth + 1)
            if i == nil then return nil end
            i = _jsonSkipWs(s, i)
            local sep = string.byte(s, i)
            if sep == 125 then return i + 1 end
            if sep ~= 44 then return nil end
            i = i + 1
          end
        end
        if b == 91 then
          i = _jsonSkipWs(s, i + 1)
          if string.byte(s, i) == 93 then return i + 1 end
          while true do
            i = _jsonParseVal(s, i, depth + 1)
            if i == nil then return nil end
            i = _jsonSkipWs(s, i)
            local sep = string.byte(s, i)
            if sep == 93 then return i + 1 end
            if sep ~= 44 then return nil end
            i = i + 1
          end
        end
        if string.sub(s, i, i + 3) == 'true' then return i + 4 end
        if string.sub(s, i, i + 4) == 'false' then return i + 5 end
        if string.sub(s, i, i + 3) == 'null' then return i + 4 end
        local _, ne = string.find(s, '^%-?%d+%.?%d*[eE]?[%+%-]?%d*', i)
        if ne then
          local numStr = string.sub(s, i, ne)
          if string.match(numStr, '^%-?0%d') or string.sub(numStr, -1) == '.' or string.match(numStr, '[eE][%+%-]?$') then
            return nil
          end
          return ne + 1
        end
        return nil
      end
      hs.JSONDecode = function(self, input)
        if type(input) ~= 'string' then
          error("Can't parse JSON", 2)
        end
        local nextIdx = _jsonParseVal(input, 1, 0)
        if nextIdx == nil then
          error("Can't parse JSON", 2)
        end
        nextIdx = _jsonSkipWs(input, nextIdx)
        if nextIdx <= #input then
          error("Can't parse JSON", 2)
        end
        return origJsonDecode(self, input)
      end
    end

    local ts = game:GetService('TweenService')
    if ts and ts.GetValue == nil then
      local function easeIn(t, style)
        if style == 'Quad' then return t * t
        elseif style == 'Cubic' then return t * t * t
        elseif style == 'Quart' then return t * t * t * t
        elseif style == 'Quint' then return t * t * t * t * t
        elseif style == 'Sine' then return 1 - math.cos((t * math.pi) / 2)
        elseif style == 'Exponential' then return t == 0 and 0 or (2 ^ (10 * t - 10))
        elseif style == 'Circular' then return 1 - math.sqrt(math.max(0, 1 - t * t))
        elseif style == 'Back' then
          local c1 = 1.70158
          return (c1 + 1) * t * t * t - c1 * t * t
        end
        return t
      end
      ts.GetValue = function(_, alpha, easingStyle, easingDirection)
        local t = math.max(0, math.min(1, tonumber(alpha) or 0))
        local style = type(easingStyle) == 'table' and easingStyle.Name or tostring(easingStyle or 'Linear')
        local dir = type(easingDirection) == 'table' and easingDirection.Name or tostring(easingDirection or 'Out')
        if style == 'Linear' then return t end
        if dir == 'In' then
          return easeIn(t, style)
        elseif dir == 'InOut' then
          if t < 0.5 then return easeIn(t * 2, style) * 0.5 end
          return 1 - easeIn((1 - t) * 2, style) * 0.5
        else
          return 1 - easeIn(1 - t, style)
        end
      end
    end

    local debris = game:GetService('Debris')
    if debris then
      debris.AddItem = function(_, item, lifetime)
        if item == nil then return end
        local sec = tonumber(lifetime)
        if sec == nil then sec = 10 end
        if sec <= 0 then
          pcall(function() item:Destroy() end)
          return
        end
        task.delay(sec, function()
          if item and item.Parent ~= nil then
            pcall(function() item:Destroy() end)
          end
        end)
      end
    end

    local cs = game:GetService('CollectionService')
    if cs then
      local origAdd = cs.AddTag
      local origRem = cs.RemoveTag
      local origHas = cs.HasTag
      local tagsByInst = setmetatable({}, { __mode = 'k' })
      local addedSigs = {}
      local removedSigs = {}
      local function makeTagSignal(map, tag)
        local key = tostring(tag or '')
        if not map[key] then
          local listeners = {}
          map[key] = {
            _listeners = listeners,
            Connect = function(_, fn)
              local conn = { Connected = true, _fn = fn }
              conn.Disconnect = function(self) self.Connected = false end
              listeners[#listeners + 1] = conn
              return conn
            end,
            Once = function(self, fn)
              local conn
              conn = self:Connect(function(...)
                conn:Disconnect()
                fn(...)
              end)
              return conn
            end,
          }
        end
        return map[key]
      end
      cs.AddTag = function(self, inst, tag)
        if type(inst) ~= 'table' or type(tag) ~= 'string' then return end
        local set = tagsByInst[inst]
        if not set then set = {}; tagsByInst[inst] = set end
        local wasNew = not set[tag]
        set[tag] = true
        if origAdd then origAdd(self, inst, tag) end
        if wasNew and addedSigs[tag] then _fireSignal(addedSigs[tag], inst) end
      end
      cs.RemoveTag = function(self, inst, tag)
        if type(inst) ~= 'table' or type(tag) ~= 'string' then return end
        local set = tagsByInst[inst]
        local had = set and set[tag]
        if set then set[tag] = nil end
        if origRem then origRem(self, inst, tag) end
        if had and removedSigs[tag] then _fireSignal(removedSigs[tag], inst) end
      end
      cs.HasTag = function(self, inst, tag)
        if type(inst) ~= 'table' or type(tag) ~= 'string' then return false end
        local set = tagsByInst[inst]
        if set and set[tag] then return true end
        return origHas and origHas(self, inst, tag) or false
      end
      cs.GetTags = function(_, inst)
        local res = {}
        local set = tagsByInst[inst]
        if set then
          for tag, v in pairs(set) do
            if v then res[#res + 1] = tag end
          end
        end
        return res
      end
      cs.GetInstanceAddedSignal = function(_, tag)
        return makeTagSignal(addedSigs, tag)
      end
      cs.GetInstanceRemovedSignal = function(_, tag)
        return makeTagSignal(removedSigs, tag)
      end
    end
  end

  -- 10. Random datatype (Roblox 0.751 PRNG)
  if Random == nil then
    local randMt = { __type = 'Random' }
    local function nextU32(self)
      local s = self._state
      s = bit32.bxor(s, bit32.lshift(s, 13))
      s = bit32.bxor(s, bit32.rshift(s, 17))
      s = bit32.bxor(s, bit32.lshift(s, 5))
      if s == 0 then s = 2463534242 end
      self._state = s
      return s
    end
    local randMethods = {
      NextNumber = function(self, min, max)
        local u = nextU32(self) / 4294967296
        if min == nil then return u end
        local lo = tonumber(min) or 0
        local hi = tonumber(max) or 1
        return lo + (hi - lo) * u
      end,
      NextInteger = function(self, min, max)
        local lo = math.floor(tonumber(min) or 0)
        local hi = math.floor(tonumber(max) or lo)
        if hi < lo then lo, hi = hi, lo end
        return lo + (nextU32(self) % (hi - lo + 1))
      end,
      NextUnitVector = function(self)
        local z = self:NextNumber(-1, 1)
        local a = self:NextNumber(0, math.pi * 2)
        local r = math.sqrt(math.max(0, 1 - z * z))
        return Vector3.new(r * math.cos(a), r * math.sin(a), z)
      end,
      Shuffle = function(self, tbl)
        if type(tbl) ~= 'table' then return end
        for i = #tbl, 2, -1 do
          local j = self:NextInteger(1, i)
          tbl[i], tbl[j] = tbl[j], tbl[i]
        end
      end,
      Clone = function(self)
        return setmetatable({ _state = self._state }, randMt)
      end,
    }
    randMt.__index = randMethods
    Random = {
      new = function(seed)
        local s = math.floor(tonumber(seed) or (_epochOffset + _monoClock) * 1000) % 4294967295
        if s <= 0 then s = 2463534242 end
        return setmetatable({ _state = s }, randMt)
      end,
    }
  end

  -- 11. Font & PhysicalProperties datatypes
  if Font == nil then
    local fontMt = {
      __type = 'Font',
      __eq = function(a, b)
        return a.Family == b.Family and a.Weight == b.Weight and a.Style == b.Style
      end,
      __tostring = function(self)
        return string.format('Font { Family = %s, Weight = %s, Style = %s }', tostring(self.Family), tostring(self.Weight), tostring(self.Style))
      end,
    }
    local function makeFont(family, weight, style)
      local w = weight or (Enum and Enum.FontWeight and Enum.FontWeight.Regular) or 'Regular'
      local s = style or (Enum and Enum.FontStyle and Enum.FontStyle.Normal) or 'Normal'
      return setmetatable({
        Family = tostring(family or 'rbxasset://fonts/families/SourceSansPro.json'),
        Weight = w,
        Style = s,
        Bold = (type(w) == 'table' and w.Name == 'Bold') or tostring(w) == 'Bold',
      }, fontMt)
    end
    Font = {
      new = makeFont,
      fromEnum = function(enumFont)
        local name = type(enumFont) == 'table' and enumFont.Name or tostring(enumFont or 'SourceSansPro')
        return makeFont('rbxasset://fonts/families/' .. name .. '.json')
      end,
      fromName = function(name, weight, style)
        return makeFont('rbxasset://fonts/families/' .. tostring(name or 'SourceSansPro') .. '.json', weight, style)
      end,
      fromId = function(id, weight, style)
        return makeFont('rbxassetid://' .. tostring(id or 0), weight, style)
      end,
    }
  end

  if PhysicalProperties == nil then
    local physMt = {
      __type = 'PhysicalProperties',
      __tostring = function(self)
        return string.format('%g, %g, %g, %g, %g', self.Density, self.Friction, self.Elasticity, self.FrictionWeight, self.ElasticityWeight)
      end,
    }
    PhysicalProperties = {
      new = function(a, b, c, d, e)
        if type(a) == 'table' or type(a) == 'string' then
          return setmetatable({ Density = 0.7, Friction = 0.3, Elasticity = 0.5, FrictionWeight = 1, ElasticityWeight = 1 }, physMt)
        end
        return setmetatable({
          Density = tonumber(a) or 0.7,
          Friction = tonumber(b) or 0.3,
          Elasticity = tonumber(c) or 0.5,
          FrictionWeight = tonumber(d) or 1,
          ElasticityWeight = tonumber(e) or 1,
        }, physMt)
      end,
    }
  end

  -- 12. Vector2 0.751 methods
  if Vector2 then
    local v2mt = getmetatable(Vector2.new(0, 0))
    if v2mt and type(v2mt.__index) == 'function' then
      local origV2Index = v2mt.__index
      v2mt.__index = function(self, k)
        if k == 'Abs' then
          return function(a) return Vector2.new(math.abs(a.X), math.abs(a.Y)) end
        elseif k == 'Floor' then
          return function(a) return Vector2.new(math.floor(a.X), math.floor(a.Y)) end
        elseif k == 'Ceil' then
          return function(a) return Vector2.new(math.ceil(a.X), math.ceil(a.Y)) end
        elseif k == 'Sign' then
          return function(a) return Vector2.new(math.sign(a.X), math.sign(a.Y)) end
        elseif k == 'Min' then
          return function(a, b) return Vector2.new(math.min(a.X, b.X), math.min(a.Y, b.Y)) end
        elseif k == 'Max' then
          return function(a, b) return Vector2.new(math.max(a.X, b.X), math.max(a.Y, b.Y)) end
        elseif k == 'FuzzyEq' then
          return function(a, b, eps)
            local e = tonumber(eps) or 1e-5
            return math.abs(a.X - b.X) <= e and math.abs(a.Y - b.Y) <= e
          end
        elseif k == 'Angle' then
          return function(a, b)
            local ma, mb = a.Magnitude, b.Magnitude
            if ma == 0 or mb == 0 then return 0 end
            local ang = math.acos(math.max(-1, math.min(1, a:Dot(b) / (ma * mb))))
            if a:Cross(b) < 0 then ang = -ang end
            return ang
          end
        end
        return origV2Index(self, k)
      end
    end
  end

  -- 13. Instance 0.751 methods (FindFirstAncestor*, IsAncestorOf, CollectionService tag methods, GetPropertyChangedSignal)
  if workspace then
    local _wrapInstProps = nil
    local _propSignals = setmetatable({}, { __mode = 'k' })
    local function _getPropSig(inst, propName)
      local byProp = _propSignals[inst]
      if not byProp then
        byProp = {}
        _propSignals[inst] = byProp
      end
      local key = tostring(propName or '')
      local sig = byProp[key]
      if not sig then
        local listeners = {}
        sig = {
          _listeners = listeners,
          Connect = function(_, fn)
            local conn = { Connected = true, _fn = fn }
            conn.Disconnect = function(self) self.Connected = false end
            listeners[#listeners + 1] = conn
            return conn
          end,
          Once = function(self, fn)
            local conn
            conn = self:Connect(function(...)
              conn:Disconnect()
              fn(...)
            end)
            return conn
          end,
          Wait = function() return nil end,
        }
        byProp[key] = sig
      end
      return sig
    end
    local function _firePropChanged(inst, propName)
      local byProp = _propSignals[inst]
      if not byProp then return end
      local sig = byProp[tostring(propName or '')]
      if sig then _fireSignal(sig) end
    end
    local _attrSignals = setmetatable({}, { __mode = 'k' })
    local function _getAttrSig(inst, attrName)
      local byAttr = _attrSignals[inst]
      if not byAttr then
        byAttr = {}
        _attrSignals[inst] = byAttr
      end
      local key = tostring(attrName or '')
      local sig = byAttr[key]
      if not sig then
        local listeners = {}
        sig = {
          _listeners = listeners,
          Connect = function(_, fn)
            local conn = { Connected = true, _fn = fn }
            conn.Disconnect = function(self) self.Connected = false end
            listeners[#listeners + 1] = conn
            return conn
          end,
          Once = function(self, fn)
            local conn
            conn = self:Connect(function(...)
              conn:Disconnect()
              fn(...)
            end)
            return conn
          end,
          Wait = function() return nil end,
        }
        byAttr[key] = sig
      end
      return sig
    end
    local _anyAttrSignals = setmetatable({}, { __mode = 'k' })
    local function _getAnyAttrSig(inst)
      local sig = _anyAttrSignals[inst]
      if not sig then
        local listeners = {}
        sig = {
          _listeners = listeners,
          Connect = function(_, fn)
            local conn = { Connected = true, _fn = fn }
            conn.Disconnect = function(self) self.Connected = false end
            listeners[#listeners + 1] = conn
            return conn
          end,
          Once = function(self, fn)
            local conn
            conn = self:Connect(function(...)
              conn:Disconnect()
              fn(...)
            end)
            return conn
          end,
          Wait = function() return nil end,
        }
        _anyAttrSignals[inst] = sig
      end
      return sig
    end
    local function _fireAttrChanged(inst, attrName)
      local key = tostring(attrName or '')
      local anySig = _anyAttrSignals[inst]
      if anySig then _fireSignal(anySig, key) end
      local byAttr = _attrSignals[inst]
      if not byAttr then return end
      local sig = byAttr[key]
      if sig then _fireSignal(sig) end
    end
    local instMt = getmetatable(workspace)
    if instMt and type(instMt.__index) == 'function' then
      local origInstIndex = instMt.__index
      local _isaExtra = {
        TextButton = { GuiButton = true, GuiObject = true, GuiBase2d = true, GuiBase = true },
        ImageButton = { GuiButton = true, GuiObject = true, GuiBase2d = true, GuiBase = true },
        UnionOperation = { PartOperation = true, TriangleMeshPart = true, BasePart = true, PVInstance = true },
        NegateOperation = { PartOperation = true, TriangleMeshPart = true, BasePart = true, PVInstance = true },
        IntersectOperation = { PartOperation = true, TriangleMeshPart = true, BasePart = true, PVInstance = true },
        TrussPart = { BasePart = true, FormFactorPart = true, PVInstance = true },
      }
      instMt.__index = function(self, k)
        if k == 'IsA' then
          local origIsA = origInstIndex(self, 'IsA')
          return function(inst, clsName)
            if type(inst) == 'table' then
              local extra = _isaExtra[inst.ClassName]
              if extra and extra[clsName] then return true end
            end
            return type(origIsA) == 'function' and origIsA(inst, clsName) or false
          end
        elseif k == 'FindFirstChildWhichIsA' then
          local origFfcw = origInstIndex(self, 'FindFirstChildWhichIsA')
          return function(inst, clsName, recursive)
            if type(inst) == 'table' then
              local kids = recursive and inst:GetDescendants() or inst:GetChildren()
              for i = 1, #kids do
                local child = kids[i]
                if type(child) == 'table' and child:IsA(clsName) then
                  return child
                end
              end
              return nil
            end
            return type(origFfcw) == 'function' and origFfcw(inst, clsName, recursive) or nil
          end
        elseif k == 'FindFirstDescendant' then
          return function(inst, name)
            if type(inst) ~= 'table' or type(inst.GetDescendants) ~= 'function' then return nil end
            local target = tostring(name or '')
            local desc = inst:GetDescendants()
            for i = 1, #desc do
              if type(desc[i]) == 'table' and desc[i].Name == target then
                return desc[i]
              end
            end
            return nil
          end
        elseif k == 'GetPropertyChangedSignal' then
          return function(inst, propName)
            return _getPropSig(inst, propName)
          end
        elseif k == 'AttributeChanged' then
          return _getAnyAttrSig(self)
        elseif k == 'GetAttributeChangedSignal' then
          return function(inst, attrName)
            return _getAttrSig(inst, attrName)
          end
        elseif k == 'SetAttribute' then
          local origSetAttr = origInstIndex(self, 'SetAttribute')
          return function(inst, attrName, value)
            if type(origSetAttr) == 'function' then
              origSetAttr(inst, attrName, value)
            end
            _fireAttrChanged(inst, attrName)
          end
        elseif k == 'GetPrimaryPartCFrame' then
          return function(inst)
            if type(inst) == 'table' and inst.PrimaryPart ~= nil then
              return inst.PrimaryPart.CFrame
            end
            return CFrame.new()
          end
        elseif k == 'GetPivot' then
          local origGetPivot = origInstIndex(self, 'GetPivot')
          return function(inst)
            if type(inst) == 'table' then
              if inst:IsA('BasePart') then
                local po = rawget(inst, 'PivotOffset')
                local cf = inst.CFrame or CFrame.new()
                if po ~= nil and typeof(po) == 'CFrame' then
                  return cf * po
                end
                return cf
              elseif inst:IsA('Model') then
                if inst.PrimaryPart ~= nil then
                  return inst.PrimaryPart:GetPivot()
                end
                return inst:GetBoundingBox()
              end
            end
            return type(origGetPivot) == 'function' and origGetPivot(inst) or CFrame.new()
          end
        elseif k == 'SetPrimaryPartCFrame' then
          return function(inst, targetCf)
            if type(inst) ~= 'table' or type(targetCf) ~= 'table' or inst.PrimaryPart == nil then return end
            local delta = targetCf.Position - inst.PrimaryPart.Position
            local desc = inst:GetDescendants()
            for i = 1, #desc do
              local p = desc[i]
              if type(p) == 'table' and p:IsA('BasePart') and p.Position then
                p.Position = p.Position + delta
              end
            end
          end
        elseif k == 'PivotTo' then
          local origPivotTo = origInstIndex(self, 'PivotTo')
          return function(inst, targetCf)
            if type(inst) == 'table' and type(targetCf) == 'table' then
              if inst:IsA('BasePart') then
                local po = rawget(inst, 'PivotOffset')
                if po ~= nil and typeof(po) == 'CFrame' then
                  inst.CFrame = targetCf * po:Inverse()
                else
                  inst.CFrame = targetCf
                end
                return
              elseif inst:IsA('Model') then
                local curPivot = inst.PrimaryPart ~= nil and inst.PrimaryPart:GetPivot() or inst:GetBoundingBox()
                local delta = targetCf.Position - curPivot.Position
                local desc = inst:GetDescendants()
                for i = 1, #desc do
                  local p = desc[i]
                  if type(p) == 'table' and p:IsA('BasePart') and p.Position then
                    p.Position = p.Position + delta
                  end
                end
                return
              end
            end
            if type(origPivotTo) == 'function' then origPivotTo(inst, targetCf) end
          end
        elseif k == 'MoveTo' then
          local origMoveTo = origInstIndex(self, 'MoveTo')
          return function(inst, targetPos)
            if type(inst) == 'table' and type(targetPos) == 'table' then
              if inst:IsA('BasePart') then
                inst.Position = Vector3.new(targetPos.X, targetPos.Y, targetPos.Z)
                return
              elseif inst:IsA('Model') then
                local curPivot = inst.PrimaryPart ~= nil and inst.PrimaryPart.Position or inst:GetBoundingBox().Position
                local delta = Vector3.new(targetPos.X, targetPos.Y, targetPos.Z) - curPivot
                local desc = inst:GetDescendants()
                for i = 1, #desc do
                  local p = desc[i]
                  if type(p) == 'table' and p:IsA('BasePart') and p.Position then
                    p.Position = p.Position + delta
                  end
                end
                return
              end
            end
            if type(origMoveTo) == 'function' then origMoveTo(inst, targetPos) end
          end
        elseif k == 'ClearAllChildren' then
          return function(inst)
            if type(inst) ~= 'table' or type(inst.GetChildren) ~= 'function' then return end
            local kids = inst:GetChildren()
            for i = 1, #kids do
              local c = kids[i]
              if type(c) == 'table' and type(c.Destroy) == 'function' then
                c:Destroy()
              end
            end
          end
        elseif k == 'Destroy' then
          local origDestroy = origInstIndex(self, 'Destroy')
          return function(inst)
            if type(inst) == 'table' then
              if rawget(inst, '_destroyed') then return end
              rawset(inst, '_destroyed', true)
              if type(inst.GetDescendants) == 'function' then
                local desc = inst:GetDescendants()
                for i = 1, #desc do
                  local d = desc[i]
                  if type(d) == 'table' and not rawget(d, '_destroyed') then
                    rawset(d, '_destroyed', true)
                    local ddSig = rawget(d, 'Destroying')
                    if ddSig ~= nil then _fireSignal(ddSig) end
                    _propSignals[d] = nil
                    _attrSignals[d] = nil
                    _anyAttrSignals[d] = nil
                    if game and type(game.GetService) == 'function' then
                      local cs = game:GetService('CollectionService')
                      if cs and type(cs.GetTags) == 'function' and type(cs.RemoveTag) == 'function' then
                        local tags = cs:GetTags(d)
                        for ti = 1, #tags do cs:RemoveTag(d, tags[ti]) end
                      end
                    end
                  end
                end
              end
              local dSig = rawget(inst, 'Destroying')
              if dSig ~= nil then _fireSignal(dSig) end
              _propSignals[inst] = nil
              _attrSignals[inst] = nil
              _anyAttrSignals[inst] = nil
              if game and type(game.GetService) == 'function' then
                local cs = game:GetService('CollectionService')
                if cs and type(cs.GetTags) == 'function' and type(cs.RemoveTag) == 'function' then
                  local tags = cs:GetTags(inst)
                  for ti = 1, #tags do cs:RemoveTag(inst, tags[ti]) end
                end
              end
              if rawget(inst, '_parent') ~= nil then
                inst.Parent = nil
              end
            end
            if type(origDestroy) == 'function' then origDestroy(inst) end
          end
        elseif k == 'Clone' then
          local origClone = origInstIndex(self, 'Clone')
          return function(inst)
            if type(inst) == 'table' and rawget(inst, 'Archivable') == false then
              return nil
            end
            local cloned = type(origClone) == 'function' and origClone(inst) or nil
            if type(cloned) == 'table' then
              local function _pruneNonArchivable(src, dst)
                if type(src.GetChildren) ~= 'function' or type(dst.GetChildren) ~= 'function' then return end
                local srcCh = src:GetChildren()
                local dstCh = dst:GetChildren()
                for i = 1, math.min(#srcCh, #dstCh) do
                  if type(srcCh[i]) == 'table' and rawget(srcCh[i], 'Archivable') == false then
                    if type(dstCh[i]) == 'table' and type(dstCh[i].Destroy) == 'function' then
                      dstCh[i]:Destroy()
                    end
                  else
                    _pruneNonArchivable(srcCh[i], dstCh[i])
                  end
                end
              end
              _pruneNonArchivable(inst, cloned)
              if type(inst) == 'table' and inst:IsA('Sound') then
                for _, fk in ipairs({ 'RollOffMinDistance', 'RollOffMaxDistance' }) do
                  local fv = rawget(inst, fk)
                  if fv ~= nil then rawset(cloned, fk, fv) end
                end
              end
              if type(inst) == 'table' and inst:IsA('BasePart') then
                local pos = rawget(inst, 'Position')
                if pos ~= nil then
                  rawset(cloned, 'Position', Vector3.new(pos.X, pos.Y, pos.Z))
                end
                for _, fk in ipairs({ 'Material', 'Shape', 'TopSurface', 'BottomSurface', 'FrontSurface', 'BackSurface', 'LeftSurface', 'RightSurface', 'CastShadow', 'PivotOffset', 'Orientation', 'Rotation', 'Massless', 'AssemblyLinearVelocity', 'AssemblyAngularVelocity' }) do
                  local fv = rawget(inst, fk)
                  if fv ~= nil then rawset(cloned, fk, fv) end
                end
                local bc = rawget(inst, '_brickColor')
                if bc ~= nil then
                  rawset(cloned, '_brickColor', bc)
                  rawset(cloned, 'BrickColor', nil)
                end
                local cf = rawget(inst, '_cframe')
                if cf ~= nil then
                  rawset(cloned, '_cframe', cf)
                  rawset(cloned, 'CFrame', nil)
                end
              end
              if _wrapInstProps then _wrapInstProps(cloned) end
              if type(inst.GetAttributes) == 'function' and type(cloned.SetAttribute) == 'function' then
                local attrs = inst:GetAttributes()
                if type(attrs) == 'table' then
                  for ak, av in pairs(attrs) do
                    cloned:SetAttribute(ak, av)
                  end
                end
              end
              if game and type(game.GetService) == 'function' then
                local cs = game:GetService('CollectionService')
                if cs and type(cs.GetTags) == 'function' and type(cs.AddTag) == 'function' then
                  local tags = cs:GetTags(inst)
                  for i = 1, #tags do
                    cs:AddTag(cloned, tags[i])
                  end
                end
              end
            end
            return cloned
          end
        elseif k == 'FindFirstAncestor' then
          return function(inst, name)
            local cur = inst.Parent
            while cur ~= nil do
              if cur.Name == name then return cur end
              cur = cur.Parent
            end
            return nil
          end
        elseif k == 'FindFirstAncestorOfClass' then
          return function(inst, cls)
            local cur = inst.Parent
            while cur ~= nil do
              if cur.ClassName == cls then return cur end
              cur = cur.Parent
            end
            return nil
          end
        elseif k == 'FindFirstAncestorWhichIsA' then
          return function(inst, cls)
            local cur = inst.Parent
            while cur ~= nil do
              if cur:IsA(cls) then return cur end
              cur = cur.Parent
            end
            return nil
          end
        elseif k == 'IsAncestorOf' then
          return function(inst, descendant)
            if type(descendant) ~= 'table' then return false end
            local cur = descendant.Parent
            while cur ~= nil do
              if cur == inst then return true end
              cur = cur.Parent
            end
            return false
          end
        elseif k == 'AddTag' then
          return function(inst, tag)
            return game:GetService('CollectionService'):AddTag(inst, tag)
          end
        elseif k == 'HasTag' then
          return function(inst, tag)
            return game:GetService('CollectionService'):HasTag(inst, tag)
          end
        elseif k == 'RemoveTag' then
          return function(inst, tag)
            return game:GetService('CollectionService'):RemoveTag(inst, tag)
          end
        elseif k == 'GetTags' then
          return function(inst)
            return game:GetService('CollectionService'):GetTags(inst)
          end
        elseif k == 'GetBoundingBox' then
          return function(inst)
            local minX, minY, minZ = math.huge, math.huge, math.huge
            local maxX, maxY, maxZ = -math.huge, -math.huge, -math.huge
            local found = false
            local list = inst:GetDescendants()
            if inst:IsA('BasePart') then list[#list + 1] = inst end
            for i = 1, #list do
              local p = list[i]
              if type(p) == 'table' and type(p.IsA) == 'function' and p:IsA('BasePart') and p.Position and p.Size then
                local pos, hs = p.Position, p.Size * 0.5
                minX = math.min(minX, pos.X - hs.X)
                minY = math.min(minY, pos.Y - hs.Y)
                minZ = math.min(minZ, pos.Z - hs.Z)
                maxX = math.max(maxX, pos.X + hs.X)
                maxY = math.max(maxY, pos.Y + hs.Y)
                maxZ = math.max(maxZ, pos.Z + hs.Z)
                found = true
              end
            end
            if not found then return CFrame.new(), Vector3.zero end
            local cx, cy, cz = (minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5
            return CFrame.new(cx, cy, cz), Vector3.new(maxX - minX, maxY - minY, maxZ - minZ)
          end
        elseif k == 'GetExtentsSize' then
          return function(inst)
            local _, sz = inst:GetBoundingBox()
            return sz
          end
        elseif k == 'TranslateBy' then
          return function(inst, delta)
            if typeof(delta) ~= 'Vector3' then
              error('TranslateBy expects a Vector3 delta', 2)
            end
            if delta.X == 0 and delta.Y == 0 and delta.Z == 0 then return end
            local desc = inst:GetDescendants()
            for i = 1, #desc do
              local p = desc[i]
              if type(p) == 'table' and type(p.IsA) == 'function' and p:IsA('BasePart') then
                local cf = p.CFrame or CFrame.new(p.Position or Vector3.zero)
                p.CFrame = cf + delta
              end
            end
          end
        elseif k == 'GetScale' then
          return function(inst)
            return tonumber(rawget(inst, '_modelScale')) or 1
          end
        elseif k == 'ScaleTo' then
          return function(inst, newScale)
            local target = tonumber(newScale) or 1
            if target <= 0 then return end
            local cur = tonumber(rawget(inst, '_modelScale')) or 1
            local ratio = target / cur
            rawset(inst, '_modelScale', target)
            if math.abs(ratio - 1) < 1e-6 then return end
            local pivotCf = inst:GetBoundingBox()
            local origin = pivotCf.Position
            local desc = inst:GetDescendants()
            for i = 1, #desc do
              local p = desc[i]
              if type(p) == 'table' and type(p.IsA) == 'function' and p:IsA('BasePart') and p.Position and p.Size then
                p.Size = p.Size * ratio
                p.Position = origin + (p.Position - origin) * ratio
                local po = rawget(p, 'PivotOffset')
                if po ~= nil and typeof(po) == 'CFrame' then
                  local np = po.Position * ratio
                  local rx, ry, rz = po:ToEulerAnglesXYZ()
                  rawset(p, 'PivotOffset', CFrame.new(np.X, np.Y, np.Z) * CFrame.Angles(rx, ry, rz))
                end
              end
            end
          end
        elseif k == 'Mass' or k == 'AssemblyMass' then
          if type(self) == 'table' and self:IsA('BasePart') then
            return self:GetMass()
          end
        elseif k == 'GetMass' then
          local _matDensity = {
            Plastic = 0.7, SmoothPlastic = 0.7, Wood = 0.35, WoodPlanks = 0.35,
            Slate = 2.6, Concrete = 2.4, CorrodedMetal = 7.85, DiamondPlate = 7.85,
            Foil = 2.7, Grass = 0.7, Ice = 0.919, Brick = 2.0, Sand = 1.6,
            Fabric = 0.4, Granite = 2.7, Marble = 2.6, Pebble = 2.5,
            Metal = 7.85, Glass = 2.4, Neon = 0.7, ForceField = 0.01,
            Asphalt = 2.3, Basalt = 2.9, CrackedLava = 2.5, Glacier = 0.919,
            Ground = 1.6, LeafyGrass = 0.7, Limestone = 2.5, Mud = 1.7,
            Pavement = 2.4, Rock = 2.6, Salt = 2.16, Sandstone = 2.3,
            Snow = 0.3, Cobblestone = 2.5, Water = 1.0,
          }
          return function(inst)
            if inst.Massless == true then return 0 end
            local sz = inst.Size or Vector3.new(4, 1, 2)
            local vol = sz.X * sz.Y * sz.Z
            local sh = type(inst.Shape) == 'table' and inst.Shape.Name or tostring(inst.Shape or 'Block')
            if sh == 'Ball' then vol = vol * (math.pi / 6)
            elseif sh == 'Cylinder' then vol = vol * (math.pi / 4)
            elseif sh == 'Wedge' then vol = vol * 0.5
            elseif sh == 'CornerWedge' then vol = vol / 3
            elseif sh == 'Capsule' then
              local r = math.min(sz.X, sz.Z) * 0.5
              local h = math.max(0, sz.Y - 2 * r)
              vol = math.pi * r * r * (h + (4 / 3) * r)
            end
            local pp = inst.CustomPhysicalProperties
            local matName = type(inst.Material) == 'table' and inst.Material.Name or tostring(inst.Material or 'Plastic')
            local density = (type(pp) == 'table' and tonumber(pp.Density)) or _matDensity[matName] or 0.7
            return math.max(0, vol * density)
          end
        elseif k == 'ApplyImpulse' then
          return function(inst, impulse)
            if type(impulse) ~= 'table' then return end
            local mass = inst:GetMass()
            if mass <= 1e-6 then return end
            local cur = inst.AssemblyLinearVelocity or Vector3.zero
            inst.AssemblyLinearVelocity = cur + (impulse / mass)
          end
        elseif k == 'GetTouchingParts' then
          return function(inst)
            if not workspace or type(workspace.GetPartBoundsInBox) ~= 'function' then return {} end
            local cf = inst.CFrame or CFrame.new(inst.Position or Vector3.zero)
            local hits = workspace:GetPartBoundsInBox(cf, inst.Size or Vector3.zero)
            local res = {}
            for i = 1, #hits do
              if hits[i] ~= inst then res[#res + 1] = hits[i] end
            end
            return res
          end
        elseif k == 'GetClosestPointOnSurface' then
          return function(inst, pt)
            if typeof(pt) ~= 'Vector3' then
              error('GetClosestPointOnSurface expects a Vector3 position', 2)
            end
            local cf = inst.CFrame or CFrame.new(inst.Position or Vector3.zero)
            local sz = inst.Size or Vector3.zero
            local hx, hy, hz = math.abs(sz.X) * 0.5, math.abs(sz.Y) * 0.5, math.abs(sz.Z) * 0.5
            local lp = cf:PointToObjectSpace(pt)
            local lx, ly, lz = lp.X, lp.Y, lp.Z
            local cx = math.clamp(lx, -hx, hx)
            local cy = math.clamp(ly, -hy, hy)
            local cz = math.clamp(lz, -hz, hz)
            if lx >= -hx and lx <= hx and ly >= -hy and ly <= hy and lz >= -hz and lz <= hz then
              local dx = hx - math.abs(lx)
              local dy = hy - math.abs(ly)
              local dz = hz - math.abs(lz)
              if dx <= dy and dx <= dz then
                cx = lx >= 0 and hx or -hx
              elseif dy <= dz then
                cy = ly >= 0 and hy or -hy
              else
                cz = lz >= 0 and hz or -hz
              end
            end
            return cf:PointToWorldSpace(Vector3.new(cx, cy, cz))
          end
        elseif k == 'Resize' then
          return function(inst, normalId, deltaAmount)
            local d = tonumber(deltaAmount) or 0
            local faceName = type(normalId) == 'table' and normalId.Name or tostring(normalId or '')
            local axis, sign = 'X', 1
            if faceName == 'Right' then axis, sign = 'X', 1
            elseif faceName == 'Left' then axis, sign = 'X', -1
            elseif faceName == 'Top' then axis, sign = 'Y', 1
            elseif faceName == 'Bottom' then axis, sign = 'Y', -1
            elseif faceName == 'Back' then axis, sign = 'Z', 1
            elseif faceName == 'Front' then axis, sign = 'Z', -1
            else return false end
            local sz = inst.Size or Vector3.new(4, 1, 2)
            local nx, ny, nz = sz.X, sz.Y, sz.Z
            local actual = d
            if axis == 'X' then
              local minS = 0.001
              if nx + d < minS then actual = minS - nx end
              nx = nx + actual
            elseif axis == 'Y' then
              local minS = 0.001
              if ny + d < minS then actual = minS - ny end
              ny = ny + actual
            else
              local minS = 0.001
              if nz + d < minS then actual = minS - nz end
              nz = nz + actual
            end
            inst.Size = Vector3.new(nx, ny, nz)
            local shift = Vector3.new(
              axis == 'X' and (sign * actual * 0.5) or 0,
              axis == 'Y' and (sign * actual * 0.5) or 0,
              axis == 'Z' and (sign * actual * 0.5) or 0
            )
            local cf = inst.CFrame or CFrame.new(inst.Position or Vector3.zero)
            inst.CFrame = cf + cf:VectorToWorldSpace(shift)
            return true
          end
        elseif k == 'GetFullName' then
          local origGetFullName = origInstIndex(self, k)
          if type(origGetFullName) == 'function' then
            return function(inst)
              local name = origGetFullName(inst)
              if type(name) == 'string' and string.sub(name, 1, 5) == 'game.' then
                return string.sub(name, 6)
              end
              return name
            end
          end
        elseif k == 'BrickColor' then
          local bc = rawget(self, '_brickColor')
          if bc ~= nil then return bc end
        elseif k == 'CFrame' then
          local cf = rawget(self, '_cframe')
          local pos = rawget(self, 'Position')
          if cf ~= nil then
            if type(pos) == 'table' and (cf.X ~= pos.X or cf.Y ~= pos.Y or cf.Z ~= pos.Z) then
              local rx, ry, rz = cf:ToEulerAnglesXYZ()
              return CFrame.new(pos.X, pos.Y, pos.Z) * CFrame.Angles(rx, ry, rz)
            end
            return cf
          end
          if type(pos) == 'table' then
            return CFrame.new(pos.X, pos.Y, pos.Z)
          end
        end
        return origInstIndex(self, k)
      end
    end
    if instMt and type(instMt.__newindex) == 'function' then
      local origInstNewIndex = instMt.__newindex
      instMt.__newindex = function(self, k, v)
        if k == 'BrickColor' then
          rawset(self, '_brickColor', v)
          _firePropChanged(self, 'BrickColor')
          if type(v) == 'table' and v.Color ~= nil then
            rawset(self, 'Color', v.Color)
            _firePropChanged(self, 'Color')
          end
          return
        elseif k == 'CFrame' then
          rawset(self, '_cframe', v)
          _firePropChanged(self, 'CFrame')
          if type(v) == 'table' and v.Position ~= nil then
            rawset(self, 'Position', v.Position)
            _firePropChanged(self, 'Position')
          end
          return
        elseif k == 'Parent' then
          local oldParent = rawget(self, '_parent')
          if oldParent ~= v and type(oldParent) == 'table' then
            local anc = oldParent
            local depth = 0
            while type(anc) == 'table' and depth < 64 do
              depth = depth + 1
              local drSig = rawget(anc, 'DescendantRemoving')
              if drSig ~= nil then _fireSignal(drSig, self) end
              anc = rawget(anc, '_parent')
            end
          end
          origInstNewIndex(self, k, v)
          if oldParent ~= v and type(v) == 'table' then
            local anc = v
            local depth = 0
            while type(anc) == 'table' and depth < 64 do
              depth = depth + 1
              local daSig = rawget(anc, 'DescendantAdded')
              if daSig ~= nil then _fireSignal(daSig, self) end
              anc = rawget(anc, '_parent')
            end
          end
          _firePropChanged(self, k)
          return
        elseif k == 'Health' and type(self) == 'table' and type(self.IsA) == 'function' and self:IsA('Humanoid') then
          local prev = tonumber(rawget(self, 'Health')) or 0
          local nextHp = tonumber(v) or prev
          origInstNewIndex(self, k, nextHp)
          if nextHp ~= prev then
            local hcSig = rawget(self, 'HealthChanged')
            if hcSig ~= nil then _fireSignal(hcSig, nextHp) end
          end
          if prev > 0 and nextHp <= 0 then
            local diedSig = rawget(self, 'Died')
            if diedSig ~= nil then _fireSignal(diedSig) end
          end
          _firePropChanged(self, k)
          return
        end
        origInstNewIndex(self, k, v)
        _firePropChanged(self, k)
      end
    end
    if Instance and type(Instance.new) == 'function' then
      local origInstNew = Instance.new
      local function _wrapBasePartProps(inst)
        if type(inst) ~= 'table' or type(inst.IsA) ~= 'function' then return end
        if rawget(inst, 'Archivable') == nil then
          rawset(inst, 'Archivable', true)
        end
        if inst:IsA('HumanoidDescription') then
          if Color3 then
            for _, ck in ipairs({ 'HeadColor', 'TorsoColor', 'LeftArmColor', 'RightArmColor', 'LeftLegColor', 'RightLegColor' }) do
              if rawget(inst, ck) == nil then rawset(inst, ck, Color3.new(1, 1, 1)) end
            end
          end
          for _, sk in ipairs({ 'HeightScale', 'WidthScale', 'DepthScale', 'HeadScale' }) do
            if rawget(inst, sk) == nil then rawset(inst, sk, 1) end
          end
          for _, ik in ipairs({ 'Shirt', 'Pants', 'Face' }) do
            if rawget(inst, ik) == nil then rawset(inst, ik, 0) end
          end
          if rawget(inst, 'HatAccessory') == nil then rawset(inst, 'HatAccessory', '') end
        end
        if inst:IsA('Sky') then
          if rawget(inst, 'CelestialBodiesShown') == nil then rawset(inst, 'CelestialBodiesShown', true) end
          if rawget(inst, 'StarCount') == nil then rawset(inst, 'StarCount', 3000) end
          if rawget(inst, 'SunAngularSize') == nil then rawset(inst, 'SunAngularSize', 21) end
          if rawget(inst, 'MoonAngularSize') == nil then rawset(inst, 'MoonAngularSize', 11) end
        end
        if inst:IsA('Decal') then
          if rawget(inst, 'Texture') == nil then rawset(inst, 'Texture', '') end
        end
        if inst:IsA('Texture') then
          if rawget(inst, 'Texture') == nil then rawset(inst, 'Texture', '') end
          if rawget(inst, 'OffsetStudsU') == nil then rawset(inst, 'OffsetStudsU', 0) end
          if rawget(inst, 'OffsetStudsV') == nil then rawset(inst, 'OffsetStudsV', 0) end
        end
        if inst:IsA('Script') or inst:IsA('LocalScript') then
          if rawget(inst, 'Disabled') == nil then rawset(inst, 'Disabled', false) end
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Source') == nil then rawset(inst, 'Source', '') end
        end
        if inst:IsA('ModuleScript') then
          if rawget(inst, 'Source') == nil then rawset(inst, 'Source', '') end
        end
        if inst:IsA('Sparkles') then
          if rawget(inst, 'SparkleColor') == nil and Color3 then
            rawset(inst, 'SparkleColor', Color3.fromRGB(144, 25, 255))
          end
        end
        if inst:IsA('SelectionBox') then
          if rawget(inst, 'Visible') == nil then rawset(inst, 'Visible', true) end
          if rawget(inst, 'LineThickness') == nil then rawset(inst, 'LineThickness', 0.15) end
          if rawget(inst, 'Color3') == nil and Color3 then
            rawset(inst, 'Color3', Color3.fromRGB(25, 153, 255))
          end
        end
        if inst:IsA('ImageButton') or inst:IsA('TextButton') then
          if rawget(inst, 'AutoButtonColor') == nil then rawset(inst, 'AutoButtonColor', true) end
        end
        if inst:IsA('TextLabel') or inst:IsA('TextButton') then
          if rawget(inst, 'Text') == nil then rawset(inst, 'Text', inst:IsA('TextButton') and 'Button' or 'Label') end
          if rawget(inst, 'RichText') == nil then rawset(inst, 'RichText', false) end
        end
        if inst:IsA('TextBox') then
          if rawget(inst, 'ClearTextOnFocus') == nil then rawset(inst, 'ClearTextOnFocus', true) end
          if rawget(inst, 'MultiLine') == nil then rawset(inst, 'MultiLine', false) end
          if rawget(inst, 'PlaceholderText') == nil then rawset(inst, 'PlaceholderText', '') end
          if rawget(inst, 'TextEditable') == nil then rawset(inst, 'TextEditable', true) end
        end
        if inst:IsA('ScrollingFrame') then
          if rawget(inst, 'CanvasPosition') == nil and Vector2 then rawset(inst, 'CanvasPosition', Vector2.new(0, 0)) end
        end
        if inst:IsA('GuiObject') then
          if rawget(inst, 'LayoutOrder') == nil then rawset(inst, 'LayoutOrder', 0) end
          if rawget(inst, 'Rotation') == nil then rawset(inst, 'Rotation', 0) end
          if rawget(inst, 'Selectable') == nil then rawset(inst, 'Selectable', false) end
          if rawget(inst, 'SizeConstraint') == nil and Enum and Enum.SizeConstraint then
            rawset(inst, 'SizeConstraint', Enum.SizeConstraint.RelativeXY)
          end
        end
        if inst:IsA('RemoteEvent') then
          rawset(inst, 'FireServer', function(self, ...)
            local sig = rawget(self, 'OnServerEvent')
            if sig ~= nil then
              local plrs = game and game:GetService('Players')
              local player = (plrs and plrs.LocalPlayer) or { Name = 'LocalPlayer', UserId = 1 }
              _fireSignal(sig, player, ...)
            end
          end)
        end
        if inst:IsA('HingeConstraint') or inst:IsA('SpringConstraint') or inst:IsA('RopeConstraint')
          or inst:IsA('RodConstraint') or inst:IsA('PrismaticConstraint') or inst:IsA('BallSocketConstraint') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Visible') == nil then rawset(inst, 'Visible', false) end
        end
        if inst:IsA('RemoteFunction') then
          rawset(inst, 'InvokeServer', function(self, ...)
            if type(self.OnServerInvoke) == 'function' then
              local plrs = game and game:GetService('Players')
              local player = (plrs and plrs.LocalPlayer) or { Name = 'LocalPlayer', UserId = 1 }
              return self.OnServerInvoke(player, ...)
            end
            return nil
          end)
        end
        if inst:IsA('BindableFunction') then
          rawset(inst, 'Invoke', function(self, ...)
            if type(self.OnInvoke) == 'function' then
              return self.OnInvoke(...)
            end
            return nil
          end)
        end
        if inst:IsA('ClickDetector') then
          if rawget(inst, 'CursorIcon') == nil then
            rawset(inst, 'CursorIcon', '')
          end
        end
        if inst:IsA('Player') then
          if rawget(inst, 'DisplayName') == nil then
            rawset(inst, 'DisplayName', rawget(inst, 'Name') or 'Player')
          end
          if rawget(inst, 'UserId') == nil then rawset(inst, 'UserId', 0) end
          if rawget(inst, 'AccountAge') == nil then rawset(inst, 'AccountAge', 0) end
          if rawget(inst, 'Neutral') == nil then rawset(inst, 'Neutral', true) end
        end
        if inst:IsA('BillboardGui') then
          if rawget(inst, 'MaxDistance') == nil then rawset(inst, 'MaxDistance', math.huge) end
        end
        if inst:IsA('SurfaceGui') then
          if rawget(inst, 'Face') == nil and Enum and Enum.NormalId then
            rawset(inst, 'Face', Enum.NormalId.Front)
          end
        end
        if inst:IsA('ProximityPrompt') then
          if rawget(inst, 'RequiresLineOfSight') == nil then
            rawset(inst, 'RequiresLineOfSight', true)
          end
          if rawget(inst, 'ClickablePrompt') == nil then
            rawset(inst, 'ClickablePrompt', true)
          end
          if rawget(inst, 'KeyboardKeyCode') == nil and Enum and Enum.KeyCode then
            rawset(inst, 'KeyboardKeyCode', Enum.KeyCode.E)
          end
          if rawget(inst, 'PromptShown') == nil then
            rawset(inst, 'PromptShown', { _listeners = {}, Connect = function(s, fn)
              local c = { Connected = true, connected = true, _fn = fn, fn = fn }
              c.Disconnect = function() c.Connected = false; c.connected = false end
              c.disconnect = c.Disconnect
              s._listeners[#s._listeners + 1] = c
              return c
            end, Once = function(s, fn)
              local c
              c = s:Connect(function(...) if c then c:Disconnect() end fn(...) end)
              return c
            end })
          end
        end
        if inst:IsA('MeshPart') then
          if rawget(inst, 'TextureID') == nil then rawset(inst, 'TextureID', '') end
          if rawget(inst, 'MeshId') == nil then rawset(inst, 'MeshId', '') end
        end
        if inst:IsA('Atmosphere') then
          if rawget(inst, 'Density') == nil then rawset(inst, 'Density', 0.395) end
          if rawget(inst, 'Offset') == nil then rawset(inst, 'Offset', 0) end
          if rawget(inst, 'Haze') == nil then rawset(inst, 'Haze', 0) end
          if rawget(inst, 'Glare') == nil then rawset(inst, 'Glare', 0) end
          if rawget(inst, 'Color') == nil and Color3 then rawset(inst, 'Color', Color3.fromRGB(199, 170, 107)) end
          if rawget(inst, 'Decay') == nil and Color3 then rawset(inst, 'Decay', Color3.fromRGB(92, 60, 13)) end
        end
        if inst:IsA('BloomEffect') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Intensity') == nil then rawset(inst, 'Intensity', 1) end
          if rawget(inst, 'Size') == nil then rawset(inst, 'Size', 24) end
          if rawget(inst, 'Threshold') == nil then rawset(inst, 'Threshold', 2) end
        end
        if inst:IsA('BlurEffect') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Size') == nil then rawset(inst, 'Size', 24) end
        end
        if inst:IsA('ColorCorrectionEffect') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Brightness') == nil then rawset(inst, 'Brightness', 0) end
          if rawget(inst, 'Contrast') == nil then rawset(inst, 'Contrast', 0) end
          if rawget(inst, 'Saturation') == nil then rawset(inst, 'Saturation', 0) end
          if rawget(inst, 'TintColor') == nil and Color3 then rawset(inst, 'TintColor', Color3.new(1, 1, 1)) end
        end
        if inst:IsA('Weld') or inst:IsA('Motor6D') or inst:IsA('Snap') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'C0') == nil and CFrame then rawset(inst, 'C0', CFrame.new()) end
          if rawget(inst, 'C1') == nil and CFrame then rawset(inst, 'C1', CFrame.new()) end
        end
        if inst:IsA('Team') then
          if rawget(inst, 'AutoAssignable') == nil then
            rawset(inst, 'AutoAssignable', true)
          end
          if rawget(inst, 'TeamColor') == nil and BrickColor and type(BrickColor.new) == 'function' then
            rawset(inst, 'TeamColor', BrickColor.new('White'))
          end
        end
        if inst:IsA('Sound') then
          if rawget(inst, 'TimePosition') == nil then
            rawset(inst, 'TimePosition', 0)
          end
          if rawget(inst, 'IsPlaying') == nil then
            rawset(inst, 'IsPlaying', rawget(inst, 'Playing') == true)
          end
          if rawget(inst, 'RollOffMaxDistance') == nil then
            rawset(inst, 'RollOffMaxDistance', 10000)
          end
          if rawget(inst, 'RollOffMinDistance') == nil then
            rawset(inst, 'RollOffMinDistance', 10)
          end
          local origPlay = inst.Play
          local origStop = inst.Stop
          local origPause = inst.Pause
          local origResume = inst.Resume
          rawset(inst, 'Play', function(self)
            rawset(self, 'Playing', true)
            rawset(self, 'IsPlaying', true)
            if type(origPlay) == 'function' then origPlay(self) end
          end)
          rawset(inst, 'Stop', function(self)
            rawset(self, 'Playing', false)
            rawset(self, 'IsPlaying', false)
            if type(origStop) == 'function' then origStop(self) end
          end)
          rawset(inst, 'Pause', function(self)
            rawset(self, 'Playing', false)
            rawset(self, 'IsPlaying', false)
            if type(origPause) == 'function' then origPause(self) end
          end)
          rawset(inst, 'Resume', function(self)
            rawset(self, 'Playing', true)
            rawset(self, 'IsPlaying', true)
            if type(origResume) == 'function' then origResume(self) end
          end)
        end
        if inst:IsA('Humanoid') then
          if rawget(inst, 'UseJumpPower') == nil then rawset(inst, 'UseJumpPower', true) end
          if rawget(inst, 'AutoRotate') == nil then rawset(inst, 'AutoRotate', true) end
          if rawget(inst, 'HipHeight') == nil then rawset(inst, 'HipHeight', 0) end
          local defaultState = (Enum and Enum.HumanoidStateType and Enum.HumanoidStateType.Running) or 'Running'
          if rawget(inst, '_humanoidState') == nil then
            rawset(inst, '_humanoidState', defaultState)
          end
          local stateListeners = {}
          if rawget(inst, 'StateChanged') == nil then
            rawset(inst, 'StateChanged', {
              Connect = function(_, fn)
                local conn = { Connected = true, _fn = fn }
                conn.Disconnect = function() conn.Connected = false end
                conn.disconnect = conn.Disconnect
                stateListeners[#stateListeners + 1] = conn
                return conn
              end,
              Once = function(self, fn)
                local conn
                conn = self:Connect(function(...)
                  if conn then conn:Disconnect() end
                  fn(...)
                end)
                return conn
              end,
            })
          end
          rawset(inst, 'GetState', function(self)
            return rawget(self, '_humanoidState') or defaultState
          end)
          rawset(inst, 'ChangeState', function(self, newState)
            if newState == nil then return end
            local prev = rawget(self, '_humanoidState') or defaultState
            rawset(self, '_humanoidState', newState)
            if prev ~= newState then
              for i = 1, #stateListeners do
                local c = stateListeners[i]
                if c and c.Connected and type(c._fn) == 'function' then
                  pcall(c._fn, prev, newState)
                end
              end
            end
          end)
          rawset(inst, 'TakeDamage', function(self, amount)
            local dmg = tonumber(amount) or 0
            if dmg <= 0 then return end
            local parent = rawget(self, '_parent')
            if type(parent) == 'table' and type(parent.FindFirstChildWhichIsA) == 'function' then
              if parent:FindFirstChildWhichIsA('ForceField') ~= nil then return end
            end
            local prev = tonumber(self.Health) or 0
            if prev <= 0 then return end
            local nextHp = math.max(0, prev - dmg)
            self.Health = nextHp
            local hcSig = rawget(self, 'HealthChanged')
            if hcSig ~= nil then _fireSignal(hcSig, nextHp) end
            if nextHp <= 0 then
              local diedSig = rawget(self, 'Died')
              if diedSig ~= nil then _fireSignal(diedSig) end
            end
          end)
          rawset(inst, 'UnequipTools', function(self)
            local char = rawget(self, '_parent')
            if type(char) ~= 'table' or type(char.GetChildren) ~= 'function' then return end
            local plrs = game and game:GetService('Players')
            local plr = (plrs and type(plrs.GetPlayerFromCharacter) == 'function')
              and plrs:GetPlayerFromCharacter(char)
              or nil
            local bp = (plr and type(plr.FindFirstChildOfClass) == 'function')
              and plr:FindFirstChildOfClass('Backpack')
              or nil
            local ch = char:GetChildren()
            for i = 1, #ch do
              local c = ch[i]
              if type(c) == 'table' and type(c.IsA) == 'function' and c:IsA('Tool') then
                c.Parent = bp
                local uneqSig = rawget(c, 'Unequipped')
                if uneqSig ~= nil then _fireSignal(uneqSig) end
              end
            end
          end)
          rawset(inst, 'EquipTool', function(self, tool)
            local char = rawget(self, '_parent')
            if type(char) ~= 'table' or type(tool) ~= 'table' or type(tool.IsA) ~= 'function' or not tool:IsA('Tool') then
              return
            end
            self:UnequipTools()
            tool.Parent = char
            local eqSig = rawget(tool, 'Equipped')
            if eqSig ~= nil then _fireSignal(eqSig) end
          end)
          local _hdKeys = {
            'HeadColor', 'TorsoColor', 'LeftArmColor', 'RightArmColor', 'LeftLegColor', 'RightLegColor',
            'HeightScale', 'WidthScale', 'DepthScale', 'HeadScale',
            'Shirt', 'Pants', 'Face', 'HatAccessory',
          }
          rawset(inst, 'ApplyDescription', function(self, desc)
            if type(desc) ~= 'table' then return end
            local stored = rawget(self, '_appliedDescription')
            if type(stored) ~= 'table' then
              stored = Instance.new('HumanoidDescription')
              rawset(self, '_appliedDescription', stored)
            end
            for i = 1, #_hdKeys do
              local key = _hdKeys[i]
              local val = desc[key]
              if val ~= nil then rawset(stored, key, val) end
            end
          end)
          rawset(inst, 'GetAppliedDescription', function(self)
            local clone = Instance.new('HumanoidDescription')
            local stored = rawget(self, '_appliedDescription')
            if type(stored) == 'table' then
              for i = 1, #_hdKeys do
                local key = _hdKeys[i]
                local val = stored[key]
                if val ~= nil then rawset(clone, key, val) end
              end
            end
            return clone
          end)
        end
        if inst:IsA('Tool') then
          if rawget(inst, 'CanBeDropped') == nil then rawset(inst, 'CanBeDropped', true) end
          if rawget(inst, 'RequiresHandle') == nil then rawset(inst, 'RequiresHandle', true) end
          if rawget(inst, 'ManualActivationOnly') == nil then rawset(inst, 'ManualActivationOnly', false) end
          if rawget(inst, 'Activated') == nil then
            rawset(inst, 'Activated', { _listeners = {}, Connect = function(s, fn)
              local c = { Connected = true, connected = true, _fn = fn, fn = fn }
              c.Disconnect = function() c.Connected = false; c.connected = false end
              c.disconnect = c.Disconnect
              s._listeners[#s._listeners + 1] = c
              return c
            end, Once = function(s, fn)
              local c = { Connected = true, connected = true, once = true, _fn = fn, fn = fn }
              c.Disconnect = function() c.Connected = false; c.connected = false end
              c.disconnect = c.Disconnect
              s._listeners[#s._listeners + 1] = c
              return c
            end })
          end
          rawset(inst, 'Activate', function(self)
            local sig = rawget(self, 'Activated')
            if sig ~= nil then _fireSignal(sig) end
          end)
        end
        if inst:IsA('PointLight') or inst:IsA('SpotLight') or inst:IsA('SurfaceLight') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Brightness') == nil then rawset(inst, 'Brightness', 1) end
          if rawget(inst, 'Range') == nil then
            rawset(inst, 'Range', inst:IsA('PointLight') and 8 or 16)
          end
          if rawget(inst, 'Shadows') == nil then rawset(inst, 'Shadows', false) end
          if rawget(inst, 'Color') == nil and Color3 then rawset(inst, 'Color', Color3.new(1, 1, 1)) end
          if inst:IsA('SpotLight') or inst:IsA('SurfaceLight') then
            if rawget(inst, 'Angle') == nil then rawset(inst, 'Angle', 90) end
            if rawget(inst, 'Face') == nil and Enum and Enum.NormalId then
              rawset(inst, 'Face', Enum.NormalId.Front)
            end
          end
        end
        if inst:IsA('Attachment') then
          if rawget(inst, 'CFrame') == nil and CFrame then rawset(inst, 'CFrame', CFrame.new()) end
          if rawget(inst, 'Position') == nil and Vector3 then rawset(inst, 'Position', Vector3.zero) end
          if rawget(inst, 'Orientation') == nil and Vector3 then rawset(inst, 'Orientation', Vector3.zero) end
          if rawget(inst, 'Visible') == nil then rawset(inst, 'Visible', false) end
        end
        if inst:IsA('WeldConstraint') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Active') == nil then rawset(inst, 'Active', false) end
        end
        if inst:IsA('Fire') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Heat') == nil then rawset(inst, 'Heat', 9) end
          if rawget(inst, 'Size') == nil then rawset(inst, 'Size', 5) end
        end
        if inst:IsA('Smoke') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Opacity') == nil then rawset(inst, 'Opacity', 0.5) end
          if rawget(inst, 'RiseVelocity') == nil then rawset(inst, 'RiseVelocity', 1) end
          if rawget(inst, 'Size') == nil then rawset(inst, 'Size', 1) end
        end
        if inst:IsA('Sparkles') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
        end
        if inst:IsA('ParticleEmitter') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Rate') == nil then rawset(inst, 'Rate', 20) end
          if rawget(inst, 'Lifetime') == nil and NumberRange then
            rawset(inst, 'Lifetime', NumberRange.new(5, 10))
          end
        end
        if inst:IsA('Beam') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Width0') == nil then rawset(inst, 'Width0', 1) end
          if rawget(inst, 'Width1') == nil then rawset(inst, 'Width1', 1) end
        end
        if inst:IsA('Trail') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Lifetime') == nil then rawset(inst, 'Lifetime', 2) end
        end
        if inst:IsA('Decal') or inst:IsA('Texture') then
          if rawget(inst, 'Transparency') == nil then rawset(inst, 'Transparency', 0) end
          if rawget(inst, 'Face') == nil and Enum and Enum.NormalId then
            rawset(inst, 'Face', Enum.NormalId.Front)
          end
          if rawget(inst, 'Color3') == nil and Color3 then rawset(inst, 'Color3', Color3.new(1, 1, 1)) end
          if inst:IsA('Texture') then
            if rawget(inst, 'StudsPerTileU') == nil then rawset(inst, 'StudsPerTileU', 2) end
            if rawget(inst, 'StudsPerTileV') == nil then rawset(inst, 'StudsPerTileV', 2) end
          end
        end
        if inst:IsA('UIListLayout') then
          if rawget(inst, 'Padding') == nil and UDim then rawset(inst, 'Padding', UDim.new(0, 0)) end
          if rawget(inst, 'SortOrder') == nil and Enum and Enum.SortOrder then
            rawset(inst, 'SortOrder', Enum.SortOrder.LayoutOrder)
          end
          if rawget(inst, 'FillDirection') == nil and Enum and Enum.FillDirection then
            rawset(inst, 'FillDirection', Enum.FillDirection.Vertical)
          end
        end
        if inst:IsA('UIGridLayout') then
          if rawget(inst, 'CellSize') == nil and UDim2 then rawset(inst, 'CellSize', UDim2.new(0, 100, 0, 100)) end
          if rawget(inst, 'CellPadding') == nil and UDim2 then rawset(inst, 'CellPadding', UDim2.new(0, 5, 0, 5)) end
          if rawget(inst, 'SortOrder') == nil and Enum and Enum.SortOrder then
            rawset(inst, 'SortOrder', Enum.SortOrder.LayoutOrder)
          end
        end
        if inst:IsA('UICorner') then
          if rawget(inst, 'CornerRadius') == nil and UDim then rawset(inst, 'CornerRadius', UDim.new(0, 8)) end
        end
        if inst:IsA('UIStroke') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Thickness') == nil then rawset(inst, 'Thickness', 1) end
          if rawget(inst, 'Transparency') == nil then rawset(inst, 'Transparency', 0) end
          if rawget(inst, 'Color') == nil and Color3 then rawset(inst, 'Color', Color3.new(0, 0, 0)) end
        end
        if inst:IsA('UIPadding') then
          if UDim then
            if rawget(inst, 'PaddingTop') == nil then rawset(inst, 'PaddingTop', UDim.new(0, 0)) end
            if rawget(inst, 'PaddingBottom') == nil then rawset(inst, 'PaddingBottom', UDim.new(0, 0)) end
            if rawget(inst, 'PaddingLeft') == nil then rawset(inst, 'PaddingLeft', UDim.new(0, 0)) end
            if rawget(inst, 'PaddingRight') == nil then rawset(inst, 'PaddingRight', UDim.new(0, 0)) end
          end
        end
        if inst:IsA('UIScale') then
          if rawget(inst, 'Scale') == nil then rawset(inst, 'Scale', 1) end
        end
        if inst:IsA('UIAspectRatioConstraint') then
          if rawget(inst, 'AspectRatio') == nil then rawset(inst, 'AspectRatio', 1) end
        end
        if inst:IsA('Frame') or inst:IsA('TextLabel') or inst:IsA('TextButton') or inst:IsA('ImageLabel') or inst:IsA('ImageButton') or inst:IsA('ScrollingFrame') or inst:IsA('TextBox') then
          if rawget(inst, 'Visible') == nil then rawset(inst, 'Visible', true) end
          if rawget(inst, 'BackgroundTransparency') == nil then rawset(inst, 'BackgroundTransparency', 0) end
          if rawget(inst, 'BorderSizePixel') == nil then rawset(inst, 'BorderSizePixel', 1) end
          if rawget(inst, 'ZIndex') == nil then rawset(inst, 'ZIndex', 1) end
          if rawget(inst, 'AnchorPoint') == nil and Vector2 then rawset(inst, 'AnchorPoint', Vector2.zero) end
          if rawget(inst, 'ClipsDescendants') == nil then rawset(inst, 'ClipsDescendants', false) end
          if rawget(inst, 'Active') == nil then
            local isInteractive = inst:IsA('GuiButton') or inst:IsA('TextBox')
            rawset(inst, 'Active', isInteractive)
          end
          if inst:IsA('TextLabel') or inst:IsA('TextButton') or inst:IsA('TextBox') then
            if rawget(inst, 'TextSize') == nil then rawset(inst, 'TextSize', 14) end
            if rawget(inst, 'Font') == nil and Enum and Enum.Font then
              rawset(inst, 'Font', Enum.Font.Legacy)
            end
            if rawget(inst, 'TextWrapped') == nil then rawset(inst, 'TextWrapped', false) end
            if rawget(inst, 'TextScaled') == nil then rawset(inst, 'TextScaled', false) end
            if rawget(inst, 'TextColor3') == nil and Color3 then
              rawset(inst, 'TextColor3', Color3.new(0, 0, 0))
            end
          end
          if inst:IsA('ImageLabel') or inst:IsA('ImageButton') then
            if rawget(inst, 'Image') == nil then rawset(inst, 'Image', '') end
            if rawget(inst, 'ImageTransparency') == nil then rawset(inst, 'ImageTransparency', 0) end
            if rawget(inst, 'ScaleType') == nil and Enum and Enum.ScaleType then
              rawset(inst, 'ScaleType', Enum.ScaleType.Stretch)
            end
          end
          if inst:IsA('ScrollingFrame') then
            if rawget(inst, 'CanvasSize') == nil and UDim2 then
              rawset(inst, 'CanvasSize', UDim2.new(0, 0, 2, 0))
            end
            if rawget(inst, 'ScrollBarThickness') == nil then rawset(inst, 'ScrollBarThickness', 12) end
            if rawget(inst, 'ScrollingEnabled') == nil then rawset(inst, 'ScrollingEnabled', true) end
          end
        end
        if inst:IsA('ScreenGui') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'ResetOnSpawn') == nil then rawset(inst, 'ResetOnSpawn', true) end
          if rawget(inst, 'IgnoreGuiInset') == nil then rawset(inst, 'IgnoreGuiInset', false) end
          if rawget(inst, 'DisplayOrder') == nil then rawset(inst, 'DisplayOrder', 0) end
        end
        if inst:IsA('BillboardGui') or inst:IsA('SurfaceGui') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'AlwaysOnTop') == nil then rawset(inst, 'AlwaysOnTop', false) end
          if rawget(inst, 'LightInfluence') == nil then
            rawset(inst, 'LightInfluence', inst:IsA('SurfaceGui') and 1 or 0)
          end
        end
        if inst:IsA('Highlight') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'FillColor') == nil and Color3 then rawset(inst, 'FillColor', Color3.new(1, 0, 0)) end
          if rawget(inst, 'FillTransparency') == nil then rawset(inst, 'FillTransparency', 0.5) end
          if rawget(inst, 'OutlineColor') == nil and Color3 then rawset(inst, 'OutlineColor', Color3.new(1, 1, 1)) end
          if rawget(inst, 'OutlineTransparency') == nil then rawset(inst, 'OutlineTransparency', 0) end
        end
        if inst:IsA('SpawnLocation') then
          if rawget(inst, 'Enabled') == nil then rawset(inst, 'Enabled', true) end
          if rawget(inst, 'Neutral') == nil then rawset(inst, 'Neutral', true) end
          if rawget(inst, 'Duration') == nil then rawset(inst, 'Duration', 10) end
          if rawget(inst, 'AllowTeamChangeOnTouch') == nil then rawset(inst, 'AllowTeamChangeOnTouch', false) end
        end
        if inst:IsA('Seat') or inst:IsA('VehicleSeat') then
          if inst:IsA('VehicleSeat') then
            if rawget(inst, 'Throttle') == nil then rawset(inst, 'Throttle', 0) end
            if rawget(inst, 'Steer') == nil then rawset(inst, 'Steer', 0) end
            if rawget(inst, 'ThrottleFloat') == nil then rawset(inst, 'ThrottleFloat', 0) end
            if rawget(inst, 'SteerFloat') == nil then rawset(inst, 'SteerFloat', 0) end
          end
          rawset(inst, 'Sit', function(self, humanoid)
            if type(humanoid) ~= 'table' then return end
            local prevOcc = self.Occupant
            if type(prevOcc) == 'table' and prevOcc ~= humanoid then
              prevOcc.Sit = false
              if prevOcc.SeatPart == self then prevOcc.SeatPart = nil end
            end
            self.Occupant = humanoid
            humanoid.Sit = true
            humanoid.SeatPart = self
          end)
        end
        if inst:IsA('BasePart') then
          if rawget(inst, 'AssemblyLinearVelocity') == nil and Vector3 then
            rawset(inst, 'AssemblyLinearVelocity', Vector3.zero)
          end
          if rawget(inst, 'AssemblyAngularVelocity') == nil and Vector3 then
            rawset(inst, 'AssemblyAngularVelocity', Vector3.zero)
          end
          if rawget(inst, 'PivotOffset') == nil and CFrame then
            rawset(inst, 'PivotOffset', CFrame.new())
          end
          if rawget(inst, 'Orientation') == nil and Vector3 then
            rawset(inst, 'Orientation', Vector3.zero)
          end
          if rawget(inst, 'Rotation') == nil and Vector3 then
            rawset(inst, 'Rotation', Vector3.zero)
          end
          if rawget(inst, 'Material') == nil and Enum and Enum.Material then
            rawset(inst, 'Material', Enum.Material.Plastic)
          end
          if rawget(inst, 'Shape') == nil and Enum and Enum.PartType then
            rawset(inst, 'Shape', Enum.PartType.Block)
          end
          if rawget(inst, 'TopSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'TopSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'BottomSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'BottomSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'FrontSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'FrontSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'BackSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'BackSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'LeftSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'LeftSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'RightSurface') == nil and Enum and Enum.SurfaceType then
            rawset(inst, 'RightSurface', Enum.SurfaceType.Smooth)
          end
          if rawget(inst, 'CollisionGroup') == nil then
            rawset(inst, 'CollisionGroup', 'Default')
          end
          if rawget(inst, 'MaterialVariant') == nil then
            rawset(inst, 'MaterialVariant', '')
          end
          if rawget(inst, 'CastShadow') == nil then
            rawset(inst, 'CastShadow', true)
          end
          if rawget(inst, 'Locked') == nil then
            rawset(inst, 'Locked', false)
          end
          if rawget(inst, 'CanTouch') == nil then
            rawset(inst, 'CanTouch', true)
          end
          if rawget(inst, 'CanQuery') == nil then
            rawset(inst, 'CanQuery', true)
          end
          if rawget(inst, 'Massless') == nil then
            rawset(inst, 'Massless', false)
          end
          local bc = rawget(inst, 'BrickColor')
          if bc ~= nil then
            rawset(inst, '_brickColor', bc)
            rawset(inst, 'BrickColor', nil)
          end
          local cf = rawget(inst, 'CFrame')
          if cf ~= nil then
            rawset(inst, '_cframe', cf)
            rawset(inst, 'CFrame', nil)
          end
        end
      end
      _wrapInstProps = _wrapBasePartProps
      __hwNormalizeSyncedParts = function()
        if not workspace then return end
        local list = workspace:GetDescendants()
        for i = 1, #list do
          _wrapBasePartProps(list[i])
        end
      end
      Instance.new = function(className, parent)
        local inst = origInstNew(className, parent)
        _wrapBasePartProps(inst)
        if type(parent) == 'table' then
          local anc = parent
          local depth = 0
          while type(anc) == 'table' and depth < 64 do
            depth = depth + 1
            local daSig = rawget(anc, 'DescendantAdded')
            if daSig ~= nil then _fireSignal(daSig, inst) end
            anc = rawget(anc, '_parent')
          end
        end
        return inst
      end
      if Instance.fromExisting == nil then
        Instance.fromExisting = function(existing)
          if type(existing) ~= 'table' or type(existing.Clone) ~= 'function' then
            error('Instance.fromExisting expects an Instance', 2)
          end
          return existing:Clone()
        end
      end
    end
  end

  -- 14. DateTime 0.751 datatype
  if DateTime == nil then
    local dtMt = {
      __type = 'DateTime',
      __eq = function(a, b) return a.UnixTimestampMillis == b.UnixTimestampMillis end,
      __tostring = function(self) return self:ToIsoDate() end,
    }
    local function tsToTable(ms)
      local sec = math.floor(ms / 1000)
      local remMs = math.floor(ms % 1000)
      local t = os.date('!*t', sec)
      return {
        Year = t.year,
        Month = t.month,
        Day = t.day,
        Hour = t.hour,
        Minute = t.min,
        Second = t.sec,
        Millisecond = remMs,
      }
    end
    local dtMethods = {
      ToUniversalTime = function(self) return tsToTable(self.UnixTimestampMillis) end,
      ToLocalTime = function(self) return tsToTable(self.UnixTimestampMillis) end,
      ToIsoDate = function(self)
        local t = tsToTable(self.UnixTimestampMillis)
        return string.format('%04d-%02d-%02dT%02d:%02d:%02dZ', t.Year, t.Month, t.Day, t.Hour, t.Minute, t.Second)
      end,
      FormatUniversalTime = function(self, fmt, _locale)
        local t = tsToTable(self.UnixTimestampMillis)
        local s = tostring(fmt or 'YYYY-MM-DD HH:mm:ss')
        s = string.gsub(s, 'YYYY', string.format('%04d', t.Year))
        s = string.gsub(s, 'MM', string.format('%02d', t.Month))
        s = string.gsub(s, 'DD', string.format('%02d', t.Day))
        s = string.gsub(s, 'HH', string.format('%02d', t.Hour))
        s = string.gsub(s, 'mm', string.format('%02d', t.Minute))
        s = string.gsub(s, 'ss', string.format('%02d', t.Second))
        return s
      end,
    }
    dtMt.__index = dtMethods
    local function makeDateTime(ms)
      local m = math.floor(tonumber(ms) or 0)
      return setmetatable({
        UnixTimestamp = math.floor(m / 1000),
        UnixTimestampMillis = m,
      }, dtMt)
    end
    DateTime = {
      now = function()
        return makeDateTime((_epochOffset + _monoClock) * 1000)
      end,
      fromUnixTimestamp = function(sec)
        return makeDateTime((tonumber(sec) or 0) * 1000)
      end,
      fromUnixTimestampMillis = function(ms)
        return makeDateTime(ms)
      end,
      fromUniversalTime = function(y, m, d, hr, mn, sc, ms)
        local sec = os.time({ year = y or 1970, month = m or 1, day = d or 1, hour = hr or 0, min = mn or 0, sec = sc or 0 })
        return makeDateTime(sec * 1000 + (tonumber(ms) or 0))
      end,
      fromIsoDate = function(iso)
        if type(iso) ~= 'string' then return nil end
        local y, m, d, hr, mn, sc = string.match(iso, '^(%d%d%d%d)%-(%d%d)%-(%d%d)[T ](%d%d):(%d%d):(%d%d)')
        if not y then return nil end
        return DateTime.fromUniversalTime(tonumber(y), tonumber(m), tonumber(d), tonumber(hr), tonumber(mn), tonumber(sc), 0)
      end,
    }
  end

  -- 15. BrickColor static helpers
  if BrickColor then
    local bcMap = {
      White = 'White',
      Gray = 'Medium stone grey',
      DarkGray = 'Dark stone grey',
      Black = 'Black',
      Red = 'Bright red',
      Yellow = 'Bright yellow',
      Green = 'Bright green',
      Blue = 'Bright blue',
    }
    for fnName, colorName in pairs(bcMap) do
      if BrickColor[fnName] == nil then
        BrickColor[fnName] = function() return BrickColor.new(colorName) end
      end
    end
    if BrickColor.random == nil and BrickColor.Random ~= nil then
      BrickColor.random = BrickColor.Random
    end
    if BrickColor.palette == nil then
      local paletteNames = { 'White', 'Medium stone grey', 'Dark stone grey', 'Black', 'Bright red', 'Bright yellow', 'Bright green', 'Bright blue' }
      BrickColor.palette = function(idx)
        local i = (math.floor(tonumber(idx) or 0) % #paletteNames) + 1
        return BrickColor.new(paletteNames[i])
      end
    end
    if type(BrickColor.new) == 'function' then
      local origBcNew = BrickColor.new
      local namedColors = {
        'White', 'Medium stone grey', 'Dark stone grey', 'Black',
        'Bright red', 'Bright yellow', 'Bright green', 'Bright blue',
        'Really red', 'Really blue', 'Lime green', 'New Yeller',
        'Bright orange', 'Bright violet', 'Hot pink', 'Cyan',
      }
      local function _nearestBrickColor(r, g, b)
        local bestName, bestDist = 'Medium stone grey', math.huge
        for i = 1, #namedColors do
          local cand = origBcNew(namedColors[i])
          local cc = cand and cand.Color
          if cc then
            local dr, dg, db = cc.R - r, cc.G - g, cc.B - b
            local d = dr * dr + dg * dg + db * db
            if d < bestDist then
              bestDist = d
              bestName = namedColors[i]
            end
          end
        end
        return origBcNew(bestName)
      end
      BrickColor.new = function(a, b, c)
        if typeof(a) == 'Color3' then
          return _nearestBrickColor(a.R, a.G, a.B)
        elseif type(a) == 'number' and type(b) == 'number' and type(c) == 'number' then
          return _nearestBrickColor(a, b, c)
        end
        return origBcNew(a, b, c)
      end
    end
  end

  -- 16. Step-driven TweenService:Create so Play-Test tweens animate on __hwStep(dt)
  if TweenInfo and type(TweenInfo.new) == 'function' then
    local tiMt = getmetatable(TweenInfo.new()) or { __type = 'TweenInfo' }
    tiMt.__eq = function(a, b)
      return a.Time == b.Time
        and a.EasingStyle == b.EasingStyle
        and a.EasingDirection == b.EasingDirection
        and a.RepeatCount == b.RepeatCount
        and a.Reverses == b.Reverses
        and a.DelayTime == b.DelayTime
    end
    tiMt.__tostring = function(self)
      return string.format(
        'Time:%g DelayTime:%g RepeatCount:%g Reverses:%s EasingDirection:%s EasingStyle:%s',
        self.Time or 1,
        self.DelayTime or 0,
        self.RepeatCount or 0,
        tostring(self.Reverses == true),
        tostring(self.EasingDirection),
        tostring(self.EasingStyle)
      )
    end
    local origTiNew = TweenInfo.new
    TweenInfo.new = function(time, easingStyle, easingDirection, repeatCount, reverses, delayTime)
      local style = easingStyle or (Enum and Enum.EasingStyle and Enum.EasingStyle.Quad) or 'Quad'
      local dir = easingDirection or (Enum and Enum.EasingDirection and Enum.EasingDirection.Out) or 'Out'
      local ti = origTiNew(time, style, dir, repeatCount, reverses, delayTime)
      if type(ti) == 'table' then
        if ti.EasingStyle == nil then ti.EasingStyle = style end
        if ti.EasingDirection == nil then ti.EasingDirection = dir end
        setmetatable(ti, tiMt)
      end
      return ti
    end
  end

  if game and type(game.GetService) == 'function' then
    local ts = game:GetService('TweenService')
    if ts then
      ts.Create = function(_, target, tweenInfo, goals)
        local info = type(tweenInfo) == 'table' and tweenInfo or {}
        local listeners = {}
        local completedSig = {
          _listeners = listeners,
          Connect = function(_, fn)
            local conn = { Connected = true, _fn = fn }
            conn.Disconnect = function(self) self.Connected = false end
            listeners[#listeners + 1] = conn
            return conn
          end,
          Once = function(self, fn)
            local conn
            conn = self:Connect(function(...)
              conn:Disconnect()
              fn(...)
            end)
            return conn
          end,
        }
        local tw = {
          Instance = target,
          TweenInfo = info,
          PlaybackState = Enum and Enum.PlaybackState and Enum.PlaybackState.Begin or 'Begin',
          Completed = completedSig,
          _state = 'Begin',
          _goals = type(goals) == 'table' and goals or {},
          _starts = {},
          _duration = tonumber(info.Time) or 1,
          _style = info.EasingStyle or (Enum and Enum.EasingStyle and Enum.EasingStyle.Quad) or 'Quad',
          _dir = info.EasingDirection or (Enum and Enum.EasingDirection and Enum.EasingDirection.Out) or 'Out',
          _repeatCount = tonumber(info.RepeatCount) or 0,
          _repeatLeft = tonumber(info.RepeatCount) or 0,
          _reverses = info.Reverses == true,
          _reversing = false,
          _delayTime = tonumber(info.DelayTime) or 0,
          _delayLeft = 0,
          _elapsed = 0,
        }
        tw.Play = function(self)
          if self._state ~= 'Paused' then
            self._starts = {}
            for prop in pairs(self._goals) do
              local ok, cur = pcall(function() return self.Instance[prop] end)
              if ok then self._starts[prop] = cur end
            end
            self._elapsed = 0
            self._reversing = false
            self._repeatLeft = self._repeatCount
            self._delayLeft = self._delayTime
          end
          self._state = 'Playing'
          self.PlaybackState = Enum and Enum.PlaybackState and Enum.PlaybackState.Playing or 'Playing'
          local exists = false
          for i = 1, #_activeTweens do
            if _activeTweens[i] == self then exists = true break end
          end
          if not exists then _activeTweens[#_activeTweens + 1] = self end
        end
        tw.Pause = function(self)
          if self._state == 'Playing' then
            self._state = 'Paused'
            self.PlaybackState = Enum and Enum.PlaybackState and Enum.PlaybackState.Paused or 'Paused'
          end
        end
        tw.Cancel = function(self)
          self._state = 'Cancelled'
          self.PlaybackState = Enum and Enum.PlaybackState and Enum.PlaybackState.Cancelled or 'Cancelled'
          _fireSignal(self.Completed, self.PlaybackState)
        end
        tw.Destroy = function(self)
          self._state = 'Cancelled'
        end
        return tw
      end
    end
  end

  -- 17. Workspace spatial queries, CurrentCamera, FallenPartsDestroyHeight
  if workspace then
    if workspace.FallenPartsDestroyHeight == nil then
      workspace.FallenPartsDestroyHeight = -500
    end
    if workspace.GlobalWind == nil and Vector3 then
      workspace.GlobalWind = Vector3.zero
    end
    if workspace.AirDensity == nil then
      workspace.AirDensity = 0.0012
    end
    if workspace.StreamingEnabled == nil then
      workspace.StreamingEnabled = false
    end
    if workspace.CurrentCamera == nil then
      workspace.CurrentCamera = {
        Name = 'Camera',
        ClassName = 'Camera',
        CFrame = CFrame.new(0, 12, 24),
        Focus = CFrame.new(0, 0, 0),
        FieldOfView = 70,
        CameraType = Enum and Enum.CameraType and Enum.CameraType.Custom or 'Custom',
        ViewportSize = Vector2.new(1280, 720),
        NearPlaneZ = -0.1,
        WorldToViewportPoint = function(self, worldPos)
          local rel = self.CFrame:PointToObjectSpace(worldPos)
          local depth = -rel.Z
          local w, h = self.ViewportSize.X, self.ViewportSize.Y
          local scale = (h * 0.5) / math.tan(math.rad(self.FieldOfView or 70) * 0.5)
          local invD = depth ~= 0 and (1 / math.abs(depth)) or 1
          local sx = w * 0.5 + rel.X * scale * invD
          local sy = h * 0.5 - rel.Y * scale * invD
          local onScreen = depth > 0 and sx >= 0 and sx <= w and sy >= 0 and sy <= h
          return Vector3.new(sx, sy, depth), onScreen
        end,
        WorldToScreenPoint = function(self, worldPos)
          local pt, onScreen = self:WorldToViewportPoint(worldPos)
          local gs = game and game:GetService('GuiService')
          local insetY = 0
          if gs and type(gs.GetGuiInset) == 'function' then
            local tl = gs:GetGuiInset()
            if type(tl) == 'table' and tonumber(tl.Y) then insetY = tl.Y end
          end
          return Vector3.new(pt.X, pt.Y - insetY, pt.Z), onScreen
        end,
        ViewportPointToRay = function(self, x, y, depth)
          local w, h = self.ViewportSize.X, self.ViewportSize.Y
          local scale = (h * 0.5) / math.tan(math.rad(self.FieldOfView or 70) * 0.5)
          local dx = (tonumber(x) - w * 0.5) / scale
          local dy = (h * 0.5 - tonumber(y)) / scale
          local localDir = Vector3.new(dx, dy, -1).Unit
          local worldDir = self.CFrame:VectorToWorldSpace(localDir).Unit
          local origin = self.CFrame.Position + worldDir * (tonumber(depth) or 0)
          return Ray.new(origin, worldDir)
        end,
        ScreenPointToRay = function(self, x, y, depth)
          local gs = game and game:GetService('GuiService')
          local insetY = 0
          if gs and type(gs.GetGuiInset) == 'function' then
            local tl = gs:GetGuiInset()
            if type(tl) == 'table' and tonumber(tl.Y) then insetY = tl.Y end
          end
          return self:ViewportPointToRay(x, (tonumber(y) or 0) + insetY, depth)
        end,
      }
    end
    local function _partAllowed(part, params)
      if type(params) ~= 'table' or type(params.FilterDescendantsInstances) ~= 'table' then
        return true
      end
      local list = params.FilterDescendantsInstances
      local ft = params.FilterType
      local isInclude = (type(ft) == 'table' and ft.Name == 'Include') or tostring(ft) == 'Include'
      local matched = false
      for i = 1, #list do
        local root = list[i]
        if root == part or (type(root) == 'table' and type(root.IsAncestorOf) == 'function' and root:IsAncestorOf(part)) then
          matched = true
          break
        end
      end
      return isInclude and matched or (not isInclude and not matched)
    end
    local function _rayAabbHit(origin, dir, minV, maxV)
      local tmin, tmax = 0, 1
      local hitAxis, hitSign = nil, 0
      local axes = {
        { o = origin.X, d = dir.X, lo = minV.X, hi = maxV.X, n = 1 },
        { o = origin.Y, d = dir.Y, lo = minV.Y, hi = maxV.Y, n = 2 },
        { o = origin.Z, d = dir.Z, lo = minV.Z, hi = maxV.Z, n = 3 },
      }
      for i = 1, 3 do
        local a = axes[i]
        if math.abs(a.d) < 1e-8 then
          if a.o < a.lo or a.o > a.hi then return nil, nil end
        else
          local invD = 1 / a.d
          local t1 = (a.lo - a.o) * invD
          local t2 = (a.hi - a.o) * invD
          local s = -1
          if t1 > t2 then
            t1, t2 = t2, t1
            s = 1
          end
          if t1 > tmin then
            tmin = t1
            hitAxis = a.n
            hitSign = s
          end
          if t2 < tmax then tmax = t2 end
          if tmin > tmax then return nil, nil end
        end
      end
      if hitAxis == nil then
        return tmin, Vector3.new(0, 1, 0)
      end
      local nx = hitAxis == 1 and hitSign or 0
      local ny = hitAxis == 2 and hitSign or 0
      local nz = hitAxis == 3 and hitSign or 0
      return tmin, Vector3.new(nx, ny, nz)
    end
    workspace.Raycast = function(self, origin, direction, params)
      if type(origin) ~= 'table' or type(direction) ~= 'table' then return nil end
      local dirLen = direction.Magnitude
      if dirLen <= 1e-8 then return nil end
      local respectCanCollide = type(params) == 'table' and params.RespectCanCollide == true
      local bestT, bestPart, bestNormal = 1.000001, nil, nil
      local desc = self:GetDescendants()
      for i = 1, #desc do
        local inst = desc[i]
        if type(inst) == 'table' and type(inst.IsA) == 'function' and inst:IsA('BasePart')
          and (not respectCanCollide or inst.CanCollide ~= false)
          and _partAllowed(inst, params) then
          local pos = inst.Position
          local hs = (inst.Size or Vector3.new(4, 1, 2)) * 0.5
          if pos then
            local t, norm = _rayAabbHit(origin, direction, pos - hs, pos + hs)
            if t ~= nil and t >= 0 and t < bestT then
              bestT = t
              bestPart = inst
              bestNormal = norm
            end
          end
        end
      end
      if bestPart == nil then return nil end
      return {
        Instance = bestPart,
        Position = origin + direction * bestT,
        Normal = bestNormal,
        Distance = dirLen * bestT,
        Material = bestPart.Material or (Enum and Enum.Material and Enum.Material.Plastic) or 'Plastic',
      }
    end
    if workspace.GetServerTimeNow == nil then
      workspace.GetServerTimeNow = function()
        if type(os) == 'table' and type(os.time) == 'function' then
          return os.time()
        end
        return 0
      end
    end
    if workspace.GetRealPhysicsFPS == nil then
      workspace.GetRealPhysicsFPS = function()
        return 60
      end
    end
    if workspace.GetPartBoundsInRadius == nil then
      workspace.GetPartBoundsInRadius = function(self, pos, radius, params)
        local r = tonumber(radius) or 0
        local maxParts = (type(params) == 'table' and tonumber(params.MaxParts)) or 0
        local respectCanCollide = type(params) == 'table' and params.RespectCanCollide == true
        local hits = {}
        local desc = self:GetDescendants()
        for i = 1, #desc do
          local inst = desc[i]
          if type(inst) == 'table' and type(inst.IsA) == 'function' and inst:IsA('BasePart')
            and (not respectCanCollide or inst.CanCollide ~= false)
            and _partAllowed(inst, params) then
            local p = inst.Position
            local sz = inst.Size or Vector3.zero
            if p then
              local halfR = sz.Magnitude * 0.5
              if (p - pos).Magnitude <= (r + halfR) then
                hits[#hits + 1] = inst
                if maxParts > 0 and #hits >= maxParts then break end
              end
            end
          end
        end
        return hits
      end
    end
    if workspace.GetPartBoundsInBox == nil then
      workspace.GetPartBoundsInBox = function(self, cf, size, params)
        local center = (type(cf) == 'table' and cf.Position) or Vector3.zero
        local hs = (size or Vector3.zero) * 0.5
        local maxParts = (type(params) == 'table' and tonumber(params.MaxParts)) or 0
        local respectCanCollide = type(params) == 'table' and params.RespectCanCollide == true
        local hits = {}
        local desc = self:GetDescendants()
        for i = 1, #desc do
          local inst = desc[i]
          if type(inst) == 'table' and type(inst.IsA) == 'function' and inst:IsA('BasePart')
            and (not respectCanCollide or inst.CanCollide ~= false)
            and _partAllowed(inst, params) then
            local p = inst.Position
            local phs = (inst.Size or Vector3.zero) * 0.5
            if p then
              if math.abs(p.X - center.X) <= (hs.X + phs.X)
                and math.abs(p.Y - center.Y) <= (hs.Y + phs.Y)
                and math.abs(p.Z - center.Z) <= (hs.Z + phs.Z) then
                hits[#hits + 1] = inst
                if maxParts > 0 and #hits >= maxParts then break end
              end
            end
          end
        end
        return hits
      end
    end
    if workspace.FindPartsInRegion3 == nil then
      workspace.FindPartsInRegion3 = function(self, region, ignorePart, maxParts)
        if type(region) ~= 'table' or region.CFrame == nil or region.Size == nil then return {} end
        local params = OverlapParams and OverlapParams.new() or {}
        params.MaxParts = tonumber(maxParts) or 20
        if ignorePart ~= nil then
          params.FilterType = Enum and Enum.RaycastFilterType and Enum.RaycastFilterType.Exclude or 'Exclude'
          params.FilterDescendantsInstances = { ignorePart }
        end
        return self:GetPartBoundsInBox(region.CFrame, region.Size, params)
      end
    end
    if workspace.FindPartsInRegion3WithIgnoreList == nil then
      workspace.FindPartsInRegion3WithIgnoreList = function(self, region, ignoreList, maxParts)
        if type(region) ~= 'table' or region.CFrame == nil or region.Size == nil then return {} end
        local params = OverlapParams and OverlapParams.new() or {}
        params.MaxParts = tonumber(maxParts) or 20
        params.FilterType = Enum and Enum.RaycastFilterType and Enum.RaycastFilterType.Exclude or 'Exclude'
        params.FilterDescendantsInstances = type(ignoreList) == 'table' and ignoreList or {}
        return self:GetPartBoundsInBox(region.CFrame, region.Size, params)
      end
    end
    if workspace.FindPartsInRegion3WithWhiteList == nil then
      workspace.FindPartsInRegion3WithWhiteList = function(self, region, whiteList, maxParts)
        if type(region) ~= 'table' or region.CFrame == nil or region.Size == nil then return {} end
        local params = OverlapParams and OverlapParams.new() or {}
        params.MaxParts = tonumber(maxParts) or 20
        params.FilterType = Enum and Enum.RaycastFilterType and Enum.RaycastFilterType.Include or 'Include'
        params.FilterDescendantsInstances = type(whiteList) == 'table' and whiteList or {}
        return self:GetPartBoundsInBox(region.CFrame, region.Size, params)
      end
    end
    if workspace.FindPartOnRayWithIgnoreList == nil then
      workspace.FindPartOnRayWithIgnoreList = function(self, ray, ignoreList)
        if type(ray) ~= 'table' or ray.Origin == nil or ray.Direction == nil then
          return nil, Vector3.zero, Vector3.zero, (Enum and Enum.Material and Enum.Material.Air) or 'Air'
        end
        local params = RaycastParams and RaycastParams.new() or {}
        params.FilterType = Enum and Enum.RaycastFilterType and Enum.RaycastFilterType.Exclude or 'Exclude'
        params.FilterDescendantsInstances = type(ignoreList) == 'table' and ignoreList or {}
        local res = self:Raycast(ray.Origin, ray.Direction, params)
        if res then
          return res.Instance, res.Position, res.Normal, res.Material
        end
        return nil, ray.Origin + ray.Direction, Vector3.zero, (Enum and Enum.Material and Enum.Material.Air) or 'Air'
      end
    end
    if workspace.FindPartOnRayWithWhitelist == nil then
      workspace.FindPartOnRayWithWhitelist = function(self, ray, whiteList)
        if type(ray) ~= 'table' or ray.Origin == nil or ray.Direction == nil then
          return nil, Vector3.zero, Vector3.zero, (Enum and Enum.Material and Enum.Material.Air) or 'Air'
        end
        local params = RaycastParams and RaycastParams.new() or {}
        params.FilterType = Enum and Enum.RaycastFilterType and Enum.RaycastFilterType.Include or 'Include'
        params.FilterDescendantsInstances = type(whiteList) == 'table' and whiteList or {}
        local res = self:Raycast(ray.Origin, ray.Direction, params)
        if res then
          return res.Instance, res.Position, res.Normal, res.Material
        end
        return nil, ray.Origin + ray.Direction, Vector3.zero, (Enum and Enum.Material and Enum.Material.Air) or 'Air'
      end
    end
    workspace.FindPartOnRay = function(self, ray, ignorePart)
      return self:FindPartOnRayWithIgnoreList(ray, ignorePart ~= nil and { ignorePart } or {})
    end
    local sp = game:GetService('StarterPlayer')
    if sp then
      if sp.CharacterWalkSpeed == nil then sp.CharacterWalkSpeed = 16 end
      if sp.CharacterJumpPower == nil then sp.CharacterJumpPower = 50 end
      if sp.CharacterJumpHeight == nil then sp.CharacterJumpHeight = 7.2 end
      if sp.CharacterUseJumpPower == nil then sp.CharacterUseJumpPower = true end
      if sp.AutoJumpEnabled == nil then sp.AutoJumpEnabled = true end
      if sp.CameraMaxZoomDistance == nil then sp.CameraMaxZoomDistance = 400 end
      if sp.CameraMinZoomDistance == nil then sp.CameraMinZoomDistance = 0.5 end
    end
  end

  -- 18. Players & Lighting helper methods
  if game and type(game.GetService) == 'function' then
    local plrs = game:GetService('Players')
    if plrs then
      if plrs.RespawnTime == nil then plrs.RespawnTime = 5.0 end
      if plrs.CharacterAutoLoads == nil then plrs.CharacterAutoLoads = true end
      if plrs.GetPlayerByUserId == nil then
        plrs.GetPlayerByUserId = function(self, userId)
          local uid = tonumber(userId)
          if not uid then return nil end
          local list = self:GetPlayers()
          for i = 1, #list do
            if list[i].UserId == uid then return list[i] end
          end
          return nil
        end
      end
      if plrs.GetPlayerFromCharacter == nil then
        plrs.GetPlayerFromCharacter = function(self, char)
          if char == nil then return nil end
          local list = self:GetPlayers()
          for i = 1, #list do
            if list[i].Character == char then return list[i] end
          end
          return nil
        end
      end
    end

    local tcs = game:GetService('TextChatService')
    if tcs then
      if tcs.ChatVersion == nil and Enum and Enum.ChatVersion then
        tcs.ChatVersion = Enum.ChatVersion.TextChatService
      end
    end
    local chatSvc = game:GetService('Chat')
    if chatSvc then
      if chatSvc.BubbleChatEnabled == nil then chatSvc.BubbleChatEnabled = true end
      if chatSvc.LoadDefaultChat == nil then chatSvc.LoadDefaultChat = true end
    end

    local lighting = game:GetService('Lighting')
    if lighting then
      if lighting.GeographicLatitude == nil then lighting.GeographicLatitude = 0 end
      if lighting.ExposureCompensation == nil then lighting.ExposureCompensation = 0 end
      if lighting.ShadowSoftness == nil then lighting.ShadowSoftness = 0.2 end
      if lighting.EnvironmentDiffuseScale == nil then lighting.EnvironmentDiffuseScale = 1 end
      if lighting.EnvironmentSpecularScale == nil then lighting.EnvironmentSpecularScale = 1 end
      if lighting.ColorShift_Top == nil and Color3 then lighting.ColorShift_Top = Color3.new(0, 0, 0) end
      if lighting.ColorShift_Bottom == nil and Color3 then lighting.ColorShift_Bottom = Color3.new(0, 0, 0) end
      if lighting.Technology == nil and Enum and Enum.Technology then lighting.Technology = Enum.Technology.ShadowMap end
      if lighting.GetSunDirection == nil then
        lighting.GetSunDirection = function(self)
          local hours = tonumber(self.ClockTime) or 14
          local lat = math.rad(tonumber(self.GeographicLatitude) or 0)
          local angle = ((hours - 6) / 24) * 2 * math.pi
          local x = math.cos(angle)
          local y = math.sin(angle) * math.cos(lat)
          local z = math.sin(angle) * math.sin(lat)
          local v = Vector3.new(x, y, z)
          return v.Magnitude > 1e-6 and v.Unit or Vector3.new(0, 1, 0)
        end
      end
      if lighting.GetMoonDirection == nil then
        lighting.GetMoonDirection = function(self)
          return -self:GetSunDirection()
        end
      end
      if lighting.GetMinutesAfterMidnight == nil then
        lighting.GetMinutesAfterMidnight = function(self)
          return (tonumber(self.ClockTime) or 14) * 60
        end
      end
      if lighting.SetMinutesAfterMidnight == nil then
        lighting.SetMinutesAfterMidnight = function(self, mins)
          local m = tonumber(mins) or 0
          self.ClockTime = ((m / 60) % 24)
        end
      end
    end

    -- 19. TestService, StarterGui, and UserInputService Play-Test helpers
    local testSvc = game:GetService('TestService')
    if testSvc then
      testSvc.TestCount = tonumber(testSvc.TestCount) or 0
      testSvc.WarnCount = tonumber(testSvc.WarnCount) or 0
      testSvc.ErrorCount = tonumber(testSvc.ErrorCount) or 0
      if testSvc.Message == nil then
        testSvc.Message = function(_, text) print(tostring(text or '')) end
      end
      if testSvc.Check == nil then
        testSvc.Check = function(self, cond, desc)
          self.TestCount = (tonumber(self.TestCount) or 0) + 1
          if not cond then
            self.ErrorCount = (tonumber(self.ErrorCount) or 0) + 1
            warn('TestService Check failed: ' .. tostring(desc or 'assertion failed'))
          end
        end
      end
      if testSvc.Require == nil then
        testSvc.Require = function(self, cond, desc)
          self.TestCount = (tonumber(self.TestCount) or 0) + 1
          if not cond then
            self.ErrorCount = (tonumber(self.ErrorCount) or 0) + 1
            error('TestService Require failed: ' .. tostring(desc or 'requirement failed'), 2)
          end
        end
      end
      if testSvc.Warn == nil then
        testSvc.Warn = function(self, cond, desc)
          if not cond then
            self.WarnCount = (tonumber(self.WarnCount) or 0) + 1
            warn(tostring(desc or 'TestService warning'))
          end
        end
      end
      if testSvc.Error == nil then
        testSvc.Error = function(self, desc)
          self.ErrorCount = (tonumber(self.ErrorCount) or 0) + 1
          warn('[TestService Error] ' .. tostring(desc or ''))
        end
      end
      if testSvc.Fail == nil then
        testSvc.Fail = function(self, desc)
          self.ErrorCount = (tonumber(self.ErrorCount) or 0) + 1
          warn('[TestService Fail] ' .. tostring(desc or ''))
        end
      end
    end

    local starterGui = game:GetService('StarterGui')
    if starterGui then
      local coreGuiState = {}
      local coreProps = {}
      if starterGui.SetCoreGuiEnabled == nil then
        starterGui.SetCoreGuiEnabled = function(_, coreGuiType, enabled)
          local key = type(coreGuiType) == 'table' and coreGuiType.Name or tostring(coreGuiType)
          coreGuiState[key] = enabled ~= false
        end
      end
      if starterGui.GetCoreGuiEnabled == nil then
        starterGui.GetCoreGuiEnabled = function(_, coreGuiType)
          local key = type(coreGuiType) == 'table' and coreGuiType.Name or tostring(coreGuiType)
          if coreGuiState[key] == nil then return true end
          return coreGuiState[key]
        end
      end
      if starterGui.SetCore == nil then
        starterGui.SetCore = function(_, name, val)
          coreProps[tostring(name)] = val
        end
      end
      if starterGui.GetCore == nil then
        starterGui.GetCore = function(_, name)
          return coreProps[tostring(name)]
        end
      end
    end

    local uis = game:GetService('UserInputService')
    if uis then
      if uis.GetMouseLocation == nil then
        uis.GetMouseLocation = function() return Vector2.new(0, 0) end
      end
      if uis.GetKeysPressed == nil then
        uis.GetKeysPressed = function() return {} end
      end
    end

    -- 20. RunService Studio 0.751 state + BindToRenderStep/UnbindFromRenderStep
    local rs = game:GetService('RunService')
    if rs then
      rs.IsStudio = function() return true end
      rs.IsRunning = function() return _isRunning end
      rs.IsRunMode = function() return _isRunning and not _isClient end
      rs.IsEdit = function() return not _isRunning end
      rs.IsClient = function() return _isClient end
      rs.IsServer = function() return not _isClient end
      local function _makeRunSignal()
        local listeners = {}
        local sig = {
          _listeners = listeners,
          Connect = function(_, fn)
            local conn = { Connected = true, connected = true, _fn = fn, fn = fn }
            conn.Disconnect = function() conn.Connected = false; conn.connected = false end
            conn.disconnect = conn.Disconnect
            listeners[#listeners + 1] = conn
            return conn
          end,
          Once = function(_, fn)
            local conn = { Connected = true, connected = true, once = true, _fn = fn, fn = fn }
            conn.Disconnect = function() conn.Connected = false; conn.connected = false end
            conn.disconnect = conn.Disconnect
            listeners[#listeners + 1] = conn
            return conn
          end,
        }
        return sig
      end
      if rs.PreRender == nil then rs.PreRender = _makeRunSignal() end
      if rs.PreAnimation == nil then rs.PreAnimation = _makeRunSignal() end
      if rs.PreSimulation == nil then rs.PreSimulation = _makeRunSignal() end
      if rs.PostSimulation == nil then rs.PostSimulation = _makeRunSignal() end
      rs.BindToRenderStep = function(_, name, priority, fn)
        local key = tostring(name or '')
        if key == '' or type(fn) ~= 'function' then return end
        for i = 1, #_renderStepBindings do
          if _renderStepBindings[i].name == key then
            _renderStepBindings[i].priority = tonumber(priority) or 0
            _renderStepBindings[i].fn = fn
            return
          end
        end
        _renderStepBindings[#_renderStepBindings + 1] = {
          name = key,
          priority = tonumber(priority) or 0,
          fn = fn,
        }
      end
      rs.UnbindFromRenderStep = function(_, name)
        local key = tostring(name or '')
        for i = #_renderStepBindings, 1, -1 do
          if _renderStepBindings[i].name == key then
            table.remove(_renderStepBindings, i)
          end
        end
      end
    end

    -- 21. PhysicsService 0.751 collision group registration helpers
    local ps = game:GetService('PhysicsService')
    if ps then
      local registeredGroups = { Default = true }
      local origReg = ps.RegisterCollisionGroup
      ps.RegisterCollisionGroup = function(self, name)
        local key = tostring(name or '')
        if key ~= '' then registeredGroups[key] = true end
        if origReg then origReg(self, key) end
      end
      if ps.UnregisterCollisionGroup == nil then
        ps.UnregisterCollisionGroup = function(_, name)
          local key = tostring(name or '')
          if key ~= '' and key ~= 'Default' then registeredGroups[key] = nil end
        end
      end
      if ps.IsCollisionGroupRegistered == nil then
        ps.IsCollisionGroupRegistered = function(_, name)
          return registeredGroups[tostring(name or '')] == true
        end
      end
      if ps.GetRegisteredCollisionGroups == nil then
        ps.GetRegisteredCollisionGroups = function()
          local list = {}
          for k in pairs(registeredGroups) do
            list[#list + 1] = { name = k, mask = -1 }
          end
          return list
        end
      end
    end

    -- 22. ContextActionService action info tracking
    local cas = game:GetService('ContextActionService')
    if cas then
      local boundActions = {}
      local origBind = cas.BindAction
      local origUnbind = cas.UnbindAction
      cas.BindAction = function(self, name, fn, createTouch, ...)
        local key = tostring(name or '')
        if key ~= '' then
          boundActions[key] = {
            stackOrder = 1,
            priorityLevel = 2000,
            createTouchButton = createTouch == true,
            inputTypes = { ... },
            _fn = fn,
          }
        end
        if origBind then origBind(self, name, fn, createTouch, ...) end
      end
      if cas.BindActionAtPriority == nil then
        cas.BindActionAtPriority = function(self, name, fn, createTouch, priority, ...)
          local key = tostring(name or '')
          if key ~= '' then
            boundActions[key] = {
              stackOrder = 1,
              priorityLevel = tonumber(priority) or 2000,
              createTouchButton = createTouch == true,
              inputTypes = { ... },
              _fn = fn,
            }
          end
          if origBind then origBind(self, name, fn, createTouch, ...) end
        end
      end
      cas.UnbindAction = function(self, name)
        local key = tostring(name or '')
        boundActions[key] = nil
        if origUnbind then origUnbind(self, name) end
      end
      if cas.GetBoundActionInfo == nil then
        cas.GetBoundActionInfo = function(_, name)
          local info = boundActions[tostring(name or '')]
          if not info then return {} end
          return {
            stackOrder = info.stackOrder,
            priorityLevel = info.priorityLevel,
            createTouchButton = info.createTouchButton,
            inputTypes = info.inputTypes,
          }
        end
      end
      if cas.GetAllBoundActionInfo == nil then
        cas.GetAllBoundActionInfo = function(self)
          local out = {}
          for k in pairs(boundActions) do
            out[k] = self:GetBoundActionInfo(k)
          end
          return out
        end
      end
      if cas.UnbindAllActions == nil then
        cas.UnbindAllActions = function(self)
          for k in pairs(boundActions) do
            self:UnbindAction(k)
          end
          boundActions = {}
        end
      end
    end

    -- 23. SoundService 0.751 default properties
    local soundSvc = game:GetService('SoundService')
    if soundSvc then
      if soundSvc.Volume == nil then soundSvc.Volume = 1 end
      if soundSvc.RespectFilteringEnabled == nil then soundSvc.RespectFilteringEnabled = true end
      if soundSvc.DistanceFactor == nil then soundSvc.DistanceFactor = 3.33 end
      if soundSvc.DopplerScale == nil then soundSvc.DopplerScale = 1 end
      if soundSvc.RolloffScale == nil then soundSvc.RolloffScale = 1 end
    end
  end

  -- 24. Vector3int16 / Vector2int16 datatypes & RaycastParams/OverlapParams FilterType defaults
  local function _clampI16(n)
    local v = math.floor(tonumber(n) or 0)
    if v > 32767 then return 32767 end
    if v < -32768 then return -32768 end
    return v
  end

  if Vector3int16 == nil then
    local v3iMt = { __type = 'Vector3int16' }
    v3iMt.__add = function(a, b) return Vector3int16.new(a.X + b.X, a.Y + b.Y, a.Z + b.Z) end
    v3iMt.__sub = function(a, b) return Vector3int16.new(a.X - b.X, a.Y - b.Y, a.Z - b.Z) end
    v3iMt.__mul = function(a, b)
      if type(b) == 'number' then return Vector3int16.new(a.X * b, a.Y * b, a.Z * b) end
      if type(a) == 'number' then return Vector3int16.new(a * b.X, a * b.Y, a * b.Z) end
      return Vector3int16.new(a.X * b.X, a.Y * b.Y, a.Z * b.Z)
    end
    v3iMt.__unm = function(a) return Vector3int16.new(-a.X, -a.Y, -a.Z) end
    v3iMt.__eq = function(a, b) return a.X == b.X and a.Y == b.Y and a.Z == b.Z end
    v3iMt.__tostring = function(self) return string.format('%d, %d, %d', self.X, self.Y, self.Z) end
    Vector3int16 = {
      new = function(x, y, z)
        return setmetatable({ X = _clampI16(x), Y = _clampI16(y), Z = _clampI16(z) }, v3iMt)
      end,
    }
  end

  if Vector2int16 == nil then
    local v2iMt = { __type = 'Vector2int16' }
    v2iMt.__add = function(a, b) return Vector2int16.new(a.X + b.X, a.Y + b.Y) end
    v2iMt.__sub = function(a, b) return Vector2int16.new(a.X - b.X, a.Y - b.Y) end
    v2iMt.__mul = function(a, b)
      if type(b) == 'number' then return Vector2int16.new(a.X * b, a.Y * b) end
      if type(a) == 'number' then return Vector2int16.new(a * b.X, a * b.Y) end
      return Vector2int16.new(a.X * b.X, a.Y * b.Y)
    end
    v2iMt.__unm = function(a) return Vector2int16.new(-a.X, -a.Y) end
    v2iMt.__eq = function(a, b) return a.X == b.X and a.Y == b.Y end
    v2iMt.__tostring = function(self) return string.format('%d, %d', self.X, self.Y) end
    Vector2int16 = {
      new = function(x, y)
        return setmetatable({ X = _clampI16(x), Y = _clampI16(y) }, v2iMt)
      end,
    }
  end

  if RaycastParams and type(RaycastParams.new) == 'function' then
    local origRpNew = RaycastParams.new
    RaycastParams.new = function()
      local rp = origRpNew()
      if rp and rp.FilterType == nil and Enum and Enum.RaycastFilterType then
        rp.FilterType = Enum.RaycastFilterType.Exclude
      end
      return rp
    end
  end

  if OverlapParams and type(OverlapParams.new) == 'function' then
    local origOpNew = OverlapParams.new
    OverlapParams.new = function()
      local op = origOpNew()
      if op and op.FilterType == nil and Enum and Enum.RaycastFilterType then
        op.FilterType = Enum.RaycastFilterType.Exclude
      end
      return op
    end
  end

  -- 25. Region3int16, Faces, and Axes datatypes
  if Region3int16 == nil then
    local r3iMt = {
      __type = 'Region3int16',
      __eq = function(a, b) return a.Min == b.Min and a.Max == b.Max end,
      __tostring = function(self) return tostring(self.Min) .. '; ' .. tostring(self.Max) end,
    }
    Region3int16 = {
      new = function(minV, maxV)
        local lo = minV or Vector3int16.new(0, 0, 0)
        local hi = maxV or Vector3int16.new(0, 0, 0)
        return setmetatable({
          Min = Vector3int16.new(lo.X, lo.Y, lo.Z),
          Max = Vector3int16.new(hi.X, hi.Y, hi.Z),
        }, r3iMt)
      end,
    }
  end

  if Faces == nil then
    local facesMt = {
      __type = 'Faces',
      __eq = function(a, b)
        return a.Top == b.Top and a.Bottom == b.Bottom and a.Left == b.Left
          and a.Right == b.Right and a.Back == b.Back and a.Front == b.Front
      end,
    }
    Faces = {
      new = function(...)
        local f = { Top = false, Bottom = false, Left = false, Right = false, Back = false, Front = false }
        local args = { ... }
        for i = 1, #args do
          local name = type(args[i]) == 'table' and args[i].Name or tostring(args[i])
          if f[name] ~= nil then f[name] = true end
        end
        return setmetatable(f, facesMt)
      end,
    }
  end

  if Axes == nil then
    local axesMt = {
      __type = 'Axes',
      __eq = function(a, b)
        return a.X == b.X and a.Y == b.Y and a.Z == b.Z
          and a.Top == b.Top and a.Bottom == b.Bottom and a.Left == b.Left
          and a.Right == b.Right and a.Back == b.Back and a.Front == b.Front
      end,
    }
    Axes = {
      new = function(...)
        local ax = {
          X = false, Y = false, Z = false,
          Top = false, Bottom = false, Left = false, Right = false, Back = false, Front = false,
        }
        local args = { ... }
        for i = 1, #args do
          local name = type(args[i]) == 'table' and args[i].Name or tostring(args[i])
          if name == 'Right' or name == 'Left' then ax.X = true end
          if name == 'Top' or name == 'Bottom' then ax.Y = true end
          if name == 'Back' or name == 'Front' then ax.Z = true end
          if ax[name] ~= nil then ax[name] = true end
        end
        return setmetatable(ax, axesMt)
      end,
    }
  end

  -- 26. DataModel 0.751 properties & BindToClose lifecycle
  if game then
    if game.PlaceId == nil then game.PlaceId = 0 end
    if game.GameId == nil then game.GameId = 0 end
    if game.JobId == nil then game.JobId = '' end
    if game.IsLoaded == nil then
      game.IsLoaded = function() return true end
    end
    if game.BindToClose == nil then
      game.BindToClose = function(_, fn)
        if type(fn) == 'function' then
          _closeCallbacks[#_closeCallbacks + 1] = fn
        end
      end
    end
    game.FindService = function(self, className)
      if type(className) ~= 'string' or className == '' then return nil end
      local ch = self:GetChildren()
      for i = 1, #ch do
        local c = ch[i]
        if type(c) == 'table' and (c.ClassName == className or c.Name == className) then
          return c
        end
      end
      local svcs = rawget(self, '_services')
      if type(svcs) == 'table' then
        return svcs[className]
      end
      return nil
    end
    local gs = game:GetService('GuiService')
    if gs and gs.IsTenFootInterface == nil then
      gs.IsTenFootInterface = function() return false end
    end
  end
end
`;

const CREATE_INLINE_PROP_MAP: Record<string, string> = {
  name: 'name',
  position: 'position',
  rotation: 'rotation',
  pivotoffset: 'pivotOffset',
  size: 'size',
  color: 'color',
  brickcolor: 'brickColor',
  anchored: 'anchored',
  cancollide: 'canCollide',
  castshadow: 'castShadow',
  cantouch: 'canTouch',
  canquery: 'canQuery',
  locked: 'locked',
  massless: 'massless',
  archivable: 'archivable',
  transparency: 'transparency',
  reflectance: 'reflectance',
  material: 'material',
  materialvariant: 'materialVariant',
  shape: 'shape',
  topsurface: 'topSurface',
  bottomsurface: 'bottomSurface',
  frontsurface: 'frontSurface',
  backsurface: 'backSurface',
  leftsurface: 'leftSurface',
  rightsurface: 'rightSurface',
  parent: 'parent',
};

const encoder = new TextEncoder();

function getOrCreateHostRoot(): HTMLElement | null {
  if (typeof document === 'undefined' || !document.body) return null;
  let root = document.getElementById('luau-vm-host-root');
  if (!root) {
    root = document.createElement('div');
    root.id = 'luau-vm-host-root';
    root.setAttribute('data-luau-vm', '1');
    root.setAttribute('aria-hidden', 'true');
    root.style.display = 'contents';
    document.body.appendChild(root);
  }
  return root;
}

function classifyLuauError(errStr: string, steps: number): StudioLuauErrorKind {
  const lower = errStr.toLowerCase();
  if (lower.includes('step budget') || lower.includes('timeout')) return 'timeout';
  if (lower.includes('out of memory') || lower.includes('memory limit') || lower === 'oom') return 'memory';
  if (steps === 0 && (/^:\d+:/.test(errStr) || lower.includes('expected ') || lower.includes('syntax'))) {
    return 'syntax';
  }
  return 'runtime';
}

function emptyExecResult(error: string, errorKind: StudioLuauErrorKind = 'bridge'): StudioLuauExecResult {
  return {
    ok: false,
    error,
    errorKind,
    steps: 0,
    output: [{ level: 'error', text: error }],
    mutations: [],
    adornments: [],
  };
}

function withUtf8Buffer<T>(
  mod: StudioLuauWasmModule,
  text: string,
  maxBytes: number,
  fn: (ptr: number, len: number) => T
): T {
  const bytes = encoder.encode(text);
  if (bytes.length > maxBytes) {
    throw new Error(`Payload size ${bytes.length} exceeds limit of ${maxBytes} bytes`);
  }
  const allocSize = bytes.length > 0 ? bytes.length : 1;
  const ptr = mod._hw_studio_luau_alloc(allocSize);
  if (!ptr) {
    throw new Error('hw_studio_luau_alloc returned null');
  }
  try {
    if (bytes.length > 0) {
      mod.HEAPU8.set(bytes, ptr);
    } else {
      mod.HEAPU8[ptr] = 0;
    }
    return fn(ptr, bytes.length);
  } finally {
    mod._hw_studio_luau_free(ptr);
  }
}

function toFiniteVec3(
  arr: unknown,
  fx: unknown,
  fy: unknown,
  fz: unknown
): [number, number, number] | undefined {
  if (Array.isArray(arr) && arr.length >= 3) {
    const a = Number(arr[0]);
    const b = Number(arr[1]);
    const c = Number(arr[2]);
    if (Number.isFinite(a) && Number.isFinite(b) && Number.isFinite(c)) {
      return [a, b, c];
    }
  }
  const x = Number(fx);
  const y = Number(fy);
  const z = Number(fz);
  if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
    return [x, y, z];
  }
  return undefined;
}

function toNormalizedColor3(
  arr: unknown,
  fr: unknown,
  fg: unknown,
  fb: unknown
): [number, number, number] | undefined {
  const raw = toFiniteVec3(arr, fr, fg, fb);
  if (!raw) return undefined;
  const scale = raw[0] > 1 || raw[1] > 1 || raw[2] > 1 ? 1 / 255 : 1;
  return [
    Math.max(0, Math.min(1, raw[0] * scale)),
    Math.max(0, Math.min(1, raw[1] * scale)),
    Math.max(0, Math.min(1, raw[2] * scale)),
  ];
}

/**
 * Normalize Studio UI scene payloads (which use flat x/y/z, sx/sy/sz, 0..255 r/g/b)
 * into the exact JSON schema parsed by src/studio_decomp/studio_luau_wasm.c
 * (position: [x,y,z], size: [x,y,z], color: [0..1,0..1,0..1], anchored: bool).
 */
export function normalizeScenePayload(scene: StudioLuauScenePayload): Record<string, unknown> {
  const out: Record<string, unknown> = {};
  if (typeof scene.snapMove === 'number' && Number.isFinite(scene.snapMove) && scene.snapMove >= 0) {
    out.snapMove = scene.snapMove;
  }
  if (typeof scene.snapRotate === 'number' && Number.isFinite(scene.snapRotate) && scene.snapRotate >= 0) {
    out.snapRotate = scene.snapRotate;
  }
  if (typeof scene.showPivotIndicator === 'boolean') {
    out.showPivotIndicator = scene.showPivotIndicator;
  }
  if (typeof scene.useLocalSpace === 'boolean') {
    out.useLocalSpace = scene.useLocalSpace;
  }
  if (typeof scene.collisionsEnabled === 'boolean') {
    out.collisionsEnabled = scene.collisionsEnabled;
  }
  if (typeof scene.jointsEnabled === 'boolean') {
    out.jointsEnabled = scene.jointsEnabled;
  }
  if (typeof scene.alignDraggedObjects === 'boolean') {
    out.alignDraggedObjects = scene.alignDraggedObjects;
  }
  if (typeof scene.showHover === 'boolean') {
    out.showHover = scene.showHover;
  }
  if (Array.isArray(scene.selectedIds)) {
    out.selectedIds = scene.selectedIds
      .map((id) => Number(id))
      .filter((id) => Number.isFinite(id) && id > 0);
  }
  const normalizedParts: Array<Record<string, unknown>> = [];
  if (Array.isArray(scene.parts)) {
    for (const rawPart of scene.parts) {
      if (!rawPart || typeof rawPart !== 'object') continue;
      const p = rawPart as Record<string, unknown>;
      const norm: Record<string, unknown> = {};
      const id = Number(p.id);
      if (Number.isFinite(id) && id > 0) norm.id = Math.trunc(id);
      const parentId = Number(p.parentId);
      if (Number.isFinite(parentId) && parentId >= 0) norm.parentId = Math.trunc(parentId);
      norm.name = typeof p.name === 'string' && p.name.length > 0 ? p.name : 'Part';
      if (typeof p.className === 'string' && p.className.length > 0) {
        norm.className = p.className;
      }
      const pos = toFiniteVec3(p.position, p.x, p.y, p.z);
      if (pos) norm.position = pos;
      const rot = toFiniteVec3(p.rotation, p.rx, p.ry, p.rz);
      if (rot) norm.rotation = rot;
      const size = toFiniteVec3(p.size, p.sx, p.sy, p.sz);
      if (size) norm.size = size;
      const color = toNormalizedColor3(p.color, p.r, p.g, p.b);
      if (color) norm.color = color;
      if (typeof p.anchored === 'boolean') {
        norm.anchored = p.anchored;
      }
      if (typeof p.canCollide === 'boolean') {
        norm.canCollide = p.canCollide;
      }
      if (typeof p.castShadow === 'boolean') {
        norm.castShadow = p.castShadow;
      }
      if (typeof p.canTouch === 'boolean') {
        norm.canTouch = p.canTouch;
      }
      if (typeof p.canQuery === 'boolean') {
        norm.canQuery = p.canQuery;
      }
      if (typeof p.locked === 'boolean') {
        norm.locked = p.locked;
      }
      if (typeof p.massless === 'boolean') {
        norm.massless = p.massless;
      }
      if (typeof p.archivable === 'boolean') {
        norm.archivable = p.archivable;
      }
      if (typeof p.transparency === 'number' && Number.isFinite(p.transparency)) {
        norm.transparency = Math.max(0, Math.min(1, p.transparency));
      }
      if (typeof p.reflectance === 'number' && Number.isFinite(p.reflectance)) {
        norm.reflectance = Math.max(0, Math.min(1, p.reflectance));
      }
      if (typeof p.material === 'string' && p.material.length > 0) {
        norm.material = p.material;
      }
      if (typeof p.materialVariant === 'string') {
        norm.materialVariant = p.materialVariant;
      }
      const rawBrickColor =
        typeof p.brickColor === 'string' && p.brickColor.length > 0
          ? p.brickColor
          : typeof p.BrickColor === 'string' && p.BrickColor.length > 0
            ? p.BrickColor
            : undefined;
      if (rawBrickColor !== undefined) {
        norm.brickColor = rawBrickColor;
      }
      if (typeof p.shape === 'string' && p.shape.length > 0) {
        norm.shape = p.shape;
      }
      if (typeof p.topSurface === 'string' && p.topSurface.length > 0) {
        norm.topSurface = p.topSurface;
      }
      if (typeof p.bottomSurface === 'string' && p.bottomSurface.length > 0) {
        norm.bottomSurface = p.bottomSurface;
      }
      if (typeof p.frontSurface === 'string' && p.frontSurface.length > 0) {
        norm.frontSurface = p.frontSurface;
      }
      if (typeof p.backSurface === 'string' && p.backSurface.length > 0) {
        norm.backSurface = p.backSurface;
      }
      if (typeof p.leftSurface === 'string' && p.leftSurface.length > 0) {
        norm.leftSurface = p.leftSurface;
      }
      if (typeof p.rightSurface === 'string' && p.rightSurface.length > 0) {
        norm.rightSurface = p.rightSurface;
      }
      const pivotOffset = toFiniteVec3(p.pivotOffset ?? p.PivotOffset, undefined, undefined, undefined);
      if (pivotOffset) {
        norm.pivotOffset = pivotOffset;
      }
      if (Array.isArray(p.tags)) {
        const seenTags = new Set<string>();
        const cleanTags: string[] = [];
        for (const t of p.tags) {
          if (typeof t === 'string' && t.length > 0 && !seenTags.has(t)) {
            seenTags.add(t);
            cleanTags.push(t);
          }
        }
        norm.tags = cleanTags;
      }
      if (p.attributes && typeof p.attributes === 'object' && !Array.isArray(p.attributes)) {
        const cleanAttrs: Record<string, unknown> = {};
        for (const [ak, av] of Object.entries(p.attributes as Record<string, unknown>)) {
          if (typeof av === 'number' && !Number.isFinite(av)) continue;
          cleanAttrs[ak] = av;
        }
        norm.attributes = cleanAttrs;
      }
      normalizedParts.push(norm);
    }
  }
  out.parts = normalizedParts;
  return out;
}

/**
 * Reorder and deduplicate mutations emitted by studio_luau_wasm.c so that
 * `create` mutations always precede `set`/`delete` mutations for the same id
 * and redundant same-exec property sets already carried on `create` are dropped.
 */
export function normalizeMutations(
  mutations: Array<Record<string, unknown>>
): Array<Record<string, unknown>> {
  if (!Array.isArray(mutations) || mutations.length === 0) return [];
  const createById = new Map<number, Record<string, unknown>>();
  const deletedInSameExec = new Set<number>();
  const lastSetIndex = new Map<string, number>();
  let lastSelectionIndex = -1;

  for (let i = 0; i < mutations.length; i++) {
    const m = mutations[i];
    if (!m || typeof m !== 'object') continue;
    const op = String(m.op || '');
    if (op === 'create' && typeof m.id === 'number' && Number.isFinite(m.id)) {
      createById.set(m.id, m);
    } else if (op === 'set' && typeof m.id === 'number' && Number.isFinite(m.id) && typeof m.prop === 'string') {
      lastSetIndex.set(`${m.id}\0${m.prop.toLowerCase()}`, i);
    } else if (op === 'selection' || op === 'select') {
      lastSelectionIndex = i;
    }
  }

  for (const m of mutations) {
    if (!m || typeof m !== 'object') continue;
    if (m.op === 'delete' && typeof m.id === 'number' && createById.has(m.id)) {
      deletedInSameExec.add(m.id);
    }
  }

  const emittedCreates = new Set<number>();
  const deferredForId = new Map<number, Array<Record<string, unknown>>>();
  const ordered: Array<Record<string, unknown>> = [];
  let deferredSelection: Record<string, unknown> | null = null;

  for (let i = 0; i < mutations.length; i++) {
    const m = mutations[i];
    if (!m || typeof m !== 'object') continue;
    const op = String(m.op || '');
    const id = typeof m.id === 'number' && Number.isFinite(m.id) ? m.id : null;

    if (id !== null && deletedInSameExec.has(id) && (op === 'create' || op === 'set' || op === 'delete')) {
      continue;
    }

    if (op === 'selection' || op === 'select') {
      if (i !== lastSelectionIndex) continue;
      if (Array.isArray(m.ids) && deletedInSameExec.size > 0) {
        const filteredIds = m.ids.filter(
          (sid) => typeof sid !== 'number' || !deletedInSameExec.has(sid)
        );
        deferredSelection = { ...m, ids: filteredIds };
      } else {
        deferredSelection = m;
      }
      continue;
    }

    if (op === 'create' && id !== null) {
      ordered.push(m);
      emittedCreates.add(id);
      const pending = deferredForId.get(id);
      if (pending) {
        for (const pm of pending) ordered.push(pm);
        deferredForId.delete(id);
      }
      continue;
    }

    if (op === 'set' && id !== null && typeof m.prop === 'string') {
      const propKey = m.prop.toLowerCase();
      const setKey = `${id}\0${propKey}`;
      if (lastSetIndex.get(setKey) !== i) {
        continue;
      }
      if (createById.has(id)) {
        const createMut = createById.get(id)!;
        const inlineField = CREATE_INLINE_PROP_MAP[propKey];
        if (inlineField && createMut[inlineField] !== undefined) {
          continue;
        }
        if (!emittedCreates.has(id)) {
          const list = deferredForId.get(id) ?? [];
          list.push(m);
          deferredForId.set(id, list);
          continue;
        }
      }
    }

    if (op === 'delete' && id !== null && createById.has(id) && !emittedCreates.has(id)) {
      const list = deferredForId.get(id) ?? [];
      list.push(m);
      deferredForId.set(id, list);
      continue;
    }

    ordered.push(m);
  }

  for (const pending of deferredForId.values()) {
    for (const pm of pending) ordered.push(pm);
  }
  if (deferredSelection) {
    ordered.push(deferredSelection);
  }
  return ordered;
}

export function parseExecResult(raw: string): StudioLuauExecResult {
  let parsed: Partial<StudioLuauExecResult>;
  try {
    parsed = JSON.parse(raw) as Partial<StudioLuauExecResult>;
  } catch (err) {
    const msg = err instanceof Error ? err.message : String(err);
    return emptyExecResult(`Failed to parse Luau VM result JSON: ${msg}`);
  }
  const ok = Boolean(parsed.ok);
  const steps = Number.isFinite(Number(parsed.steps)) ? Number(parsed.steps) : 0;
  const output: StudioLuauOutputEntry[] = Array.isArray(parsed.output)
    ? parsed.output
        .filter((e): e is Record<string, unknown> => Boolean(e && typeof e === 'object'))
        .map((e) => {
          const rawLvl = String(e.level || 'print').toLowerCase();
          const level: 'print' | 'warn' | 'error' =
            rawLvl === 'warn' || rawLvl === 'warning'
              ? 'warn'
              : rawLvl === 'error'
                ? 'error'
                : 'print';
          return { level, text: String(e.text ?? '') };
        })
    : [];
  const rawMutations = Array.isArray(parsed.mutations)
    ? parsed.mutations.filter((m): m is Record<string, unknown> => Boolean(m && typeof m === 'object'))
    : [];
  const mutations = normalizeMutations(rawMutations);
  const adornments = Array.isArray(parsed.adornments)
    ? parsed.adornments.filter((a): a is Record<string, unknown> => Boolean(a && typeof a === 'object'))
    : [];
  const result: StudioLuauExecResult = {
    ok,
    steps,
    output,
    mutations,
    adornments,
  };
  if (parsed.error) {
    const errStr = String(parsed.error);
    result.error = errStr;
    result.errorKind = classifyLuauError(errStr, steps);
    const loc = errStr.match(/^([^:\n]*):(\d+):/);
    if (loc) {
      if (loc[1]) result.errorSource = loc[1];
      const lineNum = Number(loc[2]);
      if (Number.isFinite(lineNum) && lineNum > 0) {
        result.errorLine = lineNum;
      }
    }
  }
  return result;
}

function formatPropValueForDomOp(val: unknown): string {
  if (typeof val === 'string') return val;
  try {
    return JSON.stringify(val);
  } catch {
    return String(val);
  }
}

export async function bootLuauVmBridge(
  moduleUrl = STUDIO_LUAU_WASM_URL
): Promise<LuauVmBridgeHandle> {
  let lastAdornments: Array<Record<string, unknown>> = [];
  let loadedMod: StudioLuauWasmModule | null = null;
  let inExec = false;

  const trackedInstances = new Map<number, Record<string, unknown>>();
  const trackedServices = new Set<string>([
    'Workspace',
    'Players',
    'Lighting',
    'ReplicatedStorage',
    'ServerStorage',
    'ServerScriptService',
    'StarterGui',
    'StarterPack',
    'RunService',
    'TweenService',
    'CollectionService',
    'HttpService',
    'SoundService',
    'Debris',
    'Selection',
    'ChangeHistoryService',
    'DraggerService',
  ]);
  const outputLines: string[] = [];

  const stats: LuauVmBridgeStats = {
    execCount: 0,
    errorCount: 0,
    totalSteps: 0,
    lastSteps: 0,
    lastError: '',
    outputLines: 0,
    instanceCount: 0,
    serviceCount: trackedServices.size,
    domOpCount: 0,
    stepBudget: STUDIO_LUAU_STEP_BUDGET,
    memLimitBytes: STUDIO_LUAU_MEM_LIMIT_BYTES,
  };

  const pushDomOp = (op: LuauVmDomOp): void => {
    handle.domOps.push(op);
    if (handle.domOps.length > MAX_DOM_OPS) {
      handle.domOps.splice(0, handle.domOps.length - MAX_DOM_OPS);
    }
    stats.domOpCount = handle.domOps.length;
  };

  const pushOutputLine = (entry: StudioLuauOutputEntry): void => {
    const formatted =
      entry.level === 'warn'
        ? `[warn] ${entry.text}`
        : entry.level === 'error'
          ? `[error] ${entry.text}`
          : entry.text;
    outputLines.push(formatted);
    if (outputLines.length > MAX_OUTPUT_LINES) {
      outputLines.splice(0, outputLines.length - MAX_OUTPUT_LINES);
    }
    stats.outputLines = outputLines.length;
  };

  const syncStatsAndCounts = (): void => {
    stats.instanceCount = trackedInstances.size;
    stats.serviceCount = trackedServices.size;
    stats.domOpCount = handle.domOps.length;
    stats.outputLines = outputLines.length;
    handle.nodeCount = trackedInstances.size + 1;
  };

  const recordMutations = (mutations: Array<Record<string, unknown>>): void => {
    for (const m of mutations) {
      const op = String(m.op || '');
      const id = typeof m.id === 'number' && Number.isFinite(m.id) ? m.id : undefined;
      if (op === 'create' && id !== undefined) {
        const className = typeof m.className === 'string' ? m.className : 'Part';
        const name = typeof m.name === 'string' && m.name ? m.name : className;
        const parentId = typeof m.parentId === 'number' ? m.parentId : 0;
        trackedInstances.set(id, { ...m, id, className, name, parentId });
        pushDomOp({ op: 'createInstance', id, parentId, className, name });
      } else if (op === 'set' && id !== undefined) {
        const prop = typeof m.prop === 'string' ? m.prop : '';
        const existing = trackedInstances.get(id) ?? { id, name: typeof m.name === 'string' ? m.name : '' };
        if (prop) existing[prop] = m.value;
        trackedInstances.set(id, existing);
        if (prop === 'Parent') {
          const parentVal = m.value as Record<string, unknown> | null | undefined;
          const parentId =
            parentVal && typeof parentVal === 'object' && typeof parentVal.id === 'number'
              ? parentVal.id
              : 0;
          pushDomOp({ op: 'setParent', id, parentId });
        } else if (prop) {
          pushDomOp({ op: 'setProp', id, key: prop, value: formatPropValueForDomOp(m.value) });
        }
      } else if (op === 'delete' && id !== undefined) {
        trackedInstances.delete(id);
        pushDomOp({ op: 'methodCall', id, method: 'Destroy' });
      }
    }
    syncStatsAndCounts();
  };

  const extractReferencedServices = (code: string): void => {
    if (!code.includes('GetService')) return;
    // Strip Luau block comments (--[[ ... ]]) and single-line comments (-- ...)
    // so commented-out GetService calls do not pollute trackedServices or domOps.
    const stripped = code
      .replace(/--\[=*\[[\s\S]*?\]=*\]/g, ' ')
      .replace(/--[^\n]*/g, ' ');
    const re = /GetService\s*\(\s*['"]([A-Za-z0-9_]+)['"]\s*\)/g;
    let match: RegExpExecArray | null;
    while ((match = re.exec(stripped)) !== null) {
      const svcName = match[1];
      if (svcName && !trackedServices.has(svcName)) {
        trackedServices.add(svcName);
        pushDomOp({ op: 'getService', name: svcName });
      }
    }
  };

  const perfNowSec = (): number => {
    if (typeof performance !== 'undefined' && typeof performance.now === 'function') {
      return performance.now() / 1000;
    }
    return Date.now() / 1000;
  };

  const execRaw = (mod: StudioLuauWasmModule, source: string): StudioLuauExecResult => {
    const raw = withUtf8Buffer(mod, source, MAX_SOURCE_BYTES, (inPtr, inLen) => {
      const outPtr = mod._hw_studio_luau_exec(inPtr, inLen);
      if (!outPtr) {
        throw new Error('hw_studio_luau_exec returned null');
      }
      try {
        return mod.UTF8ToString(outPtr);
      } finally {
        mod._hw_studio_luau_free_str(outPtr);
      }
    });
    return parseExecResult(raw);
  };

  const luaQuote = (s: string): string => JSON.stringify(String(s ?? ''));

  const syncHostClock = (mod: StudioLuauWasmModule): void => {
    const epochSec = Date.now() / 1000;
    const monoSec = perfNowSec();
    if (!Number.isFinite(epochSec) || !Number.isFinite(monoSec)) return;
    execRaw(mod, `if __hwSyncClock then __hwSyncClock(${epochSec}, ${monoSec}) end`);
  };

  const studioHandle: StudioLuauHandle = {
    ready: false,
    version: '',
    exec: (code: string): StudioLuauExecResult => {
      if (!loadedMod || !studioHandle.ready) {
        return emptyExecResult(studioHandle.error || 'Studio Luau VM is not ready');
      }
      if (inExec) {
        return emptyExecResult('Re-entrant Studio Luau execution is not permitted');
      }
      const source = typeof code === 'string' ? code : String(code ?? '');
      inExec = true;
      try {
        extractReferencedServices(source);
        syncHostClock(loadedMod);
        const res = execRaw(loadedMod, source);
        if (res.ok) {
          const flushed = execRaw(loadedMod, 'if __hwFlushDeferred then __hwFlushDeferred() end');
          res.steps += flushed.steps;
          if (flushed.output.length > 0) {
            res.output.push(...flushed.output);
          }
          if (flushed.mutations.length > 0) {
            res.mutations = normalizeMutations([...res.mutations, ...flushed.mutations]);
          }
          if (flushed.adornments.length > 0) {
            res.adornments = flushed.adornments;
          }
          if (!flushed.ok && flushed.error) {
            res.ok = false;
            res.error = flushed.error;
            if (flushed.errorKind) res.errorKind = flushed.errorKind;
            if (flushed.errorSource) res.errorSource = flushed.errorSource;
            if (flushed.errorLine !== undefined) res.errorLine = flushed.errorLine;
          }
        }
        lastAdornments = res.adornments;
        stats.execCount += 1;
        stats.lastSteps = res.steps;
        stats.totalSteps += res.steps;
        handle.steps = stats.totalSteps;
        if (!res.ok) {
          stats.errorCount += 1;
          stats.lastError = res.error || 'Unknown Luau error';
        } else {
          stats.lastError = '';
        }
        for (const entry of res.output) {
          pushOutputLine(entry);
        }
        recordMutations(res.mutations);
        return res;
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        stats.execCount += 1;
        stats.errorCount += 1;
        stats.lastError = msg;
        const res = emptyExecResult(msg);
        for (const entry of res.output) {
          pushOutputLine(entry);
        }
        syncStatsAndCounts();
        return res;
      } finally {
        inExec = false;
      }
    },
    execScript: (name: string, code: string, className = 'Script'): StudioLuauExecResult => {
      const scriptName = typeof name === 'string' && name.trim() ? name.trim() : 'Script';
      const scriptClass = typeof className === 'string' && className.trim() ? className.trim() : 'Script';
      if (loadedMod && studioHandle.ready && !inExec) {
        try {
          execRaw(
            loadedMod,
            `if type(script) == 'table' then script.Name = ${luaQuote(scriptName)}; script.ClassName = ${luaQuote(scriptClass)} end`
          );
        } catch {
          // Best-effort script metadata binding
        }
      }
      const res = studioHandle.exec(code);
      if (!res.ok && res.error) {
        if (!res.errorSource || res.errorSource === 'script') {
          res.errorSource = scriptName;
        }
        res.error = res.error.replace(/^(?:script)?:/, `${scriptName}:`);
        stats.lastError = res.error;
        for (const entry of res.output) {
          if (entry.level === 'error') {
            entry.text = entry.text.replace(/^(?:script)?:/, `${scriptName}:`);
          }
        }
      }
      return res;
    },
    registerModule: (name: string, source: string): StudioLuauExecResult => {
      const modName = typeof name === 'string' && name.trim() ? name.trim() : 'ModuleScript';
      const body = typeof source === 'string' ? source : String(source ?? '');
      const wrapped = `__hwRegisterModule(${luaQuote(modName)}, function()\n${body}\nend)`;
      return studioHandle.exec(wrapped);
    },
    setPlayState: (running: boolean, isClient = false): void => {
      if (!loadedMod || !studioHandle.ready || inExec) return;
      try {
        execRaw(
          loadedMod,
          `if __hwSetPlayState then __hwSetPlayState(${running ? 'true' : 'false'}, ${isClient ? 'true' : 'false'}) end`
        );
      } catch {
        // Ignore transient state sync errors
      }
    },
    step: (dt = 1 / 60): StudioLuauExecResult => {
      if (!loadedMod || !studioHandle.ready) {
        return emptyExecResult(studioHandle.error || 'Studio Luau VM is not ready');
      }
      if (inExec) {
        return emptyExecResult('Re-entrant Studio Luau step is not permitted');
      }
      const stepDt = typeof dt === 'number' && Number.isFinite(dt) && dt >= 0 ? dt : 1 / 60;
      inExec = true;
      try {
        syncHostClock(loadedMod);
        let res: StudioLuauExecResult;
        if (typeof loadedMod._hw_studio_luau_step === 'function') {
          const outPtr = loadedMod._hw_studio_luau_step(stepDt);
          if (!outPtr) {
            throw new Error('hw_studio_luau_step returned null');
          }
          let raw: string;
          try {
            raw = loadedMod.UTF8ToString(outPtr);
          } finally {
            loadedMod._hw_studio_luau_free_str(outPtr);
          }
          res = parseExecResult(raw);
        } else {
          res = execRaw(loadedMod, `if __hwStep then __hwStep(${stepDt}) end`);
        }
        lastAdornments = res.adornments;
        stats.execCount += 1;
        stats.lastSteps = res.steps;
        stats.totalSteps += res.steps;
        handle.steps = stats.totalSteps;
        if (!res.ok) {
          stats.errorCount += 1;
          stats.lastError = res.error || 'Unknown Luau step error';
        }
        for (const entry of res.output) {
          pushOutputLine(entry);
        }
        recordMutations(res.mutations);
        return res;
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        stats.errorCount += 1;
        stats.lastError = msg;
        return emptyExecResult(msg);
      } finally {
        inExec = false;
      }
    },
    syncScene: (scene: StudioLuauScenePayload): void => {
      if (!loadedMod || !studioHandle.ready || inExec || !scene || typeof scene !== 'object') return;
      try {
        const normalized = normalizeScenePayload(scene);
        const parts = normalized.parts as Array<Record<string, unknown>>;
        for (const p of parts) {
          if (typeof p.id === 'number') {
            const cls =
              typeof p.className === 'string' && p.className.length > 0 ? p.className : 'Part';
            trackedInstances.set(p.id, { ...p, className: cls });
          }
        }
        syncStatsAndCounts();
        const json = JSON.stringify(normalized);
        withUtf8Buffer(loadedMod, json, MAX_SCENE_JSON_BYTES, (inPtr, inLen) => {
          loadedMod!._hw_studio_luau_sync_scene(inPtr, inLen);
        });
        execRaw(loadedMod, 'if __hwNormalizeSyncedParts then __hwNormalizeSyncedParts() end');
      } catch {
        // Ignore transient serialization or sync errors so UI callers stay responsive.
      }
    },
    getAdornments: (): Array<Record<string, unknown>> => lastAdornments.slice(),
    reset: (): void => {
      if (loadedMod && studioHandle.ready && !inExec) {
        try {
          execRaw(loadedMod, 'if __hwResetRuntime then __hwResetRuntime() end');
        } catch {
          // Best-effort reset
        }
      }
      lastAdornments = [];
      outputLines.length = 0;
      handle.domOps.length = 0;
      trackedInstances.clear();
      stats.lastError = '';
      syncStatsAndCounts();
    },
    clearOutput: (): void => {
      outputLines.length = 0;
      stats.outputLines = 0;
    },
    getStats: (): LuauVmBridgeStats => ({ ...stats }),
  };

  const handle: LuauVmBridgeHandle = {
    liftVersion: '',
    vmVersion: '',
    moduleUrl,
    stats,
    ok: false,
    steps: 0,
    domOps: [],
    nodeCount: 0,
    evalSource: (source: string): StudioLuauExecResult => studioHandle.exec(source),
    step: (dt?: number): StudioLuauExecResult => studioHandle.step!(dt),
    reset: (): void => {
      studioHandle.reset?.();
    },
    getInstances: (): Array<Record<string, unknown>> => Array.from(trackedInstances.values()),
    getServices: (): string[] => Array.from(trackedServices).sort(),
    getOutput: (): string[] => outputLines.slice(),
    clearOutput: (): void => {
      studioHandle.clearOutput?.();
    },
  };

  if (typeof window !== 'undefined') {
    window.__studioLuau = studioHandle;
    window.__luauVm = handle;
  }

  try {
    // Load the Emscripten ES6 glue from the directory of moduleUrl (defaulting to
    // /studio-wasm/studio_luau.js) at runtime so Astro/Vite does not bundle it.
    const slashIdx = moduleUrl.lastIndexOf('/');
    const wasmDir = slashIdx >= 0 ? moduleUrl.slice(0, slashIdx + 1) : '/studio-wasm/';
    const jsUrl = moduleUrl.endsWith('.wasm')
      ? moduleUrl.slice(0, -5) + '.js'
      : STUDIO_LUAU_JS_URL;
    const modFactory = (await import(/* @vite-ignore */ jsUrl)).default as (
      opts?: Record<string, unknown>
    ) => Promise<StudioLuauWasmModule>;
    const mod = await modFactory({
      locateFile: (p: string) => wasmDir + p,
    });

    const initRc = mod._hw_studio_luau_init();
    const versionPtr = mod._hw_studio_luau_version();
    const version = versionPtr ? mod.UTF8ToString(versionPtr) : '';

    studioHandle.version = version;
    handle.vmVersion = version;
    handle.liftVersion = version;

    if (initRc !== 0) {
      const errMsg = `hw_studio_luau_init failed with code ${initRc}`;
      studioHandle.error = errMsg;
      handle.error = errMsg;
      stats.lastError = errMsg;
      return handle;
    }

    const bootRes = execRaw(mod, STUDIO_ROBLOX_PARITY_BOOTSTRAP);
    if (!bootRes.ok) {
      const errMsg = `Studio Luau parity bootstrap failed: ${bootRes.error || 'unknown error'}`;
      studioHandle.error = errMsg;
      handle.error = errMsg;
      stats.lastError = errMsg;
      return handle;
    }
    syncHostClock(mod);

    loadedMod = mod;
    studioHandle.ready = true;
    handle.ok = true;

    const root = getOrCreateHostRoot();
    if (root) {
      root.setAttribute('data-luau-version', version);
      handle.nodeCount = root.querySelectorAll('[data-luau-vm="1"]').length + 1;
    } else {
      handle.nodeCount = 1;
    }
    syncStatsAndCounts();
  } catch (err) {
    const msg = err instanceof Error ? err.message : String(err);
    studioHandle.error = msg;
    handle.error = msg;
    stats.lastError = msg;
  }

  return handle;
}
