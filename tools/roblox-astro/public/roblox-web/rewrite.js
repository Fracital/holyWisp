// Bounded single-origin STomp URL rewriter and protocol interceptor for Roblox Web.
// Maps all 37 allowlisted Roblox/rbxcdn hosts (incl. telemetry blackholes) to fixed
// /rbx/<rule>/ paths. No open proxy, no arbitrary host passthrough, no cookies in URLs.
(() => {
  if (globalThis.__rbxRewriteInstalled) return;
  globalThis.__rbxRewriteInstalled = true;

  const HOST_TO_RULE = Object.freeze({
    'auth.roblox.com': 'auth',
    'users.roblox.com': 'users',
    'accountsettings.roblox.com': 'accountsettings',
    'apis.roblox.com': 'api',
    'api.roblox.com': 'legacyapi',
    'games.roblox.com': 'games',
    'clientsettings.roblox.com': 'clientsettings',
    'clientsettingscdn.roblox.com': 'clientsettingscdn',
    'locale.roblox.com': 'locale',
    'gameinternationalization.roblox.com': 'gameinternationalization',
    'setup.rbxcdn.com': 'cdn',
    'cdn.rbxcdn.com': 'rbxcdn',
    'fts.rbxcdn.com': 'fts',
    'assetdelivery.roblox.com': 'assetdelivery',
    'contentdelivery.roblox.com': 'contentdelivery',
    'thumbnails.rbxcdn.com': 'thumb',
    'thumbnails.roblox.com': 'thumbnails',
    'tr.rbxcdn.com': 'tr',
    'gamejoin.roblox.com': 'join',
    'avatar.roblox.com': 'avatar',
    'catalog.roblox.com': 'catalog',
    'develop.roblox.com': 'develop',
    'economy.roblox.com': 'economy',
    'friends.roblox.com': 'friends',
    'groups.roblox.com': 'groups',
    'voice.roblox.com': 'voice',
    'inventory.roblox.com': 'inventory',
    'trades.roblox.com': 'trades',
    'presence.roblox.com': 'presence',
    'chat.roblox.com': 'chat',
    'privatemessages.roblox.com': 'privatemessages',
    'notifications.roblox.com': 'notifications',
    'badges.roblox.com': 'badges',
    'publish.roblox.com': 'publish',
    'ecsv2.roblox.com': 'ecsv2',
    'ephemeralcounters.api.roblox.com': 'ephemeralcounters',
    'tracing.roblox.com': 'tracing',
  });

  function rewriteUrl(raw) {
    if (typeof raw !== 'string' || !raw) return raw;
    let parsed;
    try {
      parsed = new URL(raw, globalThis.location ? globalThis.location.origin : 'https://roblox.int.eli.gift');
    } catch {
      return raw;
    }
    if (parsed.protocol !== 'https:' && parsed.protocol !== 'http:') return raw;
    const host = parsed.hostname.toLowerCase();
    let rule = HOST_TO_RULE[host];
    if (!rule) {
      if (host.endsWith('.roblox.int.eli.gift') || host.endsWith('.roblox.in.net')) {
        const sub = host.endsWith('.roblox.int.eli.gift') ? host.slice(0, -20) : host.slice(0, -14);
        rule =
          HOST_TO_RULE[sub + '.roblox.com'] ||
          HOST_TO_RULE[sub + '.rbxcdn.com'] ||
          (sub === 'apis' ? 'api' : sub === 'gamejoin' ? 'join' : sub === 'www' ? 'api' : null);
      } else if (host.endsWith('.in.net')) {
        const sub = host.slice(0, -7);
        rule =
          HOST_TO_RULE[sub + '.roblox.com'] ||
          HOST_TO_RULE[sub + '.rbxcdn.com'] ||
          (sub === 'apis' ? 'api' : sub === 'gamejoin' ? 'join' : sub === 'www' ? 'api' : null);
      }
    }
    if (!rule && (parsed.pathname === '/v1/join-game' || parsed.pathname === '/v1/join-game-instance' || parsed.pathname === '/v1/join-play-together-game')) {
      rule = 'join';
    }
    if (!rule) return raw;
    const cleanPath = parsed.pathname.startsWith('/') ? parsed.pathname : '/' + parsed.pathname;
    return '/rbx/' + rule + cleanPath + parsed.search;
  }

  globalThis.__rbxUrlRewrite = rewriteUrl;
  globalThis.__rbxRewriteMap = HOST_TO_RULE;

  if (typeof globalThis.fetch === 'function') {
    const origFetch = globalThis.fetch;
    globalThis.fetch = function rbxFetch(input, init) {
      if (typeof input === 'string') {
        return origFetch.call(this, rewriteUrl(input), init);
      }
      if (typeof Request !== 'undefined' && input instanceof Request) {
        const next = rewriteUrl(input.url);
        if (next !== input.url) {
          return origFetch.call(this, new Request(next, input), init);
        }
      }
      return origFetch.call(this, input, init);
    };
  }

  if (typeof XMLHttpRequest !== 'undefined' && XMLHttpRequest.prototype && XMLHttpRequest.prototype.open) {
    const origOpen = XMLHttpRequest.prototype.open;
    XMLHttpRequest.prototype.open = function rbxXhrOpen(method, url, ...rest) {
      return origOpen.call(this, method, rewriteUrl(url), ...rest);
    };
  }

  // Intercept Roblox protocol/launcher triggers and route them into the Play Roblox popup.
  const PROTO_RE = /^(?:roblox-player|roblox):/i;

  function parseProtocolLaunch(rawUrl) {
    const str = String(rawUrl || '');
    const placeMatch = str.match(/(?:placeId|placeid)[=:](\d+)/i);
    const jobMatch = str.match(/(?:gameId|jobId)[=:]([a-z0-9-]+)/i);
    return {
      placeId: placeMatch ? placeMatch[1] : 'Baseplate',
      jobId: jobMatch ? jobMatch[1] : '',
      source: 'protocol',
      rawUrl: str.slice(0, 256),
    };
  }

  function triggerPlayModal(detail) {
    const payload = detail && typeof detail === 'object' ? detail : { placeId: String(detail || 'Baseplate') };
    if (typeof globalThis.__rbxOpenPlayModal === 'function') {
      globalThis.__rbxOpenPlayModal(payload);
      return true;
    }
    if (typeof globalThis.dispatchEvent === 'function' && typeof CustomEvent === 'function') {
      globalThis.dispatchEvent(new CustomEvent('rbx:open-play-modal', { detail: payload }));
      return true;
    }
    return false;
  }

  globalThis.__rbxTriggerPlayModal = triggerPlayModal;

  if (typeof globalThis.open === 'function') {
    const origWinOpen = globalThis.open;
    globalThis.open = function rbxWinOpen(url, ...rest) {
      if (typeof url === 'string' && PROTO_RE.test(url)) {
        triggerPlayModal(parseProtocolLaunch(url));
        return null;
      }
      return origWinOpen.call(this, url, ...rest);
    };
  }

  if (typeof document !== 'undefined' && typeof document.addEventListener === 'function') {
    document.addEventListener('click', (ev) => {
      const a = ev.target && typeof ev.target.closest === 'function' ? ev.target.closest('a[href]') : null;
      if (!a) return;
      const href = a.getAttribute('href') || '';
      if (PROTO_RE.test(href)) {
        ev.preventDefault();
        ev.stopImmediatePropagation();
        triggerPlayModal(parseProtocolLaunch(href));
      }
    }, true);
  }

  if (typeof HTMLIFrameElement !== 'undefined' && HTMLIFrameElement.prototype) {
    const desc = Object.getOwnPropertyDescriptor(HTMLIFrameElement.prototype, 'src');
    if (desc && typeof desc.set === 'function') {
      Object.defineProperty(HTMLIFrameElement.prototype, 'src', {
        configurable: true,
        enumerable: desc.enumerable,
        get: desc.get,
        set(val) {
          if (typeof val === 'string' && PROTO_RE.test(val)) {
            triggerPlayModal(parseProtocolLaunch(val));
            return;
          }
          return desc.set.call(this, val);
        },
      });
    }
    const origSetAttr = HTMLIFrameElement.prototype.setAttribute;
    if (typeof origSetAttr === 'function') {
      HTMLIFrameElement.prototype.setAttribute = function rbxIframeSetAttr(name, val) {
        if (typeof name === 'string' && name.toLowerCase() === 'src' && typeof val === 'string' && PROTO_RE.test(val)) {
          triggerPlayModal(parseProtocolLaunch(val));
          return;
        }
        return origSetAttr.call(this, name, val);
      };
    }
  }

  const rbxGlobal = (globalThis.Roblox = globalThis.Roblox || {});
  const protoIface = (rbxGlobal.ProtocolHandlerClientInterface = rbxGlobal.ProtocolHandlerClientInterface || {});
  protoIface.startRobloxAndRun = function startRobloxAndRun(params) {
    const pid = params && (params.placeId || params.placeLauncherUrl)
      ? String(params.placeId || parseProtocolLaunch(params.placeLauncherUrl).placeId)
      : 'Baseplate';
    triggerPlayModal({ placeId: pid, source: 'ProtocolHandlerClientInterface' });
    return true;
  };
  protoIface.launchProtocolUrl = function launchProtocolUrl(url) {
    triggerPlayModal(parseProtocolLaunch(url));
    return true;
  };
  protoIface.openDesktopApp = function openDesktopApp(url) {
    triggerPlayModal(parseProtocolLaunch(url));
    return true;
  };

  const launcher = (rbxGlobal.GameLauncher = rbxGlobal.GameLauncher || {});
  launcher.joinMultiplayerGame = function joinMultiplayerGame(placeId) {
    triggerPlayModal({ placeId: String(placeId || 'Baseplate'), source: 'GameLauncher' });
    return true;
  };
  launcher.joinGameInstance = function joinGameInstance(placeId, gameId) {
    triggerPlayModal({ placeId: String(placeId || 'Baseplate'), jobId: String(gameId || ''), source: 'GameLauncher' });
    return true;
  };
})();
