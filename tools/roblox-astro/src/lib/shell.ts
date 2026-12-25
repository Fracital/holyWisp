import { AccountApi, AvatarApi, ChatApi, MarketApi, SocialApi, Wave3Api, escapeHtml, formatCompact } from './api';
import type { AccountSession, FriendEntry } from './api';
import { avatarStateTo3DOptions, renderAvatarHeadshotDataUrl } from './avatar_3d';
import { fetchAccountMe } from './guest';
import { initParityInteractions, showParityToast, MOTION, effectiveDuration } from './interactions';
import { PartyVoiceClient } from './party_voice';
import type { PartyVoiceSnapshot } from './party_voice';

declare global {
  interface Window {
    __RBX_SESSION__?: AccountSession | null;
    rbxToast?: (message: string, tone?: 'info' | 'success' | 'error') => void;
    rbxOpenAuthModal?: (tab?: 'signin' | 'signup') => void;
  }
}

export function showToast(message: string, tone: 'info' | 'success' | 'error' = 'info'): void {
  showParityToast(message, tone);
}

let authModalCloseTimer: number | null = null;

export function openAuthModal(tab: 'signin' | 'signup' = 'signin'): void {
  const backdrop = document.getElementById('rbx-auth-modal');
  if (!backdrop) return;
  if (authModalCloseTimer !== null) {
    window.clearTimeout(authModalCloseTimer);
    authModalCloseTimer = null;
  }
  backdrop.removeAttribute('data-state');
  backdrop.hidden = false;
  switchAuthTab(tab);
}

export function closeAuthModal(): void {
  const backdrop = document.getElementById('rbx-auth-modal');
  if (!backdrop || backdrop.hidden) return;
  const closeMs = effectiveDuration(MOTION.modalClose.durationMs);
  if (closeMs === 0) {
    backdrop.removeAttribute('data-state');
    backdrop.hidden = true;
    return;
  }
  backdrop.dataset.state = 'closing';
  if (authModalCloseTimer !== null) window.clearTimeout(authModalCloseTimer);
  authModalCloseTimer = window.setTimeout(() => {
    backdrop.hidden = true;
    backdrop.removeAttribute('data-state');
    authModalCloseTimer = null;
  }, closeMs);
}

function switchAuthTab(tab: 'signin' | 'signup'): void {
  const signinBtn = document.getElementById('rbx-auth-tab-signin');
  const signupBtn = document.getElementById('rbx-auth-tab-signup');
  const signinForm = document.getElementById('rbx-modal-signin-form');
  const signupForm = document.getElementById('rbx-modal-signup-form');
  if (signinBtn) signinBtn.setAttribute('aria-selected', tab === 'signin' ? 'true' : 'false');
  if (signupBtn) signupBtn.setAttribute('aria-selected', tab === 'signup' ? 'true' : 'false');
  if (signinForm) signinForm.hidden = tab !== 'signin';
  if (signupForm) signupForm.hidden = tab !== 'signup';
}

function applySessionUI(sess: AccountSession | null): void {
  const validSess = sess && (sess.userId || sess.username) ? sess : null;
  window.__RBX_SESSION__ = validSess;
  document.documentElement.dataset.auth = validSess ? 'authed' : 'guest';
  sess = validSess;
  const authActions = document.getElementById('rbx-auth-actions');
  const userWrap = document.getElementById('rbx-user-menu-wrap');
  const userName = document.getElementById('rbx-nav-username');
  const userAvatar = document.getElementById('rbx-nav-avatar');
  const sidebarNavProfileLink = document.getElementById('rbx-sidebar-nav-profile') as HTMLAnchorElement | null;
  const navProfileLink = document.getElementById('rbx-menu-profile-link') as HTMLAnchorElement | null;

  if (sess) {
    if (authActions) authActions.hidden = true;
    if (userWrap) userWrap.hidden = false;
    const label = sess.displayName || sess.username;
    if (userName) userName.textContent = label;
    const rawThumb = (sess.thumbnail || '').trim();
    const isGuestSess = Boolean(sess.isGuest || (typeof sess.userId === 'number' && sess.userId < 0));
    const guestGender = (sess as unknown as { guestGender?: number }).guestGender ?? 0;
    const guestThumb =
      guestGender === 1
        ? '/thumbs/guest-boy.png'
        : guestGender === 2
          ? '/thumbs/guest-girl.png'
          : '/thumbs/guest-classic.png';
    const isDefaultThumb = !rawThumb || rawThumb.includes('avatar-default.png');
    let avatarSrc = isDefaultThumb ? (isGuestSess ? guestThumb : '/thumbs/guest-classic.png') : rawThumb;
    if (isDefaultThumb) {
      const acctKey = String(sess.accountId ?? sess.userId ?? sess.username ?? '');
      if (acctKey) {
        try {
          const prefix = `rbx-avatar-headshot:${acctKey}:`;
          const stores = [localStorage, sessionStorage];
          for (const st of stores) {
            if (avatarSrc.startsWith('data:image/png;base64,')) break;
            for (let i = 0; i < st.length; i++) {
              const k = st.key(i);
              if (k && k.startsWith(prefix)) {
                const val = st.getItem(k);
                if (val && val.startsWith('data:image/png;base64,')) {
                  avatarSrc = val;
                  break;
                }
              }
            }
          }
        } catch {
          // ignore storage errors
        }
      }
    }
    const avatarHtml = `<img src="${escapeHtml(avatarSrc)}" alt="${escapeHtml(label)}" onerror="this.onerror=null;this.src='/thumbs/guest-classic.png'" />`;
    if (userAvatar) userAvatar.innerHTML = avatarHtml;
    if (isDefaultThumb && !isGuestSess) {
      void hydrateLiveSessionAvatar(sess, label);
    }
    const profileHref = `/users/${encodeURIComponent(sess.userId)}/profile`;
    if (sidebarNavProfileLink) sidebarNavProfileLink.href = profileHref;
    if (navProfileLink) navProfileLink.href = profileHref;
  } else {
    if (authActions) authActions.hidden = false;
    if (userWrap) userWrap.hidden = true;
    if (sidebarNavProfileLink) sidebarNavProfileLink.href = '/login?next=/users/me/profile';
    if (navProfileLink) navProfileLink.href = '/login?next=/users/me/profile';
  }
}

let liveAvatarHydratingKey = '';

function setSessionAvatarImgSrc(src: string, label: string): void {
  const userAvatar = document.getElementById('rbx-nav-avatar');
  const html = `<img src="${escapeHtml(src)}" alt="${escapeHtml(label)}" />`;
  if (userAvatar) userAvatar.innerHTML = html;
}

function computeAvatarHeadshotHash(av: unknown): string {
  const obj = (av && typeof av === 'object' ? av : {}) as Record<string, unknown>;
  const updatedAt = String(obj.updatedAt ?? '');
  const rigType = String(obj.playerAvatarType ?? obj.rigType ?? 'R15');
  const rawWearing = Array.isArray(obj.wearing)
    ? obj.wearing
    : Array.isArray(obj.assets)
      ? obj.assets
      : [];
  const wearingIds = rawWearing
    .map((w) => {
      if (typeof w === 'string' || typeof w === 'number') return String(w);
      if (w && typeof w === 'object') {
        const rec = w as Record<string, unknown>;
        return String(rec.itemKey ?? rec.id ?? rec.name ?? rec.title ?? '');
      }
      return '';
    })
    .filter(Boolean)
    .sort()
    .join(',');
  const bc =
    obj.bodyColors && typeof obj.bodyColors === 'object'
      ? obj.bodyColors as Record<string, unknown>
      : {};
  const bodyColorsStr = Object.keys(bc)
    .sort()
    .map((k) => `${k}:${String(bc[k] ?? '')}`)
    .join(',');
  const raw = `${updatedAt}|${rigType}|${wearingIds}|${bodyColorsStr}`;
  let h = 2166136261;
  for (let i = 0; i < raw.length; i++) {
    h ^= raw.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return (h >>> 0).toString(36);
}

async function hydrateLiveSessionAvatar(sess: AccountSession, label: string): Promise<void> {
  const acctKey = String(sess.accountId ?? sess.userId ?? sess.username ?? '');
  if (!acctKey) return;
  try {
    const av = await AvatarApi.getMe();
    const hashKey = computeAvatarHeadshotHash(av);
    const prefix = `rbx-avatar-headshot:${acctKey}:`;
    const cacheKey = `${prefix}${hashKey}`;
    if (liveAvatarHydratingKey === cacheKey) return;
    liveAvatarHydratingKey = cacheKey;

    try {
      const cached = localStorage.getItem(cacheKey) || sessionStorage.getItem(cacheKey);
      if (cached && cached.startsWith('data:image/png;base64,')) {
        setSessionAvatarImgSrc(cached, label);
        return;
      }
    } catch {
      // ignore storage errors
    }

    const dataUrl = await renderAvatarHeadshotDataUrl(avatarStateTo3DOptions(av), 180);
    if (!dataUrl) return;
    try {
      for (const st of [localStorage, sessionStorage]) {
        const stale: string[] = [];
        for (let i = 0; i < st.length; i++) {
          const k = st.key(i);
          if (k && k.startsWith(prefix) && k !== cacheKey) stale.push(k);
        }
        for (const k of stale) st.removeItem(k);
        st.setItem(cacheKey, dataUrl);
      }
    } catch {
      // ignore storage errors
    }
    setSessionAvatarImgSrc(dataUrl, label);
    if (dataUrl.startsWith('data:image/png;base64,') && dataUrl.length <= 128 * 1024) {
      void fetch('/roblox/avatar/headshot', {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ thumbnailDataUrl: dataUrl }),
      }).catch(() => {
        // ignore network errors during background headshot persist
      });
    }
  } catch {
    // leave fallback image in place
  }
}

let activeChatConvId: number | null = null;
let activeChatMessages: Array<{
  id: number;
  senderName: string;
  content: string;
  pending?: boolean;
}> = [];
let activeChatRender: (() => Promise<void>) | null = null;
let chatWs: WebSocket | null = null;
let chatWsConnecting = false;
let chatPollTimer: number | null = null;
let chatReconnectTimer: number | null = null;
let chatReconnectAttempt = 0;
let chatFocusListenersBound = false;

function stopChatPolling(): void {
  if (chatPollTimer !== null) {
    window.clearInterval(chatPollTimer);
    chatPollTimer = null;
  }
}

function startChatPolling(): void {
  if (chatPollTimer !== null) return;
  chatPollTimer = window.setInterval(() => {
    if (activeChatConvId && (!chatWs || chatWs.readyState !== WebSocket.OPEN)) {
      void activeChatRender?.();
    }
  }, 2500);
}

function scheduleChatReconnect(): void {
  if (chatReconnectTimer !== null) return;
  const delayMs = Math.min(8000, 1000 * Math.pow(2, chatReconnectAttempt));
  chatReconnectAttempt = Math.min(chatReconnectAttempt + 1, 3);
  chatReconnectTimer = window.setTimeout(() => {
    chatReconnectTimer = null;
    connectChatRealtime();
  }, delayMs);
}

function renderActiveChatMessageList(): void {
  const scrollEl = document.getElementById('rbx-chat-msg-scroll');
  if (!scrollEl) return;
  if (!activeChatMessages.length) {
    scrollEl.innerHTML = '<div style="color:var(--rbx-text-muted)">No messages yet. Say hello!</div>';
    return;
  }
  scrollEl.innerHTML = activeChatMessages
    .map(
      (m) =>
        `<div style="${m.pending ? 'opacity:0.7' : ''}"><strong>${escapeHtml(m.senderName)}:</strong> ${escapeHtml(m.content)}</div>`,
    )
    .join('');
  scrollEl.scrollTop = scrollEl.scrollHeight;
}

function bindChatRefreshListeners(): void {
  if (chatFocusListenersBound) return;
  chatFocusListenersBound = true;
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') {
      if (!chatWs || chatWs.readyState === WebSocket.CLOSED) {
        chatReconnectAttempt = 0;
        connectChatRealtime();
      }
      if (activeChatConvId) void activeChatRender?.();
    }
  });
  window.addEventListener('focus', () => {
    if (activeChatConvId) void activeChatRender?.();
  });
}

function connectChatRealtime(): void {
  bindChatRefreshListeners();
  if (
    chatWsConnecting ||
    (chatWs && (chatWs.readyState === WebSocket.OPEN || chatWs.readyState === WebSocket.CONNECTING))
  ) {
    return;
  }
  chatWsConnecting = true;
  const proto = window.location.protocol === 'https:' ? 'wss://' : 'ws://';
  void (async () => {
    let wsPath = '/roblox/chat/ws';
    try {
      const ticketRes = await fetch('/roblox/chat/ws-ticket', {
        method: 'POST',
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (ticketRes.ok) {
        const data = (await ticketRes.json()) as { wsUrl?: string; ticket?: string };
        if (typeof data.wsUrl === 'string' && data.wsUrl.startsWith('/')) {
          wsPath = data.wsUrl;
        } else if (typeof data.ticket === 'string' && data.ticket) {
          wsPath = `/roblox/chat/ws?ticket=${encodeURIComponent(data.ticket)}`;
        }
      }
    } catch {
      // fall back to polling/default path below
    }

    const wsUrl = `${proto}${window.location.host}${wsPath}`;
    try {
      const ws = new WebSocket(wsUrl);
      chatWs = ws;
      ws.addEventListener('message', (ev) => {
        try {
          const msg = JSON.parse(String(ev.data)) as {
            type?: string;
            id?: number;
            conversationId?: number;
            content?: string;
            senderName?: string;
            message?: { id?: number; conversationId?: number; content?: string; senderName?: string };
          };
          const payload = msg.message && typeof msg.message === 'object' ? msg.message : msg;
          const convId = payload.conversationId ?? msg.conversationId;
          const content = typeof payload.content === 'string' ? payload.content : '';
          const senderName = typeof payload.senderName === 'string' ? payload.senderName : '';

          if (activeChatConvId && (!convId || convId === activeChatConvId)) {
            if (content && senderName) {
              const exists = activeChatMessages.some(
                (m) =>
                  (payload.id && m.id === payload.id) ||
                  (m.pending && m.content === content && m.senderName === senderName),
              );
              if (!exists) {
                activeChatMessages.push({
                  id: payload.id ?? Date.now(),
                  senderName,
                  content,
                });
                renderActiveChatMessageList();
              }
            }
            void activeChatRender?.();
          } else if (senderName && content) {
            showToast(`${senderName}: ${content}`, 'info');
          }
        } catch {
          if (activeChatConvId) void activeChatRender?.();
        }
      });
      ws.addEventListener('close', () => {
        chatWsConnecting = false;
        chatWs = null;
        startChatPolling();
        scheduleChatReconnect();
      });
      ws.addEventListener('error', () => {
        chatWsConnecting = false;
        startChatPolling();
      });
      ws.addEventListener('open', () => {
        chatWsConnecting = false;
        chatReconnectAttempt = 0;
        stopChatPolling();
        if (activeChatConvId) void activeChatRender?.();
      });
    } catch {
      chatWsConnecting = false;
      startChatPolling();
      scheduleChatReconnect();
    }
  })();
}

function renderChatFriends(friends: FriendEntry[]): void {
  connectChatRealtime();
  const listEl = document.getElementById('rbx-chat-friends');
  const countEl = document.getElementById('rbx-chat-online-count');
  if (!listEl) return;
  const onlineCount = friends.filter((f) => f.isOnline).length;
  if (countEl) countEl.textContent = String(onlineCount);
  if (friends.length === 0) {
    listEl.innerHTML = `<div style="padding:10px;font-size:12px;color:var(--rbx-text-muted)">No friends yet.</div>`;
    return;
  }
  listEl.innerHTML = friends
    .map(
      (f) => `
      <button type="button" class="rbx-chat-friend-row" data-friend-id="${f.id}" data-friend-name="${escapeHtml(f.displayName || f.name)}">
        <span class="rbx-status-dot" data-online="${f.isOnline ? 'true' : 'false'}"></span>
        <span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(f.displayName || f.name)}</span>
      </button>`,
    )
    .join('');

  listEl.querySelectorAll<HTMLButtonElement>('.rbx-chat-friend-row').forEach((btn) => {
    btn.addEventListener('click', async () => {
      listEl.querySelectorAll('.rbx-chat-friend-row').forEach((b) => b.setAttribute('aria-selected', 'false'));
      btn.setAttribute('aria-selected', 'true');
      const thread = document.getElementById('rbx-chat-thread');
      if (!thread) return;
      const friendId = Number(btn.dataset.friendId || 0);
      const friendName = btn.dataset.friendName || 'Friend';
      thread.innerHTML = `<div style="font-size:12px;color:var(--rbx-text-muted)">Opening chat with ${escapeHtml(friendName)}...</div>`;
      try {
        const convRes = await ChatApi.conversations();
        let conv = (convRes.conversations || []).find((c) => c.title === friendName);
        if (!conv && friendId > 0) {
          const created = await ChatApi.startConversation(friendId, friendName);
          conv = { id: created.id, title: friendName, type: 'one_to_one', lastMessage: '', updatedAt: 0 };
        }
        if (!conv) return;
        const convId = conv.id;
        activeChatConvId = convId;
        activeChatMessages = [];

        thread.innerHTML = `
          <div class="rbx-chat-thread-header">
            <span style="overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(friendName)}</span>
            <span class="rbx-chat-header-actions">
              <button type="button" class="rbx-chat-action-btn" data-chat-start-voice="true" data-friend-id="${friendId}" data-friend-name="${escapeHtml(friendName)}">Call</button>
              <a href="/party" class="rbx-chat-action-btn">Party</a>
            </span>
          </div>
          <div id="rbx-chat-msg-scroll" style="flex:1;overflow-y:auto;padding:8px 0;display:flex;flex-direction:column;gap:6px;font-size:12px">
            <div style="color:var(--rbx-text-muted)">Loading messages...</div>
          </div>
          <form id="rbx-chat-send-form" style="display:flex;gap:6px;padding-top:6px;border-top:1px solid var(--rbx-border)">
            <input name="content" class="rbx-input" style="min-height:30px;padding:4px 8px;font-size:12px" placeholder="Send a message..." required />
            <button type="submit" class="rbx-btn rbx-btn-primary rbx-btn-sm">Send</button>
          </form>`;

        thread.querySelector<HTMLButtonElement>('[data-chat-start-voice]')?.addEventListener('click', () => {
          void startDrawerVoiceCall(friendId, friendName);
        });

        const form = document.getElementById('rbx-chat-send-form') as HTMLFormElement | null;
        const input = form?.querySelector<HTMLInputElement>('input[name="content"]') || null;

        const refreshMessages = async () => {
          if (activeChatConvId !== convId) return;
          const msgsRes = await ChatApi.messages(convId);
          if (activeChatConvId !== convId) return;
          const serverMsgs = (msgsRes.messages || []).map((m) => ({
            id: m.id,
            senderName: m.senderName,
            content: m.content,
          }));
          const pending = activeChatMessages.filter(
            (pm) =>
              pm.pending &&
              !serverMsgs.some((sm) => sm.senderName === pm.senderName && sm.content === pm.content),
          );
          activeChatMessages = [...serverMsgs, ...pending];
          renderActiveChatMessageList();
        };

        form?.addEventListener('submit', async (ev) => {
          ev.preventDefault();
          const content = (input?.value || '').trim();
          if (!content) return;
          if (input) input.value = '';
          const myName =
            window.__RBX_SESSION__?.displayName ||
            window.__RBX_SESSION__?.username ||
            'You';
          const tempId = -Date.now();
          activeChatMessages.push({
            id: tempId,
            senderName: myName,
            content,
            pending: true,
          });
          renderActiveChatMessageList();
          try {
            await ChatApi.sendMessage(convId, content);
            activeChatMessages = activeChatMessages.map((m) =>
              m.id === tempId ? { ...m, pending: false } : m,
            );
            renderActiveChatMessageList();
            void refreshMessages();
          } catch (err) {
            activeChatMessages = activeChatMessages.filter((m) => m.id !== tempId);
            renderActiveChatMessageList();
            showToast(err instanceof Error ? err.message : 'Failed to send message', 'error');
          }
        });

        activeChatRender = refreshMessages;
        if (!chatWs || chatWs.readyState !== WebSocket.OPEN) {
          startChatPolling();
        }
        await refreshMessages();
      } catch (err) {
        thread.innerHTML = `<div class="rbx-chat-thread-empty">${escapeHtml(err instanceof Error ? err.message : 'Unable to load chat')}</div>`;
      }
    });
  });
}

let drawerVoiceClient: PartyVoiceClient | null = null;
let drawerVoiceTargetLabel = '';

function ensureDrawerVoiceSink(): HTMLElement {
  let sink = document.getElementById('rbx-chat-voice-sink');
  if (!sink) {
    sink = document.createElement('div');
    sink.id = 'rbx-chat-voice-sink';
    sink.hidden = true;
    sink.setAttribute('aria-hidden', 'true');
    document.body.appendChild(sink);
  }
  return sink;
}

function renderDrawerVoiceBar(state: PartyVoiceSnapshot): void {
  const bar = document.getElementById('rbx-chat-voice-bar');
  const statusEl = document.getElementById('rbx-chat-voice-status');
  const muteBtn = document.getElementById('rbx-chat-voice-mute') as HTMLButtonElement | null;
  const headerCallBtn = document.getElementById('rbx-chat-header-voice-btn') as HTMLButtonElement | null;

  const active = state.inVoice || state.connectionStatus === 'connecting';
  if (headerCallBtn) {
    headerCallBtn.dataset.active = active ? 'true' : 'false';
    headerCallBtn.textContent = active ? 'In Call' : 'Voice';
    headerCallBtn.title = active ? 'Open or leave voice call' : 'Start Voice Call';
  }
  if (!bar) return;
  bar.hidden = !active && !state.error;
  if (statusEl) {
    if (state.error) {
      statusEl.textContent = state.error;
    } else if (state.connectionStatus === 'connecting') {
      statusEl.textContent = `Connecting voice${drawerVoiceTargetLabel ? ` with ${drawerVoiceTargetLabel}` : ''}...`;
    } else if (state.inVoice) {
      const peerCount = state.peers.length;
      statusEl.textContent = `${drawerVoiceTargetLabel || 'Party Voice'} (${peerCount} peer${peerCount === 1 ? '' : 's'})`;
    }
  }
  if (muteBtn) {
    muteBtn.disabled = !state.inVoice;
    muteBtn.textContent = state.muted ? 'Unmute' : 'Mute';
  }
}

function getDrawerVoiceClient(): PartyVoiceClient {
  if (!drawerVoiceClient) {
    drawerVoiceClient = new PartyVoiceClient({
      audioSink: ensureDrawerVoiceSink(),
      onStateChange: renderDrawerVoiceBar,
      onError: (msg) => showToast(msg, 'error'),
    });
  }
  return drawerVoiceClient;
}

async function startDrawerVoiceCall(friendId = 0, friendName = ''): Promise<void> {
  const client = getDrawerVoiceClient();
  const state = client.getState();
  if (state.inVoice && !friendId) {
    await client.leaveVoice();
    drawerVoiceTargetLabel = '';
    showToast('Left voice call.', 'info');
    return;
  }

  const sess = window.__RBX_SESSION__;
  const myId = typeof sess?.userId === 'number' ? sess.userId : 0;
  const myName = sess?.displayName || sess?.username || 'Player';
  drawerVoiceTargetLabel = friendName || 'Party Voice';

  let roomKey = 'lobby';
  if (state.party?.partyId) {
    roomKey = state.party.partyId;
  } else if (friendId > 0 && myId > 0) {
    const a = Math.min(myId, friendId);
    const b = Math.max(myId, friendId);
    roomKey = `dm-${a}-${b}`;
  } else if (friendId > 0) {
    roomKey = `dm-${friendId}`;
  }

  const chatDrawer = document.getElementById('rbx-chat-drawer');
  if (chatDrawer && chatDrawer.dataset.open !== 'true') {
    chatDrawer.dataset.open = 'true';
    const chatHeader = document.getElementById('rbx-chat-header');
    if (chatHeader) chatHeader.setAttribute('aria-expanded', 'true');
  }

  await client.joinPartyVoice(roomKey, {
    userId: myId,
    displayName: myName,
    startMuted: false,
  });
}

function mountChatDrawerPartyControls(): void {
  const header = document.getElementById('rbx-chat-header');
  const body = document.getElementById('rbx-chat-body');
  if (!header) return;

  if (!document.getElementById('rbx-chat-header-actions')) {
    const actions = document.createElement('span');
    actions.id = 'rbx-chat-header-actions';
    actions.className = 'rbx-chat-header-actions';

    const partyLink = document.createElement('a');
    partyLink.id = 'rbx-chat-header-party-link';
    partyLink.href = '/party';
    partyLink.className = 'rbx-chat-action-btn';
    partyLink.textContent = 'Party';
    partyLink.title = 'Open Party & Voice Calls';
    partyLink.addEventListener('click', (ev) => {
      ev.stopPropagation();
    });

    const voiceBtn = document.createElement('button');
    voiceBtn.id = 'rbx-chat-header-voice-btn';
    voiceBtn.type = 'button';
    voiceBtn.className = 'rbx-chat-action-btn';
    voiceBtn.textContent = 'Voice';
    voiceBtn.title = 'Start Voice Call';
    voiceBtn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      void startDrawerVoiceCall();
    });

    actions.appendChild(partyLink);
    actions.appendChild(voiceBtn);

    const toggleLabel = document.getElementById('rbx-chat-toggle-label');
    if (toggleLabel && toggleLabel.parentNode === header) {
      header.insertBefore(actions, toggleLabel);
    } else {
      header.appendChild(actions);
    }
  }

  if (body && body.parentNode && !document.getElementById('rbx-chat-voice-bar')) {
    const bar = document.createElement('div');
    bar.id = 'rbx-chat-voice-bar';
    bar.className = 'rbx-chat-voice-bar';
    bar.hidden = true;
    bar.innerHTML = `
      <span id="rbx-chat-voice-status" class="rbx-chat-voice-status">Voice Ready</span>
      <span class="rbx-chat-header-actions">
        <button id="rbx-chat-voice-mute" type="button" class="rbx-chat-action-btn" disabled>Mute</button>
        <button id="rbx-chat-voice-leave" type="button" class="rbx-chat-action-btn">Leave</button>
      </span>
    `;
    body.parentNode.insertBefore(bar, body);

    document.getElementById('rbx-chat-voice-mute')?.addEventListener('click', () => {
      const client = getDrawerVoiceClient();
      void client.setMuted(!client.getState().muted);
    });
    document.getElementById('rbx-chat-voice-leave')?.addEventListener('click', () => {
      const client = getDrawerVoiceClient();
      drawerVoiceTargetLabel = '';
      void client.leaveVoice();
    });
  }
}

export function initShell(): void {
  initParityInteractions();
  window.rbxToast = showToast;
  window.rbxOpenAuthModal = openAuthModal;
  mountChatDrawerPartyControls();

  const ssrSess = (window as unknown as { __RBX_SSR_SESSION__?: AccountSession | null }).__RBX_SSR_SESSION__;
  if (ssrSess && (ssrSess.userId || ssrSess.username)) {
    applySessionUI(ssrSess);
  }

  // Apply persisted theme
  const savedTheme = localStorage.getItem('rbx-theme');
  if (savedTheme === 'dark' || savedTheme === 'light') {
    document.documentElement.dataset.theme = savedTheme;
  }

  // Mobile sidebar drawer toggle (exact Roblox fui-base-sheet open/close)
  const menuToggle = document.getElementById('rbx-menu-toggle');
  const sidebar = document.getElementById('rbx-sidebar');
  const backdrop = document.getElementById('rbx-sidebar-backdrop');
  const setSidebarOpen = (open: boolean) => {
    if (sidebar) sidebar.dataset.open = open ? 'true' : 'false';
    if (backdrop) {
      backdrop.dataset.open = open ? 'true' : 'false';
      backdrop.setAttribute('aria-hidden', open ? 'false' : 'true');
    }
    if (menuToggle) menuToggle.setAttribute('aria-expanded', open ? 'true' : 'false');
    document.body.style.overflow = open && window.innerWidth <= 991 ? 'hidden' : '';
  };
  menuToggle?.addEventListener('click', () => {
    const isOpen = sidebar?.dataset.open === 'true';
    setSidebarOpen(!isOpen);
  });
  backdrop?.addEventListener('click', () => setSidebarOpen(false));
  window.addEventListener('resize', () => {
    if (window.innerWidth > 991 && sidebar?.dataset.open === 'true') {
      setSidebarOpen(false);
    }
  });

  // Helper to toggle animated popovers/dropdowns cleanly
  const setMenuOpen = (el: HTMLElement | null, trigger: HTMLElement | null, open: boolean) => {
    if (el) {
      el.dataset.open = open ? 'true' : 'false';
      el.setAttribute('aria-hidden', open ? 'false' : 'true');
    }
    if (trigger) trigger.setAttribute('aria-expanded', open ? 'true' : 'false');
  };

  // Search scoped dropdown
  const searchInput = document.getElementById('rbx-global-search') as HTMLInputElement | null;
  const searchDrop = document.getElementById('rbx-search-dropdown');
  const searchQuerySpans = document.querySelectorAll<HTMLElement>('[data-search-query-echo]');

  const updateSearchDropdown = () => {
    const q = (searchInput?.value || '').trim();
    searchQuerySpans.forEach((s) => {
      s.textContent = q || 'all';
    });
    setMenuOpen(searchDrop, null, q.length > 0);
  };

  searchInput?.addEventListener('input', updateSearchDropdown);
  searchInput?.addEventListener('focus', updateSearchDropdown);
  searchInput?.addEventListener('keydown', (e) => {
    if (e.key === 'Enter') {
      const q = searchInput.value.trim();
      if (q) window.location.href = `/charts?q=${encodeURIComponent(q)}`;
    }
    if (e.key === 'Escape') setMenuOpen(searchDrop, null, false);
  });

  document.querySelectorAll<HTMLButtonElement>('[data-search-scope]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const scope = btn.dataset.searchScope || 'experiences';
      const q = (searchInput?.value || '').trim();
      if (scope === 'marketplace') {
        window.location.href = `/catalog?q=${encodeURIComponent(q)}`;
      } else if (scope === 'people') {
        window.location.href = `/users/friends?q=${encodeURIComponent(q)}`;
      } else if (scope === 'communities') {
        window.location.href = `/communities?q=${encodeURIComponent(q)}`;
      } else {
        window.location.href = `/charts?q=${encodeURIComponent(q)}`;
      }
    });
  });

  // Notifications popover toggle + live list / mark-read
  const notifBtn = document.getElementById('rbx-notif-btn');
  const notifPop = document.getElementById('rbx-notif-popover');
  const notifList = document.getElementById('rbx-notif-list');

  async function refreshNotifications(): Promise<void> {
    if (!notifList) return;
    notifList.innerHTML = `<div style="padding:8px">Loading notifications...</div>`;
    try {
      const res = await Wave3Api.listNotifications();
      const items = res.data || res.notifications || [];
      if (!items.length) {
        notifList.innerHTML = `<div style="padding:8px">You're all caught up!</div>`;
        return;
      }
      notifList.innerHTML = items
        .map((n) => {
          const read = Boolean(n.isRead || n.read);
          return `
            <div style="display:flex;align-items:flex-start;justify-content:space-between;gap:8px;padding:8px;border-radius:6px;background:${read ? 'transparent' : 'var(--rbx-surface)'};margin-bottom:4px">
              <div>
                <div style="font-weight:${read ? '500' : '700'};color:var(--rbx-text-primary)">${escapeHtml(n.title || 'Notification')}</div>
                <div style="font-size:12px;color:var(--rbx-text-muted)">${escapeHtml(n.body || n.message || '')}</div>
              </div>
              ${!read ? `<button type="button" class="rbx-btn rbx-btn-sm" style="height:24px;padding:0 6px;font-size:11px" data-mark-notif="${n.id}">Read</button>` : ''}
            </div>`;
        })
        .join('');
      notifList.querySelectorAll<HTMLButtonElement>('[data-mark-notif]').forEach((b) =>
        b.addEventListener('click', async () => {
          await Wave3Api.markNotificationRead(Number(b.dataset.markNotif));
          await refreshNotifications();
        }),
      );
    } catch {
      notifList.innerHTML = `<div style="padding:8px">Sign in to view notifications.</div>`;
    }
  }

  // User menu toggle
  const userPill = document.getElementById('rbx-user-pill');
  const userMenu = document.getElementById('rbx-user-menu');

  notifBtn?.addEventListener('click', (e) => {
    e.stopPropagation();
    if (!notifPop) return;
    const nextOpen = notifPop.dataset.open !== 'true';
    setMenuOpen(userMenu, userPill, false);
    setMenuOpen(notifPop, notifBtn, nextOpen);
    if (nextOpen) void refreshNotifications();
  });

  userPill?.addEventListener('click', (e) => {
    e.stopPropagation();
    if (!userMenu) return;
    const nextOpen = userMenu.dataset.open !== 'true';
    setMenuOpen(notifPop, notifBtn, false);
    setMenuOpen(userMenu, userPill, nextOpen);
  });

  document.addEventListener('click', (e) => {
    const target = e.target as Node;
    if (searchDrop && searchDrop.dataset.open === 'true' && !searchDrop.contains(target) && target !== searchInput) {
      setMenuOpen(searchDrop, null, false);
    }
    if (userMenu && userMenu.dataset.open === 'true' && !userMenu.contains(target) && !userPill?.contains(target)) {
      setMenuOpen(userMenu, userPill, false);
    }
    if (notifPop && notifPop.dataset.open === 'true' && !notifPop.contains(target) && !notifBtn?.contains(target)) {
      setMenuOpen(notifPop, notifBtn, false);
    }
  });

  document.addEventListener('keydown', (e) => {
    if (e.key !== 'Escape') return;
    const playOverlay = document.getElementById('rbx-play-overlay');
    if (playOverlay && !playOverlay.hidden) return;
    if (sidebar?.dataset.open === 'true') setSidebarOpen(false);
    if (searchDrop?.dataset.open === 'true') setMenuOpen(searchDrop, null, false);
    if (userMenu?.dataset.open === 'true') setMenuOpen(userMenu, userPill, false);
    if (notifPop?.dataset.open === 'true') setMenuOpen(notifPop, notifBtn, false);
    closeAuthModal();
  });

  // Logout button
  document.getElementById('rbx-logout-btn')?.addEventListener('click', async () => {
    try {
      await AccountApi.logout();
      applySessionUI(null);
      window.location.reload();
    } catch (err) {
      showToast(err instanceof Error ? err.message : 'Logout failed', 'error');
    }
  });

  // Auth modal bindings
  document.querySelectorAll('[data-open-auth]').forEach((el) => {
    el.addEventListener('click', () => {
      const tab = (el as HTMLElement).dataset.openAuth === 'signup' ? 'signup' : 'signin';
      openAuthModal(tab);
    });
  });
  document.getElementById('rbx-auth-modal-close')?.addEventListener('click', closeAuthModal);
  document.getElementById('rbx-auth-modal')?.addEventListener('click', (e) => {
    if (e.target === e.currentTarget) closeAuthModal();
  });
  document.getElementById('rbx-auth-tab-signin')?.addEventListener('click', () => switchAuthTab('signin'));
  document.getElementById('rbx-auth-tab-signup')?.addEventListener('click', () => switchAuthTab('signup'));

  const modalSignIn = document.getElementById('rbx-modal-signin-form') as HTMLFormElement | null;
  modalSignIn?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(modalSignIn);
    const errEl = document.getElementById('rbx-modal-auth-error');
    if (errEl) errEl.hidden = true;
    try {
      const sess = await AccountApi.login(
        String(fd.get('account') || '').trim(),
        String(fd.get('credential') || ''),
      );
      applySessionUI(sess);
      closeAuthModal();
      window.location.reload();
    } catch (err) {
      if (errEl) {
        errEl.textContent = err instanceof Error ? err.message : 'Sign in failed';
        errEl.hidden = false;
      }
    }
  });

  const modalSignUp = document.getElementById('rbx-modal-signup-form') as HTMLFormElement | null;
  modalSignUp?.addEventListener('submit', async (e) => {
    e.preventDefault();
    const fd = new FormData(modalSignUp);
    const errEl = document.getElementById('rbx-modal-auth-error');
    if (errEl) errEl.hidden = true;
    try {
      const sess = await AccountApi.signup(
        String(fd.get('account') || '').trim(),
        String(fd.get('displayName') || '').trim(),
        String(fd.get('credential') || ''),
      );
      applySessionUI(sess);
      closeAuthModal();
      window.location.reload();
    } catch (err) {
      if (errEl) {
        errEl.textContent = err instanceof Error ? err.message : 'Sign up failed';
        errEl.hidden = false;
      }
    }
  });

  // Chat drawer collapse/expand with immediate refresh on open
  const chatDrawer = document.getElementById('rbx-chat-drawer');
  const chatHeader = document.getElementById('rbx-chat-header');
  const toggleChatDrawer = () => {
    if (!chatDrawer) return;
    const nextOpen = chatDrawer.dataset.open !== 'true';
    chatDrawer.dataset.open = nextOpen ? 'true' : 'false';
    if (chatHeader) chatHeader.setAttribute('aria-expanded', nextOpen ? 'true' : 'false');
    if (nextOpen) {
      if (!chatWs || chatWs.readyState === WebSocket.CLOSED) {
        chatReconnectAttempt = 0;
        connectChatRealtime();
      }
      if (activeChatConvId) void activeChatRender?.();
    }
  };
  chatHeader?.addEventListener('click', toggleChatDrawer);
  chatHeader?.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault();
      toggleChatDrawer();
    }
  });

  async function hydrateAuthedChrome(sess: AccountSession): Promise<void> {
    applySessionUI(sess);
    const [balRes, notifRes, msgRes, tradeRes, friendsRes] = await Promise.allSettled([
      MarketApi.balanceMe(1),
      SocialApi.unreadNotifications(),
      SocialApi.unreadMessages(),
      MarketApi.inboundTradeCount(),
      SocialApi.friends(),
    ]);

    if (balRes.status === 'fulfilled') {
      const balEl = document.getElementById('rbx-robux-balance');
      if (balEl) balEl.textContent = formatCompact(balRes.value.balanceUnits);
    }
    if (notifRes.status === 'fulfilled' && notifRes.value.count > 0) {
      const el = document.getElementById('rbx-notif-badge');
      if (el) {
        el.textContent = String(notifRes.value.count);
        el.hidden = false;
      }
    }
    if (msgRes.status === 'fulfilled' && msgRes.value.count > 0) {
      const el = document.getElementById('rbx-msg-badge');
      if (el) {
        el.textContent = String(msgRes.value.count);
        el.hidden = false;
      }
    }
    if (tradeRes.status === 'fulfilled' && tradeRes.value.count > 0) {
      const el = document.getElementById('rbx-trade-badge');
      if (el) {
        el.textContent = String(tradeRes.value.count);
        el.hidden = false;
      }
    }
    if (friendsRes.status === 'fulfilled') {
      renderChatFriends(friendsRes.value.data || []);
    }
  }

  // Smoothly transition TopNav & Sidebar when a Guest claims their account
  window.addEventListener('rbx:account-claimed', (ev) => {
    const claimed = (ev as CustomEvent<AccountSession>).detail;
    if (claimed && (claimed.userId || claimed.username)) {
      void hydrateAuthedChrome(claimed);
    } else {
      void (async () => {
        try {
          const sess = await AccountApi.getSession();
          await hydrateAuthedChrome(sess);
        } catch {
          // ignore
        }
      })();
    }
  });

  // Hydrate live session, balance, unread counts, and chat friends.
  // Guest sessions intentionally keep TopNav & Sidebar visually logged out (data-auth="guest").
  void (async () => {
    try {
      const me = await fetchAccountMe();
      if (!me.authenticated || me.isGuest) {
        applySessionUI(null);
        return;
      }
      const sess = await AccountApi.getSession();
      await hydrateAuthedChrome(sess);
    } catch {
      applySessionUI(null);
    }
  })();
}
