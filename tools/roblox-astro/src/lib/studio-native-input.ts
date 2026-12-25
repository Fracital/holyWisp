// Native browser input integration for Roblox Studio 0.578 (C11/WASM).
// Handles file open/save, drag-and-drop .rbxl/.rbxm, clipboard verbs,
// keyboard shortcuts, camera orbit/pan/fly/zoom, context menu routing,
// and beforeunload dirty guard.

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
  let shiftHeld = false;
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
    Boolean(opts.isPlayIframeActive?.() || document.getElementById('st-play-iframe'));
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
      // Fall back directly to WASM duplicate/paste verb.
    }
    dispatchEvent(9, 27, '');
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
        if (rightDown || rightDragged || Date.now() - lastRightDragEndMs < 250) {
          return;
        }
        const targetId = opts.getSelectedId?.() || 0;
        dispatchEvent(15, targetId, `viewport:${Math.round(ev.clientX)},${Math.round(ev.clientY)}`);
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
    shiftHeld = false;
    heldKeys.clear();
  }, { signal: sig });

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
        if (!rightDragged && Math.hypot(ev.clientX - rightDownX, ev.clientY - rightDownY) > 4) {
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
        return;
      }
      if (ev.button === 2) {
        if (rightDragged) {
          lastRightDragEndMs = Date.now();
        }
        rightDown = false;
      }
      if (ev.button === 1) middleDown = false;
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
      if (isPlayActive()) {
        if (ev.key === 'F5' && ev.shiftKey) {
          ev.preventDefault();
          if (opts.onStopPlay) opts.onStopPlay();
          else dispatchEvent(9, 25, '');
        }
        return;
      }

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
        if (!inInput && k === 'z') {
          ev.preventDefault();
          dispatchEvent(ev.shiftKey ? 21 : 20, 0, '');
          return;
        }
        if (!inInput && k === 'y') {
          ev.preventDefault();
          dispatchEvent(21, 0, '');
          return;
        }
        if (!inInput && k === 'd') {
          ev.preventDefault();
          dispatchEvent(9, 27, '');
          return;
        }
        if (!inInput && k === 'c') {
          ev.preventDefault();
          void copySelection();
          return;
        }
        if (!inInput && k === 'x') {
          ev.preventDefault();
          void cutSelection();
          return;
        }
        if (!inInput && k === 'v') {
          ev.preventDefault();
          void pasteSelection();
          return;
        }
        return;
      }

      if (ev.key === 'F5') {
        ev.preventDefault();
        if (opts.isRunning?.()) {
          if (opts.onStopPlay) opts.onStopPlay();
          else dispatchEvent(9, 25, '');
        } else {
          if (opts.onStartPlay) opts.onStartPlay();
          else dispatchEvent(9, 24, '');
        }
        return;
      }

      if (inInput || opts.hasActivePopup?.()) return;

      if (ev.key === 'Delete' || ev.key === 'Backspace') {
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

  // ---- Dirty guard on tab/window unload ----
  window.addEventListener(
    'beforeunload',
    (ev) => {
      if (opts.isDirty?.()) {
        ev.preventDefault();
        ev.returnValue = '';
      }
    },
    { signal: sig },
  );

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
