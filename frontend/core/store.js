// App-wide UI state: per-page timers/cleanups, the commit/confirm banner
// (spec §4.2 flagship rollback feature), and the reconnect-after-reboot
// overlay. Session identity (username/role) also lives here since both the
// sidebar and individual pages need to read it.

import { api } from './api.js';
import { toast } from '../components/toast.js';
import { notApplied } from './apply-state.js';

const timers = new Set();
const cleanups = [];

export const Store = {
  role: null,
  username: null,
  manifest: null,
  // Peripheral kinds the board declares, or null when the manifest is unknown
  // (then no page is hidden for missing hardware).
  kinds: null,
  _contextListeners: [],
  pendingConfirm: null,
  _onSessionChange: null,

  registerTimer(handle) { timers.add(handle); return handle; },
  registerCleanup(fn) { cleanups.push(fn); },
  clearTimers() { for (const t of timers) clearInterval(t); timers.clear(); },
  runCleanups() { for (const fn of cleanups) { try { fn(); } catch (_) { /* noop */ } } cleanups.length = 0; },

  toast,

  onSessionChange(fn) { this._onSessionChange = fn; },
  setAuth(username, role) {
    this.username = username;
    this.role = role;
    if (this._onSessionChange) this._onSessionChange(username, role);
    this._emitContext();
  },
  setManifest(manifest) {
    this.manifest = manifest;
    const peripherals = manifest && Array.isArray(manifest.peripherals) ? manifest.peripherals : null;
    this.kinds = peripherals ? new Set(peripherals.map(p => p.kind)) : null;
    this._emitContext();
  },
  /** Role + declared hardware: what decides which pages are shown. */
  context() { return { role: this.role, kinds: this.kinds }; },
  onContextChange(fn) { this._contextListeners.push(fn); },
  _emitContext() { for (const fn of this._contextListeners) fn(this.context()); },

  // A change that may cut the connection is on trial: the device takes it back
  // by itself unless it is confirmed in time. `pending` is
  // { change_id, seconds_left } from the API.
  showConfirm(pending) {
    this.hideConfirm();
    this.pendingConfirm = pending;
    const banner = document.getElementById('confirm-banner');
    const span = document.getElementById('confirm-seconds');
    const end = Date.now() + pending.seconds_left * 1000;
    const left = () => Math.max(0, Math.ceil((end - Date.now()) / 1000));
    span.textContent = String(left());
    banner.hidden = false;
    let ticks = 0;
    this._confirmTimer = setInterval(() => {
      span.textContent = String(left());
      if (left() > 0) {
        // The device undoes a change at once when it cannot apply it.
        if (++ticks % 4 === 0) this._checkUndone(pending);
        return;
      }
      this.hideConfirm();
      toast('The change was not kept. The device is going back to the previous settings.', 'error');
    }, 500);
  },
  async _checkUndone(pending) {
    try {
      const { undone } = await api.get('/api/v1/settings/pending');
      if (this.pendingConfirm !== pending || !undone || undone.change_id !== pending.change_id) return;
      this.hideConfirm();
      toast(`The change was undone and the previous settings are back: ${undone.reason}`, 'error');
      this.reload();
    } catch (_) { /* the change may have cut the connection */ }
  },
  /** Say on every page that stored settings are not in effect. */
  showNotApplied(apply) {
    const banner = document.getElementById('not-applied-banner');
    banner.textContent = notApplied(apply);
    banner.hidden = !banner.textContent;
    clearTimeout(this._notAppliedTimer);
    if (apply && (apply.state === 'applying' || apply.state === 'waiting')) {
      this._notAppliedTimer = setTimeout(() => this.refreshNotApplied(), 3000);
    }
  },
  async refreshNotApplied() {
    try {
      const { pending, apply } = await api.get('/api/v1/settings/pending');
      this.showNotApplied(pending ? null : apply);
    } catch (_) { /* shown again with the next settings page */ }
  },
  hideConfirm() {
    document.getElementById('confirm-banner').hidden = true;
    if (this._confirmTimer) { clearInterval(this._confirmTimer); this._confirmTimer = null; }
    this.pendingConfirm = null;
  },
  async confirmNow() {
    const pending = this.pendingConfirm;
    if (!pending) return;
    const button = document.getElementById('confirm-btn');
    button.disabled = true;
    try {
      // Until the device has applied the change it answers 503: try again.
      while (this.pendingConfirm === pending) {
        try {
          await api.post('/api/v1/settings/confirm', { change_id: pending.change_id });
          if (this.pendingConfirm === pending) this.hideConfirm();
          toast('Change kept', 'success');
          return;
        } catch (e) {
          if (e.status !== 503) { toast(e.message, 'error'); return; }
          await new Promise(resolve => setTimeout(resolve, 1000));
        }
      }
    } finally {
      button.disabled = false;
    }
  },
  /** Undo the change on trial now instead of at the end of the countdown. */
  async revertNow() {
    const pending = this.pendingConfirm;
    if (!pending) return;
    const button = document.getElementById('revert-btn');
    button.disabled = true;
    try {
      await api.post('/api/v1/settings/revert', { change_id: pending.change_id });
      if (this.pendingConfirm === pending) this.hideConfirm();
      toast('The device is going back to the previous settings.', 'success');
      this.reload();
    } catch (e) {
      toast(e.message, 'error');
    } finally {
      button.disabled = false;
    }
  },
  /** Show a change that another session or an earlier page started. */
  async resumeConfirm() {
    try {
      const { pending } = await api.get('/api/v1/settings/pending');
      if (pending) this.showConfirm(pending);
    } catch (_) { /* shown when a settings page loads */ }
  },

  // Reconnect overlay: wait until the device has gone away and answers again.
  // Right after a reboot request it still answers for a few seconds.
  _reconnecting: false,
  // Waits until the device has been away and is back. While it still answers,
  // `problem` may return why it does not restart. That reason ends the waiting
  // and is returned; it is empty when the device did restart.
  async showReconnect(problem = async () => '') {
    if (this._reconnecting) return '';
    this._reconnecting = true;
    const overlay = document.getElementById('reconnect');
    const slow = document.getElementById('reconnect-slow');
    overlay.hidden = false;
    slow.hidden = true;
    const began = Date.now();
    let away = false;
    let reason = '';
    for (;;) {
      await new Promise(resolve => { setTimeout(resolve, 2000); });
      try {
        // A device that is down often leaves requests hanging instead of failing.
        const res = await fetch('/api/v1/auth/whoami', { cache: 'no-store', signal: AbortSignal.timeout(4000) });
        if (res.ok && away) break;
        if (res.ok) {
          reason = await problem().catch(() => '');
          if (!reason && Date.now() - began > 90000) reason = 'The device still answers and has not restarted.';
          if (reason) break;
        }
      } catch (_) { away = true; }
      slow.hidden = Date.now() - began < 180000;
    }
    overlay.hidden = true;
    this._reconnecting = false;
    if (this._onReconnected) this._onReconnected();
    return reason;
  },
  onReconnected(fn) { this._onReconnected = fn; },

  // Re-render the current page in place (e.g. after a mutation the page
  // doesn't otherwise reflect locally, like deleting a row from a list
  // fetched on mount). Wired to the router in core/app.js — store.js can't
  // import router.js directly since router.js already imports this module.
  _onReload: null,
  onReload(fn) { this._onReload = fn; },
  reload() { if (this._onReload) this._onReload(); },
};
