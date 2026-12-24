/**
 * Studio Plugin Registry and Security Gate bridge.
 *
 * Mirrors the exact C11 structs, enums, and permission checks from:
 *   /home/dev/src/holyWisp/src/studio_decomp/plugins/plugins_types.h
 *   /home/dev/src/holyWisp/src/studio_decomp/plugins/plugin_security.c
 */

import { studioStorageGet, studioStorageSet } from './bindings';

/** RBX::Security::Permissions enum (plugin_security.c) */
export enum RbxSecurityPermission {
  None = 0,
  PluginSecurity = 1,
  LocalUserSecurity = 3,
  WritePlayerSecurity = 4,
  RobloxScriptSecurity = 5,
  RobloxSecurity = 6,
  NotAccessibleSecurity = 7,
}

/** RBX::StudioGameStateType enum (plugins_types.h) */
export enum RbxStudioGameStateType {
  Edit = 0,
  PlayClient = 1,
  PlayServer = 2,
  Null = 3,
}

export function securityPermissionName(perm: RbxSecurityPermission): string {
  switch (perm) {
    case RbxSecurityPermission.None:
      return 'None';
    case RbxSecurityPermission.PluginSecurity:
      return 'PluginSecurity';
    case RbxSecurityPermission.LocalUserSecurity:
      return 'LocalUserSecurity';
    case RbxSecurityPermission.WritePlayerSecurity:
      return 'WritePlayerSecurity';
    case RbxSecurityPermission.RobloxScriptSecurity:
      return 'RobloxScriptSecurity';
    case RbxSecurityPermission.RobloxSecurity:
      return 'RobloxSecurity';
    case RbxSecurityPermission.NotAccessibleSecurity:
      return 'NotAccessibleSecurity';
    default:
      return 'UnknownSecurity';
  }
}

/** Direct port of rbx_security_check_plugin_capability() in plugin_security.c */
export function checkPluginCapability(
  callerPerm: RbxSecurityPermission,
  requiredPerm: RbxSecurityPermission,
): boolean {
  if (requiredPerm === RbxSecurityPermission.None) return true;
  if (requiredPerm === RbxSecurityPermission.NotAccessibleSecurity) return false;
  if (
    callerPerm === RbxSecurityPermission.RobloxSecurity ||
    callerPerm === RbxSecurityPermission.RobloxScriptSecurity
  ) {
    return true;
  }
  if (requiredPerm === RbxSecurityPermission.PluginSecurity) {
    return (
      callerPerm === RbxSecurityPermission.PluginSecurity ||
      callerPerm === RbxSecurityPermission.LocalUserSecurity
    );
  }
  return callerPerm >= requiredPerm;
}

export interface StudioToolbarButton {
  id: string;
  label: string;
  tooltip: string;
  icon: string;
  active: boolean;
  onClick?: () => void;
}

export interface StudioToolbar {
  pluginId: string;
  name: string;
  buttons: StudioToolbarButton[];
}

export interface RegisteredPlugin {
  id: string;
  name: string;
  version: string;
  description: string;
  source: 'builtin' | 'ota' | 'cloud' | 'local';
  permission: RbxSecurityPermission;
  permissionName: string;
  enabled: boolean;
  activated: boolean;
  exclusiveMouse: boolean;
  toolbars: StudioToolbar[];
}

export interface StudioAbiHostBridge {
  dispatchAction?(actionName: string): boolean | void;
  setGameState?(state: RbxStudioGameStateType): void;
  openPlace?(placeId: number, creatorType: 'User' | 'Group', isTeamCreate?: boolean): void;
  openLocalFile?(filePath: string): void;
  executeLuau?(source: string): string | void;
  createToolbar?(pluginId: string, name: string): void;
  toggleDockPanel?(panelId: string, visible: boolean): void;
}

declare global {
  interface Window {
    __rbxStudioHost?: StudioAbiHostBridge;
  }
}

export class StudioPluginManager {
  private plugins = new Map<string, RegisteredPlugin>();
  private activePluginId: string | null = null;
  private onChange: () => void;

  constructor(onChange: () => void = () => {}) {
    this.onChange = onChange;
    this.registerBuiltinPlugins();
  }

  private registerBuiltinPlugins(): void {
    const builtins: Array<Omit<RegisteredPlugin, 'permissionName' | 'activated' | 'exclusiveMouse' | 'toolbars'>> = [
      {
        id: 'builtin.rigbuilder',
        name: 'Rig Builder',
        version: '0.578.0',
        description: 'BuiltInPlugins: Insert R6/R15 character rigs.',
        source: 'builtin',
        permission: RbxSecurityPermission.PluginSecurity,
        enabled: true,
      },
      {
        id: 'builtin.terraintools',
        name: 'Terrain Editor',
        version: '0.578.0',
        description: 'BuiltInPlugins: Sculpt, paint, and generate voxel terrain.',
        source: 'builtin',
        permission: RbxSecurityPermission.PluginSecurity,
        enabled: true,
      },
      {
        id: 'builtin.animationeditor',
        name: 'Animation Editor',
        version: '0.578.0',
        description: 'BuiltInPlugins: Keyframe rig animation timeline.',
        source: 'builtin',
        permission: RbxSecurityPermission.RobloxScriptSecurity,
        enabled: true,
      },
      {
        id: 'builtin.materialmanager',
        name: 'Material Manager',
        version: '0.578.0',
        description: 'BuiltInPlugins: PBR material variants and overrides.',
        source: 'builtin',
        permission: RbxSecurityPermission.PluginSecurity,
        enabled: true,
      },
    ];

    for (const p of builtins) {
      this.register(p);
    }
  }

  register(
    meta: Omit<RegisteredPlugin, 'permissionName' | 'activated' | 'exclusiveMouse' | 'toolbars'>,
  ): RegisteredPlugin {
    const savedEnabled = studioStorageGet(`plugin.${meta.id}.enabled`);
    const record: RegisteredPlugin = {
      ...meta,
      enabled: savedEnabled === null ? meta.enabled : savedEnabled === '1',
      permissionName: securityPermissionName(meta.permission),
      activated: false,
      exclusiveMouse: false,
      toolbars: [],
    };
    this.plugins.set(meta.id, record);
    this.onChange();
    return record;
  }

  list(): RegisteredPlugin[] {
    return Array.from(this.plugins.values());
  }

  get(pluginId: string): RegisteredPlugin | undefined {
    return this.plugins.get(pluginId);
  }

  setEnabled(pluginId: string, enabled: boolean): void {
    const p = this.plugins.get(pluginId);
    if (!p) return;
    p.enabled = enabled;
    if (!enabled && p.activated) {
      this.deactivate(pluginId);
    }
    studioStorageSet(`plugin.${pluginId}.enabled`, enabled ? '1' : '0');
    this.onChange();
  }

  /** Mirrors Plugin::Activate (0x015ca6a0) */
  activate(pluginId: string, exclusiveMouse = false): boolean {
    const p = this.plugins.get(pluginId);
    if (!p || !p.enabled) return false;
    if (!checkPluginCapability(p.permission, RbxSecurityPermission.PluginSecurity)) {
      return false;
    }
    if (this.activePluginId && this.activePluginId !== pluginId) {
      this.deactivate(this.activePluginId);
    }
    p.activated = true;
    p.exclusiveMouse = exclusiveMouse;
    this.activePluginId = pluginId;
    this.onChange();
    return true;
  }

  /** Mirrors Plugin::Deactivate (0x015cc250) */
  deactivate(pluginId: string): void {
    const p = this.plugins.get(pluginId);
    if (!p) return;
    p.activated = false;
    p.exclusiveMouse = false;
    if (this.activePluginId === pluginId) {
      this.activePluginId = null;
    }
    this.onChange();
  }

  /** Mirrors Plugin::CreateToolbar (0x015cb8d0) */
  createToolbar(pluginId: string, name: string): StudioToolbar | null {
    const p = this.plugins.get(pluginId);
    if (!p || !checkPluginCapability(p.permission, RbxSecurityPermission.PluginSecurity)) {
      return null;
    }
    const existing = p.toolbars.find((t) => t.name === name);
    if (existing) return existing;
    const tb: StudioToolbar = { pluginId, name, buttons: [] };
    p.toolbars.push(tb);
    window.__rbxStudioHost?.createToolbar?.(pluginId, name);
    this.onChange();
    return tb;
  }

  /** Mirrors Plugin::GetSetting (0x015d10c0) */
  getSetting(pluginId: string, key: string): unknown {
    const raw = studioStorageGet(`plugin.${pluginId}.setting.${key}`);
    if (raw === null) return undefined;
    try {
      return JSON.parse(raw);
    } catch {
      return raw;
    }
  }

  /** Mirrors Plugin::SetSetting (0x015d3a90) */
  setSetting(pluginId: string, key: string, value: unknown): void {
    studioStorageSet(`plugin.${pluginId}.setting.${key}`, JSON.stringify(value));
  }
}
