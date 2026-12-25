// Always-visible device status in the top bar: network link, running update
// slot, active alarms and unsaved edits. Each chip links to the page that
// explains it. Polled while signed in; a failed read shows as "?" rather
// than a stale value, except for the slot during an install (update-status.js).

import { el } from '../core/dom.js';
import { api } from '../core/api.js';
import { updateStatus } from '../core/update-status.js';
import { isDirty, onDirtyChange } from '../core/dirty-guard.js';

const POLL_MS = 20000;

function chip(label, href) {
  const dot = el('span', { class: 'status-dot' });
  const text = el('span', { class: 'status-text' }, label);
  const node = el('a', { class: 'status-chip', href, 'data-state': 'unknown' }, dot, text);
  return {
    node,
    set(state, value, title) {
      node.dataset.state = state;
      text.textContent = value;
      node.title = title || value;
    },
  };
}

/** Rules whose most recent event is "fired" (the engine emits fired/cleared). */
export function activeAlarms(history) {
  const last = new Map();
  for (const event of history || []) last.set(event.rule_id, event);
  return [...last.values()].filter(event => event.state === 'fired');
}

export function StatusStrip() {
  const link = chip('Link', '#/wired');
  const slot = chip('Slot', '#/updates');
  const alarms = chip('Alarms', '#/alerts');
  const changes = chip('Unsaved changes', '#');
  changes.node.addEventListener('click', (e) => {
    e.preventDefault();
    const bar = document.querySelector('.changes-bar');
    if (bar) bar.scrollIntoView({ block: 'nearest' });
  });
  changes.set('warn', 'Unsaved changes');
  changes.node.hidden = true;

  const element = el('div', { class: 'status-strip', role: 'status', 'aria-live': 'polite' },
    link.node, slot.node, alarms.node, changes.node);

  async function poll() {
    const [network, answer, alerts] = await Promise.all([
      api.get('/api/v1/network').catch(() => null),
      api.get('/api/v1/updates/status').catch(() => null),
      api.get('/api/v1/alerts').catch(() => null),
    ]);

    if (!network) link.set('unknown', 'Link ?', 'Network state could not be read');
    else {
      const up = (network.live || []).filter(i => i.name !== 'lo' && i.operstate === 'up');
      link.set(up.length ? 'ok' : 'bad', up.length ? `${up.map(i => i.name).join(', ')} up` : 'No link',
        up.length ? `Link up on ${up.map(i => i.name).join(', ')}` : 'No network interface has link');
    }

    const { status: update, miss } = updateStatus.take(answer || { available: false, slots: [] });
    if (!update.available || miss === 'lost') slot.set('unknown', 'Slot ?', `The update service is unavailable${answer && answer.error ? `: ${answer.error}` : ''}`);
    else {
      const running = update.slots.find(s => s.running);
      if (!running) slot.set('unknown', 'Slot ?', 'No running slot reported');
      else if (running.health === 'trial') slot.set('warn', `Slot ${running.name} on trial`, `Running ${running.os_version || 'an unknown version'}, not confirmed yet`);
      else slot.set(running.health === 'confirmed' ? 'ok' : 'unknown', `Slot ${running.name} · ${running.os_version || '?'}`, `Running slot ${running.name}, health ${running.health || 'unknown'}`);
    }

    if (!alerts) alarms.set('unknown', 'Alarms ?', 'Alarms could not be read');
    else {
      const active = activeAlarms(alerts.history);
      alarms.set(active.length ? 'bad' : 'ok', active.length ? `${active.length} alarm${active.length > 1 ? 's' : ''}` : 'No alarms',
        active.length ? active.map(a => a.rule_id).join(', ') : 'No alarm is firing');
    }
  }

  let timer = null;
  onDirtyChange((dirty) => { changes.node.hidden = !dirty; });
  changes.node.hidden = !isDirty();

  return {
    element,
    start() { if (!timer) { poll(); timer = setInterval(poll, POLL_MS); } },
    stop() { clearInterval(timer); timer = null; },
    refresh: poll,
  };
}
