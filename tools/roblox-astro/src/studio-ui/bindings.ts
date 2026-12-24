/**
 * KrunkNative-style declarative DOM binding engine for the Studio UI.
 *
 * Mirrors the DOM-ops and event dispatch contract from:
 *   /home/dev/src/KrunkNative/client/include/html_ui.h
 *   /home/dev/src/KrunkNative/client/include/html_dom.h
 *
 * Supported declarative attributes:
 *   - data-bind-text="path.to.value"
 *   - data-bind-attr="href:path.to.url,title:path.to.label,src:path.to.img"
 *   - data-bind-visible="path.to.bool" (supports leading "!" negation)
 *   - data-bind-class="active:path.to.bool,hidden:!path.to.other"
 *   - data-bind-value="path.to.input" (two-way binding on input/textarea/select)
 *   - data-on="click:handlerName,keydown:onKey" (supports inline literal arg)
 *   - data-list="path.to.array" (clones child <template> with scoped binding)
 */

export type BindingHandler = (
  ev: Event,
  el: HTMLElement,
  arg?: string,
) => void | boolean | Promise<void | boolean>;

export type BindingListener = () => void;

export interface ReactiveStore<T extends Record<string, unknown>> {
  getState(): T;
  get(path: string): unknown;
  set(path: string, value: unknown): void;
  patch(partial: Partial<T>): void;
  subscribe(listener: BindingListener): () => void;
}

export function resolvePath(obj: unknown, path: string): unknown {
  const trimmed = path.trim();
  if (!trimmed) return undefined;
  if (trimmed === '.') return obj;
  const parts = trimmed.split('.');
  let cur: unknown = obj;
  for (const part of parts) {
    if (cur === null || cur === undefined || typeof cur !== 'object') {
      return undefined;
    }
    cur = (cur as Record<string, unknown>)[part];
  }
  return cur;
}

export function setPath(obj: Record<string, unknown>, path: string, value: unknown): void {
  const parts = path.trim().split('.');
  if (parts.length === 0) return;
  let cur: Record<string, unknown> = obj;
  for (let i = 0; i < parts.length - 1; i++) {
    const key = parts[i];
    const next = cur[key];
    if (!next || typeof next !== 'object') {
      cur[key] = {};
    }
    cur = cur[key] as Record<string, unknown>;
  }
  cur[parts[parts.length - 1]] = value;
}

export function createStore<T extends Record<string, unknown>>(initial: T): ReactiveStore<T> {
  const state = initial;
  const listeners = new Set<BindingListener>();
  let scheduled = false;

  const flush = () => {
    scheduled = false;
    for (const listener of listeners) {
      listener();
    }
  };

  const notify = () => {
    if (scheduled) return;
    scheduled = true;
    queueMicrotask(flush);
  };

  return {
    getState() {
      return state;
    },
    get(path: string) {
      return resolvePath(state, path);
    },
    set(path: string, value: unknown) {
      const prev = resolvePath(state, path);
      if (Object.is(prev, value)) return;
      setPath(state, path, value);
      notify();
    },
    patch(partial: Partial<T>) {
      let changed = false;
      for (const [k, v] of Object.entries(partial)) {
        if (!Object.is(state[k], v)) {
          (state as Record<string, unknown>)[k] = v;
          changed = true;
        }
      }
      if (changed) notify();
    },
    subscribe(listener: BindingListener) {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
  };
}

/**
 * Storage helpers mirroring html_storage_get / html_storage_set in html_dom.h.
 */
const STUDIO_STORAGE_PREFIX = 'rbx.studio.';

export function studioStorageGet(key: string): string | null {
  try {
    return window.localStorage.getItem(STUDIO_STORAGE_PREFIX + key);
  } catch {
    return null;
  }
}

export function studioStorageSet(key: string, value: string): void {
  try {
    window.localStorage.setItem(STUDIO_STORAGE_PREFIX + key, value);
  } catch {
    // Ignore quota or sandboxed storage errors.
  }
}

function evalBool(scope: unknown, expr: string): boolean {
  const trimmed = expr.trim();
  if (trimmed.startsWith('!')) {
    return !resolvePath(scope, trimmed.slice(1));
  }
  const eqIdx = trimmed.indexOf('===');
  if (eqIdx > 0) {
    const left = String(resolvePath(scope, trimmed.slice(0, eqIdx)) ?? '');
    const right = trimmed.slice(eqIdx + 3).trim().replace(/^['"]|['"]$/g, '');
    return left === right;
  }
  const neqIdx = trimmed.indexOf('!==');
  if (neqIdx > 0) {
    const left = String(resolvePath(scope, trimmed.slice(0, neqIdx)) ?? '');
    const right = trimmed.slice(neqIdx + 3).trim().replace(/^['"]|['"]$/g, '');
    return left !== right;
  }
  return Boolean(resolvePath(scope, trimmed));
}

function parsePairs(spec: string): Array<[string, string]> {
  const out: Array<[string, string]> = [];
  for (const raw of spec.split(',')) {
    const idx = raw.indexOf(':');
    if (idx <= 0) continue;
    const key = raw.slice(0, idx).trim();
    const val = raw.slice(idx + 1).trim();
    if (key && val) out.push([key, val]);
  }
  return out;
}

function parseEventSpec(spec: string): { event: string; handler: string; arg?: string } | null {
  const colon = spec.indexOf(':');
  if (colon <= 0) return null;
  const event = spec.slice(0, colon).trim();
  const rhs = spec.slice(colon + 1).trim();
  const open = rhs.indexOf('(');
  if (open > 0 && rhs.endsWith(')')) {
    const handler = rhs.slice(0, open).trim();
    const rawArg = rhs.slice(open + 1, -1).trim();
    const arg = rawArg.replace(/^['"]|['"]$/g, '');
    return { event, handler, arg };
  }
  return { event, handler: rhs };
}

export interface BindEngine<T extends Record<string, unknown>> {
  store: ReactiveStore<T>;
  handlers: Record<string, BindingHandler>;
  update(): void;
  setHandler(name: string, fn: BindingHandler): void;
  dispatch(name: string, ev: Event, el: HTMLElement, arg?: string): void;
  destroy(): void;
}

/**
 * Mounts KrunkNative-style declarative bindings onto `root`.
 * Handlers follow html_ui_set_handlers / html_ui_add_handler semantics.
 */
export function mountBindings<T extends Record<string, unknown>>(
  root: HTMLElement,
  store: ReactiveStore<T>,
  initialHandlers: Record<string, BindingHandler> = {},
): BindEngine<T> {
  const handlers: Record<string, BindingHandler> = { ...initialHandlers };
  const boundEvents = new WeakSet<HTMLElement>();
  const boundTwoWay = new WeakSet<HTMLElement>();
  const listTemplates = new Map<HTMLElement, HTMLTemplateElement>();
  const cleanups: Array<() => void> = [];

  const dispatch = (name: string, ev: Event, el: HTMLElement, arg?: string) => {
    const fn = handlers[name];
    if (!fn) return;
    const res = fn(ev, el, arg);
    if (res === false) {
      ev.preventDefault();
    }
  };

  const applyElement = (el: HTMLElement, scope: unknown, rootScope: T) => {
    const textExpr = el.getAttribute('data-bind-text');
    if (textExpr !== null) {
      const val = resolvePath(scope, textExpr);
      const next = val === null || val === undefined ? '' : String(val);
      if (el.textContent !== next) {
        el.textContent = next;
      }
    }

    const attrSpec = el.getAttribute('data-bind-attr');
    if (attrSpec !== null) {
      for (const [attr, path] of parsePairs(attrSpec)) {
        const val = resolvePath(scope, path);
        if (val === null || val === undefined || val === false || val === '') {
          el.removeAttribute(attr);
        } else if (val === true) {
          el.setAttribute(attr, '');
        } else {
          const next = String(val);
          if (el.getAttribute(attr) !== next) {
            el.setAttribute(attr, next);
          }
        }
      }
    }

    const visibleExpr = el.getAttribute('data-bind-visible');
    if (visibleExpr !== null) {
      const show = evalBool(scope, visibleExpr);
      el.hidden = !show;
      el.style.display = show ? '' : 'none';
    }

    const classSpec = el.getAttribute('data-bind-class');
    if (classSpec !== null) {
      for (const [cls, expr] of parsePairs(classSpec)) {
        const on = evalBool(scope, expr);
        el.classList.toggle(cls, on);
      }
    }

    const valExpr = el.getAttribute('data-bind-value');
    if (
      valExpr !== null &&
      (el instanceof HTMLInputElement ||
        el instanceof HTMLTextAreaElement ||
        el instanceof HTMLSelectElement)
    ) {
      const val = resolvePath(scope, valExpr);
      const next = val === null || val === undefined ? '' : String(val);
      if (el instanceof HTMLInputElement && el.type === 'checkbox') {
        el.checked = Boolean(val);
      } else if (document.activeElement !== el && el.value !== next) {
        el.value = next;
      }

      if (!boundTwoWay.has(el) && scope === rootScope) {
        boundTwoWay.add(el);
        const onInput = () => {
          if (el instanceof HTMLInputElement && el.type === 'checkbox') {
            store.set(valExpr, el.checked);
          } else {
            store.set(valExpr, el.value);
          }
        };
        const evName =
          el instanceof HTMLSelectElement || (el instanceof HTMLInputElement && el.type === 'checkbox')
            ? 'change'
            : 'input';
        el.addEventListener(evName, onInput);
        cleanups.push(() => el.removeEventListener(evName, onInput));
      }
    }

    const onSpec = el.getAttribute('data-on');
    if (onSpec !== null && !boundEvents.has(el)) {
      boundEvents.add(el);
      for (const raw of onSpec.split(',')) {
        const parsed = parseEventSpec(raw.trim());
        if (!parsed) continue;
        const listener = (ev: Event) => {
          const itemArg = el.getAttribute('data-item-arg') ?? parsed.arg;
          dispatch(parsed.handler, ev, el, itemArg ?? undefined);
        };
        el.addEventListener(parsed.event, listener);
        cleanups.push(() => el.removeEventListener(parsed.event, listener));
      }
    }
  };

  const updateSubtree = (container: HTMLElement, scope: unknown, rootScope: T) => {
    const nodes = container.querySelectorAll<HTMLElement>(
      '[data-bind-text],[data-bind-attr],[data-bind-visible],[data-bind-class],[data-bind-value],[data-on],[data-list]',
    );
    for (const el of nodes) {
      if (el.closest('[data-list]') && el.closest('[data-list]') !== container && el.closest('[data-list]') !== el) {
        continue;
      }
      if (el.hasAttribute('data-list')) {
        renderList(el, scope, rootScope);
        continue;
      }
      applyElement(el, scope, rootScope);
    }
  };

  const renderList = (listEl: HTMLElement, scope: unknown, rootScope: T) => {
    const path = listEl.getAttribute('data-list');
    if (!path) return;
    let tpl = listTemplates.get(listEl);
    if (!tpl) {
      const found = listEl.querySelector<HTMLTemplateElement>('template');
      if (!found) return;
      tpl = found;
      listTemplates.set(listEl, tpl);
    }

    const items = resolvePath(scope, path);
    const arr = Array.isArray(items) ? items : [];

    // Preserve the template element while replacing rendered items.
    while (listEl.lastChild && listEl.lastChild !== tpl) {
      listEl.removeChild(listEl.lastChild);
    }
    if (!listEl.contains(tpl)) {
      listEl.appendChild(tpl);
    }

    const frag = document.createDocumentFragment();
    for (let i = 0; i < arr.length; i++) {
      const item = arr[i];
      const clone = tpl.content.cloneNode(true) as DocumentFragment;
      const itemScope =
        item && typeof item === 'object'
          ? { ...(item as Record<string, unknown>), $index: i }
          : { $value: item, $index: i };

      const children = Array.from(clone.children) as HTMLElement[];
      for (const child of children) {
        applyElement(child, itemScope, rootScope);
        const desc = child.querySelectorAll<HTMLElement>(
          '[data-bind-text],[data-bind-attr],[data-bind-visible],[data-bind-class],[data-bind-value],[data-on]',
        );
        for (const d of desc) {
          applyElement(d, itemScope, rootScope);
        }
      }
      frag.appendChild(clone);
    }
    listEl.appendChild(frag);
  };

  const update = () => {
    const state = store.getState();
    applyElement(root, state, state);
    updateSubtree(root, state, state);
  };

  const unsub = store.subscribe(update);
  update();

  return {
    store,
    handlers,
    update,
    setHandler(name: string, fn: BindingHandler) {
      handlers[name] = fn;
    },
    dispatch,
    destroy() {
      unsub();
      for (const cleanup of cleanups) {
        cleanup();
      }
      cleanups.length = 0;
    },
  };
}
