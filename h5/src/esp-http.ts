export type EspHttpEnvironment = 'wechat-miniprogram' | 'browser';

type WxResult = {statusCode: number; data: unknown; header?: Record<string, string>};
type WxTask = {abort?: () => void};
type WxRuntime = {
  request(options: {
    url: string; method: string; data?: string | object | ArrayBuffer; header?: Record<string, string>;
    timeout?: number; dataType?: 'json' | '其他'; responseType?: 'text' | 'arraybuffer';
    success(result: WxResult): void; fail(error: {errMsg?: string}): void;
  }): WxTask;
  getSystemInfoSync?: () => unknown;
};

export type BrowserProxy = {
  path: string;
  method?: 'GET' | 'POST';
  headers?: Record<string, string>;
  body?: string | ArrayBuffer | Uint8Array;
};

export type EspHttpOptions = {
  ip: string;
  path: string;
  method?: 'GET' | 'POST';
  headers?: Record<string, string>;
  body?: string | ArrayBuffer | Uint8Array;
  browserProxy?: BrowserProxy;
  signal?: AbortSignal;
  timeoutMs?: number;
  responseType?: 'json' | 'arraybuffer';
  directBrowser?: boolean;
  requestLocalNetworkPermission?: boolean;
};

export type EspHttpResult<T = unknown> = {status: number; data: T};
const BROWSER_PROXY_PATHS = new Set(['/device-weather', '/device-weather-data', '/device-ai-usage', '/device-component-data', '/device-component-config', '/device-upload', '/device-preview']);
type LocalNetworkPermission = 'granted' | 'prompt' | 'denied' | 'unsupported';
type LocalAddressFetchInit = RequestInit & {targetAddressSpace?: 'local'};
let localNetworkPermissionGranted = false;

function loopbackOrigin(): boolean {
  const hostname = location.hostname.toLowerCase();
  return hostname === 'localhost' || hostname === '127.0.0.1' || hostname === '[::1]';
}

async function localNetworkPermission(): Promise<LocalNetworkPermission> {
  if (loopbackOrigin()) return 'granted';
  if (!navigator.permissions?.query) return 'unsupported';
  try {
    const status = await navigator.permissions.query({name: 'local-network'} as unknown as PermissionDescriptor);
    return status.state;
  } catch { return 'unsupported'; }
}

export async function requestWifiSetupLocalNetworkAccess(ip: string): Promise<void> {
  if (loopbackOrigin()) return;
  if (!window.isSecureContext) throw new Error('LOCAL_NETWORK_ACCESS_INSECURE_CONTEXT');
  const permission = await navigator.permissions?.query({
    name: 'local-network',
  } as unknown as PermissionDescriptor).catch(() => null);
  if (!permission) throw new Error('LOCAL_NETWORK_ACCESS_UNAVAILABLE');
  if (permission.state === 'denied') throw new Error('LOCAL_NETWORK_ACCESS_DENIED');
  if (permission.state !== 'granted') {
    if (ip) validateTarget(ip, '/component-config');
    // RFC 3927 reserves the first link-local /24 from automatic assignment.
    // Before the dock joins Wi-Fi, this request only triggers site permission.
    const target = ip ? `http://${ip}/component-config` : 'http://169.254.0.1/';
    const controller = new AbortController();
    const options: LocalAddressFetchInit = {
      method: 'HEAD', mode: 'cors', credentials: 'omit', redirect: 'error',
      cache: 'no-store', targetAddressSpace: 'local', signal: controller.signal,
    };
    const onDecision = () => {
      if (permission.state !== 'prompt') controller.abort();
    };
    permission.addEventListener('change', onDecision);
    const timer = window.setTimeout(() => controller.abort(), 60000);
    try {
      onDecision();
      await fetch(target, options).catch(() => {});
    } finally {
      window.clearTimeout(timer);
      permission.removeEventListener('change', onDecision);
    }
  }
  const confirmed = await localNetworkPermission();
  if (confirmed !== 'granted')
    throw new Error(confirmed === 'denied' ? 'LOCAL_NETWORK_ACCESS_DENIED' : 'LOCAL_NETWORK_ACCESS_UNAVAILABLE');
  localNetworkPermissionGranted = true;
}

function publishLocalNetworkPermission(ip: string, state: LocalNetworkPermission) {
  if (typeof document !== 'undefined') document.dispatchEvent(new CustomEvent('msp:local-network-access-required', {detail: {ip,state}}));
}

function wxRuntime(): WxRuntime | null {
  const candidate = (globalThis as unknown as {wx?: WxRuntime}).wx;
  // The public WeChat JS SDK also exposes `wx`, but not the mini-program
  // system API. Require both APIs before selecting the native transport.
  return candidate && typeof candidate.request === 'function' &&
    typeof candidate.getSystemInfoSync === 'function' ? candidate : null;
}

export function detectEspHttpEnvironment(): EspHttpEnvironment {
  return wxRuntime() ? 'wechat-miniprogram' : 'browser';
}

function validateTarget(ip: string, path: string) {
  const parts = ip.split('.');
  const octets = parts.map(Number);
  if (parts.length !== 4 || parts.some((part, index) => !/^\d{1,3}$/.test(part) || String(octets[index]) !== part || octets[index] > 255) ||
      !(octets[0] === 10 || octets[0] === 192 && octets[1] === 168 || octets[0] === 172 && octets[1] >= 16 && octets[1] <= 31)) {
    throw new Error('ESP_IP_INVALID');
  }
  if (!/^\/[A-Za-z0-9/_-]{1,100}$/.test(path)) throw new Error('ESP_HTTP_PATH_INVALID');
}

function toArrayBuffer(value: ArrayBuffer | Uint8Array): ArrayBuffer {
  const source = value instanceof ArrayBuffer ? new Uint8Array(value) : value;
  const copy = new Uint8Array(source.byteLength);
  copy.set(source);
  return copy.buffer;
}

function wxRequest<T>(options: EspHttpOptions): Promise<EspHttpResult<T>> {
  const wx = wxRuntime();
  if (!wx) return Promise.reject(new Error('WECHAT_REQUEST_UNAVAILABLE'));
  validateTarget(options.ip, options.path);
  if (options.signal?.aborted) return Promise.reject(new DOMException('ESP 请求已取消', 'AbortError'));
  return new Promise((resolve, reject) => {
    let settled = false;
    let task: WxTask | undefined;
    let transferBuffer: ArrayBuffer | undefined;
    const finish = (error?: Error, result?: EspHttpResult<T>) => {
      if (settled) return;
      settled = true;
      if (transferBuffer) new Uint8Array(transferBuffer).fill(0);
      options.signal?.removeEventListener('abort', cancel);
      error ? reject(error) : resolve(result!);
    };
    const cancel = () => { task?.abort?.(); finish(new DOMException('ESP 请求已取消', 'AbortError')); };
    options.signal?.addEventListener('abort', cancel, {once: true});
    const data = options.body instanceof Uint8Array || options.body instanceof ArrayBuffer
      ? (transferBuffer = toArrayBuffer(options.body)) : options.body;
    try {
      task = wx.request({
        url: `http://${options.ip}${options.path}`,
        method: options.method ?? 'POST',
        data,
        header: options.headers,
        timeout: options.timeoutMs ?? 15000,
        // Keep error bodies as text too; HTTP 403/4xx responses from ESP may
        // be plain text and must still preserve their status for retry logic.
        dataType: '其他',
        responseType: options.responseType === 'arraybuffer' ? 'arraybuffer' : 'text',
        success: result => {
          let data = result.data;
          if (options.responseType !== 'arraybuffer' && typeof data === 'string') {
            try { data = JSON.parse(data); } catch { /* Keep plain-text HTTP errors. */ }
          }
          finish(undefined, {status: result.statusCode, data: data as T});
        },
        fail: error => finish(new Error(error.errMsg || 'ESP 局域网请求失败')),
      });
    } catch (error) {
      finish(error instanceof Error ? error : new Error('ESP 局域网请求失败'));
    }
  });
}

async function browserRequest<T>(options: EspHttpOptions): Promise<EspHttpResult<T>> {
  validateTarget(options.ip, options.path);
  if (options.signal?.aborted) throw new DOMException('ESP 请求已取消', 'AbortError');
  if (options.directBrowser) {
    if (typeof window !== 'undefined' && !window.isSecureContext && !loopbackOrigin()) {
      publishLocalNetworkPermission(options.ip, 'unsupported');
      throw new Error('LOCAL_NETWORK_ACCESS_INSECURE_CONTEXT');
    }
    const permission = options.requestLocalNetworkPermission ? 'prompt' : await localNetworkPermission();
    if (permission === 'denied') {
      publishLocalNetworkPermission(options.ip, permission);
      throw new Error('LOCAL_NETWORK_ACCESS_DENIED');
    }
    if (permission === 'granted') localNetworkPermissionGranted = true;
    if (permission !== 'granted' && !localNetworkPermissionGranted) {
      publishLocalNetworkPermission(options.ip, permission);
      throw new Error('LOCAL_NETWORK_ACCESS_REQUIRED');
    }
  } else if (!options.browserProxy || !BROWSER_PROXY_PATHS.has(options.browserProxy.path)) throw new Error('ESP_BROWSER_PROXY_REQUIRED');
  const target = options.directBrowser ? `http://${options.ip}${options.path}` : options.browserProxy!.path;
  const headers = options.directBrowser ? options.headers : {...options.headers, ...options.browserProxy?.headers};
  const controller = new AbortController();
  let timedOut = false;
  const abortFromCaller = () => controller.abort();
  options.signal?.addEventListener('abort', abortFromCaller, {once:true});
  if (options.signal?.aborted) abortFromCaller();
  const timer = globalThis.setTimeout(() => { timedOut = true; controller.abort(); }, options.timeoutMs ?? 15000);
  let ownedBody: ArrayBuffer | undefined;
  try {
    const sourceBody = options.directBrowser || options.browserProxy!.body === undefined ? options.body : options.browserProxy!.body;
    const requestBody = sourceBody instanceof Uint8Array || sourceBody instanceof ArrayBuffer
      ? (ownedBody = toArrayBuffer(sourceBody)) : sourceBody;
    const fetchOptions: LocalAddressFetchInit = {
      method: options.directBrowser ? options.method ?? 'POST' : options.browserProxy!.method ?? options.method ?? 'POST',
      headers,
      body: requestBody,
      cache: 'no-store', credentials: options.directBrowser ? 'omit' : 'same-origin', redirect: 'error',
      mode: options.directBrowser ? 'cors' : 'same-origin', signal:controller.signal,
      ...(options.directBrowser ? {targetAddressSpace:'local'} : {}),
    };
    const response = await fetch(target, fetchOptions);
    if (options.directBrowser && options.requestLocalNetworkPermission) {
      localNetworkPermissionGranted = true;
      document.dispatchEvent(new CustomEvent('msp:local-network-access-granted', {detail: {ip: options.ip, alreadyRead: true}}));
    }
    let data: unknown;
    if (options.responseType === 'arraybuffer') data = await response.arrayBuffer();
    else {
      const text = await response.text();
      try { data = JSON.parse(text); } catch { data = text; }
    }
    return {status: response.status, data: data as T};
  } catch (error) {
    if (timedOut) throw new Error('ESP_HTTP_TIMEOUT');
    if (options.directBrowser && options.requestLocalNetworkPermission) {
      const permission = await localNetworkPermission();
      publishLocalNetworkPermission(options.ip, permission);
      if (permission === 'denied') throw new Error('LOCAL_NETWORK_ACCESS_DENIED');
    }
    throw error;
  } finally {
    globalThis.clearTimeout(timer);
    if (ownedBody) new Uint8Array(ownedBody).fill(0);
    options.signal?.removeEventListener('abort', abortFromCaller);
  }
}

export async function espHttpRequest<T = unknown>(options: EspHttpOptions): Promise<EspHttpResult<T>> {
  return wxRuntime() ? wxRequest<T>(options) : browserRequest<T>(options);
}

export type EspUploadOptions = {
  ip: string;
  path: string;
  bytes: Uint8Array;
  headers: Record<string, string>;
  browserProxy: BrowserProxy;
  onProgress?: (sent: number, total: number) => void;
  isCancelled?: () => boolean;
  timeoutMs?: number;
};

export async function espHttpUpload(options: EspUploadOptions): Promise<EspHttpResult<unknown>> {
  const wx = wxRuntime();
  validateTarget(options.ip, options.path);
  if (options.browserProxy.path !== '/device-upload') return Promise.reject(new Error('ESP_UPLOAD_PROXY_INVALID'));
  if (options.isCancelled?.()) return Promise.reject(new Error('图片传输已取消'));
  if (wx) {
    return new Promise((resolve, reject) => {
      let settled = false;
      let task: WxTask | undefined;
      const timer = globalThis.setInterval(() => {
        if (options.isCancelled?.()) task?.abort?.();
      }, 100);
      const finish = (error?: Error, result?: EspHttpResult<unknown>) => {
        if (settled) return;
        settled = true;
        globalThis.clearInterval(timer);
        error ? reject(error) : resolve(result!);
      };
      try {
        task = wx.request({
          url: `http://${options.ip}${options.path}`,
          method: 'POST',
          data: toArrayBuffer(options.bytes),
          header: {...options.headers, 'Content-Type': 'application/octet-stream'},
          timeout: options.timeoutMs ?? 90000,
          dataType: '其他',
          success: result => {
            options.onProgress?.(options.bytes.byteLength, options.bytes.byteLength);
            let data = result.data;
            if (typeof data === 'string') {
              try { data = JSON.parse(data); } catch { /* Preserve plain-text HTTP errors. */ }
            }
            finish(undefined, {status: result.statusCode, data});
          },
          fail: error => finish(new Error(options.isCancelled?.() ? '图片传输已取消' : error.errMsg || 'ESP 图片上传失败')),
        });
      } catch (error) {
        finish(error instanceof Error ? error : new Error('ESP 图片上传失败'));
      }
    });
  }
  return new Promise((resolve, reject) => {
    const request = new XMLHttpRequest();
    const timer = globalThis.setInterval(() => { if (options.isCancelled?.()) request.abort(); }, 100);
    let settled = false;
    const finish = (error?: Error, result?: EspHttpResult<unknown>) => {
      if (settled) return;
      settled = true;
      globalThis.clearInterval(timer);
      error ? reject(error) : resolve(result!);
    };
    request.open('POST', options.browserProxy.path);
    request.responseType = 'text';
    request.setRequestHeader('Content-Type', 'application/octet-stream');
    const requestHeaders = {...options.headers, ...options.browserProxy.headers};
    for (const [name, value] of Object.entries(requestHeaders)) request.setRequestHeader(name, value);
    request.upload.onprogress = event => options.onProgress?.(Math.min(event.loaded, options.bytes.byteLength), options.bytes.byteLength);
    request.onload = () => {
      let data: unknown = request.responseText;
      try { data = JSON.parse(request.responseText); } catch { /* Preserve plain error text. */ }
      finish(undefined, {status: request.status, data});
    };
    request.onerror = () => finish(new Error('ESP HTTP 上传连接失败'));
    request.onabort = () => finish(new Error(options.isCancelled?.() ? '图片传输已取消' : 'ESP HTTP 上传已取消'));
    request.ontimeout = () => finish(new Error('ESP HTTP 上传超时，请重试'));
    request.timeout = options.timeoutMs ?? 90000;
    if (options.isCancelled?.()) { request.abort(); return; }
    request.send(toArrayBuffer(options.bytes));
  });
}
