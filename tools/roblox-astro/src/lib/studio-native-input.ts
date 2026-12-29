// Native browser input integration for Roblox Studio 0.578 (C11/WASM).
// Handles file open/save, drag-and-drop .rbxl/.rbxm, clipboard verbs,
// keyboard shortcuts, camera orbit/pan/fly/zoom, context menu routing,
// and beforeunload dirty guard.

import {
  EXPLORER_RIGHT_CLICK_MENU,
  type StudioContextMenuItem,
} from './studio-context-menus';

export type ExplorerContextMenuActionRouteKind =
  | 'callback'
  | 'dispatch'
  | 'capability-gated';

export interface ExplorerContextMenuDispatchResult {
  handled: boolean;
  actionId: string;
  route: ExplorerContextMenuActionRouteKind;
  eventKind?: 9 | 15;
  eventId?: number;
  eventArg?: string;
  requiredCapability?: string;
  message?: string;
}

export interface ExplorerContextMenuActionContext {
  targetId?: number;
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  onNotify?: (msg: string) => void;
  onCut?: (targetId: number) => void | Promise<void>;
  onCopy?: (targetId: number) => void | Promise<void>;
  onPasteInto?: (targetId: number) => void | Promise<void>;
  onDuplicate?: (targetId: number) => void | Promise<void>;
  onDelete?: (targetId: number) => void | Promise<void>;
  onRename?: (targetId: number) => void | Promise<void>;
  onGroup?: (targetId: number) => void | Promise<void>;
  onGroupAsFolder?: (targetId: number) => void | Promise<void>;
  onUngroup?: (targetId: number) => void | Promise<void>;
  onSelectChildren?: (targetId: number) => void | Promise<void>;
  onSelectAll?: (targetId: number) => void | Promise<void>;
  onFocusCamera?: (targetId: number) => void | Promise<void>;
  onInsertObject?: (targetId: number) => void | Promise<void>;
  onInsertPart?: (targetId: number) => void | Promise<void>;
  onInsertFromFile?: (targetId: number) => void | Promise<void>;
  onExportSelection?: (targetId: number) => void | Promise<void>;
  onSaveToRoblox?: (targetId: number) => void | Promise<void>;
  onCollapseAll?: (targetId: number) => void | Promise<void>;
  onExpandAll?: (targetId: number) => void | Promise<void>;
  onToggleProperties?: (targetId: number) => void | Promise<void>;
}

export interface ExplorerContextMenuEntry extends StudioContextMenuItem {
  route: ExplorerContextMenuActionRouteKind | 'separator';
  onSelect?: () => ExplorerContextMenuDispatchResult;
}

interface ExplorerActionRouteSpec {
  callbackKey: Exclude<
    keyof ExplorerContextMenuActionContext,
    'targetId' | 'dispatchEvent' | 'onNotify'
  >;
  label: string;
  eventKind?: 9 | 15;
  eventId?: number;
  eventArg?: string;
  requiredCapability?: string;
  gatedReason?: string;
}

const EXPLORER_ACTION_ROUTES: Readonly<Record<string, ExplorerActionRouteSpec>> = {
  cutAction: {
    callbackKey: 'onCut',
    label: 'Cut',
    eventKind: 9,
    eventId: 2,
    eventArg: '',
  },
  copyAction: {
    callbackKey: 'onCopy',
    label: 'Copy',
    eventKind: 9,
    eventId: 1,
    eventArg: '',
  },
  pasteIntoAction: {
    callbackKey: 'onPasteInto',
    label: 'Paste Into',
    eventKind: 9,
    eventId: 31,
    eventArg: '',
  },
  duplicateSelectionAction: {
    callbackKey: 'onDuplicate',
    label: 'Duplicate',
    eventKind: 9,
    eventId: 27,
    eventArg: '',
  },
  deleteSelectedInstanceAction: {
    callbackKey: 'onDelete',
    label: 'Delete',
    eventKind: 9,
    eventId: 26,
    eventArg: '',
  },
  renameObjectAction: {
    callbackKey: 'onRename',
    label: 'Rename',
    eventKind: 15,
    eventArg: 'explorer:renameObjectAction',
  },
  groupSelectionAction: {
    callbackKey: 'onGroup',
    label: 'Group',
    eventKind: 9,
    eventId: 5,
    eventArg: '',
  },
  groupSelectionAsFolderAction: {
    callbackKey: 'onGroupAsFolder',
    label: 'Group as a Folder',
    eventKind: 15,
    eventArg: 'explorer:groupSelectionAsFolderAction',
  },
  ungroupSelectionAction: {
    callbackKey: 'onUngroup',
    label: 'Ungroup',
    eventKind: 9,
    eventId: 6,
    eventArg: '',
  },
  selectChildrenAction: {
    callbackKey: 'onSelectChildren',
    label: 'Select Children',
    eventKind: 9,
    eventId: 33,
    eventArg: '',
  },
  selectAllAction: {
    callbackKey: 'onSelectAll',
    label: 'Select All',
    eventKind: 9,
    eventId: 36,
    eventArg: '',
  },
  zoomToAction: {
    callbackKey: 'onFocusCamera',
    label: 'Zoom To',
    eventKind: 15,
    eventArg: 'explorer:zoomToAction',
  },
  insertObjectAction: {
    callbackKey: 'onInsertObject',
    label: 'Insert Object...',
    eventKind: 15,
    eventArg: 'explorer:insertObjectAction',
  },
  PartLargeAction: {
    callbackKey: 'onInsertPart',
    label: 'Insert Part',
    eventKind: 15,
    eventArg: 'explorer:PartLargeAction',
  },
  insertFromFileAction: {
    callbackKey: 'onInsertFromFile',
    label: 'Insert from File...',
    eventKind: 15,
    eventArg: 'explorer:insertFromFileAction',
  },
  exportSelectionAction: {
    callbackKey: 'onExportSelection',
    label: 'Save to File...',
    eventKind: 15,
    eventArg: 'explorer:exportSelectionAction',
  },
  saveToRobloxAction: {
    callbackKey: 'onSaveToRoblox',
    label: 'Save to Roblox...',
    requiredCapability: 'roblox-cloud-publish',
    gatedReason:
      'Cloud publishing is unavailable in the local browser runtime; use "Save to File..." to export locally.',
  },
  collapseAllAction: {
    callbackKey: 'onCollapseAll',
    label: 'Collapse All',
    eventKind: 15,
    eventArg: 'explorer:collapseAllAction',
  },
  expandAllAction: {
    callbackKey: 'onExpandAll',
    label: 'Expand All',
    eventKind: 15,
    eventArg: 'explorer:expandAllAction',
  },
  togglePropertiesDockAction: {
    callbackKey: 'onToggleProperties',
    label: 'Properties',
    eventKind: 9,
    eventId: 21,
    eventArg: '',
  },
};

function formatCapabilityGatedMessage(
  label: string,
  requiredCapability: string,
  reason: string,
): string {
  return `[CAPABILITY-GATED] ${label}: requires "${requiredCapability}" - ${reason}`;
}

export function dispatchExplorerContextMenuAction(
  actionId: string,
  ctx: ExplorerContextMenuActionContext,
): ExplorerContextMenuDispatchResult {
  const targetId = ctx.targetId ?? 0;
  const spec = EXPLORER_ACTION_ROUTES[actionId];
  if (!spec) {
    const requiredCapability = 'explorer-action-handler';
    const message = formatCapabilityGatedMessage(
      actionId,
      requiredCapability,
      'No Explorer context menu route is registered for this actionId.',
    );
    ctx.onNotify?.(message);
    return {
      handled: false,
      actionId,
      route: 'capability-gated',
      requiredCapability,
      message,
    };
  }

  const callback = ctx[spec.callbackKey];
  if (typeof callback === 'function') {
    void callback(targetId);
    return {
      handled: true,
      actionId,
      route: 'callback',
    };
  }

  if (spec.eventKind !== undefined) {
    const eventId = spec.eventKind === 9 ? (spec.eventId ?? 0) : targetId;
    const eventArg = spec.eventArg ?? '';
    ctx.dispatchEvent(spec.eventKind, eventId, eventArg);
    return {
      handled: true,
      actionId,
      route: 'dispatch',
      eventKind: spec.eventKind,
      eventId,
      eventArg,
    };
  }

  const requiredCapability = spec.requiredCapability ?? 'external-service';
  const gatedReason = spec.gatedReason ?? 'Required runtime capability is not available.';
  const message = formatCapabilityGatedMessage(spec.label, requiredCapability, gatedReason);
  ctx.onNotify?.(message);
  return {
    handled: true,
    actionId,
    route: 'capability-gated',
    requiredCapability,
    message,
  };
}

export function buildExplorerContextMenuEntries(
  opts: ExplorerContextMenuActionContext,
): ExplorerContextMenuEntry[] {
  return EXPLORER_RIGHT_CLICK_MENU.map((item) => {
    if (item.separator || !item.actionId) {
      return {
        ...item,
        route: 'separator',
      };
    }

    const actionId = item.actionId;
    const spec = EXPLORER_ACTION_ROUTES[actionId];
    const hasCallback = Boolean(spec && typeof opts[spec.callbackKey] === 'function');
    const route: ExplorerContextMenuActionRouteKind = hasCallback
      ? 'callback'
      : spec?.eventKind !== undefined
        ? 'dispatch'
        : 'capability-gated';

    return {
      ...item,
      route,
      ...(route === 'capability-gated' && spec?.requiredCapability
        ? { requiredCapability: spec.requiredCapability }
        : {}),
      ...(route === 'capability-gated' && spec?.gatedReason
        ? { gatedReason: spec.gatedReason }
        : {}),
      onSelect: () => dispatchExplorerContextMenuAction(actionId, opts),
    };
  });
}

export interface StudioNativeInputOpts {
  shellEl: HTMLElement;
  viewportEl: HTMLElement;
  canvasEl: HTMLCanvasElement;
  explorerEl?: HTMLElement | null;
  dispatchEvent: (kind: number, id?: number, arg?: string) => void;
  cameraOrbit: (dyaw: number, dpitch: number) => void;
  cameraMove: (fwd: number, right: number, up: number) => void;
  cameraZoom: (delta: number) => void;
  openRbxlBytes: (bytes: Uint8Array, name: string) => void;
  getRbxlBytes?: () => Uint8Array | null;
  getPlaceName?: () => string;
  getSelectedId?: () => number;
  isDirty?: () => boolean;
  hasActivePopup?: () => boolean;
  isRunning?: () => boolean;
  isPlayIframeActive?: () => boolean;
  onStartPlay?: () => void;
  onStopPlay?: () => void;
  onFocusCamera?: () => void;
  onCloseDocTab?: (target: 'place' | number) => void;
  onNotify?: (msg: string) => void;
}

export interface StudioNativeInputHandle {
  openFile: () => Promise<void>;
  saveFile: (saveAs?: boolean) => Promise<void>;
  copySelection: () => Promise<void>;
  cutSelection: () => Promise<void>;
  pasteSelection: () => Promise<void>;
  destroy: () => void;
}

type FilePickerWindow = Window & {
  showOpenFilePicker?: (opts?: Record<string, unknown>) => Promise<FileSystemFileHandle[]>;
  showSaveFilePicker?: (opts?: Record<string, unknown>) => Promise<FileSystemFileHandle>;
};

const PLACE_FILE_RE = /\.(rbxl|rbxlx|rbxm)$/i;

function isEditableTarget(target: EventTarget | null): boolean {
  if (!(target instanceof HTMLElement)) return false;
  const tag = target.tagName;
  if (tag === 'INPUT') {
    const itype = (target as HTMLInputElement).type?.toLowerCase() || 'text';
    if (
      itype === 'checkbox' ||
      itype === 'radio' ||
      itype === 'button' ||
      itype === 'submit' ||
      itype === 'reset' ||
      itype === 'range' ||
      itype === 'color'
    ) {
      return false;
    }
    return true;
  }
  if (tag === 'TEXTAREA' || tag === 'SELECT') return true;
  return target.isContentEditable;
}

function sanitizeFileName(raw: string): string {
  const cleaned = raw.trim().replace(/[^a-zA-Z0-9._-]+/g, '_') || 'place';
  return PLACE_FILE_RE.test(cleaned) ? cleaned : `${cleaned}.rbxl`;
}

export function installStudioNativeInput(opts: StudioNativeInputOpts): StudioNativeInputHandle {
  const {
    shellEl,
    viewportEl,
    canvasEl,
    explorerEl,
    dispatchEvent,
    cameraOrbit,
    cameraMove,
    cameraZoom,
    openRbxlBytes,
  } = opts;

  let saveHandle: FileSystemFileHandle | null = null;
  let rightDown = false;
  let rightDownX = 0;
  let rightDownY = 0;
  let rightDragged = false;
  let lastRightDragEndMs = 0;
  let middleDown = false;
  let orbitPointerId: number | null = null;
  let shiftHeld = false;

  const releaseOrbitCapture = (): void => {
    if (orbitPointerId === null) return;
    try { canvasEl.releasePointerCapture(orbitPointerId); } catch {}
    orbitPointerId = null;
  };
  let lastX = 0;
  let lastY = 0;
  let canvasFocused = false;
  let flyRaf = 0;
  let lastFlyTs = 0;
  const heldKeys = new Set<string>();
  const ac = new AbortController();
  const sig = ac.signal;

  const notify = (msg: string) => opts.onNotify?.(msg);
  const isPlayActive = (): boolean =>
    opts.isPlayIframeActive
      ? Boolean(opts.isPlayIframeActive())
      : Boolean(document.getElementById('st-play-iframe'));
  const isViewportVisible = (): boolean => {
    if (isPlayActive()) return false;
    const rect = canvasEl.getBoundingClientRect();
    return rect.width > 0 && rect.height > 0;
  };

  async function readAndLoadFile(file: File): Promise<void> {
    const buf = await file.arrayBuffer();
    openRbxlBytes(new Uint8Array(buf), file.name);
    notify(`Opened ${file.name} (${buf.byteLength} bytes)`);
  }

  async function openFile(): Promise<void> {
    const w = window as FilePickerWindow;
    if (typeof w.showOpenFilePicker === 'function') {
      try {
        const handles = await w.showOpenFilePicker({
          multiple: false,
          types: [
            {
              description: 'Roblox Place / Model',
              accept: {
                'application/octet-stream': ['.rbxl', '.rbxm'],
                'application/xml': ['.rbxlx'],
              },
            },
          ],
        });
        const handle = handles[0];
        if (!handle) return;
        const file = await handle.getFile();
        saveHandle = handle;
        await readAndLoadFile(file);
        return;
      } catch (err) {
        if ((err as { name?: string })?.name === 'AbortError') return;
      }
    }

    const input = document.createElement('input');
    input.type = 'file';
    input.accept = '.rbxl,.rbxlx,.rbxm';
    input.style.display = 'none';
    input.addEventListener('change', () => {
      const file = input.files?.[0];
      if (file) {
        void readAndLoadFile(file);
      }
      input.remove();
    });
    document.body.append(input);
    input.click();
  }

  async function saveFile(saveAs = false): Promise<void> {
    const bytes = opts.getRbxlBytes?.() || null;
    if (!bytes) {
      dispatchEvent(26, 0, 'save');
      notify('Saved place state.');
      return;
    }

    const suggestedName = sanitizeFileName(opts.getPlaceName?.() || 'place.rbxl');
    const copy = new Uint8Array(bytes.byteLength);
    copy.set(bytes);
    const blob = new Blob([copy.buffer], { type: 'application/octet-stream' });
    const w = window as FilePickerWindow;

    if (saveAs || !saveHandle) {
      if (typeof w.showSaveFilePicker === 'function') {
        try {
          saveHandle = await w.showSaveFilePicker({
            suggestedName,
            types: [
              {
                description: 'Roblox Place',
                accept: { 'application/octet-stream': ['.rbxl'] },
              },
            ],
          });
        } catch (err) {
          if ((err as { name?: string })?.name === 'AbortError') return;
          saveHandle = null;
        }
      }
    }

    if (saveHandle) {
      try {
        const writable = await saveHandle.createWritable();
        await writable.write(blob);
        await writable.close();
        dispatchEvent(26, 0, `save:${suggestedName}`);
        notify(`Saved ${suggestedName}`);
        return;
      } catch {
        // Fall through to download fallback
      }
    }

    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = suggestedName;
    a.style.display = 'none';
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    dispatchEvent(26, 0, `download:${suggestedName}`);
    notify(`Downloaded ${suggestedName}`);
  }

  async function copySelection(): Promise<void> {
    dispatchEvent(9, 1, '');
    const id = opts.getSelectedId?.() || 0;
    try {
      await navigator.clipboard?.writeText(`roblox-studio-instance:${id}`);
    } catch {
      // Clipboard permission may be unavailable; WASM verb already ran.
    }
  }

  async function cutSelection(): Promise<void> {
    dispatchEvent(9, 2, '');
    const id = opts.getSelectedId?.() || 0;
    try {
      await navigator.clipboard?.writeText(`roblox-studio-cut:${id}`);
    } catch {
      // Clipboard permission may be unavailable; WASM verb already ran.
    }
  }

  async function pasteSelection(): Promise<void> {
    try {
      await navigator.clipboard?.readText();
    } catch {
      // Fall back directly to WASM paste verb.
    }
    dispatchEvent(9, 30, '');
  }

  // ---- Drag & drop external OS .rbxl / .rbxlx / .rbxm files onto viewport ----
  const isExternalFileDrag = (dt: DataTransfer | null): boolean => {
    if (!dt || !dt.types) return false;
    const types = Array.from(dt.types);
    if (types.includes('application/x-roblox-toolbox')) return false;
    return types.includes('Files');
  };
  viewportEl.addEventListener(
    'dragenter',
    (ev) => {
      if (!isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
    },
    { signal: sig },
  );
  viewportEl.addEventListener(
    'dragover',
    (ev) => {
      if (!isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
      if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'copy';
    },
    { signal: sig },
  );
  viewportEl.addEventListener(
    'drop',
    (ev) => {
      if (!isExternalFileDrag(ev.dataTransfer)) return;
      ev.preventDefault();
      const file = ev.dataTransfer?.files?.[0];
      if (!file) return;
      if (!PLACE_FILE_RE.test(file.name)) {
        notify(`Unsupported file: ${file.name}`);
        return;
      }
      void readAndLoadFile(file);
    },
    { signal: sig },
  );

  // ---- Middle-click on document tabs closes tab (Studio 0.578 parity) ----
  shellEl.addEventListener(
    'mousedown',
    (ev) => {
      if (ev.button !== 1) return;
      const target = ev.target as HTMLElement | null;
      if (target?.closest('.st-doctab')) {
        ev.preventDefault();
      }
    },
    { signal: sig },
  );

  shellEl.addEventListener(
    'auxclick',
    (ev) => {
      if (ev.button !== 1 || ev.defaultPrevented) return;
      const target = ev.target as HTMLElement | null;
      const tabEl = target?.closest('.st-doctab') as HTMLElement | null;
      if (!tabEl) return;
      ev.preventDefault();
      ev.stopPropagation();

      const scriptIdRaw = tabEl.dataset.scriptTabId;
      if (scriptIdRaw) {
        const scriptId = Number(scriptIdRaw);
        if (opts.onCloseDocTab) {
          opts.onCloseDocTab(scriptId);
        } else {
          const closeBtn = tabEl.querySelector('.st-doctab-close') as HTMLButtonElement | null;
          closeBtn?.click();
        }
        return;
      }

      if (tabEl.dataset.doctab === 'place') {
        if (opts.onCloseDocTab) {
          opts.onCloseDocTab('place');
        } else {
          const closeBtn = tabEl.querySelector('#st-doctab-close, .st-doctab-close') as HTMLButtonElement | null;
          if (closeBtn) closeBtn.click();
          else dispatchEvent(7, 0, '');
        }
      }
    },
    { signal: sig },
  );

  // ---- Suppress native browser context menu across entire Studio shell ----
  shellEl.addEventListener(
    'contextmenu',
    (ev) => {
      ev.preventDefault();
      const target = ev.target as HTMLElement | null;
      const inExplorer = Boolean(
        explorerEl && target && (target === explorerEl || explorerEl.contains(target)),
      );
      const inViewport = target === viewportEl || viewportEl.contains(target as Node);

      if (inViewport && isPlayActive()) {
        return;
      }

      if (inExplorer) {
        const row = target?.closest('[data-explorer-id], [data-id]') as HTMLElement | null;
        const idRaw = row?.getAttribute('data-explorer-id') || row?.getAttribute('data-id');
        const targetId = idRaw ? Number(idRaw) || 0 : opts.getSelectedId?.() || 0;
        if (targetId > 0) dispatchEvent(10, targetId, '');
        dispatchEvent(15, targetId, `explorer:${Math.round(ev.clientX)},${Math.round(ev.clientY)}`);
        return;
      }

      if (inViewport) {
        // studio-webgl-viewport.ts is the single owner of viewport right-click menu opening.
        return;
      }
    },
    { signal: sig },
  );

  // ---- Viewport camera controls (right-drag orbit, middle-drag pan, wheel zoom) ----
  canvasEl.tabIndex = canvasEl.tabIndex >= 0 ? canvasEl.tabIndex : 0;
  canvasEl.addEventListener('focus', () => { canvasFocused = true; }, { signal: sig });
  canvasEl.addEventListener('blur', () => {
    canvasFocused = false;
    shiftHeld = false;
    heldKeys.clear();
  }, { signal: sig });

  window.addEventListener('blur', () => {
    rightDown = false;
    middleDown = false;
    releaseOrbitCapture();
    shiftHeld = false;
    heldKeys.clear();
  }, { signal: sig });

  canvasEl.addEventListener(
    'pointerdown',
    (ev) => {
      if (isPlayActive()) return;
      if (ev.button === 1 || ev.button === 2) {
        orbitPointerId = ev.pointerId;
        try { canvasEl.setPointerCapture(ev.pointerId); } catch {}
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'pointerup',
    (ev) => {
      if (orbitPointerId !== null && ev.pointerId === orbitPointerId) {
        releaseOrbitCapture();
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener('pointercancel', releaseOrbitCapture, { signal: sig });

  canvasEl.addEventListener(
    'mousedown',
    (ev) => {
      if (isPlayActive()) return;
      lastX = ev.clientX;
      lastY = ev.clientY;
      if (ev.button === 0) {
        canvasFocused = true;
        if (document.activeElement !== canvasEl) {
          canvasEl.focus({ preventScroll: true });
        }
      } else if (ev.button === 2) {
        ev.preventDefault();
        rightDown = true;
        rightDownX = ev.clientX;
        rightDownY = ev.clientY;
        rightDragged = false;
        canvasFocused = true;
      } else if (ev.button === 1) {
        ev.preventDefault();
        middleDown = true;
        canvasFocused = true;
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'auxclick',
    (ev) => {
      if (isPlayActive()) return;
      if (ev.button === 1) {
        ev.preventDefault();
      }
    },
    { signal: sig },
  );

  window.addEventListener(
    'mousemove',
    (ev) => {
      if (isPlayActive()) {
        rightDown = false;
        middleDown = false;
        return;
      }
      if (!rightDown && !middleDown) return;
      ev.preventDefault();
      const dx = ev.clientX - lastX;
      const dy = ev.clientY - lastY;
      lastX = ev.clientX;
      lastY = ev.clientY;
      if (rightDown) {
        if (!rightDragged && Math.hypot(ev.clientX - rightDownX, ev.clientY - rightDownY) >= 6) {
          rightDragged = true;
        }
        cameraOrbit(-dx * 0.008, dy * 0.008);
      } else if (middleDown) {
        cameraMove(0, -dx * 0.12, dy * 0.12);
      }
    },
    { signal: sig },
  );

  window.addEventListener(
    'mouseup',
    (ev) => {
      if (isPlayActive()) {
        rightDown = false;
        middleDown = false;
        releaseOrbitCapture();
        return;
      }
      if (ev.button === 2) {
        if (rightDragged) {
          lastRightDragEndMs = Date.now();
        }
        rightDown = false;
        releaseOrbitCapture();
      }
      if (ev.button === 1) {
        middleDown = false;
        releaseOrbitCapture();
      }
    },
    { signal: sig },
  );

  canvasEl.addEventListener(
    'wheel',
    (ev) => {
      if (isPlayActive()) return;
      ev.preventDefault();
      const modeScale = ev.deltaMode === 1 ? 16 : ev.deltaMode === 2 ? 120 : 1;
      cameraZoom(ev.deltaY * modeScale * 0.05);
    },
    { passive: false, signal: sig },
  );

  // ---- Smooth WASD + Q/E camera fly loop ----
  function stepFly(ts: number): void {
    if (isPlayActive()) {
      heldKeys.clear();
      flyRaf = 0;
      lastFlyTs = 0;
      return;
    }
    if (!lastFlyTs) lastFlyTs = ts;
    const dt = Math.min(0.05, Math.max(0, (ts - lastFlyTs) / 1000));
    lastFlyTs = ts;

    if (isViewportVisible() && heldKeys.size > 0) {
      // Roblox Studio precision fly: Shift slows camera movement to 0.25x.
      const speed = 28 * (shiftHeld ? 0.25 : 1) * dt;
      let fwd = 0;
      let right = 0;
      let up = 0;
      if (heldKeys.has('w')) fwd += speed;
      if (heldKeys.has('s')) fwd -= speed;
      if (heldKeys.has('d')) right += speed;
      if (heldKeys.has('a')) right -= speed;
      if (heldKeys.has('e')) up += speed;
      if (heldKeys.has('q')) up -= speed;
      if (fwd !== 0 || right !== 0 || up !== 0) {
        cameraMove(fwd, right, up);
      }
      flyRaf = requestAnimationFrame(stepFly);
    } else {
      flyRaf = 0;
      lastFlyTs = 0;
    }
  }

  function ensureFlyLoop(): void {
    if (!flyRaf) {
      lastFlyTs = 0;
      flyRaf = requestAnimationFrame(stepFly);
    }
  }

  // ---- Global keyboard shortcuts ----
  window.addEventListener(
    'keydown',
    (ev) => {
      if (isPlayActive()) return;

      if (ev.key === 'Escape') {
        dispatchEvent(14, 0, '');
        dispatchEvent(15, 0, '');
        dispatchEvent(1, 0, '0');
        dispatchEvent(2, 0, '0');
        return;
      }

      const inInput = isEditableTarget(ev.target);
      const ctrl = ev.ctrlKey || ev.metaKey;
      const k = ev.key.toLowerCase();

      if (ev.key === 'Shift') {
        shiftHeld = true;
        return;
      }
      if (ev.shiftKey) {
        shiftHeld = true;
      }

      if (ctrl) {
        if (k === 's') {
          ev.preventDefault();
          void saveFile(ev.shiftKey);
          return;
        }
        if (k === 'o') {
          ev.preventDefault();
          void openFile();
          return;
        }
        if (k === 'n') {
          ev.preventDefault();
          dispatchEvent(7, 0, '');
          return;
        }
        if (k === 'w') {
          ev.preventDefault();
          dispatchEvent(7, 0, '');
          return;
        }
        if (k === 'i' && !inInput) {
          ev.preventDefault();
          dispatchEvent(14, 0, 'insert_object');
          return;
        }
        if (!inInput && !opts.hasActivePopup?.()) {
          if (k === 'v' && ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 31, '');
            return;
          }
          if (k === 'g' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 5, '');
            return;
          }
          if (k === 'u' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 6, '');
            return;
          }
          if (k === 'a' && !ev.shiftKey && !ev.altKey) {
            ev.preventDefault();
            dispatchEvent(9, 36, '');
            return;
          }
        }
        // Undo/Redo (Ctrl+Z/Y/Shift+Z), Duplicate (Ctrl+D), and Clipboard
        // (Ctrl+C/X/V) are handled once by studio-wasm-ui.ts so local property
        // undo, multi-select, and live-part actions do not double-fire.
        return;
      }

      // F5, Shift+F5, F7, and F8 are handled once by studio-wasm-ui.ts so Play
      // mode is not immediately stopped by a second listener on the same event.

      if (inInput || opts.hasActivePopup?.()) return;

      if (ev.altKey && !ev.shiftKey) {
        if (k === 'l') {
          ev.preventDefault();
          dispatchEvent(9, 34, '');
          return;
        }
        if (k === 'a') {
          ev.preventDefault();
          dispatchEvent(9, 35, '');
          return;
        }
        return;
      }

      if (ev.key === 'Delete' || ev.key === 'Backspace') {
        if (ev.defaultPrevented) return;
        if (explorerEl && ev.target instanceof Node && explorerEl.contains(ev.target)) return;
        ev.preventDefault();
        dispatchEvent(9, 26, '');
        return;
      }

      if (k === '1' || k === '2' || k === '3' || k === '4') {
        dispatchEvent(25, Number(k) - 1, '');
        return;
      }

      if (k === 'f') {
        ev.preventDefault();
        opts.onFocusCamera?.();
        return;
      }

      if (k === 'w' || k === 'a' || k === 's' || k === 'd' || k === 'q' || k === 'e') {
        if (!inInput && isViewportVisible()) {
          heldKeys.add(k);
          ensureFlyLoop();
        }
      }
    },
    { signal: sig },
  );

  window.addEventListener(
    'keyup',
    (ev) => {
      if (isPlayActive()) {
        shiftHeld = false;
        heldKeys.clear();
        return;
      }
      if (ev.key === 'Shift') {
        shiftHeld = false;
      }
      heldKeys.delete(ev.key.toLowerCase());
    },
    { signal: sig },
  );

  // Reload/unload must never block or hang the tab with a synchronous dialog.

  return {
    openFile,
    saveFile,
    copySelection,
    cutSelection,
    pasteSelection,
    destroy() {
      ac.abort();
      heldKeys.clear();
      if (flyRaf) {
        cancelAnimationFrame(flyRaf);
        flyRaf = 0;
      }
    },
  };
}
