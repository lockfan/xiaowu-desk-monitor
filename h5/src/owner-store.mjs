const PREFIX = 'msp.owner.v1:';

export function describeOwnerFailure(message) {
  if (/OWNER_STORAGE_DEVICE_ID_CHANGED/.test(message)) return {
    kind: 'local', summary: '本机主人记录与浏览器设备 ID 未匹配',
    detail: '尚未证明设备拒绝了凭据。原记录保留；请沿用此前成功连接的浏览器及网页地址。',
  };
  if (/OWNER_STORAGE/.test(message)) return {
    kind: 'local', summary: '本机主人记录读取或校验异常',
    detail: '可能涉及浏览器存储、记录格式或匹配冲突，不能据此判定主人密码错误。未删除或重建记录。',
  };
  if (/OWNER_HARDWARE_MISMATCH/.test(message)) return {
    kind: 'hardware', summary: '认证后的硬件身份与原绑定记录不一致',
    detail: '已停止凭据迁移，原绑定保留；需要核对实际选中的底座。',
  };
  if (/OWNER_NOT_BOUND/.test(message)) return {
    kind: 'binding', summary: '设备主人绑定状态与本机记录不一致',
    detail: '尚不能确认原因；原记录保留，没有自动撤销或更换主人。',
  };
  return {kind: 'authentication', summary: '安全认证未通过，原因尚待核对',
    detail: '可能是设备拒绝了当前凭据或安全证明校验失败；仅凭此结果不能判断凭据已失效或设备属于其他主人。'};
}

/** Credentials belong to this origin and device, never the localhost server. */
export function readOwner(storage, deviceId) {
  if (typeof deviceId !== 'string' || !deviceId) throw new Error('OWNER_STORAGE_INVALID');
  const raw = storage.getItem(PREFIX + deviceId);
  if (raw === null) return null;
  let record;
  try { record = JSON.parse(raw); } catch { throw new Error('OWNER_STORAGE_INVALID'); }
  if (record?.version !== 1 || record.deviceId !== deviceId ||
      typeof record.username !== 'string' || typeof record.password !== 'string' ||
      !/^[a-f0-9]{32}$/.test(record.username) || !/^[a-f0-9]{64}$/.test(record.password) ||
      !['pending', 'confirmed'].includes(record.state)) throw new Error('OWNER_STORAGE_INVALID');
  return record;
}

export function prepareOwner(storage, deviceId) {
  // Preserve an uncertain claim across reloads; never generate a replacement
  // after losing the response to a possibly committed device transaction.
  const previous = readOwner(storage, deviceId);
  if (previous?.state === 'confirmed') throw new Error('OWNER_STORAGE_CONFIRMED_REQUIRES_TRANSFER');
  if (previous) return previous;
  const hex = size => Array.from(crypto.getRandomValues(new Uint8Array(size)), value => value.toString(16).padStart(2, '0')).join('');
  const record = {version: 1, deviceId, username: hex(16), password: hex(32), state: 'pending'};
  storage.setItem(PREFIX + deviceId, JSON.stringify(record));
  if (readOwner(storage, deviceId)?.password !== record.password) throw new Error('OWNER_STORAGE_UNAVAILABLE');
  return record;
}

export function confirmOwner(storage, deviceId) {
  const record = readOwner(storage, deviceId);
  if (!record) throw new Error('OWNER_STORAGE_INVALID');
  record.state = 'confirmed';
  storage.setItem(PREFIX + deviceId, JSON.stringify(record));
}

// Chrome's device ID can change with its permission backend. Only consider the
// credential belonging to the last authenticated hardware binding, never guess
// among arbitrary secrets. SRP and hardware identity must both verify first.
export function resolveOwner(storage, deviceId) {
  const direct = readOwner(storage, deviceId);
  if (direct) return {record: direct, expectedHardwareId: ''};
  const raw = storage.getItem('msp.binding.v1');
  if (!raw) return null;
  let binding;
  try { binding = JSON.parse(raw); } catch { throw new Error('OWNER_STORAGE_INVALID'); }
  if (binding?.version !== 1 || typeof binding.deviceId !== 'string' || !binding.deviceId ||
      typeof binding.hardwareId !== 'string' || !binding.hardwareId) throw new Error('OWNER_STORAGE_INVALID');
  const record = readOwner(storage, binding.deviceId);
  return record ? {record, expectedHardwareId: binding.hardwareId} : null;
}

export function migrateOwner(storage, sourceId, targetId, expectedHardwareId, actualHardwareId) {
  if (!expectedHardwareId || expectedHardwareId.toUpperCase() !== actualHardwareId.toUpperCase()) {
    throw new Error('OWNER_HARDWARE_MISMATCH');
  }
  const record = readOwner(storage, sourceId);
  if (!record) throw new Error('OWNER_STORAGE_INVALID');
  const existing = readOwner(storage, targetId);
  if (existing && (existing.username !== record.username || existing.password !== record.password)) {
    throw new Error('OWNER_STORAGE_CONFLICT');
  }
  storage.setItem(PREFIX + targetId, JSON.stringify({...record, deviceId: targetId, state: 'confirmed'}));
  if (readOwner(storage, targetId)?.password !== record.password) throw new Error('OWNER_STORAGE_UNAVAILABLE');
}

export function forgetOwner(storage, deviceId) { storage.removeItem(PREFIX + deviceId); }

export function parseOwnerState(bytes) {
  const value = JSON.parse(new TextDecoder('utf-8', {fatal: true}).decode(bytes));
  if (![1, 2].includes(value?.version) || typeof value.bound !== 'boolean' || typeof value.claimable !== 'boolean' ||
      typeof value.pending !== 'boolean' || !Number.isSafeInteger(value.generation) || value.generation < 0 ||
      !Number.isSafeInteger(value.error) || value.error < 0 || (value.bound && value.claimable) ||
      (value.pending && value.claimable) ||
      value.version === 2 && (typeof value.deviceId !== 'string' ||
        !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/.test(value.deviceId))) throw new Error('INVALID_OWNER_STATE');
  return {bound: value.bound, claimable: value.claimable, pending: value.pending,
    generation: value.generation, error: value.error,
    deviceId: value.version === 2 ? value.deviceId : ''};
}
