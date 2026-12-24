// Services & Apps page: state and start/stop/restart of the device's services,
// and schema-driven app settings (a new setting needs no UI code: the
// descriptor from GET /schemas is rendered by schema-form.js).

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Button } from '../components/button.js';
import { Table } from '../components/table.js';
import { StatusDot } from '../components/badge.js';
import { EmptyState } from '../components/empty-state.js';
import { renderSchemaForm } from '../components/schema-form.js';
import { confirmDialog } from '../components/modal.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { serviceTone } from '../core/services.js';

export async function render(api, store) {
  const [list, schemas] = await Promise.all([
    api.get('/api/v1/services'),
    api.get('/api/v1/schemas').catch(() => []),
  ]);

  // ---------- Services of the device ----------
  const canControl = store.role !== 'viewer';
  const act = (row, verb) => Button({
    variant: 'link', size: 'sm', title: `${verb} ${row.name}`,
    onClick: async () => {
      if (verb !== 'Start' && !await confirmDialog({
        title: `${verb} ${row.name}?`,
        description: verb === 'Stop' ? 'What this service does stops until it is started again.' : 'What this service does pauses for a moment.',
        confirmLabel: verb, variant: 'destructive',
      })) return;
      await api.post(`/api/v1/services/${encodeURIComponent(row.name)}/${verb.toLowerCase()}`, {});
      store.reload();
    },
  }, verb);
  const servicesTable = list.length
    ? Table({ columns: ['Service', 'State', 'Version', ''], caption: 'Services' }, list.map(row => [
      row.name,
      el('span', { class: 'row' }, StatusDot(serviceTone(row)), row.state),
      row.version || '—',
      canControl ? el('div', { class: 'table-actions' }, act(row, 'Start'), act(row, 'Stop'), act(row, 'Restart')) : '',
    ])).element
    : EmptyState({ title: 'No services reported' });

  // ---------- Schema-driven app settings (spec §3) ----------
  const appSettingsCards = await Promise.all((schemas || []).map(async (s) => {
    const values = await api.get(`/api/v1/apps/${encodeURIComponent(s.id)}/settings`).catch(() => ({}));
    const form = renderSchemaForm(s.descriptor, values);
    return Card({
      title: s.descriptor.title || s.id,
      subtitle: s.descriptor.description || 'Configure settings for this application.',
      footer: ActionList(ActionRow('Save app settings', 'Store the settings. The application reads them when it starts.', Button({
        onClick: async () => {
          if (!form.validate()) { store.toast('Fix the highlighted fields', 'error'); return; }
          await api.put(`/api/v1/apps/${encodeURIComponent(s.id)}/settings`, form.getValue());
          store.toast(`${s.descriptor.title || s.id} saved`, 'success');
        },
      }, 'Save'))),
    }, form.element);
  }));

  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'Services & Apps')),
    Card({ title: 'Services', subtitle: 'The programs that run the device.' }, servicesTable),
    ...appSettingsCards);
}
