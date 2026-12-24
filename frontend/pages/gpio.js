// GPIO lines and LEDs of the device's hardware service.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { Table } from '../components/table.js';
import { EmptyState } from '../components/empty-state.js';

export async function render(api, store) {
    const pins = await api.get('/api/v1/io/pins');
    const set = (pin, value, label) => Button({
        variant: 'outline', size: 'sm', title: `${label}: ${pin.name}`,
        onClick: async () => {
            await api.put(`/api/v1/io/pins/${encodeURIComponent(pin.name)}`, { value });
            store.toast(`${pin.name}: ${label}`, 'success');
            store.reload();
        },
    }, label);
    const level = pin => (pin.error ? el('span', { class: 'error-text' }, pin.error)
        : Badge(pin.value ? 'High' : 'Low', pin.value ? 'success' : 'neutral'));
    const actions = (pin, on, off) => (pin.settable && store.role !== 'viewer'
        ? el('div', { class: 'table-actions' }, set(pin, true, on), set(pin, false, off)) : '');
    const lines = pins.filter(p => p.kind === 'gpio');
    const leds = pins.filter(p => p.kind === 'led');
    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'GPIO and LEDs')),
        pins.length ? null : EmptyState({ title: 'No GPIO lines or LEDs reported by the device' }),
        lines.length ? Card({ title: 'GPIO lines', subtitle: 'A new level stays until the device restarts.' },
            Table({ columns: ['Line', 'Level', ''], caption: 'GPIO lines' },
                lines.map(p => [p.name, level(p), actions(p, 'Set high', 'Set low')])).element) : null,
        leds.length ? Card({ title: 'LEDs', subtitle: 'The device does not report whether an LED is on.' },
            Table({ columns: ['LED', ''], caption: 'LEDs' },
                leds.map(p => [p.name, actions(p, 'Turn on', 'Turn off')])).element) : null);
}
