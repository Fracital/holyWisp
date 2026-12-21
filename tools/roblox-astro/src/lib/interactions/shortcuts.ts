/**
 * Global keyboard shortcuts matching Roblox Web conventions:
 * - `/` focuses the global search bar when no text input is focused
 * - `Escape` closes mobile sidebar and restores focus to `#rbx-menu-toggle`
 */

function isEditableElement(el: Element | null): boolean {
  if (!el || !(el instanceof HTMLElement)) return false;
  const tag = el.tagName;
  if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') return true;
  return el.isContentEditable;
}

export function initKeyboardShortcuts(): () => void {
  const onKeyDown = (e: KeyboardEvent) => {
    if (e.defaultPrevented || e.ctrlKey || e.metaKey || e.altKey) return;

    // `/` focuses global search bar (skip when typing or inside an open dialog)
    if (e.key === '/' && !isEditableElement(document.activeElement)) {
      const openModal = document.querySelector('.rbx-modal-backdrop:not([hidden])');
      if (openModal) return;
      const searchInput = document.getElementById('rbx-global-search') as HTMLInputElement | null;
      if (searchInput && searchInput.offsetParent !== null) {
        e.preventDefault();
        searchInput.focus();
        searchInput.select();
      }
      return;
    }

    // Escape closes sidebar drawer and restores focus to menu toggle
    if (e.key === 'Escape') {
      const sidebar = document.getElementById('rbx-sidebar');
      const menuToggle = document.getElementById('rbx-menu-toggle');
      if (sidebar && sidebar.dataset.open === 'true' && menuToggle) {
        window.requestAnimationFrame(() => {
          if (sidebar.dataset.open !== 'true') {
            menuToggle.focus({ preventScroll: true });
          }
        });
      }
    }
  };

  document.addEventListener('keydown', onKeyDown);
  return () => document.removeEventListener('keydown', onKeyDown);
}
