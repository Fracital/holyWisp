/**
 * Single source of truth for Roblox Foundation motion tokens, z-index scale,
 * and interaction timings captured from live https://www.roblox.com/
 * (see docs/roblox-parity/interactions.json & PARITY_MATRIX.md).
 *
 * CSS custom properties in src/styles/parity.css mirror these exact values,
 * and syncMotionCssVars() guarantees runtime CSS and JS stay in lockstep.
 */

export const FOUNDATION_TIME_MS = {
  50: 50,
  100: 100,
  200: 200,
  300: 300,
  400: 400,
  500: 500,
  600: 600,
  700: 700,
  800: 800,
  900: 900,
  1000: 1000,
} as const;

export const FOUNDATION_TIME_CSS = {
  '--time-50': '50ms',
  '--time-100': '0.1s',
  '--time-200': '0.2s',
  '--time-300': '0.3s',
  '--time-400': '0.4s',
  '--time-500': '0.5s',
  '--time-600': '0.6s',
  '--time-700': '0.7s',
  '--time-800': '0.8s',
  '--time-900': '0.9s',
  '--time-1000': '1s',
} as const;

export const FOUNDATION_EASING = {
  linear: 'cubic-bezier(0, 0, 1, 1)',
  standardOut: 'cubic-bezier(0.2, 0, 0, 1)',
  standardIn: 'cubic-bezier(0.8, 0, 0.4, 1)',
  expressiveOut: 'cubic-bezier(0.25, 1.5, 0.5, 1)',
  expressiveIn: 'cubic-bezier(0.25, 0, 0.5, -1)',
} as const;

export const FOUNDATION_EASING_CSS = {
  '--ease-linear': FOUNDATION_EASING.linear,
  '--ease-standard-out': FOUNDATION_EASING.standardOut,
  '--ease-standard-in': FOUNDATION_EASING.standardIn,
  '--ease-expressive-out': FOUNDATION_EASING.expressiveOut,
  '--ease-expressive-in': FOUNDATION_EASING.expressiveIn,
} as const;

export const FOUNDATION_BACKDROP_CSS = {
  '--light-mode-common-backdrop': '#0a0a0e80',
  '--dark-mode-common-backdrop': '#0a0a0ebf',
} as const;

/**
 * Captured Roblox layering scale (StyleGuide.css + FoundationCss.css):
 * sidebar 1020 < topnav 1030 < modal-backdrop 1040 < modal 1050 < popover/dropdown 1060 < tooltip 1070 < toast 1100
 */
export const Z_INDEX_SCALE = {
  sidebar: 1020,
  topnav: 1030,
  modalBackdrop: 1040,
  modal: 1050,
  chat: 1050,
  popover: 1060,
  dropdown: 1060,
  tooltip: 1070,
  toast: 1100,
} as const;

/**
 * Semantic interaction motion specs derived directly from docs/roblox-parity/interactions.json.
 */
export const MOTION = {
  buttonHover: {
    durationMs: FOUNDATION_TIME_MS[50],
    easing: FOUNDATION_EASING.standardOut,
  },
  buttonPress: {
    durationMs: FOUNDATION_TIME_MS[200],
    easing: FOUNDATION_EASING.standardOut,
  },
  inputFocus: {
    durationMs: FOUNDATION_TIME_MS[200],
    easing: FOUNDATION_EASING.standardOut,
  },
  cardHover: {
    durationMs: FOUNDATION_TIME_MS[300],
    easing: FOUNDATION_EASING.linear,
  },
  tabSwitch: {
    durationMs: FOUNDATION_TIME_MS[200],
    easing: 'ease-in-out',
  },
  dropdownOpen: {
    opacityMs: FOUNDATION_TIME_MS[100],
    transformMs: FOUNDATION_TIME_MS[200],
    opacityEasing: FOUNDATION_EASING.linear,
    transformEasing: FOUNDATION_EASING.standardOut,
  },
  dropdownClose: {
    durationMs: FOUNDATION_TIME_MS[100],
    easing: FOUNDATION_EASING.standardIn,
  },
  modalBackdropIn: {
    durationMs: FOUNDATION_TIME_MS[100],
    easing: FOUNDATION_EASING.linear,
  },
  modalBackdropOut: {
    durationMs: FOUNDATION_TIME_MS[100],
    easing: FOUNDATION_EASING.linear,
  },
  modalOpen: {
    durationMs: FOUNDATION_TIME_MS[300],
    easing: FOUNDATION_EASING.standardOut,
    scaleFrom: 0.975,
    scaleTo: 1,
  },
  modalClose: {
    durationMs: FOUNDATION_TIME_MS[100],
    easing: FOUNDATION_EASING.standardIn,
    scaleFrom: 1,
    scaleTo: 0.975,
  },
  sidebarOpen: {
    durationMs: FOUNDATION_TIME_MS[300],
    easing: FOUNDATION_EASING.standardOut,
  },
  sidebarClose: {
    durationMs: FOUNDATION_TIME_MS[100],
    easing: FOUNDATION_EASING.standardIn,
  },
  accordionOpen: {
    durationMs: FOUNDATION_TIME_MS[300],
    easing: FOUNDATION_EASING.standardOut,
  },
  accordionClose: {
    durationMs: FOUNDATION_TIME_MS[200],
    easing: FOUNDATION_EASING.standardIn,
  },
  toastEnter: {
    slideMs: FOUNDATION_TIME_MS[400],
    fadeMs: FOUNDATION_TIME_MS[200],
    slideEasing: 'ease',
    fadeEasing: 'ease-in-out',
  },
  toastExit: {
    durationMs: FOUNDATION_TIME_MS[200],
    easing: FOUNDATION_EASING.standardIn,
  },
  toastAutoDismissMs: 3600,
  skeletonShimmer: {
    durationMs: 1500,
    easing: 'linear',
  },
  spinner: {
    durationMs: FOUNDATION_TIME_MS[1000],
    easing: 'linear',
  },
} as const;

export function prefersReducedMotion(): boolean {
  if (typeof window === 'undefined' || typeof window.matchMedia !== 'function') {
    return false;
  }
  return window.matchMedia('(prefers-reduced-motion: reduce)').matches;
}

export function effectiveDuration(durationMs: number): number {
  return prefersReducedMotion() ? 0 : durationMs;
}

/**
 * Writes the canonical Foundation CSS custom properties onto :root so
 * CSS rules and JS timers always read the exact same captured values.
 */
export function syncMotionCssVars(root: HTMLElement = document.documentElement): void {
  const entries: Array<[string, string]> = [
    ...Object.entries(FOUNDATION_TIME_CSS),
    ...Object.entries(FOUNDATION_EASING_CSS),
    ...Object.entries(FOUNDATION_BACKDROP_CSS),
    ['--rbx-z-sidebar', String(Z_INDEX_SCALE.sidebar)],
    ['--rbx-z-topnav', String(Z_INDEX_SCALE.topnav)],
    ['--rbx-z-modal-backdrop', String(Z_INDEX_SCALE.modalBackdrop)],
    ['--rbx-z-modal', String(Z_INDEX_SCALE.modal)],
    ['--rbx-z-chat', String(Z_INDEX_SCALE.chat)],
    ['--rbx-z-popover', String(Z_INDEX_SCALE.popover)],
    ['--rbx-z-dropdown', String(Z_INDEX_SCALE.dropdown)],
    ['--rbx-z-tooltip', String(Z_INDEX_SCALE.tooltip)],
    ['--rbx-z-toast', String(Z_INDEX_SCALE.toast)],
    ['--rbx-play', '#335fff'],
    ['--rbx-play-hover', '#254de0'],
  ];
  for (const [prop, val] of entries) {
    root.style.setProperty(prop, val);
  }
}
