// Central page registry: every route id, its label, icon, the task section it
// belongs to, and how to lazily load its module.
//
// The sidebar shows one entry per SECTION; the pages of a section appear as
// tabs above the page. Route ids (and so bookmarks and `g <key>` shortcuts)
// are per page and unchanged by the grouping.
//
// `requires` names a board-manifest peripheral kind: the page is hidden when
// the board declares none of that kind. `adminOnly` pages are hidden from
// other roles (the router still refuses them if reached by URL).

export const SECTIONS = [
  { id: 'overview', label: 'Overview', icon: 'home' },
  { id: 'network', label: 'Network', icon: 'network' },
  { id: 'time', label: 'Time', icon: 'clock' },
  { id: 'hardware', label: 'Hardware I/O', icon: 'cpu' },
  { id: 'updates', label: 'Updates & Backup', icon: 'updates' },
  { id: 'access', label: 'Access & Security', icon: 'shield' },
  { id: 'diagnostics', label: 'Diagnostics', icon: 'activity' },
  { id: 'system', label: 'System', icon: 'settings' },
];

// `key` is the second letter of the `g <key>` chord (core/shortcuts.js).
export const NAV = [
  { id: 'overview', label: 'Overview', icon: 'home', section: 'overview', key: 'o', loader: () => import('./overview.js') },

  { id: 'wired', label: 'Wired', icon: 'ethernet', section: 'network', key: 'n', loader: () => import('./wired.js') },
  { id: 'wireless', label: 'Wireless', icon: 'wifi', section: 'network', key: 'h', loader: () => import('./wireless.js') },
  { id: 'wireguard', label: 'WireGuard', icon: 'lock', section: 'network', key: '-', loader: () => import('./wireguard.js'), adminOnly: true },
  { id: 'services', label: 'Services', icon: 'services', section: 'network', key: 'v', loader: () => import('./services.js') },
  { id: 'cloud', label: 'Cloud', icon: 'cloud', section: 'network', key: 'c', loader: () => import('./cloud.js') },
  { id: 'hq', label: 'HQ', icon: 'signal', section: 'network', key: '5', loader: () => import('./hq.js') },

  { id: 'time', label: 'Clock', icon: 'clock', section: 'time', key: 't', loader: () => import('./time.js') },
  { id: 'ntp', label: 'NTP', icon: 'clock', section: 'time', key: '8', loader: () => import('./ntp.js') },
  { id: 'ptp', label: 'PTP', icon: 'activity', section: 'time', key: '9', loader: () => import('./ptp.js') },
  { id: 'gps', label: 'GNSS', icon: 'signal', section: 'time', key: '6', loader: () => import('./gps.js') },

  { id: 'can', label: 'CAN', icon: 'network', section: 'hardware', key: 'z', requires: 'can', loader: () => import('./can.js'), adminOnly: true },
  { id: 'gpio', label: 'GPIO', icon: 'io', section: 'hardware', key: 'd', requires: 'gpio', loader: () => import('./gpio.js'), adminOnly: true },
  { id: 'serial', label: 'Serial', icon: 'cable', section: 'hardware', key: 'w', requires: 'serial', loader: () => import('./serial.js'), adminOnly: true },
  { id: 'mcu', label: 'MCU', icon: 'cpu', section: 'hardware', key: 'q', requires: 'mcu', loader: () => import('./mcu.js') },
  { id: 'camera', label: 'Camera', icon: 'camera', section: 'hardware', key: 'k', requires: 'camera', loader: () => import('./camera.js') },
  { id: 'display', label: 'Display', icon: 'monitor', section: 'hardware', key: 'i', loader: () => import('./display.js') },
  { id: 'leds', label: 'LEDs', icon: 'lightbulb', section: 'hardware', key: '1', loader: () => import('./leds.js'), adminOnly: true },
  { id: 'usb', label: 'USB', icon: 'usb', section: 'hardware', key: 'x', loader: () => import('./usb.js') },
  { id: 'pci', label: 'PCI', icon: 'io', section: 'hardware', key: 'y', loader: () => import('./pci.js') },

  { id: 'updates', label: 'Update', icon: 'updates', section: 'updates', key: 'u', loader: () => import('./updates.js') },
  { id: 'remote-updates', label: 'Update server', icon: 'cloud', section: 'updates', key: '7', loader: () => import('./remote-updates.js'), adminOnly: true },
  { id: 'backup', label: 'Backup & restore', icon: 'archive', section: 'updates', key: 'b', loader: () => import('./backup.js'), adminOnly: true },

  { id: 'users', label: 'Users', icon: 'users', section: 'access', key: 'g', loader: () => import('./users.js'), adminOnly: true },
  { id: 'security', label: 'TLS & sessions', icon: 'security', section: 'access', key: 'e', loader: () => import('./security.js'), adminOnly: true },
  { id: 'ssh', label: 'SSH & console', icon: 'terminal', section: 'access', key: 'j', loader: () => import('./ssh.js'), adminOnly: true },
  { id: 'firewall', label: 'Firewall', icon: 'security', section: 'access', key: 'f', loader: () => import('./firewall.js'), adminOnly: true },
  { id: 'secure-boot', label: 'Secure boot', icon: 'lock', section: 'access', key: 'r', loader: () => import('./secure-boot.js'), adminOnly: true },

  { id: 'monitoring', label: 'Vitals', icon: 'activity', section: 'diagnostics', key: 'm', loader: () => import('./monitoring.js') },
  { id: 'alerts', label: 'Alarms', icon: 'alerts', section: 'diagnostics', key: 'a', loader: () => import('./alerts.js') },
  { id: 'faults', label: 'Faults', icon: 'alertTriangle', section: 'diagnostics', key: '2', loader: () => import('./faults.js') },
  { id: 'logs', label: 'Logs', icon: 'logs', section: 'diagnostics', key: 'l', loader: () => import('./logs.js') },
  { id: 'remote-logs', label: 'Log forwarding', icon: 'logs', section: 'diagnostics', key: '3', loader: () => import('./remote-logs.js'), adminOnly: true },
  { id: 'telemetry', label: 'Telemetry', icon: 'signal', section: 'diagnostics', key: '4', loader: () => import('./telemetry.js') },

  { id: 'system', label: 'Identity', icon: 'settings', section: 'system', key: 's', loader: () => import('./system.js') },
  { id: 'power', label: 'Power', icon: 'power', section: 'system', key: 'p', loader: () => import('./power.js') },
  { id: 'system-control', label: 'Reboot & reset', icon: 'settings', section: 'system', key: '0', loader: () => import('./system-control.js'), adminOnly: true },
];

export const ROUTE_IDS = NAV.map(n => n.id);
export const routeMeta = (id) => NAV.find(n => n.id === id);
export const sectionMeta = (id) => SECTIONS.find(s => s.id === id);

/** Whether a page applies to this session: role and declared hardware. */
export function isVisible(item, { role, kinds }) {
  if (item.adminOnly && role !== 'admin') return false;
  if (item.requires && kinds && !kinds.has(item.requires)) return false;
  return true;
}

/** Visible pages of one section, in registry order. */
export function sectionPages(sectionId, ctx) {
  return NAV.filter(n => n.section === sectionId && isVisible(n, ctx));
}
