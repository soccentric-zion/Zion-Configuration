// Vitals: live CPU, memory, storage, temperature and per-interface traffic
// from the daemon's event stream, with a REST fetch for the first paint.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Field } from '../components/field.js';
import { Button } from '../components/button.js';
import { ActionList, ActionRow } from '../components/action-row.js';
import { Vital, VitalsGrid, readVitals, fmtBytes, fmtUptime } from '../components/vitals.js';

export async function render(api, store) {
  const cpu = Vital('CPU load (1 min)', { spark: true });
  const mem = Vital('Memory used', { spark: true });
  const disk = Vital('Fullest drive', { spark: true });
  const swap = Vital('Swap used', { spark: true });
  const temp = Vital('Hottest sensor', { spark: true });
  const up = Vital('Uptime');
  const netTiles = new Map();
  const netGrid = el('div', { class: 'vitals' });
  const netEmpty = el('p', { class: 'not-reported' }, 'Waiting for interface counters.');

  const liveDot = el('span', { class: 'live-dot' });
  const liveLabel = el('span', { class: 'muted text-sm' }, 'Connecting');

  function ensureNetTiles(iface) {
    if (!netTiles.has(iface)) {
      const rx = Vital(`${iface} received`, { spark: true });
      const tx = Vital(`${iface} sent`, { spark: true });
      netTiles.set(iface, { rx, tx });
      netGrid.append(rx.node, tx.node);
      netEmpty.hidden = true;
    }
    return netTiles.get(iface);
  }

  function renderVitals(v) {
    const r = readVitals(v);
    cpu.set(r.load == null ? null : r.load.toFixed(2), r.load);
    mem.set(r.memPct == null ? null : `${r.memPct.toFixed(0)}%`, r.memPct, r.memTotalKb ? `of ${fmtBytes(r.memTotalKb * 1024)}` : '');
    disk.set(r.diskPct == null ? null : `${r.diskPct.toFixed(0)}%`, r.diskPct);
    swap.set(r.swapPct == null ? null : `${r.swapPct.toFixed(0)}%`, r.swapPct, r.swapPct == null ? 'No swap configured' : '');
    temp.set(r.hottest == null ? null : `${r.hottest.toFixed(0)} °C`, r.hottest, r.throttled ? 'Throttling' : (r.hottestZone || ''));
    up.set(fmtUptime(r.uptime), null, [r.bootCount != null ? `Boot ${r.bootCount}` : '', r.bootReason ? `last: ${r.bootReason}` : ''].filter(Boolean).join(', '));
    for (const n of v.net || []) {
      const t = ensureNetTiles(n.iface);
      t.rx.set(fmtBytes(n.rx_bytes), n.rx_bytes / 1024);
      t.tx.set(fmtBytes(n.tx_bytes), n.tx_bytes / 1024);
    }
  }

  try {
    renderVitals(await api.get('/api/v1/monitoring/vitals'));
  } catch (_) { /* the event stream below fills in once it connects */ }

  const source = api.eventSource('/api/v1/events');
  source.addEventListener('vitals', (e) => {
    liveDot.classList.add('live'); liveLabel.textContent = 'Live';
    try { renderVitals(JSON.parse(e.data)); } catch (_) { /* skip malformed tick */ }
  });
  source.addEventListener('error', () => { liveDot.classList.remove('live'); liveLabel.textContent = 'Reconnecting'; });
  store.registerCleanup(() => source.close());

  // ---------- Service health strip (spec §4.5) ----------
  // One glanceable badge per manifest-allowlisted service: active=green,
  // failed=red, inactive=neutral, anything else=warning. Snapshot on load.
  const healthHost = el('div', { class: 'badge-row' });
  function healthBadgeClass(state) {
    if (state === 'active') return 'badge badge-success';
    if (state === 'failed') return 'badge badge-destructive';
    if (state === 'inactive') return 'badge badge-neutral';
    return 'badge badge-warning';
  }
  async function loadServiceHealth() {
    try {
      const rows = await api.get('/api/v1/services/health');
      if (!rows.length) {
        healthHost.replaceChildren(el('p', { class: 'muted' }, 'No services declared for this platform.'));
        return;
      }
      healthHost.replaceChildren(...rows.map(r =>
        el('span', { class: healthBadgeClass(r.state), title: r.state },
          `${r.unit} · ${r.state}`)));
    } catch (_) { healthHost.replaceChildren(el('p', { class: 'error-text' }, 'Service health unavailable.')); }
  }
  loadServiceHealth();

  // ---------- eMMC wear ----------
  const dev = Field({ label: 'Block device', value: 'mmcblk0', placeholder: 'mmcblk0' });
  dev.wrap.setAttribute('data-no-dirty', '');
  const wearResult = el('div', { class: 'tile-sub', style: 'margin-top:8px' });
  const emmcCard = Card({
    title: 'eMMC wear',
    footer: ActionList(ActionRow('Check wear', 'Read the eMMC lifetime estimate from the selected block device.', Button({
      variant: 'outline',
      onClick: async () => {
        const r = await api.get(`/api/v1/monitoring/emmc/${encodeURIComponent(dev.get())}`);
        wearResult.textContent = r.life_time_estimate ? `Life-time estimate: ${r.life_time_estimate}` : 'No wear data reported for this device.';
      },
    }, 'Check wear'))),
  }, dev.wrap, wearResult);

  return el('div', {},
    el('div', { class: 'page-header row', style: 'justify-content:space-between' },
      el('div', {}, el('h1', {}, 'Vitals')),
      el('div', { class: 'row' }, liveDot, liveLabel)),
    VitalsGrid(cpu, mem, disk, swap, temp, up),
    Card({ title: 'Network traffic' }, netEmpty, netGrid),
    Card({ title: 'Services' }, healthHost),
    emmcCard);
}
