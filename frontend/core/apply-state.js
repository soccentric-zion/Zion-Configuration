// Words for settings that are stored but not in effect.

/** '' when `apply` ({state, error} of the settings API) says they are applied. */
export function notApplied(apply) {
  switch (apply && apply.state) {
    case 'failed': return `Some stored settings are not in effect: ${apply.error || 'the device gave no reason'}. The device tries again after the next change or restart.`;
    case 'waiting': return 'The settings are stored but not in effect yet: the service that applies them is not running.';
    case 'applying': return 'The settings are stored but not in effect yet: the device is still applying them.';
    case 'unknown': return 'The settings are stored. The device did not report whether they are in effect.';
    default: return '';
  }
}
