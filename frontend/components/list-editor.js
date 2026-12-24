// A table of entries that are added and edited in a dialog and saved with the
// page.

import { el } from '../core/dom.js';
import { markDirty } from '../core/dirty-guard.js';
import { Button } from './button.js';
import { Table } from './table.js';
import { formDialog } from './modal.js';

/**
 * ListEditor({ items, name, columns, fields, toItem, ordered, empty })
 * - columns: [[heading, item => cell]]
 * - fields(item|null): formDialog fields, with `value` for an existing item
 * - toItem(values, old): the item, or throws an Error to show
 * - ordered: entries can be moved up
 * -> { element, get, setError, errorSinks(prefix) }
 */
export function ListEditor({ items, name, columns, fields, toItem, ordered = false, empty }) {
  let list = items.map(item => ({ item, error: '' }));
  const body = el('div', { class: 'stack' });
  const error = el('p', { class: 'field-error', role: 'alert', hidden: true });

  async function edit(entry) {
    let values = null;
    let problem = '';
    for (;;) {
      const form = fields(entry ? entry.item : null)
        .map(f => (values ? { ...f, value: values[f.key] } : f));
      values = await formDialog({
        title: entry ? `Edit ${name}` : `Add ${name}`, confirmLabel: entry ? 'Change' : 'Add', fields: form, error: problem,
      });
      if (!values) return;
      try {
        const item = toItem(values, entry ? entry.item : null);
        if (entry) Object.assign(entry, { item, error: '' });
        else list.push({ item, error: '' });
        break;
      } catch (e) { problem = e.message; }
    }
    markDirty();
    draw();
  }

  const action = (label, title, onClick) => Button({ variant: 'link', size: 'sm', title, onClick }, label);

  function draw() {
    const rows = list.map((entry, index) => [
      ...columns.map(([, cell], i) => (i === 0 && entry.error
        ? el('div', {}, cell(entry.item), el('div', { class: 'field-error', role: 'alert' }, entry.error))
        : cell(entry.item))),
      el('div', { class: 'table-actions' },
        ordered && index > 0 ? action('Up', `Move this ${name} up`, () => {
          [list[index - 1], list[index]] = [list[index], list[index - 1]];
          markDirty(); draw();
        }) : null,
        action('Edit', `Edit this ${name}`, () => edit(entry)),
        action('Remove', `Remove this ${name}`, () => { list = list.filter(e => e !== entry); markDirty(); draw(); })),
    ]);
    body.replaceChildren(rows.length
      ? Table({ columns: [...columns.map(([heading]) => heading), ''], caption: `${name} list` }, rows).element
      : el('p', { class: 'muted' }, empty || `No ${name} yet.`));
  }
  draw();

  const setError = (message) => { error.textContent = message; error.hidden = !message; };
  return {
    element: el('div', { class: 'stack' }, body, error,
      el('div', {}, Button({ variant: 'outline', size: 'sm', onClick: () => edit(null) }, `Add ${name}`))),
    get: () => list.map(entry => entry.item),
    setError,
    /** Error targets for saveSettings: the list and each of its entries. */
    errorSinks(prefix) {
      const sinks = { [prefix]: { setError } };
      list.forEach((entry, index) => {
        sinks[`${prefix}/${index}`] = { setError(message) { entry.error = message; draw(); } };
      });
      return sinks;
    },
  };
}
