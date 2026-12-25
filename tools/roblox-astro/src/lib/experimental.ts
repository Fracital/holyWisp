/**
 * Runtime feature flag controller.
 *
 * Modern player and Studio capabilities are enabled by default. Pass
 * `?experimental=0` (or store `0` in localStorage) to explicitly disable them.
 */

export interface ExperimentalBuildConfig {
  readonly enabled: boolean;
  readonly version: string;
  readonly channel: 'standard' | 'experimental';
  readonly source: 'default' | 'build' | 'query' | 'storage';
}

declare global {
  interface Window {
    __ROBLOX_EXPERIMENTAL__?: boolean;
    __ROBLOX_EXPERIMENTAL_CONFIG__?: ExperimentalBuildConfig;
  }
}

const STORAGE_KEY = 'rbx-experimental-player';
const QUERY_PARAM = 'experimental';

function getBuildVersion(): string {
  const env = import.meta.env as Record<string, string | boolean | undefined>;
  const raw = env.PUBLIC_ROBLOX_EXPERIMENTAL_VERSION;
  return typeof raw === 'string' ? raw.trim() : '';
}

function readStoredOptIn(): boolean | null {
  try {
    const val = window.localStorage.getItem(STORAGE_KEY);
    if (val === '1') return true;
    if (val === '0') return false;
  } catch {
    // Storage unavailable (private browsing / restricted context).
  }
  return null;
}

function writeStoredOptIn(enabled: boolean): void {
  try {
    window.localStorage.setItem(STORAGE_KEY, enabled ? '1' : '0');
  } catch {
    // Ignore storage write failures.
  }
}

function readQueryOptIn(): boolean | null {
  try {
    const params = new URLSearchParams(window.location.search);
    if (!params.has(QUERY_PARAM)) return null;
    const raw = (params.get(QUERY_PARAM) ?? '').trim().toLowerCase();
    if (raw === '0' || raw === 'false' || raw === 'off') return false;
    if (raw === '' || raw === '1' || raw === 'true' || raw === 'on') return true;
  } catch {
    // Ignore malformed search strings.
  }
  return null;
}

export function resolveExperimentalConfig(): ExperimentalBuildConfig {
  const version = getBuildVersion();

  const queryChoice = readQueryOptIn();
  if (queryChoice !== null) {
    writeStoredOptIn(queryChoice);
    return {
      enabled: queryChoice,
      version,
      channel: 'standard',
      source: 'query',
    };
  }

  const storedChoice = readStoredOptIn();
  if (storedChoice !== null) {
    return {
      enabled: storedChoice,
      version,
      channel: 'standard',
      source: 'storage',
    };
  }

  if (window.__ROBLOX_EXPERIMENTAL__ === false) {
    return {
      enabled: false,
      version,
      channel: 'standard',
      source: 'build',
    };
  }

  return {
    enabled: true,
    version,
    channel: 'standard',
    source: 'default',
  };
}

export function isExperimentalEnabled(): boolean {
  if (typeof window.__ROBLOX_EXPERIMENTAL__ === 'boolean') {
    return window.__ROBLOX_EXPERIMENTAL__;
  }
  return resolveExperimentalConfig().enabled;
}

export function setExperimentalOptIn(enabled: boolean): void {
  writeStoredOptIn(enabled);
  const config: ExperimentalBuildConfig = {
    enabled,
    version: enabled ? getBuildVersion() : '',
    channel: 'standard',
    source: 'storage',
  };
  window.__ROBLOX_EXPERIMENTAL__ = config.enabled;
  window.__ROBLOX_EXPERIMENTAL_CONFIG__ = config;
  document.documentElement.dataset.experimental = config.enabled ? '1' : '0';
}

export function initExperimentalBanner(): ExperimentalBuildConfig {
  const config = resolveExperimentalConfig();
  window.__ROBLOX_EXPERIMENTAL__ = config.enabled;
  window.__ROBLOX_EXPERIMENTAL_CONFIG__ = config;
  document.documentElement.dataset.experimental = config.enabled ? '1' : '0';
  return config;
}
