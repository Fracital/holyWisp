// Roblox Ad Slots with User-Generated Ads + Rev.IQ (STomp DirectLoader) fallback.
// Mirrors pm.eli.gift's exact mountShadow + fracit.al + rewarded-gate + watchRailFill technique.

const CLOSE_KEY = 'rbx_ad_closed_at';
const CLOSE_TTL_MS = 10 * 60 * 1000;
const WISP_URL = 'wss://holywisp.fracit.al/';
const DEFAULT_REVIQ_HOST = 'fracit.al';

const TRANSPARENT_DOMAINS = [
  'rev.iq', '*.rev.iq', '*.r9x.in', 'gvl.inth.app', 'user.consent.rocks', '*.escalated.io',
  'googletagmanager.com', '*.googletagmanager.com', 'google-analytics.com', '*.google-analytics.com',
  'analytics.google.com', '*.analytics.google.com', '*.doubleclick.net', 'googlesyndication.com',
  '*.googlesyndication.com', '*.googleadservices.com', '*.googletagservices.com',
  '*.adtrafficquality.google', 'imasdk.googleapis.com', '*.2mdn.net',
  '*.risecodes.com', '*.onlinemediasolutions.com', '*.pubx.ai', '*.pubmatic.com',
  '*.openx.net', '*.adnxs.com', '*.adnxs-simple.com', '*.3lift.com', '*.criteo.com',
  '*.criteo.net', '*.rlcdn.com', 'id5-sync.com', '*.id5-sync.com', '*.adsrvr.org',
  '*.media.net', '*.gumgum.com', '*.inmobi.com', '*.missena.io', '*.sparteo.com',
  '*.smilewanted.com', '*.trustedstack.com', '*.richaudience.com', '*.nexx360.io',
  '*.omni-dex.io', '*.servenobids.com', '*.yellowblue.io', '*.dotomi.com',
  '*.cootlogix.com', '*.marphezis.com', '*.bbvms.com', 'bids.ws', '*.bids.ws',
  '*.genieesspv.jp', '*.gssprt.jp', '*.iionads.com', '*.apester.com',
  '*.amazon-adsystem.com', '*.rubiconproject.com', '*.casalemedia.com', '*.indexww.com',
  '*.flashtalking.com', '*.adform.net', '*.serving-sys.com', '*.sharethrough.com',
  '*.smartadserver.com', '*.yieldmo.com', '*.kargo.com', '*.adroll.com', '*.stackadapt.com',
];

interface AdServeDecision {
  source: 'ugc' | 'reviq';
  slot: number;
  slotName: string;
  width: number;
  height: number;
  reviqHost?: string;
  reviqSlot?: string;
  wispUrl?: string;
  ad?: {
    id: number;
    adType: number;
    name: string;
    targetUrl: string;
    imageUrl: string;
  };
}

let loaderPromise: Promise<any> | null = null;

function isAuthOrDisabledPath(): boolean {
  const p = location.pathname;
  return (
    p.startsWith('/login') ||
    p.startsWith('/signup') ||
    p.startsWith('/logout') ||
    p.startsWith('/admin')
  );
}

function isPlayModalOpen(): boolean {
  const modal = document.getElementById('wasm-player-modal') || document.getElementById('rbx-play-modal');
  if (!modal) return false;
  return !modal.hidden && getComputedStyle(modal).display !== 'none';
}

function isClosedRecently(): boolean {
  try {
    const ts = Number(localStorage.getItem(CLOSE_KEY) || '0') || 0;
    return ts > 0 && Date.now() - ts < CLOSE_TTL_MS;
  } catch {
    return false;
  }
}

function buildAdFrameHtml(host: string, slotName: string, maxW: number): string {
  return (
    '<!doctype html><html lang="en"><head><meta charset="utf-8">' +
    '<meta name="viewport" content="width=device-width,initial-scale=1">' +
    '<base target="_blank">' +
    '<style>html,body{margin:0;padding:0;width:100%;height:100%;overflow:hidden;background:transparent!important;display:flex;align-items:center;justify-content:center}' +
    '#v-wrap{width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden;background:transparent!important}' +
    '#v-wrap iframe,#v-wrap video{max-width:' + (maxW || 300) + 'px;max-height:100%;background:transparent!important;border:0}</style>' +
    '<script>(function(){' +
    'window.__reviqRewardedGate=true;' +
    'var add=EventTarget.prototype.addEventListener;' +
    'EventTarget.prototype.addEventListener=function(t,fn,o){' +
    'if(t==="click"&&this instanceof Element&&this.hasAttribute("data-google-rewarded"))return;' +
    'return add.call(this,t,fn,o);};' +
    'var g=(window.googletag=window.googletag||{});g.cmd=g.cmd||[];' +
    'g.cmd.push(function(){' +
    'var gt=window.googletag,origDef=gt.defineOutOfPageSlot;' +
    'if(typeof origDef==="function"){gt.defineOutOfPageSlot=function(u,f){' +
    'var oop=gt.enums&&gt.enums.OutOfPageFormat;' +
    'if(oop&&(f===oop.REWARDED||f===oop.INTERSTITIAL||f===oop.WEB_INTERSTITIAL))return null;' +
    'return origDef.apply(this,arguments);};}' +
    'var p=gt.pubads&&gt.pubads();if(!p)return;' +
    'var on=p.addEventListener;' +
    'var block=function(e){if(e&&typeof e.makeRewardedVisible==="function"){e.makeRewardedVisible=function(){return false;};}};' +
    'p.addEventListener=function(t,fn){if(t==="rewardedSlotReady")return on.call(this,t,block);return on.apply(this,arguments);};' +
    'on.call(p,"rewardedSlotReady",block);' +
    '});})();<\/script></head>' +
    '<body><div id="v-wrap"><div data-ad="' + slotName + '"></div></div>' +
    '<script src="https://js.rev.iq/' + host + '" async><\/script></body></html>'
  );
}

function hasRenderedCreative(root: ParentNode | null): boolean {
  if (!root) return false;
  const nodes = root.querySelectorAll('iframe, img, canvas, video, ins, a > img, [data-google-query-id]');
  for (let i = 0; i < nodes.length; i++) {
    const el = nodes[i] as HTMLElement;
    const rect = el.getBoundingClientRect ? el.getBoundingClientRect() : null;
    if (rect && rect.width >= 100 && rect.height >= 30) {
      if (el.tagName === 'IMG') {
        const img = el as HTMLImageElement;
        if (!img.complete || img.naturalWidth === 0) continue;
      }
      return true;
    }
  }
  return false;
}

function watchSlotFill(slotWrap: HTMLElement, hostEl: HTMLElement): void {
  let settled = false;
  const observers: MutationObserver[] = [];

  const cleanup = () => {
    clearInterval(pollId);
    clearTimeout(timeoutId);
    for (const mo of observers) {
      try { mo.disconnect(); } catch {}
    }
    observers.length = 0;
  };

  const check = (): boolean => {
    if (settled || slotWrap.classList.contains('is-hidden')) return true;
    if (hasRenderedCreative(hostEl) || (hostEl.shadowRoot && hasRenderedCreative(hostEl.shadowRoot))) {
      settled = true;
      slotWrap.classList.add('is-filled');
      cleanup();
      return true;
    }
    return false;
  };

  if (typeof MutationObserver === 'function') {
    try {
      const mo = new MutationObserver(check);
      mo.observe(hostEl, { childList: true, subtree: true, attributes: true });
      observers.push(mo);
      if (hostEl.shadowRoot) {
        const smo = new MutationObserver(check);
        smo.observe(hostEl.shadowRoot, { childList: true, subtree: true, attributes: true });
        observers.push(smo);
      }
    } catch {}
  }

  const pollId = window.setInterval(check, 400);
  const timeoutId = window.setTimeout(() => {
    if (!settled && !check()) {
      settled = true;
      slotWrap.classList.remove('is-filled');
      slotWrap.classList.add('is-hidden');
      cleanup();
    }
  }, 8000);
}

function getStompLoader(wispUrl: string, reviqHost: string): Promise<any> {
  if (loaderPromise) return loaderPromise;
  const rtBase = '/assets/rt';
  // Bypass Vite bundling for runtime STomp ESM bundles while avoiding new Function().
  const dynImport = (u: string) => import(/* @vite-ignore */ u);
  loaderPromise = Promise.all([dynImport(rtBase + '/c.mjs'), dynImport(rtBase + '/d.mjs')])
    .then(([ctrlMod, directMod]) => {
      const createDirectTransport = ctrlMod.createDirectTransport;
      const createDirectLoader = directMod.createDirectLoader;
      if (typeof createDirectTransport !== 'function' || typeof createDirectLoader !== 'function') {
        throw new Error('stomp direct loader unavailable');
      }
      return createDirectTransport({
        worker: rtBase + '/tw.js',
        transport: {
          module: rtBase + '/hw.mjs',
          options: [{ wisp: wispUrl || WISP_URL }],
          webTransport: true,
          transparentDomains: TRANSPARENT_DOMAINS,
        },
      }).then((transport: any) =>
        createDirectLoader({
          transport,
          wasm: rtBase + '/core.wasm',
          obfuscateDom: true,
          frameBridge: '__rbxAdBridge',
          onOpen: (url: string) => {
            try { window.open(url, '_blank', 'noopener'); } catch {}
          },
        }),
      );
    })
    .then((loader: any) => {
      try {
        loader
          .prefetch(
            [
              'https://js.rev.iq/' + (reviqHost || DEFAULT_REVIQ_HOST),
              'https://securepubads.g.doubleclick.net/tag/js/gpt.js',
            ],
            'raw',
          )
          .catch(() => {});
      } catch {}
      return loader;
    });
  return loaderPromise;
}

function renderUgcAd(slotWrap: HTMLElement, hostEl: HTMLElement, decision: AdServeDecision): void {
  const ad = decision.ad!;
  const a = document.createElement('a');
  a.className = 'rbx-ad-ugc-link';
  a.href = ad.targetUrl;
  a.title = ad.name;
  a.addEventListener('click', () => {
    try {
      navigator.sendBeacon?.('/v1/ads/click', JSON.stringify({ adId: ad.id }));
    } catch {}
  });

  const img = document.createElement('img');
  img.src = ad.imageUrl;
  img.alt = ad.name;
  img.width = decision.width;
  img.height = decision.height;
  img.loading = 'lazy';
  img.style.cssText = 'display:block;max-width:100%;height:auto;border:0;object-fit:cover;';
  a.appendChild(img);

  hostEl.innerHTML = '';
  hostEl.appendChild(a);
  slotWrap.dataset.rbxAdSource = 'ugc';
  slotWrap.classList.add('is-filled');
  slotWrap.classList.remove('is-hidden');

  try {
    fetch('/v1/ads/impression', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ adId: ad.id }),
      keepalive: true,
    }).catch(() => {});
  } catch {}
}

export function initRobloxAdSlots(): void {
  const wraps = Array.from(document.querySelectorAll<HTMLElement>('[data-rbx-ad-wrap]'));
  if (!wraps.length) return;

  if (isAuthOrDisabledPath() || isClosedRecently()) {
    for (const w of wraps) w.classList.add('is-hidden');
    return;
  }

  for (const w of wraps) {
    const closeBtn = w.querySelector<HTMLButtonElement>('[data-rbx-ad-close]');
    if (closeBtn) {
      closeBtn.addEventListener('click', () => {
        try { localStorage.setItem(CLOSE_KEY, String(Date.now())); } catch {}
        for (const el of wraps) el.classList.add('is-hidden');
      });
    }
  }

  // Hide ads cleanly while the full-screen WASM gameplay modal is open.
  const syncModalVisibility = () => {
    if (isPlayModalOpen()) {
      for (const w of wraps) w.classList.add('is-paused');
    } else {
      for (const w of wraps) w.classList.remove('is-paused');
    }
  };
  document.addEventListener('rbx-play-modal-change', syncModalVisibility);

  // Skip booting STomp if on a game page that may launch WebClient.wasm immediately until idle.
  const boot = () => {
    if (isPlayModalOpen() || isClosedRecently()) return;
    for (const wrap of wraps) {
      const slotEl = wrap.querySelector<HTMLElement>('[data-rbx-ad-slot]');
      if (!slotEl) continue;
      const slotType = slotEl.dataset.rbxAdSlot || '1';
      if (slotType === '2' && window.innerWidth < 1380) {
        wrap.classList.add('is-hidden');
        continue;
      }

      fetch('/v1/ads/serve?slot=' + encodeURIComponent(slotType), {
        credentials: 'same-origin',
        headers: { Accept: 'application/json' },
      })
        .then((r) => (r.ok ? r.json() : null))
        .then((decision: AdServeDecision | null) => {
          if (!decision) {
            wrap.classList.add('is-hidden');
            return;
          }
          if (decision.source === 'ugc' && decision.ad) {
            renderUgcAd(wrap, slotEl, decision);
            return;
          }

          const reviqHost = decision.reviqHost || DEFAULT_REVIQ_HOST;
          const slotName =
            decision.reviqSlot ||
            (slotType === '1'
              ? window.innerWidth >= 760
                ? 'leaderboard-1'
                : 'mobile-unit-bottom'
              : slotType === '2'
                ? 'left-rail-2'
                : 'left-rail-1');
          const width =
            slotType === '1'
              ? Math.min(decision.width || 728, Math.max(300, Math.floor(slotEl.clientWidth) || 728))
              : decision.width || (slotType === '2' ? 160 : 300);
          const height = slotType === '1' && width < 728 ? 50 : decision.height || 90;

          const hostEl = document.createElement('div');
          hostEl.style.cssText =
            'display:block;width:' +
            width +
            'px;height:' +
            height +
            'px;max-width:100%;overflow:hidden;background:transparent;flex:0 0 auto;';
          slotEl.innerHTML = '';
          slotEl.appendChild(hostEl);
          wrap.dataset.rbxAdSource = 'reviq';

          getStompLoader(decision.wispUrl || WISP_URL, reviqHost)
            .then((loader) => {
              const html = buildAdFrameHtml(reviqHost, slotName, width);
              const targetUrl =
                'https://' +
                reviqHost +
                '/_/v?slot=' +
                encodeURIComponent(slotName) +
                '&mw=' +
                encodeURIComponent(String(width));
              return loader.mountShadow(hostEl, targetUrl, {
                html,
                preload: true,
                workerUrl: '/assets/rt/vd.js',
                isolation: 'ad',
              });
            })
            .then(() => {
              watchSlotFill(wrap, hostEl);
            })
            .catch(() => {
              wrap.classList.add('is-hidden');
            });
        })
        .catch(() => {
          wrap.classList.add('is-hidden');
        });
    }
  };

  // Wait until window load completes before running boot so getComputedStyle /
  // clientWidth reads never force layout before stylesheets finish loading.
  const scheduleBoot = () => {
    if ('requestIdleCallback' in window) {
      (window as any).requestIdleCallback(boot, { timeout: 2500 });
    } else {
      window.setTimeout(boot, 800);
    }
  };
  if (document.readyState === 'complete') {
    scheduleBoot();
  } else {
    window.addEventListener('load', scheduleBoot, { once: true });
  }
}
