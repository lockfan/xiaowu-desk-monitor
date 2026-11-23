import {createHash} from 'node:crypto';

const TODOIST_API = 'https://api.todoist.com/api/v1';
const DIDA_MCP = 'https://mcp.dida365.com';
const MAX_PAGES = 10;
const MAX_PROVIDER_RECORDS = 2000;
const MAX_MCP_PROJECTS = 128;
const MAX_MCP_TOOLS = 200;
const MAX_RESPONSE_BYTES = 1024 * 1024;

export class AgendaProviderError extends Error {
  constructor(code, message, {retryable = false, status = 0} = {}) {
    super(message);
    this.name = 'AgendaProviderError';
    this.code = code;
    this.retryable = retryable;
    this.status = status;
  }
}

function fail(code, message, options) {
  throw new AgendaProviderError(code, message, options);
}

function validToken(value) {
  return typeof value === 'string' && value.trim().length > 0 && value.length <= 4096;
}

function validDate(value) {
  if (typeof value !== 'string' || !/^\d{4}-\d{2}-\d{2}$/.test(value)) return false;
  const [year, month, day] = value.split('-').map(Number);
  const parsed = new Date(Date.UTC(year, month - 1, day));
  return parsed.getUTCFullYear() === year && parsed.getUTCMonth() + 1 === month && parsed.getUTCDate() === day;
}

function timeZonePartsFormatter(timeZone) {
  try {
    return new Intl.DateTimeFormat('en-CA', {
      timeZone, year: 'numeric', month: '2-digit', day: '2-digit',
      hour: '2-digit', minute: '2-digit', second: '2-digit', hourCycle: 'h23',
    });
  } catch {
    fail('INVALID_TIMEZONE', 'Unsupported agenda timezone');
  }
}

function partsOf(formatter, date) {
  const parts = Object.fromEntries(formatter.formatToParts(date).map(part => [part.type, part.value]));
  return {year: Number(parts.year), month: Number(parts.month), day: Number(parts.day),
    hour: Number(parts.hour), minute: Number(parts.minute), second: Number(parts.second)};
}

function localMidnightUtc(date, timeZone) {
  const [year, month, day] = date.split('-').map(Number);
  const target = Date.UTC(year, month - 1, day);
  const formatter = timeZonePartsFormatter(timeZone);
  let guess = target;
  for (let attempt = 0; attempt < 4; attempt++) {
    const parts = partsOf(formatter, new Date(guess));
    const represented = Date.UTC(parts.year, parts.month - 1, parts.day, parts.hour, parts.minute, parts.second);
    const correction = represented - target;
    if (correction === 0) break;
    guess -= correction;
  }
  return new Date(guess);
}

function nextDate(date) {
  const [year, month, day] = date.split('-').map(Number);
  const value = new Date(Date.UTC(year, month - 1, day + 1));
  return `${value.getUTCFullYear()}-${String(value.getUTCMonth() + 1).padStart(2, '0')}-${String(value.getUTCDate()).padStart(2, '0')}`;
}

function daysBefore(date, days) {
  const [year, month, day] = date.split('-').map(Number);
  const value = new Date(Date.UTC(year, month - 1, day - days));
  return `${value.getUTCFullYear()}-${String(value.getUTCMonth() + 1).padStart(2, '0')}-${String(value.getUTCDate()).padStart(2, '0')}`;
}

function agendaDayRange(date, timeZone) {
  const start = localMidnightUtc(date, timeZone);
  const end = localMidnightUtc(nextDate(date), timeZone);
  return {since: start.toISOString(), until: end.toISOString()};
}

function localDateTime(isoValue, timeZone) {
  if (typeof isoValue !== 'string' || !isoValue) return null;
  const floating = /^(\d{4}-\d{2}-\d{2})[T ]([01]\d|2[0-3]):([0-5]\d)(?::([0-5]\d)(?:\.\d+)?)?$/.exec(isoValue);
  if (floating && validDate(floating[1])) return {
    date: floating[1], time: `${floating[2]}:${floating[3]}:${floating[4] ?? '00'}`,
  };
  const instant = new Date(isoValue);
  if (!Number.isFinite(instant.getTime())) return null;
  const parts = partsOf(timeZonePartsFormatter(timeZone), instant);
  return {
    date: `${parts.year}-${String(parts.month).padStart(2, '0')}-${String(parts.day).padStart(2, '0')}`,
    time: `${String(parts.hour).padStart(2, '0')}:${String(parts.minute).padStart(2, '0')}:${String(parts.second).padStart(2, '0')}`,
  };
}

function instantEpoch(value, timeZone) {
  if (typeof value !== 'string' || !value) return null;
  const floating = /^(\d{4}-\d{2}-\d{2})[T ]([01]\d|2[0-3]):([0-5]\d)(?::([0-5]\d)(?:\.\d+)?)?$/.exec(value);
  if (floating && validDate(floating[1])) {
    const midnight = localMidnightUtc(floating[1], timeZone).getTime();
    return midnight + (Number(floating[2]) * 3600 + Number(floating[3]) * 60 + Number(floating[4] ?? 0)) * 1000;
  }
  const instant = new Date(value).getTime();
  return Number.isFinite(instant) ? instant : null;
}

function stableId(provider, externalId) {
  const normalized = String(externalId ?? '').trim();
  if (!normalized) return null;
  const prefix = provider === 'todoist' ? 'td-' : 'dd-';
  return `${prefix}${createHash('sha256').update(`${provider}:${normalized}`).digest('hex').slice(0, 24)}`;
}

function truncateUtf8(value, maxBytes) {
  let output = '';
  let bytes = 0;
  for (const character of value) {
    const size = Buffer.byteLength(character, 'utf8');
    if (bytes + size > maxBytes) break;
    output += character;
    bytes += size;
  }
  return output;
}

function firstString(...values) {
  return values.find(value => typeof value === 'string' && value.length > 0) ?? '';
}

function firstIdentifier(...values) {
  for (const value of values) {
    if (typeof value === 'string' && value.trim()) return value.trim();
    if (typeof value === 'number' && Number.isSafeInteger(value)) return String(value);
  }
  return '';
}

function firstDateValue(...values) {
  for (const value of values) {
    if (typeof value === 'string' && value.trim()) return value.trim();
    if (typeof value === 'number' && Number.isFinite(value)) {
      const milliseconds = Math.abs(value) < 100000000000 ? value * 1000 : value;
      const date = new Date(milliseconds);
      if (Number.isFinite(date.getTime())) return date.toISOString();
    }
  }
  return '';
}

function taskDue(task, timezone) {
  const due = task?.due && typeof task.due === 'object' ? task.due : {};
  const allDay = [task?.isAllDay, task?.is_all_day, task?.allDay, task?.all_day,
    due.isAllDay, due.is_all_day, due.allDay, due.all_day].some(value => value === true || value === 1);
  if (allDay) {
    const value = firstDateValue(task?.dueDate, task?.due_date, due.date, due.datetime,
      task?.dueDateTime, task?.due_datetime, task?.dueDateTimeString, task?.due_date_time);
    if (!value) return null;
    if (/^\d{4}-\d{2}-\d{2}$/.test(value)) return validDate(value) ? {date:value, time:''} : null;
    const local = localDateTime(value, timezone);
    return local ? {date:local.date, time:''} : null;
  }
  const dateOnly = firstString(task?.dueDate, task?.due_date, due.date);
  // Todoist v1 stores timed due dates in due.date itself (including floating
  // local timestamps), rather than in due.datetime. Preserve that timestamp
  // before the date-only path truncates it below.
  const embeddedDateTime = [task?.dueDate, task?.due_date, due.date]
    .find(value => typeof value === 'string' && /[T ]\d{2}:\d{2}/.test(value)) ?? '';
  const instant = firstDateValue(task?.dueDateTime, task?.due_datetime, task?.dueDateTimeString,
    task?.due_date_time, due.datetime, embeddedDateTime);
  const dateTime = instant ? localDateTime(instant, timezone) : null;
  if (dateTime) return dateTime;

  if (dateOnly) {
    const date = dateOnly.slice(0, 10);
    if (!validDate(date)) return null;
    const time = firstString(task?.dueTime, task?.due_time, due.time);
    if (!time) return {date, time: ''};
    const normalizedTime = /^\d{2}:\d{2}$/.test(time) ? `${time}:00` : time;
    return /^([01]\d|2[0-3]):[0-5]\d:[0-5]\d$/.test(normalizedTime)
      ? {date, time: normalizedTime} : {date, time: ''};
  }
  return null;
}

function completedInstant(task) {
  return firstDateValue(task?.completedAt, task?.completed_at, task?.completedTime,
    task?.completed_time, task?.doneAt, task?.done_at);
}

function isCompleted(task) {
  const status = task?.status;
  if (task?.isCompleted === true || task?.is_completed === true || task?.completed === true || task?.done === true) return true;
  if (typeof status === 'string') return ['completed', 'complete', 'done', 'closed'].includes(status.toLowerCase());
  // Dida365 Open API task status uses 2 for completed; Todoist active filter
  // results do not expose a numeric completion status.
  return Number(status) === 2;
}

function mapTask(provider, task, date, timezone, {completedFromToday = false} = {}) {
  if (!task || typeof task !== 'object' || Array.isArray(task)) return null;
  const externalId = firstIdentifier(task.id, task.taskId, task.task_id, task.uuid);
  const id = stableId(provider, externalId);
  const rawTitle = firstString(task.content, task.title, task.name, task.text)
    .replace(/[\u0000-\u001f\u007f-\u009f]/g, ' ').replace(/\s+/gu, ' ').trim();
  const title = truncateUtf8(rawTitle, 48);
  if (!id || !title) return null;

  const completed = isCompleted(task) || completedFromToday;
  const due = taskDue(task, timezone);
  const completionTime = completedInstant(task);
  const completedAtMs = completionTime ? instantEpoch(completionTime, timezone) : null;
  const completionLocal = completionTime ? localDateTime(completionTime, timezone) : null;
  if (completedFromToday && completionLocal && completionLocal.date !== date) return null;
  if (completed && !completedFromToday && completionLocal?.date !== date) return null;
  if (completedFromToday && (!due || !validDate(due.date))) {
    // The component counts work completed today even when the provider task
    // had no due date. It becomes an all-day entry in today's display snapshot.
    if (completedAtMs !== null) {
      const completedLocal = localDateTime(completionTime, timezone);
      if (completedLocal?.date === date) return {
        id, externalId, title, dueDate: date, dueTime: '', completed: true,
        highestPriority: provider === 'todoist' ? Number(task.priority) >= 4 : Number(task.priority) >= 4,
        overdue: false, completedAtUtc: Math.floor(completedAtMs / 1000),
      };
    }
    return null;
  }

  if (!due && !completedFromToday) return null;
  const dueDate = due?.date ?? date;
  const completedToday = completed && (completedFromToday || completionLocal?.date === date);
  if (!completed && dueDate < date && (Date.parse(`${date}T00:00:00Z`) - Date.parse(`${dueDate}T00:00:00Z`)) / 86400000 > 7)
    return null;
  // Keep still-open overdue tasks visible in today's agenda. Future-dated
  // tasks stay out; completed tasks are included only when completed today.
  if (dueDate > date && !(completed && completedToday)) return null;
  const priority = Number(task.priority ?? task.importance ?? 0);
  return {
    id, externalId, title, dueDate, dueTime: due?.time ?? '', completed,
    highestPriority: provider === 'todoist' ? priority >= 4 : priority >= 4,
    overdue: !completed && dueDate < date,
    completedAtUtc: completedAtMs !== null ? Math.floor(completedAtMs / 1000) : 0,
  };
}

function stableSort(items) {
  return items.sort((left, right) => Number(right.overdue) - Number(left.overdue) ||
    (left.overdue && right.overdue ? left.dueDate.localeCompare(right.dueDate) : 0) ||
    (left.dueTime || '99:99:99').localeCompare(right.dueTime || '99:99:99') ||
    left.title.localeCompare(right.title));
}

function makeSnapshot(provider, date, timezone, rawTasks, completedTodayTasks = []) {
  const merged = new Map();
  // Active records override completed history when a task was reopened today.
  for (const task of completedTodayTasks) {
    const item = mapTask(provider, task, date, timezone, {completedFromToday: true});
    if (item) merged.set(item.externalId, item);
  }
  for (const task of rawTasks) {
    const item = mapTask(provider, task, date, timezone);
    if (item) merged.set(item.externalId, item);
  }
  const items = stableSort([...merged.values()]);
  const totalCount = items.length;
  const completedCount = items.filter(item => item.completed).length;
  const overdueCount = items.filter(item => item.overdue).length;
  const snapshotItems = items.slice(0, 20).map(({externalId, ...item}) => item);
  return {
    schema: 1,
    provider,
    date,
    timezone,
    generatedAt: new Date().toISOString(),
    sourceUpdatedAt: null,
    stale: false,
    truncated: totalCount > 20,
    countsComplete: true,
    totalCount,
    completedCount,
    pendingCount: totalCount - completedCount,
    overdueCount,
    items: snapshotItems,
  };
}

async function readJsonResponse(response, label) {
  const reader = response.body?.getReader();
  if (!reader) fail('PROVIDER_RESPONSE', `${label} returned an empty response`);
  const chunks = [];
  let size = 0;
  try {
    while (true) {
      const {done, value} = await reader.read();
      if (done) break;
      size += value.byteLength;
      if (size > MAX_RESPONSE_BYTES) {
        await reader.cancel();
        fail('PROVIDER_RESPONSE_TOO_LARGE', `${label} response exceeded the 1 MiB limit`);
      }
      chunks.push(value);
    }
  } finally {
    reader.releaseLock();
  }
  try {
    return JSON.parse(new TextDecoder().decode(Buffer.concat(chunks.map(chunk => Buffer.from(chunk)))));
  } catch {
    fail('PROVIDER_RESPONSE', `${label} returned invalid JSON`);
  }
}

async function readTextResponse(response, label) {
  const reader = response.body?.getReader();
  if (!reader) fail('PROVIDER_RESPONSE', `${label} returned an empty response`);
  const chunks = [];
  let size = 0;
  try {
    while (true) {
      const {done, value} = await reader.read();
      if (done) break;
      size += value.byteLength;
      if (size > MAX_RESPONSE_BYTES) {
        await reader.cancel();
        fail('PROVIDER_RESPONSE_TOO_LARGE', `${label} response exceeded the 1 MiB limit`);
      }
      chunks.push(value);
    }
  } finally {
    reader.releaseLock();
  }
  return Buffer.concat(chunks.map(chunk => Buffer.from(chunk))).toString('utf8');
}

function classifyHttpError(status, provider) {
  if (status === 401 || status === 403) return new AgendaProviderError('AUTH_EXPIRED', `${provider} authorization is invalid`, {status});
  if (status === 429) return new AgendaProviderError('RATE_LIMITED', `${provider} rate limit reached`, {retryable: true, status});
  if (status >= 500) return new AgendaProviderError('PROVIDER_UNAVAILABLE', `${provider} is temporarily unavailable`, {retryable: true, status});
  return new AgendaProviderError('PROVIDER_REQUEST', `${provider} rejected the read request`, {status});
}

async function requestJson(url, token, {fetchImpl, signal, provider, headers = {}}) {
  let response;
  try {
    response = await fetchImpl(url, {
      method: 'GET',
      redirect: 'error',
      signal,
      headers: {Authorization: `Bearer ${token}`, Accept: 'application/json', ...headers},
    });
  } catch (error) {
    if (error?.name === 'AbortError') fail('TIMEOUT', `${provider} request timed out`, {retryable: true});
    fail('NETWORK', `${provider} could not be reached`, {retryable: true});
  }
  if (!response.ok) throw classifyHttpError(response.status, provider);
  return readJsonResponse(response, provider);
}

function taskArray(payload) {
  if (Array.isArray(payload)) return payload;
  if (!payload || typeof payload !== 'object') return null;
  for (const key of ['results', 'tasks', 'items', 'data']) {
    if (Array.isArray(payload[key])) return payload[key];
    const nested = taskArray(payload[key]);
    if (nested) return nested;
  }
  return null;
}

function nextCursor(payload) {
  if (!payload || typeof payload !== 'object') return null;
  const cursor = payload.next_cursor ?? payload.nextCursor ?? payload.cursor;
  return typeof cursor === 'string' && cursor.length ? cursor : null;
}

async function todoistPages(path, params, token, options) {
  const records = [];
  let cursor = null;
  for (let page = 0; page < MAX_PAGES; page++) {
    const query = new URLSearchParams(params);
    if (cursor) query.set('cursor', cursor);
    const payload = await requestJson(`${TODOIST_API}${path}?${query}`, token,
      {...options, provider: 'Todoist'});
    const batch = taskArray(payload);
    if (!batch) fail('PROVIDER_SCHEMA', 'Todoist returned an unexpected task list');
    records.push(...batch);
    if (records.length > MAX_PROVIDER_RECORDS) fail('PROVIDER_LIMIT', 'Todoist returned too many tasks for a bounded snapshot');
    cursor = nextCursor(payload);
    if (!cursor) return records;
  }
  fail('PROVIDER_LIMIT', 'Todoist pagination exceeded the bounded page limit');
}

async function fetchTodoistToday(token, date, timezone, options) {
  const range = agendaDayRange(date, timezone);
  const completed = await todoistPages('/tasks/completed/by_due_date', {...range, limit: '200'}, token, options);
  const active = await todoistPages('/tasks/filter', {query: 'today | overdue', limit: '200'}, token, options);
  return makeSnapshot('todoist', date, timezone, active, completed);
}

function mcpValueFromSse(text, requestId) {
  const events = text.split(/\r?\n\r?\n/).flatMap(block => {
    const data = block.split(/\r?\n/).filter(line => line.startsWith('data:')).map(line => line.slice(5).trim()).join('\n');
    if (!data || data === '[DONE]') return [];
    try { return [JSON.parse(data)]; } catch { return []; }
  });
  return events.find(event => event?.id === requestId) ?? events.at(-1) ?? null;
}

function mcpTextPayload(payload) {
  if (payload && typeof payload === 'object' && payload.structuredContent) return payload.structuredContent;
  const textBlock = payload?.content?.find?.(part => part.type === 'text' && typeof part.text === 'string');
  if (!textBlock) return payload;
  const text = textBlock.text.trim();
  try { return JSON.parse(text); } catch { return {text}; }
}

class DidaMcpClient {
  constructor(token, {fetchImpl, signal}) {
    this.token = token;
    this.fetchImpl = fetchImpl;
    this.signal = signal;
    this.id = 0;
    this.sessionId = '';
    this.initialized = false;
    this.protocolVersion = '2025-03-26';
  }

  async send(method, params, {notification = false} = {}) {
    const id = notification ? undefined : ++this.id;
    const body = {jsonrpc: '2.0', ...(id === undefined ? {} : {id}), method, ...(params === undefined ? {} : {params})};
    const headers = {
      Authorization: `Bearer ${this.token}`,
      Accept: 'application/json, text/event-stream',
      'Content-Type': 'application/json',
    };
    if (this.initialized) headers['MCP-Protocol-Version'] = this.protocolVersion;
    if (this.sessionId) headers['Mcp-Session-Id'] = this.sessionId;
    let response;
    try {
      response = await this.fetchImpl(DIDA_MCP, {method: 'POST', redirect: 'error', signal: this.signal,
        headers, body: JSON.stringify(body)});
    } catch (error) {
      if (error?.name === 'AbortError') fail('TIMEOUT', '滴答清单请求超时', {retryable: true});
      fail('NETWORK', '滴答清单 MCP 服务暂不可用', {retryable: true});
    }
    if (response.status === 401 || response.status === 403) throw classifyHttpError(response.status, '滴答清单');
    if (response.status === 429 || response.status >= 500) throw classifyHttpError(response.status, '滴答清单');
    if (!response.ok && response.status !== 202) throw classifyHttpError(response.status, '滴答清单');
    const sessionId = response.headers.get('Mcp-Session-Id');
    if (sessionId) this.sessionId = sessionId;
    if (notification || response.status === 202 || response.status === 204) return null;
    const text = await readTextResponse(response, '滴答清单');
    const payload = response.headers.get('content-type')?.includes('text/event-stream')
      ? mcpValueFromSse(text, id)
      : (() => { try { return JSON.parse(text); } catch { return null; } })();
    if (!payload) fail('PROVIDER_RESPONSE', '滴答清单 MCP 返回无效响应');
    if (payload.error) fail('PROVIDER_REQUEST', '滴答清单 MCP 拒绝只读查询');
    return payload.result;
  }

  async initialize() {
    const result = await this.send('initialize', {
      protocolVersion: this.protocolVersion,
      capabilities: {},
      clientInfo: {name: 'moshuiping-agenda-reader', version: '1.0.0'},
    });
    if (!result?.protocolVersion) fail('PROVIDER_PROTOCOL', '滴答清单 MCP 初始化失败');
    this.protocolVersion = result.protocolVersion;
    this.initialized = true;
    await this.send('notifications/initialized', undefined, {notification: true});
  }

  async listTools() {
    const tools = [];
    let cursor = '';
    for (let page = 0; page < MAX_PAGES; page++) {
      const result = await this.send('tools/list', cursor ? {cursor} : {});
      if (!Array.isArray(result?.tools)) fail('PROVIDER_PROTOCOL', '滴答清单未提供可读取任务的工具');
      tools.push(...result.tools);
      if (tools.length > MAX_MCP_TOOLS) fail('PROVIDER_LIMIT', '滴答清单工具目录超过 200 项上限');
      cursor = typeof result.nextCursor === 'string' ? result.nextCursor : '';
      if (!cursor) return tools;
    }
    fail('PROVIDER_LIMIT', '滴答清单工具目录分页超过上限');
  }

  async callTool(name, argumentsValue) {
    const result = await this.send('tools/call', {name, arguments: argumentsValue});
    if (result?.isError) fail('PROVIDER_REQUEST', '滴答清单任务读取失败');
    return mcpTextPayload(result);
  }
}

function words(tool) {
  return `${tool.name ?? ''} ${tool.description ?? ''}`.toLowerCase().replace(/[_-]+/g, ' ');
}

function isMutatingTool(tool) {
  return /(^|[_-])(create|add|update|edit|delete|remove|complete|finish|check|move|archive|unarchive)([_-]|$)/i
    .test(String(tool.name ?? ''));
}

function findReadTool(tools, concept) {
  const verbs = concept === 'tasks' ? /\b(list|get|search|query|fetch|read|all)\b/ : /\b(list|get|fetch|read|all)\b/;
  const nouns = concept === 'tasks' ? /\b(task|tasks|todo|todos)\b/ : /\b(project|projects|list|lists)\b/;
  const candidates = tools.filter(tool => {
    const name = String(tool.name ?? '').toLowerCase().replace(/[_-]+/g, ' ');
    const explicitOpenTasks = concept !== 'tasks' || /\b(undone|incomplete|uncompleted|open|pending)\b/.test(name);
    return !isMutatingTool(tool) && verbs.test(name) && nouns.test(name) && explicitOpenTasks &&
      listableReadTool(tool, concept);
  });
  const preferred = concept === 'tasks'
    ? ['list_undone_tasks_by_date', 'list_undone_tasks_by_time_query']
    : ['list_projects'];
  for (const preferredName of preferred) {
    const exact = candidates.find(tool => String(tool.name ?? '').toLowerCase() === preferredName);
    if (exact) return exact;
  }
  return candidates.sort((a, b) => scoreReadTool(b, concept) - scoreReadTool(a, concept))[0] ?? null;
}

function findCompletedReadTool(tools) {
  const documentedTool = tools.find(tool => String(tool.name ?? '').toLowerCase() === 'list_completed_tasks_by_date');
  if (documentedTool && !isMutatingTool(documentedTool)) return documentedTool;
  return tools.filter(tool => {
    const name = String(tool.name ?? '').toLowerCase().replace(/[_-]+/g, ' ');
    return !isMutatingTool(tool) && /\b(list|get|search|query|fetch|read)\b/.test(name) &&
      /\b(completed|completion|done)\b/.test(name) && /\b(task|tasks|todo|todos)\b/.test(name) &&
      listableReadTool(tool, 'tasks') && supportsDateScope(tool);
  })
    .sort((a, b) => scoreReadTool(b, 'tasks') - scoreReadTool(a, 'tasks'))[0] ?? null;
}

function supportsDateScope(tool) {
  const name = String(tool.name ?? '').toLowerCase().replace(/[_-]+/g, ' ');
  if (/\btoday\b/.test(name)) return true;
  return schemaHasDateScope(toolSchema(tool));
}

function scoreReadTool(tool, concept) {
  const name = String(tool.name ?? '').toLowerCase();
  let score = 0;
  if (concept === 'tasks' && /^(list|get|search)_?(all_)?tasks$/.test(name)) score += 20;
  if (concept === 'projects' && /^(list|get)_?(all_)?projects$/.test(name)) score += 20;
  if (name.includes('list')) score += 5;
  if (name.includes('task') && concept === 'tasks') score += 5;
  if (name.includes('project') && concept === 'projects') score += 5;
  return score;
}

function toolSchema(tool) {
  const schema = tool.inputSchema;
  if (!schema || typeof schema !== 'object') return {properties: {}, required: []};
  return {properties: schema.properties && typeof schema.properties === 'object' ? schema.properties : {},
    required: Array.isArray(schema.required) ? schema.required : []};
}

function isDateArgument(name) {
  const lower = String(name).toLowerCase();
  return ['date', 'since', 'from', 'start', 'startdate', 'start_date', 'until', 'to', 'end', 'enddate', 'end_date'].includes(lower) ||
    ((lower.includes('completion') || lower.includes('completed')) &&
      (lower.includes('date') || lower.includes('at') || lower.includes('time')));
}

function schemaHasDateScope(schema) {
  return Object.entries(schema?.properties ?? {}).some(([key, property]) =>
    isDateArgument(key) || (property?.properties && schemaHasDateScope(property)));
}

function isSupportedQueryArgument(name, property, concept) {
  const lower = String(name).toLowerCase();
  if (['date', 'today', 'due_date', 'duedate', 'completion_date', 'completiondate',
    'since', 'from', 'start', 'startdate', 'start_date', 'until', 'to', 'end', 'enddate', 'end_date',
    'timezone', 'tz', 'query', 'query_command', 'filter', 'time_query', 'timequery',
    'limit', 'page_size', 'pagesize'].includes(lower)) return true;
  if (concept === 'tasks' && ['projectid', 'project_id', 'listid', 'list_id',
    'projectids', 'project_ids', 'listids', 'list_ids'].includes(lower)) return true;
  if (lower === 'search' && property?.properties && typeof property.properties === 'object') {
    const nestedRequired = Array.isArray(property.required) ? property.required : [];
    return nestedRequired.every(key => isSupportedQueryArgument(key, property.properties[key], concept));
  }
  return false;
}

function listableReadTool(tool, concept) {
  const {properties, required} = toolSchema(tool);
  return required.every(key => isSupportedQueryArgument(key, properties[key], concept));
}

function toolArgs(tool, date, timezone, project = null, intent = 'active') {
  const {properties, required} = toolSchema(tool);
  const args = {};
  const activeStart = daysBefore(date, 7);
  const {since: todaySince, until: todayUntil} = agendaDayRange(date, timezone);
  const {since: activeSince} = agendaDayRange(activeStart, timezone);
  const rangeStart = intent === 'completed' ? todaySince : activeSince;
  const rangeEnd = new Date(Date.parse(todayUntil) - 1).toISOString();
  const projectIdKeys = new Set(['projectid', 'project_id', 'listid', 'list_id']);
  const projectIdsKeys = new Set(['projectids', 'project_ids', 'listids', 'list_ids']);
  const buildArgs = (fields, requiredKeys = []) => {
    if (!project && intent === 'completed' && Object.keys(fields ?? {}).some(name =>
      projectIdKeys.has(name.toLowerCase()) || projectIdsKeys.has(name.toLowerCase()))) return null;
    const output = {};
    for (const [key, property] of Object.entries(fields ?? {})) {
      const lower = key.toLowerCase();
      if (projectIdKeys.has(lower)) {
        if (project) output[key] = project;
      } else if (projectIdsKeys.has(lower)) {
        if (project) output[key] = [project];
      } else if (['startdate', 'start_date', 'since', 'from', 'start'].includes(lower)) output[key] = rangeStart;
      else if (['enddate', 'end_date', 'until', 'to', 'end'].includes(lower)) output[key] = rangeEnd;
      else if (['time_query', 'timequery', 'query_command'].includes(lower)) output[key] = intent === 'completed' ? 'today' : 'last7day';
      else if (lower === 'search' && property?.properties && typeof property.properties === 'object') {
        const nestedProperties = property.properties;
        const nestedRequired = Array.isArray(property.required) ? property.required : [];
        const search = buildArgs(nestedProperties, nestedRequired);
        if (!search) return null;
        output[key] = search;
      } else if (lower === 'date' || lower === 'today' || lower.includes('completion_date') || lower.includes('completed_date'))
        output[key] = date;
      else if (lower.includes('timezone') || lower === 'tz') output[key] = timezone;
      else if (lower === 'limit' || lower === 'page_size' || lower === 'pagesize') output[key] = 100;
      else if (lower === 'query' || lower === 'filter') output[key] = intent === 'completed' ? 'completed' : 'today | overdue';
    }
    if (requiredKeys.some(key => !(key in output))) return null;
    return output;
  };
  const result = buildArgs(properties, required);
  if (!result) return null;
  return result;
}

function dateScopedDidaToolArgs(tool, date, timezone, project, intent) {
  const discoveredArgs = toolArgs(tool, date, timezone, project, intent);
  const name = String(tool.name ?? '').toLowerCase();
  const isDateRangeTool = ['list_undone_tasks_by_date', 'list_completed_tasks_by_date'].includes(name);
  if (discoveredArgs && (!isDateRangeTool || schemaHasDateScope(toolSchema(tool)))) return discoveredArgs;
  if (!isDateRangeTool) return null;
  const activeStart = daysBefore(date, 7);
  const {since: todaySince, until: todayUntil} = agendaDayRange(date, timezone);
  const {since: activeSince} = agendaDayRange(activeStart, timezone);
  const endDate = new Date(Date.parse(todayUntil) - 1).toISOString();
  return {search: {
    startDate: intent === 'completed' ? todaySince : activeSince,
    endDate,
    ...(project ? {projectIds: Array.isArray(project) ? project : [project]} : {}),
  }};
}

function collectRecords(value, preferredKeys, depth = 0) {
  if (depth > 5 || value === null || value === undefined) return null;
  if (Array.isArray(value)) return value;
  if (typeof value !== 'object') {
    if (typeof value === 'string') {
      try { return collectRecords(JSON.parse(value), preferredKeys, depth + 1); } catch { return null; }
    }
    return null;
  }
  for (const key of preferredKeys) {
    if (Array.isArray(value[key])) return value[key];
  }
  for (const nested of Object.values(value)) {
    const result = collectRecords(nested, preferredKeys, depth + 1);
    if (result) return result;
  }
  return null;
}

function idOf(value) {
  return firstIdentifier(value?.id, value?.projectId, value?.project_id, value?.listId, value?.list_id);
}

async function readDidaTaskTool(client, tool, date, timezone, intent = 'active') {
  const isCompletedDateTool = intent === 'completed' &&
    String(tool.name ?? '').toLowerCase() === 'list_completed_tasks_by_date';
  const directArgs = isCompletedDateTool ? null : dateScopedDidaToolArgs(tool, date, timezone, null, intent);
  if (directArgs) {
    const result = await client.callTool(tool.name, directArgs);
    const list = collectRecords(result, ['tasks', 'todos', 'items', 'results', 'data', 'result']);
    if (!list) fail('PROVIDER_SCHEMA', '滴答清单任务工具未返回结构化列表');
    return list;
  }

  const projectTool = findReadTool(client.tools, 'projects');
  const projectArgs = projectTool && toolArgs(projectTool, date, timezone, null, intent);
  if (!projectTool || !projectArgs) return null;
  const projectsResult = await client.callTool(projectTool.name, projectArgs);
  const projects = collectRecords(projectsResult, ['projects', 'lists', 'items', 'results', 'data', 'result']);
  if (!projects) fail('PROVIDER_SCHEMA', '滴答清单项目工具未返回结构化列表');
  if (projects.length > MAX_MCP_PROJECTS) fail('PROVIDER_LIMIT', `滴答清单项目数量超过 ${MAX_MCP_PROJECTS} 个上限`);
  const isBatchableDateTool = String(tool.name ?? '').toLowerCase() === 'list_completed_tasks_by_date';
  if (isBatchableDateTool) {
    const projectIds = projects.map(idOf);
    if (projectIds.some(projectId => !projectId)) return null;
    const tasks = [];
    for (let offset = 0; offset < projectIds.length; offset += 8) {
      const args = dateScopedDidaToolArgs(tool, date, timezone,
        projectIds.slice(offset, offset + 8), intent);
      if (!args) return null;
      const result = await client.callTool(tool.name, args);
      const list = collectRecords(result, ['tasks', 'todos', 'items', 'results', 'data', 'result']);
      if (!list) fail('PROVIDER_SCHEMA', '滴答清单项目任务工具未返回结构化列表');
      tasks.push(...list);
      if (tasks.length > MAX_PROVIDER_RECORDS)
        fail('PROVIDER_LIMIT', '滴答清单返回任务超过 2000 条上限');
    }
    return tasks;
  }
  const batches = [];
  for (let offset = 0; offset < projects.length; offset += 4) {
    const group = projects.slice(offset, offset + 4);
    batches.push(...await Promise.all(group.map(async project => {
      const projectId = idOf(project);
      const args = projectId ? dateScopedDidaToolArgs(tool, date, timezone, projectId, intent) : null;
      if (!args) return null;
      const result = await client.callTool(tool.name, args);
      const list = collectRecords(result, ['tasks', 'todos', 'items', 'results', 'data', 'result']);
      if (!list) fail('PROVIDER_SCHEMA', '滴答清单项目任务工具未返回结构化列表');
      return list;
    })));
    if (batches.some(batch => batch === null)) return null;
    if (batches.reduce((count, batch) => count + batch.length, 0) > MAX_PROVIDER_RECORDS)
      fail('PROVIDER_LIMIT', '滴答清单返回任务超过 2000 条上限');
  }
  return batches.flat();
}

async function fetchDidaTasks(token, date, timezone, options) {
  const client = new DidaMcpClient(token, options);
  await client.initialize();
  const tools = await client.listTools();
  client.tools = tools;
  const taskTool = findReadTool(tools, 'tasks');
  if (!taskTool) fail('PROVIDER_CAPABILITY', '滴答清单 MCP 未提供可安全调用的只读任务列表工具');
  const records = await readDidaTaskTool(client, taskTool, date, timezone);
  if (!records) fail('PROVIDER_CAPABILITY', '滴答清单任务列表需要项目读取能力，但未发现安全的只读项目工具');
  const completedTool = findCompletedReadTool(tools);
  if (!completedTool) fail('PROVIDER_CAPABILITY', '滴答清单 MCP 未提供按日期查询已完成任务的只读工具');
  const completedRecords = await readDidaTaskTool(client, completedTool, date, timezone, 'completed');
  if (records.length > MAX_PROVIDER_RECORDS) fail('PROVIDER_LIMIT', '滴答清单返回任务超过 2000 条上限');
  if (completedRecords && completedRecords.length > MAX_PROVIDER_RECORDS)
    fail('PROVIDER_LIMIT', '滴答清单完成任务超过 2000 条上限');
  if (!completedRecords) fail('PROVIDER_CAPABILITY', '滴答清单已完成任务列表需要项目读取能力，但未发现安全的只读项目工具');
  return {tasks: records, completedTasks: completedRecords, countsComplete: true};
}

/**
 * Read a provider's current-day view and normalize it to the agenda snapshot.
 * `accessToken` is passed by the service-side credential owner; this module
 * never persists or logs it. Todoist accepts an OAuth access token or a
 * personal API token. Dida365 accepts an OAuth access token or API Bearer token.
 */
export async function fetchAgendaToday({provider, accessToken, date, timezone = 'Asia/Shanghai',
                                        fetchImpl = fetch, timeoutMs = 15000} = {}) {
  if (!['todoist', 'dida365'].includes(provider)) fail('INVALID_PROVIDER', 'Unsupported agenda provider');
  if (!validToken(accessToken)) fail('INVALID_CREDENTIAL', 'A provider access token is required');
  if (!validDate(date)) fail('INVALID_DATE', 'Agenda date must use YYYY-MM-DD');
  if (typeof fetchImpl !== 'function') fail('INVALID_FETCH', 'A Fetch-compatible transport is required');
  if (!Number.isInteger(timeoutMs) || timeoutMs < 100 || timeoutMs > 60000)
    fail('INVALID_TIMEOUT', 'Provider timeout must be between 100 and 60000 milliseconds');
  timeZonePartsFormatter(timezone);
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), timeoutMs);
  try {
    const options = {fetchImpl, signal: controller.signal};
    if (provider === 'todoist') return await fetchTodoistToday(accessToken, date, timezone, options);
    const result = await fetchDidaTasks(accessToken, date, timezone, options);
    const snapshot = makeSnapshot('dida365', date, timezone, result.tasks, result.completedTasks);
    snapshot.countsComplete = result.countsComplete;
    return snapshot;
  } catch (error) {
    const timedOut = controller.signal.aborted;
    if (!timedOut) controller.abort();
    if (timedOut && error?.code !== 'TIMEOUT')
      fail('TIMEOUT', '事项数据源请求超时', {retryable: true});
    throw error;
  } finally {
    clearTimeout(timeout);
  }
}

export const agendaProviderLimits = Object.freeze({
  maxPages: MAX_PAGES,
  maxProviderRecords: MAX_PROVIDER_RECORDS,
  maxMcpProjects: MAX_MCP_PROJECTS,
  maxMcpTools: MAX_MCP_TOOLS,
  maxSnapshotItems: 20,
  maxResponseBytes: MAX_RESPONSE_BYTES,
});
