// Incremental Explorer controller, selection synchronization, and keyboard
// navigation for Roblox Studio 0.578 (tools/roblox-astro).
//
// Operates directly against the real Explorer DOM rendered by studio-wasm-ui.ts:
//   Container:  #st-explorer-tree
//   Rows:       .st-exp-row[data-exp-id][data-explorer-id]
//   Selection:  .is-selected
//   Twisty:     .st-exp-twisty[data-twisty-id] > img.st-exp-twisty-img
//   Icon:       .st-exp-icon
//   Label:      .st-exp-name
//   Add button: button.st-exp-add-btn[data-exp-add]
//   Properties: #st-properties-body

import { getNextGenClassIcon } from './studio-nextgen-icons';

export const EXPLORER_TREE_SELECTOR = '#st-explorer-tree';
export const EXPLORER_ROW_CLASS = 'st-exp-row';
export const EXPLORER_SELECTED_CLASS = 'is-selected';
export const EXPLORER_DROP_TARGET_CLASS = 'is-drop-target';
export const EXPLORER_DRAGGING_CLASS = 'is-dragging';
export const EXPLORER_ROW_HEIGHT_PX = 20;
export const EXPLORER_INDENT_PX = 12;
export const EXPLORER_INDENT_LINE_WIDTH_PX = 1;
export const EXPLORER_ICON_SIZE_PX = 16;
export const EXPLORER_TWISTY_SIZE_PX = 12;
export const EXPLORER_SEARCH_BAR_HEIGHT_PX = 29;
export const EXPLORER_BASE_PAD_PX = 6;
export const PROPERTIES_BODY_SELECTOR = '#st-properties-body';
const EXPLORER_SCOPED_STYLE_ID = 'st-explorer-scoped-css';

const EXPLORER_SCOPED_CSS = `
.st-exp-filter-wrap {
  box-sizing: border-box;
  gap: 4px;
}

.st-exp-filter {
  border: 1px solid rgba(0, 0, 0, 0.14);
  line-height: normal;
  transition: border-color 0.12s ease, background-color 0.12s ease;
}

html[data-studio-theme="dark"] .st-exp-filter {
  border-color: #383B45;
}

.st-exp-filter::-webkit-search-cancel-button {
  cursor: pointer;
  margin-right: 12px;
  opacity: 0.72;
}

.st-exp-filter::-webkit-search-cancel-button:hover {
  opacity: 1;
}

#st-explorer-tree .st-exp-row {
  box-sizing: border-box;
  height: 20px;
  min-height: 20px;
  align-items: center;
  line-height: 1.2;
}

#st-explorer-tree .st-exp-row[data-depth]:not([data-depth="0"])::before {
  content: '';
  position: absolute;
  top: 0;
  bottom: 0;
  left: 11px;
  width: calc(var(--exp-depth, 0) * 12px);
  pointer-events: none;
  background-image: repeating-linear-gradient(
    to right,
    rgba(0, 0, 0, 0.08) 0px,
    rgba(0, 0, 0, 0.08) 1px,
    transparent 1px,
    transparent 12px
  );
}

html[data-studio-theme="dark"] #st-explorer-tree .st-exp-row[data-depth]:not([data-depth="0"])::before {
  background-image: repeating-linear-gradient(
    to right,
    rgba(255, 255, 255, 0.08) 0px,
    rgba(255, 255, 255, 0.08) 1px,
    transparent 1px,
    transparent 12px
  );
}

#st-explorer-tree .st-exp-row.is-selected::before {
  opacity: 0.35;
}

#st-explorer-tree .st-exp-twisty {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 12px;
  width: 12px;
  height: 12px;
}

#st-explorer-tree .st-exp-twisty-img {
  width: 12px;
  height: 12px;
  object-fit: contain;
  display: block;
}

#st-explorer-tree .st-exp-icon {
  flex: 0 0 16px;
  width: 16px;
  height: 16px;
  display: block;
  object-fit: contain;
}

#st-explorer-tree .st-exp-name {
  flex: 1 1 auto;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  line-height: 1.25;
}

#st-explorer-tree .st-exp-add-btn {
  flex: 0 0 16px;
  width: 16px;
  height: 16px;
  align-items: center;
  justify-content: center;
  margin-left: auto;
  margin-right: 1px;
  box-sizing: border-box;
}

#st-explorer-tree .st-exp-add-btn img {
  width: 12px;
  height: 12px;
  display: block;
  object-fit: contain;
}
`;

function ensureExplorerScopedStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(EXPLORER_SCOPED_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = EXPLORER_SCOPED_STYLE_ID;
  style.textContent = EXPLORER_SCOPED_CSS;
  document.head.appendChild(style);
}

export interface ExplorerNodeData {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon: string;
}

export interface ExplorerLiveExtra {
  label: string;
  className: string;
  icon: string;
  livePartId?: number;
  liveNodeKey?: string;
  children?: ExplorerLiveExtra[];
}

export interface SelectExplorerInstanceOpts {
  scrollIntoView?: boolean;
  expandParents?: boolean;
  syncHost?: boolean;
  focusTree?: boolean;
}

export interface ExplorerSelectionOpts {
  scrollIntoView?: boolean;
  expandParents?: boolean;
  syncHost?: boolean;
}

export interface ExplorerRefreshOpts {
  parentId?: number;
  force?: boolean;
}

export interface ExplorerRenderStats {
  totalVisibleRows: number;
  createdRows: number;
  patchedRows: number;
  removedRows: number;
  reusedRows: number;
  lastRenderMs: number;
}

export interface StudioExplorerHost {
  treeEl?: HTMLElement | null;
  propsEl?: HTMLElement | null;
  filterInputEl?: HTMLInputElement | null;
  getNodes: () => ExplorerNodeData[];
  getSelectedId: () => number;
  getSelectedIds: () => Set<number>;
  getExpandedNodes: () => Set<number>;
  getExpandedLiveNodes?: () => Set<string>;
  getLiveSelection?: () => { livePartId: number | null; liveNodeKey: string | null };
  clearLiveSelection?: () => void;
  getThemeKey?: () => 'light' | 'dark';
  getFilterQuery?: () => string;
  getLiveExtrasFor?: (node: ExplorerNodeData) => ExplorerLiveExtra[];
  shouldHideNode?: (node: ExplorerNodeData) => boolean;
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string;
  onSelectPrimary?: (primaryId: number, selectedIds: number[]) => void;
  onRenderProperties?: () => void;
  onRenderRibbon?: () => void;
  onActivateNode?: (id: number) => void;
  onBeginRename?: (id: number) => void;
  onDeleteSelected?: () => void;
  onExpandChanged?: (id: number, expanded: boolean) => void;
}

export interface StudioExplorerController {
  render: (force?: boolean) => ExplorerRenderStats;
  updateSubtree: (parentId: number) => ExplorerRenderStats;
  updateRowName: (id: number, name: string) => boolean;
  setSelection: (ids: number[], opts?: ExplorerSelectionOpts) => void;
  selectInstance: (id: number, opts?: SelectExplorerInstanceOpts) => void;
  expandParentsOf: (id: number) => boolean;
  syncCursorFromMouse: (id: number, opts?: { focusTree?: boolean }) => void;
  installKeyboardNav: () => () => void;
  getStats: () => ExplorerRenderStats;
  destroy: () => void;
}

interface FlattenedRowSpec {
  key: string;
  kind: 'exp' | 'live-part' | 'live-node';
  id: number;
  parentId: number;
  livePartId?: number;
  liveNodeKey?: string;
  name: string;
  className: string;
  icon: string;
  depth: number;
  hasKids: boolean;
  open: boolean;
  selected: boolean;
  draggable: boolean;
  themeKey: 'light' | 'dark';
}

interface CachedRowEntry {
  el: HTMLElement;
  sig: string;
  spec: FlattenedRowSpec;
}

function escapeAttr(s: string): string {
  return s
    .replace(/&/g, '&amp;')
    .replace(/"/g, '&quot;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;');
}

function getTreeEl(host?: StudioExplorerHost | null): HTMLElement | null {
  if (host?.treeEl) return host.treeEl;
  if (typeof document === 'undefined') return null;
  return document.querySelector(EXPLORER_TREE_SELECTOR) as HTMLElement | null;
}

function getPropsEl(host?: StudioExplorerHost | null): HTMLElement | null {
  if (host?.propsEl) return host.propsEl;
  if (typeof document === 'undefined') return null;
  return document.querySelector(PROPERTIES_BODY_SELECTOR) as HTMLElement | null;
}

function isRowVisibleInContainer(container: HTMLElement, row: HTMLElement): boolean {
  const cRect = container.getBoundingClientRect();
  const rRect = row.getBoundingClientRect();
  if (cRect.height <= 0 || rRect.height <= 0) return false;
  return rRect.top >= cRect.top && rRect.bottom <= cRect.bottom;
}

function scrollRowIntoViewIfNeeded(container: HTMLElement, row: HTMLElement | null): void {
  if (!row) return;
  if (!isRowVisibleInContainer(container, row)) {
    row.scrollIntoView({ block: 'nearest' });
  }
}

function findRowById(container: HTMLElement, id: number): HTMLElement | null {
  return (
    (container.querySelector(`.${EXPLORER_ROW_CLASS}[data-exp-id="${id}"]`) as HTMLElement | null) ||
    (container.querySelector(`.${EXPLORER_ROW_CLASS}[data-explorer-id="${id}"]`) as HTMLElement | null)
  );
}

function rowSignature(spec: FlattenedRowSpec): string {
  return `${spec.kind}|${spec.id}|${spec.depth}|${spec.hasKids ? 1 : 0}|${spec.open ? 1 : 0}|${spec.draggable ? 1 : 0}|${spec.themeKey}|${spec.className}|${spec.icon}|${spec.name}`;
}

function createRowElement(
  spec: FlattenedRowSpec,
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string,
): HTMLElement {
  const row = document.createElement('div');
  row.className =
    spec.kind === 'exp'
      ? `${EXPLORER_ROW_CLASS}${spec.selected ? ` ${EXPLORER_SELECTED_CLASS}` : ''}`
      : `${EXPLORER_ROW_CLASS} st-exp-row-live${spec.selected ? ` ${EXPLORER_SELECTED_CLASS}` : ''}`;
  row.style.paddingLeft = `${spec.depth * EXPLORER_INDENT_PX + EXPLORER_BASE_PAD_PX}px`;
  row.style.height = `${EXPLORER_ROW_HEIGHT_PX}px`;
  row.dataset.depth = String(spec.depth);
  row.style.setProperty('--exp-depth', String(spec.depth));

  if (spec.kind === 'exp') {
    row.dataset.expId = String(spec.id);
    row.dataset.explorerId = String(spec.id);
    if (spec.draggable) row.draggable = true;
  } else if (spec.kind === 'live-part' && spec.livePartId !== undefined) {
    row.dataset.livePartId = String(spec.livePartId);
  } else if (spec.kind === 'live-node' && spec.liveNodeKey !== undefined) {
    row.dataset.liveNode = spec.liveNodeKey;
  }

  // Twisty
  const twisty = document.createElement('span');
  twisty.className = 'st-exp-twisty';
  if (spec.kind === 'exp') {
    twisty.dataset.twistyId = String(spec.id);
  } else if (spec.kind === 'live-node' && spec.hasKids && spec.liveNodeKey) {
    twisty.dataset.liveTwisty = spec.liveNodeKey;
  }
  if (spec.hasKids) {
    const img = document.createElement('img');
    img.className = 'st-exp-twisty-img';
    img.src = `/studio-icons/nextgen/explorer/${spec.themeKey}/${spec.open ? 'expanded' : 'collapsed'}.png`;
    img.alt = '';
    img.width = EXPLORER_TWISTY_SIZE_PX;
    img.height = EXPLORER_TWISTY_SIZE_PX;
    img.draggable = false;
    twisty.appendChild(img);
  }
  row.appendChild(twisty);

  // Class icon
  if (renderClassIconHtml) {
    const tpl = document.createElement('template');
    tpl.innerHTML = renderClassIconHtml(spec.className, spec.icon, 'st-exp-icon').trim();
    const iconEl = tpl.content.firstElementChild;
    if (iconEl) {
      if (iconEl instanceof HTMLElement) {
        iconEl.style.width = '16px';
        iconEl.style.height = '16px';
      }
      row.appendChild(iconEl);
    }
  } else {
    const nextGenSrc = getNextGenClassIcon(spec.className, spec.themeKey === 'dark' ? 'dark' : 'light');
    if (nextGenSrc) {
      const iconImg = document.createElement('img');
      iconImg.className = 'st-exp-icon';
      iconImg.src = nextGenSrc;
      iconImg.alt = '';
      iconImg.width = 16;
      iconImg.height = 16;
      iconImg.style.width = '16px';
      iconImg.style.height = '16px';
      iconImg.draggable = false;
      iconImg.dataset.className = spec.className;
      row.appendChild(iconImg);
    } else {
      const iconEl = document.createElement('span');
      iconEl.className = 'st-exp-icon';
      iconEl.style.width = '16px';
      iconEl.style.height = '16px';
      iconEl.dataset.className = spec.className;
      row.appendChild(iconEl);
    }
  }

  // Name
  const nameEl = document.createElement('span');
  nameEl.className = 'st-exp-name';
  nameEl.textContent = spec.name;
  row.appendChild(nameEl);

  // Insert (+) button for regular DataModel rows
  if (spec.kind === 'exp') {
    const addBtn = document.createElement('button');
    addBtn.type = 'button';
    addBtn.className = 'st-exp-add-btn';
    addBtn.dataset.expAdd = String(spec.id);
    addBtn.title = 'Insert Object...';
    addBtn.setAttribute('aria-label', 'Insert Object');
    const plusImg = document.createElement('img');
    plusImg.src = `/studio-icons/nextgen/explorer/${spec.themeKey}/insertObject.png`;
    plusImg.alt = '';
    plusImg.width = 12;
    plusImg.height = 12;
    plusImg.draggable = false;
    addBtn.appendChild(plusImg);
    row.appendChild(addBtn);
  }

  return row;
}

function patchRowElement(
  el: HTMLElement,
  prev: FlattenedRowSpec,
  next: FlattenedRowSpec,
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string,
): void {
  if (prev.depth !== next.depth) {
    el.style.paddingLeft = `${next.depth * EXPLORER_INDENT_PX + EXPLORER_BASE_PAD_PX}px`;
    el.dataset.depth = String(next.depth);
    el.style.setProperty('--exp-depth', String(next.depth));
  }
  if (prev.draggable !== next.draggable) {
    el.draggable = next.draggable;
  }
  if (prev.selected !== next.selected) {
    el.classList.toggle(EXPLORER_SELECTED_CLASS, next.selected);
  }

  // Patch twisty if children/open/theme/liveNodeKey changed
  if (
    prev.hasKids !== next.hasKids ||
    prev.open !== next.open ||
    prev.themeKey !== next.themeKey ||
    prev.liveNodeKey !== next.liveNodeKey
  ) {
    const twisty = el.querySelector('.st-exp-twisty') as HTMLElement | null;
    if (twisty) {
      if (next.kind === 'exp') {
        twisty.dataset.twistyId = String(next.id);
      } else if (next.kind === 'live-node') {
        if (next.hasKids && next.liveNodeKey) {
          twisty.dataset.liveTwisty = next.liveNodeKey;
        } else {
          delete twisty.dataset.liveTwisty;
        }
      }
      if (next.hasKids) {
        let img = twisty.querySelector('img.st-exp-twisty-img') as HTMLImageElement | null;
        if (!img) {
          img = document.createElement('img');
          img.className = 'st-exp-twisty-img';
          img.alt = '';
          img.width = EXPLORER_TWISTY_SIZE_PX;
          img.height = EXPLORER_TWISTY_SIZE_PX;
          img.draggable = false;
          twisty.appendChild(img);
        }
        const wantSrc = `/studio-icons/nextgen/explorer/${next.themeKey}/${next.open ? 'expanded' : 'collapsed'}.png`;
        if (!img.src.endsWith(wantSrc)) img.src = wantSrc;
      } else {
        twisty.innerHTML = '';
      }
    }
  }

  // Patch class icon if className, icon, or fallback theme changed
  if (
    prev.className !== next.className ||
    prev.icon !== next.icon ||
    (!renderClassIconHtml && prev.themeKey !== next.themeKey)
  ) {
    const oldIcon = el.querySelector('.st-exp-icon');
    if (oldIcon) {
      if (renderClassIconHtml) {
        const tpl = document.createElement('template');
        tpl.innerHTML = renderClassIconHtml(next.className, next.icon, 'st-exp-icon').trim();
        const newIcon = tpl.content.firstElementChild;
        if (newIcon) {
          if (newIcon instanceof HTMLElement) {
            newIcon.style.width = '16px';
            newIcon.style.height = '16px';
          }
          oldIcon.replaceWith(newIcon);
        }
      } else {
        const nextGenSrc = getNextGenClassIcon(next.className, next.themeKey === 'dark' ? 'dark' : 'light');
        if (nextGenSrc) {
          const iconImg = document.createElement('img');
          iconImg.className = 'st-exp-icon';
          iconImg.src = nextGenSrc;
          iconImg.alt = '';
          iconImg.width = 16;
          iconImg.height = 16;
          iconImg.style.width = '16px';
          iconImg.style.height = '16px';
          iconImg.draggable = false;
          iconImg.dataset.className = next.className;
          oldIcon.replaceWith(iconImg);
        } else {
          const iconEl = document.createElement('span');
          iconEl.className = 'st-exp-icon';
          iconEl.style.width = '16px';
          iconEl.style.height = '16px';
          iconEl.dataset.className = next.className;
          oldIcon.replaceWith(iconEl);
        }
      }
    }
  }

  // Patch name: never clobber an active inline rename <input>
  if (prev.name !== next.name && !el.querySelector('.st-exp-rename-input')) {
    const nameEl = el.querySelector('.st-exp-name') as HTMLElement | null;
    if (nameEl) nameEl.textContent = next.name;
  }

  // Patch add-button icon on theme change
  if (next.kind === 'exp' && prev.themeKey !== next.themeKey) {
    const addImg = el.querySelector('.st-exp-add-btn img') as HTMLImageElement | null;
    if (addImg) {
      addImg.src = `/studio-icons/nextgen/explorer/${next.themeKey}/insertObject.png`;
    }
  }
}

export function createStudioExplorerController(host: StudioExplorerHost): StudioExplorerController {
  ensureExplorerScopedStyles();
  const rowCache = new Map<string, CachedRowEntry>();
  const domSelectedIds = new Set<number>();
  let cursorId = 0;
  let anchorId = 0;
  let typeaheadBuf = '';
  let typeaheadTimer: number | null = null;
  let keyNavCleanup: (() => void) | null = null;
  let destroyed = false;

  let lastStats: ExplorerRenderStats = {
    totalVisibleRows: 0,
    createdRows: 0,
    patchedRows: 0,
    removedRows: 0,
    reusedRows: 0,
    lastRenderMs: 0,
  };

  function buildIndex(): {
    byId: Map<number, ExplorerNodeData>;
    byParent: Map<number, ExplorerNodeData[]>;
  } {
    const byId = new Map<number, ExplorerNodeData>();
    const byParent = new Map<number, ExplorerNodeData[]>();
    const nodes = host.getNodes() || [];
    for (const n of nodes) {
      byId.set(n.id, n);
      let list = byParent.get(n.parentId);
      if (!list) {
        list = [];
        byParent.set(n.parentId, list);
      }
      list.push(n);
    }
    return { byId, byParent };
  }

  function buildFlattenedSpecs(): FlattenedRowSpec[] {
    const { byId, byParent } = buildIndex();
    const expanded = host.getExpandedNodes();
    const expandedLive = host.getExpandedLiveNodes?.() ?? new Set<string>();
    const liveSel = host.getLiveSelection?.() ?? { livePartId: null, liveNodeKey: null };
    const selectedIds = host.getSelectedIds();
    const primarySelId = host.getSelectedId();
    const themeKey = host.getThemeKey?.() ?? 'light';
    const rawQuery = (host.getFilterQuery?.() ?? host.filterInputEl?.value ?? '').trim().toLowerCase();

    const keepIds = new Set<number>();
    if (rawQuery) {
      for (const n of byId.values()) {
        if (n.name.toLowerCase().includes(rawQuery) || n.className.toLowerCase().includes(rawQuery)) {
          let cur: ExplorerNodeData | undefined = n;
          const seen = new Set<number>();
          while (cur && !seen.has(cur.id)) {
            seen.add(cur.id);
            keepIds.add(cur.id);
            cur = cur.parentId ? byId.get(cur.parentId) : undefined;
          }
        }
      }
    }

    const specs: FlattenedRowSpec[] = [];

    const walkLiveExtras = (items: ExplorerLiveExtra[], parentId: number, depth: number) => {
      for (const ex of items) {
        const hasKids = Boolean(ex.children && ex.children.length > 0);
        const open = Boolean(ex.liveNodeKey && expandedLive.has(ex.liveNodeKey));
        const isLiveSel =
          (ex.livePartId !== undefined && liveSel.livePartId === ex.livePartId) ||
          (ex.liveNodeKey !== undefined && liveSel.liveNodeKey === ex.liveNodeKey);
        const isPart = ex.livePartId !== undefined;
        const key = isPart
          ? `live-part:${ex.livePartId}`
          : `live-node:${escapeAttr(ex.liveNodeKey || `${parentId}:${ex.label}`)}`;
        specs.push({
          key,
          kind: isPart ? 'live-part' : 'live-node',
          id: isPart ? (ex.livePartId as number) : 0,
          parentId,
          livePartId: ex.livePartId,
          liveNodeKey: ex.liveNodeKey,
          name: ex.label,
          className: ex.className,
          icon: ex.icon,
          depth,
          hasKids,
          open,
          selected: isLiveSel,
          draggable: false,
          themeKey,
        });
        if (hasKids && open && ex.children) {
          walkLiveExtras(ex.children, parentId, depth + 1);
        }
      }
    };

    const walk = (parentId: number, depth: number) => {
      const children = byParent.get(parentId);
      if (!children) return;
      for (const n of children) {
        if (rawQuery && !keepIds.has(n.id)) continue;
        if (host.shouldHideNode?.(n)) continue;
        const kids = byParent.get(n.id) || [];
        const extras = host.getLiveExtrasFor?.(n) || [];
        const hasKids = kids.length > 0 || extras.length > 0;
        const open = rawQuery ? true : expanded.has(n.id);
        const isSel =
          liveSel.livePartId === null &&
          liveSel.liveNodeKey === null &&
          (selectedIds.size > 0 ? selectedIds.has(n.id) : primarySelId === n.id);
        specs.push({
          key: `exp:${n.id}`,
          kind: 'exp',
          id: n.id,
          parentId: n.parentId,
          name: n.name,
          className: n.className,
          icon: n.icon,
          depth,
          hasKids,
          open,
          selected: isSel,
          draggable: n.id >= 100,
          themeKey,
        });
        if (hasKids && open) {
          walk(n.id, depth + 1);
          if (extras.length > 0) {
            walkLiveExtras(extras, n.id, depth + 1);
          }
        }
      }
    };

    walk(0, 0);
    return specs;
  }

  function reconcileDom(specs: FlattenedRowSpec[], force = false): ExplorerRenderStats {
    const t0 = typeof performance !== 'undefined' ? performance.now() : Date.now();
    const tree = getTreeEl(host);
    if (!tree || destroyed) {
      return lastStats;
    }

    let createdRows = 0;
    let patchedRows = 0;
    let removedRows = 0;
    let reusedRows = 0;

    // Adopt any existing rows rendered by studio-wasm-ui.ts if our cache is empty
    // so the very first incremental pass doesn't need to recreate everything.
    if (force) {
      rowCache.clear();
    } else if (rowCache.size === 0 && tree.childElementCount > 0) {
      const existing = tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}`);
      existing.forEach((el) => {
        const expId = el.dataset.expId ? Number(el.dataset.expId) : 0;
        const livePid = el.dataset.livePartId ? Number(el.dataset.livePartId) : 0;
        const liveKey = el.dataset.liveNode || '';
        const key =
          expId > 0
            ? `exp:${expId}`
            : livePid > 0
              ? `live-part:${livePid}`
              : liveKey
                ? `live-node:${escapeAttr(liveKey)}`
                : '';
        if (!key) return;
        const padLeft = parseInt(el.style.paddingLeft || String(EXPLORER_BASE_PAD_PX), 10);
        const depth = Math.max(0, Math.round((padLeft - EXPLORER_BASE_PAD_PX) / EXPLORER_INDENT_PX));
        const nameText = el.querySelector('.st-exp-name')?.textContent || '';
        const twistyImg = el.querySelector('.st-exp-twisty-img') as HTMLImageElement | null;
        const hasKids = Boolean(twistyImg);
        const open = Boolean(twistyImg?.src.includes('expanded'));
        const themeKey: 'light' | 'dark' = twistyImg?.src.includes('/dark/') || twistyImg?.src.includes('_dark') ? 'dark' : 'light';
        const adopted: FlattenedRowSpec = {
          key,
          kind: expId > 0 ? 'exp' : livePid > 0 ? 'live-part' : 'live-node',
          id: expId || livePid,
          parentId: 0,
          livePartId: livePid || undefined,
          liveNodeKey: liveKey || undefined,
          name: nameText,
          className: '',
          icon: '',
          depth,
          hasKids,
          open,
          selected: el.classList.contains(EXPLORER_SELECTED_CLASS),
          draggable: el.draggable,
          themeKey,
        };
        rowCache.set(key, { el, sig: '', spec: adopted });
      });
    }

    const nextKeys = new Set<string>();
    for (const s of specs) nextKeys.add(s.key);

    // Remove rows no longer visible
    for (const [key, entry] of rowCache.entries()) {
      if (!nextKeys.has(key)) {
        entry.el.remove();
        rowCache.delete(key);
        removedRows++;
      }
    }

    // Remove any untracked stray elements if force-rebuilding
    if (force) {
      tree.textContent = '';
    }

    domSelectedIds.clear();

    // Reconcile order and attributes in a single forward pass
    let cursorNode: ChildNode | null = tree.firstChild;
    for (let i = 0; i < specs.length; i++) {
      const spec = specs[i];
      if (spec.kind === 'exp' && spec.selected) {
        domSelectedIds.add(spec.id);
      }
      const sig = rowSignature(spec);
      let entry = rowCache.get(spec.key);
      if (!entry) {
        const el = createRowElement(spec, host.renderClassIconHtml);
        entry = { el, sig, spec };
        rowCache.set(spec.key, entry);
        createdRows++;
      } else {
        reusedRows++;
        if (entry.sig !== sig || entry.spec.selected !== spec.selected) {
          patchRowElement(entry.el, entry.spec, spec, host.renderClassIconHtml);
          entry.sig = sig;
          entry.spec = spec;
          patchedRows++;
        }
      }

      if (entry.el !== cursorNode) {
        tree.insertBefore(entry.el, cursorNode);
      } else {
        cursorNode = cursorNode.nextSibling;
      }
    }

    // Trim any leftover trailing nodes not in specs
    while (cursorNode) {
      const next = cursorNode.nextSibling;
      if (cursorNode instanceof HTMLElement && !nextKeys.has(rowKeyOfEl(cursorNode))) {
        cursorNode.remove();
        removedRows++;
      }
      cursorNode = next;
    }

    const dt = (typeof performance !== 'undefined' ? performance.now() : Date.now()) - t0;
    lastStats = {
      totalVisibleRows: specs.length,
      createdRows,
      patchedRows,
      removedRows,
      reusedRows,
      lastRenderMs: dt,
    };
    return lastStats;
  }

  function rowKeyOfEl(el: HTMLElement): string {
    if (el.dataset.expId) return `exp:${el.dataset.expId}`;
    if (el.dataset.livePartId) return `live-part:${el.dataset.livePartId}`;
    if (el.dataset.liveNode) return `live-node:${escapeAttr(el.dataset.liveNode)}`;
    return '';
  }

  function render(force = false): ExplorerRenderStats {
    const specs = buildFlattenedSpecs();
    return reconcileDom(specs, force);
  }

  function updateSubtree(parentId: number): ExplorerRenderStats {
    // Keyed reconciliation reuses every row outside the changed subtree with
    // zero DOM mutations (sig equality short-circuit), while patching/inserting/
    // removing only rows under parentId.
    const t0 = typeof performance !== 'undefined' ? performance.now() : Date.now();
    const specs = buildFlattenedSpecs();
    const stats = reconcileDom(specs, false);
    if (parentId > 0) {
      // Ensure parent twisty reflects current child count / open state
      const entry = rowCache.get(`exp:${parentId}`);
      if (entry) {
        const spec = specs.find((s) => s.key === `exp:${parentId}`);
        if (spec) {
          const sig = rowSignature(spec);
          if (entry.sig !== sig) {
            patchRowElement(entry.el, entry.spec, spec, host.renderClassIconHtml);
            entry.sig = sig;
            entry.spec = spec;
          }
        }
      }
    }
    stats.lastRenderMs = (typeof performance !== 'undefined' ? performance.now() : Date.now()) - t0;
    lastStats = stats;
    return stats;
  }

  function updateRowName(id: number, name: string): boolean {
    const tree = getTreeEl(host);
    if (!tree) return false;
    const entry = rowCache.get(`exp:${id}`);
    const el = entry?.el || findRowById(tree, id);
    if (!el) return false;
    if (!el.querySelector('.st-exp-rename-input')) {
      const nameEl = el.querySelector('.st-exp-name') as HTMLElement | null;
      if (nameEl) nameEl.textContent = name;
    }
    if (entry) {
      entry.spec = { ...entry.spec, name };
      entry.sig = rowSignature(entry.spec);
    }
    return true;
  }

  function expandParentsOf(id: number): boolean {
    if (id <= 0) return false;
    const { byId } = buildIndex();
    const expanded = host.getExpandedNodes();
    let changed = false;
    const visited = new Set<number>();
    let cur = byId.get(id);
    while (cur && cur.parentId > 0 && !visited.has(cur.parentId)) {
      visited.add(cur.parentId);
      if (!expanded.has(cur.parentId)) {
        expanded.add(cur.parentId);
        host.onExpandChanged?.(cur.parentId, true);
        changed = true;
      }
      cur = byId.get(cur.parentId);
    }
    return changed;
  }

  function applySelectionClassesOnly(nextIds: Set<number>): void {
    const tree = getTreeEl(host);
    if (!tree) return;

    // Clear any previously selected live rows when selecting DataModel instances
    if (nextIds.size > 0) {
      tree.querySelectorAll<HTMLElement>(`.st-exp-row-live.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
        el.classList.remove(EXPLORER_SELECTED_CLASS);
        const key = rowKeyOfEl(el);
        const entry = rowCache.get(key);
        if (entry) entry.spec = { ...entry.spec, selected: false };
      });
    }

    // Remove .is-selected only from rows leaving selection
    for (const prevId of Array.from(domSelectedIds)) {
      if (!nextIds.has(prevId)) {
        const entry = rowCache.get(`exp:${prevId}`);
        const el = entry?.el || findRowById(tree, prevId);
        if (el) el.classList.remove(EXPLORER_SELECTED_CLASS);
        if (entry) entry.spec = { ...entry.spec, selected: false };
        domSelectedIds.delete(prevId);
      }
    }

    // Also clear any untracked .is-selected rows (e.g. if studio-wasm-ui.ts rendered directly)
    tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}[data-exp-id]`).forEach((el) => {
      const rid = Number(el.dataset.expId || 0);
      if (!nextIds.has(rid)) {
        el.classList.remove(EXPLORER_SELECTED_CLASS);
        const entry = rowCache.get(`exp:${rid}`);
        if (entry) entry.spec = { ...entry.spec, selected: false };
      }
    });

    // Add .is-selected only to rows entering selection
    for (const nextId of nextIds) {
      const entry = rowCache.get(`exp:${nextId}`);
      const el = entry?.el || findRowById(tree, nextId);
      if (el && !el.classList.contains(EXPLORER_SELECTED_CLASS)) {
        el.classList.add(EXPLORER_SELECTED_CLASS);
      }
      if (entry) entry.spec = { ...entry.spec, selected: true };
      domSelectedIds.add(nextId);
    }
  }

  function setSelection(ids: number[], opts?: ExplorerSelectionOpts): void {
    const cleanIds: number[] = [];
    const seen = new Set<number>();
    for (const raw of ids) {
      const n = Number(raw);
      if (Number.isFinite(n) && n > 0 && !seen.has(n)) {
        seen.add(n);
        cleanIds.push(n);
      }
    }

    const primaryId = cleanIds.length > 0 ? cleanIds[cleanIds.length - 1] : 0;
    const expandParents = opts?.expandParents ?? false;
    const scrollIntoView = opts?.scrollIntoView ?? false;
    const syncHost = opts?.syncHost ?? true;

    host.clearLiveSelection?.();

    const hostSel = host.getSelectedIds();
    hostSel.clear();
    for (const id of cleanIds) hostSel.add(id);

    if (primaryId > 0) {
      cursorId = primaryId;
      if (cleanIds.length === 1) anchorId = primaryId;
    }

    const tree = getTreeEl(host);
    let expandedAny = false;
    if (expandParents && cleanIds.length > 0) {
      for (const id of cleanIds) {
        if (expandParentsOf(id)) expandedAny = true;
      }
    }

    // Only touch tree structure if a parent was expanded or a target row isn't mounted yet
    const missingRow = Boolean(tree && primaryId > 0 && !findRowById(tree, primaryId));
    if (expandedAny || missingRow) {
      render(false);
    } else {
      // Fast path: O(k) class toggle, zero DOM rebuild
      applySelectionClassesOnly(seen);
    }

    if (syncHost) {
      host.onSelectPrimary?.(primaryId, cleanIds);
      host.onRenderProperties?.();
      host.onRenderRibbon?.();
    }

    if (scrollIntoView && tree && primaryId > 0) {
      scrollRowIntoViewIfNeeded(tree, findRowById(tree, primaryId));
    }
  }

  function selectInstance(id: number, opts?: SelectExplorerInstanceOpts): void {
    const targetId = Number(id) || 0;
    setSelection(targetId > 0 ? [targetId] : [], {
      expandParents: opts?.expandParents ?? true,
      scrollIntoView: opts?.scrollIntoView ?? true,
      syncHost: opts?.syncHost ?? true,
    });
    if (opts?.focusTree) {
      const tree = getTreeEl(host);
      if (tree && document.activeElement !== tree) {
        tree.focus({ preventScroll: true });
      }
    }
  }

  function syncCursorFromMouse(id: number, opts?: { focusTree?: boolean }): void {
    if (id > 0) {
      cursorId = id;
      anchorId = id;
    }
    if (opts?.focusTree !== false) {
      const tree = getTreeEl(host);
      if (tree && document.activeElement !== tree) {
        tree.focus({ preventScroll: true });
      }
    }
  }

  function getVisibleExpRows(tree: HTMLElement): HTMLElement[] {
    return Array.from(tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}[data-exp-id]`));
  }

  function installKeyboardNav(): () => void {
    if (keyNavCleanup) {
      keyNavCleanup();
      keyNavCleanup = null;
    }
    const tree = getTreeEl(host);
    if (!tree) return () => {};

    const onKeyDown = (ev: KeyboardEvent) => {
      // Do not hijack typing inside an inline rename input
      const target = ev.target as HTMLElement | null;
      if (target && (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable)) {
        return;
      }

      const rows = getVisibleExpRows(tree);
      if (rows.length === 0) return;

      const activeId = cursorId || host.getSelectedId() || 0;
      const curIdx = rows.findIndex((r) => Number(r.dataset.expId) === activeId);

      const moveToIndex = (nextIdx: number, extendRange: boolean) => {
        const clamped = Math.max(0, Math.min(rows.length - 1, nextIdx));
        const nextRow = rows[clamped];
        if (!nextRow) return;
        const nextId = Number(nextRow.dataset.expId || 0);
        if (nextId <= 0) return;

        if (extendRange) {
          const baseAnchor = anchorId || activeId || nextId;
          const aIdx = rows.findIndex((r) => Number(r.dataset.expId) === baseAnchor);
          const lo = Math.min(aIdx >= 0 ? aIdx : clamped, clamped);
          const hi = Math.max(aIdx >= 0 ? aIdx : clamped, clamped);
          const rangeIds: number[] = [];
          for (let i = lo; i <= hi; i++) {
            const rid = Number(rows[i].dataset.expId || 0);
            if (rid > 0) rangeIds.push(rid);
          }
          anchorId = baseAnchor;
          cursorId = nextId;
          setSelection(rangeIds, { scrollIntoView: true, expandParents: false, syncHost: true });
        } else {
          anchorId = nextId;
          cursorId = nextId;
          setSelection([nextId], { scrollIntoView: true, expandParents: false, syncHost: true });
        }
      };

      if (ev.key === 'ArrowDown') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(curIdx < 0 ? 0 : curIdx + 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'ArrowUp') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(curIdx < 0 ? rows.length - 1 : curIdx - 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'Home') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(0, ev.shiftKey);
        return;
      }

      if (ev.key === 'End') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(rows.length - 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'ArrowRight' && activeId > 0) {
        ev.preventDefault();
        ev.stopPropagation();
        const { byParent } = buildIndex();
        const expanded = host.getExpandedNodes();
        const kids = byParent.get(activeId) || [];
        const activeNode = host.getNodes().find((n) => n.id === activeId);
        const extras = activeNode ? host.getLiveExtrasFor?.(activeNode) || [] : [];
        if (kids.length > 0 || extras.length > 0) {
          if (!expanded.has(activeId)) {
            expanded.add(activeId);
            host.onExpandChanged?.(activeId, true);
            updateSubtree(activeId);
          } else if (kids.length > 0) {
            // Already expanded: move focus/selection to first child
            moveToIndex(curIdx + 1, false);
          }
        }
        return;
      }

      if (ev.key === 'ArrowLeft' && activeId > 0) {
        ev.preventDefault();
        ev.stopPropagation();
        const { byId } = buildIndex();
        const expanded = host.getExpandedNodes();
        if (expanded.has(activeId)) {
          expanded.delete(activeId);
          host.onExpandChanged?.(activeId, false);
          updateSubtree(activeId);
        } else {
          // Already collapsed or leaf: jump to parent row
          const node = byId.get(activeId);
          if (node && node.parentId > 0) {
            const parentIdx = rows.findIndex((r) => Number(r.dataset.expId) === node.parentId);
            if (parentIdx >= 0) {
              moveToIndex(parentIdx, false);
            }
          }
        }
        return;
      }

      if (ev.key === 'Enter' && activeId > 0) {
        ev.preventDefault();
        ev.stopPropagation();
        host.onActivateNode?.(activeId);
        return;
      }

      if (ev.key === 'F2' && activeId >= 100) {
        ev.preventDefault();
        ev.stopPropagation();
        host.onBeginRename?.(activeId);
        return;
      }

      if (ev.key === 'Delete' || ev.key === 'Backspace') {
        const hasLivePart = (host.getLiveSelection?.()?.livePartId ?? null) !== null;
        const hasSel = activeId > 0 || host.getSelectedIds().size > 0 || hasLivePart;
        if (hasSel) {
          ev.preventDefault();
          ev.stopPropagation();
          host.onDeleteSelected?.();
        }
        return;
      }

      // Type-to-search (printable single character, no Ctrl/Meta/Alt)
      if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
        const ch = ev.key.toLowerCase();
        if (typeaheadTimer !== null) window.clearTimeout(typeaheadTimer);
        const repeatedSingle = typeaheadBuf.length === 1 && typeaheadBuf === ch;
        typeaheadBuf = repeatedSingle ? ch : typeaheadBuf + ch;
        typeaheadTimer = window.setTimeout(() => {
          typeaheadBuf = '';
          typeaheadTimer = null;
        }, 700);

        const startIdx = repeatedSingle ? (curIdx + 1) % rows.length : Math.max(0, curIdx);
        let matchIdx = -1;
        // Prefer prefix match first
        for (let offset = 0; offset < rows.length; offset++) {
          const i = (startIdx + offset) % rows.length;
          const label = (rows[i].querySelector('.st-exp-name')?.textContent || '').trim().toLowerCase();
          if (label.startsWith(typeaheadBuf)) {
            matchIdx = i;
            break;
          }
        }
        // Fallback to substring match
        if (matchIdx < 0 && typeaheadBuf.length > 1) {
          for (let offset = 0; offset < rows.length; offset++) {
            const i = (startIdx + offset) % rows.length;
            const label = (rows[i].querySelector('.st-exp-name')?.textContent || '').trim().toLowerCase();
            if (label.includes(typeaheadBuf)) {
              matchIdx = i;
              break;
            }
          }
        }
        if (matchIdx >= 0) {
          ev.preventDefault();
          ev.stopPropagation();
          moveToIndex(matchIdx, false);
        }
      }
    };

    const onMouseDown = (ev: MouseEvent) => {
      const row = (ev.target as HTMLElement | null)?.closest(`.${EXPLORER_ROW_CLASS}[data-exp-id]`) as HTMLElement | null;
      if (!row) return;
      // Middle-click on an Explorer row suppresses autoscroll and never triggers a tree re-render.
      if (ev.button === 1) {
        ev.preventDefault();
        return;
      }
      if (ev.button === 0) {
        const id = Number(row.dataset.expId || 0);
        if (id > 0) syncCursorFromMouse(id, { focusTree: true });
      }
    };

    const onAuxClick = (ev: MouseEvent) => {
      if (ev.button !== 1) return;
      const row = (ev.target as HTMLElement | null)?.closest(`.${EXPLORER_ROW_CLASS}`) as HTMLElement | null;
      if (row) {
        ev.preventDefault();
        ev.stopPropagation();
      }
    };

    tree.addEventListener('keydown', onKeyDown);
    tree.addEventListener('mousedown', onMouseDown);
    tree.addEventListener('auxclick', onAuxClick);
    keyNavCleanup = () => {
      tree.removeEventListener('keydown', onKeyDown);
      tree.removeEventListener('mousedown', onMouseDown);
      tree.removeEventListener('auxclick', onAuxClick);
      if (typeaheadTimer !== null) {
        window.clearTimeout(typeaheadTimer);
        typeaheadTimer = null;
      }
    };
    return keyNavCleanup;
  }

  return {
    render,
    updateSubtree,
    updateRowName,
    setSelection,
    selectInstance,
    expandParentsOf,
    syncCursorFromMouse,
    installKeyboardNav,
    getStats: () => ({ ...lastStats }),
    destroy() {
      destroyed = true;
      if (keyNavCleanup) {
        keyNavCleanup();
        keyNavCleanup = null;
      }
      rowCache.clear();
      domSelectedIds.clear();
    },
  };
}

// ---- Module-level singleton helpers (work both bound to host and standalone on DOM) ----

let activeController: StudioExplorerController | null = null;
let activeHost: StudioExplorerHost | null = null;

export function bindExplorerHost(host: StudioExplorerHost): StudioExplorerController {
  if (activeController) {
    activeController.destroy();
  }
  activeHost = host;
  activeController = createStudioExplorerController(host);
  return activeController;
}

export function getExplorerController(): StudioExplorerController | null {
  return activeController;
}

export function selectExplorerInstance(id: number, opts?: SelectExplorerInstanceOpts): void {
  const targetId = Number(id) || 0;
  if (activeController) {
    activeController.selectInstance(targetId, opts);
    return;
  }

  // Standalone DOM fallback when studio-wasm-ui.ts hasn't called bindExplorerHost yet
  const tree = getTreeEl(null);
  if (!tree) return;

  tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
    const rid = Number(el.dataset.expId || el.dataset.explorerId || 0);
    if (rid !== targetId) {
      el.classList.remove(EXPLORER_SELECTED_CLASS);
    }
  });

  if (targetId > 0) {
    const row = findRowById(tree, targetId);
    if (row) {
      row.classList.add(EXPLORER_SELECTED_CLASS);
      if (opts?.scrollIntoView !== false) {
        scrollRowIntoViewIfNeeded(tree, row);
      }
    }
  }

  const propsEl = getPropsEl(null);
  const detail = { ids: targetId > 0 ? [targetId] : [], primaryId: targetId };
  propsEl?.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail }));
  }
}

export function explorerSetSelection(ids: number[], opts?: ExplorerSelectionOpts): void {
  if (activeController) {
    activeController.setSelection(ids, opts);
    return;
  }

  const tree = getTreeEl(null);
  if (!tree) return;
  const clean = new Set<number>();
  let primaryId = 0;
  for (const raw of ids) {
    const n = Number(raw);
    if (Number.isFinite(n) && n > 0) {
      clean.add(n);
      primaryId = n;
    }
  }

  tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
    const rid = Number(el.dataset.expId || el.dataset.explorerId || 0);
    if (!clean.has(rid)) el.classList.remove(EXPLORER_SELECTED_CLASS);
  });

  for (const id of clean) {
    const row = findRowById(tree, id);
    if (row) row.classList.add(EXPLORER_SELECTED_CLASS);
  }

  if (opts?.scrollIntoView && primaryId > 0) {
    scrollRowIntoViewIfNeeded(tree, findRowById(tree, primaryId));
  }

  const propsEl = getPropsEl(null);
  const detail = { ids: Array.from(clean), primaryId };
  propsEl?.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail }));
  }
}

export function explorerRefresh(opts?: ExplorerRefreshOpts): void {
  if (activeController) {
    if (opts?.parentId !== undefined) {
      activeController.updateSubtree(opts.parentId);
    } else {
      activeController.render(Boolean(opts?.force));
    }
    activeHost?.onRenderProperties?.();
    return;
  }

  const tree = getTreeEl(null);
  tree?.dispatchEvent(new CustomEvent('studio:explorer-refresh', { detail: opts || {}, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-refresh', { detail: opts || {} }));
  }
}
