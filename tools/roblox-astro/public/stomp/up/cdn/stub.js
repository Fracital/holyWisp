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
    "www.roblox.int.eli.gift",
    "roblox.int.eli.gift",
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
    if (!rule && (host.endsWith(".roblox.int.eli.gift") || host.endsWith(".roblox.in.net") || host.endsWith(".in.net"))) {
      const sub = host.endsWith(".roblox.int.eli.gift")
        ? host.slice(0, -20)
        : host.endsWith(".roblox.in.net")
          ? host.slice(0, -14)
          : host.slice(0, -7);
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
  const rawFetch = typeof self.fetch === "function" ? self.fetch.bind(self) : null;
  if (rawFetch) {
    self.fetch = (input, init) => {
      if (typeof input === "string") return rawFetch(rewriteUrl(input), init);
      if (input && typeof input.url === "string") {
        const next = rewriteUrl(input.url);
        if (next !== input.url) return rawFetch(new Request(next, input), init);
      }
      return rawFetch(input, init);
    };
  }
  if (typeof XMLHttpRequest !== "undefined" && XMLHttpRequest.prototype && XMLHttpRequest.prototype.open) {
    const origOpen = XMLHttpRequest.prototype.open;
    XMLHttpRequest.prototype.open = function patchedOpen(method, url, async = true, user, pass) {
      return origOpen.call(this, method, rewriteUrl(typeof url === "string" ? url : String(url)), async, user ?? null, pass ?? null);
    };
  }

  // Intercept same-origin /wt-relay WebSockets so server restarts and unexpected drops
  // can reconnect seamlessly within a 15s window without delivering EOF to WebClient.wasm.
  if (typeof self.WebSocket === "function") {
    const OrigWebSocket = self.WebSocket;
    const WS_CONNECTING = OrigWebSocket.CONNECTING ?? 0;
    const WS_OPEN = OrigWebSocket.OPEN ?? 1;
    const WS_CLOSING = OrigWebSocket.CLOSING ?? 2;
    const WS_CLOSED = OrigWebSocket.CLOSED ?? 3;
    const RECONNECT_WINDOW_MS = 15000;
    const RECONNECT_POLL_MS = 250;
    const KEEPALIVE_INTERVAL_MS = 12000;
    const RING_MAX_FRAMES = 512;
    const RING_MAX_BYTES = 2 * 1024 * 1024;

    const isWtRelayUrl = (raw) => {
      try {
        const u = new URL(String(raw), stubUrlStr);
        return (u.protocol === "wss:" || u.protocol === "ws:") && u.host === resolvedHost && u.pathname === "/wt-relay";
      } catch {
        return false;
      }
    };

    const cloneOutbound = (data) => {
      if (typeof data === "string") return { data, size: data.length };
      if (data instanceof ArrayBuffer) {
        const copy = data.slice(0);
        return { data: copy, size: copy.byteLength };
      }
      if (ArrayBuffer.isView(data)) {
        const copy = data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength);
        return { data: copy, size: copy.byteLength };
      }
      return { data, size: Number(data && (data.size || data.byteLength)) || 0 };
    };

    const makeEvent = (type, init) => {
      if (typeof Event === "function") {
        if (type === "message" && typeof MessageEvent === "function") {
          return new MessageEvent("message", { data: init.data });
        }
        if (type === "close" && typeof CloseEvent === "function") {
          return new CloseEvent("close", {
            code: init.code ?? 1000,
            reason: init.reason ?? "",
            wasClean: Boolean(init.wasClean),
          });
        }
        const ev = new Event(type);
        if (init) Object.assign(ev, init);
        return ev;
      }
      return Object.assign({ type }, init || {});
    };

    const PatchedWebSocket = function PatchedWebSocket(url, protocols) {
      if (!isWtRelayUrl(url)) {
        return protocols !== undefined ? new OrigWebSocket(url, protocols) : new OrigWebSocket(url);
      }

      const baseUrl = new URL(String(url), stubUrlStr).href;
      let restartRoom = new URL(baseUrl).searchParams.get("room") || "";
      let restartResume = "";
      let realWs = null;
      let userClosed = false;
      let serverClosed = false;
      let initialOpened = false;
      let reconnecting = false;
      let keepaliveTimer = null;
      let handshakeFrame = null;
      let binaryTypeVal = "arraybuffer";
      let readyStateVal = WS_CONNECTING;
      let ringBytes = 0;
      const ringBuf = [];
      const listeners = new Map();

      let cmdChan = null;
      const cleanupCmdChan = () => {
        if (!cmdChan) return;
        try {
          cmdChan.close();
        } catch {
          // ignore
        }
        cmdChan = null;
      };

      const stopKeepalive = () => {
        if (keepaliveTimer !== null) {
          clearInterval(keepaliveTimer);
          keepaliveTimer = null;
        }
      };
      const startKeepalive = () => {
        stopKeepalive();
        keepaliveTimer = setInterval(() => {
          if (userClosed || serverClosed || reconnecting) return;
          if (realWs && realWs.readyState === WS_OPEN) {
            try {
              realWs.send(JSON.stringify({ t: "ping", ts: Date.now() }));
            } catch {
              // ignore transient send error
            }
          }
        }, KEEPALIVE_INTERVAL_MS);
      };

      const enqueueOutbound = (data) => {
        const entry = cloneOutbound(data);
        while (ringBuf.length >= RING_MAX_FRAMES || (ringBytes + entry.size > RING_MAX_BYTES && ringBuf.length > 0)) {
          const dropped = ringBuf.shift();
          if (dropped) ringBytes -= dropped.size;
        }
        if (entry.size <= RING_MAX_BYTES) {
          ringBuf.push(entry);
          ringBytes += entry.size;
        }
      };

      const flushOutbound = (ws) => {
        while (ringBuf.length > 0 && ws.readyState === WS_OPEN) {
          const entry = ringBuf.shift();
          ringBytes -= entry.size;
          ws.send(entry.data);
        }
      };

      const emit = (type, ev) => {
        const propHandler = proxy["on" + type];
        if (typeof propHandler === "function") {
          try {
            propHandler.call(proxy, ev);
          } catch {
            // ignore handler error
          }
        }
        const set = listeners.get(type);
        if (!set) return;
        for (const fn of Array.from(set)) {
          try {
            if (typeof fn === "function") fn.call(proxy, ev);
            else if (fn && typeof fn.handleEvent === "function") fn.handleEvent(ev);
          } catch {
            // ignore listener error
          }
        }
      };

      const proxy = {
        CONNECTING: WS_CONNECTING,
        OPEN: WS_OPEN,
        CLOSING: WS_CLOSING,
        CLOSED: WS_CLOSED,
        url: baseUrl,
        onopen: null,
        onmessage: null,
        onclose: null,
        onerror: null,
        get readyState() {
          return readyStateVal;
        },
        get binaryType() {
          return binaryTypeVal;
        },
        set binaryType(v) {
          binaryTypeVal = v;
          if (realWs) {
            try {
              realWs.binaryType = v;
            } catch {
              // ignore
            }
          }
        },
        get bufferedAmount() {
          return (realWs ? realWs.bufferedAmount : 0) + ringBytes;
        },
        get extensions() {
          return realWs ? realWs.extensions : "";
        },
        get protocol() {
          return realWs ? realWs.protocol : "";
        },
        addEventListener(type, fn) {
          if (!fn) return;
          let set = listeners.get(type);
          if (!set) {
            set = new Set();
            listeners.set(type, set);
          }
          set.add(fn);
        },
        removeEventListener(type, fn) {
          const set = listeners.get(type);
          if (set) set.delete(fn);
        },
        dispatchEvent(ev) {
          if (ev && ev.type) emit(ev.type, ev);
          return true;
        },
        send(data) {
          if (userClosed || readyStateVal === WS_CLOSED || readyStateVal === WS_CLOSING) {
            throw new Error("InvalidStateError: WebSocket is not open");
          }
          if (typeof data === "string") {
            try {
              const parsed = JSON.parse(data);
              if (parsed && parsed.t === "close") {
                userClosed = true;
                stopKeepalive();
              } else if (handshakeFrame === null && parsed && typeof parsed.url === "string") {
                handshakeFrame = data;
              }
            } catch {
              // non-JSON text frame
            }
          }
          if (reconnecting) {
            enqueueOutbound(data);
            return;
          }
          if (realWs && realWs.readyState === WS_OPEN) {
            realWs.send(data);
            return;
          }
          enqueueOutbound(data);
        },
        close(code, reason) {
          if (userClosed) return;
          userClosed = true;
          reconnecting = false;
          stopKeepalive();
          cleanupCmdChan();
          readyStateVal = WS_CLOSING;
          const old = realWs;
          realWs = null;
          if (old && (old.readyState === WS_CONNECTING || old.readyState === WS_OPEN)) {
            try {
              old.close(code, reason);
            } catch {
              readyStateVal = WS_CLOSED;
              emit("close", makeEvent("close", { code: code ?? 1000, reason: reason ?? "", wasClean: true }));
            }
          } else {
            readyStateVal = WS_CLOSED;
            emit("close", makeEvent("close", { code: code ?? 1000, reason: reason ?? "", wasClean: true }));
          }
        },
      };

      if (typeof BroadcastChannel !== "undefined") {
        try {
          cmdChan = new BroadcastChannel("rbx-wt-cmd");
          cmdChan.onmessage = (ev) => {
            const msg = ev && ev.data;
            if (!msg || (msg.type !== "tool_equip" && msg.type !== "tool_activate")) return;
            if (userClosed || serverClosed || reconnecting) return;
            try {
              const cfg = globalThis.robloxWasmHostConfig || {};
              if (msg.roomId && cfg.roomId && String(msg.roomId) !== String(cfg.roomId)) return;
              if (msg.ticket && cfg.ticket && String(msg.ticket) !== String(cfg.ticket)) return;
            } catch {
              // ignore
            }
            if (realWs && realWs.readyState === WS_OPEN) {
              try {
                if (msg.type === "tool_equip") {
                  realWs.send(JSON.stringify({ t: "tool_equip", slot: Number(msg.slot) || 0 }));
                } else {
                  realWs.send(
                    JSON.stringify({
                      t: "tool_activate",
                      slot: Number(msg.slot) || 0,
                      aimX: Number(msg.aimX) || 0,
                      aimY: Number(msg.aimY) || 0,
                    })
                  );
                }
              } catch {
                // ignore
              }
            }
          };
        } catch {
          cmdChan = null;
        }
      }

      const waitForHealth = async (deadline) => {
        while (!userClosed && !serverClosed && Date.now() < deadline) {
          try {
            if (rawFetch) {
              const r = await rawFetch(resolvedOrigin + "/health", { cache: "no-store" });
              if (r && r.status === 200) return true;
            } else {
              return true;
            }
          } catch {
            // retry until deadline
          }
          await new Promise((res) => setTimeout(res, RECONNECT_POLL_MS));
        }
        return false;
      };

      const buildResumeUrl = () => {
        const nextUrl = new URL(baseUrl);
        if (restartRoom) nextUrl.searchParams.set("room", restartRoom);
        if (restartResume) {
          nextUrl.searchParams.set("resume", restartResume);
          nextUrl.searchParams.delete("ticket");
        } else {
          nextUrl.searchParams.set("resume", "1");
        }
        return nextUrl.href;
      };

      const attachHandlers = (ws) => {
        ws.binaryType = binaryTypeVal;
        ws.onopen = () => {
          if (ws !== realWs) return;
          readyStateVal = WS_OPEN;
          if (!initialOpened) {
            initialOpened = true;
            emit("open", makeEvent("open"));
          }
          startKeepalive();
        };
        ws.onmessage = (ev) => {
          if (ws !== realWs) return;
          if (typeof ev.data === "string") {
            let parsed = null;
            try {
              parsed = JSON.parse(ev.data);
            } catch {
              parsed = null;
            }
            if (parsed && parsed.t === "server_restart") {
              if (typeof parsed.room === "string" && parsed.room) restartRoom = parsed.room;
              if (typeof parsed.resume === "string" && parsed.resume) restartResume = parsed.resume;
              void beginReconnect("server_restart");
              return;
            }
            if (parsed && parsed.t === "ping") {
              if (realWs && realWs.readyState === WS_OPEN) {
                try {
                  realWs.send(JSON.stringify({ t: "pong", ts: Date.now() }));
                } catch {
                  // ignore transient send error
                }
              }
              return;
            }
            if (parsed && parsed.t === "pong") {
              return;
            }
            if (parsed && parsed.t === "closed") {
              serverClosed = true;
              stopKeepalive();
            }
          }
          emit("message", makeEvent("message", { data: ev.data }));
        };
        ws.onerror = () => {
          if (ws !== realWs || reconnecting || userClosed || serverClosed) return;
          if (!initialOpened) {
            emit("error", makeEvent("error"));
          }
        };
        ws.onclose = (ev) => {
          if (ws !== realWs) return;
          stopKeepalive();
          if (reconnecting) return;
          if (
            !userClosed &&
            !serverClosed &&
            initialOpened &&
            (ev.code === 1006 || ev.code === 1001 || ev.code === 4008)
          ) {
            void beginReconnect("close_" + ev.code);
            return;
          }
          readyStateVal = WS_CLOSED;
          cleanupCmdChan();
          emit("close", makeEvent("close", { code: ev.code, reason: ev.reason, wasClean: ev.wasClean }));
        };
      };

      const openResumeSocket = (resumeUrl, deadline) =>
        new Promise((resolve) => {
          let settled = false;
          const finish = (ws) => {
            if (settled) return;
            settled = true;
            clearTimeout(timeoutId);
            resolve(ws);
          };
          const remaining = Math.max(500, deadline - Date.now());
          let candidate;
          try {
            candidate = protocols !== undefined ? new OrigWebSocket(resumeUrl, protocols) : new OrigWebSocket(resumeUrl);
            candidate.binaryType = binaryTypeVal;
          } catch {
            resolve(null);
            return;
          }
          const timeoutId = setTimeout(() => {
            try {
              candidate.close();
            } catch {
              // ignore
            }
            finish(null);
          }, remaining);
          candidate.onopen = () => finish(candidate);
          candidate.onerror = () => {
            try {
              candidate.close();
            } catch {
              // ignore
            }
            finish(null);
          };
          candidate.onclose = () => finish(null);
        });

      const beginReconnect = async (reason) => {
        if (reconnecting || userClosed || serverClosed) return;
        reconnecting = true;
        stopKeepalive();
        const old = realWs;
        realWs = null;
        if (old) {
          try {
            old.onopen = null;
            old.onmessage = null;
            old.onerror = null;
            old.onclose = null;
            old.close();
          } catch {
            // ignore
          }
        }
        readyStateVal = WS_OPEN;

        const deadline = Date.now() + RECONNECT_WINDOW_MS;
        while (!userClosed && !serverClosed && Date.now() < deadline) {
          const healthy = await waitForHealth(deadline);
          if (!healthy || userClosed || serverClosed) break;
          const nextWs = await openResumeSocket(buildResumeUrl(), deadline);
          if (userClosed || serverClosed) {
            if (nextWs) {
              try {
                nextWs.close();
              } catch {
                // ignore
              }
            }
            return;
          }
          if (nextWs && nextWs.readyState === WS_OPEN) {
            realWs = nextWs;
            attachHandlers(nextWs);
            reconnecting = false;
            readyStateVal = WS_OPEN;
            if (handshakeFrame !== null) {
              try {
                nextWs.send(handshakeFrame);
              } catch {
                // ignore
              }
            }
            try {
              flushOutbound(nextWs);
            } catch {
              // ignore
            }
            startKeepalive();
            return;
          }
          await new Promise((res) => setTimeout(res, RECONNECT_POLL_MS));
        }

        reconnecting = false;
        if (userClosed || serverClosed) return;
        readyStateVal = WS_CLOSED;
        cleanupCmdChan();
        emit("close", makeEvent("close", { code: 1006, reason: "reconnect_timeout", wasClean: false }));
      };

      const initialWs = protocols !== undefined ? new OrigWebSocket(baseUrl, protocols) : new OrigWebSocket(baseUrl);
      realWs = initialWs;
      attachHandlers(initialWs);
      return proxy;
    };

    PatchedWebSocket.CONNECTING = WS_CONNECTING;
    PatchedWebSocket.OPEN = WS_OPEN;
    PatchedWebSocket.CLOSING = WS_CLOSING;
    PatchedWebSocket.CLOSED = WS_CLOSED;
    PatchedWebSocket.prototype = OrigWebSocket.prototype;
    self.WebSocket = PatchedWebSocket;
  }

  importScripts(engineScriptUrl.href);
})();
