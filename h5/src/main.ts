import './ui-language';
import { WifiStationState } from 'esp-ble-prov';
import Cropper from 'cropperjs';
import 'cropperjs/dist/cropper.css';
import { createProvisioner, type ImageTransferProgress, type MoshuipingProvisioner, type WeatherCityCandidate } from './transport';
import { wifiCredentials, describePhoneNetwork, wifiNetworkChoices } from './protocol.mjs';
import { prepareDisplayFrame, preparePhotoDisplayFrame, prepareDashboardFrame, sha256 } from './image';
import {createDashboardExport, drawDashboardTextRuns, loadDashboardTextFonts} from './dashboard-export';
import {buildDashboardRenderPlan} from './dashboard-render-model';
import {captureDashboardSnapshot,requireFreshDashboardSnapshot} from './dashboard-export-snapshot.mjs';
import {DISPLAY_PROFILES, getDisplayProfile, type DisplayProfileId} from './display-profile';
import './style.css';
import { chooseRememberedDevice, reconnectDelay } from './bluetooth-reconnect.mjs';
import { readOwner, prepareOwner, confirmOwner, forgetOwner, resolveOwner, migrateOwner, describeOwnerFailure } from './owner-store.mjs';
import { IMAGE_CAPACITY, libraryError, ImageOperationError } from './image-library.mjs';
import { savePreview, readPreview } from './preview-cache';
import {displaySummary} from './display-summary.mjs';
import {parseDeviceState} from './device-state.mjs';
import {recoverDisplayOperation} from './image-recovery.mjs';
import { screensaverLegacyDefaultImage } from './screensaver-assets';
import {espHttpRequest, requestWifiSetupLocalNetworkAccess} from './esp-http';
import {clearWeatherSnapshots, getWeatherSnapshotReadState, hasPendingDailyQuoteSnapshot, hasPendingGmailUnreadSnapshot, hasRefreshingWeatherSnapshots, hasWeatherSnapshots, parseComponentSnapshotResponse, parseWeatherSnapshotResponse, publishComponentSnapshot, publishWeatherSnapshots, setWeatherSnapshotReadState} from './weather-snapshot';
import {ComponentConfigHttpClient,ComponentConfigRequestError,type ComponentConfigInstanceChange,type ComponentConfigLayoutEntry,type ComponentConfigReadResponse,type ComponentConfigStatusResponse} from './component-config-client';
import {validateComponentConfigSubmit} from './component-config-validation';

const element = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const windowsTest = new URLSearchParams(location.search).get('mode') === 'windows';
const productUI = document.body.hasAttribute('data-product-app');
if (windowsTest) {
  element('windows-guide').hidden = false;
  element('network-diagnostics').hidden = true;
  document.title = '墨水屏设备管理';
  document.querySelector('h1')!.textContent = '墨水屏设备管理';
}
const connect = element<HTMLButtonElement>('connect');
const reconnect = element<HTMLButtonElement>('reconnect');
const rememberedActions = element<HTMLDivElement>('remembered-device-actions');
const rememberedPicker = element<HTMLSelectElement>('remembered-device');
const disconnect = element<HTMLButtonElement>('disconnect');
const submit = element<HTMLButtonElement>('submit');
const authenticate = element<HTMLButtonElement>('authenticate');
const scanWifi = element<HTMLButtonElement>('scan-wifi');
const sendImage = element<HTMLButtonElement>('send-image');
const networks = element<HTMLSelectElement>('wifi-networks');
const status = element<HTMLParagraphElement>('status');
const username = element<HTMLInputElement>('username');
const pairPassword = element<HTMLInputElement>('pair-password');
const transferPrompt = element<HTMLDivElement>('transfer-prompt');
const transferConfirm = element<HTMLButtonElement>('transfer-confirm');
const wifiPassword = element<HTMLInputElement>('wifi-password');
const wifiCredentialFields = element<HTMLFieldSetElement>('wifi-credentials');
const wifiFeedback = element<HTMLDivElement>('wifi-connect-feedback');
const wifiFeedbackTitle = element<HTMLElement>('wifi-feedback-title');
const wifiFeedbackDetail = element<HTMLParagraphElement>('wifi-feedback-detail');
const wifiReturnPreview = element<HTMLAnchorElement>('wifi-return-preview');
const wifiEditAgain = element<HTMLButtonElement>('wifi-edit-again');
let client: MoshuipingProvisioner | null = null;
let authenticated = false;
let busy = false;
let deviceStatePolling = false;
let deviceStatePollingPaused = false;
let lastUserInteractionAt = 0;
let userInteractionRevision = 0;
let deviceStatePollWaiter: Promise<void> | null = null;
let finishDeviceStatePoll: (() => void) | null = null;
let generation = 0;
let imageFrame: Uint8Array | null = null;
let imageFrameProfileId: DisplayProfileId | null = null;
let deviceProfileKnown = false;
let deviceProfileId: DisplayProfileId | null = null;
let deviceProfileSource = 'unknown';
let deviceScreenOnline = false;
let deviceBusyDetected = false;
let imageSource: File | null = null;
let imageSent = false;
let rememberedDevices: BluetoothDevice[] = [];
const LAST_DEVICE_KEY = 'msp.web-bluetooth.last-device';
let maintainConnection = true;
let reconnectAttempt = 0;
let reconnectTimer = 0;
const BINDING_KEY = 'msp.binding.v1';
const DASHBOARD_DEMO_IMAGE_NAME = 'dashboard-layout-demo.png';
let activeDeviceId = '';
let activeHardwareMac = '';
let enrollmentReady = false;
let forceFactory = false;
let needsTransfer = false;
let restoreFailure = '';
let restoredDeviceCount = 0;
let lastConnectionFailure = '';
let libraryCount = 0;
let libraryKnown = false;
let libraryBusy = false;
let libraryPollTimer = 0;
type LibrarySnapshot = Awaited<ReturnType<MoshuipingProvisioner['readImageLibrary']>>;
type LibraryItem = {id: number; name: string; bytes: number; width?: number; height?: number; format?: number; profile?: string | null};
let lastLibrarySnapshot: LibrarySnapshot | null = null;
let interruptedDisplay: {op: 'show'; id: number; name: string; previousApplied?: number; previousAppliedResult?: number} | null = null;
let displayRecoveryNotice: string | null = null;
let dashboardNeedsApply=false;
let dashboardConfigPauseMessage='';
let dashboardConfigPauseDeviceId='';
let dashboardRenderScreenRefreshing:boolean|null=null;
let dashboardRenderStatusMessage='连接设备后读取屏幕刷新状态。';
let dashboardRenderReadState:'idle'|'loading'|'starting'|'unconfirmed'|'ready'|'error'|'disconnected'='idle';
let weatherProxyIp = '';
let componentConfigGeneration=-1;
let componentConfigSnapshot:ComponentConfigReadResponse|null=null;
let componentConfigClient:ComponentConfigHttpClient|null=null;
let componentConfigUnresolved:{requestId:string;deviceId:string}|null=null;
function publishComponentConfigState(state:'loading'|'ready'|'error'|'disconnected',message:string,snapshot?:ComponentConfigReadResponse){
 document.dispatchEvent(new CustomEvent('msp:device-config-state',{detail:{state,message,...(snapshot?{snapshot}:{})}}));
}
async function getComponentConfigClient(current:MoshuipingProvisioner,token:number,requestLocalNetworkPermission=false){
 if(!authenticated||generation!==token||client!==current||!current.isConnected)throw new Error('DEVICE_DISCONNECTED');
 if(!weatherProxyIp)throw new Error('DEVICE_WIFI_REQUIRED');
 const ticket=await current.getWeatherHttpTicket();
 if(generation!==token||client!==current||!authenticated)throw new Error('DEVICE_CHANGED');
 return new ComponentConfigHttpClient({ip:weatherProxyIp,deviceId:activeHardwareMac.toUpperCase(),ticket,timeoutMs:15000,requestLocalNetworkPermission,
  refreshTicket:async()=>{
   if(generation!==token||client!==current||!authenticated||!current.isConnected)throw new Error('DEVICE_CHANGED');
   const refreshed=await current.getWeatherHttpTicket(true);
   if(generation!==token||client!==current||!authenticated||!current.isConnected)throw new Error('DEVICE_CHANGED');
   return refreshed;
  }});
}
function configIdentityCurrent(token:number,current:MoshuipingProvisioner){return generation===token&&client===current&&authenticated&&componentConfigGeneration===token;}
function canonicalComponentConfig(value:any):any{return Array.isArray(value)?value.map(canonicalComponentConfig):value&&typeof value==='object'?Object.fromEntries(Object.keys(value).sort().map(key=>[key,canonicalComponentConfig(value[key])])):value;}
function sameComponentConfig(a:unknown,b:unknown){return JSON.stringify(canonicalComponentConfig(a))===JSON.stringify(canonicalComponentConfig(b));}
function dashboardConfigPauseNotice(previous:ComponentConfigReadResponse,snapshot:ComponentConfigReadResponse,changes:ComponentConfigInstanceChange[]){
 const labels:Record<string,string>={weather:'天气',clock:'时间日期',gmail_unread:'Gmail 未读数',bambu:'Bambu 打印机',countdown_anniversary:'纪念日倒计时',daily_quote:'一言',agenda_today:'今日待办',ai_usage:'AI 用量',calendar:'日历',lunar_almanac:'黄历'};
 const changedKinds=new Set<string>();
 for(const change of changes){
  const before=previous.instances.find(item=>item.id===change.id),after=snapshot.instances.find(item=>item.id===change.id);
  if(change.op==='remove'){if(before)changedKinds.add(before.kind);continue;}
  if(!after)continue;
  if(!before||before.kind!==after.kind||before.schema!==after.schema||before.configRevision!==after.configRevision||!sameComponentConfig(before.settings,after.settings)||!sameComponentConfig(before.credentialState,after.credentialState))changedKinds.add(after.kind);
 }
 const changedItems=[...changedKinds].map(kind=>`${labels[kind]??kind}组件的设置`);
 if(!sameComponentConfig(previous.layout,snapshot.layout))changedItems.push('仪表盘布局');
 if(!changedItems.length)changedItems.push('组件设置');
 return `由于你上一轮修改了【${changedItems.join('】、【')}】，所以屏幕自动更新已停止，请点击“发送布局并开始自动更新”继续。`;
}
function safeRevisionRebase(previous:ComponentConfigReadResponse,latest:ComponentConfigReadResponse,changes:ComponentConfigInstanceChange[]){
 if(latest.deviceId!==previous.deviceId||latest.revision<=previous.revision||latest.layoutState!==previous.layoutState||!sameComponentConfig(latest.layout??[],previous.layout??[]))return false;
 for(const change of changes){
  const before=previous.instances.find(item=>item.id===change.id),after=latest.instances.find(item=>item.id===change.id);
  if(sameComponentConfig(before??null,after??null))continue;
  // Provider refresh jobs may rotate a credential on the same instance while
  // the user is editing it. The public snapshot redacts the token, so the
  // observable difference is the per-instance configRevision. A Dida save
  // explicitly replaces that provider configuration; allow one rebase only
  // when the instance identity/schema/settings and redacted credential state
  // are unchanged. Any user-visible setting, layout, instance, or credential
  // state change still makes the transaction unsafe to replay.
  if(change.op==='upsert'&&change.kind==='agenda_today'&&
     Object.prototype.hasOwnProperty.call(change.credentials??{},'didaApiToken')&&
     before&&after&&before.id===after.id&&before.kind===after.kind&&before.schema===after.schema&&
     sameComponentConfig(before.settings,after.settings)&&
     sameComponentConfig(before.credentialState,after.credentialState))continue;
  return false;
 }
 return true;
}
async function readDeviceComponentConfig(current:MoshuipingProvisioner,token:number,requestLocalNetworkPermission=false){
 componentConfigGeneration=token;componentConfigSnapshot=null;componentConfigClient=null;
 publishComponentConfigState('loading','正在读取 ESP 组件配置…');
 try{
  const api=await getComponentConfigClient(current,token,requestLocalNetworkPermission);if(!configIdentityCurrent(token,current))return;
  let snapshot=await api.read();if(!configIdentityCurrent(token,current))return;
  let recoveryMessage='';
  const unresolved=componentConfigUnresolved;
  if(unresolved&&unresolved.deviceId===activeHardwareMac.toUpperCase()){
   const terminal=await api.status(unresolved.requestId);if(!configIdentityCurrent(token,current))return;
   if(terminal.state==='pending')throw new Error(`上一笔保存仍在处理中（${unresolved.requestId}）；请等待终态后再读回。`);
   if(terminal.state==='succeeded'&&(terminal.revision===undefined||terminal.revision!==snapshot.revision))
    throw new Error('上一笔保存已成功，但读回 revision 与提交终态不一致；当前保持只读。');
   if(terminal.state==='unknown'){
    // Unknown means the request ID is absent from the device's current durable
    // snapshot. Re-read after that status response and make the device snapshot
    // the new authority; never keep showing the pre-submit layout indefinitely.
    snapshot=await api.read();if(!configIdentityCurrent(token,current))return;
    recoveryMessage='上一笔保存结果无法确认；已重新读取设备当前配置，页面以设备读回为准。';
   }else if(terminal.state==='failed'){
    recoveryMessage=`上一笔保存未成功（${terminal.error||'设备拒绝'}）；已读取设备当前配置。`;
   }
  }
  componentConfigClient=api;componentConfigSnapshot=snapshot;componentConfigUnresolved=null;publishComponentConfigState('ready',recoveryMessage||'设备配置已读回。',snapshot);
 }catch(error){if(!configIdentityCurrent(token,current))return;componentConfigClient=null;componentConfigSnapshot=null;
  const message=error instanceof Error&&error.message==='DEVICE_WIFI_REQUIRED'?'设备尚未连接 Wi-Fi，无法读取组件配置。':`设备组件配置读取失败：${error instanceof Error?error.message:'未知错误'}。请检查 Wi-Fi 后重新连接设备。`;
  publishComponentConfigState('error',message);
 }
}
type ComponentConfigSubmitDetail={expectedRevision:number;requestId:string;changes:ComponentConfigInstanceChange[];layout:ComponentConfigLayoutEntry[];resolve:(value:ComponentConfigReadResponse)=>void;reject:(error:Error)=>void};
async function submitDeviceComponentConfig(detail:ComponentConfigSubmitDetail){
 const current=client,token=generation;
 try{
  if(!current||!authenticated||!componentConfigClient||!componentConfigSnapshot||componentConfigGeneration!==token)throw new Error('设备组件配置未就绪。');
  let transactionBaseSnapshot=componentConfigSnapshot;
  if(componentConfigUnresolved&&componentConfigUnresolved.deviceId!==activeHardwareMac.toUpperCase())componentConfigUnresolved=null;
  if(componentConfigUnresolved){
   const previous=componentConfigUnresolved;
   const priorStatus=await componentConfigClient.status(previous.requestId);
   if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，上一笔保存结果仍未知。');
   if(priorStatus.state==='pending')throw new Error(`上一笔提交仍在处理中（${previous.requestId}）；禁止重复提交。`);
   if(priorStatus.state==='succeeded'||priorStatus.state==='unknown'){
    throw new Error(priorStatus.state==='succeeded'
     ?'上一笔保存已确认；请断开并重新连接设备以读回当前配置后再操作。'
     :'上一笔结果状态未知；请断开并重新连接设备以读回当前配置后再操作。');
   }
   componentConfigUnresolved=null;
  }
  if(detail.expectedRevision!==componentConfigSnapshot.revision)throw new Error('配置版本已变化，请重新读取设备后再保存。');
  const submitRequest={expectedRevision:detail.expectedRevision,requestId:detail.requestId,changes:detail.changes,layout:detail.layout};
  // Surface deterministic client-side failures before marking the request as
  // ambiguous or asking the device about a request it never received.
  validateComponentConfigSubmit({op:'submit',deviceId:activeHardwareMac.toUpperCase(),...submitRequest});
  let terminal:ComponentConfigStatusResponse;
  componentConfigUnresolved={requestId:detail.requestId,deviceId:activeHardwareMac.toUpperCase()};
  try{
   let requestToSubmit=submitRequest;
   let result;
   try{result=await componentConfigClient.submit(requestToSubmit);}
   catch(firstError){
    if(!(firstError instanceof ComponentConfigRequestError&&firstError.status===409&&firstError.code==='revision-conflict-or-invalid-state'))throw firstError;
    const latest=await componentConfigClient.read();
    if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，保存结果未知。');
    const previous=componentConfigSnapshot;
    if(!previous||!safeRevisionRebase(previous,latest,detail.changes))throw firstError;
    // Background credential rotation advances the manager-wide revision. Retry
    // only when the device layout and every instance touched by this request
    // are unchanged since the page's last read.
    transactionBaseSnapshot=latest;
    requestToSubmit={...submitRequest,expectedRevision:latest.revision};
    result=await componentConfigClient.submit(requestToSubmit);
   }
   terminal={ok:true,deviceId:result.deviceId,requestId:result.requestId,state:result.state,revision:result.revision,error:result.error};
  }catch(submitError){
   if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，保存结果未知。');
   if(submitError instanceof ComponentConfigRequestError&&submitError.status>=400&&submitError.status<500){
    componentConfigUnresolved=null;
    terminal={ok:true,deviceId:activeHardwareMac.toUpperCase(),requestId:detail.requestId,state:'failed',error:`HTTP ${submitError.status}: ${submitError.code}`};
   }else{
    // Only an error after dispatch can make the commit outcome ambiguous.
    // Query the exact request ID; never issue a second submit automatically.
    terminal=await componentConfigClient.status(detail.requestId);
    if(terminal.state==='unknown')throw new Error('保存请求未获设备确认；请断开并重新连接，读取设备当前配置后再决定是否重试。');
   }
  }
  if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，保存结果未知。');
  const deadline=Date.now()+30000;
  while(terminal.state==='pending'&&Date.now()<deadline){
   await new Promise(resolve=>window.setTimeout(resolve,500));if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，保存结果未知。');terminal=await componentConfigClient.status(detail.requestId);
  }
  if(terminal.state==='pending')throw new Error(`提交仍在处理中；结果未知。请稍后用同一 requestId ${detail.requestId} 查询状态，不要重复提交。`);
  if(terminal.state!=='succeeded'){if(terminal.state==='failed')componentConfigUnresolved=null;throw new Error(terminal.error||'设备未确认配置保存。');}
  const snapshot=await componentConfigClient.read();if(!configIdentityCurrent(token,current))throw new Error('设备连接已变化，读回结果丢弃。');
  if(terminal.revision!==undefined&&snapshot.revision!==terminal.revision)throw new Error('设备读回版本与保存终态不一致。');
  const same=sameComponentConfig;
  if(!same(snapshot.layout,detail.layout))throw new Error('设备读回布局与本次提交不一致。');
  const previous=transactionBaseSnapshot;
  const expected=new Map(previous.instances.map(instance=>[instance.id,{...instance,credentialState:{...instance.credentialState}}]));
  for(const change of detail.changes){
   if(change.op==='remove'){expected.delete(change.id);continue;}
   const prior=expected.get(change.id);const credentialState={...(prior?.credentialState??{})};
   for(const [name,credential] of Object.entries(change.credentials??{}))credentialState[name]=credential.op==='remove'?'missing':'configured';
   expected.set(change.id,{id:change.id,kind:change.kind,schema:change.schema,configRevision:prior?.configRevision??0,settings:change.settings,credentialState});
  }
  const expectedIds=new Set(detail.layout.map(x=>x.id));if(expected.size!==expectedIds.size||snapshot.instances.length!==expected.size||snapshot.instances.some(x=>!expectedIds.has(x.id)))throw new Error('设备读回实例集合与预期配置不一致。');
  for(const [id,want] of expected){const got=snapshot.instances.find(instance=>instance.id===id);if(!got||got.kind!==want.kind||got.schema!==want.schema||!same(got.settings,want.settings)||!same(got.credentialState,want.credentialState))throw new Error(`设备读回实例 ${id} 的 schema、设置或凭据状态与预期不一致。`);}
  const credentialRevisionChange=detail.changes.some(change=>{
   if(change.op!=='upsert'||!Object.keys(change.credentials??{}).length)return false;
   const before=previous.instances.find(item=>item.id===change.id),after=snapshot.instances.find(item=>item.id===change.id);
   return !!before&&!!after&&after.configRevision===before.configRevision+1;
  });
  const semanticChange=credentialRevisionChange||!same(previous.layout,snapshot.layout)||previous.instances.length!==snapshot.instances.length||previous.instances.some(old=>{const next=snapshot.instances.find(item=>item.id===old.id);return !next||old.kind!==next.kind||old.schema!==next.schema||!same(old.settings,next.settings)||!same(old.credentialState,next.credentialState);});
  if(semanticChange&&snapshot.revision===previous.revision)throw new Error('配置内容已变化但revision没有变化，拒绝接受读回结果。');
  if(!semanticChange&&snapshot.revision!==previous.revision)throw new Error('配置内容未变化但revision发生变化，设备事务结果不一致。');
  if(semanticChange){
   dashboardNeedsApply=true;dashboardConfigPauseMessage=dashboardConfigPauseNotice(previous,snapshot,detail.changes);dashboardConfigPauseDeviceId=snapshot.deviceId;
   dashboardRenderKnownRunning=null;dashboardRenderScreenRefreshing=null;
   publishDashboardRendererState(null,true,'配置已保存；正在读取屏幕自动更新状态。','loading');
  }
  componentConfigSnapshot=snapshot;componentConfigUnresolved=null;detail.resolve(snapshot);
  if(detail.changes.some(change=>change.op==='upsert'&&change.kind==='daily_quote')){
   dailyQuoteRefreshPollingStartedAt=Date.now();
   scheduleWeatherSnapshotRead(0,true);
  }
 }catch(error){detail.reject(error instanceof Error?error:new Error(String(error)));}
}
document.addEventListener('msp:component-config-submit',event=>{void submitDeviceComponentConfig((event as CustomEvent<ComponentConfigSubmitDetail>).detail);});
const WEATHER_SNAPSHOT_POLL_MS = 5 * 60 * 1000;
const WEATHER_SNAPSHOT_ACTIVE_POLL_MS = 10 * 1000;
const WEATHER_SNAPSHOT_ACTIVE_POLL_WINDOW_MS = 5 * 60 * 1000;
const COMPONENT_SNAPSHOT_BAMBU_POLL_MS = 60 * 1000;
const COMPONENT_SNAPSHOT_TIMEOUT_MS = 30_000;
let weatherSnapshotPollTimer = 0;
let weatherSnapshotReadRunning = false;
let weatherSnapshotReadClient: MoshuipingProvisioner | null = null;
let weatherSnapshotReadGeneration = -1;
let weatherSnapshotReadIp = '';
let weatherSnapshotReadPending = false;
let weatherSnapshotTicketReadRunning = false;
let weatherSnapshotRefreshPollingStartedAt = 0;
let dailyQuoteRefreshPollingStartedAt = 0;
let bambuSnapshotVisible = false;
document.addEventListener('msp:component-snapshot-interest',event=>{
  const detail=(event as CustomEvent<{bambuVisible?:boolean;snapshotVisible?:boolean}>).detail;
  const next=detail?.bambuVisible===true;
  const becameVisible=detail?.snapshotVisible===true;
  const visibilityChanged=next!==bambuSnapshotVisible;
  bambuSnapshotVisible=next;
  if(!authenticated||(!client?.supportsWeatherSnapshotReadback&&!client?.supportsComponentSnapshotReadback))return;
  if(becameVisible)scheduleWeatherSnapshotRead(0,true);
  else if(visibilityChanged)scheduleWeatherSnapshotRead(WEATHER_SNAPSHOT_POLL_MS,true);
});
document.addEventListener('msp:lunar-almanac-stale',()=>{
  if(authenticated&&client?.supportsComponentSnapshotReadback)scheduleWeatherSnapshotRead(0,true);
});
export async function authorizeWifiSetup(){
  const current=client,token=generation;
  if(!current||!authenticated||!current.isConnected)throw new Error('WIFI_SETUP_BLUETOOTH_REQUIRED');
  await requestWifiSetupLocalNetworkAccess(weatherProxyIp);
  if(token!==generation||current!==client||!current.isConnected)throw new Error('WIFI_SETUP_BLUETOOTH_REQUIRED');
  if(weatherProxyIp)
    document.dispatchEvent(new CustomEvent('msp:local-network-access-granted',{detail:{ip:weatherProxyIp}}));
}
document.addEventListener('msp:local-network-access-granted',event=>{
  const detail=(event as CustomEvent<{ip?:string;alreadyRead?:boolean}>).detail;
  const current=client,token=generation;
  if(!detail?.ip||detail.ip!==weatherProxyIp||!current||!authenticated||!current.isConnected)return;
  if(!detail.alreadyRead)void readDeviceComponentConfig(current,token);
  scheduleWeatherSnapshotRead(0,true);
});
function waitForDeviceStatePoll() {
  return deviceStatePolling && deviceStatePollWaiter ? deviceStatePollWaiter : Promise.resolve();
}
function finishBackgroundDeviceStatePoll() {
  const finish = finishDeviceStatePoll;
  finishDeviceStatePoll = null;
  deviceStatePollWaiter = null;
  deviceStatePolling = false;
  finish?.();
  document.dispatchEvent(new Event('msp:device-state-poll-idle'));
}
for(const eventName of ['pointerdown','keydown','input','change'])document.addEventListener(eventName,()=>{lastUserInteractionAt=Date.now();userInteractionRevision++;},true);
let aiUsageSessionActive = false;
function deviceOperationBusy(){return busy || weatherSnapshotTicketReadRunning || aiUsageSessionActive;}
function userIsEditingField(){
  const active=document.activeElement;
  return active instanceof HTMLInputElement||active instanceof HTMLTextAreaElement||active instanceof HTMLSelectElement||
    (active instanceof HTMLElement&&active.isContentEditable);
}
function shouldDeferBackgroundDevicePoll(){
  return userIsEditingField()||(lastUserInteractionAt>0&&Date.now()-lastUserInteractionAt<5000);
}
document.addEventListener('msp:route-changed',event=>{
  const route=(event as CustomEvent<{route?:string}>).detail?.route;
  deviceStatePollingPaused=route==='network'||route==='wifi'||route==='password'||route==='transfer'||route==='proxy';
});
function setTextIfChanged(target: Element | null, value: string) {
  if (target && target.textContent !== value) target.textContent = value;
}
function storedImageProfile(item: {bytes: number; profile?: string | null}): DisplayProfileId | null {
  if (item.profile === 'epd037-e6' || item.profile === 'gdey075t7-gray4') return item.profile;
  // Old firmware exposed only the fixed E6 frame length; the parser annotates it as E6.
  return null;
}

function updateStoredImageCompatibility() {
  const selectedProfile = getDisplayProfile(deviceProfileId);
  const summary = displaySummary(lastLibrarySnapshot);
  const currentId = summary.status === 'confirmed' ? summary.id : 0;
  element('library-list').querySelectorAll<HTMLLIElement>('li[data-image-id]').forEach(row => {
    const id = Number(row.dataset.imageId);
    const bytes = Number(row.dataset.imageBytes);
    const imageProfileId = storedImageProfile({bytes, profile: row.dataset.imageProfile});
    const formatMatches = !!selectedProfile && imageProfileId === selectedProfile.id;
    const canRefresh = formatMatches && !!selectedProfile && !!client?.canRefreshProfile(selectedProfile.id);
    row.dataset.imageCompatible = String(formatMatches);

    const label = row.querySelector<HTMLParagraphElement>('p[data-image-name]');
    setTextIfChanged(label, `${label?.dataset.imageName ?? ''}${currentId === id && formatMatches ? ' · 当前屏幕图片' : ''}`);

    const format = row.querySelector<HTMLParagraphElement>('p[data-image-format]');
    if (format) {
      const formatName = imageProfileId ? DISPLAY_PROFILES[imageProfileId].name : '尚无法识别的图片格式';
      const limit = !selectedProfile ? '请先选择屏型' : !imageProfileId ? '格式未知，禁止刷入'
        : !formatMatches ? `与当前 ${selectedProfile.name} 不匹配，禁止刷入`
        : !canRefresh ? '当前固件暂不支持此屏刷新' : '可刷入当前屏';
      setTextIfChanged(format, `适用格式：${formatName} · ${bytes.toLocaleString()} 字节 · ${limit}`);
    }
    const show = row.querySelector<HTMLButtonElement>('button[data-image-show]');
    if (show) {
      setTextIfChanged(show, !selectedProfile ? '先选屏型' : !formatMatches ? '屏型不匹配'
        : !canRefresh ? '固件未支持' : (currentId === id ? '再次刷新' : '刷新到屏幕'));
    }
  });
}

function publishLibrary(snapshot: LibrarySnapshot | null) {
  lastLibrarySnapshot = snapshot;
  const confirmed = displaySummary(snapshot);
  const currentId = confirmed.status === 'confirmed' && hasUsableScreen() && deviceProfileId && client?.canRefreshProfile(deviceProfileId)
    ? confirmed.id : 0;
  element('library-list').querySelectorAll<HTMLLIElement>('li[data-image-id]').forEach(row => {
    const id = Number(row.dataset.imageId);
    const label = row.querySelector<HTMLParagraphElement>('p[data-image-name]');
    const show = row.querySelector<HTMLButtonElement>('button[data-image-show]');
    setTextIfChanged(label, `${label?.dataset.imageName ?? ''}${currentId === id ? ' · 当前屏幕图片' : ''}`);
    setTextIfChanged(show, currentId === id ? '再次刷新' : '刷新到屏幕');
  });
  document.dispatchEvent(new CustomEvent('msp:gallery', {detail: {
    snapshot, hardwareId: element('dock-network').dataset.hardwareId ?? '',
    displayProfile: deviceProfileId ? {id:deviceProfileId,source:deviceProfileSource,online:deviceScreenOnline,busyDetected:deviceBusyDetected,uploadSupported:!!client?.canUploadImageProfile(deviceProfileId)} : null,
  }}));
  updateStoredImageCompatibility();
}

function hasUsableScreen() {
  return !!client?.supportsDisplayDetection && !!deviceProfileId && deviceScreenOnline;
}

document.addEventListener('msp:read-device-preview', ((rawEvent: Event) => {
  const id = (rawEvent as CustomEvent<{id: number}>).detail?.id;
  void (async () => {
    await waitForDeviceStatePoll();
    const current = client;
    const token = generation;
    const fail = (message: string) => document.dispatchEvent(new CustomEvent('msp:device-preview-error', {detail: {id, message}}));
    if (!Number.isSafeInteger(id) || !current || !authenticated || !current.isConnected || !current.supportsImageLibrary) {
      fail('请先连接并认证底座，再读取设备图片。');
      return;
    }
    if (deviceOperationBusy() || libraryBusy) {
      fail('设备正在处理其他操作，请稍后再读取。');
      return;
    }
    busy = true;
    updateButtons();
    const status = document.getElementById('device-frame-status');
    if (status) status.textContent = '正在通过设备 Wi-Fi 读取并校验图片…';
    try {
      const png = await current.readImagePreview(id);
      if (generation === token && client === current) {
        document.dispatchEvent(new CustomEvent('msp:device-preview-ready', {detail: {id, png}}));
      }
    } catch (error) {
      if (generation === token && client === current) fail(error instanceof Error ? error.message : '设备图片读取失败。');
    } finally {
      if (generation === token && client === current) {
        busy = false;
        updateButtons();
      }
    }
  })();
 }) as EventListener);

function localOwnerForLastDevice() {
  try {
    const deviceId = localStorage.getItem(LAST_DEVICE_KEY) ?? '';
    return deviceId ? resolveOwner(localStorage, deviceId)?.record ?? null : null;
  } catch { return null; }
}

function updateBluetoothState(message: string) {
  element('owner-state').textContent = message;
}

function ownerFailure(error: unknown) {
  const message = error instanceof Error ? error.message : '';
  return /AUTHENTICATION_REJECTED|proof verification failed|OWNER_STORAGE|OWNER_NOT_BOUND|OWNER_HARDWARE_MISMATCH/i.test(message);
}

function connectionFailure(error: unknown) {
  if (error instanceof Error && error.message === 'UNSUPPORTED_PROVISIONING_PROTOCOL') {
    return '安全会话已建立，但网页不支持此固件协议版本；请更新网页后重试。';
  }
  if (error instanceof DOMException) {
    if (error.name === 'NotFoundError') return '未选择设备或搜索窗口已关闭。点击“搜索新底座”，选择 MSP_ 开头的设备。';
    if (error.name === 'NotAllowedError' || error.name === 'SecurityError') return `浏览器拒绝蓝牙服务访问：${error.message.slice(0, 180)}`;
    if (error.name === 'NetworkError') return `GATT 通信失败：${error.message.slice(0, 180)}`;
    if (error.name === 'TimeoutError') return error.message
      ? `蓝牙等待超时：${error.message.slice(0, 180)}`
      : '蓝牙等待超时：未及时收到已授权底座的广播或 GATT 响应。';
    return `蓝牙连接失败（${error.name}）。请重试搜索底座。`;
  }
  if (error instanceof Error && error.message) return `蓝牙连接失败：${error.message.slice(0, 140)}`;
  return '蓝牙连接失败。请重试搜索底座。';
}

async function syncProviderOrigin(current: MoshuipingProvisioner, token: number) {
  if (generation !== token || client !== current) return;
  try {
    const endpoint = new URL('/provider-origin', location.origin);
    if (weatherProxyIp) endpoint.searchParams.set('deviceIp', weatherProxyIp);
    const response = await fetch(endpoint, {cache: 'no-store', signal: AbortSignal.timeout(4000)});
    if (!response.ok || generation !== token || client !== current) return;
    const {origin} = await response.json();
    if (typeof origin === 'string' && origin && generation === token && client === current)
      await current.ownerRequest({op: 'provider-origin', origin});
  } catch {
    // Optional provider configuration must not prevent Bluetooth setup.
  }
}

async function finishAuthentication(current: MoshuipingProvisioner, token: number, usingOwner: boolean) {
  if (generation !== token) return;
  if (current.requiresOwner) {
    const state = await current.ownerRequest({op: 'status'});
    if (generation !== token) return;
    activeHardwareMac = state.deviceId.toUpperCase();
    if (!state.bound) {
      if (usingOwner) throw new Error('OWNER_NOT_BOUND');
      enrollmentReady = state.claimable;
      if (state.claimable) {
        updateBluetoothState('设备已找到，正在绑定到此浏览器…');
        await bindCurrentBrowser(current, token);
      } else {
        updateBluetoothState('设备正在完成绑定，请稍后自动重连。');
        status.textContent = '绑定正在提交，请等待底座重启蓝牙服务。';
      }
      return;
    }
    if (!usingOwner) throw new Error('OWNER_NOT_BOUND');
    confirmOwner(localStorage, activeDeviceId);
    forceFactory = false;
    updateBluetoothState('已连接');
  } else {
    updateBluetoothState('设备固件不支持主人绑定，请更新固件。');
  }
  authenticated = true;
  lastConnectionFailure = '';
  element('ble-error').hidden = true;
  reconnectAttempt = 0;
  await renderDeviceState(current, token, undefined, false, true);
  if (usingOwner) await syncProviderOrigin(current, token);
  if(generation===token)await readDeviceComponentConfig(current,token);
  if (generation === token) startWeatherSnapshotPolling();
  if (generation === token) await renderImageLibrary(current, token);
  if (generation === token) document.dispatchEvent(new Event('msp:device-authenticated'));
  if (generation === token) status.textContent = displayRecoveryNotice ?? '主人认证成功，可以管理 Wi-Fi 或传输图片';
}

function publishDashboardRendererState(running:boolean|null,needsApply=dashboardNeedsApply,message?:string,readState?:'idle'|'loading'|'starting'|'unconfirmed'|'ready'|'error'|'disconnected'){
  if(message)dashboardRenderStatusMessage=message;
  if(readState)dashboardRenderReadState=readState;
  else if(running!==null)dashboardRenderReadState='ready';
  document.dispatchEvent(new CustomEvent('msp:dashboard-render-state',{detail:{running,refreshing:dashboardRenderScreenRefreshing,needsApply,message:dashboardRenderStatusMessage,readState:dashboardRenderReadState,busy:dashboardRenderStateReadRunning||dashboardRenderControlBusy}}));
}

function scheduleWeatherSnapshotRead(delayMs = 0, replacePending = false) {
  if (weatherSnapshotReadRunning) {
    if (weatherSnapshotReadClient !== client || weatherSnapshotReadGeneration !== generation ||
        weatherSnapshotReadIp !== weatherProxyIp) weatherSnapshotReadPending = true;
    return;
  }
  if (document.hidden) {
    if (weatherSnapshotPollTimer) {
      window.clearTimeout(weatherSnapshotPollTimer);
      weatherSnapshotPollTimer = 0;
    }
    return;
  }
  if (weatherSnapshotPollTimer) {
    if (!replacePending) return;
    window.clearTimeout(weatherSnapshotPollTimer);
    weatherSnapshotPollTimer = 0;
  }
  if (!authenticated || !client) return;
  weatherSnapshotPollTimer = window.setTimeout(() => {
    weatherSnapshotPollTimer = 0;
    void readWeatherSnapshot();
  }, delayMs);
}

export async function createAiUsageSession(freshTicket=false) {
  const current=client, revision=generation;
  if(!current||!authenticated||!current.isConnected||!weatherProxyIp)throw new Error('AI_DEVICE_NOT_CONNECTED');
  if(!current.reportedFirmwareCapabilities.some(cap=>cap==='ai-gpt-v1'||cap==='ai-v2'||cap==='ai-v3'))throw new Error('AI_FIRMWARE_UNSUPPORTED');
  if(deviceOperationBusy())throw new Error('AI_DEVICE_BUSY');
  aiUsageSessionActive=true;
  let released=false;
  const release=()=>{if(!released){released=true;aiUsageSessionActive=false;scheduleWeatherSnapshotRead(0);}};
  const isCurrent=()=>!released&&client===current&&generation===revision&&authenticated&&current.isConnected;
  try{
    await waitForDeviceStatePoll();
    const ticket=await current.getWeatherHttpTicket(freshTicket);
    if(!isCurrent())throw new Error('AI_CONNECTION_CHANGED');
    return {ip:weatherProxyIp,ticket,isCurrent,release,supportsClaude:current.reportedFirmwareCapabilities.some(cap=>cap==='ai-v2'||cap==='ai-v3'),supportsClaudeSave:current.reportedFirmwareCapabilities.includes('ai-v3')};
  }catch(error){release();throw error;}
}

async function readWeatherSnapshot() {
  // Hidden tabs can be frozen or have their fetch connection culled by the browser.
  // Let an already-started request finish; visibilitychange schedules a fresh read.
  if (document.hidden) return;
  if (weatherSnapshotReadRunning) return;
  const current = client;
  const token = generation;
  if (!current || !authenticated || !current.isConnected) return;
  if (!current.supportsWeatherSnapshotReadback && !current.supportsComponentSnapshotReadback) {
    setWeatherSnapshotReadState('unsupported');
    return;
  }
  if (!weatherProxyIp) {
    if (!hasWeatherSnapshots()) setWeatherSnapshotReadState('error');
    scheduleWeatherSnapshotRead(WEATHER_SNAPSHOT_POLL_MS);
    return;
  }
  if (shouldDeferBackgroundDevicePoll()) {
    scheduleWeatherSnapshotRead(1500);
    return;
  }
  if (deviceOperationBusy() || deviceStatePolling) {
    scheduleWeatherSnapshotRead(1500);
    return;
  }

  const interactionRevision = userInteractionRevision;
  const snapshotIp = weatherProxyIp;
  const readStillCurrent = () => !document.hidden && generation === token && client === current && authenticated &&
    userInteractionRevision === interactionRevision && weatherProxyIp === snapshotIp;
  weatherSnapshotReadRunning = true;
  weatherSnapshotReadClient = current;
  weatherSnapshotReadGeneration = token;
  weatherSnapshotReadIp = snapshotIp;
  if (getWeatherSnapshotReadState() === 'idle' || getWeatherSnapshotReadState() === 'error')
    setWeatherSnapshotReadState('loading');
  const getTicket = async (force: boolean) => {
    if (generation !== token || client !== current || !authenticated) throw new Error('WEATHER_DEVICE_DISCONNECTED');
    if (!force && current.hasReusableWeatherHttpTicket) return current.getWeatherHttpTicket(false);
    weatherSnapshotTicketReadRunning = true;
    try { return await current.getWeatherHttpTicket(force); }
    finally { weatherSnapshotTicketReadRunning = false; }
  };
  const request = async (forceTicket: boolean) => {
    if (!readStillCurrent()) throw new Error('WEATHER_SNAPSHOT_DEFERRED');
    const ticket = await getTicket(forceTicket);
    if (!readStillCurrent()) throw new Error('WEATHER_SNAPSHOT_DEFERRED');
    const componentSnapshot=current.supportsComponentSnapshotReadback;
    return espHttpRequest<unknown>({ip: snapshotIp,
      path: componentSnapshot?'/component-data':'/weather-data', method: 'GET',
      headers: {'X-MSP-Weather-Token': ticket,...(componentSnapshot?{'X-MSP-Component':'1'}:{})},
      timeoutMs: componentSnapshot ? COMPONENT_SNAPSHOT_TIMEOUT_MS : 12000,
      directBrowser: true,
      browserProxy: {path: componentSnapshot?'/device-component-data':'/device-weather-data', method: 'POST', headers: {
        'Content-Type': 'application/json', ...(componentSnapshot?{'X-MSP-Component':'1'}:{'X-MSP-Weather':'1'}),
        'X-MSP-Device-IP': snapshotIp, 'X-MSP-Weather-Token': ticket,
      }, body: '{}'},
    });
  };
  try {
    let response = await request(false);
    if (response.status === 403) response = await request(true);
    if (response.status < 200 || response.status >= 300) throw new Error(`WEATHER_SNAPSHOT_HTTP_${response.status}`);
    const componentSnapshot=current.supportsComponentSnapshotReadback;
    if (componentSnapshot) {
      const snapshots=parseComponentSnapshotResponse(response.data);
      if (readStillCurrent()) publishComponentSnapshot(snapshots);
    } else {
      const snapshots = parseWeatherSnapshotResponse(response.data);
      if (readStillCurrent()) publishWeatherSnapshots(snapshots);
    }
  } catch {
    if (readStillCurrent() && !hasWeatherSnapshots())
      setWeatherSnapshotReadState('error');
  } finally {
    const readAgain = weatherSnapshotReadPending || weatherProxyIp !== snapshotIp;
    weatherSnapshotReadPending = false;
    weatherSnapshotReadRunning = false;
    weatherSnapshotReadClient = null;
    weatherSnapshotReadGeneration = -1;
    weatherSnapshotReadIp = '';
    if (client === current &&
        (client?.supportsWeatherSnapshotReadback || client?.supportsComponentSnapshotReadback) && authenticated) {
      const gmailInitialReadPending=current.supportsComponentSnapshotReadback&&hasPendingGmailUnreadSnapshot();
      const dailyQuoteInitialReadPending=current.supportsComponentSnapshotReadback&&dailyQuoteRefreshPollingStartedAt>0&&
        hasPendingDailyQuoteSnapshot()&&Date.now()-dailyQuoteRefreshPollingStartedAt<WEATHER_SNAPSHOT_ACTIVE_POLL_WINDOW_MS;
      if(!dailyQuoteInitialReadPending)dailyQuoteRefreshPollingStartedAt=0;
      let delay = gmailInitialReadPending||dailyQuoteInitialReadPending ? WEATHER_SNAPSHOT_ACTIVE_POLL_MS :
        current.supportsComponentSnapshotReadback && bambuSnapshotVisible
        ? COMPONENT_SNAPSHOT_BAMBU_POLL_MS : WEATHER_SNAPSHOT_POLL_MS;
      if (hasRefreshingWeatherSnapshots()) {
        if (!weatherSnapshotRefreshPollingStartedAt) weatherSnapshotRefreshPollingStartedAt = Date.now();
        if (Date.now() - weatherSnapshotRefreshPollingStartedAt < WEATHER_SNAPSHOT_ACTIVE_POLL_WINDOW_MS)
          delay = WEATHER_SNAPSHOT_ACTIVE_POLL_MS;
        else weatherSnapshotRefreshPollingStartedAt = 0;
      } else weatherSnapshotRefreshPollingStartedAt = 0;
      scheduleWeatherSnapshotRead(readAgain ? 0 :
        userInteractionRevision !== interactionRevision || shouldDeferBackgroundDevicePoll() ? 1500 : delay);
    } else if (readAgain && authenticated &&
        (client?.supportsWeatherSnapshotReadback || client?.supportsComponentSnapshotReadback)) {
      scheduleWeatherSnapshotRead(0, true);
    }
  }
}

function startWeatherSnapshotPolling() {
  window.clearTimeout(weatherSnapshotPollTimer);
  weatherSnapshotPollTimer = 0;
  weatherSnapshotRefreshPollingStartedAt = 0;
  if (!client?.supportsWeatherSnapshotReadback && !client?.supportsComponentSnapshotReadback) {
    setWeatherSnapshotReadState('unsupported');
    return;
  }
  setWeatherSnapshotReadState('loading');
  scheduleWeatherSnapshotRead();
}

export async function lookupWeatherCity(query: string, signal: AbortSignal, language: 'zh'|'en' = 'zh'): Promise<WeatherCityCandidate[]> {
  const current = client;
  if (!current || !authenticated || !current.isConnected) throw new Error('WEATHER_DEVICE_NOT_CONNECTED');
  const encodedQuery = new TextEncoder().encode(query.trim());
  if (encodedQuery.length < 2 || encodedQuery.length > 240) throw new Error('WEATHER_GEO_QUERY_INVALID');
  if (signal.aborted) throw new DOMException('城市查询已取消', 'AbortError');
  const controller = new AbortController();
  const abort = () => controller.abort();
  const timeout = window.setTimeout(abort, 12000);
  signal.addEventListener('abort', abort, {once: true});
  try {
    const params = new URLSearchParams({location: query.trim(), lang: language, number: '5'});
    const response = await fetch('/api/v1/provider/weather', {
      method: 'POST', cache: 'no-store', credentials: 'same-origin', redirect: 'error',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({path: '/geo/v2/city/lookup', query: params.toString()}),
      signal: controller.signal,
    });
    let data: any = null;
    try { data = await response.json(); } catch { /* handled as provider failure below */ }
    if (signal.aborted) throw new DOMException('城市查询已取消', 'AbortError');
    if (controller.signal.aborted) throw new Error('WEATHER_GEO_TIMEOUT');
    if (!response.ok) throw new Error(`WEATHER_HTTP_${response.status}`);
    if (!data || (data.code !== '200' && data.code !== 200 && data.code !== '404' && data.code !== 404))
      throw new Error('WEATHER_GEO_FAILED');
    if (data.code === '404' || data.code === 404) return [];
    if (!Array.isArray(data.location)) throw new Error('WEATHER_GEO_BAD_RESULT');
    return data.location.slice(0, 5).map((item: any) => {
      const candidate = {name: String(item?.name ?? ''), id: String(item?.id ?? ''),
        adm2: String(item?.adm2 ?? ''), adm1: String(item?.adm1 ?? ''), country: String(item?.country ?? ''),
        lat: Number(item?.lat), lon: Number(item?.lon)};
      if (!candidate.name || !candidate.id || !Number.isFinite(candidate.lat) || !Number.isFinite(candidate.lon))
        throw new Error('WEATHER_GEO_BAD_RESULT');
      return candidate;
    });
  } catch (error) {
    if (error instanceof DOMException && error.name === 'AbortError') throw error;
    if (signal.aborted) throw new DOMException('城市查询已取消', 'AbortError');
    if (controller.signal.aborted) throw new Error('WEATHER_GEO_TIMEOUT');
    throw error;
  } finally {
    window.clearTimeout(timeout);
    signal.removeEventListener('abort', abort);
  }
}

let dashboardRenderKnownRunning:boolean|null=null;
let dashboardRenderStateReadRunning=false;
let dashboardRenderStateReadPending=false;
async function waitForDashboardFirstFrame(current:MoshuipingProvisioner,token:number):Promise<boolean>{
  dashboardRenderReadState='starting';
  publishDashboardRendererState(dashboardRenderKnownRunning,false,'正在发送布局并更新屏幕…','starting');
  const deadline=Date.now()+300000;
  while(Date.now()<deadline&&token===generation&&client===current&&current.isConnected){
    await new Promise<void>(resolve=>window.setTimeout(resolve,2000));
    if(token!==generation||client!==current||!current.isConnected)return false;
    const snapshot=await current.imageLibraryRequest({op:'status'});
    if(snapshot.op!==5)throw new Error('设备状态已切换，屏幕更新结果未确认；请重新读取设备状态。');
    dashboardRenderKnownRunning=typeof snapshot.dashboardRunning==='boolean'?snapshot.dashboardRunning:dashboardRenderKnownRunning;
    dashboardRenderScreenRefreshing=typeof snapshot.dashboardRefreshing==='boolean'
      ?snapshot.dashboardRefreshing
      :dashboardRenderKnownRunning===true&&snapshot.state===3&&snapshot.error===0;
    if(snapshot.state===3&&snapshot.error===0){
      dashboardRenderReadState='ready';
      publishDashboardRendererState(dashboardRenderKnownRunning,false,
        dashboardRenderKnownRunning?'屏幕已更新，后续内容变化时会自动更新。':'屏幕已更新；自动更新当前未开启。','ready');
      return true;
    }
    if(snapshot.state===4){
      dashboardRenderReadState='ready';
      publishDashboardRendererState(dashboardRenderKnownRunning,false,'屏幕更新未成功；可重新开始自动更新。','ready');
      return false;
    }
    publishDashboardRendererState(dashboardRenderKnownRunning,false,'正在更新屏幕…','starting');
  }
  if(token===generation&&client===current){
    dashboardRenderReadState='unconfirmed';
    publishDashboardRendererState(dashboardRenderKnownRunning,false,'暂未确认屏幕更新结果；点击“重新读取状态”再次查询。','unconfirmed');
  }
  return false;
}
function runDashboardRenderStateRead(){
  if(!document.getElementById('dashboard-render-toggle')){dashboardRenderStateReadPending=false;return;}
  const current=client,token=generation;
  if(!current||!authenticated||!current.isConnected){dashboardRenderKnownRunning=null;dashboardRenderScreenRefreshing=null;publishDashboardRendererState(null,dashboardNeedsApply,'未连接设备；连接并认证后会读取屏幕状态。','disconnected');return;}
  if(!current.supportsDashboardRendererControl){dashboardRenderKnownRunning=null;dashboardRenderScreenRefreshing=null;publishDashboardRendererState(null,dashboardNeedsApply,'当前固件不支持读取屏幕状态。','error');return;}
  if(deviceOperationBusy()||deviceStatePolling||dashboardRenderStateReadRunning||dashboardRenderControlBusy){dashboardRenderStateReadPending=true;return;}
  dashboardRenderStateReadPending=false;
  dashboardRenderStateReadRunning=true;
  publishDashboardRendererState(null,dashboardNeedsApply,'正在读取屏幕状态…','loading');
  void current.imageLibraryRequest({op:'status'}).then(snapshot=>{
    if(token!==generation||client!==current)return;
    dashboardRenderKnownRunning=typeof snapshot.dashboardRunning==='boolean'?snapshot.dashboardRunning:null;
    dashboardRenderScreenRefreshing=typeof snapshot.dashboardRefreshing==='boolean'
      ?snapshot.dashboardRefreshing
      :snapshot.dashboardRunning===true&&snapshot.op===5&&snapshot.state===3&&snapshot.error===0;
    if(dashboardConfigPauseDeviceId&&dashboardConfigPauseDeviceId!==activeHardwareMac.toUpperCase()){
      dashboardConfigPauseDeviceId='';dashboardConfigPauseMessage='';dashboardNeedsApply=false;
    }
    const configPauseMessage=dashboardConfigPauseDeviceId===activeHardwareMac.toUpperCase()?dashboardConfigPauseMessage:'';
    const message=dashboardRenderKnownRunning===false&&configPauseMessage
      ?`${configPauseMessage}${dashboardRenderScreenRefreshing===true?' 当前屏幕事务完成后停止。':''}`
      :dashboardRenderKnownRunning===true&&configPauseMessage
        ?`检测到组件配置变更，但设备仍报告自动更新已开启；${configPauseMessage}`
      :dashboardRenderKnownRunning===true
      ?'自动更新已开启；屏幕会按计划更新。'
      :dashboardRenderKnownRunning===false&&dashboardRenderScreenRefreshing===true
        ?'自动更新已停止，正在完成当前这次更新。'
        :dashboardRenderKnownRunning===false?'自动更新已停止。':'设备未返回自动更新状态。';
    publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply,message,'ready');
  }).catch(error=>{if(token===generation&&client===current){
    dashboardRenderKnownRunning=null;dashboardRenderScreenRefreshing=null;
    const detail=error instanceof Error?error.message:'';
    const message=/GATT operation already in progress/i.test(detail)
      ?'蓝牙正忙，暂时没读到设备状态。稍后重试。'
      :'暂时无法读取设备状态。确认蓝牙连接后重试。';
    publishDashboardRendererState(null,dashboardNeedsApply,message,'error');
  }}).finally(()=>{
    dashboardRenderStateReadRunning=false;
    publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply,undefined,dashboardRenderReadState);
    resumeDashboardRenderStateRead();
  });
}
function resumeDashboardRenderStateRead(){
  if(dashboardRenderStateReadPending&&!dashboardRenderStateReadRunning&&!deviceOperationBusy()&&!deviceStatePolling&&!dashboardRenderControlBusy)
    runDashboardRenderStateRead();
}
document.addEventListener('msp:dashboard-render-state-read',runDashboardRenderStateRead);
document.addEventListener('msp:busy',resumeDashboardRenderStateRead);
document.addEventListener('msp:device-state-poll-idle',resumeDashboardRenderStateRead);
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    window.clearTimeout(weatherSnapshotPollTimer);
    weatherSnapshotPollTimer = 0;
    return;
  }
  if (client?.supportsWeatherSnapshotReadback || client?.supportsComponentSnapshotReadback)
    scheduleWeatherSnapshotRead(0, true);
});

function scheduleReconnect() {
  if (reconnectTimer || !maintainConnection || !supported || !rememberedDevices.length || client || rememberedPicker.value === '') return;
  const delay = reconnectDelay(reconnectAttempt++);
  updateBluetoothState('已绑定 · 自动重连中');
  if (!lastConnectionFailure) status.textContent = '蓝牙自动重连中；Wi-Fi 设置不会改变';
  reconnectTimer = window.setTimeout(() => {
    reconnectTimer = 0;
    if (!maintainConnection || client) return;
    if (deviceOperationBusy()) { scheduleReconnect(); return; }
    void connectDevice(true, true);
  }, delay);
}

async function renderDeviceState(current: MoshuipingProvisioner, token: number,
                                 response?: ReturnType<typeof parseDeviceState>, background = false,
                                 suppressSnapshotRefresh = false) {
  if (!current.supportsDeviceState) {
    weatherProxyIp = '';
    element('dock-network').dataset.connected = 'false';
    element('dock-network').dataset.configured = 'unknown';
    element('dock-network').dataset.ipv4 = '';
    element('dock-network').textContent = '此固件没有网络状态接口，请升级到 0.3.0';
    publishDisplayState(null, current, null);
    return;
  }
  const state = response ?? await current.readDeviceState();
  if (generation !== token || client !== current) return;
  // A poll may already be in flight when the user starts editing or navigates.
  // Discard that response; the next passive poll will refresh it after idle.
  if (background && shouldDeferBackgroundDevicePoll()) return;
  publishDisplayState(state.display, current, state.selectedWorkMode);
  const wifi = state.wifi;
  const previousWeatherProxyIp = weatherProxyIp;
  weatherProxyIp = wifi.connected ? wifi.ipv4 : '';
  if(authenticated&&weatherProxyIp&&weatherProxyIp!==previousWeatherProxyIp&&componentConfigGeneration===generation)
    void readDeviceComponentConfig(current,generation);
  if (!suppressSnapshotRefresh && authenticated && weatherProxyIp && weatherProxyIp !== previousWeatherProxyIp && (current.supportsWeatherSnapshotReadback || current.supportsComponentSnapshotReadback))
    scheduleWeatherSnapshotRead(0, true);
  element('dock-network').dataset.hardwareId = state.deviceId;
  element('dock-network').dataset.ipv4 = wifi.connected ? wifi.ipv4 : '';
  element('dock-network').textContent = wifi.connected
    ? `已连接 Wi-Fi：${wifi.ssid} · IP：${wifi.ipv4 || '正在获取'} · 信号：${wifi.rssi ?? '未知'} dBm`
    : wifi.configured ? `已配置 Wi-Fi：${wifi.ssid}，当前未联网，设备会自动重连` : '底座尚未配置 Wi-Fi';
  element('dock-network').dataset.connected = String(wifi.connected);
  element('dock-network').dataset.configured = String(wifi.configured);
  try {
    const device = rememberedDevices.find(device => device.id === localStorage.getItem(LAST_DEVICE_KEY));
    localStorage.setItem(BINDING_KEY, JSON.stringify({version: 1, deviceId: device?.id ?? localStorage.getItem(LAST_DEVICE_KEY),
      name: device?.name ?? '', hardwareId: state.deviceId}));
  } catch { /* Binding metadata is optional and contains no authentication secrets. */ }
}

function displayDetectionMessage(display: ReturnType<typeof parseDeviceState>['display'], supported: boolean) {
  if (display?.probeError === 'display-busy') return 'BUSY 状态暂时不可读取，稍后自动更新。';
  if (display?.probeError) return '读取 ESP 屏幕状态失败；请重连底座。';
  if (!supported) return '当前固件不支持屏幕连接状态；请更新固件。';
  if (!display?.checked) return '正在读取 ESP 中的屏幕状态…';
  if (display.presenceMethod === 'assumed-online') return '在线（固件暂按在线处理；未检测物理插拔）';
  if (display.presenceMethod !== 'busy-electrical-heuristic') {
    return display.online ? 'ESP 回报屏幕在线' : 'ESP 回报屏幕未在线';
  }
  return display.present && display.busyDetected
    ? 'BUSY 有稳定电平 · 推定屏幕在座（深睡期间不保证）'
    : 'BUSY 未呈现稳定响应 · 可能离座或控制器深睡';
}

function publishDisplayState(display: ReturnType<typeof parseDeviceState>['display'], current: MoshuipingProvisioner | null,
                             selectedWorkMode: ReturnType<typeof parseDeviceState>['selectedWorkMode'] = null) {
  deviceProfileKnown = true;
  const reported = display?.checked && display.present &&
    (display.profile === 'epd037-e6' || display.profile === 'gdey075t7-gray4') ? display.profile : null;
  const selected = display?.selectedProfile ?? null;
  const legacyProfile = !display && current && !current.supportsDisplayDetection ? current.activeDisplayProfile : null;
  deviceScreenOnline = display
    ? (display.online ?? (!!display.checked && !!display.present && !!display.busyDetected))
    : !!legacyProfile;
  deviceBusyDetected = !!display?.busyDetected;
  deviceProfileId = reported ?? (deviceScreenOnline ? selected : null) ?? legacyProfile;
  deviceProfileSource = reported ? display?.source ?? 'unknown' : deviceProfileId ? 'manual-selection' : (legacyProfile ? 'firmware-config' : 'unknown');
  document.dispatchEvent(new CustomEvent('msp:display-profile', {detail: {
    id: deviceProfileId,
    source: deviceProfileSource,
    checked: !!display?.checked,
    present: !!display?.present,
    online: deviceScreenOnline,
    busyDetected: deviceBusyDetected,
    presenceMethod: display?.presenceMethod ?? 'unknown',
    uploadSupported: deviceProfileId ? !!current?.canUploadImageProfile(deviceProfileId) : false,
    refreshSupported: deviceProfileId ? !!current?.canRefreshProfile(deviceProfileId) : false,
  }}));
  document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
    checked: !!display?.checked,
    present: !!display?.present,
    busyDetected: deviceBusyDetected,
    online: deviceScreenOnline,
    profile: deviceProfileId,
    selectedProfile: selected,
    presenceMethod: display?.presenceMethod ?? 'unknown',
    source: deviceProfileSource,
    supported: !!current?.supportsDisplayDetection,
    manualSelectionSupported: !!current?.supportsManualDisplayProfile,
    firmwareVersion: current?.reportedFirmwareVersion ?? null,
    firmwareCapabilities: current?.reportedFirmwareCapabilities ?? [],
    selectedWorkMode,
    selectedWorkModePersistenceSupported: !!current?.supportsSelectedWorkModePersistence,
    probeError: display?.probeError ?? null,
    message: displayDetectionMessage(display, !!current?.supportsDisplayDetection),
  }}));
}

async function refreshDeviceState() {
  // Device-state reads repeat every three seconds. Defer them during active form
  // interaction and on editing routes so background reads cannot rewrite form
  // values, interrupt input focus, lock controls, or disturb the crop UI.
  if (!client || !authenticated || deviceOperationBusy() || deviceStatePolling || dashboardRenderStateReadRunning || deviceStatePollingPaused || shouldDeferBackgroundDevicePoll() || isImageEditorActive() || !client.supportsDeviceState) return;
  const current = client;
  const token = generation;
  deviceStatePolling = true;
  const pollWaiter = new Promise<void>(resolve => { finishDeviceStatePoll = resolve; });
  deviceStatePollWaiter = pollWaiter;
  try { await renderDeviceState(current, token, undefined, true); }
  catch {
    if (generation === token) {
      await close();
      element('dock-network').textContent = '网络状态通信中断，正在恢复蓝牙连接；此状态不代表 Wi-Fi 已断开';
    }
  } finally {
    if (deviceStatePollWaiter === pollWaiter) finishBackgroundDeviceStatePoll();
  }
}

async function requestDisplayDetection() {
  if (deviceStatePolling) await waitForDeviceStatePoll();
  if (!client || !authenticated) {
    document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
      checked: false, present: false, online: false, busyDetected: false, profile: null, source: 'unknown', supported: false,
      message: '请先连接并认证底座，再读取 ESP 屏幕状态。',
    }}));
    return;
  }
  if (deviceOperationBusy()) {
    document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
      checked: !!deviceProfileId, present: !!deviceProfileId, online: deviceScreenOnline, busyDetected: deviceBusyDetected, profile: deviceProfileId, source: deviceProfileSource,
      selectedProfile: null, supported: client.supportsDisplayDetection,
      manualSelectionSupported: client.supportsManualDisplayProfile, message: '设备正在处理其他操作，请稍后读取状态。',
    }}));
    return;
  }
  if (!client.supportsDisplayDetection) {
    deviceProfileId = null;
    deviceScreenOnline = false;
    deviceBusyDetected = false;
    deviceProfileSource = 'unknown';
    document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
      checked: false, present: false, online: false, busyDetected: false, profile: null, source: 'unknown', supported: false,
      message: '当前固件不支持屏幕状态，请更新到 0.5.21。',
    }}));
    return;
  }
  const current = client;
  const token = generation;
  deviceProfileId = null;
  deviceScreenOnline = false;
  deviceBusyDetected = false;
  deviceProfileSource = 'unknown';
  busy = true;
  document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
    checked: false, present: false, online: false, busyDetected: false, profile: null, source: 'unknown',
    supported: true, manualSelectionSupported: current.supportsManualDisplayProfile,
    message: '正在读取 ESP 中的屏幕连接状态…',
  }}));
  updateButtons();
  try {
    const state = await current.readDeviceState();
    if (generation !== token || client !== current) return;
    await renderDeviceState(current, token, state);
    if (generation === token && client === current) status.textContent = displayDetectionMessage(state.display, current.supportsDisplayDetection);
  } catch (error) {
    if (generation !== token || client !== current) return;
    const message = error instanceof Error && error.message === 'DISPLAY_DETECTION_UNSUPPORTED'
      ? '当前固件不支持屏幕状态，请更新到 0.5.21。'
      : `读取屏幕状态通信中断：${error instanceof Error ? error.message.slice(0, 100) : '未知错误'}。`;
    await close();
    document.dispatchEvent(new CustomEvent('msp:screen-detection-state', {detail: {
      checked: false, present: false, online: false, busyDetected: false, profile: null, source: 'unknown', supported: false, message,
    }}));
    status.textContent = message;
  } finally {
    if (generation === token) { busy = false; updateButtons(); }
  }
}

document.addEventListener('msp:detect-display-request', () => void requestDisplayDetection());

async function requestDisplayProfileSelection(profile: DisplayProfileId | null) {
  if (deviceStatePolling) await waitForDeviceStatePoll();
  const current = client;
  const token = generation;
  const fail = (message: string) => document.dispatchEvent(new CustomEvent('msp:display-profile-save-failed', {detail: {message}}));
  if (!current || !authenticated || !current.supportsManualDisplayProfile) {
    fail('请先连接并认证支持屏型保存的底座。');
    return;
  }
  if (deviceOperationBusy()) {
    fail('设备正在处理其他操作，稍后再保存屏型。');
    return;
  }
  busy = true;
  updateButtons();
  try {
    const state = await current.setDisplayProfile(profile);
    if (generation !== token || client !== current) return;
    await renderDeviceState(current, token, state);
    status.textContent = '屏幕型号已保存在 ESP。';
  } catch (error) {
    if (generation === token && client === current) {
      fail(error instanceof Error ? `屏型保存失败：${error.message}` : '屏型保存失败，请重试。');
    }
  } finally {
    if (generation === token) { busy = false; updateButtons(); }
  }
}

async function requestWorkModeSelection(mode: 'photos' | 'dashboard') {
  if (deviceStatePolling) await waitForDeviceStatePoll();
  const current = client;
  const token = generation;
  const fail = (message: string) => document.dispatchEvent(new CustomEvent('msp:work-mode-save-failed', {detail: {message}}));
  if (!current || !authenticated || !current.supportsSelectedWorkModePersistence) {
    fail('当前固件不支持保存工作模式到 ESP；请先升级固件。');
    return;
  }
  if (deviceOperationBusy()) {
    fail('设备正在处理其他操作，稍后再切换工作模式。');
    return;
  }
  busy = true;
  updateButtons();
  try {
    const state = await current.setWorkMode(mode);
    if (generation !== token || client !== current) return;
    await renderDeviceState(current, token, state);
    dashboardRenderKnownRunning=false;
    dashboardRenderScreenRefreshing=false;
    dashboardNeedsApply=true;
    dashboardRenderReadState='ready';
    publishDashboardRendererState(false,true,mode==='photos'
      ?'已切换到静态图片模式；仪表盘自动更新已停止。'
      :'已切换到仪表盘模式；发送布局后开始自动更新。','ready');
    status.textContent = `工作模式选择“${mode === 'dashboard' ? '仪表盘' : '静态图片'}”已保存到 ESP；本次操作没有启动内容或刷新屏幕。`;
  } catch (error) {
    if (generation === token && client === current) {
      fail(error instanceof Error ? `工作模式保存失败：${error.message}` : '工作模式保存失败，请重试。');
    }
  } finally {
    if (generation === token) { busy = false; updateButtons(); }
  }
}

async function requestSocks5ProxyConfig() {
  if (deviceStatePolling) await waitForDeviceStatePoll();
  const current=client, token=generation;
  const publish=(message:string,config?:Awaited<ReturnType<MoshuipingProvisioner['readSocks5Proxy']>>)=>
    document.dispatchEvent(new CustomEvent('msp:socks5-config-state',{detail:{message,...(config?{config}:{})}}));
  if(!current||!authenticated||!current.supportsSocks5Proxy){
    publish('请先连接并认证支持 SOCKS5 配置的 ESP。');return;
  }
  if(deviceOperationBusy()){publish('设备正在处理其他操作，请稍后读取。');return;}
  busy=true;updateButtons();
  try{
    const config=await current.readSocks5Proxy();
    if(generation!==token||client!==current)return;
    publish('已读取 ESP 中的 SOCKS5 设置。',config);
  }catch(error){
    if(generation===token&&client===current)
      publish(`读取代理设置失败：${error instanceof Error?error.message:'通信错误'}`);
  }finally{if(generation===token){busy=false;updateButtons();}}
}

async function requestSocks5ProxyProbe(value:{enabled:boolean;host:string;port:number;username:string;password:string;clearPassword:boolean;draftRevision:number}){
  const current=client,token=generation,draftRevision=value.draftRevision;
  const publish=(success:boolean,message:string)=>document.dispatchEvent(new CustomEvent('msp:socks5-probe-complete',
    {detail:{draftRevision,success,message}}));
  if(!current||!authenticated||!current.supportsSocks5Proxy){publish(false,'请先连接并认证支持 SOCKS5 探测的 ESP。');return;}
  if(deviceOperationBusy()){publish(false,'设备正在处理其他操作，请稍后探测。');return;}
  busy=true;updateButtons();
  let succeeded=false,message='';
  try{
    let result=await current.startSocks5ProxyProbe({...value,password:value.password||undefined});
    const deadline=Date.now()+26000;
    while(result.state==='queued'||result.state==='running'){
      if(generation!==token||client!==current)throw new Error('设备连接已变化；探测任务会在设备端自行结束。');
      if(Date.now()>=deadline)throw new Error('探测等待超时，不能保存；请重连后查看探测状态。');
      await new Promise<void>(resolve=>window.setTimeout(resolve,1000));
      result=await current.readSocks5ProxyProbe(result.requestId);
    }
    if(result.state!=='succeeded'){
      const messages:Record<string,string>={
        'proxy-unreachable':'无法连接 SOCKS5 地址或端口。',
        'authentication-required':'代理要求用户名和密码，请补全账户信息。',
        'authentication-rejected':'代理拒绝该账户或密码。',
        'socks-protocol-error':'SOCKS5 握手失败，请检查服务端协议和端口。',
        'probe-busy':'设备当前有其他 SOCKS5 握手，请稍后重试。',
        'scheduler-busy':'网络请求队列繁忙，请稍后重试。',
        'wifi-disconnected':'设备 Wi-Fi 未连接，无法探测。',
        'job-deadline-exceeded':'探测超时，请检查代理服务。',
        'probe-result-expired':'探测结果已过期，请重新探测。',
      };
      throw new Error(messages[result.error??'']??`探测失败${result.error?`：${result.error}`:''}，不能保存。`);
    }
    succeeded=true;message='SOCKS5 连通和认证通过；可以保存。';
  }catch(error){
    message=error instanceof Error?error.message:'SOCKS5 探测失败，不能保存。';
  }finally{
    if(generation===token){busy=false;updateButtons();}
  }
  publish(succeeded,message);
}

async function requestSocks5ProxySave(value:{enabled:boolean;host:string;port:number;username:string;password:string;clearPassword:boolean}){
  if(deviceStatePolling)await waitForDeviceStatePoll();
  const current=client,token=generation;
  const fail=(message:string)=>document.dispatchEvent(new CustomEvent('msp:socks5-config-save-failed',{detail:{message}}));
  if(!current||!authenticated||!current.supportsSocks5Proxy){fail('请先连接并认证支持 SOCKS5 配置的 ESP。');return;}
  if(deviceOperationBusy()){fail('设备正在处理其他操作，请稍后保存。');return;}
  busy=true;updateButtons();
  try{
    const config=await current.saveSocks5Proxy(value);
    if(generation!==token||client!==current)return;
    document.dispatchEvent(new CustomEvent('msp:socks5-config-save-complete',{detail:{config}}));
    status.textContent='SOCKS5 设置已保存到 ESP；新建的公网 TCP 连接将使用当前设置。';
  }catch(error){
    if(generation===token&&client===current)
      fail(`代理设置保存失败：${error instanceof Error?error.message:'通信错误'}`);
  }finally{if(generation===token){busy=false;updateButtons();}}
}

document.addEventListener('msp:socks5-config-read-request',()=>void requestSocks5ProxyConfig());
document.addEventListener('msp:socks5-probe-request',event=>{
  const value=(event as CustomEvent<{enabled:boolean;host:string;port:number;username:string;password:string;clearPassword:boolean;draftRevision:number}>).detail;
  if(value)void requestSocks5ProxyProbe(value);
});
document.addEventListener('msp:socks5-config-save-request',event=>{
  const value=(event as CustomEvent<{enabled:boolean;host:string;port:number;username:string;password:string;clearPassword:boolean}>).detail;
  if(value)void requestSocks5ProxySave(value);
});

document.addEventListener('msp:set-display-profile', ((event: CustomEvent<{profile: DisplayProfileId | null}>) => {
  void requestDisplayProfileSelection(event.detail?.profile ?? null);
}) as EventListener);

document.addEventListener('msp:set-work-mode', ((event: CustomEvent<{mode: 'photos' | 'dashboard'}>) => {
  const mode = event.detail?.mode;
  if (mode === 'photos' || mode === 'dashboard') void requestWorkModeSelection(mode);
}) as EventListener);

async function bindCurrentBrowser(current: MoshuipingProvisioner, token: number) {
  if (generation !== token || !enrollmentReady) return;
  try {
    if (forceFactory) forgetOwner(localStorage, activeDeviceId);
    const owner = prepareOwner(localStorage, activeDeviceId);
    const baseline = (await current.ownerRequest({op: 'status'})).generation;
    await current.ownerRequest({op: 'claim', username: owner.username, password: owner.password});
    forceFactory = false;
    enrollmentReady = false;
    status.textContent = '主人绑定已提交，正在重新连接设备';
    updateBluetoothState('绑定已提交 · 正在连接');
    const deadline = Date.now() + 20000;
    while (generation === token && Date.now() < deadline) {
      await new Promise(resolve => setTimeout(resolve, 500));
      if (generation !== token) break;
      const state = await current.ownerRequest({op: 'status'});
      if (state.error) throw new Error('OWNER_STORAGE');
      if (state.pending && state.generation > baseline) {
        await new Promise(resolve => setTimeout(resolve, 1500));
        break;
      }
    }
    if (generation === token) {
      await close();
      updateBluetoothState('已绑定 · 正在恢复连接…');
    }
  } catch {
    if (generation === token) {
      await close();
      updateBluetoothState('绑定未确认 · 正在用本机凭据重试');
      status.textContent = '绑定结果未确认，页面会保留本机凭据并自动尝试恢复';
    }
  }
}

if (windowsTest || productUI) {
  element('pairing-inputs').hidden = true;
  authenticate.hidden = true;
  element('browser-hint').textContent = '选择底座后页面自动验证配对身份。iPhone 普通浏览器不支持此蓝牙入口。';
  status.textContent = '正在检查设备状态';
}

async function refreshRememberedDevices() {
  restoreFailure = '';
  restoredDeviceCount = 0;
  if (!supported) return;
  if (!hasBluetoothDeviceRestore) {
    const message = '当前浏览器未提供自动恢复蓝牙设备接口。';
    element('browser-hint').textContent = message;
    updateBluetoothState(localOwnerForLastDevice()
      ? '已绑定 · 当前浏览器不支持自动恢复连接'
      : '尚未绑定 · 搜索设备即可开始');
    updateButtons();
    return;
  }
  try {
    let lastId = '';
    try { lastId = localStorage.getItem(LAST_DEVICE_KEY) ?? ''; } catch { /* Optional preference. */ }
    const grantedDevices = await navigator.bluetooth.getDevices();
    restoredDeviceCount = grantedDevices.length;
    rememberedDevices = grantedDevices.filter(device => device.name?.startsWith('MSP_') || device.id === lastId);
    rememberedPicker.replaceChildren(...rememberedDevices.map((device, index) =>
      new Option(device.name ?? `墨水屏底座 ${index + 1}`, String(index))));
    const preferred = chooseRememberedDevice(rememberedDevices, lastId);
    rememberedPicker.value = preferred >= 0 ? String(preferred) : '';
    rememberedActions.hidden = true;
    if (rememberedDevices.length) {
      element('browser-hint').textContent = '此浏览器已授权底座。页面打开时持续尝试重连，每次重新认证；首次使用其他底座时点“搜索新底座”。';
    }
  } catch (error) {
    restoreFailure = error instanceof Error ? error.name : 'UnknownError';
    rememberedDevices = [];
    rememberedActions.hidden = true;
  }
  updateButtons();
}

async function initializeBluetooth() {
  await refreshRememberedDevices();
  if (rememberedDevices.length === 0) {
    updateBluetoothState(localOwnerForLastDevice()
      ? hasBluetoothDeviceRestore
        ? restoreFailure
          ? `已绑定 · 浏览器授权读取失败（${restoreFailure}）`
          : '已绑定 · 缺少此网页的底座蓝牙授权'
        : '已绑定 · 当前浏览器不支持自动恢复连接'
      : '尚未绑定 · 搜索设备即可开始');
    updateButtons();
    if (localOwnerForLastDevice() && hasBluetoothDeviceRestore) {
      status.textContent = restoreFailure
        ? '浏览器读取授权时发生错误，页面将自动重试。'
        : `浏览器返回 ${restoredDeviceCount} 台已授权设备，未找到本底座。主人凭据仍保留；这不是设备离线，自动重试不能生成浏览器授权。`;
    }
    if (restoreFailure && localOwnerForLastDevice() && hasBluetoothDeviceRestore && maintainConnection && !reconnectTimer) {
      reconnectTimer = window.setTimeout(() => {
        reconnectTimer = 0;
        if (maintainConnection && !client && !deviceOperationBusy()) void initializeBluetooth();
      }, reconnectDelay(reconnectAttempt++));
    }
    return;
  }

  let lastDeviceId = '';
  try { lastDeviceId = localStorage.getItem(LAST_DEVICE_KEY) ?? ''; } catch { /* Storage may be disabled. */ }
  const targetIndex = chooseRememberedDevice(rememberedDevices, lastDeviceId);
  if (targetIndex < 0) {
    status.textContent = `此网页已授权 ${rememberedDevices.length} 台底座，请选择要连接的设备`;
    return;
  }

  rememberedPicker.value = String(targetIndex);
  status.textContent = '发现上次使用的已授权底座，正在自动连接…';
  updateBluetoothState(localOwnerForLastDevice() ? '已绑定 · 正在连接设备…' : '正在连接设备…');
  await connectDevice(true, true);
}

element<HTMLInputElement>('pairing-file').addEventListener('change', async (event) => {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  if (!file) return;
  try {
    if (file.size > 2048) throw new Error();
    const payload = JSON.parse(await file.text());
    if (payload.version !== 1 || payload.security !== 2 || payload.transport !== 'ble' ||
        typeof payload.username !== 'string' || typeof payload.pop !== 'string' ||
        !payload.username || !payload.pop || payload.username.length > 64 || payload.pop.length > 128) throw new Error();
    username.value = payload.username;
    pairPassword.value = payload.pop;
    status.textContent = '配对材料已导入本页内存，请选择底座';
  } catch { status.textContent = '配对文件无效，请选择该底座的 pairing.json'; }
  finally { input.value = ''; }
});

const supported = window.isSecureContext && !!navigator.bluetooth && !!crypto.subtle;
const hasBluetoothDeviceRestore = !!navigator.bluetooth &&
  typeof (navigator.bluetooth as unknown as {getDevices?: unknown}).getDevices === 'function';
const isIOS = /iPhone|iPad|iPod/.test(navigator.userAgent) ||
  (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1);
element('compatibility').textContent = supported
  ? hasBluetoothDeviceRestore
    ? '浏览器支持蓝牙搜索和已授权设备恢复。首次使用请允许蓝牙权限，并打开系统蓝牙。'
    : '浏览器支持蓝牙搜索，但未提供刷新后自动恢复设备的接口。'
  : isIOS
    ? 'iPhone／iPad 普通浏览器不支持网页蓝牙。本页可测试界面和网络提示；实际蓝牙配网需使用原生 App 或后续微信小程序，HTTPS 也无法解除此限制。'
    : !window.isSecureContext
      ? '当前为普通 HTTP 页面，可预览；蓝牙搜索需要支持的浏览器与可信 HTTPS，或电脑本机 localhost。'
      : '当前浏览器不支持网页蓝牙，请使用桌面 Chrome／Edge 或 Android Chrome。';

function detectPhoneNetwork() {
  const connection = (navigator as Navigator & {connection?: {type?: string}}).connection;
  element('phone-network').textContent = describePhoneNetwork(navigator.onLine, connection?.type);
}
let networkCheckCount = 0;
element('detect-network').addEventListener('click', async () => {
  const button = element<HTMLButtonElement>('detect-network');
  if (button.disabled) return;
  const checkNumber = ++networkCheckCount;
  button.disabled = true;
  button.textContent = '正在检测…';
  element('network-check-result').textContent = `第 ${checkNumber} 次检测：正在连接本地页面服务…`;
  element('network-check-details').textContent = '';
  detectPhoneNetwork();
  const controller = new AbortController();
  const timeout = window.setTimeout(() => controller.abort(), 4000);
  let reachable = false;
  const started = performance.now();
  try {
    const response = await fetch(`/health?check=${Date.now()}`, {
      cache: 'no-store', signal: controller.signal,
    });
    if (!response.ok) throw new Error('LOCAL_SERVICE_UNREACHABLE');
    const result = await response.json();
    reachable = result.status === 'ok' && result.mode === 'static-preview';
  } catch {
    reachable = false;
  } finally {
    window.clearTimeout(timeout);
    detectPhoneNetwork();
    const time = new Date().toLocaleTimeString('zh-CN', {hour12: false});
    const elapsed = Math.round(performance.now() - started);
    element('network-check-result').textContent = reachable
      ? `第 ${checkNumber} 次检测完成 · ${time}：本地页面服务可达（${elapsed} ms）`
      : `第 ${checkNumber} 次检测完成 · ${time}：本地页面服务连接失败或超时，请检查网络后重试`;
    element('network-check-details').textContent =
      'Wi-Fi 名称：当前浏览器无法读取。此检测不搜索附近热点，也不验证互联网；扫描热点需先连接并认证下方 ESP32 底座。';
    button.disabled = false;
    button.textContent = '重新检测网络连接';
  }
});
window.addEventListener('online', detectPhoneNetwork);
window.addEventListener('offline', detectPhoneNetwork);
detectPhoneNetwork();

function scheduleLibraryPoll() {
  window.clearTimeout(libraryPollTimer);
  libraryPollTimer = window.setTimeout(() => {
    libraryPollTimer = 0;
    if (!authenticated || !client) return;
    // Library-status reads are background work. Keep them off provisioning
    // routes so their foreground busy lock cannot flash the Wi-Fi controls.
    if (deviceOperationBusy() || deviceStatePolling || deviceStatePollingPaused ||
        shouldDeferBackgroundDevicePoll() || isImageEditorActive()) {
      scheduleLibraryPoll();
      return;
    }
    void refreshImageLibrary();
  }, 2000);
}

async function renderImageLibrary(current: MoshuipingProvisioner, token: number) {
  if (!current.supportsImageLibrary) {
    setTextIfChanged(element('library-status'), '设备固件尚不支持图片管理，需要升级到0.5.0');
    return;
  }
  const snapshot = await current.readImageLibrary();
  if (token !== generation || client !== current) return;
  publishLibrary(snapshot);
  if (interruptedDisplay) {
    const recovery = recoverDisplayOperation(interruptedDisplay, snapshot);
    if (recovery) {
      displayRecoveryNotice = recovery.message;
      status.textContent = displayRecoveryNotice;
      if (!recovery.pending) interruptedDisplay = null;
    }
  }
  const summary=displaySummary(snapshot), hardware=element('dock-network').dataset.hardwareId ?? '';
  if(productUI && summary.status==='confirmed' && summary.id &&
      snapshot.items.some((item: LibraryItem) => item.id === summary.id)) {
    const cached=hardware?await readPreview(hardware,summary.id,summary.name):null;
    if(!cached) {
      if(!hardware || !snapshot.preview) {
        document.dispatchEvent(new CustomEvent('msp:preview-error',{detail:{hardwareId:hardware,id:summary.id,
          message:!hardware?'无法读取设备图片预览：设备身份未就绪，请重新连接。':'固件未开放设备图片预览，请从图片库重新读取。'}}));
      } else {
        try {
          const png=await current.readImagePreview(summary.id);
          if(token===generation && client===current) {
            await savePreview(hardware,summary.id,summary.name,png);
            document.dispatchEvent(new CustomEvent('msp:preview-saved',{detail:{hardwareId:hardware,id:summary.id,name:summary.name,png}}));
          }
        } catch(error) {
          if(token===generation && client===current) document.dispatchEvent(new CustomEvent('msp:preview-error',{detail:{hardwareId:hardware,id:summary.id,
            message:(error as Error).message||'设备图片预览读取失败，请重新连接后重试。'}}));
        }
      }
    }
  }
  if(token!==generation || client!==current) return;
  libraryKnown = true;
  libraryCount = snapshot.count;
  libraryBusy = [1, 2, 5].includes(snapshot.state);
  const frameDataBytes = snapshot.items.reduce((total: number, item: {bytes: number}) => total + item.bytes, 0);
  const libraryCountElement = element('library-count');
  setTextIfChanged(libraryCountElement, `${snapshot.count}/${IMAGE_CAPACITY} 张 · 帧数据 ${frameDataBytes.toLocaleString()} B`);
  libraryCountElement.title = '所有屏型共用 20 张图片容量（固件当前有 21 个物理槽）；此处是帧数据总字节数，不是剩余 Flash 空间。';
  const libraryStatus = snapshot.state === 5
    ? '底座正在刷新屏幕，通常约30秒，请等待设备确认完成。'
    : snapshot.state === 2 ? '底座正在保存或删除图片…'
    : snapshot.state === 4 ? libraryError(snapshot.error)
    : snapshot.state === 3 && snapshot.op === 3 ? `屏幕刷新完成，用时 ${(snapshot.totalMs / 1000).toFixed(1)} 秒。`
    : snapshot.count >= IMAGE_CAPACITY ? '已存满20张，请先删除不需要的图片再上传。'
    : snapshot.count ? '图片保存在底座内。删除存储图片不会清除屏幕上已显示的画面。' : '图片库为空，可上传图片。';
  setTextIfChanged(element('library-status'), libraryStatus);
  const list = element<HTMLUListElement>('library-list');
  const itemSignature = JSON.stringify(snapshot.items.map((item: LibraryItem) => [item.id, item.name, item.bytes, item.width ?? null,
    item.height ?? null, item.format ?? null, item.profile ?? null]));
  if (list.dataset.itemsSignature !== itemSignature) {
    list.dataset.itemsSignature = itemSignature;
    list.replaceChildren(...snapshot.items.map((item: LibraryItem) => {
    const row = document.createElement('li');
    row.dataset.imageId = String(item.id);
    row.dataset.imageBytes = String(item.bytes);
    row.dataset.imageProfile = item.profile ?? '';
    const label = document.createElement('p');
    label.dataset.imageName = item.name;
    label.textContent = item.name;
    const format = document.createElement('p');
    format.dataset.imageFormat = 'true';
    format.className = 'hint';
    const actions = document.createElement('div');
    actions.className = 'actions';
    const show = document.createElement('button');
    show.type = 'button'; show.dataset.imageShow = 'true';
    show.textContent = summary.status === 'confirmed' && summary.id === item.id ? '再次刷新' : '刷新到屏幕';
    if (summary.status === 'confirmed' && summary.id === item.id) label.textContent += ' · 当前屏幕图片';
    show.addEventListener('click', () => void manageStoredImage('show', item.id, item.name));
    const remove = document.createElement('button');
    remove.type = 'button'; remove.className = 'secondary'; remove.textContent = '删除';
    remove.addEventListener('click', () => {
      if (window.confirm(`从底座删除“${item.name}”？屏幕已显示的画面会保留。`)) void manageStoredImage('delete', item.id, item.name);
    });
    const detail = document.createElement('button');
    detail.type = 'button'; detail.className = 'secondary'; detail.textContent = '查看图片';
    detail.addEventListener('click', () => document.dispatchEvent(new CustomEvent('msp:image-detail', {
      detail: {...item},
    })));
    if (document.getElementById('app')) actions.append(detail);
    actions.append(show, remove); row.append(label, format, actions); return row;
    }));
  }
  updateStoredImageCompatibility();
  updateButtons();
  window.clearTimeout(libraryPollTimer);
  libraryPollTimer = 0;
  if (libraryBusy) scheduleLibraryPoll();
  return snapshot;
}

async function refreshImageLibrary() {
  if (!client || !authenticated || !client.supportsImageLibrary) return;
  await waitForDeviceStatePoll();
  if (!client || !authenticated || deviceOperationBusy() || !client.supportsImageLibrary) return;
  const current = client;
  const token = generation;
  busy = true; updateButtons();
  try { await renderImageLibrary(current, token); }
  catch (error) {
    if (token === generation) {
      await close();
      element('library-status').textContent = `图片列表读取中断：${(error as Error).message}，正在恢复连接。`;
    }
  } finally { if (token === generation) { busy = false; updateButtons(); } }
}

async function manageStoredImage(op: 'delete' | 'show', id: number, name: string) {
  if (!client || !authenticated || libraryBusy || !client.supportsImageLibrary) return;
  await waitForDeviceStatePoll();
  if (!client || !authenticated || deviceOperationBusy() || libraryBusy || !client.supportsImageLibrary) return;
  if (op === 'show') {
    const selectedProfile = getDisplayProfile(deviceProfileId);
    const stored = lastLibrarySnapshot?.items.find((item: {id: number; name: string; bytes: number; profile?: string | null}) => item.id === id);
    const storedProfileId = stored ? storedImageProfile(stored) : null;
    if (!selectedProfile) {
      element('library-status').textContent = '请先在首页选择屏幕型号，再刷新匹配格式的图片。';
      return;
    }
    if (storedProfileId !== selectedProfile.id) {
      element('library-status').textContent = storedProfileId
        ? `“${name}”是${DISPLAY_PROFILES[storedProfileId].name}格式，与当前${selectedProfile.name}不匹配；已阻止刷入。`
        : `“${name}”的帧格式无法确认；已阻止刷入。`;
      return;
    }
    if (!client.canRefreshProfile(selectedProfile.id)) {
      element('library-status').textContent = selectedProfile.id === 'gdey075t7-gray4'
        ? '当前固件未报告 GDEY075T7 四阶灰度全刷能力；已阻止操作。'
        : '当前固件尚未开放所选屏型刷新。';
      return;
    }
  }
  const current = client;
  const token = generation;
  const quietRefresh = op === 'show' && new URLSearchParams(location.search).get('refreshTest') === 'quiet';
  let dashboardTransitionStarted = false;
  window.clearTimeout(libraryPollTimer);
  busy = true; libraryBusy = true; updateButtons();
  try {
    if (op === 'show') {
      // Read the ESP's current selection immediately before acting; the cached
      // homepage state may have changed while the gallery was open.
      const deviceState = await current.readDeviceState();
      if (token !== generation || client !== current) return;
      await renderDeviceState(current, token, deviceState);
      if (current.supportsDashboardRendererControl && deviceState.selectedWorkMode !== 'photos' &&
          deviceState.selectedWorkMode !== 'dashboard') {
        element('library-status').textContent = 'ESP 未返回可确认的工作模式；为避免仪表盘继续运行，图片尚未刷新。';
        return;
      }
      if (deviceState.selectedWorkMode === 'dashboard') {
        if (!current.supportsDashboardRendererControl || !current.supportsSelectedWorkModePersistence) {
          element('library-status').textContent = '当前固件无法明确停止仪表盘并切换到静态图片模式；图片尚未刷新。';
          return;
        }
        if (!window.confirm(`设备当前处于仪表盘模式。确认停止仪表盘自动更新、切换到静态图片模式，并将“${name}”刷新到屏幕吗？`)) {
          element('library-status').textContent = '已取消；设备模式和屏幕画面未更改。';
          return;
        }
        dashboardTransitionStarted = true;
        element('library-status').textContent = '正在明确停止仪表盘更新…';
        const stopped = await current.setDashboardRendererEnabled(false);
        if (token !== generation || client !== current) return;
        if (stopped.running) throw new Error('ESP 仍报告仪表盘更新已开启');

        // Stop unregisters future scheduling synchronously. Let an already
        // running display transaction finish before changing the saved mode.
        const deadline = Date.now() + 120000;
        for (;;) {
          const snapshot = await current.imageLibraryRequest({op: 'status'});
          if (token !== generation || client !== current) return;
          if (snapshot.state !== 1 && snapshot.state !== 2 && snapshot.state !== 5) break;
          if (Date.now() >= deadline) throw new Error('等待当前屏幕事务结束超时');
          await new Promise(resolve => window.setTimeout(resolve, 500));
        }

        element('library-status').textContent = '正在把静态图片模式保存到 ESP…';
        const modeState = await current.setWorkMode('photos');
        if (token !== generation || client !== current) return;
        if (modeState.selectedWorkMode !== 'photos') throw new Error('ESP 未确认静态图片模式');
        await renderDeviceState(current, token, modeState);
        dashboardTransitionStarted = false;
      }
      interruptedDisplay = {op, id, name,
        previousApplied: lastLibrarySnapshot?.applied,
        previousAppliedResult: lastLibrarySnapshot?.appliedResult};
      displayRecoveryNotice = null;
      if (lastLibrarySnapshot) publishLibrary({...lastLibrarySnapshot, op: 3, id, state: 5, error: 0});
    }
    element('library-status').textContent = op === 'show'
      ? quietRefresh ? `静默对照：仅发送一次“${name}”刷新请求，65秒内暂停查询；等待结束后读取真实结果，不将计时当作成功。`
        : `正在将“${name}”刷新到屏幕，通常约30秒…`
      : `正在从底座删除“${name}”…`;
    await current.manageImage(op, id, () => token !== generation || client !== current, quietRefresh);
    if (token !== generation) return;
    if (op === 'show') interruptedDisplay = null;
    if (op === 'delete') imageSent = false;
    await renderImageLibrary(current, token);
  } catch (error) {
    if (token === generation) {
      if (error instanceof ImageOperationError) {
        if (op === 'show') interruptedDisplay = null;
        if (error.snapshot) publishLibrary({...error.snapshot,items:lastLibrarySnapshot?.items ?? error.snapshot.items});
        // Status replies contain no list entries. Read the full list even on an
        // unverified refresh so the home view retains the correct name/preview.
        try {await renderImageLibrary(current,token);} catch { /* Preserve the operation result and valid connection. */ }
        element('library-status').textContent = error.message;
      } else {
        if (dashboardTransitionStarted) {
          element('library-status').textContent = `仪表盘切换未完成：${(error as Error).message}；图片尚未刷新，请重试。`;
        } else {
          await close();
          element('library-status').textContent = `${(error as Error).message}；重连后将读取设备最终状态。`;
        }
      }
    }
  } finally { if (token === generation) { busy = false; libraryBusy = false; updateButtons(); } }
}

element('library-reload').addEventListener('click', () => void refreshImageLibrary());

function updateButtons() {
  const ownerState = element('owner-state');
  const bound = String(!!localOwnerForLastDevice() && !needsTransfer);
  if (ownerState.dataset.bound !== bound) ownerState.dataset.bound = bound;
  const reconnectable = String(supported && bound === 'true' &&
    (rememberedDevices.length > 0 || !hasBluetoothDeviceRestore));
  if (ownerState.dataset.reconnectable !== reconnectable) ownerState.dataset.reconnectable = reconnectable;
  const screenBlocked = !hasUsableScreen();
  const interactionBusy = busy;
  const libraryActionsBusy = interactionBusy || libraryBusy;
  document.documentElement.dataset.deviceBusy = String(busy);
  for (const id of ['image-file', 'image-dither', 'image-contrast']) {
    const input = document.getElementById(id) as HTMLInputElement | null;
    if (input) input.disabled = interactionBusy || screenBlocked;
  }
  element<HTMLButtonElement>('image-pick').disabled = interactionBusy || screenBlocked;
  const cropEmpty = element<HTMLButtonElement>('crop-empty');
  cropEmpty.disabled = interactionBusy || screenBlocked || cropEmpty.dataset.state === 'loading';
  document.dispatchEvent(new Event('msp:busy'));
  connect.disabled = !supported || interactionBusy || !!client;
  disconnect.disabled = !client;
  authenticate.disabled = !client?.isConnected || interactionBusy || authenticated;
  element<HTMLButtonElement>('transfer-owner').disabled = interactionBusy;
  transferConfirm.disabled = interactionBusy;
  scanWifi.disabled = !authenticated || interactionBusy;
  networks.disabled = !authenticated || interactionBusy || networks.options.length <= 1;
  wifiCredentialFields.disabled = !authenticated || interactionBusy;
  submit.disabled = !authenticated || interactionBusy;
  sendImage.disabled = !authenticated || interactionBusy || !hasUsableScreen() || !imageFrame || !imageFrameProfileId || !client?.canUploadImageProfile(imageFrameProfileId) || imageSent;
  if (client?.supportsImageLibrary && (!libraryKnown || libraryBusy || libraryCount >= IMAGE_CAPACITY)) sendImage.disabled = true;
  const dashboardSend = document.getElementById('export-dashboard') as HTMLButtonElement | null;
  if (dashboardSend) dashboardSend.disabled = interactionBusy || libraryBusy;
  element<HTMLButtonElement>('library-reload').disabled = !authenticated || libraryActionsBusy || !hasUsableScreen() || !client?.supportsImageLibrary;
  element('library-list').querySelectorAll<HTMLButtonElement>('button').forEach(button => {
    const imageRow = button.closest<HTMLLIElement>('li[data-image-id]');
    const incompatibleImage = button.hasAttribute('data-image-show') && imageRow?.dataset.imageCompatible !== 'true';
    const actionBlocked = !hasUsableScreen() || (button.hasAttribute('data-image-show') &&
      (!deviceProfileId || !client?.canRefreshProfile(deviceProfileId) || incompatibleImage));
    button.disabled = !authenticated || libraryActionsBusy || actionBlocked;
  });
  reconnect.disabled = !supported || !rememberedDevices.length || interactionBusy || !!client;
  element<HTMLButtonElement>('claim-owner').disabled = !enrollmentReady || interactionBusy || !client?.isConnected;
  element<HTMLButtonElement>('read-network').disabled = !authenticated || interactionBusy || !client?.supportsDeviceState;
  element<HTMLButtonElement>('forget-device').disabled = interactionBusy || !rememberedDevices.length;
  const knownOwner = !!localOwnerForLastDevice();
  connect.hidden = !!client || needsTransfer || (knownOwner && hasBluetoothDeviceRestore);
  connect.textContent = '搜索设备';
  element<HTMLButtonElement>('transfer-owner').hidden = !(knownOwner || needsTransfer);
}

async function close() {
  generation++;
  const old = client;
  client = null;
  authenticated = false;
  componentConfigGeneration=-1;componentConfigSnapshot=null;componentConfigClient=null;
  publishComponentConfigState('disconnected','设备已断开；前一设备的组件草稿已清除。');
  dashboardRenderKnownRunning=null;
  dashboardRenderScreenRefreshing=null;
  publishDashboardRendererState(null,dashboardNeedsApply,'未连接设备；连接并认证后会读取屏幕状态。','disconnected');
  activeHardwareMac = '';
  weatherProxyIp = '';
  window.clearTimeout(weatherSnapshotPollTimer);
  weatherSnapshotPollTimer = 0;
  weatherSnapshotRefreshPollingStartedAt = 0;
  setWeatherSnapshotReadState('idle');
  clearWeatherSnapshots();
  enrollmentReady = false;
  window.clearTimeout(libraryPollTimer);
  libraryPollTimer = 0;
  libraryKnown = false;
  libraryBusy = false;
  finishBackgroundDeviceStatePoll();
  deviceScreenOnline = false;
  deviceBusyDetected = false;
  publishLibrary(null);
  deviceProfileKnown = false;
  deviceProfileId = null;
  deviceProfileSource = 'unknown';
  publishDisplayState(null, null);
  delete element('dock-network').dataset.hardwareId;
  element('library-status').textContent = '蓝牙未连接；重连后读取设备图片库';
  busy = false;
  pairPassword.value = '';
  wifiPassword.value = '';
  scanWifi.textContent = '扫描底座附近 Wi-Fi';
  submit.textContent = '安全发送并连接';
  updateBluetoothState(localOwnerForLastDevice() ? '已绑定 · 正在恢复连接…' : '尚未绑定 · 搜索设备即可开始');
  networks.replaceChildren(new Option('认证后可扫描，也可手动填写名称', ''));
  element('dock-network').textContent = '蓝牙未连接，重连后读取底座网络状态；Wi-Fi 独立运行';
  delete element('dock-network').dataset.connected;
  delete element('dock-network').dataset.configured;
  await old?.disconnect();
  const rememberedName = rememberedDevices[Number(rememberedPicker.value)]?.name ?? rememberedDevices[0]?.name;
  element('device').textContent = rememberedName
    ? `已授权底座：${rememberedName} · 当前未连接`
    : '尚未连接';
  updateButtons();
  scheduleReconnect();
}

async function connectDevice(useRemembered: boolean, automatic = false, suppliedDevice?:BluetoothDevice): Promise<boolean> {
  if (!interruptedDisplay) displayRecoveryNotice = null;
  window.clearTimeout(reconnectTimer);
  reconnectTimer = 0;
  if (!automatic) { maintainConnection = true; reconnectAttempt = 0; }
  const token = ++generation;
  let connectionStage = '蓝牙连接与服务发现';
  busy = true;
  updateButtons();
  try {
    const current = createProvisioner();
    client = current;
    status.textContent = useRemembered ? '正在连接已授权底座…' : '请在浏览器窗口中选择 MSP_ 开头的底座';
    updateBluetoothState(localOwnerForLastDevice()
      ? lastConnectionFailure ? '已绑定 · 自动重连中' : '已绑定 · 正在连接设备…'
      : '正在搜索设备…');
    element('device').textContent = useRemembered ? '已授权 · 正在连接' : '正在搜索底座';
    const device = suppliedDevice
      ? await current.connectRemembered(suppliedDevice,true)
      : useRemembered
      ? await current.connectRemembered(rememberedDevices[Number(rememberedPicker.value)])
      : await current.connect(); // requestDevice must remain inside the click gesture.
    if (generation !== token) { await current.disconnect(); return false; }
    activeDeviceId = device.id;
    device.addEventListener('gattserverdisconnected', () => {
      if (client !== current) return;
      if (interruptedDisplay) {
        status.textContent = `“${interruptedDisplay.name}”刷新期间蓝牙断开；页面不会自动重复刷新，重连后读取设备记录。`;
      }
      if (!authenticated) {
        lastConnectionFailure = `${connectionStage}期间蓝牙链路断开，尚未完成主人认证`;
        element('ble-error').textContent = lastConnectionFailure;
        element('ble-error').hidden = false;
      }
      if (imageFrame && !imageSent) {
        element('image-status').textContent = '蓝牙断开；图片与预览已保留，重连认证后可重新发送。';
      }
      void close();
      status.textContent = interruptedDisplay
        ? `“${interruptedDisplay.name}”刷新期间蓝牙断开；页面不会自动重复刷新，重连后读取设备记录。`
        : '蓝牙断开，正在尝试恢复连接；每次恢复均重新认证，图片传输需要重新发送。';
    });
    element('device').textContent = device.name ?? '墨水屏底座';
    status.textContent = '蓝牙已连接，正在建立本次安全认证';
    // Prepare the browser-authorized device list before owner enrollment can
    // restart BLE. The post-claim reconnect must not race this async lookup.
    await refreshRememberedDevices();
    const owner = forceFactory ? null : resolveOwner(localStorage, device.id);
    if (!forceFactory && !owner && localOwnerForLastDevice()) {
      throw new Error('OWNER_STORAGE_DEVICE_ID_CHANGED');
    }
    connectionStage = '安全认证';
    if (owner) {
      connectionStage = owner.record.deviceId === device.id ? '当前设备记录的主人认证' : '原绑定记录的主人恢复认证';
      status.textContent = '正在使用本机主人凭据重新认证';
      await current.authenticate(owner.record.username, owner.record.password);
      if (generation !== token) return false;
      if (owner.record.deviceId !== device.id) {
        const verifiedState = await current.ownerRequest({op: 'status'});
        if (generation !== token) return false;
        migrateOwner(localStorage, owner.record.deviceId, device.id, owner.expectedHardwareId, verifiedState.deviceId);
      }
      localStorage.setItem(LAST_DEVICE_KEY, device.id);
      connectionStage = '读取主人与网络状态';
      await finishAuthentication(current, token, true);
    } else if (windowsTest || productUI) {
      connectionStage = '设备认领（未找到匹配主人记录）';
      localStorage.setItem(LAST_DEVICE_KEY, device.id);
      const publicDeviceName = device.name ?? '';
      if (!/^MSP_[0-9A-F]{6}$/.test(publicDeviceName)) throw new Error('INVALID_DEVICE_NAME');
      status.textContent = '蓝牙已连接，正在自动验证设备身份';
      await current.authenticate(publicDeviceName, publicDeviceName);
      if (generation !== token) return false;
      connectionStage = '读取主人与网络状态';
      await finishAuthentication(current, token, false);
    } else {
      status.textContent = '蓝牙已连接。此设备已获浏览器授权；请导入或填写配对材料并建立本次安全认证。';
    }
    return true;
  } catch (error) {
    if (generation === token) {
      const unsupportedProtocol = error instanceof Error && error.message === 'UNSUPPORTED_PROVISIONING_PROTOCOL';
      if (unsupportedProtocol) connectionStage = '固件协议版本检查';
      lastConnectionFailure = `${connectionStage}失败（${error instanceof Error ? error.name : 'UnknownError'}）：${connectionFailure(error)}`;
      element('ble-error').textContent = lastConnectionFailure;
      element('ble-error').hidden = false;
      const permissionDenied = error instanceof Error && ['SecurityError', 'NotAllowedError'].includes(error.name);
      if (ownerFailure(error) || permissionDenied || unsupportedProtocol) maintainConnection = false;
      await close();
      if (ownerFailure(error)) {
        const failure = describeOwnerFailure(error instanceof Error ? error.message : '');
        needsTransfer = failure.kind === 'authentication' || failure.kind === 'binding';
        updateBluetoothState(`未连接 · ${failure.summary}`);
        status.textContent = failure.detail;
        updateButtons();
      } else if (permissionDenied) {
        updateBluetoothState('已绑定 · 浏览器拒绝蓝牙服务访问');
        status.textContent = lastConnectionFailure;
      } else if (unsupportedProtocol) {
        updateBluetoothState('已绑定 · 网页与设备固件协议不兼容');
        status.textContent = '主人凭据未被判定为失效；当前网页无法识别设备固件协议版本。设备绑定记录保留，更新网页后可重新连接。';
      } else if (useRemembered) {
        await refreshRememberedDevices();
        if (suppliedDevice) {
          rememberedDevices = [suppliedDevice];
          rememberedPicker.replaceChildren(new Option(suppliedDevice.name ?? '墨水屏底座','0'));
          rememberedPicker.value = '0';
          if (maintainConnection && !reconnectTimer) {
            reconnectTimer = window.setTimeout(() => {
              reconnectTimer = 0;
              if (maintainConnection && !client && !deviceOperationBusy()) void connectDevice(true,true,suppliedDevice);
            },reconnectDelay(reconnectAttempt++));
          }
        }
        updateBluetoothState(rememberedDevices.length
          ? '已绑定 · 自动重连中'
          : '已绑定 · 设备授权暂未恢复，正在自动重试…');
        status.textContent = rememberedDevices.length
          ? `${connectionFailure(error)}；${automatic ? '正在自动重试' : '稍后继续重试'}${interruptedDisplay ? `。“${interruptedDisplay.name}”刷新结果仍待读取，不会自动重发。` : ''}`
          : '浏览器未返回已授权设备，主人凭据保留，页面会继续检查授权恢复状态。';
        if (!rememberedDevices.length && !suppliedDevice) void initializeBluetooth();
      } else {
        updateBluetoothState('未连接 · 搜索设备未成功');
        status.textContent = connectionFailure(error);
      }
    }
    return false;
  } finally {
    if (generation === token) { busy = false; updateButtons(); }
    if (!client) scheduleReconnect();
  }
}

connect.addEventListener('click', () => { void connectDevice(false); });
reconnect.addEventListener('click', () => { void connectDevice(true); });
document.addEventListener('click', event => {
  const target = event.target instanceof Element
    ? event.target.closest<HTMLAnchorElement>('#home-ble[data-action="bluetooth-connect"]')
    : null;
  if (!target) return;
  event.preventDefault();
  if (!busy && !client) {
    const remembered = target.dataset.state === 'available' && rememberedPicker.value !== '' &&
      !!rememberedDevices[Number(rememberedPicker.value)];
    void connectDevice(remembered);
  }
});

authenticate.addEventListener('click', async () => {
  if (!client || deviceOperationBusy() || authenticated) return;
  if (!username.value || !pairPassword.value) {
    status.textContent = '请导入配对材料，或填写设备用户名和配对码';
    return;
  }
  const current = client;
  const token = generation;
  busy = true;
  updateButtons();
  status.textContent = '正在验证设备配对材料';
  try {
    await current.authenticate(username.value, pairPassword.value);
    if (generation !== token) return;
    await finishAuthentication(current, token, false);
    pairPassword.value = '';
  } catch {
    if (generation === token) {
      await close();
      status.textContent = '认证失败。请检查配对材料，重新搜索底座并认证。';
    }
  } finally {
    if (generation === token) { busy = false; updateButtons(); }
  }
});

element('claim-owner').addEventListener('click', async () => {
  if (!client || deviceOperationBusy() || !enrollmentReady) return;
  busy = true;
  updateButtons();
  await bindCurrentBrowser(client, generation);
  if (client) busy = false;
  updateButtons();
});

element<HTMLButtonElement>('transfer-owner').addEventListener('click', () => {
  maintainConnection = false;
  window.clearTimeout(reconnectTimer);
  reconnectTimer = 0;
  transferPrompt.hidden = false;
  if (client) void close();
  transferConfirm.focus();
});
element<HTMLButtonElement>('transfer-cancel').addEventListener('click', () => {
  transferPrompt.hidden = true;
  maintainConnection = true;
  scheduleReconnect();
});
transferConfirm.addEventListener('click', async () => {
  if (deviceOperationBusy()) return;
  transferPrompt.hidden = true;
  forceFactory = true;
  needsTransfer = false;
  maintainConnection = true;
  void connectDevice(false); // Starts requestDevice in this click gesture.
});

scanWifi.addEventListener('click', async () => {
  await waitForDeviceStatePoll();
  if (!client || !authenticated || deviceOperationBusy()) return;
  const current = client;
  const token = generation;
  busy = true;
  scanWifi.textContent='正在扫描…';
  updateButtons();
  status.textContent = '底座正在扫描附近 2.4 GHz Wi-Fi';
  try {
    const choices = wifiNetworkChoices(await current.scanNearbyNetworks());
    if (generation !== token) return;
    networks.replaceChildren(new Option('请选择 Wi-Fi，也可手动填写', ''));
    for (const choice of choices) {
      networks.add(new Option(`${choice.ssid} · ${choice.rssi} dBm · ${choice.auth === 0 ? '开放' : '需认证'}`, choice.ssid));
    }
    status.textContent = choices.length ? `找到 ${choices.length} 个网络，请选择或手动填写` : '未找到可用的 UTF-8 网络名称；可手动填写隐藏网络名称';
  } catch {
    if (generation === token) {
      await close();
      status.textContent = 'Wi-Fi 扫描通信失败。请重新搜索底座并认证。';
    }
  } finally {
    if (generation === token) { busy = false; scanWifi.textContent='扫描底座附近 Wi-Fi'; updateButtons(); }
  }
});
networks.addEventListener('change', () => {
  if (networks.value) element<HTMLInputElement>('ssid').value = networks.value;
});

disconnect.addEventListener('click', async () => {
  maintainConnection = false;
  window.clearTimeout(reconnectTimer);
  reconnectTimer = 0;
  await close();
  status.textContent = '已主动断开并暂停本页自动重连，底座 Wi-Fi 继续独立运行';
});

function showWifiFeedback(state:'connecting'|'success'|'error',title:string,detail:string,showReturn=false){
  wifiFeedback.hidden=false;
  wifiFeedback.dataset.state=state;
  wifiFeedbackTitle.textContent=title;
  wifiFeedbackDetail.textContent=detail;
  wifiReturnPreview.hidden=!showReturn;
  wifiEditAgain.hidden=!showReturn;
}

function hideWifiFeedback(){
  wifiFeedback.hidden=true;
  wifiFeedback.dataset.state='idle';
  wifiFeedbackTitle.textContent='';
  wifiFeedbackDetail.textContent='';
  wifiReturnPreview.hidden=true;
  wifiEditAgain.hidden=true;
  wifiCredentialFields.hidden=false;
  submit.textContent='安全发送并连接';
}

element<HTMLFormElement>('wifi-form').addEventListener('submit', async (event) => {
  event.preventDefault();
  await waitForDeviceStatePoll();
  if (!client || !authenticated || deviceOperationBusy()) return;
  let credentials;
  try { credentials = wifiCredentials(element<HTMLInputElement>('ssid').value, wifiPassword.value); }
  catch (error) {
    const reason=(error as Error).message;
    status.textContent=reason;
    showWifiFeedback('error','配置未发送',`${reason}。修改后可重新提交。`);
    return;
  }
  const current = client;
  const token = generation;
  busy = true;
  updateButtons();
  submit.textContent='正在连接…';
  status.textContent = '正在连接 Wi-Fi，等待底座获取局域网地址';
  showWifiFeedback('connecting','正在连接 Wi-Fi','配置已发送，正在等待底座连接并获取局域网地址；最长等待 45 秒。');
  try {
    await current.setWiFiConfig(credentials);
    credentials.passphrase.fill(0);
    await current.applyWiFiConfig();
    const end = Date.now() + 45000;
    while (Date.now() < end && token === generation) {
      const result = await current.getWiFiStatus();
      if (result.staState === WifiStationState.Connected) {
        let detail='底座已连接 Wi-Fi 并取得局域网地址。返回首页查看天气和设备数据。';
        try {
          const deviceState=await current.readDeviceState();
          if(token!==generation||client!==current)return;
          await renderDeviceState(current, token,deviceState);
          await syncProviderOrigin(current, token);
          const network=element('dock-network').textContent?.trim()??'';
          if(network.includes('IP：'))detail=`${network}。返回预览查看设备数据。`;
        } catch (error) {
          // Wi-Fi connection is confirmed independently of the optional BLE detail refresh.
        }
        wifiCredentialFields.hidden=true;
        wifiPassword.value='';
        status.textContent = '配网成功';
        showWifiFeedback('success','Wi-Fi 配网成功',detail,true);
      document.dispatchEvent(new Event('msp:wifi-provisioning-succeeded'));
        // Connected status is the success criterion. BLE remains available
        // independently of the Wi-Fi configuration result.
        return;
      }
      if (result.staState === WifiStationState.ConnectionFailed) {
        const reason = result.failReason === 0 ? 'Wi-Fi 密码或认证错误'
          : result.failReason === 1 ? '未找到 Wi-Fi 热点' : '底座报告连接失败，未提供可识别的原因';
        let resetFailed=false;
        try { await current.ctrlReset(); } catch { resetFailed=true; await close(); }
        status.textContent = `${reason}。请修改配置后重试。`;
        showWifiFeedback('error','Wi-Fi 连接失败',resetFailed
          ? `${reason}。蓝牙通信也已中断，页面正在重新连接；恢复后可继续填写并提交。`
          : `${reason}。SSID 和密码仍可编辑，修改后重新提交。`);
        return;
      }
      await new Promise(resolve => setTimeout(resolve, 1000));
    }
    if (token === generation) {
      await close();
      status.textContent = '配网超时，结果未确认；正在自动重连以便读取设备状态。';
      showWifiFeedback('error','暂未确认连接结果','45 秒内没有收到最终状态。底座可能仍在连接；页面正在恢复蓝牙，确认后可重新填写并提交。');
    }
  } catch {
    if (token === generation) {
      await close(); // Never reuse an uncertain AES-GCM nonce after transport failure.
      status.textContent = '通信中断，配网结果未确认；正在自动重新连接。';
      showWifiFeedback('error','通信中断，结果未确认','底座可能已收到配置，但页面没有确认连接结果。页面正在重新连接；恢复后可检查网络状态或重新填写并提交。');
    }
  } finally {
    credentials.passphrase.fill(0);
    if (token === generation) {
      busy = false;
      if(wifiFeedback.dataset.state!=='success')submit.textContent='安全发送并连接';
      updateButtons();
    }
  }
});
wifiEditAgain.addEventListener('click',()=>{
  hideWifiFeedback();
  document.dispatchEvent(new Event('msp:wifi-provisioning-edit'));
  element<HTMLInputElement>('ssid').focus();
});
wifiReturnPreview.href=productUI?'#home':'/#home';
window.addEventListener('pagehide', () => {
  maintainConnection = false;
  window.clearTimeout(reconnectTimer);
  reconnectTimer = 0;
  void close();
});
document.addEventListener('visibilitychange', () => {
  if (!document.hidden && maintainConnection && !client) scheduleReconnect();
});
window.addEventListener('pageshow', () => {
  if (!maintainConnection) { maintainConnection = true; scheduleReconnect(); }
});
window.setInterval(() => {
  if (!document.hidden) void refreshDeviceState();
}, 3000);
element('read-network').addEventListener('click', async () => {
  await waitForDeviceStatePoll();
  void refreshDeviceState();
});
element('forget-device').addEventListener('click', async () => {
  maintainConnection = false;
  window.clearTimeout(reconnectTimer);
  reconnectTimer = 0;
  const device = rememberedDevices[Number(rememberedPicker.value)];
  await close();
  try { localStorage.removeItem(LAST_DEVICE_KEY); localStorage.removeItem('msp.web-device.last-lan-ip'); localStorage.removeItem(BINDING_KEY); } catch { /* Optional storage. */ }
  try { if (device?.id || activeDeviceId) forgetOwner(localStorage, device?.id || activeDeviceId); } catch { /* Storage may be unavailable. */ }
  try { await device?.forget?.(); } catch { /* The browser may require permission removal in site settings. */ }
  await refreshRememberedDevices();
  status.textContent = '已删除本机主人凭据和设备记录。再次绑定需要长按 BOOT 2 秒；底座 Wi-Fi 和图片保留。';
});
updateButtons();
void initializeBluetooth();

const imageInput = element<HTMLInputElement>('image-file');
const imagePick = element<HTMLButtonElement>('image-pick');
const imageFileName = element<HTMLSpanElement>('image-file-name');
const imageCanvas = element<HTMLCanvasElement>('image-preview');
const imagePreviewWrap = document.getElementById('image-preview-wrap') as HTMLDivElement | null;
const imageContrast = document.getElementById('image-contrast') as HTMLInputElement | null;
const imageContrastValue = document.getElementById('image-contrast-value') as HTMLOutputElement | null;
const cropEditor = element<HTMLDivElement>('crop-editor');
const cropImage = element<HTMLImageElement>('cropper-image');
const cropEmpty = element<HTMLButtonElement>('crop-empty');
const cropEmptyTitle = element<HTMLElement>('crop-empty-title');
const cropEmptyDescription = element<HTMLElement>('crop-empty-description');
const imageProgress = element<HTMLProgressElement>('image-progress');
const imageStatus = element<HTMLParagraphElement>('image-status');
const imageInfo = element<HTMLParagraphElement>('image-info');
let cropper: Cropper | null = null;
let imageObjectUrl = '';
let cropPreviewTimer = 0;

function isImageEditorActive() {
  const route = location.hash.slice(1).split(/[?&]/, 1)[0] || 'home';
  const image = document.getElementById('cropper-image') as HTMLImageElement | null;
  return route === 'upload' && !!image && !image.hidden;
}

function imageTargetProfile() {
  return deviceProfileKnown ? getDisplayProfile(deviceProfileId) : null;
}

function updateCropPreviewAppearance() {
  const gray4 = imageTargetProfile()?.id === 'gdey075t7-gray4';
  cropEditor.classList.toggle('crop-editor-monochrome', gray4);
  const controls = document.getElementById('image-enhance-controls');
  if (controls) controls.hidden = !gray4;
}

function onDisplayProfileChanged(event: CustomEvent<{id: DisplayProfileId | null; source: string; uploadSupported: boolean}>) {
  const nextProfileId = event.detail?.id ?? null;
  const profileChanged = !deviceProfileKnown || deviceProfileId !== nextProfileId;
  deviceProfileKnown = true;
  deviceProfileId = nextProfileId;
  if (!profileChanged) {
    // Repeated polls for the same profile must preserve the crop box and frame.
    // Online state can still change, so refresh button gating without recropping.
    updateButtons();
    return;
  }
  imageFrame = null;
  imageFrameProfileId = null;
  imageSent = false;
  const profile = imageTargetProfile();
  updateCropPreviewAppearance();
  if (profile && cropper) {
    cropper.setAspectRatio(profile.aspectRatio);
    window.clearTimeout(cropPreviewTimer);
    void processSelectedImage();
  } else if (!profile) {
    imageStatus.textContent = '请先在首页选择屏幕型号；固件当前暂按屏幕在线处理，即可生成对应图片。';
  }
  updateStoredImageCompatibility();
  updateButtons();
}

document.addEventListener('msp:display-profile', onDisplayProfileChanged as EventListener);

function clearImageCropper() {
  window.clearTimeout(cropPreviewTimer);
  cropPreviewTimer = 0;
  cropper?.destroy();
  cropper = null;
  if (imageObjectUrl) URL.revokeObjectURL(imageObjectUrl);
  imageObjectUrl = '';
  imageFrameProfileId = null;
  if (imagePreviewWrap) imagePreviewWrap.hidden = true;
  cropImage.removeAttribute('src');
  cropImage.hidden = true;
  cropEditor.classList.add('crop-editor-empty');
  cropEditor.classList.remove('is-drag-over');
  setCropPlaceholder('empty');
}

function setCropPlaceholder(state: 'empty' | 'loading') {
  cropEmpty.hidden = false;
  cropEmpty.dataset.state = state;
  cropEmpty.disabled = state === 'loading' || busy;
  cropEmpty.classList.toggle('is-loading', state === 'loading');
  cropEmptyTitle.textContent = state === 'loading' ? '正在载入图片' : '选择一张图片';
  cropEmptyDescription.textContent = state === 'loading'
    ? '图片较大时需要几秒钟，请稍候'
    : '点击浏览，或把图片拖到这里';
  cropEmpty.querySelector<HTMLElement>('.crop-empty-action')!.textContent = state === 'loading' ? '载入中…' : '选择图片';
}

imagePick.addEventListener('click', () => imageInput.click());
cropEmpty.addEventListener('click', () => {
  if (cropEmpty.dataset.state !== 'loading') imageInput.click();
});
cropEditor.addEventListener('dragover', event => {
  if (!Array.from(event.dataTransfer?.types ?? []).includes('Files')) return;
  event.preventDefault();
  cropEditor.classList.add('is-drag-over');
});
cropEditor.addEventListener('dragleave', event => {
  if (!cropEditor.contains(event.relatedTarget as Node | null)) cropEditor.classList.remove('is-drag-over');
});
cropEditor.addEventListener('drop', event => {
  event.preventDefault();
  cropEditor.classList.remove('is-drag-over');
  const file = Array.from(event.dataTransfer?.files ?? []).find(item => item.type.startsWith('image/'));
  if (!file) {
    imageStatus.textContent = '请拖入 JPG、PNG 或其他常见图片格式';
    return;
  }
  const transfer = new DataTransfer();
  transfer.items.add(file);
  imageInput.files = transfer.files;
  imageInput.dispatchEvent(new Event('change', {bubbles: true}));
});

async function processSelectedImage() {
  if (!imageSource || !cropper || busy) return;
  const profile = imageTargetProfile();
  if (!profile) {
    imageFrame = null;
    imageFrameProfileId = null;
    if (imagePreviewWrap) imagePreviewWrap.hidden = true;
    imageStatus.textContent = '固件未报告当前屏幕型号；已停止生成可上传帧。';
    updateButtons();
    return;
  }
  window.clearTimeout(cropPreviewTimer);
  cropPreviewTimer = 0;
  busy = true;
  imageFrame = null;
  imageSent = false;
  updateButtons();
  imageStatus.textContent = '正在按裁剪框转换屏幕画面…';
  try {
    const cropped = cropper.getCroppedCanvas({
      width: profile.width,
      height: profile.height,
      imageSmoothingEnabled: true,
      imageSmoothingQuality: 'high',
    });
    const dither = element<HTMLInputElement>('image-dither').checked;
    const contrastStrength = profile.id === 'gdey075t7-gray4' && imageContrast
      ? Number(imageContrast.value) : 0;
    imageFrame = profile.id === 'gdey075t7-gray4'
      ? await preparePhotoDisplayFrame(cropped, imageCanvas, profile, dither, contrastStrength)
      : await prepareDisplayFrame(cropped, imageCanvas, profile, dither);
    if (imagePreviewWrap) imagePreviewWrap.hidden = false;
    imageFrameProfileId = profile.id;
    imageInfo.textContent = `${imageSource.name} · ${profile.width}×${profile.height} · ${profile.paletteName}${contrastStrength ? ` · 增强 ${contrastStrength}%` : ''} · 拖动选框移动，拖动四角缩放；拖动图片或双指／滚轮调整画面。`;
    imageStatus.textContent = profile.id === 'gdey075t7-gray4'
      ? '已生成 800×480、96,000 字节四阶灰度帧；只有当前固件声明匹配屏型能力时才能上传。'
      : '图片已按 E6 六色格式在本机转换。连接并认证匹配固件后即可安全传输。';
  } catch (error) {
    imageFrame = null;
    imageFrameProfileId = null;
    if (imagePreviewWrap) imagePreviewWrap.hidden = true;
    imageStatus.textContent = (error as Error).message || '图片处理失败，请换一张图片再试';
  } finally {
    busy = false;
    updateButtons();
  }
}

imageInput.addEventListener('change', () => {
  clearImageCropper();
  imageSource = imageInput.files?.[0] ?? null;
  imageFrame = null;
  imageFrameProfileId = null;
  imageSent = false;
  imageProgress.hidden = true;
  imagePick.hidden = !imageSource;
  imageFileName.textContent = imageSource?.name ?? '支持 JPG、PNG、WebP，单张不超过 20 MB';
  if (!imageSource) { updateButtons(); return; }
  setCropPlaceholder('loading');
  void (async () => {
    busy = true;
    updateButtons();
    imageStatus.textContent = '正在载入图片…';
    try {
      if (!imageSource!.type.startsWith('image/')) throw new Error('请选择图片文件');
      if (imageSource!.size > 20 * 1024 * 1024) throw new Error('原图不能超过 20 MB');
      const bitmap = await createImageBitmap(imageSource!);
      try {
        if (bitmap.width < 1 || bitmap.height < 1 || bitmap.width * bitmap.height > 40_000_000) {
          throw new Error('图片尺寸过大，无法在本机安全处理');
        }
      } finally { bitmap.close(); }
      const profile = imageTargetProfile();
      if (!profile) throw new Error('请先在首页选择屏幕型号，再创建对应屏幕的图片帧。');
      updateCropPreviewAppearance();
      imageObjectUrl = URL.createObjectURL(imageSource!);
      cropImage.hidden = false;
      cropImage.src = imageObjectUrl;
      let instance: Cropper;
      instance = new Cropper(cropImage, {
        aspectRatio: profile.aspectRatio,
        autoCropArea: 0.5,
        background: false,
        center: true,
        checkOrientation: true,
        cropBoxMovable: true,
        cropBoxResizable: true,
        dragMode: 'move',
        guides: true,
        movable: true,
        responsive: true,
        rotatable: false,
        scalable: false,
        toggleDragModeOnDblclick: false,
        viewMode: 1,
        wheelZoomRatio: 0.08,
        zoomOnTouch: true,
        zoomOnWheel: true,
        zoomable: true,
        ready: () => {
          if (cropper !== instance) return;
          cropEmpty.hidden = true;
          cropEditor.classList.remove('crop-editor-empty');
          const activeProfile = imageTargetProfile();
          if (activeProfile) instance.setAspectRatio(activeProfile.aspectRatio);
          if (activeProfile && instance.getImageData().aspectRatio < 1) {
            const imageBounds = instance.getCanvasData();
            const cropWidth = Math.min(imageBounds.width, imageBounds.height * activeProfile.aspectRatio);
            const cropHeight = cropWidth / activeProfile.aspectRatio;
            instance.setCropBoxData({
              left: imageBounds.left + (imageBounds.width - cropWidth) / 2,
              top: imageBounds.top + (imageBounds.height - cropHeight) / 2,
              width: cropWidth,
              height: cropHeight,
            });
          }
          busy = false;
          updateButtons();
          void processSelectedImage();
        },
        cropend: () => void processSelectedImage(),
        zoom: () => {
          window.clearTimeout(cropPreviewTimer);
          cropPreviewTimer = window.setTimeout(() => {
            cropPreviewTimer = 0;
            void processSelectedImage();
          }, 180);
        },
        error: () => {
          if (cropper !== instance) return;
          cropper.destroy();
          cropper = null;
          cropImage.hidden = true;
          cropEditor.classList.add('crop-editor-empty');
          imageFrame = null;
          busy = false;
          setCropPlaceholder('empty');
          imageStatus.textContent = '图片无法载入裁剪框，请重新选择图片或改用 PNG/JPEG 格式';
          updateButtons();
        },
      });
      cropper = instance;
      imageInfo.textContent = `${imageSource!.name} · 拖动选框移动，拖动四角缩放；拖动图片或双指／滚轮调整画面。`;
    } catch (error) {
      cropImage.hidden = true;
      cropEditor.classList.add('crop-editor-empty');
      setCropPlaceholder('empty');
      imageStatus.textContent = (error as Error).message || '图片载入失败，请换一张图片再试';
      busy = false;
      updateButtons();
    }
  })();
});
element<HTMLInputElement>('image-dither').addEventListener('change', () => void processSelectedImage());
function updateImageContrastValue() {
  if (imageContrast && imageContrastValue) imageContrastValue.value = Number(imageContrast.value) === 0 ? '原图' : `${imageContrast.value}%`;
}
imageContrast?.addEventListener('input', updateImageContrastValue);
imageContrast?.addEventListener('change', () => void processSelectedImage());
updateImageContrastValue();
window.addEventListener('msp:crop-editor-shown', () => window.dispatchEvent(new Event('resize')));

async function loadDashboardSvgImage(svg: string): Promise<HTMLImageElement> {
  const url = URL.createObjectURL(new Blob([svg], {type: 'image/svg+xml;charset=utf-8'}));
  try {
    const image = new Image();
    image.src = url;
    await image.decode();
    return image;
  } finally {
    URL.revokeObjectURL(url);
  }
}

let dashboardImageDownloadUrl: string | null = null;

async function exposeDashboardPng(canvas: HTMLCanvasElement, width: number, height: number,ensureFresh:()=>void) {
  const blob = await new Promise<Blob>((resolve, reject) => canvas.toBlob(value => {
    if (value) resolve(value);
    else reject(new Error('浏览器无法打包屏幕 PNG。'));
  }, 'image/png'));
  ensureFresh();
  const url = URL.createObjectURL(blob);
  const link = document.getElementById('dashboard-image-download') as HTMLAnchorElement | null;
  const preview = document.getElementById('dashboard-final-preview-image') as HTMLImageElement | null;
  if (!link || !preview) {
    URL.revokeObjectURL(url);
    throw new Error('布局页没有最终图片预览入口。');
  }
  const oldUrl = dashboardImageDownloadUrl;
  link.href = url;
  link.download = `dashboard-layout-${width}x${height}.png`;
  preview.src = url;
  const previewSection = document.getElementById('dashboard-final-preview');
  if (previewSection) previewSection.hidden = false;
  const row = document.getElementById('dashboard-image-download-row');
  if (row) row.hidden = false;
  dashboardImageDownloadUrl = url;
  if (oldUrl) URL.revokeObjectURL(oldUrl);
}

async function renderDashboardFrame(
  root: HTMLElement,
  profile: NonNullable<ReturnType<typeof imageTargetProfile>>,
): Promise<Uint8Array> {
  await loadDashboardTextFonts();
  if(!root.isConnected)throw new Error('布局预览已更新，请重新生成。');
  const sourceSnapshot=captureDashboardSnapshot(buildDashboardRenderPlan(root,profile.width,profile.height));
  const dashboard = createDashboardExport(root, profile.width, profile.height);
  await loadDashboardTextFonts(dashboard.textRuns);
  const image = await loadDashboardSvgImage(dashboard.svg);
  const textCanvas = document.createElement('canvas');
  textCanvas.width = profile.width; textCanvas.height = profile.height;
  const textContext = textCanvas.getContext('2d');
  if (!textContext) throw new Error('浏览器无法创建布局文字画布。');
  textContext.imageSmoothingEnabled = false;
  textContext.drawImage(image, 0, 0, profile.width, profile.height);
  const textMasks = drawDashboardTextRuns(textContext, dashboard.textRuns, profile.width, profile.height);
  let dividerCoverage: Uint8Array | undefined;
  if (dashboard.dividerMaskSvg) {
    const maskImage = await loadDashboardSvgImage(dashboard.dividerMaskSvg);
    const maskCanvas = document.createElement('canvas');
    maskCanvas.width = profile.width;
    maskCanvas.height = profile.height;
    const maskContext = maskCanvas.getContext('2d', {willReadFrequently: true});
    if (!maskContext) throw new Error('无法创建分隔线遮罩。');
    maskContext.drawImage(maskImage, 0, 0, profile.width, profile.height);
    const rgba = maskContext.getImageData(0, 0, profile.width, profile.height).data;
    dividerCoverage = new Uint8Array(profile.width * profile.height);
    for (let i = 0; i < dividerCoverage.length; i++) dividerCoverage[i] = rgba[i * 4 + 3];
  }
  const canvas = document.createElement('canvas');
  const frame = await prepareDashboardFrame(textCanvas, canvas, profile, textMasks, dividerCoverage);
  const ensureFresh=()=>requireFreshDashboardSnapshot(sourceSnapshot,root,()=>buildDashboardRenderPlan(root,profile.width,profile.height));
  ensureFresh();
  await exposeDashboardPng(canvas, profile.width, profile.height,ensureFresh);
  ensureFresh();
  return frame;
}

document.addEventListener('msp:dashboard-preview-request', (rawEvent: Event) => {
  const {root} = (rawEvent as CustomEvent<{root: HTMLElement}>).detail ?? {};
  const status = document.getElementById('dashboard-send-status');
  const button = document.getElementById('preview-dashboard') as HTMLButtonElement | null;
  if (!root?.isConnected) { if (status) status.textContent = '布局预览已更新，请重新点击生成预览。'; return; }
  if (button?.disabled) return;
  if (button) button.disabled = true;
  const profile = imageTargetProfile() ?? DISPLAY_PROFILES['gdey075t7-gray4'];
  if (status) status.textContent = `正在生成 ${profile.width}×${profile.height} 本地屏幕预览…`;
  void renderDashboardFrame(root, profile).then(() => {
    if (status) status.textContent = '本地屏幕预览已生成；此操作没有连接、上传或刷新设备。';
  }).catch(error => {
    if (status) status.textContent = error instanceof Error ? error.message : '屏幕预览生成失败。';
  }).finally(() => { if (button?.isConnected) button.disabled = false; });
});

document.addEventListener('msp:dashboard-send-request', (rawEvent: Event) => {
  const {root} = (rawEvent as CustomEvent<{root: HTMLElement}>).detail ?? {};
  const setStatus = (message: string) => {
    const status = document.getElementById('dashboard-send-status');
    if (status) status.textContent = message;
  };
  const current = client;
  const profile = imageTargetProfile();
  if (!root?.isConnected) { setStatus('布局预览已更新，请重新点击发送。'); return; }
  if (!current || !authenticated || !current.isConnected) { setStatus('请先连接并认证 ESP，再发送布局。'); return; }
  if (deviceOperationBusy() || libraryBusy) { setStatus('设备正在处理其他操作，请完成后重试。'); return; }
  if (!current.supportsImageLibrary) { setStatus('当前固件不支持图片库发送，请先升级固件。'); return; }
  if (!hasUsableScreen() || !profile || !current.canUploadImageProfile(profile.id) || !current.canRefreshProfile(profile.id)) {
    setStatus('设备未确认当前屏型的图片上传与刷新能力；布局未发送。'); return;
  }

  const token = generation;
  const cancelled = () => token !== generation || current !== client || !current.isConnected;
  busy = true;
  updateButtons();
  setStatus(`正在按 ${profile.width}×${profile.height} 生成屏幕图片…`);
  void (async () => {
    let stage: '生成' | '上传' | '刷新' = '生成';
    try {
      const frame = await renderDashboardFrame(root, profile);
      if (cancelled()) throw new Error('连接已中断；布局图片尚未发送。');
      if(current.supportsDashboardRendererControl){
        setStatus('正在停止屏幕刷新，准备发送静态布局图片…');
        const stopped=await current.setDashboardRendererEnabled(false);
        if(cancelled())throw new Error('连接已变化；静态布局图片尚未发送。');
        dashboardRenderKnownRunning=stopped.running;dashboardNeedsApply=true;
        dashboardRenderScreenRefreshing=stopped.refreshing;
        publishDashboardRendererState(stopped.running,true,stopped.refreshing
          ?'自动更新已暂停，正在完成当前这次更新。'
          :'已暂停仪表盘自动更新；静态图片操作后需重新发送布局。','ready');
      }
      setStatus('屏幕图片已生成，可下载 PNG 检查；正在准备发送到设备…');

      await waitForDeviceStatePoll();
      let snapshot = await current.readImageLibrary();
      libraryKnown = true; libraryCount = snapshot.count;
      if (cancelled()) throw new Error('连接已中断；未修改图片库。');
      if ([1, 2, 5].includes(snapshot.state)) throw new Error('设备图片库仍在处理上一项任务，请稍后重试。');
      for (const previous of snapshot.items.filter((item: LibraryItem) => item.name === DASHBOARD_DEMO_IMAGE_NAME)) {
        setStatus('正在替换上一张仪表盘演示图…');
        await current.manageImage('delete', previous.id, cancelled);
      }
      if (cancelled()) throw new Error('连接已中断；上一张演示图可能已删除，请确认设备状态后重试。');
      snapshot = await current.readImageLibrary();
      libraryKnown = true; libraryCount = snapshot.count;
      if (snapshot.items.some((item: LibraryItem) => item.name === DASHBOARD_DEMO_IMAGE_NAME)) {
        throw new Error('旧演示图未能删除，已停止发送；设备上的其他图片未修改。');
      }
      if (snapshot.count >= IMAGE_CAPACITY) throw new Error('设备图片库已满；未删除或覆盖其他图片，请先从图片库清理空间。');

      stage = '上传';
      setStatus('正在计算校验值并上传布局图片…');
      const digest = await sha256(frame);
      await current.transferImage(frame, profile.id, digest, progress => {
        if (cancelled()) return;
        setStatus(progress.phase === 'sending'
          ? `正在上传布局图片：${Math.floor(progress.sentBytes / progress.totalBytes * 100)}%`
          : '图片已发送，设备正在校验并保存…');
      }, cancelled, DASHBOARD_DEMO_IMAGE_NAME);
      if (cancelled()) throw new Error('连接已中断；请重新连接确认布局图片是否已保存。');

      snapshot = await current.readImageLibrary();
      libraryKnown = true; libraryCount = snapshot.count;
      publishLibrary(snapshot);
      const imageRecord = snapshot.items.find((item: LibraryItem) => item.name === DASHBOARD_DEMO_IMAGE_NAME && item.profile === profile.id);
      if (!imageRecord) throw new Error('上传已结束，但设备图片库未读回演示图记录；未触发刷新。');

      stage = '刷新';
      setStatus('布局图片已保存，正在执行全屏刷新…');
      if(!weatherProxyIp)throw new Error('设备尚未取得 Wi-Fi 地址，布局图片已保存但尚未刷新。');
      if(cancelled())throw new Error('连接已中断；布局图片已保存但尚未刷新。');
      const result = await current.manageImage('show', imageRecord.id, cancelled);
      if (result.state !== 3 || result.displayed !== imageRecord.id) throw new Error('设备未确认布局图片刷新完成。');
      if (cancelled()) return;
      try {
        snapshot = await current.readImageLibrary();
        libraryKnown = true; libraryCount = snapshot.count;
        publishLibrary(snapshot);
      } catch { /* Display success remains authoritative. */ }
      setStatus('设备已确认全屏刷新。屏幕控制器已执行关电与深睡指令；底座保持联网。');
    } catch (error) {
      if (token === generation && current === client) {
        const failure = error as Error;
        if (failure instanceof ImageOperationError && failure.snapshot) publishLibrary(failure.snapshot);
        if (stage !== '生成') {
          try {
            const latest = await current.readImageLibrary();
            libraryKnown = true; libraryCount = latest.count;
            libraryBusy = [1, 2, 5].includes(latest.state);
            publishLibrary(latest);
            if (libraryBusy) scheduleLibraryPoll();
          } catch { /* Do not disconnect or replace the specific operation error. */ }
        }
        setStatus(stage === '刷新'
          ? `刷新未获设备确认：${failure.message || '未知错误'}；请检查屏幕，当前显示状态可能未确认。`
          : failure.message || '布局图片生成或上传失败；其他图片未主动更改。');
      }
    } finally {
      if (token === generation && current === client) {
        busy = false;
        updateButtons();
      }
    }
  })();
});

document.addEventListener('msp:dashboard-render-control', ((event:CustomEvent<{enabled:boolean}>)=>{
  void requestDashboardRenderControl(event.detail?.enabled===true);
}) as EventListener);

function screensaverMinute(value:string):number { const [h,m]=value.split(':').map(Number); return h*60+m; }
function screensaverContainsMinute(minute:number,start:number,end:number){
  return start<end?minute>=start&&minute<end:minute>=start||minute<end;
}
function screensaverCurrentMinute():number|null{
  const zone=(document.querySelector<HTMLElement>('.screensaver-editor')?.dataset.timeZone??'').trim();
  if(!zone)return null;
  try{
    const parts=new Intl.DateTimeFormat('en-GB',{timeZone:zone,hour:'2-digit',minute:'2-digit',hourCycle:'h23'}).formatToParts(new Date());
    const hour=Number(parts.find(part=>part.type==='hour')?.value),minute=Number(parts.find(part=>part.type==='minute')?.value);
    return Number.isInteger(hour)&&Number.isInteger(minute)?hour*60+minute:null;
  }catch{return null;}
}
let screensaverClockReady=false;
let screensaverSettings:{start:number;end:number;imageId:number;enabled:boolean}|null=null;
let screensaverImageName='';
let screensaverSavedImageName='';
let screensaverConfigAvailable=false;
let screensaverBuiltinReady=false;
let screensaverPreviewRequest=0;
const screensaverDefaultValue='default';
const screensaverDefaultImageId=0xFFFFFFFF;
let screensaverConfigReadPending=false;
let screensaverDraft:{start:string;end:string;imageValue:string}|null=null;
let screensaverDraftDirty=false;
let screensaverSavePending=false;
function requestScreensaverConfigReadWhenSafe(){
  const route=location.hash.slice(1).split(/[?&]/,1)[0]||'home';
  if(route!=='screensaver'){screensaverConfigReadPending=false;return;}
  if(userIsEditingField()){screensaverConfigReadPending=true;return;}
  screensaverConfigReadPending=false;
  document.dispatchEvent(new Event('msp:screensaver-config-read'));
}
document.addEventListener('focusout',()=>{if(screensaverConfigReadPending)window.setTimeout(requestScreensaverConfigReadWhenSafe,0);});
function screensaverTimeLabel(value:number){return `${String(Math.floor(value/60)).padStart(2,'0')}:${String(value%60).padStart(2,'0')}`;}
function screensaverToggleDisabled(){
  const currentlyEnabled=screensaverSettings?.enabled===true;
  const select=document.getElementById('screensaver-image') as HTMLSelectElement|null;
  const option=select?.selectedOptions[0];
  const selectedBuiltin=select?.value===screensaverDefaultValue;
  const imageReady=selectedBuiltin?client?.supportsScreensaverDefaultImage===true&&screensaverBuiltinReady:
    Number(select?.value)>0&&option?.dataset.unavailable!=='true';
  return !client?.supportsScreensaver||!screensaverConfigAvailable||screensaverSavePending||(!currentlyEnabled&&(!screensaverClockReady||!imageReady));
}
function updateScreensaverControls(){
  const select=document.getElementById('screensaver-image') as HTMLSelectElement|null;
  const selectedBuiltin=select?.value===screensaverDefaultValue;
  const selectedUnavailable=select?.selectedOptions[0]?.dataset.unavailable==='true';
  const selectedId=selectedBuiltin&&client?.supportsScreensaverDefaultImage?screensaverDefaultImageId:Number(select?.value)||0;
  const save=document.getElementById('screensaver-save') as HTMLButtonElement|null;
  if(save){save.disabled=!client?.supportsScreensaver||!screensaverConfigAvailable||!screensaverClockReady||!selectedId||selectedUnavailable||(selectedBuiltin&&!screensaverBuiltinReady)||screensaverSavePending;save.textContent='保存设置';}
  const toggle=document.getElementById('screensaver-enabled') as HTMLInputElement|null;
  if(toggle)toggle.disabled=screensaverToggleDisabled();
  const upload=document.getElementById('screensaver-upload') as HTMLButtonElement|null;
  if(upload)upload.textContent='上传自定义图片';
}
function captureScreensaverDraft(){
  const start=document.getElementById('screensaver-start') as HTMLInputElement|null;
  const end=document.getElementById('screensaver-end') as HTMLInputElement|null;
  const image=document.getElementById('screensaver-image') as HTMLSelectElement|null;
  if(!start||!end||!image)return;
  screensaverDraft={start:start.value,end:end.value,imageValue:image.value};
  screensaverDraftDirty=true;
  updateScreensaverControls();
  const status=document.getElementById('screensaver-status');
  if(status)status.textContent='有未保存更改；点击“保存设置”后才会应用到设备。';
  paintScreensaverSummary();
}
function paintScreensaverSummary(){
  const summary=document.getElementById('screensaver-summary-text');
  if(summary){summary.textContent=!screensaverConfigAvailable?'当前固件暂不支持':screensaverSettings
    ?`${screensaverSettings.enabled?'已开启':'已关闭'} · ${screensaverSavedImageName||'未设置图片'} · ${screensaverTimeLabel(screensaverSettings.start)}–${screensaverTimeLabel(screensaverSettings.end)}${screensaverDraftDirty?' · 有未保存更改，设备仍使用已保存设置':''}`
    :'设备设置未读取';}
  const toggle=document.getElementById('screensaver-enabled') as HTMLInputElement|null;
  if(toggle&&screensaverSettings)toggle.checked=screensaverSettings.enabled;
}
async function saveScreensaverConfig(enabled:boolean,showSavedMessage:boolean){
  const current=client,token=generation;
  const status=document.getElementById('screensaver-status');
  const start=document.getElementById('screensaver-start') as HTMLInputElement|null;
  const end=document.getElementById('screensaver-end') as HTMLInputElement|null;
  const image=document.getElementById('screensaver-image') as HTMLSelectElement|null;
  const imageValue=image?.value??'';
  if(!current||!authenticated||!current.isConnected)throw new Error('请连接并认证设备后设置夜间屏保。');
  if(!current.supportsScreensaver)throw new Error('当前固件不支持夜间屏保设置，请升级固件。');
  if(enabled&&!screensaverClockReady)throw new Error('请先添加时间日期组件并保存其设置，再启用夜间屏保。');
  if(enabled&&imageValue===screensaverDefaultValue&&!current.supportsScreensaverDefaultImage)throw new Error('当前固件未内置夜间屏保图片，请升级固件。');
  if(imageValue===screensaverDefaultValue&&!screensaverBuiltinReady)throw new Error('设备内置夜间屏保资源尚未就绪，请重新读取设置或升级固件。');
  const selectedImage=imageValue===screensaverDefaultValue&&current.supportsScreensaverDefaultImage?screensaverDefaultImageId:(imageValue&&imageValue!==screensaverDefaultValue?Number(imageValue):screensaverSettings?.imageId??0);
  const startMinute=start?screensaverMinute(start.value):screensaverSettings?.start;
  const endMinute=end?screensaverMinute(end.value):screensaverSettings?.end;
  if(startMinute===undefined||endMinute===undefined||startMinute===endMinute)throw new Error('开始和结束时间不能相同。');
  if(enabled&&!selectedImage)throw new Error('请先选择夜间屏保图片。');
  const now=screensaverCurrentMinute();
  const wasInsideSavedWindow=screensaverSettings?.enabled===true&&now!==null&&
    screensaverContainsMinute(now,screensaverSettings.start,screensaverSettings.end);
  const remainsInsideNewWindow=enabled&&now!==null&&screensaverContainsMinute(now,startMinute,endMinute);
  const forceDashboardResume=wasInsideSavedWindow&&!remainsInsideNewWindow&&current.supportsDashboardRendererControl;
  if(status&&showSavedMessage)status.textContent=forceDashboardResume?'正在停止自动刷新，保存新时段后发送仪表盘首帧…':'正在保存…';
  screensaverSavePending=true;updateScreensaverControls();
  let rendererStopped=false,configurationSaved=false;
  try{
    if(forceDashboardResume){
      await current.setDashboardRendererEnabled(false);
      rendererStopped=true;
    }
    await current.imageLibraryRequest({op:'screensaver-config',start:startMinute,end:endMinute,imageId:selectedImage,enabled});
    if(token!==generation||current!==client)return;
    configurationSaved=true;
    screensaverSettings={start:startMinute,end:endMinute,imageId:selectedImage,enabled};
    if(image&&image.selectedOptions[0])screensaverImageName=screensaverSavedImageName=image.value===screensaverDefaultValue
      ?current.supportsScreensaverRandomBuiltins?'随机内置屏保':'固件内置 · 江南水乡'
      :image.selectedOptions[0].dataset.previewName??image.selectedOptions[0].textContent??screensaverImageName;
    screensaverDraft=null;screensaverDraftDirty=false;
    paintScreensaverSummary();
    if(rendererStopped){
      const result=await current.setDashboardRendererEnabled(true);
      rendererStopped=false;
      dashboardRenderKnownRunning=result.running;dashboardRenderScreenRefreshing=result.refreshing;dashboardNeedsApply=false;dashboardConfigPauseMessage='';dashboardConfigPauseDeviceId='';
      const frameConfirmed=await waitForDashboardFirstFrame(current,token);
      if(status&&showSavedMessage)status.textContent=frameConfirmed
        ?'新时段已保存；当前时间不在屏保时段内，已停止自动刷新并发送仪表盘首帧。'
        :'新时段已保存；已触发仪表盘首帧更新，请检查屏幕并重新读取状态。';
    }else if(status&&showSavedMessage)status.textContent=enabled?'夜间屏保设置已保存。':'夜间屏保已关闭。';
  }catch(error){
    if(rendererStopped&&token===generation&&current===client){
      try{
        const result=await current.setDashboardRendererEnabled(true);
        rendererStopped=false;
        dashboardRenderKnownRunning=result.running;dashboardRenderScreenRefreshing=result.refreshing;
      }catch(restartError){
        if(configurationSaved)throw new Error(`设置已保存，但仪表盘刷新未能启动（${restartError instanceof Error?restartError.message:'未知错误'}）；请到“整体布局”点击“开始自动更新”。`);
      }
    }
    throw error;
  }finally{
    if(rendererStopped&&current.isConnected){
      try{const result=await current.setDashboardRendererEnabled(true);dashboardRenderKnownRunning=result.running;dashboardRenderScreenRefreshing=result.refreshing;}
      catch{/* The settings save error remains the primary result; the UI can restart rendering manually. */}
    }
    screensaverSavePending=false;updateScreensaverControls();
  }
}
const screensaverConfigRead=()=>{
  const current=client,token=generation;
  const status=document.getElementById('screensaver-status');
  if(userIsEditingField()){screensaverConfigReadPending=true;return;}
  const interactionRevision=userInteractionRevision;
  if(!current||!authenticated||!current.isConnected){if(status)status.textContent='连接并认证设备后读取夜间屏保设置和设备图库。';return;}
  if(status)status.textContent='正在读取夜间屏保设置和设备图库…';
  const configRead=current.supportsScreensaver?current.imageLibraryRequest({op:'screensaver-config'}):Promise.resolve(null);
  const galleryRead=current.supportsImageLibrary?current.readImageLibrary():Promise.resolve({items:[] as LibraryItem[]});
  if(!current.supportsScreensaver){
    screensaverConfigAvailable=false;screensaverClockReady=false;
    screensaverSettings={start:60,end:360,imageId:0,enabled:false};
    screensaverBuiltinReady=false;
  }
  void Promise.allSettled([configRead,galleryRead]).then(results=>{
    if(token!==generation||current!==client)return;
    if(userInteractionRevision!==interactionRevision||userIsEditingField()){
      screensaverConfigReadPending=true;
      if(!userIsEditingField())window.setTimeout(requestScreensaverConfigReadWhenSafe,0);
      return;
    }
    const [configResult,galleryResult]=results;
    const config=configResult.status==='fulfilled'?configResult.value:null;
    const configError=configResult.status==='rejected'?(configResult.reason instanceof Error?configResult.reason.message:'设置读取失败'):'';
    const galleryError=galleryResult.status==='rejected'?(galleryResult.reason instanceof Error?galleryResult.reason.message:'图库读取失败'):'';
    if(config){
      screensaverConfigAvailable=true;
      screensaverClockReady=config.screensaverClockReady===true;
      screensaverBuiltinReady=current.supportsScreensaverDefaultImage&&
        (config.screensaverBuiltinReady===undefined||config.screensaverBuiltinReady===true);
      screensaverSettings={start:config.screensaverStart??60,end:config.screensaverEnd??360,imageId:config.screensaverImageId??0,enabled:config.screensaverEnabled===true};
      const gate=document.getElementById('screensaver-clock-gate');if(gate)gate.hidden=screensaverClockReady;
      const start=document.getElementById('screensaver-start') as HTMLInputElement|null;
      const end=document.getElementById('screensaver-end') as HTMLInputElement|null;
      if(start)start.value=screensaverDraft?.start??screensaverTimeLabel(screensaverSettings.start);
      if(end)end.value=screensaverDraft?.end??screensaverTimeLabel(screensaverSettings.end);
    }else if(current.supportsScreensaver){
      screensaverConfigAvailable=false;screensaverBuiltinReady=false;
    }
    const items=galleryResult.status==='fulfilled'?galleryResult.value.items as LibraryItem[]:[];
    screensaverSavedImageName=screensaverSettings?.imageId===screensaverDefaultImageId
      ?current.supportsScreensaverRandomBuiltins?'随机内置屏保':'固件内置 · 江南水乡'
      :screensaverSettings?.imageId
      ?items.find(item=>item.id===screensaverSettings?.imageId)?.name??'设备图库图片'
      :'未设置图片';
    const select=document.getElementById('screensaver-image') as HTMLSelectElement|null;
    if(select&&galleryResult.status==='fulfilled'){
      select.replaceChildren();
      if(current.supportsScreensaverDefaultImage){
        const randomSet=current.supportsScreensaverRandomBuiltins;
        const defaultOption=new Option(randomSet?'随机内置屏保':'默认图片 · 江南水乡（固件内置）',screensaverDefaultValue);
        defaultOption.dataset.defaultScreensaver='true';
        defaultOption.dataset.previewName=randomSet?'随机内置屏保':'江南水乡';
        defaultOption.disabled=!screensaverBuiltinReady;
        select.add(defaultOption);
      }else if(current.supportsScreensaver){
        const unavailableBuiltin=new Option('随机内置屏保 · 请升级固件至 0.5.306','builtin-unavailable');
        unavailableBuiltin.disabled=true;
        select.add(unavailableBuiltin);
      }
      for(const item of items){const option=new Option(item.name,String(item.id));option.dataset.previewName=item.name;select.add(option);}
      const configuredId=screensaverSettings?.imageId??0;
      if(configuredId&&configuredId!==screensaverDefaultImageId&&!items.some(item=>item.id===configuredId)){
        const unavailable=new Option(`已保存图片未在设备图库中找到（${configuredId}）`,String(configuredId));
        unavailable.dataset.unavailable='true';select.add(unavailable);
      }
      const uploadedId=sessionStorage.getItem('msp-screensaver-uploaded-image-id');
      if(uploadedId&&items.some(item=>item.id===Number(uploadedId))){select.value=uploadedId;screensaverDraft={start:screensaverDraft?.start??screensaverTimeLabel(screensaverSettings?.start??60),end:screensaverDraft?.end??screensaverTimeLabel(screensaverSettings?.end??360),imageValue:uploadedId};screensaverDraftDirty=true;sessionStorage.removeItem('msp-screensaver-uploaded-image-id');}
      else if(screensaverDraft&&Array.from(select.options).some(option=>option.value===screensaverDraft?.imageValue))select.value=screensaverDraft.imageValue;
      else if(screensaverSettings?.imageId&&items.some(item=>item.id===screensaverSettings?.imageId))select.value=String(screensaverSettings.imageId);
      else if(screensaverSettings?.imageId===screensaverDefaultImageId&&current.supportsScreensaverDefaultImage)select.value=screensaverDefaultValue;
      else if(configuredId&&select.querySelector<HTMLOptionElement>('option[data-unavailable="true"]'))select.value=String(configuredId);
      else if(current.supportsScreensaverDefaultImage&&screensaverBuiltinReady)select.value=screensaverDefaultValue;
      else select.value=items.length?String(items[0].id):'';
    }
    const selectedOption=select?.selectedOptions[0];
    screensaverImageName=selectedOption?.dataset.previewName??(current.supportsScreensaverRandomBuiltins?'随机内置屏保':'江南水乡');
    const title=document.getElementById('screensaver-selected-name');if(title)title.textContent=screensaverImageName;
    const selectedId=select?.value===screensaverDefaultValue?0:Number(select?.value)||0;
    updateScreensaverControls();
    if(status){
      if(!current.supportsScreensaver)status.textContent=configError||'当前固件不支持夜间屏保设置，请升级固件。';
      else if(configError)status.textContent=`设置读取失败：${configError}${galleryResult.status==='fulfilled'?'；设备图库已读取。':''}`;
      else if(galleryError)status.textContent=`设备图库读取失败：${galleryError}；可点击“重新读取图库”。`;
      else if(screensaverDraftDirty)status.textContent='有未保存更改；点击“保存设置”后才会应用到设备。';
      else if(!items.length)status.textContent='设备图库暂无图片；可上传自定义图片。';
      else status.textContent='设置保存到 ESP 后生效。';
    }
    paintScreensaverSummary();
    document.dispatchEvent(new CustomEvent('msp:screensaver-preview-read',{detail:{id:selectedId,name:screensaverImageName}}));
    if(!current.supportsImageLibrary&&status)status.textContent='设备图库暂不可读取；连接并认证支持图片库的设备后可选图库图片。';
  });
};
document.addEventListener('msp:screensaver-config-read',screensaverConfigRead);
document.addEventListener('msp:device-authenticated',()=>{
  requestScreensaverConfigReadWhenSafe();
});
document.addEventListener('msp:screensaver-preview-read',((event:CustomEvent<{id:number;name:string}>)=>{
  const current=client,token=generation,preview=document.getElementById('screensaver-preview') as HTMLImageElement|null;
  const builtinGrid=document.getElementById('screensaver-preview-builtins') as HTMLDivElement|null;
  if(!preview||!event.detail)return;
  const request=++screensaverPreviewRequest;
  updateScreensaverControls();
  if(!event.detail.id){
    const randomSet=current?.supportsScreensaverRandomBuiltins===true;
    if(builtinGrid)builtinGrid.hidden=!randomSet;
    preview.hidden=randomSet;
    if(!randomSet){preview.src=screensaverLegacyDefaultImage;preview.alt='固件内置江南水乡夜间屏保预览';}
    if(current?.supportsScreensaver){const status=document.getElementById('screensaver-status');if(status)status.textContent=screensaverDraftDirty?'有未保存更改；点击“保存设置”后才会应用到设备。':screensaverBuiltinReady?randomSet?'每次进入夜间屏保时随机显示一张，共 5 张。':'内置江南水乡图片已就绪。':'设备内置屏保资源未就绪；可重新读取设置。';}
    return;
  }
  if(builtinGrid)builtinGrid.hidden=true;
  preview.hidden=false;
  if(!current?.supportsImageLibrary)return;
  const status=document.getElementById('screensaver-status');
  if(current.supportsScreensaver&&status&&!screensaverDraftDirty)status.textContent='设置保存到 ESP 后生效。';
  void current.readImagePreview(event.detail.id).then(png=>{
    const select=document.getElementById('screensaver-image') as HTMLSelectElement|null;
    if(token!==generation||current!==client||request!==screensaverPreviewRequest||!preview.isConnected||select?.value!==String(event.detail.id))return;
    preview.src=png;
    preview.alt=`${event.detail.name}夜间屏保预览`;
  }).catch(error=>{if(token===generation&&request===screensaverPreviewRequest&&preview.isConnected){const status=document.getElementById('screensaver-status');if(status)status.textContent=`无法读取“${event.detail.name}”的设备图片预览：${error instanceof Error?error.message:'读取失败'}`;}});
}) as EventListener);
document.addEventListener('msp:screensaver-config-save',()=>{
  void saveScreensaverConfig(true,true).catch(error=>{const status=document.getElementById('screensaver-status');if(status)status.textContent=error instanceof Error?error.message:'保存夜间屏保设置失败';});
});
document.addEventListener('input',event=>{const target=event.target as HTMLElement;if(target.id==='screensaver-start'||target.id==='screensaver-end')captureScreensaverDraft();});
document.addEventListener('change',event=>{
  const target=event.target as HTMLElement;
  if(target.id==='screensaver-image'||target.id==='screensaver-start'||target.id==='screensaver-end')captureScreensaverDraft();
  if(target.id!=='screensaver-enabled')return;
  const toggle=target as HTMLInputElement;const requested=toggle.checked;toggle.disabled=true;
  void saveScreensaverConfig(requested,false).catch(error=>{toggle.checked=!requested;const summary=document.getElementById('screensaver-summary-text');if(summary)summary.textContent=`${screensaverSettings?.enabled?'已开启':'已关闭'} · ${error instanceof Error?error.message:'更新夜间屏保状态失败'}`;}).finally(()=>{if(toggle.isConnected)toggle.disabled=screensaverToggleDisabled();});
});

let dashboardRenderControlBusy=false;
async function requestDashboardRenderControl(enabled:boolean) {
  const status=document.getElementById('dashboard-render-status');
  const toggle=document.getElementById('dashboard-render-toggle') as HTMLButtonElement|null;
  const current=client,token=generation;
  const publish=(message:string)=>{if(status?.isConnected)status.textContent=message;};
  if(!current||!authenticated||!current.isConnected) {publish('请先连接并认证 ESP。');return;}
  if(!current.supportsDashboardRendererControl) {publish('当前固件不支持手动启动仪表盘渲染，请升级固件。');return;}
  if(dashboardRenderControlBusy) return;
  if(deviceOperationBusy()||libraryBusy) {publish('设备图片/屏幕事务仍在运行，请完成后再操作。');return;}
  if(deviceStatePolling) await waitForDeviceStatePoll();
  if(token!==generation||current!==client||!current.isConnected) {publish('连接已变化，请重新操作。');return;}
  dashboardRenderControlBusy=true;
  busy=true;
  updateButtons();
  if(toggle)toggle.disabled=true;
  if(enabled){dashboardRenderReadState='starting';publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply,'正在启动屏幕更新…','starting');}
  publish(enabled?'正在启动屏幕更新…':'正在停止自动更新…');
  try {
    if(token!==generation||current!==client||!current.isConnected) {publish('连接已变化，请重新操作。');return;}
    const result=await current.setDashboardRendererEnabled(enabled);
    if(token!==generation||current!==client)return;
    dashboardRenderKnownRunning=result.running;
    if(!enabled){dashboardRenderScreenRefreshing=result.refreshing;dashboardNeedsApply=false;dashboardConfigPauseMessage='';dashboardConfigPauseDeviceId='';const message=result.refreshing?'自动更新已关闭，正在完成当前这次更新。':'自动更新已停止。';publish(message);publishDashboardRendererState(false,false,message,'ready');return;}
    dashboardRenderScreenRefreshing=result.refreshing;
    publish('正在更新屏幕…');
    const deadline=Date.now()+300000;
    while(Date.now()<deadline&&token===generation&&current===client&&current.isConnected){
      await new Promise<void>(resolve=>window.setTimeout(resolve,2000));
      if(token!==generation||current!==client||!current.isConnected)return;
      const snapshot=await current.imageLibraryRequest({op:'status'});
      if(snapshot.op!==5)throw new Error('设备状态已切换，请检查实屏并重新读取设备状态。');
      dashboardRenderScreenRefreshing=typeof snapshot.dashboardRefreshing==='boolean'
        ?snapshot.dashboardRefreshing
        :snapshot.dashboardRunning===true&&snapshot.op===5&&snapshot.state===3&&snapshot.error===0;
      publishDashboardRendererState(dashboardRenderKnownRunning,false,'正在更新屏幕…','starting');
      if(snapshot.state===3&&snapshot.error===0){dashboardRenderKnownRunning=snapshot.dashboardRunning??true;dashboardRenderReadState='ready';dashboardNeedsApply=false;dashboardConfigPauseMessage='';dashboardConfigPauseDeviceId='';const message=dashboardRenderKnownRunning?'屏幕已更新；自动更新已开启。':'屏幕已更新；自动更新当前未开启。';publish(message);publishDashboardRendererState(dashboardRenderKnownRunning,false,message,'ready');return;}
      if(snapshot.state===4){dashboardRenderKnownRunning=snapshot.dashboardRunning??dashboardRenderKnownRunning;throw new Error(snapshot.op===5 && snapshot.error===10 ? '仪表盘绘制失败，自动更新已停止。' : libraryError(snapshot.error));}
    }
    if(token===generation&&current===client){dashboardRenderReadState='unconfirmed';const message='暂未确认屏幕更新结果；点击“重新读取状态”再次查询。';publish(message);publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply,message,'unconfirmed');}
  } catch(error) {
    if(token===generation&&current===client){dashboardRenderReadState='ready';const message=error instanceof Error?error.message:'屏幕更新控制失败。';publish(message);publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply,message,'ready');}
  } finally {
    dashboardRenderControlBusy=false;
    publishDashboardRendererState(dashboardRenderKnownRunning,dashboardNeedsApply);
    if(token===generation&&current===client){busy=false;updateButtons();}
    if(toggle?.isConnected)toggle.disabled=false;
    resumeDashboardRenderStateRead();
  }
}

sendImage.addEventListener('click', async () => {
  if (!client || !authenticated || !imageFrame || !imageFrameProfileId || !client.canUploadImageProfile(imageFrameProfileId) || deviceOperationBusy() || imageSent) return;
  const current = client;
  const token = generation;
  const frame = imageFrame;
  const profileId = imageFrameProfileId;
  busy = true;
  imageProgress.hidden = false;
  imageProgress.value = 0;
  imageProgress.max = frame.byteLength;
  updateButtons();
  imageStatus.textContent = '正在计算校验值并建立安全图片传输';
  try {
    const digest = await sha256(frame);
    await current.transferImage(frame, profileId, digest, (progress: ImageTransferProgress) => {
      if (token !== generation) return;
      imageProgress.value = progress.phase === 'sending' ? Math.floor(progress.sentBytes * 0.95) : Math.floor(progress.totalBytes * 0.97);
      imageStatus.textContent = progress.phase === 'sending'
        ? `Wi-Fi 上传中：${Math.floor(progress.sentBytes / progress.totalBytes * 100)}%`
        : '数据已全部发送，正在校验并写入底座资源区…';
    }, () => token !== generation || client !== current, imageSource?.name ?? '图片');
    if (token !== generation) return;
    imageSent = true;
    imageProgress.value = frame.byteLength;
    imageStatus.textContent = `传输完成：${frame.byteLength.toLocaleString()} 字节已校验并保存。可在下方选择图片刷新到屏幕。`;
    if (current.supportsImageLibrary) {
      try {
        const snapshot = await renderImageLibrary(current, token);
        if (snapshot?.op === 1 && snapshot.state === 3 && snapshot.id) {
          if(sessionStorage.getItem('msp-upload-return-route')==='screensaver')sessionStorage.setItem('msp-screensaver-uploaded-image-id',String(snapshot.id));
          try {
            const name = snapshot.items.find((item: {id: number; name: string}) => item.id === snapshot.id)?.name;
            const hardware = element('dock-network').dataset.hardwareId ?? '';
            if (name) {
              const png=imageCanvas.toDataURL('image/png');
              await savePreview(hardware, snapshot.id, name, png);
              document.dispatchEvent(new CustomEvent('msp:preview-saved',{detail:{hardwareId:hardware,id:snapshot.id,name,png}}));
            }
          } catch { /* Preview failures cannot invalidate a confirmed device save. */ }
        }
      }
      catch { await close(); imageStatus.textContent = '图片已确认保存，列表读取失败；正在自动重连。'; }
    }
  } catch (error) {
    if (token === generation) {
      imageStatus.textContent = (error as Error).message || '传输失败；请重新连接后重试';
      if ((error as Error).name !== 'ImageUploadTransportError') await close();
    }
  } finally {
    if (token === generation) {
      busy = false;
      updateButtons();
    }
  }
});
