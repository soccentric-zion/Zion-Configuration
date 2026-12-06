// CAN interfaces declared by the board manifest: bitrate, CAN FD, listen-only
// and start-up behaviour. Bitrates are the standard rates; a non-standard
// value already on the device is kept and shown as "custom".

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { EmptyState } from '../components/empty-state.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { peripheralsOf, saveIo } from './hardware-utils.js';

const NOMINAL = [10000, 20000, 50000, 83333, 100000, 125000, 250000, 500000, 800000, 1000000];
const DATA = [1000000, 2000000, 4000000, 5000000, 8000000];

function rateLabel(bps) {
    return bps >= 1000000 ? `${bps / 1000000} Mbit/s` : `${bps / 1000} kbit/s`;
}

function rateField(label, current, presets) {
    const values = presets.includes(current) ? presets : [...presets, current].sort((a, b) => a - b);
    return Field({
        label, type: 'select', value: String(current),
        options: values.map(v => ({ value: String(v), label: presets.includes(v) ? rateLabel(v) : `${rateLabel(v)} (custom)` })),
    });
}

export async function render(api, store) {
    const data = await api.get('/api/v1/io');
    const peripherals = peripheralsOf(data, 'can');
    const subsystem = Toggle({ label: 'CAN enabled on this device', checked: data.config && data.config.can_enabled !== false });

    const rows = peripherals.map((peripheral) => {
        const existing = (data.config && data.config.can || []).find(item => item.name === peripheral.device) || {};
        const row = {
            peripheral, existing,
            enabled: Toggle({ label: 'Interface enabled', checked: existing.enabled !== false }),
            bitrate: rateField('Bitrate', existing.bitrate || 500000, NOMINAL),
            fd: Toggle({ label: 'CAN FD', checked: !!existing.fd }),
            dataBitrate: rateField('FD data bitrate', existing.data_bitrate || 2000000, DATA),
            listenOnly: Toggle({ label: 'Listen only (no ACK, no transmit)', checked: !!existing.listen_only }),
            upOnBoot: Toggle({ label: 'Bring up at boot', checked: existing.up_on_boot !== false }),
        };
        row.termination = peripheral.caps && peripheral.caps.termination_gpio;
        row.termState = Badge('Termination: unknown', 'neutral');
        return row;
    });

    // Children follow their parents: nothing is editable under a disabled
    // subsystem or interface, and the FD data rate only exists with FD on.
    function sync() {
        for (const row of rows) {
            const on = subsystem.get();
            const ifaceOn = on && row.enabled.get();
            row.enabled.input.disabled = !on;
            for (const t of [row.fd, row.listenOnly, row.upOnBoot]) t.input.disabled = !ifaceOn;
            row.bitrate.input.disabled = !ifaceOn;
            row.dataBitrate.input.disabled = !ifaceOn;
            row.dataBitrate.wrap.hidden = !row.fd.get();
            row.card.classList.toggle('is-off', !ifaceOn);
        }
    }

    const save = async () => {
        await saveIo(api, data, {
            can_enabled: subsystem.get(),
            can: rows.map(row => ({
                name: row.peripheral.device,
                enabled: row.enabled.get(),
                bitrate: Number(row.bitrate.get()) || 500000,
                fd: row.fd.get(),
                data_bitrate: row.fd.get() ? Number(row.dataBitrate.get()) || 0 : 0,
                listen_only: row.listenOnly.get(),
                restart_ms: row.existing.restart_ms || 100,
                up_on_boot: row.upOnBoot.get(),
            })),
        });
        store.toast('CAN settings saved', 'success');
    };
    const apply = async () => { await api.post('/api/v1/io/can/apply', {}); store.toast('CAN settings applied', 'success'); };

    for (const row of rows) {
        const termButton = row.termination ? Button({
            variant: 'outline', size: 'sm',
            onClick: async () => {
                const result = await api.post(`/api/v1/io/gpio/${encodeURIComponent(row.termination)}/toggle`, {});
                const on = !!result.value;
                row.termState.textContent = `Termination: ${on ? 'on (120 Ω)' : 'off'}`;
                row.termState.className = `badge badge-${on ? 'success' : 'neutral'}`;
                store.toast(`${row.peripheral.device} termination ${on ? 'on' : 'off'}`, 'success');
            },
        }, 'Switch termination') : null;
        row.card = Card({
            title: row.peripheral.human_name || row.peripheral.device,
            subtitle: row.peripheral.device,
            actions: row.termination ? [row.termState, termButton] : null,
        },
            el('div', { class: 'row', style: 'flex-wrap:wrap;gap:var(--space-5)' }, row.enabled.wrap, row.upOnBoot.wrap, row.fd.wrap, row.listenOnly.wrap),
            el('div', { class: 'form-grid' }, row.bitrate.wrap, row.dataBitrate.wrap));
        for (const input of [row.enabled.input, row.fd.input]) input.addEventListener('change', sync);
    }
    subsystem.input.addEventListener('change', sync);
    if (rows.length) sync();

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'CAN')),
        rows.length ? [
            Card({}, subsystem.wrap),
            ...rows.map(row => row.card),
            Card({ title: 'Apply', footer: ActionList(
                ActionRow('Save settings', 'Store the CAN configuration.', Button({ onClick: save }, 'Save settings')),
                ActionRow('Apply CAN', 'Bring the interfaces up with the saved settings.', Button({ variant: 'outline', onClick: apply }, 'Apply CAN'))) }),
        ] : EmptyState({ title: 'No CAN interfaces on this board' }));
}
