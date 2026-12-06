// GPIO pins declared by the board manifest: start-up state for outputs and a
// live toggle. The daemon has no read-back endpoint, so a pin's level is
// shown once it has been toggled here, and "not read" until then.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { Table } from '../components/table.js';
import { EmptyState } from '../components/empty-state.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { peripheralsOf, saveIo } from './hardware-utils.js';

export async function render(api, store) {
    const data = await api.get('/api/v1/io');
    const peripherals = peripheralsOf(data, 'gpio');
    const subsystem = Toggle({ label: 'GPIO enabled on this device', checked: data.config && data.config.gpio_enabled !== false });

    const rows = peripherals.map((peripheral) => {
        const existing = (data.config && data.config.gpio || []).find(item => item.name === peripheral.id) || {};
        const direction = (peripheral.caps && peripheral.caps.direction) || existing.direction || 'out';
        return {
            peripheral, direction,
            activeLow: (peripheral.caps && peripheral.caps.active_low) || false,
            enabled: Toggle({ label: '', checked: existing.enabled !== false }),
            initial: Toggle({ label: '', checked: existing.initial_state === true }),
            level: Badge('Not read', 'neutral'),
        };
    });

    function sync() {
        for (const row of rows) {
            row.enabled.input.disabled = !subsystem.get();
            row.initial.input.disabled = !subsystem.get() || !row.enabled.get();
        }
    }
    subsystem.input.addEventListener('change', sync);
    for (const row of rows) row.enabled.input.addEventListener('change', sync);
    sync();

    const save = async () => {
        await saveIo(api, data, {
            gpio_enabled: subsystem.get(),
            gpio: rows.map(row => ({
                name: row.peripheral.id, enabled: row.enabled.get(), direction: row.direction, active_low: row.activeLow,
                initial_state: row.direction === 'out' ? row.initial.get() : null,
            })),
        });
        store.toast('GPIO settings saved', 'success');
    };

    const table = Table({ columns: ['Pin', 'Line', 'Direction', 'Enabled', 'High at boot', 'Level', ''], caption: 'GPIO pins' }, rows.map(row => [
        el('strong', {}, row.peripheral.human_name || row.peripheral.id),
        el('code', {}, row.peripheral.device),
        `${row.direction === 'out' ? 'Output' : 'Input'}${row.activeLow ? ', active low' : ''}`,
        row.enabled.wrap,
        row.direction === 'out' ? row.initial.wrap : el('span', { class: 'value-missing' }, 'Input'),
        row.direction === 'out' ? row.level : el('span', { class: 'value-missing' }, 'Not read'),
        row.direction === 'out' ? Button({
            variant: 'outline', size: 'sm',
            onClick: async () => {
                const result = await api.post(`/api/v1/io/gpio/${encodeURIComponent(row.peripheral.id)}/toggle`, {});
                const high = !!result.value;
                row.level.textContent = high ? 'High' : 'Low';
                row.level.className = `badge badge-${high ? 'success' : 'neutral'}`;
            },
        }, 'Toggle now') : '',
    ])).element;

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'GPIO')),
        rows.length ? [
            Card({}, subsystem.wrap),
            Card({ title: 'Pins', subtitle: '"Toggle now" changes the live level; it is not saved.' }, table),
            Card({ title: 'Apply', footer: ActionList(ActionRow('Save settings', 'Store GPIO start-up settings.', Button({ onClick: save }, 'Save settings'))) }),
        ] : EmptyState({ title: 'No GPIO pins on this board' }));
}
