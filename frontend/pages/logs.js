// Logs: the device's log sources, their retention, and the audit log.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { numberOf } from '../core/settings.js';

const LEVELS = ['TRACE', 'DEBUG', 'INFO', 'WARNING', 'ERROR', 'CRITICAL'].map(value => ({ value, label: value[0] + value.slice(1).toLowerCase() }));
const MAX_SHOWN = 5000;

/** Like dmesg: seconds since the device started, not the time of day. */
const lineText = l => `[${(l.uptime_ms / 1000).toFixed(3).padStart(12)}] ${l.level ? `${l.level.padEnd(8)} ` : ''}${l.message}`;

function ViewerCard(api, store, sources) {
  const source = Field({ label: 'Source', type: 'select', value: sources[0].name, options: sources.map(s => ({ value: s.name, label: s.name })) });
  const level = Field({ label: 'Lowest severity shown', type: 'select', value: 'INFO', options: LEVELS });
  const limit = Field({ label: 'Lines', type: 'select', value: '200', options: ['100', '200', '500', '1000'].map(v => ({ value: v, label: v })) });
  const pre = el('pre', { class: 'log-viewer' });
  let lines = [];

  function show(next) {
    lines = next.slice(-MAX_SHOWN);
    pre.textContent = lines.join('\n') || 'No lines.';
    pre.scrollTop = pre.scrollHeight;
  }
  async function load() {
    const q = new URLSearchParams({ source: source.get(), level: level.get(), limit: limit.get() });
    show((await api.get(`/api/v1/logs?${q}`)).lines.map(lineText));
  }

  let stream = null;
  function stop() { if (stream) { stream.close(); stream = null; } }
  function start() {
    stop();
    stream = api.eventSource(`/api/v1/logs/follow?${new URLSearchParams({ source: source.get() })}`);
    stream.addEventListener('line', (event) => show([...lines, lineText(JSON.parse(event.data))]));
    stream.addEventListener('failure', (event) => {
      stop();
      follow.input.checked = false;
      store.toast(JSON.parse(event.data), 'error');
    });
  }
  const follow = Toggle({ label: 'Follow new lines', checked: false, onChange: on => (on ? start() : stop()) });
  source.input.addEventListener('change', () => { if (stream) start(); load().catch(e => store.toast(e.message, 'error')); });
  store.registerCleanup(stop);
  load().catch((e) => { pre.textContent = e.message; });

  return Card({
    title: 'Device logs',
    subtitle: 'The number in front is the time in seconds since the device started. Lines from before the last start count from that start.',
    footer: ActionList(
      ActionRow('Load', 'Show the newest lines with these filters.', Button({ onClick: load }, 'Load')),
      ActionRow('Download', 'Save the lines shown above as a text file.', Button({ variant: 'outline', onClick: () => downloadText(`${source.get()}.log`, lines.join('\n')) }, 'Download'))),
  }, el('div', { class: 'form-grid', 'data-no-dirty': '' }, source.wrap, level.wrap, limit.wrap),
    el('div', { 'data-no-dirty': '' }, follow.wrap, el('p', { class: 'field-help' }, 'New lines come without their severity, so the severity filter does not apply to them.')), pre);
}

function RetentionCard(api, store, config) {
  const budget = Field({ label: 'Space for all logs (MB)', type: 'number', value: config.budget_bytes == null ? '' : Math.round(config.budget_bytes / 1e6), min: 1 });
  const rows = config.sources.map(s => ({
    name: s.name,
    level: Field({ label: `${s.name}: lowest severity kept`, type: 'select', value: s.level || 'INFO', options: LEVELS }),
    files: Field({ label: `${s.name}: old files kept`, type: 'number', value: s.retention_files, min: 0 }),
    old: s,
  }));
  const save = async () => {
    // Only what was edited is sent: the values shown are rounded.
    const patch = {};
    const megabytes = numberOf(budget.get());
    if (megabytes != null && String(megabytes) !== budget.initial) patch.budget_bytes = megabytes * 1e6;
    const sources = rows.map(({ name, level, files, old }) => {
      const change = { name };
      if (level.get() !== (old.level || 'INFO')) change.level = level.get();
      if (numberOf(files.get()) != null && numberOf(files.get()) !== old.retention_files) change.retention_files = numberOf(files.get());
      return change;
    }).filter(change => Object.keys(change).length > 1);
    if (sources.length) patch.sources = sources;
    if (!Object.keys(patch).length) return;
    await api.put('/api/v1/logs/config', patch);
    store.toast('Log settings applied', 'success');
  };
  budget.initial = budget.get();
  return Card({
    title: 'What is kept',
    footer: store.role === 'admin' ? ActionList(ActionRow('Save and apply', 'The oldest files are removed first.', Button({ onClick: save }, 'Apply settings'))) : null,
  }, el('div', { class: 'form-grid' }, budget.wrap, ...rows.flatMap(r => [r.level.wrap, r.files.wrap])));
}

function AuditCard(api) {
  const pre = el('pre', { class: 'log-viewer' });
  async function load() {
    try {
      const entries = await api.get('/api/v1/logs/audit');
      pre.textContent = entries.map(e => `${e.ts}  ${e.user}  ${e.action}${e.detail ? '  ' + e.detail : ''}`).join('\n');
    } catch (e) {
      pre.textContent = `Unable to load audit log: ${e.message}`;
    }
  }
  load();
  return Card({
    title: 'Audit log',
    subtitle: 'Every administrative action in this web page. Only a reset clears it.',
    footer: ActionList(ActionRow('Refresh audit log', 'Reload the recorded actions.', Button({ variant: 'outline', onClick: load }, 'Refresh'))),
  }, pre);
}

export async function render(api, store) {
  const failed = e => ({ failure: e.message });
  const [sources, config] = await Promise.all([
    api.get('/api/v1/logs/sources').catch(failed), api.get('/api/v1/logs/config').catch(failed),
  ]);
  const problem = (title, message) => Card({ title }, el('p', { class: 'error-text' }, message));
  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'Logs')),
    sources.failure ? problem('Device logs', sources.failure)
      : sources.length ? ViewerCard(api, store, sources) : problem('Device logs', 'The device has no log sources.'),
    config.failure ? problem('What is kept', config.failure) : RetentionCard(api, store, config),
    AuditCard(api));
}

function downloadText(name, text) {
  const url = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
  const a = el('a', { href: url, download: name });
  document.body.appendChild(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
