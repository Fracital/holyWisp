/* eslint-disable */
"use strict";
(() => {
  // Same-origin WebClient pthread worker stub.
  // When loaded via importScripts(stubUrl) inside a blob: worker, self.location.search is empty,
  // so recover the stub URL query string from the script's own stack frame when needed.
  let stubUrlStr = self.location.href;
  let params = new URLSearchParams(self.location.search);
  if (!params.get("src") || !params.get("wt")) {
    try {
      const m = String(new Error().stack || "").match(/https?:\/\/[^\s"')]+stub\.js\?[^\s"')]+/);
      if (m) {
        const clean = m[0].replace(/:\d+(?::\d+)?$/, "");
        const u = new URL(clean);
        stubUrlStr = u.href;
        params = u.searchParams;
      }
    } catch {
      // ignore stack parse failure
    }
  }
  const resolvedOrigin = (self.location.origin && self.location.origin !== "null")
    ? self.location.origin
    : new URL(stubUrlStr).origin;
  const resolvedHost = new URL(resolvedOrigin).host;
  const src = params.get("src") || (resolvedOrigin + "/rbx/cdn/WebClient.js?v=10");
  const engineScriptUrl = new URL(src, stubUrlStr);
  if (engineScriptUrl.origin !== resolvedOrigin) {
    throw new Error(`[stub] refusing to load cross-origin engine script from ${engineScriptUrl.href}`);
  }
  self.__rbxOrigin = resolvedOrigin;
  const wt = params.get("wt");
  if (wt) {
    try {
      const wtUrl = new URL(wt, stubUrlStr);
      if (
        (wtUrl.protocol === "wss:" || wtUrl.protocol === "ws:") &&
        wtUrl.host === resolvedHost &&
        wtUrl.pathname === "/wt-relay"
      ) {
        self.__rbxWtRelayUrl = wtUrl.href;
      }
    } catch {
      // ignore invalid wt query param
    }
  }

  // Rewrite Roblox subdomain requests inside pthread workers to same-origin /stomp/up/<rule>/ routes
  // so HttpRbxApiService calls (MarketplaceService:GetProductInfo, Player:IsInGroup, etc.) never escape.
  const RULE_MAP = {
    "auth.roblox.com": "auth",
    "users.roblox.com": "users",
    "accountsettings.roblox.com": "accountsettings",
    "apis.roblox.com": "api",
    "api.roblox.com": "legacyapi",
    "games.roblox.com": "games",
    "clientsettings.roblox.com": "clientsettings",
    "clientsettingscdn.roblox.com": "clientsettingscdn",
    "locale.roblox.com": "locale",
    "gameinternationalization.roblox.com": "gameinternationalization",
    "setup.rbxcdn.com": "cdn",
    "cdn.rbxcdn.com": "rbxcdn",
    "fts.rbxcdn.com": "fts",
    "assetdelivery.roblox.com": "assetdelivery",
    "contentdelivery.roblox.com": "contentdelivery",
    "thumbnails.rbxcdn.com": "thumb",
    "thumbnails.roblox.com": "thumbnails",
    "tr.rbxcdn.com": "tr",
    "gamejoin.roblox.com": "join",
    "avatar.roblox.com": "avatar",
    "catalog.roblox.com": "catalog",
    "develop.roblox.com": "develop",
    "economy.roblox.com": "economy",
    "friends.roblox.com": "friends",
    "groups.roblox.com": "groups",
    "voice.roblox.com": "voice",
    "inventory.roblox.com": "inventory",
    "trades.roblox.com": "trades",
    "presence.roblox.com": "presence",
    "chat.roblox.com": "chat",
    "privatemessages.roblox.com": "privatemessages",
    "notifications.roblox.com": "notifications",
    "badges.roblox.com": "badges",
    "publish.roblox.com": "publish",
    "ecsv2.roblox.com": "ecsv2",
    "ephemeralcounters.api.roblox.com": "ephemeralcounters",
    "tracing.roblox.com": "tracing",
    "www.roblox.com": "api",
    "roblox.com": "api",
    "web.roblox.com": "api",
    "assetgame.roblox.com": "api",
    "data.roblox.com": "api",
    "textfilter.roblox.com": "api",
    "gamepersistence.roblox.com": "api",
    "followings.roblox.com": "friends",
    "premiumfeatures.roblox.com": "api",
  };
  const ASSET_HOSTS = new Set([
    "www.roblox.in.net",
    "roblox.in.net",
    "www.roblox.com",
    "roblox.com",
    "web.roblox.com",
    "assetgame.roblox.com",
  ]);
  const rewriteUrl = (u) => {
    if (typeof u !== "string") return u;
    if (/^\/v1\/join-(?:game|game-instance|play-together-game)(?:$|\?)/.test(u)) {
      return self.__rbxOrigin + "/stomp/up/join" + u;
    }
    const m = u.match(/^https?:\/\/([^/?#]+)(\/[^#]*)?/i);
    if (!m) return u;
    const host = m[1].toLowerCase();
    const pathAndQuery = m[2] || "/";
    if (ASSET_HOSTS.has(host) && /^\/(?:v1\/)?asset(?:\/|\?|$)/i.test(pathAndQuery)) {
      const qIdx = pathAndQuery.indexOf("?");
      const qs = qIdx >= 0 ? pathAndQuery.slice(qIdx) : "";
      return self.__rbxOrigin + "/stomp/up/assetdelivery/v1/asset/" + qs;
    }
    let rule = RULE_MAP[host];
    if (!rule && /^c\d+\.rbxcdn\.com$/i.test(host)) rule = "rbxcdn";
    if (!rule && /^t\d+\.rbxcdn\.com$/i.test(host)) rule = "thumb";
    if (!rule && (host.endsWith(".roblox.in.net") || host.endsWith(".in.net"))) {
      const sub = host.endsWith(".roblox.in.net") ? host.slice(0, -14) : host.slice(0, -7);
      rule =
        RULE_MAP[sub + ".roblox.com"] ||
        RULE_MAP[sub + ".rbxcdn.com"] ||
        (sub === "apis" ? "api" : sub === "gamejoin" ? "join" : sub === "www" ? "api" : null);
    }
    if (!rule && /^\/v1\/join-(?:game|game-instance|play-together-game)(?:$|\?)/.test(pathAndQuery)) {
      rule = "join";
    }
    return rule ? self.__rbxOrigin + "/stomp/up/" + rule + pathAndQuery : u;
  };
  self.__rbxUrlRewrite = rewriteUrl;
  if (typeof self.fetch === "function") {
    const origFetch = self.fetch.bind(self);
    self.fetch = (input, init) => {
      if (typeof input === "string") return origFetch(rewriteUrl(input), init);
      if (input && typeof input.url === "string") {
        const next = rewriteUrl(input.url);
        if (next !== input.url) return origFetch(new Request(next, input), init);
      }
      return origFetch(input, init);
    };
  }
  if (typeof XMLHttpRequest !== "undefined" && XMLHttpRequest.prototype && XMLHttpRequest.prototype.open) {
    const origOpen = XMLHttpRequest.prototype.open;
    XMLHttpRequest.prototype.open = function patchedOpen(method, url, async = true, user, pass) {
      return origOpen.call(this, method, rewriteUrl(typeof url === "string" ? url : String(url)), async, user ?? null, pass ?? null);
    };
  }

  importScripts(engineScriptUrl.href);
})();
