/**
 * WAI-ARIA TabBar roving keyboard navigation (`ArrowLeft`/`ArrowRight`/`Home`/`End`)
 * and Accordion/Disclosure toggle (`aria-expanded` + smooth Foundation collapse).
 */

export function initTabInteractions(): () => void {
  const onKeyDown = (e: KeyboardEvent) => {
    const target = e.target as HTMLElement | null;
    if (!target || target.getAttribute('role') !== 'tab') return;
    const tablist = target.closest<HTMLElement>('[role="tablist"]');
    if (!tablist) return;

    const tabs = Array.from(
      tablist.querySelectorAll<HTMLElement>('[role="tab"]:not([disabled])'),
    ).filter((el) => !el.hidden);
    if (tabs.length < 2) return;

    const currentIdx = tabs.indexOf(target);
    if (currentIdx === -1) return;

    let nextIdx = -1;
    if (e.key === 'ArrowRight') nextIdx = (currentIdx + 1) % tabs.length;
    else if (e.key === 'ArrowLeft') nextIdx = (currentIdx - 1 + tabs.length) % tabs.length;
    else if (e.key === 'Home') nextIdx = 0;
    else if (e.key === 'End') nextIdx = tabs.length - 1;

    if (nextIdx >= 0) {
      e.preventDefault();
      const nextTab = tabs[nextIdx];
      nextTab.focus({ preventScroll: true });
      nextTab.click();
    }
  };

  document.addEventListener('keydown', onKeyDown);
  return () => document.removeEventListener('keydown', onKeyDown);
}

export function initAccordionInteractions(): () => void {
  const onClick = (e: MouseEvent) => {
    const trigger = (e.target as HTMLElement | null)?.closest<HTMLElement>(
      '[data-accordion-trigger], .rbx-accordion-trigger',
    );
    if (!trigger) return;

    const expanded = trigger.getAttribute('aria-expanded') === 'true';
    const nextExpanded = !expanded;
    trigger.setAttribute('aria-expanded', nextExpanded ? 'true' : 'false');

    const panelId = trigger.getAttribute('aria-controls');
    const panel = panelId
      ? document.getElementById(panelId)
      : (trigger.nextElementSibling as HTMLElement | null);

    if (panel) {
      panel.dataset.open = nextExpanded ? 'true' : 'false';
      panel.setAttribute('aria-hidden', nextExpanded ? 'false' : 'true');
    }
  };

  document.addEventListener('click', onClick);
  return () => document.removeEventListener('click', onClick);
}
