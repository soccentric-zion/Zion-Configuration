// Cameras of the board, read-only.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { EmptyState } from '../components/empty-state.js';
import { peripheralsOf } from './hardware-utils.js';

export async function render(api) {
    const cameras = peripheralsOf(await api.get('/api/v1/io'), 'camera');
    const caps = camera => Object.entries(camera.caps || {}).map(([key, value]) => `${key}: ${value}`).join(', ');
    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'Camera')),
        cameras.length
            ? el('div', { class: 'card-grid' }, ...cameras.map(camera => Card({ title: camera.human_name || camera.id, subtitle: camera.device },
                el('p', { class: 'muted' }, caps(camera) || 'No capabilities declared for this board.'))))
            : EmptyState({ title: 'No cameras on this board' }));
}
