import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

// The frontend has no package.json that would mark its files as modules.
const source = readFileSync(new URL('../../frontend/core/update-status.js', import.meta.url), 'utf8');
const { UpdateStatus } = await import(`data:text/javascript,${encodeURIComponent(source)}`);

const slots = [{ name: 'A', running: true }, { name: 'B', running: false }];
const writing = (percent) => ({ available: true, error: '', phase: 'writing-rootfs', percent, slots });
const idle = { available: true, error: '', phase: 'idle', percent: 0, slots };
const missed = { available: false, error: 'istate did not answer in time', phase: '', percent: 0, slots: [] };

test('one slow answer during an install keeps slots and progress', () => {
    const u = new UpdateStatus();
    u.take(writing(40), 0);
    assert.deepEqual(u.take(missed, 7000), { status: writing(40), miss: 'waiting' });
    assert.deepEqual(u.take(writing(45), 9000), { status: writing(45), miss: '' });
});

test('several misses over 30 s are reported, still with the progress, and it recovers', () => {
    const u = new UpdateStatus();
    u.take(writing(40), 0);
    for (const at of [5000, 12000, 19000, 26000, 33000]) assert.equal(u.take(missed, at).miss, 'waiting', `${at}`);
    assert.deepEqual(u.take(missed, 40000), { status: writing(40), miss: 'lost' });
    assert.deepEqual(u.take(writing(80), 42000), { status: writing(80), miss: '' });
    assert.equal(u.take(missed, 100000).miss, 'waiting', 'the count starts again');
});

test('two misses far apart are not several in a row', () => {
    const u = new UpdateStatus();
    u.take(writing(40), 0);
    u.take(missed, 1000);
    assert.equal(u.take(missed, 90000).miss, 'waiting');
});

test('an install that was just accepted counts as running', () => {
    const u = new UpdateStatus();
    u.take(idle, 0);
    u.installOrdered();
    assert.deepEqual(u.take(missed, 5000), { status: idle, miss: 'waiting' });
    u.take(idle, 6000);
    assert.deepEqual(u.take(missed, 7000), { status: missed, miss: '' });
});

test('without an install a miss is shown at once', () => {
    const u = new UpdateStatus();
    assert.deepEqual(u.take(missed, 0), { status: missed, miss: '' });
    u.take(idle, 1);
    assert.deepEqual(u.take(missed, 2), { status: missed, miss: '' });
    u.take({ ...idle, phase: 'awaiting-reboot' }, 3);
    assert.deepEqual(u.take(missed, 4), { status: missed, miss: '' });
});
