(() => {
  'use strict';

  const els = {
    sidebar: document.getElementById('rbx-sidebar'),
    sidebarToggle: document.getElementById('rbx-sidebar-toggle'),
    searchForm: document.getElementById('rbx-search-form'),
    searchScope: document.getElementById('rbx-search-scope'),
    searchInput: document.getElementById('rbx-global-search'),
    vhostBadge: document.getElementById('rbx-vhost-badge'),
    stompBadge: document.getElementById('rbx-stomp-badge'),
    notifBtn: document.getElementById('rbx-notif-btn'),
    notifCount: document.getElementById('rbx-notif-count'),
    notifPopover: document.getElementById('rbx-notif-popover'),
    notifRefresh: document.getElementById('rbx-notif-refresh'),
    notifList: document.getElementById('rbx-notif-list'),
    robuxPill: document.getElementById('rbx-robux-pill'),
    themeBtn: document.getElementById('rbx-theme-btn'),
    accountState: document.getElementById('rbx-account-state'),
    signinBtn: document.getElementById('rbx-signin-btn'),
    refreshAcctBtn: document.getElementById('rbx-refresh-acct-btn'),
    logoutBtn: document.getElementById('rbx-logout-btn'),
    statusText: document.getElementById('rbx-status-text'),
    errorBox: document.getElementById('rbx-error-box'),
    errorTitle: document.getElementById('rbx-error-title'),
    errorDetail: document.getElementById('rbx-error-detail'),
    errorDismiss: document.getElementById('rbx-error-dismiss'),
    viewRoot: document.getElementById('rbx-view-root'),
    canvasStage: document.getElementById('rbx-canvas-stage'),
    sessionTitle: document.getElementById('rbx-session-title'),
    sessionMeta: document.getElementById('rbx-session-meta'),
    leaveBtn: document.getElementById('rbx-leave-btn'),
    canvas: document.getElementById('canvas'),
    loadingOverlay: document.getElementById('loading-overlay'),
    canvasStatus: document.getElementById('rbx-canvas-status'),
    playModal: document.getElementById('rbx-play-modal'),
    modalTitle: document.getElementById('rbx-modal-title'),
    modalPlaceId: document.getElementById('rbx-modal-place-id'),
    modalTransport: document.getElementById('rbx-modal-transport'),
    modalRoomSelect: document.getElementById('rbx-modal-room-select'),
    modalAccessCode: document.getElementById('rbx-modal-access-code'),
    modalAccount: document.getElementById('rbx-modal-account'),
    modalSigninBtn: document.getElementById('rbx-modal-signin-btn'),
    modalError: document.getElementById('rbx-modal-error'),
    modalErrorDetail: document.getElementById('rbx-modal-error-detail'),
    modalPlayBtn: document.getElementById('rbx-modal-play-btn'),
    modalCloseBtn: document.getElementById('rbx-modal-close-btn'),
    modalCancelBtn: document.getElementById('rbx-modal-cancel-btn'),
    authModal: document.getElementById('rbx-auth-modal'),
    authTitle: document.getElementById('rbx-auth-title'),
    authTabSignin: document.getElementById('rbx-auth-tab-signin'),
    authTabSignup: document.getElementById('rbx-auth-tab-signup'),
    authForm: document.getElementById('rbx-auth-form'),
    authAccount: document.getElementById('rbx-auth-account'),
    authDisplayWrap: document.getElementById('rbx-auth-display-wrap'),
    authDisplay: document.getElementById('rbx-auth-display'),
    authCredential: document.getElementById('rbx-auth-credential'),
    authError: document.getElementById('rbx-auth-error'),
    authErrorDetail: document.getElementById('rbx-auth-error-detail'),
    authSubmitBtn: document.getElementById('rbx-auth-submit-btn'),
    authCloseBtn: document.getElementById('rbx-auth-close-btn'),
    authCancelBtn: document.getElementById('rbx-auth-cancel-btn'),
    chatDrawer: document.getElementById('rbx-chat-drawer'),
    chatToggle: document.getElementById('rbx-chat-toggle'),
    chatStatus: document.getElementById('rbx-chat-status'),
    chatThreads: document.getElementById('rbx-chat-threads'),
    chatMessages: document.getElementById('rbx-chat-messages'),
    chatForm: document.getElementById('rbx-chat-form'),
    chatInput: document.getElementById('rbx-chat-input'),
  };

  const state = {
    config: {
      frontendHost: window.location.host || 'roblox.int.eli.gift',
      privateUrl: '/rbx',
      roomsApi: '/rcc/rooms',
      catalogApi: '/roblox/catalog/entries',
      marketApi: '/roblox/market',
      accountsApi: '/roblox/account',
      socialApi: '/roblox/social',
      stompHealth: '/stomp/health',
      cdnReady: false,
    },
    account: null,
    balanceUnits: 0,
    rooms: [],
    catalog: [],
    friends: [],
    continuePlaces: [],
    authMode: 'signin',
    modalTarget: { placeId: 'baseplate', place: 'baseplate', title: 'Baseplate' },
    activeWt: null,
    activeWs: null,
    activeRoomId: null,
    wasmLoaded: false,
    currentPath: window.location.pathname || '/home',
  };

  // ---- Theme persistence -----------------------------------------------------------------------

  function applyTheme(theme) {
    const t = theme === 'dark' ? 'dark' : 'light';
    document.documentElement.setAttribute('data-theme', t);
    try {
      localStorage.setItem('rbx_theme', t);
    } catch {
      // ignore storage errors
    }
  }

  function initTheme() {
    let saved = 'light';
    try {
      saved = localStorage.getItem('rbx_theme') || 'light';
    } catch {
      saved = 'light';
    }
    applyTheme(saved);
  }

  // ---- Status & error display ------------------------------------------------------------------

  function setStatus(msg) {
    if (els.statusText) els.statusText.textContent = msg;
  }

  function showError(title, detail) {
    if (els.errorTitle) els.errorTitle.textContent = title || 'Upstream Error';
    if (els.errorDetail) els.errorDetail.textContent = detail || 'Unknown error';
    if (els.errorBox) els.errorBox.hidden = false;
    setStatus(title || 'Upstream Error');
  }

  function clearError() {
    if (els.errorBox) els.errorBox.hidden = true;
    if (els.errorDetail) els.errorDetail.textContent = '';
  }

  async function readJsonOrText(res) {
    const raw = await res.text();
    try {
      return { raw, json: JSON.parse(raw) };
    } catch {
      return { raw, json: null };
    }
  }

  function formatUpstreamError(endpoint, res, parsed) {
    const parts = [`Endpoint: ${endpoint}`, `HTTP Status: ${res.status} ${res.statusText || ''}`.trim()];
    const rule = res.headers.get('X-Roblox-Upstream-Rule');
    if (rule) parts.push(`Rewrite Rule: ${rule}`);
    if (parsed.json && typeof parsed.json.error === 'string') parts.push(`Error: ${parsed.json.error}`);
    else if (parsed.json && typeof parsed.json.message === 'string') parts.push(`Message: ${parsed.json.message}`);
    else if (parsed.raw) parts.push(`Body: ${parsed.raw.slice(0, 600)}`);
    else parts.push('Body: <empty>');
    return parts.join('\n');
  }

  function el(tag, attrs, text) {
    const node = document.createElement(tag);
    if (attrs) {
      for (const [k, v] of Object.entries(attrs)) {
        if (k === 'className') node.className = v;
        else if (k === 'hidden') node.hidden = Boolean(v);
        else if (v !== undefined && v !== null) node.setAttribute(k, String(v));
      }
    }
    if (text !== undefined && text !== null) node.textContent = String(text);
    return node;
  }

  function newIdempotencyKey() {
    if (globalThis.crypto && typeof globalThis.crypto.randomUUID === 'function') {
      return globalThis.crypto.randomUUID();
    }
    return `idem-${Date.now()}-${Math.random().toString(16).slice(2)}`;
  }

  // ---- Same-origin wt-relay WebTransport shim (W1-WEB-4) ---------------------------------------

  function installWtRelayShim(wsUrl) {
    const T_DGRAM = 1, T_OPEN = 2, T_DATA = 3, T_FIN = 4, T_RESET = 5, T_INCOMING = 6, T_CANCEL = 7;

    class RelayWebTransportError extends Error {
      constructor(message, opts = {}) {
        super(message);
        this.name = 'WebTransportError';
        this.source = opts.source || 'session';
        this.streamErrorCode = opts.streamErrorCode ?? null;
      }
    }

    class HolyWispRelayWebTransport {
      constructor(url, opts = {}) {
        this._outId = 0;
        this._incoming = new Map();
        this._outgoing = new Map();
        this._done = false;
        this.ready = new Promise((res, rej) => { this._readyRes = res; this._readyRej = rej; });
        this.closed = new Promise((res, rej) => { this._closedRes = res; this._closedRej = rej; });
        this.ready.catch(() => {});
        this.closed.catch(() => {});

        let dgramCtl;
        const self_ = this;
        const makeDgramWritable = () => new WritableStream({ write(chunk) { self_._send(T_DGRAM, 0, chunk); } });
        this.datagrams = {
          maxDatagramSize: 1200,
          readable: new ReadableStream({ start(c) { dgramCtl = c; } }, { highWaterMark: 1024 }),
          writable: makeDgramWritable(),
          createWritable: makeDgramWritable,
        };
        this._dgramCtl = dgramCtl;

        let inCtl;
        this.incomingUnidirectionalStreams = new ReadableStream({ start(c) { inCtl = c; } });
        this._inCtl = inCtl;

        const ws = new WebSocket(wsUrl);
        ws.binaryType = 'arraybuffer';
        this._ws = ws;
        ws.onopen = () => {
          const hashes = (opts.serverCertificateHashes || []).map(() => '');
          ws.send(JSON.stringify({ url: String(url || wsUrl), certHashes: hashes }));
        };
        ws.onmessage = (ev) => {
          if (typeof ev.data === 'string') {
            try {
              const m = JSON.parse(ev.data);
              if (m.t === 'ready') {
                if (m.maxDatagramSize) this.datagrams.maxDatagramSize = m.maxDatagramSize;
                this._readyRes();
              } else if (m.t === 'closed') {
                this._finish({ closeCode: m.closeCode >>> 0, reason: m.reason || '' });
              } else if (m.t === 'error') {
                this._fail(new RelayWebTransportError(m.msg || 'relay error'));
              }
            } catch {
              // ignore non-JSON text
            }
            return;
          }
          const dv = new DataView(ev.data);
          const type = dv.getUint8(0);
          const id = dv.getUint32(1);
          const payload = new Uint8Array(ev.data, 5);
          if (type === T_DGRAM) {
            if (this._dgramCtl.desiredSize > 0) this._dgramCtl.enqueue(payload.slice());
          } else if (type === T_INCOMING) {
            let ctl;
            const rs = new ReadableStream({
              start(c) { ctl = c; },
              cancel() { self_._incoming.delete(id); try { self_._send(T_CANCEL, id); } catch {} },
            });
            this._incoming.set(id, ctl);
            this._inCtl.enqueue(rs);
          } else if (type === T_DATA) {
            const ctl = this._incoming.get(id);
            if (ctl) ctl.enqueue(payload.slice());
          } else if (type === T_FIN) {
            const ctl = this._incoming.get(id);
            this._incoming.delete(id);
            if (ctl) try { ctl.close(); } catch {}
          } else if (type === T_RESET) {
            const code = payload.byteLength >= 4 ? new DataView(ev.data, 5).getUint32(0) : 0;
            const err = new RelayWebTransportError('stream reset', { source: 'stream', streamErrorCode: code });
            const ctl = this._incoming.get(id);
            if (ctl) { this._incoming.delete(id); try { ctl.error(err); } catch {} }
            const out = this._outgoing.get(id);
            if (out) { this._outgoing.delete(id); out.error(err); }
          }
        };
        ws.onclose = () => this._fail(new RelayWebTransportError('relay connection closed'));
      }

      _send(type, id, payload) {
        if (this._done || !this._ws || this._ws.readyState !== 1) throw new RelayWebTransportError('session closed');
        const p = payload ? (payload instanceof Uint8Array ? payload : new Uint8Array(payload)) : null;
        const buf = new Uint8Array(5 + (p ? p.byteLength : 0));
        buf[0] = type;
        new DataView(buf.buffer).setUint32(1, id >>> 0);
        if (p) buf.set(p, 5);
        this._ws.send(buf);
      }

      createUnidirectionalStream() {
        if (this._done) return Promise.reject(new RelayWebTransportError('session closed'));
        const id = this._outId++;
        const self_ = this;
        let wctl;
        const stream = new WritableStream({
          start(c) { wctl = c; },
          write(chunk) { self_._send(T_DATA, id, chunk); },
          close() { self_._outgoing.delete(id); self_._send(T_FIN, id); },
          abort() { self_._outgoing.delete(id); try { self_._send(T_RESET, id); } catch {} },
        });
        this._outgoing.set(id, { error: (e) => { try { wctl.error(e); } catch {} } });
        this._send(T_OPEN, id);
        return Promise.resolve(stream);
      }

      close(info = {}) {
        if (this._done) return;
        try { this._ws.send(JSON.stringify({ t: 'close', closeCode: info.closeCode >>> 0, reason: info.reason || '' })); } catch {}
        this._finish({ closeCode: info.closeCode >>> 0, reason: info.reason || '' });
      }

      _teardown(err) {
        this._done = true;
        try { this._dgramCtl.close(); } catch {}
        try { err ? this._inCtl.error(err) : this._inCtl.close(); } catch {}
        for (const ctl of this._incoming.values()) try { err ? ctl.error(err) : ctl.close(); } catch {}
        this._incoming.clear();
        for (const out of this._outgoing.values()) out.error(err || new RelayWebTransportError('session closed'));
        this._outgoing.clear();
        try { this._ws.close(); } catch {}
      }

      _finish(info) {
        if (this._done) return;
        this._teardown(null);
        this._readyRej(new RelayWebTransportError('session closed before ready'));
        this._closedRes(info);
      }

      _fail(err) {
        if (this._done) return;
        this._teardown(err);
        this._readyRej(err);
        this._closedRej(err);
      }
    }

    globalThis.__rbxWtShim = true;
    globalThis.__rbxRelayWsUrl = wsUrl;
    globalThis.WebTransport = HolyWispRelayWebTransport;
    globalThis.WebTransportError = RelayWebTransportError;
    return HolyWispRelayWebTransport;
  }

  function bootWasmLoader(room, joinData, wsUrl) {
    installWtRelayShim(wsUrl);
    window.robloxWasmHostConfig = {
      server: 'prod',
      cdnBase: `${window.location.origin}/stomp/up/cdn/`,
      placeId: String(joinData.placeId || room.place || 'Baseplate'),
      roomId: room.id,
      wsRelayUrl: wsUrl,
      ticket: joinData.ticket || '',
    };
    window.__wasmDevSettings = {
      cdnProxy: { url: (u) => (typeof globalThis.__rbxUrlRewrite === 'function' ? globalThis.__rbxUrlRewrite(u) : u) },
    };
    if (!state.config.cdnReady || state.wasmLoaded) return;
    state.wasmLoaded = true;
    const s = document.createElement('script');
    s.src = '/stomp/up/cdn/WasmLoader.js';
    s.async = true;
    s.onerror = () => {
      state.wasmLoaded = false;
      setStatus('WasmLoader.js unavailable in cdn_dir; room relay remains active.');
    };
    document.head.appendChild(s);
  }

  // ---- Core data loaders -----------------------------------------------------------------------

  async function loadConfig() {
    try {
      const res = await fetch('/roblox-web/config', { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      if (!res.ok || !parsed.json) {
        showError('Config load failed', formatUpstreamError('/roblox-web/config', res, parsed));
        return;
      }
      state.config = Object.assign(state.config, parsed.json);
      if (els.vhostBadge) els.vhostBadge.textContent = state.config.frontendHost || window.location.host;
    } catch (err) {
      showError('Config request failed', String(err));
    }
  }

  function injectCdnPreloads() {
    if (!state.config.cdnReady || !document.head) return;
    const assets = [
      { href: '/stomp/up/clientsettingscdn/ClientSettings.json', as: 'fetch' },
      { href: '/stomp/up/cdn/WasmLoader.js', as: 'script' },
      { href: '/stomp/up/cdn/WasmPlayer.js', as: 'script' },
      { href: '/stomp/up/cdn/WebClient.wasm', as: 'fetch' },
    ];
    for (const item of assets) {
      if (document.head.querySelector(`link[rel="preload"][href="${item.href}"]`)) continue;
      const link = document.createElement('link');
      link.rel = 'preload';
      link.as = item.as;
      link.href = item.href;
      link.crossOrigin = 'anonymous';
      document.head.appendChild(link);
    }
  }

  async function checkStomp() {
    const endpoint = state.config.stompHealth || '/stomp/health';
    try {
      const res = await fetch(endpoint, { credentials: 'same-origin' });
      if (els.stompBadge) {
        els.stompBadge.textContent = res.ok ? 'STomp: online' : `STomp: ${res.status}`;
        els.stompBadge.className = res.ok ? 'pill pill-ok' : 'pill pill-muted';
      }
    } catch {
      if (els.stompBadge) {
        els.stompBadge.textContent = 'STomp: offline';
        els.stompBadge.className = 'pill pill-muted';
      }
    }
  }

  function updateAccountUi(acct) {
    state.account = acct || null;
    if (acct && (acct.username || acct.displayName)) {
      const name = acct.displayName || acct.username;
      els.accountState.textContent = name;
      els.signinBtn.hidden = true;
      els.refreshAcctBtn.hidden = false;
      els.logoutBtn.hidden = false;
      if (els.modalAccount) els.modalAccount.textContent = `Signed in as ${name}`;
      if (els.modalSigninBtn) els.modalSigninBtn.hidden = true;
    } else {
      els.accountState.textContent = 'Not signed in';
      els.signinBtn.hidden = false;
      els.refreshAcctBtn.hidden = true;
      els.logoutBtn.hidden = true;
      if (els.modalAccount) els.modalAccount.textContent = 'Account: not signed in';
      if (els.modalSigninBtn) els.modalSigninBtn.hidden = false;
    }
  }

  async function loadAccount() {
    const url = `${state.config.accountsApi}/session`;
    try {
      const res = await fetch(url, { credentials: 'same-origin' });
      if (res.status === 401 || res.status === 404) {
        updateAccountUi(null);
        return;
      }
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        updateAccountUi(null);
        return;
      }
      updateAccountUi(parsed.json);
    } catch {
      updateAccountUi(null);
    }
  }

  async function loadBalance() {
    const url = `${state.config.marketApi}/balances/me`;
    try {
      const res = await fetch(url, { credentials: 'same-origin' });
      if (!res.ok) {
        state.balanceUnits = 0;
        if (els.robuxPill) els.robuxPill.textContent = '0 R$';
        return;
      }
      const parsed = await readJsonOrText(res);
      const units = parsed.json && typeof parsed.json.balanceUnits === 'number'
        ? parsed.json.balanceUnits
        : (parsed.json && typeof parsed.json.balance === 'number' ? parsed.json.balance : 0);
      state.balanceUnits = units;
      if (els.robuxPill) els.robuxPill.textContent = `${units.toLocaleString()} R$`;
    } catch {
      if (els.robuxPill) els.robuxPill.textContent = '0 R$';
    }
  }

  async function loadFriends() {
    try {
      const res = await fetch(`${state.config.socialApi}/friends`, { credentials: 'same-origin' });
      if (!res.ok) {
        state.friends = [];
        return;
      }
      const parsed = await readJsonOrText(res);
      state.friends = (parsed.json && (parsed.json.friends || parsed.json.data)) || [];
      if (els.chatStatus) els.chatStatus.textContent = `${state.friends.length} friends`;
      renderChatThreads();
    } catch {
      state.friends = [];
    }
  }

  async function refreshRooms(placeFilter) {
    const base = state.config.roomsApi || '/rcc/rooms';
    const url = placeFilter ? `${base}?place=${encodeURIComponent(placeFilter)}` : base;
    try {
      const res = await fetch(url, { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      if (!res.ok || !parsed.json) return [];
      const rooms = Array.isArray(parsed.json.rooms) ? parsed.json.rooms : [];
      if (!placeFilter) state.rooms = rooms;
      return rooms;
    } catch {
      return [];
    }
  }

  async function fetchCatalogEntries(params = {}) {
    const qs = new URLSearchParams();
    if (params.sort) qs.set('sort', params.sort);
    if (params.tag) qs.set('tag', params.tag);
    if (params.limit) qs.set('limit', String(params.limit));
    if (params.cursor) qs.set('cursor', params.cursor);
    const url = `${state.config.catalogApi}${qs.toString() ? '?' + qs.toString() : ''}`;
    const res = await fetch(url, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    if (!res.ok || !parsed.json) {
      showError('Catalog fetch failed', formatUpstreamError(url, res, parsed));
      return { entries: [], nextCursor: null };
    }
    const entries = Array.isArray(parsed.json.entries)
      ? parsed.json.entries
      : (Array.isArray(parsed.json.items) ? parsed.json.items : []);
    return { entries, nextCursor: parsed.json.nextCursor || null };
  }

  // ---- Auth Modal (fixes P0 empty-body login POST) ---------------------------------------------

  function openAuthModal(mode) {
    state.authMode = mode === 'signup' ? 'signup' : 'signin';
    const isSignup = state.authMode === 'signup';
    els.authTitle.textContent = isSignup ? 'Sign Up for Roblox' : 'Sign In to Roblox';
    els.authSubmitBtn.textContent = isSignup ? 'Sign Up' : 'Sign In';
    els.authTabSignin.classList.toggle('active', !isSignup);
    els.authTabSignup.classList.toggle('active', isSignup);
    els.authDisplayWrap.hidden = !isSignup;
    els.authError.hidden = true;
    els.authModal.hidden = false;
    els.authAccount.focus();
  }

  function closeAuthModal() {
    els.authModal.hidden = true;
    els.authError.hidden = true;
  }

  async function handleAuthSubmit(ev) {
    ev.preventDefault();
    els.authError.hidden = true;
    const account = (els.authAccount.value || '').trim();
    const credential = els.authCredential.value || '';
    const displayName = (els.authDisplay.value || '').trim();
    if (!account || !credential) {
      els.authErrorDetail.textContent = 'Username and password are required.';
      els.authError.hidden = false;
      return;
    }
    const endpoint = state.authMode === 'signup'
      ? `${state.config.accountsApi}/signup`
      : `${state.config.accountsApi}/session`;
    const body = state.authMode === 'signup'
      ? { account, credential, displayName: displayName || account }
      : { account, credential };

    try {
      const res = await fetch(endpoint, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
      });
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        els.authErrorDetail.textContent = formatUpstreamError(endpoint, res, parsed);
        els.authError.hidden = false;
        return;
      }
      updateAccountUi(parsed.json);
      els.authCredential.value = '';
      closeAuthModal();
      setStatus(`Signed in as ${(parsed.json && (parsed.json.displayName || parsed.json.username)) || account}.`);
      await Promise.allSettled([loadBalance(), loadFriends()]);
      renderCurrentRoute();
    } catch (err) {
      els.authErrorDetail.textContent = String(err);
      els.authError.hidden = false;
    }
  }

  async function postAccountSimple(subpath, label) {
    clearError();
    const url = `${state.config.accountsApi}/${subpath}`;
    try {
      const res = await fetch(url, { method: 'POST', credentials: 'same-origin' });
      if (res.status === 204) {
        updateAccountUi(null);
        state.balanceUnits = 0;
        if (els.robuxPill) els.robuxPill.textContent = '0 R$';
        setStatus(`${label} succeeded.`);
        renderCurrentRoute();
        return;
      }
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        showError(`${label} failed`, formatUpstreamError(url, res, parsed));
        return;
      }
      updateAccountUi(parsed.json);
      setStatus(`${label} succeeded.`);
    } catch (err) {
      showError(`${label} request failed`, String(err));
    }
  }

  // ---- Play Roblox Modal & Room Session --------------------------------------------------------

  function populateModalRooms(placeId, rooms) {
    els.modalRoomSelect.textContent = '';
    const createOpt = el('option', { value: '__new__' }, `Create new room for ${placeId}`);
    els.modalRoomSelect.appendChild(createOpt);
    for (const room of rooms) {
      const opt = el(
        'option',
        { value: room.id },
        `${room.title || room.place || room.id} (${room.state || 'live'}, ${room.players || 0}/${room.maxPlayers || 12})`
      );
      if (room.place === placeId || String(room.placeId || '') === String(placeId)) opt.selected = true;
      els.modalRoomSelect.appendChild(opt);
    }
  }

  function closePlayModal() {
    els.playModal.hidden = true;
    els.modalError.hidden = true;
  }

  function resolveRccPlaceName(rawPlace, placeId) {
    const candidate = String(rawPlace || '').trim();
    if (candidate && !/^\d+$/.test(candidate)) return candidate;
    const pid = String(placeId || '').trim();
    if (pid && !/^\d+$/.test(pid)) return pid;
    return 'baseplate';
  }

  async function openPlayModal(detail) {
    const placeId = String((detail && detail.placeId) || '').trim();
    const place = resolveRccPlaceName(detail && (detail.place || detail.placeFile), placeId);
    const title = String((detail && detail.title) || (placeId ? `Place ${placeId}` : place));
    state.modalTarget = { placeId: placeId || place, place, title };
    els.modalTitle.textContent = `Play Roblox: ${title}`;
    els.modalPlaceId.textContent = `Place: ${place}${placeId && placeId !== place ? ` (ID ${placeId})` : ''}`;
    const hasWt = typeof globalThis.WebTransport === 'function' && window.isSecureContext;
    els.modalTransport.textContent = hasWt
      ? 'Transport: holyWisp WebTransport (wt-shim WS fallback)'
      : 'Transport: holyWisp WebSocket (wt-shim)';
    els.modalError.hidden = true;
    if (els.modalAccessCode) els.modalAccessCode.value = (detail && detail.accessCode) || '';
    populateModalRooms(place, state.rooms);
    els.playModal.hidden = false;
    const latest = await refreshRooms(place);
    populateModalRooms(place, latest.length ? latest : state.rooms);
  }

  globalThis.__rbxOpenPlayModal = openPlayModal;
  window.addEventListener('rbx:open-play-modal', (ev) => openPlayModal(ev.detail || {}));

  function closeSession() {
    if (state.activeWt) {
      try { state.activeWt.close(); } catch {}
      state.activeWt = null;
    }
    if (state.activeWs) {
      try { state.activeWs.close(1000, 'user leave'); } catch {}
      state.activeWs = null;
    }
    state.activeRoomId = null;
    els.canvasStage.hidden = true;
    els.loadingOverlay.hidden = false;
    setStatus('Left game session.');
  }

  function drawCanvasBanner(text) {
    const ctx = els.canvas && els.canvas.getContext ? els.canvas.getContext('2d') : null;
    if (!ctx) return;
    ctx.fillStyle = '#0b0f14';
    ctx.fillRect(0, 0, els.canvas.width, els.canvas.height);
    ctx.fillStyle = '#e6edf3';
    ctx.font = '20px system-ui, sans-serif';
    ctx.fillText(text, 32, 48);
  }

  async function createRoom(place, title, isPrivate) {
    const url = state.config.roomsApi || '/rcc/rooms';
    const payload = { place: resolveRccPlaceName(place, '') };
    if (title) payload.title = title;
    if (isPrivate) payload.isPrivate = true;
    const res = await fetch(url, {
      method: 'POST',
      credentials: 'same-origin',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    });
    const parsed = await readJsonOrText(res);
    if (!res.ok || !parsed.json) {
      showError('Create room failed', formatUpstreamError(url, res, parsed));
      return null;
    }
    await refreshRooms();
    return parsed.json;
  }

  async function joinRoom(room, accessCode) {
    clearError();
    const joinUrl = room.join || `${state.config.roomsApi}/${encodeURIComponent(room.id)}/join`;
    setStatus(`Requesting join ticket from ${joinUrl}...`);

    let joinData;
    try {
      const payload = { place: room.place || 'Baseplate' };
      if (accessCode) payload.accessCode = accessCode;
      const res = await fetch(joinUrl, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(payload),
      });
      const parsed = await readJsonOrText(res);
      if (!res.ok || !parsed.json) {
        showError('Join failed', formatUpstreamError(joinUrl, res, parsed));
        return;
      }
      joinData = parsed.json;
    } catch (err) {
      showError('Join request failed', `${joinUrl}: ${String(err)}`);
      return;
    }

    // Track Continue Playing locally
    const pid = String(joinData.placeId || room.place || room.id);
    if (!state.continuePlaces.includes(pid)) state.continuePlaces.unshift(pid);
    if (state.continuePlaces.length > 12) state.continuePlaces.pop();

    const wsPath = joinData.ws || joinData.joinUrl || room.ws || `${state.config.roomsApi}/${encodeURIComponent(room.id)}/ws`;
    if (typeof wsPath !== 'string' || !wsPath.startsWith('/') || wsPath.startsWith('//')) {
      showError('Rejected off-origin WebSocket URL', `join response returned non-relative ws path: ${String(wsPath)}`);
      return;
    }

    const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = `${proto}//${window.location.host}${wsPath}`;

    state.activeRoomId = room.id;
    els.sessionTitle.textContent = room.title || room.place || `Room ${room.id}`;
    els.sessionMeta.textContent = `room=${room.id} place=${pid}`;
    els.canvasStage.hidden = false;
    els.loadingOverlay.hidden = false;
    els.canvasStatus.textContent = 'Initializing WasmLoader + wt-shim...';
    drawCanvasBanner(`Joining ${room.place || room.id}...`);

    // Boot WasmLoader + install wt-shim WebTransport bridge bound to same-origin wsUrl
    bootWasmLoader(room, joinData, wsUrl);

    try {
      const wt = new globalThis.WebTransport(wsUrl);
      state.activeWt = wt;
      await wt.ready;
      els.loadingOverlay.hidden = true;
      setStatus(`Connected to room ${room.id} via holyWisp wt-shim (maxDatagramSize=${wt.datagrams.maxDatagramSize}).`);
      drawCanvasBanner(`Connected to ${room.place || room.id} (ready)`);
    } catch (err) {
      showError('Room relay failed', String(err));
      els.canvasStatus.textContent = String(err);
    }
  }

  async function handleModalPlay() {
    els.modalError.hidden = true;
    const selected = els.modalRoomSelect.value;
    const accessCode = (els.modalAccessCode && els.modalAccessCode.value.trim()) || '';
    let targetRoom = state.rooms.find((r) => r.id === selected);
    if (!targetRoom) {
      targetRoom = await createRoom(state.modalTarget.place || state.modalTarget.placeId, state.modalTarget.title, false);
      if (!targetRoom) {
        els.modalErrorDetail.textContent = els.errorDetail.textContent || 'Failed to create room';
        els.modalError.hidden = false;
        return;
      }
    }
    closePlayModal();
    await joinRoom(targetRoom, accessCode);
  }

  // ---- Shared Experience Card Component --------------------------------------------------------

  function buildExperienceCard(entry) {
    const pid = entry.placeId || entry.id || 'Baseplate';
    const card = el('article', { className: 'exp-card', 'data-place-id': pid });

    if (entry.thumbnail) {
      const img = el('img', { className: 'exp-thumb', src: entry.thumbnail, alt: entry.title || `Place ${pid}`, loading: 'lazy' });
      card.appendChild(img);
    } else {
      card.appendChild(el('div', { className: 'exp-thumb' }, entry.title || `Place ${pid}`));
    }

    const body = el('div', { className: 'exp-body' });
    body.appendChild(el('div', { className: 'exp-title' }, entry.title || `Place ${pid}`));

    const up = Number(entry.upvotes || 0);
    const down = Number(entry.downvotes || 0);
    const total = up + down;
    const pct = total > 0 ? Math.round((up * 100) / total) : 0;

    const meta = el('div', { className: 'exp-meta' });
    meta.appendChild(el('span', null, `${entry.activePlayers || 0} playing`));
    meta.appendChild(el('span', null, total > 0 ? `${pct}%` : (entry.genre || 'All')));
    body.appendChild(meta);

    const bar = el('div', { className: 'like-bar' });
    const fill = el('div', { className: 'like-bar-fill' });
    fill.style.width = `${pct}%`;
    bar.appendChild(fill);
    body.appendChild(bar);

    card.appendChild(body);
    card.addEventListener('click', () => navigate(`/games/${encodeURIComponent(pid)}`));
    return card;
  }

  function buildShelfSection(title, entries, emptyText) {
    const sec = el('section', { className: 'card' });
    sec.appendChild(el('h2', null, title));
    if (!entries || entries.length === 0) {
      sec.appendChild(el('p', { className: 'empty-msg' }, emptyText || 'No experiences found.'));
      return sec;
    }
    const grid = el('div', { className: 'shelf-grid' });
    for (const entry of entries) grid.appendChild(buildExperienceCard(entry));
    sec.appendChild(grid);
    return sec;
  }

  // ---- View: /home -----------------------------------------------------------------------------

  async function renderHomeView() {
    els.viewRoot.textContent = '';
    const greeting = state.account ? `Home — ${state.account.displayName || state.account.username}` : 'Home';
    const header = el('section', { className: 'card' });
    const headRow = el('div', { className: 'card-head' });
    headRow.appendChild(el('h1', null, greeting));
    const quickPlay = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Play Baseplate');
    quickPlay.addEventListener('click', () => openPlayModal({ placeId: 'Baseplate', title: 'Baseplate' }));
    headRow.appendChild(quickPlay);
    header.appendChild(headRow);

    // Friends strip
    const friendsWrap = el('div', { className: 'friends-strip' });
    if (state.friends.length === 0) {
      friendsWrap.appendChild(el('p', { className: 'empty-msg' }, 'No friends online yet.'));
    } else {
      for (const f of state.friends.slice(0, 12)) {
        const chip = el('div', { className: 'friend-chip' });
        const name = f.displayName || f.username || `User ${f.accountId || ''}`;
        chip.appendChild(el('div', { className: 'avatar-circle' }, name.slice(0, 2).toUpperCase()));
        chip.appendChild(el('span', null, name));
        friendsWrap.appendChild(chip);
      }
    }
    header.appendChild(friendsWrap);
    els.viewRoot.appendChild(header);

    const [curated, popular] = await Promise.all([
      fetchCatalogEntries({ sort: 'curated', limit: 12 }),
      fetchCatalogEntries({ sort: 'popular', limit: 12 }),
    ]);
    state.catalog = curated.entries;

    const contEntries = state.continuePlaces
      .map((pid) => curated.entries.find((e) => String(e.placeId) === String(pid)) || { placeId: pid, title: `Place ${pid}` });
    if (contEntries.length > 0) {
      els.viewRoot.appendChild(buildShelfSection('Continue', contEntries, ''));
    }
    els.viewRoot.appendChild(buildShelfSection('Recommended For You', curated.entries, 'No catalog entries yet.'));
    els.viewRoot.appendChild(buildShelfSection('Popular Experiences', popular.entries, 'No popular entries yet.'));
  }

  // ---- View: /charts & /discover ---------------------------------------------------------------

  async function renderChartsView(initialQuery) {
    els.viewRoot.textContent = '';
    let activeSort = 'popular';
    let nextCursor = null;

    const card = el('section', { className: 'card' });
    const head = el('div', { className: 'card-head' });
    head.appendChild(el('h1', null, initialQuery ? `Search: "${initialQuery}"` : 'Charts'));
    card.appendChild(head);

    const tabs = el('div', { className: 'tabs' });
    const sortDefs = [
      { id: 'popular', label: 'Top Playing Now' },
      { id: 'curated', label: 'Top Trending' },
      { id: 'top_rated', label: 'Up-and-Coming' },
      { id: 'updated', label: 'Recently Updated' },
    ];
    const gridWrap = el('div', { className: 'shelf-grid' });
    const loadMoreBtn = el('button', { type: 'button', className: 'btn btn-secondary', hidden: true }, 'Load More');

    async function load(append) {
      if (initialQuery) {
        const url = `/roblox/catalog/search?q=${encodeURIComponent(initialQuery)}&sort=${encodeURIComponent(activeSort)}&limit=24`;
        const res = await fetch(url, { credentials: 'same-origin' });
        const parsed = await readJsonOrText(res);
        const list = (parsed.json && (parsed.json.entries || parsed.json.items)) || [];
        gridWrap.textContent = '';
        for (const item of list) gridWrap.appendChild(buildExperienceCard(item));
        if (list.length === 0) gridWrap.appendChild(el('p', { className: 'empty-msg' }, 'No matching experiences.'));
        loadMoreBtn.hidden = true;
        return;
      }
      const data = await fetchCatalogEntries({ sort: activeSort, limit: 18, cursor: append ? nextCursor : null });
      if (!append) gridWrap.textContent = '';
      for (const item of data.entries) gridWrap.appendChild(buildExperienceCard(item));
      if (!append && data.entries.length === 0) {
        gridWrap.appendChild(el('p', { className: 'empty-msg' }, 'No experiences in this chart.'));
      }
      nextCursor = data.nextCursor;
      loadMoreBtn.hidden = !nextCursor;
    }

    for (const def of sortDefs) {
      const b = el('button', { type: 'button', className: `tab-btn${def.id === activeSort ? ' active' : ''}` }, def.label);
      b.addEventListener('click', () => {
        activeSort = def.id;
        for (const child of tabs.children) child.classList.remove('active');
        b.classList.add('active');
        load(false);
      });
      tabs.appendChild(b);
    }

    loadMoreBtn.addEventListener('click', () => load(true));
    card.appendChild(tabs);
    card.appendChild(gridWrap);
    card.appendChild(el('div', { className: 'actions', style: 'margin-top:12px' })).appendChild(loadMoreBtn);
    els.viewRoot.appendChild(card);
    await load(false);
  }

  // ---- View: /games/<placeId> ------------------------------------------------------------------

  async function renderGameDetailView(placeId) {
    els.viewRoot.textContent = '';
    const pid = decodeURIComponent(placeId || 'Baseplate');
    let entry = { placeId: pid, title: `Place ${pid}`, description: '', genre: 'All', upvotes: 0, downvotes: 0, favoritesCount: 0, visits: 0, activePlayers: 0 };

    try {
      const res = await fetch(`${state.config.catalogApi}/${encodeURIComponent(pid)}`, { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      if (res.ok && parsed.json) entry = Object.assign(entry, parsed.json);
    } catch {
      // keep fallback entry so local RCC Baseplate still renders
    }

    const hero = el('section', { className: 'card' });
    const grid = el('div', { className: 'hero-grid' });

    const mediaCol = el('div', null);
    const mediaSlides = Array.isArray(entry.media) && entry.media.length > 0
      ? entry.media
      : (entry.thumbnail ? [entry.thumbnail] : []);
    let heroEl;
    if (mediaSlides.length > 0) {
      heroEl = el('img', { className: 'hero-thumb', src: mediaSlides[0], alt: entry.title });
    } else {
      heroEl = el('div', { className: 'hero-thumb' }, entry.title);
    }
    mediaCol.appendChild(heroEl);
    if (mediaSlides.length > 1) {
      const strip = el('div', { className: 'carousel-strip' });
      mediaSlides.forEach((src, i) => {
        const th = el('img', { className: `carousel-thumb${i === 0 ? ' active' : ''}`, src, alt: `Slide ${i + 1}` });
        th.addEventListener('click', () => {
          heroEl.setAttribute('src', src);
          for (const c of strip.children) c.classList.remove('active');
          th.classList.add('active');
        });
        strip.appendChild(th);
      });
      mediaCol.appendChild(strip);
    }
    grid.appendChild(mediaCol);

    const right = el('div', null);
    right.appendChild(el('h1', null, entry.title));
    const authorName = (entry.author && entry.author.username) || 'Creator';
    right.appendChild(el('p', { className: 'meta', style: 'margin-bottom:14px' }, `By ${authorName} | Place ID ${entry.placeId}`));

    const actions = el('div', { className: 'actions', style: 'margin-bottom:12px' });
    const playBtn = el('button', { type: 'button', className: 'btn btn-play' }, 'Play');
    playBtn.addEventListener('click', () => openPlayModal({ placeId: String(entry.placeId), place: entry.placeFile || entry.place || 'baseplate', title: entry.title }));
    actions.appendChild(playBtn);

    const voteCall = async (vote) => {
      const url = `${state.config.catalogApi}/${encodeURIComponent(pid)}/vote`;
      const res = await fetch(url, {
        method: 'PUT',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ vote }),
      });
      if (!res.ok) {
        const parsed = await readJsonOrText(res);
        showError('Vote failed', formatUpstreamError(url, res, parsed));
        return;
      }
      renderGameDetailView(pid);
    };

    const likeBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, `Like (${entry.upvotes || 0})`);
    likeBtn.addEventListener('click', () => voteCall(1));
    const dislikeBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, `Dislike (${entry.downvotes || 0})`);
    dislikeBtn.addEventListener('click', () => voteCall(-1));
    const favBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, `Favorite (${entry.favoritesCount || 0})`);
    favBtn.addEventListener('click', async () => {
      const url = `${state.config.catalogApi}/${encodeURIComponent(pid)}/favorite`;
      const res = await fetch(url, { method: 'POST', credentials: 'same-origin' });
      if (!res.ok) {
        const parsed = await readJsonOrText(res);
        showError('Favorite failed', formatUpstreamError(url, res, parsed));
        return;
      }
      renderGameDetailView(pid);
    });

    const followBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Follow');
    followBtn.addEventListener('click', async () => {
      const url = `${state.config.catalogApi}/${encodeURIComponent(pid)}/follow`;
      const res = await fetch(url, { method: 'POST', credentials: 'same-origin' });
      if (!res.ok) {
        showError('Follow experience failed', formatUpstreamError(url, res, await readJsonOrText(res)));
        return;
      }
      followBtn.textContent = 'Following';
      setStatus(`Following experience ${entry.title}.`);
    });

    actions.appendChild(likeBtn);
    actions.appendChild(dislikeBtn);
    actions.appendChild(favBtn);
    actions.appendChild(followBtn);
    right.appendChild(actions);
    grid.appendChild(right);
    hero.appendChild(grid);

    const stats = el('div', { className: 'stats-strip' });
    const statItems = [
      ['Active', entry.activePlayers || 0],
      ['Favorites', entry.favoritesCount || 0],
      ['Visits', entry.visits || 0],
      ['Genre', entry.genre || 'All'],
      ['Server Size', entry.maxPlayers || 12],
    ];
    for (const [k, v] of statItems) {
      const box = el('div', { className: 'stat-box' });
      box.appendChild(el('span', { className: 'stat-label' }, k));
      box.appendChild(el('span', { className: 'stat-val' }, v));
      stats.appendChild(box);
    }
    hero.appendChild(stats);
    els.viewRoot.appendChild(hero);

    // About / Store / Servers tabs
    const tabsCard = el('section', { className: 'card' });
    const tabBar = el('div', { className: 'tabs' });
    const tabBody = el('div', null);

    const renderAbout = async () => {
      tabBody.textContent = '';
      tabBody.appendChild(el('p', { style: 'margin-bottom:12px' }, entry.description || 'No description provided for this experience.'));

      // Badges from GET /roblox/catalog/entries/<id>/badges
      const bRes = await fetch(`${state.config.catalogApi}/${encodeURIComponent(pid)}/badges`, { credentials: 'same-origin' });
      const bParsed = await readJsonOrText(bRes);
      const badges = (bRes.ok && bParsed.json && (bParsed.json.data || bParsed.json.badges)) || [];
      tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:10px 0 8px' }, `Badges (${badges.length})`));
      if (badges.length === 0) {
        tabBody.appendChild(el('p', { className: 'empty-msg' }, 'No badges published for this experience yet.'));
      } else {
        const bList = el('div', { className: 'rooms-list' });
        for (const b of badges) {
          const row = el('div', { className: 'room-row' });
          const info = el('div', null);
          info.appendChild(el('strong', null, b.name || `Badge #${b.id}`));
          info.appendChild(el('div', { className: 'meta' }, `${b.description || ''} | awarded=${b.awardedCount || 0}`));
          row.appendChild(info);
          bList.appendChild(row);
        }
        tabBody.appendChild(bList);
      }

      // Virtual Events via STomp virtual-events/v1
      try {
        const veRes = await fetch(`/stomp/up/api/virtual-events/v1/universes/${encodeURIComponent(entry.universeId || pid)}/virtual-events`, { credentials: 'same-origin' });
        const veParsed = await readJsonOrText(veRes);
        const events = (veRes.ok && veParsed.json && (veParsed.json.data || veParsed.json.events)) || [];
        if (events.length > 0) {
          tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:14px 0 8px' }, `Virtual Events (${events.length})`));
          const vl = el('div', { className: 'rooms-list' });
          for (const ev of events.slice(0, 5)) {
            const row = el('div', { className: 'room-row' });
            row.appendChild(el('strong', null, ev.title || `Event #${ev.id}`));
            row.appendChild(el('span', { className: 'meta' }, ev.eventStatus || 'active'));
            vl.appendChild(row);
          }
          tabBody.appendChild(vl);
        }
      } catch {
        // virtual-events optional when offline
      }

      // Recommendations from GET /roblox/catalog/entries/<id>/recommendations
      const rRes = await fetch(`${state.config.catalogApi}/${encodeURIComponent(pid)}/recommendations`, { credentials: 'same-origin' });
      const rParsed = await readJsonOrText(rRes);
      const recs = (rRes.ok && rParsed.json && (rParsed.json.entries || rParsed.json.recommendations || rParsed.json.games)) || [];
      if (recs.length > 0) {
        tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:14px 0 8px' }, 'Recommended Experiences'));
        const rGrid = el('div', { className: 'shelf-grid' });
        for (const rec of recs.slice(0, 6)) rGrid.appendChild(buildExperienceCard(rec));
        tabBody.appendChild(rGrid);
      }
    };

    const renderStore = async () => {
      tabBody.textContent = '';
      tabBody.appendChild(el('p', { className: 'meta' }, 'Loading passes, dev products, and store items...'));
      const [pRes, dRes, lRes] = await Promise.all([
        fetch(`${state.config.catalogApi}/${encodeURIComponent(pid)}/passes`, { credentials: 'same-origin' }),
        fetch(`${state.config.catalogApi}/${encodeURIComponent(pid)}/dev-products`, { credentials: 'same-origin' }),
        fetch(`${state.config.marketApi}/listings?place_id=${encodeURIComponent(pid)}`, { credentials: 'same-origin' }),
      ]);
      const [pParsed, dParsed, lParsed] = await Promise.all([readJsonOrText(pRes), readJsonOrText(dRes), readJsonOrText(lRes)]);
      tabBody.textContent = '';

      const passes = (pRes.ok && pParsed.json && (pParsed.json.passes || pParsed.json.data)) || [];
      const devProds = (dRes.ok && dParsed.json && (dParsed.json.devProducts || dParsed.json.products || dParsed.json.data)) || [];
      const listings = (lRes.ok && lParsed.json && (lParsed.json.listings || lParsed.json.items)) || [];

      tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:0 0 8px' }, `Passes (${passes.length})`));
      if (passes.length === 0) {
        tabBody.appendChild(el('p', { className: 'empty-msg', style: 'margin-bottom:10px' }, 'No passes listed.'));
      } else {
        const g = el('div', { className: 'shelf-grid', style: 'margin-bottom:12px' });
        for (const ps of passes) {
          const c = el('article', { className: 'exp-card' });
          c.appendChild(el('div', { className: 'exp-thumb' }, 'Pass'));
          const bd = el('div', { className: 'exp-body' });
          bd.appendChild(el('div', { className: 'exp-title' }, ps.name || ps.title || `Pass #${ps.id}`));
          bd.appendChild(el('div', { className: 'meta' }, `${ps.priceUnits ?? ps.price ?? 0} R$`));
          c.appendChild(bd);
          g.appendChild(c);
        }
        tabBody.appendChild(g);
      }

      tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Developer Products (${devProds.length})`));
      if (devProds.length === 0) {
        tabBody.appendChild(el('p', { className: 'empty-msg', style: 'margin-bottom:10px' }, 'No developer products listed.'));
      } else {
        const g = el('div', { className: 'shelf-grid', style: 'margin-bottom:12px' });
        for (const dp of devProds) {
          const c = el('article', { className: 'exp-card' });
          c.appendChild(el('div', { className: 'exp-thumb' }, 'Dev Product'));
          const bd = el('div', { className: 'exp-body' });
          bd.appendChild(el('div', { className: 'exp-title' }, dp.name || dp.title || `Product #${dp.id}`));
          bd.appendChild(el('div', { className: 'meta' }, `${dp.priceUnits ?? dp.price ?? 0} R$`));
          c.appendChild(bd);
          g.appendChild(c);
        }
        tabBody.appendChild(g);
      }

      tabBody.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Marketplace Listings (${listings.length})`));
      if (listings.length === 0) {
        tabBody.appendChild(el('p', { className: 'empty-msg' }, 'No marketplace listings for this place.'));
      } else {
        const gridEl = el('div', { className: 'shelf-grid' });
        for (const item of listings) gridEl.appendChild(buildMarketCard(item));
        tabBody.appendChild(gridEl);
      }
    };

    const renderServers = async () => {
      tabBody.textContent = '';
      const ctrl = el('div', { className: 'actions', style: 'margin-bottom:10px' });
      const refBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Refresh Servers');
      refBtn.addEventListener('click', renderServers);
      const privBtn = el('button', { type: 'button', className: 'btn btn-primary btn-sm' }, 'Create Private Server');
      privBtn.addEventListener('click', async () => {
        const created = await createRoom(entry.placeFile || entry.place || 'baseplate', `${entry.title} (Private)`, true);
        if (created) {
          setStatus(`Created private server ${created.id}${created.accessCode ? ` (accessCode=${created.accessCode})` : ''}.`);
          renderServers();
        }
      });
      ctrl.appendChild(refBtn);
      ctrl.appendChild(privBtn);
      tabBody.appendChild(ctrl);

      const rooms = await refreshRooms(String(entry.placeId));
      const listEl = el('div', { className: 'rooms-list' });
      if (rooms.length === 0) {
        listEl.appendChild(el('p', { className: 'empty-msg' }, 'No active servers for this place. Click Play to start one.'));
      } else {
        for (const r of rooms) {
          const row = el('div', { className: 'room-row' });
          const info = el('div', null);
          info.appendChild(el('strong', null, r.title || r.id));
          info.appendChild(el('div', { className: 'meta' }, `players=${r.players || 0}/${r.maxPlayers || 12} | state=${r.state || 'live'}${r.isPrivate ? ' | PRIVATE' : ''}`));
          const jbtn = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Join');
          jbtn.addEventListener('click', () => joinRoom(r, r.accessCode || ''));
          row.appendChild(info);
          row.appendChild(jbtn);
          listEl.appendChild(row);
        }
      }
      tabBody.appendChild(listEl);
    };

    const defs = [
      ['About', renderAbout],
      ['Store', renderStore],
      ['Servers', renderServers],
    ];
    defs.forEach(([label, fn], idx) => {
      const b = el('button', { type: 'button', className: `tab-btn${idx === 0 ? ' active' : ''}` }, label);
      b.addEventListener('click', () => {
        for (const c of tabBar.children) c.classList.remove('active');
        b.classList.add('active');
        fn();
      });
      tabBar.appendChild(b);
    });
    tabsCard.appendChild(tabBar);
    tabsCard.appendChild(tabBody);
    els.viewRoot.appendChild(tabsCard);
    renderAbout();
  }

  // ---- View: /catalog (Marketplace), /inventory, /transactions ---------------------------------

  function buildMarketCard(listing) {
    const card = el('article', { className: 'exp-card' });
    card.appendChild(el('div', { className: 'exp-thumb' }, listing.itemType || listing.category || 'Item'));
    const body = el('div', { className: 'exp-body' });
    body.appendChild(el('div', { className: 'exp-title' }, listing.title || listing.itemName || `Listing #${listing.id}`));
    body.appendChild(el('div', { className: 'meta' }, `${listing.priceUnits ?? listing.price ?? 0} R$`));
    const buyBtn = el('button', { type: 'button', className: 'btn btn-primary btn-sm' }, 'Buy');
    buyBtn.addEventListener('click', async (ev) => {
      ev.stopPropagation();
      const url = `${state.config.marketApi}/trades`;
      const res = await fetch(url, {
        method: 'POST',
        credentials: 'same-origin',
        headers: {
          'Content-Type': 'application/json',
          'Idempotency-Key': newIdempotencyKey(),
        },
        body: JSON.stringify({ listingId: listing.id }),
      });
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        showError('Purchase failed', formatUpstreamError(url, res, parsed));
        return;
      }
      setStatus(`Purchased listing #${listing.id}.`);
      await loadBalance();
    });
    const resellersBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Resellers');
    resellersBtn.addEventListener('click', async (ev) => {
      ev.stopPropagation();
      const key = listing.itemKey || listing.item_key || `${listing.itemType || 'item'}:${listing.itemId || listing.id}`;
      const rUrl = `${state.config.marketApi}/items/${encodeURIComponent(key)}/resellers`;
      const rRes = await fetch(rUrl, { credentials: 'same-origin' });
      const rParsed = await readJsonOrText(rRes);
      if (!rRes.ok) {
        showError('Resellers lookup failed', formatUpstreamError(rUrl, rRes, rParsed));
        return;
      }
      const list = (rParsed.json && (rParsed.json.resellers || rParsed.json.listings)) || [];
      setStatus(`Resellers for ${key}: ${list.length} active listing(s).`);
    });
    const tryOnBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Try On');
    tryOnBtn.addEventListener('click', async (ev) => {
      ev.stopPropagation();
      const key = listing.itemKey || listing.item_key || `${listing.itemType || 'item'}:${listing.itemId || listing.id}`;
      const tUrl = `${state.config.marketApi}/items/${encodeURIComponent(key)}/try-on`;
      const tRes = await fetch(tUrl, { credentials: 'same-origin' });
      const tParsed = await readJsonOrText(tRes);
      if (!tRes.ok) {
        showError('Try On preview failed', formatUpstreamError(tUrl, tRes, tParsed));
        return;
      }
      openTryOnPreview(listing, (tParsed.json && tParsed.json.avatar) || tParsed.json || {});
      setStatus(`Try On preview loaded for ${listing.title || key}.`);
    });
    const actRow = el('div', { className: 'actions' });
    actRow.appendChild(buyBtn);
    actRow.appendChild(tryOnBtn);
    actRow.appendChild(resellersBtn);
    body.appendChild(actRow);
    card.appendChild(body);
    return card;
  }

  async function renderMarketplaceView(initialQuery) {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Marketplace'));
    const qs = initialQuery ? `?q=${encodeURIComponent(initialQuery)}` : '';
    const url = `${state.config.marketApi}/listings${qs}`;
    const res = await fetch(url, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    if (!res.ok) {
      showError('Marketplace load failed', formatUpstreamError(url, res, parsed));
      els.viewRoot.appendChild(card);
      return;
    }
    const items = (parsed.json && (parsed.json.listings || parsed.json.items)) || [];
    if (items.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'No active marketplace listings.'));
    } else {
      const grid = el('div', { className: 'shelf-grid' });
      for (const item of items) grid.appendChild(buildMarketCard(item));
      card.appendChild(grid);
    }
    els.viewRoot.appendChild(card);
  }

  async function renderInventoryView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Inventory'));
    const url = `${state.config.marketApi}/ownership/me`;
    const res = await fetch(url, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    if (!res.ok) {
      card.appendChild(el('p', { className: 'empty-msg' }, res.status === 401 ? 'Sign in to view your inventory.' : formatUpstreamError(url, res, parsed)));
      els.viewRoot.appendChild(card);
      return;
    }
    const items = (parsed.json && (parsed.json.items || parsed.json.ownership)) || [];
    if (items.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'No owned items yet.'));
    } else {
      const tbl = el('table', { className: 'data-table' });
      tbl.innerHTML = '<thead><tr><th>Item</th><th>Type</th><th>Place ID</th><th>Acquired</th></tr></thead>';
      const tb = el('tbody');
      for (const it of items) {
        const tr = el('tr');
        tr.appendChild(el('td', null, it.title || it.itemName || it.itemId || '-'));
        tr.appendChild(el('td', null, it.itemType || '-'));
        tr.appendChild(el('td', null, it.placeId || '-'));
        tr.appendChild(el('td', null, it.acquiredAt || it.createdAt || '-'));
        tb.appendChild(tr);
      }
      tbl.appendChild(tb);
      card.appendChild(tbl);
    }
    els.viewRoot.appendChild(card);
  }

  async function renderTransactionsView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'My Transactions'));
    await loadBalance();
    card.appendChild(el('p', { style: 'font-weight:700;margin-bottom:12px' }, `Current Balance: ${state.balanceUnits.toLocaleString()} R$`));

    const url = `${state.config.marketApi}/transactions?limit=50`;
    const res = await fetch(url, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    const rows = (res.ok && parsed.json && (parsed.json.transactions || parsed.json.entries)) || [];
    if (rows.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, res.status === 401 ? 'Sign in to view your ledger.' : 'No ledger entries recorded yet.'));
    } else {
      const tbl = el('table', { className: 'data-table' });
      tbl.innerHTML = '<thead><tr><th>ID</th><th>Type</th><th>Delta</th><th>Created</th></tr></thead>';
      const tb = el('tbody');
      for (const r of rows) {
        const tr = el('tr');
        tr.appendChild(el('td', null, r.id || '-'));
        tr.appendChild(el('td', null, r.entryType || r.type || '-'));
        tr.appendChild(el('td', null, `${r.deltaUnits ?? r.amount ?? 0} R$`));
        tr.appendChild(el('td', null, r.createdAt || '-'));
        tb.appendChild(tr);
      }
      tbl.appendChild(tb);
      card.appendChild(tbl);
    }
    els.viewRoot.appendChild(card);
  }

  // ---- Wave-2 Views: Trades, Friends, Profile, Settings, Avatar, Messages, Groups, Create ------

  async function renderTradesView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Trades'));

    let activeTab = 'inbound';
    const tabs = el('div', { className: 'tabs' });
    const listWrap = el('div', { className: 'rooms-list' });

    async function loadTab(tab) {
      activeTab = tab;
      listWrap.textContent = '';
      const url = `${state.config.marketApi}/trade-offers?tab=${encodeURIComponent(tab)}`;
      const res = await fetch(url, { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        listWrap.appendChild(el('p', { className: 'empty-msg' }, res.status === 401 ? 'Sign in to view trades.' : formatUpstreamError(url, res, parsed)));
        return;
      }
      const offers = (parsed.json && (parsed.json.offers || parsed.json.tradeOffers || parsed.json.data)) || [];
      if (offers.length === 0) {
        listWrap.appendChild(el('p', { className: 'empty-msg' }, `No ${tab} trade offers.`));
        return;
      }
      for (const o of offers) {
        const row = el('div', { className: 'room-row' });
        const info = el('div', null);
        info.appendChild(el('strong', null, `Offer #${o.id} (${o.status || tab})`));
        info.appendChild(el('div', { className: 'meta' }, `Robux delta: ${o.offerRobux || 0} R$ | Partner: ${o.counterpartyAccountId || o.recipientAccountId || '-'}`));
        row.appendChild(info);
        if (tab === 'inbound' && (!o.status || o.status === 'pending')) {
          const acts = el('div', { className: 'actions' });
          for (const act of ['accept', 'decline']) {
            const b = el('button', { type: 'button', className: act === 'accept' ? 'btn btn-play btn-sm' : 'btn btn-secondary btn-sm' }, act === 'accept' ? 'Accept' : 'Decline');
            b.addEventListener('click', async () => {
              const aUrl = `${state.config.marketApi}/trade-offers/${encodeURIComponent(o.id)}/${act}`;
              const aRes = await fetch(aUrl, { method: 'POST', credentials: 'same-origin', headers: { 'Idempotency-Key': newIdempotencyKey() } });
              if (!aRes.ok) {
                showError(`Trade ${act} failed`, formatUpstreamError(aUrl, aRes, await readJsonOrText(aRes)));
                return;
              }
              setStatus(`Trade #${o.id} ${act}ed.`);
              await loadBalance();
              loadTab(activeTab);
            });
            acts.appendChild(b);
          }
          const counterBtn = el('button', { type: 'button', className: 'btn btn-primary btn-sm' }, 'Counter');
          counterBtn.addEventListener('click', async () => {
            const newRobux = Number(window.prompt('Counter offer Robux amount (R$):', String(o.offerRobux || 0)));
            if (!Number.isFinite(newRobux) || newRobux < 0) return;
            const cUrl = `${state.config.marketApi}/trade-offers/${encodeURIComponent(o.id)}/counter`;
            const cRes = await fetch(cUrl, {
              method: 'POST',
              credentials: 'same-origin',
              headers: { 'Content-Type': 'application/json', 'Idempotency-Key': newIdempotencyKey() },
              body: JSON.stringify({ offerRobux: newRobux, offeredItems: [], requestedItems: [] }),
            });
            if (!cRes.ok) showError('Counter offer failed', formatUpstreamError(cUrl, cRes, await readJsonOrText(cRes)));
            else {
              setStatus(`Countered trade #${o.id} with ${newRobux} R$.`);
              loadTab('outbound');
            }
          });
          acts.appendChild(counterBtn);
          row.appendChild(acts);
        }
        listWrap.appendChild(row);
      }
    }

    for (const t of ['inbound', 'outbound', 'completed']) {
      const b = el('button', { type: 'button', className: `tab-btn${t === activeTab ? ' active' : ''}` }, t.charAt(0).toUpperCase() + t.slice(1));
      b.addEventListener('click', () => {
        for (const c of tabs.children) c.classList.remove('active');
        b.classList.add('active');
        loadTab(t);
      });
      tabs.appendChild(b);
    }

    const form = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const targetIn = el('input', { type: 'number', placeholder: 'Recipient Account ID', required: 'true' });
    const robuxIn = el('input', { type: 'number', placeholder: 'Offer Robux (R$)', value: '0' });
    const subBtn = el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Send Trade Offer');
    form.appendChild(targetIn);
    form.appendChild(robuxIn);
    form.appendChild(subBtn);
    form.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const url = `${state.config.marketApi}/trade-offers`;
      const res = await fetch(url, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json', 'Idempotency-Key': newIdempotencyKey() },
        body: JSON.stringify({ recipientAccountId: Number(targetIn.value), offerRobux: Number(robuxIn.value || 0), offeredItems: [], requestedItems: [] }),
      });
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        showError('Send trade offer failed', formatUpstreamError(url, res, parsed));
        return;
      }
      setStatus('Trade offer sent.');
      loadTab('outbound');
    });

    card.appendChild(form);
    card.appendChild(tabs);
    card.appendChild(listWrap);
    els.viewRoot.appendChild(card);
    await loadTab('inbound');
  }

  async function renderFriendsView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Friends'));

    const addForm = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const idIn = el('input', { type: 'number', placeholder: 'Target Account ID', required: 'true' });
    const reqBtn = el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Send Friend Request');
    addForm.appendChild(idIn);
    addForm.appendChild(reqBtn);
    addForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const url = `${state.config.socialApi}/friends/request`;
      const res = await fetch(url, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ targetAccountId: Number(idIn.value) }),
      });
      if (!res.ok) {
        showError('Friend request failed', formatUpstreamError(url, res, await readJsonOrText(res)));
        return;
      }
      setStatus(`Friend request sent to account ${idIn.value}.`);
      idIn.value = '';
      renderFriendsView();
    });
    card.appendChild(addForm);

    const [fRes, rRes] = await Promise.all([
      fetch(`${state.config.socialApi}/friends`, { credentials: 'same-origin' }),
      fetch(`${state.config.socialApi}/friends/requests`, { credentials: 'same-origin' }),
    ]);
    const [fParsed, rParsed] = await Promise.all([readJsonOrText(fRes), readJsonOrText(rRes)]);
    const friends = (fRes.ok && fParsed.json && (fParsed.json.friends || fParsed.json.data)) || [];
    const reqs = (rRes.ok && rParsed.json && (rParsed.json.requests || rParsed.json.data)) || [];
    state.friends = friends;

    card.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Pending Requests (${reqs.length})`));
    if (reqs.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg', style: 'margin-bottom:10px' }, 'No pending friend requests.'));
    } else {
      const rl = el('div', { className: 'rooms-list', style: 'margin-bottom:12px' });
      for (const rq of reqs) {
        const uid = rq.accountId || rq.requesterId || rq.id;
        const row = el('div', { className: 'room-row' });
        row.appendChild(el('strong', null, rq.displayName || rq.username || `Account #${uid}`));
        const acts = el('div', { className: 'actions' });
        for (const act of ['accept', 'decline']) {
          const b = el('button', { type: 'button', className: act === 'accept' ? 'btn btn-play btn-sm' : 'btn btn-secondary btn-sm' }, act === 'accept' ? 'Accept' : 'Decline');
          b.addEventListener('click', async () => {
            const u = `${state.config.socialApi}/friends/${encodeURIComponent(uid)}/${act}`;
            const ar = await fetch(u, { method: 'POST', credentials: 'same-origin' });
            if (!ar.ok) showError(`Friend ${act} failed`, formatUpstreamError(u, ar, await readJsonOrText(ar)));
            else renderFriendsView();
          });
          acts.appendChild(b);
        }
        row.appendChild(acts);
        rl.appendChild(row);
      }
      card.appendChild(rl);
    }

    card.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Friends (${friends.length})`));
    if (friends.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, fRes.status === 401 ? 'Sign in to view your friends.' : 'No friends added yet.'));
    } else {
      const fl = el('div', { className: 'rooms-list' });
      for (const f of friends) {
        const uid = f.accountId || f.id;
        const row = el('div', { className: 'room-row' });
        const info = el('div', null);
        info.appendChild(el('strong', null, f.displayName || f.username || `User #${uid}`));
        info.appendChild(el('div', { className: 'meta' }, `status=${f.presence || f.status || 'offline'}${f.placeId ? ` | place=${f.placeId}` : ''}`));
        const acts = el('div', { className: 'actions' });
        if (f.roomId || f.placeId) {
          const jfBtn = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Join Friend');
          jfBtn.addEventListener('click', () => {
            if (f.roomId) joinRoom({ id: f.roomId, place: f.placeId || 'Baseplate', title: `${f.displayName || f.username}'s Room` }, '');
            else openPlayModal({ placeId: String(f.placeId), title: `Join ${f.displayName || f.username}` });
          });
          acts.appendChild(jfBtn);
        }
        const profBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Profile');
        profBtn.addEventListener('click', () => navigate(`/users/${encodeURIComponent(uid)}/profile`));
        const unBtn = el('button', { type: 'button', className: 'btn btn-danger btn-sm' }, 'Unfriend');
        unBtn.addEventListener('click', async () => {
          const u = `${state.config.socialApi}/friends/${encodeURIComponent(uid)}`;
          await fetch(u, { method: 'DELETE', credentials: 'same-origin' });
          renderFriendsView();
        });
        acts.appendChild(profBtn);
        acts.appendChild(unBtn);
        row.appendChild(info);
        row.appendChild(acts);
        fl.appendChild(row);
      }
      card.appendChild(fl);
    }
    els.viewRoot.appendChild(card);
  }

  async function renderProfileView(userIdSeg) {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    const targetId = userIdSeg === 'me'
      ? (state.account && (state.account.accountId || state.account.userId || state.account.id))
      : userIdSeg;
    if (!targetId) {
      card.appendChild(el('h1', null, 'Profile'));
      card.appendChild(el('p', { className: 'empty-msg' }, 'Sign in to view your profile.'));
      els.viewRoot.appendChild(card);
      return;
    }
    const url = `${state.config.accountsApi}/users/${encodeURIComponent(targetId)}`;
    const res = await fetch(url, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    if (!res.ok || !parsed.json) {
      card.appendChild(el('h1', null, `Profile #${targetId}`));
      card.appendChild(el('p', { className: 'empty-msg' }, formatUpstreamError(url, res, parsed)));
      els.viewRoot.appendChild(card);
      return;
    }
    const u = parsed.json;
    card.appendChild(el('h1', null, u.displayName || u.username || `User #${targetId}`));
    card.appendChild(el('p', { className: 'meta', style: 'margin-bottom:10px' }, `@${u.username || targetId} | Account ID ${u.accountId || targetId}`));
    card.appendChild(el('p', null, u.bio || 'No bio set.'));
    const stats = el('div', { className: 'stats-strip' });
    for (const [k, v] of [['Friends', u.friendCount || 0], ['Followers', u.followerCount || 0], ['Following', u.followingCount || 0]]) {
      const box = el('div', { className: 'stat-box' });
      box.appendChild(el('span', { className: 'stat-label' }, k));
      box.appendChild(el('span', { className: 'stat-val' }, v));
      stats.appendChild(box);
    }
    card.appendChild(stats);

    // Profile Creations / Favorites / Badges tabs
    const pTabs = el('div', { className: 'tabs', style: 'margin-top:14px' });
    const pBody = el('div', null);
    const showCreations = () => {
      pBody.textContent = '';
      const list = Array.isArray(u.creations) ? u.creations : [];
      if (list.length === 0) pBody.appendChild(el('p', { className: 'empty-msg' }, 'No published creations.'));
      else {
        const g = el('div', { className: 'shelf-grid' });
        for (const c of list) g.appendChild(buildExperienceCard(c));
        pBody.appendChild(g);
      }
    };
    const showFavs = async () => {
      pBody.textContent = '';
      const fRes = await fetch(`${state.config.catalogApi.replace('/entries', '')}/favorites/me`, { credentials: 'same-origin' });
      const fParsed = await readJsonOrText(fRes);
      const list = (fRes.ok && fParsed.json && (fParsed.json.entries || fParsed.json.favorites)) || (Array.isArray(u.favorites) ? u.favorites : []);
      if (list.length === 0) pBody.appendChild(el('p', { className: 'empty-msg' }, 'No favorites yet.'));
      else {
        const g = el('div', { className: 'shelf-grid' });
        for (const fv of list) g.appendChild(buildExperienceCard(fv));
        pBody.appendChild(g);
      }
    };
    const showBadges = () => {
      pBody.textContent = '';
      const list = Array.isArray(u.badges) ? u.badges : [];
      if (list.length === 0) pBody.appendChild(el('p', { className: 'empty-msg' }, 'No badges earned yet.'));
      else {
        const ul = el('div', { className: 'rooms-list' });
        for (const b of list) ul.appendChild(el('div', { className: 'room-row' }, b.name || `Badge #${b.id}`));
        pBody.appendChild(ul);
      }
    };
    [['Creations', showCreations], ['Favorites', showFavs], ['Badges', showBadges]].forEach(([lbl, fn], i) => {
      const b = el('button', { type: 'button', className: `tab-btn${i === 0 ? ' active' : ''}` }, lbl);
      b.addEventListener('click', () => {
        for (const c of pTabs.children) c.classList.remove('active');
        b.classList.add('active');
        fn();
      });
      pTabs.appendChild(b);
    });
    card.appendChild(pTabs);
    card.appendChild(pBody);
    showCreations();
    els.viewRoot.appendChild(card);
  }

  async function renderAccountSettingsView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Account Settings'));
    if (!state.account) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'Sign in to manage account settings and sessions.'));
      els.viewRoot.appendChild(card);
      return;
    }

    const profForm = el('form', { style: 'margin-bottom:16px' });
    const dnGroup = el('div', { className: 'field-group' });
    dnGroup.appendChild(el('label', null, 'Display Name'));
    const dnIn = el('input', { type: 'text', value: state.account.displayName || state.account.username || '' });
    dnGroup.appendChild(dnIn);
    const bioGroup = el('div', { className: 'field-group' });
    bioGroup.appendChild(el('label', null, 'Bio'));
    const bioIn = el('input', { type: 'text', value: state.account.bio || '' });
    bioGroup.appendChild(bioIn);
    profForm.appendChild(dnGroup);
    profForm.appendChild(bioGroup);
    profForm.appendChild(el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Save Profile'));
    profForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const u = `${state.config.accountsApi}/me`;
      const r = await fetch(u, {
        method: 'PATCH',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ displayName: dnIn.value.trim(), bio: bioIn.value.trim(), theme: document.documentElement.getAttribute('data-theme') || 'light' }),
      });
      if (!r.ok) showError('Profile update failed', formatUpstreamError(u, r, await readJsonOrText(r)));
      else {
        setStatus('Account profile updated.');
        await loadAccount();
      }
    });
    card.appendChild(profForm);

    const pwForm = el('form', { style: 'margin-bottom:16px' });
    pwForm.appendChild(el('h2', { style: 'font-size:15px' }, 'Rotate Password'));
    const curPw = el('input', { type: 'password', placeholder: 'Current password', required: 'true' });
    const newPw = el('input', { type: 'password', placeholder: 'New password', required: 'true' });
    const pwRow = el('div', { className: 'actions' });
    pwRow.appendChild(curPw);
    pwRow.appendChild(newPw);
    pwRow.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Update Password'));
    pwForm.appendChild(pwRow);
    pwForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const u = `${state.config.accountsApi}/password`;
      const r = await fetch(u, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ currentCredential: curPw.value, newCredential: newPw.value }),
      });
      if (!r.ok) showError('Password update failed', formatUpstreamError(u, r, await readJsonOrText(r)));
      else {
        curPw.value = '';
        newPw.value = '';
        setStatus('Password rotated.');
      }
    });
    card.appendChild(pwForm);

    // Active sessions list
    card.appendChild(el('h2', { style: 'font-size:15px' }, 'Active Sessions'));
    const sRes = await fetch(`${state.config.accountsApi}/sessions`, { credentials: 'same-origin' });
    const sParsed = await readJsonOrText(sRes);
    const sessions = (sRes.ok && sParsed.json && (sParsed.json.sessions || sParsed.json.data)) || [];
    if (sessions.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'No active sessions listed.'));
    } else {
      const sl = el('div', { className: 'rooms-list' });
      for (const s of sessions) {
        const sid = s.sessionId || s.id;
        const row = el('div', { className: 'room-row' });
        row.appendChild(el('span', { className: 'meta' }, `id=${sid} | ip=${s.clientIp || '-'} | expires=${s.expiresAt || '-'}`));
        const rev = el('button', { type: 'button', className: 'btn btn-danger btn-sm' }, 'Revoke');
        rev.addEventListener('click', async () => {
          await fetch(`${state.config.accountsApi}/sessions/${encodeURIComponent(sid)}`, { method: 'DELETE', credentials: 'same-origin' });
          renderAccountSettingsView();
        });
        row.appendChild(rev);
        sl.appendChild(row);
      }
      card.appendChild(sl);
    }
    els.viewRoot.appendChild(card);
  }

  // ---- 2D Layered Canvas Avatar & Try-On Renderer ----------------------------------------------

  function drawLayeredAvatar(canvasEl, spec) {
    if (!canvasEl || !canvasEl.getContext) return;
    const ctx = canvasEl.getContext('2d');
    const W = canvasEl.width;
    const H = canvasEl.height;
    ctx.clearRect(0, 0, W, H);

    // Subtle studio backdrop
    const grad = ctx.createLinearGradient(0, 0, 0, H);
    grad.addColorStop(0, '#eef1f6');
    grad.addColorStop(1, '#d8dee9');
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, W, H);

    const rig = (spec && (spec.playerAvatarType || spec.rigType)) === 'R6' ? 'R6' : 'R15';
    const scales = (spec && spec.scales) || {};
    const hScale = Math.max(0.75, Math.min(1.2, Number(scales.height ?? 1)));
    const wScale = Math.max(0.75, Math.min(1.2, Number(scales.width ?? 1)));
    const headScale = Math.max(0.8, Math.min(1.25, Number(scales.head ?? 1)));

    const colors = (spec && spec.bodyColors) || {};
    const cHead = colors.headColor || '#F5CD30';
    const cTorso = colors.torsoColor || '#0D69AC';
    const cLeftArm = colors.leftArmColor || cHead;
    const cRightArm = colors.rightArmColor || cHead;
    const cLeftLeg = colors.leftLegColor || '#4B974B';
    const cRightLeg = colors.rightLegColor || '#4B974B';

    const cx = W / 2;
    const groundY = H - 22;
    const legH = Math.round(78 * hScale);
    const torsoH = Math.round(74 * hScale);
    const torsoW = Math.round(64 * wScale);
    const armW = Math.round(24 * wScale);
    const legW = Math.round(28 * wScale);
    const headS = Math.round(42 * headScale);

    const legTop = groundY - legH;
    const torsoTop = legTop - torsoH;
    const headTop = torsoTop - headS - 4;

    // Ground shadow
    ctx.fillStyle = 'rgba(0,0,0,0.12)';
    ctx.beginPath();
    ctx.ellipse(cx, groundY + 4, torsoW * 0.85, 8, 0, 0, Math.PI * 2);
    ctx.fill();

    // Helper for rounded blocky Roblox limbs (split into upper/lower segments on R15)
    const drawLimb = (x, y, w, h, fill) => {
      ctx.fillStyle = fill;
      ctx.strokeStyle = 'rgba(0,0,0,0.22)';
      ctx.lineWidth = 1.5;
      if (rig === 'R15') {
        const half = Math.floor(h / 2) - 1;
        ctx.fillRect(x, y, w, half);
        ctx.strokeRect(x, y, w, half);
        ctx.fillRect(x, y + half + 2, w, h - half - 2);
        ctx.strokeRect(x, y + half + 2, w, h - half - 2);
      } else {
        ctx.fillRect(x, y, w, h);
        ctx.strokeRect(x, y, w, h);
      }
    };

    const assets = Array.isArray(spec && spec.assets) ? spec.assets : [];
    const hasLayer = (type) => assets.find((a) => {
      const t = String((a && (a.itemType || a.assetType || a.type)) || '').toLowerCase();
      return t.includes(type);
    });
    const pants = hasLayer('pant');
    const shirt = hasLayer('shirt');
    const hat = hasLayer('hat') || hasLayer('acc');
    const gear = hasLayer('gear');

    // Legs (+ pants overlay)
    drawLimb(cx - legW - 2, legTop, legW, legH, pants ? '#2B3A55' : cLeftLeg);
    drawLimb(cx + 2, legTop, legW, legH, pants ? '#2B3A55' : cRightLeg);

    // Torso (+ shirt overlay)
    drawLimb(cx - torsoW / 2, torsoTop, torsoW, torsoH, shirt ? '#335FFF' : cTorso);
    if (shirt) {
      ctx.fillStyle = 'rgba(255,255,255,0.25)';
      ctx.fillRect(cx - torsoW / 2 + 6, torsoTop + 10, torsoW - 12, 12);
    }

    // Arms
    drawLimb(cx - torsoW / 2 - armW - 4, torsoTop, armW, torsoH, shirt ? '#335FFF' : cLeftArm);
    drawLimb(cx + torsoW / 2 + 4, torsoTop, armW, torsoH, shirt ? '#335FFF' : cRightArm);

    // Head + classic smile face
    ctx.fillStyle = cHead;
    ctx.strokeStyle = 'rgba(0,0,0,0.25)';
    ctx.lineWidth = 1.5;
    ctx.fillRect(cx - headS / 2, headTop, headS, headS);
    ctx.strokeRect(cx - headS / 2, headTop, headS, headS);
    ctx.fillStyle = '#191B1D';
    ctx.beginPath();
    ctx.arc(cx - headS * 0.18, headTop + headS * 0.4, 2.6, 0, Math.PI * 2);
    ctx.arc(cx + headS * 0.18, headTop + headS * 0.4, 2.6, 0, Math.PI * 2);
    ctx.fill();
    ctx.beginPath();
    ctx.arc(cx, headTop + headS * 0.56, headS * 0.2, 0.15 * Math.PI, 0.85 * Math.PI);
    ctx.strokeStyle = '#191B1D';
    ctx.lineWidth = 2;
    ctx.stroke();

    // Hat layer
    if (hat) {
      ctx.fillStyle = '#191B1D';
      ctx.fillRect(cx - headS * 0.68, headTop - 6, headS * 1.36, 8);
      ctx.fillStyle = '#E53935';
      ctx.fillRect(cx - headS * 0.48, headTop - 22, headS * 0.96, 16);
    }

    // Gear layer (held in right hand)
    if (gear) {
      const gx = cx + torsoW / 2 + armW + 6;
      const gy = torsoTop + torsoH - 8;
      ctx.fillStyle = '#607D8B';
      ctx.fillRect(gx - 3, gy - 34, 6, 38);
      ctx.fillStyle = '#FFB300';
      ctx.fillRect(gx - 9, gy - 8, 18, 5);
    }

    // Rig badge
    ctx.fillStyle = 'rgba(25,27,29,0.75)';
    ctx.fillRect(8, 8, 36, 18);
    ctx.fillStyle = '#FFFFFF';
    ctx.font = 'bold 11px system-ui, sans-serif';
    ctx.fillText(rig, 15, 21);
  }

  function openTryOnPreview(listing, previewData) {
    let modal = document.getElementById('rbx-tryon-modal');
    if (!modal) {
      modal = el('div', { id: 'rbx-tryon-modal', className: 'modal-backdrop', role: 'dialog', 'aria-modal': 'true' });
      const card = el('div', { className: 'modal-card' });
      const head = el('div', { className: 'card-head' });
      head.appendChild(el('h2', { id: 'rbx-tryon-title' }, 'Try On Preview'));
      const closeB = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Close');
      closeB.addEventListener('click', () => { modal.hidden = true; });
      head.appendChild(closeB);
      card.appendChild(head);
      const cv = el('canvas', { id: 'rbx-tryon-canvas', width: '260', height: '280', style: 'align-self:center;border-radius:8px;border:1px solid var(--border)' });
      card.appendChild(cv);
      card.appendChild(el('p', { id: 'rbx-tryon-meta', className: 'meta' }, ''));
      modal.appendChild(card);
      document.body.appendChild(modal);
    }
    const titleEl = document.getElementById('rbx-tryon-title');
    const metaEl = document.getElementById('rbx-tryon-meta');
    const cv = document.getElementById('rbx-tryon-canvas');
    if (titleEl) titleEl.textContent = `Try On: ${listing.title || listing.itemName || 'Item'}`;
    if (metaEl) metaEl.textContent = `Type: ${listing.itemType || listing.category || 'item'} | Price: ${listing.priceUnits ?? listing.price ?? 0} R$`;
    const baseAssets = Array.isArray(previewData.assets) ? previewData.assets.slice() : [];
    baseAssets.push({ itemType: listing.itemType || listing.category || 'hat', title: listing.title || '' });
    drawLayeredAvatar(cv, Object.assign({}, previewData, { assets: baseAssets }));
    modal.hidden = false;
  }

  async function renderAvatarView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Avatar Editor'));

    const [rRes, mRes, oRes] = await Promise.all([
      fetch('/roblox/avatar/rules', { credentials: 'same-origin' }),
      fetch('/roblox/avatar/me', { credentials: 'same-origin' }),
      fetch('/roblox/avatar/outfits', { credentials: 'same-origin' }),
    ]);
    const [rParsed, mParsed, oParsed] = await Promise.all([readJsonOrText(rRes), readJsonOrText(mRes), readJsonOrText(oRes)]);
    if (mRes.status === 401) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'Sign in to customize your avatar and outfits.'));
      els.viewRoot.appendChild(card);
      return;
    }

    const av = (mRes.ok && mParsed.json) || {};
    const rules = (rRes.ok && rParsed.json) || {};
    const outfits = (oRes.ok && oParsed.json && (oParsed.json.outfits || oParsed.json.data)) || [];
    const curColors = Object.assign(
      { headColor: '#F5CD30', torsoColor: '#0D69AC', leftArmColor: '#F5CD30', rightArmColor: '#F5CD30', leftLegColor: '#4B974B', rightLegColor: '#4B974B' },
      av.bodyColors || {}
    );
    const curScales = Object.assign({ height: 1, width: 1, head: 1, depth: 1, proportion: 0, bodyType: 0 }, av.scales || {});
    const curAssets = Array.isArray(av.assets) ? av.assets.slice() : [];

    const split = el('div', { className: 'hero-grid', style: 'margin-bottom:14px' });
    const previewBox = el('div', { style: 'display:flex;flex-direction:column;align-items:center;gap:8px' });
    const avCanvas = el('canvas', { id: 'rbx-avatar-canvas', width: '260', height: '280', style: 'border-radius:8px;border:1px solid var(--border)' });
    previewBox.appendChild(avCanvas);
    split.appendChild(previewBox);

    const form = el('form', null);
    const rigGroup = el('div', { className: 'field-group' });
    rigGroup.appendChild(el('label', null, 'Rig Type'));
    const rigSel = el('select', null);
    for (const rt of (rules.playerAvatarTypes || ['R6', 'R15'])) {
      const opt = el('option', { value: rt }, rt);
      if ((av.playerAvatarType || av.rigType || 'R15') === rt) opt.selected = true;
      rigSel.appendChild(opt);
    }
    rigGroup.appendChild(rigSel);
    form.appendChild(rigGroup);

    const colorRow = el('div', { className: 'actions', style: 'margin-bottom:10px' });
    const headCol = el('input', { type: 'color', value: curColors.headColor, title: 'Head / Skin Color' });
    const torsoCol = el('input', { type: 'color', value: curColors.torsoColor, title: 'Torso Color' });
    const legCol = el('input', { type: 'color', value: curColors.leftLegColor, title: 'Leg Color' });
    colorRow.appendChild(el('label', { className: 'meta' }, 'Head'));
    colorRow.appendChild(headCol);
    colorRow.appendChild(el('label', { className: 'meta' }, 'Torso'));
    colorRow.appendChild(torsoCol);
    colorRow.appendChild(el('label', { className: 'meta' }, 'Legs'));
    colorRow.appendChild(legCol);
    form.appendChild(colorRow);

    const scaleRow = el('div', { className: 'actions', style: 'margin-bottom:10px' });
    const hIn = el('input', { type: 'range', min: '0.8', max: '1.15', step: '0.05', value: String(curScales.height) });
    const wIn = el('input', { type: 'range', min: '0.8', max: '1.15', step: '0.05', value: String(curScales.width) });
    scaleRow.appendChild(el('label', { className: 'meta' }, 'Height'));
    scaleRow.appendChild(hIn);
    scaleRow.appendChild(el('label', { className: 'meta' }, 'Width'));
    scaleRow.appendChild(wIn);
    form.appendChild(scaleRow);

    const layerRow = el('div', { className: 'actions', style: 'margin-bottom:10px' });
    const toggles = {};
    for (const lt of ['hat', 'shirt', 'pants', 'gear']) {
      const cb = el('input', { type: 'checkbox' });
      cb.checked = curAssets.some((a) => String((a && (a.itemType || a.type)) || '').toLowerCase().includes(lt));
      toggles[lt] = cb;
      const lbl = el('label', { className: 'meta', style: 'display:inline-flex;align-items:center;gap:4px' });
      lbl.appendChild(cb);
      lbl.appendChild(document.createTextNode(lt));
      layerRow.appendChild(lbl);
    }
    form.appendChild(layerRow);

    const currentSpec = () => {
      const activeAssets = Object.entries(toggles)
        .filter(([, cb]) => cb.checked)
        .map(([lt]) => ({ itemType: lt }));
      return {
        playerAvatarType: rigSel.value,
        scales: Object.assign({}, curScales, { height: Number(hIn.value), width: Number(wIn.value) }),
        bodyColors: {
          headColor: headCol.value,
          torsoColor: torsoCol.value,
          leftArmColor: headCol.value,
          rightArmColor: headCol.value,
          leftLegColor: legCol.value,
          rightLegColor: legCol.value,
        },
        assets: activeAssets,
      };
    };

    const redraw = () => drawLayeredAvatar(avCanvas, currentSpec());
    for (const ctrl of [rigSel, headCol, torsoCol, legCol, hIn, wIn, ...Object.values(toggles)]) {
      ctrl.addEventListener('input', redraw);
      ctrl.addEventListener('change', redraw);
    }

    const saveBtn = el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Save Avatar');
    form.appendChild(saveBtn);
    form.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const spec = currentSpec();
      const res = await fetch('/roblox/avatar/me', {
        method: 'PUT',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(spec),
      });
      if (!res.ok) showError('Avatar save failed', formatUpstreamError('/roblox/avatar/me', res, await readJsonOrText(res)));
      else setStatus(`Avatar saved (${spec.playerAvatarType}).`);
    });
    split.appendChild(form);
    card.appendChild(split);
    redraw();

    // Outfits
    const outForm = el('form', { className: 'actions', style: 'margin-bottom:10px' });
    const outName = el('input', { type: 'text', placeholder: 'New outfit name', required: 'true' });
    outForm.appendChild(outName);
    outForm.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Save Current as Outfit'));
    outForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const res = await fetch('/roblox/avatar/outfits', {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: outName.value.trim(), playerAvatarType: rigSel.value }),
      });
      if (!res.ok) showError('Save outfit failed', formatUpstreamError('/roblox/avatar/outfits', res, await readJsonOrText(res)));
      else renderAvatarView();
    });
    card.appendChild(outForm);

    card.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Outfits (${outfits.length})`));
    const ol = el('div', { className: 'rooms-list' });
    if (outfits.length === 0) {
      ol.appendChild(el('p', { className: 'empty-msg' }, 'No saved outfits yet.'));
    } else {
      for (const ofit of outfits) {
        const row = el('div', { className: 'room-row' });
        row.appendChild(el('strong', null, ofit.name || `Outfit #${ofit.id}`));
        const acts = el('div', { className: 'actions' });
        const wearBtn = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Wear');
        wearBtn.addEventListener('click', async () => {
          await fetch(`/roblox/avatar/outfits/${encodeURIComponent(ofit.id)}/wear`, { method: 'POST', credentials: 'same-origin' });
          setStatus(`Equipped outfit "${ofit.name}".`);
          renderAvatarView();
        });
        const delBtn = el('button', { type: 'button', className: 'btn btn-danger btn-sm' }, 'Delete');
        delBtn.addEventListener('click', async () => {
          await fetch(`/roblox/avatar/outfits/${encodeURIComponent(ofit.id)}`, { method: 'DELETE', credentials: 'same-origin' });
          renderAvatarView();
        });
        acts.appendChild(wearBtn);
        acts.appendChild(delBtn);
        row.appendChild(acts);
        ol.appendChild(row);
      }
    }
    card.appendChild(ol);
    els.viewRoot.appendChild(card);
  }

  async function renderMessagesView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Messages'));

    let tab = 'inbox';
    const tabs = el('div', { className: 'tabs' });
    const listWrap = el('div', { className: 'rooms-list' });

    async function loadTab(t) {
      tab = t;
      listWrap.textContent = '';
      const url = `/roblox/messages?tab=${encodeURIComponent(t)}`;
      const res = await fetch(url, { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      if (!res.ok) {
        listWrap.appendChild(el('p', { className: 'empty-msg' }, res.status === 401 ? 'Sign in to read messages.' : formatUpstreamError(url, res, parsed)));
        return;
      }
      const msgs = (parsed.json && (parsed.json.messages || parsed.json.data)) || [];
      if (msgs.length === 0) {
        listWrap.appendChild(el('p', { className: 'empty-msg' }, `No messages in ${t}.`));
        return;
      }
      for (const m of msgs) {
        const row = el('div', { className: 'room-row' });
        const info = el('div', null);
        info.appendChild(el('strong', null, `${m.subject || '(no subject)'}${m.isRead ? '' : ' [UNREAD]'}`));
        info.appendChild(el('div', { className: 'meta' }, m.body || ''));
        row.appendChild(info);
        const acts = el('div', { className: 'actions' });
        if (!m.isRead) {
          const rb = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Mark Read');
          rb.addEventListener('click', async () => {
            await fetch(`/roblox/messages/${encodeURIComponent(m.id)}/read`, { method: 'POST', credentials: 'same-origin' });
            loadTab(tab);
          });
          acts.appendChild(rb);
        }
        const ab = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Archive');
        ab.addEventListener('click', async () => {
          await fetch(`/roblox/messages/${encodeURIComponent(m.id)}/archive`, { method: 'POST', credentials: 'same-origin' });
          loadTab(tab);
        });
        acts.appendChild(ab);
        row.appendChild(acts);
        listWrap.appendChild(row);
      }
    }

    const sendForm = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const toIn = el('input', { type: 'number', placeholder: 'Recipient Account ID', required: 'true' });
    const subjIn = el('input', { type: 'text', placeholder: 'Subject', required: 'true' });
    const bodyIn = el('input', { type: 'text', placeholder: 'Message body', required: 'true' });
    sendForm.appendChild(toIn);
    sendForm.appendChild(subjIn);
    sendForm.appendChild(bodyIn);
    sendForm.appendChild(el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Send'));
    sendForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const res = await fetch('/roblox/messages', {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ recipientAccountId: Number(toIn.value), subject: subjIn.value.trim(), body: bodyIn.value.trim() }),
      });
      if (!res.ok) showError('Send message failed', formatUpstreamError('/roblox/messages', res, await readJsonOrText(res)));
      else {
        subjIn.value = '';
        bodyIn.value = '';
        setStatus('Message sent.');
        loadTab('sent');
      }
    });

    for (const t of ['inbox', 'sent', 'archive']) {
      const b = el('button', { type: 'button', className: `tab-btn${t === tab ? ' active' : ''}` }, t.charAt(0).toUpperCase() + t.slice(1));
      b.addEventListener('click', () => {
        for (const c of tabs.children) c.classList.remove('active');
        b.classList.add('active');
        loadTab(t);
      });
      tabs.appendChild(b);
    }

    card.appendChild(sendForm);
    card.appendChild(tabs);
    card.appendChild(listWrap);
    els.viewRoot.appendChild(card);
    await loadTab('inbox');
  }

  async function renderCommunitiesView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Communities'));

    const cForm = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const nameIn = el('input', { type: 'text', placeholder: 'Community name', required: 'true' });
    const descIn = el('input', { type: 'text', placeholder: 'Description' });
    cForm.appendChild(nameIn);
    cForm.appendChild(descIn);
    cForm.appendChild(el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Create Community'));
    cForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const res = await fetch('/roblox/groups', {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: nameIn.value.trim(), description: descIn.value.trim() }),
      });
      if (!res.ok) showError('Create community failed', formatUpstreamError('/roblox/groups', res, await readJsonOrText(res)));
      else renderCommunitiesView();
    });
    card.appendChild(cForm);

    const res = await fetch('/roblox/groups', { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    const groups = (res.ok && parsed.json && (parsed.json.groups || parsed.json.data)) || [];
    if (groups.length === 0) {
      card.appendChild(el('p', { className: 'empty-msg' }, 'No communities yet. Create one above.'));
    } else {
      const list = el('div', { className: 'rooms-list' });
      for (const g of groups) {
        const row = el('div', { className: 'room-row' });
        const info = el('div', null);
        info.appendChild(el('strong', null, g.name || `Group #${g.id}`));
        info.appendChild(el('div', { className: 'meta' }, `${g.description || ''} | members=${g.memberCount || 0}`));
        const openBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Open');
        openBtn.addEventListener('click', () => navigate(`/groups/${encodeURIComponent(g.id)}`));
        row.appendChild(info);
        row.appendChild(openBtn);
        list.appendChild(row);
      }
      card.appendChild(list);
    }
    els.viewRoot.appendChild(card);
  }

  async function renderGroupDetailView(groupId) {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    const [gRes, rRes, wRes] = await Promise.all([
      fetch(`/roblox/groups/${encodeURIComponent(groupId)}`, { credentials: 'same-origin' }),
      fetch(`/roblox/groups/${encodeURIComponent(groupId)}/roles`, { credentials: 'same-origin' }),
      fetch(`/roblox/groups/${encodeURIComponent(groupId)}/wall`, { credentials: 'same-origin' }),
    ]);
    const [gParsed, rParsed, wParsed] = await Promise.all([readJsonOrText(gRes), readJsonOrText(rRes), readJsonOrText(wRes)]);
    if (!gRes.ok || !gParsed.json) {
      card.appendChild(el('h1', null, `Community #${groupId}`));
      card.appendChild(el('p', { className: 'empty-msg' }, formatUpstreamError(`/roblox/groups/${groupId}`, gRes, gParsed)));
      els.viewRoot.appendChild(card);
      return;
    }
    const g = gParsed.json;
    const head = el('div', { className: 'card-head' });
    head.appendChild(el('h1', null, g.name || `Group #${groupId}`));
    const acts = el('div', { className: 'actions' });
    const joinBtn = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Join');
    joinBtn.addEventListener('click', async () => {
      await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/join`, { method: 'POST', credentials: 'same-origin' });
      renderGroupDetailView(groupId);
    });
    const leaveBtn = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Leave');
    leaveBtn.addEventListener('click', async () => {
      await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/leave`, { method: 'POST', credentials: 'same-origin' });
      renderGroupDetailView(groupId);
    });
    acts.appendChild(joinBtn);
    acts.appendChild(leaveBtn);
    head.appendChild(acts);
    card.appendChild(head);

    card.appendChild(el('p', { className: 'meta', style: 'margin-bottom:8px' }, `Members: ${g.memberCount || 0} | Shout: ${(g.shout && g.shout.body) || g.shout || 'None'}`));
    card.appendChild(el('p', { style: 'margin-bottom:12px' }, g.description || ''));

    const shoutForm = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const shoutIn = el('input', { type: 'text', placeholder: 'Update group shout...' });
    shoutForm.appendChild(shoutIn);
    shoutForm.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Post Shout'));
    shoutForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const sr = await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/shout`, {
        method: 'PATCH',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ message: shoutIn.value.trim(), body: shoutIn.value.trim() }),
      });
      if (!sr.ok) showError('Shout update failed', formatUpstreamError(`/roblox/groups/${groupId}/shout`, sr, await readJsonOrText(sr)));
      else renderGroupDetailView(groupId);
    });
    card.appendChild(shoutForm);

    const roles = (rRes.ok && rParsed.json && (rParsed.json.roles || rParsed.json.data)) || [];
    card.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, `Roles (${roles.length})`));
    card.appendChild(el('p', { className: 'meta', style: 'margin-bottom:12px' }, roles.map((r) => `${r.name} (rank ${r.rank})`).join(', ') || 'None'));

    const wallForm = el('form', { className: 'actions', style: 'margin-bottom:10px' });
    const wallIn = el('input', { type: 'text', placeholder: 'Post to group wall...', required: 'true' });
    wallForm.appendChild(wallIn);
    wallForm.appendChild(el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Post'));
    wallForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const wr = await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/wall`, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ body: wallIn.value.trim() }),
      });
      if (!wr.ok) showError('Wall post failed', formatUpstreamError(`/roblox/groups/${groupId}/wall`, wr, await readJsonOrText(wr)));
      else renderGroupDetailView(groupId);
    });
    card.appendChild(wallForm);

    const posts = (wRes.ok && wParsed.json && (wParsed.json.posts || wParsed.json.data)) || [];
    const wl = el('div', { className: 'rooms-list', style: 'margin-bottom:14px' });
    if (posts.length === 0) wl.appendChild(el('p', { className: 'empty-msg' }, 'No wall posts yet.'));
    for (const p of posts) {
      const row = el('div', { className: 'room-row' });
      row.appendChild(el('span', null, `${p.authorUsername || p.username || 'Member'}: ${p.body || ''}`));
      const delP = el('button', { type: 'button', className: 'btn btn-danger btn-sm' }, 'Delete');
      delP.addEventListener('click', async () => {
        await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/wall/${encodeURIComponent(p.id)}`, { method: 'DELETE', credentials: 'same-origin' });
        renderGroupDetailView(groupId);
      });
      row.appendChild(delP);
      wl.appendChild(row);
    }
    card.appendChild(wl);

    // Group Members, Store, and Games tabs
    const gTabs = el('div', { className: 'tabs' });
    const gBody = el('div', null);
    const showMembers = async () => {
      gBody.textContent = '';
      const mRes = await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/members`, { credentials: 'same-origin' });
      const mParsed = await readJsonOrText(mRes);
      const mems = (mRes.ok && mParsed.json && (mParsed.json.members || mParsed.json.data)) || [];
      if (mems.length === 0) gBody.appendChild(el('p', { className: 'empty-msg' }, 'No members listed.'));
      else {
        const ml = el('div', { className: 'rooms-list' });
        for (const m of mems) {
          const row = el('div', { className: 'room-row' });
          row.appendChild(el('span', null, `${m.username || m.accountId} (role=${m.roleName || m.roleId || 'Member'})`));
          const prom = el('button', { type: 'button', className: 'btn btn-secondary btn-sm' }, 'Set Role');
          prom.addEventListener('click', async () => {
            const rid = Number(window.prompt('Role ID or rank:', String(m.roleId || 1)));
            if (!Number.isFinite(rid)) return;
            await fetch(`/roblox/groups/${encodeURIComponent(groupId)}/members`, {
              method: 'PATCH',
              credentials: 'same-origin',
              headers: { 'Content-Type': 'application/json' },
              body: JSON.stringify({ accountId: m.accountId, roleId: rid }),
            });
            showMembers();
          });
          row.appendChild(prom);
          ml.appendChild(row);
        }
        gBody.appendChild(ml);
      }
    };
    const showGroupStore = async () => {
      gBody.textContent = '';
      const lRes = await fetch(`${state.config.marketApi}/listings?limit=12`, { credentials: 'same-origin' });
      const lParsed = await readJsonOrText(lRes);
      const list = (lRes.ok && lParsed.json && (lParsed.json.listings || lParsed.json.items)) || [];
      if (list.length === 0) gBody.appendChild(el('p', { className: 'empty-msg' }, 'No group store items yet.'));
      else {
        const gr = el('div', { className: 'shelf-grid' });
        for (const it of list) gr.appendChild(buildMarketCard(it));
        gBody.appendChild(gr);
      }
    };
    const showGroupGames = async () => {
      gBody.textContent = '';
      const data = await fetchCatalogEntries({ sort: 'updated', limit: 12 });
      if (data.entries.length === 0) gBody.appendChild(el('p', { className: 'empty-msg' }, 'No group experiences yet.'));
      else {
        const gr = el('div', { className: 'shelf-grid' });
        for (const e of data.entries) gr.appendChild(buildExperienceCard(e));
        gBody.appendChild(gr);
      }
    };
    [['Members', showMembers], ['Store', showGroupStore], ['Games', showGroupGames]].forEach(([lbl, fn], i) => {
      const b = el('button', { type: 'button', className: `tab-btn${i === 0 ? ' active' : ''}` }, lbl);
      b.addEventListener('click', () => {
        for (const c of gTabs.children) c.classList.remove('active');
        b.classList.add('active');
        fn();
      });
      gTabs.appendChild(b);
    });
    card.appendChild(gTabs);
    card.appendChild(gBody);
    showMembers();
    els.viewRoot.appendChild(card);
  }

  async function renderCreateView() {
    els.viewRoot.textContent = '';
    const card = el('section', { className: 'card' });
    card.appendChild(el('h1', null, 'Creator Hub'));

    // Upload .rbxl to POST /rcc/places
    const upForm = el('form', { className: 'actions', style: 'margin-bottom:14px' });
    const nameIn = el('input', { type: 'text', placeholder: 'Place filename (e.g. MyPlace.rbxl)', required: 'true' });
    const fileIn = el('input', { type: 'file', accept: '.rbxl,.rbxm' });
    upForm.appendChild(nameIn);
    upForm.appendChild(fileIn);
    upForm.appendChild(el('button', { type: 'submit', className: 'btn btn-primary btn-sm' }, 'Upload .rbxl'));
    upForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const file = fileIn.files && fileIn.files[0];
      if (!file) {
        showError('Missing file', 'Select a .rbxl or .rbxm file to upload.');
        return;
      }
      const bytes = await file.arrayBuffer();
      const url = `/rcc/places?name=${encodeURIComponent(nameIn.value.trim())}`;
      const res = await fetch(url, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/octet-stream' },
        body: bytes,
      });
      if (!res.ok) showError('Place upload failed', formatUpstreamError(url, res, await readJsonOrText(res)));
      else {
        setStatus(`Uploaded place ${nameIn.value.trim()}.`);
        renderCreateView();
      }
    });
    card.appendChild(upForm);

    // Publish catalog entry via POST /roblox/catalog/entries
    const pubForm = el('form', { className: 'actions', style: 'margin-bottom:14px' });
    const pidIn = el('input', { type: 'number', placeholder: 'Place ID', required: 'true' });
    const titleIn = el('input', { type: 'text', placeholder: 'Experience Title', required: 'true' });
    const descIn = el('input', { type: 'text', placeholder: 'Description' });
    pubForm.appendChild(pidIn);
    pubForm.appendChild(titleIn);
    pubForm.appendChild(descIn);
    pubForm.appendChild(el('button', { type: 'submit', className: 'btn btn-play btn-sm' }, 'Publish Experience'));
    pubForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const res = await fetch(state.config.catalogApi, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ placeId: Number(pidIn.value), title: titleIn.value.trim(), description: descIn.value.trim(), genre: 'All' }),
      });
      if (!res.ok) showError('Publish failed', formatUpstreamError(state.config.catalogApi, res, await readJsonOrText(res)));
      else setStatus(`Published experience ${titleIn.value.trim()}.`);
    });
    card.appendChild(pubForm);

    // Publish marketplace asset via POST /roblox/market/assets
    const assetForm = el('form', { className: 'actions', style: 'margin-bottom:14px' });
    const aTitle = el('input', { type: 'text', placeholder: 'Asset Title (Hat/Shirt/Pass)', required: 'true' });
    const aType = el('select', null);
    for (const t of ['hat', 'shirt', 'pants', 'gear', 'game_pass', 'limited']) aType.appendChild(el('option', { value: t }, t));
    const aPrice = el('input', { type: 'number', placeholder: 'Price (R$)', value: '100', required: 'true' });
    assetForm.appendChild(aTitle);
    assetForm.appendChild(aType);
    assetForm.appendChild(aPrice);
    assetForm.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Publish Market Asset'));
    assetForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const u = `${state.config.marketApi}/assets`;
      const res = await fetch(u, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ title: aTitle.value.trim(), itemType: aType.value, priceUnits: Number(aPrice.value) }),
      });
      if (!res.ok) showError('Asset publish failed', formatUpstreamError(u, res, await readJsonOrText(res)));
      else setStatus(`Published asset ${aTitle.value.trim()}.`);
    });
    card.appendChild(assetForm);

    // Edit / Unpublish Place + Pass / Dev-Product / Badge management
    const editForm = el('form', { className: 'actions', style: 'margin-bottom:12px' });
    const ePid = el('input', { type: 'number', placeholder: 'Edit Place ID', required: 'true' });
    const eTitle = el('input', { type: 'text', placeholder: 'New Title' });
    const eDesc = el('input', { type: 'text', placeholder: 'New Description' });
    editForm.appendChild(ePid);
    editForm.appendChild(eTitle);
    editForm.appendChild(eDesc);
    editForm.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Update Place'));
    const unpubBtn = el('button', { type: 'button', className: 'btn btn-danger btn-sm' }, 'Unpublish');
    unpubBtn.addEventListener('click', async () => {
      if (!ePid.value) return;
      const u = `${state.config.catalogApi}/${encodeURIComponent(ePid.value)}/unpublish`;
      const r = await fetch(u, { method: 'POST', credentials: 'same-origin' });
      if (!r.ok) showError('Unpublish failed', formatUpstreamError(u, r, await readJsonOrText(r)));
      else setStatus(`Unpublished place ${ePid.value}.`);
    });
    editForm.appendChild(unpubBtn);
    editForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const u = `${state.config.catalogApi}/${encodeURIComponent(ePid.value)}`;
      const body = {};
      if (eTitle.value.trim()) body.title = eTitle.value.trim();
      if (eDesc.value.trim()) body.description = eDesc.value.trim();
      const r = await fetch(u, {
        method: 'PATCH',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
      });
      if (!r.ok) showError('Place update failed', formatUpstreamError(u, r, await readJsonOrText(r)));
      else setStatus(`Updated place ${ePid.value}.`);
    });
    card.appendChild(editForm);

    const extForm = el('form', { className: 'actions', style: 'margin-bottom:14px' });
    const xPid = el('input', { type: 'number', placeholder: 'Place ID', required: 'true' });
    const xKind = el('select', null);
    for (const [v, lbl] of [['passes', 'Game Pass'], ['dev-products', 'Dev Product'], ['badges', 'Badge']]) {
      xKind.appendChild(el('option', { value: v }, lbl));
    }
    const xName = el('input', { type: 'text', placeholder: 'Name', required: 'true' });
    const xPrice = el('input', { type: 'number', placeholder: 'Price (R$)', value: '25' });
    extForm.appendChild(xPid);
    extForm.appendChild(xKind);
    extForm.appendChild(xName);
    extForm.appendChild(xPrice);
    extForm.appendChild(el('button', { type: 'submit', className: 'btn btn-secondary btn-sm' }, 'Create Pass/Product/Badge'));
    extForm.addEventListener('submit', async (ev) => {
      ev.preventDefault();
      const u = `${state.config.catalogApi}/${encodeURIComponent(xPid.value)}/${xKind.value}`;
      const r = await fetch(u, {
        method: 'POST',
        credentials: 'same-origin',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: xName.value.trim(), description: xName.value.trim(), priceUnits: Number(xPrice.value || 0) }),
      });
      if (!r.ok) showError('Create experience item failed', formatUpstreamError(u, r, await readJsonOrText(r)));
      else setStatus(`Created ${xKind.value} "${xName.value.trim()}" on place ${xPid.value}.`);
    });
    card.appendChild(extForm);

    // List uploaded places from GET /rcc/places
    card.appendChild(el('h2', { style: 'font-size:15px;margin:8px 0' }, 'Available RCC Places'));
    const pRes = await fetch('/rcc/places', { credentials: 'same-origin' });
    const pParsed = await readJsonOrText(pRes);
    const places = (pRes.ok && pParsed.json && (pParsed.json.places || pParsed.json.data)) || [];
    const pl = el('div', { className: 'rooms-list' });
    if (places.length === 0) {
      pl.appendChild(el('p', { className: 'empty-msg' }, 'No places listed from /rcc/places.'));
    } else {
      for (const p of places) {
        const name = typeof p === 'string' ? p : (p.name || p.place || p.file);
        const row = el('div', { className: 'room-row' });
        row.appendChild(el('strong', null, name));
        const playBtn = el('button', { type: 'button', className: 'btn btn-play btn-sm' }, 'Play');
        playBtn.addEventListener('click', () => openPlayModal({ placeId: name, title: name }));
        row.appendChild(playBtn);
        pl.appendChild(row);
      }
    }
    card.appendChild(pl);
    els.viewRoot.appendChild(card);
  }

  // ---- Floating Chat Drawer (real-time /roblox/chat/ws push + polling fallback) ----------------

  let activeConvId = null;
  let chatWs = null;
  let chatPollTimer = 0;

  function appendChatLine(sender, text) {
    const empty = els.chatMessages.querySelector('.empty-msg');
    if (empty) empty.remove();
    els.chatMessages.appendChild(el('div', null, `${sender}: ${text}`));
    els.chatMessages.scrollTop = els.chatMessages.scrollHeight;
  }

  function startChatPollFallback() {
    if (chatPollTimer) return;
    chatPollTimer = setInterval(() => {
      if (activeConvId && !els.chatDrawer.classList.contains('collapsed')) {
        loadChatMessages(activeConvId);
      }
    }, 5000);
  }

  function connectChatWs() {
    if (!state.account || (chatWs && (chatWs.readyState === 0 || chatWs.readyState === 1))) return;
    try {
      const wsUrl = (window.location.protocol === 'https:' ? 'wss://' : 'ws://') + window.location.host + '/roblox/chat/ws';
      const ws = new WebSocket(wsUrl);
      chatWs = ws;
      ws.onopen = () => {
        if (chatPollTimer) {
          clearInterval(chatPollTimer);
          chatPollTimer = 0;
        }
        if (els.chatStatus) els.chatStatus.textContent = 'live';
      };
      ws.onmessage = (ev) => {
        try {
          const msg = JSON.parse(ev.data);
          const cid = msg.conversationId || msg.conversation_id;
          if (activeConvId && String(cid) === String(activeConvId)) {
            appendChatLine(msg.senderUsername || msg.senderAccountId || 'User', msg.content || msg.body || '');
          }
        } catch {
          // ignore malformed push frames
        }
      };
      ws.onerror = () => startChatPollFallback();
      ws.onclose = () => {
        if (chatWs === ws) chatWs = null;
        startChatPollFallback();
        if (state.account && !els.chatDrawer.classList.contains('collapsed')) {
          setTimeout(connectChatWs, 3000);
        }
      };
    } catch {
      startChatPollFallback();
    }
  }

  async function loadChatMessages(convId) {
    activeConvId = convId;
    connectChatWs();
    els.chatMessages.textContent = '';
    const res = await fetch(`/roblox/chat/conversations/${encodeURIComponent(convId)}/messages`, { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    const msgs = (res.ok && parsed.json && (parsed.json.messages || parsed.json.data)) || [];
    if (msgs.length === 0) {
      els.chatMessages.appendChild(el('p', { className: 'empty-msg' }, 'No messages yet.'));
      return;
    }
    for (const m of msgs) {
      appendChatLine(m.senderUsername || m.senderAccountId || 'User', m.content || m.body || '');
    }
  }

  async function renderChatThreads() {
    if (!els.chatThreads) return;
    els.chatThreads.textContent = '';
    if (!state.account) {
      els.chatThreads.appendChild(el('p', { className: 'empty-msg' }, 'Sign in to chat with friends.'));
      return;
    }
    connectChatWs();
    const res = await fetch('/roblox/chat/conversations', { credentials: 'same-origin' });
    const parsed = await readJsonOrText(res);
    const convs = (res.ok && parsed.json && (parsed.json.conversations || parsed.json.data)) || [];
    if (els.chatStatus && (!chatWs || chatWs.readyState !== 1)) {
      els.chatStatus.textContent = `${convs.length} chat(s)`;
    }
    if (convs.length === 0) {
      els.chatThreads.appendChild(el('p', { className: 'empty-msg' }, 'No conversations yet.'));
      return;
    }
    for (const c of convs) {
      const btn = el('button', { type: 'button', className: 'chat-thread-item' }, c.title || `Chat #${c.id}`);
      btn.addEventListener('click', () => loadChatMessages(c.id));
      els.chatThreads.appendChild(btn);
    }
  }

  // ---- History API SPA Router ------------------------------------------------------------------

  function updateActiveNav(pathname) {
    for (const a of document.querySelectorAll('[data-route]')) {
      const target = a.getAttribute('data-route');
      a.classList.toggle('active', target === pathname || (target !== '/home' && pathname.startsWith(target + '/')));
    }
  }

  async function renderCurrentRoute() {
    const pathname = window.location.pathname || '/home';
    const params = new URLSearchParams(window.location.search);
    state.currentPath = pathname;
    updateActiveNav(pathname);

    if (pathname === '/' || pathname === '/index.html' || pathname === '/home' || pathname === state.config.privateUrl) {
      await renderHomeView();
    } else if (pathname === '/charts' || pathname === '/discover') {
      await renderChartsView(params.get('q') || '');
    } else if (pathname.startsWith('/games/')) {
      const seg = pathname.slice('/games/'.length).split('/')[0];
      if (seg === 'start') {
        await renderGameDetailView(params.get('placeId') || 'Baseplate');
      } else {
        await renderGameDetailView(seg);
      }
    } else if (pathname === '/catalog' || pathname.startsWith('/catalog/')) {
      await renderMarketplaceView(params.get('q') || '');
    } else if (pathname === '/inventory') {
      await renderInventoryView();
    } else if (pathname === '/transactions') {
      await renderTransactionsView();
    } else if (pathname === '/trades') {
      await renderTradesView();
    } else if (pathname === '/users/friends') {
      await renderFriendsView();
    } else if (pathname.startsWith('/users/')) {
      const uid = pathname.slice('/users/'.length).split('/')[0];
      await renderProfileView(uid);
    } else if (pathname === '/my/account') {
      await renderAccountSettingsView();
    } else if (pathname === '/my/avatar') {
      await renderAvatarView();
    } else if (pathname === '/my/messages') {
      await renderMessagesView();
    } else if (pathname === '/communities' || pathname === '/groups') {
      await renderCommunitiesView();
    } else if (pathname.startsWith('/groups/')) {
      const gid = pathname.slice('/groups/'.length).split('/')[0];
      await renderGroupDetailView(gid);
    } else if (pathname === '/create') {
      await renderCreateView();
    } else if (pathname === '/login') {
      await renderHomeView();
      openAuthModal('signin');
    } else if (pathname === '/signup') {
      await renderHomeView();
      openAuthModal('signup');
    } else {
      await renderHomeView();
    }
  }

  function navigate(path) {
    if (path !== window.location.pathname + window.location.search) {
      window.history.pushState({}, '', path);
    }
    renderCurrentRoute();
  }

  // ---- Event wiring ----------------------------------------------------------------------------

  document.addEventListener('click', (ev) => {
    const a = ev.target && typeof ev.target.closest === 'function' ? ev.target.closest('a[data-route]') : null;
    if (!a || ev.metaKey || ev.ctrlKey || ev.shiftKey || ev.altKey) return;
    ev.preventDefault();
    navigate(a.getAttribute('href') || a.getAttribute('data-route') || '/home');
  });

  window.addEventListener('popstate', () => renderCurrentRoute());

  els.sidebarToggle.addEventListener('click', () => {
    els.sidebar.classList.toggle('collapsed');
    els.sidebar.classList.toggle('open-mobile');
  });

  els.themeBtn.addEventListener('click', () => {
    const cur = document.documentElement.getAttribute('data-theme');
    applyTheme(cur === 'dark' ? 'light' : 'dark');
  });

  async function loadNotifications() {
    if (!els.notifList) return;
    try {
      const res = await fetch(`${state.config.socialApi}/notifications`, { credentials: 'same-origin' });
      const parsed = await readJsonOrText(res);
      const list = (res.ok && parsed.json && (parsed.json.notifications || parsed.json.data)) || [];
      const unread = list.filter((n) => !n.isRead && !n.read).length;
      if (els.notifCount) {
        els.notifCount.textContent = String(unread);
        els.notifCount.hidden = unread === 0;
      }
      els.notifList.textContent = '';
      if (list.length === 0) {
        els.notifList.appendChild(el('p', { className: 'empty-msg' }, 'No notifications.'));
        return;
      }
      for (const n of list) {
        const row = el('div', { className: 'room-row' });
        row.appendChild(el('span', { className: 'meta' }, n.message || n.title || n.body || `Notification #${n.id}`));
        if (!n.isRead && !n.read) {
          const mr = el('button', { type: 'button', className: 'btn-link' }, 'Read');
          mr.addEventListener('click', async () => {
            await fetch(`${state.config.socialApi}/notifications/${encodeURIComponent(n.id)}/read`, { method: 'POST', credentials: 'same-origin' });
            loadNotifications();
          });
          row.appendChild(mr);
        }
        els.notifList.appendChild(row);
      }
    } catch {
      // keep existing state
    }
  }

  if (els.notifBtn && els.notifPopover) {
    els.notifBtn.addEventListener('click', () => {
      els.notifPopover.hidden = !els.notifPopover.hidden;
      if (!els.notifPopover.hidden) loadNotifications();
    });
  }
  if (els.notifRefresh) els.notifRefresh.addEventListener('click', loadNotifications);

  els.searchForm.addEventListener('submit', (ev) => {
    ev.preventDefault();
    const q = (els.searchInput.value || '').trim();
    const scope = els.searchScope.value;
    if (scope === 'marketplace') navigate(`/catalog${q ? '?q=' + encodeURIComponent(q) : ''}`);
    else if (scope === 'people') navigate(q && /^\d+$/.test(q) ? `/users/${encodeURIComponent(q)}/profile` : '/users/friends');
    else if (scope === 'communities') navigate(`/communities${q ? '?q=' + encodeURIComponent(q) : ''}`);
    else navigate(`/charts${q ? '?q=' + encodeURIComponent(q) : ''}`);
  });

  els.errorDismiss.addEventListener('click', clearError);
  els.leaveBtn.addEventListener('click', closeSession);
  els.signinBtn.addEventListener('click', () => openAuthModal('signin'));
  els.modalSigninBtn.addEventListener('click', () => openAuthModal('signin'));
  els.refreshAcctBtn.addEventListener('click', () => postAccountSimple('refresh', 'Session refresh'));
  els.logoutBtn.addEventListener('click', () => postAccountSimple('logout', 'Log out'));
  els.modalPlayBtn.addEventListener('click', handleModalPlay);
  els.modalCloseBtn.addEventListener('click', closePlayModal);
  els.modalCancelBtn.addEventListener('click', closePlayModal);

  els.authTabSignin.addEventListener('click', () => openAuthModal('signin'));
  els.authTabSignup.addEventListener('click', () => openAuthModal('signup'));
  els.authForm.addEventListener('submit', handleAuthSubmit);
  els.authCloseBtn.addEventListener('click', closeAuthModal);
  els.authCancelBtn.addEventListener('click', closeAuthModal);

  els.chatToggle.addEventListener('click', () => {
    els.chatDrawer.classList.toggle('collapsed');
    if (!els.chatDrawer.classList.contains('collapsed')) renderChatThreads();
  });
  els.chatForm.addEventListener('submit', async (ev) => {
    ev.preventDefault();
    const txt = (els.chatInput.value || '').trim();
    if (!txt || !activeConvId) return;
    const res = await fetch(`/roblox/chat/conversations/${encodeURIComponent(activeConvId)}/messages`, {
      method: 'POST',
      credentials: 'same-origin',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ content: txt, body: txt }),
    });
    if (res.ok) {
      els.chatInput.value = '';
      await loadChatMessages(activeConvId);
    } else {
      showError('Chat send failed', formatUpstreamError(`/roblox/chat/conversations/${activeConvId}/messages`, res, await readJsonOrText(res)));
    }
  });

  (async function boot() {
    initTheme();
    await loadConfig();
    injectCdnPreloads();
    await Promise.allSettled([checkStomp(), loadAccount(), loadBalance(), refreshRooms(), loadFriends()]);
    await renderCurrentRoute();
    setStatus('Ready.');
  })();
})();
