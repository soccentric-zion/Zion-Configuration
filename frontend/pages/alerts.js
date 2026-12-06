// Alarms: threshold rules written as sentences, notification targets, and
// the history of fired and cleared alarms. Default rules ship with the board
// manifest and are read-only here.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { Table } from '../components/table.js';
import { EmptyState } from '../components/empty-state.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { markDirty } from '../core/dirty-guard.js';

// Metrics the alarm engine evaluates (engine/src/alert.cpp).
const METRICS = {
  'temp': { label: 'Hottest temperature', unit: ' °C' },
  'temp.throttled': { label: 'Thermal throttling', unit: '', flag: true },
  'disk.pct': { label: 'Disk usage', unit: '%' },
  'memory.pct': { label: 'Memory usage', unit: '%' },
  'boot.watchdog': { label: 'Watchdog resets', unit: '', flag: true },
  'cert.*': { label: 'Days until any certificate expires', unit: ' days' },
};
const OPS = { '>': 'above', '<': 'below', '>=': 'at or above', '<=': 'at or below', '==': 'equal to', '!=': 'not equal to' };
const ACTIONS = { ui: 'show in UI', webhook: 'call webhooks', mqtt: 'publish to MQTT' };

function metricInfo(metric) {
  if (METRICS[metric]) return METRICS[metric];
  if (metric.startsWith('temp.')) return { label: `Temperature of ${metric.slice(5)}`, unit: ' °C' };
  if (metric.startsWith('cert.')) return { label: `Days until certificate ${metric.slice(5)} expires`, unit: ' days' };
  return { label: metric, unit: '' };
}

/** "Disk usage above 90% for 60 s → show in UI" */
export function describeRule(r) {
  const m = metricInfo(r.metric || '');
  const cond = m.flag && r.comparison === '>' && Number(r.threshold) === 0
    ? `${m.label} detected`
    : `${m.label} ${OPS[r.comparison] || r.comparison} ${r.threshold}${m.unit}`;
  const hold = r.duration_secs ? ` for ${r.duration_secs} s` : '';
  const acts = (r.actions || []).map(a => ACTIONS[a] || a).join(', ');
  return `${cond}${hold}${acts ? ` → ${acts}` : ''}`;
}

function ruleCell(r) {
  return el('div', {}, el('div', { class: 'rule-text' }, describeRule(r)), el('div', { class: 'rule-sub' }, r.id));
}

export async function render(api, store) {
  const data = await api.get('/api/v1/alerts');
  const rules = (data.rules || []).slice();
  const webhooks = (data.webhooks || []).slice();
  let mqttEventTopic = data.mqtt_event_topic || '';
  const enabled = Toggle({ label: 'Alarms enabled', checked: data.enabled === true });

  // ---------- Default rules (read-only, from the board manifest) --------
  const defaults = data.default_rules || [];
  const overridden = new Set(rules.map(r => r.id));
  const defaultsCard = Card({
    title: 'Built-in rules',
    subtitle: 'Shipped with the image for this board. Always active unless a rule below with the same ID overrides it.',
  }, defaults.length
    ? Table({ columns: ['Rule', 'Status'], caption: 'Built-in rules' },
        defaults.map(r => [ruleCell(r), overridden.has(r.id) ? el('span', { class: 'badge badge-warning' }, 'Overridden') : el('span', { class: 'badge badge-success' }, 'Active')])).element
    : EmptyState({ title: 'No built-in rules for this board' }));

  // ---------- Rules -----------------------------------------------------
  const tableHost = el('div');
  function renderRules() {
    const rows = rules.map((r, idx) => {
      const ruleEnabled = Toggle({ label: '', checked: r.enabled !== false });
      ruleEnabled.input.setAttribute('aria-label', `Enable ${r.id}`);
      ruleEnabled.input.addEventListener('change', () => { r.enabled = ruleEnabled.get(); });
      return [
        ruleCell(r),
        ruleEnabled.wrap,
        Button({ variant: 'link', size: 'sm', title: 'Remove this rule (takes effect when saved)', onClick: () => { rules.splice(idx, 1); renderRules(); markDirty(); } }, 'Remove'),
      ];
    });
    tableHost.replaceChildren(rows.length
      ? Table({ columns: ['Rule', 'On', ''], caption: 'Your rules' }, rows).element
      : EmptyState({ title: 'No rules of your own yet', description: 'Built-in rules still apply.' }));
  }
  renderRules();

  // ---------- Add rule --------------------------------------------------
  const id = Field({ label: 'Rule ID', placeholder: 'e.g. hot-board' });
  const metric = Field({ label: 'When', type: 'select', value: 'temp', options: Object.entries(METRICS).map(([value, m]) => ({ value, label: m.label })) });
  const op = Field({ label: 'Is', type: 'select', value: '>', options: Object.entries(OPS).map(([value, label]) => ({ value, label })) });
  const thr = Field({ label: 'Threshold', type: 'number', value: '85' });
  const dur = Field({ label: 'For at least (s)', type: 'number', value: '60', min: 0 });
  const actWebhook = Toggle({ label: 'Call webhooks', checked: false });
  const actMqtt = Toggle({ label: 'Publish to MQTT', checked: false });
  const preview = el('p', { class: 'rule-text' });
  const draft = () => ({ id: id.get().trim(), enabled: true, metric: metric.get(), comparison: op.get(), threshold: Number(thr.get()), duration_secs: Number(dur.get()) || 0, actions: ['ui', ...(actWebhook.get() ? ['webhook'] : []), ...(actMqtt.get() ? ['mqtt'] : [])] });
  const refreshPreview = () => { preview.textContent = describeRule(draft()); };
  const form = el('div', { 'data-no-dirty': '' },
    el('div', { class: 'form-grid' }, metric.wrap, op.wrap, thr.wrap, dur.wrap, id.wrap),
    el('div', { class: 'row', style: 'gap:var(--space-5);margin-top:var(--space-4)' }, actWebhook.wrap, actMqtt.wrap),
    el('div', { style: 'margin-top:var(--space-4)' }, el('div', { class: 'field-label' }, 'Reads as'), preview));
  form.addEventListener('input', refreshPreview);
  form.addEventListener('change', refreshPreview);
  refreshPreview();

  const addCard = Card({ title: 'Add a rule', subtitle: 'Every alarm is shown in the UI and the event log; webhooks and MQTT are optional.' },
    form,
    ActionList(ActionRow('Add rule', 'Add this rule to the list; it takes effect when the page is saved.', Button({
      variant: 'outline',
      onClick: () => {
        const rule = draft();
        if (!rule.id) { store.toast('Give the rule an ID', 'error'); return; }
        if (rules.some(r => r.id === rule.id)) { store.toast(`A rule called ${rule.id} already exists`, 'error'); return; }
        rules.push(rule);
        renderRules();
        markDirty();
        id.set('');
        refreshPreview();
      },
    }, 'Add rule'))));

  // ---------- Notification targets (webhook + MQTT event topic) ---------
  const webhookHost = el('div', { class: 'stack' });
  const newHook = Field({ label: 'Webhook URL', placeholder: 'https://hooks.example.com/alerts' });
  function renderWebhooks() {
    webhookHost.replaceChildren(webhooks.length
      ? el('div', { class: 'list-stack' }, ...webhooks.map((url, idx) => el('div', { class: 'row list-row' },
          el('div', { class: 'mono', style: 'word-break:break-all' }, url),
          Button({ variant: 'link', size: 'sm', onClick: () => { webhooks.splice(idx, 1); renderWebhooks(); markDirty(); } }, 'Remove'))))
      : EmptyState({ title: 'No webhook targets' }));
  }
  renderWebhooks();
  const mqttTopic = Field({ label: 'MQTT topic prefix', value: mqttEventTopic, placeholder: 'zion/events', help: 'Each alarm publishes to <prefix>/<rule ID>.' });
  mqttTopic.input.addEventListener('change', () => { mqttEventTopic = mqttTopic.get(); });

  const notifyCard = Card({
    title: 'Notification targets',
    subtitle: 'Webhooks receive a JSON POST for each fired or cleared alarm. MQTT events go to the broker set under Network → Cloud.',
  }, webhookHost, el('div', { class: 'field-row', 'data-no-dirty': '' }, newHook.wrap, Button({ variant: 'outline', onClick: () => {
    const u = newHook.get().trim();
    if (!u) { store.toast('Enter a webhook URL', 'error'); return; }
    webhooks.push(u); newHook.set(''); renderWebhooks(); markDirty();
  } }, 'Add webhook')), mqttTopic.wrap);

  // ---------- Save ------------------------------------------------------
  const rulesCard = Card({
    title: 'Your rules', footer: ActionList(ActionRow('Save all rules', 'Store the rules and notification settings.', Button({
      onClick: async () => {
        await api.put('/api/v1/alerts', { enabled: enabled.get(), rules, webhooks, mqtt_event_topic: mqttEventTopic || null });
        store.toast('Alert rules saved', 'success');
      },
    }, 'Save rules'))),
  }, enabled.wrap, tableHost);

  // ---------- History ---------------------------------------------------
  const historyItems = (data.history || []).slice(-20).reverse();
  // Export downloads the full ring buffer from /alerts/history, not the
  // truncated slice carried on /alerts.
  function downloadHistory(text, filename, mime) {
    const blob = new Blob([text], { type: mime });
    const url = URL.createObjectURL(blob);
    const a = el('a', { href: url, download: filename });
    document.body.appendChild(a);
    a.click();
    a.remove();
    URL.revokeObjectURL(url);
  }
  async function exportHistory(format) {
    try {
      const rows = await api.get('/api/v1/alerts/history');
      if (!rows.length) { store.toast('No alert history to export', 'error'); return; }
      if (format === 'csv') {
        const head = 'ts,rule_id,state,value\n';
        const body = rows.map(r => `${r.ts},${r.rule_id},${r.state},${r.value}`).join('\n');
        downloadHistory(head + body, 'alert-history.csv', 'text/csv');
      } else {
        downloadHistory(JSON.stringify(rows, null, 2), 'alert-history.json', 'application/json');
      }
      store.toast('History exported', 'success');
    } catch (error) { store.toast(error.message || 'Export failed', 'error'); }
  }
  const historyCard = Card({
    title: 'Recent alarms',
    footer: ActionList(
      ActionRow('Export JSON', 'Download the full alert history ring buffer as JSON.', Button({ variant: 'outline', size: 'sm', onClick: () => exportHistory('json') }, 'Export JSON')),
      ActionRow('Export CSV', 'Download the full alert history as CSV for spreadsheet review.', Button({ variant: 'outline', size: 'sm', onClick: () => exportHistory('csv') }, 'Export CSV'))),
  },
    historyItems.length
      ? Table({ columns: ['Time', 'Rule', 'Event', 'Value'], caption: 'Recent alarm events' }, historyItems.map(ev => [
        el('span', { class: 'mono' }, ev.ts),
        ev.rule_id,
        el('span', { class: `badge badge-${ev.state === 'clear' || ev.state === 'cleared' ? 'success' : 'destructive'}` }, ev.state === 'clear' || ev.state === 'cleared' ? 'Cleared' : 'Fired'),
        String(ev.value),
      ])).element
      : EmptyState({ title: 'No alarm has fired yet' }));

  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'Alarms')),
    historyCard, rulesCard, addCard, defaultsCard, notifyCard);
}