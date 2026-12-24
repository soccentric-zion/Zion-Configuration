// HQ link: pair this device with an HQ server, watch the link, unpair.
// The device service (istate) owns the link; this page only shows and asks.

import { el, mount } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { confirmDialog } from '../components/modal.js';

const POLL_MS = 3000;

const STATES = {
    unpaired: ['Not paired', 'neutral', 'This device does not report to an HQ.'],
    connecting: ['Connecting', 'info', 'Trying to reach HQ.'],
    online: ['Online', 'success', 'HQ receives this device’s telemetry, faults and alarms.'],
    offline: ['Offline', 'warning', 'HQ cannot be reached. The device works normally, keeps its data and tries again by itself.'],
    rejected: ['Rejected', 'destructive', 'HQ refuses this device. It was probably removed there. Unpair it, then pair again with a new token.'],
};

// What went wrong and what to do, for each error code of PairHq.
const PAIR_ERRORS = {
    'unreachable': 'HQ did not answer. Check the address and port, the network cable or Wi-Fi, and that a firewall allows outgoing connections to that port.',
    'tls': 'The HQ certificate could not be verified. If HQ uses a private CA, paste its CA certificate below, and check that the address matches the name in the certificate.',
    'token-invalid': 'HQ does not know this pairing token. Copy it again, completely, or create a new one in HQ.',
    'token-expired': 'This pairing token has expired. Create a new one in HQ and use it straight away.',
    'token-used': 'This pairing token was already used. Each token pairs one device; create a new one in HQ.',
    'already-paired': 'This device is already paired. Unpair it first.',
    'clock': 'The device clock is wrong, so the HQ certificate cannot be checked. Check the time servers under Time → Clock and wait until the clock is right, then try again.',
    'internal': 'The device could not complete the pairing.',
};

export function pairErrorText(error) {
    const text = PAIR_ERRORS[error.code];
    if (!text) return error.message;
    // The device's own words help support, and matter most for "internal".
    return error.message && error.message !== error.code ? `${text} (${error.message})` : text;
}

const row = (label, value) => el('div', {},
    el('div', { class: 'field-label' }, label), el('div', { class: 'mono' }, value));

function StatusBody(link) {
    const [label, variant, explanation] = STATES[link.state] || [link.state || 'Unknown', 'neutral', ''];
    const paired = link.state !== 'unpaired';
    return el('div', { class: 'stack' },
        el('div', { class: 'row' }, Badge(label, variant), el('span', {}, explanation)),
        paired ? el('div', { class: 'field-row' },
            row('HQ address', link.endpoint || 'Not reported'),
            row('Device ID', link.device_id || 'Not reported'),
            row('Last online', link.last_online_unix_ms ? new Date(link.last_online_unix_ms).toLocaleString() : 'Never'),
            row('Waiting to be sent', String(link.spool_pending)),
            row('Configuration revision from HQ', link.config_revision ? String(link.config_revision) : 'None')) : null,
        link.last_error && link.state !== 'online' ? el('p', { class: 'field-help' }, `Last error: ${link.last_error}`) : null);
}

export async function render(api, store) {
    const admin = store.role === 'admin';
    const status = el('div', { 'aria-live': 'polite' });
    const actions = el('div', {});
    let shown = null; // what `actions` currently offers: 'pair', 'unpair' or nothing

    const endpoint = Field({ label: 'HQ address', placeholder: 'hq.example.com', required: true, help: 'Host name or address. Port 50051 is used unless you add another, like hq.example.com:443.' });
    const token = Field({ label: 'Pairing token', required: true, help: 'Create it in HQ. It works once and expires.' });
    token.input.autocomplete = 'off';
    token.input.spellcheck = false;
    const ca = Field({ label: 'CA certificate (optional)', type: 'textarea', placeholder: '-----BEGIN CERTIFICATE-----\n…', help: 'Only if HQ uses a certificate from your own CA.' });
    const problem = el('p', { class: 'error-text', role: 'alert', hidden: true });

    const pairCard = Card({ title: 'Pair with HQ' },
        el('div', { class: 'stack', 'data-no-dirty': '' }, endpoint.wrap, token.wrap, ca.wrap, problem,
            el('div', { class: 'step-actions' }, Button({
                onClick: async () => {
                    problem.hidden = true;
                    try {
                        await api.post('/api/v1/hq/pair', { endpoint: endpoint.get(), pairing_token: token.get(), ca_pem: ca.get() });
                    } catch (error) {
                        problem.textContent = pairErrorText(error);
                        problem.hidden = false;
                        return;
                    }
                    token.set('');
                    store.toast('Paired with HQ', 'success');
                    await refresh();
                },
            }, 'Pair device'))));

    const unpairCard = Card({ title: 'Unpair', subtitle: 'The device stops reporting to HQ and deletes its HQ credential. Pairing again needs a new token.' },
        el('div', { class: 'step-actions' }, Button({
            variant: 'destructive-outline',
            onClick: async () => {
                if (!await confirmDialog({ title: 'Unpair from HQ?', description: 'HQ can no longer see or manage this device. Data that was not sent yet is not delivered.', confirmLabel: 'Unpair', variant: 'destructive' })) return;
                await api.post('/api/v1/hq/unpair', {});
                store.toast('Unpaired from HQ', 'success');
                await refresh();
            },
        }, 'Unpair device')));

    function offer(what) {
        if (!admin || what === shown) return; // keep what is being typed
        shown = what;
        mount(actions, what === 'pair' ? pairCard : what === 'unpair' ? unpairCard : null);
    }

    let busy = false;
    async function refresh() {
        if (busy) return;
        busy = true;
        try {
            const link = await api.get('/api/v1/hq/link');
            mount(status, StatusBody(link));
            offer(link.state === 'unpaired' ? 'pair' : 'unpair');
        } catch (error) {
            // Do not leave an old state on screen as if it were current.
            mount(status, el('div', { class: 'row' }, Badge('Unavailable', 'warning'),
                el('span', {}, `The device service cannot report the HQ link: ${error.message}`)));
        } finally {
            busy = false;
        }
    }

    await refresh();
    store.registerTimer(setInterval(refresh, POLL_MS));

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'HQ')),
        Card({ title: 'Link status' }, status),
        actions);
}
