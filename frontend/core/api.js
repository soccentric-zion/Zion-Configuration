// API client: JSON + CSRF double-submit (spec §4.8).
// The CSRF token is the SHA-256 of the session id, returned by GET /auth/whoami
// as `csrf`. We capture it there and echo it back on every mutation via the
// X-CSRF-Token header (the csrf_guard middleware compares them).

import { clearDirty } from './dirty-guard.js';

let csrfToken = null;
let unauthorizedHandler = null;

export function setCsrf(t) { csrfToken = t; }
export function onUnauthorized(fn) { unauthorizedHandler = fn; }

// While the device service starts after boot, reading waits for it behind an
// overlay. Nothing else is repeated here: a change may already have been made.
const STARTING_LIMIT_MS = 180000;
let waiting = 0;

async function request(method, url, ...rest) {
  if (method !== 'GET') return requestOnce(method, url, ...rest);
  const overlay = document.getElementById('starting');
  const until = Date.now() + STARTING_LIMIT_MS;
  let counted = false;
  try {
    for (;;) {
      try {
        return await requestOnce(method, url, ...rest);
      } catch (error) {
        if (error.code !== 'starting' || Date.now() > until) throw error;
        if (!counted) { counted = true; waiting += 1; overlay.hidden = false; }
        await new Promise(resolve => { setTimeout(resolve, 2000); });
      }
    }
  } finally {
    if (counted) { waiting -= 1; overlay.hidden = waiting === 0; }
  }
}

async function requestOnce(method, url, body, isForm, extraHeaders, signal) {
  const headers = { ...extraHeaders };
  if (body != null && !isForm) headers['Content-Type'] = 'application/json';
  if (csrfToken && method !== 'GET' && method !== 'HEAD' && method !== 'OPTIONS') {
    headers['X-CSRF-Token'] = csrfToken;
  }
  const opts = { method, headers, credentials: 'same-origin', signal };
  if (body != null) opts.body = isForm ? body : JSON.stringify(body);
  const res = await fetch(url, opts);
  if (res.status === 401 && !url.endsWith('/auth/whoami')) {
    if (unauthorizedHandler) unauthorizedHandler();
    throw new Error('unauthorized');
  }
  const text = await res.text();
  let data = null;
  if (text) { try { data = JSON.parse(text); } catch (_) { data = text; } }
  if (!res.ok) {
    const msg = (data && data.error) || `HTTP ${res.status}`;
    const error = new Error(msg);
    error.status = res.status;
    error.code = data && data.error_code;
    error.fields = data && data.fields; // [{ path, message }] for refused settings
    throw error;
  }
  if (method !== 'GET' && method !== 'HEAD') {
    // A mutation just succeeded — whatever made the page "dirty" is now saved.
    clearDirty();
  }
  return data;
}

export const api = {
  get: (url) => request('GET', url, null),
  post: (url, body) => request('POST', url, body),
  put: (url, body, extraHeaders) => request('PUT', url, body, false, extraHeaders),
  del: (url) => request('DELETE', url, null),
  // Raw byte upload (no multipart wrapping — the server reads the body as
  // bytes directly). `file` is a File/Blob; metadata travels in the URL query
  // string (e.g. `?version=...&signature=...`), not the body.
  upload(url, file) {
    return request('POST', url, file, true);
  },
  putBytes: (url, blob, signal) => request('PUT', url, blob, true, undefined, signal),
  eventSource: (url) => new EventSource(url),
};
