import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {
  createStudioApi,
  summaryToApiOptions,
  STANDARD_SERVICES,
  Vector3,
  Vector2,
  Vector3int16,
  CFrame,
  Color3,
  Color3uint8,
  UDim,
  UDim2,
  BrickColor,
  Ray,
  Rect,
  Region3,
  NumberRange,
  NumberSequence,
  ColorSequence,
  Faces,
  Axes,
  RBXScriptSignal,
} from './studio-api.ts';

const RECON_DIR = process.env.ROBLOX_STUDIO_RECON_DIR || '/home/dev/src/roblox-studio-recon';
const API_SUMMARY_PATH = path.join(RECON_DIR, 'Lua', 'Reflection', 'api_summary.json');
const EXPLORER_TREE_PATH = path.join(RECON_DIR, 'rebuild', 'explorer-tree.json');
const hasApiSummary = fs.existsSync(API_SUMMARY_PATH);
const summary = hasApiSummary ? JSON.parse(fs.readFileSync(API_SUMMARY_PATH, 'utf8')) : null;
const apiOpts = summary ? summaryToApiOptions(summary) : null;

test('loads full recovered reflection registry (983 classes, 682 enums, 4433 props)', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const stats = api.getStats();
  assert.equal(stats.classes, 983);
  assert.equal(Object.keys(api.Enums).length, 682);
  assert.equal(apiOpts.properties.length, 4433);
  assert.ok(stats.services >= 11);
  assert.ok(stats.instances > stats.services);
});

test('class lookup and superclass inheritance chain', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const chain = api.getInheritanceChain('Part');
  assert.equal(chain[0], 'Part');
  assert.ok(chain.includes('BasePart'));
  assert.ok(chain.includes('PVInstance'));
  assert.ok(chain.includes('Instance'));
  assert.equal(chain[chain.length - 1], 'Object');

  const part = api.newInstance('Part');
  assert.equal(api.isA(part, 'Part'), true);
  assert.equal(api.isA(part, 'BasePart'), true);
  assert.equal(api.isA(part, 'Instance'), true);
  assert.equal(api.isA(part, 'GuiObject'), false);
});

test('Instance.new applies real defaults from api_summary.json', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const part = api.newInstance('Part');
  assert.equal(api.getProperty(part, 'ClassName'), 'Part');
  assert.equal(api.getProperty(part, 'Name'), 'Part');
  assert.equal(api.getProperty(part, 'Shape').Name, 'Block');
  assert.equal(api.getProperty(part, 'Shape').EnumType, 'PartType');

  const frame = api.newInstance('Frame');
  assert.equal(api.getProperty(frame, 'Style').Name, 'Custom');
  assert.equal(api.getProperty(frame, 'Style').EnumType, 'FrameStyle');
});

test('property get/set round trip, coercion, and rejection across type categories', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const ws = api.getService('Workspace');
  const part = api.newInstance('Part', ws);

  // Primitive: bool
  assert.equal(api.setProperty(part, 'Anchored', true), true);
  assert.equal(api.getProperty(part, 'Anchored'), true);
  assert.equal(api.setProperty(part, 'Anchored', 'not-a-bool'), false);
  assert.equal(api.getProperty(part, 'Anchored'), true);
  assert.ok(api.getLastError()?.includes('boolean'));

  // Primitive: float / int / string
  assert.equal(api.setProperty(part, 'Transparency', 0.5), true);
  assert.equal(api.getProperty(part, 'Transparency'), 0.5);
  assert.equal(api.setProperty(part, 'Transparency', 'bad'), false);
  assert.equal(api.setProperty(part, 'Name', 'MyPart'), true);
  assert.equal(api.getProperty(part, 'Name'), 'MyPart');

  // Enum resolution by string, EnumItem, and number; invalid rejected
  assert.equal(api.setProperty(part, 'Shape', 'Ball'), true);
  assert.equal(api.getProperty(part, 'Shape').Name, 'Ball');
  assert.equal(api.setProperty(part, 'Shape', api.getEnumItem('PartType', 'Cylinder')), true);
  assert.equal(api.getProperty(part, 'Shape').Name, 'Cylinder');
  assert.equal(api.setProperty(part, 'Shape', 'NotARealShape'), false);
  assert.equal(api.getProperty(part, 'Shape').Name, 'Cylinder');

  // Vector3 (instance + plain object coercion + rejection)
  const pos = new Vector3(1, 2, 3);
  assert.equal(api.setProperty(part, 'Position', pos), true);
  assert.deepEqual(api.getProperty(part, 'Position'), pos);
  assert.equal(api.setProperty(part, 'Position', { x: 4, y: 5, z: 6 }), true);
  assert.equal(api.getProperty(part, 'Position').y, 5);
  assert.equal(api.setProperty(part, 'Position', 'invalid-vec'), false);

  // Color3 (instance + hex coercion)
  assert.equal(api.setProperty(part, 'Color', Color3.fromRGB(255, 128, 0)), true);
  assert.equal(api.getProperty(part, 'Color').ToHex(), 'ff8000');
  assert.equal(api.setProperty(part, 'Color', '#00ff00'), true);
  assert.equal(api.getProperty(part, 'Color').ToHex(), '00ff00');

  // BrickColor
  assert.equal(api.setProperty(part, 'BrickColor', 'Bright red'), true);
  assert.equal(api.getProperty(part, 'BrickColor').Number, 21);

  // CFrame
  const cf = CFrame.lookAt(new Vector3(0, 5, 10), new Vector3(0, 0, 0));
  assert.equal(api.setProperty(part, 'CFrame', cf), true);
  assert.equal(api.getProperty(part, 'CFrame').Position.z, 10);

  // Vector2 / UDim / UDim2 on Frame
  const frame = api.newInstance('Frame');
  assert.equal(api.setProperty(frame, 'AnchorPoint', new Vector2(0.5, 0.5)), true);
  assert.equal(api.getProperty(frame, 'AnchorPoint').x, 0.5);
  assert.equal(api.setProperty(frame, 'Size', UDim2.fromOffset(200, 100)), true);
  assert.equal(api.getProperty(frame, 'Size').X.Offset, 200);
  assert.equal(api.getProperty(frame, 'Size').Y.Offset, 100);

  // Class reference property
  assert.equal(api.setProperty(part, 'Parent', ws), true);
  assert.equal(api.getProperty(part, 'Parent'), ws);
  assert.equal(api.setProperty(part, 'Parent', 'not-an-instance'), false);

  // Read-only ClassName rejected
  assert.equal(api.setProperty(part, 'ClassName', 'Model'), false);
});

test('additional datatype constructors and invariants', () => {
  assert.equal(new Color3uint8(300, -5, 128).toString(), '255, 0, 128');
  assert.equal(new UDim(0.5, 12).toString(), '0.5, 12');
  assert.equal(new Vector3int16(40000, -40000, 7).toString(), '32767, -32768, 7');
  assert.equal(new Ray(Vector3.zero, new Vector3(0, 10, 0)).Unit.Direction.y, 1);
  assert.equal(new Rect(1, 2, 11, 22).Width, 10);
  assert.equal(new Region3(new Vector3(-5, -5, -5), new Vector3(5, 5, 5)).Size.x, 10);
  assert.equal(new NumberRange(2, 8).Max, 8);
  assert.equal(new NumberSequence([{ Time: 0, Value: 1, Envelope: 0 }]).Keypoints.length, 1);
  assert.equal(new ColorSequence([{ Time: 0, Value: Color3.new(1, 0, 0) }]).Keypoints.length, 1);
  assert.equal(new Faces(['Top', 'Front']).Top, true);
  assert.equal(new Axes(['X', 'Z']).Y, false);
});

test('CFrame and Vector3 math accuracy', () => {
  const a = new Vector3(1, 0, 0);
  const b = new Vector3(0, 1, 0);
  assert.deepEqual(a.Cross(b), new Vector3(0, 0, 1));
  assert.equal(a.Dot(b), 0);

  const cf = CFrame.new(10, 0, 0).ToWorldSpace(CFrame.Angles(0, Math.PI / 2, 0));
  const inv = cf.Inverse();
  const id = cf.ToWorldSpace(inv);
  assert.ok(id.Position.FuzzyEq(Vector3.zero, 1e-5));
  assert.ok(id.LookVector.FuzzyEq(new Vector3(0, 0, -1), 1e-5));

  const look = CFrame.LookAt(new Vector3(0, 0, 10), Vector3.zero);
  assert.ok(look.LookVector.FuzzyEq(new Vector3(0, 0, -1), 1e-5));

  const fm = CFrame.FromMatrix(Vector3.zero, Vector3.xAxis, Vector3.yAxis);
  assert.ok(fm.LookVector.FuzzyEq(new Vector3(0, 0, -1), 1e-5));
});

test('RBXScriptSignal Connect, Once, Disconnect, Wait and instance tree events', async (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const ws = api.getService('Workspace');

  const added = [];
  const disconnectAdded = api.connect(ws.events.ChildAdded, (args) => {
    added.push(args[0]);
  });

  const part = api.newInstance('Part', ws);
  assert.equal(added.length, 1);
  assert.equal(added[0], part);
  disconnectAdded();

  const part2 = api.newInstance('Part', ws);
  assert.equal(added.length, 1);
  assert.ok(part2.id !== part.id);

  // Changed signal
  const changed = [];
  part.events.Changed.Connect((prop) => changed.push(prop));
  api.setProperty(part, 'Name', 'RenamedPart');
  assert.deepEqual(changed, ['Name']);

  // Once & Wait
  const sig = new RBXScriptSignal('Custom');
  let onceCount = 0;
  sig.Once(() => onceCount++);
  const waited = sig.Wait();
  sig.Fire('payload-1');
  sig.Fire('payload-2');
  assert.equal(onceCount, 1);
  assert.equal(await waited, 'payload-1');

  // Path lookup and destroy
  assert.equal(api.getInstanceByPath('Workspace.RenamedPart'), part);
  assert.equal(api.getInstanceByPath('game.Workspace.RenamedPart'), part);
  api.destroy(part);
  assert.equal(api.getInstance(part.id), null);
  assert.equal(api.getInstanceByPath('Workspace.RenamedPart'), null);
});

test('service registry returns real objects for standard services in api_summary.json', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  let resolved = 0;
  for (const name of STANDARD_SERVICES) {
    if (!api.getClass(name)) continue;
    const svc = api.getService(name);
    assert.equal(svc.ClassName, name);
    assert.equal(api.getService(name), svc);
    resolved++;
  }
  assert.ok(resolved >= 30);
});

test('VM delegation hooks: createInstance, methodCall, wire-format coercion, events shape', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  const api = createStudioApi(apiOpts);
  const ws = api.getService('Workspace');

  // createInstance with numeric parentId
  const part = api.createInstance('Part', ws.id);
  assert.equal(part.Parent, ws);
  assert.equal(typeof part.events, 'object');
  assert.equal(typeof part.events.Changed.Connect, 'function');

  // Wire-format JSON objects
  assert.equal(
    api.setProperty(part, 'Position', { __rbxType: 'Vector3', x: 7, y: 8, z: 9 }),
    true
  );
  assert.deepEqual(api.getProperty(part, 'Position'), new Vector3(7, 8, 9));
  assert.equal(
    api.setProperty(part, 'Color', { __rbxType: 'Color3', r: 1, g: 0.5, b: 0 }),
    true
  );
  assert.equal(api.getProperty(part, 'Color').ToHex(), 'ff8000');
  assert.equal(
    api.setProperty(part, 'CFrame', {
      __rbxType: 'CFrame',
      components: [1, 2, 3, 1, 0, 0, 0, 1, 0, 0, 0, 1],
    }),
    true
  );
  assert.deepEqual(api.getProperty(part, 'CFrame').Position, new Vector3(1, 2, 3));
  // Malformed wire object rejected without throwing
  assert.equal(api.setProperty(part, 'Position', { __rbxType: 'Vector3', x: 'bad' }), false);

  // methodCall dispatch
  api.setProperty(part, 'Name', 'HookPart');
  assert.equal(api.methodCall(ws.id, 'FindFirstChild', ['HookPart']), part);
  assert.equal(api.methodCall(part.id, 'IsA', ['BasePart']), true);
  assert.equal(api.methodCall(part.id, 'GetFullName'), 'Workspace.HookPart');
  assert.ok(api.methodCall(ws.id, 'GetChildren').includes(part));
  assert.ok(api.methodCall(ws.id, 'GetDescendants').includes(part));

  const propSig = api.methodCall(part.id, 'GetPropertyChangedSignal', ['Name']);
  let fired = 0;
  const off = api.connect(propSig, () => fired++);
  api.setProperty(part, 'Name', 'HookPart2');
  assert.equal(fired, 1);
  off();

  api.methodCall(part.id, 'Destroy');
  assert.equal(api.getInstance(part.id), null);
});

test('loadExplorerTree loads all 16,089 recovered RBXM nodes with 0 skipped', (t) => {
  if (!apiOpts) return t.skip(`api_summary.json not present at ${API_SUMMARY_PATH}`);
  if (!fs.existsSync(EXPLORER_TREE_PATH)) {
    return t.skip(`explorer-tree.json not present at ${EXPLORER_TREE_PATH}`);
  }
  const tree = JSON.parse(fs.readFileSync(EXPLORER_TREE_PATH, 'utf8'));
  const api = createStudioApi({ ...apiOpts, explorerTree: tree });
  const stats = api.getStats();
  assert.equal(tree.nodes.length, 16089);
  assert.equal(stats.instances, 1 + 11 + 16089);
  assert.equal(stats.services, 11);
  assert.ok(api.getInstanceByPath('PropertiesPlugin'));
  assert.ok(api.getInstanceByPath('game.ServerCoreScripts'));
  assert.ok(api.getInstanceByPath('Toolbox'));
  assert.ok(api.getInstanceByPath('TerrainEditor'));
});
