(function (g) {
  "use strict";

  var cfg = g.__hw_ext_init_config || {};
  try { delete g.__hw_ext_init_config; } catch (_) {}

  var EXT_ID = typeof cfg.id === "string" ? cfg.id : "";
  var MANIFEST = cfg.manifest && typeof cfg.manifest === "object"
    ? cfg.manifest
    : { manifest_version: 3, name: "", version: "0.0.0" };
  var BG_PATH = typeof cfg.backgroundPath === "string" && cfg.backgroundPath
    ? cfg.backgroundPath
    : "background.js";
  var EXT_ORIGIN = "chrome-extension://" + EXT_ID;
  var EXT_PREFIX = EXT_ORIGIN + "/";
  var VIRTUAL_NOW_MS = typeof cfg.nowMs === "number" ? cfg.nowMs : 0;

  var STORAGE_AREA_LOCAL = 0;
  var STORAGE_AREA_SYNC = 1;
  var STORAGE_AREA_SESSION = 2;
  var STORAGE_AREA_MANAGED = 3;

  var vendorConsole = {
    log: function () { if (g.console && g.console.log) g.console.log.apply(g.console, arguments); },
    info: function () { if (g.console && g.console.info) g.console.info.apply(g.console, arguments); },
    debug: function () { if (g.console && g.console.debug) g.console.debug.apply(g.console, arguments); },
    warn: function () { if (g.console && g.console.warn) g.console.warn.apply(g.console, arguments); },
    error: function () { if (g.console && g.console.error) g.console.error.apply(g.console, arguments); },
  };

  // ---- Base web globals missing from bare V8 / shims.js -------------------
  if (typeof g.queueMicrotask !== "function") {
    g.queueMicrotask = function queueMicrotask(fn) {
      Promise.resolve().then(function () {
        try {
          fn();
        } catch (err) {
          vendorConsole.error(err);
        }
      });
    };
  }

  // Tracked non-blocking timers: a deterministic extension host must not sleep
  // or spin on vendor startup polling intervals.
  var nextTimerId = 1;
  var activeTimers = new Set();
  if (typeof g.setTimeout !== "function") {
    g.setTimeout = function setTimeout() {
      var id = nextTimerId++;
      activeTimers.add(id);
      return id;
    };
    g.clearTimeout = function clearTimeout(id) {
      activeTimers.delete(id);
    };
  }
  if (typeof g.setInterval !== "function") {
    g.setInterval = function setInterval() {
      var id = nextTimerId++;
      activeTimers.add(id);
      return id;
    };
    g.clearInterval = function clearInterval(id) {
      activeTimers.delete(id);
    };
  }

  if (typeof g.Event !== "function") {
    class Event {
      constructor(type, init) {
        init = init || {};
        this.type = String(type);
        this.bubbles = Boolean(init.bubbles);
        this.cancelable = Boolean(init.cancelable);
        this.defaultPrevented = false;
        this.target = null;
        this.currentTarget = null;
        this.timeStamp = Date.now();
        this._stopped = false;
      }
      preventDefault() {
        if (this.cancelable) this.defaultPrevented = true;
      }
      stopPropagation() { this._stopped = true; }
      stopImmediatePropagation() { this._stopped = true; }
    }
    g.Event = Event;
  }

  if (typeof g.CustomEvent !== "function") {
    class CustomEvent extends g.Event {
      constructor(type, init) {
        super(type, init);
        this.detail = init && "detail" in init ? init.detail : null;
      }
    }
    g.CustomEvent = CustomEvent;
  }

  if (typeof g.EventTarget !== "function") {
    class EventTarget {
      constructor() {
        this._etListeners = Object.create(null);
      }
      addEventListener(type, listener, options) {
        if (!listener) return;
        var key = String(type);
        if (!this._etListeners[key]) this._etListeners[key] = [];
        var list = this._etListeners[key];
        for (var i = 0; i < list.length; i++) {
          if (list[i].listener === listener) return;
        }
        list.push({
          listener: listener,
          once: Boolean(options && typeof options === "object" && options.once),
        });
      }
      removeEventListener(type, listener) {
        var list = this._etListeners[String(type)];
        if (!list) return;
        for (var i = 0; i < list.length; i++) {
          if (list[i].listener === listener) {
            list.splice(i, 1);
            return;
          }
        }
      }
      dispatchEvent(event) {
        var list = this._etListeners[String(event.type)];
        if (!list || list.length === 0) return !event.defaultPrevented;
        event.target = this;
        event.currentTarget = this;
        var copy = list.slice();
        for (var i = 0; i < copy.length; i++) {
          var entry = copy[i];
          if (entry.once) this.removeEventListener(event.type, entry.listener);
          if (typeof entry.listener === "function") {
            entry.listener.call(this, event);
          } else if (entry.listener && typeof entry.listener.handleEvent === "function") {
            entry.listener.handleEvent(event);
          }
          if (event._stopped) break;
        }
        return !event.defaultPrevented;
      }
    }
    g.EventTarget = EventTarget;
  }

  if (typeof g.AbortSignal !== "function") {
    class AbortSignal extends g.EventTarget {
      constructor() {
        super();
        this.aborted = false;
        this.reason = undefined;
        this.onabort = null;
      }
      throwIfAborted() {
        if (this.aborted) {
          throw this.reason !== undefined ? this.reason : new Error("AbortError");
        }
      }
      _abort(reason) {
        if (this.aborted) return;
        this.aborted = true;
        this.reason = reason !== undefined ? reason : new Error("AbortError");
        var ev = new g.Event("abort");
        if (typeof this.onabort === "function") {
          try { this.onabort(ev); } catch (err) { vendorConsole.error(err); }
        }
        this.dispatchEvent(ev);
      }
      static abort(reason) {
        var sig = new AbortSignal();
        sig._abort(reason);
        return sig;
      }
      static timeout() {
        return new AbortSignal();
      }
      static any(signals) {
        var out = new AbortSignal();
        if (signals && typeof signals[Symbol.iterator] === "function") {
          for (var sig of signals) {
            if (sig && sig.aborted) {
              out._abort(sig.reason);
              break;
            }
          }
        }
        return out;
      }
    }
    g.AbortSignal = AbortSignal;
  }

  if (typeof g.AbortController !== "function") {
    class AbortController {
      constructor() {
        this.signal = new g.AbortSignal();
      }
      abort(reason) {
        this.signal._abort(reason);
      }
    }
    g.AbortController = AbortController;
  }

  if (typeof g.performance !== "object" || g.performance === null) {
    var perfStart = Date.now();
    g.performance = {
      timeOrigin: perfStart,
      now: function () { return Date.now() - perfStart; },
    };
  }

  if (typeof g.crypto !== "object" || g.crypto === null) {
    g.crypto = {};
  }
  if (typeof g.crypto.getRandomValues !== "function") {
    g.crypto.getRandomValues = function getRandomValues(typedArray) {
      if (
        !ArrayBuffer.isView(typedArray) ||
        typedArray instanceof DataView ||
        typedArray instanceof Float32Array ||
        typedArray instanceof Float64Array
      ) {
        throw new TypeError(
          "Failed to execute 'getRandomValues' on 'Crypto': parameter 1 is not an integer TypedArray."
        );
      }
      return g.__hw_ext_get_random_values(typedArray);
    };
  }
  if (typeof g.crypto.randomUUID !== "function") {
    g.crypto.randomUUID = function randomUUID() {
      var b = new Uint8Array(16);
      g.crypto.getRandomValues(b);
      b[6] = (b[6] & 0x0f) | 0x40;
      b[8] = (b[8] & 0x3f) | 0x80;
      var hex = [];
      for (var i = 0; i < 16; i++) {
        hex.push((b[i] + 0x100).toString(16).slice(1));
      }
      return (
        hex[0] + hex[1] + hex[2] + hex[3] + "-" +
        hex[4] + hex[5] + "-" +
        hex[6] + hex[7] + "-" +
        hex[8] + hex[9] + "-" +
        hex[10] + hex[11] + hex[12] + hex[13] + hex[14] + hex[15]
      );
    };
  }

  if (typeof g.URLPattern !== "function") {
    var escapeRegExp = function (s) {
      return s.replace(/[.+^${}()|[\]\\]/g, "\\$&");
    };
    var patternToRegExp = function (pat, isPath) {
      if (pat === undefined || pat === null || pat === "*") return /^[\s\S]*$/;
      var s = String(pat);
      var out = "^";
      for (var i = 0; i < s.length; i++) {
        var ch = s.charAt(i);
        if (ch === "*") {
          out += ".*";
        } else if (ch === ":" && i + 1 < s.length && /[A-Za-z0-9_$]/.test(s.charAt(i + 1))) {
          var j = i + 1;
          while (j < s.length && /[A-Za-z0-9_$]/.test(s.charAt(j))) j++;
          out += isPath ? "([^/]+)" : "([^.]+)";
          i = j - 1;
        } else {
          out += escapeRegExp(ch);
        }
      }
      out += "$";
      try {
        return new RegExp(out);
      } catch (_) {
        return new RegExp("^" + escapeRegExp(s).replace(/\\\*/g, ".*") + "$");
      }
    };
    var parseUrlPatternString = function (raw, baseURL) {
      var s = String(raw);
      var base = null;
      if (baseURL !== undefined && baseURL !== null) {
        try { base = new g.URL(String(baseURL)); } catch (_) {}
      }
      var res = {
        protocol: "*",
        username: "*",
        password: "*",
        hostname: "*",
        port: "*",
        pathname: "*",
        search: "*",
        hash: "*",
      };
      var hashIdx = s.indexOf("#");
      if (hashIdx >= 0) {
        res.hash = s.slice(hashIdx + 1);
        s = s.slice(0, hashIdx);
      }
      var searchIdx = s.indexOf("?");
      if (searchIdx >= 0) {
        res.search = s.slice(searchIdx + 1);
        s = s.slice(0, searchIdx);
      }
      var schemeMatch = /^([a-zA-Z*][a-zA-Z0-9+.*-]*):\/\//.exec(s);
      if (schemeMatch) {
        res.protocol = schemeMatch[1];
        s = s.slice(schemeMatch[0].length);
        var slashIdx = s.indexOf("/");
        var authority = slashIdx >= 0 ? s.slice(0, slashIdx) : s;
        res.pathname = slashIdx >= 0 ? s.slice(slashIdx) : "*";
        var atIdx = authority.lastIndexOf("@");
        var hostPort = authority;
        if (atIdx >= 0) {
          var userInfo = authority.slice(0, atIdx);
          hostPort = authority.slice(atIdx + 1);
          var colonUser = userInfo.indexOf(":");
          if (colonUser >= 0) {
            res.username = userInfo.slice(0, colonUser);
            res.password = userInfo.slice(colonUser + 1);
          } else {
            res.username = userInfo;
          }
        }
        var colonPort = hostPort.lastIndexOf(":");
        if (colonPort >= 0 && hostPort.indexOf("]") < colonPort) {
          res.hostname = hostPort.slice(0, colonPort);
          res.port = hostPort.slice(colonPort + 1);
        } else {
          res.hostname = hostPort || "*";
        }
      } else if (base) {
        res.protocol = base.protocol.replace(/:$/, "");
        res.hostname = base.hostname;
        res.port = base.port || "*";
        res.pathname = s || base.pathname;
      } else {
        res.pathname = s || "*";
      }
      return res;
    };
    class URLPattern {
      constructor(input, baseURL) {
        var init;
        if (typeof input === "string") {
          init = parseUrlPatternString(input, baseURL);
        } else if (input && typeof input === "object") {
          init = {
            protocol: input.protocol !== undefined ? String(input.protocol).replace(/:$/, "") : "*",
            username: input.username !== undefined ? String(input.username) : "*",
            password: input.password !== undefined ? String(input.password) : "*",
            hostname: input.hostname !== undefined ? String(input.hostname) : "*",
            port: input.port !== undefined ? String(input.port) : "*",
            pathname: input.pathname !== undefined ? String(input.pathname) : "*",
            search: input.search !== undefined ? String(input.search).replace(/^\?/, "") : "*",
            hash: input.hash !== undefined ? String(input.hash).replace(/^#/, "") : "*",
          };
          if (input.baseURL || baseURL) {
            try {
              var b = new g.URL(String(input.baseURL || baseURL));
              if (input.protocol === undefined) init.protocol = b.protocol.replace(/:$/, "");
              if (input.hostname === undefined) init.hostname = b.hostname;
              if (input.port === undefined) init.port = b.port || "*";
            } catch (_) {}
          }
        } else {
          init = {
            protocol: "*",
            username: "*",
            password: "*",
            hostname: "*",
            port: "*",
            pathname: "*",
            search: "*",
            hash: "*",
          };
        }
        this.protocol = init.protocol;
        this.username = init.username;
        this.password = init.password;
        this.hostname = init.hostname;
        this.port = init.port;
        this.pathname = init.pathname;
        this.search = init.search;
        this.hash = init.hash;
        this.hasRegExpGroups = false;
        this._re = {
          protocol: patternToRegExp(this.protocol, false),
          username: patternToRegExp(this.username, false),
          password: patternToRegExp(this.password, false),
          hostname: patternToRegExp(this.hostname, false),
          port: patternToRegExp(this.port, false),
          pathname: patternToRegExp(this.pathname, true),
          search: patternToRegExp(this.search, false),
          hash: patternToRegExp(this.hash, false),
        };
      }
      _parseCandidate(input, baseURL) {
        if (typeof input === "string") {
          try {
            var u = baseURL !== undefined ? new g.URL(input, String(baseURL)) : new g.URL(input);
            return {
              protocol: u.protocol.replace(/:$/, ""),
              username: u.username || "",
              password: u.password || "",
              hostname: u.hostname || "",
              port: u.port || "",
              pathname: u.pathname || "/",
              search: (u.search || "").replace(/^\?/, ""),
              hash: (u.hash || "").replace(/^#/, ""),
              input: u.href,
            };
          } catch (_) {
            return null;
          }
        }
        if (input && typeof input === "object") {
          return {
            protocol: input.protocol !== undefined ? String(input.protocol).replace(/:$/, "") : "",
            username: input.username !== undefined ? String(input.username) : "",
            password: input.password !== undefined ? String(input.password) : "",
            hostname: input.hostname !== undefined ? String(input.hostname) : "",
            port: input.port !== undefined ? String(input.port) : "",
            pathname: input.pathname !== undefined ? String(input.pathname) : "",
            search: input.search !== undefined ? String(input.search).replace(/^\?/, "") : "",
            hash: input.hash !== undefined ? String(input.hash).replace(/^#/, "") : "",
            input: input,
          };
        }
        return null;
      }
      exec(input, baseURL) {
        var c = this._parseCandidate(input, baseURL);
        if (!c) return null;
        var fields = ["protocol", "username", "password", "hostname", "port", "pathname", "search", "hash"];
        var out = { inputs: baseURL !== undefined ? [input, baseURL] : [input] };
        for (var i = 0; i < fields.length; i++) {
          var f = fields[i];
          if (!this._re[f].test(c[f])) return null;
          out[f] = { input: c[f], groups: {} };
        }
        return out;
      }
      test(input, baseURL) {
        return this.exec(input, baseURL) !== null;
      }
    }
    g.URLPattern = URLPattern;
  }

  if (typeof g.alert !== "function") g.alert = function () {};
  if (typeof g.confirm !== "function") g.confirm = function () { return false; };
  if (typeof g.prompt !== "function") g.prompt = function () { return null; };

  function cloneValue(value) {
    if (value === null || typeof value !== "object") return value;
    if (value instanceof Date) return new Date(value.getTime());
    if (value instanceof RegExp) return new RegExp(value.source, value.flags);
    if (value instanceof Uint8Array) return new Uint8Array(value);
    if (Array.isArray(value)) return value.map(cloneValue);
    try {
      return JSON.parse(JSON.stringify(value));
    } catch (_) {
      var out = {};
      var keys = Object.keys(value);
      for (var i = 0; i < keys.length; i++) {
        out[keys[i]] = cloneValue(value[keys[i]]);
      }
      return out;
    }
  }

  if (typeof g.structuredClone !== "function") {
    g.structuredClone = cloneValue;
  }

  if (g.Response && g.Response.prototype && typeof g.Response.prototype.clone !== "function") {
    g.Response.prototype.clone = function () {
      var copy = new Uint8Array(this._bytes || 0);
      return new g.Response(copy, {
        status: this.status,
        statusText: this.statusText,
        headers: this.headers,
      });
    };
  }

  if (typeof g.Request !== "function") {
    class Request {
      constructor(input, init) {
        init = init || {};
        if (input instanceof Request) {
          this.url = input.url;
          this.method = init.method ? String(init.method).toUpperCase() : input.method;
          this.headers = init.headers || input.headers;
          this.body = init.body !== undefined ? init.body : input.body;
        } else {
          this.url = typeof input === "string" ? input : (input && input.href ? String(input.href) : String(input));
          this.method = init.method ? String(init.method).toUpperCase() : "GET";
          this.headers = typeof g.Headers === "function" ? new g.Headers(init.headers || {}) : (init.headers || {});
          this.body = init.body !== undefined ? init.body : null;
        }
        this.mode = init.mode || "cors";
        this.credentials = init.credentials || "same-origin";
        this.cache = init.cache || "default";
        this.redirect = init.redirect || "follow";
        this.signal = init.signal || (typeof g.AbortSignal === "function" ? new g.AbortSignal() : null);
      }
      clone() {
        return new Request(this);
      }
      async text() {
        return this.body == null ? "" : String(this.body);
      }
      async json() {
        return JSON.parse(await this.text());
      }
    }
    g.Request = Request;
  }

  // ---- Chrome URL / match pattern helpers ---------------------------------
  function extensionUrl(path) {
    var rel = String(path == null ? "" : path).replace(/^\/+/, "");
    return EXT_PREFIX + rel;
  }

  function decodeRelPath(raw) {
    var stripped = String(raw || "").split(/[?#]/)[0] || "";
    try { stripped = decodeURIComponent(stripped); } catch (_) {}
    stripped = stripped.replace(/^\/+/, "");
    return stripped;
  }

  function hasTraversal(rel) {
    if (!rel || rel.charAt(0) === "/" || rel.indexOf("\\") >= 0) return true;
    var parts = rel.split("/");
    for (var i = 0; i < parts.length; i++) {
      if (parts[i] === "..") return true;
    }
    return false;
  }

  function matchesPattern(pattern, u) {
    if (pattern === "<all_urls>") return true;
    var m = /^(\*|https?|ftp|file):\/\/(\*|[^/]*)(\/.*)?$/.exec(pattern);
    if (!m) return false;
    var scheme = m[1];
    var host = m[2];
    var path = m[3] || "/*";
    if (scheme !== "*" && scheme !== u.protocol.slice(0, -1)) return false;
    if (host !== "*") {
      if (host.indexOf("*.") === 0) {
        var base = host.slice(2);
        if (u.hostname !== base && !u.hostname.endsWith("." + base)) return false;
      } else if (u.hostname !== host) {
        return false;
      }
    }
    var reSrc = "^" + path.replace(/[.+^${}()|[\]\\]/g, "\\$&").replace(/\*/g, ".*") + "$";
    return new RegExp(reSrc).test(u.pathname + (u.search || ""));
  }

  function matchesAnyPattern(patterns, url) {
    if (!Array.isArray(patterns) || patterns.length === 0) return false;
    var parsed;
    try {
      parsed = new g.URL(url);
    } catch (_) {
      return false;
    }
    for (var i = 0; i < patterns.length; i++) {
      if (matchesPattern(patterns[i], parsed)) return true;
    }
    return false;
  }

  // ---- Offline packaged-file fetch, XHR, WebSocket, importScripts ---------
  var CONTENT_TYPES = {
    ".css": "text/css",
    ".html": "text/html",
    ".js": "text/javascript",
    ".json": "application/json",
    ".png": "image/png",
    ".svg": "image/svg+xml",
    ".txt": "text/plain",
    ".wasm": "application/wasm",
  };

  function contentTypeFor(rel) {
    var dot = rel.lastIndexOf(".");
    if (dot < 0) return "application/octet-stream";
    return CONTENT_TYPES[rel.slice(dot).toLowerCase()] || "application/octet-stream";
  }

  function offlineResponse() {
    return new g.Response("{}", {
      status: 503,
      statusText: "Service Unavailable (extension host is offline)",
      headers: { "content-type": "application/json" },
    });
  }

  function readPackagedBytes(urlOrRel) {
    if (typeof g.__hw_ext_read_resource !== "function") return null;
    var rel;
    if (urlOrRel.indexOf(EXT_PREFIX) === 0) {
      rel = decodeRelPath(urlOrRel.slice(EXT_PREFIX.length));
    } else if (/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(urlOrRel)) {
      return null;
    } else {
      rel = decodeRelPath(urlOrRel);
    }
    if (hasTraversal(rel)) return null;
    var bytes = g.__hw_ext_read_resource(rel);
    if (!bytes) return null;
    return { bytes: bytes, rel: rel };
  }

  // Override shims.js fetch so extensions read packaged files offline and
  // receive a 503 JSON response instead of reaching external hosts.
  g.fetch = function fetch(input) {
    var url = typeof input === "string"
      ? input
      : (input && input.href ? String(input.href) : (input && input.url ? String(input.url) : String(input)));
    if (url.indexOf(EXT_PREFIX) !== 0) {
      return Promise.resolve(offlineResponse());
    }
    var rel = decodeRelPath(url.slice(EXT_PREFIX.length));
    if (hasTraversal(rel)) {
      return Promise.resolve(offlineResponse());
    }
    var found = readPackagedBytes(url);
    if (!found) {
      return Promise.resolve(new g.Response("", { status: 404, statusText: "Not Found" }));
    }
    return Promise.resolve(new g.Response(found.bytes, {
      status: 200,
      statusText: "OK",
      headers: { "content-type": contentTypeFor(found.rel) },
    }));
  };

  class OfflineXMLHttpRequest extends g.EventTarget {
    constructor() {
      super();
      this.readyState = 0;
      this.status = 0;
      this.statusText = "";
      this.responseText = "";
      this.response = "";
      this.responseType = "";
      this.responseURL = "";
      this.timeout = 0;
      this.withCredentials = false;
      this.onreadystatechange = null;
      this.onload = null;
      this.onerror = null;
      this.onloadend = null;
      this._async = true;
    }
    open(_method, url, isAsync) {
      this.responseURL = String(url);
      this._async = isAsync === undefined ? true : Boolean(isAsync);
      this.readyState = 1;
    }
    setRequestHeader() {}
    getAllResponseHeaders() { return ""; }
    getResponseHeader() { return null; }
    overrideMimeType() {}
    abort() {}
    _settle() {
      var found = this.responseURL.indexOf(EXT_PREFIX) === 0
        ? readPackagedBytes(this.responseURL)
        : null;
      this.readyState = 4;
      if (!found) {
        this.status = 503;
        this.statusText = "Service Unavailable";
        this.responseText = "";
        this.response = this.responseType === "json" ? null : "";
        if (typeof this.onreadystatechange === "function") this.onreadystatechange();
        if (typeof this.onerror === "function") this.onerror();
        this.dispatchEvent(new g.Event("error"));
      } else {
        var text = new g.TextDecoder().decode(found.bytes);
        this.status = 200;
        this.statusText = "OK";
        this.responseText = text;
        if (this.responseType === "json") {
          this.response = JSON.parse(text);
        } else if (this.responseType === "arraybuffer") {
          var copy = new Uint8Array(found.bytes.length);
          copy.set(found.bytes);
          this.response = copy.buffer;
        } else {
          this.response = text;
        }
        if (typeof this.onreadystatechange === "function") this.onreadystatechange();
        if (typeof this.onload === "function") this.onload();
        this.dispatchEvent(new g.Event("load"));
      }
      if (typeof this.onloadend === "function") this.onloadend();
      this.dispatchEvent(new g.Event("loadend"));
    }
    send() {
      var selfXhr = this;
      if (this._async) {
        g.queueMicrotask(function () { selfXhr._settle(); });
      } else {
        this._settle();
      }
    }
  }
  OfflineXMLHttpRequest.UNSENT = 0;
  OfflineXMLHttpRequest.OPENED = 1;
  OfflineXMLHttpRequest.HEADERS_RECEIVED = 2;
  OfflineXMLHttpRequest.LOADING = 3;
  OfflineXMLHttpRequest.DONE = 4;
  g.XMLHttpRequest = OfflineXMLHttpRequest;

  class OfflineWebSocket extends g.EventTarget {
    constructor(url) {
      super();
      this.url = String(url);
      this.protocol = "";
      this.binaryType = "blob";
      this.readyState = 0;
      this.onopen = null;
      this.onmessage = null;
      this.onerror = null;
      this.onclose = null;
      var ws = this;
      g.queueMicrotask(function () {
        ws.readyState = 3;
        var errEv = new g.Event("error");
        if (typeof ws.onerror === "function") ws.onerror(errEv);
        ws.dispatchEvent(errEv);
        var closeEv = Object.assign(new g.Event("close"), {
          code: 1006,
          reason: "",
          wasClean: false,
        });
        if (typeof ws.onclose === "function") ws.onclose(closeEv);
        ws.dispatchEvent(closeEv);
      });
    }
    send() {}
    close() { this.readyState = 3; }
  }
  OfflineWebSocket.CONNECTING = 0;
  OfflineWebSocket.OPEN = 1;
  OfflineWebSocket.CLOSING = 2;
  OfflineWebSocket.CLOSED = 3;
  g.WebSocket = OfflineWebSocket;

  if (typeof g.WebAssembly === "object" && g.WebAssembly !== null) {
    var origWasm = g.WebAssembly;
    if (typeof origWasm.compileStreaming !== "function") {
      origWasm.compileStreaming = async function (source) {
        var resp = await source;
        return origWasm.compile(await resp.arrayBuffer());
      };
    }
    if (typeof origWasm.instantiateStreaming !== "function") {
      origWasm.instantiateStreaming = async function (source, imports) {
        var resp = await source;
        return origWasm.instantiate(await resp.arrayBuffer(), imports);
      };
    }
  }

  g.importScripts = function importScripts() {
    for (var i = 0; i < arguments.length; i++) {
      var rawUrl = String(arguments[i]);
      var resolvedUrl = rawUrl;
      if (g.location && g.location.href && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(rawUrl)) {
        try { resolvedUrl = new g.URL(rawUrl, g.location.href).href; } catch (_) {}
      }
      var found = readPackagedBytes(resolvedUrl) || readPackagedBytes(rawUrl);
      if (!found) {
        throw new Error("importScripts failed to load: " + rawUrl);
      }
      var code = new g.TextDecoder().decode(found.bytes);
      if (typeof g.__hw_ext_eval_script === "function") {
        // Compile and run as a top-level script so class/let/const bindings
        // enter the global lexical environment per Worker importScripts spec.
        g.__hw_ext_eval_script(code, EXT_PREFIX + found.rel);
      } else {
        (0, eval)(code);
      }
    }
  };

  // ---- ServiceWorkerGlobalScope & Chromebook-shaped navigator -------------
  function buildLocation(extId, path) {
    var origin = "chrome-extension://" + extId;
    var rel = String(path || "background.js").replace(/^\/+/, "");
    var u = new g.URL(rel, origin + "/");
    return {
      href: u.href,
      origin: origin,
      protocol: "chrome-extension:",
      host: extId,
      hostname: extId,
      port: "",
      pathname: u.pathname,
      search: "",
      hash: "",
      assign: function () {},
      replace: function () {},
      reload: function () {},
      toString: function () { return u.href; },
    };
  }

  function buildNavigator() {
    var chromeFull = "136.0.7103.149";
    var chromeMajor = "136";
    var crosVersion = "16238.51.0";
    var userAgent =
      "Mozilla/5.0 (X11; CrOS x86_64 " + crosVersion + ") AppleWebKit/537.36 " +
      "(KHTML, like Gecko) Chrome/" + chromeFull + " Safari/537.36";

    var lowEntropy = {
      platform: "Chrome OS",
      mobile: false,
      brands: [{ brand: "Chromium", version: chromeMajor }],
    };

    var connection = Object.assign(new g.EventTarget(), {
      effectiveType: "4g",
      type: "wifi",
      rtt: 50,
      downlink: 10,
      saveData: false,
      onchange: null,
    });

    var battery = Object.assign(new g.EventTarget(), {
      charging: true,
      chargingTime: 0,
      dischargingTime: Infinity,
      level: 1,
      onchargingchange: null,
      onchargingtimechange: null,
      ondischargingtimechange: null,
      onlevelchange: null,
    });

    return {
      userAgent: userAgent,
      appVersion: userAgent.replace(/^Mozilla\//, ""),
      appName: "Netscape",
      appCodeName: "Mozilla",
      product: "Gecko",
      vendor: "Google Inc.",
      platform: "Linux x86_64",
      language: "en-US",
      languages: ["en-US", "en"],
      onLine: true,
      cookieEnabled: true,
      doNotTrack: null,
      hardwareConcurrency: 4,
      deviceMemory: 4,
      maxTouchPoints: 0,
      connection: connection,
      userAgentData: {
        platform: lowEntropy.platform,
        mobile: lowEntropy.mobile,
        brands: lowEntropy.brands,
        getHighEntropyValues: async function () {
          return {
            platform: lowEntropy.platform,
            mobile: lowEntropy.mobile,
            brands: lowEntropy.brands,
            architecture: "x86",
            bitness: "64",
            model: "",
            uaFullVersion: chromeFull,
            fullVersionList: lowEntropy.brands.map(function (b) {
              return { brand: b.brand, version: chromeFull };
            }),
            platformVersion: crosVersion,
            wow64: false,
          };
        },
      },
      storage: {
        estimate: async function () { return { quota: 2147483648, usage: 0 }; },
        persisted: async function () { return false; },
        persist: async function () { return false; },
      },
      permissions: {
        query: async function () { return { state: "granted", onchange: null }; },
      },
      sendBeacon: function () { return false; },
      clipboard: {
        readText: async function () { return ""; },
        writeText: async function () {},
      },
      getBattery: async function () { return battery; },
    };
  }

  if (typeof g.screen !== "object" || g.screen === null) {
    g.screen = {
      width: 1366,
      height: 768,
      availWidth: 1366,
      availHeight: 720,
      availLeft: 0,
      availTop: 0,
      colorDepth: 24,
      pixelDepth: 24,
      orientation: { type: "landscape-primary", angle: 0 },
    };
  }

  if (typeof g.indexedDB !== "object" || g.indexedDB === null) {
    var idbDatabases = new Map();
    var makeDomStringList = function (arr) {
      var list = arr.slice();
      list.contains = function (name) { return list.indexOf(name) >= 0; };
      list.item = function (idx) { return idx >= 0 && idx < list.length ? list[idx] : null; };
      return list;
    };
    class IDBKeyRange {
      constructor(lower, upper, lowerOpen, upperOpen) {
        this.lower = lower;
        this.upper = upper;
        this.lowerOpen = Boolean(lowerOpen);
        this.upperOpen = Boolean(upperOpen);
      }
      includes(k) {
        if (this.lower !== undefined) {
          if (this.lowerOpen ? !(k > this.lower) : !(k >= this.lower)) return false;
        }
        if (this.upper !== undefined) {
          if (this.upperOpen ? !(k < this.upper) : !(k <= this.upper)) return false;
        }
        return true;
      }
      static only(v) { return new IDBKeyRange(v, v, false, false); }
      static lowerBound(v, open) { return new IDBKeyRange(v, undefined, Boolean(open), false); }
      static upperBound(v, open) { return new IDBKeyRange(undefined, v, false, Boolean(open)); }
      static bound(l, u, lo, uo) { return new IDBKeyRange(l, u, Boolean(lo), Boolean(uo)); }
    }
    class IDBRequest extends g.EventTarget {
      constructor() {
        super();
        this.result = undefined;
        this.error = null;
        this.readyState = "pending";
        this.source = null;
        this.transaction = null;
        this.onsuccess = null;
        this.onerror = null;
      }
      _succeed(val) {
        this.result = val;
        this.readyState = "done";
        var ev = new g.Event("success");
        ev.target = this;
        ev.currentTarget = this;
        if (typeof this.onsuccess === "function") {
          try { this.onsuccess(ev); } catch (err) { vendorConsole.error(err); }
        }
        this.dispatchEvent(ev);
      }
      _fail(err) {
        this.error = err;
        this.readyState = "done";
        var ev = new g.Event("error");
        ev.target = this;
        ev.currentTarget = this;
        if (typeof this.onerror === "function") {
          try { this.onerror(ev); } catch (e) { vendorConsole.error(e); }
        }
        this.dispatchEvent(ev);
      }
    }
    class IDBOpenDBRequest extends IDBRequest {
      constructor() {
        super();
        this.onupgradeneeded = null;
        this.onblocked = null;
      }
    }
    class IDBObjectStore {
      constructor(name, options, tx) {
        this.name = name;
        this.keyPath = options && options.keyPath !== undefined ? options.keyPath : null;
        this.autoIncrement = Boolean(options && options.autoIncrement);
        this.transaction = tx || null;
        this._data = new Map();
        this._indexes = new Map();
        this._nextAutoKey = 1;
      }
      get indexNames() {
        return makeDomStringList(Array.from(this._indexes.keys()));
      }
      _extractKey(value, explicitKey) {
        if (explicitKey !== undefined) return explicitKey;
        if (typeof this.keyPath === "string" && value && typeof value === "object" && this.keyPath in value) {
          return value[this.keyPath];
        }
        var k = this._nextAutoKey++;
        if (typeof this.keyPath === "string" && value && typeof value === "object") {
          value[this.keyPath] = k;
        }
        return k;
      }
      _schedule(fn) {
        var req = new IDBRequest();
        req.source = this;
        req.transaction = this.transaction;
        g.queueMicrotask(function () {
          try { req._succeed(fn()); } catch (err) { req._fail(err); }
        });
        return req;
      }
      put(value, key) {
        var selfStore = this;
        return this._schedule(function () {
          var k = selfStore._extractKey(value, key);
          selfStore._data.set(k, cloneValue(value));
          return k;
        });
      }
      add(value, key) { return this.put(value, key); }
      get(key) {
        var selfStore = this;
        return this._schedule(function () {
          return selfStore._data.has(key) ? cloneValue(selfStore._data.get(key)) : undefined;
        });
      }
      getAll() {
        var selfStore = this;
        return this._schedule(function () {
          var out = [];
          selfStore._data.forEach(function (v) { out.push(cloneValue(v)); });
          return out;
        });
      }
      getAllKeys() {
        var selfStore = this;
        return this._schedule(function () { return Array.from(selfStore._data.keys()); });
      }
      delete(key) {
        var selfStore = this;
        return this._schedule(function () {
          selfStore._data.delete(key);
          return undefined;
        });
      }
      clear() {
        var selfStore = this;
        return this._schedule(function () {
          selfStore._data.clear();
          return undefined;
        });
      }
      count() {
        var selfStore = this;
        return this._schedule(function () { return selfStore._data.size; });
      }
      createIndex(name, keyPath, options) {
        var idx = {
          name: String(name),
          keyPath: keyPath,
          unique: Boolean(options && options.unique),
          multiEntry: Boolean(options && options.multiEntry),
          objectStore: this,
          get: function () { return this.objectStore._schedule(function () { return undefined; }); },
          getAll: function () { return this.objectStore.getAll(); },
          count: function () { return this.objectStore.count(); },
          openCursor: function () { return this.objectStore.openCursor(); },
        };
        this._indexes.set(idx.name, idx);
        return idx;
      }
      index(name) {
        return this._indexes.get(String(name)) || this.createIndex(name, name);
      }
      deleteIndex(name) { this._indexes.delete(String(name)); }
      openCursor() {
        return this._schedule(function () { return null; });
      }
      openKeyCursor() {
        return this._schedule(function () { return null; });
      }
    }
    class IDBTransaction extends g.EventTarget {
      constructor(db, storeNames, mode) {
        super();
        this.db = db;
        this.mode = mode || "readonly";
        this.objectStoreNames = makeDomStringList(
          Array.isArray(storeNames) ? storeNames : [String(storeNames)]
        );
        this.error = null;
        this.oncomplete = null;
        this.onabort = null;
        this.onerror = null;
        var tx = this;
        g.queueMicrotask(function () {
          g.queueMicrotask(function () {
            var ev = new g.Event("complete");
            ev.target = tx;
            ev.currentTarget = tx;
            if (typeof tx.oncomplete === "function") {
              try { tx.oncomplete(ev); } catch (err) { vendorConsole.error(err); }
            }
            tx.dispatchEvent(ev);
          });
        });
      }
      objectStore(name) {
        var s = this.db._stores.get(String(name));
        if (!s) {
          s = new IDBObjectStore(String(name), {}, this);
          this.db._stores.set(String(name), s);
        }
        s.transaction = this;
        return s;
      }
      abort() {
        var ev = new g.Event("abort");
        ev.target = this;
        if (typeof this.onabort === "function") {
          try { this.onabort(ev); } catch (err) { vendorConsole.error(err); }
        }
        this.dispatchEvent(ev);
      }
      commit() {}
    }
    class IDBDatabase extends g.EventTarget {
      constructor(name, version) {
        super();
        this.name = String(name);
        this.version = version || 1;
        this._stores = new Map();
        this.onabort = null;
        this.onclose = null;
        this.onerror = null;
        this.onversionchange = null;
      }
      get objectStoreNames() {
        return makeDomStringList(Array.from(this._stores.keys()));
      }
      createObjectStore(name, options) {
        var s = new IDBObjectStore(String(name), options || {}, null);
        this._stores.set(s.name, s);
        return s;
      }
      deleteObjectStore(name) {
        this._stores.delete(String(name));
      }
      transaction(storeNames, mode) {
        return new IDBTransaction(this, storeNames, mode);
      }
      close() {}
    }
    class IDBIndex {}
    class IDBCursor {}
    class IDBCursorWithValue extends IDBCursor {}
    g.IDBKeyRange = IDBKeyRange;
    g.IDBRequest = IDBRequest;
    g.IDBOpenDBRequest = IDBOpenDBRequest;
    g.IDBObjectStore = IDBObjectStore;
    g.IDBIndex = IDBIndex;
    g.IDBCursor = IDBCursor;
    g.IDBCursorWithValue = IDBCursorWithValue;
    g.IDBTransaction = IDBTransaction;
    g.IDBDatabase = IDBDatabase;
    g.indexedDB = {
      open: function (name, version) {
        var key = String(name);
        var req = new IDBOpenDBRequest();
        var existing = idbDatabases.get(key);
        var targetVersion = version !== undefined ? Number(version) : (existing ? existing.version : 1);
        g.queueMicrotask(function () {
          var needsUpgrade = !existing || targetVersion > existing.version;
          var oldVersion = existing ? existing.version : 0;
          var db = existing || new IDBDatabase(key, targetVersion);
          db.version = targetVersion;
          idbDatabases.set(key, db);
          req.result = db;
          if (needsUpgrade) {
            var upgTx = new IDBTransaction(db, [], "versionchange");
            req.transaction = upgTx;
            var ev = new g.Event("upgradeneeded");
            ev.target = req;
            ev.currentTarget = req;
            ev.oldVersion = oldVersion;
            ev.newVersion = targetVersion;
            if (typeof req.onupgradeneeded === "function") {
              try { req.onupgradeneeded(ev); } catch (err) { vendorConsole.error(err); }
            }
            req.dispatchEvent(ev);
          }
          req._succeed(db);
        });
        return req;
      },
      deleteDatabase: function (name) {
        var key = String(name);
        var req = new IDBOpenDBRequest();
        g.queueMicrotask(function () {
          idbDatabases.delete(key);
          req._succeed(undefined);
        });
        return req;
      },
      databases: async function () {
        var out = [];
        idbDatabases.forEach(function (db) { out.push({ name: db.name, version: db.version }); });
        return out;
      },
    };
  }

  g.self = g;
  g.global = g;
  g.location = buildLocation(EXT_ID, BG_PATH);
  g.origin = EXT_ORIGIN;
  g.isSecureContext = true;
  g.navigator = buildNavigator();

  var workerTarget = new g.EventTarget();
  var workerWrapped = new WeakMap();
  g.addEventListener = function addEventListener(type, listener, options) {
    if (!listener) return;
    var wrapped = workerWrapped.get(listener);
    if (!wrapped) {
      wrapped = function (event) {
        try {
          var res = typeof listener === "function"
            ? listener.call(workerTarget, event)
            : listener.handleEvent(event);
          Promise.resolve(res).catch(function (err) { vendorConsole.error(err); });
        } catch (err) {
          vendorConsole.error(err);
        }
      };
      workerWrapped.set(listener, wrapped);
    }
    workerTarget.addEventListener(type, wrapped, options);
  };
  g.removeEventListener = function removeEventListener(type, listener, options) {
    if (!listener) return;
    workerTarget.removeEventListener(type, workerWrapped.get(listener) || listener, options);
  };
  g.dispatchEvent = workerTarget.dispatchEvent.bind(workerTarget);

  class WorkerGlobalScope {
    static [Symbol.hasInstance]() { return true; }
  }
  class ServiceWorkerGlobalScope extends WorkerGlobalScope {}
  g.WorkerGlobalScope = WorkerGlobalScope;
  g.ServiceWorkerGlobalScope = ServiceWorkerGlobalScope;

  g.clients = {
    claim: async function () {},
    get: async function () { return undefined; },
    matchAll: async function () { return []; },
    openWindow: async function () { return null; },
  };
  g.registration = {
    scope: "/",
    active: null,
    installing: null,
    waiting: null,
    update: async function () {},
    unregister: async function () { return false; },
    showNotification: async function () {},
    getNotifications: async function () { return []; },
  };
  g.skipWaiting = async function () {};
  g.caches = {
    open: async function () {
      return {
        match: async function () { return undefined; },
        matchAll: async function () { return []; },
        add: async function () {},
        addAll: async function () {},
        put: async function () {},
        delete: async function () { return false; },
        keys: async function () { return []; },
      };
    },
    match: async function () { return undefined; },
    has: async function () { return false; },
    delete: async function () { return false; },
    keys: async function () { return []; },
  };

  // ---- universalStub / withFallback / shouldLeaveMissing ------------------
  var LISTENER_METHODS = new Set([
    "addListener",
    "removeListener",
    "hasListener",
    "addEventListener",
    "removeEventListener",
    "addRules",
    "removeRules",
  ]);

  function shouldLeaveMissing(prop) {
    if (typeof prop !== "string") return false;
    return prop.indexOf("__") === 0 || prop === "default" || prop === "talon";
  }

  function universalStub(member) {
    var name = member || "";
    var fn = function () { return Promise.resolve(undefined); };
    return new Proxy(fn, {
      get: function (_target, prop) {
        if (prop === "then") return undefined;
        if (shouldLeaveMissing(prop)) return undefined;
        return universalStub(typeof prop === "string" ? prop : "");
      },
      apply: function (_target, _thisArg, args) {
        var last = args[args.length - 1];
        if (typeof last === "function" && !LISTENER_METHODS.has(name)) {
          g.queueMicrotask(function () {
            try {
              last();
            } catch (err) {
              vendorConsole.error(err);
            }
          });
        }
        return Promise.resolve(undefined);
      },
    });
  }

  function withFallback(implemented) {
    return new Proxy(implemented, {
      get: function (target, prop, receiver) {
        if (Reflect.has(target, prop)) return Reflect.get(target, prop, receiver);
        if (shouldLeaveMissing(prop)) return undefined;
        return universalStub(typeof prop === "string" ? prop : "");
      },
    });
  }

  // ---- withCallbacks (dual MV3 Promise + MV2 trailing callback) -----------
  var runtimeState = { lastError: undefined };

  function isEventRegistry(value) {
    return typeof value.addListener === "function";
  }

  function invokeCallback(cb, value) {
    try {
      cb(value);
    } catch (err) {
      vendorConsole.error(err);
    }
  }

  function wrapMethod(method) {
    var wrapped = function () {
      var len = arguments.length;
      var last = len > 0 ? arguments[len - 1] : undefined;
      if (typeof last !== "function") {
        return method.apply(this, arguments);
      }
      var args = [];
      for (var i = 0; i < len - 1; i++) args.push(arguments[i]);
      var result;
      try {
        result = method.apply(this, args);
      } catch (syncErr) {
        result = Promise.reject(syncErr);
      }
      var settled = Promise.resolve(result);
      settled.then(
        function (value) {
          runtimeState.lastError = undefined;
          invokeCallback(last, value);
        },
        function (err) {
          runtimeState.lastError = {
            message: err && err.message ? String(err.message) : String(err),
          };
          invokeCallback(last, undefined);
          runtimeState.lastError = undefined;
        }
      );
      return settled;
    };
    Object.defineProperty(wrapped, "name", { value: method.name, configurable: true });
    Object.defineProperty(wrapped, "length", { value: method.length, configurable: true });
    return wrapped;
  }

  function withCallbacks(api) {
    var out = {};
    var keys = Object.keys(api);
    for (var i = 0; i < keys.length; i++) {
      var key = keys[i];
      var value = api[key];
      if (typeof value === "function") {
        out[key] = wrapMethod(value);
      } else if (value !== null && typeof value === "object" && !Array.isArray(value) && !isEventRegistry(value)) {
        out[key] = withCallbacks(value);
      } else {
        out[key] = value;
      }
    }
    return out;
  }

  function makeEventSet(set) {
    return {
      addListener: function (cb) { if (typeof cb === "function") set.add(cb); },
      removeListener: function (cb) { set.delete(cb); },
      hasListener: function (cb) { return set.has(cb); },
    };
  }

  function silentEvent() {
    return {
      addListener: function () {},
      removeListener: function () {},
      hasListener: function () { return false; },
    };
  }

  // ---- chrome.storage -----------------------------------------------------
  function parseStorageJson(raw) {
    if (raw === undefined || raw === null) return undefined;
    try { return JSON.parse(raw); } catch (_) { return raw; }
  }

  function readStorageAll(areaId) {
    var raw = g.__hw_ext_storage_get(areaId, null);
    if (raw === undefined || raw === null) return {};
    var parsed = parseStorageJson(raw);
    if (!parsed || typeof parsed !== "object") return {};
    var out = {};
    var keys = Object.keys(parsed);
    for (var i = 0; i < keys.length; i++) {
      out[keys[i]] = parseStorageJson(parsed[keys[i]]);
    }
    return out;
  }

  function readStorageKey(areaId, key) {
    var raw = g.__hw_ext_storage_get(areaId, key);
    if (raw === undefined || raw === null) return { found: false, value: undefined };
    return { found: true, value: parseStorageJson(raw) };
  }

  function buildStorageArea(areaId, readOnly) {
    var area = {
      get: async function (keys) {
        if (keys === null || keys === undefined) {
          return readStorageAll(areaId);
        }
        if (typeof keys === "string") {
          var single = readStorageKey(areaId, keys);
          var singleOut = {};
          if (single.found) singleOut[keys] = single.value;
          return singleOut;
        }
        if (Array.isArray(keys)) {
          var arrOut = {};
          for (var i = 0; i < keys.length; i++) {
            var k = String(keys[i]);
            var r = readStorageKey(areaId, k);
            if (r.found) arrOut[k] = r.value;
          }
          return arrOut;
        }
        if (typeof keys === "object") {
          var defOut = {};
          var defKeys = Object.keys(keys);
          for (var j = 0; j < defKeys.length; j++) {
            var dk = defKeys[j];
            var dr = readStorageKey(areaId, dk);
            defOut[dk] = dr.found ? dr.value : keys[dk];
          }
          return defOut;
        }
        return {};
      },
      getBytesInUse: async function () {
        return JSON.stringify(readStorageAll(areaId)).length;
      },
      set: async function (items) {
        if (readOnly) throw new Error("storage.managed is read-only");
        if (!items || typeof items !== "object") return;
        var keys = Object.keys(items);
        for (var i = 0; i < keys.length; i++) {
          var k = keys[i];
          var valJson = JSON.stringify(cloneValue(items[k]));
          if (valJson === undefined) valJson = "null";
          var rc = g.__hw_ext_storage_set(areaId, k, valJson);
          if (rc < 0) throw new Error("storage.set failed for key: " + k);
        }
      },
      remove: async function (keys) {
        if (readOnly) throw new Error("storage.managed is read-only");
        var list = Array.isArray(keys) ? keys : [keys];
        for (var i = 0; i < list.length; i++) {
          var rc = g.__hw_ext_storage_remove(areaId, String(list[i]));
          if (rc < 0) throw new Error("storage.remove failed for key: " + list[i]);
        }
      },
      clear: async function () {
        if (readOnly) throw new Error("storage.managed is read-only");
        var rc = g.__hw_ext_storage_clear(areaId);
        if (rc < 0) throw new Error("storage.clear failed");
      },
    };
    if (readOnly) {
      area.onChanged = silentEvent();
    }
    return area;
  }

  var storageApi = {
    local: buildStorageArea(STORAGE_AREA_LOCAL, false),
    sync: buildStorageArea(STORAGE_AREA_SYNC, false),
    session: buildStorageArea(STORAGE_AREA_SESSION, false),
    managed: buildStorageArea(STORAGE_AREA_MANAGED, true),
    onChanged: silentEvent(),
  };

  // ---- chrome.alarms ------------------------------------------------------
  var alarmListeners = new Set();
  var alarmCache = new Map();

  function describeAlarm(a) {
    var out = { name: a.name, scheduledTime: a.scheduledTime };
    if (a.periodInMinutes !== undefined && a.periodInMinutes > 0) {
      out.periodInMinutes = a.periodInMinutes;
    }
    return out;
  }

  var alarmsApi = {
    create: async function () {
      var name, info;
      if (typeof arguments[0] === "string") {
        name = arguments[0];
        info = arguments[1] || {};
      } else {
        name = "";
        info = arguments[0] || {};
      }
      var period = typeof info.periodInMinutes === "number" && info.periodInMinutes > 0
        ? info.periodInMinutes
        : 0;
      var delay;
      if (typeof info.delayInMinutes === "number") {
        delay = info.delayInMinutes;
      } else if (typeof info.when === "number") {
        delay = Math.max(0, (info.when - Date.now()) / 60000);
      } else {
        delay = period;
      }
      if (delay < 0) delay = 0;
      var rc = g.__hw_ext_alarms_create(name, delay, period);
      if (rc < 0) throw new Error("alarms.create failed for alarm: " + name);
      var scheduledTime = typeof info.when === "number"
        ? info.when
        : VIRTUAL_NOW_MS + Math.floor(delay * 60000);
      alarmCache.set(name, {
        name: name,
        scheduledTime: scheduledTime,
        periodInMinutes: period > 0 ? period : undefined,
      });
    },
    get: async function (name) {
      var key = name === undefined ? "" : String(name);
      var entry = alarmCache.get(key);
      return entry ? describeAlarm(entry) : undefined;
    },
    getAll: async function () {
      var out = [];
      alarmCache.forEach(function (entry) { out.push(describeAlarm(entry)); });
      return out;
    },
    clear: async function (name) {
      var key = name === undefined ? "" : String(name);
      var rc = g.__hw_ext_alarms_clear(key);
      var existed = alarmCache.delete(key) || rc === 1;
      return existed;
    },
    clearAll: async function () {
      var existed = alarmCache.size > 0;
      alarmCache.forEach(function (_entry, key) {
        g.__hw_ext_alarms_clear(key);
      });
      alarmCache.clear();
      return existed;
    },
    onAlarm: makeEventSet(alarmListeners),
  };

  // ---- chrome.declarativeNetRequest ---------------------------------------
  var dynamicRules = new Map();
  var sessionRules = new Map();

  function applyRuleUpdate(target, options, syncHost) {
    options = options || {};
    var removeIds = Array.isArray(options.removeRuleIds) ? options.removeRuleIds : [];
    var addRules = Array.isArray(options.addRules) ? options.addRules : [];
    var removedSet = new Set(removeIds);
    var staged = new Map();

    // Validate all additions before mutating so duplicate IDs fail atomically.
    for (var i = 0; i < addRules.length; i++) {
      var rule = addRules[i];
      if (!rule || typeof rule.id !== "number") {
        throw new Error("Invalid declarativeNetRequest rule");
      }
      if (staged.has(rule.id) || (target.has(rule.id) && !removedSet.has(rule.id))) {
        throw new Error("Rule with id " + rule.id + " already exists");
      }
      staged.set(rule.id, cloneValue(rule));
    }

    if (syncHost) {
      for (var r = 0; r < removeIds.length; r++) {
        g.__hw_ext_dnr_remove_rule(removeIds[r]);
      }
      staged.forEach(function (ruleObj) {
        var rc = g.__hw_ext_dnr_add_rule(JSON.stringify(ruleObj));
        if (rc < 0) {
          throw new Error("Failed to add dynamic rule id " + ruleObj.id);
        }
      });
    }

    removedSet.forEach(function (id) { target.delete(id); });
    staged.forEach(function (ruleObj, id) { target.set(id, ruleObj); });
  }

  var dnrApi = {
    updateDynamicRules: async function (options) {
      applyRuleUpdate(dynamicRules, options, true);
    },
    updateSessionRules: async function (options) {
      applyRuleUpdate(sessionRules, options, false);
    },
    getDynamicRules: async function () {
      var out = [];
      dynamicRules.forEach(function (r) { out.push(cloneValue(r)); });
      return out;
    },
    getSessionRules: async function () {
      var out = [];
      sessionRules.forEach(function (r) { out.push(cloneValue(r)); });
      return out;
    },
    getEnabledRulesets: async function () {
      var list = [];
      if (MANIFEST.declarative_net_request && Array.isArray(MANIFEST.declarative_net_request.rule_resources)) {
        var resources = MANIFEST.declarative_net_request.rule_resources;
        for (var i = 0; i < resources.length; i++) {
          if (resources[i] && resources[i].enabled && typeof resources[i].id === "string") {
            list.push(resources[i].id);
          }
        }
      }
      return list;
    },
    updateEnabledRulesets: async function () {},
    MAX_NUMBER_OF_DYNAMIC_AND_SESSION_RULES: 30000,
  };

  // ---- chrome.webRequest --------------------------------------------------
  var webRequestListeners = new Map();
  var manifestPerms = Array.isArray(MANIFEST.permissions) ? MANIFEST.permissions : [];
  var manifestHosts = MANIFEST.manifest_version === 2
    ? manifestPerms
    : (Array.isArray(MANIFEST.host_permissions) ? MANIFEST.host_permissions : []);
  var canUseWebRequest = manifestPerms.indexOf("webRequest") >= 0;
  var canBlockWebRequest = manifestPerms.indexOf("webRequestBlocking") >= 0;
  var hostPatterns = manifestHosts
    .filter(function (p) { return typeof p === "string"; })
    .map(function (p) { return p.replace(/^([a-z*]+:\/\/[^/]*)(?:\/.*)?$/i, "$1/*"); });

  function notifyWebRequestCount() {
    if (typeof g.__hw_ext_webrequest_register !== "function") return;
    var blockingCount = 0;
    webRequestListeners.forEach(function (entry) {
      if (entry.blocking) blockingCount++;
    });
    g.__hw_ext_webrequest_register(blockingCount, webRequestListeners.size);
  }

  function matchesRequestFilter(filter, url, resourceType) {
    if (filter.types && filter.types.length > 0 && filter.types.indexOf(resourceType) < 0) {
      return false;
    }
    if (filter.urls.length > 0 && !matchesAnyPattern(filter.urls, url)) {
      return false;
    }
    return true;
  }

  var webRequestApi = {
    onBeforeRequest: {
      addListener: function (listener, filter, extraInfoSpec) {
        if (
          typeof listener !== "function" ||
          !filter || !Array.isArray(filter.urls) ||
          (filter.types !== undefined && !Array.isArray(filter.types)) ||
          webRequestListeners.has(listener)
        ) {
          return;
        }
        var blocking = Array.isArray(extraInfoSpec) && extraInfoSpec.indexOf("blocking") >= 0;
        webRequestListeners.set(listener, {
          filter: filter,
          blocking: blocking,
        });
        notifyWebRequestCount();
      },
      removeListener: function (listener) {
        if (webRequestListeners.delete(listener)) {
          notifyWebRequestCount();
        }
      },
      hasListener: function (listener) {
        return webRequestListeners.has(listener);
      },
      hasListeners: function () {
        return webRequestListeners.size > 0;
      },
    },
    onBeforeSendHeaders: silentEvent(),
    onSendHeaders: silentEvent(),
    onHeadersReceived: silentEvent(),
    onAuthRequired: silentEvent(),
    onBeforeRedirect: silentEvent(),
    onResponseStarted: silentEvent(),
    onCompleted: silentEvent(),
    onErrorOccurred: silentEvent(),
    handlerBehaviorChanged: async function () {},
  };

  // ---- chrome.runtime & chrome.extension ----------------------------------
  var messageListeners = new Set();
  var installedListeners = new Set();

  function buildPort(name) {
    return {
      name: name || "",
      sender: undefined,
      postMessage: function () {},
      disconnect: function () {},
      onMessage: silentEvent(),
      onDisconnect: silentEvent(),
    };
  }

  var runtimeApi = {
    id: EXT_ID,
    getManifest: function () { return cloneValue(MANIFEST); },
    getURL: extensionUrl,
    sendMessage: function () { return Promise.resolve(undefined); },
    connect: function () {
      var info = {};
      for (var i = 0; i < arguments.length; i++) {
        if (arguments[i] && typeof arguments[i] === "object") {
          info = arguments[i];
          break;
        }
      }
      return buildPort(info.name || "");
    },
    connectNative: function (application) { return buildPort(String(application || "")); },
    getPlatformInfo: async function () {
      return { os: "cros", arch: "x86-64", nacl_arch: "x86-64" };
    },
    getContexts: async function () { return []; },
    getBackgroundPage: async function () { return undefined; },
    openOptionsPage: async function () {},
    setUninstallURL: async function () {},
    reload: function () {},
    requestUpdateCheck: async function () { return { status: "no_update" }; },
    onConnect: silentEvent(),
    onConnectExternal: silentEvent(),
    onMessage: makeEventSet(messageListeners),
    onInstalled: makeEventSet(installedListeners),
    onStartup: silentEvent(),
    onSuspend: silentEvent(),
  };

  Object.defineProperty(runtimeApi, "lastError", {
    enumerable: true,
    configurable: true,
    get: function () { return runtimeState.lastError; },
    set: function (v) { runtimeState.lastError = v; },
  });

  // Build wrapped namespaces: callbacks first (Object.entries skips Proxy
  // traps), then withFallback on every namespace and on top-level chrome.
  var wrappedRuntime = withCallbacks(runtimeApi);
  Object.defineProperty(wrappedRuntime, "lastError", {
    enumerable: true,
    configurable: true,
    get: function () { return runtimeState.lastError; },
    set: function (v) { runtimeState.lastError = v; },
  });

  var wrappedStorage = withCallbacks(storageApi);
  wrappedStorage.local = withFallback(wrappedStorage.local);
  wrappedStorage.sync = withFallback(wrappedStorage.sync);
  wrappedStorage.session = withFallback(wrappedStorage.session);
  wrappedStorage.managed = withFallback(wrappedStorage.managed);

  // ---- Civil extensionHost parity APIs (enterprise, device, collections) ---
  var syntheticTab = {
    id: 1,
    index: 0,
    windowId: 1,
    highlighted: true,
    active: true,
    pinned: false,
    incognito: false,
    selected: true,
    discarded: false,
    autoDiscardable: true,
    groupId: -1,
    status: "complete",
    url: "about:blank",
    title: "",
    width: 1366,
    height: 768,
  };

  function makeWindowObj(populate) {
    var w = {
      id: syntheticTab.windowId,
      focused: true,
      alwaysOnTop: false,
      incognito: false,
      type: "normal",
      state: "normal",
      top: 0,
      left: 0,
      width: 1366,
      height: 768,
    };
    if (populate) w.tabs = [cloneValue(syntheticTab)];
    return w;
  }

  var windowsApi = {
    WINDOW_ID_NONE: -1,
    WINDOW_ID_CURRENT: -2,
    get: async function (_id, info) { return makeWindowObj(info && info.populate); },
    getCurrent: async function (info) { return makeWindowObj(info && info.populate); },
    getLastFocused: async function (info) { return makeWindowObj(info && info.populate); },
    getAll: async function (info) { return [makeWindowObj(info && info.populate)]; },
    create: async function () { return makeWindowObj(false); },
    update: async function () { return makeWindowObj(false); },
    remove: async function () {},
    onCreated: silentEvent(),
    onRemoved: silentEvent(),
    onFocusChanged: silentEvent(),
    onBoundsChanged: silentEvent(),
  };

  var tabsApi = {
    TAB_ID_NONE: -1,
    query: async function () { return [cloneValue(syntheticTab)]; },
    get: async function () { return cloneValue(syntheticTab); },
    getCurrent: async function () { return cloneValue(syntheticTab); },
    create: async function (props) {
      var t = cloneValue(syntheticTab);
      if (props && typeof props.url === "string") t.url = props.url;
      return t;
    },
    update: async function (_id, props) {
      var t = cloneValue(syntheticTab);
      if (props && typeof props.url === "string") t.url = props.url;
      return t;
    },
    remove: async function () {},
    reload: async function () {},
    sendMessage: async function () { return undefined; },
    executeScript: async function () { return []; },
    insertCSS: async function () {},
    captureVisibleTab: async function () { return ""; },
    onCreated: silentEvent(),
    onUpdated: silentEvent(),
    onRemoved: silentEvent(),
    onActivated: silentEvent(),
    onReplaced: silentEvent(),
    onHighlighted: silentEvent(),
    onDetached: silentEvent(),
    onAttached: silentEvent(),
  };

  var identityApi = {
    // Allow host callers to emulate a signed-in Chromebook user via managed storage
    // without fabricating an identity when none was seeded.
    getProfileUserInfo: async function () {
      var seeded = readStorageKey(STORAGE_AREA_MANAGED, "__hw_profile_email");
      if (seeded.found && typeof seeded.value === "string" && seeded.value.length > 0) {
        return { email: seeded.value, id: "hw-seeded-user" };
      }
      return { email: "", id: "" };
    },
    getAuthToken: async function () { return { token: "" }; },
    removeCachedAuthToken: async function () {},
    clearAllCachedAuthTokens: async function () {},
    getRedirectURL: function (path) {
      var rel = String(path == null ? "" : path).replace(/^\/+/, "");
      return "https://" + (EXT_ID || "extension-id") + ".chromiumapp.org/" + rel;
    },
    launchWebAuthFlow: async function () { return undefined; },
    onSignInChanged: silentEvent(),
  };

  var selfExtInfo = {
    id: EXT_ID,
    name: MANIFEST.name || "",
    shortName: MANIFEST.short_name || MANIFEST.name || "",
    description: MANIFEST.description || "",
    version: MANIFEST.version || "0.0.0",
    mayDisable: false,
    enabled: true,
    installType: "admin",
    type: "extension",
    permissions: Array.isArray(MANIFEST.permissions) ? MANIFEST.permissions.slice() : [],
    hostPermissions: Array.isArray(MANIFEST.host_permissions) ? MANIFEST.host_permissions.slice() : [],
    icons: [],
    offlineEnabled: false,
    optionsUrl: "",
  };

  var managementApi = {
    getSelf: async function () { return cloneValue(selfExtInfo); },
    get: async function () { return cloneValue(selfExtInfo); },
    getAll: async function () { return [cloneValue(selfExtInfo)]; },
    getPermissionWarningsById: async function () { return []; },
    getPermissionWarningsByManifest: async function () { return []; },
    setEnabled: async function () {},
    uninstallSelf: async function () {},
    onInstalled: silentEvent(),
    onUninstalled: silentEvent(),
    onEnabled: silentEvent(),
    onDisabled: silentEvent(),
  };

  var enterpriseApi = {
    deviceAttributes: withCallbacks({
      getDirectoryDeviceId: async function () { return "holywisp-cros-device"; },
      getDeviceSerialNumber: async function () { return "HWEXT0000001"; },
      getDeviceAssetId: async function () { return ""; },
      getDeviceAnnotatedLocation: async function () { return ""; },
      getDeviceHostname: async function () { return "holywisp-cros"; },
      getDeviceHardwarePlatformName: async function () { return "Chromebook"; },
    }),
    networkingAttributes: withCallbacks({
      getNetworkDetails: async function () {
        return { macAddress: "02:00:00:00:00:01", ipv4: "127.0.0.1" };
      },
    }),
  };

  var i18nApi = {
    getMessage: function () { return ""; },
    getUILanguage: function () { return "en-US"; },
    getAcceptLanguages: async function () { return ["en-US", "en"]; },
    detectLanguage: async function () {
      return { isReliable: false, languages: [{ language: "en", percentage: 100 }] };
    },
  };

  var systemApi = {
    cpu: withCallbacks({
      getInfo: async function () {
        return {
          numOfProcessors: 4,
          archName: "x86-64",
          modelName: "Intel(R) Celeron(R) N4020 CPU @ 1.10GHz",
          features: [],
          processors: [
            { usage: { kernel: 0, user: 0, idle: 100, total: 100 } },
            { usage: { kernel: 0, user: 0, idle: 100, total: 100 } },
            { usage: { kernel: 0, user: 0, idle: 100, total: 100 } },
            { usage: { kernel: 0, user: 0, idle: 100, total: 100 } },
          ],
          temperatures: [],
        };
      },
    }),
    memory: withCallbacks({
      getInfo: async function () {
        return { capacity: 4294967296, availableCapacity: 2147483648 };
      },
    }),
    storage: withCallbacks({
      getInfo: async function () {
        return [{ id: "storage:0", name: "Internal Storage", type: "fixed", capacity: 34359738368 }];
      },
      getAvailableCapacity: async function () {
        return { id: "storage:0", availableCapacity: 17179869184 };
      },
      ejectDevice: async function () { return "success"; },
      onAttached: silentEvent(),
      onDetached: silentEvent(),
    }),
    display: withCallbacks({
      getInfo: async function () {
        return [{
          id: "display:0",
          name: "Built-in display",
          isPrimary: true,
          isInternal: true,
          isEnabled: true,
          dpiX: 96,
          dpiY: 96,
          rotation: 0,
          bounds: { left: 0, top: 0, width: 1366, height: 768 },
          overscan: { left: 0, top: 0, right: 0, bottom: 0 },
          workArea: { left: 0, top: 0, width: 1366, height: 720 },
        }];
      },
      getDisplayLayout: async function () { return []; },
      setDisplayProperties: async function () {},
      onDisplayChanged: silentEvent(),
    }),
    network: withCallbacks({
      getNetworkInterfaces: async function () {
        return [{ name: "eth0", address: "127.0.0.1", prefixLength: 8 }];
      },
    }),
  };

  var emptyList = async function () { return []; };

  var extensionAlias = withCallbacks({
    getURL: extensionUrl,
    getBackgroundPage: function () { return undefined; },
    getViews: function () { return []; },
    isAllowedIncognitoAccess: async function () { return false; },
    isAllowedFileSchemeAccess: async function () { return false; },
    inIncognitoContext: false,
    onRequest: silentEvent(),
    onRequestExternal: silentEvent(),
  });
  Object.defineProperty(extensionAlias, "lastError", {
    enumerable: true,
    configurable: true,
    get: function () { return runtimeState.lastError; },
    set: function (v) { runtimeState.lastError = v; },
  });

  var chromeTree = {
    runtime: withFallback(wrappedRuntime),
    extension: withFallback(extensionAlias),
    storage: withFallback(wrappedStorage),
    alarms: withFallback(withCallbacks(alarmsApi)),
    declarativeNetRequest: withFallback(withCallbacks(dnrApi)),
    webRequest: withFallback(webRequestApi),
    windows: withFallback(withCallbacks(windowsApi)),
    tabs: withFallback(withCallbacks(tabsApi)),
    identity: withFallback(withCallbacks(identityApi)),
    management: withFallback(withCallbacks(managementApi)),
    enterprise: withFallback(enterpriseApi),
    i18n: withFallback(withCallbacks(i18nApi)),
    system: withFallback(systemApi),
    history: withFallback(withCallbacks({
      search: emptyList,
      getVisits: emptyList,
      addUrl: async function () {},
      deleteUrl: async function () {},
      deleteRange: async function () {},
      deleteAll: async function () {},
      onVisited: silentEvent(),
      onVisitRemoved: silentEvent(),
    })),
    downloads: withFallback(withCallbacks({
      search: emptyList,
      download: async function () { return 1; },
      cancel: async function () {},
      pause: async function () {},
      resume: async function () {},
      erase: emptyList,
      removeFile: async function () {},
      onCreated: silentEvent(),
      onChanged: silentEvent(),
      onDeterminingFilename: silentEvent(),
    })),
    cookies: withFallback(withCallbacks({
      getAll: emptyList,
      getAllCookieStores: emptyList,
      get: async function () { return null; },
      set: async function () { return null; },
      remove: async function () { return null; },
      onChanged: silentEvent(),
    })),
    sessions: withFallback(withCallbacks({
      getRecentlyClosed: emptyList,
      getDevices: emptyList,
      restore: async function () { return undefined; },
      onChanged: silentEvent(),
    })),
    bookmarks: withFallback(withCallbacks({
      getTree: emptyList,
      search: emptyList,
      getChildren: emptyList,
      onCreated: silentEvent(),
      onRemoved: silentEvent(),
      onChanged: silentEvent(),
    })),
    topSites: withFallback(withCallbacks({ get: emptyList })),
    tabGroups: withFallback(withCallbacks({
      query: emptyList,
      get: async function () { return undefined; },
      move: async function () { return undefined; },
      update: async function () { return undefined; },
      onCreated: silentEvent(),
      onRemoved: silentEvent(),
      onUpdated: silentEvent(),
    })),
    contextMenus: withFallback(withCallbacks({
      create: function () { return "1"; },
      update: async function () {},
      remove: async function () {},
      removeAll: async function () {},
      onClicked: silentEvent(),
    })),
    commands: withFallback(withCallbacks({
      getAll: emptyList,
      onCommand: silentEvent(),
    })),
    notifications: withFallback(withCallbacks({
      getAll: emptyList,
      create: async function (id) { return id || "1"; },
      update: async function () { return false; },
      clear: async function () { return false; },
      getPermissionLevel: async function () { return "granted"; },
      onClicked: silentEvent(),
      onClosed: silentEvent(),
      onButtonClicked: silentEvent(),
    })),
  };

  var chromeProxy = withFallback(chromeTree);
  g.chrome = chromeProxy;
  g.browser = chromeProxy;

  // ---- Native Rust -> JS synchronous dispatchers --------------------------
  g.__hw_ext_dispatch_installed = function () {
    installedListeners.forEach(function (listener) {
      try {
        listener({ reason: "install" });
      } catch (err) {
        vendorConsole.error(err);
      }
    });
  };

  g.__hw_ext_dispatch_alarm = function (name, scheduledTime, periodInMinutes) {
    var alarm = {
      name: String(name || ""),
      scheduledTime: typeof scheduledTime === "number" ? scheduledTime : VIRTUAL_NOW_MS,
    };
    if (typeof periodInMinutes === "number" && periodInMinutes > 0) {
      alarm.periodInMinutes = periodInMinutes;
    }
    VIRTUAL_NOW_MS = Math.max(VIRTUAL_NOW_MS, alarm.scheduledTime);
    if (alarm.periodInMinutes) {
      alarmCache.set(alarm.name, {
        name: alarm.name,
        scheduledTime: alarm.scheduledTime + Math.floor(alarm.periodInMinutes * 60000),
        periodInMinutes: alarm.periodInMinutes,
      });
    } else {
      alarmCache.delete(alarm.name);
    }
    alarmListeners.forEach(function (listener) {
      try {
        listener(alarm);
      } catch (err) {
        vendorConsole.error(err);
      }
    });
  };

  g.__hw_ext_dispatch_before_request = function (url, resourceType) {
    var rtype = typeof resourceType === "string" && resourceType ? resourceType : "main_frame";
    var out = { action: "none", redirectUrl: "" };
    if (!canUseWebRequest || !matchesAnyPattern(hostPatterns, url)) {
      return out;
    }
    var details = {
      requestId: "1",
      url: String(url),
      method: "GET",
      type: rtype,
      frameId: 0,
      parentFrameId: -1,
      tabId: 1,
      timeStamp: Date.now(),
    };
    var redirects = new Set();
    webRequestListeners.forEach(function (entry, listener) {
      if (!matchesRequestFilter(entry.filter, url, rtype)) return;
      if (entry.blocking && !canBlockWebRequest) return;
      try {
        var reply = listener(details);
        if (reply && typeof reply.then === "function") {
          Promise.resolve(reply).catch(function (err) { vendorConsole.error(err); });
          return;
        }
        if (!entry.blocking || !reply || typeof reply !== "object") return;
        if (reply.cancel === true) {
          out.action = "block";
        }
        if (typeof reply.redirectUrl === "string" && reply.redirectUrl) {
          var normalized = new g.URL(reply.redirectUrl).href;
          redirects.add(normalized);
          if (redirects.size === 1 && out.action !== "block") {
            out.action = "redirect";
            out.redirectUrl = normalized;
          } else if (redirects.size > 1 && out.action === "redirect") {
            out.action = "none";
            out.redirectUrl = "";
          }
        }
      } catch (err) {
        vendorConsole.error(err);
      }
    });
    return out;
  };
})(globalThis);
