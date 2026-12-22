import { escapeHtml, formatCompact, votePercent } from './api';
import type { CatalogEntry, TrendingEntry } from './api';

export function isSafeSameOriginImg(url?: string | null): boolean {
  if (!url || typeof url !== 'string') return false;
  return (url.startsWith('/') && !url.startsWith('//')) || url.startsWith('data:image/');
}

export function renderGameCardHtml(entry: CatalogEntry, wide = false): string {
  const pct = votePercent(entry.upvotes, entry.downvotes);
  const hasVotes = entry.upvotes + entry.downvotes > 0;
  const thumb = isSafeSameOriginImg(entry.thumbnail)
    ? `<img src="${escapeHtml(entry.thumbnail)}" alt="${escapeHtml(entry.title)}" class="rbx-game-thumb" loading="lazy" />`
    : `<div class="rbx-game-thumb-fallback" aria-hidden="true"></div>`;

  return `
    <a href="/games/${encodeURIComponent(String(entry.placeId))}" class="rbx-game-card">
      <div class="rbx-game-thumb-wrap${wide ? ' rbx-game-thumb-wrap--wide' : ''}">
        ${thumb}
      </div>
      <h3 class="rbx-game-title">${escapeHtml(entry.title)}</h3>
      <div class="rbx-game-creator">By ${escapeHtml(entry.author?.username || 'Creator')}</div>
      <div class="rbx-game-meta">
        <span>${hasVotes ? `${pct}% Rating` : 'New'}</span>
        <span>${formatCompact(entry.activePlayers)} Playing</span>
      </div>
      <div class="rbx-votebar" aria-label="Rating ${pct}%">
        <div class="rbx-votebar-track">
          <div class="rbx-votebar-fill" style="width:${pct}%"></div>
        </div>
      </div>
    </a>
  `;
}

export function renderTrendingCardHtml(entry: TrendingEntry, wide = false): string {
  let pct = 0;
  let hasVotes = false;
  if (typeof entry.likeRatio === 'number' && Number.isFinite(entry.likeRatio)) {
    pct = Math.round(entry.likeRatio * 100);
    hasVotes = true;
  } else if ((entry.upvotes ?? 0) + (entry.downvotes ?? 0) > 0) {
    pct = votePercent(entry.upvotes ?? 0, entry.downvotes ?? 0);
    hasVotes = true;
  }
  const extended = entry as TrendingEntry & { localIconUrl?: string; localThumbUrl?: string };
  const safeSrc = isSafeSameOriginImg(wide ? extended.localThumbUrl : extended.localIconUrl)
    ? (wide ? extended.localThumbUrl! : extended.localIconUrl!)
    : isSafeSameOriginImg(extended.localIconUrl)
      ? extended.localIconUrl!
      : isSafeSameOriginImg(extended.localThumbUrl)
        ? extended.localThumbUrl!
        : isSafeSameOriginImg(entry.iconUrl)
          ? entry.iconUrl!
          : isSafeSameOriginImg(entry.thumbnailUrl)
            ? entry.thumbnailUrl!
            : '';
  const thumb = safeSrc
    ? `<img src="${escapeHtml(safeSrc)}" alt="${escapeHtml(entry.title)}" class="rbx-game-thumb" loading="lazy" />`
    : `<div class="rbx-game-thumb-fallback" aria-hidden="true"></div>`;
  const badgeText = entry.year ? String(entry.year) : entry.era || '';
  const metaRight =
    typeof entry.playing === 'number' && entry.playing > 0
      ? `${formatCompact(entry.playing)} Playing`
      : typeof entry.visits === 'number' && entry.visits > 0
        ? `${formatCompact(entry.visits)} Visits`
        : entry.genre || 'Classic';

  return `
    <a href="/games/${encodeURIComponent(String(entry.placeId))}" class="rbx-game-card">
      <div class="rbx-game-thumb-wrap${wide ? ' rbx-game-thumb-wrap--wide' : ''}">
        ${thumb}
        ${badgeText ? `<span class="rbx-pill" style="position:absolute;top:6px;left:6px;background:rgba(25,27,29,0.82);color:#fff;font-size:11px;padding:1px 6px">${escapeHtml(badgeText)}</span>` : ''}
      </div>
      <h3 class="rbx-game-title">${escapeHtml(entry.title)}</h3>
      <div class="rbx-game-creator">By ${escapeHtml(entry.creator || 'Creator')}</div>
      <div class="rbx-game-meta">
        <span>${hasVotes ? `${pct}% Rating` : 'Classic'}</span>
        <span>${escapeHtml(metaRight)}</span>
      </div>
      <div class="rbx-votebar" aria-label="Rating ${pct}%">
        <div class="rbx-votebar-track">
          <div class="rbx-votebar-fill" style="width:${hasVotes ? pct : 85}%"></div>
        </div>
      </div>
    </a>
  `;
}

export function renderEmptyState(title: string, bodyHtml: string): string {
  return `
    <div class="rbx-empty">
      <h3>${escapeHtml(title)}</h3>
      <p>${bodyHtml}</p>
    </div>
  `;
}
