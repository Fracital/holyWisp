export type RobloxIconName =
  | 'roblox-tilt'
  | 'robux'
  | 'robux-filled'
  | 'home'
  | 'charts'
  | 'charts-bars'
  | 'marketplace'
  | 'store'
  | 'create'
  | 'friends'
  | 'friends-filled'
  | 'messages'
  | 'chat'
  | 'inventory'
  | 'trade'
  | 'groups'
  | 'blog'
  | 'giftcards'
  | 'premium'
  | 'premium-filled'
  | 'notifications'
  | 'settings'
  | 'search'
  | 'thumb-up'
  | 'thumb-up-filled'
  | 'thumb-down'
  | 'thumb-down-filled'
  | 'playing'
  | 'verified'
  | 'play'
  | 'close'
  | 'close-filled'
  | 'minimize'
  | 'pip'
  | 'expand'
  | 'menu'
  | 'profile'
  | 'avatar'
  | 'wallet'
  | 'star'
  | 'star-filled'
  | 'globe'
  | 'chevron-left'
  | 'chevron-right'
  | 'female'
  | 'male'
  | 'smartphone'
  | 'external';

export const ROBLOX_ICON_SPRITE = '/icons/roblox/sprite.svg';

export function renderRobloxIcon(
  name: RobloxIconName,
  size = 16,
  className = '',
  label?: string,
): string {
  const cls = className ? `rbx-icon ${className}` : 'rbx-icon';
  const a11y = label
    ? `role="img" aria-label="${label.replace(/"/g, '&quot;')}"`
    : 'aria-hidden="true"';
  return `<svg class="${cls}" width="${size}" height="${size}" viewBox="0 0 32 32" fill="currentColor" ${a11y}><use href="${ROBLOX_ICON_SPRITE}#rbx-icon-${name}" /></svg>`;
}
