/**
 * KrunkNative HTML/TS Studio UI entrypoint.
 *
 * Mounts studio-shell.html, wires declarative bindings, connects real
 * roblox.in.net API endpoints (auth, OAuth, places, groups, thumbnails,
 * toolbox), and bridges actions/panels to studio_decomp.wasm / vibeDOS.
 */

import shellHtml from './studio-shell.html?raw';
import './studio-shell.css';
import { StudioApiClient, type StudioGame, type StudioGroupRole, type ToolboxItem } from './api';
import {
  createStore,
  mountBindings,
  studioStorageGet,
  studioStorageSet,
  type BindEngine,
} from './bindings';
import {
  RbxStudioGameStateType,
  StudioPluginManager,
  type RegisteredPlugin,
} from './plugins';

export interface StudioExplorerNode {
  path: string;
  name: string;
  className: string;
  indent: string;
}

export interface StudioOutputLine {
  ts: string;
  message: string;
  isError: boolean;
  isWarn: boolean;
}

export interface StudioUiState extends Record<string, unknown> {
  windowTitle: string;
  viewMode: 'start' | 'editor';
  startTab: 'new' | 'my-games' | 'group-games' | 'recent' | 'login';
  ribbonTab: 'HOME' | 'MODEL' | 'TEST' | 'VIEW' | 'PLUGINS';
  themeDark: boolean;
  fileMenuOpen: boolean;
  statusText: string;
  authMessage: string;
  gamesStatusMessage: string;
  groupStatusMessage: string;
  gamesEmpty: boolean;
  groupGamesEmpty: boolean;
  gameStateLabel: string;
  activePlaceLabel: string;
  toolboxQuery: string;
  commandText: string;
  user: {
    id: number;
    name: string;
    displayName: string;
    avatarUrl: string;
    authenticated: boolean;
    subtitle: string;
  };
  docks: {
    explorer: boolean;
    properties: boolean;
    toolbox: boolean;
    output: boolean;
    commandBar: boolean;
    plugins: boolean;
  };
  templates: Array<{ id: string; name: string; badge: string; description: string }>;
  myGames: Array<StudioGame & { visitsLabel: string }>;
  groups: StudioGroupRole[];
  groupGames: Array<StudioGame & { visitsLabel: string }>;
  recentPlaces: Array<{ placeId: string; name: string; source: string }>;
  toolboxItems: ToolboxItem[];
  explorerNodes: StudioExplorerNode[];
  selectedProperties: Array<{ key: string; value: string }>;
  outputLines: StudioOutputLine[];
  plugins: Array<RegisteredPlugin & { statusLabel: string }>;
}

const DEFAULT_TEMPLATES = [
  { id: 'baseplate', name: 'Baseplate', badge: 'BASE', description: 'Standard flat grid baseplate' },
  { id: 'classic-baseplate', name: 'Classic Baseplate', badge: '2016', description: 'Classic stud baseplate' },
  { id: 'flat-terrain', name: 'Flat Terrain', badge: 'VOXEL', description: 'Smooth voxel grass terrain' },
  { id: 'village', name: 'Village', badge: 'DEMO', description: 'Starter village architecture' },
  { id: 'obby', name: 'Obby', badge: 'GAME', description: 'Obstacle course starter' },
  { id: 'modern-city', name: 'Modern City', badge: 'CITY', description: 'Urban template layout' },
];

const DEFAULT_EXPLORER_NODES: StudioExplorerNode[] = [
  { path: 'game', name: 'DataModel', className: 'DataModel', indent: '' },
  { path: 'game.Workspace', name: 'Workspace', className: 'Workspace', indent: '  ' },
  { path: 'game.Workspace.Camera', name: 'Camera', className: 'Camera', indent: '    ' },
  { path: 'game.Workspace.Terrain', name: 'Terrain', className: 'Terrain', indent: '    ' },
  { path: 'game.Players', name: 'Players', className: 'Players', indent: '  ' },
  { path: 'game.Lighting', name: 'Lighting', className: 'Lighting', indent: '  ' },
  { path: 'game.ReplicatedStorage', name: 'ReplicatedStorage', className: 'ReplicatedStorage', indent: '  ' },
  { path: 'game.ServerScriptService', name: 'ServerScriptService', className: 'ServerScriptService', indent: '  ' },
  { path: 'game.StarterGui', name: 'StarterGui', className: 'StarterGui', indent: '  ' },
  { path: 'game.StarterPack', name: 'StarterPack', className: 'StarterPack', indent: '  ' },
];

function nowTs(): string {
  const d = new Date();
  return d.toTimeString().slice(0, 8);
}

export interface MountedStudioUi {
  api: StudioApiClient;
  plugins: StudioPluginManager;
  engine: BindEngine<StudioUiState>;
  log(message: string, level?: 'info' | 'warn' | 'error'): void;
  viewportSlot: HTMLElement | null;
  destroy(): void;
}

export function mountStudioUi(container: HTMLElement): MountedStudioUi {
  container.innerHTML = shellHtml;

  const api = new StudioApiClient();
  const savedTheme = studioStorageGet('theme');
  const savedRecentRaw = studioStorageGet('recentPlaces');
  let recentPlaces: Array<{ placeId: string; name: string; source: string }> = [];
  if (savedRecentRaw) {
    try {
      const parsed = JSON.parse(savedRecentRaw);
      if (Array.isArray(parsed)) recentPlaces = parsed;
    } catch {
      recentPlaces = [];
    }
  }

  const state: StudioUiState = {
    windowTitle: 'Roblox Studio',
    viewMode: 'start',
    startTab: 'new',
    ribbonTab: 'HOME',
    themeDark: savedTheme === 'dark',
    fileMenuOpen: false,
    statusText: 'Connecting to roblox.in.net...',
    authMessage: 'Sign in using the real OAuth2/OIDC endpoints on roblox.in.net.',
    gamesStatusMessage: 'Loading places...',
    groupStatusMessage: 'Select a group to load its places.',
    gamesEmpty: false,
    groupGamesEmpty: false,
    gameStateLabel: 'Edit',
    activePlaceLabel: '',
    toolboxQuery: '',
    commandText: '',
    user: {
      id: 0,
      name: 'Guest',
      displayName: 'Sign In',
      avatarUrl: '',
      authenticated: false,
      subtitle: 'Not signed in',
    },
    docks: {
      explorer: true,
      properties: true,
      toolbox: true,
      output: true,
      commandBar: true,
      plugins: false,
    },
    templates: DEFAULT_TEMPLATES,
    myGames: [],
    groups: [],
    groupGames: [],
    recentPlaces,
    toolboxItems: [],
    explorerNodes: DEFAULT_EXPLORER_NODES,
    selectedProperties: [
      { key: 'Name', value: 'Workspace' },
      { key: 'ClassName', value: 'Workspace' },
      { key: 'Parent', value: 'game' },
    ],
    outputLines: [],
    plugins: [],
  };

  const store = createStore(state);

  const syncPlugins = () => {
    store.set(
      'plugins',
      pluginManager.list().map((p) => ({
        ...p,
        statusLabel: p.enabled ? 'Enabled' : 'Disabled',
      })),
    );
  };

  const pluginManager = new StudioPluginManager(syncPlugins);

  const log = (message: string, level: 'info' | 'warn' | 'error' = 'info') => {
    const next = [
      ...store.getState().outputLines.slice(-199),
      {
        ts: nowTs(),
        message,
        isError: level === 'error',
        isWarn: level === 'warn',
      },
    ];
    store.set('outputLines', next);
  };

  const recordRecent = (placeId: string, name: string, source: string) => {
    const filtered = store.getState().recentPlaces.filter((r) => r.placeId !== placeId);
    const updated = [{ placeId, name, source }, ...filtered].slice(0, 12);
    store.set('recentPlaces', updated);
    studioStorageSet('recentPlaces', JSON.stringify(updated));
  };

  const refreshGames = async () => {
    const user = store.getState().user;
    if (!user.authenticated || user.id <= 0) {
      store.set('myGames', []);
      store.set('groups', []);
      store.set('groupGames', []);
      store.set('gamesEmpty', false);
      return;
    }

    store.set('statusText', 'Loading places...');
    try {
      const [games, groups] = await Promise.all([
        api.getUserGames(user.id),
        api.getUserGroups(user.id),
      ]);
      const iconMap = await api.getGameIcons(games.map((g) => g.id));
      const enriched = games.map((g) => ({
        ...g,
        iconUrl: iconMap.get(g.id) ?? g.iconUrl,
        visitsLabel: `${g.visits} visits`,
      }));
      store.set('myGames', enriched);
      store.set('groups', groups);
      store.set('gamesEmpty', enriched.length === 0);
      store.set('gamesStatusMessage', enriched.length === 0 ? 'No places returned for this user.' : '');
      store.set('statusText', `Loaded ${enriched.length} places`);
      log(`Loaded ${enriched.length} user places and ${groups.length} groups from roblox.in.net.`);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      store.set('gamesEmpty', true);
      store.set('gamesStatusMessage', msg);
      log(`Failed to load games: ${msg}`, 'error');
    }
  };

  const refreshSession = async () => {
    const user = await api.getAuthenticatedUser();
    let avatarUrl = '';
    if (user.authenticated && user.id > 0) {
      avatarUrl = await api.getUserAvatarHeadshot(user.id);
    }
    store.set('user', {
      id: user.id,
      name: user.name,
      displayName: user.displayName,
      avatarUrl,
      authenticated: user.authenticated,
      subtitle: user.authenticated ? `@${user.name} (ID ${user.id}, ${user.source})` : 'Not signed in',
    });
    store.set(
      'statusText',
      user.authenticated ? `Signed in as ${user.displayName}` : 'Not signed in',
    );
    store.set(
      'authMessage',
      user.authenticated
        ? `Authenticated via ${user.source}.`
        : 'Not authenticated. Click Sign In to open /oauth/v1/authorize.',
    );
    if (user.authenticated) {
      await refreshGames();
    }
  };

  const loadToolbox = async (keyword = '') => {
    try {
      const items = await api.searchToolbox(10, keyword, 24);
      store.set('toolboxItems', items);
      log(`Toolbox returned ${items.length} items${keyword ? ` for "${keyword}"` : ''}.`);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      log(`Toolbox request failed: ${msg}`, 'error');
    }
  };

  const engine = mountBindings(container, store, {
    toggleFileMenu() {
      store.set('fileMenuOpen', !store.getState().fileMenuOpen);
    },
    setRibbonTab(_ev, _el, arg) {
      if (arg === 'HOME' || arg === 'MODEL' || arg === 'TEST' || arg === 'VIEW' || arg === 'PLUGINS') {
        store.set('ribbonTab', arg);
        store.set('fileMenuOpen', false);
      }
    },
    setViewMode(_ev, _el, arg) {
      if (arg === 'start' || arg === 'editor') {
        store.set('viewMode', arg);
        store.set('fileMenuOpen', false);
      }
    },
    setStartTab(_ev, _el, arg) {
      if (
        arg === 'new' ||
        arg === 'my-games' ||
        arg === 'group-games' ||
        arg === 'recent' ||
        arg === 'login'
      ) {
        store.set('startTab', arg);
        store.set('fileMenuOpen', false);
      }
    },
    toggleAccountView() {
      store.set('viewMode', 'start');
      store.set('startTab', 'login');
      store.set('fileMenuOpen', false);
    },
    toggleTheme() {
      const next = !store.getState().themeDark;
      store.set('themeDark', next);
      studioStorageSet('theme', next ? 'dark' : 'light');
      store.set('fileMenuOpen', false);
    },
    toggleDock(_ev, _el, arg) {
      if (!arg) return;
      const docks = { ...store.getState().docks } as Record<string, boolean>;
      if (!(arg in docks)) return;
      docks[arg] = !docks[arg];
      store.set('docks', docks);
      window.__rbxStudioHost?.toggleDockPanel?.(arg, docks[arg]);
    },
    dispatchAction(_ev, _el, arg) {
      if (!arg) return;
      store.set('fileMenuOpen', false);
      if (arg === 'createPlugin') {
        pluginManager.createToolbar('builtin.rigbuilder', 'Rig Tools');
        log('Created toolbar "Rig Tools" for builtin.rigbuilder.');
        return;
      }
      window.__rbxStudioHost?.dispatchAction?.(arg);
      log(`Action dispatched: ${arg}`);
    },
    setGameState(_ev, _el, arg) {
      let stateEnum = RbxStudioGameStateType.Edit;
      let label = 'Edit';
      if (arg === 'PlayClient') {
        stateEnum = RbxStudioGameStateType.PlayClient;
        label = 'PlayClient';
      } else if (arg === 'PlayServer') {
        stateEnum = RbxStudioGameStateType.PlayServer;
        label = 'PlayServer';
      }
      store.set('gameStateLabel', label);
      window.__rbxStudioHost?.setGameState?.(stateEnum);
      log(`StudioGameStateType -> ${label}`);
    },
    openTemplate(_ev, _el, arg) {
      const tpl = store.getState().templates.find((t) => t.id === arg);
      const name = tpl?.name ?? (arg || 'Baseplate');
      store.set('windowTitle', `${name} - Roblox Studio`);
      store.set('activePlaceLabel', name);
      store.set('viewMode', 'editor');
      recordRecent(`template:${arg}`, name, 'Template');
      log(`Opened template: ${name}`);
    },
    openPlace(_ev, _el, arg) {
      const idNum = Number(String(arg ?? '').replace(/\D+/g, ''));
      const game =
        store.getState().myGames.find((g) => g.rootPlaceId === idNum) ??
        store.getState().groupGames.find((g) => g.rootPlaceId === idNum);
      const name = game?.name ?? `Place ${arg}`;
      store.set('windowTitle', `${name} - Roblox Studio`);
      store.set('activePlaceLabel', name);
      store.set('viewMode', 'editor');
      recordRecent(String(idNum || arg), name, game?.creatorType ?? 'Cloud');
      if (idNum > 0) {
        window.__rbxStudioHost?.openPlace?.(idNum, game?.creatorType ?? 'User', false);
      }
      log(`Opening place ${name} (${arg})`);
    },
    async selectGroup(_ev, _el, arg) {
      const groupId = Number(arg);
      if (!Number.isFinite(groupId) || groupId <= 0) return;
      try {
        const games = await api.getGroupGames(groupId);
        const iconMap = await api.getGameIcons(games.map((g) => g.id));
        const enriched = games.map((g) => ({
          ...g,
          iconUrl: iconMap.get(g.id) ?? g.iconUrl,
          visitsLabel: `${g.visits} visits`,
        }));
        store.set('groupGames', enriched);
        store.set('groupGamesEmpty', enriched.length === 0);
        store.set('groupStatusMessage', enriched.length === 0 ? 'No places in this group.' : '');
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        store.set('groupGamesEmpty', true);
        store.set('groupStatusMessage', msg);
      }
    },
    async refreshGames() {
      await refreshGames();
    },
    async refreshSession() {
      await refreshSession();
    },
    startOAuthLogin() {
      const url = api.buildOAuthAuthorizeUrl({
        state: String(Date.now()),
      });
      log(`Redirecting to OAuth authorize: ${url}`);
      window.location.href = url;
    },
    async studioLoginDirect() {
      try {
        const u = await api.studioLogin();
        log(`Studio session login succeeded for ${u.name} (${u.id}).`);
        await refreshSession();
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        store.set('authMessage', msg);
        log(`Studio login failed: ${msg}`, 'error');
      }
    },
    signOut() {
      store.set('user', {
        id: 0,
        name: 'Guest',
        displayName: 'Sign In',
        avatarUrl: '',
        authenticated: false,
        subtitle: 'Not signed in',
      });
      store.set('myGames', []);
      store.set('groups', []);
      store.set('groupGames', []);
      store.set('fileMenuOpen', false);
      store.set('authMessage', 'Signed out locally.');
      log('Signed out of Studio UI.');
    },
    async searchToolbox() {
      await loadToolbox(store.getState().toolboxQuery);
    },
    async onToolboxKey(ev) {
      if ((ev as KeyboardEvent).key === 'Enter') {
        await loadToolbox((ev.target as HTMLInputElement).value);
      }
    },
    insertToolboxItem(_ev, _el, arg) {
      const id = Number(arg);
      if (!Number.isFinite(id) || id <= 0) return;
      log(`Insert toolbox asset ${id}`);
      window.__rbxStudioHost?.executeLuau?.(
        `local m = game:GetObjects("rbxassetid://${id}") for _, o in ipairs(m) do o.Parent = workspace end`,
      );
    },
    selectExplorerNode(_ev, _el, arg) {
      const node = store.getState().explorerNodes.find((n) => n.path === arg);
      if (!node) return;
      store.set('selectedProperties', [
        { key: 'Name', value: node.name },
        { key: 'ClassName', value: node.className },
        { key: 'Path', value: node.path },
      ]);
    },
    clearOutput() {
      store.set('outputLines', []);
    },
    runCommand() {
      const cmd = store.getState().commandText.trim();
      if (!cmd) return;
      log(`> ${cmd}`);
      const res = window.__rbxStudioHost?.executeLuau?.(cmd);
      if (typeof res === 'string' && res.length > 0) {
        log(res);
      }
      store.set('commandText', '');
    },
    onCommandKey(ev) {
      if ((ev as KeyboardEvent).key === 'Enter') {
        const val = (ev.target as HTMLInputElement).value;
        store.set('commandText', val);
        engine.dispatch('runCommand', ev, ev.target as HTMLElement);
      }
    },
    togglePlugin(_ev, _el, arg) {
      if (!arg) return;
      const p = pluginManager.get(arg);
      if (!p) return;
      const nextEnabled = !p.enabled;
      pluginManager.setEnabled(arg, nextEnabled);
      log(`Plugin ${p.name} ${nextEnabled ? 'enabled' : 'disabled'}.`);
    },
  });

  syncPlugins();
  log('Studio HTML/TS UI mounted (KrunkNative declarative binding engine).');

  // Kick off live network hydration against roblox.in.net.
  void refreshSession();
  void loadToolbox('');

  return {
    api,
    plugins: pluginManager,
    engine,
    log,
    viewportSlot: container.querySelector<HTMLElement>('#rbx-studio-viewport-slot'),
    destroy() {
      engine.destroy();
    },
  };
}
