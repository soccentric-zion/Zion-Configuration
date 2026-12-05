// SSH daemon and serial console settings.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { confirmDialog } from '../components/modal.js';

export async function render(api, store) {
    const systemCfg = await api.get('/api/v1/system');
    const sshd = Toggle({ label: 'SSH daemon enabled', checked: systemCfg.ssh && systemCfg.ssh.sshd_enabled });
    const getty = Toggle({ label: 'Serial getty enabled', checked: systemCfg.ssh && systemCfg.ssh.serial_getty_enabled });
    const authKeys = Field({ label: 'Authorized keys (one per line)', type: 'textarea', value: systemCfg.ssh && systemCfg.ssh.authorized_keys });

    async function apply() {
        // Disabling sshd can sever the session the operator is using, and it
        // cannot be undone over SSH: confirm first.
        if (!sshd.get()) {
            const ok = await confirmDialog({
                title: 'Disable SSH daemon?',
                description: 'Disabling sshd stops the SSH service immediately. Any active SSH session — including this one, if you are connected over SSH — will be disconnected. You will need console or WebConfig access to re-enable it.',
                confirmLabel: 'Disable and apply',
                variant: 'destructive',
            });
            if (!ok) return;
        }
        await api.post('/api/v1/system/apply', {});
        store.toast('System settings applied', 'success');
    }

    // The Linux root password belongs with shell access, not with the app's
    // own user accounts. It takes effect at once, so it sits outside the
    // page's save flow and asks for confirmation.
    const rootPassword = Field({ label: 'New root password', type: 'password', help: 'At least 8 characters. Used for console and SSH password logins as root.' });
    const rootCard = el('div', { 'data-no-dirty': '' }, Card({
        title: 'Linux root password',
        footer: ActionList(ActionRow('Set root password', 'Replace the root password now. Existing sessions stay open.', Button({
            variant: 'destructive-outline',
            onClick: async () => {
                if (rootPassword.get().length < 8) { store.toast('Password must be at least 8 characters', 'error'); return; }
                if (!await confirmDialog({ title: 'Replace the root password?', description: 'The old password stops working immediately for console and SSH logins.', confirmLabel: 'Replace password', variant: 'destructive' })) return;
                await api.post('/api/v1/system/root-password', { password: rootPassword.get() });
                store.toast('Root password replaced', 'success');
                rootPassword.set('');
            },
        }, 'Set root password'))),
    }, rootPassword.wrap));

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'SSH & console')),
        Card({
            title: 'Remote shell and serial console',
            footer: ActionList(
                ActionRow('Apply to device', 'Apply the general system configuration to the running device.', Button({ variant: 'outline', onClick: apply }, 'Apply')),
                ActionRow('Save settings', 'Store SSH and console settings for the next apply.', Button({
                    onClick: async () => {
                        await api.put('/api/v1/system', { ...systemCfg, ssh: { sshd_enabled: sshd.get(), serial_getty_enabled: getty.get(), authorized_keys: authKeys.get() } });
                        store.toast('SSH settings saved', 'success');
                    }
                }, 'Save'))),
        }, el('div', { class: 'toggle-stack' }, sshd.wrap, getty.wrap), authKeys.wrap),
        rootCard);
}
