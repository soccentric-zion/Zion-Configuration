// Status colour of a device service: ListSpokes states.
export function serviceTone({ state, live }) {
  if (state === 'ready') return live ? 'ok' : 'bad';
  if (state === 'hung' || state === 'stopped') return 'bad';
  return 'warn'; // expected, starting, degraded
}
