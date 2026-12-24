// SSH access: on or off, and the keys that may sign in.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { ListEditor } from '../components/list-editor.js';
import { confirmDialog } from '../components/modal.js';
import { loadSettings, saveSettings } from '../core/settings.js';

const ROOT = '/ssh/authorized_keys';

/** One row per key -> the document's list of { user, keys }, and where each row went. */
function grouped(rows) {
    const list = [];
    const paths = rows.map(({ user, key }) => {
        let index = list.findIndex(entry => entry.user === user);
        if (index < 0) index = list.push({ user, keys: [] }) - 1;
        return `${ROOT}/${index}/keys/${list[index].keys.push(key) - 1}`;
    });
    return { list, paths };
}

export async function render(api, store) {
    const ssh = (await loadSettings(store)).ssh || {};
    const enabled = Toggle({ label: 'Accept SSH connections', checked: ssh.enabled === true });
    const keys = ListEditor({
        items: (ssh.authorized_keys || []).flatMap(({ user, keys: list }) => list.map(key => ({ user, key }))),
        name: 'key', empty: 'No keys: nobody can sign in over SSH.',
        columns: [
            ['User', k => k.user],
            ['Type', k => k.key.split(/\s+/)[0]],
            ['Comment', k => k.key.split(/\s+/).slice(2).join(' ') || '—'],
        ],
        fields: k => [
            { key: 'user', label: 'Login user', value: k && k.user, required: true, help: 'A user of the operating system. Not root.' },
            { key: 'key', label: 'Public key', type: 'textarea', value: k && k.key, placeholder: 'ssh-ed25519 AAAA… name@computer', required: true },
        ],
        toItem(v) {
            const item = { user: v.user.trim(), key: v.key.trim().replace(/\s+/g, ' ') };
            if (!item.user || !item.key) throw new Error('Enter the user and the public key');
            if (item.key.includes('PRIVATE KEY')) throw new Error('This is a private key. Paste the public key, the file that ends in .pub');
            return item;
        },
    });

    async function save() {
        if (ssh.enabled && !enabled.get() && !await confirmDialog({
            title: 'Turn SSH off?', description: 'Nobody can connect over SSH until it is turned on here again.',
            confirmLabel: 'Turn off and apply', variant: 'destructive',
        })) return;
        const { list, paths } = grouped(keys.get());
        const rows = keys.errorSinks(ROOT);
        const sinks = { [ROOT]: rows[ROOT] };
        paths.forEach((path, row) => {
            sinks[path] = rows[`${ROOT}/${row}`];
            // A message about the user goes to the first of their keys.
            const user = path.replace(/\/keys\/\d+$/, '/user');
            sinks[user] = sinks[user] || sinks[path];
        });
        await saveSettings(store, { ssh: { enabled: enabled.get(), authorized_keys: list } }, sinks, 'SSH settings applied');
    }

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'SSH')),
        Card({
            title: 'Remote shell',
            subtitle: 'Sign-in needs a key. Passwords are not accepted.',
            footer: ActionList(ActionRow('Save and apply', 'Use these settings now.', Button({ onClick: save }, 'Apply settings'))),
        }, el('div', { class: 'toggle-stack' }, enabled.wrap), keys.element));
}
