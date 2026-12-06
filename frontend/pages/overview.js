// Overview: who this device is, how it is doing, and what hardware it has.
// Read-only; every block links to the page where it is configured.

import { el } from '../core/dom.js';
import { Card } from '../components/card.js';
import { Badge } from '../components/badge.js';
import { Table } from '../components/table.js';
import { Facts } from '../components/value.js';
import { Vital, VitalsGrid, readVitals, fmtBytes, fmtUptime } from '../components/vitals.js';
import { NAV } from './registry.js';

const KIND_LABEL = {
    can: 'CAN', gpio: 'GPIO', serial: 'Serial', i2c: 'I²C', spi: 'SPI', net: 'Ethernet', fpga: 'FPGA',
    mcu: 'MCU', camera: 'Camera', thermal: 'Thermal', led: 'LED', display: 'Display',
};
const KIND_PAGE = { can: 'can', gpio: 'gpio', serial: 'serial', mcu: 'mcu', camera: 'camera', net: 'wired', thermal: 'monitoring' };

function isNvmeMount(mount) {
    return mount.physical === true && /^\/dev\/nvme\d+n\d+(p\d+)?$/.test(mount.source || '');
}

/** The board's declared peripherals, drawn as blocks on a board outline. */
function BoardView(manifest, store) {
    const peripherals = (manifest && manifest.peripherals) || [];
    if (!peripherals.length) return null;
    const groups = new Map();
    for (const p of peripherals) {
        if (!groups.has(p.kind)) groups.set(p.kind, []);
        groups.get(p.kind).push(p);
    }
    const ctx = store.context();
    const blocks = [...groups].map(([kind, items]) => {
        const pageId = KIND_PAGE[kind];
        const page = pageId && NAV.find(n => n.id === pageId);
        const reachable = page && !(page.adminOnly && ctx.role !== 'admin');
        const names = items.map(p => p.human_name || p.id).join(', ');
        const children = [el('strong', {}, `${KIND_LABEL[kind] || kind}${items.length > 1 ? ` ×${items.length}` : ''}`), el('span', { title: names }, names)];
        return reachable
            ? el('a', { class: 'board-block', href: `#/${pageId}` }, ...children)
            : el('div', { class: 'board-block' }, ...children);
    });
    return el('div', { class: 'board', role: 'group', 'aria-label': 'Board peripherals' },
        el('div', { class: 'board-title' },
            el('span', {}, manifest.board_name || manifest.model || 'Board'),
            el('span', {}, `${peripherals.length} peripherals declared`)),
        el('div', { class: 'board-grid' }, ...blocks));
}

function interfacesTable(network) {
    const configured = (network.config && network.config.interfaces) || [];
    const live = (network.live || []).filter(i => i.name !== 'lo');
    if (!live.length) return el('p', { class: 'not-reported' }, 'The device reported no network interfaces.');
    return Table({ columns: ['Interface', 'State', 'Addresses', 'MAC'], caption: 'Network interfaces' }, live.map((iface) => {
        const config = configured.find(item => item.name === iface.name);
        const addresses = (iface.addresses && iface.addresses.length)
            ? iface.addresses
            : (config && config.address ? [`${config.address}${config.prefix ? `/${config.prefix}` : ''}`] : []);
        return [
            el('strong', {}, iface.name),
            Badge(iface.operstate || 'unknown', iface.operstate === 'up' ? 'success' : 'neutral'),
            addresses.length ? addresses.join(', ') : el('span', { class: 'value-missing' }, 'No address'),
            el('code', {}, iface.mac || '—'),
        ];
    })).element;
}

function storageTable(vitals) {
    const rows = (vitals.mounts || []).filter(isNvmeMount).map((mount) => {
        const used = mount.total_bytes ? (1 - mount.avail_bytes / mount.total_bytes) * 100 : null;
        return [el('code', {}, mount.source), mount.target, mount.fstype || '—', used == null ? '—' : `${used.toFixed(0)}%`, fmtBytes(mount.avail_bytes)];
    });
    if (vitals.swap_total_bytes) {
        const used = (1 - (vitals.swap_free_bytes || 0) / vitals.swap_total_bytes) * 100;
        rows.push(['Swap', '—', 'swap', `${used.toFixed(0)}%`, fmtBytes(vitals.swap_free_bytes)]);
    }
    if (!rows.length) return null;
    return Table({ columns: ['Drive', 'Mount', 'Filesystem', 'Used', 'Free'], caption: 'Storage' }, rows).element;
}

function hardwareTable(usb, pci) {
    const devices = [];
    if (usb && usb.available === true) {
        (usb.devices || []).forEach(d => devices.push(['USB', el('code', {}, `${d.bus}:${d.device}`), el('code', {}, `${d.vendor_id}:${d.product_id}`), d.description || '—']));
    }
    if (pci && pci.available === true) {
        (pci.devices || []).forEach(d => devices.push(['PCI', el('code', {}, d.address), el('code', {}, `${d.vendor_id}:${d.product_id}`), d.description || d.class || '—']));
    }
    if (!devices.length) return null;
    return Table({ columns: ['Bus', 'Address', 'Vendor:product', 'Device'], caption: 'Attached hardware' }, devices).element;
}

export async function render(api, store) {
    const [config, info, vitals, network, usb, pci] = await Promise.all([
        api.get('/api/v1/system'),
        api.get('/api/v1/system/info').catch(() => null),
        api.get('/api/v1/monitoring/vitals').catch(() => ({})),
        api.get('/api/v1/network').catch(() => ({ live: [], config: {} })),
        api.get('/api/v1/io/usb').catch(() => null),
        api.get('/api/v1/io/pci').catch(() => null),
    ]);

    const cpu = Vital('CPU load (1 min)');
    const memory = Vital('Memory used');
    const temperature = Vital('Hottest sensor');
    const uptime = Vital('Uptime');
    const live = Badge('Connecting', 'neutral');

    function setLive(state) {
        const map = { live: ['Live', 'success'], lost: ['Connection lost', 'destructive'] };
        const [text, tone] = map[state] || ['Connecting', 'neutral'];
        live.textContent = text;
        live.className = `badge badge-${tone}`;
    }

    function update(snapshot) {
        const r = readVitals(snapshot);
        cpu.set(r.load == null ? null : r.load.toFixed(2));
        memory.set(r.memPct == null ? null : `${r.memPct.toFixed(0)}%`, null, r.memTotalKb ? `of ${fmtBytes(r.memTotalKb * 1024)}` : '');
        temperature.set(r.hottest == null ? null : `${r.hottest.toFixed(0)} °C`, null, r.throttled ? 'Throttling' : (r.hottestZone || ''));
        uptime.set(fmtUptime(r.uptime), null, r.bootCount != null ? `Boot ${r.bootCount}` : '');
    }
    update(vitals);

    const source = api.eventSource('/api/v1/events');
    source.addEventListener('vitals', (event) => {
        try { update(JSON.parse(event.data)); setLive('live'); } catch (_) { /* skip malformed tick */ }
    });
    source.addEventListener('error', () => setLive('lost'));
    store.registerCleanup(() => source.close());

    const hostname = config.hostname;
    const head = el('div', { class: 'device-head' },
        el('div', {},
            el('h1', { class: 'device-name' }, hostname || el('a', { href: '#/system' }, 'Set a hostname')),
            el('div', { class: 'device-sub' }, [info && info.board_name, info && info.model].filter(Boolean).join(' · ') || 'Board not identified')),
        el('div', { class: 'row' }, live));

    const facts = Card({ title: 'Device' }, Facts([
        ['Hostname', hostname],
        ['Board', info && info.board_name],
        ['Model', info && info.model],
        ['Platform', info && info.platform],
        ['Hardware revision', info && info.hardware_revision],
        ['Serial number', info && info.serial_number],
        ['Operating system', info && [info.os_name, info.os_version].filter(v => v && v !== 'unknown').join(' ')],
        ['OS revision', info && info.os_revision],
        ['Kernel', info && info.kernel_version],
        ['Bootloader', info && info.bootloader_version],
        ['WebConfig', info && [info.software_version, info.software_revision].filter(v => v && v !== 'unknown').join(' · ')],
    ]));

    const storage = storageTable(vitals);
    const hardware = hardwareTable(usb, pci);
    const board = BoardView(store.manifest, store);

    return el('div', {},
        head,
        VitalsGrid(cpu, memory, temperature, uptime),
        board,
        Card({ title: 'Network', actions: el('a', { href: '#/wired', class: 'btn btn-ghost btn-sm' }, 'Configure') }, interfacesTable(network)),
        facts,
        storage ? Card({ title: 'Storage' }, storage) : null,
        hardware ? Card({ title: 'Attached hardware' }, hardware) : null,
    );
}
