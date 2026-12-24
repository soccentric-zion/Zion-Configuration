// Clock: timezone and time servers. The device keeps its clock right through
// NTP; there is no manual clock.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { loadSettings, saveSettings, splitList } from '../core/settings.js';

// The browser's own list of IANA time zones.
function allTimezones() {
    try {
        return Intl.supportedValuesOf('timeZone');
    } catch (_) {
        return []; // a browser from before 2022: the current zone stays
    }
}

export async function render(api, store) {
    const [settings, manifest] = await Promise.all([
        loadSettings(store), api.get('/api/v1/manifest').catch(() => null),
    ]);
    const current = settings.timezone || 'UTC';
    const zones = [...new Set([current, 'UTC', ...allTimezones()])];
    const timezone = Field({
        label: 'Timezone', type: 'select', value: current,
        options: zones.map(zone => ({ value: zone, label: zone.replace(/_/g, ' ') })),
        help: 'Used for displayed times and scheduled operations.',
    });
    const servers = Field({
        label: 'Time servers (NTP)', value: ((settings.ntp || {}).servers || []).join(', '),
        placeholder: '0.pool.ntp.org, time.example.com', help: 'Separate several with commas.',
    });
    const save = () => saveSettings(store, {
        timezone: timezone.get(), ntp: { servers: splitList(servers.get()) },
    }, { '/timezone': timezone, '/ntp/servers': servers }, 'Time settings applied');

    return el('div', { class: 'time-page' },
        el('div', { class: 'page-header' }, el('h1', {}, 'Clock')),
        manifest && manifest.has_rtc === false
            ? el('div', { class: 'callout callout-warning' },
                el('div', {}, el('strong', {}, 'No battery-backed clock'),
                    el('div', { class: 'text-sm' }, 'This board loses the time when it is without power. Make sure that it reaches a time server.')))
            : null,
        Card({
            title: 'Time',
            footer: ActionList(ActionRow('Save and apply', 'Use these settings now.', Button({ onClick: save }, 'Apply settings'))),
        }, el('div', { class: 'form-grid' }, timezone.wrap, servers.wrap)));
}
