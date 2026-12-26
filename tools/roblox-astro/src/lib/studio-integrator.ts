// Headless data wiring for Roblox Studio 0.578 on https://roblox.int.eli.gift/studio.
// Mounts window.__studioApi from /data/api_summary.json + /data/explorer-tree.json
// without replacing or overlaying any DOM created by studio-wasm-ui.ts.

import { createStudioRuntime, type StudioRuntime } from './studio-runtime';
import { mountStudioApi, summaryToApiOptions } from './studio-api';

export interface StudioIntegratorHandle {
  runtime: StudioRuntime;
  ribbon: null;
  viewport: null;
  panels: null;
  menus: null;
  getStats(): {
    commandCount: number;
    luauVmNodes: number;
    sceneInstances: number;
    treeRoots: number;
    recoveredNodeCount: number;
    studioApiClasses: number;
    wiredModules: string[];
  };
  destroy(): void;
}

declare global {
  interface Window {
    __STUDIO_INTEGRATOR__?: StudioIntegratorHandle;
  }
}

export async function bootStudioIntegrator(): Promise<StudioIntegratorHandle> {
  const runtime = createStudioRuntime();
  const wiredModules: string[] = ['api-headless'];

  // Mount window.__studioApi from recovered /data/api_summary.json + /data/explorer-tree.json
  // in parallel so all 983 classes, 682 enums, and 16,089 RBXM instances live in one model.
  const ensureStudioApi = async (): Promise<void> => {
    try {
      const [summaryResp, treeResp] = await Promise.all([
        fetch('/data/api_summary.json'),
        fetch('/data/explorer-tree.json'),
      ]);
      if (!summaryResp.ok) {
        runtime.log('warning', `api_summary.json HTTP ${summaryResp.status}`, 'Integrator');
        return;
      }
      const summary = await summaryResp.json();
      let explorerTree: {
        node_count?: number;
        package_count?: number;
        nodes?: Array<{
          id: number;
          parentId: number | null;
          name: string;
          className: string;
          path: string;
          container?: string;
        }>;
      } | null = null;
      if (treeResp.ok) {
        explorerTree = await treeResp.json();
      } else {
        runtime.log('warning', `explorer-tree.json HTTP ${treeResp.status}`, 'Integrator');
      }
      const apiOpts = summaryToApiOptions(summary) as Record<string, unknown>;
      if (explorerTree) {
        apiOpts.explorerTree = explorerTree;
      }
      const api = mountStudioApi(apiOpts as Parameters<typeof mountStudioApi>[0]);
      const stats = api.getStats?.();
      runtime.state.studioApiClasses = stats?.classes ?? 0;
      runtime.log(
        'info',
        `Mounted window.__studioApi: ${stats?.classes ?? 0} classes, ${stats?.services ?? 0} services, ${stats?.instances ?? 0} instances`,
        'StudioApi'
      );
      window.dispatchEvent(new CustomEvent('studio-api-ready'));
      if (explorerTree && Array.isArray(explorerTree.nodes) && explorerTree.nodes.length > 0) {
        runtime.setRecoveredTree(explorerTree.nodes);
      }
    } catch (err) {
      runtime.log('warning', `studio-api mount failed: ${String(err)}`, 'Integrator');
    }
  };

  void ensureStudioApi();

  // Wait briefly for Luau VM bridge boot and refresh runtime state
  const pollVm = (attempt: number) => {
    const vmNodes = document.querySelectorAll('[data-luau-vm="1"]').length;
    runtime.state.luauVmNodes = vmNodes;
    if (vmNodes >= 3 || attempt >= 20) {
      runtime.syncFromWasm();
      return;
    }
    window.setTimeout(() => pollVm(attempt + 1), 250);
  };
  window.setTimeout(() => pollVm(0), 250);

  const handle: StudioIntegratorHandle = {
    runtime,
    ribbon: null,
    viewport: null,
    panels: null,
    menus: null,
    getStats: () => {
      runtime.syncFromWasm();
      const api = (window as unknown as { __studioApi?: { getStats?: () => { classes?: number } } }).__studioApi;
      return {
        commandCount: runtime.getCommandCount(),
        luauVmNodes: document.querySelectorAll('[data-luau-vm="1"]').length,
        sceneInstances: runtime.getScene().instances.length,
        treeRoots: runtime.getTree().length,
        recoveredNodeCount: runtime.getRecoveredNodeCount(),
        studioApiClasses: api?.getStats?.()?.classes ?? 0,
        wiredModules: wiredModules.slice(),
      };
    },
    destroy: () => {
      // Headless only; no injected DOM overlays to tear down.
    },
  };

  window.__STUDIO_INTEGRATOR__ = handle;
  return handle;
}
