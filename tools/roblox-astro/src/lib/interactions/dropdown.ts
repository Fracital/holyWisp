/**
 * Dropdown / Popover keyboard navigation & focus-return parity.
 * Matches captured Roblox interactionGraph:
 * - ArrowDown / ArrowUp / Home / End navigate menu items
 * - Escape closes the open menu and restores focus to its trigger button
 * - Opening a menu via keyboard focuses the first item
 */

function getMenuItems(menu: HTMLElement): HTMLElement[] {
  return Array.from(
    menu.querySelectorAll<HTMLElement>(
      '[role="menuitem"], .rbx-user-menu-item, .rbx-search-scope-item, a[href], button:not([disabled])',
    ),
  ).filter((el) => !el.hidden && el.offsetParent !== null);
}

function findTriggerForMenu(menu: HTMLElement): HTMLElement | null {
  if (menu.id) {
    const controlled = document.querySelector<HTMLElement>(`[aria-controls="${CSS.escape(menu.id)}"]`);
    if (controlled) return controlled;
  }
  const wrap = menu.closest('.rbx-user-menu-wrap, .rbx-search-wrap');
  return wrap?.querySelector<HTMLElement>('button, input') ?? null;
}

export function initDropdownInteractions(): () => void {
  const onKeyDown = (e: KeyboardEvent) => {
    const active = document.activeElement as HTMLElement | null;
    if (!active) return;

    // 1. Trigger keyboard open (ArrowDown on aria-haspopup="menu")
    if (active.getAttribute('aria-haspopup') === 'menu' && e.key === 'ArrowDown') {
      const targetId = active.getAttribute('aria-controls');
      const menu = targetId ? document.getElementById(targetId) : null;
      if (menu) {
        e.preventDefault();
        if (menu.dataset.open !== 'true') {
          active.click();
        }
        window.requestAnimationFrame(() => {
          getMenuItems(menu)[0]?.focus({ preventScroll: true });
        });
      }
      return;
    }

    // 2. Search input ArrowDown moves into #rbx-search-dropdown items
    if (active.id === 'rbx-global-search' && e.key === 'ArrowDown') {
      const searchDrop = document.getElementById('rbx-search-dropdown');
      if (searchDrop && searchDrop.dataset.open === 'true') {
        const items = getMenuItems(searchDrop);
        if (items.length > 0) {
          e.preventDefault();
          items[0].focus({ preventScroll: true });
        }
      }
      return;
    }

    // 3. Inside an open menu or search dropdown: roving ArrowUp/ArrowDown/Home/End/Escape
    const openMenu = active.closest<HTMLElement>(
      '[role="menu"][data-open="true"], .rbx-search-dropdown[data-open="true"], .rbx-user-menu[data-open="true"]',
    );
    if (!openMenu) return;

    const items = getMenuItems(openMenu);
    const idx = items.indexOf(active);

    if (e.key === 'ArrowDown' && items.length > 0) {
      e.preventDefault();
      items[(idx + 1) % items.length].focus({ preventScroll: true });
    } else if (e.key === 'ArrowUp' && items.length > 0) {
      e.preventDefault();
      items[(idx - 1 + items.length) % items.length].focus({ preventScroll: true });
    } else if (e.key === 'Home' && items.length > 0) {
      e.preventDefault();
      items[0].focus({ preventScroll: true });
    } else if (e.key === 'End' && items.length > 0) {
      e.preventDefault();
      items[items.length - 1].focus({ preventScroll: true });
    } else if (e.key === 'Escape') {
      e.preventDefault();
      openMenu.dataset.open = 'false';
      openMenu.setAttribute('aria-hidden', 'true');
      const trigger = findTriggerForMenu(openMenu);
      if (trigger) {
        if (trigger.hasAttribute('aria-expanded')) {
          trigger.setAttribute('aria-expanded', 'false');
        }
        trigger.focus({ preventScroll: true });
      }
    }
  };

  document.addEventListener('keydown', onKeyDown);
  return () => document.removeEventListener('keydown', onKeyDown);
}
