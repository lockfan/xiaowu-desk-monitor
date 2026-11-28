import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import './dashboard-targeted-fonts.css';
import {dashboardNumericGlyphLayout,loadTargetedFonts} from './dashboard-targeted-fonts.mjs';
import { bambuWidgetSvg } from './bambu-widget.mjs';
import {aiUsageSettingsMarkup, bindAIUsageSettings as bindAiPanel} from './ai-usage-panel';
import { aiUsageWidgetSvg } from './ai-usage-widget.mjs';
import { locationMarkup, bindLocation, type WeatherLocation } from './weather-location';
import { screensaverDefaultImage, screensaverDefaultImages } from './screensaver-assets';
import './main';
import './app.css';
import { move, fits, kinds } from './dashboard-model.mjs';
import { DASHBOARD_PRESETS, dashboardFirmwareCompatibility } from './dashboard-presets.mjs';
import { displaySummary } from './display-summary.mjs';
import { readPreview } from './preview-cache';
import { DISPLAY_PROFILES, getDisplayProfile, type DisplayProfileId } from './display-profile';
import { dashboardCalendarSvg } from './dashboard-calendar';
import { lunarAlmanacCurrentHour, lunarAlmanacDeviceSvg, lunarAlmanacEstimatedNow, lunarAlmanacMatchesCurrentDate, lunarAlmanacSampleSvg, lunarAlmanacShanghaiDate, lunarAlmanacUnavailableSvg } from './lunar-almanac-sample';
import { agendaTodaySvg } from './agenda-today.mjs';
import { gmailUnreadWidgetSvg } from './gmail-unread-widget.mjs';
import { DASHBOARD_GRID_COLUMNS, DASHBOARD_GRID_ROWS } from './dashboard-grid';
import { lookupWeatherCity, authorizeWifiSetup } from './main';
import { getAiUsageSnapshot, getBambuPrinterSnapshot, getClockSnapshot, getCountdownSnapshot, getDailyQuoteSnapshot, getAgendaTodaySnapshot, getGmailUnreadSnapshot, getLunarAlmanacSnapshot, getWeatherSnapshot, getWeatherSnapshotReadState, getComponentSnapshotErrors } from './weather-snapshot';
import { COUNTDOWN_ICON_OPTIONS, countdownAnniversarySvg, countdownCatalogExample, countdownConfigForSave, countdownDateFeedback, countdownIconFor, countdownIconSvg, countdownPresetValues, eventNameUnits, inferCountdownDefaults, isGregorianDate, localDateString, localizeCountdownPresetName as englishCountdownPresetName, sanitizeEventName } from './countdown-anniversary.mjs';
import { clearDailyQuoteFontMetrics, dailyQuoteSvg, updateDailyQuoteSvg } from './daily-quote.mjs';
import {weatherTemperatureLayout} from './weather-temperature-layout.mjs';
import type {ComponentConfigInstance,ComponentConfigLayoutEntry,ComponentConfigReadResponse,ComponentConfigInstanceChange,ComponentConfigCredentialChange} from './component-config-client';
import {socks5SaveAllowed} from './socks5-probe-policy.mjs';
type AgendaComponentRuntimeConfig={configured:boolean;source:'manual_http'|'todoist'|'dida365';privacy:boolean;language:'default'|'zh'|'en'};
type AgendaProviderCredentialConfig={provider:'todoist';clientId:string;refreshToken:string}|{provider:'dida365';apiToken:string};
type GmailUnreadCredentialConfig={id:string;refreshToken:string};
type ClockLanguage='zh'|'en';
function currentGlobalLanguage():ClockLanguage{
 const locale=(document.documentElement.lang||navigator.language||'zh-CN').trim().toLowerCase();
 return locale.startsWith('en')?'en':'zh';
}
function resolveDisplayLanguage(language?:string|null):ClockLanguage{
 return language==='zh'||language==='en'?language:currentGlobalLanguage();
}
function localizeCountdownPresetName(name:string,presetId?:string,language?:string|null){
 if(resolveDisplayLanguage(language)!=='en')return name;
 return englishCountdownPresetName(name,presetId);
}
type CountdownIcon='hourglass'|'graduation'|'cake'|'rings'|'heart'|'star'|'calendar';
type Widget = WeatherLocation & {id:string;kind:string;title:string;text:string;col:number;row:number;w:number;h:number;enabled:boolean;language?:ClockLanguage;timeZone?:string;temperatureUnit?:'c'|'f';locationMode?:'geo'|'city';city?:string;latitude?:number;longitude?:number;printerIp?:string;accessCode?:string;name?:string;date?:string;repeat?:boolean;mode?:'down'|'up';presetId?:string;startDate?:string;icon?:CountdownIcon;aiProvider?:'claude'|'codex';dailyQuoteMode?:'auto'|'custom';dailyQuoteLanguage?:'zh'|'en';dailyQuoteCustom?:string[];agendaPrivacy?:boolean;agendaManualItems?:AgendaManualUiItem[]};
const $ = <T extends HTMLElement = HTMLElement>(id:string) => document.getElementById(id) as T;
const old = document.querySelector('body > main')!;
// The product flow never presents manufacturing credentials. main.ts has
// already cached the legacy controls needed by the separate simple page.
$('pairing-inputs').remove();
const sections = Array.from(old.querySelectorAll(':scope > section'));
const pool = document.createElement('div'); pool.hidden=true; pool.id='legacy-pool'; document.body.append(pool); pool.append(old);
const app=document.createElement('div');app.id='app';document.body.prepend(app);
app.innerHTML=`<header class="app-header"><button id="back" class="secondary" type="button">返回</button><h1 id="page-title" tabindex="-1">Xiaowu Desk Monitor</h1><a href="#device">更多</a></header><main class="app-main" id="page"></main><p id="toast" role="status" aria-live="polite"></p><dialog id="work-mode-confirm" class="work-mode-confirm" aria-labelledby="work-mode-confirm-title" aria-describedby="work-mode-confirm-description"><h2 id="work-mode-confirm-title">确认切换工作模式</h2><p id="work-mode-confirm-description"></p><div class="actions"><button id="work-mode-cancel" class="secondary" type="button">取消</button><button id="work-mode-accept" type="button">确认切换</button></div></dialog>`;
const page=$('page');
let wifiSetupAuthorized=false;
type AgendaSourceMode='manual_http'|'todoist'|'dida365';
type AgendaManualUiItem={id:string;title:string;dueDate:string;dueTime:string;priority:'normal'|'high';completed:boolean;completedAtUtc:number;completedDate:string};
type DashboardState={version:number;mode:string;agendaSourceMode:AgendaSourceMode;widgets:Widget[]};
type UiLanguage='zh'|'en';
const dashboardComponentDescriptions:Record<string,{zh:string;en:string}>={
 weather:{zh:'查看当前天气和未来几小时预报，包括温度、空气质量、湿度和风力。',en:'See current weather and the hourly forecast, including temperature, air quality, humidity, and wind.'},
 clock:{zh:'查看当前时间、星期和日期，也可以设置时区。',en:'See the current time, day, and date, with a time zone you can choose.'},
 lunar_almanac:{zh:'查看农历日期、节气、每日宜忌和时辰信息。',en:'View lunar dates, solar terms, daily almanac, and traditional time periods.'},
 agenda_today:{zh:'查看今天的待办事项和完成情况。',en:'See today’s tasks and what you’ve completed.'},
 countdown_anniversary:{zh:'记录重要日期，查看还剩多少天或已经过去多久。',en:'Track important dates and see how long remains or how much time has passed.'},
 calendar:{zh:'查看整月日历和当天日期。',en:'View the monthly calendar and today’s date.'},
 bambu:{zh:'查看 Bambu 打印机的运行状态、打印进度和剩余时间。',en:'Check your Bambu printer’s status, print progress, and time remaining.'},
 ai_usage:{zh:'查看 Claude 或 ChatGPT Codex 的用量和剩余额度。',en:'Check usage and remaining limits for Claude or ChatGPT Codex.'},
 gmail_unread:{zh:'查看 Gmail 收件箱的未读邮件数。每台设备只能配置一个 Gmail 账户。',en:'See unread messages in your Gmail inbox. Each device can use one Gmail account.'},
 daily_quote:{zh:'每天显示一句语录，也可以填写自己的句子。',en:'See a quote each day, or add your own.'},
};
function dashboardComponentDescription(kind:string,language:UiLanguage=currentGlobalLanguage()):string{
 return dashboardComponentDescriptions[kind]?.[language]??(language==='en'?'Component information is unavailable.':'暂无组件简介。');
}
function dashboardSizeLabel(w:number,h:number,language:UiLanguage=currentGlobalLanguage()):string{
 return language==='en'?`Size: ${w}×${h} cells`:`占用 ${w}×${h} 格`;
}
let state:DashboardState={version:1,mode:'photos',agendaSourceMode:'manual_http',widgets:[]};
let deviceConfigState:'loading'|'ready'|'error'|'disconnected'='disconnected';
let deviceConfigMessage='连接并认证设备后读取配置。';
let deviceConfigSnapshot:ComponentConfigReadResponse|null=null;
let componentSaveRunning=false;
function componentEditingLocked(){return deviceConfigState!=='ready'||componentSaveRunning;}
function componentSettings(widget:Widget){
 const settings:Record<string,unknown>={};
 switch(widget.kind){
  case 'clock': settings.timeZone=widget.timeZone??'Asia/Shanghai';settings.language=resolveDisplayLanguage(widget.language);return settings;
  case 'weather': return {city:widget.city??'',latitude:widget.latitude??0,longitude:widget.longitude??0,coordinateSystem:widget.coordinateSystem??'WGS84',locationMode:widget.locationMode??'city',temperatureUnit:widget.temperatureUnit??'c',language:resolveDisplayLanguage(widget.language)};
  case 'bambu': return {name:widget.name??'',printerIp:widget.printerIp??'',language:resolveDisplayLanguage(widget.language)};
  case 'countdown_anniversary': return {name:widget.name??'',date:widget.date??'',startDate:widget.startDate??widget.date??'',repeat:widget.repeat===true,mode:widget.mode??'down',presetId:widget.presetId??'',icon:widget.icon??'calendar',language:resolveDisplayLanguage(widget.language)};
  case 'daily_quote': return {mode:widget.dailyQuoteMode??'auto',language:resolveDisplayLanguage(widget.dailyQuoteLanguage),custom:widget.dailyQuoteCustom??[]};
  case 'agenda_today': return {source:state.agendaSourceMode,privacy:widget.agendaPrivacy===true,language:resolveDisplayLanguage(widget.language),items:widget.agendaManualItems??[]};
  case 'gmail_unread': return {};
  case 'ai_usage': return {provider:widget.aiProvider??'claude',language:resolveDisplayLanguage(widget.language)};
  case 'calendar': return {language:resolveDisplayLanguage(widget.language)};
  case 'lunar_almanac': return {};
  default: return {};
 }
}
function widgetFromDevice(instance:ComponentConfigInstance,layout:ComponentConfigLayoutEntry):Widget{
 const s=instance.settings as Record<string,any>;const title=kinds[instance.kind as keyof typeof kinds]??instance.kind;
 const w:Widget={id:layout.id,kind:layout.kind,title,text:'',col:layout.col,row:layout.row,w:layout.w,h:layout.h,enabled:layout.enabled,language:layout.language};
 if(instance.kind==='clock')Object.assign(w,{timeZone:s.timeZone??'Asia/Shanghai',language:s.language??layout.language});
 if(instance.kind==='weather')Object.assign(w,{city:s.city??'',latitude:s.latitude,longitude:s.longitude,coordinateSystem:s.coordinateSystem,locationMode:s.locationMode??'city',temperatureUnit:s.temperatureUnit==='f'?'f':'c',language:s.language==='zh'||s.language==='en'?s.language:undefined});
 if(instance.kind==='bambu')Object.assign(w,{name:s.name??'',printerIp:s.printerIp??'',language:s.language==='en'?'en':'zh',accessCode:undefined});
 if(instance.kind==='countdown_anniversary')Object.assign(w,{name:s.name??'',date:s.date??'',startDate:s.startDate??s.date??'',repeat:s.repeat===true,mode:s.mode??'down',presetId:s.presetId??'',icon:s.icon??'calendar'});
 if(instance.kind==='daily_quote')Object.assign(w,{dailyQuoteMode:s.mode??'auto',dailyQuoteLanguage:s.language==='en'?'en':'zh',dailyQuoteCustom:Array.isArray(s.custom)?s.custom:[]});
 if(instance.kind==='agenda_today')Object.assign(w,{agendaPrivacy:s.privacy===true,language:s.language==='zh'||s.language==='en'?s.language:undefined,agendaManualItems:Array.isArray(s.items)?s.items:[]});
 if(instance.kind==='ai_usage')Object.assign(w,{aiProvider:s.provider==='codex'?'codex':'claude',language:s.language==='zh'||s.language==='en'?s.language:undefined});
 if(instance.kind==='calendar'||instance.kind==='lunar_almanac')Object.assign(w,{language:s.language??layout.language});
 return w;
}
function applyDeviceConfig(snapshot:ComponentConfigReadResponse){
 if(snapshot.layoutState==='partial'||snapshot.layoutState==='corrupt'||snapshot.layoutState==='unsupported')throw new Error(`设备组件配置${snapshot.layoutState}，已锁定编辑。`);
 if(snapshot.layoutState==='missing'&&(snapshot.instances.length||snapshot.layout?.length))throw new Error('设备报告配置缺失但仍含实例，状态不一致，已锁定编辑。');
 if(snapshot.layoutState==='empty'&&((snapshot.layout?.length??0)!==0||snapshot.instances.length))throw new Error('设备空布局包含数据，状态不一致，已锁定编辑。');
 if(snapshot.layoutState==='ready'&&!snapshot.layout)throw new Error('设备布局缺失，已锁定编辑。');
 const entries=snapshot.layout??[];const byId=new Map(snapshot.instances.map(i=>[i.id,i]));
 if(entries.length!==snapshot.instances.length||entries.some(e=>!byId.has(e.id))||snapshot.instances.some(i=>!entries.some(e=>e.id===i.id&&e.kind===i.kind)))throw new Error('设备布局与组件设置不一致，已锁定编辑。');
 const widgets=entries.map(e=>widgetFromDevice(byId.get(e.id)!,e));
 if(widgets.length>18||widgets.some(w=>!fits(widgets,w)))throw new Error('设备布局数据无效或超出占格范围，已锁定编辑。');
state={version:1,mode:state.mode,agendaSourceMode:(snapshot.instances.find(i=>i.kind==='agenda_today')?.settings.source as AgendaSourceMode)||'manual_http',widgets};
 deviceConfigSnapshot=snapshot;deviceConfigState='ready';deviceConfigMessage=snapshot.layoutState==='missing'?'设备尚未初始化组件配置；当前为空布局。':snapshot.layoutState==='empty'?'设备已保存空布局。':'配置来自当前设备。';
 document.dispatchEvent(new CustomEvent('msp:device-config-state',{detail:{state:deviceConfigState,message:deviceConfigMessage}}));
 if(route==='home'||route==='dashboard')render();
}
function deviceLayout(widgets:Widget[]):ComponentConfigLayoutEntry[]{return widgets.map(w=>({id:w.id,kind:w.kind,col:w.col,row:w.row,w:w.w,h:w.h,enabled:w.enabled,language:resolveDisplayLanguage(w.language)}));}
function deviceConfigBanner(){return `<div class="card" role="status"><strong>${deviceConfigState==='ready'?'ESP 组件配置':deviceConfigState==='loading'?'正在读取 ESP 配置':deviceConfigState==='disconnected'?'设备未连接':'ESP 配置不可用'}</strong><p>${esc(deviceConfigMessage)}</p></div>`;}
function componentChange(widget:Widget,credentials?:Record<string,ComponentConfigCredentialChange>):ComponentConfigInstanceChange{const schemas:Record<string,number>={clock:1,weather:1,bambu:3,countdown_anniversary:1,daily_quote:1,agenda_today:1,gmail_unread:2,ai_usage:2,calendar:1,lunar_almanac:1};return {op:'upsert',id:widget.id,kind:widget.kind,schema:schemas[widget.kind]??1,settings:componentSettings(widget),...(credentials?{credentials}:{})};}
function submitDeviceConfig(changes:ComponentConfigInstanceChange[],widgets:Widget[]):Promise<ComponentConfigReadResponse>{
 if(componentEditingLocked()||!deviceConfigSnapshot) return Promise.reject(new Error(deviceConfigMessage||'设备配置未就绪。'));
 const randomId=globalThis.crypto?.randomUUID?.().replaceAll('-','');
 const requestId=randomId??`${Date.now().toString(36)}${Math.floor(Math.random()*Number.MAX_SAFE_INTEGER).toString(36)}`;
 componentSaveRunning=true;const saveButton=$<HTMLButtonElement>('save-component');if(saveButton)saveButton.disabled=true;
 return new Promise<ComponentConfigReadResponse>((resolve,reject)=>document.dispatchEvent(new CustomEvent('msp:component-config-submit',{detail:{expectedRevision:deviceConfigSnapshot!.revision,requestId,changes,layout:deviceLayout(widgets),resolve:(value:ComponentConfigReadResponse)=>{componentSaveRunning=false;try{applyDeviceConfig(value);resolve(value);}catch(error){deviceConfigState='error';deviceConfigMessage=error instanceof Error?error.message:'设备读回校验失败。';reject(error);}},reject:(error:Error)=>{componentSaveRunning=false;reject(error);}}}))).finally(()=>{componentSaveRunning=false;const saveButton=$<HTMLButtonElement>('save-component');if(saveButton)saveButton.disabled=deviceConfigState!=='ready';});
}
document.addEventListener('msp:device-config-state',((event:CustomEvent<{state:'loading'|'ready'|'error'|'disconnected';message:string;snapshot?:ComponentConfigReadResponse}>)=>{deviceConfigState=event.detail.state;deviceConfigMessage=event.detail.message;if(event.detail.snapshot&&event.detail.state==='ready'){try{applyDeviceConfig(event.detail.snapshot);return;}catch(error){deviceConfigState='error';deviceConfigMessage=error instanceof Error?error.message:'设备配置无效。';}}if(deviceConfigState==='disconnected'){deviceConfigSnapshot=null;state={version:1,mode:'photos',agendaSourceMode:'manual_http',widgets:[]};draftWidget=null;}if(route==='home'||route==='dashboard'||route==='component'||route==='catalog')render();}) as EventListener);
let active='clock', pendingRouteNotice='';
let gmailSessionPollTimer:ReturnType<typeof window.setTimeout>|undefined;
let gmailOAuthRun=0;
let gmailComponentSavePending=false;
let toastTimer=0;
let draftWidget:Widget|null=null;
let weatherUnitDraftTouchedId:string|null=null;
let draftAction:'add'|'edit'='add';
let draftFromCatalog=false;
let editingWidgetId:string|null=null;
let draftPlacementNotice='';
let pendingAddCell:{col:number;row:number}|null=null;
let route='home';
let socks5ProxyConfig:{enabled:boolean;host:string;port:number;username:string;passwordConfigured:boolean}|null=null;
let socks5ProxyDraftRevision=0;
let socks5ProxyProbedRevision=-1;
let socks5ProxyProbePending=false;

function updateSocks5ProxyButtons(){
 const enabled=$<HTMLInputElement>('socks5-enabled'),probe=$<HTMLButtonElement>('socks5-probe'),save=$<HTMLButtonElement>('socks5-save');
 if(!enabled||!probe||!save)return;
 if(enabled.disabled){probe.disabled=true;save.disabled=true;return;}
 probe.disabled=socks5ProxyProbePending||!enabled.checked;
 save.disabled=!socks5SaveAllowed({enabled:enabled.checked,probing:socks5ProxyProbePending,
  currentRevision:socks5ProxyDraftRevision,probedRevision:socks5ProxyProbedRevision});
}
let wifiProvisioningSucceeded=false;
type GalleryImage = {id:number;name:string;bytes:number;width?:number;height?:number;format?:number;profile?:DisplayProfileId|null};
let picture:GalleryImage|null=null;
type GalleryView = {count:number;revision:number;state:number;op:number;id:number;error:number;displayed:number;items:GalleryImage[]};
let galleryView: GalleryView | null = null;
let galleryHardware = '';
let galleryProfileId: DisplayProfileId | null = null;
let galleryProfileUpload = false;
let galleryProfileRefresh = false;
let selectedProfileId: DisplayProfileId | null = null;
let pendingProfileId: DisplayProfileId | null | undefined = undefined;
let selectionSaving = false;
let workModeSaving = false;
let pendingWorkMode:'photos'|'dashboard'|null=null;
let dashboardRenderRunning:boolean|null=null;
let dashboardRenderScreenRefreshing:boolean|null=null;
let dashboardLayoutNeedsApply=false;
let dashboardRenderStatusMessage='连接设备后读取屏幕刷新状态。';
let dashboardRenderReadState:'idle'|'loading'|'starting'|'unconfirmed'|'ready'|'error'|'disconnected'='idle';
function dashboardRenderToggleText(){
 if(dashboardRenderReadState==='loading')return '正在读取…';
 if(dashboardRenderReadState==='starting')return '正在更新…';
 if(dashboardRenderReadState==='error'||dashboardRenderReadState==='unconfirmed')return '重新读取状态';
 if(dashboardRenderReadState==='disconnected'||dashboardRenderReadState==='idle')return '连接设备后读取';
 if(dashboardRenderRunning===null)return '重新读取状态';
 if(dashboardRenderRunning===true&&!dashboardLayoutNeedsApply)return '停止自动更新';
 if(dashboardRenderRunning===false&&dashboardRenderScreenRefreshing===true)return '正在完成更新…';
 return dashboardLayoutNeedsApply?'发送布局并开始自动更新':'开始自动更新';
}
function dashboardRenderBadgeText(){
 if(dashboardRenderReadState==='loading')return '正在读取';
 if(dashboardRenderReadState==='starting')return '正在更新屏幕';
 if(dashboardRenderReadState==='unconfirmed')return '结果待确认';
 if(dashboardRenderReadState==='disconnected')return '未连接';
 if(dashboardRenderReadState==='idle')return '连接后读取';
 if(dashboardRenderReadState==='error')return '读取失败';
 if(dashboardRenderRunning===true)return '自动更新已开启';
 if(dashboardRenderRunning===false&&dashboardRenderScreenRefreshing===true)return '正在完成更新';
 return dashboardRenderRunning===false?'自动更新已停止':'状态未知';
}
let displayDetection = {checked:false,present:false,online:false,busyDetected:false,presenceMethod:'unknown',profile:null as DisplayProfileId|null,source:'unknown',supported:false,manualSelectionSupported:false,selectedWorkMode:null as 'photos'|'dashboard'|null,selectedWorkModePersistenceSupported:false,selectedWorkModeConfirmed:false,firmwareVersion:null as string|null,firmwareCapabilities:[] as string[],message:'连接底座后读取屏幕状态。'};
let photoGeneration = 0;
const titles:Record<string,string>={home:'Xiaowu Desk Monitor',dashboard:'整体布局',screensaver:'夜间屏保',component:'组件设置',catalog:'预设组件','ai-usage-preview':'AI Usage UI 预览',gallery:'静态图片设置',upload:'添加图片',device:'设备管理',network:'网络连接',proxy:'网络代理',wifi:'选择网络',password:'连接网络',search:'连接底座',ebook:'电子书',firmware:'固件信息',power:'供电与屏幕',diagnostics:'诊断与恢复',transfer:'重新绑定'};
function esc(v:string){return v.replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]!));}
function notify(text:string){
 const toast=$('toast');toast.textContent=text;
 if(toastTimer)window.clearTimeout(toastTimer);
 toastTimer=0;
 if(text)toastTimer=window.setTimeout(()=>{if((toast.dataset.uiOriginalText??toast.textContent)===text)toast.textContent='';toastTimer=0;},5000);
}
function stopGmailOAuth(){
 if(gmailSessionPollTimer!==undefined){window.clearTimeout(gmailSessionPollTimer);gmailSessionPollTimer=undefined;}
 gmailOAuthRun++;
}
function clockDateConfigs(){
 return state.widgets.filter(widget=>widget.kind==='clock'&&widget.enabled).map(widget=>({
  id:widget.id,language:widget.language??'default',
  timeZone:widget.timeZone==='browser'?(Intl.DateTimeFormat().resolvedOptions().timeZone||'Asia/Shanghai'):(widget.timeZone??'Asia/Shanghai'),
 })).sort((a,b)=>a.id.localeCompare(b.id));
}
function bambuRuntimeConfigs(){
 const configs=state.widgets.filter(item=>item.kind==='bambu'&&item.enabled&&item.printerIp?.trim()&&item.accessCode&&item.name?.trim()).map(widget=>({
  id:widget.id,name:widget.name!.trim(),printerIp:widget.printerIp!.trim(),accessCode:widget.accessCode!,language:resolveDisplayLanguage(widget.language),
 })).sort((a,b)=>a.id.localeCompare(b.id));
 const byPhysicalPrinter=new Map<string,typeof configs[number]>();
 for(const config of configs){
  const key=`${config.printerIp}\u0000${config.accessCode}`;
  if(!byPhysicalPrinter.has(key))byPhysicalPrinter.set(key,config);
 }
 return [...byPhysicalPrinter.values()];
}
async function save(credentialUpdate?:{instanceId:string;changes:Record<string,ComponentConfigCredentialChange>}){
 if(componentEditingLocked()||!deviceConfigSnapshot){notify(deviceConfigMessage);return false;}
 const before=new Map(deviceConfigSnapshot.instances.map(instance=>[instance.id,instance]));
 const desired=new Map(state.widgets.map(widget=>[widget.id,widget]));
 const changes:ComponentConfigInstanceChange[]=[];
 for(const instance of deviceConfigSnapshot.instances)if(!desired.has(instance.id))changes.push({op:'remove',id:instance.id,kind:instance.kind});
 for(const widget of state.widgets){
  const old=before.get(widget.id);const settings=componentSettings(widget);
  const credentials=credentialUpdate?.instanceId===widget.id?credentialUpdate.changes:undefined;
  if(!old||old.kind!==widget.kind||JSON.stringify(old.settings)!==JSON.stringify(settings)||credentials&&Object.keys(credentials).length)
   changes.push(componentChange(widget,credentials));
 }
 try{await submitDeviceConfig(changes,state.widgets);return true;}
 catch(error){notify(`设备未确认保存：${error instanceof Error?error.message:'未知错误'}。页面保持设备上次读回的配置。`);return false;}
}
document.addEventListener('msp:dashboard-render-state',((event:CustomEvent<{running:boolean|null;refreshing?:boolean|null;needsApply?:boolean;message?:string;busy?:boolean;readState?:'idle'|'loading'|'starting'|'unconfirmed'|'ready'|'error'|'disconnected'}>)=>{
 dashboardRenderRunning=event.detail?.running??null;
 dashboardRenderScreenRefreshing=event.detail?.refreshing??null;
 dashboardLayoutNeedsApply=event.detail?.needsApply===true;
 dashboardRenderReadState=event.detail?.readState??(dashboardRenderRunning===null?'error':'ready');
 if(event.detail?.message)dashboardRenderStatusMessage=event.detail.message;
 const button=$<HTMLButtonElement>('dashboard-render-toggle');
 const badge=$('dashboard-render-state');
 const status=$('dashboard-render-status');
 const unavailable=!!dashboardUnavailableMessage();
 if(button){
  button.textContent=dashboardRenderToggleText();
  button.disabled=unavailable||event.detail?.busy===true||dashboardRenderReadState==='loading'||dashboardRenderReadState==='starting'||dashboardRenderReadState==='idle'||dashboardRenderReadState==='disconnected'||(dashboardRenderRunning===false&&dashboardRenderScreenRefreshing===true);
 }
 if(badge){
  badge.dataset.state=dashboardRenderReadState;
  badge.dataset.running=dashboardRenderRunning===null?'unknown':String(dashboardRenderRunning);
  badge.dataset.refreshing=dashboardRenderScreenRefreshing===true?'true':'false';
  badge.textContent=dashboardRenderBadgeText();
 }
 if(status)status.textContent=dashboardRenderStatusMessage;
}) as EventListener);
function dashboardUnavailableMessage(){
 const profileId=selectedProfileId??(!displayDetection.manualSelectionSupported?displayDetection.profile:null);
 if(!profileId)return '请先在“屏幕连接”中手动选择屏幕型号。';
 if(profileId!=='gdey075t7-gray4')return '仪表盘布局适配 7.5 英寸黑白屏；当前所选屏型使用静态图片模式。';
 return '';
}
function hasUsableScreen(){return displayDetection.checked&&displayDetection.online&&!!displayDetection.profile;}
function activeProfileId(){return selectedProfileId??(!displayDetection.manualSelectionSupported?displayDetection.profile:null);}
function openWorkModeConfirmation(mode:'photos'|'dashboard'){
 pendingWorkMode=mode;
 $('work-mode-confirm-title').textContent=`确认切换到${mode==='dashboard'?'仪表盘':'静态图片'}？`;
 $('work-mode-confirm-description').textContent='确认后保存所选工作模式。';
 const dialog=$('work-mode-confirm') as HTMLDialogElement;
 dialog.returnValue='';
 dialog.showModal();
}
const workModeDialog=$('work-mode-confirm') as HTMLDialogElement;
($('work-mode-cancel') as HTMLButtonElement).addEventListener('click',()=>workModeDialog.close('cancel'));
($('work-mode-accept') as HTMLButtonElement).addEventListener('click',()=>workModeDialog.close('confirm'));
workModeDialog.addEventListener('close',()=>{
 const mode=pendingWorkMode;
 pendingWorkMode=null;
 if(workModeDialog.returnValue!=='confirm'||!mode)return;
 workModeSaving=true;sync();
 document.dispatchEvent(new CustomEvent('msp:set-work-mode',{detail:{mode}}));
});
function go(next:string){location.hash=next;}
function button(label:string,to:string,disabled=false){return `<button type="button" class="entry secondary" data-go="${to}" ${disabled?'disabled':''}>${label}<span>›</span></button>`;}
const homeStatusIcons = {
 bluetooth: '<path d="M7 7l10 10-5 4V3l5 4L7 17"/>',
 wifi: '<path d="M3 9a14 14 0 0 1 18 0M6 12.5a9 9 0 0 1 12 0M9 16a4.5 4.5 0 0 1 6 0"/><circle cx="12" cy="19" r="1" fill="currentColor" stroke="none"/>',
 screen: '<rect x="3" y="4.5" width="18" height="13" rx="2"/><path d="M8 21h8m-4-3.5V21"/>',
 model: '<path d="M4 6h16M4 12h16M4 18h16"/><circle cx="8" cy="6" r="2" fill="var(--status-icon-background)"/><circle cx="15" cy="12" r="2" fill="var(--status-icon-background)"/><circle cx="10" cy="18" r="2" fill="var(--status-icon-background)"/>',
};
function homeStatusIcon(kind:keyof typeof homeStatusIcons){
 return `<svg class="home-status-icon" viewBox="0 0 24 24" aria-hidden="true" focusable="false" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round">${homeStatusIcons[kind]}</svg>`;
}
function attach(index:number,target:HTMLElement=page){target.append(sections[index]);}
function calendarDays(weekStartsOn:'monday'|'sunday'='monday',language:ClockLanguage='zh'){
 const now=new Date(),year=now.getFullYear(),month=now.getMonth(),first=new Date(year,month,1).getDay(),offset=weekStartsOn==='monday'?(first+6)%7:first,count=new Date(year,month+1,0).getDate();
 const label=language==='en'?new Intl.DateTimeFormat('en',{month:'long',year:'numeric'}).format(now):`${year}年${month+1}月`;
 return {label,today:now.getDate(),offset,count};
}
const CLOCK_PIXELS:Record<string,string[]>={
 '0':['01111110','11111111','11000011','11000011','11000111','11001011','11010011','11100011','11000011','11000011','11111111','01111110'],
 '1':['00111000','01111000','00011000','00011000','00011000','00011000','00011000','00011000','00011000','00011000','01111110','01111110'],
 '2':['01111110','01111111','00000011','00000011','00000011','01111111','11111111','11000000','11000000','11000000','11111111','01111111'],
 '3':['01111110','01111111','00000011','00000011','00000011','00111111','00111111','00000011','00000011','00000011','01111111','01111110'],
 '4':['11000011','11000011','11000011','11000011','11000011','11111111','11111111','00000011','00000011','00000011','00000011','00000011'],
 '5':['11111110','11111110','11000000','11000000','11000000','11111110','01111111','00000011','00000011','00000011','11111111','11111110'],
 '6':['01111110','11111110','11000000','11000000','11000000','11111110','11111111','11000011','11000011','11000011','11111111','01111110'],
 '7':['11111111','11111111','00000011','00000011','00000110','00001100','00011000','00011000','00011000','00011000','00011000','00011000'],
 '8':['01111110','11111111','11000011','11000011','11000011','01111110','01111110','11000011','11000011','11000011','11111111','01111110'],
 '9':['01111110','11111111','11000011','11000011','11000011','11111111','01111111','00000011','00000011','00000011','01111111','01111110'],
};
const CLOCK_TIME_ZONES=[
 {value:'Asia/Shanghai',label:'中国标准时间 · Asia/Shanghai'},
 {value:'Asia/Hong_Kong',label:'香港 · Asia/Hong_Kong'},
 {value:'Asia/Taipei',label:'台北 · Asia/Taipei'},
 {value:'Asia/Tokyo',label:'日本 · Asia/Tokyo'},
 {value:'Asia/Seoul',label:'韩国 · Asia/Seoul'},
 {value:'Asia/Singapore',label:'新加坡 · Asia/Singapore'},
 {value:'Asia/Bangkok',label:'曼谷 · Asia/Bangkok'},
 {value:'Asia/Jakarta',label:'雅加达 · Asia/Jakarta'},
 {value:'Asia/Kolkata',label:'印度 · Asia/Kolkata'},
 {value:'Asia/Dubai',label:'迪拜 · Asia/Dubai'},
 {value:'Europe/London',label:'伦敦 · Europe/London'},
 {value:'Europe/Paris',label:'巴黎 · Europe/Paris'},
 {value:'Europe/Berlin',label:'柏林 · Europe/Berlin'},
 {value:'America/New_York',label:'纽约 · America/New_York'},
 {value:'America/Chicago',label:'芝加哥 · America/Chicago'},
 {value:'America/Denver',label:'丹佛 · America/Denver'},
 {value:'America/Los_Angeles',label:'洛杉矶 · America/Los_Angeles'},
 {value:'America/Toronto',label:'多伦多 · America/Toronto'},
 {value:'America/Vancouver',label:'温哥华 · America/Vancouver'},
 {value:'Australia/Sydney',label:'悉尼 · Australia/Sydney'},
 {value:'Pacific/Auckland',label:'奥克兰 · Pacific/Auckland'},
 {value:'UTC',label:'协调世界时 · UTC'},
];
function validClockTimeZone(value:string){
 if(value==='browser')return true;
 try{new Intl.DateTimeFormat('en',{timeZone:value});return true;}catch{return false;}
}
function clockDateSvg(now=new Date(),language:ClockLanguage='zh',timeZone='Asia/Shanghai',deviceSnapshot?:{time:string;date:string}){
 const timeZoneOption=timeZone==='browser'?{}:{timeZone};
 const locale=language==='en'?'en-GB':'zh-CN';
 const parts=new Intl.DateTimeFormat(locale,{hour:'2-digit',minute:'2-digit',hourCycle:'h23',...timeZoneOption}).formatToParts(now);
 const hour=parts.find(part=>part.type==='hour')?.value??'00';
 const minute=parts.find(part=>part.type==='minute')?.value??'00';
 const time=deviceSnapshot?.time??`${hour}:${minute}`;
 // ViewBox is shown at one third size in the 1x2 tile: 15x15 square marks
 // with 3 viewBox units between them render as native 5x5 dots and 1px gaps.
 const x0=33,y0=96,pixel=15,gap=3,charGap=36,digitWidth=8*pixel+7*gap,colonPixel=27;
 let x=x0;const dots:string[]=[];
 for(const char of time){
 if(char===':'){
   for(const row of [2,8])for(const offset of [0,15])for(const side of [0,15])dots.push(`<rect x="${x+side}" y="${y0+row*(pixel+gap)+offset}" width="12" height="12"/>`);
   x+=colonPixel+charGap;continue;
  }
  const rows=CLOCK_PIXELS[char]??CLOCK_PIXELS['0'];
  rows.forEach((row,rowIndex)=>[...row].forEach((on,colIndex)=>{if(on==='1')dots.push(`<rect x="${x+colIndex*(pixel+gap)}" y="${y0+rowIndex*(pixel+gap)}" width="${pixel}" height="${pixel}"/>`);}));
  x+=digitWidth+charGap;
 }
 const dateFormatter=new Intl.DateTimeFormat(locale,{weekday:'long',month:language==='en'?'long':'numeric',day:'numeric',...timeZoneOption});
 const dateParts=dateFormatter.formatToParts(now);
 const weekday=dateParts.find(part=>part.type==='weekday')?.value??'';
 const month=dateParts.find(part=>part.type==='month')?.value??'';
 const day=dateParts.find(part=>part.type==='day')?.value??'';
 const englishDate=`${weekday}, ${day} ${month}`;
 const dateX=language==='en'?23:38;
 const dateText=deviceSnapshot
  ?`<text data-clock-date="true" data-render-policy="vector-text" data-render-field="clock.date" x="${dateX}" y="390" fill="#171717" font-family="'Noto Sans SC', sans-serif" font-size="60" font-weight="500" letter-spacing="1">${esc(deviceSnapshot.date)}</text>`
  :language==='en'
  // Keep the longest English weekday/month combinations inside the same 800×480 tile.
  ?`<text data-clock-date="true" data-render-policy="vector-text" data-render-field="clock.date" x="${dateX}" y="390" fill="#171717" font-family="'Noto Sans SC', sans-serif" font-size="60" font-weight="500" letter-spacing="1">${esc(englishDate)}</text>`
  :`<text data-render-policy="vector-text" data-render-field="clock.date" x="38" y="390" fill="#171717" font-family="'Noto Sans SC', sans-serif" font-size="60" font-weight="500" letter-spacing="2"><tspan font-weight="500">${esc(weekday)}，</tspan><tspan font-weight="700">${esc(month)}</tspan><tspan font-weight="500">月</tspan><tspan font-weight="700">${esc(day)}</tspan><tspan font-weight="500">日</tspan></text>`;
 const source=deviceSnapshot?'clock.snapshot':'browser-clock-preview';
 const bindings={
  'clock.time':renderFieldBinding(source,['time','now','timeZone'],time,true),
  'clock.date':renderFieldBinding(source,['date','now','timeZone','language'],deviceSnapshot?.date??(language==='en'?englishDate:`${weekday}，${month}月${day}日`),true),
 };
 return `<svg lang="${language}" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" preserveAspectRatio="xMidYMid meet" aria-hidden="true"><rect width="800" height="480" fill="#fff"/><g data-render-field="clock.time" data-refresh-policy="mono-dynamic" fill="#171717">${dots.join('')}</g>${dateText}</svg>`;
}
function fitClockDateText(node:HTMLElement){
 const dateText=node.querySelector<SVGTextElement>('[data-clock-date]');if(!dateText)return;
 dateText.removeAttribute('textLength');dateText.removeAttribute('lengthAdjust');
 const naturalWidth=dateText.getComputedTextLength();
 if(naturalWidth>676){dateText.setAttribute('textLength','676');dateText.setAttribute('lengthAdjust','spacingAndGlyphs');}
}
function clockSnapshotFor(widget:Partial<Widget>|undefined){
 if(!widget?.id)return undefined;
 const snapshot=getClockSnapshot(widget.id);
 if(!snapshot?.hasData||snapshot.timeZone!==(widget.timeZone??'Asia/Shanghai'))return undefined;
 const language=widget.language==='en'?2:widget.language==='zh'?1:0;
 return snapshot.language===language?snapshot:undefined;
}
function updatePreviewContents(node:HTMLElement,markup:string){
 if(node.contains(document.activeElement))return;
 node.innerHTML=markup;
}
function updatePreviewWrapperContents(node:HTMLElement,markup:string){
 if(node.contains(document.activeElement))return;
 const template=document.createElement('template');template.innerHTML=markup.trim();
 const replacement=template.content.firstElementChild;
 if(replacement)node.replaceChildren(...Array.from(replacement.childNodes));
}
function paintClockDatePreview(node:HTMLElement,now:Date,language:ClockLanguage,timeZone:string){
 if(node.contains(document.activeElement))return;
 node.dataset.clockLanguage=language;node.dataset.clockTimeZone=timeZone;
 const id=node.dataset.clockInstance;
 const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
 const snapshot=clockSnapshotFor(widget);
 updatePreviewContents(node,clockDateSvg(now,language,timeZone,snapshot));fitClockDateText(node);
}
function updateClockDatePreviews(){
 const now=new Date();
 document.querySelectorAll<HTMLElement>('[data-time-date-preview]').forEach(node=>paintClockDatePreview(node,now,node.dataset.clockLanguage==='en'?'en':'zh',node.dataset.clockTimeZone||'Asia/Shanghai'));
  updateLunarAlmanacPreviews(now);
}
let lunarAlmanacStaleRequestKey='';
function updateLunarAlmanacPreviews(now=new Date()){
 const snapshot=getLunarAlmanacSnapshot();
 const estimatedNow=snapshot?lunarAlmanacEstimatedNow(snapshot):undefined;
 const matches=snapshot?.available===true&&!!estimatedNow&&lunarAlmanacMatchesCurrentDate(snapshot);
 const expectedDate=estimatedNow?lunarAlmanacShanghaiDate(estimatedNow):'';
 const unavailableStatus:'waiting'|'clock-unsynchronized'|'clock-unavailable'|'out-of-range'|'table-error'|'stale'=
  matches?'stale':snapshot?.available?'stale':snapshot?.status==='clock-unsynchronized'||snapshot?.status==='clock-unavailable'||snapshot?.status==='out-of-range'||snapshot?.status==='table-error'?snapshot.status:'waiting';
 const renderKey=matches?`ready:${snapshot!.solarDate}`:`${unavailableStatus}:${snapshot?.solarDate??''}:${expectedDate}`;
 document.querySelectorAll<HTMLElement>('.widget-ui-lunar-almanac-wrap[data-lunar-almanac-instance]').forEach(container=>{
  if(container.dataset.almanacDraft==='true')return;
  if(container.contains(document.activeElement))return;
  const effectiveRenderKey=snapshot?renderKey:'sample';
  if(container.dataset.almanacRenderKey!==effectiveRenderKey){
   const markup=!snapshot?lunarAlmanacSampleSvg():matches?lunarAlmanacDeviceSvg(snapshot,estimatedNow!):lunarAlmanacUnavailableSvg(unavailableStatus);
   updatePreviewWrapperContents(container,`<div>${markup}</div>`);
   container.dataset.almanacRenderKey=effectiveRenderKey;
  }
  if(!matches||!snapshot||!estimatedNow)return;
  const svg=container.querySelector<SVGSVGElement>('svg.widget-ui-lunar-almanac');
  if(!svg||svg.contains(document.activeElement))return;
  const current=lunarAlmanacCurrentHour(estimatedNow,snapshot.hours);
  svg.querySelectorAll<SVGCircleElement>('[data-shichen-ring]').forEach(ring=>ring.setAttribute('opacity',ring.dataset.shichenRing===current.branch?'1':'0'));
  const label=svg.querySelector<SVGTextElement>('[data-current-shichen-label]');
  if(label)label.textContent=`${current.branch}时`;
  const detail=svg.querySelector<SVGTextElement>('[data-current-shichen-detail]');
  if(detail)detail.textContent=`${current.deity} ${current.luck}`;
 });
 document.querySelectorAll<SVGSVGElement>('.widget-ui-lunar-almanac[data-lunar-almanac-sample]').forEach(svg=>{
  if(svg.contains(document.activeElement))return;
  const current=lunarAlmanacCurrentHour(now);
  svg.querySelectorAll<SVGCircleElement>('[data-shichen-ring]').forEach(ring=>ring.setAttribute('opacity',ring.dataset.shichenRing===current.branch?'1':'0'));
  const label=svg.querySelector<SVGTextElement>('[data-current-shichen-label]');
  if(label)label.textContent=`${current.branch}时`;
  const detail=svg.querySelector<SVGTextElement>('[data-current-shichen-detail]');
  if(detail)detail.textContent=`${current.deity} ${current.luck}`;
 });
 if(snapshot?.available&&estimatedNow&&!matches){
  const mismatchKey=`${snapshot.solarDate}->${expectedDate}`;
  if(lunarAlmanacStaleRequestKey!==mismatchKey){
   lunarAlmanacStaleRequestKey=mismatchKey;
   document.dispatchEvent(new CustomEvent('msp:lunar-almanac-stale',{detail:{solarDate:snapshot.solarDate,expectedDate}}));
  }
 }else lunarAlmanacStaleRequestKey='';
}
window.setInterval(updateClockDatePreviews,30_000);
document.addEventListener('visibilitychange',()=>{if(!document.hidden)updateClockDatePreviews();});
function updateCountdownPreviews(){
 const now=new Date();
 document.querySelectorAll<HTMLElement>('.widget-ui-countdown-anniversary[data-countdown-instance]').forEach(node=>{
  const id=node.dataset.countdownInstance;
  const persisted=state.widgets.find(item=>item.id===id);
  const isDraft=draftWidget?.id===id;
  const widget=isDraft?draftWidget:persisted;
  const snapshot=!isDraft&&persisted?getCountdownSnapshot(id??''):undefined;
  if(widget)updatePreviewContents(node,countdownAnniversarySvg(widget,now,snapshot));
 });
 document.querySelectorAll<HTMLElement>('.widget-ui-countdown-anniversary[data-countdown-catalog]').forEach(node=>updatePreviewContents(node,countdownAnniversarySvg(countdownCatalogExample(now),now)));
 if(route==='component'&&draftWidget?.kind==='countdown_anniversary'){
  const date=($('countdown-date') as HTMLInputElement|null)?.value??draftWidget.date??'';
  const repeat=($('countdown-repeat') as HTMLInputElement|null)?.checked??draftWidget.repeat===true;
  const feedback=$('countdown-date-feedback');if(feedback)feedback.textContent=countdownDateFeedback(date,now,resolveDisplayLanguage(draftWidget.language));
  const modeWrap=$('countdown-mode-wrap');if(modeWrap&&!modeWrap.contains(document.activeElement))modeWrap.hidden=!(repeat&&isGregorianDate(date)&&date<localDateString(now));
 }
 updateCountdownDeviceReadback();
}
function countdownDeviceReadbackText(widget:Widget):string{
 const storedWidget=widget.id?state.widgets.find(item=>item.id===widget.id):undefined;
 const localDate=storedWidget?.date??widget.date??'未设置';
 const pageDate=widget.date??'未设置';
 const snapshot=widget.id?getCountdownSnapshot(widget.id):undefined;
 const editing=pageDate!==localDate?`；当前未保存编辑：${pageDate}`:'';
 const unavailable=`页面日期：${pageDate}（无法判断ESP保存值）`;
 if(!snapshot){
  const readState=getWeatherSnapshotReadState();
  if(readState==='error')return `ESP倒计时快照读取失败；${unavailable}`;
  if(readState==='loading')return `正在读取ESP倒计时快照；${unavailable}`;
  if(readState==='ready')return `ESP快照未包含此实例；${unavailable}`;
  return `等待ESP倒计时快照；${unavailable}`;
 }
 const same=snapshot.date===localDate;
 const freshness=snapshot.stale?'；ESP快照标记为旧数据，需等下一次读回确认':'';
 return `ESP快照日期：${snapshot.date}；浏览器已保存：${localDate}；${same?'日期一致':'日期不一致'}${freshness}${editing}`;
}
function updateCountdownDeviceReadback(){
 if(route!=='component'||draftWidget?.kind!=='countdown_anniversary')return;
 const node=$('countdown-device-readback');
 if(node)node.textContent=countdownDeviceReadbackText(draftWidget);
}
function countdownDeviceReadbackMarkup(widget:Widget):string{
 if(!widget.id||!state.widgets.some(item=>item.id===widget.id))return '';
 return `<p id="countdown-device-readback" class="hint" role="status" aria-live="polite">${esc(countdownDeviceReadbackText(widget))}</p>`;
}
function scheduleCountdownDateRefresh(){
 const now=new Date();const next=new Date(now);next.setHours(24,0,0,25);
 window.setTimeout(()=>{updateCountdownPreviews();scheduleCountdownDateRefresh();},Math.max(1000,next.getTime()-now.getTime()));
}
scheduleCountdownDateRefresh();
document.addEventListener('visibilitychange',()=>{if(!document.hidden)updateCountdownPreviews();});
function weatherSymbol(kind:'sun'|'partly'|'cloud'|'moon'|'rain'|'fog'|'snow'|'dust',x:number,y:number,size:number){
 const sun=`<g fill="none" stroke="#000" stroke-width="8" stroke-linecap="round"><path d="M50 5v13M50 82v13M5 50h13M82 50h13M18 18l10 10M72 72l10 10M82 18 72 28M28 72 18 82"/></g><circle cx="50" cy="50" r="21" fill="#000"/>`;
 const cloud=`<path d="M18 72c-9 0-14-6-14-14 0-8 7-14 16-14 2-15 14-25 28-25 12 0 22 8 25 19 14-4 26 5 26 18 0 10-8 16-19 16H18Z" fill="#fff" stroke="#000" stroke-width="8" stroke-linejoin="round"/>`;
 const moon=`<path d="M64 10a42 42 0 1 0 27 74A38 38 0 0 1 64 10Z" fill="#000"/><path d="M15 26v14M8 33h14M83 22v10M78 27h10" fill="none" stroke="#000" stroke-width="8" stroke-linecap="round"/>`;
 const rain=`${cloud}<path d="m34 82-7 13m27-13-7 13m27-13-7 13" fill="none" stroke="#000" stroke-width="8" stroke-linecap="round"/>`;
 const fog='<path d="M20 26h60M10 44h60m12 0h9M19 62h69M9 80h47m12 0h12" fill="none" stroke="#000" stroke-width="8" stroke-linecap="round"/>';
 const snow=`${cloud}<path d="M25 81v14m-6-10 12 7m-12 0 12-7M55 81v14m-6-10 12 7m-12 0 12-7M85 81v14m-6-10 12 7m-12 0 12-7" fill="none" stroke="#000" stroke-width="7" stroke-linecap="round"/>`;
 const dust='<g fill="none" stroke="#000" stroke-width="8" stroke-linecap="round"><path d="M8 31h56c18 0 18-21 4-21M16 54h70M8 77h47c17 0 17 17 4 17"/><path d="M83 16h.1M32 12h.1M73 91h.1"/></g>';
 const symbol=kind==='fog'?fog:kind==='snow'?snow:kind==='dust'?dust:kind==='sun'?sun:kind==='cloud'?cloud:kind==='moon'?moon:kind==='rain'?rain:`<g transform="translate(18 -12) scale(.76)">${sun}</g><g transform="translate(0 12)">${cloud}</g>`;
 return `<g transform="translate(${x} ${y}) scale(${size/100})">${symbol}</g>`;
}
function weatherSymbolForCode(code:string):'sun'|'partly'|'cloud'|'moon'|'rain'|'fog'|'snow'|'dust'{
 if(code==='100')return 'sun';if(code==='150')return 'moon';if(/^3/.test(code))return 'rain';
 if(/^4/.test(code))return 'snow';
 if(['503','504','507','508'].includes(code))return 'dust';
 if(/^5/.test(code))return 'fog';
 if(['101','104','151'].includes(code))return 'cloud';
 if(['102','103','152','153'].includes(code))return 'partly';
 return 'cloud';
}
function weatherTemperatureForUnit(value:string,unit:'c'|'f'){
 const match=value.trim().match(/^(-?\d+(?:\.\d+)?)(?:\s*°?\s*([CF]))?$/i);
 if(!match)return value;
 const sourceIsF=match[2]?.toUpperCase()==='F';
 if((unit==='f'&&sourceIsF)||(unit==='c'&&!sourceIsF))return match[1];
 const numeric=Number(match[1]);
 if(!Number.isFinite(numeric))return value;
 return String(Math.round(unit==='f'?(numeric*9/5)+32:(numeric-32)*5/9));
}
const CHINESE_WEATHER_CONDITIONS:Record<string,string>={
 '500':'雾','501':'雾','509':'浓雾','510':'强浓雾','514':'大雾','515':'特强浓雾',
 '502':'霾','511':'中度霾','512':'重度霾','513':'严重霾',
 '503':'扬沙','504':'浮尘','507':'沙尘暴','508':'强沙尘暴',
};
function weatherConditionText(condition:string,icon:string,english:boolean){
 if(english)return condition||'--';
 const code=icon.trim();
 if(CHINESE_WEATHER_CONDITIONS[code])return CHINESE_WEATHER_CONDITIONS[code];
 const normalized=condition.trim().toLowerCase();
 if(['fog','foggy','mist','misty'].includes(normalized))return '雾';
 if(['haze','hazy'].includes(normalized))return '霾';
 return condition||'--';
}
let weatherMixedMeasureContext:CanvasRenderingContext2D|null|undefined;
function weatherNativeNumberWidth(value:string){return value.length?value.length*8+(value.length-1):0;}
function weatherMixedText(value:string,center:number,baseline:number,styleSize:number,weight=500,align:'middle'|'end'='middle',mixedGapPx=1,exportDy=0,numericDy=0,textDy=0){
 const runs=String(value).match(/[0-9]+|:|[^0-9:]+/g)??[];
 if(typeof document!=='undefined')weatherMixedMeasureContext??=document.createElement('canvas').getContext('2d');
 const context=weatherMixedMeasureContext;
 const parts=runs.map(run=>{
  if(/^\d+$/.test(run)){
   const positions=[...run].map((_,index)=>index*27);
   return {run,numeric:true,colon:false,width:weatherNativeNumberWidth(run)*3,positions};
  }
  if(run===':'){
   if(context){context.font=`${weight} ${styleSize/3}px sans-serif`;context.fontKerning='none';}
   return {run,numeric:false,colon:true,width:context?context.measureText(run).width*3:styleSize/3,positions:[] as number[]};
  }
  if(context){context.font=`${weight} ${styleSize/3}px sans-serif`;context.fontKerning='none';}
  const width=context?context.measureText(run).width*3:[...run].length*styleSize/2;
  return {run,numeric:false,colon:false,width,positions:[] as number[]};
 });
 const totalWidth=parts.reduce((sum,part,index)=>sum+part.width+(index&&!(parts[index-1].colon&&part.numeric)?mixedGapPx*3:0),0);
 let cursor=align==='end'?center-totalWidth:center-totalWidth/2;
 const markup=parts.map((part,index)=>{
  const next=parts[index+1];
  const gapAfter=next&&!(part.colon&&next.numeric)?mixedGapPx*3:0;
  if(part.colon){
   const x=Math.round((cursor+(part.width-3)/2)/3)*3;
   const dots=`<rect x="${x}" y="${baseline-27+numericDy*3}" width="3" height="6" shape-rendering="crispEdges"/><rect x="${x}" y="${baseline-15+numericDy*3}" width="3" height="6" shape-rendering="crispEdges"/>`;
   const result=exportDy?`<g data-dashboard-export-shift-y="${exportDy}">${dots}</g>`:dots;
   cursor+=part.width+gapAfter;
   return result;
  }
  if(part.numeric){
   const pixelX=Math.round(cursor/3)*3;
   const glyphs=[...part.run].map((glyph,index)=>{
    const rows=CLOCK_PIXELS[glyph]??CLOCK_PIXELS['0'];
    return rows.map((row,rowIndex)=>[...row].map((on,colIndex)=>on==='1'?`<rect x="${pixelX+part.positions[index]+colIndex*3}" y="${baseline-36+numericDy*3+rowIndex*3}" width="3" height="3"/>`:'' ).join('')).join('');
   }).join('');
   const result=exportDy?`<g data-dashboard-export-shift-y="${exportDy}">${glyphs}</g>`:glyphs;
   cursor+=part.width+gapAfter;
   return result;
  }
  const result=`<text x="${cursor}" y="${baseline+textDy*3}"${exportDy?` data-dashboard-export-dy="${exportDy}"`:''} font-size="${styleSize}" font-weight="${weight}">${esc(part.run)}</text>`;
  cursor+=part.width+gapAfter;
  return result;
 }).join('');
 return `<g>${markup}</g>`;
}
function weatherIllustration(widget?:Partial<Widget>){
  const english=resolveDisplayLanguage(widget?.language)==='en';
 const example=!widget?.id;
 const snapshot=getWeatherSnapshot(widget?.id);
 const temperatureUnit=widget?.temperatureUnit==='f'&&displayDetection.firmwareCapabilities.includes('w-f')?'f':'c';
 const unitLabel=temperatureUnit==='f'?'°F':'°C';
 const hasData=example||!!snapshot?.hasData;
 const location=example?(english?'Beijing':'北京'):(english?widget?.city?.trim():undefined)||snapshot?.city.trim()||widget?.city?.trim()||(english?'Choose a city':'选择城市');
 const status=example?(english?'Clear night':'夜间晴朗'):
  snapshot?.hasData?(snapshot.lastError?(english?'Showing cached data':'显示缓存天气'):weatherConditionText(snapshot.condition,snapshot.icon,english)):
  snapshot?.refreshing?(english?'Fetching weather':'正在获取天气'):
  snapshot?.lastError?(english?'Weather retry pending':'天气获取失败'):
  snapshot? (english?'Waiting for weather':'等待天气数据'):
  getWeatherSnapshotReadState()==='loading'?(english?'Reading ESP cache':'读取 ESP 缓存'):
  getWeatherSnapshotReadState()==='error'?(getComponentSnapshotErrors().includes('weather')?(english?'Invalid ESP weather snapshot':'ESP 天气快照格式无效'):(english?'ESP cache unavailable':'ESP 缓存不可用')):
  getWeatherSnapshotReadState()==='unsupported'?(english?'Firmware unsupported':'固件不支持读回'):
  getWeatherSnapshotReadState()==='ready'?(english?'No ESP weather instance':'ESP 未保存此地点'):
  (english?'Connect ESP for weather':'连接 ESP 读取天气');
 const rawHours=example?[
  {time:'19:00',icon:'100',temperature:'9'},
  {time:'20:00',icon:'101',temperature:'7'},
  {time:'21:00',icon:'104',temperature:'6'},
  {time:'22:00',icon:'104',temperature:'6'},
 ]:snapshot?.hasData?snapshot.forecast:[];
 const hours=Array.from({length:4},(_,index)=>{
  const hour=rawHours[index];
  return hour?{time:hour.time,symbol:weatherSymbolForCode(hour.icon),temp:`${weatherTemperatureForUnit(hour.temperature,temperatureUnit)}°`}
   :{time:'--:--',symbol:'cloud' as const,temp:'--'};
 });
 const temperature=example?(temperatureUnit==='f'?'50':'10'):hasData?weatherTemperatureForUnit(snapshot?.temperature||'--',temperatureUnit):'--';
 const temperatureLayout=weatherTemperatureLayout(temperature);
 const temperatureGlyphs=[...temperature].map((character,index)=>`<tspan x="${temperatureLayout.glyphXs[index]}">${esc(character)}</tspan>`).join('');
 const currentSymbol=example?'moon':hasData?weatherSymbolForCode(snapshot?.icon??''):'cloud';
 const aqiValue=example?'49':snapshot?.hasData?(snapshot.aqi||'--'):'--';
 const humidityValue=example?'42%':snapshot?.hasData&&snapshot.humidity?`${snapshot.humidity}%`:'--';
 const windValue=example?'2级':snapshot?.hasData&&snapshot.windScale?`${snapshot.windScale}级`:'--';
 const centers=[100,300,500,700];
 const hourly=hours.map((hour,index)=>`<g data-render-field="weather.hour.${index}" data-refresh-policy="mono-dynamic" fill="#171717">${weatherMixedText(hour.time,centers[index],523,34,400,'middle',1,48)}<g data-dashboard-export-shift-y="36">${weatherSymbol(hour.symbol,centers[index]-35,555,70)}</g>${weatherMixedText(hour.temp,centers[index],687,42,500,'middle',1,24)}</g>`).join('');
 const metrics=english?[
  {label:'AQI',value:aqiValue},{label:'Humidity',value:humidityValue},{label:'Wind',value:example?'Level 2':snapshot?.hasData&&snapshot.windScale?(snapshot.windScale==='0'?'Calm':`Level ${snapshot.windScale}`):'--'},
 ]:[
  {label:'空气指数',value:aqiValue},{label:'湿度',value:humidityValue},{label:'风力等级',value:windValue},
 ];
 const metricMarkup=metrics.map((metric,index)=>{const humidityParts=index===1&&metric.value.endsWith('%');const alignChineseWind=index===2&&!english&&/^\d.*级/.test(metric.value);const value=weatherMixedText(metric.value,[133,400,667][index],370,44,500,'middle',humidityParts?2:alignChineseWind?3:1,12,alignChineseWind?1:0,alignChineseWind?-1:0);return `<g data-render-field="weather.metric.${['aqi','humidity','wind'][index]}" data-refresh-policy="mono-dynamic"><text data-dashboard-export-dy="12" x="${[133,400,667][index]}" y="312" text-anchor="middle" font-size="${english?26:28}" font-weight="400" fill="#444">${english&&index===0?'AQ<tspan dx="3" data-dashboard-export-gap-before="1">I</tspan>':metric.label}</text>${value}</g>`;}).join('');
 const locationName=esc(location);
 const conditionWidth=[...status].reduce((width,char)=>width+(/[^\x00-\xff]/.test(char)?26:14),0);
 const conditionLabel=`<text data-weather-condition="true" x="120" y="255" text-anchor="middle" font-size="26" font-weight="400"${conditionWidth>176?' textLength="176" lengthAdjust="spacingAndGlyphs"':''}>${esc(status)}</text>`;
 const source=example?'sample':'weather.render-state';
 const cached=!example&&hasData&&!!snapshot?.lastError;
 const bind=(dependencies:string[],value:unknown,valid=true)=>renderFieldBinding(source,dependencies,value,valid,cached);
 const bindings:Record<string,ReturnType<typeof renderFieldBinding>>={
  'weather.unit':bind(['hasData','temperature','temperatureUnit'],{text:unitLabel,x:temperatureLayout.unitX}),'weather.metric-rules':renderFieldBinding('weather.layout-constants',[],'metric-rules-v1'),'weather.hourly-rule':renderFieldBinding('weather.layout-constants',[],'hourly-rule-v1'),'weather.hourly-title':bind(['language'],english?'Hourly weather':'逐时天气'),
  'weather.location':bind(['city','language'],location),
  'weather.current-icon':bind(['hasData','icon'],currentSymbol,hasData),
  'weather.condition':bind(['hasData','condition','lastError','refreshing'],status),
  'weather.temperature':bind(['hasData','temperature','temperatureUnit'],temperature,hasData&&temperature!=='--'),
 };
 metrics.forEach((metric,index)=>{bindings[`weather.metric.${['aqi','humidity','wind'][index]}`]=bind(['hasData',['aqi','humidity','windScale'][index]],metric.value,hasData&&metric.value!=='--');});
 hours.forEach((hour,index)=>{bindings[`weather.hour.${index}`]=bind(['forecast'],hour,!!rawHours[index]);});
 return `<svg lang="${english?'en':'zh'}" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" data-layout-version="weather-dynamic-unit-v2" viewBox="0 0 800 720" preserveAspectRatio="xMidYMid meet" aria-hidden="true"><rect width="800" height="720" fill="#fff"/><g font-family="sans-serif" fill="#171717"><text data-render-field="weather.location" data-refresh-policy="mono-dynamic" x="40" y="59" font-size="34" font-weight="500">${locationName}</text><g data-render-field="weather.current-icon" data-refresh-policy="mono-dynamic">${weatherSymbol(currentSymbol,54,102,132)}</g><g data-render-field="weather.condition" data-refresh-policy="mono-dynamic">${conditionLabel}</g><text data-render-field="weather.temperature" data-refresh-policy="mono-dynamic" font-family="Dashboard Numeric, sans-serif" y="263" font-size="240" font-weight="400">${temperatureGlyphs}</text><text data-render-field="weather.unit" data-refresh-policy="mono-dynamic" data-dashboard-export-font="svg" font-family="Noto Sans SC, sans-serif" x="${temperatureLayout.unitX}" y="160" font-size="82" font-weight="400">${unitLabel}</text>${metricMarkup}<line data-render-field="weather.metric-rules" data-refresh-policy="mono-static" data-dashboard-export-divider="weather-metric" data-dashboard-export-shift-y="12" x1="266" y1="292" x2="266" y2="375" stroke="#777" stroke-width="1.5"/><line data-render-field="weather.metric-rules" data-refresh-policy="mono-static" data-dashboard-export-divider="weather-metric" data-dashboard-export-shift-y="12" x1="533" y1="292" x2="533" y2="375" stroke="#777" stroke-width="1.5"/><line data-render-field="weather.hourly-rule" data-refresh-policy="mono-static" data-dashboard-export-divider="weather" x1="32" y1="400" x2="768" y2="400" stroke="#171717" stroke-width="2"/><text data-render-field="weather.hourly-title" data-refresh-policy="mono-static" data-dashboard-export-dy="18" x="40" y="450" font-size="34" font-weight="500">${english?'Hourly weather':'逐时天气'}</text>${hourly}</g></svg>`;
}
function dailyQuoteShanghaiDate(){
 const parts=new Intl.DateTimeFormat('en-US',{timeZone:'Asia/Shanghai',year:'numeric',month:'2-digit',day:'2-digit'}).formatToParts(new Date());
 const part=(type:string)=>parts.find(value=>value.type===type)?.value??'';
 return part('year')+'-'+part('month')+'-'+part('day');
}
function dailyQuotePreviewFor(widget?:Partial<Widget>){
  const language=resolveDisplayLanguage(widget?.dailyQuoteLanguage);
 if(widget?.dailyQuoteMode==='custom'){
  const custom=widget.dailyQuoteCustom?.find(value=>typeof value==='string'&&value.trim())?.trim()??'';
   return {text:custom||'添加一条自定义语句',author:'',language};
 }
 const snapshot=widget?.id?getDailyQuoteSnapshot(widget.id):undefined;
 if(snapshot?.valid&&!snapshot.stale&&snapshot.synchronized&&snapshot.date===dailyQuoteShanghaiDate()&&snapshot.mode==='auto')
  // Keep the last real quote visible while the selected language is being
  // saved and the device prepares its matching catalog entry.
  return {text:snapshot.text,author:snapshot.author,language:snapshot.language,catalogIndex:snapshot.catalogIndex};
 return {text:language==='en'?'A new quote is selected offline each day.':'设备每日 00:00 从内置语录中选句',author:'',language};
}

function widgetIllustration(kind:string,widget?:Partial<Widget>){
 if(kind==='lunar_almanac'){
  const unsavedDraft=draftAction==='add'&&draftWidget?.id===widget?.id;
  if(!widget?.id)return lunarAlmanacSampleSvg();
  const sample=(draft=false)=>`<div class="widget-ui-lunar-almanac-wrap" data-lunar-almanac-instance="${esc(widget.id!)}" data-almanac-render-key="sample"${draft?' data-almanac-draft="true"':''}>${lunarAlmanacSampleSvg()}</div>`;
  if(unsavedDraft)return sample(true);
  const snapshot=getLunarAlmanacSnapshot();
  if(!snapshot)return sample();
  const estimatedNow=snapshot?lunarAlmanacEstimatedNow(snapshot):undefined;
  const matches=snapshot?.available===true&&!!estimatedNow&&lunarAlmanacMatchesCurrentDate(snapshot);
  const expectedDate=estimatedNow?lunarAlmanacShanghaiDate(estimatedNow):'';
  const status=matches?'stale':snapshot?.available?'stale':snapshot?.status==='clock-unsynchronized'||snapshot?.status==='clock-unavailable'||snapshot?.status==='out-of-range'||snapshot?.status==='table-error'?snapshot.status:'waiting';
  const renderKey=matches?`ready:${snapshot!.solarDate}`:`${status}:${snapshot?.solarDate??''}:${expectedDate}`;
  const svg=matches?lunarAlmanacDeviceSvg(snapshot!,estimatedNow!):lunarAlmanacUnavailableSvg(status);
  return `<div class="widget-ui-lunar-almanac-wrap" data-lunar-almanac-instance="${esc(widget.id)}" data-almanac-render-key="${esc(renderKey)}">${svg}</div>`;
 }
 if(kind==='gmail_unread'){
  const snapshot=widget?.id?getGmailUnreadSnapshot(widget.id):undefined;
  return `<div class="widget-ui-gmail-unread" ${widget?.id?`data-gmail-instance="${esc(widget.id)}"`:''}>${gmailUnreadWidgetSvg({sample:!widget?.id,snapshot})}</div>`;
 }
 if(kind==='agenda_today'){
  const language=resolveDisplayLanguage(widget?.language);
  const snapshot=widget?.id?getAgendaTodaySnapshot():undefined;
  const currentDate=agendaTodayShanghaiDate();
  const usable=snapshot?.status==='ready'&&snapshot.synchronized&&snapshot.date===currentDate;
   const authExpired=(snapshot?.source==='todoist'||snapshot?.source==='dida365')&&snapshot.lastError==='reauthorize';
   const displaySnapshot=(usable||authExpired)&&snapshot?{...snapshot,status:'ready',provider:snapshot.source,authState:authExpired?'expired':undefined,items:snapshot.items.map(item=>({...item,status:item.completed?'completed':'open',dueKind:item.dueTime?'instant':'date'}))}:undefined;
   return `<div class="widget-ui-agenda-today" ${widget?.id?`data-agenda-instance="${esc(widget.id)}"`:''}>${agendaTodaySvg({language,privacy:widget?.agendaPrivacy===true,snapshot:displaySnapshot,state:authExpired?'auth-expired':widget?.id?'unavailable':'normal'})}</div>`;
 }
 if(kind==='daily_quote'){
   const target=widget?.id?`data-daily-quote-instance="${esc(widget.id)}"`:'data-daily-quote-catalog="true"';
   return `<div class="widget-ui-daily-quote" ${target}>${dailyQuoteSvg(dailyQuotePreviewFor(widget))}</div>`;
 }
 if(kind==='countdown_anniversary'){
  const source=widget?.id?widget:countdownCatalogExample();
  const persisted=!!widget?.id&&state.widgets.some(item=>item===widget);
  const deviceSnapshot=persisted?getCountdownSnapshot(widget!.id):undefined;
  return `<div class="widget-ui-countdown-anniversary" ${widget?.id?`data-countdown-instance="${esc(widget.id)}"`:'data-countdown-catalog="true"'}>${countdownAnniversarySvg(source,new Date(),deviceSnapshot)}</div>`;
 }
 if(kind==='clock'){
   const language=resolveDisplayLanguage(widget?.language);const timeZone=widget?.timeZone??'Asia/Shanghai';
  const snapshot=clockSnapshotFor(widget);
  return `<div class="widget-ui-clock-date" data-time-date-preview ${widget?.id?`data-clock-instance="${esc(widget.id)}"`:''} data-clock-language="${language}" data-clock-time-zone="${esc(timeZone)}">${clockDateSvg(new Date(),language,timeZone,snapshot)}</div>`;
 }
 if(kind==='weather'||kind==='forecast')return `<div class="widget-ui-weather" ${widget?.id?`data-weather-instance="${esc(widget.id)}"`:''}>${weatherIllustration(widget)}</div>`;
 if(kind==='calendar'){
   const language=resolveDisplayLanguage(widget?.language);const data=calendarDays('monday',language);
  return dashboardCalendarSvg({...data,language});
 }
 if(kind==='bambu'){
  const example=!widget?.id;
  const configs=bambuRuntimeConfigs();
  const runtimeConfig=configs.find(item=>item.id===widget?.id)||configs.find(item=>
   item.printerIp===widget?.printerIp?.trim()&&item.accessCode===widget?.accessCode);
  const sharesSinglePrinter=!!runtimeConfig&&configs.length===1;
  const snapshot=example?undefined:getBambuPrinterSnapshot(runtimeConfig?.id??widget!.id,sharesSinglePrinter);
  return `<div class="widget-ui-bambu" ${widget?.id?`data-bambu-instance="${esc(widget.id)}"`:''}>${bambuWidgetSvg({
    printerName:widget?.name??snapshot?.name??'',language:resolveDisplayLanguage(widget?.language),running:snapshot?.running??false,stateKnown:example||!!snapshot?.stateKnown,
   readbackError:!example&&getComponentSnapshotErrors().includes('printers'),
   metricsKnown:example||!!snapshot?.metricsKnown,stale:!example&&!!snapshot?.stale,percent:snapshot?.percent??0,remainingMinutes:snapshot?.remainingMinutes??0,
   currentLayer:snapshot?.currentLayer??0,totalLayers:snapshot?.totalLayers??0,
   lastEventAgeSeconds:snapshot?.lastTerminalEventAgeSeconds??0,lastEventKnown:example||!!snapshot?.lastTerminalEventKnown,
   bedTemperatureC:snapshot?.bedTemperatureC??0,bedTemperatureKnown:example||snapshot?.bedTemperatureC!==null&&snapshot?.bedTemperatureC!==undefined,
  })}</div>`;
 }
 if(kind==='ai_usage'){
  const provider=widget?.aiProvider==='codex'?'codex':'claude';
  const sample=!widget?.id;
  return `<div class="widget-ui-ai-usage" ${widget?.id?`data-ai-usage-instance="${esc(widget.id)}"`:''}>${aiUsageWidgetSvg({provider,sample,language:resolveDisplayLanguage(widget?.language),snapshot:widget?.id?getAiUsageSnapshot(widget.id):undefined})}</div>`;
 }
 return `<div class="widget-ui widget-ui-legacy"><strong>旧版备忘</strong><small>请替换为预设组件</small></div>`;
}
function agendaSourceMessage(source:AgendaSourceMode|''){
 if(!source)return '请选择 Todoist 或滴答清单。';
 if(source==='todoist')return 'Todoist 是唯一事项来源；请在 Todoist 中维护事项。ESP 只缓存当天展示快照。';
 if(source==='dida365')return '滴答清单是唯一事项来源；请在滴答清单中维护事项。ESP 只缓存当天展示快照。';
 return '手动事项是当前可用来源，保存在设备；HTTP 推送服务端接口后续接入。';
}
function agendaTodayShanghaiDate(){
 const parts=new Intl.DateTimeFormat('en-CA',{timeZone:'Asia/Shanghai',year:'numeric',month:'2-digit',day:'2-digit'}).formatToParts(new Date());
 const values=Object.fromEntries(parts.map(part=>[part.type,part.value]));
 return `${values.year}-${values.month}-${values.day}`;
}
function agendaManualSectionMarkup(widget:Partial<Widget>,source:AgendaSourceMode){
 const canManage=widget.id&&source==='manual_http'&&state.agendaSourceMode==='manual_http';
 const gateText=source!=='manual_http'?'当前来源由原应用维护事项；请在原应用中添加或修改。':!widget.id?'先保存组件，再进入设置管理设备内事项。手动事项保存在 ESP，不写入浏览器。云端 HTTP 推送接口尚未开放。':state.agendaSourceMode!=='manual_http'?'先保存“手动事项 + HTTP 推送”来源，再管理设备内事项。':'';
 const editor=widget.id?`<div id="agenda-manual-editor" class="agenda-manual-editor" ${canManage?'':'hidden'}><p class="agenda-data-note">设备最多保存 20 项。已完成事项保留到当天结束；未完成逾期 7 天后于第 8 天清除。设备联网后每天读取当日快照。</p><form id="agenda-task-form" class="agenda-task-form"><input id="agenda-task-id" type="hidden"><label class="component-clock-field"><span>事项</span><input id="agenda-task-title" type="text" maxlength="48" autocomplete="off" placeholder="例如：提交周报" required></label><div class="agenda-task-date-row"><label class="component-clock-field"><span>日期</span><input id="agenda-task-date" type="date" value="${agendaTodayShanghaiDate()}" required></label><label class="component-clock-field"><span>时间（可留空）</span><input id="agenda-task-time" type="time"></label></div><label class="agenda-priority-control"><input id="agenda-task-priority" type="checkbox"><span>最高优先级</span></label><div class="agenda-task-actions"><button id="agenda-task-submit" type="submit">添加事项</button><button id="agenda-task-cancel" type="button" class="secondary" hidden>取消编辑</button><button id="agenda-manual-reload" class="secondary" type="button">重新读取</button></div></form><p id="agenda-manual-status" class="agenda-manual-status" role="status" aria-live="polite">连接并认证设备后读取事项。</p><div id="agenda-manual-list" class="agenda-manual-list" aria-live="polite"></div></div>`:'';
 return `<div id="agenda-manual-area" class="agenda-manual-area"><p id="agenda-manual-gate" class="${source==='manual_http'?'agenda-data-note':'agenda-provider-guide'}" ${canManage?'hidden':''}>${gateText}</p>${editor}</div>`;
}
function requestAgendaManual<T>(detail:Record<string,unknown>):Promise<T>{
 return new Promise((resolve,reject)=>{
  const operation=detail.operation as 'list'|'upsert'|'delete';const agenda=state.widgets.find(widget=>widget.kind==='agenda_today');
  if(deviceConfigState!=='ready'||!deviceConfigSnapshot||!agenda){reject(new Error('AGENDA_CONFIG_UNSUPPORTED'));return;}
  const config=detail.config as AgendaComponentRuntimeConfig|undefined;
  if(config?.source!=='manual_http'||state.agendaSourceMode!=='manual_http'){reject(new Error('AGENDA_SOURCE_LOCKED'));return;}
  const items=[...(agenda.agendaManualItems??[])];
  if(operation==='list'){resolve({settings:config,items} as T);return;}
  let next:AgendaManualUiItem[];
  if(operation==='upsert'){
   const item=detail.item as AgendaManualUiItem|undefined;if(!item){reject(new Error('AGENDA_CONFIG_INVALID'));return;}
   const index=items.findIndex(value=>value.id===item.id);if(index<0&&items.length>=20){reject(new Error('task-limit'));return;}
   next=index<0?[...items,item]:items.map(value=>value.id===item.id?item:value);
  }else if(operation==='delete'){
   const id=detail.id as string|undefined;if(!id||!items.some(item=>item.id===id)){reject(new Error('task-missing'));return;}next=items.filter(item=>item.id!==id);
  }else {reject(new Error('AGENDA_CONFIG_INVALID'));return;}
  const candidate={...agenda,agendaManualItems:next};const widgets=state.widgets.map(widget=>widget.id===agenda.id?candidate:widget);
  void submitDeviceConfig([componentChange(candidate)],widgets).then(()=>resolve({ok:true} as T)).catch(error=>reject(new Error(error instanceof Error?error.message:'AGENDA_DEVICE_FAILED')));
 });
}
function gmailErrorText(code:string){
 const known:Record<string,string>={
  'authorization-denied':'已取消 Google 授权。','google-authorization-expired':'Google 授权已失效，请重新授权。',
  'google-oauth-client-invalid':'Google OAuth 客户端无效；请确认使用 Google Cloud 中的 Desktop app 客户端。',
  'google-oauth-client-unsupported':'Google 拒绝了此 OAuth 客户端类型；请确认私有配置使用 Desktop app 客户端。',
  'google-oauth-client-secret-required':'Google 要求换票请求带上 OAuth 客户端生成的 secret。请检查 ESP 私有部署配置，并重启本机预览服务后重试。',
  'gmail-client-config-incomplete':'Node 服务缺少 Gmail OAuth 配置；请检查服务端配置并重启 Node。',
  'deployment-client-secret-missing':'Node 服务缺少 Gmail OAuth 配置；请检查服务端配置并重启 Node。',
  'google-oauth-redirect-mismatch':'Google 回调配置不匹配；请确认使用 Desktop app 客户端并重新发起授权。',
  'google-oauth-pkce-invalid':'Google 未接受本次 PKCE 校验；请重新发起授权。',
  'google-oauth-grant-type-invalid':'Google 未接受授权码交换类型；请重试，若仍失败请报告此错误。',
  'google-authorization-code-invalid':'Google 未接受本次授权码；授权码只能使用一次，请重新登录授权。',
  'google-refresh-token-missing':'Google 未返回可长期刷新的令牌；请重试授权，并确认授权窗口显示 Gmail 只读权限。',
  'google-token-response-invalid':'Google 返回的令牌数据格式无效；请重新授权。',
  'gmail-client-id-not-configured':'此部署尚未配置 Gmail OAuth 客户端；请联系部署者完成服务配置。',
  'deployment-client-id-missing':'Node 服务未配置 Gmail OAuth 客户端，无法完成授权。',
  'gmail-loopback-listener-busy':'本机授权回调端口启动失败；请关闭重复的 Gmail 授权窗口后重试。',
  'GMAIL_DEVICE_NOT_CONNECTED':'请先连接并认证 ESP。','GMAIL_DEVICE_BUSY':'ESP 正在处理其他操作，请稍后重试。',
  'GMAIL_CONFIG_UNSUPPORTED':'当前固件不支持 Gmail 配置，请升级固件并重新连接。',
  'GMAIL_CONFIG_TIMEOUT':'ESP 尚未确认 Gmail 授权保存结果；请检查设备连接后重试。',
  'GMAIL_CONFIG_INVALID':'Gmail 配置无效，ESP 未更改原配置。','GMAIL_CREDENTIALS_INVALID':'Gmail 授权信息无效，请重新授权。',
  'credentials-invalid':'Gmail 授权信息无效，请重新授权。','active-limit':'ESP 活跃组件数量已达上限，原配置保留。',
  'storage-busy':'ESP 正在保存其他设置，请稍后重试。',
  'storage-failed':'ESP 保存失败，原配置保留。','no-memory':'ESP 暂无足够内存，原配置保留。',
  'not-found':'ESP 上没有这条 Gmail 授权记录。','reauthorize':'Gmail 授权已失效，请重新授权；ESP 保留最后一次有效读数。',
  'gmail-forbidden':'Google 拒绝了 Gmail 查询。请检查 Gmail API、只读授权范围和配额；ESP 保留最后一次有效读数。',
  'token-network-failed':'ESP 无法连接 Google 授权服务；稍后会重试，旧读数仍保留。',
  'gmail-network-failed':'ESP 暂时无法连接 Gmail；稍后会重试，旧读数仍保留。',
  'token-http-error':'Google 授权服务返回错误；请检查 OAuth 客户端设置。',
  'gmail-http-error':'Gmail API 返回错误；请检查 Gmail API 和 Google Cloud 配额。',
  'gmail-response-invalid':'Gmail API 返回的数据无法识别；旧读数仍保留。',
  'token-response-invalid':'Google 授权返回的数据无法识别，请重新授权。',
  'provider-response-too-large':'Google 返回的数据超出设备限制；旧读数仍保留。',
 };
 if(known[code])return known[code];
 if(code.startsWith('google-oauth-provider-'))return `Google OAuth 返回错误码 ${code.slice('google-oauth-provider-'.length)}；请检查 OAuth 客户端类型、回调配置和授权范围。`;
 if(/^google-token-http-\d{3}$/.test(code))return `Google 令牌服务返回 HTTP ${code.slice('google-token-http-'.length)}；请稍后重试或检查 OAuth 配置。`;
 return /[\u3400-\u9fff]/.test(code)?code:`请求失败（${code||'未知错误'}）。`;
}
function agendaNewId(){
 const bytes=new Uint8Array(16);
 if(globalThis.crypto?.getRandomValues)globalThis.crypto.getRandomValues(bytes);else for(let i=0;i<bytes.length;i++)bytes[i]=Math.floor(Math.random()*256);
 return Array.from(bytes,value=>value.toString(16).padStart(2,'0')).join('');
}
function agendaManualItemsMarkup(items:AgendaManualUiItem[]){
 if(!items.length)return '<p class="agenda-manual-empty">设备内没有手动事项。</p>';
 return `<ul>${items.map(item=>`<li data-agenda-item="${esc(item.id)}"><div class="agenda-manual-item-copy"><strong>${esc(item.title)}</strong><small>${esc(item.dueDate)}${item.dueTime?` · ${esc(item.dueTime.slice(0,5))}`:' · 全天'}${item.priority==='high'?' · 高优先级':''}${item.completed?' · 已完成':''}</small></div><div class="agenda-manual-item-actions"><button type="button" class="secondary" data-agenda-action="edit" data-agenda-id="${esc(item.id)}">编辑</button><button type="button" class="secondary" data-agenda-action="toggle" data-agenda-id="${esc(item.id)}">${item.completed?'撤销完成':'完成'}</button><button type="button" class="secondary" data-agenda-action="delete" data-agenda-id="${esc(item.id)}">删除</button></div></li>`).join('')}</ul>`;
}
function agendaComponentSettingsMarkup(widget:Partial<Widget>,source:AgendaSourceMode|''){
 const selected=(value:AgendaSourceMode)=>source===value?'selected':'';
 const compatibility=dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,'agenda_today');
 const todoistSupport=compatibility.agendaTodoist===true,didaSupport=compatibility.agendaDida===true;
 const english=resolveDisplayLanguage(widget.language)==='en';
 const todoistGuide=english
  ?'Select “Sign in to Todoist” and grant read access in the new window. This page detects the callback and reports success or failure automatically. The refresh token stays temporarily in this page and is sent to the ESP only when you select “Save and sync to ESP”. The ESP refreshes it automatically and connects directly to Todoist for daily updates. Only today’s snapshot is cached on the ESP.'
  :'点击“登录 Todoist”，在新窗口登录并授权读取。授权回调完成后，本页会自动确认并显示成功或失败。refresh token 只暂存在本页；点击页面底部“保存并同步到 ESP”后才提交设备。ESP 自动刷新 token，并直接连接 Todoist 拉取当天事项；设备仅缓存当天快照。';
 const didaGuide=english
  ?'In Dida365 Web, open Avatar → Settings → Account & Security → API Token, then create and copy a token. Paste it here and select “Save and sync to ESP”. The page checks its format; the ESP stores it and connects directly to Dida365 for daily updates. Only today’s snapshot is cached on the ESP.'
  :'在滴答清单网页版打开「头像 → 设置 → 账户与安全 → API 口令」，创建并复制口令。粘贴到此处后点击“保存并同步到 ESP”。网页只检查口令格式；口令直接保存到 ESP，由设备直连滴答清单获取当天事项，设备仅缓存当天快照。';
 const todoistState=todoistSupport?'尚未授权。完成授权后，本页会自动显示结果；凭据只暂存在本页，保存时才提交 ESP。':'请先升级到包含 Todoist 授权能力的固件。';
 const didaState=didaSupport?'口令会在点击“保存并同步到 ESP”时直接提交设备。':'请先升级到包含滴答清单支持的固件。';
 return `${languageSettingMarkup('agenda-language',widget.language??'default','组件显示语言')}<div class="agenda-data-settings"><div class="agenda-data-heading"><h3>数据设置</h3><label class="agenda-privacy-control"><span>隐私模式</span><span class="agenda-switch"><input id="agenda-privacy" type="checkbox" ${widget.agendaPrivacy?'checked':''} aria-label="隐私模式，仅显示待办数量和逾期数量"><span class="agenda-switch-track" aria-hidden="true"></span></span></label></div><label class="component-clock-field agenda-source-field" for="agenda-source"><span>事项来源</span><select id="agenda-source">${source==='manual_http'?'<option value="" selected disabled>当前手动事项来源</option>':!source?'<option value="" selected disabled>请选择事项来源</option>':''}<option value="todoist" ${selected('todoist')} ${todoistSupport?'':'disabled'}>Todoist${todoistSupport?'':'（固件待升级）'}</option><option value="dida365" ${selected('dida365')} ${didaSupport?'':'disabled'}>滴答清单${didaSupport?'':'（固件待升级）'}</option></select></label><p id="agenda-source-status" class="agenda-source-status" role="status" aria-live="polite">${agendaSourceMessage(source)}</p><section id="agenda-todoist-setup" class="agenda-provider-setup" ${source==='todoist'?'':'hidden'}><h4>Todoist 授权</h4><div class="agenda-task-actions"><button id="agenda-todoist-authorize" type="button" ${todoistSupport?'':'disabled'}>登录 Todoist</button></div><input id="agenda-todoist-staged-client-id" type="hidden"><input id="agenda-todoist-staged-refresh-token" type="hidden"><p id="agenda-todoist-guide" class="agenda-todoist-guide" aria-live="polite">${esc(todoistGuide)}</p><p id="agenda-todoist-status" class="agenda-manual-status agenda-todoist-status" data-auth-state="idle" role="status" aria-live="polite">${todoistState}</p></section><section id="agenda-dida-setup" class="agenda-provider-setup" ${source==='dida365'?'':'hidden'}><h4>${english?'Dida365 authorization':'滴答清单授权'}</h4><label class="component-clock-field" for="agenda-dida-token"><span>${english?'API token':'API 口令'}</span><input id="agenda-dida-token" type="password" autocomplete="off" maxlength="256" placeholder="${english?'Paste your Dida365 API token':'粘贴滴答清单 API 口令'}"></label><p class="agenda-todoist-guide" id="agenda-dida-guide" aria-live="polite">${esc(didaGuide)}</p><p id="agenda-dida-status" class="agenda-manual-status agenda-todoist-status" data-auth-state="idle" role="status" aria-live="polite">${didaState}</p></section>${source?agendaManualSectionMarkup(widget,source):''}<p class="agenda-data-note">来源互斥，切换不复制事项。Todoist / 滴答清单由 ESP 直接读取原应用并缓存当天快照。${source?'手动 + HTTP 来源才可在控制台管理事项。':''}</p></div>`;
}
function gmailUnreadSettingsMarkup(widget:Widget){
 const compatibility=dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,'gmail_unread');
 const supported=compatibility.gmailConfig===true;
 const existing=state.widgets.some(item=>item.id===widget.id&&item.kind==='gmail_unread');
 const initialStatus=existing?'连接并认证 ESP 后读取 Gmail 缓存。新授权令牌仅暂存在本页。':'完成 Google 只读授权后，保存时才会把令牌提交到 ESP。';
 return `<h2>Gmail 授权</h2><div class="agenda-task-actions"><button id="gmail-authorize" type="button" ${supported?'':'disabled'}>使用 Google 登录</button></div><input id="gmail-staged-refresh-token" type="hidden"><p id="gmail-guide" class="agenda-todoist-guide">本机开发预览使用桌面应用 OAuth 客户端和本机回调。公网服务使用 Web 应用 OAuth 客户端与 HTTPS 回调，请勿将桌面应用客户端用于公网发布。Google Cloud 需启用 Gmail API。应用仅请求 Gmail 只读权限并获取 INBOX 未读数量；面向外部用户正式发布前，需完成 Google 要求的品牌和受限权限验证。</p><p id="gmail-status" class="agenda-manual-status agenda-todoist-status" data-auth-state="idle" role="status" aria-live="polite">${esc(initialStatus)}</p><p class="hint">授权令牌只暂存在本页；点击“保存并同步到 ESP”后 refresh token 才提交设备。Node 服务按需代换 access token，ESP 在有效期内缓存，并每 5 分钟读取 INBOX 未读数。设备 NVS 当前不加密用户组件凭据。</p><h2>屏幕效果预览</h2><div class="component-gmail-preview" role="img" aria-label="Gmail 未读数 1×1 黑白屏幕预览">${widgetIllustration('gmail_unread',widget)}</div><p class="component-preview-note">1×1 黑白卡片：Gmail 图标与“Unread Inbox: 数量”。网页只读 ESP 缓存；当前动态屏幕绘制和自动刷新尚未接入。</p>`;
}
function presetThumbnail(preset:{kind:string;title:string;w:number;h:number}){
 return `<div class="preset-thumb preset-thumb-${preset.kind} preset-thumb-size-${preset.w}-${preset.h}" role="img" aria-label="${esc(preset.title)}屏幕效果缩略图，占用${preset.w}×${preset.h}格">${widgetIllustration(preset.kind)}</div>`;
}
function updateWeatherUnitSettingFromSnapshot(){
 if(route!=='component'||draftWidget?.kind!=='weather'||weatherUnitDraftTouchedId===draftWidget.id)return;
 const unit=draftWidget.temperatureUnit??'c';
 page.querySelectorAll<HTMLButtonElement>('[data-weather-unit]').forEach(button=>button.setAttribute('aria-pressed',String(button.dataset.weatherUnit===unit)));
}
function updateWeatherPreviews(){
 document.querySelectorAll<HTMLElement>('.widget-ui-weather[data-weather-instance]').forEach(node=>{
  const id=node.dataset.weatherInstance;
  const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
  if(widget)updatePreviewContents(node,weatherIllustration(widget));
 });
}
function updateBambuPreviews(){
 document.querySelectorAll<HTMLElement>('.widget-ui-bambu[data-bambu-instance]').forEach(node=>{
  const id=node.dataset.bambuInstance;
  const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
  if(widget)updatePreviewWrapperContents(node,widgetIllustration('bambu',widget));
 });
}
function updateDailyQuotePreviews(){
 page.querySelectorAll<HTMLElement>('.widget-ui-daily-quote[data-daily-quote-instance]').forEach(node=>{
  const id=node.dataset.dailyQuoteInstance;
  const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
  if(widget)updateDailyQuoteSvg(node,dailyQuotePreviewFor(widget));
 });
}
function updateAgendaPreviews(){
 page.querySelectorAll<HTMLElement>('.widget-ui-agenda-today[data-agenda-instance]').forEach(node=>{
  const detailPreviewState=page.querySelector<HTMLSelectElement>('#agenda-preview-state');
  if(node.closest('.component-agenda-preview')&&detailPreviewState&&detailPreviewState.value!=='normal')return;
  const id=node.dataset.agendaInstance;
  const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
  if(widget)updatePreviewWrapperContents(node,widgetIllustration('agenda_today',widget));
 });
}
function updateGmailPreviews(){
 page.querySelectorAll<HTMLElement>('.widget-ui-gmail-unread[data-gmail-instance]').forEach(node=>{
  if(node.contains(document.activeElement))return;
  const id=node.dataset.gmailInstance;
  const widget=(draftWidget?.id===id?draftWidget:state.widgets.find(item=>item.id===id))??undefined;
  if(widget)updatePreviewWrapperContents(node,widgetIllustration('gmail_unread',widget));
 });
}
function updateGmailAuthorizationStatusFromSnapshot(){
 if(route!=='component'||draftWidget?.kind!=='gmail_unread')return;
 const status=$('gmail-status');
 if(!status||!['idle','waiting-device','authorized','expired','sync-error'].includes(status.dataset.authState??''))return;
 const snapshot=getGmailUnreadSnapshot(draftWidget.id);
 if(!snapshot)return;
 if(snapshot.lastError==='reauthorize'){
  status.dataset.authState='expired';status.textContent='Gmail 授权已失效。请重新授权并保存组件；设备仍保留最后一次有效未读数。';
 }else if(snapshot.status==='ready'&&snapshot.stale){
  status.dataset.authState='sync-error';status.textContent=`ESP 暂时无法更新；显示上次读取的 ${snapshot.unreadCount} 封未读邮件。${gmailErrorText(snapshot.lastError||'读取失败')}`;
 }else if(snapshot.status==='ready'){
  status.dataset.authState='authorized';status.textContent=`ESP 已读取 Gmail 收件箱：${snapshot.unreadCount} 封未读邮件。`;
 }else{
  status.dataset.authState='waiting-device';status.textContent=snapshot.lastError==='updating'?'ESP 正在读取 Gmail 未读数。':`等待 ESP 首次读取${snapshot.lastError?`（${snapshot.lastError}）`:''}。`;
 }
}
function updateAgendaAuthorizationStatusFromSnapshot(){
 const snapshot=getAgendaTodaySnapshot();
 const language=($('agenda-language') as HTMLSelectElement|null)?.value??draftWidget?.language;
 const english=resolveDisplayLanguage(language)==='en';
 const providers:[AgendaSourceMode,string,string,string][]=[
  ['todoist','agenda-todoist-status','Todoist','Todoist'],['dida365','agenda-dida-status','Dida365','滴答清单'],
 ];
 for(const [source,id,englishName,chineseName] of providers){
  const status=document.getElementById(id);
  if(!(status instanceof HTMLElement)||!['idle','authorized','expired','sync-error'].includes(status.dataset.authState??'')||snapshot?.source!==source)continue;
  if(snapshot.lastError==='reauthorize'){
   status.dataset.authState='expired';
   status.textContent=english?`${englishName} authorization expired. Reauthorize and save the component.`:`${chineseName}授权已失效。请重新授权并保存组件。`;
  }else if(snapshot.status==='ready'&&snapshot.synchronized&&!snapshot.stale&&snapshot.date===agendaTodayShanghaiDate()){
   status.dataset.authState='authorized';
   status.textContent=english?`Authorization confirmed: the ESP recently read today’s ${englishName} tasks.`:`授权已确认：ESP 最近成功读取了${chineseName}今日待办。`;
  }else if(snapshot.lastError){
   status.dataset.authState='sync-error';
   status.textContent=english?`${englishName} sync failed; authorization could not be confirmed.`:`${chineseName}同步失败；暂时无法确认授权状态。`;
  }
 }
}
function updateAiPreviews(){page.querySelectorAll<HTMLElement>('.widget-ui-ai-usage[data-ai-usage-instance]').forEach(node=>{const widget=state.widgets.find(w=>w.id===node.dataset.aiUsageInstance);if(widget)updatePreviewWrapperContents(node,widgetIllustration('ai_usage',widget));});}
function updateComponentPreviews(){updateAiPreviews();updateClockDatePreviews();updateCountdownPreviews();updateWeatherUnitSettingFromSnapshot();updateWeatherPreviews();updateBambuPreviews();updateDailyQuotePreviews();updateAgendaPreviews();updateGmailPreviews();updateAgendaAuthorizationStatusFromSnapshot();updateGmailAuthorizationStatusFromSnapshot();}
document.addEventListener('msp:component-snapshot-updated',updateComponentPreviews);
void Promise.all([document.fonts.ready,document.fonts.load('700 24px "Noto Serif SC Quote"','尽信书'),loadTargetedFonts()]).then(()=>{clearDailyQuoteFontMetrics();updateDailyQuotePreviews();updateCountdownPreviews();updateBambuPreviews();updateAiPreviews();updateWeatherPreviews();});
function languageSettingMarkup(id:string,language:string,label='显示语言'){
 return `<label class="component-clock-field"><span>${label}</span><select id="${id}"><option value="default" ${language==='default'?'selected':''}>默认语言（当前${currentGlobalLanguage()==='en'?'English':'中文'}）</option><option value="zh" ${language==='zh'?'selected':''}>中文（单独指定）</option><option value="en" ${language==='en'?'selected':''}>English</option></select></label>`;
}
function weatherSettingsMarkup(widget:Widget){const supported=displayDetection.firmwareCapabilities.includes('w-f');const unit=widget.temperatureUnit??'c';return `<div class="weather-language-setting">${languageSettingMarkup('weather-language',widget.language??'default','组件显示语言')}<small>语言也用于城市搜索候选名称。已有城市名称不会自动翻译；切换语言后请重新搜索并选择城市。</small></div><div class="weather-unit-setting"><span id="weather-unit-label">温度单位</span><div class="weather-unit-options" role="group" aria-labelledby="weather-unit-label"><button type="button" class="secondary" data-weather-unit="c" aria-pressed="${unit==='c'}">摄氏度 °C</button><button type="button" class="secondary" data-weather-unit="f" aria-pressed="${unit==='f'}" ${supported?'':'disabled'}>华氏度 °F</button></div></div>${supported?'':'<small>当前 ESP 固件未通告华氏温度支持；天气仍按摄氏度显示。</small>'}${locationMarkup(widget)}`;}
function clockSettingsMarkup(widget:Widget){
 const language=widget.language??'default';const timeZone=widget.timeZone??'Asia/Shanghai';
 const customZone=timeZone!=='browser'&&!CLOCK_TIME_ZONES.some(zone=>zone.value===timeZone);
 const selectedZone=customZone?'__custom__':timeZone;
 const timeZoneOptions=[...CLOCK_TIME_ZONES.map(zone=>`<option value="${zone.value}" ${selectedZone===zone.value?'selected':''}>${zone.label}</option>`),'<option value="browser" '+(selectedZone==='browser'?'selected':'')+'>跟随浏览器时区</option>','<option value="__custom__" '+(customZone?'selected':'')+'>自定义 IANA 时区…</option>'].join('');
 return `<div class="component-clock-settings">${languageSettingMarkup('clock-language',language)}<label class="component-clock-field"><span>时间来源</span><span class="component-readonly-setting">自动读取当前时间</span></label><label class="component-clock-field component-clock-timezone"><span>时区</span><select id="clock-time-zone">${timeZoneOptions}</select></label><div id="clock-custom-zone-wrap" class="component-clock-custom-zone" ${customZone?'':'hidden'}><label class="component-clock-field"><span>自定义时区标识</span><input id="clock-custom-zone" type="text" value="${customZone?esc(timeZone):''}" placeholder="例如 America/Los_Angeles" autocomplete="off" spellcheck="false"></label><small>使用 IANA 时区名称；例如 Asia/Shanghai 或 America/Los_Angeles。</small></div></div>`;
}
function dailyQuoteSettingsMarkup(widget:Widget){
 const mode=widget.dailyQuoteMode==='custom'?'custom':'auto';
 const quotes=widget.dailyQuoteCustom??[];
 const visibleCount=Math.max(quotes.length,mode==='custom'?1:0);
 const rows=Array.from({length:5},(_,index)=>`<div class="daily-quote-custom-row" data-daily-quote-row="${index}" ${index<visibleCount?'':'hidden'}><label class="component-clock-field" for="daily-quote-text-${index}"><span>语句 ${index+1}</span><input id="daily-quote-text-${index}" data-daily-quote-input="${index}" type="text" maxlength="80" autocomplete="off" value="${esc(quotes[index]??'')}" placeholder="输入一条语句"><small data-daily-quote-count="${index}">0 / 80 UTF-8 字节</small></label><button class="secondary daily-quote-remove" type="button" data-daily-quote-remove="${index}" aria-label="移除语句 ${index+1}">移除</button></div>`).join('');
 return `<div class="daily-quote-settings"><div class="daily-quote-mode" role="group" aria-label="语句来源"><button type="button" class="secondary" data-daily-quote-mode="auto" aria-pressed="${mode==='auto'}">自动</button><button type="button" class="secondary" data-daily-quote-mode="custom" aria-pressed="${mode==='custom'}">自定义语句</button></div>${languageSettingMarkup('daily-quote-language',widget.dailyQuoteLanguage??'default','语录语言')}<section id="daily-quote-custom-wrap" class="daily-quote-custom-wrap" ${mode==='custom'?'':'hidden'}><p class="hint">最多添加 5 条；保存后由设备保存并运行。</p><div class="daily-quote-custom-list">${rows}</div><button id="daily-quote-add" class="secondary" type="button" ${visibleCount>=5?'hidden':''}>添加语句</button><p id="daily-quote-validation" class="hint" role="status" aria-live="polite"></p></section><h2>屏幕效果预览</h2><div class="component-daily-quote-preview" role="img" aria-label="一言组件按2×1屏幕区域等比显示">${widgetIllustration('daily_quote',widget)}</div><p class="component-preview-note">短句优先放大并居中；长句优先保持单行，必要时按语义断句并将后续行向右下错位。作者署名固定在底部小字区域；自定义语句署名为 Custom。固件屏幕绘制沿用后续统一渲染机制。</p></div>`;
}
let aiPanel:ReturnType<typeof bindAiPanel>|undefined;
function bindAIUsageSettings(widget:Widget,visualOnly=false){aiPanel=bindAiPanel(page,widget,visualOnly);}
function removeWidget(id:string){
 if(!state.widgets.some(value=>value.id===id))return false;
 state.widgets=state.widgets.filter(value=>value.id!==id);
 active=state.widgets[0]?.id??'';
 return true;
}
function diagram(edit=false,disabled=false){
 const occupied=new Set<string>();
 for(const widget of state.widgets)for(let row=widget.row;row<widget.row+widget.h;row++)for(let col=widget.col;col<widget.col+widget.w;col++)occupied.add(`${col},${row}`);
 const gridPosition=(col:number,row:number,w=1,h=1)=>`data-col="${col}" data-row="${row}" data-span-cols="${w}" data-span-rows="${h}"`;
 const widgets=state.widgets.map(w=>{
  const widgetName=DASHBOARD_PRESETS.find(item=>item.kind===w.kind)?.title??w.title;
   const clockClass=w.kind==='clock'?'tile-clock-date':'';
   const lunarClass=w.kind==='lunar_almanac'?'tile-lunar-almanac':'';
  const weatherClass=w.kind==='weather'?'tile-weather':'';
  const bambuClass=w.kind==='bambu'?'tile-bambu':'';
  const aiUsageClass=w.kind==='ai_usage'?'tile-ai-usage':'';
  const countdownClass=w.kind==='countdown_anniversary'?'tile-countdown-anniversary':'';
  const dailyQuoteClass=w.kind==='daily_quote'?'tile-daily-quote':'';
  const agendaClass=w.kind==='agenda_today'?'tile-agenda-today':'';
  return edit
    ?`<button type="button" class="tile ${clockClass} ${lunarClass} ${weatherClass} ${bambuClass} ${aiUsageClass} ${countdownClass} ${dailyQuoteClass} ${agendaClass} secondary ${w.id===active?'selected':''}" data-widget="${w.id}" data-widget-kind="${w.kind}" data-render-language="${resolveDisplayLanguage(w.kind==='daily_quote'?w.dailyQuoteLanguage:w.language)}" data-grid-cell="${w.col},${w.row}" ${gridPosition(w.col,w.row,w.w,w.h)} aria-label="${esc(widgetName)}，占用${w.w}×${w.h}格，第${w.col}列第${w.row}行" data-drag="true" ${disabled?'disabled':''}>${widgetIllustration(w.kind,w)}</button>`
    :`<div class="tile ${clockClass} ${lunarClass} ${weatherClass} ${bambuClass} ${aiUsageClass} ${countdownClass} ${dailyQuoteClass} ${agendaClass} preview-widget" role="img" data-widget="${w.id}" data-widget-kind="${w.kind}" data-render-language="${resolveDisplayLanguage(w.kind==='daily_quote'?w.dailyQuoteLanguage:w.language)}" data-grid-cell="${w.col},${w.row}" ${gridPosition(w.col,w.row,w.w,w.h)} aria-label="${esc(widgetName)}，占用${w.w}×${w.h}格">${widgetIllustration(w.kind,w)}</div>`;
 }).join('');
 const empty=[];
 for(let row=1;row<=DASHBOARD_GRID_ROWS;row++)for(let col=1;col<=DASHBOARD_GRID_COLUMNS;col++)if(!occupied.has(`${col},${row}`)){
  const attrs=`data-grid-cell="${col},${row}" ${gridPosition(col,row)}`;
  empty.push(edit
   ?`<button type="button" class="tile empty-cell" ${attrs} data-add-cell="${col},${row}" aria-label="空位置，第${col}列第${row}行，添加组件" ${disabled?'disabled':''}><span aria-hidden="true">＋</span><small>添加</small></button>`
   :`<div class="tile empty-cell preview" ${attrs} aria-hidden="true"></div>`);
 }
 return `<div class="dashboard ${edit?'editable':''}" id="layout-grid" aria-label="三列自由布局">${widgets}${empty.join('')}</div>`;
}
function beginAddWidget(col:number,row:number){
 if(!fits(state.widgets,{id:'__preset_probe__',kind:'note',title:'',text:'',col,row,w:1,h:1,enabled:true})){notify('该位置已被占用，请选择空格。');return;}
 pendingAddCell={col,row};go('catalog');
}
function presetCandidate(preset:{kind:string;title:string;w:number;h:number},id:string,position:{col:number;row:number}):Widget{
 const today=localDateString();
 return {id,kind:preset.kind,title:preset.title,text:preset.kind==='clock'?'24':'',...position,w:preset.w,h:preset.h,enabled:true,
  ...(preset.kind==='clock'?{timeZone:'Asia/Shanghai'}:{}),...(preset.kind==='weather'?{locationMode:'geo' as const}:{}),
  ...(preset.kind==='agenda_today'?{agendaPrivacy:false}:{}),
  ...(preset.kind==='ai_usage'?{aiProvider:'codex' as const}:{}),
  ...(preset.kind==='bambu'?{name:'',printerIp:'',accessCode:''}:{}),
  ...(preset.kind==='countdown_anniversary'?{name:'',date:today,repeat:false,mode:'down' as const,startDate:today,icon:'hourglass' as const}:{})};
}
function findPresetPlacement(preset:{kind:string;title:string;w:number;h:number},id:string,preferred:{col:number;row:number}|null,ignoreId=id,allowRelocate=false){
 const positions=preferred?[preferred]:Array.from({length:DASHBOARD_GRID_COLUMNS*DASHBOARD_GRID_ROWS},(_,index)=>({col:index%DASHBOARD_GRID_COLUMNS+1,row:Math.floor(index/DASHBOARD_GRID_COLUMNS)+1}));
 const visited=new Set<string>();
 for(const position of positions){
  const key=`${position.col},${position.row}`;if(visited.has(key))continue;visited.add(key);
 const candidate=presetCandidate(preset,id,position);
  if(fits(state.widgets,candidate,ignoreId))return candidate;
 }
 if(preferred&&allowRelocate){
  for(let row=1;row<=6;row++)for(let col=1;col<=3;col++){
   const candidate=presetCandidate(preset,id,{col,row});
   if(fits(state.widgets,candidate,ignoreId))return candidate;
  }
 }
 return null;
}
function render(){
 if(route!=='component'||draftWidget?.kind!=='gmail_unread')stopGmailOAuth();
 aiPanel?.dispose();aiPanel=undefined;
 if(state.widgets.length&&!state.widgets.some(widget=>widget.id===active))active=state.widgets[0].id;
 sections.forEach(s=>pool.append(s));
 // Retain live controls and their existing BLE event handlers between routes.
 Array.from(page.querySelectorAll('[data-live]')).forEach(n=>pool.append(n));
 page.replaceChildren(); $('page-title').textContent=titles[route];$('back').hidden=route==='home';
 if(pendingRouteNotice)notify(pendingRouteNotice);pendingRouteNotice='';
 if(route==='upload'&&!hasUsableScreen()){
  page.innerHTML='<p class="hint">ESP 当前没有可用屏幕型号，图片操作已锁定。请先选择屏幕型号。</p>';
 } else if(route==='home'){
  const profileId=activeProfileId();
  const profile=profileId?DISPLAY_PROFILES[profileId]:null;
  const selectionValue=pendingProfileId!==undefined?pendingProfileId:profileId;
  const dashboardAllowed=profileId==='gdey075t7-gray4';
 const modeKnown=displayDetection.selectedWorkModeConfirmed;
 const visibleMode=modeKnown?state.mode:null;
 const dashboardPreview=dashboardAllowed?diagram():`<div class="paper">${esc(dashboardUnavailableMessage())}</div>`;
 const preview=visibleMode==='dashboard'?dashboardPreview:visibleMode==='photos'?`<div class="paper ${profile?.aspectRatio===1.5?'paper-ratio-3-2':'paper-ratio-5-3'}">${profile?`${esc(profile.name)} · ${profile.width}×${profile.height} · ${profile.aspectRatio===1.5?'3:2':'5:3'} · ${profile.paletteName}`:'请先在上方选择屏幕型号'}<br><span id="home-count"></span></div>`:`<div class="paper">连接并认证底座后读取 ESP 保存的工作模式</div>`;
 const currentModeTitle=visibleMode==='dashboard'?'仪表盘预览':visibleMode==='photos'?'静态图片':'当前模式';
 const modeAction=visibleMode==='dashboard'?button('仪表盘设置','dashboard',profileId!=='gdey075t7-gray4'):visibleMode==='photos'?button('静态图片设置','gallery',!profile):button('读取设备模式后进入设置','dashboard',true);
  page.innerHTML=`<div class="home-device-strip"><a href="#search" id="home-ble" class="home-strip-cell"><span class="home-strip-label">${homeStatusIcon('bluetooth')}蓝牙 / 固件</span><strong id="home-ble-status" aria-live="polite"></strong><small id="home-ble-firmware" hidden></small></a><a href="#network" id="home-wifi" class="home-strip-cell home-network-cell"><span class="home-strip-label">${homeStatusIcon('wifi')}Wi-Fi 配网</span><strong id="home-wifi-state">连接后确认</strong><small id="home-ip">等待读取 IP</small></a><div class="home-strip-cell" data-state="connected"><span class="home-strip-label">${homeStatusIcon('screen')}屏幕连接</span><strong>已连接</strong><small>暂按在线 · 未检测插拔</small></div><label id="home-profile-cell" class="screen-profile-select home-strip-cell"><span class="home-strip-label">${homeStatusIcon('model')}屏幕型号</span><select id="home-screen-profile" aria-label="手动选择屏幕型号" ${displayDetection.manualSelectionSupported?'':'disabled'}><option value="" ${selectionValue?'':'selected'}>请选择屏幕型号</option><option value="epd037-e6" ${selectionValue==='epd037-e6'?'selected':''}>3.7 英寸 E6 六色屏</option><option value="gdey075t7-gray4" ${selectionValue==='gdey075t7-gray4'?'selected':''}>7.5 英寸 GDEY075T7 黑白屏</option></select></label></div><h2>工作模式</h2><div class="modes"><button data-mode="dashboard" aria-pressed="${modeKnown&&state.mode==='dashboard'}" ${modeKnown&&displayDetection.selectedWorkModePersistenceSupported&&profileId==='gdey075t7-gray4'&&!workModeSaving?'':'disabled'}>仪表盘<small>7.5 英寸黑白屏</small></button><button data-mode="photos" aria-pressed="${modeKnown&&state.mode==='photos'}" ${modeKnown&&displayDetection.selectedWorkModePersistenceSupported&&!!profile&&!workModeSaving?'':'disabled'}>静态图片<small>${profile?`${profile.width}×${profile.height} · ${profile.paletteName}`:'选定屏型后自动适配'}</small></button><button data-go="ebook" class="secondary">电子书<small>未来规划</small></button></div><h2>${currentModeTitle}</h2>${preview}${modeAction}`;
  const profileSelect=$('home-screen-profile') as HTMLSelectElement;
  profileSelect.value=selectionValue??'';
  profileSelect.addEventListener('change',()=>{
   const value=profileSelect.value;
   pendingProfileId=value==='epd037-e6'||value==='gdey075t7-gray4'?value:null;
   selectionSaving=true;
   sync();
   document.dispatchEvent(new CustomEvent('msp:set-display-profile',{detail:{profile:pendingProfileId}}));
  });
 const settingsButton=page.querySelector<HTMLButtonElement>('[data-go="dashboard"], [data-go="gallery"]');
  if(settingsButton)settingsButton.disabled=!modeKnown||!displayDetection.selectedWorkModePersistenceSupported||(visibleMode==='dashboard'?profileId!=='gdey075t7-gray4':!profile);
 if(visibleMode==='photos'){
  const frame=page.querySelector<HTMLElement>('.paper')!;
  frame.classList.add('photo-frame');
  frame.innerHTML='<img id="home-photo-preview" alt="设备存图预览，不能代表纸面实拍" hidden><span id="photo-placeholder">正在读取图片记录</span>';
  frame.insertAdjacentHTML('afterend','<p id="photo-identity"></p><p id="photo-state" class="hint"></p><p class="hint">设备图片 <span id="home-count"></span></p>');
 }
 sync();
 } else if(route==='search'||route==='transfer'){
 if(route==='transfer')page.innerHTML='<p>更换主人需在设备正常启动后长按 BOOT 2 秒。Wi-Fi 和图片保留。</p>';
 attach(2);page.append($('compatibility'));$('compatibility').dataset.live='true';
 } else if(route==='network'){
 page.innerHTML=`<div class="card"><p id="network-summary"></p></div><button type="button" id="network-configure" class="entry secondary">配置或更换 Wi-Fi<span>›</span></button><p id="network-permission-status" class="hint" role="status"></p><button type="button" id="network-refresh" class="secondary">刷新设备网络状态</button>`;
 $('network-summary').textContent=$('dock-network').textContent;
 $('network-refresh').onclick=()=>$('read-network').click();
 const configure=$<HTMLButtonElement>('network-configure');
 const permissionStatus=$('network-permission-status');
 configure.onclick=async()=>{
  configure.disabled=true;
  permissionStatus.textContent='正在确认浏览器局域网权限…';
  try {
   await authorizeWifiSetup();
   if(!configure.isConnected||route!=='network')return;
   wifiSetupAuthorized=true;
   go('wifi');
  } catch(error) {
   const message=error instanceof Error?error.message:'';
   permissionStatus.textContent=message==='WIFI_SETUP_BLUETOOTH_REQUIRED'?'请先返回首页连接底座蓝牙，再配置 Wi-Fi。'
    :message==='LOCAL_NETWORK_ACCESS_DENIED'?'请在浏览器网站设置中允许访问局域网，再点击配置。'
    :'浏览器尚未确认局域网权限，请检查网站权限后重试。';
  } finally {configure.disabled=false;}
 };
 } else if(route==='wifi'){
 page.innerHTML='<p class="hint">底座扫描附近 2.4 GHz 网络。选择网络后，再输入密码。</p><div id="wifi-live" data-live="true"></div><button data-go="password" class="entry secondary">其他网络 / 手动填写 ›</button>';
 const target=$('wifi-live');['scan-wifi','wifi-networks'].forEach(id=>target.append($(id))); attach(4,pool);
 } else if(route==='password'){
  page.innerHTML='<p class="hint">仅支持 2.4 GHz。开放网络可留空密码。</p><p class="hint">配网成功后，会记录设备 Wi-Fi 网络名称、接入点标识、局域网地址和访问来源 IP，用于设备管理。</p><div id="password-live" data-live="true"></div>';
 $('password-live').append($('wifi-form')); 
 } else if(route==='gallery'){
  page.innerHTML=`<p class="hint">设备图片库共用最多 20 张，不按屏型分区。每张图片保留自己的帧格式；与当前屏型不匹配的图片仍可查看或删除，但禁止刷入。上传不自动刷新，删除不清除屏幕留图。</p><div class="card screen-profile-card"><div class="row"><strong>当前屏幕</strong><span id="gallery-profile-badge">待确认</span></div><p id="gallery-profile-name">连接并认证底座后读取 ESP 屏型</p><p id="gallery-profile-detail" class="hint"></p></div><div class="row"><h2>设备图片</h2><span id="gallery-count"></span></div><p id="gallery-compatibility-status" class="hint" role="status"></p><p id="gallery-screen-status" role="status"></p><div id="gallery-live" data-live="true"></div>${button('添加图片','upload')}`;
  ['library-status','library-list','library-reload'].forEach(id=>$('gallery-live').append($(id)));$('gallery-count').textContent=$('library-count').textContent;
  updateProfileUi();
  updateGalleryImageCompatibility();
  updateGalleryScreenStatus();
 } else if(route==='picture'){
 if(!picture){go('gallery');return;}
 page.innerHTML='<h2>'+esc(picture.name)+'</h2><div class="paper device-frame-preview"><img id="device-frame-preview" alt="从设备图库读回的图片" hidden><span id="device-frame-placeholder">正在从设备读取并校验图片…</span></div><div class="preview-meta"><p id="device-frame-status" class="hint" role="status" aria-live="polite">正在读取设备中已保存的原图。这是只读操作，不会刷新屏幕。</p><a id="picture-download-preview" class="preview-download" hidden>下载图片</a></div><button id="picture-retry-preview" class="secondary" hidden>重试读取</button><p class="hint">'+picture.bytes.toLocaleString()+' 字节 · 设备图片 #'+picture.id+'</p><div class="actions"><button id="picture-show">应用到屏幕</button><button id="picture-delete" class="secondary">删除图片</button></div><div id="picture-live" data-live="true"></div>';
 $('picture-retry-preview').onclick=()=>requestPicturePreview();
 ($('picture-download-preview') as HTMLAnchorElement).download='device-image-'+picture.id+'.png';
 $('picture-live').append($('library-status'));
 syncPicture();
 } else if(route==='upload'){
 page.innerHTML='<p class="hint">裁剪比例和图像算法随 ESP 中保存的屏型选择切换；保存后到图片库手动应用。</p><div class="card screen-profile-card"><div class="row"><strong>目标屏幕</strong><span id="upload-profile-badge">待确认</span></div><p id="upload-profile-name">连接并认证底座后读取 ESP 屏型</p><p id="upload-profile-detail" class="hint"></p></div><div id="upload-live" data-live="true"></div>';
 const target=$('upload-live');
 target.append($('image-toolbar'),$('crop-editor'),$('image-dither').closest('label')!,$('image-enhance-controls'));
 requestAnimationFrame(()=>window.dispatchEvent(new Event('msp:crop-editor-shown')));
 ['image-preview-wrap','image-info','send-image','image-progress','image-status'].forEach(id=>target.append($(id)));
 const returnToScreensaver=sessionStorage.getItem('msp-upload-return-route')==='screensaver';
 page.insertAdjacentHTML('beforeend',button(returnToScreensaver?'返回夜间屏保设置':'查看设备图片库',returnToScreensaver?'screensaver':'gallery'));
 } else if(route==='ai-usage-preview'){
 const previewWidget:Widget={id:'ai-usage-preview',kind:'ai_usage',title:'AI 使用量',text:'',col:1,row:1,w:1,h:2,enabled:true,aiProvider:'claude'};
 const previewPreset=DASHBOARD_PRESETS.find(item=>item.kind==='ai_usage')!;
 const english=currentGlobalLanguage()==='en';
 page.innerHTML=`<p class="hint">${english?'Preview the AI usage card here. Add it from Dashboard Settings to choose Claude or ChatGPT Codex.':'在这里预览 AI 使用量卡片；添加组件后可选择 Claude 或 ChatGPT Codex 账户。'}</p><div class="component-preset-summary">${presetThumbnail(previewPreset)}<div><strong>${english?'AI Usage':'AI 使用量'}</strong><small>${esc(dashboardSizeLabel(previewPreset.w,previewPreset.h))}</small><small>${esc(dashboardComponentDescription(previewPreset.kind))}</small></div></div><section class="component-settings-panel ai-usage-settings-panel"><h2>组件设置</h2>${aiUsageSettingsMarkup(previewWidget,true)}</section>`;
 bindAIUsageSettings(previewWidget,true);
 } else if(route==='dashboard'){
 const unavailable=dashboardUnavailableMessage();
 const version=(displayDetection.firmwareVersion??'').split('.').map(Number);
 const renderControlAvailable=version.length===3&&version[0]===0&&version[1]===5&&version[2]>=176&&displayDetection.firmwareCapabilities.includes('dash-v1');
 const renderControlDisabled=unavailable||!renderControlAvailable||dashboardRenderReadState==='idle'||dashboardRenderReadState==='loading'||dashboardRenderReadState==='starting'||dashboardRenderReadState==='disconnected'||(dashboardRenderRunning===false&&dashboardRenderScreenRefreshing===true)?'disabled':'';
 const renderButtonText=dashboardRenderToggleText();
 const lockNotice=unavailable?`<div class="card dashboard-unavailable" role="status"><strong>当前屏幕暂不支持仪表盘编辑</strong><p>${esc(unavailable)}</p></div>`:'';
 page.innerHTML=`${lockNotice}<p class="hint dashboard-edit-instructions">点击空白处可添加组件；点击组件可进入详细设置，也可拖动更换位置。</p>${diagram(true,!!unavailable||componentEditingLocked())}<div id="dashboard-trash" class="dashboard-trash" role="status" aria-label="将组件拖到此处移除"><svg aria-hidden="true" viewBox="0 0 24 24" focusable="false"><path d="M4 7h16M9 7V4h6v3m3 0-.8 13H6.8L6 7m4 3v7m4-7v7" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"/></svg>拖到此处移除组件并释放网格空间</div><section class="dashboard-live-render-control card" aria-label="屏幕更新"><div class="dashboard-live-render-copy"><div class="dashboard-live-render-heading"><h2>屏幕更新</h2><span id="dashboard-render-state" class="dashboard-render-state" data-state="${dashboardRenderReadState}" data-running="${dashboardRenderRunning===null?'unknown':String(dashboardRenderRunning)}" data-refreshing="${dashboardRenderScreenRefreshing===true?'true':'false'}" role="status" aria-live="polite">${esc(dashboardRenderBadgeText())}</span></div><p id="dashboard-render-status" class="hint" role="status" aria-live="polite">${esc(dashboardRenderStatusMessage)}</p></div><button id="dashboard-render-toggle" type="button" ${renderControlDisabled}>${renderButtonText}</button></section><section class="screensaver-summary card" aria-label="夜间屏保"><div class="screensaver-summary-main"><span class="screensaver-summary-mark" aria-hidden="true">☾</span><div class="screensaver-summary-copy"><strong>夜间屏保</strong><p id="screensaver-summary-text" class="hint">正在读取设备设置…</p></div></div><div class="screensaver-summary-actions"><button id="screensaver-settings-open" class="secondary" type="button">设置</button><label class="screensaver-switch" aria-label="开启或关闭夜间屏保"><input id="screensaver-enabled" type="checkbox" disabled><span aria-hidden="true"></span></label></div></section>`;
 $('screensaver-settings-open')?.addEventListener('click',()=>go('screensaver'));
 document.dispatchEvent(new Event('msp:screensaver-config-read'));
 $('dashboard-render-toggle')?.addEventListener('click',()=>{
  if(dashboardRenderReadState==='error'||dashboardRenderReadState==='unconfirmed'){
   document.dispatchEvent(new Event('msp:dashboard-render-state-read'));
  }else if(dashboardRenderRunning===null){
   document.dispatchEvent(new Event('msp:dashboard-render-state-read'));
  }else if(dashboardRenderRunning!==true||dashboardLayoutNeedsApply){
    document.dispatchEvent(new CustomEvent('msp:dashboard-render-control',{detail:{enabled:true}}));
  }else document.dispatchEvent(new CustomEvent('msp:dashboard-render-control',{detail:{enabled:false}}));
 });
 if(!unavailable&&!componentEditingLocked())wireDrag();
 document.dispatchEvent(new Event('msp:dashboard-render-state-read')); } else if(route==='screensaver'){
  const screensaverTimeZone=clockDateConfigs()[0]?.timeZone??'';
  page.innerHTML=`<section class="screensaver-editor card" data-time-zone="${esc(screensaverTimeZone)}"><div class="screensaver-preview-wrap"><div id="screensaver-preview-builtins" class="screensaver-preview-thumbs" role="group" aria-label="随机内置屏保图片预览">${screensaverDefaultImages.map(({name,src})=>`<figure><button class="screensaver-preview-zoom" type="button" data-preview-src="${esc(src)}" data-preview-name="${esc(name)}" aria-label="放大查看：${esc(name)}"><img src="${esc(src)}" alt=""><span aria-hidden="true">放大</span></button><figcaption>${esc(name)}</figcaption></figure>`).join('')}</div><img id="screensaver-preview" src="${screensaverDefaultImage}" alt="当前夜间屏保图片预览" hidden><div><span class="eyebrow">当前夜间屏保预览</span><h2 id="screensaver-selected-name">正在读取设备设置</h2></div></div><dialog id="screensaver-image-zoom" class="screensaver-image-zoom" aria-label="屏保图片放大预览"><button id="screensaver-image-zoom-close" class="secondary" type="button">关闭</button><img id="screensaver-image-zoom-img" alt=""><p id="screensaver-image-zoom-caption"></p></dialog><div class="screensaver-editor-body"><section class="screensaver-editor-section"><div class="screensaver-section-heading"><span class="screensaver-step">01</span><div><h3>选择图片</h3></div></div><label class="screensaver-field"><span>夜间屏保图片</span><select id="screensaver-image"><option value="" selected disabled>正在读取设备选项…</option></select></label><div class="screensaver-image-actions"><button id="screensaver-upload" class="secondary" type="button">上传自定义图片</button><button id="screensaver-gallery-reload" class="secondary" type="button">重新读取图库</button></div></section><section class="screensaver-editor-section"><div class="screensaver-section-heading"><span class="screensaver-step">02</span><div><h3>设置时段</h3><p>按时间日期组件已保存的时区执行，支持跨午夜。</p></div></div><div class="screensaver-time-fields"><label class="screensaver-field"><span>开始时间</span><input id="screensaver-start" type="time" value="01:00"></label><span class="screensaver-time-separator" aria-hidden="true">至</span><label class="screensaver-field"><span>结束时间</span><input id="screensaver-end" type="time" value="06:00"></label></div></section><div class="screensaver-clock-gate" id="screensaver-clock-gate" role="status" hidden>请先添加时间日期组件并保存其设置，再开启夜间屏保。</div><div class="screensaver-editor-footer"><p id="screensaver-status" class="hint" role="status" aria-live="polite">设置保存到 ESP 后生效。</p><button id="screensaver-save" type="button" disabled>保存设置</button></div></div></section>`;
  const zoomDialog=$('screensaver-image-zoom') as HTMLDialogElement|null;
  const zoomImage=$('screensaver-image-zoom-img') as HTMLImageElement|null;
  const zoomCaption=$('screensaver-image-zoom-caption');
  page.querySelectorAll<HTMLButtonElement>('.screensaver-preview-zoom').forEach(button=>button.addEventListener('click',()=>{
   if(!zoomDialog||!zoomImage)return;
   zoomImage.src=button.dataset.previewSrc??'';zoomImage.alt=button.dataset.previewName??'';
   if(zoomCaption)zoomCaption.textContent=button.dataset.previewName??'';
   zoomDialog.showModal();
  }));
  $('screensaver-image-zoom-close')?.addEventListener('click',()=>zoomDialog?.close());
  zoomDialog?.addEventListener('click',event=>{if(event.target===zoomDialog)zoomDialog.close();});
  $('screensaver-upload')?.addEventListener('click',()=>{sessionStorage.setItem('msp-upload-return-route','screensaver');sessionStorage.removeItem('msp-upload-default-screensaver');go('upload');});
 $('screensaver-save')?.addEventListener('click',()=>document.dispatchEvent(new Event('msp:screensaver-config-save')));
 $('screensaver-gallery-reload')?.addEventListener('click',()=>document.dispatchEvent(new Event('msp:screensaver-config-read')));
 $('screensaver-image')?.addEventListener('change',()=>{
   const select=$('screensaver-image') as HTMLSelectElement|null;const option=select?.selectedOptions[0];const name=option?.dataset.previewName??option?.textContent??'江南水乡';
   const title=$('screensaver-selected-name');if(title)title.textContent=name;
   const upload=$('screensaver-upload') as HTMLButtonElement|null;if(upload)upload.textContent='上传自定义图片';
   document.dispatchEvent(new CustomEvent('msp:screensaver-preview-read',{detail:{id:Number(select?.value)||0,name}}));
 });
 document.dispatchEvent(new Event('msp:screensaver-config-read'));
 } else if(route==='component'){
 const storedWidget=state.widgets.find(v=>v.id===active);
 if(!draftWidget&&storedWidget){draftWidget={...storedWidget,dailyQuoteCustom:storedWidget.dailyQuoteCustom?[...storedWidget.dailyQuoteCustom]:undefined};draftAction='edit';draftFromCatalog=false;editingWidgetId=storedWidget.id;}
 const isDraft=draftAction==='add';const w=draftWidget;
 if(w?.kind==='weather')weatherUnitDraftTouchedId=null;
 if(!w){go('dashboard');return;}
 const preset=DASHBOARD_PRESETS.find(item=>item.kind===w.kind);
 const settingsText=w.kind==='weather'?'先确认天气组件画面；地点、天气来源和更新频率等设置项后续设计。':preset?`${preset.title}的专属设置区域；本轮先确定添加流程和占格，具体设置项后续逐个设计。`:'这是旧版组件，建议从预设目录更换。';
 const compatibility=preset?dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,preset.kind):null;
 const summaryDescription=dashboardComponentDescription(w.kind);
 const componentPanel=w.kind==='ai_usage'
  ?`<section class="component-settings-panel ai-usage-settings-panel"><h2>组件设置</h2>${aiUsageSettingsMarkup(w)}</section>`
  :w.kind==='agenda_today'
   ?`<section class="component-settings-panel agenda-today-settings-panel"><h2>组件设置</h2>${agendaComponentSettingsMarkup(w,isDraft?'':state.agendaSourceMode)}<h2>屏幕效果预览</h2><label class="component-clock-field" for="agenda-preview-state"><span>预览状态（仅示意）</span><select id="agenda-preview-state"><option value="normal">常规列表</option><option value="overflow">事项溢出</option><option value="complete">全部完成</option><option value="privacy">隐私模式</option><option value="english">英文版</option><option value="auth-expired">授权失效</option></select></label><div class="component-agenda-preview" role="img" aria-label="今日待办 1×2 黑白屏幕预览">${widgetIllustration('agenda_today',w)}</div></section>`
  :w.kind==='gmail_unread'
   ?`<section class="component-settings-panel gmail-unread-settings-panel">${gmailUnreadSettingsMarkup(w)}</section>`
  :w.kind==='clock'
  ?`<section class="component-settings-panel"><h2>组件设置</h2>${clockSettingsMarkup(w)}<h2>屏幕效果预览</h2><div class="component-clock-preview" role="img" aria-label="时间日期组件按1×2屏幕区域等比显示">${widgetIllustration('clock',w)}</div></section>`
  :w.kind==='lunar_almanac'
   ?`<section class="component-settings-panel"><h2>屏幕效果预览</h2><div class="component-lunar-almanac-preview" role="img" aria-label="农历黄历 1×2 中文屏幕预览">${widgetIllustration('lunar_almanac',w)}</div></section>`
  :w.kind==='countdown_anniversary'
    ?`<section class="component-settings-panel countdown-settings-panel"><h2>组件设置</h2>${languageSettingMarkup('countdown-language',w.language??'default','组件显示语言')}<div class="countdown-preset-field"><span class="countdown-section-label">预设</span><div class="countdown-preset-buttons" role="group" aria-label="倒计时预设">${[['countdown','倒计时'],['gaokao','高考'],['birthday','生日'],['wedding','结婚纪念日'],['together','在一起']].map(([id,label])=>`<button type="button" class="secondary countdown-preset-button" data-countdown-preset="${id}" aria-pressed="${w.presetId===id}">${label}</button>`).join('')}</div><small class="countdown-field-note">预设会填入起始选项，名称和日期仍可修改。</small></div><div class="countdown-fields"><label class="component-clock-field" for="countdown-name"><span>事件名称</span><input id="countdown-name" type="text" autocomplete="off" placeholder="请输入事件名称" value="${esc(localizeCountdownPresetName(w.name??'',w.presetId,w.language))}"><small id="countdown-name-count" aria-live="polite"></small></label><label class="component-clock-field" for="countdown-date"><span>公历日期</span><input id="countdown-date" type="date" required value="${esc(w.date??localDateString())}"><small>仅支持公历；生日年龄按输入年份推算，农历节日请填当年的公历日期。</small></label></div><p id="countdown-date-feedback" class="countdown-date-feedback" role="status" aria-live="polite">${esc(countdownDateFeedback(w.date??localDateString(),new Date(),resolveDisplayLanguage(w.language)))}</p>${countdownDeviceReadbackMarkup(w)}<label class="countdown-repeat-toggle"><input id="countdown-repeat" type="checkbox" ${w.repeat?'checked':''}><span>每年重复</span></label><div id="countdown-mode-wrap" class="countdown-mode-wrap" role="group" aria-label="重复事件显示方式"><span>显示方式</span><div class="countdown-mode-buttons"><button type="button" class="secondary" data-countdown-mode="down" aria-pressed="${w.mode!=='up'}">距下次</button><button type="button" class="secondary" data-countdown-mode="up" aria-pressed="${w.mode==='up'}">已过去</button></div></div><div class="countdown-icon-field"><span class="countdown-section-label">图标</span><div class="countdown-icon-options" role="group" aria-label="倒计时图标">${COUNTDOWN_ICON_OPTIONS.map(option=>`<button type="button" class="countdown-icon-choice" data-countdown-icon="${option.value}" aria-label="${option.label}" title="${option.label}" aria-pressed="${countdownIconFor(w)===option.value}">${countdownIconSvg(option.value)}<span>${option.label}</span></button>`).join('')}</div><small class="countdown-field-note">选择预设会自动更换建议图标，也可以在这里自选。</small></div><p id="countdown-name-hint" class="countdown-name-hint hint" role="status"></p><h2>屏幕效果预览</h2><div class="component-countdown-preview" role="img" aria-label="倒计时纪念日组件按1×2屏幕区域等比显示">${widgetIllustration('countdown_anniversary',w)}</div><p class="component-preview-note">按 7.5 英寸屏幕 800×480 的 1×2 格比例显示，手机页面等比缩放。倒数、累计天数、进度和纪念日状态均由日期计算；保存设置会把全部倒计时实例提交到 ESP，由设备按实例计算并回读日期快照；当前仍不触发屏幕刷新。</p></section>`
  :w.kind==='weather'
   ?`<section class="component-settings-panel"><h2>组件设置</h2>${weatherSettingsMarkup(w)}<h2>屏幕效果预览</h2><div class="component-weather-preview" role="img" aria-label="天气组件按1×3屏幕区域等比显示">${widgetIllustration('weather',w)}</div></section>`
  :w.kind==='daily_quote'
   ?`<section class="component-settings-panel"><h2>组件设置</h2>${dailyQuoteSettingsMarkup(w)}</section>`
  :w.kind==='calendar'
   ?`<section class="component-settings-panel"><h2>组件设置</h2><div class="component-calendar-settings">${languageSettingMarkup('calendar-language',w.language??'default')}</div><h2>屏幕效果预览</h2><div class="component-calendar-preview" role="img" aria-label="日历组件屏幕效果预览">${widgetIllustration('calendar',w)}</div></section>`
  :w.kind==='bambu'
   ?`<section class="component-settings-panel"><h2>组件设置</h2><label for="bambu-name">打印机名称</label><input id="bambu-name" type="text" autocomplete="off" maxlength="16" placeholder="例如：X2D 书房机" value="${esc(w.name??'')}"><label for="bambu-ip">打印机 IP 地址</label><input id="bambu-ip" type="text" inputmode="decimal" autocomplete="off" maxlength="15" placeholder="例如：192.168.1.50" value="${esc(w.printerIp??'')}"><label for="bambu-access-code">LAN 配对码</label><input id="bambu-access-code" type="password" inputmode="text" autocomplete="current-password" maxlength="16" placeholder="打印机显示的 8 位配对码" value="${esc(w.accessCode??'')}">${languageSettingMarkup('bambu-language',w.language??'default','组件显示语言')}<p class="hint">名称和 IP 从 ESP 读取并保存回 ESP。配对码不会从设备读回；输入新码时随统一配置事务提交，留空表示保留设备中已配置的配对码。相同 IP 和配对码的多个组件复用同一 MQTT/TLS 会话与状态；不同打印机需使用不同 IP。名称只用于区分和显示，不尝试从打印机识别型号。</p><h2>屏幕效果预览</h2><div class="component-bambu-preview" role="img" aria-label="Bambu 打印机状态，读取 ESP 缓存">${widgetIllustration('bambu',w)}</div><p class="component-preview-note">认证连接后，这里、布局页与首页按实例名称读取 ESP 缓存。网页不直连打印机、不读取 ESP 配对码，也不触发屏幕刷新。</p></section>`
  :`<section class="component-settings-panel"><h2>${esc(preset?.title??'组件')}设置</h2><p>${esc(settingsText)}</p></section>`;
 page.innerHTML=`<div class="component-preset-summary">${preset?presetThumbnail(preset):'<div class="preset-thumb">旧版组件</div>'}<div><strong>${esc(preset?.title??w.title)}</strong><small>${esc(dashboardSizeLabel(w.w,w.h))}</small><small>${esc(summaryDescription)}</small></div></div>${draftPlacementNotice?`<p class="hint">${esc(draftPlacementNotice)}</p>`:''}${componentPanel}<div class="actions"><button id="save-component" ${componentEditingLocked()?'disabled':''}>${w.kind==='ai_usage'?'保存设置':w.kind==='weather'||w.kind==='bambu'||w.kind==='countdown_anniversary'||w.kind==='daily_quote'||w.kind==='agenda_today'||w.kind==='gmail_unread'?'保存并同步到 ESP':'保存设置'}</button><button id="cancel-component" type="button" class="secondary">取消</button>${!isDraft&&!draftFromCatalog?`<button id="remove-widget" type="button" class="secondary" ${componentEditingLocked()?'disabled':''}>移除组件</button>`:''}</div>`;
 let weatherLocationEditor:ReturnType<typeof bindLocation>|null=null;
 if(w.kind==='ai_usage')bindAIUsageSettings(w);
 if(w.kind==='gmail_unread'){
  const supported=compatibility?.gmailConfig===true;
  const authorize=$('gmail-authorize') as HTMLButtonElement;
  const status=$('gmail-status');
  const stagedRefreshToken=$('gmail-staged-refresh-token') as HTMLInputElement;
  let oauthState:string|null=null;
  let authState:'idle'|'starting'|'waiting'|'retrieving'|'staged'|'error'='idle';
  let authError='';
  let requestRunning=false;
  let pollStartedAt=0;
  const renderAuthState=()=>{
   authorize.disabled=!supported||requestRunning||['starting','waiting','retrieving'].includes(authState);
   if(!status)return;
   const messages={
    idle:'尚未完成本页授权；已保存账户会在设备连接后显示最近读取状态。',
    starting:'正在准备 Google 授权…',
    waiting:'请在 Google 窗口完成 Gmail 只读授权，本页正在等待回调。',
    retrieving:'正在确认 Google 授权并暂存 refresh token…',
    staged:'授权成功。令牌仅暂存在本页；点击“保存并同步到 ESP”后提交设备。',
    error:`Gmail 授权失败：${authError||'请求失败'}`,
   };
   status.textContent=messages[authState];status.dataset.authState=authState==='error'?'oauth-error':authState;
  };
  const schedulePoll=(state:string,run:number,delay=2000)=>{
   if(run!==gmailOAuthRun||oauthState!==state)return;
   gmailSessionPollTimer=window.setTimeout(()=>{gmailSessionPollTimer=undefined;void pollSession(state,run);},delay);
  };
  const pollSession=async(state:string,run:number)=>{
   if(run!==gmailOAuthRun||oauthState!==state)return;
   if(Date.now()-pollStartedAt>=600000){stopGmailOAuth();oauthState=null;authState='error';authError='授权等待超时，请重新登录。';renderAuthState();return;}
   authState='retrieving';renderAuthState();
   let response:Response;
   try{response=await fetch('/gmail/oauth/session',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({state})});}
   catch{schedulePoll(state,run,5000);return;}
   if(run!==gmailOAuthRun||oauthState!==state)return;
   const value=await response.json().catch(()=>({})) as {ok?:boolean;pending?:boolean;refreshToken?:string;error?:string};
   if(response.status===202&&value.pending===true){
    authState='waiting';renderAuthState();schedulePoll(state,run);return;
   }
   if(!response.ok||value.ok!==true||typeof value.refreshToken!=='string'){
    stopGmailOAuth();oauthState=null;authState='error';authError=response.status===410?'授权会话已过期，请重新登录。':gmailErrorText(value.error??`HTTP ${response.status}`);renderAuthState();return;
   }
   stagedRefreshToken.value=value.refreshToken;
   value.refreshToken='';
   stopGmailOAuth();oauthState=null;authState='staged';authError='';renderAuthState();
  };
  renderAuthState();updateGmailAuthorizationStatusFromSnapshot();
  authorize.onclick=async()=>{
   stopGmailOAuth();
   const popup=window.open('about:blank','gmail-oauth','popup,width=560,height=760');
   if(!popup){authState='error';authError='浏览器拦截了授权窗口；请允许此页面打开弹窗后重试。';renderAuthState();return;}
   const run=gmailOAuthRun;
   stagedRefreshToken.value='';
   authError='';authState='starting';requestRunning=true;renderAuthState();
   try{
    const response=await fetch('/gmail/oauth/authorize',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'});
    const value=await response.json().catch(()=>({})) as {ok?:boolean;state?:string;authorizeUrl?:string;redirectUri?:string;error?:string};
    const authorizeUrl=typeof value.authorizeUrl==='string'?new URL(value.authorizeUrl):null;
    if(run!==gmailOAuthRun)return;
    const redirectUri=typeof value.redirectUri==='string'?new URL(value.redirectUri):null;
    const localRedirect=!!redirectUri&&redirectUri.protocol==='http:'&&redirectUri.hostname==='127.0.0.1'&&/^\d+$/.test(redirectUri.port)&&redirectUri.pathname==='/';
    const publicRedirect=!!redirectUri&&redirectUri.protocol==='https:'&&redirectUri.origin===window.location.origin&&redirectUri.pathname==='/gmail/oauth/callback';
    if(!response.ok||value.ok!==true||typeof value.state!=='string'||!(localRedirect||publicRedirect)||!authorizeUrl||authorizeUrl.origin!=='https://accounts.google.com'||authorizeUrl.searchParams.get('redirect_uri')!==value.redirectUri)
     throw new Error(value.error??`HTTP ${response.status}`);
    oauthState=value.state;popup.location.href=authorizeUrl.href;authState='waiting';pollStartedAt=Date.now();schedulePoll(value.state,run);
   }catch(error){if(run===gmailOAuthRun){stopGmailOAuth();requestRunning=false;authState='error';authError=`无法启动授权：${gmailErrorText(error instanceof Error?error.message:'请求失败')}`;renderAuthState();}}
   finally{if(run===gmailOAuthRun){requestRunning=false;renderAuthState();}}
  };
 }
 if(w.kind==='agenda_today'){
  const languageSelect=$('agenda-language') as HTMLSelectElement;
  const privacyInput=$('agenda-privacy') as HTMLInputElement;
  const stateSelect=$('agenda-preview-state') as HTMLSelectElement;
  const sourceSelect=$('agenda-source') as HTMLSelectElement;
   const todoistSetup=$('agenda-todoist-setup');
   const didaSetup=$('agenda-dida-setup');
   const todoistStatus=$('agenda-todoist-status');
   const todoistAuthorize=$('agenda-todoist-authorize') as HTMLButtonElement;
  const sourceStatus=$('agenda-source-status');
   const manualEditor=$('agenda-manual-editor');
   const manualGate=$('agenda-manual-gate');
  const preview=page.querySelector<HTMLElement>('.component-agenda-preview');
  const todoistSupported=compatibility?.agendaTodoist===true;
  const didaStatus=$('agenda-dida-status');
  const didaTokenInput=$('agenda-dida-token') as HTMLInputElement;
  const stagedClientId=$('agenda-todoist-staged-client-id') as HTMLInputElement;
  const stagedRefreshToken=$('agenda-todoist-staged-refresh-token') as HTMLInputElement;
  let todoistOAuthState:string|null=null;
  let todoistAuthState:'idle'|'starting'|'waiting'|'retrieving'|'staged'|'error'='idle';
  let todoistAuthError='';
  let todoistRequestRunning=false;
  let todoistSessionPollTimer:ReturnType<typeof window.setTimeout>|undefined;
  let todoistOAuthRun=0;
  let todoistPopup:Window|null=null;
  const stopTodoistSessionPoll=()=>{
   if(todoistSessionPollTimer!==undefined){window.clearTimeout(todoistSessionPollTimer);todoistSessionPollTimer=undefined;}
   todoistOAuthRun++;
  };
  const renderTodoistAuthState=()=>{
   const english=resolveDisplayLanguage(w.language)==='en';
   todoistAuthorize.textContent=english?'Sign in to Todoist':'登录 Todoist';
   todoistAuthorize.disabled=!todoistSupported||todoistRequestRunning;
   if(!todoistStatus)return;
   const messages={
    idle:english?'Authorization has not been confirmed yet. This page will report the result automatically after sign-in.':'尚未确认授权状态。完成登录后，本页会自动显示结果。',
    starting:english?'Preparing Todoist authorization…':'正在准备 Todoist 授权…',
    waiting:english?'Complete authorization in the Todoist window. This page is waiting for the callback.':'请在 Todoist 窗口完成授权，本页正在等待回调。',
    retrieving:english?'Verifying Todoist authorization and staging credentials in this page…':'正在确认 Todoist 授权，并将凭据暂存到本页…',
    staged:english?'Authorization successful. Credentials are held in this page only; select “Save and sync to ESP” below to submit them.':'Todoist 授权成功。凭据仅暂存在本页；点击页面底部“保存并同步到 ESP”后才会提交。',
    error:english?`Authorization failed: ${todoistAuthError||'request failed'}`:`Todoist 授权失败：${todoistAuthError||'请求失败'}`,
   };
   todoistStatus.textContent=messages[todoistAuthState];
   todoistStatus.dataset.authState=todoistAuthState==='error'?'oauth-error':todoistAuthState;
  };
  const renderDidaAuthState=()=>{
   const english=resolveDisplayLanguage(w.language)==='en';
   if(!didaStatus)return;
   didaStatus.textContent=english
    ?'The token is saved to the ESP when you select “Save and sync to ESP”. The ESP then connects directly to Dida365.'
    :'点击“保存并同步到 ESP”后，口令会直接保存到设备；ESP 随后直连滴答清单。';
   didaStatus.dataset.authState='idle';
  };
  let todoistPollStartedAt=0;
  const scheduleTodoistSessionPoll=(state:string,run:number,delay=2000)=>{
   if(run!==todoistOAuthRun||todoistOAuthState!==state)return;
   todoistSessionPollTimer=window.setTimeout(()=>{todoistSessionPollTimer=undefined;void pollTodoistSession(state,run);},delay);
  };
  const pollTodoistSession=async(state:string,run:number)=>{
   if(run!==todoistOAuthRun||todoistOAuthState!==state)return;
   if(!todoistStatus?.isConnected){stopTodoistSessionPoll();return;}
   if(todoistPopup?.closed){
    stopTodoistSessionPoll();todoistOAuthState=null;todoistPopup=null;todoistAuthState='error';
    todoistAuthError=resolveDisplayLanguage(w.language)==='en'?'The authorization window was closed before completion. Start again.':'授权窗口在完成前已关闭，请重新登录。';renderTodoistAuthState();return;
   }
   if(Date.now()-todoistPollStartedAt>=600000){
    stopTodoistSessionPoll();todoistOAuthState=null;todoistAuthState='error';
    todoistAuthError=resolveDisplayLanguage(w.language)==='en'?'Authorization timed out. Start again.':'授权等待超时，请重新登录。';renderTodoistAuthState();return;
   }
   todoistAuthState='retrieving';renderTodoistAuthState();
   let response:Response;
   try{
    response=await fetch('/agenda/todoist/session',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({state})});
   }catch{
    scheduleTodoistSessionPoll(state,run,5000);return;
   }
   if(run!==todoistOAuthRun||todoistOAuthState!==state)return;
   const value=await response.json().catch(()=>({})) as {ok?:boolean;pending?:boolean;clientId?:string;refreshToken?:string;error?:string};
   if(response.status===202&&value.pending===true){todoistAuthState='waiting';renderTodoistAuthState();scheduleTodoistSessionPoll(state,run);return;}
   if(!response.ok||value.ok!==true||typeof value.clientId!=='string'||typeof value.refreshToken!=='string'){
    stopTodoistSessionPoll();todoistOAuthState=null;todoistAuthState='error';
    const code=value.error??`HTTP ${response.status}`;
    todoistAuthError=response.status===410
     ?(resolveDisplayLanguage(w.language)==='en'?'Authorization session expired. Start again.':'授权会话已过期，请重新登录。')
     :code;
    todoistPopup?.close();todoistPopup=null;renderTodoistAuthState();return;
   }
   stagedClientId.value=value.clientId;stagedRefreshToken.value=value.refreshToken;value.refreshToken='';
   stopTodoistSessionPoll();todoistOAuthState=null;todoistAuthState='staged';todoistAuthError='';
   todoistPopup?.close();todoistPopup=null;renderTodoistAuthState();
  };
  const update=()=>{
   if(languageSelect.value==='default')delete w.language;else w.language=languageSelect.value==='en'?'en':'zh';
   w.agendaPrivacy=privacyInput.checked;
   if(preview){
    const language=resolveDisplayLanguage(w.language);
    const content=stateSelect.value==='normal'
     ?widgetIllustration('agenda_today',w)
     :`<div class="widget-ui-agenda-today" ${w.id?`data-agenda-instance="${esc(w.id)}"`:''}>${agendaTodaySvg({language,privacy:w.agendaPrivacy,state:stateSelect.value})}</div>`;
    updatePreviewContents(preview,content);
   }
   const todoistGuide=$('agenda-todoist-guide');
   if(todoistGuide)todoistGuide.textContent=resolveDisplayLanguage(w.language)==='en'
    ?'Select “Sign in to Todoist” and grant read access in the new window. This page detects the callback and reports success or failure automatically. The refresh token stays temporarily in this page and is sent to the ESP only when you select “Save and sync to ESP”. The ESP refreshes it automatically and connects directly to Todoist for daily updates. Only today’s snapshot is cached on the ESP.'
    :'点击“登录 Todoist”，在新窗口登录并授权读取。授权回调完成后，本页会自动确认并显示成功或失败。refresh token 只暂存在本页；点击页面底部“保存并同步到 ESP”后才提交设备。ESP 自动刷新 token，并直接连接 Todoist 拉取当天事项；设备仅缓存当天快照。';
   const didaGuide=$('agenda-dida-guide');
   if(didaGuide)didaGuide.textContent=resolveDisplayLanguage(w.language)==='en'
    ?'In Dida365 Web, open Avatar → Settings → Account & Security → API Token, then create and copy a token. Paste it here and select “Save and sync to ESP”. The page checks its format; the ESP stores it and connects directly to Dida365 for daily updates. Only today’s snapshot is cached on the ESP.'
    :'在滴答清单网页版打开「头像 → 设置 → 账户与安全 → API 口令」，创建并复制口令。粘贴到此处后点击“保存并同步到 ESP”。网页只检查口令格式；口令直接保存到 ESP，由设备直连滴答清单获取当天事项，设备仅缓存当天快照。';
   renderTodoistAuthState();
   renderDidaAuthState();
   if(todoistAuthState==='idle')updateAgendaAuthorizationStatusFromSnapshot();
  };
   const updateSource=()=>{
    const source=(sourceSelect.value as AgendaSourceMode|'')||(isDraft?'':state.agendaSourceMode);
    sourceStatus.textContent=agendaSourceMessage(source);
    if(todoistSetup)todoistSetup.hidden=source!=='todoist';
    if(didaSetup)didaSetup.hidden=source!=='dida365';
    if(manualGate){
     const needsSave=source==='manual_http'&&state.agendaSourceMode!=='manual_http'&&!!w.id;
     const unavailable=source==='manual_http'&&(!w.id||needsSave);
     manualGate.hidden=source==='manual_http'&&!unavailable;
     manualGate.textContent=source!=='manual_http'
      ?`${source==='todoist'?'Todoist':'滴答清单'} 来源生效后，请在原应用中维护事项；本页不会创建另一份清单。`
      :!w.id?'先保存组件，再进入设置管理设备内事项。手动事项保存在 ESP，不写入浏览器。云端 HTTP 推送接口尚未开放。'
       :'先保存“手动事项 + HTTP 推送”来源，再管理设备内事项。';
    }
    if(manualEditor)manualEditor.hidden=source!=='manual_http'||!w.id||state.agendaSourceMode!=='manual_http';
   };
  languageSelect.onchange=update;privacyInput.onchange=update;stateSelect.onchange=update;sourceSelect.onchange=updateSource;
   updateSource();
   renderTodoistAuthState();
   renderDidaAuthState();
   updateAgendaAuthorizationStatusFromSnapshot();
   todoistAuthorize.onclick=async()=>{
    const popup=window.open('about:blank','todoist-oauth','popup,width=560,height=760');
    if(!popup){todoistAuthState='error';todoistAuthError=resolveDisplayLanguage(w.language)==='en'?'The browser blocked the authorization window. Allow popups and retry.':'浏览器拦截了授权窗口；请允许此页面打开弹窗后重试。';renderTodoistAuthState();return;}
    stopTodoistSessionPoll();todoistPopup?.close();todoistPopup=popup;
    stagedClientId.value='';stagedRefreshToken.value='';todoistAuthError='';todoistOAuthState=null;todoistAuthState='starting';todoistRequestRunning=true;renderTodoistAuthState();
    try{
     const response=await fetch('/agenda/todoist/authorize',{method:'POST',headers:{'Content-Type':'application/json'},body:'{}'});
     const value=await response.json() as {ok?:boolean;state?:string;authorizeUrl?:string;error?:string};
     const authorizeUrl=typeof value.authorizeUrl==='string'?new URL(value.authorizeUrl):null;
     if(!response.ok||value.ok!==true||typeof value.state!=='string'||!authorizeUrl||authorizeUrl.origin!=='https://app.todoist.com')
      throw new Error(value.error??`HTTP ${response.status}`);
     todoistOAuthState=value.state;popup.location.href=authorizeUrl.href;
     todoistAuthState='waiting';
     todoistPollStartedAt=Date.now();scheduleTodoistSessionPoll(value.state,todoistOAuthRun);
    }catch(error){popup.close();todoistAuthState='error';todoistAuthError=`${resolveDisplayLanguage(w.language)==='en'?'Could not start authorization':'无法启动授权'}：${error instanceof Error?error.message:'request failed'}`;}
    finally{todoistRequestRunning=false;renderTodoistAuthState();}
   };
   if(manualEditor&&w.id&&state.agendaSourceMode==='manual_http'){
    const form=$('agenda-task-form') as HTMLFormElement;
    const taskIdInput=$('agenda-task-id') as HTMLInputElement;
    const titleInput=$('agenda-task-title') as HTMLInputElement;
    const dateInput=$('agenda-task-date') as HTMLInputElement;
    const timeInput=$('agenda-task-time') as HTMLInputElement;
    const priorityInput=$('agenda-task-priority') as HTMLInputElement;
    const submitButton=$('agenda-task-submit') as HTMLButtonElement;
    const cancelButton=$('agenda-task-cancel') as HTMLButtonElement;
    const manualStatus=$('agenda-manual-status');
    const manualList=$('agenda-manual-list');
    let items:AgendaManualUiItem[]=[];
    const savedWidget=state.widgets.find(item=>item.id===w.id)??w;
    const selectedConfig=()=>({configured:true,source:state.agendaSourceMode,
     privacy:savedWidget.agendaPrivacy===true,language:(savedWidget.language??'default') as 'default'|'zh'|'en'});
    const showList=(next:AgendaManualUiItem[],focusId?:string)=>{
     items=next.slice().sort((left,right)=>left.dueDate.localeCompare(right.dueDate)||left.dueTime.localeCompare(right.dueTime)||left.id.localeCompare(right.id));
     manualList.innerHTML=agendaManualItemsMarkup(items);
     if(focusId)manualList.querySelector<HTMLButtonElement>(`[data-agenda-action="toggle"][data-agenda-id="${CSS.escape(focusId)}"]`)?.focus();
    };
    const loadItems=async()=>{
     manualStatus.textContent='正在读取 ESP 中的手动事项…';
     try{
      const result=await requestAgendaManual<{items:AgendaManualUiItem[]}>({operation:'list',config:selectedConfig()});
      if(!manualList.isConnected)return;
      showList(result.items);
      manualStatus.textContent=`已从 ESP 读取 ${items.length}/20 项；事项保存在设备，不写入浏览器。`;
     }catch(error){
      if(!manualStatus.isConnected)return;
      const code=error instanceof Error?error.message:'';
      manualStatus.textContent=code==='AGENDA_DEVICE_NOT_CONNECTED'?'连接并认证设备后读取事项。'
       :code==='AGENDA_CONFIG_UNSUPPORTED'?'当前固件不支持手动事项；请升级固件后重试。'
       :`读取设备事项失败（${code||'BLE 通信中断'}）。`;
     }
    };
    const resetEditor=()=>{form.reset();taskIdInput.value='';dateInput.value=agendaTodayShanghaiDate();submitButton.textContent='添加事项';cancelButton.hidden=true;};
    ($('agenda-manual-reload') as HTMLButtonElement).onclick=()=>{void loadItems();};
    form.onsubmit=async event=>{
     event.preventDefault();
     const title=titleInput.value.trim();
     if(!title){titleInput.setCustomValidity('请输入事项名称。');titleInput.reportValidity();return;}
     titleInput.setCustomValidity('');
     if(new TextEncoder().encode(title).byteLength>48){titleInput.setCustomValidity('事项最多 48 个 UTF-8 字节。');titleInput.reportValidity();return;}
     if(!/^\d{4}-\d{2}-\d{2}$/.test(dateInput.value)){dateInput.reportValidity();return;}
     const existing=items.find(item=>item.id===taskIdInput.value);
     const id=existing?.id??agendaNewId();
     const item:AgendaManualUiItem={id,title,dueDate:dateInput.value,dueTime:timeInput.value,
      priority:priorityInput.checked?'high':'normal',completed:existing?.completed??false,
      completedAtUtc:existing?.completedAtUtc??0,completedDate:existing?.completedDate??''};
     manualStatus.textContent='正在保存到 ESP…';
     try{
      await requestAgendaManual({operation:'upsert',config:selectedConfig(),item});
      const currentIndex=items.findIndex(value=>value.id===item.id);
      if(currentIndex<0)items.push(item);else items[currentIndex]=item;
      showList(items);resetEditor();manualStatus.textContent='事项已保存到 ESP。';
     }
     catch(error){manualStatus.textContent=`保存失败（${error instanceof Error?error.message:'BLE 通信中断'}）；设备数据未确认更改。`;}
    };
    cancelButton.onclick=resetEditor;
    manualList.onclick=async event=>{
     const button=(event.target as HTMLElement).closest<HTMLButtonElement>('[data-agenda-action]');
     const id=button?.dataset.agendaId;const action=button?.dataset.agendaAction;
     const item=items.find(value=>value.id===id);
     if(!button||!id||!item||!['edit','toggle','delete'].includes(action??''))return;
     if(action==='edit'){
      taskIdInput.value=item.id;titleInput.value=item.title;dateInput.value=item.dueDate;timeInput.value=item.dueTime.slice(0,5);
      priorityInput.checked=item.priority==='high';submitButton.textContent='保存修改';cancelButton.hidden=false;titleInput.focus();return;
     }
     manualStatus.textContent=action==='delete'?'正在从 ESP 删除事项…':'正在更新完成状态…';
     try{
      if(action==='delete'){
       await requestAgendaManual({operation:'delete',config:selectedConfig(),id});
       showList(items.filter(value=>value.id!==id));manualStatus.textContent='事项已从 ESP 删除。';
      }else{
       const updated={...item,completed:!item.completed,completedAtUtc:item.completed?0:item.completedAtUtc,completedDate:item.completed?'':''};
       await requestAgendaManual({operation:'upsert',config:selectedConfig(),item:updated});
       showList(items.map(value=>value.id===id?updated:value),id);manualStatus.textContent=updated.completed?'已在 ESP 标记完成。':'已在 ESP 撤销完成。';
      }
     }catch(error){manualStatus.textContent=`操作失败（${error instanceof Error?error.message:'BLE 通信中断'}）；设备数据未确认更改。`;}
    };
    void loadItems();
   }
 }
 if(w.kind==='weather'){
  const update=()=>{const preview=page.querySelector<HTMLElement>('.component-weather-preview .widget-ui-weather');if(preview)preview.innerHTML=weatherIllustration(w);};
  weatherLocationEditor=bindLocation($('weather-location-editor'),w,update,(query,signal)=>lookupWeatherCity(query,signal,resolveDisplayLanguage(w.language)));
  ($('weather-language') as HTMLSelectElement).onchange=()=>{const value=($('weather-language') as HTMLSelectElement).value;if(value==='default')delete w.language;else w.language=value==='en'?'en':'zh';update();};
  page.querySelectorAll<HTMLButtonElement>('[data-weather-unit]').forEach(button=>button.onclick=()=>{
   const unit=button.dataset.weatherUnit==='f'?'f':'c';
   if(unit==='f'&&!displayDetection.firmwareCapabilities.includes('w-f'))return;
   w.temperatureUnit=unit;
   weatherUnitDraftTouchedId=w.id;
   page.querySelectorAll<HTMLButtonElement>('[data-weather-unit]').forEach(option=>option.setAttribute('aria-pressed',String(option.dataset.weatherUnit===unit)));
   update();
  });
 }
 if(w.kind==='countdown_anniversary'){
  const nameInput=$('countdown-name') as HTMLInputElement;
  const dateInput=$('countdown-date') as HTMLInputElement;
  const repeatInput=$('countdown-repeat') as HTMLInputElement;
  const nameCount=$('countdown-name-count');
  const nameHint=$('countdown-name-hint');
  const dateFeedback=$('countdown-date-feedback');
  const modeWrap=$('countdown-mode-wrap');
  const saveButton=$('save-component') as HTMLButtonElement;
  const modeButtons=Array.from(page.querySelectorAll<HTMLButtonElement>('[data-countdown-mode]'));
  const languageSelect=$('countdown-language') as HTMLSelectElement;
  const presetButtons=Array.from(page.querySelectorAll<HTMLButtonElement>('[data-countdown-preset]'));
  const iconButtons=Array.from(page.querySelectorAll<HTMLButtonElement>('[data-countdown-icon]'));
  w.icon=countdownIconFor(w);
  let repeatTouched=!isDraft||!!w.presetId;
  let modeTouched=!isDraft||!!w.presetId;
  const updateModeButtons=()=>modeButtons.forEach(button=>button.setAttribute('aria-pressed',String((w.mode??'down')===button.dataset.countdownMode)));
  const updatePresetButtons=()=>presetButtons.forEach(button=>button.setAttribute('aria-pressed',String(w.presetId===button.dataset.countdownPreset)));
  const updateIconButtons=()=>iconButtons.forEach(button=>button.setAttribute('aria-pressed',String(w.icon===button.dataset.countdownIcon)));
  const update=()=>{
   w.name=nameInput.value;
   w.date=dateInput.value;
   w.repeat=repeatInput.checked;
   w.mode=w.mode==='up'?'up':'down';
   const units=eventNameUnits(nameInput.value);
   nameCount.textContent=`${units}/12（中文最多 6 字）`;
   nameHint.textContent=nameInput.value.trim()?'':'请输入事件名称，显示在组件标题处';
   dateFeedback.textContent=countdownDateFeedback(dateInput.value,new Date(),resolveDisplayLanguage(w.language));
   modeWrap.hidden=!(w.repeat&&isGregorianDate(w.date??'')&&(w.date??'')<localDateString());
   updateModeButtons();updatePresetButtons();updateIconButtons();
   saveButton.disabled=!nameInput.value.trim()||!isGregorianDate(dateInput.value);
   updateCountdownDeviceReadback();
   const preview=page.querySelector<HTMLElement>('.component-countdown-preview .widget-ui-countdown-anniversary');
   if(preview)preview.innerHTML=countdownAnniversarySvg(w,new Date());
  };
  nameInput.value=sanitizeEventName(nameInput.value);
  nameInput.oninput=()=>{
   const safe=sanitizeEventName(nameInput.value);
   if(safe!==nameInput.value){const end=nameInput.selectionStart??safe.length;nameInput.value=safe;nameInput.setSelectionRange(Math.min(end,safe.length),Math.min(end,safe.length));}
   if(!repeatTouched||!modeTouched){
    const inferred=inferCountdownDefaults(nameInput.value);
    if(!repeatTouched)repeatInput.checked=inferred.repeat;
    if(!modeTouched)w.mode=inferred.mode==='up'?'up':'down';
   }
   update();
  };
  dateInput.oninput=update;
  languageSelect.onchange=()=>{if(languageSelect.value==='default')delete w.language;else w.language=languageSelect.value==='en'?'en':'zh';update();};
  repeatInput.onchange=()=>{repeatTouched=true;update();};
  modeButtons.forEach(button=>button.onclick=()=>{modeTouched=true;w.mode=button.dataset.countdownMode==='up'?'up':'down';update();});
  iconButtons.forEach(button=>button.onclick=()=>{w.icon=button.dataset.countdownIcon as CountdownIcon;update();});
  presetButtons.forEach(button=>button.onclick=()=>{
   const preset=countdownPresetValues(button.dataset.countdownPreset,new Date());
   if(!preset)return;
   preset.name=localizeCountdownPresetName(preset.name,preset.presetId,w.language);
   w.name=preset.name;w.date=preset.date;w.repeat=preset.repeat;w.mode=preset.mode;w.presetId=preset.presetId;w.startDate=preset.startDate;w.icon=preset.icon as CountdownIcon;
   nameInput.value=preset.name;dateInput.value=preset.date;repeatInput.checked=preset.repeat;
   repeatTouched=true;modeTouched=true;update();
   if(preset.name)dateInput.focus();else nameInput.focus();
  });
  update();
 }
 if(w.kind==='clock'){
  const languageSelect=$('clock-language') as HTMLSelectElement;
  const timeZoneSelect=$('clock-time-zone') as HTMLSelectElement;
  const customZone=$('clock-custom-zone') as HTMLInputElement;
  const customZoneWrap=$('clock-custom-zone-wrap');
  const preview=page.querySelector<HTMLElement>('[data-time-date-preview]');
  const syncClockDraft=()=>{
   customZoneWrap.hidden=timeZoneSelect.value!=='__custom__';
   const language=languageSelect.value==='en'?'en':'zh';
   const timeZone=timeZoneSelect.value==='__custom__'?customZone.value.trim():timeZoneSelect.value;
   if(!validClockTimeZone(timeZone)){
    customZone.setCustomValidity('请输入有效的 IANA 时区名称，例如 America/Los_Angeles。');
    return false;
   }
   customZone.setCustomValidity('');
   if(languageSelect.value==='default')delete w.language;else w.language=language;
   w.timeZone=timeZone;
   if(preview)paintClockDatePreview(preview,new Date(),language,timeZone);
   return true;
  };
  languageSelect.onchange=()=>{syncClockDraft();};
  timeZoneSelect.onchange=()=>{syncClockDraft();if(timeZoneSelect.value==='__custom__')customZone.focus();};
  customZone.oninput=()=>{syncClockDraft();};
 }
 if(w.kind==='calendar'){
  const languageSelect=$('calendar-language') as HTMLSelectElement;
  languageSelect.onchange=()=>{
   if(languageSelect.value==='default')delete w.language;else w.language=languageSelect.value==='en'?'en':'zh';
   const preview=page.querySelector<HTMLElement>('.component-calendar-preview .widget-ui-calendar');
   if(preview)preview.outerHTML=widgetIllustration('calendar',w);
  };
 }
 if(w.kind==='bambu'){
  const languageSelect=$('bambu-language') as HTMLSelectElement;
  languageSelect.onchange=()=>{
   if(languageSelect.value==='default')delete w.language;else w.language=languageSelect.value==='en'?'en':'zh';
   const preview=page.querySelector<HTMLElement>('.component-bambu-preview');
   if(preview)preview.innerHTML=widgetIllustration('bambu',w);
  };
 }
 if(w.kind==='daily_quote'){
  const modeButtons=Array.from(page.querySelectorAll<HTMLButtonElement>('[data-daily-quote-mode]'));
  const inputs=Array.from(page.querySelectorAll<HTMLInputElement>('[data-daily-quote-input]'));
  const rows=Array.from(page.querySelectorAll<HTMLElement>('[data-daily-quote-row]'));
  const customWrap=$('daily-quote-custom-wrap');
  const addButton=$('daily-quote-add') as HTMLButtonElement;
  const languageSelect=$('daily-quote-language') as HTMLSelectElement;
  const validation=$('daily-quote-validation');
  const saveButton=$('save-component') as HTMLButtonElement;
  let visibleCount=Math.max(w.dailyQuoteCustom?.length??0,w.dailyQuoteMode==='custom'?1:0);
  w.dailyQuoteMode=w.dailyQuoteMode==='custom'?'custom':'auto';
  const update=()=>{
   const entered=inputs.slice(0,visibleCount).map(input=>input.value);
   w.dailyQuoteCustom=w.dailyQuoteMode==='auto'
    ?entered.filter(value=>value.trim()&&new TextEncoder().encode(value.trim()).byteLength<=80)
    :entered;
   rows.forEach((row,index)=>row.hidden=index>=visibleCount);
   addButton.hidden=visibleCount>=5;
   const lengths=inputs.slice(0,visibleCount).map(input=>new TextEncoder().encode(input.value.trim()).byteLength);
   lengths.forEach((bytes,index)=>{const count=page.querySelector<HTMLElement>('[data-daily-quote-count="'+index+'"]');if(count)count.textContent=bytes+' / 80 UTF-8 字节';});
   const hasLong=lengths.some(bytes=>bytes>80);
   const hasEmpty=inputs.slice(0,visibleCount).some(input=>!input.value.trim());
   const message=hasLong
    ?'每条语句最多 80 个 UTF-8 字节。'
    :w.dailyQuoteMode==='custom'
     ?visibleCount===0?'请至少添加一条自定义语句。':hasEmpty?'请填写或移除空白语句。':''
     :'';
   validation.textContent=message;
   saveButton.disabled=w.dailyQuoteMode==='custom'&&!!message;
   modeButtons.forEach(button=>button.setAttribute('aria-pressed',String(button.dataset.dailyQuoteMode===w.dailyQuoteMode)));
   customWrap.hidden=w.dailyQuoteMode!=='custom';
   updateDailyQuotePreviews();
  };
  inputs.forEach((input,index)=>{input.value=w.dailyQuoteCustom?.[index]??'';input.oninput=update;});
  rows.forEach(row=>{
   const button=row.querySelector<HTMLButtonElement>('[data-daily-quote-remove]');
   if(button)button.onclick=()=>{
    const index=Number(button.dataset.dailyQuoteRemove);
    const values=inputs.slice(0,visibleCount).map(input=>input.value);values.splice(index,1);
    visibleCount=Math.max(0,visibleCount-1);
    inputs.forEach((input,i)=>{input.value=values[i]??'';});
    update();
   };
  });
  addButton.onclick=()=>{
   if(visibleCount>=5)return;
   const next=visibleCount++;
   update();inputs[next]?.focus();
  };
  modeButtons.forEach(button=>button.onclick=()=>{
   w.dailyQuoteMode=button.dataset.dailyQuoteMode==='custom'?'custom':'auto';
   if(w.dailyQuoteMode==='auto')w.dailyQuoteCustom=(w.dailyQuoteCustom??[]).filter(value=>value.trim()&&new TextEncoder().encode(value.trim()).byteLength<=80);
   update();
  });
  languageSelect.onchange=()=>{if(languageSelect.value==='default')delete w.dailyQuoteLanguage;else w.dailyQuoteLanguage=languageSelect.value==='en'?'en':'zh';update();};
  update();
 }
 $('save-component').onclick=async()=>{
  if(w.kind==='gmail_unread'&&gmailComponentSavePending)return;
  const previousWidgets=state.widgets;
  const previousAgendaSourceMode=state.agendaSourceMode;
  let nextAgendaSourceMode=previousAgendaSourceMode;
  let agendaProviderCredentials:AgendaProviderCredentialConfig|undefined;
  let gmailSyncNotice='';
  const candidate={...w,dailyQuoteCustom:w.dailyQuoteCustom?[...w.dailyQuoteCustom]:undefined};
  if(w.kind==='clock'){
   const languageSelect=($('clock-language') as HTMLSelectElement).value;
   const language=languageSelect==='en'?'en':'zh';
   const timeZoneSelect=($('clock-time-zone') as HTMLSelectElement).value;
   const customZone=$('clock-custom-zone') as HTMLInputElement;
   const timeZone=timeZoneSelect==='__custom__'?customZone.value.trim():timeZoneSelect;
   if(!validClockTimeZone(timeZone)){
    customZone.setCustomValidity('请输入有效的 IANA 时区名称，例如 America/Los_Angeles。');customZone.reportValidity();notify('请选择有效时区，或输入有效的 IANA 时区名称。');return;
   }
   customZone.setCustomValidity('');if(languageSelect==='default')delete candidate.language;else candidate.language=language;candidate.timeZone=timeZone;
  }
  if(w.kind==='weather'){
   const languageSelect=($('weather-language') as HTMLSelectElement).value;
   candidate.temperatureUnit=w.temperatureUnit==='f'&&displayDetection.firmwareCapabilities.includes('w-f')?'f':'c';
   const locationMode=w.locationMode??'city';
   const city=w.city?.trim()??'';
   if(!city||city.length>80){notify(city.length>80?'城市名称最多 80 个字符。':'请先获取并识别当前位置，或从城市搜索结果中选择地点。');return;}
   if(!weatherLocationEditor?.isConfirmed()){notify('请使用当前位置，或搜索并选择城市，以确认坐标。');return;}
   if(languageSelect==='default')delete candidate.language;else candidate.language=languageSelect==='en'?'en':'zh';
   if(!Number.isFinite(w.latitude)||!Number.isFinite(w.longitude)||!w.coordinateSystem){notify('请先获取定位或从搜索结果选择城市，以确定坐标。');return;}candidate.locationMode=locationMode;candidate.city=city;
  }
  if(w.kind==='countdown_anniversary'){
   const language=($('countdown-language') as HTMLSelectElement).value;
   if(language==='default')delete candidate.language;else candidate.language=language==='en'?'en':'zh';
  }
  if(w.kind==='calendar'){
   const language=($('calendar-language') as HTMLSelectElement).value;
   if(language==='default')delete candidate.language;else candidate.language=language==='en'?'en':'zh';
  }
  if(w.kind==='agenda_today'){
   const language=($('agenda-language') as HTMLSelectElement).value;
   const selectedSource=($('agenda-source') as HTMLSelectElement).value;
   const source=selectedSource||(isDraft?'':state.agendaSourceMode);
   if(source!=='todoist'&&source!=='dida365'&&(isDraft||source!=='manual_http')){notify('请选择有效的事项来源。');return;}
   nextAgendaSourceMode=source as AgendaSourceMode;
   if(language==='default')delete candidate.language;else candidate.language=language==='en'?'en':'zh';
   candidate.agendaPrivacy=($('agenda-privacy') as HTMLInputElement).checked;
   const clientId=($('agenda-todoist-staged-client-id') as HTMLInputElement|null)?.value??'';
   const refreshToken=($('agenda-todoist-staged-refresh-token') as HTMLInputElement|null)?.value??'';
   if(source==='todoist'&&(clientId||refreshToken)){
    if(!clientId||!refreshToken||!/^[A-Za-z0-9_-]{1,96}$/.test(clientId)||!/^[\x21-\x7e]{1,256}$/.test(refreshToken)){
     notify('Todoist 授权暂存内容无效，请重新完成授权。');return;
    }
    agendaProviderCredentials={provider:'todoist',clientId,refreshToken};
   }
   const didaApiToken=(($('agenda-dida-token') as HTMLInputElement|null)?.value??'').trim();
   const didaAlreadyConfigured=deviceConfigSnapshot?.instances.find(instance=>instance.id===w.id)?.credentialState.didaApiToken==='configured';
   if(source==='dida365'&&didaApiToken&&!/^[\x21-\x7e]{1,256}$/.test(didaApiToken)){
    notify('滴答清单 API 口令格式无效：去除首尾空格后需为 1–256 个可见 ASCII 字符。');return;
   }
   if(source==='dida365'&&!didaApiToken&&isDraft&&!didaAlreadyConfigured){
    notify('请输入滴答清单 API 口令，再保存并同步到 ESP。');return;
   }
   if(source==='dida365'&&didaApiToken){
    agendaProviderCredentials={provider:'dida365',apiToken:didaApiToken};
   }
  }
  let gmailCredentials:GmailUnreadCredentialConfig|undefined;
  if(w.kind==='gmail_unread'){
   if(!compatibility?.gmailConfig){notify('当前已连接固件未通告 gmail-v1；Gmail 组件设置未提交。请升级并重连支持 Gmail 的固件。');return;}
   const refreshToken=($('gmail-staged-refresh-token') as HTMLInputElement|null)?.value??'';
   if(refreshToken){
    if(!/^[\x21-\x7e]{1,512}$/.test(refreshToken)){
     notify('Gmail 授权暂存内容无效，请重新完成 Google 授权。');return;
    }
    gmailCredentials={id:w.id,refreshToken};
   }else if(isDraft){notify('请先完成 Google Gmail 只读授权，再保存组件。');return;}
  }
  if(w.kind==='bambu'){
   const nameInput=$('bambu-name') as HTMLInputElement;
   const ipInput=$('bambu-ip') as HTMLInputElement;
   const accessInput=$('bambu-access-code') as HTMLInputElement;
   const name=nameInput.value.trim();
   if(!name||new TextEncoder().encode(name).byteLength>32){nameInput.setCustomValidity('请输入打印机名称，最多 32 个 UTF-8 字节。');nameInput.reportValidity();notify('打印机名称不能为空，且最多 32 个 UTF-8 字节。');return;}
   nameInput.setCustomValidity('');
   const ip=ipInput.value.trim();
   const parts=ip.split('.');
   const ipValid=parts.length===4&&parts.every(part=>/^\d{1,3}$/.test(part)&&Number(part)>=0&&Number(part)<=255);
   if(!ipValid){ipInput.setCustomValidity('请输入有效的打印机局域网 IPv4 地址。');ipInput.reportValidity();notify('请输入有效的打印机局域网 IPv4 地址。');return;}
   ipInput.setCustomValidity('');
   const accessCode=accessInput.value.trim();
   const alreadyConfigured=deviceConfigSnapshot?.instances.find(instance=>instance.id===w.id)?.credentialState.accessCode==='configured';
   if(accessCode&&!/^[A-Za-z0-9]{8}$/.test(accessCode)||!accessCode&&!alreadyConfigured){accessInput.setCustomValidity('请输入打印机显示的 8 位 LAN 配对码。');accessInput.reportValidity();notify('请输入配对码，或保留设备中已配置的配对码。');return;}
   accessInput.setCustomValidity('');candidate.name=name;candidate.printerIp=ip;if(accessCode)candidate.accessCode=accessCode;else delete candidate.accessCode;
   const language=($('bambu-language') as HTMLSelectElement).value;
   if(language==='default')delete candidate.language;else candidate.language=language==='en'?'en':'zh';
  }
  if(w.kind==='countdown_anniversary'){
   const name=sanitizeEventName(($('countdown-name') as HTMLInputElement).value).trim();
   const date=($('countdown-date') as HTMLInputElement).value;
   if(!name){notify('请输入事件名称。');return;}
   if(!isGregorianDate(date)){notify('请选择有效的公历日期。');return;}
   candidate.name=name;candidate.date=date;candidate.repeat=($('countdown-repeat') as HTMLInputElement).checked;
   candidate.mode=w.mode==='up'?'up':'down';candidate.startDate=countdownConfigForSave(candidate).startDate;
  }
  if(w.kind==='daily_quote'){
   const language=($('daily-quote-language') as HTMLSelectElement).value;
   const mode=w.dailyQuoteMode==='custom'?'custom':'auto';
   const quotes=(w.dailyQuoteCustom??[]).map(value=>value.trim());
   const encoded=quotes.map(value=>new TextEncoder().encode(value).byteLength);
   if(mode==='custom'&&(!quotes.length||quotes.some(value=>!value)||encoded.some(bytes=>bytes>80))){
    notify(!quotes.length?'请至少添加一条自定义语句。':encoded.some(bytes=>bytes>80)?'每条自定义语句最多 80 个 UTF-8 字节。':'请填写或移除空白语句。');return;
   }
   candidate.dailyQuoteMode=mode;
   if(language==='default')delete candidate.dailyQuoteLanguage;else candidate.dailyQuoteLanguage=language==='en'?'en':'zh';
   candidate.dailyQuoteCustom=mode==='custom'?quotes:quotes.filter((value,index)=>value&&encoded[index]<=80);
  }
  let credentialChanges:Record<string,ComponentConfigCredentialChange>|undefined;
  if(w.kind==='ai_usage'){
   if(!fits(state.widgets,candidate,isDraft?undefined:w.id)){notify('布局冲突，请先调整位置。');return;}
   if(!aiPanel)return;
   const authJsonPendingId=aiPanel.stagedCredentialHandle();
   const alreadyConfigured=deviceConfigSnapshot?.instances.find(instance=>instance.id===w.id)?.credentialState.authJson==='configured';
   if(authJsonPendingId)credentialChanges={authJson:{op:'consume-pending',pendingId:authJsonPendingId}};
   else if(isDraft&&!alreadyConfigured){notify('请先完成账号验证和预览，再统一保存组件。');return;}
  }
  if(isDraft){if(!fits(state.widgets,candidate)){notify('当前布局已变化，预设占格无法放入；返回列表重新选择。');return;}if(w.kind==='gmail_unread'){gmailComponentSavePending=true;($('save-component') as HTMLButtonElement).disabled=true;}state.widgets=[...state.widgets,candidate];}
  else {const original=state.widgets.find(value=>value.id===editingWidgetId)??state.widgets.find(value=>value.id===w.id);if(!original)return;candidate.id=original.id;if(!fits(state.widgets,candidate,original.id)){notify('布局已变化，当前预设无法应用；请返回列表调整。');return;}if(w.kind==='gmail_unread'){gmailComponentSavePending=true;($('save-component') as HTMLButtonElement).disabled=true;}state.widgets=state.widgets.map(value=>value.id===original.id?candidate:value);}
  if(w.kind==='agenda_today')state.agendaSourceMode=nextAgendaSourceMode;
  if(gmailCredentials)credentialChanges={...(credentialChanges??{}),refreshToken:{op:'set',value:gmailCredentials.refreshToken}};
  if(agendaProviderCredentials){credentialChanges={...(credentialChanges??{}),...(agendaProviderCredentials.provider==='todoist'?{todoistClientId:{op:'set',value:agendaProviderCredentials.clientId},todoistRefreshToken:{op:'set',value:agendaProviderCredentials.refreshToken}}:{didaApiToken:{op:'set',value:agendaProviderCredentials.apiToken}})};}
  if(w.kind==='bambu'&&candidate.accessCode)credentialChanges={...(credentialChanges??{}),accessCode:{op:'set',value:candidate.accessCode}};
  if(!await save(credentialChanges?{instanceId:candidate.id,changes:credentialChanges}:undefined)){state.widgets=previousWidgets;state.agendaSourceMode=previousAgendaSourceMode;if(w.kind==='gmail_unread'){gmailComponentSavePending=false;($('save-component') as HTMLButtonElement).disabled=false;}return;}
  if(w.kind==='ai_usage'&&aiPanel)await aiPanel.discardAfterGenericSave();
   if(w.kind==='agenda_today'){
    const stagedClient=$('agenda-todoist-staged-client-id') as HTMLInputElement|null;
    const stagedToken=$('agenda-todoist-staged-refresh-token') as HTMLInputElement|null;
    if(stagedClient)stagedClient.value='';if(stagedToken)stagedToken.value='';
   }
  if(w.kind==='gmail_unread'){
   gmailSyncNotice=gmailCredentials?'Gmail 授权、组件设置和布局已由统一配置事务确认。':'Gmail 组件和布局已由统一配置事务确认。';gmailComponentSavePending=false;
   const stagedToken=$('gmail-staged-refresh-token') as HTMLInputElement|null;
   if(stagedToken)stagedToken.value='';
   stopGmailOAuth();
  }
  pendingRouteNotice=w.kind==='ai_usage'?(w.aiProvider==='claude'?(currentGlobalLanguage()==='en'?'Claude is saved on the device. Usage is read from its snapshot.':'Claude 授权已保存到设备。用量从设备快照回读。'):'GPT 账号已保存到设备；用量从设备快照回读。'):w.kind==='agenda_today'?nextAgendaSourceMode==='todoist'?'今日待办保存请求已提交；ESP 将读取 Todoist 当天快照。':nextAgendaSourceMode==='dida365'?'今日待办保存请求已提交；ESP 将读取滴答清单当天快照。':'今日待办设置已保存；手动事项保存在设备。':w.kind==='gmail_unread'?gmailSyncNotice||'Gmail 组件已保存；Node 将按需换取访问令牌并代读未读数。':`${preset?.title??w.title}配置与布局已保存。`;
  active=candidate.id;draftWidget=null;draftFromCatalog=false;editingWidgetId=null;pendingAddCell=null;draftPlacementNotice='';go('dashboard');
 };
 $('cancel-component').onclick=()=>{const returnToCatalog=draftFromCatalog;draftWidget=null;draftFromCatalog=false;draftPlacementNotice='';if(returnToCatalog)go('catalog');else{editingWidgetId=null;go('dashboard');}};
 const remove=$('remove-widget') as HTMLButtonElement|null;
  if(remove)remove.onclick=async()=>{if(componentEditingLocked())return;const previousWidgets=state.widgets;if(!removeWidget(w.id))return;if(!await save()){state.widgets=previousWidgets;return;}if(w.kind==='ai_usage'&&aiPanel)await aiPanel.discardAfterGenericSave();pendingRouteNotice='组件已移除，网格空间已释放。';go('dashboard');};
 } else if(route==='catalog'){
 const catalogTitle='选择要添加的预设组件';
 const isEnglish=currentGlobalLanguage()==='en';
 const compatibilityRows=DASHBOARD_PRESETS.map(preset=>{
  const compatibility=dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,preset.kind);
  const count=state.widgets.filter(widget=>widget.kind===preset.kind).length;
  const max=preset.kind==='bambu'?(compatibility.bambuMaxPrinters??0):preset.kind==='daily_quote'?(compatibility.quoteConfig?(preset.maxInstances??Number.POSITIVE_INFINITY):0):preset.kind==='gmail_unread'?(compatibility.gmailConfig?(preset.maxInstances??1):0):(preset.maxInstances??Number.POSITIVE_INFINITY);
  const unavailable=max===0;
  const atLimit=count>=max;
  const size=dashboardSizeLabel(preset.w,preset.h);
  const availability=unavailable?(isEnglish?'Not available to add right now':'此组件暂不可添加'):atLimit?(isEnglish?'Limit reached':'已到添加上限'):(isEnglish?'Set up and add':'设置并添加');
  return `<div class="preset-option-wrap"><button type="button" class="preset-option" data-kind="${preset.kind}" ${unavailable||atLimit?'disabled':''}>${presetThumbnail(preset)}<span class="preset-option-copy"><strong>${esc(preset.title)}</strong><small>${esc(size)}</small><small>${availability}</small></span></button><p class="hint">${esc(dashboardComponentDescription(preset.kind))}</p></div>`;
 }).join('');
 page.innerHTML=`${deviceConfigBanner()}<p>${esc(catalogTitle)}。先看缩略图与占格，选择后进入该组件的设置页；完成后按页面按钮提交，即加入布局并保存参数。</p><div class="preset-list">${compatibilityRows}</div><p class="hint">组件设置和布局由 ESP 配置事务统一保存；读回只读取配置，不触发上游请求或屏幕刷新。</p>`;
 page.querySelectorAll<HTMLButtonElement>('.preset-option').forEach(button=>button.disabled=componentEditingLocked()||button.disabled);
 } else if(route==='device'){
 page.innerHTML=button('网络连接','network')+button('网络代理','proxy')+button('供电与屏幕','power')+button('重新绑定','transfer');
 } else if(route==='proxy'){
 const supported=displayDetection.firmwareCapabilities.includes('s5-v1');
 socks5ProxyDraftRevision++;
 socks5ProxyProbedRevision=-1;
 page.innerHTML=`${supported?'':'<p class="hint">当前固件未通告 SOCKS5 配置能力，请先升级固件。</p>'}<section class="card socks5-proxy-form"><div class="socks5-form-heading"><div><span class="socks5-eyebrow">网络设置</span><h2>SOCKS5 代理</h2></div><label class="socks5-switch"><span>开启代理</span><span class="socks5-switch-control"><input id="socks5-enabled" type="checkbox" ${supported?'':'disabled'} aria-label="开启 SOCKS5 代理"><span aria-hidden="true"></span></span></label></div><div class="socks5-address-row"><label class="socks5-field" for="socks5-host"><span>服务器地址</span><input id="socks5-host" type="text" inputmode="decimal" autocomplete="off" maxlength="15" placeholder="例如 192.168.1.10" ${supported?'':'disabled'}></label><label class="socks5-field socks5-port-field" for="socks5-port"><span>端口</span><input id="socks5-port" type="number" min="1" max="65535" value="1080" inputmode="numeric" ${supported?'':'disabled'}></label></div><div class="socks5-credentials"><label class="socks5-field" for="socks5-username"><span>账户</span><input id="socks5-username" type="text" autocomplete="off" maxlength="64" placeholder="无认证可留空" ${supported?'':'disabled'}></label><label class="socks5-field" for="socks5-password"><span>密码</span><input id="socks5-password" type="password" autocomplete="new-password" maxlength="64" placeholder="${socks5ProxyConfig?.passwordConfigured?'留空保持已保存密码':'无认证可留空'}" ${supported?'':'disabled'}></label><small id="socks5-password-state">${socks5ProxyConfig?.passwordConfigured?'已保存账户和密码；密码留空保持不变。关闭代理并保存会清除账户和密码。':'无认证可留空；关闭代理并保存会清除账户和密码。'}</small></div><label class="socks5-routing-note"><span class="socks5-routing-mark" aria-hidden="true">↗</span><span>仅代理公网 TCP（IPv6 需双栈映射）；局域网（含 Bambu）、DNS、SNTP 和其他 UDP 直连。代理连接失败不回退直连；账户密码在 ESP 与代理间未加密，请仅连接可信代理。</span></label><div class="socks5-form-footer"><p id="socks5-proxy-status" class="hint" role="status" aria-live="polite">${supported?'正在读取 ESP 代理设置…':'请升级固件后配置。'}</p><div class="socks5-form-actions"><button id="socks5-probe" class="secondary" type="button" ${supported?'':'disabled'}>探测代理</button><button id="socks5-save" type="button" ${supported?'':'disabled'}>保存到 ESP</button></div></div></section>`;
 if(supported){
  const draft=()=>({
   enabled:$<HTMLInputElement>('socks5-enabled').checked,
   host:$<HTMLInputElement>('socks5-host').value.trim(),
   port:Number($<HTMLInputElement>('socks5-port').value),
   username:$<HTMLInputElement>('socks5-username').value,
   password:$<HTMLInputElement>('socks5-password').value,
   clearPassword:!$<HTMLInputElement>('socks5-enabled').checked,
  });
  const validate=(value:ReturnType<typeof draft>)=>{
   if(!Number.isInteger(value.port)||value.port<1||value.port>65535)return '端口须为 1–65535。';
   if(value.enabled&&!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(value.host))return '请输入代理服务器 IPv4 地址。';
   if(value.enabled&&value.password&&!value.username)return '设置密码时请同时填写账户。';
   if(value.enabled&&value.username&&!value.password&&!socks5ProxyConfig?.passwordConfigured)return '首次设置认证时请同时填写账户和密码。';
   return '';
  };
  const invalidateProbe=()=>{
   socks5ProxyDraftRevision++;
   socks5ProxyProbedRevision=-1;
   const status=$<HTMLElement>('socks5-proxy-status');
   if(status)status.textContent=socks5ProxyProbePending?'配置已变化；当前探测结束后需重新探测。':'配置已变化，请先探测连接。';
   updateSocks5ProxyButtons();
  };
  ['socks5-enabled','socks5-host','socks5-port','socks5-username','socks5-password'].forEach(id=>{
   $<HTMLElement>(id).addEventListener(id==='socks5-enabled'?'change':'input',invalidateProbe);
  });
  $('socks5-probe')!.addEventListener('click',()=>{
   const value=draft(),validation=validate(value),status=$<HTMLElement>('socks5-proxy-status');
   if(validation){if(status)status.textContent=validation;return;}
   if(!value.enabled){if(status)status.textContent='请先开启代理，再探测连接。';return;}
   socks5ProxyProbePending=true;socks5ProxyProbedRevision=-1;updateSocks5ProxyButtons();
   if(status)status.textContent='正在由 ESP 探测代理地址和账户…';
   document.dispatchEvent(new CustomEvent('msp:socks5-probe-request',{detail:{...value,draftRevision:socks5ProxyDraftRevision}}));
  });
  $('socks5-save')!.addEventListener('click',()=>{
   const value=draft();
   const validation=validate(value);
   if(validation){$('socks5-proxy-status')!.textContent=validation;return;}
   if(value.enabled&&socks5ProxyProbedRevision!==socks5ProxyDraftRevision){$('socks5-proxy-status')!.textContent='请先探测代理；探测失败或设置有变化时不能保存。';return;}
   if(socks5ProxyProbePending){$('socks5-proxy-status')!.textContent='代理仍在探测，完成后再保存。';return;}
   document.dispatchEvent(new CustomEvent('msp:socks5-config-save-request',{detail:{...value,username:value.enabled?value.username:'',draftRevision:socks5ProxyDraftRevision}}));
   $('socks5-proxy-status')!.textContent=value.enabled?'正在通过 BLE 安全会话保存…':'正在关闭代理并清除已保存的账户和密码…';
  });
  updateSocks5ProxyButtons();
  document.dispatchEvent(new Event('msp:socks5-config-read-request'));
 }
 } else if(route==='diagnostics'){
 page.innerHTML=`<p class="hint">设备故障排查与屏幕输出工具。</p><section class="card"><h2>仪表盘静态预览与发送</h2><p class="hint">生成一张当前浏览器布局的屏幕图片。发送会保存到设备图片库并执行一次全屏刷新。</p>${diagram()}<div class="actions"><button id="preview-dashboard" class="secondary" type="button">生成屏幕预览</button><button id="export-dashboard" type="button" ${dashboardUnavailableMessage()?'disabled':''}>发送布局到设备</button></div><p id="dashboard-send-status" class="hint" role="status" aria-live="polite">预览只在本机生成；发送前会检查设备连接、屏型和图片空间。</p><p id="dashboard-image-download-row" class="dashboard-download-row" hidden><a id="dashboard-image-download" href="#" download>下载本次生成的屏幕图片（PNG）</a></p></section>`;
 const finalPreview=document.createElement('section');finalPreview.id='dashboard-final-preview';finalPreview.className='dashboard-final-preview';finalPreview.hidden=true;
 const finalTitle=document.createElement('h3');finalTitle.textContent='本次生成的屏幕像素预览';finalPreview.append(finalTitle);
 const finalImage=document.createElement('img');finalImage.id='dashboard-final-preview-image';finalImage.className='dashboard-rendered-preview-image';finalImage.alt='最终屏幕黑白像素图';finalPreview.append(finalImage);
 $('dashboard-image-download-row')?.after(finalPreview);
 $('preview-dashboard')!.onclick=()=>{const root=$('layout-grid');if(root)document.dispatchEvent(new CustomEvent('msp:dashboard-preview-request',{detail:{root}}));};
 $('export-dashboard')!.onclick=()=>{const root=$('layout-grid');if(root)document.dispatchEvent(new CustomEvent('msp:dashboard-send-request',{detail:{root}}));};
 attach(1);attach(5);
 } else if(route==='power'){
 page.innerHTML='<div class="card"><h2>磁吸显示板</h2><p>显示板回座更新，离座断电留图。电池续航针对底座。</p><p class="hint">当前固件未提供电量、在座检测和电源控制接口。</p></div><h2>显示策略</h2><p>动态仪表盘计划采用 MONO1；照片及静态图文支持 GRAY2。灰度局刷默认禁用，模式切换重建基线。</p><p class="hint">当前旧屏仅支持六色全刷，通常约 30 秒；新屏参数需实测。</p>';
 } else if(route==='firmware'){
 page.innerHTML='<div class="firmware-page">'+
  '<section class="firmware-overview" aria-labelledby="firmware-overview-title"><p class="firmware-eyebrow">设备管理 / 固件</p><div class="firmware-overview-heading"><h2 id="firmware-overview-title">当前固件能力</h2><span>已连接设备</span></div><ul class="firmware-capabilities"><li><span>连接</span><strong>BLE 安全认证与 Wi-Fi 配网</strong></li><li><span>图片</span><strong>共用图库，最多 20 张</strong></li><li><span>显示</span><strong>按设备屏型支持对应格式与全刷</strong></li></ul></section>'+
  '</div>';
 } else if(route==='ebook'){
 page.innerHTML='<div class="paper">电子书 · 未来规划</div><p>显示板独立电池与离座阅读方案待定；本期保留入口。</p>'+button('返回当前工作模式','home');
 }
 const networkRoute=['network','wifi','password'].includes(route);
 if(route!=='home'){
  const statusBox=document.createElement(networkRoute?'div':'details');
  statusBox.className='global-status';
  statusBox.innerHTML=networkRoute
   ? '<p id="live-result" role="status" aria-live="polite" aria-atomic="true"></p><p id="network-result"></p>'
   : '<summary>设备状态与操作结果</summary><p id="live-result" role="status" aria-live="polite" aria-atomic="true"></p>';
  page.append(statusBox);
 }
 updateClockDatePreviews();void document.fonts.ready.then(updateClockDatePreviews);sync();
 const bambuVisible=!!page.querySelector('.widget-ui-bambu[data-bambu-instance]');
 const snapshotVisible=(route==='component'&&!!page.querySelector('#ai-auth-json,.widget-ui-weather[data-weather-instance],.widget-ui-daily-quote[data-daily-quote-instance],.widget-ui-agenda-today[data-agenda-instance],.widget-ui-gmail-unread[data-gmail-instance],.widget-ui-lunar-almanac-wrap[data-lunar-almanac-instance]'))||((route==='home'||route==='dashboard'||route==='diagnostics')&&!!page.querySelector('.widget-ui-weather[data-weather-instance],.widget-ui-bambu[data-bambu-instance],.widget-ui-ai-usage[data-ai-usage-instance],.widget-ui-daily-quote[data-daily-quote-instance],.widget-ui-agenda-today[data-agenda-instance],.widget-ui-gmail-unread[data-gmail-instance],.widget-ui-lunar-almanac-wrap[data-lunar-almanac-instance]'));
 document.dispatchEvent(new CustomEvent('msp:component-snapshot-interest',{detail:{bambuVisible,snapshotVisible}}));
}
function sync(){
 if($('home-ble')){
  const ownerState=$('owner-state');
  const ownerStatus=ownerState.dataset.uiOriginalText??ownerState.textContent??'';
  const firmwareVersion=displayDetection.firmwareVersion;
  const homeBle=$('home-ble') as HTMLAnchorElement;
  const connected=ownerStatus.startsWith('已连接');
  const pending=!connected&&/(正在|重试|检查)/.test(ownerStatus);
  const blocked=/(未授权|缺少|拒绝|不兼容|不支持主人绑定|换绑待验证|读取失败)/.test(ownerStatus);
  const reconnectable=!blocked&&ownerState.dataset.reconnectable==='true';
  const needsBinding=!connected&&!pending&&ownerState.dataset.bound!=='true'&&!reconnectable;
  const bluetoothAction=!connected&&!pending&&reconnectable;
  homeBle.href=needsBinding?'#transfer':bluetoothAction?'#home':'#search';
  homeBle.dataset.action=bluetoothAction?'bluetooth-connect':'';
  homeBle.dataset.state=connected?'connected':reconnectable?'available':'blocked';
  $('home-ble-status').textContent=connected?'已连接':pending?'连接中…':reconnectable?'未连接 · 点击连接'
   :needsBinding?'未绑定 · 点击重新绑定':blocked?ownerStatus:'未连接 · 连接底座';
  const firmware=$('home-ble-firmware');
  firmware.hidden=!firmwareVersion||!connected;
  firmware.textContent=firmwareVersion?`v${firmwareVersion}`:'';
 }
 if($('home-wifi')){
  const network=$('dock-network').dataset;
  const connected=network.connected==='true';
  const configured=network.configured==='true';
  $('home-wifi').dataset.state=connected?'connected':configured?'available':'blocked';
  $('home-wifi-state').textContent=connected?'已连接':configured?'已配置 · 未联网':network.configured==='false'?'未配网':'连接底座后确认';
  $('home-ip').hidden=!connected;
  $('home-ip').textContent=connected?`IP ${network.ipv4||'正在获取…'}`:'';
 }
 const profileCell=$('home-profile-cell');
 if(profileCell)profileCell.dataset.state=selectedProfileId?'connected':'blocked';
 page.querySelectorAll<HTMLButtonElement>('button[data-mode]').forEach(button=>{
  const mode=button.dataset.mode;
  const profileId=activeProfileId();
  button.setAttribute('aria-pressed',String(displayDetection.selectedWorkModeConfirmed&&state.mode===mode));
  button.disabled=!displayDetection.selectedWorkModeConfirmed||!displayDetection.selectedWorkModePersistenceSupported||workModeSaving||
   (mode==='dashboard'?profileId!=='gdey075t7-gray4':mode==='photos'?!profileId:true);
 });
 const modeSettings=page.querySelector<HTMLButtonElement>('[data-go="dashboard"], [data-go="gallery"]');
 if(modeSettings){
  const visibleMode=displayDetection.selectedWorkModeConfirmed?state.mode:null;
  modeSettings.disabled=!visibleMode||!displayDetection.selectedWorkModePersistenceSupported||
   (visibleMode==='dashboard'?activeProfileId()!=='gdey075t7-gray4':!activeProfileId());
 }
  const profileSelect=$('home-screen-profile') as HTMLSelectElement|null;
  if(profileSelect&&!profileSelect.contains(document.activeElement)){
   profileSelect.disabled=!displayDetection.manualSelectionSupported||selectionSaving;
   profileSelect.value=(pendingProfileId!==undefined?pendingProfileId:activeProfileId())??'';
  }
 const imageCountLabel=$('library-count').textContent;
 if($('home-count'))$('home-count').textContent=imageCountLabel.split(' · ')[0];
 if($('gallery-count'))$('gallery-count').textContent=imageCountLabel;
 if($('live-result'))$('live-result').textContent=$('status').textContent;
 if($('network-result'))$('network-result').textContent=$('dock-network').textContent;
 if($('network-summary'))$('network-summary').textContent=$('dock-network').textContent;
 void renderHomePhoto();
}
async function renderHomePhoto(){
 const frame=$('home-photo-preview') as HTMLImageElement|null;
 if(!frame)return;
 const token=++photoGeneration;
 if(!hasUsableScreen()){
  delete frame.dataset.record;
  frame.hidden=true;frame.removeAttribute('src');
  const placeholder=$('photo-placeholder');placeholder.hidden=false;
  placeholder.textContent='ESP 当前没有可用屏幕型号，设备画面暂不可读取。';
  $('photo-identity').textContent='屏幕未确认';
  $('photo-state').textContent='静态图片设置已锁定';
  return;
 }
 const targetProfileId=pendingProfileId!==undefined?pendingProfileId:activeProfileId();
 const key=JSON.stringify([galleryHardware,galleryView,targetProfileId]);
 if(frame.dataset.record===key)return;
 frame.dataset.record=key;
 let summary=displaySummary(galleryView);
 const confirmedImage=summary.status==='confirmed'?galleryView?.items.find(item=>item.id===summary.id):undefined;
 if(summary.status==='confirmed'&&(!targetProfileId||!confirmedImage||confirmedImage.profile!==targetProfileId)){
  const previousProfile=confirmedImage?.profile?DISPLAY_PROFILES[confirmedImage.profile]:null;
  const currentProfile=targetProfileId?DISPLAY_PROFILES[targetProfileId]:null;
  summary={id:0,name:'',status:'profile-mismatch',label:previousProfile&&currentProfile
   ?`最近确认图片属于${previousProfile.name}，与当前${currentProfile.name}不匹配；当前屏型暂无已确认图片。`
   :currentProfile?`当前${currentProfile.name}暂无已确认图片。`:'图片记录未能确认屏幕格式，已隐藏预览。'};
 }
 const targetProfile=targetProfileId?DISPLAY_PROFILES[targetProfileId]:null;
 $('photo-identity').textContent=summary.status==='confirmed'?summary.name:summary.status==='profile-mismatch'&&targetProfile?`${targetProfile.name} · 暂无已确认图片`:'当前图片未确认';
 $('photo-state').textContent=summary.label;
 frame.hidden=true; frame.removeAttribute('src');
 const placeholder=$('photo-placeholder');placeholder.hidden=false;
 placeholder.textContent=summary.status==='confirmed'?'正在读取设备已确认图片的预览':summary.label;
 if(summary.status!=='confirmed'||!summary.id||!galleryHardware)return;
 const png=await readPreview(galleryHardware,summary.id,summary.name);
 if(token!==photoGeneration||$('home-photo-preview')!==frame)return;
 if(png){frame.src=png;frame.hidden=false;placeholder.hidden=true;}
}
document.addEventListener('msp:gallery',((event:CustomEvent)=>{
 galleryView=event.detail.snapshot;galleryHardware=event.detail.hardwareId;
 const confirmedProfile=displayDetection.checked&&displayDetection.online?event.detail.displayProfile:null;
 galleryProfileId=confirmedProfile?.id??null;
 galleryProfileUpload=!!confirmedProfile?.uploadSupported;
 galleryProfileRefresh=!!confirmedProfile?.refreshSupported;
 updateProfileUi();
 updateGalleryImageCompatibility();
 updateGalleryScreenStatus();void renderHomePhoto();
}) as EventListener);
document.addEventListener('msp:display-profile',((event:CustomEvent)=>{
 const confirmedProfile=event.detail?.checked&&event.detail?.online?event.detail:null;
 galleryProfileId=confirmedProfile?.id??null;
 galleryProfileUpload=!!confirmedProfile?.uploadSupported;
 galleryProfileRefresh=!!confirmedProfile?.refreshSupported;
 displayDetection.profile=galleryProfileId;
 displayDetection.source=event.detail?.source??'unknown';
 displayDetection.checked=!!event.detail?.checked;
 displayDetection.present=!!event.detail?.present;
 displayDetection.online=!!event.detail?.online;
 displayDetection.busyDetected=!!event.detail?.busyDetected;
 displayDetection.presenceMethod=event.detail?.presenceMethod??'unknown';
 updateProfileUi();
 updateGalleryImageCompatibility();
 updateGalleryScreenStatus();
 sync();
}) as EventListener);
document.addEventListener('msp:screen-detection-state',((event:CustomEvent)=>{
  const previousProfile=selectedProfileId;
  const previousManualSelectionSupport=displayDetection.manualSelectionSupported;
  const previousWorkMode=state.mode;
  const previousWorkModeConfirmed=displayDetection.selectedWorkModeConfirmed;
  const previousWorkModeSupport=displayDetection.selectedWorkModePersistenceSupported;
  const previousFirmware=displayDetection.firmwareVersion;
 displayDetection={...displayDetection,...event.detail};
 if(Object.hasOwn(event.detail,'selectedWorkMode')){
  const reportedMode=event.detail.selectedWorkMode;
  if(reportedMode==='dashboard'||reportedMode==='photos'){
   state.mode=reportedMode;
   displayDetection.selectedWorkModeConfirmed=true;
   workModeSaving=false;
  }else{
   displayDetection.selectedWorkModeConfirmed=false;
   if(workModeSaving){workModeSaving=false;notify('ESP 未返回有效工作模式，保存结果未确认。');}
  }
 }
 if(Object.hasOwn(event.detail,'selectedProfile')){
  const selected=event.detail.selectedProfile;
  selectedProfileId=selected==='epd037-e6'||selected==='gdey075t7-gray4'?selected:null;
  pendingProfileId=undefined;
  selectionSaving=false;
 }
 if(Object.hasOwn(event.detail,'profile')){
  galleryProfileId=event.detail.profile??null;
  if(!galleryProfileId){galleryProfileUpload=false;galleryProfileRefresh=false;}
 }
 updateProfileUi();
 updateGalleryImageCompatibility();
 updateGalleryScreenStatus();
 const firmwareChanged=previousFirmware!==displayDetection.firmwareVersion;
 if(firmwareChanged&&(route==='catalog'||route==='proxy'))render();
 else if((previousProfile!==selectedProfileId||previousManualSelectionSupport!==displayDetection.manualSelectionSupported||previousWorkMode!==state.mode||previousWorkModeConfirmed!==displayDetection.selectedWorkModeConfirmed||previousWorkModeSupport!==displayDetection.selectedWorkModePersistenceSupported)&&(route==='home'||route==='dashboard'))render();else sync();
}) as EventListener);
document.addEventListener('msp:work-mode-save-failed',((event:CustomEvent)=>{
 workModeSaving=false;
 notify(event.detail?.message??'工作模式保存失败，请重试。');
 sync();
}) as EventListener);
document.addEventListener('msp:socks5-config-state',((event:CustomEvent<{config?:{enabled:boolean;host:string;port:number;username:string;passwordConfigured:boolean};message:string}>)=>{
 const config=event.detail?.config;
 if(config){
  socks5ProxyDraftRevision++;
  socks5ProxyProbedRevision=-1;
  socks5ProxyConfig=config;
  const enabled=$<HTMLInputElement>('socks5-enabled'),host=$<HTMLInputElement>('socks5-host'),port=$<HTMLInputElement>('socks5-port'),username=$<HTMLInputElement>('socks5-username');
  if(enabled&&document.activeElement!==enabled)enabled.checked=config.enabled;
  if(host&&document.activeElement!==host)host.value=config.host;
  if(port&&document.activeElement!==port)port.value=String(config.port);
  if(username&&document.activeElement!==username)username.value=config.username;
  const password=$<HTMLInputElement>('socks5-password');if(password&&document.activeElement!==password)password.value='';
  const note=$<HTMLElement>('socks5-password-state');if(note)note.textContent=config.passwordConfigured?'已保存账户和密码；密码留空保持不变。关闭代理并保存会清除账户和密码。':'无认证可留空；关闭代理并保存会清除账户和密码。';
 }
 const status=$<HTMLElement>('socks5-proxy-status');if(status)status.textContent=event.detail?.message??'代理设置已读取。';
 updateSocks5ProxyButtons();
}) as EventListener);
document.addEventListener('msp:socks5-probe-complete',((event:CustomEvent<{draftRevision:number;success:boolean;message:string}>)=>{
 socks5ProxyProbePending=false;
 if(event.detail.draftRevision===socks5ProxyDraftRevision&&event.detail.success)
  socks5ProxyProbedRevision=socks5ProxyDraftRevision;
 else socks5ProxyProbedRevision=-1;
 const status=$<HTMLElement>('socks5-proxy-status');
 if(status)status.textContent=event.detail.draftRevision===socks5ProxyDraftRevision
  ?event.detail.message:'设置在探测期间发生变化，请重新探测。';
 updateSocks5ProxyButtons();
}) as EventListener);
document.addEventListener('msp:socks5-config-save-complete',((event:CustomEvent<{config:{enabled:boolean;host:string;port:number;username:string;passwordConfigured:boolean}}>)=>{
 socks5ProxyConfig=event.detail.config;
 socks5ProxyDraftRevision++;
 socks5ProxyProbedRevision=-1;
 const status=$<HTMLElement>('socks5-proxy-status');if(status)status.textContent='代理设置已写入 ESP。';
 const username=$<HTMLInputElement>('socks5-username');if(username&&document.activeElement!==username)username.value=socks5ProxyConfig.username;
 const password=$<HTMLInputElement>('socks5-password');if(password&&document.activeElement!==password)password.value='';
 const note=$<HTMLElement>('socks5-password-state');if(note)note.textContent=socks5ProxyConfig.passwordConfigured?'已保存账户和密码；密码留空保持不变。关闭代理并保存会清除账户和密码。':'无认证可留空；关闭代理并保存会清除账户和密码。';
 updateSocks5ProxyButtons();
}) as EventListener);
document.addEventListener('msp:socks5-config-save-failed',((event:CustomEvent<{message?:string}>)=>{
 socks5ProxyProbedRevision=-1;
 const status=$<HTMLElement>('socks5-proxy-status');if(status)status.textContent=event.detail?.message??'代理设置保存失败，请重试。';
 updateSocks5ProxyButtons();
}) as EventListener);
document.addEventListener('msp:display-profile-save-failed',((event:CustomEvent)=>{
 pendingProfileId=undefined;
 selectionSaving=false;
 const message=event.detail?.message??'屏型保存失败，请重试。';
 if(route==='home')notify(message);else pendingRouteNotice=message;
 sync();
}) as EventListener);
function updateProfileUi(){
 const profile=getDisplayProfile(selectedProfileId??galleryProfileId);
 const screenReady=hasUsableScreen();
 const stateText=profile?`${profile.name} · ${profile.width}×${profile.height} · ${profile.aspectRatio===1.5?'3:2':'5:3'} · ${profile.paletteName}`:'请先在首页手动选择屏幕型号';
 const detail=profile
  ? !screenReady
    ? `${profile.name}已保存在 ESP，用于网页预览和工作模式选择；在线状态尚未读取，设备图片操作保持锁定。`
      : displayDetection.presenceMethod==='assumed-online'
      ? profile.id==='gdey075t7-gray4'
        ? `${profile.name}已保存在 ESP。固件暂按在线处理，不检测物理插拔；网页按 800×480、2bpp 四阶灰度处理。${galleryProfileUpload&&galleryProfileRefresh?'固件已开放灰阶图片上传与全刷，实物效果待验收。':'当前固件未开放该屏图片上传与刷新。'}`
        : `${profile.name}已保存在 ESP。固件暂按在线处理，不检测物理插拔；网页按 720×480 和六色格式处理，设备写入能力按固件开放项执行。`
    : profile.id==='gdey075t7-gray4'
      ? `手动选择为 7.5 英寸 GDEY075T7，网页按 800×480、2bpp 四阶灰度处理。${galleryProfileUpload&&galleryProfileRefresh?'固件已开放灰阶图片上传与全刷，实物效果待验收。':'当前固件未开放该屏图片上传与刷新。'}`
      : '手动选择为 3.7 英寸 E6，网页按 720×480 和六色格式处理。设备写入仍受连接状态和固件能力约束。'
  : displayDetection.manualSelectionSupported
    ? '屏型尚未选择。固件当前暂按在线处理，屏型选择会保存在 ESP。'
    : '当前固件没有屏型手动选择功能。';
 for(const prefix of ['gallery','upload']){
  const name=$(`${prefix}-profile-name`);if(name)name.textContent=stateText;
  const meta=$(`${prefix}-profile-detail`);if(meta)meta.textContent=profile?.id==='gdey075t7-gray4'&&screenReady&&!(galleryProfileUpload&&galleryProfileRefresh)
   ? `${detail}四阶灰度帧为 96,000 字节；当前固件未同时开放上传和全刷。`
   : `${detail}${profile&&!galleryProfileUpload?' 当前固件未开放此屏幕的图片上传。':''}`;
  const badge=$(`${prefix}-profile-badge`);if(badge)badge.textContent=!profile?'未选择':!screenReady?'ESP状态待确认':galleryProfileUpload&&galleryProfileRefresh?'已就绪':'待固件支持';
 }
 const uploadButton=page.querySelector<HTMLButtonElement>('[data-go="upload"]');if(uploadButton)uploadButton.disabled=!screenReady||!galleryProfileUpload;
}
function updateGalleryScreenStatus(){
 const status=$('gallery-screen-status');if(!status)return;
 if(!hasUsableScreen()){status.textContent='ESP 当前没有可用屏幕型号；设备画面暂不可读取。';return;}
 const summary=displaySummary(galleryView);
 const profile=getDisplayProfile(displayDetection.profile);
 const recorded=summary.status==='confirmed'?galleryView?.items.find(item=>item.id===summary.id):undefined;
 if(profile&&recorded&&recorded.profile!==profile.id){
  status.textContent=`底座记录的上次刷新图片“${summary.name}”与当前选择的${profile.name}不匹配；不代表它显示在当前屏上。`;
  return;
 }
 status.textContent=summary.status==='confirmed'?`当前屏幕图片：${summary.name}`:summary.label;
}
function updateGalleryImageCompatibility(){
 const status=$('gallery-compatibility-status');if(!status)return;
 const profile=getDisplayProfile(displayDetection.profile);
 const view=galleryView;
 if(!view||view.count===0){status.textContent='图片容量与屏型无关，所有屏型共用 20 张上限。';return;}
 if(!profile){status.textContent=`${view.count} 张图片共用 20 张上限；选择屏型后按各图片帧格式判断能否刷入。`;return;}
 const incompatible=view.items.filter(item=>item.profile!==profile.id).length;
 if(incompatible){
  status.textContent=`${view.count} 张共用图片中，${incompatible} 张格式与当前${profile.name}不匹配；禁止刷入，但仍可查看或删除。`;
 }else if(!galleryProfileRefresh){
  status.textContent=`图片格式与当前${profile.name}相符，但固件尚未开放该屏刷新；图片仍可查看或删除。`;
 }else{
  status.textContent=`${view.count} 张图片共用 20 张上限；格式与当前${profile.name}相符。`;
 }
}
document.addEventListener('msp:preview-saved',((event:CustomEvent)=>{
 const detail=event.detail;
 const frame=$('home-photo-preview') as HTMLImageElement|null;
 const summary=displaySummary(galleryView);
 const targetProfileId=pendingProfileId!==undefined?pendingProfileId:activeProfileId();
 const confirmedImage=summary.status==='confirmed'?galleryView?.items.find(item=>item.id===summary.id):undefined;
 if(detail?.png&&frame&&detail.hardwareId===galleryHardware&&detail.id===summary.id&&summary.status==='confirmed'&&
    hasUsableScreen()&&confirmedImage?.profile===targetProfileId){
  ++photoGeneration;
  frame.dataset.record=JSON.stringify([galleryHardware,galleryView,targetProfileId]);
  frame.src=detail.png;frame.hidden=false;
  const placeholder=$('photo-placeholder');if(placeholder)placeholder.hidden=true;
  return;
 }
 if(frame)delete frame.dataset.record;
 void renderHomePhoto();
}) as EventListener);
document.addEventListener('msp:preview-error',((event:CustomEvent)=>{
 const detail=event.detail,summary=displaySummary(galleryView);
 const targetProfileId=pendingProfileId!==undefined?pendingProfileId:activeProfileId();
 const confirmedImage=summary.status==='confirmed'?galleryView?.items.find(item=>item.id===summary.id):undefined;
 if(detail?.hardwareId!==galleryHardware||detail?.id!==summary.id||summary.status!=='confirmed'||
    !hasUsableScreen()||confirmedImage?.profile!==targetProfileId)return;
 ++photoGeneration;
 const placeholder=$('photo-placeholder');if(placeholder){placeholder.hidden=false;placeholder.textContent=detail.message||'无法读取设备图片预览，请重新连接后重试。';}
}) as EventListener);
function syncPicture(){
 if(route!=='picture'||!picture)return;
 for(const [id,label] of [['picture-show','show'],['picture-delete','删除']]){
  const target=label==='show'?$(`library-list`).querySelector<HTMLButtonElement>(`li[data-image-id="${picture.id}"] button[data-image-show]`):
   Array.from($('library-list').querySelectorAll<HTMLButtonElement>(`li[data-image-id="${picture.id}"] button`)).find(b=>(b.dataset.uiOriginalText??b.textContent)===label);
  const button=$(id) as HTMLButtonElement;
  if(!button)continue;
  button.disabled=!target||target.disabled;
  if(id==='picture-show')button.textContent=target?.textContent??'刷新到屏幕';
  button.onclick=()=>target?.click();
 }
}
document.addEventListener('msp:device-preview-ready',((event:CustomEvent)=>{
 if(event.detail.id!==picture?.id||route!=='picture')return;
 const frame=$('device-frame-preview') as HTMLImageElement;frame.src=event.detail.png;frame.hidden=false;
 const download=$('picture-download-preview') as HTMLAnchorElement;download.href=event.detail.png;download.hidden=false;
 $('picture-retry-preview').hidden=true;
 $('device-frame-placeholder').hidden=true;$('device-frame-status').textContent='已从设备读回并校验图片。';
}) as EventListener);
document.addEventListener('msp:device-preview-error',((event:CustomEvent)=>{
 if(event.detail.id!==picture?.id||route!=='picture')return;
 $('device-frame-placeholder').textContent='暂时无法读取图片';
 $('device-frame-status').textContent=event.detail.message;
 $('picture-retry-preview').hidden=false;
}) as EventListener);
function requestPicturePreview(){
 if(route!=='picture'||!picture)return;
 $('device-frame-placeholder').textContent='正在从设备读取并校验图片…';
 $('device-frame-placeholder').hidden=false;
 $('picture-retry-preview').hidden=true;
 $('picture-download-preview').hidden=true;
 $('device-frame-status').textContent='正在读取设备中已保存的原图。这是只读操作，不会刷新屏幕。';
 document.dispatchEvent(new CustomEvent('msp:read-device-preview',{detail:{id:picture.id}}));
}
new MutationObserver(syncPicture).observe($('library-list'),{subtree:true,childList:true,attributes:true,attributeFilter:['disabled']});
new MutationObserver(sync).observe(old,{subtree:true,childList:true,characterData:true,attributes:true,attributeFilter:['data-connected']});
// Live nodes can move out of the legacy tree; observe the actual state elements too.
for(const id of ['owner-state','dock-network','library-count','status','ble-error'])new MutationObserver(sync).observe($(id),{subtree:true,childList:true,characterData:true,attributes:true,attributeFilter:['data-connected','data-configured','data-ipv4','data-reconnectable','hidden']});
app.addEventListener('click',e=>{
 const target=(e.target as HTMLElement).closest<HTMLElement>('button,[data-go],a[href^="#"]');if(!target||target.hasAttribute('disabled'))return;
 if(target instanceof HTMLAnchorElement)return;
 if(target.dataset.addCell){const [col,row]=target.dataset.addCell.split(',').map(Number);beginAddWidget(col,row);return;}
 if(target.dataset.go){go(target.dataset.go);return;}
 if(target.dataset.mode){
  const mode=target.dataset.mode;
  if((mode!=='dashboard'&&mode!=='photos')||!displayDetection.selectedWorkModeConfirmed||!displayDetection.selectedWorkModePersistenceSupported||workModeSaving)return;
  if(mode===state.mode)return;
  openWorkModeConfirmation(mode);
  return;
 }
 if(target.dataset.widget){const selected=state.widgets.find(value=>value.id===target.dataset.widget);if(!selected)return;active=selected.id;draftWidget={...selected,dailyQuoteCustom:selected.dailyQuoteCustom?[...selected.dailyQuoteCustom]:undefined};draftAction='edit';draftFromCatalog=false;editingWidgetId=selected.id;draftPlacementNotice='';go('component');return;}
 if(target.dataset.kind){
  const preset=DASHBOARD_PRESETS.find(item=>item.kind===target.dataset.kind);if(!preset)return;
  if(preset.kind==='bambu'){
   const max=dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,preset.kind).bambuMaxPrinters;
   const count=state.widgets.filter(widget=>widget.kind===preset.kind).length;
   if(!max){notify('当前固件不支持打印机组件配置。');return;}
   if(count>=max){notify(`${preset.title}组件最多支持 ${max} 个实例。`);return;}
  }
  if(preset.kind==='gmail_unread'&&!dashboardFirmwareCompatibility(displayDetection.firmwareVersion,displayDetection.firmwareCapabilities,preset.kind).gmailConfig){notify('当前固件不支持 Gmail 组件配置。');return;}
  if(preset.kind==='clock'&&state.widgets.some(widget=>widget.kind==='clock')){notify('时间日期仅允许 1 个组件，作为设备时间基准。');return;}
  if(preset.kind==='gmail_unread'&&state.widgets.some(widget=>widget.kind==='gmail_unread')){notify('Gmail 未读数最多添加 1 个组件。');return;}
  const id=`widget-${Date.now().toString(36)}-${Math.random().toString(36).slice(2,8)}`;
  const candidate=findPresetPlacement(preset,id,pendingAddCell,id,!pendingAddCell);
  if(!candidate){notify(`没有可放置 ${preset.title}（${preset.w}×${preset.h}格）的连续空位。`);return;}
  draftWidget=candidate;draftAction='add';draftFromCatalog=true;editingWidgetId=null;active=id;draftPlacementNotice='';go('component');return;
 }
});
$('wifi-networks').addEventListener('change',()=>{if(($('wifi-networks') as HTMLSelectElement).value)go('password');});
document.addEventListener('msp:wifi-provisioning-succeeded',()=>{wifiProvisioningSucceeded=true;});
document.addEventListener('msp:wifi-provisioning-edit',()=>{wifiProvisioningSucceeded=false;});
$('back').onclick=()=>{
 if(route==='password'&&wifiProvisioningSucceeded){go('home');return;}
  const uploadReturn=sessionStorage.getItem('msp-upload-return-route');
  if(route==='upload'&&uploadReturn){go(uploadReturn);return;}
  if(route==='gallery'&&uploadReturn){sessionStorage.removeItem('msp-upload-return-route');go(uploadReturn);return;}
  go(route==='component'&&draftFromCatalog?'catalog':(({component:'dashboard',catalog:'dashboard',screensaver:'dashboard',upload:'gallery',picture:'gallery',password:'wifi',wifi:'network',transfer:'device',firmware:'device',power:'device',proxy:'device',diagnostics:'device'} as Record<string,string>)[route]||'home'));
};
function readRoute(){const previous=route;const next=(location.hash.slice(1).split('?')[0]||'home');route=Object.hasOwn(titles,next)?next:'home';if(route==='wifi'||route==='password'){if(!wifiSetupAuthorized){route='network';history.replaceState(null,'','#network');}}else wifiSetupAuthorized=false;if(previous==='upload'&&route!=='upload')sessionStorage.removeItem('msp-upload-return-route');if(route!=='password')wifiProvisioningSucceeded=false;if(route!=='component'&&draftWidget)draftWidget=null;if(!['catalog','component'].includes(route))pendingAddCell=null;if((route==='component'||route==='catalog')&&dashboardUnavailableMessage()){route='dashboard';pendingAddCell=null;history.replaceState(null,'',location.pathname+location.search+'#dashboard');}render();document.dispatchEvent(new CustomEvent('msp:route-changed',{detail:{route}}));window.scrollTo(0,0);$('page-title').focus({preventScroll:true});if(route==='picture')requestAnimationFrame(()=>requestPicturePreview());}
window.addEventListener('hashchange',readRoute);
function wireDrag(){
 const grid=$('layout-grid'),trash=$('dashboard-trash');
 type DragState={id:string;pointerId:number;startX:number;startY:number;grabCol:number;grabRow:number;moved:boolean;target:HTMLElement;ghost:SVGSVGElement|null;ghostFrame:SVGForeignObjectElement|null;preview:HTMLElement|null;previewBox:HTMLElement|null;next:Widget[]|null;overTrash:boolean};
 let drag:DragState|null=null,suppressClick=false;
 const cellSize=()=>({w:grid.clientWidth/3,h:grid.clientHeight/6});
 const computePlacement=(current:DragState,x:number,y:number)=>{
  const bounds=grid.getBoundingClientRect();
  if(x<bounds.left||x>bounds.right||y<bounds.top||y>bounds.bottom)return null;
  const cell=cellSize(),col=Math.floor((x-bounds.left)/cell.w)+1-current.grabCol,row=Math.floor((y-bounds.top)/cell.h)+1-current.grabRow;
  const next=move(state.widgets,current.id,col,row);
  return {col,row,next};
 };
 const overTrash=(x:number,y:number)=>trash.getBoundingClientRect().x<=x&&trash.getBoundingClientRect().right>=x&&trash.getBoundingClientRect().y<=y&&trash.getBoundingClientRect().bottom>=y;
 const cleanup=(current:DragState)=>{
  current.target.classList.remove('dragging');
  current.ghost?.remove();current.preview?.remove();
  trash.classList.remove('is-target');
  try{if(current.target.hasPointerCapture(current.pointerId))current.target.releasePointerCapture(current.pointerId);}catch{/* Pointer may already be released. */}
 };
 const updateTarget=(current:DragState,x:number,y:number)=>{
  current.overTrash=overTrash(x,y);
  trash.classList.toggle('is-target',current.overTrash);
  if(current.overTrash){current.next=null;if(current.preview)current.preview.hidden=true;return;}
  const placement=computePlacement(current,x,y);
  current.next=placement?.next??null;
  if(!current.preview||!current.previewBox)return;
  current.preview.hidden=!placement;
  if(!placement)return;
  const widget=state.widgets.find(w=>w.id===current.id);
  if(!widget)return;
  current.previewBox.dataset.col=String(placement.col);
  current.previewBox.dataset.row=String(placement.row);
  current.previewBox.dataset.spanCols=String(widget.w);
  current.previewBox.dataset.spanRows=String(widget.h);
  current.previewBox.classList.toggle('is-valid',!!placement.next);
  current.previewBox.classList.toggle('is-invalid',!placement.next);
  current.previewBox.dataset.label=placement.next?'可放置':'位置冲突';
 };
 grid.addEventListener('pointerdown',e=>{
  if(!e.isPrimary||e.button!==0)return;
  const tile=(e.target as HTMLElement).closest<HTMLElement>('[data-drag]');if(!tile)return;
  const widget=state.widgets.find(value=>value.id===tile.dataset.widget);if(!widget)return;
  const rect=tile.getBoundingClientRect(),cell=cellSize();
  const grabCol=Math.max(0,Math.min(widget.w-1,Math.floor((e.clientX-rect.left)/cell.w)));
  const grabRow=Math.max(0,Math.min(widget.h-1,Math.floor((e.clientY-rect.top)/cell.h)));
  active=widget.id;
  drag={id:widget.id,pointerId:e.pointerId,startX:e.clientX,startY:e.clientY,grabCol,grabRow,moved:false,target:tile,ghost:null,ghostFrame:null,preview:null,previewBox:null,next:null,overTrash:false};
  try{tile.setPointerCapture(e.pointerId);}catch{/* Pointer capture is optional on older browsers. */}
 });
 grid.addEventListener('pointermove',e=>{
  const current=drag;if(!current||e.pointerId!==current.pointerId)return;
  if(!current.moved&&Math.hypot(e.clientX-current.startX,e.clientY-current.startY)<7)return;
  if(!current.moved){
   current.moved=true;current.target.classList.add('dragging');
   const svgNamespace='http://www.w3.org/2000/svg';
   current.ghost=document.createElementNS(svgNamespace,'svg');
   current.ghost.classList.add('tile-drag-overlay');
   current.ghost.setAttribute('aria-hidden','true');current.ghost.setAttribute('focusable','false');
   current.ghostFrame=document.createElementNS(svgNamespace,'foreignObject');
   const rect=current.target.getBoundingClientRect();
   current.ghostFrame.setAttribute('x',String(rect.left));current.ghostFrame.setAttribute('y',String(rect.top));
   current.ghostFrame.setAttribute('width',String(rect.width));current.ghostFrame.setAttribute('height',String(rect.height));
   const ghostContent=document.createElement('div');
   ghostContent.className=`${current.target.className} tile-drag-ghost`;
   ghostContent.classList.remove('dragging','selected');ghostContent.innerHTML=current.target.innerHTML;
   current.ghostFrame.append(ghostContent);current.ghost.append(current.ghostFrame);
   document.body.append(current.ghost);
   current.preview=document.createElement('div');current.preview.className='dashboard-drop-layer';current.preview.hidden=true;
   current.previewBox=document.createElement('div');current.previewBox.className='dashboard-drop-preview';
   current.preview.append(current.previewBox);grid.append(current.preview);
  }
  if(current.ghostFrame){
   const rect=current.target.getBoundingClientRect();
   current.ghostFrame.setAttribute('x',String(rect.left+e.clientX-current.startX));
   current.ghostFrame.setAttribute('y',String(rect.top+e.clientY-current.startY));
  }
  updateTarget(current,e.clientX,e.clientY);
 });
 grid.addEventListener('pointerup',e=>{
  const current=drag;if(!current||e.pointerId!==current.pointerId)return;
  if(current.moved)updateTarget(current,e.clientX,e.clientY);
  drag=null;cleanup(current);
  if(!current.moved)return;
  suppressClick=true;window.setTimeout(()=>suppressClick=false,150);e.preventDefault();e.stopPropagation();
  if(current.overTrash){
   const removed=state.widgets.find(item=>item.id===current.id);
   const previous=state.widgets;
   if(removed&&removeWidget(current.id)){void save().then(ok=>{if(!ok)state.widgets=previous;else notify('组件已移除，网格空间已释放。');render();});}
   else notify('该位置已经为空。');
   return;
  }
  if(current.next){const previous=state.widgets;state.widgets=current.next;void save().then(ok=>{if(!ok)state.widgets=previous;else notify('组件已放置，布局已保存。');render();});}
  else notify('此处无法放置：超出边界或与其他组件冲突。相同尺寸组件可交换。');
 },true);
 grid.addEventListener('click',e=>{if((e as MouseEvent).detail&&suppressClick){e.stopImmediatePropagation();e.preventDefault();suppressClick=false;}},true);
 grid.addEventListener('pointercancel',e=>{if(!drag||e.pointerId!==drag.pointerId)return;const current=drag;drag=null;cleanup(current);});
 window.addEventListener('keydown',e=>{if(e.key!=='Escape'||!drag)return;const current=drag;drag=null;cleanup(current);notify('拖动已取消。');});
}
titles.picture='图片详情';
document.addEventListener('msp:busy',sync);
document.addEventListener('msp:image-detail',((e:CustomEvent)=>{picture=e.detail;go('picture');}) as EventListener);
readRoute();
document.addEventListener('msp:device-authenticated',()=>{if(route==='dashboard')document.dispatchEvent(new Event('msp:dashboard-render-state-read'));});

