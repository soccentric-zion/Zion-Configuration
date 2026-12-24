// Firewall: input rules, port forwards and NAT.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Badge } from '../components/badge.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { ListEditor } from '../components/list-editor.js';
import { compact, loadSettings, numberOf, saveSettings, splitList } from '../core/settings.js';

const options = (...values) => values.map(value => ({ value, label: value }));

export async function render(api, store) {
    const firewall = (await loadSettings(store)).firewall || {};
    const enabled = Toggle({ label: 'Enable firewall', checked: firewall.enabled !== false });
    const rules = ListEditor({
        items: firewall.rules || [], name: 'rule', ordered: true, empty: 'No rules: only the connections below are accepted.',
        columns: [
            ['Action', r => Badge(r.action, r.action === 'allow' ? 'success' : 'destructive')],
            ['Protocol', r => r.protocol || 'any'],
            ['Ports', r => r.ports || 'all'],
            ['From', r => r.source || 'anywhere'],
            ['Interface', r => r.interface || 'all'],
            ['Comment', r => r.comment || ''],
        ],
        fields: r => [
            { key: 'action', label: 'Action', type: 'select', value: r ? r.action : 'allow', options: options('allow', 'deny') },
            { key: 'protocol', label: 'Protocol', type: 'select', value: (r && r.protocol) || 'tcp', options: options('tcp', 'udp', 'any') },
            { key: 'ports', label: 'Ports', value: r && r.ports, placeholder: '502 or 5000-5010,8883', help: 'Leave empty for all ports.' },
            { key: 'source', label: 'Source', value: r && r.source, placeholder: '192.168.1.0/24', help: 'Address or network. Leave empty for any.' },
            { key: 'interface', label: 'Interface', value: r && r.interface, help: 'Leave empty for all.' },
            { key: 'comment', label: 'Comment', value: r && r.comment },
        ],
        toItem: v => compact({ action: v.action, protocol: v.protocol, ports: v.ports.replace(/\s/g, ''), source: v.source.trim(), interface: v.interface.trim(), comment: v.comment.trim() }),
    });
    const forwards = ListEditor({
        items: firewall.port_forwards || [], name: 'port forward', empty: 'No ports are forwarded.',
        columns: [
            ['Port', f => `${f.listen_port}/${f.protocol}`],
            ['To', f => `${f.destination}:${f.destination_port}`],
            ['Interface', f => f.interface || 'all'],
            ['Comment', f => f.comment || ''],
        ],
        fields: f => [
            { key: 'protocol', label: 'Protocol', type: 'select', value: f ? f.protocol : 'tcp', options: options('tcp', 'udp') },
            { key: 'listen_port', label: 'Port on this device', type: 'number', value: f && f.listen_port, required: true },
            { key: 'destination', label: 'Target address', value: f && f.destination, placeholder: '192.168.50.20', required: true },
            { key: 'destination_port', label: 'Target port', type: 'number', value: f && f.destination_port, required: true },
            { key: 'interface', label: 'Incoming interface', value: f && f.interface, help: 'Leave empty for all.' },
            { key: 'comment', label: 'Comment', value: f && f.comment },
        ],
        toItem(v) {
            if (!v.listen_port || !v.destination || !v.destination_port) throw new Error('Enter both ports and the target address');
            return compact({ protocol: v.protocol, listen_port: numberOf(v.listen_port), destination: v.destination.trim(), destination_port: numberOf(v.destination_port), interface: v.interface.trim(), comment: v.comment.trim() });
        },
    });
    const masquerade = Field({ label: 'Masquerade on interfaces', value: (firewall.masquerade || []).join(', '), placeholder: 'end0', help: 'Networks behind this device reach others through its address on these interfaces.' });

    const save = () => saveSettings(store, {
        firewall: { enabled: enabled.get(), rules: rules.get(), masquerade: splitList(masquerade.get()), port_forwards: forwards.get() },
    }, { ...rules.errorSinks('/firewall/rules'), ...forwards.errorSinks('/firewall/port_forwards'), '/firewall/masquerade': masquerade }, 'Firewall settings applied');

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'Firewall')),
        Card({
            title: 'Incoming connections',
            subtitle: 'Checked from top to bottom; the first match decides. Everything else is refused.',
            footer: ActionList(ActionRow('Save and apply', 'Apply the firewall on trial: confirm it in time or it is taken back.', Button({ onClick: save }, 'Apply settings'))),
        }, el('div', { class: 'toggle-stack' }, enabled.wrap), rules.element,
            el('p', { class: 'field-help' }, 'Always accepted: this web page (8443, 80), ping, DHCP, the ports of WireGuard tunnels, and SSH while it is on. A rule that denies port 22 narrows SSH.')),
        Card({ title: 'Port forwards and NAT' }, forwards.element, masquerade.wrap));
}
