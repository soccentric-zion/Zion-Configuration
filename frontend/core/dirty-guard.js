// Unsaved-changes guard. The router marks the page dirty on the first
// input/change inside #view; a successful mutating API call (the save
// action) clears it. Navigating away (hash change) or closing the tab while
// dirty prompts for confirmation instead of silently discarding edits.
// Listeners (the changes bar, the status strip) follow the dirty state.

let dirty = false;
let saveHandler = null;
const listeners = new Set();

function set(next) {
  if (dirty === next) return;
  dirty = next;
  for (const fn of listeners) fn(dirty);
}

export function markDirty() { set(true); }
export function clearDirty() { set(false); }
export function isDirty() { return dirty; }
export function onDirtyChange(fn) { listeners.add(fn); return () => listeners.delete(fn); }
export function setSaveHandler(handler) { saveHandler = handler; }
export function hasSaveHandler() { return !!saveHandler; }
export async function saveDirtyPage() {
  if (!saveHandler) throw new Error('This page does not provide a save action');
  await saveHandler();
}

// Edits inside these containers are not configuration (log filters, add-row
// forms, upload pickers) and must not raise the changes bar.
const IGNORE = '[data-no-dirty], .cmdk-dialog, .modal';

export function watchForEdits(container) {
  clearDirty();
  saveHandler = null;
  if (container.dataset.dirtyWatched) return; // #view persists across pages
  container.dataset.dirtyWatched = '1';
  const onEdit = (e) => {
    if (container.dataset.noSave) return; // nothing on this page to save
    if (e.target && e.target.closest && e.target.closest(IGNORE)) return;
    markDirty();
  };
  container.addEventListener('input', onEdit);
  container.addEventListener('change', onEdit);
}

export function installBeforeUnloadGuard() {
  window.addEventListener('beforeunload', (e) => {
    if (!dirty) return;
    e.preventDefault();
    e.returnValue = '';
  });
}
