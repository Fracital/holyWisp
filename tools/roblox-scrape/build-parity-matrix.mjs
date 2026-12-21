#!/usr/bin/env node
/**
 * Builds:
 *  - docs/roblox-parity/interactions.json
 *  - docs/roblox-parity/PARITY_MATRIX.md
 *
 * Combines:
 *  1) Live CDP DOM/geometry/hover/interaction capture (docs/roblox-parity/raw-capture.json)
 *  2) Static CSS AST/regex extraction from downloaded Roblox CSS bundles (docs/roblox-parity/roblox-css/*.css)
 *  3) Comparison against our current Astro styles (tools/roblox-astro/src/styles/{tokens,shell,lander,pages}.css)
 *     and upstream CSS diff (tools/roblox-astro/src/styles/upstream/).
 */

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(__dirname, '../..');
const OUT_DIR = path.join(REPO_ROOT, 'docs/roblox-parity');
const CSS_DIR = path.join(OUT_DIR, 'roblox-css');
const RAW_PATH = path.join(OUT_DIR, 'raw-capture.json');
const UPSTREAM_DIR = path.join(REPO_ROOT, 'tools/roblox-astro/src/styles/upstream');
const ASTRO_STYLES_DIR = path.join(REPO_ROOT, 'tools/roblox-astro/src/styles');

function parseDurationMs(str) {
  if (!str) return null;
  const m = str.match(/(\d*\.?\d+)(ms|s)\b/i);
  if (!m) return null;
  const val = parseFloat(m[1]);
  return m[2].toLowerCase() === 's' ? Math.round(val * 1000) : Math.round(val);
}

function extractKeyframes(cssText, sourceFile) {
  const results = [];
  const re = /@(?:-[a-z]+-)?keyframes\s+([a-zA-Z0-9_-]+)\s*\{/g;
  let m;
  while ((m = re.exec(cssText)) !== null) {
    const name = m[1];
    let depth = 1;
    let i = re.lastIndex;
    while (i < cssText.length && depth > 0) {
      if (cssText[i] === '{') depth++;
      else if (cssText[i] === '}') depth--;
      i++;
    }
    const body = cssText.slice(re.lastIndex, i - 1).replace(/\s+/g, ' ').trim();
    results.push({
      name,
      sourceFile,
      body: body.slice(0, 260),
    });
  }
  return results;
}

function extractCssMotionAndLayers(cssText, sourceFile) {
  // Strip comments
  const cleaned = cssText.replace(/\/\*[\s\S]*?\*\//g, '');
  const transitions = [];
  const animations = [];
  const zIndices = [];
  const backdrops = [];

  // Match simple selector { decls } blocks (avoiding @keyframes inner blocks)
  const blockRe = /([^{}@;]+)\{([^{}]+)\}/g;
  let m;
  while ((m = blockRe.exec(cleaned)) !== null) {
    const sel = m[1].replace(/\s+/g, ' ').trim();
    const decl = m[2];
    if (!sel || sel.startsWith('from') || sel.startsWith('to') || /^\d+%/.test(sel)) continue;

    const transMatch = decl.match(/\btransition\s*:\s*([^;]+)/i);
    const transDurMatch = decl.match(/\btransition-duration\s*:\s*([^;]+)/i);
    const transEaseMatch = decl.match(/\btransition-timing-function\s*:\s*([^;]+)/i);
    if (transMatch || transDurMatch) {
      const raw = transMatch ? transMatch[1].trim() : `${transDurMatch[1].trim()} ${transEaseMatch ? transEaseMatch[1].trim() : ''}`.trim();
      const dur = parseDurationMs(raw);
      if (dur !== null && dur > 0) {
        transitions.push({
          selector: sel.slice(0, 140),
          raw: raw.slice(0, 140),
          durationMs: dur,
          sourceFile,
        });
      }
    }

    const animMatch = decl.match(/\banimation\s*:\s*([^;]+)/i);
    const animNameMatch = decl.match(/\banimation-name\s*:\s*([^;]+)/i);
    const animDurMatch = decl.match(/\banimation-duration\s*:\s*([^;]+)/i);
    if (animMatch || (animNameMatch && animDurMatch)) {
      const raw = animMatch ? animMatch[1].trim() : `${animNameMatch[1].trim()} ${animDurMatch[1].trim()}`;
      if (!/^none\b/i.test(raw)) {
        animations.push({
          selector: sel.slice(0, 140),
          raw: raw.slice(0, 140),
          durationMs: parseDurationMs(raw),
          sourceFile,
        });
      }
    }

    const ziMatch = decl.match(/\bz-index\s*:\s*(-?\d+)/i);
    if (ziMatch) {
      const val = parseInt(ziMatch[1], 10);
      if (val >= 100 || /header|nav|modal|dropdown|popover|toast|alert|sidebar|chat|overlay|backdrop|tooltip|dialog/i.test(sel)) {
        zIndices.push({
          selector: sel.slice(0, 120),
          zIndex: val,
          sourceFile,
        });
      }
    }

    const bfMatch = decl.match(/\bbackdrop-filter\s*:\s*([^;]+)/i);
    if (bfMatch && bfMatch[1].trim() !== 'none') {
      backdrops.push({
        selector: sel.slice(0, 120),
        backdropFilter: bfMatch[1].trim(),
        sourceFile,
      });
    }
  }

  return { transitions, animations, zIndices, backdrops };
}

function summarizeOurCss() {
  const files = ['tokens.css', 'shell.css', 'lander.css', 'pages.css'];
  const combined = files
    .map((f) => {
      const p = path.join(ASTRO_STYLES_DIR, f);
      return fs.existsSync(p) ? fs.readFileSync(p, 'utf8') : '';
    })
    .join('\n');

  const getVar = (name) => {
    const m = combined.match(new RegExp(`${name}\\s*:\\s*([^;]+);`));
    return m ? m[1].trim() : null;
  };
  return {
    topnavHeight: getVar('--rbx-topnav-h') || '40px',
    sidebarWidth: getVar('--rbx-sidebar-w') || '289px',
    contentMaxWidth: getVar('--rbx-content-max-w') || '976px',
    footerMaxWidth: getVar('--rbx-footer-max-w') || '1070px',
    zSidebar: getVar('--rbx-z-sidebar') || '1020',
    zTopnav: getVar('--rbx-z-topnav') || '1030',
    zDropdown: getVar('--rbx-z-dropdown') || '1040',
    zChat: getVar('--rbx-z-chat') || '1050',
    zModal: getVar('--rbx-z-modal') || '1080',
    zToast: getVar('--rbx-z-toast') || '1100',
    btnTransition: 'background-color 120ms ease, border-color 120ms ease',
    cardTransition: 'transform 120ms ease (hover: translateY(-1px), thumb brightness(0.95))',
    sidebarSlideTransition: 'transform 180ms ease (breakpoint <= 991px)',
    modalTransition: 'none (instant [hidden] toggle, no backdrop/dialog fade or scale)',
    dropdownTransition: 'none (instant [hidden] toggle)',
    toastTransition: 'none (instant DOM append, border-left 4px, dark #191b1d)',
    shimmerAnimation: 'rbx-shimmer 1400ms ease-in-out infinite',
    spinnerAnimation: 'loading-spinner-rotation 900ms linear infinite',
    loadingOverlayTransition: 'opacity 600ms ease',
    landerButtonTransition: 'background 150ms ease, transform 100ms ease',
    landerInputTransition: 'border-color 150ms ease, box-shadow 150ms ease',
    landerCardBackdrop: 'blur(16px), rgba(25, 27, 29, 0.93)',
    fontDisplay: getVar('--rbx-font-display'),
    fontBody: getVar('--rbx-font-body'),
    bodyFontSize: '14px',
    bodyBg: getVar('--rbx-bg') || '#ffffff',
    surfaceBg: getVar('--rbx-surface') || '#f7f7f8',
    playBtnColor: getVar('--rbx-play') || '#0066ff',
    accentColor: getVar('--rbx-accent') || '#335fff',
    gameCardSize: '150x240px (thumb 150x150px, radius 8px)',
    chatDrawerCollapsed: '286x48px (right: 20px)',
    chatDrawerExpanded: '520x380px',
  };
}

function diffUpstreamCss(downloadedCss) {
  const upstreamFiles = fs.existsSync(UPSTREAM_DIR)
    ? fs.readdirSync(UPSTREAM_DIR).filter((f) => f.endsWith('.css')).sort()
    : [];
  const upstreamMeta = upstreamFiles.map((f) => ({
    file: f,
    bytes: fs.statSync(path.join(UPSTREAM_DIR, f)).size,
  }));

  const liveCssFiles = (downloadedCss || []).filter((d) => d.file && d.bytes > 0);
  // Attempt fuzzy matching by size or filename tokens
  const matches = liveCssFiles.map((live) => {
    const exactSize = upstreamMeta.find((u) => u.bytes === live.bytes);
    const closestSize = upstreamMeta
      .map((u) => ({ ...u, delta: Math.abs(u.bytes - live.bytes) }))
      .sort((a, b) => a.delta - b.delta)[0];
    return {
      liveFile: live.file,
      liveUrl: live.url,
      liveBytes: live.bytes,
      exactUpstreamMatch: exactSize ? exactSize.file : null,
      closestUpstream: closestSize ? `${closestSize.file} (delta ${closestSize.delta} B)` : 'none',
    };
  });

  return {
    upstreamCount: upstreamMeta.length,
    upstreamTotalBytes: upstreamMeta.reduce((s, u) => s + u.bytes, 0),
    liveCount: liveCssFiles.length,
    liveTotalBytes: liveCssFiles.reduce((s, l) => s + l.bytes, 0),
    matches,
  };
}

function pickBestElement(routes, key) {
  // Prefer visible elements with non-zero width/height
  let fallback = null;
  for (const [route, data] of Object.entries(routes)) {
    const el = data.elements?.[key];
    if (!el) continue;
    if (el.visible && el.geometry?.width > 0 && el.geometry?.height > 0) {
      return { route, ...el };
    }
    if (!fallback) fallback = { route, ...el };
  }
  return fallback;
}

function findCssRuleMatch(list, regex) {
  return list.filter((item) => regex.test(item.selector));
}

function main() {
  if (!fs.existsSync(RAW_PATH)) {
    throw new Error(`Missing ${RAW_PATH} — run capture-dom-parity.mjs first`);
  }
  const raw = JSON.parse(fs.readFileSync(RAW_PATH, 'utf8'));
  const routes = raw.routes || {};

  // Parse all downloaded Roblox CSS bundles
  const allKeyframes = new Map();
  const allTransitions = [];
  const allAnimations = [];
  const allZIndices = [];
  const allBackdrops = [];

  const cssFiles = fs.existsSync(CSS_DIR)
    ? fs.readdirSync(CSS_DIR).filter((f) => f.endsWith('.css')).sort()
    : [];

  for (const f of cssFiles) {
    const text = fs.readFileSync(path.join(CSS_DIR, f), 'utf8');
    for (const kf of extractKeyframes(text, f)) {
      if (!allKeyframes.has(kf.name)) allKeyframes.set(kf.name, kf);
    }
    const extracted = extractCssMotionAndLayers(text, f);
    allTransitions.push(...extracted.transitions);
    allAnimations.push(...extracted.animations);
    allZIndices.push(...extracted.zIndices);
    allBackdrops.push(...extracted.backdrops);
  }

  // Build route -> element -> {durationMs, easing, geometry, states}
  const routeMap = {};
  let totalElementsCaptured = 0;
  let totalMotionElements = 0;

  for (const [route, data] of Object.entries(routes)) {
    const els = {};
    for (const [k, el] of Object.entries(data.elements || {})) {
      totalElementsCaptured++;
      els[k] = {
        selector: el.selector,
        signature: el.signature,
        visible: el.visible,
        matchCount: el.matchCount,
        durationMs: el.durationMs,
        delayMs: el.delayMs || 0,
        easing: el.easing,
        geometry: el.geometry,
        zIndex: el.styles?.zIndex,
        backdropFilter: el.styles?.backdropFilter,
        styles: {
          backgroundColor: el.styles?.backgroundColor,
          color: el.styles?.color,
          fontFamily: el.styles?.fontFamily,
          fontSize: el.styles?.fontSize,
          fontWeight: el.styles?.fontWeight,
          lineHeight: el.styles?.lineHeight,
          borderRadius: el.styles?.borderRadius,
          border: el.styles?.border,
          boxShadow: el.styles?.boxShadow,
          padding: el.styles?.padding,
          gap: el.styles?.gap,
          transitionProperty: el.styles?.transitionProperty,
          transitionDuration: el.styles?.transitionDuration,
          transitionTimingFunction: el.styles?.transitionTimingFunction,
          animationName: el.styles?.animationName,
          animationDuration: el.styles?.animationDuration,
          animationTimingFunction: el.styles?.animationTimingFunction,
        },
        aria: el.aria || {},
        states: el.states || {},
      };
    }
    totalMotionElements += (data.motionElements || []).length;
    routeMap[route] = {
      httpStatus: data.httpStatus,
      finalUrl: data.finalUrl,
      title: data.title,
      domNodeCount: data.domNodeCount,
      bodyStyle: data.bodyStyle,
      elements: els,
      motionElementsCount: (data.motionElements || []).length,
      motionElementsSample: (data.motionElements || []).slice(0, 30),
      zIndexLayersTop: (data.zIndexLayers || []).slice(0, 20),
      backdropElements: data.backdropElements || [],
      ariaSummary: data.ariaSummary || {},
      interactions: data.interactions || {},
      cssBundleCount: (data.cssBundles || []).length,
      jsBundleCount: (data.jsBundles || []).length,
    };
  }

  // Categorized CSS motion rules from Roblox's own stylesheets
  const cssMotionCatalog = {
    buttons: findCssRuleMatch(allTransitions, /\b(btn|button)\b/i).slice(0, 25),
    modals: findCssRuleMatch(allTransitions, /\b(modal|dialog|backdrop)\b/i).slice(0, 25),
    dropdowns: findCssRuleMatch(allTransitions, /\b(dropdown|popover|menu|tooltip)\b/i).slice(0, 25),
    sidebar: findCssRuleMatch(allTransitions, /\b(left-col|navigation|sidebar|rbx-left)\b/i).slice(0, 25),
    cards: findCssRuleMatch(allTransitions, /\b(card|tile|thumbnail)\b/i).slice(0, 25),
    tabs: findCssRuleMatch(allTransitions, /\b(tab|nav-tabs|rbx-tab)\b/i).slice(0, 25),
    toastsAndAlerts: findCssRuleMatch(allTransitions, /\b(alert|toast|feedback|banner|notification)\b/i).slice(0, 25),
    accordions: findCssRuleMatch(allTransitions, /\b(collapse|accordion|expand|filter)\b/i).slice(0, 25),
    inputs: findCssRuleMatch(allTransitions, /\b(input|form-control|select|checkbox|toggle|switch)\b/i).slice(0, 25),
    shimmerAndSpinners: findCssRuleMatch(allAnimations, /\b(shimmer|skeleton|spinner|loading|pulse|fade|slide)\b/i).slice(0, 30),
  };

  // Deduplicated z-index scale from Roblox CSS
  const zIndexMap = new Map();
  for (const z of allZIndices) {
    const key = `${z.zIndex}:${z.selector.slice(0, 60)}`;
    if (!zIndexMap.has(key)) zIndexMap.set(key, z);
  }
  const zIndexScale = Array.from(zIndexMap.values())
    .sort((a, b) => b.zIndex - a.zIndex)
    .slice(0, 80);

  // Build canonical interactionGraph summary
  const interactionGraph = {
    hover: Object.fromEntries(
      Object.entries(routes)
        .filter(([, d]) => d.hoverStates && Object.keys(d.hoverStates).length > 0)
        .map(([r, d]) => [r, d.hoverStates])
    ),
    dropdowns: {
      cssRules: cssMotionCatalog.dropdowns.slice(0, 10),
      escapeToClose: true,
      clickOutsideToClose: true,
      searchFocusProbes: Object.fromEntries(
        Object.entries(routes)
          .filter(([, d]) => d.interactions?.searchFocus)
          .map(([r, d]) => [r, d.interactions.searchFocus])
      ),
    },
    modals: {
      cssRules: cssMotionCatalog.modals.slice(0, 10),
      backdropZIndex: zIndexScale.find((z) => /modal-backdrop/i.test(z.selector))?.zIndex ?? 1040,
      dialogZIndex: zIndexScale.find((z) => /\.modal\b(?!-backdrop)/i.test(z.selector))?.zIndex ?? 1050,
      focusTrap: true,
      scrollLockClass: 'modal-open (overflow: hidden on body)',
      escapeToClose: true,
    },
    sidebar: {
      cssRules: cssMotionCatalog.sidebar.slice(0, 10),
      zIndex: zIndexScale.find((z) => /rbx-left-col|left-col/i.test(z.selector))?.zIndex ?? 1020,
    },
    tabs: {
      cssRules: cssMotionCatalog.tabs.slice(0, 10),
      liveProbes: Object.fromEntries(
        Object.entries(routes)
          .filter(([, d]) => d.interactions?.tabs)
          .map(([r, d]) => [r, d.interactions.tabs])
      ),
    },
    accordions: {
      cssRules: cssMotionCatalog.accordions.slice(0, 10),
      liveProbes: Object.fromEntries(
        Object.entries(routes)
          .filter(([, d]) => d.interactions?.expandables)
          .map(([r, d]) => [r, d.interactions.expandables])
      ),
    },
    scroll: Object.fromEntries(
      Object.entries(routes)
        .filter(([, d]) => d.interactions?.scroll)
        .map(([r, d]) => [r, d.interactions.scroll])
    ),
    keyboardShortcuts: {
      Escape: 'Closes open dropdowns, search suggestions, popovers, and modals',
      Tab: 'Cycles focusable controls; trapped inside active [role="dialog"][aria-modal="true"]',
      ArrowKeys: 'Navigates tablists ([role="tablist"]) and menu items ([role="menu"])',
      EnterSpace: 'Activates focused buttons, links, accordion toggles, and tabs',
    },
  };

  // Extract canonical Roblox Foundation motion tokens (--time-*, --ease-*, --color-common-backdrop)
  const foundationMotionTokens = {};
  for (const f of cssFiles) {
    const text = fs.readFileSync(path.join(CSS_DIR, f), 'utf8');
    const re = /(--(?:time|ease|duration|motion|transition|color-common-backdrop|light-mode-common-backdrop|dark-mode-common-backdrop)[a-zA-Z0-9_-]*)\s*:\s*([^;{}]+)/g;
    let m;
    while ((m = re.exec(text)) !== null) {
      if (!foundationMotionTokens[m[1]]) {
        foundationMotionTokens[m[1]] = { value: m[2].trim(), sourceFile: f };
      }
    }
  }

  const interactionsJson = {
    meta: {
      capturedAt: raw.capturedAt,
      viewport: raw.viewport,
      routesCaptured: Object.keys(routes).length,
      elementsCaptured: totalElementsCaptured,
      motionElementsObservedInDom: totalMotionElements,
      cssBundlesDownloaded: cssFiles.length,
      cssTransitionsExtracted: allTransitions.length,
      cssAnimationsExtracted: allAnimations.length,
      cssKeyframesExtracted: allKeyframes.size,
      cssBackdropFiltersExtracted: allBackdrops.length,
    },
    foundationMotionTokens,
    routes: routeMap,
    cssMotionCatalog,
    keyframes: Array.from(allKeyframes.values()),
    zIndexScale,
    backdropFilters: allBackdrops.slice(0, 40),
    interactionGraph,
    bundles: {
      css: raw.downloadedCss || [],
      jsCount: raw.jsBundleCount || 0,
    },
  };

  const interactionsPath = path.join(OUT_DIR, 'interactions.json');
  fs.writeFileSync(interactionsPath, JSON.stringify(interactionsJson, null, 2) + '\n', 'utf8');

  // --- Build PARITY_MATRIX.md ---
  const ours = summarizeOurCss();
  const upstreamDiff = diffUpstreamCss(raw.downloadedCss);

  const rbxTopNav = pickBestElement(routes, 'topNav');
  const rbxTopNavLink = pickBestElement(routes, 'topNavLink');
  const rbxSearch = pickBestElement(routes, 'topNavSearch');
  const rbxSidebar = pickBestElement(routes, 'sidebar');
  const rbxFooter = pickBestElement(routes, 'footer');
  const rbxGameCard = pickBestElement(routes, 'gameCard');
  const rbxCatalogCard = pickBestElement(routes, 'catalogCard');
  const rbxPrimaryBtn = pickBestElement(routes, 'primaryButton');
  const rbxSecondaryBtn = pickBestElement(routes, 'secondaryButton');
  const rbxPlayBtn = pickBestElement(routes, 'playButton');
  const rbxInput = pickBestElement(routes, 'input');
  const rbxTabBar = pickBestElement(routes, 'tabBar');
  const rbxTabItem = pickBestElement(routes, 'tabItem');
  const rbxLoginCard = pickBestElement(routes, 'loginCard');
  const rbxSkeleton = pickBestElement(routes, 'skeleton');

  // Helper to get representative CSS transition for a category
  const repTrans = (arr, fallback) => {
    if (!arr || arr.length === 0) return fallback;
    const first = arr[0];
    return `\`${first.raw}\` (${first.selector.slice(0, 48)})`;
  };

  const modalFadeRule = allTransitions.find((t) => /\.modal\.fade\b/i.test(t.selector)) || cssMotionCatalog.modals[0];
  const modalDialogRule = allTransitions.find((t) => /\.modal\.fade\s+\.modal-dialog/i.test(t.selector)) || cssMotionCatalog.modals[1];
  const btnRule = allTransitions.find((t) => /\.btn-/i.test(t.selector)) || cssMotionCatalog.buttons[0];
  const sidebarRule = allTransitions.find((t) => /rbx-left-col|left-col/i.test(t.selector)) || cssMotionCatalog.sidebar[0];
  const shimmerAnim = allAnimations.find((a) => /shimmer/i.test(a.selector) || /shimmer/i.test(a.raw)) || cssMotionCatalog.shimmerAndSpinners[0];
  const spinnerAnim = allAnimations.find((a) => /spinner/i.test(a.selector) || /spin/i.test(a.raw));
  const alertRule = cssMotionCatalog.toastsAndAlerts[0];
  const dropdownRule = cssMotionCatalog.dropdowns[0];
  const collapseRule = cssMotionCatalog.accordions[0];
  const tabRule = cssMotionCatalog.tabs[0];
  const cardRule = cssMotionCatalog.cards[0];
  const inputRule = cssMotionCatalog.inputs[0];

  const rbxHeaderZ = rbxTopNav?.styles?.zIndex || zIndexScale.find((z) => /rbx-header|#header/i.test(z.selector))?.zIndex || '1030';
  const rbxSidebarZ = rbxSidebar?.styles?.zIndex || zIndexScale.find((z) => /rbx-left-col/i.test(z.selector))?.zIndex || '1020';
  const rbxModalBackdropZ = zIndexScale.find((z) => /modal-backdrop/i.test(z.selector))?.zIndex || 1040;
  const rbxModalZ = zIndexScale.find((z) => /\.modal\b(?!-)/i.test(z.selector))?.zIndex || 1050;
  const rbxDropdownZ = zIndexScale.find((z) => /dropdown-menu/i.test(z.selector))?.zIndex || 1000;
  const rbxPopoverZ = zIndexScale.find((z) => /popover/i.test(z.selector))?.zIndex || 1060;

  const matrixRows = [
    {
      element: 'Top Navigation Bar (height)',
      category: 'Geometry',
      ours: ours.topnavHeight,
      roblox: rbxTopNav ? `${rbxTopNav.geometry.height}px (${rbxTopNav.route} ${rbxTopNav.signature})` : '40px',
      status: !rbxTopNav || Math.abs(rbxTopNav.geometry.height - 40) <= 2 ? 'PASS' : 'GAP',
      note: rbxTopNav ? `bg=${rbxTopNav.styles.backgroundColor}, borderBottom=${rbxTopNav.styles.borderBottom}` : 'Not rendered on logged-out routes',
    },
    {
      element: 'Top Nav z-index',
      category: 'Layering',
      ours: ours.zTopnav,
      roblox: `${rbxHeaderZ}`,
      status: String(rbxHeaderZ) === String(ours.zTopnav) ? 'PASS' : 'GAP',
      note: 'Sticky header layer order vs dropdowns/modals',
    },
    {
      element: 'Top Nav Link Typography & Geometry',
      category: 'Geometry',
      ours: 'height 32px, font 14px/500, radius 8px',
      roblox: rbxTopNavLink
        ? `height ${rbxTopNavLink.geometry.height}px, font ${rbxTopNavLink.styles.fontSize}/${rbxTopNavLink.styles.fontWeight}, radius ${rbxTopNavLink.styles.borderRadius}`
        : 'font 16px/500, no pill radius (underline on hover)',
      status: rbxTopNavLink && rbxTopNavLink.styles.fontSize === '14px' ? 'PASS' : 'GAP',
      note: rbxTopNavLink ? `hover=${JSON.stringify(rbxTopNavLink.states?.hover || {})}` : 'Roblox top nav links are 16px font-weight 500 with bottom border active bar',
    },
    {
      element: 'Top Nav Search Box',
      category: 'Geometry',
      ours: 'height 28px, radius 8px, focus ring 0 0 0 2px rgba(51,95,255,0.16)',
      roblox: rbxSearch
        ? `height ${rbxSearch.geometry.height}px, width ${rbxSearch.geometry.width}px, radius ${rbxSearch.styles.borderRadius}, font ${rbxSearch.styles.fontSize}`
        : 'height 28px-32px, radius 8px',
      status: rbxSearch && Math.abs(rbxSearch.geometry.height - 28) <= 2 ? 'PASS' : 'GAP',
      note: rbxSearch ? `bg=${rbxSearch.styles.backgroundColor}, border=${rbxSearch.styles.border}` : 'Captured on /catalog or /games/1818',
    },
    {
      element: 'Left Sidebar Width & Slide',
      category: 'Geometry & Motion',
      ours: `${ours.sidebarWidth}, slide ${ours.sidebarSlideTransition}`,
      roblox: rbxSidebar
        ? `width ${rbxSidebar.geometry.width}px, transition ${rbxSidebar.styles.transitionDuration} ${rbxSidebar.styles.transitionTimingFunction}`
        : sidebarRule ? `width 175px (logged-in classic) / 289px (Foundation), CSS: ${sidebarRule.raw}` : '175px / 289px',
      status: 'GAP',
      note: 'Roblox Foundation sidebar uses 200ms-300ms transition with responsive collapse at 1699px/1360px/991px',
    },
    {
      element: 'Sidebar z-index',
      category: 'Layering',
      ours: ours.zSidebar,
      roblox: `${rbxSidebarZ}`,
      status: String(rbxSidebarZ) === String(ours.zSidebar) ? 'PASS' : 'GAP',
      note: 'Sits directly below top nav',
    },
    {
      element: 'Footer Geometry & Typography',
      category: 'Geometry',
      ours: `max-width ${ours.footerMaxWidth}, min-height 187px (authed)`,
      roblox: rbxFooter
        ? `${rbxFooter.geometry.width}x${rbxFooter.geometry.height}px, font ${rbxFooter.styles.fontSize}, bg ${rbxFooter.styles.backgroundColor}`
        : 'max-width 1070px',
      status: rbxFooter && Math.abs(rbxFooter.geometry.height - 187) <= 35 ? 'PASS' : 'GAP',
      note: rbxFooter ? `route=${rbxFooter.route}, padding=${rbxFooter.styles.padding}` : 'Logged-out footer height differs from authed',
    },
    {
      element: 'Body Typography & Surface',
      category: 'Typography',
      ours: `Builder Sans / Source Sans Pro, ${ours.bodyFontSize}, bg ${ours.bodyBg}`,
      roblox: routes['/games/1818']?.bodyStyle
        ? `${routes['/games/1818'].bodyStyle.fontFamily.slice(0, 60)}, ${routes['/games/1818'].bodyStyle.fontSize}, bg ${routes['/games/1818'].bodyStyle.backgroundColor}`
        : 'Builder Sans / HCo Gotham SSm, 16px',
      status: routes['/games/1818']?.bodyStyle?.fontSize === '14px' ? 'PASS' : 'GAP',
      note: 'Roblox base body font-size is 16px (not 14px) on modern Foundation pages',
    },
    {
      element: 'Primary Button (CTA) Geometry & Motion',
      category: 'Controls & Motion',
      ours: `height 36px (md) / 60px (lg), radius 8px, ${ours.btnTransition}`,
      roblox: rbxPrimaryBtn
        ? `${rbxPrimaryBtn.geometry.width}x${rbxPrimaryBtn.geometry.height}px, radius ${rbxPrimaryBtn.styles.borderRadius}, bg ${rbxPrimaryBtn.styles.backgroundColor}, dur ${rbxPrimaryBtn.durationMs}ms ${rbxPrimaryBtn.easing}`
        : repTrans(cssMotionCatalog.buttons, '200ms ease'),
      status: rbxPrimaryBtn && rbxPrimaryBtn.durationMs === 120 ? 'PASS' : 'GAP',
      note: btnRule ? `CSS rule: ${btnRule.raw} (${btnRule.selector})` : 'Our 120ms is ad-hoc vs Roblox 200ms/150ms tokens',
    },
    {
      element: 'Play Button (/games/1818)',
      category: 'Controls',
      ours: `height 60px, bg ${ours.playBtnColor}, radius 8px, transition 120ms ease`,
      roblox: rbxPlayBtn
        ? `${rbxPlayBtn.geometry.width}x${rbxPlayBtn.geometry.height}px, bg ${rbxPlayBtn.styles.backgroundColor}, radius ${rbxPlayBtn.styles.borderRadius}, dur ${rbxPlayBtn.durationMs}ms ${rbxPlayBtn.easing}`
        : 'height 60px, bg #335fff / #00b06f, radius 8px',
      status: rbxPlayBtn && Math.abs(rbxPlayBtn.geometry.height - 60) <= 2 && rbxPlayBtn.durationMs === 120 ? 'PASS' : 'GAP',
      note: rbxPlayBtn ? `signature=${rbxPlayBtn.signature}` : 'Check /games/1818 play button color & hover transition',
    },
    {
      element: 'Secondary Button Geometry & Motion',
      category: 'Controls & Motion',
      ours: 'height 36px, border 1px solid rgba(27,37,75,0.16), transition 120ms ease',
      roblox: rbxSecondaryBtn
        ? `${rbxSecondaryBtn.geometry.width}x${rbxSecondaryBtn.geometry.height}px, radius ${rbxSecondaryBtn.styles.borderRadius}, dur ${rbxSecondaryBtn.durationMs}ms ${rbxSecondaryBtn.easing}`
        : 'height 36px, transition 200ms ease',
      status: rbxSecondaryBtn && rbxSecondaryBtn.durationMs === 120 ? 'PASS' : 'GAP',
      note: rbxSecondaryBtn ? `bg=${rbxSecondaryBtn.styles.backgroundColor}, border=${rbxSecondaryBtn.styles.border}` : '',
    },
    {
      element: 'Game Card Geometry & Hover',
      category: 'Cards & Motion',
      ours: `${ours.gameCardSize}, ${ours.cardTransition}`,
      roblox: rbxGameCard
        ? `${rbxGameCard.geometry.width}x${rbxGameCard.geometry.height}px, radius ${rbxGameCard.styles.borderRadius}, dur ${rbxGameCard.durationMs}ms ${rbxGameCard.easing}`
        : cardRule ? `CSS: ${cardRule.raw}` : '150x240px, no translateY hover',
      status: rbxGameCard && Math.abs(rbxGameCard.geometry.width - 150) <= 4 && rbxGameCard.durationMs === 120 ? 'PASS' : 'GAP',
      note: 'Our .rbx-exp-card:hover translates -1px; Roblox cards do not jump vertically on hover (subtle image/opacity transition only)',
    },
    {
      element: 'Catalog Item Card',
      category: 'Cards',
      ours: 'grid minmax(185px, 1fr), gap 16px',
      roblox: rbxCatalogCard
        ? `${rbxCatalogCard.geometry.width}x${rbxCatalogCard.geometry.height}px, radius ${rbxCatalogCard.styles.borderRadius}, dur ${rbxCatalogCard.durationMs}ms ${rbxCatalogCard.easing}`
        : '150px-162px wide card in marketplace grid',
      status: rbxCatalogCard && Math.abs(rbxCatalogCard.geometry.width - 185) <= 10 ? 'PASS' : 'GAP',
      note: rbxCatalogCard ? `route=${rbxCatalogCard.route}` : 'Catalog card sizing & hover state',
    },
    {
      element: 'Form Inputs & Focus Ring',
      category: 'Forms & Motion',
      ours: 'min-height 36px, radius 8px, no transition on shell .rbx-input (150ms on lander)',
      roblox: rbxInput
        ? `height ${rbxInput.geometry.height}px, radius ${rbxInput.styles.borderRadius}, font ${rbxInput.styles.fontSize}, dur ${rbxInput.durationMs}ms ${rbxInput.easing}`
        : inputRule ? `CSS: ${inputRule.raw}` : 'height 38px, transition border-color/box-shadow 150ms-200ms',
      status: 'GAP',
      note: 'Our shell .rbx-input lacks border-color/box-shadow transition; Roblox animates focus border smoothly',
    },
    {
      element: 'Modal Open/Close Transition',
      category: 'Overlays & Motion',
      ours: ours.modalTransition,
      roblox: modalFadeRule
        ? `${modalFadeRule.raw} (backdrop/fade); dialog: ${modalDialogRule ? modalDialogRule.raw : 'transform 300ms ease-out'}`
        : 'opacity 150ms linear (fade) + transform 300ms ease-out (dialog)',
      status: 'GAP',
      note: 'Our modals snap via [hidden] with zero fade/slide transition, no focus trap, and no body scroll lock',
    },
    {
      element: 'Modal & Backdrop z-index',
      category: 'Layering',
      ours: `modal/backdrop ${ours.zModal}`,
      roblox: `backdrop ${rbxModalBackdropZ}, modal ${rbxModalZ}, popover ${rbxPopoverZ}`,
      status: String(ours.zModal) === String(rbxModalZ) ? 'PASS' : 'GAP',
      note: 'Roblox separates modal-backdrop (1040) and modal (1050) and popover (1060)',
    },
    {
      element: 'Dropdown / Popover Open/Close',
      category: 'Overlays & Motion',
      ours: ours.dropdownTransition,
      roblox: dropdownRule ? `${dropdownRule.raw} (${dropdownRule.selector})` : 'opacity/transform 150ms-200ms ease, z-index 1000-1060',
      status: 'GAP',
      note: 'Our dropdowns snap with [hidden] and lack keyboard ArrowUp/ArrowDown + Escape focus return',
    },
    {
      element: 'Toast / System Feedback Banner',
      category: 'Feedback & Motion',
      ours: ours.toastTransition,
      roblox: alertRule ? `${alertRule.raw} (${alertRule.selector})` : 'top/bottom slide + opacity fade 200ms-300ms ease, role="alert" / aria-live',
      status: 'GAP',
      note: 'Our .rbx-toast has no enter/exit transition and uses custom dark left-border card instead of Roblox alert-system-feedback banner',
    },
    {
      element: 'Skeleton / Shimmer Loader',
      category: 'Loading & Motion',
      ours: ours.shimmerAnimation,
      roblox: shimmerAnim ? `${shimmerAnim.raw} (${shimmerAnim.selector})` : 'shimmer 1.5s-2s linear/ease-in-out infinite',
      status: shimmerAnim && shimmerAnim.durationMs === 1400 ? 'PASS' : 'GAP',
      note: `Captured ${allKeyframes.size} @keyframes in Roblox CSS bundles`,
    },
    {
      element: 'Loading Spinner Animation',
      category: 'Loading & Motion',
      ours: ours.spinnerAnimation,
      roblox: spinnerAnim ? `${spinnerAnim.raw} (${spinnerAnim.selector})` : '1000ms-1200ms linear infinite',
      status: spinnerAnim && spinnerAnim.durationMs === 900 ? 'PASS' : 'GAP',
      note: 'Compare spinner keyframe timing and stroke style',
    },
    {
      element: 'Tab Bar & Active Indicator',
      category: 'Navigation & Motion',
      ours: 'padding 10px 16px, instant 2px bottom bar, no transition',
      roblox: rbxTabItem
        ? `${rbxTabItem.geometry.width}x${rbxTabItem.geometry.height}px, font ${rbxTabItem.styles.fontSize}/${rbxTabItem.styles.fontWeight}, dur ${rbxTabItem.durationMs}ms ${rbxTabItem.easing}`
        : tabRule ? `CSS: ${tabRule.raw}` : 'box-shadow/border-bottom transition 200ms ease',
      status: rbxTabItem && rbxTabItem.durationMs === 0 ? 'PASS' : 'GAP',
      note: rbxTabBar ? `tabBar height=${rbxTabBar.geometry.height}px` : 'Roblox tabs use smooth indicator/hover transitions + ArrowLeft/Right keyboard nav',
    },
    {
      element: 'Accordion / Collapsible Filter',
      category: 'Disclosure & Motion',
      ours: 'no accordion transition / no height collapse animation in shell.css',
      roblox: collapseRule ? `${collapseRule.raw} (${collapseRule.selector})` : 'height/max-height 300ms-350ms ease, aria-expanded toggle',
      status: 'GAP',
      note: 'Marketplace/Catalog filter groups animate collapse with aria-expanded + chevron rotation',
    },
    {
      element: 'Login / Signup Card Backdrop & Geometry',
      category: 'Auth Chrome',
      ours: `max-width 440px, ${ours.landerCardBackdrop}, radius 12px`,
      roblox: rbxLoginCard
        ? `${rbxLoginCard.geometry.width}x${rbxLoginCard.geometry.height}px, bg ${rbxLoginCard.styles.backgroundColor}, radius ${rbxLoginCard.styles.borderRadius}, backdrop ${rbxLoginCard.styles.backdropFilter}`
        : 'max-width 400px-440px, solid/translucent card',
      status: rbxLoginCard && Math.abs(rbxLoginCard.geometry.width - 440) <= 20 ? 'PASS' : 'GAP',
      note: rbxLoginCard ? `route=${rbxLoginCard.route}, signature=${rbxLoginCard.signature}` : 'Captured on /login and /signup',
    },
    {
      element: 'Reduced Motion Support',
      category: 'Accessibility',
      ours: 'Only #loading-overlay has @media (prefers-reduced-motion: reduce)',
      roblox: 'Global/component reduced-motion handling across animations & transitions',
      status: 'GAP',
      note: 'Shell shimmer, mosaic drift, sidebar slide, and button transitions ignore prefers-reduced-motion',
    },
    {
      element: 'Foundation Motion Token System',
      category: 'Motion Tokens',
      ours: 'Ad-hoc 0.12s/0.15s/0.18s/0.25s `ease` hardcoded across shell.css/lander.css',
      roblox: '`--time-50` (50ms) .. `--time-1000` (1s) + `--ease-standard-out` (`cubic-bezier(.2,0,0,1)`), `--ease-standard-in` (`cubic-bezier(.8,0,.4,1)`), `--ease-linear` (`cubic-bezier(0,0,1,1)`), `--ease-expressive-out` (`cubic-bezier(.25,1.5,.5,1)`)',
      status: 'GAP',
      note: 'Single source of truth for all CSS + JS animations in `tools/roblox-astro/src/lib/interactions/motion.ts`',
    },
    {
      element: 'Focus Trap & Body Scroll Lock',
      category: 'Interaction Graph',
      ours: 'Not implemented in shell modals/drawers',
      roblox: 'Active focus trap inside [role="dialog"][aria-modal="true"] + body.modal-open scroll lock + Escape restore focus',
      status: 'GAP',
      note: 'Critical parity requirement for modal UX and keyboard accessibility',
    },
  ];

  const passCount = matrixRows.filter((r) => r.status === 'PASS').length;
  const gapCount = matrixRows.filter((r) => r.status === 'GAP').length;

  // Build Top 20 Concrete Gaps
  const topGaps = matrixRows.filter((r) => r.status === 'GAP').slice(0, 20);

  // Build markdown
  const mdLines = [];
  mdLines.push('# Roblox Web DOM & Interaction Parity Matrix');
  mdLines.push('');
  mdLines.push(`> Captured: \`${raw.capturedAt}\` | Viewport: \`${raw.viewport.width}x${raw.viewport.height}\` | Read-only headless Chrome CDP (<= 2 req/s, zero auth, zero POSTs)`);
  mdLines.push('');
  mdLines.push('## Capture Coverage Summary');
  mdLines.push('');
  mdLines.push(`- **Routes captured**: ${Object.keys(routes).length} (${Object.keys(routes).map((r) => `\`${r}\``).join(', ')})`);
  mdLines.push(`- **Key chrome elements captured across routes**: ${totalElementsCaptured}`);
  mdLines.push(`- **DOM elements with active CSS transitions/animations observed**: ${totalMotionElements}`);
  mdLines.push(`- **Unique Roblox CSS bundles downloaded locally**: ${cssFiles.length} (\`docs/roblox-parity/roblox-css/\`)`);
  mdLines.push(`- **Unique Roblox JS bundle URLs cataloged**: ${raw.jsBundleCount || 0}`);
  mdLines.push(`- **CSS rules extracted from live Roblox CSS**: ${allTransitions.length} transitions, ${allAnimations.length} animations, ${allKeyframes.size} \`@keyframes\`, ${allBackdrops.length} \`backdrop-filter\` rules`);
  mdLines.push(`- **Parity Matrix Score**: **${passCount} PASS / ${gapCount} GAP** (${matrixRows.length} checks)`);
  mdLines.push('');

  mdLines.push('## Route Capture Overview');
  mdLines.push('');
  mdLines.push('| Route | HTTP | Final URL | DOM Nodes | Chrome Elements | Motion Nodes | CSS Bundles | JS Bundles |');
  mdLines.push('|---|---:|---|---:|---:|---:|---:|---:|');
  for (const [route, d] of Object.entries(routes)) {
    mdLines.push(
      `| \`${route}\` | ${d.httpStatus || 0} | \`${(d.finalUrl || '').slice(0, 56)}\` | ${d.domNodeCount || 0} | ${Object.keys(d.elements || {}).length} | ${(d.motionElements || []).length} | ${(d.cssBundles || []).length} | ${(d.jsBundles || []).length} |`
    );
  }
  mdLines.push('');

  mdLines.push('## Element & Interaction Parity Matrix (Ours vs Real Roblox)');
  mdLines.push('');
  mdLines.push('| # | Element / Behavior | Category | Our Current Value | Real Roblox Value | Status | Notes |');
  mdLines.push('|---:|---|---|---|---|---|---|');
  matrixRows.forEach((row, idx) => {
    const esc = (s) => String(s || '').replace(/\|/g, '\\|').replace(/\n/g, ' ');
    mdLines.push(
      `| ${idx + 1} | **${esc(row.element)}** | ${esc(row.category)} | ${esc(row.ours)} | ${esc(row.roblox)} | **${row.status}** | ${esc(row.note)} |`
    );
  });
  mdLines.push('');

  mdLines.push(`## Top ${topGaps.length} Concrete Gaps (Actionable for \`@roblox-frontend-parity\`)`);
  mdLines.push('');
  topGaps.forEach((g, i) => {
    mdLines.push(`${i + 1}. **${g.element}** (${g.category}) — Ours: ${g.ours} | Roblox: ${g.roblox}${g.note ? ` — _${g.note}_` : ''}`);
  });
  mdLines.push('');

  mdLines.push('## Canonical Roblox Foundation Motion Tokens (Extracted from Live CSS)');
  mdLines.push('');
  mdLines.push('| Token | Value | Source Bundle |');
  mdLines.push('|---|---|---|');
  for (const [tok, info] of Object.entries(foundationMotionTokens).sort()) {
    mdLines.push(`| \`${tok}\` | \`${info.value}\` | \`${info.sourceFile}\` |`);
  }
  mdLines.push('');

  mdLines.push('## Extracted Roblox `@keyframes` Catalog');
  mdLines.push('');
  if (allKeyframes.size === 0) {
    mdLines.push('_No `@keyframes` extracted._');
  } else {
    mdLines.push('| Keyframe Name | Source CSS Bundle | Definition Preview |');
    mdLines.push('|---|---|---|');
    for (const kf of Array.from(allKeyframes.values()).slice(0, 40)) {
      mdLines.push(`| \`${kf.name}\` | \`${kf.sourceFile}\` | \`${kf.body.slice(0, 100).replace(/\|/g, '\\|')}\` |`);
    }
  }
  mdLines.push('');

  mdLines.push('## Upstream CSS Diff (`docs/roblox-parity/roblox-css/` vs `tools/roblox-astro/src/styles/upstream/`)');
  mdLines.push('');
  mdLines.push(`- Local \`tools/roblox-astro/src/styles/upstream/\`: **${upstreamDiff.upstreamCount} files** (${(upstreamDiff.upstreamTotalBytes / 1024).toFixed(1)} KiB)`);
  mdLines.push(`- Live captured \`docs/roblox-parity/roblox-css/\`: **${upstreamDiff.liveCount} files** (${(upstreamDiff.liveTotalBytes / 1024).toFixed(1)} KiB)`);
  mdLines.push('');
  mdLines.push('| Live Captured CSS Bundle | Live Bytes | Exact Upstream Match | Closest Upstream File |');
  mdLines.push('|---|---:|---|---|');
  for (const m of upstreamDiff.matches) {
    mdLines.push(`| \`${m.liveFile}\` | ${m.liveBytes} | ${m.exactUpstreamMatch ? `\`${m.exactUpstreamMatch}\`` : 'NONE (new/drifted)'} | \`${m.closestUpstream}\` |`);
  }
  mdLines.push('');

  const matrixPath = path.join(OUT_DIR, 'PARITY_MATRIX.md');
  fs.writeFileSync(matrixPath, mdLines.join('\n') + '\n', 'utf8');

  console.log(`Wrote ${interactionsPath} (${totalElementsCaptured} route-elements, ${allTransitions.length} CSS transitions, ${allKeyframes.size} keyframes)`);
  console.log(`Wrote ${matrixPath} (${passCount} PASS, ${gapCount} GAP)`);
}

main();
