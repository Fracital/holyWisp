/* holyWisp Roblox PWA Service Worker
 *
 * Caching strategy:
 *   - Versioned static assets (/_astro/*, /fonts/*, /icons/*, WasmLoader.js,
 *     WebClient.wasm, CSS/JS/WASM/font/image assets): Cache-first
 *   - HTML pages / navigations: Stale-while-revalidate with offline fallback
 *   - API endpoints (/roblox/*, /rcc/*): Network-first (GET only)
 *   - Auth endpoints & mutations (non-GET, /roblox/account/*, /login, /signup,
 *     responses with Cache-Control: no-store or Set-Cookie): NEVER cached
 */

'use strict';

const CACHE_VERSION = 'v14';
const STATIC_CACHE = `holywisp-roblox-static-${CACHE_VERSION}`;

const VALID_CACHES = new Set([STATIC_CACHE, 'rbx-studio-hot-v1', 'rbx-studio-blk-v1']);

const SHELL_URLS = [
  '/manifest.webmanifest',
  '/icons/icon-192.png',
  '/icons/icon-512.png',
  '/icons/icon-maskable.png',
];

const WASM_PRECACHE_URLS = [];

const VERSIONED_ASSET_PREFIXES = ['/_astro/', '/fonts/'];

const AUTH_PATH_PREFIXES = [
  '/roblox/account/',
  '/login',
  '/signup',
];

const API_PATH_PREFIXES = ['/roblox/', '/rcc/', '/v1/ads/', '/user-sponsorship/'];

const OFFLINE_HTML = `<!doctype html>
<html lang="en" data-theme="dark">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>Offline - Roblox</title>
  <style>
    :root { color-scheme: dark; }
    * { box-sizing: border-box; }
    body {
      margin: 0;
      min-height: 100vh;
      display: grid;
      place-items: center;
      padding: 24px;
      background: #191b1d;
      color: #f7f7f8;
      font-family: "Builder Sans", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
    }
    .card {
      width: 100%;
      max-width: 420px;
      background: #232527;
      border: 1px solid #393b3d;
      border-radius: 12px;
      padding: 28px;
      text-align: center;
      box-shadow: 0 8px 24px rgba(0, 0, 0, 0.35);
    }
    .badge {
      display: inline-grid;
      place-items: center;
      width: 56px;
      height: 56px;
      margin: 0 auto 14px;
      color: #f7f7f8;
    }
    h1 {
      margin: 0 0 8px;
      font-size: 20px;
      font-weight: 700;
    }
    p {
      margin: 0 0 18px;
      color: #bdbebe;
      font-size: 14px;
      line-height: 1.5;
    }
    .status {
      font-size: 12px;
      color: #9ca3af;
      margin-bottom: 16px;
    }
    .actions {
      display: flex;
      gap: 10px;
      justify-content: center;
    }
    button, a {
      display: inline-flex;
      align-items: center;
      justify-content: center;
      height: 38px;
      padding: 0 18px;
      border-radius: 8px;
      font-size: 14px;
      font-weight: 600;
      text-decoration: none;
      cursor: pointer;
    }
    button {
      border: 0;
      background: #335fff;
      color: #ffffff;
    }
    button:hover { background: #254de0; }
    a {
      border: 1px solid #53565a;
      background: #2b2d30;
      color: #f7f7f8;
    }
    a:hover { background: #323539; }
  </style>
</head>
<body>
  <main class="card">
    <div class="badge" aria-hidden="true">
      <svg width="48" height="48" viewBox="0 0 32 32" fill="currentColor" aria-hidden="true">
        <path d="M7.91703 2L2 24.083L24.083 30L30 7.91703L7.91703 2ZM18.2592 19.9135L12.0885 18.2592L13.7427 12.0885L19.916 13.7427L18.2592 19.9135Z"/>
      </svg>
    </div>
    <h1>Unable to connect</h1>
    <p>Roblox could not reach the server right now. Trying to reconnect automatically...</p>
    <div id="reconnect-status" class="status">Reconnecting...</div>
    <div class="actions">
      <button type="button" onclick="location.reload()">Retry</button>
      <a href="/home">Go Home</a>
    </div>
  </main>
  <script>
    (function () {
      var tries = 0;
      var statusEl = document.getElementById('reconnect-status');
      function probe() {
        tries++;
        fetch('/roblox/tix/health', { cache: 'no-store' })
          .then(function (r) {
            if (r && r.ok) {
              if (statusEl) statusEl.textContent = 'Connection restored. Reloading...';
              location.reload();
            } else {
              if (statusEl) statusEl.textContent = 'Retrying connection (attempt ' + tries + ')...';
            }
          })
          .catch(function () {
            if (statusEl) statusEl.textContent = 'Retrying connection (attempt ' + tries + ')...';
          });
      }
      window.addEventListener('online', probe);
      setInterval(probe, 2500);
    })();
  </script>
</body>
</html>`;

function isAuthPath(pathname) {
  return AUTH_PATH_PREFIXES.some(
    (prefix) => pathname === prefix || pathname.startsWith(prefix)
  );
}

function isApiPath(pathname) {
  return API_PATH_PREFIXES.some((prefix) => pathname.startsWith(prefix));
}

function isVersionedOrStaticAsset(pathname) {
  return VERSIONED_ASSET_PREFIXES.some((prefix) => pathname.startsWith(prefix));
}

function isCacheableResponse(response) {
  if (!response || !response.ok) {
    return false;
  }
  // Never cache opaque cross-origin or partial responses.
  if (response.type !== 'basic' && response.type !== 'cors') {
    return false;
  }
  if (response.status === 206) {
    return false;
  }
  const cacheControl = (response.headers.get('Cache-Control') || '').toLowerCase();
  if (cacheControl.includes('no-store') || cacheControl.includes('private')) {
    return false;
  }
  if (response.headers.has('Set-Cookie')) {
    return false;
  }
  return true;
}

function offlinePageResponse() {
  return new Response(OFFLINE_HTML, {
    status: 503,
    statusText: 'Service Unavailable',
    headers: {
      'Content-Type': 'text/html; charset=utf-8',
      'Cache-Control': 'no-store',
    },
  });
}

function offlineApiResponse() {
  return new Response(
    JSON.stringify({ error: 'offline', message: 'Network unavailable' }),
    {
      status: 503,
      statusText: 'Service Unavailable',
      headers: {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
      },
    }
  );
}

async function cacheFirst(request, cacheName, requireImage = false) {
  const cache = await caches.open(cacheName);
  const cached = await cache.match(request);
  if (cached) {
    if (!requireImage || (cached.headers.get('Content-Type') || '').toLowerCase().startsWith('image/')) {
      return cached;
    }
    cache.delete(request).catch(() => {});
  }
  try {
    const response = await fetch(request);
    const ct = (response.headers.get('Content-Type') || '').toLowerCase();
    if (isCacheableResponse(response) && (!requireImage || ct.startsWith('image/'))) {
      cache.put(request, response.clone()).catch(() => {});
    }
    return response;
  } catch (_err) {
    return new Response('', { status: 504, statusText: 'Gateway Timeout' });
  }
}

async function staleWhileRevalidate(request, cacheName, allowCache = true) {
  const cache = await caches.open(cacheName);
  const cached = allowCache ? await cache.match(request) : undefined;

  const networkPromise = fetch(request.url, {
    credentials: 'same-origin',
    cache: allowCache ? 'default' : 'no-store',
    redirect: 'follow',
  })
    .then((response) => {
      if (allowCache && isCacheableResponse(response)) {
        cache.put(request, response.clone()).catch(() => {});
      }
      return response;
    })
    .catch(() => null);

  if (cached) {
    return cached;
  }

  const networkResponse = await networkPromise;
  if (networkResponse) {
    return networkResponse;
  }

  return offlinePageResponse();
}

async function networkFirstApi(request, cacheName) {
  const cache = await caches.open(cacheName);
  try {
    const response = await fetch(request);
    if (isCacheableResponse(response)) {
      cache.put(request, response.clone()).catch(() => {});
    }
    return response;
  } catch (_err) {
    const cached = await cache.match(request);
    if (cached) {
      return cached;
    }
    return offlineApiResponse();
  }
}

self.addEventListener('install', (event) => {
  event.waitUntil(
    (async () => {
      const staticCache = await caches.open(STATIC_CACHE);
      await Promise.allSettled(
        [...SHELL_URLS, ...WASM_PRECACHE_URLS].map((url) =>
          fetch(url, { cache: 'reload' }).then((res) => {
            if (isCacheableResponse(res)) {
              return staticCache.put(url, res);
            }
          })
        )
      );
      await self.skipWaiting();
    })()
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    (async () => {
      const keys = await caches.keys();
      await Promise.all(
        keys
          .filter((key) => !VALID_CACHES.has(key))
          .map((key) => caches.delete(key))
      );
      await self.clients.claim();
    })()
  );
});

self.addEventListener('message', (event) => {
  const data = event.data;
  if (!data || typeof data !== 'object') {
    return;
  }
  if (data.type === 'SKIP_WAITING') {
    self.skipWaiting();
  } else if (data.type === 'CLEAR_CACHES') {
    event.waitUntil(
      caches.keys().then((keys) =>
        Promise.all(
          keys
            .filter((key) => key.startsWith('holywisp-roblox-'))
            .map((key) => caches.delete(key))
        )
      )
    );
  }
});

self.addEventListener('fetch', (event) => {
  const { request } = event;

  // Never intercept or cache non-GET requests (POST/PUT/PATCH/DELETE, auth mutations, etc.)
  if (request.method !== 'GET') {
    return;
  }

  let url;
  try {
    url = new URL(request.url);
  } catch (_err) {
    return;
  }

  // Only handle same-origin HTTP(S) requests
  if (url.origin !== self.location.origin) {
    return;
  }
  if (url.protocol !== 'http:' && url.protocol !== 'https:') {
    return;
  }

  const { pathname } = url;

  // Never intercept or cache auth endpoints (login, signup, account sessions, etc.)
  if (isAuthPath(pathname)) {
    return;
  }

  // Never intercept or cache root landing page '/' so browser handles navigation directly
  if (pathname === '/' && (request.mode === 'navigate' || (request.headers.get('Accept') || '').includes('text/html'))) {
    return;
  }

  // Network-only for APIs, thumbnails, runtime assets, and player/studio routes
  if (
    isApiPath(pathname) ||
    pathname.startsWith('/v1/') ||
    pathname.startsWith('/play-frame') ||
    pathname.startsWith('/thumbs/') ||
    pathname.startsWith('/roblox-web/') ||
    pathname.startsWith('/assets/rt/') ||
    pathname.startsWith('/rbx/') ||
    pathname.startsWith('/asset/') ||
    pathname.startsWith('/macos-studio/')
  ) {
    return;
  }

  // Only cache-first truly content-hashed /_astro/* and /fonts/* files
  if (isVersionedOrStaticAsset(pathname)) {
    event.respondWith(cacheFirst(request, STATIC_CACHE, false));
    return;
  }

  // HTML pages / navigations: always network-only with offline fallback
  const accept = request.headers.get('Accept') || '';
  if (request.mode === 'navigate' || accept.includes('text/html')) {
    event.respondWith(fetch(request).catch(() => offlinePageResponse()));
    return;
  }
});
