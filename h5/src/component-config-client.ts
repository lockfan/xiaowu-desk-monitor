import {espHttpRequest, type EspHttpResult} from './esp-http';
import {validateComponentConfigSubmit} from './component-config-validation';

export const COMPONENT_CONFIG_PATH = '/component-config';
export const COMPONENT_CONFIG_PROXY_PATH = '/device-component-config';
// The firmware adapter stages one bounded request in PSRAM. The per-kind
// validator also limits a transaction to 18 unique instance changes.
export const COMPONENT_CONFIG_MAX_REQUEST_BYTES = 24 * 1024;
// Bound the complete redacted device snapshot accepted by both transports.
export const COMPONENT_CONFIG_MAX_RESPONSE_BYTES = 32 * 1024;

export type ComponentConfigOperation = 'read' | 'submit' | 'status' | 'cancel';
export type ComponentConfigLayoutState =
  | 'missing' | 'empty' | 'ready' | 'partial' | 'corrupt' | 'unsupported';
export type ComponentConfigTerminalState = 'pending' | 'succeeded' | 'failed' | 'unknown';

export type ComponentConfigLayoutEntry = {
  id: string;
  kind: string;
  col: number;
  row: number;
  w: number;
  h: number;
  enabled: boolean;
  language?: 'zh' | 'en';
};

export type ComponentConfigCredentialState = Record<string, 'configured' | 'missing'>;

export type ComponentConfigInstance = {
  id: string;
  kind: string;
  schema: number;
  configRevision: number;
  settings: Record<string, unknown>;
  credentialState: ComponentConfigCredentialState;
};

export type ComponentConfigReadRequest = {
  op: 'read';
  deviceId: string;
};

export type ComponentConfigReadResponse = {
  ok: true;
  deviceId: string;
  schema: number;
  revision: number;
  layoutState: ComponentConfigLayoutState;
  layout: ComponentConfigLayoutEntry[] | null;
  instances: ComponentConfigInstance[];
};

export type ComponentConfigCredentialChange =
  | {op: 'set'; value: string}
  | {op: 'remove'}
  | {op: 'consume-pending'; pendingId: string};

export type ComponentConfigInstanceChange =
  | {
      op: 'upsert';
      id: string;
      kind: string;
      schema: number;
      settings: Record<string, unknown>;
      credentials?: Record<string, ComponentConfigCredentialChange>;
    }
  | {op: 'remove'; id: string; kind: string};

export type ComponentConfigSubmitRequest = {
  op: 'submit';
  deviceId: string;
  expectedRevision: number;
  requestId: string;
  changes: ComponentConfigInstanceChange[];
  layout: ComponentConfigLayoutEntry[];
};

export type ComponentConfigStatusRequest = {
  op: 'status' | 'cancel';
  deviceId: string;
  requestId: string;
};

export type ComponentConfigSubmitResponse = {
  ok: true;
  deviceId: string;
  requestId: string;
  state: 'pending' | 'succeeded' | 'failed';
  revision?: number;
  error?: string;
};

export type ComponentConfigStatusResponse = {
  ok: true;
  deviceId: string;
  requestId: string;
  state: ComponentConfigTerminalState;
  revision?: number;
  error?: string;
};

export type ComponentConfigErrorResponse = {ok: false; error: string; revision?: number};

export type ComponentConfigClientOptions = {
  ip: string;
  deviceId: string;
  ticket: string;
  refreshTicket?: () => Promise<string>;
  signal?: AbortSignal;
  timeoutMs?: number;
  requestLocalNetworkPermission?: boolean;
};

export class ComponentConfigRequestError extends Error {
  constructor(readonly status: number, readonly code: string) {
    super(code);
    this.name = 'ComponentConfigRequestError';
  }
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return !!value && typeof value === 'object' && !Array.isArray(value);
}

function containsSecretField(value: unknown, depth = 0): boolean {
  if (depth > 8) return true;
  if (Array.isArray(value)) return value.some(item => containsSecretField(item, depth + 1));
  if (!isRecord(value)) return false;
  return Object.entries(value).some(([key, item]) =>
    /token|auth.?json|access.?code|password|secret|credential/i.test(key) ||
    containsSecretField(item, depth + 1));
}

function assertReadResponse(value: unknown, expectedDeviceId: string): ComponentConfigReadResponse {
  if (!isRecord(value) || value.ok !== true || value.deviceId !== expectedDeviceId ||
      !Number.isSafeInteger(value.schema) || Number(value.schema) < 1 ||
      !Number.isSafeInteger(value.revision) || Number(value.revision) < 0 ||
      !['missing', 'empty', 'ready', 'partial', 'corrupt', 'unsupported'].includes(String(value.layoutState)) ||
      !(value.layout === null || Array.isArray(value.layout)) || !Array.isArray(value.instances) ||
      value.instances.length > 18 || (Array.isArray(value.layout) && value.layout.length > 18))
    throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_READ_RESPONSE_INVALID');
  const ids = new Set<string>();
  for (const instance of value.instances) {
    if (!isRecord(instance) || typeof instance.id !== 'string' || !/^[A-Za-z0-9_-]{1,64}$/.test(instance.id) ||
        ids.has(instance.id) || typeof instance.kind !== 'string' || !/^[a-z0-9_]{1,32}$/.test(instance.kind) ||
        !Number.isSafeInteger(instance.schema) || Number(instance.schema) < 1 ||
        !Number.isSafeInteger(instance.configRevision) || Number(instance.configRevision) < 0 ||
        !isRecord(instance.settings) || Object.keys(instance.settings).length > 64 ||
        containsSecretField(instance.settings) || !isRecord(instance.credentialState) ||
        Object.keys(instance.credentialState).length > 16 ||
        Object.values(instance.credentialState).some(state => state !== 'configured' && state !== 'missing'))
      throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_INSTANCE_INVALID');
    ids.add(instance.id);
  }
  if (Array.isArray(value.layout)) {
    const layoutIds = new Set<string>();
    const instancesById = new Map((value.instances as Array<Record<string, unknown>>).map(item => [String(item.id), item]));
    for (const item of value.layout) {
      if (!isRecord(item) || typeof item.id !== 'string' || !ids.has(item.id) || layoutIds.has(item.id) ||
          typeof item.kind !== 'string' || !/^[a-z0-9_]{1,32}$/.test(item.kind) ||
          instancesById.get(item.id)?.kind !== item.kind ||
          !Number.isSafeInteger(item.col) || !Number.isSafeInteger(item.row) ||
          !Number.isSafeInteger(item.w) || !Number.isSafeInteger(item.h) ||
          typeof item.enabled !== 'boolean' ||
          (item.language !== undefined && item.language !== 'zh' && item.language !== 'en'))
        throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_LAYOUT_INVALID');
      layoutIds.add(item.id);
    }
    if (layoutIds.size !== ids.size) throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_LAYOUT_INSTANCE_MISMATCH');
  }
  return value as unknown as ComponentConfigReadResponse;
}

function assertStatusResponse(value: unknown, expectedDeviceId: string,
                              requestId: string): ComponentConfigStatusResponse {
  if (!isRecord(value) || value.ok !== true || value.deviceId !== expectedDeviceId ||
      value.requestId !== requestId ||
      !['pending', 'succeeded', 'failed', 'unknown'].includes(String(value.state)))
    throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_STATUS_RESPONSE_INVALID');
  return value as unknown as ComponentConfigStatusResponse;
}

export class ComponentConfigHttpClient {
  private ticket: string;
  private requestLocalNetworkPermission: boolean;

  constructor(private readonly options: ComponentConfigClientOptions) {
    if (!options.deviceId || !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(options.deviceId))
      throw new Error('COMPONENT_CONFIG_DEVICE_ID_INVALID');
    if (!/^[a-f0-9]{32}$/i.test(options.ticket)) throw new Error('COMPONENT_CONFIG_TICKET_INVALID');
    this.ticket=options.ticket;
    this.requestLocalNetworkPermission=options.requestLocalNetworkPermission===true;
  }

  async read(): Promise<ComponentConfigReadResponse> {
    const result = await this.request<ComponentConfigReadResponse>({op: 'read', deviceId: this.options.deviceId});
    return assertReadResponse(result.data, this.options.deviceId);
  }

  async submit(request: Omit<ComponentConfigSubmitRequest, 'op' | 'deviceId'>): Promise<ComponentConfigSubmitResponse> {
    if (request.expectedRevision < 0 || !Number.isSafeInteger(request.expectedRevision) ||
        !requestIdValid(request.requestId)) throw new Error('COMPONENT_CONFIG_SUBMIT_INVALID');
    validateComponentConfigSubmit({...request, op: 'submit', deviceId: this.options.deviceId});
    const result = await this.request<ComponentConfigSubmitResponse>({
      expectedRevision: request.expectedRevision,
      requestId: request.requestId,
      changes: request.changes,
      layout: request.layout,
      op: 'submit',
      deviceId: this.options.deviceId,
    });
    if (!isRecord(result.data) || result.data.ok !== true ||
        result.data.deviceId !== this.options.deviceId || result.data.requestId !== request.requestId ||
        !['pending', 'succeeded', 'failed'].includes(String(result.data.state)))
      throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_SUBMIT_RESPONSE_INVALID');
    return result.data as unknown as ComponentConfigSubmitResponse;
  }

  async status(requestId: string): Promise<ComponentConfigStatusResponse> {
    return this.statusOperation('status', requestId);
  }

  async cancel(requestId: string): Promise<ComponentConfigStatusResponse> {
    return this.statusOperation('cancel', requestId);
  }

  private async statusOperation(op: 'status' | 'cancel', requestId: string) {
    if (!requestIdValid(requestId)) throw new Error('COMPONENT_CONFIG_REQUEST_ID_INVALID');
    const statusRequest: ComponentConfigStatusRequest = {
      requestId,
      op,
      deviceId: this.options.deviceId,
    };
    const result = await this.request<ComponentConfigStatusResponse>(statusRequest);
    return assertStatusResponse(result.data, this.options.deviceId, requestId);
  }

  private async request<T>(body: ComponentConfigReadRequest | ComponentConfigSubmitRequest |
                            ComponentConfigStatusRequest): Promise<EspHttpResult<T>> {
    const op = body.op;
    const encoded = new TextEncoder().encode(JSON.stringify(body));
    if (encoded.byteLength > COMPONENT_CONFIG_MAX_REQUEST_BYTES) {
      encoded.fill(0);
      throw new Error('COMPONENT_CONFIG_REQUEST_TOO_LARGE');
    }
    try {
      let refreshedTicket=false;
      for(;;){
        const requestLocalNetworkPermission=this.requestLocalNetworkPermission;
        this.requestLocalNetworkPermission=false;
        const transportResult = await espHttpRequest<ArrayBuffer>({
          ip: this.options.ip,
          path: COMPONENT_CONFIG_PATH,
          method: 'POST',
          headers: {
            'Content-Type': 'application/json',
            'X-MSP-Component-Config': '1',
            'X-MSP-Config-Operation': op,
            'X-MSP-Device-IP': this.options.ip,
            'X-MSP-Device-ID': this.options.deviceId,
            'X-MSP-Weather-Token': this.ticket,
          },
          body: encoded,
          signal: this.options.signal,
          timeoutMs: this.options.timeoutMs ?? 15000,
          responseType: 'arraybuffer',
          directBrowser: true,
          requestLocalNetworkPermission,
          browserProxy: {
          path: COMPONENT_CONFIG_PROXY_PATH,
          method: 'POST',
          headers: {
            'X-MSP-Component-Config': '1',
            'X-MSP-Config-Operation': op,
            'X-MSP-Device-IP': this.options.ip,
            'X-MSP-Device-ID': this.options.deviceId,
            'X-MSP-Weather-Token': this.ticket,
          },
          },
        });
        const responseBytes = transportResult.data;
        if (!(responseBytes instanceof ArrayBuffer)) throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_RESPONSE_INVALID');
        if (responseBytes.byteLength > COMPONENT_CONFIG_MAX_RESPONSE_BYTES) {
          new Uint8Array(responseBytes).fill(0);
          throw new ComponentConfigRequestError(502, 'COMPONENT_CONFIG_RESPONSE_TOO_LARGE');
        }
        let responseData: unknown;
        try { responseData = JSON.parse(new TextDecoder('utf-8', {fatal: true}).decode(responseBytes)); }
        catch { responseData = null; }
        new Uint8Array(responseBytes).fill(0);
        const result = {status: transportResult.status, data: responseData as T};
        if (result.status < 200 || result.status >= 300) {
          const error = isRecord(result.data) && typeof result.data.error === 'string'
            ? result.data.error : `HTTP_${result.status}`;
          if(result.status===403&&error==='device-ticket-required'&&!refreshedTicket&&this.options.refreshTicket){
            const ticket=await this.options.refreshTicket();
            if(!/^[a-f0-9]{32}$/i.test(ticket))throw new ComponentConfigRequestError(502,'COMPONENT_CONFIG_TICKET_REFRESH_INVALID');
            this.ticket=ticket;
            refreshedTicket=true;
            continue;
          }
          throw new ComponentConfigRequestError(result.status, error);
        }
        return result;
      }
    } finally {
      // The body may contain OAuth or printer credentials; do not retain the
      // caller-side serialized request after the transport has settled.
      encoded.fill(0);
    }
  }
}

function requestIdValid(value: string): boolean {
  return typeof value === 'string' && /^[A-Za-z0-9_-]{1,64}$/.test(value);
}
