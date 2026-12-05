// Update: the two A/B slots, then the update as numbered steps in the order
// they must happen. Choose a bundle → verify and write it to the inactive
// slot → reboot into it → confirm it, or the bootloader rolls back.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { confirmDialog } from '../components/modal.js';

function SlotCard(slot) {
    const state = slot.state === 'good' ? ['Good', 'success'] : slot.state === 'bad' ? ['Bad', 'destructive'] : ['Unknown', 'neutral'];
    return el('div', { class: `slot${slot.running ? ' is-running' : ''}` },
        el('div', { class: 'slot-head' },
            el('span', { class: 'slot-name' }, `Slot ${slot.slot}`),
            slot.running ? Badge('Running', 'info') : Badge('Standby', 'neutral')),
        el('div', { class: 'slot-version' }, slot.version || 'No version'),
        el('div', { class: 'row', style: 'margin-top:var(--space-2);gap:var(--space-2)' },
            Badge(state[0], state[1]),
            slot.confirmed ? Badge('Confirmed', 'success') : Badge('Not confirmed', slot.running ? 'warning' : 'neutral')));
}

export async function render(api, store) {
    const slots = (await api.get('/api/v1/updates/slots')) || [];
    const running = slots.find(s => s.running);
    const inactive = slots.find(s => !s.running);
    const needsConfirm = running && !running.confirmed;

    // Step state lives in the page: once a bundle is staged, the reboot step
    // becomes the current one.
    let staged = null;
    const steps = {};

    const bundleFile = el('input', { type: 'file', accept: '.raucb,application/octet-stream', class: 'input' });
    const path = Field({ label: 'Or a bundle already on the device', placeholder: '/data/updates/bundle.raucb' });
    const stagedNote = el('p', { class: 'slot-meta', hidden: true });

    function setStep(current) {
        const order = ['choose', 'reboot', 'confirm'];
        order.forEach((key, i) => {
            const idx = order.indexOf(current);
            steps[key].classList.toggle('is-done', i < idx);
            steps[key].classList.toggle('is-current', i === idx);
        });
        rebootButton.disabled = !staged;
    }

    async function onStaged(result) {
        const m = (result && result.manifest) || {};
        staged = m;
        stagedNote.hidden = false;
        stagedNote.textContent = `Written to slot ${inactive ? inactive.slot : 'standby'}: ${[m.platform, m.version].filter(Boolean).join(' ') || 'bundle'}. Verified and ready to boot.`;
        store.toast('Bundle verified and written to the standby slot', 'success');
        setStep('reboot');
    }

    const uploadButton = Button({
        onClick: async () => {
            const file = bundleFile.files && bundleFile.files[0];
            if (file) return onStaged(await api.upload('/api/v1/updates/upload', file));
            if (path.get()) return onStaged(await api.post('/api/v1/updates/install', { bundle_path: path.get() }));
            store.toast('Choose a bundle file or enter a path on the device', 'error');
        },
    }, 'Verify and write');

    const rebootButton = Button({
        variant: 'primary',
        onClick: async () => {
            if (!await confirmDialog({ title: 'Reboot into the new slot?', description: 'The device restarts into the updated slot. This page reconnects when it is back; then confirm the update.', confirmLabel: 'Reboot now' })) return;
            await api.post('/api/v1/updates/reboot-to-apply', {});
            store.showReconnect();
        },
    }, 'Reboot into update');

    const confirmButton = Button({
        variant: needsConfirm ? 'primary' : 'outline',
        onClick: async () => {
            if (!await confirmDialog({ title: `Confirm slot ${running ? running.slot : ''}?`, description: 'Marks the running image good. The bootloader will no longer roll back to the other slot.', confirmLabel: 'Confirm image' })) return;
            await api.post('/api/v1/updates/confirm', {});
            store.toast('Running image confirmed', 'success');
            store.reload();
        },
    }, needsConfirm ? 'Confirm this image' : 'Confirm again');

    steps.choose = el('li', { class: 'step' },
        el('h4', {}, 'Choose a signed bundle'),
        el('p', {}, 'The platform and signature are checked before anything is written. The running slot is never touched.'),
        el('div', { class: 'step-body', 'data-no-dirty': '' },
            el('label', { class: 'field' }, el('span', { class: 'field-label' }, 'Bundle file from this computer'), bundleFile),
            path.wrap,
            el('div', { class: 'step-actions' }, uploadButton),
            stagedNote));
    steps.reboot = el('li', { class: 'step' },
        el('h4', {}, `Reboot into slot ${inactive ? inactive.slot : 'standby'}`),
        el('p', {}, 'The connection drops for about a minute.'),
        el('div', { class: 'step-actions' }, rebootButton));
    steps.confirm = el('li', { class: 'step' },
        el('h4', {}, 'Confirm the new image'),
        el('p', {}, needsConfirm
            ? `Slot ${running.slot} is running but not confirmed. Check the device works, then confirm; otherwise the bootloader returns to the other slot after failed boots.`
            : 'After rebooting, check the device works and confirm, or it rolls back by itself.'),
        el('div', { class: 'step-actions' }, confirmButton));
    setStep(needsConfirm ? 'confirm' : 'choose');

    const diagnostics = Button({
        variant: 'outline',
        onClick: async () => {
            const d = await api.get('/api/v1/updates/diagnostics');
            const blob = new Blob([JSON.stringify(d, null, 2)], { type: 'application/json' });
            const url = URL.createObjectURL(blob);
            const a = document.createElement('a');
            a.href = url;
            a.download = `webconfig-diagnostics-${new Date().toISOString().replace(/[:.]/g, '-')}.json`;
            a.click();
            URL.revokeObjectURL(url);
            store.toast('Diagnostics downloaded', 'success');
        },
    }, 'Download diagnostics');

    return el('div', {},
        el('div', { class: 'page-header' }, el('h1', {}, 'Update')),
        slots.length ? el('div', { class: 'slots' }, ...slots.map(SlotCard)) : el('p', { class: 'not-reported' }, 'The device reported no update slots.'),
        Card({ title: 'Install an update' }, el('ol', { class: 'steps' }, steps.choose, steps.reboot, steps.confirm)),
        Card({ title: 'Diagnostics', subtitle: 'Journal excerpt, redacted configuration, slot status, dmesg, network state, alarm history and audit log, as one JSON file.' },
            el('div', { class: 'step-actions' }, diagnostics)));
}
