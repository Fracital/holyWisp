/**
 * Roblox-parity toast / system feedback banner controller.
 * Matches captured `.alert-system-feedback .alert` (`top .4s ease`) and
 * `.toast-container` (`opacity ease-in-out .2s`) with ARIA live announcements
 * and reduced-motion support.
 */

import { MOTION, effectiveDuration } from './motion';

export type ToastTone = 'info' | 'success' | 'error' | 'warning';

export interface ToastOptions {
  durationMs?: number;
  dismissible?: boolean;
}

const MAX_VISIBLE_TOASTS = 4;

export function showParityToast(
  message: string,
  tone: ToastTone = 'info',
  options: ToastOptions = {},
): HTMLElement | null {
  const stack = document.getElementById('rbx-toast-stack');
  if (!stack) return null;

  // Enforce bounded stack so rapid notifications never overflow viewport
  while (stack.children.length >= MAX_VISIBLE_TOASTS) {
    stack.firstElementChild?.remove();
  }

  const el = document.createElement('div');
  el.className = 'rbx-toast';
  el.dataset.tone = tone;
  el.dataset.state = 'entering';
  el.setAttribute('role', tone === 'error' ? 'alert' : 'status');
  el.setAttribute('aria-live', tone === 'error' ? 'assertive' : 'polite');

  const textSpan = document.createElement('span');
  textSpan.className = 'rbx-toast-text';
  textSpan.textContent = message;
  el.appendChild(textSpan);

  const dismiss = () => {
    if (el.dataset.state === 'closing') return;
    el.dataset.state = 'closing';
    const exitMs = effectiveDuration(MOTION.toastExit.durationMs);
    if (exitMs === 0) {
      el.remove();
      return;
    }
    window.setTimeout(() => {
      el.remove();
    }, exitMs);
  };

  if (options.dismissible !== false) {
    const closeBtn = document.createElement('button');
    closeBtn.type = 'button';
    closeBtn.className = 'rbx-toast-close';
    closeBtn.setAttribute('aria-label', 'Dismiss notification');
    closeBtn.textContent = '×';
    closeBtn.addEventListener('click', dismiss);
    el.appendChild(closeBtn);
  }

  stack.appendChild(el);

  // Trigger enter transition on next animation frame
  window.requestAnimationFrame(() => {
    if (el.isConnected && el.dataset.state === 'entering') {
      el.dataset.state = 'open';
    }
  });

  const lifetime = options.durationMs ?? MOTION.toastAutoDismissMs;
  if (lifetime > 0) {
    window.setTimeout(dismiss, lifetime);
  }

  return el;
}
