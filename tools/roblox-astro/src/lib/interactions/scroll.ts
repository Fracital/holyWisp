/**
 * Scroll helpers:
 * - Sticky topnav scrolled shadow/border state (`data-scrolled="true"`)
 * - Infinite scroll observer (`observeInfiniteScroll`) using IntersectionObserver
 */

export function initStickyHeaderScroll(): () => void {
  const header = document.querySelector<HTMLElement>('.rbx-topnav');
  if (!header) return () => {};

  let ticking = false;
  const update = () => {
    ticking = false;
    const scrolled = window.scrollY > 2;
    if (header.dataset.scrolled !== String(scrolled)) {
      header.dataset.scrolled = scrolled ? 'true' : 'false';
    }
  };

  const onScroll = () => {
    if (!ticking) {
      ticking = true;
      window.requestAnimationFrame(update);
    }
  };

  update();
  window.addEventListener('scroll', onScroll, { passive: true });
  return () => {
    window.removeEventListener('scroll', onScroll);
  };
}

export interface InfiniteScrollOptions {
  root?: Element | null;
  rootMargin?: string;
  threshold?: number;
}

/**
 * Triggers `onLoadMore` when `sentinel` enters the viewport margin (default 320px ahead).
 * Prevents overlapping loads while a fetch promise is in flight.
 */
export function observeInfiniteScroll(
  sentinel: HTMLElement,
  onLoadMore: () => Promise<boolean | void> | boolean | void,
  options: InfiniteScrollOptions = {},
): () => void {
  if (typeof IntersectionObserver === 'undefined') {
    return () => {};
  }

  let busy = false;
  let done = false;

  const observer = new IntersectionObserver(
    (entries) => {
      if (busy || done) return;
      if (!entries.some((entry) => entry.isIntersecting)) return;
      busy = true;
      sentinel.dataset.loading = 'true';
      Promise.resolve(onLoadMore())
        .then((hasMore) => {
          if (hasMore === false) {
            done = true;
            observer.disconnect();
          }
        })
        .catch(() => {
          // Keep observer active so user can retry on scroll
        })
        .finally(() => {
          busy = false;
          sentinel.dataset.loading = 'false';
        });
    },
    {
      root: options.root ?? null,
      rootMargin: options.rootMargin ?? '0px 0px 320px 0px',
      threshold: options.threshold ?? 0.01,
    },
  );

  observer.observe(sentinel);
  return () => observer.disconnect();
}

const THUMB_SELECTOR =
  '.rbx-game-thumb, .rbx-exp-thumb, .rbx-game-card img, .rbx-exp-card img, .rbx-item-card img';

function upgradeThumbnailElement(img: HTMLImageElement): void {
  if (img.loading === 'lazy') {
    img.loading = 'eager';
  }
  img.decoding = 'async';
  // If browser already deferred a lazy image before attribute flip, nudge decode
  if (!img.complete && img.getAttribute('src')) {
    const src = img.getAttribute('src')!;
    img.setAttribute('loading', 'eager');
    if (img.naturalWidth === 0) {
      img.src = src;
    }
  }
}

/**
 * Ensures card thumbnails in shelves, charts, and marketplace grids do not stay
 * stuck at `complete === false` / `naturalWidth === 0` due to `loading="lazy"`.
 * Watches dynamic renders (omni-bundle hydration, catalog filter updates) too.
 */
export function initEagerThumbnails(limit = 300): () => void {
  let upgraded = 0;

  const sweep = (root: ParentNode) => {
    const imgs = root.querySelectorAll<HTMLImageElement>(THUMB_SELECTOR);
    for (const img of imgs) {
      if (upgraded >= limit) break;
      if (img.dataset.rbxEager === '1') continue;
      img.dataset.rbxEager = '1';
      upgradeThumbnailElement(img);
      upgraded += 1;
    }
  };

  sweep(document);

  const observer = new MutationObserver((mutations) => {
    if (upgraded >= limit) {
      observer.disconnect();
      return;
    }
    for (const m of mutations) {
      for (const node of Array.from(m.addedNodes)) {
        if (!(node instanceof HTMLElement)) continue;
        if (node instanceof HTMLImageElement && node.matches(THUMB_SELECTOR)) {
          if (node.dataset.rbxEager !== '1') {
            node.dataset.rbxEager = '1';
            upgradeThumbnailElement(node);
            upgraded += 1;
          }
        } else {
          sweep(node);
        }
      }
    }
  });

  observer.observe(document.body, { childList: true, subtree: true });
  return () => observer.disconnect();
}
