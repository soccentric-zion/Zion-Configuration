// Restart, switch off, and reset the device.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Button } from '../components/button.js';
import { confirmDialog, infoDialog, promptDialog } from '../components/modal.js';
import { ActionList, ActionRow } from '../components/action-row.js';

export function render(api, store) {
    async function reset(mode, label) {
        const typed = await promptDialog({ title: label, label: 'Type RESET to confirm. This cannot be undone.', confirmLabel: 'Reset' });
        if (typed !== 'RESET') { store.toast('Reset cancelled'); return; }
        const result = await api.post('/api/v1/system/factory-reset', { confirm: 'RESET', mode });
        // Only ordered so far: the device clears itself while it starts.
        const factory = mode === 'settings+users';
        await infoDialog({ title: 'The reset is ordered, the device restarts', body: el('div', { class: 'stack' },
            el('p', {}, factory
                ? 'It erases everything while it starts. Its address can change. Open this page again in a few minutes: it asks for the new setup code. If it still asks for your user name, the reset has not happened.'
                : 'It clears its settings and logs while it starts. Its address can change, and the browser may warn about a new web certificate. Open this page again in a few minutes and sign in with your account. Then check that the settings are the defaults: only that shows that the reset has worked.'),
            ...(result.errors ? [el('p', {}, 'Some data of this web page could not be erased:'), ...result.errors.map(e => el('p', { class: 'mono' }, e))] : [])) });
        location.reload();
    }
    async function power(action, dialog) {
        if (!await confirmDialog({ ...dialog, variant: 'destructive' })) return;
        await api.post('/api/v1/system/power', { action });
        if (action === 'reboot') {
            const reason = await store.showReconnect();
            if (reason) store.toast(reason, 'error');
        }
        else await infoDialog({ title: 'The device is switching off', body: el('p', {}, 'This page stops working. To start the device again, disconnect its power and connect it again.') });
    }
    const button = (mode, label) => Button({ variant: 'destructive-outline', onClick: () => reset(mode, label) }, label);

    return el('div', { class: 'system-control-page' },
        el('div', { class: 'page-header' }, el('h1', {}, 'Power and reset')),
        Card({ title: 'Power', subtitle: 'Everything the device does stops.' }, ActionList(
            ActionRow('Reboot', 'Restart the device. This page waits for it.', Button({
                variant: 'outline',
                onClick: () => power('reboot', { title: 'Reboot the device?', description: 'Everything the device does stops until it is back. Sign in again afterwards.', confirmLabel: 'Reboot' }),
            }, 'Reboot')),
            ActionRow('Power off', 'Shut the device down. Somebody at the device must start it again.', Button({
                variant: 'destructive-outline',
                onClick: () => power('poweroff', { title: 'Power off the device?', description: 'It cannot be switched on again from here.', confirmLabel: 'Power off' }),
            }, 'Power off')))),
        Card({ title: 'Reset to defaults', subtitle: 'The device restarts and everybody is signed out. The network settings go back to defaults too.' }, ActionList(
            ActionRow('System reset', 'Erase all settings, logs and the web certificate. The user accounts, the pairing with HQ, the WireGuard keys and the backups stay.', button('settings', 'System reset')),
            ActionRow('Factory reset', 'Erase everything but the identity of the device: settings, logs, backups, the pairing with HQ and all user accounts. A new setup code is needed afterwards.', button('settings+users', 'Factory reset')))));
}
