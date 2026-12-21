/**
 * Experimental preview build flag and banner controller.
 *
 * The default player on roblox.in.net is ALWAYS the known-good standard
 * player. Opting into the experimental preview requires either:
 *   - an explicit build-time flag (PUBLIC_ROBLOX_EXPERIMENTAL=1) on an
 *     experimental preview artifact, or
 *   - an explicit user opt-in via URL query (?experimental=1) or saved
 *     preference in localStorage.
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

function parseTruthyFlag(value: string | boolean | undefined): boolean {
  if (typeof value === 'boolean') return value;
  if (typeof value !== 'string') return false;
  const normalized = value.trim().toLowerCase();
  return normalized === '1' || normalized === 'true' || normalized === 'on';
}

function getBuildFlag(): boolean {
  const env = import.meta.env as Record<string, string | boolean | undefined>;
  return parseTruthyFlag(env.PUBLIC_ROBLOX_EXPERIMENTAL);
}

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
    if (enabled) {
      window.localStorage.setItem(STORAGE_KEY, '1');
    } else {
      window.localStorage.removeItem(STORAGE_KEY);
    }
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
      channel: queryChoice ? 'experimental' : 'standard',
      source: 'query',
    };
  }

  const storedChoice = readStoredOptIn();
  if (storedChoice === true) {
    return {
      enabled: true,
      version,
      channel: 'experimental',
      source: 'storage',
    };
  }

  if (getBuildFlag() || window.__ROBLOX_EXPERIMENTAL__ === true) {
    return {
      enabled: true,
      version,
      channel: 'experimental',
      source: 'build',
    };
  }

  return {
    enabled: false,
    version: '',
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
    channel: enabled ? 'experimental' : 'standard',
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

  const banner = document.getElementById('rbx-experimental-banner');
  if (!banner) return config;

  if (!config.enabled) {
    banner.hidden = true;
    return config;
  }

  const versionEl = document.getElementById('rbx-experimental-version');
  if (versionEl) {
    if (config.version) {
      versionEl.textContent = config.version;
      versionEl.hidden = false;
    } else {
      versionEl.textContent = '';
      versionEl.hidden = true;
    }
  }

  banner.hidden = false;

  const disableBtn = document.getElementById('rbx-experimental-disable');
  if (disableBtn) {
    disableBtn.addEventListener('click', () => {
      setExperimentalOptIn(false);
      banner.hidden = true;
      try {
        const url = new URL(window.location.href);
        url.searchParams.delete(QUERY_PARAM);
        window.location.assign(url.toString());
      } catch {
        window.location.reload();
      }
    });
  }

  return config;
}
