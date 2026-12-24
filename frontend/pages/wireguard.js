// WireGuard tunnels. The device makes the private key itself; only the public
// key is shown.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { ListEditor } from '../components/list-editor.js';
import { formDialog } from '../components/modal.js';
import { markDirty } from '../core/dirty-guard.js';
import { compact, loadSettings, numberOf, saveSettings, splitList } from '../core/settings.js';

function TunnelCard({ tunnel, publicKey, onRemove }) {
    const enabled = Toggle({ label: 'Enabled', checked: tunnel.enabled !== false });
    const addresses = Field({ label: 'Addresses in the tunnel', value: (tunnel.addresses || []).join(', '), placeholder: '10.8.0.2/24', help: 'With prefix length. Separate several with commas.' });
    const port = Field({ label: 'Listen port', type: 'number', value: tunnel.listen_port, placeholder: 'Any', help: 'Needed when peers connect to this device.' });
    const mtu = Field({ label: 'MTU', type: 'number', value: tunnel.mtu, placeholder: 'Default' });
    const error = el('p', { class: 'field-error', role: 'alert', hidden: true });
    const peers = ListEditor({
        items: tunnel.peers || [], name: 'peer', empty: 'No peers: nothing can connect yet.',
        columns: [
            ['Public key', p => el('code', { class: 'mono' }, p.public_key)],
            ['Endpoint', p => p.endpoint || 'Connects to this device'],
            ['Allowed IPs', p => (p.allowed_ips || []).join(', ')],
            ['Preshared key', p => (p.preshared_key ? 'Set' : 'None')],
        ],
        fields: p => [
            { key: 'public_key', label: 'Public key of the peer', value: p && p.public_key, required: true },
            { key: 'endpoint', label: 'Endpoint', value: p && p.endpoint, placeholder: 'vpn.example.com:51820', help: 'Leave empty when the peer connects to this device.' },
            { key: 'allowed_ips', label: 'Allowed IPs', value: p && (p.allowed_ips || []).join(', '), placeholder: '10.8.0.0/24', required: true, help: 'Networks reached through this peer.' },
            { key: 'preshared_key', label: 'Preshared key', type: 'password', placeholder: p && p.preshared_key ? 'Leave empty to keep the stored one' : 'Optional' },
            { key: 'keepalive_s', label: 'Keepalive (s)', type: 'number', value: p && p.keepalive_s, help: '25 keeps a connection through NAT open.' },
        ],
        toItem(v, old) {
            if (!v.public_key.trim() || !splitList(v.allowed_ips).length) throw new Error('Enter the public key and the allowed IPs');
            // A stored preshared key belongs to the peer it was entered for.
            const kept = old && old.public_key === v.public_key.trim() ? old.preshared_key : '';
            return compact({
                public_key: v.public_key.trim(), endpoint: v.endpoint.trim(), allowed_ips: splitList(v.allowed_ips),
                preshared_key: v.preshared_key.trim() || kept, keepalive_s: numberOf(v.keepalive_s),
            });
        },
    });
    return {
        name: tunnel.name,
        element: Card({
            title: tunnel.name,
            actions: Button({ variant: 'destructive-outline', size: 'sm', title: `Remove ${tunnel.name}`, onClick: onRemove }, 'Remove'),
        },
            el('div', { class: 'row' }, el('span', { class: 'field-label' }, 'Public key of this device'),
                publicKey ? el('code', { class: 'mono' }, publicKey) : el('span', { class: 'muted' }, 'Not reported by the device yet')),
            enabled.wrap,
            el('div', { class: 'form-grid' }, addresses.wrap, port.wrap, mtu.wrap),
            peers.element, error),
        get: () => ({
            name: tunnel.name, enabled: enabled.get(), addresses: splitList(addresses.get()),
            ...compact({ listen_port: numberOf(port.get()), mtu: numberOf(mtu.get()) }), peers: peers.get(),
        }),
        sinks: path => ({
            [path]: { setError(message) { error.textContent = message; error.hidden = !message; } },
            [`${path}/addresses`]: addresses, [`${path}/listen_port`]: port, [`${path}/mtu`]: mtu,
            ...peers.errorSinks(`${path}/peers`),
        }),
    };
}

export async function render(api, store) {
    const [settings, status] = await Promise.all([
        loadSettings(store), api.get('/api/v1/settings/status').catch(() => ({})),
    ]);
    const publicKeys = new Map((status.wireguard || []).map(t => [t.name, t.public_key]));
    const host = el('div', { class: 'stack' });
    const empty = el('p', { class: 'muted' }, 'No tunnels yet.');
    let cards = [];
    function addCard(tunnel) {
        const card = TunnelCard({
            tunnel, publicKey: publicKeys.get(tunnel.name),
            onRemove: () => { cards = cards.filter(c => c !== card); card.element.remove(); empty.hidden = cards.length > 0; markDirty(); },
        });
        cards.push(card);
        host.appendChild(card.element);
        empty.hidden = true;
    }
    (settings.wireguard || []).forEach(addCard);

    async function save() {
        const sinks = {};
        cards.forEach((card, index) => Object.assign(sinks, card.sinks(`/wireguard/${index}`)));
        await saveSettings(store, { wireguard: cards.map(card => card.get()) }, sinks, 'WireGuard settings applied');
    }

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'WireGuard')),
        empty, host,
        Card({ title: 'Tunnels' }, ActionList(
            ActionRow('Add tunnel', 'The device creates its own key pair for each tunnel.', Button({
                variant: 'outline',
                onClick: async () => {
                    const v = await formDialog({ title: 'Add tunnel', confirmLabel: 'Add', fields: [{ key: 'name', label: 'Interface name', value: `wg${cards.length}`, required: true }] });
                    const name = v && v.name.trim();
                    if (!name) return;
                    if (cards.some(card => card.name === name)) { store.toast(`${name} already exists`, 'error'); return; }
                    addCard({ name, peers: [] });
                    markDirty();
                },
            }, 'Add tunnel')),
            ActionRow('Save and apply', 'Apply the tunnels on trial: confirm the change in time or it is taken back.', Button({ onClick: save }, 'Apply settings')))));
}
