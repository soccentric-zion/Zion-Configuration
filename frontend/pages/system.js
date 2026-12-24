// Identity: host name, asset tag, and what the device says about itself.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { Facts } from '../components/value.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { loadSettings, saveSettings } from '../core/settings.js';

export async function render(api, store) {
  const [settings, local, info] = await Promise.all([
    loadSettings(store), api.get('/api/v1/system'), api.get('/api/v1/system/info'),
  ]);
  const hostname = Field({ label: 'Hostname', value: settings.hostname, placeholder: 'e.g. zion-01' });
  const assetTag = Field({ label: 'Asset tag', value: local.asset_tag, help: 'Your own label. Kept by this web page only.' });

  async function save() {
    if ((hostname.get().trim() || '') !== (settings.hostname || '')) {
      await saveSettings(store, { hostname: hostname.get().trim() }, { '/hostname': hostname }, 'Hostname applied');
    }
    await api.put('/api/v1/system', { asset_tag: assetTag.get().trim() || null });
    store.toast('Identity saved', 'success');
  }

  const device = info.device;
  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, 'System settings')),
    Card({
      title: 'Identity',
      footer: store.role === 'admin' ? ActionList(ActionRow('Save and apply', 'The host name changes at once.', Button({ onClick: save }, 'Save'))) : null,
    }, el('div', { class: 'form-grid' }, hostname.wrap, assetTag.wrap)),
    Card({ title: 'Device' }, device
      ? Facts([
        ['Host name in use', device.hostname],
        ['Serial number', device.serial_number],
        ['Hardware revision', device.hardware_revision],
        ['Board variant', device.board_variant],
        ['Firmware', device.firmware_version],
        ['Device software', device.suite_version],
        ['State', device.state],
        ['Provisioning', device.provisioning_state],
        ['Boots', String(device.boot_count)],
        ['Last shutdown', device.clean_shutdown ? 'Clean' : 'Power loss or crash'],
      ])
      : el('p', { class: 'error-text' }, info.device_error)));
}
