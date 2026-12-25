// Integrates the four Studio UI modules (ribbon, viewport, panels, menus) into the
// existing Roblox Studio shell created by studio-wasm-ui.ts, backed by the shared
// StudioRuntime and keeping the Luau VM bridge (data-luau-vm="1") intact.

import { createStudioRuntime, type StudioRuntime } from './studio-runtime';
import { mountStudioRibbon, type StudioRibbonHandle } from './studio-ribbon';
import { mountStudioViewport, type StudioViewportHandle } from './studio-viewport';
import { mountStudioPanels } from './studio-panels';
import { mountStudioMenus } from './studio-menus';

export interface StudioIntegratorHandle {
  runtime: StudioRuntime;
  ribbon: StudioRibbonHandle | null;
  viewport: StudioViewportHandle | null;
  panels: { destroy(): void } | null;
  menus: {
    destroy(): void;
    openContextMenu(x: number, y: number, target: string): void;
    refresh(): void;
  } | null;
  getStats(): {
    commandCount: number;
    luauVmNodes: number;
    sceneInstances: number;
    treeRoots: number;
    wiredModules: string[];
  };
  destroy(): void;
}

declare global {
  interface Window {
    __STUDIO_INTEGRATOR__?: StudioIntegratorHandle;
  }
}

function getOrCreateChild(parent: HTMLElement, id: string, cls: string): HTMLElement {
  let el = document.getElementById(id);
  if (!el) {
    el = document.createElement('div');
    el.id = id;
    el.className = cls;
    parent.appendChild(el);
  }
  return el;
}

function waitForShell(timeoutMs = 15000): Promise<HTMLElement | null> {
  const existing = document.getElementById('studio-editor');
  if (existing) return Promise.resolve(existing);
  return new Promise((resolve) => {
    const start = performance.now();
    const obs = new MutationObserver(() => {
      const el = document.getElementById('studio-editor');
      if (el) {
        obs.disconnect();
        resolve(el);
      } else if (performance.now() - start > timeoutMs) {
        obs.disconnect();
        resolve(null);
      }
    });
    obs.observe(document.body, { childList: true, subtree: true });
    window.setTimeout(() => {
      obs.disconnect();
      resolve(document.getElementById('studio-editor'));
    }, timeoutMs);
  });
}

export async function bootStudioIntegrator(): Promise<StudioIntegratorHandle> {
  const runtime = createStudioRuntime();
  const wiredModules: string[] = [];
  let ribbon: StudioRibbonHandle | null = null;
  let viewport: StudioViewportHandle | null = null;
  let panels: { destroy(): void } | null = null;
  let menus: StudioIntegratorHandle['menus'] = null;
  let unsub: (() => void) | null = null;

  const editorEl = await waitForShell();
  if (!editorEl) {
    runtime.log('warning', 'studio-editor shell not found; running headless runtime', 'Integrator');
  } else {
    runtime.syncFromWasm();

    // 1. Mount Ribbon cleanly right before legacy #st-ribbon-body (which CSS hides)
    const ribbonBody = document.getElementById('st-ribbon-body');
    if (ribbonBody && ribbonBody.parentElement) {
      let ribbonHost = document.getElementById('st-integrated-ribbon-host');
      if (!ribbonHost) {
        ribbonHost = document.createElement('div');
        ribbonHost.id = 'st-integrated-ribbon-host';
        ribbonHost.className = 'st-integrated-ribbon-host';
        ribbonBody.parentElement.insertBefore(ribbonHost, ribbonBody);
      }
      try {
        ribbon = mountStudioRibbon(ribbonHost, {
          runCommand: (id: string, args?: unknown) => {
            runtime.runCommand(id, args);
            viewport?.refresh();
            ribbon?.refresh();
            menus?.refresh();
          },
          state: runtime.state,
        });
        wiredModules.push('ribbon');
      } catch (err) {
        runtime.log('error', `ribbon mount failed: ${String(err)}`, 'Integrator');
      }
    }

    // 2. Mount 3D Viewport overlay host inside the existing #st-viewport-wrap
    const viewportWrap = document.getElementById('st-viewport-wrap');
    if (viewportWrap) {
      const vpHost = getOrCreateChild(
        viewportWrap,
        'st-integrated-viewport-host',
        'st-integrated-viewport-host'
      );
      try {
        viewport = mountStudioViewport(vpHost, {
          getScene: () => runtime.getScene(),
          onSelect: (id: number) => {
            runtime.onSelect(id);
            ribbon?.refresh();
            menus?.refresh();
          },
          onTransform: (id: number, cf: unknown) => {
            runtime.onTransform(id, cf);
          },
          state: runtime.state,
        });
        wiredModules.push('viewport');
      } catch (err) {
        runtime.log('error', `viewport mount failed: ${String(err)}`, 'Integrator');
      }
    }

    // 3. Mount Panels (Explorer, Properties, Script Editor, Output) inside a docked host
    const workspaceEl = document.getElementById('st-workspace') || editorEl;
    const panelsHost = getOrCreateChild(
      workspaceEl,
      'st-integrated-panels-host',
      'st-integrated-panels-host'
    );
    try {
      panels = mountStudioPanels(panelsHost, {
        tree: runtime.getTree(),
        onSelect: (path: string) => {
          runtime.onSelect(path);
          const sel = runtime.getSelection();
          if (sel.length && viewport) {
            viewport.focus(sel[0].id);
          }
          ribbon?.refresh();
          menus?.refresh();
        },
        onRun: (source: string) => {
          runtime.onRunScript(source);
          runtime.runCommand('ScriptRun', source);
        },
        onContextMenu: (detail: { x: number; y: number; path: string }) => {
          menus?.openContextMenu(detail.x, detail.y, 'explorer');
        },
        onPropertyChange: (detail: { path: string; name: string; value: unknown }) => {
          runtime.log('info', `Property ${detail.name} = ${String(detail.value)}`, 'Properties');
          viewport?.refresh();
        },
      });
      wiredModules.push('panels');
    } catch (err) {
      runtime.log('error', `panels mount failed: ${String(err)}`, 'Integrator');
    }

    // 4. Mount Menus (Context menus, Command Bar, Toolbox, Game Settings)
    try {
      menus = mountStudioMenus({
        runCommand: (id: string, args?: unknown) => {
          runtime.runCommand(id, args);
          viewport?.refresh();
          ribbon?.refresh();
        },
        getSelection: () => runtime.getSelection(),
        getScript: (path: string) => runtime.getScript(path),
        listScripts: () => runtime.listScripts().map((s) => ({ path: s.path, name: s.name })),
        state: runtime.state,
      });
      wiredModules.push('menus');

      // Hook right-click context menus onto existing Studio regions
      const ctxMap: Array<[string, string]> = [
        ['st-explorer-tree', 'explorer'],
        ['st-properties-body', 'properties'],
        ['st-viewport-wrap', 'viewport'],
        ['st-integrated-panels-host', 'explorer'],
      ];
      for (const [elId, target] of ctxMap) {
        const el = document.getElementById(elId);
        if (el) {
          el.addEventListener('contextmenu', (ev) => {
            if (!menus) return;
            ev.preventDefault();
            menus.openContextMenu(ev.clientX, ev.clientY, target);
          });
        }
      }
    } catch (err) {
      runtime.log('error', `menus mount failed: ${String(err)}`, 'Integrator');
    }

    // Keep modules synchronized when runtime state changes
    unsub = runtime.subscribe(() => {
      ribbon?.refresh();
      menus?.refresh();
    });

    // Wait briefly for Luau VM bridge boot and refresh runtime state
    const pollVm = (attempt: number) => {
      const vmNodes = document.querySelectorAll('[data-luau-vm="1"]').length;
      runtime.state.luauVmNodes = vmNodes;
      if (vmNodes >= 3 || attempt >= 20) {
        runtime.syncFromWasm();
        viewport?.refresh();
        ribbon?.refresh();
        menus?.refresh();
        return;
      }
      window.setTimeout(() => pollVm(attempt + 1), 250);
    };
    window.setTimeout(() => pollVm(0), 250);
  }

  const handle: StudioIntegratorHandle = {
    runtime,
    ribbon,
    viewport,
    panels,
    menus,
    getStats: () => {
      runtime.syncFromWasm();
      return {
        commandCount: runtime.getCommandCount(),
        luauVmNodes: document.querySelectorAll('[data-luau-vm="1"]').length,
        sceneInstances: runtime.getScene().instances.length,
        treeRoots: runtime.getTree().length,
        wiredModules: wiredModules.slice(),
      };
    },
    destroy: () => {
      unsub?.();
      ribbon?.destroy();
      viewport?.destroy();
      panels?.destroy();
      menus?.destroy();
    },
  };

  window.__STUDIO_INTEGRATOR__ = handle;
  return handle;
}
