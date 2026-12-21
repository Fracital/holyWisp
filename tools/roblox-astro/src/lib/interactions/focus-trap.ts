/**
 * Reusable focus trap + reference-counted body scroll lock for Roblox dialogs
 * and off-canvas sheets ([role="dialog"][aria-modal="true"]).
 *
 * Parity requirements (docs/roblox-parity/interactions.json):
 * - Tab / Shift+Tab cycles strictly inside the active dialog
 * - Body scroll locked via body.modal-open + body.rbx-scroll-locked (zero layout shift)
 * - Escape closes the top-most dialog and restores focus to the trigger element
 */

const FOCUSABLE_SELECTOR = [
  'a[href]',
  'area[href]',
  'button:not([disabled]):not([aria-disabled="true"])',
  'input:not([disabled]):not([type="hidden"])',
  'select:not([disabled])',
  'textarea:not([disabled])',
  'iframe',
  'summary',
  '[tabindex]:not([tabindex="-1"])',
  '[contenteditable="true"]',
].join(',');

let scrollLockDepth = 0;
let savedPaddingRight = '';

export function lockBodyScroll(): void {
  if (typeof document === 'undefined') return;
  scrollLockDepth += 1;
  if (scrollLockDepth > 1) return;
  const scrollbarWidth = window.innerWidth - document.documentElement.clientWidth;
  savedPaddingRight = document.body.style.paddingRight;
  if (scrollbarWidth > 0) {
    document.body.style.paddingRight = `${scrollbarWidth}px`;
  }
  document.body.classList.add('modal-open', 'rbx-scroll-locked');
}

export function unlockBodyScroll(): void {
  if (typeof document === 'undefined' || scrollLockDepth === 0) return;
  scrollLockDepth -= 1;
  if (scrollLockDepth > 0) return;
  document.body.classList.remove('modal-open', 'rbx-scroll-locked');
  document.body.style.paddingRight = savedPaddingRight;
  savedPaddingRight = '';
}

export function getFocusableElements(container: HTMLElement): HTMLElement[] {
  const nodes = Array.from(container.querySelectorAll<HTMLElement>(FOCUSABLE_SELECTOR));
  return nodes.filter((el) => {
    if (el.hidden || el.closest('[hidden]')) return false;
    const style = window.getComputedStyle(el);
    if (style.display === 'none' || style.visibility === 'hidden') return false;
    return el.offsetParent !== null || style.position === 'fixed';
  });
}

export interface FocusTrapOptions {
  initialFocus?: HTMLElement | null;
  returnFocusTo?: HTMLElement | null;
  lockScroll?: boolean;
  onEscape?: () => void;
}

export interface FocusTrapHandle {
  activate: () => void;
  deactivate: () => void;
  isActive: () => boolean;
}

export function createFocusTrap(
  container: HTMLElement,
  options: FocusTrapOptions = {},
): FocusTrapHandle {
  let active = false;
  let previouslyFocused: HTMLElement | null = null;

  const onKeyDown = (e: KeyboardEvent) => {
    if (!active) return;

    if (e.key === 'Escape') {
      if (options.onEscape) {
        e.preventDefault();
        options.onEscape();
      }
      return;
    }

    if (e.key !== 'Tab') return;
    const focusables = getFocusableElements(container);
    if (focusables.length === 0) {
      e.preventDefault();
      container.focus({ preventScroll: true });
      return;
    }

    const first = focusables[0];
    const last = focusables[focusables.length - 1];
    const current = document.activeElement as HTMLElement | null;

    if (e.shiftKey) {
      if (!current || current === first || !container.contains(current)) {
        e.preventDefault();
        last.focus({ preventScroll: true });
      }
    } else if (!current || current === last || !container.contains(current)) {
      e.preventDefault();
      first.focus({ preventScroll: true });
    }
  };

  const activate = () => {
    if (active) return;
    active = true;
    previouslyFocused =
      options.returnFocusTo ??
      (document.activeElement instanceof HTMLElement ? document.activeElement : null);

    if (options.lockScroll !== false) {
      lockBodyScroll();
    }
    document.addEventListener('keydown', onKeyDown, true);

    if (!container.hasAttribute('tabindex')) {
      container.setAttribute('tabindex', '-1');
    }

    window.requestAnimationFrame(() => {
      if (!active) return;
      const target = options.initialFocus ?? getFocusableElements(container)[0] ?? container;
      target.focus({ preventScroll: true });
    });
  };

  const deactivate = () => {
    if (!active) return;
    active = false;
    document.removeEventListener('keydown', onKeyDown, true);
    if (options.lockScroll !== false) {
      unlockBodyScroll();
    }
    const restore = options.returnFocusTo ?? previouslyFocused;
    previouslyFocused = null;
    if (restore && restore.isConnected && typeof restore.focus === 'function') {
      window.requestAnimationFrame(() => {
        restore.focus({ preventScroll: true });
      });
    }
  };

  return {
    activate,
    deactivate,
    isActive: () => active,
  };
}

/**
 * Automatically attaches focus trap + body scroll lock + Escape focus restoration
 * to every `.rbx-modal-backdrop` / `[role="dialog"][aria-modal="true"]` in the page
 * whenever its `hidden` attribute toggles.
 */
export function initModalFocusTraps(): () => void {
  const traps = new WeakMap<HTMLElement, FocusTrapHandle>();

  const syncBackdrop = (backdrop: HTMLElement) => {
    const dialog =
      backdrop.querySelector<HTMLElement>('.rbx-modal, [role="dialog"]') ?? backdrop;
    let trap = traps.get(backdrop);
    if (!trap) {
      trap = createFocusTrap(dialog, {
        lockScroll: true,
        onEscape: () => {
          const closeBtn = backdrop.querySelector<HTMLElement>(
            '[id$="-close"], [data-modal-close], .rbx-modal-close',
          );
          if (closeBtn) {
            closeBtn.click();
          } else {
            backdrop.hidden = true;
          }
        },
      });
      traps.set(backdrop, trap);
    }

    const isOpen = !backdrop.hidden && backdrop.dataset.state !== 'closing';
    if (isOpen && !trap.isActive()) {
      trap.activate();
    } else if (!isOpen && trap.isActive()) {
      trap.deactivate();
    }
  };

  const backdrops = Array.from(
    document.querySelectorAll<HTMLElement>('.rbx-modal-backdrop, [role="dialog"][aria-modal="true"]'),
  );
  backdrops.forEach(syncBackdrop);

  const observer = new MutationObserver((mutations) => {
    for (const m of mutations) {
      if (m.type === 'attributes' && m.target instanceof HTMLElement) {
        const el = m.target;
        if (
          el.classList.contains('rbx-modal-backdrop') ||
          (el.getAttribute('role') === 'dialog' && el.getAttribute('aria-modal') === 'true')
        ) {
          syncBackdrop(el);
        }
      }
    }
  });

  observer.observe(document.body, {
    subtree: true,
    attributes: true,
    attributeFilter: ['hidden', 'data-state'],
  });

  return () => {
    observer.disconnect();
    backdrops.forEach((b) => traps.get(b)?.deactivate());
  };
}
