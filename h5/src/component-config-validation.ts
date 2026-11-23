import type {ComponentConfigInstanceChange, ComponentConfigLayoutEntry, ComponentConfigSubmitRequest} from './component-config-client';

const SCHEMAS: Record<string, number> = {
  clock: 1, weather: 1, bambu: 3, countdown_anniversary: 1,
  daily_quote: 1, agenda_today: 1, gmail_unread: 2, ai_usage: 2,
  calendar: 1, lunar_almanac: 1,
};
const LAYOUT_KINDS = new Set([...Object.keys(SCHEMAS), 'note', 'forecast']);
const encoder = new TextEncoder();

function record(value: unknown): value is Record<string, unknown> {
  return !!value && typeof value === 'object' && !Array.isArray(value);
}
function keys(value: Record<string, unknown>, allowed: readonly string[]) {
  return Object.keys(value).every(key => allowed.includes(key));
}
function string(value: unknown, maxBytes: number, nonempty = false): value is string {
  return typeof value === 'string' && encoder.encode(value).byteLength <= maxBytes &&
    (!nonempty || value.trim().length > 0) && !/[\u0000-\u001f\u007f]/.test(value);
}
function date(value: unknown) { return typeof value === 'string' && /^\d{4}-\d{2}-\d{2}$/.test(value); }
function oneOf(value: unknown, options: readonly string[]) { return typeof value === 'string' && options.includes(value); }

function settingsValid(kind: string, value: unknown): boolean {
  if (!record(value)) return false;
  switch (kind) {
    case 'clock': return keys(value, ['timeZone', 'language']) && string(value.timeZone, 80, true) && oneOf(value.language, ['default', 'zh', 'en']);
    case 'weather': return keys(value, ['city', 'latitude', 'longitude', 'coordinateSystem', 'locationMode', 'temperatureUnit', 'language']) &&
      string(value.city, 80, true) && typeof value.latitude === 'number' && Number.isFinite(value.latitude) && Math.abs(value.latitude) <= 90 &&
      typeof value.longitude === 'number' && Number.isFinite(value.longitude) && Math.abs(value.longitude) <= 180 &&
      oneOf(value.coordinateSystem, ['WGS84', 'GCJ02']) && oneOf(value.locationMode, ['geo', 'city']) &&
      oneOf(value.temperatureUnit, ['c', 'f']) && oneOf(value.language, ['default', 'zh', 'en']);
    case 'bambu': return keys(value, ['name', 'printerIp', 'language']) && string(value.name, 32, true) &&
      typeof value.printerIp === 'string' && /^(?:\d{1,3}\.){3}\d{1,3}$/.test(value.printerIp) &&
      value.printerIp.split('.').every(part => Number(part) <= 255) &&
      (value.language === undefined || oneOf(value.language, ['zh', 'en']));
    case 'countdown_anniversary': return keys(value, ['name', 'date', 'startDate', 'repeat', 'mode', 'presetId', 'icon', 'language']) &&
      string(value.name, 48, true) && date(value.date) && date(value.startDate) && typeof value.repeat === 'boolean' &&
      oneOf(value.mode, ['down', 'up']) && string(value.presetId, 23) && string(value.icon, 15) &&
      (value.language === undefined || oneOf(value.language, ['default', 'zh', 'en']));
    case 'daily_quote': return keys(value, ['mode', 'language', 'custom']) && oneOf(value.mode, ['auto', 'custom']) &&
      oneOf(value.language, ['zh', 'en']) && Array.isArray(value.custom) && value.custom.length <= 5 && value.custom.every(item => string(item, 80));
    case 'agenda_today': return keys(value, ['source', 'privacy', 'language', 'items']) && oneOf(value.source, ['manual_http', 'todoist', 'dida365']) &&
      typeof value.privacy === 'boolean' && oneOf(value.language, ['default', 'zh', 'en']) && Array.isArray(value.items) && value.items.length <= 20 &&
      value.items.every(item => record(item) && keys(item, ['id', 'title', 'dueDate', 'dueTime', 'priority', 'completed', 'completedAtUtc', 'completedDate']) &&
        string(item.id, 32, true) && string(item.title, 48, true) && date(item.dueDate) && string(item.dueTime, 8) &&
        oneOf(item.priority, ['normal', 'high']) && typeof item.completed === 'boolean' && Number.isSafeInteger(item.completedAtUtc) &&
        Number(item.completedAtUtc) >= 0 && (item.completedDate === '' || date(item.completedDate)));
    case 'gmail_unread': case 'lunar_almanac': return Object.keys(value).length === 0;
    case 'ai_usage': return keys(value, ['provider', 'language']) && oneOf(value.provider, ['claude', 'codex']) && oneOf(value.language, ['default', 'zh', 'en']);
    case 'calendar': return keys(value, ['language']) && (Object.keys(value).length === 0 || oneOf(value.language, ['zh', 'en']));
    default: return false;
  }
}

function credentialsValid(change: Extract<ComponentConfigInstanceChange, {op: 'upsert'}>): boolean {
  const credentials = change.credentials;
  if (credentials === undefined) return true;
  if (!record(credentials) || Object.keys(credentials).length > 4) return false;
  const allowed: Record<string, readonly string[]> = {
    bambu: ['accessCode'], gmail_unread: ['refreshToken'], agenda_today: ['todoistClientId', 'todoistRefreshToken', 'didaApiToken'], ai_usage: ['authJson'],
  };
  const limits: Record<string, number> = {accessCode: 8, refreshToken: 512, todoistClientId: 96, todoistRefreshToken: 256, didaApiToken: 256};
  return Object.entries(credentials).every(([name, operation]) => {
    if (!(allowed[change.kind] ?? []).includes(name) || !record(operation)) return false;
    if (operation.op === 'remove') return Object.keys(operation).length === 1;
    if (operation.op === 'set') return Object.keys(operation).length === 2 && typeof operation.value === 'string' &&
      operation.value.length > 0 && operation.value.length <= (limits[name] ?? 0) && /^[\x21-\x7e]+$/.test(operation.value) &&
      (name !== 'accessCode' || /^[A-Za-z0-9]{8}$/.test(operation.value));
    return change.kind === 'ai_usage' && name === 'authJson' && operation.op === 'consume-pending' &&
      Object.keys(operation).length === 2 && typeof operation.pendingId === 'string' && /^[A-Za-z0-9_-]{1,64}$/.test(operation.pendingId);
  });
}

function layoutValid(layout: ComponentConfigLayoutEntry[]): boolean {
  if (layout.length > 18) return false;
  const ids = new Set<string>(), cells = new Set<string>();
  for (const item of layout) {
    if (!record(item) || !keys(item, ['id', 'kind', 'col', 'row', 'w', 'h', 'enabled', 'language']) ||
        !/^[A-Za-z0-9_-]{1,64}$/.test(item.id) || ids.has(item.id) || !LAYOUT_KINDS.has(item.kind) ||
        !Number.isInteger(item.col) || !Number.isInteger(item.row) || !Number.isInteger(item.w) || !Number.isInteger(item.h) ||
        item.col < 1 || item.row < 1 || item.w < 1 || item.h < 1 || item.col + item.w - 1 > 3 || item.row + item.h - 1 > 6 ||
        typeof item.enabled !== 'boolean' || (item.language !== undefined && !['zh', 'en'].includes(item.language))) return false;
    ids.add(item.id);
    for (let x = item.col; x < item.col + item.w; x++) for (let y = item.row; y < item.row + item.h; y++) {
      const key = `${x}:${y}`; if (cells.has(key)) return false; cells.add(key);
    }
  }
  return true;
}

export function validateComponentConfigSubmit(request: ComponentConfigSubmitRequest): void {
  if (!Array.isArray(request.changes) || request.changes.length > 18 || !Array.isArray(request.layout) || !layoutValid(request.layout))
    throw new Error('COMPONENT_CONFIG_LIMIT_OR_LAYOUT_INVALID');
  const changes = new Set<string>();
  for (const change of request.changes) {
    if (!/^[A-Za-z0-9_-]{1,64}$/.test(change.id) || !/^[a-z0-9_]{1,32}$/.test(change.kind) || changes.has(change.id))
      throw new Error('COMPONENT_CONFIG_CHANGE_ID_INVALID');
    changes.add(change.id);
    if (change.op === 'remove') {
      if (Object.keys(change).some(key => !['op', 'id', 'kind'].includes(key))) throw new Error('COMPONENT_CONFIG_REMOVE_INVALID');
    } else if (change.op === 'upsert') {
      if (!Object.hasOwn(SCHEMAS, change.kind)) throw new Error(`COMPONENT_CONFIG_SETTINGS_INVALID kind=${change.kind} section=kind`);
      if (Object.keys(change).some(key => !['op', 'id', 'kind', 'schema', 'settings', 'credentials'].includes(key)))
        throw new Error(`COMPONENT_CONFIG_SETTINGS_INVALID kind=${change.kind} section=change`);
      if (change.schema !== SCHEMAS[change.kind]) throw new Error(`COMPONENT_CONFIG_SETTINGS_INVALID kind=${change.kind} section=schema`);
      if (!settingsValid(change.kind, change.settings)) throw new Error(`COMPONENT_CONFIG_SETTINGS_INVALID kind=${change.kind} section=settings`);
      if (!credentialsValid(change)) throw new Error(`COMPONENT_CONFIG_SETTINGS_INVALID kind=${change.kind} section=credentials`);
    } else throw new Error('COMPONENT_CONFIG_OPERATION_INVALID');
  }
  const layoutById = new Map(request.layout.map(item => [item.id, item]));
  if (request.changes.some(change => change.op === 'remove' ? layoutById.has(change.id) : layoutById.get(change.id)?.kind !== change.kind))
    throw new Error('COMPONENT_CONFIG_LAYOUT_INSTANCE_MISMATCH');
}
