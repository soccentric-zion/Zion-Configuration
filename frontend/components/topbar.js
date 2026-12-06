import { el } from '../core/dom.js';
import { icon } from '../core/icons.js';
import { Button } from './button.js';
import { LogoMark, PRODUCT_NAME } from './logo.js';

/** Topbar({ onToggleSidebar, onOpenPalette, onLogout, statusStrip }) -> { element, setTitle, setSession } */
export function Topbar({ onToggleSidebar, onOpenPalette, onLogout, statusStrip }) {
  const sectionCrumb = el('span', { class: 'page-crumb', hidden: true });
  const title = el('span', { class: 'page-title' }, '');
  const session = el('span', { class: 'topbar-session' });
  const desktopToggle = Button({
    variant: 'ghost', size: 'sm', icon: 'menu', title: 'Collapse navigation',
    onClick: onToggleSidebar,
  });
  desktopToggle.classList.add('sidebar-desktop-toggle');
  const mobileToggle = Button({
    variant: 'ghost', size: 'sm', icon: 'menu', title: 'Open navigation',
    onClick: onToggleSidebar,
  });
  mobileToggle.classList.add('sidebar-mobile-toggle');

  const brand = el('a', { class: 'topbar-brand', href: '#/overview', 'aria-label': `${PRODUCT_NAME} overview` },
    LogoMark(),
    el('span', { class: 'brand-text' }, PRODUCT_NAME));

  const searchTrigger = el('button', {
    type: 'button', class: 'btn btn-outline search-trigger', onclick: onOpenPalette,
    'aria-label': 'Search pages and actions', title: 'Search pages and actions (Ctrl K)',
  }, icon('search', { size: 15 }), el('span', { class: 'search-trigger-label' }, 'Search'),
    el('kbd', { class: 'cmdk-hint-kbd' }, 'Ctrl K'));
  const logoutButton = Button({
    variant: 'ghost', size: 'sm', icon: 'logout', title: 'Log out', onClick: onLogout,
  });
  logoutButton.classList.add('topbar-logout');

  const element = el('header', { class: 'topbar' },
    brand,
    desktopToggle,
    mobileToggle,
    el('div', { class: 'topbar-heading' }, sectionCrumb, title),
    el('div', { class: 'spacer' }),
    statusStrip ? statusStrip.element : null,
    searchTrigger,
    session,
    logoutButton);

  return {
    element,
    setTitle: (page, section) => {
      title.textContent = page;
      sectionCrumb.textContent = section || '';
      sectionCrumb.hidden = !section;
    },
    setSession: (username, role) => {
      session.textContent = username || '';
      session.title = username ? `Signed in as ${username} (${role || 'no role'})` : '';
    },
  };
}
