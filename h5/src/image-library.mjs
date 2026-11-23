export const IMAGE_CAPACITY = 20;
const MAX_FRAME_BYTES = 176128;
const IMAGE_FORMATS = {
  1: {profile: 'epd037-e6', width: 720, height: 480, bytes: 172800},
  2: {profile: 'gdey075t7-gray4', width: 800, height: 480, bytes: 96000},
};
const integer = (value, min, max) => Number.isSafeInteger(value) && value >= min && value <= max;

export function imageFileName(name) {
  const clean = String(name || '图片').replace(/[\x00-\x1f\x7f]/g, ' ');
  let result = '';
  for (const point of clean) {
    if (new TextEncoder().encode(result + point).length > 48) break;
    result += point;
  }
  return result || '图片';
}

export function parseImageLibrary(bytes) {
  const value = JSON.parse(new TextDecoder('utf-8', {fatal: true}).decode(bytes));
  if (value?.version !== 1 || value.capacity !== IMAGE_CAPACITY ||
      !integer(value.count, 0, IMAGE_CAPACITY) || !integer(value.revision, 0, 0xffffffff) ||
      !integer(value.state, 0, 5) || !integer(value.op, 0, 5) ||
      !integer(value.id, 0, 0xffffffff) || !integer(value.displayed, 0, 0xffffffff) ||
      !integer(value.error, 0, 10) || !integer(value.next, -1, IMAGE_CAPACITY - 1) ||
      !integer(value.waveformMs, 0, 240000) || !integer(value.totalMs, 0, 240000) ||
      !Array.isArray(value.items) || value.items.length > 1) throw new Error('图片库状态格式无效');
  if(value.dashboardRunning!==undefined&&typeof value.dashboardRunning!=='boolean') throw new Error('仪表盘渲染状态格式错误');
  if(value.dashboardRefreshing!==undefined&&typeof value.dashboardRefreshing!=='boolean') throw new Error('屏幕刷新状态格式错误');
  if(value.screensaverEnabled!==undefined&&typeof value.screensaverEnabled!=='boolean') throw new Error('夜间屏保开关状态格式错误');
  if(value.screensaverClockReady!==undefined&&typeof value.screensaverClockReady!=='boolean') throw new Error('夜间屏保时钟配置状态格式错误');
  if(value.screensaverBuiltinReady!==undefined&&typeof value.screensaverBuiltinReady!=='boolean') throw new Error('内置夜间屏保资源状态格式错误');
  if(value.screensaverStart!==undefined&&!integer(value.screensaverStart,0,1439)) throw new Error('夜间屏保开始时间格式错误');
  if(value.screensaverEnd!==undefined&&!integer(value.screensaverEnd,0,1439)) throw new Error('夜间屏保结束时间格式错误');
  if(value.screensaverImageId!==undefined&&!integer(value.screensaverImageId,0,0xffffffff)) throw new Error('夜间屏保图片编号格式错误');
  const items = value.items.map(item => {
    if (!integer(item?.id, 1, 0xffffffff) || typeof item.name !== 'string' ||
        new TextEncoder().encode(item.name).length > 63 || !integer(item.bytes, 1, MAX_FRAME_BYTES)) throw new Error('图片库条目格式无效');
    let width = 0, height = 0, format = 0, profile = null;
    if (item.format === undefined) {
      // Firmware <= 0.5.21 stored only the fixed E6 frame format.
      if (item.bytes === 172800) ({width, height, format, profile} = {width: 720, height: 480, format: 1, profile: 'epd037-e6'});
    } else if (integer(item.width, 1, 0xffff) && integer(item.height, 1, 0xffff) && integer(item.format, 0, 0xffff)) {
      width = item.width; height = item.height; format = item.format;
      const known = IMAGE_FORMATS[format];
      if (known && known.width === width && known.height === height && known.bytes === item.bytes) profile = known.profile;
    } else throw new Error('图片库条目格式无效');
    return {id: item.id, name: item.name, bytes: item.bytes, width, height, format, profile};
  });
  if (items.length > value.count || (value.next >= 0 && (items.length !== 1 || value.next >= value.count))) {
    throw new Error('图片库分页状态无效');
  }
  if(value.applied!==undefined && (!integer(value.applied,0,0xffffffff) || !integer(value.appliedResult,0,2))) throw new Error('应用记录格式无效');
  let upload;
  if(value.upload!==undefined) {
    const ip=value.upload?.ip, token=value.upload?.token;
    if(typeof ip!=='string' || !/^(?:10|192\.168|172\.(?:1[6-9]|2\d|3[01]))\./.test(ip) ||
       !/^[a-f0-9]{32}$/.test(token)) throw new Error('无线图片上传凭据无效');
    const octets=ip.split('.');
    if(octets.length!==4 || octets.some(part=>!/^\d{1,3}$/.test(part) || Number(part)>255 || String(Number(part))!==part))
      throw new Error('无线图片上传地址无效');
    upload={ip,token};
  }
  return {version: 1, capacity: IMAGE_CAPACITY, count: value.count, revision: value.revision,
    ...(value.applied===undefined?{}:{applied:value.applied,appliedResult:value.appliedResult,preview:value.preview===true}),
    ...(value.dashboardRunning===undefined?{}:{dashboardRunning:value.dashboardRunning}),
    ...(value.dashboardRefreshing===undefined?{}:{dashboardRefreshing:value.dashboardRefreshing}),
    ...(value.screensaverEnabled===undefined?{}:{screensaverEnabled:value.screensaverEnabled}),
    ...(value.screensaverClockReady===undefined?{}:{screensaverClockReady:value.screensaverClockReady}),
    ...(value.screensaverBuiltinReady===undefined?{}:{screensaverBuiltinReady:value.screensaverBuiltinReady}),
    ...(value.screensaverStart===undefined?{}:{screensaverStart:value.screensaverStart}),
    ...(value.screensaverEnd===undefined?{}:{screensaverEnd:value.screensaverEnd}),
    ...(value.screensaverImageId===undefined?{}:{screensaverImageId:value.screensaverImageId}),
    ...(upload?{upload}:{}), state: value.state, op: value.op, id: value.id, displayed: value.displayed, error: value.error,
    next: value.next, waveformMs: value.waveformMs, totalMs: value.totalMs, items};
}

export function libraryError(code) {
  return ['', '图片请求无效', '底座正在处理图片，请稍候', '设备存储操作失败', '图片校验失败',
    '已存满20张图片，请先删除后再上传', '图片已不存在，请更新列表', '屏幕刷新失败，请检查设备阶段日志',
    '设备未收到 BUSY 忙信号，无法确认刷屏完成；当前图片未确认。',
    '底座尚未连接 Wi-Fi，无法通过 Wi-Fi 上传图片。', '图片格式与 ESP 当前保存的屏型不匹配，已阻止该操作。'][code]
    || `图片操作失败（${code}）`;
}

// A valid device response is an operation result, not a broken BLE session.
export class ImageOperationError extends Error {
  constructor(code, snapshot = null) {
    super(libraryError(code));
    this.name = 'ImageOperationError';
    this.code = code;
    this.snapshot = snapshot;
  }
}

export async function readImageLibraryPages(requestPage) {
  const first = await requestPage(0);
  const items = [...first.items];
  let next = first.next;
  while (next >= 0) {
    if (items.length >= IMAGE_CAPACITY || next !== items.length) throw new Error('图片库分页顺序错误');
    const page = await requestPage(next);
    if (page.revision !== first.revision || page.count !== first.count) throw new Error('图片库已变化，请稍后刷新');
    items.push(...page.items);
    next = page.next;
  }
  if (items.length !== first.count || new Set(items.map(item => item.id)).size !== items.length) throw new Error('图片库列表不完整');
  return {...first, items};
}

export async function waitImageOperation(request, op, id, isCancelled, options = {}) {
  const now = options.now ?? Date.now;
  const pause = options.pause ?? (ms => new Promise(resolve => setTimeout(resolve, ms)));
  const deadline = now() + (op === 'show' ? 240000 : 15000);
  let state = await request({op, id});
  let firstPoll = true;
  for (;;) {
    if (isCancelled()) throw new Error('连接已中断，操作结果将在重连后读取');
    if (state.op !== (op === 'show' ? 3 : 2) || state.id !== id) throw new Error('设备操作状态不匹配');
    if (state.error || state.state === 4) throw new ImageOperationError(state.error || 7, state);
    if (state.state === 3) return state;
    if (now() >= deadline) throw new Error('设备操作超时，重连后确认结果');
    const delay = op === 'show' && firstPoll ? (options.firstPollDelayMs ?? 700) : 700;
    firstPoll = false;
    await pause(delay);
    if (isCancelled()) throw new Error('连接已中断，操作结果将在重连后读取');
    state = await request({op: 'status'});
  }
}
