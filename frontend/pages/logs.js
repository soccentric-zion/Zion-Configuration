// Logs: journal viewer, journald storage policy, audit log and export.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { Table } from '../components/table.js';

export async function render(api, store) {
  let cfg;
  try {
    cfg = await api.get('/api/v1/logs/config');
  } catch (e) {
    cfg = { storage: 'volatile', max_size_bytes: 64 * 1024 * 1024, retention_days: 30 };
    store.toast(`Could not load log configuration: ${e.message}`, 'error');
  }
  let sources = [];
  try {
    sources = await api.get('/api/v1/logs/sources');
  } catch (e) {
    store.toast(`Could not load log sources: ${e.message}`, 'error');
  }

  const sourceRows = (Array.isArray(sources) ? sources : []).map(source => [
    el('strong', {}, source.label || source.id || 'Unknown'),
    el('code', {}, source.id || '—'),
    el('span', { class: 'source-description' }, source.description || '—'),
    el('span', { class: source.available ? 'badge badge-success' : 'badge badge-neutral' }, source.available ? 'Available' : 'Not in this image'),
  ]);
  const sourceList = Table({
    columns: ['Source', 'Identifier', 'Description', 'Status'],
    caption: 'Available log sources',
  }, sourceRows).element;
  const sourcesCard = Card({
    title: 'Available log sources',
    subtitle: 'What this image can provide.',
  }, sourceList);

  // ---------- Journal viewer ----------
  // Units come from the services this board allowlists; any other unit name
  // can still be typed.
  let units = [];
  try { units = (await api.get('/api/v1/services/health')).map(row => row.unit); } catch (_) { /* free text only */ }
  const unit = Field({ label: 'Service', placeholder: 'All services' });
  const unitList = el('datalist', { id: 'log-units' }, ...units.map(u => el('option', { value: u })));
  unit.input.setAttribute('list', 'log-units');
  const priority = Field({
    label: 'Lowest severity shown', type: 'select', value: '6',
    options: [
      { value: '0', label: 'Emergency' }, { value: '1', label: 'Alert' }, { value: '2', label: 'Critical' },
      { value: '3', label: 'Error' }, { value: '4', label: 'Warning' }, { value: '5', label: 'Notice' },
      { value: '6', label: 'Info' }, { value: '7', label: 'Debug (everything)' },
    ],
  });
  const limit = Field({
    label: 'Lines', type: 'select', value: '200',
    options: ['100', '200', '500', '1000', '5000'].map(v => ({ value: v, label: v })),
  });
  const pre = el('pre', { class: 'log-viewer' });

  async function loadLogs() {
    const q = new URLSearchParams();
    if (unit.get()) q.set('unit', unit.get());
    if (priority.get()) q.set('priority', priority.get());
    if (limit.get()) q.set('limit', limit.get());
    const r = await api.get(`/api/v1/logs?${q.toString()}`);
    pre.textContent = (r.lines || []).join('\n');
  }

  // Follow mode via SSE (spec §4.6): while on, append new journal lines as they
  // arrive. The backend streams a cursor-based `journal` event (new lines only,
  // no dupes); we render the MESSAGE field of each JSON line.
  let followSource = null;
  function stopFollow() {
    if (followSource) { followSource.close(); followSource = null; }
  }
  function startFollow() {
    stopFollow();
    followSource = api.eventSource('/api/v1/events');
    followSource.addEventListener('journal', (e) => {
      let lines = [];
      try { lines = JSON.parse(e.data); } catch (_) { return; }
      const rendered = (Array.isArray(lines) ? lines : [])
        .map(l => { try { return JSON.parse(l).MESSAGE ?? l; } catch (_) { return l; } });
      if (rendered.length) {
        pre.textContent += (pre.textContent ? '\n' : '') + rendered.join('\n');
        pre.scrollTop = pre.scrollHeight;
      }
    });
  }
  const followToggle = Toggle({
    label: 'Follow (live)', checked: false,
    onChange: v => v ? startFollow() : stopFollow()
  });
  store.registerCleanup(stopFollow);

  const viewerCard = Card({
    title: 'System logs',
    subtitle: 'Recent journal lines, filtered here; "Follow" streams new lines as they arrive.',
    footer: ActionList(
      ActionRow('Download export', 'Save the journal as a text file. With a unit set, only that unit is exported.', Button({
        variant: 'outline',
        onClick: async () => {
          const q = new URLSearchParams();
          if (unit.get()) q.set('unit', unit.get());
          const r = await api.get(`/api/v1/logs/download?${q.toString()}`);
          const name = unit.get() ? `${unit.get().replace(/[^A-Za-z0-9._-]/g, '_')}.log` : 'journal-export.log';
          downloadText(name, r.export || '');
        },
      }, 'Download export')),
      ActionRow('Clear viewer', 'Remove the currently displayed log lines without changing stored logs.', Button({ variant: 'outline', onClick: () => { pre.textContent = ''; } }, 'Clear')),
      ActionRow('Load logs', 'Fetch journal lines using the selected unit, priority, and limit filters.', Button({ onClick: loadLogs }, 'Load'))),
  }, el('div', { class: 'form-grid', 'data-no-dirty': '' }, unit.wrap, unitList, priority.wrap, limit.wrap), el('div', { 'data-no-dirty': '' }, followToggle.wrap), pre);

  // ---------- Journald config ----------
  const storage = Field({
    label: 'Storage', type: 'select', value: cfg.storage,
    options: [{ value: 'volatile', label: 'Volatile (ramdisk)' }, { value: 'persistent', label: 'Persistent (eMMC)' }],
  });
  const maxSize = Field({ label: 'Max size when persistent (bytes)', type: 'number', value: cfg.max_size_bytes });
  const retentionDays = Field({ label: 'Retention length (days)', type: 'number', value: cfg.retention_days || 30, help: 'Journald removes entries older than this limit. Use 0 for the system default.' });
  const configCard = Card({
    title: 'Log rotation',
    subtitle: 'Set retention by age and size for the local journal.',
    footer: ActionList(ActionRow('Save and apply', 'Apply the local journald storage settings.', Button({
      onClick: async () => {
        await api.put('/api/v1/logs/config', {
          ...cfg,
          storage: storage.get(),
          max_size_bytes: Number(maxSize.get()) || 0,
          retention_days: Number(retentionDays.get()) || 0,
        });
        store.toast('Logging config applied', 'success');
      },
    }, 'Save & apply'))),
  }, storage.wrap, maxSize.wrap, retentionDays.wrap);

  // ---------- Audit log ----------
  const auditPre = el('pre', { class: 'log-viewer' });
  async function loadAudit() {
    try {
      const entries = await api.get('/api/v1/logs/audit');
      auditPre.textContent = (entries || []).map(e => `${e.ts}  ${e.user}  ${e.action}${e.detail ? '  ' + e.detail : ''}`).join('\n');
    } catch (e) {
      auditPre.textContent = `Unable to load audit log: ${e.message}`;
      store.toast(`Could not load audit log: ${e.message}`, 'error');
    }
  }
  await loadAudit();
  const auditCard = Card({
    title: 'Audit log',
    subtitle: 'Every administrative action, append-only. Only a factory reset clears it.',
    footer: ActionList(
      ActionRow('Refresh audit log', 'Reload the recorded administrative actions from the device.', Button({ variant: 'outline', onClick: loadAudit }, 'Refresh')),
    ),
  }, auditPre);

  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'Logs')),
    viewerCard, configCard, auditCard, sourcesCard);
}

function downloadText(name, text) {
  const blob = new Blob([text], { type: 'text/plain' });
  const url = URL.createObjectURL(blob);
  const a = el('a', { href: url, download: name });
  document.body.appendChild(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
