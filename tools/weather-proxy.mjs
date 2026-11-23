import {request as httpRequest} from 'node:http';

const MAX_REQUEST_BYTES = 512;
const MAX_RESPONSE_BYTES = 4096;
// Covers 18 weather, 18 clock, 18 countdown and 9 printer records at the
// firmware's 8 KiB per-record ceiling, while keeping the proxy stream bounded.
const MAX_SNAPSHOT_RESPONSE_BYTES = 512 * 1024;
const WEATHER_SNAPSHOT_TIMEOUT_MS = 12000;
const COMPONENT_SNAPSHOT_TIMEOUT_MS = 30000;
let nextRequestId = 0;

function validPrivateIp(value) {
  if (typeof value !== 'string' || !/^(?:\d{1,3}\.){3}\d{1,3}$/.test(value)) return false;
  const parts = value.split('.'), octets = parts.map(Number);
  return !octets.some((part, index) => part > 255 || String(part) !== parts[index]) &&
    (octets[0] === 10 || octets[0] === 192 && octets[1] === 168 ||
      octets[0] === 172 && octets[1] >= 16 && octets[1] <= 31);
}

function sameOrigin(request) {
  const origin = request.headers.origin;
  try {
    const expectedOrigin = process.env.MSP_PUBLIC_ORIGIN ?? `http://${request.headers.host}`;
    return !!origin && new URL(origin).origin === new URL(expectedOrigin).origin;
  }
  catch { return false; }
}

function validOperation(value) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) return false;
  if (value.op === 'lookup') return typeof value.query === 'string' &&
    new TextEncoder().encode(value.query).byteLength >= 2 && new TextEncoder().encode(value.query).byteLength <= 240;
  if (value.op === 'status') return Number.isInteger(value.job) && value.job > 0 && value.job <= 0xffffffff;
  return value.op === 'result' && Number.isInteger(value.job) && value.job > 0 &&
    value.job <= 0xffffffff && Number.isInteger(value.index) && value.index >= 0 && value.index < 5;
}

export async function proxyWeather(request, response, {logger = console} = {}) {
  const id = ++nextRequestId;
  const reject = (status, reason, message) => {
    logger?.info?.(`[device-weather #${id}] rejected status=${status} reason=${reason}`);
    if (!response.destroyed) response.writeHead(status, {'Content-Type':'text/plain; charset=utf-8','Cache-Control':'no-store'}).end(message);
  };
  if (request.method !== 'POST') return reject(405, 'method', 'POST required');
  if (request.headers['x-msp-weather'] !== '1' || request.headers['sec-fetch-site'] === 'cross-site')
    return reject(403, 'request-metadata', 'Invalid weather request');
  if (!sameOrigin(request)) return reject(403, 'origin-check', 'Same-origin weather request required');
  if (request.headers['content-type'] !== 'application/json') return reject(400, 'content-type', 'JSON request required');
  const ip = request.headers['x-msp-device-ip'];
  const token = request.headers['x-msp-weather-token'];
  if (!validPrivateIp(ip)) return reject(400, 'device-address', 'Invalid device address');
  if (typeof token !== 'string' || !/^[a-f0-9]{32}$/.test(token)) return reject(400, 'ticket-format', 'Invalid weather ticket');

  try {
    const chunks = [];
    let length = 0;
    for await (const chunk of request) {
      length += chunk.length;
      if (length > MAX_REQUEST_BYTES) return reject(413, 'request-size', 'Weather request too large');
      chunks.push(chunk);
    }
    const body = Buffer.concat(chunks, length);
    let operation;
    try { operation = JSON.parse(body.toString('utf8')); } catch { return reject(400, 'json', 'Invalid weather request'); }
    if (!validOperation(operation)) return reject(400, 'operation', 'Invalid weather request');

    const upstream = httpRequest({host:ip, port:80, path:'/weather-geo', method:'POST', headers:{
      'Content-Type':'application/json', 'Content-Length':String(body.length), 'X-MSP-Weather-Token':token,
    }}, result => {
      const output = [];
      let outputLength = 0;
      result.on('data', chunk => {
        outputLength += chunk.length;
        if (outputLength > MAX_RESPONSE_BYTES) {
          const error = new Error('Oversized weather response');
          error.code = 'RESPONSE_TOO_LARGE';
          upstream.destroy(error);
          return;
        }
        output.push(chunk);
      });
      result.on('end', () => {
        if (response.destroyed) return;
        response.writeHead(result.statusCode ?? 502, {
          'Content-Type':result.headers['content-type'] ?? 'application/json; charset=utf-8',
          'Cache-Control':'no-store',
        });
        response.end(Buffer.concat(output, outputLength));
        logger?.info?.(`[device-weather #${id}] device=${ip} status=${result.statusCode ?? 502} bytes=${body.length}`);
      });
    });
    upstream.setTimeout(12000, () => { const error = new Error('Weather request timeout'); error.code = 'ETIMEDOUT'; upstream.destroy(error); });
    upstream.on('error', error => {
      logger?.info?.(`[device-weather #${id}] device_error code=${error.code ?? 'UNKNOWN'}`);
      if (!response.headersSent && !response.destroyed) response.writeHead(502, {'Content-Type':'text/plain; charset=utf-8','Cache-Control':'no-store'}).end('Device weather endpoint unavailable');
    });
    request.on('aborted', () => upstream.destroy(new Error('Browser request aborted')));
    upstream.end(body);
  } catch (error) {
    logger?.info?.(`[device-weather #${id}] request_error code=${error?.code ?? 'UNKNOWN'}`);
    if (!response.headersSent && !response.destroyed) response.writeHead(400).end('Invalid weather request');
  }
}

export async function proxyWeatherSnapshot(request, response,
                                           {logger = console, component = false, httpRequestFn = httpRequest} = {}) {
  const id = ++nextRequestId;
  const label = component ? 'device-component-snapshot' : 'device-weather-snapshot';
  const timeoutMs = component ? COMPONENT_SNAPSHOT_TIMEOUT_MS : WEATHER_SNAPSHOT_TIMEOUT_MS;
  const startedAt = Date.now();
  const requestHeader = component ? 'x-msp-component' : 'x-msp-weather';
  const devicePath = component ? '/component-data' : '/weather-data';
  let upstreamStatus = null;
  let upstreamBytes = 0;
  let downstreamFinished = false;
  const reject = (status, reason, message) => {
    logger?.info?.(`[${label} #${id}] rejected status=${status} reason=${reason}`);
    if (!response.destroyed) response.writeHead(status, {'Content-Type':'text/plain; charset=utf-8','Cache-Control':'no-store'}).end(message);
  };
  // The browser sends POST only to this same-origin proxy so Origin is present;
  // the proxy translates it to the ESP's read-only GET endpoint.
  if (request.method !== 'POST') return reject(405, 'method', 'POST required');
  if (request.headers[requestHeader] !== '1' || request.headers['sec-fetch-site'] === 'cross-site')
    return reject(403, 'request-metadata', 'Invalid weather request');
  if (!sameOrigin(request)) return reject(403, 'origin-check', 'Same-origin weather request required');
  if (request.headers['content-type'] !== 'application/json') return reject(400, 'content-type', 'JSON request required');
  const ip = request.headers['x-msp-device-ip'];
  const token = request.headers['x-msp-weather-token'];
  if (!validPrivateIp(ip)) return reject(400, 'device-address', 'Invalid device address');
  if (typeof token !== 'string' || !/^[a-f0-9]{32}$/.test(token)) return reject(400, 'ticket-format', 'Invalid weather ticket');

  try {
    const chunks = [];
    let length = 0;
    for await (const chunk of request) {
      length += chunk.length;
      if (length > 16) return reject(413, 'request-size', 'Weather snapshot request too large');
      chunks.push(chunk);
    }
    const body = Buffer.concat(chunks, length);
    if (body.toString('utf8') !== '{}') return reject(400, 'request-body', 'Invalid weather snapshot request');

    logger?.info?.(`[${label} #${id}] started device=${ip} path=${devicePath}`);
    const upstream = httpRequestFn({host:ip, port:80, path:devicePath, method:'GET', headers:{
      'X-MSP-Weather-Token':token,
    }}, result => {
      if (response.destroyed) {
        result.destroy();
        return;
      }
      upstreamStatus = result.statusCode ?? 502;
      response.writeHead(result.statusCode ?? 502, {
        'Content-Type':result.headers['content-type'] ?? 'application/json; charset=utf-8',
        'Cache-Control':'no-store',
      });
      result.on('data', chunk => {
        upstreamBytes += chunk.length;
        if (upstreamBytes > MAX_SNAPSHOT_RESPONSE_BYTES) {
          const error = new Error('Oversized weather snapshot response');
          error.code = 'RESPONSE_TOO_LARGE';
          upstream.destroy(error);
          if (!response.destroyed) response.destroy();
          return;
        }
      });
      result.on('end', () => {
        logger?.info?.(`[${label} #${id}] device_end=${ip} status=${upstreamStatus} bytes=${upstreamBytes} elapsed_ms=${Date.now() - startedAt}`);
      });
      result.on('aborted', () => {
        logger?.info?.(`[${label} #${id}] device_error code=UPSTREAM_ABORTED elapsed_ms=${Date.now() - startedAt}`);
        if (!response.destroyed) response.destroy();
      });
      result.on('error', error => {
        logger?.info?.(`[${label} #${id}] device_error code=${error.code ?? 'UPSTREAM_READ_ERROR'} elapsed_ms=${Date.now() - startedAt}`);
        if (!response.destroyed) response.destroy();
      });
      result.pipe(response);
    });
    response.once('finish', () => {
      downstreamFinished = true;
      logger?.info?.(`[${label} #${id}] browser_finish status=${upstreamStatus ?? 'none'} bytes=${upstreamBytes} elapsed_ms=${Date.now() - startedAt}`);
    });
    upstream.setTimeout(timeoutMs, () => { const error = new Error('Weather snapshot timeout'); error.code = 'ETIMEDOUT'; upstream.destroy(error); });
    upstream.on('error', error => {
      logger?.info?.(`[${label} #${id}] device_error code=${error.code ?? 'UNKNOWN'} elapsed_ms=${Date.now() - startedAt}`);
      if (!response.headersSent && !response.destroyed) response.writeHead(502, {'Content-Type':'text/plain; charset=utf-8','Cache-Control':'no-store'}).end('Device weather endpoint unavailable');
    });
    response.once('close', () => {
      if (!response.writableFinished) {
        logger?.info?.(`[${label} #${id}] browser_close premature=true finished_event=${downstreamFinished} status=${upstreamStatus ?? 'none'} upstream_bytes=${upstreamBytes} elapsed_ms=${Date.now() - startedAt}`);
      }
      if (!response.writableFinished && !upstream.destroyed) {
        logger?.info?.(`[${label} #${id}] abort_device reason=browser-response-closed`);
        upstream.destroy(new Error('Weather snapshot client disconnected'));
      }
    });
    request.on('aborted', () => {
      logger?.info?.(`[${label} #${id}] browser_request_aborted elapsed_ms=${Date.now() - startedAt}`);
      upstream.destroy(new Error('Browser request aborted'));
    });
    upstream.end();
  } catch (error) {
    logger?.info?.(`[${label} #${id}] request_error code=${error?.code ?? 'UNKNOWN'}`);
    if (!response.headersSent && !response.destroyed) response.writeHead(400).end('Invalid weather snapshot request');
  }
}

export function proxyComponentSnapshot(request, response, options = {}) {
  return proxyWeatherSnapshot(request, response, {...options, component:true});
}
