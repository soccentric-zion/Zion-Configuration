// Security page (spec §4.8): session timeout, TLS identity + CSR
// generation, and certificate inventory (upload/delete).

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { Table } from '../components/table.js';
import { Badge } from '../components/badge.js';
import { EmptyState } from '../components/empty-state.js';
import { confirmDialog, formDialog, infoDialog } from '../components/modal.js';
import { ActionList, ActionRow } from '../components/action-row.js';

function downloadText(name, text) {
  const blob = new Blob([text], { type: 'text/plain' });
  const url = URL.createObjectURL(blob);
  const a = el('a', { href: url, download: name });
  document.body.appendChild(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

export async function render(api, store) {
  const [sec, certs] = await Promise.all([
    api.get('/api/v1/security'),
    api.get('/api/v1/security/certs').catch(() => []),
  ]);

  // ---------- Session ----------
  const idle = Field({ label: 'Session idle timeout (s)', type: 'number', value: sec.session_idle_timeout_secs || 900 });
  const configCard = Card({
    title: 'Sessions',
    footer: ActionList(ActionRow('Save session settings', 'Sign out users of this web page after this time without activity.', Button({
      onClick: async () => {
        await api.put('/api/v1/security', { ...sec, session_idle_timeout_secs: Number(idle.get()) || 0 });
        store.toast('Session settings saved', 'success');
      },
    }, 'Save'))),
  }, idle.wrap);

  // ---------- TLS identity: customer cert/key upload + CSR generator ----------
  const tlsCert = Field({ label: 'Certificate (PEM)', type: 'textarea', placeholder: '-----BEGIN CERTIFICATE-----\n…', help: 'Leaf cert first, then any intermediates. Replaces the self-signed identity.' });
  const tlsKey = Field({ label: 'Private key (PEM)', type: 'textarea', placeholder: '-----BEGIN PRIVATE KEY-----\n…', help: 'Must match the leaf cert above. Stored mode 0600.' });
  const tlsCard = Card({
    title: 'TLS identity',
    subtitle: 'Replace the per-device self-signed cert with a customer-provided cert/key pair.',
    footer: ActionList(ActionRow('Upload cert/key', 'Validate the pair and atomically replace the device TLS identity. The running listener keeps the old cert until the daemon restarts.', Button({
      onClick: async () => {
        if (!tlsCert.get().trim() || !tlsKey.get().trim()) { store.toast('Paste both the cert and the key', 'error'); return; }
        try {
          await api.post('/api/v1/security/tls', { cert: tlsCert.get(), key: tlsKey.get() });
          tlsCert.set(''); tlsKey.set('');
          await infoDialog({ title: 'Identity updated', body: el('div', { class: 'stack text-sm' }, el('p', {}, 'The cert/key pair was validated and written. Restart the WebConfig daemon (or reboot) for it to take effect — the running listener still serves the previous cert.'), el('p', { class: 'muted' }, 'A mismatched pair is rejected before anything is written, so a bad upload cannot break TLS on the next boot.')) });
          store.toast('TLS identity updated', 'success');
        } catch (e) { store.toast(e.message, 'error'); }
      },
    }, 'Upload'))),
  }, tlsCert.wrap, tlsKey.wrap);

  const cn = Field({ label: 'Common name', placeholder: 'device.example.com' });
  const csrOutput = el('div', { hidden: true });
  const csrCard = Card({ title: 'Generate CSR', subtitle: 'For a customer CA to sign.' },
    cn.wrap,
    ActionList(ActionRow('Generate CSR', 'Create a certificate signing request and private key for the supplied common name.', Button({
      onClick: async () => {
        if (!cn.get()) { store.toast('Enter a common name', 'error'); return; }
        const r = await api.post('/api/v1/security/csr', { cn: cn.get() });
        csrOutput.hidden = false;
        csrOutput.replaceChildren(
          el('div', { class: 'field-help' }, 'Send the CSR to your CA; keep the private key on this device.'),
          el('div', { class: 'row' },
            Button({ variant: 'outline', size: 'sm', title: 'Download the certificate signing request', onClick: () => downloadText('device.csr', r.csr) }, 'Download CSR'),
            Button({ variant: 'outline', size: 'sm', title: 'Download the private key and keep it protected', onClick: () => downloadText('device.key', r.private_key) }, 'Download private key')));
      },
    }, 'Generate'))),
    csrOutput);

  // ---------- Certificate store: inventory + upload/delete ----------
  const certRows = (certs || []).map(c => [
    c.id, Badge(c.kind, 'neutral'), c.subject, c.not_after,
    Button({ variant: 'outline', size: 'sm', title: 'Remove this certificate from the device store', onClick: async () => {
      if (await confirmDialog({ title: `Remove ${c.id}?`, description: 'Deletes the PEM file and its metadata from the device.', confirmLabel: 'Remove', variant: 'destructive' })) {
        try { await api.del(`/api/v1/security/certs/${encodeURIComponent(c.id)}`); store.toast(`${c.id} removed`, 'success'); store.reload(); }
        catch (e) { store.toast(e.message, 'error'); }
      }
    } }, 'Remove'),
  ]);
  const certsCard = Card({
    title: 'Certificates',
    subtitle: 'CA and client certificates for MQTT and VPN. Expiry dates feed the certificate alarm.',
    footer: ActionList(ActionRow('Upload certificate', 'Add a CA or client cert to the device store. The PEM is validated before it is saved.', Button({
      onClick: async () => {
        const v = await formDialog({
          title: 'Upload certificate',
          confirmLabel: 'Upload',
          fields: [
            { key: 'id', label: 'ID', placeholder: 'ca-root', help: 'Alphanumeric, dash, underscore only.', required: true },
            { key: 'kind', label: 'Kind', type: 'select', options: [{ value: 'ca', label: 'CA' }, { value: 'client', label: 'Client' }] },
            { key: 'subject', label: 'Subject', placeholder: 'CN=ca.example', required: true },
            { key: 'not_after', label: 'Expires', placeholder: '2026-08-23', help: 'ISO-8601 date — feeds the cert-expiry alert.', required: true },
            { key: 'pem', label: 'PEM', type: 'textarea', placeholder: '-----BEGIN CERTIFICATE-----\n…', required: true },
          ],
        });
        if (!v) return;
        if (!v.id || !v.subject || !v.pem || !v.not_after) { store.toast('Fill in every field', 'error'); return; }
        try { await api.post('/api/v1/security/certs', v); store.toast(`${v.id} uploaded`, 'success'); store.reload(); }
        catch (e) { store.toast(e.message, 'error'); }
      },
    }, 'Upload'))),
  }, certRows.length ? Table({ columns: ['ID', 'Kind', 'Subject', 'Expires', ''], caption: 'Certificates' }, certRows).element : EmptyState({ title: 'No certificates on file' }));

  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'Security')),
    configCard,
    el('div', { class: 'card-grid' }, tlsCard, csrCard, certsCard));
}