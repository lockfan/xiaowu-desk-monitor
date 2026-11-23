// A browser may still be releasing the old page's GATT connection after reload.
// Every retry starts with a fresh endpoint map; no secure session is reused.
export function waitForAdvertisement(device, options = /** @type {{signal?: AbortSignal, timeoutMs?: number}} */ ({})) {
  const {signal, timeoutMs = 10000} = options;
  if (signal?.aborted) return Promise.reject(new DOMException('蓝牙连接已取消', 'AbortError'));
  if (device.gatt?.connected || typeof device.watchAdvertisements !== 'function') return Promise.resolve();
  return new Promise((resolve, reject) => {
    const watcher = new AbortController();
    let settled = false;
    let timer;
    const finish = error => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      device.removeEventListener('advertisementreceived', received);
      signal?.removeEventListener('abort', cancelled);
      watcher.abort();
      if (error) reject(error); else resolve();
    };
    const received = () => finish();
    const cancelled = () => finish(new DOMException('蓝牙连接已取消', 'AbortError'));
    device.addEventListener('advertisementreceived', received);
    signal?.addEventListener('abort', cancelled, {once: true});
    timer = setTimeout(() => finish(new DOMException('10 秒内未收到已授权底座的实时广播', 'TimeoutError')), timeoutMs);
    Promise.resolve().then(() => {
      if (!settled) return device.watchAdvertisements({signal: watcher.signal});
    }).catch(finish);
  });
}

export async function discoverGatt(device, serviceUUID, options = {}) {
  const attempts = options.attempts ?? 3;
  const pause = options.pause ?? (ms => new Promise(resolve => setTimeout(resolve, ms)));
  let lastError;
  for (let attempt = 0; attempt < attempts; attempt++) {
    try {
      if (!device.gatt) throw new Error('浏览器没有可用的底座 GATT 服务');
      const server = await device.gatt.connect();
      const service = await server.getPrimaryService(serviceUUID);
      const endpoints = new Map();
      for (const characteristic of await service.getCharacteristics()) {
        try {
          const descriptor = await characteristic.getDescriptor(0x2901);
          endpoints.set(new TextDecoder().decode(await descriptor.readValue()), characteristic);
        } catch { /* Characteristics without endpoint names are not provisioning endpoints. */ }
      }
      if (!endpoints.has('prov-session') || !endpoints.has('proto-ver')) {
        throw new Error('未发现完整的底座认证服务');
      }
      return {server, service, endpoints};
    } catch (error) {
      lastError = error;
      if (device.gatt?.connected) device.gatt.disconnect();
      if (['SecurityError', 'NotAllowedError'].includes(error?.name)) throw error;
      if (attempt + 1 < attempts) await pause(500 * (attempt + 1));
    }
  }
  throw lastError;
}

export function chooseRememberedDevice(devices, lastDeviceId) {
  const index = devices.findIndex(device => device.id === lastDeviceId);
  return index >= 0 ? index : devices.length === 1 ? 0 : -1;
}

export function reconnectDelay(attempt) {
  return Math.min(1000 * 2 ** Math.min(Math.max(attempt, 0), 5), 30000);
}
