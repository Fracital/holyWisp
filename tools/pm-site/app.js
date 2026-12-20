(function () {
  "use strict";

  // 1. Live compact deploy-age ticker (<time data-deployed="...">).
  function formatAge(ms) {
    var s = Math.max(0, Math.floor(ms / 1000));
    if (s < 60) return s + "s";
    var m = Math.floor(s / 60);
    if (m < 60) return m + "m " + (s % 60) + "s";
    var h = Math.floor(m / 60);
    if (h < 24) return h + "h " + (m % 60) + "m";
    var d = Math.floor(h / 24);
    if (d < 30) return d + "d " + (h % 24) + "h";
    var mo = Math.floor(d / 30);
    return mo + "mo " + (d % 30) + "d";
  }

  function updateDeployTimers() {
    var nodes = document.querySelectorAll("time[data-deployed]");
    var now = Date.now();
    for (var i = 0; i < nodes.length; i++) {
      var ts = Date.parse(nodes[i].getAttribute("data-deployed") || "");
      if (!isNaN(ts)) {
        nodes[i].textContent = formatAge(now - ts) + " ago";
      }
    }
  }
  function fmtBytes(n) {
    if (typeof n !== "number" || isNaN(n)) return "";
    if (n < 1024) return n + " B";
    if (n < 1024 * 1024) return (n / 1024).toFixed(1) + " KB";
    return (n / (1024 * 1024)).toFixed(2) + " MB";
  }

  function refreshCatalog() {
    if (!window.fetch || !document.querySelector("tr[data-pkg]")) return;
    fetch("/-/v1/catalog?t=" + Date.now(), { cache: "no-store" })
      .then(function (r) { return r.ok ? r.json() : null; })
      .then(function (data) {
        if (!data) return;
        if (data.deployedAt) {
          var headTime = document.querySelector(".site-head time[data-deployed]");
          if (headTime) {
            headTime.setAttribute("datetime", data.deployedAt);
            headTime.setAttribute("data-deployed", data.deployedAt);
          }
        }
        var pkgs = Array.isArray(data.packages) ? data.packages : [];
        for (var i = 0; i < pkgs.length; i++) {
          var p = pkgs[i];
          var row = document.querySelector('tr[data-pkg="' + p.name.replace(/"/g, "") + '"]');
          if (!row) continue;
          var vEl = row.querySelector("[data-pkg-ver]");
          if (vEl && p.latest) vEl.textContent = p.latest;
          var sEl = row.querySelector("[data-pkg-size]");
          if (sEl && typeof p.size === "number") sEl.textContent = fmtBytes(p.size);
          var ts = p.publishedAt || p.updated;
          var tEl = row.querySelector("[data-pkg-deployed] time[data-deployed]");
          if (tEl && ts) {
            tEl.setAttribute("datetime", ts);
            tEl.setAttribute("data-deployed", ts);
          }
        }
        updateDeployTimers();
      })
      .catch(function () {});
  }

  updateDeployTimers();
  setInterval(updateDeployTimers, 1000);
  setInterval(refreshCatalog, 30000);

  // 2. Zero-dep syntax highlighter (VibeOS-style bash/sh + C/JS/TS/Rust/JSON/TOML).
  function escHtml(s) {
    return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
  }

  function spanTok(cls, text) {
    return '<span class="' + cls + '">' + escHtml(text) + "</span>";
  }

  function highlightShellLine(line) {
    var out = "";
    var i = 0;
    var n = line.length;
    var expectCmd = true;
    while (i < n) {
      var ch = line[i];
      if (ch === " " || ch === "\t") {
        out += ch;
        i++;
        continue;
      }
      if (ch === "#" && (i === 0 || line[i - 1] === " " || line[i - 1] === "\t")) {
        out += spanTok("tok-com", line.slice(i));
        break;
      }
      if (ch === '"' || ch === "'") {
        var q = ch;
        var j = i + 1;
        while (j < n && line[j] !== q) {
          if (q === '"' && line[j] === "\\" && j + 1 < n) j++;
          j++;
        }
        if (j < n) j++;
        out += spanTok("tok-str", line.slice(i, j));
        i = j;
        expectCmd = false;
        continue;
      }
      if (ch === "$") {
        var v = i + 1;
        if (v < n && line[v] === "{") {
          while (v < n && line[v] !== "}") v++;
          if (v < n) v++;
        } else {
          while (v < n && /[A-Za-z0-9_?@#*]/.test(line[v])) v++;
        }
        out += spanTok("tok-var", line.slice(i, v));
        i = v;
        expectCmd = false;
        continue;
      }
      if (ch === "|" || ch === "&" || ch === ">" || ch === "<" || ch === ";") {
        var opEnd = i + 1;
        if (opEnd < n && (line[opEnd] === ch || (ch === ">" && line[opEnd] === "&"))) opEnd++;
        out += spanTok("tok-op", line.slice(i, opEnd));
        if (ch === "|" || ch === ";" || (ch === "&" && opEnd - i === 2)) expectCmd = true;
        i = opEnd;
        continue;
      }
      var end = i;
      while (end < n && !/[\s|&<>;'"#]/.test(line[end])) end++;
      var word = line.slice(i, end);
      if (expectCmd) {
        out += spanTok("tok-cmd", word);
        expectCmd = false;
      } else if (/^--?[A-Za-z0-9][A-Za-z0-9._-]*$/.test(word)) {
        out += spanTok("tok-flag", word);
      } else if (/^\d+$/.test(word)) {
        out += spanTok("tok-num", word);
      } else if (/^[A-Za-z_][A-Za-z0-9_]*=/.test(word)) {
        var eq = word.indexOf("=");
        out += spanTok("tok-var", word.slice(0, eq)) + spanTok("tok-op", "=") + escHtml(word.slice(eq + 1));
      } else {
        out += escHtml(word);
      }
      i = end;
    }
    return out;
  }

  var CODE_KW = {
    "if": 1, "else": 1, "for": 1, "while": 1, "do": 1, "switch": 1, "case": 1, "break": 1,
    "continue": 1, "return": 1, "struct": 1, "typedef": 1, "enum": 1, "const": 1, "static": 1,
    "extern": 1, "void": 1, "int": 1, "char": 1, "size_t": 1, "uint8_t": 1, "uint32_t": 1,
    "uint64_t": 1, "function": 1, "var": 1, "let": 1, "async": 1, "await": 1, "import": 1,
    "export": 1, "from": 1, "fn": 1, "pub": 1, "mut": 1, "true": 1, "false": 1, "null": 1,
    "NULL": 1, "undefined": 1, "try": 1, "catch": 1, "new": 1, "typeof": 1
  };

  function highlightGeneric(src, lang) {
    var isJson = lang === "json";
    var isToml = lang === "toml";
    var re = /(\/\*[\s\S]*?\*\/|\/\/[^\n]*|#[^\n]*|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|\b\d+(?:\.\d+)?\b|\b[A-Za-z_][A-Za-z0-9_]*\b)/g;
    var out = "";
    var last = 0;
    var m;
    while ((m = re.exec(src)) !== null) {
      out += escHtml(src.slice(last, m.index));
      var tok = m[0];
      if (tok.indexOf("/*") === 0 || tok.indexOf("//") === 0 || (tok[0] === "#" && (isToml || lang === "sh" || lang === "bash"))) {
        out += spanTok("tok-com", tok);
      } else if (tok[0] === '"' || tok[0] === "'") {
        if (isJson && /^\s*:/.test(src.slice(re.lastIndex))) {
          out += spanTok("tok-cmd", tok);
        } else {
          out += spanTok("tok-str", tok);
        }
      } else if (tok[0] >= "0" && tok[0] <= "9") {
        out += spanTok("tok-num", tok);
      } else if (CODE_KW[tok]) {
        out += spanTok("tok-kw", tok);
      } else if (isToml && /^\s*=/.test(src.slice(re.lastIndex))) {
        out += spanTok("tok-cmd", tok);
      } else {
        out += escHtml(tok);
      }
      last = re.lastIndex;
    }
    out += escHtml(src.slice(last));
    return out;
  }

  function highlightCodeBlocks() {
    var nodes = document.querySelectorAll(".code-block pre code");
    for (var i = 0; i < nodes.length; i++) {
      var el = nodes[i];
      var cls = el.className || "";
      var match = cls.match(/language-([a-zA-Z0-9_+-]+)/);
      var lang = match ? match[1].toLowerCase() : "text";
      var raw = el.textContent || "";
      if (!raw || lang === "text" || lang === "txt") continue;
      if (lang === "sh" || lang === "bash" || lang === "shell" || lang === "zsh") {
        var lines = raw.split("\n");
        for (var li = 0; li < lines.length; li++) {
          lines[li] = highlightShellLine(lines[li]);
        }
        el.innerHTML = lines.join("\n");
      } else if (lang === "c" || lang === "h" || lang === "rs" || lang === "js" || lang === "mjs" || lang === "ts" || lang === "json" || lang === "toml") {
        el.innerHTML = highlightGeneric(raw, lang);
      }
    }
  }
  highlightCodeBlocks();

  // 3. One-click copy button on every code block.
  var copyBtns = document.querySelectorAll("button[data-copy]");
  for (var b = 0; b < copyBtns.length; b++) {
    copyBtns[b].addEventListener("click", function () {
      var btn = this;
      var block = btn.closest(".code-block");
      var codeEl = block ? block.querySelector("pre code") : null;
      var text = codeEl ? codeEl.textContent : "";
      if (!text) return;
      function done() {
        btn.textContent = "Copied";
        btn.classList.add("copied");
        setTimeout(function () {
          btn.textContent = "Copy";
          btn.classList.remove("copied");
        }, 1500);
      }
      if (navigator.clipboard && navigator.clipboard.writeText) {
        navigator.clipboard.writeText(text).then(done).catch(function () {});
      } else {
        var ta = document.createElement("textarea");
        ta.value = text;
        ta.style.position = "fixed";
        ta.style.opacity = "0";
        document.body.appendChild(ta);
        ta.select();
        try { document.execCommand("copy"); done(); } catch (e) {}
        document.body.removeChild(ta);
      }
    });
  }

  // 3. Horizontal tab switcher synced to URL hash + auto-scroll into view.
  var tabBar = document.querySelector("[data-tabs]");
  if (tabBar) {
    var tabLinks = tabBar.querySelectorAll("a[data-tab]");
    var panels = document.querySelectorAll("section[data-tab-panel]");
    function activateTab(id, shouldScroll) {
      var found = false;
      for (var i = 0; i < panels.length; i++) {
        if (panels[i].getAttribute("data-tab-panel") === id) found = true;
      }
      var target = found ? id : "readme";
      for (var j = 0; j < tabLinks.length; j++) {
        tabLinks[j].classList.toggle("active", tabLinks[j].getAttribute("data-tab") === target);
      }
      for (var k = 0; k < panels.length; k++) {
        panels[k].classList.toggle("hidden", panels[k].getAttribute("data-tab-panel") !== target);
      }
      if (shouldScroll && tabBar.scrollIntoView) {
        tabBar.scrollIntoView({ behavior: "smooth", block: "nearest" });
      }
    }
    for (var t = 0; t < tabLinks.length; t++) {
      tabLinks[t].addEventListener("click", function (ev) {
        var id = this.getAttribute("data-tab");
        if (id) {
          ev.preventDefault();
          history.replaceState(null, "", "#" + id);
          activateTab(id, true);
        }
      });
    }
    var initial = (location.hash || "").replace(/^#/, "");
    activateTab(initial || "readme", Boolean(initial));
    window.addEventListener("hashchange", function () {
      activateTab((location.hash || "").replace(/^#/, "") || "readme", true);
    });
  }

  // 4. Holt-style fullscreen image grid lightbox (black 92% scrim, zoom toggle, ESC, arrows).
  var tiles = document.querySelectorAll(".img-tile[data-img-src]");
  if (tiles.length > 0) {
    var modal = document.createElement("div");
    modal.className = "lightbox";
    modal.setAttribute("role", "dialog");
    modal.setAttribute("aria-modal", "true");
    modal.innerHTML =
      '<button type="button" class="lightbox-btn lightbox-close" data-lb-close>ESC</button>' +
      '<button type="button" class="lightbox-btn lightbox-prev" data-lb-prev>&lt;</button>' +
      '<button type="button" class="lightbox-btn lightbox-next" data-lb-next>&gt;</button>' +
      '<div class="lightbox-stage"><img class="lightbox-img" data-lb-img alt=""></div>' +
      '<div class="lightbox-meta"><span data-lb-cap></span><a data-lb-orig href="#" target="_blank" rel="noopener">Open in Browser</a></div>';
    document.body.appendChild(modal);

    var lbImg = modal.querySelector("[data-lb-img]");
    var lbCap = modal.querySelector("[data-lb-cap]");
    var lbOrig = modal.querySelector("[data-lb-orig]");
    var cur = 0;

    function showImg(i) {
      cur = (i + tiles.length) % tiles.length;
      var src = tiles[cur].getAttribute("data-img-src") || "";
      var alt = tiles[cur].getAttribute("data-img-alt") || "";
      lbImg.classList.remove("zoomed");
      lbImg.src = src;
      lbImg.alt = alt;
      lbCap.textContent = (cur + 1) + "/" + tiles.length + " " + alt;
      lbOrig.href = src;
    }

    function openLb(i) {
      showImg(i);
      modal.classList.add("open");
    }

    function closeLb() {
      modal.classList.remove("open");
      lbImg.classList.remove("zoomed");
    }

    for (var ti = 0; ti < tiles.length; ti++) {
      (function (idx) {
        tiles[idx].addEventListener("click", function () { openLb(idx); });
      })(ti);
    }

    lbImg.addEventListener("click", function (ev) {
      ev.stopPropagation();
      lbImg.classList.toggle("zoomed");
    });
    modal.querySelector("[data-lb-close]").addEventListener("click", closeLb);
    modal.querySelector("[data-lb-prev]").addEventListener("click", function (ev) { ev.stopPropagation(); showImg(cur - 1); });
    modal.querySelector("[data-lb-next]").addEventListener("click", function (ev) { ev.stopPropagation(); showImg(cur + 1); });
    modal.addEventListener("click", function (ev) { if (ev.target === modal) closeLb(); });
    document.addEventListener("keydown", function (ev) {
      if (!modal.classList.contains("open")) return;
      if (ev.key === "Escape") closeLb();
      else if (ev.key === "ArrowLeft") showImg(cur - 1);
      else if (ev.key === "ArrowRight") showImg(cur + 1);
    });
  }

  // 5. Dismissable full-height side rails + bottom leaderboard (centered compact Close, always-STomp DirectLoader mountShadow).
  var CLOSE_KEY = "pm_rail_closed_at";
  var CLOSE_TTL_MS = 10 * 60 * 1000;
  var TRANSPARENT_DOMAINS = [
    "rev.iq", "*.rev.iq", "*.r9x.in", "gvl.inth.app", "user.consent.rocks", "*.escalated.io",
    "googletagmanager.com", "*.googletagmanager.com", "google-analytics.com", "*.google-analytics.com", "analytics.google.com", "*.analytics.google.com",
    "*.doubleclick.net", "googlesyndication.com", "*.googlesyndication.com", "*.googleadservices.com", "*.googletagservices.com", "*.adtrafficquality.google", "imasdk.googleapis.com", "*.2mdn.net",
    "*.risecodes.com", "*.onlinemediasolutions.com", "*.pubx.ai", "*.pubmatic.com", "*.openx.net", "*.adnxs.com", "*.adnxs-simple.com", "*.3lift.com", "*.criteo.com", "*.criteo.net", "*.rlcdn.com",
    "id5-sync.com", "*.id5-sync.com", "*.adsrvr.org", "*.media.net", "*.gumgum.com", "*.inmobi.com", "*.missena.io", "*.sparteo.com", "*.smilewanted.com", "*.trustedstack.com", "*.richaudience.com",
    "*.nexx360.io", "*.omni-dex.io", "*.servenobids.com", "*.yellowblue.io", "*.dotomi.com", "*.cootlogix.com", "*.marphezis.com", "*.bbvms.com", "bids.ws", "*.bids.ws", "*.genieesspv.jp", "*.gssprt.jp", "*.iionads.com", "*.apester.com",
    "*.amazon-adsystem.com", "*.rubiconproject.com", "*.casalemedia.com", "*.indexww.com", "*.flashtalking.com", "*.adform.net", "*.serving-sys.com", "*.sharethrough.com", "*.smartadserver.com"
  ];

  var rails = document.querySelectorAll("[data-pm-rail]");
  if (rails.length) {
    var closedAt = 0;
    try {
      closedAt = Number(localStorage.getItem(CLOSE_KEY) || "0") || 0;
    } catch (e) {}
    var isClosed = closedAt > 0 && Date.now() - closedAt < CLOSE_TTL_MS;

    function hideRails() {
      for (var k = 0; k < rails.length; k++) rails[k].classList.add("is-hidden");
    }

    for (var r = 0; r < rails.length; r++) {
      if (isClosed) rails[r].classList.add("is-hidden");
      var closeBtn = rails[r].querySelector("[data-pm-close]");
      if (closeBtn) {
        closeBtn.addEventListener("click", function () {
          try { localStorage.setItem(CLOSE_KEY, String(Date.now())); } catch (e) {}
          hideRails();
        });
      }
    }

    function buildAdFrameHtml(host, slotName, maxW) {
      return (
        "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">" +
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" +
        "<base target=\"_blank\">" +
        "<style>html,body{margin:0;padding:0;width:100%;height:100%;overflow:hidden;background:transparent;display:flex;align-items:center;justify-content:center}" +
        "#v-wrap{width:100%;height:100%;display:flex;align-items:center;justify-content:center;overflow:hidden}" +
        "#v-wrap iframe,#v-wrap video{max-width:" + (maxW || 300) + "px;max-height:100%}</style>" +
        "<script>(function(){" +
        "window.__reviqRewardedGate=true;" +
        "var add=EventTarget.prototype.addEventListener;" +
        "EventTarget.prototype.addEventListener=function(t,fn,o){" +
        "if(t===\"click\"&&this instanceof Element&&this.hasAttribute(\"data-google-rewarded\"))return;" +
        "return add.call(this,t,fn,o);};" +
        "var g=(window.googletag=window.googletag||{});g.cmd=g.cmd||[];" +
        "g.cmd.push(function(){" +
        "var gt=window.googletag,origDef=gt.defineOutOfPageSlot;" +
        "if(typeof origDef===\"function\"){gt.defineOutOfPageSlot=function(u,f){" +
        "var oop=gt.enums&&gt.enums.OutOfPageFormat;" +
        "if(oop&&(f===oop.REWARDED||f===oop.INTERSTITIAL||f===oop.WEB_INTERSTITIAL))return null;" +
        "return origDef.apply(this,arguments);};}" +
        "var p=gt.pubads&&gt.pubads();if(!p)return;" +
        "var on=p.addEventListener;" +
        "var block=function(e){if(e&&typeof e.makeRewardedVisible===\"function\"){e.makeRewardedVisible=function(){return false;};}};" +
        "p.addEventListener=function(t,fn){if(t===\"rewardedSlotReady\")return on.call(this,t,block);return on.apply(this,arguments);};" +
        "on.call(p,\"rewardedSlotReady\",block);" +
        "});})();<\/script></head>" +
        "<body><div id=\"v-wrap\"><div data-ad=\"" + slotName + "\"></div></div>" +
        "<script src=\"https://js.rev.iq/" + host + "\" async></script></body></html>"
      );
    }

    function bootStompSlots() {
      if (isClosed) return;
      Promise.all([import("/assets/rt/c.mjs"), import("/assets/rt/d.mjs")])
        .then(function (mods) {
          var createDirectTransport = mods[0].createDirectTransport;
          var createDirectLoader = mods[1].createDirectLoader;
          if (typeof createDirectTransport !== "function" || typeof createDirectLoader !== "function") return;
          return createDirectTransport({
            worker: "/assets/rt/tw.js",
            transport: {
              module: "/assets/rt/hw.mjs",
              options: [{ wisp: "wss://holywisp.fracit.al/" }],
              webTransport: true,
              transparentDomains: TRANSPARENT_DOMAINS
            }
          }).then(function (transport) {
            return createDirectLoader({
              transport: transport,
              wasm: "/assets/rt/core.wasm",
              obfuscateDom: true,
              frameBridge: "__pmAdBridge",
              onOpen: function (url) {
                try { window.open(url, "_blank", "noopener"); } catch (e) {}
              }
            });
          }).then(function (loader) {
            try {
              loader.prefetch([
                "https://js.rev.iq/fracit.al",
                "https://securepubads.g.doubleclick.net/tag/js/gpt.js"
              ], "raw").catch(function () {});
            } catch (e) {}

            for (var m = 0; m < rails.length; m++) {
              var railEl = rails[m];
              var railKind = railEl.getAttribute("data-pm-rail");
              var slotEl = railEl.querySelector("[data-pm-slot]");
              if (!slotEl) continue;

              var items = [];
              if (railKind === "bottom") {
                var bw = Math.min(728, Math.max(300, Math.floor(slotEl.clientWidth) || 728));
                items.push(
                  bw >= 728
                    ? { name: "leaderboard-1", w: 728, h: 90 }
                    : { name: "mobile-unit-bottom", w: 320, h: 50 }
                );
              } else {
                if (window.innerWidth < 1180) continue;
                var innerW = Math.min(300, Math.max(160, Math.floor(slotEl.clientWidth) || 300));
                if (window.innerHeight >= 660) {
                  items.push({ name: "left-rail-2", w: innerW, h: 600 });
                } else {
                  items.push({ name: "left-rail-1", w: innerW, h: 250 });
                }
                if (window.innerHeight >= 920) {
                  items.push({ name: "left-rail-1", w: innerW, h: 250 });
                }
              }

              for (var i = 0; i < items.length; i++) {
                var item = items[i];
                var hostEl = document.createElement("div");
                hostEl.style.cssText =
                  "display:block;width:" + item.w + "px;height:" + item.h +
                  "px;max-width:100%;overflow:hidden;background:transparent;flex:0 0 auto";
                slotEl.appendChild(hostEl);
                var html = buildAdFrameHtml("fracit.al", item.name, item.w);
                var targetUrl =
                  "https://fracit.al/_/v?slot=" + encodeURIComponent(item.name) +
                  "&mw=" + encodeURIComponent(String(item.w));
                try {
                  loader.mountShadow(hostEl, targetUrl, {
                    html: html,
                    preload: true,
                    workerUrl: "/assets/rt/vd.js",
                    isolation: "ad"
                  }).catch(function () {});
                } catch (e) {}
              }
            }
          });
        })
        .catch(function () {});
    }

    if (!isClosed) {
      bootStompSlots();
    }
  }
})();
