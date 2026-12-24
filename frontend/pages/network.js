// Wired and wireless networking. The device service checks and applies the
// settings; a change is on trial until it is confirmed (core/store.js).

import { el } from '../core/dom.js';
import { Badge } from '../components/badge.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Toggle } from '../components/toggle.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { EmptyState } from '../components/empty-state.js';
import { ListEditor } from '../components/list-editor.js';
import { formDialog } from '../components/modal.js';
import { markDirty } from '../core/dirty-guard.js';
import { KEEP_SECRET, compact, loadSettings, numberOf, saveSettings, splitList } from '../core/settings.js';

const TYPE_LABEL = { ethernet: 'Ethernet', wifi: 'Wi-Fi', vlan: 'VLAN', bond: 'Bond', bridge: 'Bridge' };
const V4_METHODS = [{ value: 'dhcp', label: 'Automatic (DHCP)' }, { value: 'static', label: 'Static' }, { value: 'disabled', label: 'Off' }];
const V6_METHODS = [{ value: 'auto', label: 'Automatic' }, { value: 'static', label: 'Static' }, { value: 'disabled', label: 'Off' }];

/** The fields of one IP version: method, addresses, gateway. */
function ipFields(label, config, methods, example) {
  const method = Field({ label, type: 'select', value: config.method || methods[0].value, options: methods });
  const addresses = Field({ label: `${label} addresses`, value: (config.addresses || []).join(', '), placeholder: example, help: 'With prefix length. Separate several with commas.' });
  const gateway = Field({ label: `${label} gateway`, value: config.gateway });
  const sync = () => {
    const isStatic = method.get() === 'static';
    addresses.wrap.hidden = !isStatic;
    gateway.wrap.hidden = !isStatic;
  };
  method.input.addEventListener('change', sync);
  sync();
  return {
    nodes: [method.wrap, addresses.wrap, gateway.wrap],
    get: () => (method.get() === 'static'
      ? compact({ method: 'static', addresses: splitList(addresses.get()), gateway: gateway.get().trim() })
      : { method: method.get() }),
    sinks: path => ({ [path]: method, [`${path}/addresses`]: addresses, [`${path}/gateway`]: gateway }),
  };
}

function relation(iface) {
  if (iface.vlan) return `VLAN ${iface.vlan.id} on ${iface.vlan.parent}`;
  if (iface.bond) return `Bond (${iface.bond.mode || 'active-backup'}) of ${iface.bond.members.join(', ')}`;
  if (iface.bridge) return `Bridge of ${iface.bridge.members.join(', ')}`;
  return '';
}

/** Editor card of one interface. `listed` is false for one the document does not mention. */
function InterfaceCard({ iface, live, listed, onRemove }) {
  let edited = false;
  const enabled = Toggle({ label: 'Enabled', checked: iface.enabled !== false });
  const v4 = ipFields('IPv4', iface.ipv4 || {}, V4_METHODS, '192.168.1.50/24');
  const v6 = ipFields('IPv6', iface.ipv6 || {}, V6_METHODS, '2001:db8::50/64');
  const metric = Field({ label: 'Route metric', type: 'number', value: iface.metric, placeholder: '100', help: 'The interface with the lowest metric is preferred.' });
  const mtu = Field({ label: 'MTU', type: 'number', value: iface.mtu, placeholder: 'Default' });
  const mac = Field({ label: 'MAC address override', value: iface.mac_address, placeholder: 'Leave empty for the hardware address' });
  const error = el('p', { class: 'field-error', role: 'alert', hidden: true });
  const state = live
    ? [live.operstate || 'unknown', ...(live.addresses || [])].join(' · ')
    : 'not present';
  const virtual = ['vlan', 'bond', 'bridge'].includes(iface.type);
  const element = Card({
    title: iface.name,
    subtitle: [TYPE_LABEL[iface.type], relation(iface), state].filter(Boolean).join(' · '),
    class: 'iface-card',
    actions: virtual ? Button({ variant: 'destructive-outline', size: 'sm', title: `Remove ${iface.name}`, onClick: onRemove }, 'Remove') : null,
  },
    el('div', { class: 'row' }, enabled.wrap, listed ? null : Badge('Default settings', 'neutral')),
    el('div', { class: 'form-grid' }, ...v4.nodes, ...v6.nodes, metric.wrap, mtu.wrap, mac.wrap),
    error);
  for (const event of ['input', 'change']) element.addEventListener(event, () => { edited = true; });
  return {
    name: iface.name,
    element,
    // An interface the document does not mention keeps the image's defaults
    // until somebody edits it.
    included: () => listed || edited,
    get() {
      const out = { ...iface, enabled: enabled.get(), ipv4: v4.get(), ipv6: v6.get() };
      delete out.metric; delete out.mtu; delete out.mac_address;
      return { ...out, ...compact({ metric: numberOf(metric.get()), mtu: numberOf(mtu.get()), mac_address: mac.get().trim() }) };
    },
    sinks: path => ({
      [path]: { setError(message) { error.textContent = message; error.hidden = !message; } },
      ...v4.sinks(`${path}/ipv4`), ...v6.sinks(`${path}/ipv6`),
      [`${path}/metric`]: metric, [`${path}/mtu`]: mtu, [`${path}/mac_address`]: mac,
    }),
  };
}

async function askVirtualInterface(store) {
  const v = await formDialog({
    title: 'Add a virtual interface', confirmLabel: 'Add',
    fields: [
      { key: 'type', label: 'Type', type: 'select', options: ['vlan', 'bond', 'bridge'].map(value => ({ value, label: TYPE_LABEL[value] })) },
      { key: 'name', label: 'Name', placeholder: 'vlan20', required: true },
      { key: 'id', label: 'VLAN ID', type: 'number', help: 'VLAN only.' },
      { key: 'members', label: 'Parent or members', placeholder: 'end0', required: true, help: 'VLAN: the interface that carries it. Bond and bridge: the members, separated by commas.' },
    ],
  });
  if (!v) return null;
  const members = splitList(v.members);
  if (!v.name.trim() || !members.length || (v.type === 'vlan' && !v.id)) {
    store.toast('Fill in the name, the parent or members, and the ID of a VLAN', 'error');
    return null;
  }
  const iface = { name: v.name.trim(), type: v.type };
  if (v.type === 'vlan') iface.vlan = { id: numberOf(v.id), parent: members[0] };
  else iface[v.type] = { members };
  return iface;
}

function clientSection(wifi) {
  const client = wifi.client || {};
  const enabled = Toggle({ label: 'Connect to Wi-Fi networks', checked: client.enabled === true });
  const iface = Field({ label: 'Interface', value: client.interface || 'wlan0' });
  const networks = ListEditor({
    items: client.networks || [], name: 'network', empty: 'No wireless networks saved.',
    columns: [
      ['Network', n => el('strong', {}, n.ssid)],
      ['Security', n => (n.security === 'open' ? 'Open' : 'WPA2 / WPA3')],
      ['Priority', n => String(n.priority || 0)],
      ['Visibility', n => (n.hidden ? 'Hidden' : 'Visible')],
    ],
    fields: n => [
      { key: 'ssid', label: 'Network name (SSID)', value: n && n.ssid, required: true },
      { key: 'security', label: 'Security', type: 'select', value: n ? n.security : 'wpa', options: [{ value: 'wpa', label: 'WPA2 / WPA3 personal' }, { value: 'open', label: 'Open' }] },
      { key: 'psk', label: 'Password', type: 'password', placeholder: n && n.psk ? 'Leave empty to keep the stored one' : '' },
      { key: 'priority', label: 'Priority', type: 'number', value: (n && n.priority) || 0, help: 'Higher is preferred.' },
      { key: 'hidden', label: 'Visibility', type: 'select', value: n && n.hidden ? 'yes' : 'no', options: [{ value: 'no', label: 'Visible' }, { value: 'yes', label: 'Hidden' }] },
    ],
    toItem(v, old) {
      if (!v.ssid) throw new Error('Enter a network name');
      const item = { ssid: v.ssid, security: v.security, hidden: v.hidden === 'yes', priority: numberOf(v.priority) || 0 };
      if (v.security === 'open') return item;
      // The stored password belongs to the old name.
      const kept = old && old.psk && old.ssid === v.ssid ? old.psk : '';
      if (!v.psk && !kept) throw new Error('Enter the password of the network');
      return { ...item, psk: v.psk || kept };
    },
  });
  return {
    card: Card({ title: 'Wi-Fi client', subtitle: 'Networks this device joins.' },
      el('div', { class: 'toggle-stack' }, enabled.wrap), iface.wrap, networks.element),
    get: () => ({ enabled: enabled.get(), interface: iface.get().trim(), networks: networks.get() }),
    sinks: () => ({ '/wifi/client/interface': iface, ...networks.errorSinks('/wifi/client/networks') }),
  };
}

function accessPointSection(wifi) {
  const ap = wifi.access_point || {};
  const enabled = Toggle({ label: 'Provide an access point', checked: ap.enabled === true });
  const hidden = Toggle({ label: 'Hide the network name', checked: ap.hidden === true });
  const dhcp = Toggle({ label: 'Hand out addresses (DHCP)', checked: ap.dhcp_server !== false });
  const share = Toggle({ label: 'Give clients access to the other networks', checked: ap.share_uplink === true });
  const f = {
    ssid: Field({ label: 'Network name (SSID)', value: ap.ssid }),
    security: Field({ label: 'Security', type: 'select', value: ap.security || 'wpa2', options: [{ value: 'wpa2', label: 'WPA2' }, { value: 'open', label: 'Open' }] }),
    psk: Field({ label: 'Password', type: 'password', placeholder: ap.psk ? 'Leave empty to keep the stored one' : 'At least 8 characters' }),
    interface: Field({ label: 'Interface', value: ap.interface || 'wlan0', help: 'Not the interface of the Wi-Fi client.' }),
    band: Field({ label: 'Band', type: 'select', value: ap.band || '2.4GHz', options: ['2.4GHz', '5GHz'].map(value => ({ value, label: value })) }),
    channel: Field({ label: 'Channel', type: 'number', value: ap.channel, placeholder: 'Default' }),
    address: Field({ label: 'Address of this device', value: ap.address, placeholder: '192.168.50.1/24' }),
  };
  return {
    card: Card({ title: 'Access point', subtitle: 'A Wi-Fi network provided by this device.' },
      el('div', { class: 'toggle-stack' }, enabled.wrap, hidden.wrap, dhcp.wrap, share.wrap),
      el('div', { class: 'form-grid' }, ...Object.values(f).map(field => field.wrap))),
    get: () => ({
      enabled: enabled.get(), hidden: hidden.get(), dhcp_server: dhcp.get(), share_uplink: share.get(),
      ...compact({
        ssid: f.ssid.get(), security: f.security.get(), psk: f.psk.get() || (ap.psk ? KEEP_SECRET : ''),
        interface: f.interface.get().trim(), band: f.band.get(), channel: numberOf(f.channel.get()), address: f.address.get().trim(),
      }),
    }),
    sinks: () => Object.fromEntries(Object.entries(f).map(([key, field]) => [`/wifi/access_point/${key}`, field])),
  };
}

export async function renderNetworkPage(api, store, mode) {
  const wireless = mode === 'wireless';
  const [settings, { live }] = await Promise.all([loadSettings(store), api.get('/api/v1/network')]);
  const listed = settings.interfaces || [];
  // Physical links the document does not mention still show their defaults.
  const unlisted = live.filter(l => l.physical && !listed.some(i => i.name === l.name))
    .map(l => ({ name: l.name, type: l.wireless ? 'wifi' : 'ethernet' }));
  const here = iface => (iface.type === 'wifi') === wireless;

  const host = el('div', { class: 'card-grid' });
  let cards = [];
  function addCard(iface, isListed) {
    const card = InterfaceCard({
      iface, listed: isListed, live: live.find(l => l.name === iface.name),
      onRemove: () => { cards = cards.filter(c => c !== card); card.element.remove(); markDirty(); },
    });
    cards.push(card);
    if (here(iface)) host.appendChild(card.element);
  }
  listed.forEach(iface => addCard(iface, true));
  unlisted.forEach(iface => addCard(iface, false));

  const dns = settings.dns || {};
  const dnsServers = Field({ label: 'DNS servers', value: (dns.servers || []).join(', '), placeholder: '9.9.9.9, 2620:fe::fe' });
  const dnsSearch = Field({ label: 'Search domains', value: (dns.search || []).join(', ') });
  const dnsOnly = Toggle({ label: 'Ignore the DNS servers of DHCP', checked: dns.override_dhcp === true });
  const window = Field({ label: 'Time to confirm a change (s)', type: 'number', value: settings.confirm_window_s, placeholder: '60', min: 15, max: 600 });

  const wifi = settings.wifi || {};
  const country = Field({ label: 'Country', value: wifi.country, placeholder: 'DE', help: 'Two-letter code. Required by law for Wi-Fi, because it sets channels and power.' });
  const client = clientSection(wifi);
  const accessPoint = accessPointSection(wifi);

  async function apply() {
    const included = cards.filter(card => card.included());
    const patch = { interfaces: included.map(card => card.get()) };
    let sinks = {};
    included.forEach((card, index) => Object.assign(sinks, card.sinks(`/interfaces/${index}`)));
    if (wireless) {
      patch.wifi = { country: country.get().trim().toUpperCase(), client: client.get(), access_point: accessPoint.get() };
      // An access point that was never set up is not worth storing.
      if (!wifi.access_point && !patch.wifi.access_point.enabled) delete patch.wifi.access_point;
      sinks = { ...sinks, '/wifi/country': country, ...client.sinks(), ...accessPoint.sinks() };
    } else {
      patch.dns = { servers: splitList(dnsServers.get()), search: splitList(dnsSearch.get()), override_dhcp: dnsOnly.get() };
      const seconds = numberOf(window.get());
      if (seconds != null) patch.confirm_window_s = seconds;
      sinks = { ...sinks, '/dns/servers': dnsServers, '/dns/search': dnsSearch, '/confirm_window_s': window };
    }
    await saveSettings(store, patch, sinks, 'Network settings applied');
  }

  const connResult = el('div', { class: 'stack' });
  async function runConnectivity() {
    connResult.replaceChildren(el('p', { class: 'muted' }, 'Testing…'));
    const row = (label, layer) => el('div', { class: 'action-row' },
      el('div', { class: 'action-row-copy' }, el('h3', {}, label), el('p', { class: layer.ok ? 'muted' : 'error-text' }, layer.detail)),
      Badge(layer.ok ? 'Reachable' : 'Failed', layer.ok ? 'success' : 'destructive'));
    try {
      const r = await api.post('/api/v1/network/connectivity-test', {});
      connResult.replaceChildren(row('Gateway', r.gateway), row('Public internet', r.public), row('DNS resolution', r.dns));
    } catch (error) {
      connResult.replaceChildren(el('p', { class: 'error-text' }, error.message));
    }
  }

  return el('div', {},
    el('div', { class: 'page-header' }, el('h1', {}, wireless ? 'Wireless networking' : 'Wired networking')),
    host.children.length ? host : EmptyState({ title: wireless ? 'No wireless interfaces' : 'No wired interfaces', description: 'The device reported none.' }),
    wireless ? Card({ title: 'Region' }, country.wrap) : null,
    wireless ? client.card : null,
    wireless ? accessPoint.card : null,
    wireless ? null : Card({ title: 'Virtual interfaces', subtitle: 'VLANs, bonds and bridges are created by the device.' },
      ActionList(ActionRow('Add interface', 'Add a VLAN, bond or bridge.', Button({
        variant: 'outline',
        onClick: async () => {
          const iface = await askVirtualInterface(store);
          if (!iface) return;
          if (cards.some(card => card.name === iface.name)) { store.toast(`${iface.name} already exists`, 'error'); return; }
          addCard(iface, true);
          markDirty();
        },
      }, 'Add interface')))),
    wireless ? null : Card({ title: 'DNS and confirmation' },
      el('div', { class: 'form-grid' }, dnsServers.wrap, dnsSearch.wrap, window.wrap), el('div', { class: 'toggle-stack' }, dnsOnly.wrap)),
    Card({ title: 'Connectivity', subtitle: 'Applying is on trial: confirm the change in time or it is taken back.' },
      ActionList(
        store.role === 'admin' ? ActionRow('Save and apply', 'Apply the edited settings. The connection may move to a new address.', Button({ onClick: apply }, 'Apply settings')) : null,
        ActionRow('Test connectivity', 'Reach the gateway, a public IP, and resolve a name.', Button({ variant: 'outline', onClick: runConnectivity }, 'Test connectivity'))),
      connResult));
}
