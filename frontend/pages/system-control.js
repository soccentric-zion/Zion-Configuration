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
        if (!result.factory_reset) {
            await infoDialog({ title: 'The reset is incomplete', body: el('div', { class: 'stack' }, el('p', {}, 'The device settings were reset, but some data of this web page is still there:'), ...result.errors.map(e => el('p', { class: 'mono' }, e))) });
            return;
        }
        if (result.restarting) {
            await infoDialog({ title: 'The device is restarting', body: el('p', {}, 'It erases everything during the start. Its address can change. Then open this page again and enter the new setup code.') });
            location.reload();
            return;
        }
        await infoDialog({ title: 'Reset done', body: el('p', {}, 'The device uses its default settings now, so its address can change. Switch it off and on to finish: it then makes a new web certificate.') });
        location.reload();
    }
    async function power(action, dialog) {
        if (!await confirmDialog({ ...dialog, variant: 'destructive' })) return;
        await api.post('/api/v1/system/power', { action });
        if (action === 'reboot') store.showReconnect();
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
        Card({ title: 'Reset to defaults', subtitle: 'Everybody is signed out. The network settings go back to defaults too.' }, ActionList(
            ActionRow('System reset', 'Erase all settings and logs. The user accounts stay.', button('settings', 'System reset')),
            ActionRow('Factory reset', 'Restart the device and erase everything but its identity: settings, logs, backups, the pairing with HQ and all user accounts. A new setup code is needed afterwards.', button('settings+users', 'Factory reset')))));
}
