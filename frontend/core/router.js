// Hash-based router. Each route lazily imports its page module (native
// dynamic import — no bundler needed) and mounts the returned node into
// #view. Errors are caught and rendered inline rather than left as a stuck
// loading state.

import { el, mount } from './dom.js';
import { api } from './api.js';
import { Store } from './store.js';
import { isDirty, clearDirty, watchForEdits, setSaveHandler, saveDirtyPage } from './dirty-guard.js';
import { startProgress, finishProgress } from '../components/progress-bar.js';
import { choiceDialog } from '../components/modal.js';
import { PageSkeleton } from '../components/skeleton.js';
import { EmptyState } from '../components/empty-state.js';
import { NAV, ROUTE_IDS, routeMeta, sectionMeta, sectionPages } from '../pages/registry.js';
import { ChangesBar } from '../components/changes-bar.js';
import { PRODUCT_NAME } from '../components/logo.js';

let sidebarApi = null;
let topbarApi = null;
let current = null;
// The last hash we actually rendered — lets the hashchange guard below revert
// browser back/forward or a manual hash edit if the current page is dirty,
// the same way `go()` already guards programmatic navigation.
let lastHash = null;
// Set just before we change `location.hash` ourselves (confirmed navigation,
// or reverting an unconfirmed one) so the resulting hashchange event is
// treated as "just render", not re-guarded — otherwise the guard would fire
// on its own revert.
let suppressGuard = false;

export function initRouter({ sidebar, topbar }) {
  sidebarApi = sidebar;
  topbarApi = topbar;
  lastHash = location.hash;
  window.addEventListener('hashchange', handleHashChange);
}

/** Returns the route id, or `null` if the hash names a segment that isn't a
 * known route (an empty hash is the index route, not a 404 — only a
 * non-empty, unrecognized segment counts as "not found"). */
function parse() {
  const h = location.hash.replace(/^#\/?/, '').split('/')[0];
  if (!h) return 'overview';
  return ROUTE_IDS.includes(h) ? h : null;
}

/** Ask "discard unsaved changes?" and act on the answer. Returns true if the
 * caller should proceed with navigation (nothing dirty, or the user chose to
 * discard/save-and-continue), false if it should stay put (cancelled, or the
 * save itself failed). */
async function confirmDiscardIfDirty() {
  if (!isDirty()) return true;
  const choice = await choiceDialog({
    title: 'Discard unsaved changes?',
    description: 'You have edits on this page that haven’t been saved.',
    choices: [
      { value: 'cancel', label: 'Cancel', variant: 'outline' },
      { value: 'discard', label: 'Discard', variant: 'destructive' },
      { value: 'save', label: 'Save and continue' },
    ],
  });
  if (choice === 'cancel' || choice == null) return false;
  if (choice === 'save') {
    try {
      await saveDirtyPage();
    } catch (e) {
      console.error('[WebConfig] unable to save before navigation', e);
      return false;
    }
  }
  return true;
}

/** Programmatic navigation (sidebar, command palette). Guards unsaved edits. */
export async function go(route) {
  if (route === current) { renderCurrent(); return; }
  if (!(await confirmDiscardIfDirty())) return;
  suppressGuard = true;
  location.hash = `/${route}`;
}

/** hashchange fires for browser back/forward AND manual hash edits/plain
 * links — none of which go through `go()`, so this is the only place that
 * can catch them. The hash has already changed by the time this runs, so an
 * unconfirmed navigation is handled by reverting to `lastHash` first (to
 * keep the address bar/history in sync with what's actually rendered), then
 * re-applying the target hash only if the user confirms.
 */
async function handleHashChange() {
  if (suppressGuard) {
    suppressGuard = false;
    lastHash = location.hash;
    renderCurrent();
    return;
  }
  if (!isDirty()) {
    lastHash = location.hash;
    renderCurrent();
    return;
  }
  const targetHash = location.hash;
  const previousHash = lastHash;
  suppressGuard = true;
  location.hash = previousHash; // revert while we ask; resolves via the branch above

  if (!(await confirmDiscardIfDirty())) return; // stays reverted
  suppressGuard = true;
  location.hash = targetHash;
}

let changesBar = null;

/** Tabs for the other pages of the current section (none for a one-page section). */
function SectionTabs(sectionId, routeId) {
  const pages = sectionPages(sectionId, Store.context());
  if (pages.length < 2) return null;
  return el('nav', { class: 'section-tabs', 'aria-label': `${sectionMeta(sectionId).label} pages` },
    ...pages.map(page => el('a', {
      href: `#/${page.id}`,
      class: `section-tab${page.id === routeId ? ' active' : ''}`,
      'aria-current': page.id === routeId ? 'page' : null,
      onclick: (e) => {
        if (e.metaKey || e.ctrlKey || e.shiftKey || e.button === 1) return;
        e.preventDefault();
        go(page.id);
      },
    }, page.label)));
}

const SAVE_LABEL = /^(save\b|apply settings$)/i;
const APPLY_LABEL = /^apply\b/i;

/** Hide an action (and its toolbar / card) that the changes bar now covers. */
function absorbAction(button) {
  const item = button.closest('.action-item');
  if (!item) { button.hidden = true; return; }
  item.hidden = true;
  const list = item.closest('.action-list');
  if (list && ![...list.children].some(child => !child.hidden)) {
    list.hidden = true;
    const footer = list.closest('.card-footer');
    if (footer && ![...footer.children].some(child => !child.hidden)) footer.hidden = true;
    const card = list.closest('.card');
    const body = card && card.querySelector(':scope > .card-body');
    if (body && ![...body.children].some(child => !child.hidden)) card.hidden = true;
  }
}

/** Find the page's save action (and an apply action in the same card) and
 * replace both with one sticky changes bar. */
function attachChangesBar(view) {
  if (changesBar) { changesBar.destroy(); changesBar = null; }
  const buttons = [...view.querySelectorAll('button')];
  const saveButton = buttons.find(button => button.run && SAVE_LABEL.test(button.textContent.trim()));
  if (!saveButton) { view.dataset.noSave = '1'; return; }
  delete view.dataset.noSave;
  const card = saveButton.closest('.card');
  const applies = buttons.filter(button => button !== saveButton && button.run && APPLY_LABEL.test(button.textContent.trim())
    && button.closest('.card') === card);
  const applyButton = applies.length === 1 ? applies[0] : null;
  const label = /apply/i.test(saveButton.textContent) ? 'Save & apply' : null;
  setSaveHandler(async () => { await saveButton.run(); if (applyButton) await applyButton.run(); });
  changesBar = ChangesBar({
    save: () => saveButton.run(),
    apply: applyButton ? () => applyButton.run() : null,
    label,
    onDiscard: () => { clearDirty(); renderCurrent(); },
  });
  absorbAction(saveButton);
  if (applyButton) absorbAction(applyButton);
  view.appendChild(changesBar.element);
}

export async function renderCurrent() {
  const route = parse();
  current = route;
  const meta = route ? routeMeta(route) : null;
  if (sidebarApi) sidebarApi.setActive(meta ? meta.section : null, route);

  Store.clearTimers();
  Store.runCleanups();

  const view = document.getElementById('view');
  view.hidden = false;

  if (route == null) {
    if (topbarApi) topbarApi.setTitle('Not found');
    document.title = `Not found · ${PRODUCT_NAME}`;
    mount(view, EmptyState({
      iconName: 'alertTriangle',
      title: 'Page not found',
      description: `There's no page at "${location.hash.replace(/^#\/?/, '') || '/'}".`,
    }));
    return;
  }

  const section = sectionMeta(meta.section);
  if (topbarApi) topbarApi.setTitle(meta.label, section && section.label !== meta.label ? section.label : null);
  document.title = `${meta.label} · ${PRODUCT_NAME}`;

  const tabs = SectionTabs(meta.section, route);
  mount(view, el('div', { class: 'page-loading' }, tabs, PageSkeleton()));
  startProgress();

  if (meta.adminOnly && Store.role !== 'admin') {
    mount(view, tabs, EmptyState({ iconName: 'shield', title: 'Admin role required', description: 'Sign in as an administrator to view this page.' }));
    finishProgress();
    return;
  }

  try {
    const mod = await meta.loader();
    const node = await mod.render(api, Store);
    if (current !== route) return; // navigated away while loading
    node.classList.add('page-surface');
    mount(view, tabs, node);
    view.classList.remove('page-enter');
    void view.offsetWidth; // restart the animation on every navigation
    view.classList.add('page-enter');
    watchForEdits(view);
    attachChangesBar(view);
    // Move focus to the new page for screen-reader/keyboard users — a bare
    // hash change otherwise leaves focus stranded on the sidebar link.
    view.setAttribute('tabindex', '-1');
    view.focus({ preventScroll: true });
  } catch (e) {
    mount(view, tabs, EmptyState({ iconName: 'alertTriangle', title: 'Couldn’t load this page', description: e.message }));
  } finally {
    finishProgress();
  }
}

export { NAV };
