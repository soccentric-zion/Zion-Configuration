import { el } from '../core/dom.js';
import { icon } from '../core/icons.js';

/**
 * Sidebar({ sections, pagesOf, onNavigate }) -> { element, setActive, refresh }
 *
 * One entry per task section. A section opens the page last visited in it
 * (or its first page); the section's other pages are tabs above the content.
 * `pagesOf(sectionId)` returns the pages visible to this session, so a
 * section with none (e.g. no admin role, no declared hardware) is hidden.
 */
export function Sidebar({ sections, pagesOf, onNavigate }) {
  const links = new Map();
  const lastVisited = new Map();
  const nav = el('nav', { class: 'sidebar-nav', 'aria-label': 'Main' });
  let activeSection = null;

  function targetOf(sectionId) {
    const pages = pagesOf(sectionId);
    const last = lastVisited.get(sectionId);
    return pages.some(p => p.id === last) ? last : (pages[0] && pages[0].id);
  }

  function refresh() {
    links.clear();
    const items = sections.filter(section => pagesOf(section.id).length).map((section) => {
      // The real href keeps right-click / open-in-new-tab working; a plain
      // click goes through onNavigate so the unsaved-changes guard runs
      // before the page changes.
      const link = el('a', {
        href: `#/${targetOf(section.id)}`,
        class: 'sidebar-link',
        'data-section': section.id,
        onclick: (e) => {
          if (e.metaKey || e.ctrlKey || e.shiftKey || e.button === 1) return;
          e.preventDefault();
          const target = targetOf(section.id);
          if (target && onNavigate) onNavigate(target);
        },
      }, icon(section.icon), el('span', { class: 'label' }, section.label));
      links.set(section.id, link);
      return link;
    });
    nav.replaceChildren(...items);
    if (activeSection) markActive(activeSection);
  }

  function markActive(sectionId) {
    for (const [id, link] of links) {
      const isActive = id === sectionId;
      link.classList.toggle('active', isActive);
      if (isActive) link.setAttribute('aria-current', 'page');
      else link.removeAttribute('aria-current');
    }
  }

  /** setActive(sectionId, routeId): highlight the section, remember the page. */
  function setActive(sectionId, routeId) {
    activeSection = sectionId;
    if (sectionId && routeId) {
      lastVisited.set(sectionId, routeId);
      const link = links.get(sectionId);
      if (link) link.setAttribute('href', `#/${routeId}`);
    }
    markActive(sectionId);
  }

  const element = el('aside', { class: 'sidebar', id: 'sidebar' }, nav);
  refresh();
  return { element, setActive, refresh };
}
