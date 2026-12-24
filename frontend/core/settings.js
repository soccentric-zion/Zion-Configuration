// Device settings (/api/v1/settings): the device service holds them, this
// module saves one section of them and puts refusals next to their fields.

import { api } from './api.js';

/** Stands for a stored password: sending it back keeps the stored one. */
export const KEEP_SECRET = '********';

export async function loadSettings(store) {
  const { settings, pending } = await api.get('/api/v1/settings');
  if (pending && store.role === 'admin') store.showConfirm(pending);
  return settings;
}

/**
 * saveSettings(store, patch, fields): `fields` maps JSON pointers to objects
 * with setError(message). A refusal goes to the longest matching pointer; the
 * rest is listed in the thrown error.
 */
export async function saveSettings(store, patch, fields = {}, done = 'Settings saved') {
  for (const field of Object.values(fields)) field.setError('');
  let reply;
  try {
    reply = await api.put('/api/v1/settings', patch);
  } catch (error) {
    throw placeErrors(error, fields);
  }
  if (reply.pending) store.showConfirm(reply.pending);
  else store.toast(done, 'success');
}

function placeErrors(error, fields) {
  if (!error.fields || !error.fields.length) return error;
  const messages = new Map();
  const rest = [];
  for (const { path, message } of error.fields) {
    const match = Object.keys(fields)
      .filter(key => path === key || path.startsWith(`${key}/`))
      .sort((a, b) => b.length - a.length)[0];
    if (match === undefined) rest.push(path ? `${path}: ${message}` : message);
    else messages.set(match, [...(messages.get(match) || []), message]);
  }
  for (const [key, list] of messages) fields[key].setError(list.join('; '));
  if (rest.length) return new Error(`${error.message}. ${rest.join('; ')}`);
  return new Error(`${error.message}: see the marked fields`);
}

/** Splits "a, b" (or lines) into a list without empty entries. */
export const splitList = (text) => text.split(/[,\n]/).map(s => s.trim()).filter(Boolean);

/** A copy without keys that are '', null, undefined or an empty list. */
export function compact(object) {
  return Object.fromEntries(Object.entries(object)
    .filter(([, v]) => v !== '' && v != null && !(Array.isArray(v) && !v.length)));
}

/** A number, the text itself when it is not one (the device explains), or null. */
export function numberOf(text) {
  const trimmed = String(text).trim();
  if (!trimmed) return null;
  const n = Number(trimmed);
  return Number.isFinite(n) ? n : trimmed;
}
