import test from 'node:test';
import assert from 'node:assert/strict';
import {discoverGatt, chooseRememberedDevice, waitForAdvertisement} from '../h5/src/bluetooth-reconnect.mjs';

const characteristic = name => ({
  getDescriptor: async () => ({readValue: async () => new TextEncoder().encode(name)}),
});

test('Restored devices wait for a live advertisement and stop watching before connecting', async () => {
  const device = new EventTarget();
  let watcherSignal;
  device.watchAdvertisements = async ({signal}) => { watcherSignal = signal; };
  let completed = false;
  const waiting = waitForAdvertisement(device).then(() => { completed = true; });
  await Promise.resolve();
  assert.equal(completed, false);
  assert.equal(watcherSignal.aborted, false);
  device.dispatchEvent(new Event('advertisementreceived'));
  await waiting;
  assert.equal(completed, true);
  assert.equal(watcherSignal.aborted, true);
});

test('Closing a page cancels advertisement waiting and releases the watcher', async () => {
  const device = new EventTarget();
  const cancellation = new AbortController();
  let watcherSignal;
  device.watchAdvertisements = async ({signal}) => { watcherSignal = signal; };
  const waiting = waitForAdvertisement(device, {signal: cancellation.signal});
  await Promise.resolve();
  cancellation.abort();
  await assert.rejects(waiting, {name: 'AbortError'});
  assert.equal(watcherSignal.aborted, true);
});

test('Advertisement timeout releases scanning and remains retryable', async () => {
  const device = new EventTarget();
  let watcherSignal;
  device.watchAdvertisements = async ({signal}) => { watcherSignal = signal; };
  await assert.rejects(waitForAdvertisement(device, {timeoutMs: 5}), {name: 'TimeoutError'});
  assert.equal(watcherSignal.aborted, true);
});

test('Browsers without advertisement watching retain direct GATT fallback', async () => {
  await waitForAdvertisement({gatt: {connected: false}});
});

test('Browser service permission rejection is surfaced without futile GATT retries', async () => {
  const denied = new DOMException('Origin is not allowed to access this service', 'SecurityError');
  let attempts = 0;
  let disconnected = false;
  const device = {gatt: {connected: false,
    async connect() { attempts++; this.connected = true; return {getPrimaryService: async () => { throw denied; }}; },
    disconnect() { disconnected = true; this.connected = false; },
  }};
  await assert.rejects(discoverGatt(device, 'service', {pause: async () => { assert.fail('Permission errors must not retry'); }}), error => error === denied);
  assert.equal(attempts, 1);
  assert.equal(disconnected, true);
});

test('Reload retries a releasing GATT connection and discovers fresh endpoints', async () => {
  let connections = 0;
  const pauses = [];
  const service = {getCharacteristics: async () => [characteristic('prov-session'), characteristic('proto-ver')]};
  const device = {gatt: {
    connected: false,
    connect: async () => {
      if (++connections === 1) throw new Error('GATT still releasing previous page');
      return {getPrimaryService: async () => service};
    },
    disconnect() { this.connected = false; },
  }};
  const result = await discoverGatt(device, 'service', {pause: async ms => pauses.push(ms)});
  assert.equal(connections, 2);
  assert.deepEqual(pauses, [500]);
  assert.deepEqual([...result.endpoints.keys()], ['prov-session', 'proto-ver']);
});

test('Failed endpoint discovery disconnects and does not leak partial endpoints into retry', async () => {
  let attempt = 0;
  let disconnects = 0;
  const device = {gatt: {
    connected: false,
    async connect() {
      this.connected = true;
      ++attempt;
      return {getPrimaryService: async () => ({getCharacteristics: async () => attempt === 1
        ? [characteristic('stale-endpoint')]
        : [characteristic('prov-session'), characteristic('proto-ver')]})};
    },
    disconnect() { disconnects++; this.connected = false; },
  }};
  const result = await discoverGatt(device, 'service', {pause: async () => {}});
  assert.equal(disconnects, 1);
  assert.equal(result.endpoints.has('stale-endpoint'), false);
});

test('Missing authentication endpoints fail after bounded retries', async () => {
  let attempts = 0;
  const device = {gatt: {connected: false,
    connect: async () => { attempts++; return {getPrimaryService: async () => ({getCharacteristics: async () => []})}; },
    disconnect() {},
  }};
  await assert.rejects(discoverGatt(device, 'service', {pause: async () => {}}), /完整/);
  assert.equal(attempts, 3);
});

test('Remembered selection uses last device ID, never chooses an arbitrary device among many', () => {
  const devices = [{id: 'a'}, {id: 'b'}];
  assert.equal(chooseRememberedDevice(devices, 'b'), 1);
  assert.equal(chooseRememberedDevice(devices, 'missing'), -1);
  assert.equal(chooseRememberedDevice([devices[0]], ''), 0);
  assert.equal(chooseRememberedDevice([], ''), -1);
});
