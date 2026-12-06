import { el } from '../core/dom.js';

/**
 * ActionRow(title, description, control): one action in an ActionList.
 *
 * The button's own label names the action; the description becomes its
 * tooltip. Destructive actions keep the description visible next to the
 * button, because the consequence is the point.
 */
export function ActionRow(title, description, control) {
    const destructive = !!(control && control.classList && [...control.classList].some(c => c.startsWith('btn-destructive')));
    if (control && description && !control.getAttribute('title')) control.setAttribute('title', description);
    return el('div', { class: `action-item${destructive ? ' is-destructive' : ''}`, 'data-action': title },
        destructive && description ? el('p', { class: 'action-note' }, description) : null,
        control);
}

/** ActionList(...rows): a right-aligned toolbar of actions. */
export function ActionList(...rows) {
    return el('div', { class: 'action-list' }, ...rows.filter(Boolean));
}
