import {request as httpRequest} from 'node:http';

// Temporary transport envelope caps only; align them with the approved resource card.
const MAX_REQUEST_BYTES = 24 * 1024;
const MAX_RESPONSE_BYTES = 32 * 1024;
const OPERATIONS = new Set(['read', 'submit', 'status', 'cancel']);
let nextRequestId = 0;

function validPrivateIp(ip) {
  if (typeof ip !== 'string') return false;
  const parts = ip.split('.'), bytes = parts.map(Number);
  return parts.length === 4 && parts.every((part, index) => /^\d{1,3}$/.test(part) &&
    String(bytes[index]) === part && bytes[index] <= 255) &&
    (bytes[0] === 10 || bytes[0] === 192 && bytes[1] === 168 ||
      bytes[0] === 172 && bytes[1] >= 16 && bytes[1] <= 31);
}

function sameOrigin(request) {
  try {
    const expectedOrigin = process.env.MSP_PUBLIC_ORIGIN ?? `http://${request.headers.host}`;
    return !!request.headers.origin &&
      new URL(request.headers.origin).origin === new URL(expectedOrigin).origin;
  } catch { return false; }
}

export async function proxyComponentConfig(request, response, {logger = console, httpRequestFn = httpRequest} = {}) {
  const id = ++nextRequestId;
  const started = Date.now();
  let body;
  let upstream;
  const log = message => logger?.info?.(`[device-component-config #${id}] ${message}`);
  const reject = (status, reason, message) => {
    log(`rejected status=${status} reason=${reason}`);
    if (!response.destroyed && !response.writableEnded)
      response.writeHead(status, {'Content-Type':'text/plain; charset=utf-8','Cache-Control':'no-store'}).end(message);
  };
  const clearBody = () => { body?.fill(0); body = undefined; };

  if (request.method !== 'POST') return reject(405, 'method', 'POST required');
  if (request.headers['x-msp-component-config'] !== '1' ||
      !OPERATIONS.has(request.headers['x-msp-config-operation']) ||
      request.headers['sec-fetch-site'] === 'cross-site')
    return reject(403, 'request-metadata', 'Invalid component config request');
  if (!sameOrigin(request)) return reject(403, 'origin-check', 'Same-origin request required');
  if (request.headers['content-type'] !== 'application/json')
    return reject(400, 'content-type', 'JSON request required');

  const ip = request.headers['x-msp-device-ip'];
  const deviceId = request.headers['x-msp-device-id'];
  const ticket = request.headers['x-msp-weather-token'];
  const operation = request.headers['x-msp-config-operation'];
  if (!validPrivateIp(ip)) return reject(400, 'device-address', 'Invalid device address');
  if (typeof deviceId !== 'string' || !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(deviceId))
    return reject(400, 'device-id', 'Invalid device ID');
  if (typeof ticket !== 'string' || !/^[a-f0-9]{32}$/i.test(ticket))
    return reject(400, 'ticket-format', 'Invalid device ticket');
  const contentLength = request.headers['content-length'];
  if (contentLength !== undefined && (!/^\d{1,7}$/.test(contentLength) || Number(contentLength) > MAX_REQUEST_BYTES))
    return reject(413, 'content-length', 'Component config request too large');

  const chunks = [];
  let bytes = 0;
  try {
    for await (const chunk of request) {
      bytes += chunk.length;
      if (bytes > MAX_REQUEST_BYTES) {
        chunk.fill(0);
        chunks.forEach(value => value.fill(0));
        return reject(413, 'request-size', 'Component config request too large');
      }
      chunks.push(chunk);
    }
    if (contentLength !== undefined && Number(contentLength) !== bytes) {
      chunks.forEach(value => value.fill(0));
      return reject(400, 'content-length-mismatch', 'Invalid component config request');
    }
    body = Buffer.concat(chunks, bytes);
    chunks.forEach(value => value.fill(0));
    if (!bytes) return reject(400, 'empty-body', 'JSON request required');

    let envelope;
    try { envelope = JSON.parse(body.toString('utf8')); }
    catch {
      clearBody();
      return reject(400, 'json', 'Invalid component config request');
    }
    const matches = envelope && typeof envelope === 'object' && !Array.isArray(envelope) &&
      envelope.op === operation && envelope.deviceId === deviceId;
    envelope = undefined;
    if (!matches) {
      clearBody();
      return reject(400, 'request-target-mismatch', 'Invalid component config request');
    }

    log(`started operation=${operation} device=${ip} bytes=${bytes}`);
    upstream = httpRequestFn({host:ip, port:80, path:'/component-config', method:'POST', headers:{
      'Content-Type':'application/json',
      'Content-Length':String(bytes),
      'X-MSP-Weather-Token':ticket,
      'X-MSP-Device-ID':deviceId,
    }}, result => {
      const output = [];
      let outputBytes = 0;
      result.on('data', chunk => {
        outputBytes += chunk.length;
        if (outputBytes > MAX_RESPONSE_BYTES) {
          chunk.fill(0);
          output.forEach(value => value.fill(0));
          output.length = 0;
          result.destroy();
          if (!response.destroyed && !response.headersSent)
            response.writeHead(502, {'Cache-Control':'no-store'}).end('Device response too large');
          else if (!response.destroyed) response.destroy();
          return;
        }
        output.push(chunk);
      });
      result.on('end', () => {
        if (response.destroyed || response.writableEnded) {
          output.forEach(value => value.fill(0));
          output.length = 0;
          return;
        }
        log(`device_end status=${result.statusCode ?? 502} bytes=${outputBytes} elapsed_ms=${Date.now() - started}`);
        const responseBody = Buffer.concat(output, outputBytes);
        output.forEach(value => value.fill(0));
        output.length = 0;
        const clearResponseBody = () => responseBody.fill(0);
        response.once('close', clearResponseBody);
        response.writeHead(result.statusCode ?? 502, {
          'Content-Type':result.headers['content-type'] ?? 'application/json; charset=utf-8',
          'Cache-Control':'no-store',
        }).end(responseBody, clearResponseBody);
      });
      result.on('aborted', () => {
        output.forEach(value => value.fill(0));
        output.length = 0;
        log(`device_aborted elapsed_ms=${Date.now() - started}`);
        if (!response.destroyed) response.destroy();
      });
      result.on('error', error => {
        output.forEach(value => value.fill(0));
        output.length = 0;
        log(`device_error code=${error.code ?? 'UPSTREAM_READ_ERROR'} elapsed_ms=${Date.now() - started}`);
        if (!response.headersSent && !response.destroyed)
          response.writeHead(502, {'Cache-Control':'no-store'}).end('Device component config unavailable');
      });
    });
    upstream.setTimeout(30000, () => {
      const error = new Error('Component config timeout');
      error.code = 'ETIMEDOUT';
      upstream.destroy(error);
    });
    upstream.on('error', error => {
      clearBody();
      log(`device_error code=${error.code ?? 'UNKNOWN'} elapsed_ms=${Date.now() - started}`);
      if (!response.headersSent && !response.destroyed)
        response.writeHead(502, {'Cache-Control':'no-store'}).end('Device component config unavailable');
    });
    request.on('aborted', () => {
      clearBody();
      upstream.destroy(new Error('Browser request aborted'));
    });
    response.on('close', () => {
      if (!response.writableFinished && !upstream.destroyed) upstream.destroy(new Error('Browser response closed'));
    });
    upstream.end(body, clearBody);
  } catch (error) {
    clearBody();
    chunks.forEach(value => value.fill(0));
    log(`request_error code=${error?.code ?? 'INVALID_REQUEST'} elapsed_ms=${Date.now() - started}`);
    if (!response.headersSent && !response.destroyed)
      response.writeHead(400, {'Cache-Control':'no-store'}).end('Invalid component config request');
  }
}
