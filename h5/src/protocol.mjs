import protobuf from 'protobufjs/minimal.js';

export const SERVICE_UUID = '79ce0001-6ca8-4d38-a139-cb4974f90251';
export const DEVICE_PREFIX = 'MSP_';

export function describePhoneNetwork(online, type) {
  if (!online) return '浏览器报告当前离线，请检查手机 Wi-Fi 或蜂窝网络。';
  if (type === 'wifi') return '浏览器报告使用 Wi-Fi；无法读取 Wi-Fi 名称。';
  if (type === 'cellular') return '浏览器报告使用蜂窝网络；请检查是否已连接家中 Wi-Fi。';
  return '浏览器报告网络可用；未提供网络类型和 Wi-Fi 名称。此状态不代表互联网已验证连通。';
}

export function wifiNetworkChoices(networks) {
  const bySsid = new Map();
  const decoder = new TextDecoder('utf-8', {fatal: true});
  for (const network of networks) {
    if (!network.ssid?.length || !Number.isInteger(network.channel) || network.channel < 1 || network.channel > 14) continue;
    let ssid;
    try { ssid = decoder.decode(network.ssid); } catch { continue; }
    if (ssid.includes('\0')) continue;
    const choice = {ssid, rssi: network.rssi ?? -127, auth: network.auth ?? 0};
    const previous = bySsid.get(ssid);
    if (!previous || previous.rssi < choice.rssi) bySsid.set(ssid, choice);
  }
  return [...bySsid.values()].sort((left, right) => right.rssi - left.rssi);
}

// Wire field numbers follow ESP-IDF protocomm/proto/{session,sec2}.proto.
// Only the response fields needed to enforce our stricter policy are declared here.
// Reader-based decoding avoids runtime code generation, so the HTTP server can
// enforce a script CSP without unsafe-eval. Crypto remains in the standard library.
function readMessage(bytes, schema) {
  const reader = protobuf.Reader.create(bytes);
  const value = {};
  while (reader.pos < reader.len) {
    const tag = reader.uint32();
    const field = schema[tag >>> 3];
    if (!field) { reader.skipType(tag & 7); continue; }
    const [name, type] = field;
    if ((tag & 7) !== (type === 'number' ? 0 : 2)) throw new Error('INVALID_PROTOBUF_WIRE_TYPE');
    value[name] = type === 'number' ? reader.uint32()
      : type === 'bytes' ? reader.bytes() : readMessage(reader.bytes(), type);
  }
  return value;
}
const response0Schema = {1:['status','number'], 2:['devicePubkey','bytes'], 3:['deviceSalt','bytes']};
const response1Schema = {1:['status','number'], 2:['deviceProof','bytes'], 3:['deviceNonce','bytes']};
const sessionSchema = {2:['secVer','number'], 12:['sec2',{
  1:['msg','number'], 21:['sr0',response0Schema], 23:['sr1',response1Schema],
}]};

export function validateSessionResponse(bytes, step) {
  const response = readMessage(bytes, sessionSchema);
  const body = response.sec2;
  if (response.secVer !== 2 || !body || body.msg !== (step === 0 ? 1 : 3)) {
    throw new Error('SECURITY_VERSION_MISMATCH');
  }
  const value = step === 0 ? body.sr0 : body.sr1;
  if (!value || (value.status ?? 0) !== 0) throw new Error('AUTHENTICATION_REJECTED');
  // ESP-IDF serializes B as an MPI: a valid value can be shorter than 384 bytes.
  // The SRP client still rejects B % N == 0 before deriving any session key.
  if (step === 0 && (!value.devicePubkey?.length || value.devicePubkey.length > 384 || value.deviceSalt?.length !== 16)) {
    throw new Error('INVALID_SRP_PARAMETERS');
  }
  // The dependency accepts a missing proof or static IV. This product does neither.
  if (step === 1 && (value.deviceProof?.length !== 64 || value.deviceNonce?.length !== 12)) {
    throw new Error('MISSING_PROOF_OR_UNSAFE_NONCE');
  }
}

export function wifiCredentials(ssid, password) {
  const encoder = new TextEncoder();
  const ssidBytes = encoder.encode(ssid);
  const passwordBytes = encoder.encode(password);
  if (ssidBytes.length < 1 || ssidBytes.length > 32 || ssid.includes('\0')) {
    throw new Error('Wi-Fi 名称必须为 1–32 个 UTF-8 字节，且不能包含空字符');
  }
  if (password.includes('\0') || (passwordBytes.length !== 0 &&
      (passwordBytes.length < 8 || passwordBytes.length > 63))) {
    throw new Error('Wi-Fi 密码须为 8–63 个 UTF-8 字节；开放网络请留空');
  }
  return { ssid: ssidBytes, passphrase: passwordBytes };
}
