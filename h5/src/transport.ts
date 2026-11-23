import { ESPProvisioner, Security2, type IWiFiScanResult } from 'esp-ble-prov';
import { DEVICE_PREFIX, SERVICE_UUID, validateSessionResponse } from './protocol.mjs';
import {getDisplayProfile, type DisplayProfileId} from './display-profile';
import { discoverGatt, waitForAdvertisement } from './bluetooth-reconnect.mjs';
import { parseDeviceState } from './device-state.mjs';
import { parseOwnerState } from './owner-store.mjs';
import { parseImageLibrary, libraryError, imageFileName, readImageLibraryPages, waitImageOperation } from './image-library.mjs';
import {decodeDevicePreview} from './device-preview';
import {espHttpUpload} from './esp-http';
import {provisioningCompatibility} from './provisioning-compat.mjs';

type LibraryCommand = {op: 'status'} | {op: 'list'; offset: number} |
  {op: 'prepare'; name: string} | {op: 'upload'; name: string; digest: string; profile?: DisplayProfileId; width?: number; height?: number; format?: string} |
  {op: 'delete'; id: number} | {op: 'show'; id: number} | {op:'dashboard-render';enabled:boolean} |
  {op:'screensaver-config';start?:number;end?:number;imageId?:number;enabled?:boolean};

export interface ImageTransferProgress {
  phase: 'sending' | 'saving';
  sentBytes: number;
  totalBytes: number;
}

export interface WeatherCityCandidate {
  name: string;
  id: string;
  adm2: string;
  adm1: string;
  country: string;
  lat: number;
  lon: number;
}

export interface Socks5ProxyConfig {
  enabled: boolean;
  host: string;
  port: number;
  username: string;
  passwordConfigured: boolean;
}

export interface Socks5ProxyProbeStatus {
  requestId: number;
  state: 'idle' | 'queued' | 'running' | 'succeeded' | 'failed';
  error?: string;
}

class RequiredSecurity2 extends Security2 {
  override async setup0Response(response: Uint8Array): Promise<void> {
    validateSessionResponse(response, 0);
    await super.setup0Response(response);
  }
  override setup1Response(response: Uint8Array): void {
    validateSessionResponse(response, 1);
    super.setup1Response(response);
  }
}

class SecureEndpointFailure extends Error {
  readonly endpoint: string;
  readonly causeValue: unknown;

  constructor(endpoint: string, cause: unknown) {
    const detail = cause instanceof Error ? cause.message : String(cause);
    super(`SECURE_ENDPOINT_FAILURE:${endpoint}:${detail}`);
    this.name = 'SecureEndpointFailure';
    this.endpoint = endpoint;
    this.causeValue = cause;
  }
}

export class MoshuipingProvisioner extends ESPProvisioner {
  private secureRequestTail: Promise<void> = Promise.resolve();
  private secureSessionGeneration = 0;
  private secureSessionFaulted = true;
  private sessionConfigured = false;
  private rememberedConnection = false;
  private legacyReprovision = false;
  private ownerRequired = false;
  private wifiImageUploadSupported = false;
  private displayProfileId: DisplayProfileId | null = null;
  private displayDetectionSupported = false;
  private manualDisplayProfileSupported = false;
  private selectedWorkModePersistenceSupported = false;
  private dashboardRenderControlSupported = false;
  private weatherRefreshSupported = false;
  private weatherGeoHttpSupported = false;
  private weatherSnapshotReadbackSupported = false;
  private componentSnapshotReadbackSupported = false;
  private weatherHttpTicket = '';
  private weatherHttpTicketExpiresAt = 0;
  private firmwareVersion = '';
  private firmwareCapabilities: string[] = [];
  private screenPresenceKnown = false;
  private screenPresent = false;
  private refreshProfileIds = new Set<DisplayProfileId>();
  private uploadProfileIds = new Set<DisplayProfileId>();
  private connectionAbort: AbortController | null = null;

  private async secureEndpointRequest(endpoint: string, plaintext: Uint8Array): Promise<Uint8Array> {
    const expectedGeneration = this.secureSessionGeneration;
    const previous = this.secureRequestTail;
    let release!: () => void;
    this.secureRequestTail = new Promise<void>(resolve => { release = resolve; });
    await previous;
    try {
      if (expectedGeneration !== this.secureSessionGeneration || this.secureSessionFaulted)
        throw new SecureEndpointFailure(endpoint, new Error('secure session requires reauthentication'));
      const encrypted = await this.security.encrypt(plaintext);
      await this.writeValue(endpoint, encrypted);
      return await this.security.decrypt(await this.readValue(endpoint));
    } catch (error) {
      this.secureSessionFaulted = true;
      throw error instanceof SecureEndpointFailure ? error : new SecureEndpointFailure(endpoint, error);
    } finally {
      release();
    }
  }

  get requiresOwner(): boolean { return this.ownerRequired; }

  async ownerRequest(value: {op: 'status'} | {op: 'provider-origin'; origin: string} | {op: 'claim'; username: string; password: string}) {
    if (!this.endpoints.has('owner')) throw new Error('OWNER_ENDPOINT_MISSING');
    const plaintext = new TextEncoder().encode(JSON.stringify(value));
    try { return parseOwnerState(await this.secureEndpointRequest('owner', plaintext)); }
    finally { plaintext.fill(0); }
  }

  override get isConnected(): boolean {
    return this.rememberedConnection && !!this.device?.gatt?.connected;
  }

  get supportsImageTransfer(): boolean {
    return this.endpoints.has('img-ctrl') && this.endpoints.has('img-data');
  }

  get supportsWifiImageUpload(): boolean {
    return this.wifiImageUploadSupported && this.endpoints.has('img-library') && this.endpoints.has('device-state');
  }

  get activeDisplayProfile(): DisplayProfileId | null { return this.displayProfileId; }
  get supportsDisplayDetection(): boolean { return this.displayDetectionSupported; }
  get supportsManualDisplayProfile(): boolean { return this.manualDisplayProfileSupported; }
  get supportsSelectedWorkModePersistence(): boolean { return this.selectedWorkModePersistenceSupported; }
  get supportsDashboardRendererControl(): boolean { return this.dashboardRenderControlSupported && this.endpoints.has('img-library'); }
  get supportsScreensaver(): boolean { return (this.firmwareCapabilities.includes('ss-v1') || this.firmwareCapabilities.includes('ss-app-v1') || this.firmwareCapabilities.includes('ss-r5')) && this.endpoints.has('img-library'); }
  get supportsScreensaverDefaultImage(): boolean { return this.supportsScreensaver && (this.firmwareCapabilities.includes('ss-app-v1') || this.firmwareCapabilities.includes('ss-r5')); }
  get supportsScreensaverRandomBuiltins(): boolean { return this.supportsScreensaverDefaultImage && this.firmwareCapabilities.includes('ss-r5'); }
  get supportsWeatherRefresh(): boolean { return this.weatherRefreshSupported; }
  get supportsWeatherGeoHttp(): boolean { return this.weatherGeoHttpSupported; }
  get supportsWeatherSnapshotReadback(): boolean { return this.weatherSnapshotReadbackSupported; }
  get supportsComponentSnapshotReadback(): boolean { return this.componentSnapshotReadbackSupported; }
  get hasReusableWeatherHttpTicket(): boolean {
    return !!this.weatherHttpTicket && Date.now() < this.weatherHttpTicketExpiresAt;
  }
  get weatherGeoHttpDiagnostic(): string {
    return `firmware=${this.firmwareVersion || 'unknown'};weather-v1=${this.firmwareCapabilities.includes('weather-v1') ? 'present' : 'missing'};weather-auth=${this.endpoints.has('weather-auth') ? 'present' : 'missing'}`;
  }
  get reportedFirmwareVersion(): string { return this.firmwareVersion; }
  get reportedFirmwareCapabilities(): string[] { return [...this.firmwareCapabilities]; }
  canRefreshProfile(profileId: DisplayProfileId): boolean {
    return (!this.displayDetectionSupported || (this.screenPresenceKnown && this.screenPresent)) &&
      this.refreshProfileIds.has(profileId) && this.displayProfileId === profileId;
  }
  canUploadImageProfile(profileId: DisplayProfileId): boolean {
    return (!this.displayDetectionSupported || (this.screenPresenceKnown && this.screenPresent)) &&
      this.supportsWifiImageUpload && this.uploadProfileIds.has(profileId) && this.displayProfileId === profileId;
  }

  get supportsDeviceState(): boolean {
    return this.endpoints.has('device-state');
  }

  get supportsSocks5Proxy(): boolean {
    return this.firmwareCapabilities.includes('s5-v1') && this.endpoints.has('socks5-config');
  }

  async readSocks5Proxy(): Promise<Socks5ProxyConfig> {
    if (!this.supportsSocks5Proxy) throw new Error('SOCKS5_PROXY_UNSUPPORTED');
    const request = new TextEncoder().encode('{"op":"read"}');
    const raw = await this.secureEndpointRequest('socks5-config', request);
    return parseSocks5ProxyConfig(raw);
  }

  async startSocks5ProxyProbe(value: {enabled:boolean;host:string;port:number;username:string;password?:string;clearPassword:boolean}): Promise<Socks5ProxyProbeStatus> {
    if (!this.supportsSocks5Proxy) throw new Error('SOCKS5_PROXY_UNSUPPORTED');
    const plaintext=socks5ProxyPayload('probe', value);
    try{return parseSocks5ProxyProbeStatus(await this.secureEndpointRequest('socks5-config', plaintext));}
    finally{plaintext.fill(0);}
  }

  async readSocks5ProxyProbe(requestId:number): Promise<Socks5ProxyProbeStatus> {
    if (!this.supportsSocks5Proxy || !Number.isSafeInteger(requestId) || requestId < 1)
      throw new Error('SOCKS5_PROXY_PROBE_REQUEST_INVALID');
    const request = new TextEncoder().encode(JSON.stringify({op:'probe-status',requestId}));
    return parseSocks5ProxyProbeStatus(await this.secureEndpointRequest('socks5-config', request));
  }

  async saveSocks5Proxy(value: {enabled:boolean;host:string;port:number;username:string;password?:string;clearPassword:boolean}): Promise<Socks5ProxyConfig> {
    if (!this.supportsSocks5Proxy) throw new Error('SOCKS5_PROXY_UNSUPPORTED');
    if (typeof value.enabled !== 'boolean' || (value.enabled && !isIPv4Address(value.host)) ||
        !Number.isInteger(value.port) || value.port < 1 || value.port > 65535 ||
        new TextEncoder().encode(value.username).length > 64 ||
        (value.password !== undefined && new TextEncoder().encode(value.password).length > 64)) {
      throw new Error('SOCKS5_PROXY_CONFIG_INVALID');
    }
    const plaintext = socks5ProxyPayload('save', value);
    try {
      return parseSocks5ProxyConfig(await this.secureEndpointRequest('socks5-config', plaintext));
    } finally {
      plaintext.fill(0);
    }
  }

  get supportsImageLibrary(): boolean { return this.endpoints.has('img-library'); }

  async imageLibraryRequest(value: LibraryCommand) {
    if (!this.supportsImageLibrary) throw new Error('图片管理需要固件 0.5.0');
    const state = parseImageLibrary(await this.secureEndpointRequest('img-library', new TextEncoder().encode(JSON.stringify(value))));
    if (value.op !== 'list' && value.op !== 'status' && state.error) throw new Error(libraryError(state.error));
    return state;
  }

  async setDashboardRendererEnabled(enabled:boolean):Promise<{running:boolean;refreshing:boolean}> {
    if(!this.supportsDashboardRendererControl)
      throw new Error('需要支持手动启动仪表盘渲染的固件。');
    const command:LibraryCommand={op:'dashboard-render',enabled};
    const value=JSON.parse(new TextDecoder().decode(await this.secureEndpointRequest('img-library',new TextEncoder().encode(JSON.stringify(command)))));
    if(typeof value?.ok!=='boolean'||typeof value?.dashboardRunning!=='boolean'||!Number.isSafeInteger(value?.error))
      throw new Error('仪表盘渲染状态格式错误。');
    if(!value.ok) throw new Error(`ESP 未能${enabled?'启动':'停止'}仪表盘渲染（${value.error}）。`);
    return {running:value.dashboardRunning,refreshing:value.dashboardRefreshing===true};
  }

  async readImageLibrary() {
    return readImageLibraryPages((offset: number) => this.imageLibraryRequest({op: 'list', offset}));
  }
  async readImagePreview(id:number) {
    const ticket=JSON.parse(new TextDecoder().decode(await this.secureEndpointRequest('img-library',new TextEncoder().encode(JSON.stringify({op:'preview',id})))));
    return decodeDevicePreview(ticket,id);
  }

  async manageImage(op: 'delete' | 'show', id: number, isCancelled: () => boolean, quietRefresh = false) {
    return waitImageOperation((value: LibraryCommand) => this.imageLibraryRequest(value), op, id, isCancelled,
      quietRefresh ? {firstPollDelayMs: 65000} : {});
  }

  async readDeviceState(): Promise<ReturnType<typeof parseDeviceState>> {
    return this.requestDeviceState(1);
  }

  async detectDisplay(): Promise<ReturnType<typeof parseDeviceState>> {
    if (!this.displayDetectionSupported) throw new Error('DISPLAY_DETECTION_UNSUPPORTED');
    return this.requestDeviceState(2);
  }


  async setDisplayProfile(profileId: DisplayProfileId | null): Promise<ReturnType<typeof parseDeviceState>> {
    if (!this.manualDisplayProfileSupported) throw new Error('MANUAL_DISPLAY_PROFILE_UNSUPPORTED');
    const code = profileId === 'epd037-e6' ? 1 : profileId === 'gdey075t7-gray4' ? 2 : 0;
    const state = parseDeviceState(await this.secureEndpointRequest('device-state', Uint8Array.of(3, code)));
    this.applyDisplayState(state);
    return state;
  }

  async setWorkMode(mode: 'photos' | 'dashboard'): Promise<ReturnType<typeof parseDeviceState>> {
    if (!this.selectedWorkModePersistenceSupported) throw new Error('WORK_MODE_PERSISTENCE_UNSUPPORTED');
    const code = mode === 'photos' ? 1 : 2;
    const state = parseDeviceState(await this.secureEndpointRequest('device-state', Uint8Array.of(8, code)));
    this.applyDisplayState(state);
    return state;
  }

  async getWeatherHttpTicket(force = false): Promise<string> {
    if (!this.endpoints.has('weather-auth')) throw new Error('COMPONENT_HTTP_AUTH_UNSUPPORTED');
    if (!force && this.weatherHttpTicket && Date.now() < this.weatherHttpTicketExpiresAt) return this.weatherHttpTicket;
    const plaintext = new TextEncoder().encode(JSON.stringify({op: 'ticket'}));
    let raw:Uint8Array;
    try { raw = await this.secureEndpointRequest('weather-auth', plaintext); }
    finally { plaintext.fill(0); }
    const response = JSON.parse(new TextDecoder().decode(raw));
    if (response?.ok !== true || typeof response.token !== 'string' || !/^[a-f0-9]{32}$/.test(response.token) ||
        !Number.isInteger(response.ttl) || response.ttl < 60 || response.ttl > 600) {
      throw new Error(typeof response?.error === 'string' ? response.error : 'WEATHER_HTTP_TICKET_FAILED');
    }
    this.weatherHttpTicket = response.token;
    this.weatherHttpTicketExpiresAt = Date.now() + (response.ttl - 30) * 1000;
    return this.weatherHttpTicket;
  }

  private applyDisplayState(state: ReturnType<typeof parseDeviceState>) {
    if (!state.display) return;
    this.screenPresenceKnown = state.display.checked;
    this.screenPresent = state.display.online;
    const reported = state.display.profile;
    const selected = state.display.selectedProfile;
    this.displayProfileId = this.screenPresenceKnown && this.screenPresent
      ? (reported === 'epd037-e6' || reported === 'gdey075t7-gray4' ? reported : selected)
      : null;
  }

  private async requestDeviceState(operation: 1 | 2): Promise<ReturnType<typeof parseDeviceState>> {
    const state=parseDeviceState(await this.secureEndpointRequest('device-state', Uint8Array.of(operation)));
    this.applyDisplayState(state);
    return state;
  }

  override async connect(): Promise<BluetoothDevice> {
    const device = await navigator.bluetooth.requestDevice({
      filters: [{namePrefix: DEVICE_PREFIX}], optionalServices: [SERVICE_UUID],
    });
    return this.connectRemembered(device, false);
  }

  override async disconnect(): Promise<void> {
    this.secureSessionGeneration++;
    this.secureSessionFaulted = true;
    this.connectionAbort?.abort();
    this.connectionAbort = null;
    this.rememberedConnection = false;
    this.sessionConfigured = false;
    this.legacyReprovision = false;
    this.ownerRequired = false;
    this.wifiImageUploadSupported = false;
    this.displayProfileId = null;
    this.displayDetectionSupported = false;
    this.manualDisplayProfileSupported = false;
    this.selectedWorkModePersistenceSupported = false;
    this.dashboardRenderControlSupported = false;
    this.weatherRefreshSupported = false;
    this.weatherGeoHttpSupported = false;
    this.weatherSnapshotReadbackSupported = false;
    this.componentSnapshotReadbackSupported = false;
    this.weatherHttpTicket = '';
    this.weatherHttpTicketExpiresAt = 0;
    this.screenPresenceKnown = false;
    this.screenPresent = false;
    this.refreshProfileIds.clear();
    this.uploadProfileIds.clear();
    await super.disconnect();
  }

  async connectRemembered(device: BluetoothDevice, observeAdvertisement = true): Promise<BluetoothDevice> {
    if (this.isConnected) await this.disconnect();
    const cancellation = new AbortController();
    this.connectionAbort = cancellation;
    try {
      // A device restored by getDevices is a permission record, not proof of
      // current reachability. Prefer a fresh advertisement before GATT, but
      // some browsers expose the device in the chooser without delivering
      // advertisementreceived to this remembered object. Treat only that
      // timeout as a weak hint and let bounded GATT discovery decide reachability.
      if (observeAdvertisement) {
        try {
          await waitForAdvertisement(device, {signal: cancellation.signal});
        } catch (error) {
          if (!(error instanceof DOMException && error.name === 'TimeoutError')) throw error;
        }
      }
      if (cancellation.signal.aborted) throw new DOMException('蓝牙连接已取消', 'AbortError');
      const {server, service, endpoints} = await discoverGatt(device, this.serviceUUID);
      this.device = device;
      this.server = server;
      this.service = service;
      this.endpoints.clear();
      for (const [name, characteristic] of endpoints) this.endpoints.set(name, characteristic);
      this.rememberedConnection = true;
      return device;
    } catch (error) {
      await this.disconnect();
      throw error instanceof Error ? error : new Error('无法连接已授权底座');
    } finally {
      if (this.connectionAbort === cancellation) this.connectionAbort = null;
    }
  }

  async authenticate(username: string, password: string): Promise<void> {
    if (!username || !password) throw new Error('请填写设备用户名和配对码');
    this.security = new RequiredSecurity2({ username, password });
    this.sessionConfigured = true;
    await this.establishSession();
  }

  override async establishSession(): Promise<void> {
    if (!this.sessionConfigured) throw new Error('PAIRING_MATERIAL_REQUIRED');
    await super.establishSession();
    this.secureSessionGeneration++;
    this.secureSessionFaulted = false;
    // proto-ver is the standard, read-only protocol/capability entry. It is not
    // device ownership proof; the verified SRP session provides authentication.
    await this.writeValue('proto-ver', new TextEncoder().encode('---'));
    const info = JSON.parse(new TextDecoder().decode(await this.readValue('proto-ver')));
    const compatibility = provisioningCompatibility(info, this.endpoints);
    this.firmwareVersion = compatibility.firmwareVersion;
    this.firmwareCapabilities = compatibility.firmwareCapabilities;
    this.legacyReprovision = compatibility.legacyReprovision;
    this.ownerRequired = compatibility.ownerRequired;
    this.wifiImageUploadSupported = compatibility.wifiImageUpload;
    this.displayDetectionSupported = compatibility.displayDetection;
    this.manualDisplayProfileSupported = compatibility.manualDisplayProfile;
    this.selectedWorkModePersistenceSupported = compatibility.selectedWorkModePersistence;
    this.dashboardRenderControlSupported = compatibility.dashboardRenderControl;
    this.weatherRefreshSupported = compatibility.weatherRefresh;
    this.weatherGeoHttpSupported = compatibility.weatherGeoHttp;
    this.weatherSnapshotReadbackSupported = compatibility.weatherSnapshotReadback;
    this.componentSnapshotReadbackSupported = compatibility.componentSnapshotReadback;
    const profile=compatibility.displayProfile;
    this.displayProfileId = profile === 'epd037-e6' || profile === 'gdey075t7-gray4' ? profile : null;
    this.refreshProfileIds = new Set(Array.from(compatibility.refreshProfiles)
      .filter((id): id is DisplayProfileId => id === 'epd037-e6' || id === 'gdey075t7-gray4'));
    this.uploadProfileIds = new Set(Array.from(compatibility.uploadProfiles)
      .filter((id): id is DisplayProfileId => id === 'epd037-e6' || id === 'gdey075t7-gray4'));
  }

  override async setWiFiConfig(options: Parameters<ESPProvisioner['setWiFiConfig']>[0]): Promise<void> {
    // Reprovision only after the user explicitly submits Wi-Fi credentials.
    // Never reset the SDK Wi-Fi state machine merely to reconnect BLE.
    if (this.legacyReprovision) await this.ctrlReprov();
    await super.setWiFiConfig(options);
  }

  async transferImage(frame: Uint8Array, profileId: DisplayProfileId, digest: Uint8Array,
                      onProgress: (progress: ImageTransferProgress) => void,
                      isCancelled: () => boolean, name = '图片'): Promise<void> {
    const profile=getDisplayProfile(profileId);
    if (!profile || !this.canUploadImageProfile(profileId)) throw new Error('固件未报告当前屏幕及对应图片格式，已阻止不匹配的图片上传');
    if (frame.byteLength !== profile.frameBytes || digest.byteLength !== 32) {
      throw new Error('图片数据长度或摘要无效');
    }
    const hash=Array.from(digest,byte=>byte.toString(16).padStart(2,'0')).join('');
    const ticket=await this.imageLibraryRequest({op:'upload',name:imageFileName(name),digest:hash,
      profile:profile.id,width:profile.width,height:profile.height,format:profile.format});
    if(!ticket.upload) throw new Error('设备未返回 Wi-Fi 图片上传凭据');
    const jobId=await uploadImageOverWifi(frame,ticket.upload,progress=>onProgress({phase:'sending',sentBytes:progress,totalBytes:frame.byteLength}),isCancelled);
    onProgress({phase: 'saving', sentBytes: frame.byteLength, totalBytes: frame.byteLength});
    const deadline = Date.now() + 30000;
    while (Date.now() < deadline) {
      if (isCancelled()) throw new Error('图片传输已取消');
      await new Promise(resolve => setTimeout(resolve, 350));
      const state=await this.imageLibraryRequest({op:'status'});
      if(state.op!==1 || state.id!==jobId) throw new Error('设备图片保存状态不匹配');
      if(state.error || state.state===4) throw new Error(libraryError(state.error || 3));
      if(state.state===3) return;
      if(state.state!==2) throw new Error('设备图片保存状态意外变化，请重新连接后重试');
    }
    throw new Error('设备保存图片超时；请重新连接并重试');
  }

  async scanNearbyNetworks(): Promise<IWiFiScanResult[]> {
    await this.startScan({ blocking: true, passive: false, groupChannels: 0, periodMs: 120 });
    const count = Math.min(await this.getScanStatus(), 64);
    const networks: IWiFiScanResult[] = [];
    // Bound responses to fit ATT long reads; do not request all SSIDs in one packet.
    for (let startIndex = 0; startIndex < count; startIndex += 4) {
      networks.push(...await this.getScanResults({startIndex, count: Math.min(4, count - startIndex)}));
    }
    return networks;
  }
}

async function uploadImageOverWifi(frame:Uint8Array,ticket:{ip:string;token:string},onProgress:(sent:number)=>void,isCancelled:()=>boolean):Promise<number> {
  try {
    const response=await espHttpUpload({ip:ticket.ip,path:'/image-upload',bytes:frame,
      headers:{'X-MSP-Ticket':ticket.token},
      browserProxy:{path:'/device-upload',headers:{'X-MSP-Upload':'1','X-MSP-Device-IP':ticket.ip}},
      onProgress:sent=>onProgress(sent),isCancelled,timeoutMs:90000});
    if(response.status!==202) {
      const detail=typeof response.data==='string'?response.data:
        response.data&&typeof response.data==='object'&&'error' in response.data?String((response.data as {error:unknown}).error):'Wi-Fi 图片上传失败';
      throw new Error(`Wi-Fi 图片上传失败（HTTP ${response.status}）：${detail.slice(0,180)}`);
    }
    const result=typeof response.data==='string'?JSON.parse(response.data):response.data as {accepted?:boolean;id?:number};
    const id=result?.id;
    if(result?.accepted!==true || typeof id!=='number' || !Number.isSafeInteger(id) || id<1 || id>0xffffffff)
      throw new Error('设备上传确认格式无效');
    return id;
  } catch(error) {
    const message=error instanceof Error?error.message:'图片 Wi-Fi 上传失败';
    const failure=new Error(message);
    failure.name='ImageUploadTransportError';
    throw failure;
  }
}

// This is the H5 transport boundary. A future WeChat adapter must preserve the
// official Security 2 wire protocol, request/response order and nonce progression.
export function createProvisioner(): MoshuipingProvisioner {
  return new MoshuipingProvisioner({
    deviceNamePrefix: DEVICE_PREFIX,
    serviceUUID: SERVICE_UUID,
    // No protocol request uses this placeholder. authenticate() replaces it with
    // the entered material; Security 0 is never selected, even during discovery.
    security: new RequiredSecurity2({ username: '', password: '' }),
  });
}

function parseSocks5ProxyConfig(bytes: Uint8Array): Socks5ProxyConfig {
  const value = JSON.parse(new TextDecoder('utf-8', {fatal:true}).decode(bytes));
  if (value?.ok !== true) {
    if (value?.error === 'probe-required') throw new Error('SOCKS5_PROXY_PROBE_REQUIRED');
    if (value?.error === 'probe-running') throw new Error('SOCKS5_PROXY_PROBE_RUNNING');
    throw new Error('SOCKS5_PROXY_RESPONSE_INVALID');
  }
  if (typeof value.enabled !== 'boolean' ||
      typeof value.host !== 'string' || (value.enabled && !isIPv4Address(value.host)) ||
      !Number.isInteger(value.port) || value.port < 1 || value.port > 65535 ||
      typeof value.username !== 'string' || new TextEncoder().encode(value.username).length > 64 ||
      typeof value.passwordConfigured !== 'boolean') throw new Error('SOCKS5_PROXY_RESPONSE_INVALID');
  return {enabled:value.enabled,host:value.host,port:value.port,username:value.username,
    passwordConfigured:value.passwordConfigured};
}

function parseSocks5ProxyProbeStatus(bytes:Uint8Array):Socks5ProxyProbeStatus {
  const value=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes));
  const states=['idle','queued','running','succeeded','failed'];
  if(value?.ok!==true||!Number.isSafeInteger(value.requestId)||value.requestId<1||!states.includes(value.state)||
      (value.error!==undefined&&typeof value.error!=='string')) throw new Error('SOCKS5_PROXY_PROBE_RESPONSE_INVALID');
  return {requestId:value.requestId,state:value.state,error:value.error};
}

function socks5ProxyPayload(op:'probe'|'save',value:{enabled:boolean;host:string;port:number;username:string;password?:string;clearPassword:boolean}):Uint8Array {
  const payload:Record<string,unknown>={op,enabled:value.enabled,host:value.host,port:value.port,
    username:value.username,clearPassword:value.clearPassword};
  if(value.password)payload.password=value.password;
  return new TextEncoder().encode(JSON.stringify(payload));
}

function isIPv4Address(value: string): boolean {
  const parts=value.split('.');
  return parts.length===4 && parts.every(part=>/^\d{1,3}$/.test(part) && Number(part)<=255) &&
    !(Number(parts[0])===0 || Number(parts[0])===127 || Number(parts[0])>=224 || parts.every(part=>Number(part)===0));
}
