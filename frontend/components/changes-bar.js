// Sticky bar at the bottom of a page with unsaved edits: one place to
// discard or save them, instead of separate Save and Apply cards on every
// page. Where a page saves and applies in two calls, the bar does both in
// order. Network pages keep their provisional apply + confirm window.

import { el } from '../core/dom.js';
import { onDirtyChange, isDirty } from '../core/dirty-guard.js';
import { Button } from './button.js';

/**
 * ChangesBar({ save, apply, label, onDiscard }) -> { element, destroy }
 * save: async () => void (required); apply: optional second step.
 */
export function ChangesBar({ save, apply, label, onDiscard }) {
  const text = el('span', { class: 'changes-bar-text' }, 'Unsaved changes on this page');
  const discard = Button({ variant: 'ghost', onClick: onDiscard }, 'Discard');
  const commit = Button({
    onClick: async () => {
      await save();
      if (apply) await apply();
    },
  }, label || (apply ? 'Save & apply' : 'Save changes'));
  const element = el('div', { class: 'changes-bar', role: 'region', 'aria-label': 'Unsaved changes', hidden: !isDirty() },
    el('span', { class: 'changes-bar-dot', 'aria-hidden': 'true' }), text, el('span', { class: 'spacer' }), discard, commit);
  const off = onDirtyChange((dirty) => { element.hidden = !dirty; });
  return { element, destroy: off };
}
