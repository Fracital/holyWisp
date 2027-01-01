(function (g) {
  "use strict";

  g.global = g;
  g.self = g;
  if (!g.process) {
    g.process = { env: {}, cwd: function () { return "/"; } };
  }

  // ---- console ------------------------------------------------------------
  function fmtArg(a) {
    if (typeof a === "string") return a;
    if (a instanceof Error) return a.stack || (a.name + ": " + a.message);
    try { return JSON.stringify(a); } catch (_) { return String(a); }
  }
  function makeLog(level) {
    return function () {
      var parts = [];
      for (var i = 0; i < arguments.length; i++) parts.push(fmtArg(arguments[i]));
      if (typeof g.__hw_log === "function") {
        g.__hw_log(level, parts.join(" "));
      }
    };
  }
  g.console = {
    log: makeLog("info"),
    info: makeLog("info"),
    debug: makeLog("debug"),
    warn: makeLog("warn"),
    error: makeLog("error"),
  };

  // ---- Base64 (atob / btoa) -----------------------------------------------
  var B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  var B64_REV = new Int16Array(128);
  B64_REV.fill(-1);
  for (var i = 0; i < B64.length; i++) B64_REV[B64.charCodeAt(i)] = i;

  g.btoa = function btoa(str) {
    var s = String(str);
    var out = "";
    for (var i = 0; i < s.length; i += 3) {
      var a = s.charCodeAt(i);
      var b = i + 1 < s.length ? s.charCodeAt(i + 1) : 0;
      var c = i + 2 < s.length ? s.charCodeAt(i + 2) : 0;
      if (a > 255 || b > 255 || c > 255) {
        throw new Error("InvalidCharacterError: btoa input contains character > 255");
      }
      var n = (a << 16) | (b << 8) | c;
      out += B64[(n >> 18) & 63];
      out += B64[(n >> 12) & 63];
      out += i + 1 < s.length ? B64[(n >> 6) & 63] : "=";
      out += i + 2 < s.length ? B64[n & 63] : "=";
    }
    return out;
  };

  g.atob = function atob(str) {
    var s = String(str).replace(/[\t\n\f\r ]+/g, "");
    if (s.length % 4 === 1) throw new Error("InvalidCharacterError: invalid base64 length");
    while (s.length % 4 !== 0) s += "=";
    var out = "";
    for (var i = 0; i < s.length; i += 4) {
      var c0 = s.charCodeAt(i), c1 = s.charCodeAt(i + 1);
      var c2 = s.charCodeAt(i + 2), c3 = s.charCodeAt(i + 3);
      var v0 = c0 < 128 ? B64_REV[c0] : -1;
      var v1 = c1 < 128 ? B64_REV[c1] : -1;
      var v2 = c2 === 61 ? 0 : (c2 < 128 ? B64_REV[c2] : -1);
      var v3 = c3 === 61 ? 0 : (c3 < 128 ? B64_REV[c3] : -1);
      if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) {
        throw new Error("InvalidCharacterError: invalid base64 character");
      }
      var n = (v0 << 18) | (v1 << 12) | (v2 << 6) | v3;
      out += String.fromCharCode((n >> 16) & 255);
      if (c2 !== 61) out += String.fromCharCode((n >> 8) & 255);
      if (c3 !== 61) out += String.fromCharCode(n & 255);
    }
    return out;
  };

  // ---- TextEncoder / TextDecoder ------------------------------------------
  class TextEncoder {
    constructor() { this.encoding = "utf-8"; }
    encode(input) {
      var s = input === undefined ? "" : String(input);
      var out = [];
      for (var i = 0; i < s.length; i++) {
        var cp = s.charCodeAt(i);
        if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < s.length) {
          var lo = s.charCodeAt(i + 1);
          if (lo >= 0xdc00 && lo <= 0xdfff) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
            i++;
          }
        }
        if (cp < 0x80) {
          out.push(cp);
        } else if (cp < 0x800) {
          out.push(0xc0 | (cp >> 6), 0x80 | (cp & 0x3f));
        } else if (cp < 0x10000) {
          out.push(0xe0 | (cp >> 12), 0x80 | ((cp >> 6) & 0x3f), 0x80 | (cp & 0x3f));
        } else {
          out.push(
            0xf0 | (cp >> 18),
            0x80 | ((cp >> 12) & 0x3f),
            0x80 | ((cp >> 6) & 0x3f),
            0x80 | (cp & 0x3f)
          );
        }
      }
      return new Uint8Array(out);
    }
    encodeInto(src, dest) {
      var bytes = this.encode(src);
      var n = Math.min(bytes.length, dest.length);
      dest.set(bytes.subarray(0, n));
      return { read: src.length, written: n };
    }
  }

  class TextDecoder {
    constructor(label) {
      this.encoding = (label || "utf-8").toLowerCase();
    }
    decode(input) {
      if (!input) return "";
      var bytes = input instanceof Uint8Array
        ? input
        : ArrayBuffer.isView(input)
          ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength)
          : new Uint8Array(input);
      var out = "";
      var i = 0;
      while (i < bytes.length) {
        var b0 = bytes[i++];
        if (b0 < 0x80) {
          out += String.fromCharCode(b0);
        } else if ((b0 & 0xe0) === 0xc0 && i < bytes.length) {
          var b1 = bytes[i++];
          out += String.fromCharCode(((b0 & 0x1f) << 6) | (b1 & 0x3f));
        } else if ((b0 & 0xf0) === 0xe0 && i + 1 < bytes.length) {
          var b1 = bytes[i++], b2 = bytes[i++];
          out += String.fromCharCode(((b0 & 0x0f) << 12) | ((b1 & 0x3f) << 6) | (b2 & 0x3f));
        } else if ((b0 & 0xf8) === 0xf0 && i + 2 < bytes.length) {
          var b1 = bytes[i++], b2 = bytes[i++], b3 = bytes[i++];
          var cp = ((b0 & 0x07) << 18) | ((b1 & 0x3f) << 12) | ((b2 & 0x3f) << 6) | (b3 & 0x3f);
          cp -= 0x10000;
          out += String.fromCharCode(0xd800 + (cp >> 10), 0xdc00 + (cp & 0x3ff));
        } else {
          out += "\ufffd";
        }
      }
      return out;
    }
  }

  g.TextEncoder = TextEncoder;
  g.TextDecoder = TextDecoder;

  // ---- URLSearchParams / URL ----------------------------------------------
  function decodeForm(s) {
    try { return decodeURIComponent(s.replace(/\+/g, " ")); } catch (_) { return s; }
  }
  function encodeForm(s) {
    return encodeURIComponent(String(s)).replace(/%20/g, "+");
  }

  class URLSearchParams {
    constructor(init) {
      this._pairs = [];
      if (!init) return;
      if (typeof init === "string") {
        var q = init.charAt(0) === "?" ? init.slice(1) : init;
        if (q.length > 0) {
          var parts = q.split("&");
          for (var i = 0; i < parts.length; i++) {
            if (!parts[i]) continue;
            var eq = parts[i].indexOf("=");
            if (eq < 0) {
              this._pairs.push([decodeForm(parts[i]), ""]);
            } else {
              this._pairs.push([decodeForm(parts[i].slice(0, eq)), decodeForm(parts[i].slice(eq + 1))]);
            }
          }
        }
      } else if (init instanceof URLSearchParams) {
        for (var i = 0; i < init._pairs.length; i++) {
          this._pairs.push([init._pairs[i][0], init._pairs[i][1]]);
        }
      } else if (Array.isArray(init)) {
        for (var i = 0; i < init.length; i++) {
          this._pairs.push([String(init[i][0]), String(init[i][1])]);
        }
      } else if (typeof init === "object") {
        var keys = Object.keys(init);
        for (var i = 0; i < keys.length; i++) {
          this._pairs.push([keys[i], String(init[keys[i]])]);
        }
      }
    }
    append(name, value) { this._pairs.push([String(name), String(value)]); }
    delete(name) {
      var k = String(name);
      this._pairs = this._pairs.filter(function (p) { return p[0] !== k; });
    }
    get(name) {
      var k = String(name);
      for (var i = 0; i < this._pairs.length; i++) {
        if (this._pairs[i][0] === k) return this._pairs[i][1];
      }
      return null;
    }
    getAll(name) {
      var k = String(name), out = [];
      for (var i = 0; i < this._pairs.length; i++) {
        if (this._pairs[i][0] === k) out.push(this._pairs[i][1]);
      }
      return out;
    }
    has(name) { return this.get(name) !== null; }
    set(name, value) {
      var k = String(name), v = String(value), found = false, next = [];
      for (var i = 0; i < this._pairs.length; i++) {
        if (this._pairs[i][0] === k) {
          if (!found) { next.push([k, v]); found = true; }
        } else {
          next.push(this._pairs[i]);
        }
      }
      if (!found) next.push([k, v]);
      this._pairs = next;
    }
    entries() { return this._pairs[Symbol.iterator](); }
    keys() { return this._pairs.map(function (p) { return p[0]; })[Symbol.iterator](); }
    values() { return this._pairs.map(function (p) { return p[1]; })[Symbol.iterator](); }
    forEach(fn, thisArg) {
      for (var i = 0; i < this._pairs.length; i++) {
        fn.call(thisArg, this._pairs[i][1], this._pairs[i][0], this);
      }
    }
    toString() {
      return this._pairs.map(function (p) { return encodeForm(p[0]) + "=" + encodeForm(p[1]); }).join("&");
    }
    [Symbol.iterator]() { return this.entries(); }
  }

  class URL {
    constructor(input, base) {
      var raw = String(input);
      if (base !== undefined && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(raw)) {
        var b = base instanceof URL ? base : new URL(String(base));
        if (raw.startsWith("//")) {
          raw = b.protocol + raw;
        } else if (raw.startsWith("/")) {
          raw = b.origin + raw;
        } else {
          var dir = b.pathname.replace(/\/[^/]*$/, "/");
          raw = b.origin + dir + raw;
        }
      }
      var m = /^([a-zA-Z][a-zA-Z0-9+.-]*:)\/\/(?:([^:@/?#]*)(?::([^@/?#]*))?@)?(\[[^\]]+\]|[^:/?#]+)(?::(\d+))?([^?#]*)(\?[^#]*)?(#.*)?$/.exec(raw);
      if (!m) throw new TypeError("Invalid URL: " + raw);
      this.protocol = m[1].toLowerCase();
      this.username = m[2] || "";
      this.password = m[3] || "";
      this.hostname = m[4] || "";
      this.port = m[5] || "";
      this.host = this.port ? (this.hostname + ":" + this.port) : this.hostname;
      this.origin = this.protocol + "//" + this.host;
      this.pathname = m[6] || "/";
      this.search = m[7] || "";
      this.hash = m[8] || "";
      this.searchParams = new URLSearchParams(this.search);
    }
    get href() {
      var qs = this.searchParams.toString();
      var searchStr = qs ? ("?" + qs) : "";
      var auth = this.username ? (this.username + (this.password ? ":" + this.password : "") + "@") : "";
      return this.protocol + "//" + auth + this.host + this.pathname + searchStr + this.hash;
    }
    toString() { return this.href; }
    toJSON() { return this.href; }
  }

  g.URLSearchParams = URLSearchParams;
  g.URL = URL;

  // ---- Headers / Response / fetch / XMLHttpRequest ------------------------
  class Headers {
    constructor(init) {
      this._map = Object.create(null);
      if (!init) return;
      if (init instanceof Headers) {
        var ks = Object.keys(init._map);
        for (var i = 0; i < ks.length; i++) this._map[ks[i]] = init._map[ks[i]];
      } else if (Array.isArray(init)) {
        for (var i = 0; i < init.length; i++) this.append(init[i][0], init[i][1]);
      } else if (typeof init === "object") {
        var ks = Object.keys(init);
        for (var i = 0; i < ks.length; i++) this.set(ks[i], init[ks[i]]);
      }
    }
    set(name, value) { this._map[String(name).toLowerCase()] = String(value); }
    append(name, value) {
      var k = String(name).toLowerCase();
      this._map[k] = k in this._map ? (this._map[k] + ", " + String(value)) : String(value);
    }
    get(name) {
      var k = String(name).toLowerCase();
      return k in this._map ? this._map[k] : null;
    }
    has(name) { return String(name).toLowerCase() in this._map; }
    delete(name) { delete this._map[String(name).toLowerCase()]; }
    forEach(fn, thisArg) {
      var ks = Object.keys(this._map);
      for (var i = 0; i < ks.length; i++) fn.call(thisArg, this._map[ks[i]], ks[i], this);
    }
    entries() {
      var pairs = Object.keys(this._map).map(function (k) { return [k, this._map[k]]; }, this);
      return pairs[Symbol.iterator]();
    }
    [Symbol.iterator]() { return this.entries(); }
    toJSON() { return Object.assign({}, this._map); }
  }

  class Response {
    constructor(body, init) {
      init = init || {};
      this.status = init.status !== undefined ? Number(init.status) : 200;
      this.ok = this.status >= 200 && this.status < 300;
      this.statusText = init.statusText || "";
      this.headers = new Headers(init.headers);
      if (body === null || body === undefined) {
        this._bytes = new Uint8Array(0);
      } else if (body instanceof Uint8Array) {
        this._bytes = body;
      } else if (ArrayBuffer.isView(body)) {
        this._bytes = new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
      } else if (body instanceof ArrayBuffer) {
        this._bytes = new Uint8Array(body);
      } else {
        this._bytes = new TextEncoder().encode(String(body));
      }
    }
    text() { return Promise.resolve(new TextDecoder().decode(this._bytes)); }
    json() { return Promise.resolve(JSON.parse(new TextDecoder().decode(this._bytes))); }
    arrayBuffer() {
      var copy = new Uint8Array(this._bytes.length);
      copy.set(this._bytes);
      return Promise.resolve(copy.buffer);
    }
    bytes() { return Promise.resolve(new Uint8Array(this._bytes)); }
  }

  g.Headers = Headers;
  g.Response = Response;

  g.fetch = function fetch(input, init) {
    try {
      init = init || {};
      var url = typeof input === "string" ? input : (input && input.url ? String(input.url) : String(input));
      var method = (init.method || (input && input.method) || "GET").toUpperCase();
      var hdrs = new Headers(init.headers || (input && input.headers));
      var headersJson = JSON.stringify(hdrs._map);
      var body = init.body !== undefined ? init.body : "";
      var res = g.__hw_fetch(method, url, headersJson, body);
      var respHeaders = new Headers(res.headers || {});
      if (res.contentType && !respHeaders.has("content-type")) {
        respHeaders.set("content-type", res.contentType);
      }
      return Promise.resolve(new Response(res.body, {
        status: res.status,
        headers: respHeaders,
      }));
    } catch (err) {
      return Promise.reject(err);
    }
  };

  class XMLHttpRequest {
    constructor() {
      this.readyState = 0;
      this.status = 0;
      this.statusText = "";
      this.responseText = "";
      this.response = "";
      this.responseType = "";
      this._method = "GET";
      this._url = "";
      this._reqHeaders = {};
      this._respHeaders = {};
      this._listeners = {};
      this.onreadystatechange = null;
      this.onload = null;
      this.onerror = null;
    }
    open(method, url) {
      this._method = String(method || "GET").toUpperCase();
      this._url = String(url || "");
      this.readyState = 1;
    }
    setRequestHeader(name, value) {
      this._reqHeaders[String(name)] = String(value);
    }
    addEventListener(type, fn) {
      if (!this._listeners[type]) this._listeners[type] = [];
      this._listeners[type].push(fn);
    }
    _emit(type) {
      var cb = this["on" + type];
      if (typeof cb === "function") cb.call(this, { target: this });
      var list = this._listeners[type];
      if (list) {
        for (var i = 0; i < list.length; i++) list[i].call(this, { target: this });
      }
    }
    getResponseHeader(name) {
      var k = String(name).toLowerCase();
      return k in this._respHeaders ? this._respHeaders[k] : null;
    }
    getAllResponseHeaders() {
      var out = [];
      var ks = Object.keys(this._respHeaders);
      for (var i = 0; i < ks.length; i++) out.push(ks[i] + ": " + this._respHeaders[ks[i]]);
      return out.join("\r\n");
    }
    send(body) {
      try {
        var res = g.__hw_fetch(this._method, this._url, JSON.stringify(this._reqHeaders), body || "");
        this.status = res.status;
        this._respHeaders = {};
        if (res.headers) {
          var ks = Object.keys(res.headers);
          for (var i = 0; i < ks.length; i++) {
            this._respHeaders[ks[i].toLowerCase()] = String(res.headers[ks[i]]);
          }
        }
        if (res.contentType && !this._respHeaders["content-type"]) {
          this._respHeaders["content-type"] = res.contentType;
        }
        var text = new TextDecoder().decode(res.body);
        this.responseText = text;
        this.response = this.responseType === "arraybuffer" ? res.body.buffer : text;
        this.readyState = 4;
        this._emit("readystatechange");
        this._emit("load");
      } catch (e) {
        this.readyState = 4;
        this._emit("readystatechange");
        this._emit("error");
      }
    }
  }
  g.XMLHttpRequest = XMLHttpRequest;

  // ---- Incoming server WebSocket dispatch (conn.c -> __hw_ws_dispatch) ----
  var _wsSockets = Object.create(null);
  g.__hw_ws_handler = null;
  g.__hw_ws_dispatch = function (event, connId, arg1, arg2) {
    var id = String(connId);
    if (event === "open") {
      if (typeof g.__hw_ws_handler !== "function") return false;
      var meta = arg1 || {};
      var sock = {
        id: id,
        path: meta.path || "/",
        query: meta.query || "",
        clientIp: meta.clientIp || "",
        headers: meta.headers || {},
        readyState: 1,
        onmessage: null,
        onclose: null,
        send: function (data) {
          if (sock.readyState !== 1) return false;
          return typeof g.__hw_ws_server_send === "function"
            ? g.__hw_ws_server_send(id, data)
            : false;
        },
        close: function (code, reason) {
          if (sock.readyState === 3) return;
          sock.readyState = 3;
          delete _wsSockets[id];
          if (typeof g.__hw_ws_server_close === "function") {
            g.__hw_ws_server_close(id, code || 1000, reason || "");
          }
        },
      };
      _wsSockets[id] = sock;
      var res = g.__hw_ws_handler(sock, meta);
      if (res === false) {
        delete _wsSockets[id];
        return false;
      }
      return true;
    }
    var ws = _wsSockets[id];
    if (!ws) return true;
    if (event === "message") {
      if (typeof ws.onmessage === "function") {
        ws.onmessage({ data: arg1, target: ws });
      }
      return true;
    }
    if (event === "close") {
      ws.readyState = 3;
      delete _wsSockets[id];
      if (typeof ws.onclose === "function") {
        ws.onclose({ code: arg1 || 1000, reason: arg2 || "", target: ws });
      }
      return true;
    }
    return true;
  };
})(globalThis);
