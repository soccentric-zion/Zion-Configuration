// Faults: conditions active right now. Thermal throttling from live
// telemetry, plus every alarm whose latest event is "fired". History lives
// on the Alarms page.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Table } from '../components/table.js';
import { EmptyState } from '../components/empty-state.js';
import { StatusDot } from '../components/badge.js';
import { activeAlarms } from '../components/status-strip.js';
import { describeRule } from './alerts.js';

export async function render(api) {
    const [vitals, alerts] = await Promise.all([
        api.get('/api/v1/monitoring/vitals'),
        api.get('/api/v1/alerts'),
    ]);
    const rules = new Map([...(alerts.default_rules || []), ...(alerts.rules || [])].map(r => [r.id, r]));
    const thermal = (vitals.temperatures || []).filter(zone => zone.throttled)
        .map(zone => [zone.zone, 'Thermal throttling', `${(zone.temp_millideg_c / 1000).toFixed(0)} °C`, '']);
    const fired = activeAlarms(alerts.history).map(event => [
        event.rule_id,
        rules.has(event.rule_id) ? describeRule(rules.get(event.rule_id)) : 'Alarm rule',
        String(event.value),
        el('span', { class: 'mono' }, event.ts),
    ]);
    const faults = [...thermal, ...fired];

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'Faults')),
        Card({ title: faults.length ? `${faults.length} active` : 'Nothing active' },
            faults.length
                ? Table({ columns: ['Source', 'Condition', 'Value', 'Since'], caption: 'Active faults' },
                    faults.map(([source, condition, value, since]) => [el('span', { class: 'row' }, StatusDot('bad'), source), condition, value, since])).element
                : EmptyState({ title: 'No active faults', description: 'No sensor is throttling and no alarm is firing.' })));
}
