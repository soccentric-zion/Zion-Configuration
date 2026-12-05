// Values that can be missing. A dash alone does not say why; these do.

import { el } from '../core/dom.js';

/** Text for a value the device did not report. */
export function Missing(text = 'Not reported', title = 'The device did not report this value') {
  return el('span', { class: 'value-missing', title }, text);
}

/** Set a value element to `text`, or to a "no data" state when text is null. */
export function setValue(node, text, missingText = 'No data') {
  const missing = text == null || text === '';
  node.classList.toggle('value-missing', missing);
  node.textContent = missing ? missingText : String(text);
}

/** Facts list: shows reported values, then one line naming the unreported ones. */
export function Facts(pairs) {
  const shown = pairs.filter(([, v]) => v != null && v !== '' && v !== 'unknown');
  const missing = pairs.filter(([, v]) => v == null || v === '' || v === 'unknown').map(([k]) => k);
  return el('div', {},
    shown.length ? el('dl', { class: 'facts' }, ...shown.map(([k, v]) => el('div', {}, el('dt', {}, k), el('dd', {}, v)))) : null,
    missing.length ? el('p', { class: 'not-reported', style: shown.length ? 'margin-top:var(--space-4)' : null }, `Not reported by this device: ${missing.join(', ')}.`) : null);
}
