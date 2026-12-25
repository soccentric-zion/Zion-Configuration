// Update: the two A/B slots as the update service reports them, and the update
// as numbered steps: send the package, install it into the standby slot,
// reboot into it, confirm it. All state is on the device, so a reload or a
// second browser shows the same step.

import { el, mount } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Button } from '../components/button.js';
import { Badge } from '../components/badge.js';
import { confirmDialog } from '../components/modal.js';
import { INSTALLING, updateStatus } from '../core/update-status.js';

const POLL_MS = 2000;
const HEALTH = {
    'confirmed': ['Confirmed', 'success'],
    'trial': ['On trial', 'warning'],
    'pending-boot': ['Starts at next boot', 'info'],
    'failed': ['Failed', 'destructive'],
};
const sleep = (ms) => new Promise(resolve => { setTimeout(resolve, ms); });
const megabytes = (n) => `${(n / 1e6).toFixed(1)} MB`;

function SlotCard(slot) {
    const [label, variant] = HEALTH[slot.health] || ['Health unknown', 'neutral'];
    return el('div', { class: `slot${slot.running ? ' is-running' : ''}` },
        el('div', { class: 'slot-head' },
            el('span', { class: 'slot-name' }, `Slot ${slot.name}`),
            slot.running ? Badge('Running', 'info') : Badge('Standby', 'neutral')),
        el('div', { class: 'slot-version' }, slot.os_version || 'Version not known'),
        el('div', { class: 'row', style: 'margin-top:var(--space-2);gap:var(--space-2)' },
            Badge(label, variant),
            slot.next_boot && !slot.running && slot.health !== 'pending-boot' ? Badge('Starts at next boot', 'info') : null));
}

function Progress(label) {
    const bar = el('progress', { max: 100, style: 'width:100%', 'aria-label': label });
    const text = el('p', { class: 'slot-meta' });
    return {
        element: el('div', {}, bar, text),
        set(percent, words) {
            if (percent == null) bar.removeAttribute('value'); else bar.value = percent;
            text.textContent = words;
        },
    };
}

/** Sends `file` piece by piece and returns the device's verdict on it. */
async function sendPackage(api, file, signal, onProgress) {
    const { upload_id: id, piece_bytes: size } = await api.post('/api/v1/updates/upload', { filename: file.name, size_bytes: file.size });
    const url = `/api/v1/updates/upload/${id}`;
    try {
        for (let at = 0; at < file.size;) {
            const piece = file.slice(at, at + size);
            for (let attempt = 1; ; attempt += 1) {
                if (signal.aborted) throw new Error('The upload was cancelled');
                try {
                    await api.putBytes(`${url}?offset=${at}`, piece, signal);
                    break;
                } catch (error) {
                    // An answer from the device is final; a dropped connection is not.
                    if (error.status || attempt === 4 || signal.aborted) throw error;
                    await sleep(1000 * attempt);
                }
            }
            at += piece.size;
            onProgress(at);
        }
        for (;;) {
            const state = await api.get(url);
            if (state.state === 'done') return state;
            if (state.state === 'failed') throw new Error(state.error);
            if (signal.aborted) throw new Error('The upload was cancelled');
            await sleep(1000);
        }
    } catch (error) {
        await api.del(url).catch(() => { /* the device drops an idle upload itself */ });
        throw signal.aborted ? new Error('The upload was cancelled') : error;
    }
}

export async function render(api, store) {
    const admin = store.role === 'admin';
    const slots = el('div', {});
    const steps = el('div', { 'data-no-dirty': '' });
    let sending = null; // AbortController of the upload this page runs
    let sent = null; // the verdict on the package sent from this page
    let failure = ''; // why the last upload from this page failed
    let drawn = ''; // what `steps` shows, so that a poll does not disturb it
    const sendBar = Progress('Upload');
    const installBar = Progress('Installation');

    const act = async (action, packageId = '') => {
        try {
            await api.post('/api/v1/updates/action', { action, package_id: packageId });
            if (action === 'install') updateStatus.installOrdered();
        } catch (error) {
            // No answer in time: the installation may well have started.
            if (action === 'install' && error.status === 504) updateStatus.installOrdered();
            throw error;
        }
        await refresh();
    };
    const restart = async (action, dialog) => {
        if (!await confirmDialog(dialog)) return;
        await api.post('/api/v1/updates/action', { action, package_id: '' });
        // The service answers before the restart, and that can still fail.
        const reason = await store.showReconnect(async () => {
            const status = await api.get('/api/v1/updates/status');
            return status.restart_failed ? status.detail : '';
        });
        if (reason) store.toast(`Not restarted: ${reason}`, 'error');
    };

    const file = el('input', { type: 'file', accept: '.swu', class: 'input' });
    async function send() {
        const chosen = file.files && file.files[0];
        if (!chosen) { store.toast('Choose an update file first', 'error'); return; }
        sending = new AbortController();
        sent = null;
        failure = '';
        sendBar.set(0, `Sending ${chosen.name}`);
        await refresh();
        try {
            sent = await sendPackage(api, chosen, sending.signal, (at) => sendBar.set(100 * at / chosen.size,
                at < chosen.size ? `${megabytes(at)} of ${megabytes(chosen.size)} sent` : 'Sent. The device is checking the signature.'));
            file.value = '';
        } catch (error) {
            failure = error.message;
        } finally {
            sending = null;
        }
        await refresh();
    }

    const Step = (state, title, text, ...body) => el('li', { class: `step${state ? ` is-${state}` : ''}` },
        el('h4', {}, title), el('p', {}, text), ...body.filter(Boolean));
    const Actions = (...buttons) => el('div', { class: 'step-actions' }, ...buttons.filter(Boolean));

    function drawSteps(status) {
        const running = status.slots.find(s => s.running);
        const standby = status.slots.find(s => !s.running);
        const trial = running && running.health === 'trial';
        const installing = status.phase in INSTALLING;
        const written = status.phase === 'awaiting-reboot';
        const ready = !!status.package_id && !installing && !written;
        const verdict = sent && sent.package_id === status.package_id ? sent : null;
        const refused = verdict && (!verdict.signature_valid || !verdict.compatible);
        const step = trial ? 'confirm' : written ? 'reboot' : installing || (ready && !sending) ? 'install' : 'send';
        const order = ['send', 'install', 'reboot', 'confirm'];
        const mark = (name) => (name === step ? 'current' : order.indexOf(name) < order.indexOf(step) ? 'done' : '');

        const key = JSON.stringify([step, status.phase, status.package_id, status.detail, !!sending, failure, verdict, running, standby]);
        installBar.set(status.phase === 'verifying' ? null : status.percent, `${INSTALLING[status.phase] || ''}${status.phase === 'verifying' ? '' : ` (${status.percent}%)`}`);
        if (key === drawn) return;
        drawn = key;
        const target = standby ? `slot ${standby.name}` : 'the standby slot';
        const into = trial ? `slot ${running.name}` : target; // already done, into the slot that runs now

        mount(steps, status.restart_failed ? el('p', { class: 'error-text', role: 'alert' }, `The restart failed: ${status.detail}. The device tries again every minute.`) : null,
            el('ol', { class: 'steps' },
            Step(mark('send'), 'Send an update file', 'A signed .swu file from this computer. Keep this page open until it has been sent.',
                sending ? sendBar.element : step === 'send' ? file : null,
                step === 'send' && status.phase === 'idle' && status.detail && !status.restart_failed ? el('p', { class: 'slot-meta' }, status.detail) : null,
                failure ? el('p', { class: 'error-text', role: 'alert' }, failure) : null,
                admin && sending ? Actions(Button({ variant: 'outline', onClick: () => sending && sending.abort() }, 'Stop sending')) : null,
                admin && !sending && step === 'send' ? Actions(Button({ onClick: send }, 'Send to device')) : null),
            Step(mark('install'), `Install into ${into}`, 'The running system is not touched and keeps working.',
                installing ? installBar.element : null,
                step === 'install' && verdict ? el('div', { class: 'row' },
                    Badge(verdict.version ? `Version ${verdict.version}` : 'Version not known', 'info'),
                    Badge(verdict.signature_valid ? 'Signature valid' : 'Signature not valid', verdict.signature_valid ? 'success' : 'destructive'),
                    Badge(verdict.compatible ? 'Made for this device' : 'Not made for this device', verdict.compatible ? 'success' : 'destructive')) : null,
                ...(step === 'install' && verdict ? verdict.warnings.map(w => el('p', { class: 'field-help' }, `Note: ${w}`)) : []),
                status.phase === 'failed' ? el('p', { class: 'error-text', role: 'alert' }, `The installation failed: ${status.detail || 'no reason given'}`)
                    : status.phase === 'cancelled' ? el('p', { class: 'slot-meta' }, 'The installation was cancelled.')
                    : ready && status.detail ? el('p', { class: 'slot-meta' }, status.detail) : null,
                admin && installing ? Actions(Button({ variant: 'outline', onClick: () => act('cancel') }, 'Cancel installation')) : null,
                admin && step === 'install' && ready ? Actions(
                    Button({ variant: 'outline', onClick: () => act('discard', status.package_id) }, 'Delete file'),
                    refused ? null : Button({ onClick: () => act('install', status.package_id) }, status.phase === 'failed' ? 'Try again' : 'Install')) : null),
            Step(mark('reboot'), `Reboot into ${into}`, 'The device is away for a minute or two. This page waits for it; sign in again afterwards.',
                written && status.detail && !status.restart_failed ? el('p', { class: 'slot-meta' }, status.detail) : null,
                admin && written ? Actions(Button({
                    onClick: () => restart('reboot', { title: 'Reboot into the new system?', description: 'Everything the device does stops until it is back.', confirmLabel: 'Reboot now' }),
                }, 'Reboot now')) : null),
            Step(mark('confirm'), 'Confirm the new system', trial
                ? `Slot ${running.name} is on trial. The device keeps it by itself once its health check has passed for a minute, and goes back to the old system if the check fails. You can decide earlier.`
                : 'The device keeps the new system once its health check passes, and goes back by itself if it does not.',
                admin && trial ? Actions(
                    Button({
                        variant: 'destructive-outline',
                        onClick: () => restart('rollback', { title: 'Go back to the previous system?', description: `The device reboots into ${target}${standby && standby.os_version ? ` (${standby.os_version})` : ''}.`, confirmLabel: 'Go back and reboot', variant: 'destructive' }),
                    }, 'Go back'),
                    Button({
                        onClick: async () => { await act('confirm'); store.toast('The new system is confirmed', 'success'); },
                    }, 'Keep this system')) : null)),
            admin && !trial && standby && standby.health === 'confirmed' && step === 'send' && !sending ? Actions(Button({
                variant: 'destructive-outline',
                onClick: () => restart('rollback', { title: `Go back to slot ${standby.name}?`, description: `The device reboots into ${standby.os_version || 'the other system'}.`, confirmLabel: 'Go back and reboot', variant: 'destructive' }),
            }, `Go back to slot ${standby.name}`)) : null);
    }

    function draw(answer) {
        const { status, miss } = updateStatus.take(answer);
        if (!status.available) {
            drawn = '';
            mount(slots, el('p', { class: 'row', role: 'status' }, Badge('Unavailable', 'warning'),
                el('span', {}, `The update service cannot be reached, so nothing is known about the slots. ${status.error || ''}`)));
            // An upload in progress stays visible; everything else needs the service.
            mount(steps, sending ? sendBar.element : null);
            return;
        }
        const hint = miss === 'waiting' ? el('p', { class: 'slot-meta', role: 'status' }, 'Waiting for the device. It is busy with the installation; this is the last known state.')
            : miss === 'lost' ? el('p', { class: 'row', role: 'status' }, Badge('Unavailable', 'warning'),
                el('span', {}, `The update service has not answered for a while. This is the last known state of the installation. ${answer.error || ''}`)) : null;
        mount(slots, hint, status.slots.length ? el('div', { class: 'slots' }, ...status.slots.map(SlotCard))
            : el('p', { class: 'not-reported' }, 'The update service reported no slots.'));
        drawSteps(status);
    }

    let busy = null;
    async function load() {
        let status;
        try {
            status = await api.get('/api/v1/updates/status');
        } catch (error) {
            status = { available: false, error: error.message, slots: [] };
        }
        draw(status);
    }
    async function refresh() {
        if (busy) await busy; // that answer may be older than the action
        busy = load();
        try { await busy; } finally { busy = null; }
    }

    await refresh();
    store.registerTimer(setInterval(() => { if (!busy) refresh(); }, POLL_MS));
    store.registerCleanup(() => { if (sending) sending.abort(); });

    const diagnostics = Button({
        variant: 'outline',
        onClick: async () => {
            const d = await api.get('/api/v1/updates/diagnostics');
            const url = URL.createObjectURL(new Blob([JSON.stringify(d, null, 2)], { type: 'application/json' }));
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
        slots,
        Card({ title: 'Install an update' }, steps),
        Card({ title: 'Diagnostics', subtitle: 'Journal excerpt, redacted configuration, update status, dmesg, network state, alarm history and audit log, as one JSON file.' },
            el('div', { class: 'step-actions' }, diagnostics)));
}
