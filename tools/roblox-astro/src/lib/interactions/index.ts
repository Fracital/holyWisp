/**
 * Barrel export & single initializer for Roblox Web 1:1 interaction parity.
 */

export * from './motion';
export * from './focus-trap';
export * from './toast';
export * from './scroll';
export * from './dropdown';
export * from './tabs';
export * from './shortcuts';

import { syncMotionCssVars } from './motion';
import { initModalFocusTraps } from './focus-trap';
import { initStickyHeaderScroll, initEagerThumbnails } from './scroll';
import { initDropdownInteractions } from './dropdown';
import { initTabInteractions, initAccordionInteractions } from './tabs';
import { initKeyboardShortcuts } from './shortcuts';
import { showParityToast } from './toast';

let initialized = false;

export function initParityInteractions(): void {
  if (initialized || typeof document === 'undefined') return;
  initialized = true;

  syncMotionCssVars();
  initModalFocusTraps();
  initStickyHeaderScroll();
  initEagerThumbnails();
  initDropdownInteractions();
  initTabInteractions();
  initAccordionInteractions();
  initKeyboardShortcuts();

  // Ensure global toast helper uses Roblox-parity animated feedback banners
  window.rbxToast = (message, tone) => {
    showParityToast(message, tone);
  };
}
