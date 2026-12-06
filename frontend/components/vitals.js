// Live vitals tiles in one compact grid, shared by Overview and Vitals.

import { el } from '../core/dom.js';
import { setValue } from './value.js';
import { Sparkline } from './sparkline.js';

/** Vital(label, { spark }) -> { node, set(text, numeric, meta) } */
export function Vital(label, { spark = false } = {}) {
  const value = el('div', { class: 'vital-value value-missing' }, 'Waiting for data');
  const meta = el('div', { class: 'vital-meta' });
  const chart = spark ? Sparkline({ height: 32, label: `${label} history` }) : null;
  const node = el('div', { class: 'vital' }, el('div', { class: 'vital-label' }, label), value, meta, chart ? chart.canvas : null);
  return {
    node,
    set(text, numeric, metaText) {
      setValue(value, text);
      meta.textContent = metaText || '';
      if (chart && numeric != null && Number.isFinite(numeric)) chart.push(numeric);
    },
  };
}

export function VitalsGrid(...vitals) {
  return el('div', { class: 'vitals' }, ...vitals.map(v => v.node));
}

export function fmtBytes(bytes) {
  if (bytes == null) return null;
  if (!bytes) return '0 B';
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let value = bytes;
  let index = 0;
  while (value >= 1024 && index < units.length - 1) { value /= 1024; index++; }
  return `${value.toFixed(index ? 1 : 0)} ${units[index]}`;
}

export function fmtUptime(seconds) {
  if (!seconds) return null;
  const days = Math.floor(seconds / 86400);
  const hours = Math.floor((seconds % 86400) / 3600);
  const minutes = Math.floor((seconds % 3600) / 60);
  return [days && `${days}d`, hours && `${hours}h`, `${minutes}m`].filter(Boolean).join(' ');
}

/** Derived readings from one vitals snapshot; null where not reported. */
export function readVitals(v) {
  const pct = (total, avail) => (total ? Math.max(0, Math.min(100, (1 - avail / total) * 100)) : null);
  const temps = (v.temperatures || []).map(t => t.temp_millideg_c / 1000).filter(Number.isFinite);
  const disks = (v.mounts || []).filter(m => m.physical && m.total_bytes).map(m => pct(m.total_bytes, m.avail_bytes));
  return {
    load: v.load && v.load[0] != null ? v.load[0] : null,
    memPct: pct(v.mem_total_kb, v.mem_available_kb),
    memTotalKb: v.mem_total_kb || null,
    diskPct: disks.length ? Math.max(...disks) : null,
    swapPct: v.swap_total_bytes ? pct(v.swap_total_bytes, v.swap_free_bytes || 0) : null,
    hottest: temps.length ? Math.max(...temps) : null,
    hottestZone: temps.length ? (v.temperatures.find(t => t.temp_millideg_c / 1000 === Math.max(...temps)) || {}).zone : null,
    throttled: (v.temperatures || []).some(t => t.throttled),
    uptime: v.uptime_secs || null,
    bootCount: v.boot_count != null ? v.boot_count : null,
    bootReason: v.last_boot_reason || null,
  };
}
