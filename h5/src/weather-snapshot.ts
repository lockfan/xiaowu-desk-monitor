import {parseAiUsageItem} from './ai-usage-data.mjs';
export type WeatherForecastSnapshot = {
  time: string;
  temperature: string;
  icon: string;
};

export type WeatherInstanceSnapshot = {
  id: string;
  city: string;
  temperatureUnit?: 'c' | 'f';
  hasData: boolean;
  refreshing: boolean;
  lastError: string;
  fetchedAtUtc: number;
  temperature: string;
  condition: string;
  icon: string;
  humidity: string;
  windScale: string;
  aqi: string;
  aqiCategory: string;
  aqiStandard: string;
  forecast: WeatherForecastSnapshot[];
};

export type ClockInstanceSnapshot = {
  id: string;
  timeZone: string;
  language: number;
  hasData: boolean;
  stale: boolean;
  dataRevision: number;
  time: string;
  date: string;
  unixSeconds: number;
  synchronized: boolean;
};

export type BambuPrinterSnapshot = {
  id: string;
  name: string;
  configured: boolean;
  connected: boolean;
  hasData: boolean;
  stale: boolean;
  dataRevision: number;
  stateKnown: boolean;
  running: boolean;
  metricsKnown: boolean;
  percent: number | null;
  currentLayer: number | null;
  totalLayers: number | null;
  remainingMinutes: number | null;
  lastTerminalEventKnown: boolean;
  lastTerminalEventAgeSeconds: number;
  bedTemperatureC: number | null;
};

export type CountdownInstanceSnapshot={
  id:string;name:string;date:string;startDate:string;repeat:boolean;mode:'down'|'up';presetId:string;icon:string;
  valid:boolean;synchronized:boolean;reverse:boolean;today:boolean;cumulative:boolean;milestone:boolean;
  days:number;progressPercent:number;years:number;months:number;daysRemainder:number;
  todayDate:string;dateLabel:string;prefix:string;number:string;unit:string;side:string;footerLeft:string;footerRight:string;
  stale:boolean;dataRevision:number;
};

export type DailyQuoteInstanceSnapshot={
  id:string;mode:'auto'|'custom';language:'zh'|'en';valid:boolean;synchronized:boolean;stale:boolean;
  date:string;text:string;author:string;catalogIndex:number;dataRevision:number;
};
export type AgendaSnapshotItem={
  id:string;title:string;dueDate:string;dueTime:string;completed:boolean;overdue:boolean;
  priority:'normal'|'high';completedAtUtc:number;
};
export type AgendaTodaySnapshot={
  id:string;status:'ready'|'waiting';source:'manual_http'|'todoist'|'dida365';privacy:boolean;
  language:'default'|'zh'|'en';synchronized:boolean;stale:boolean;truncated:boolean;lastError:string;dataRevision:number;date:string;
  totalCount:number;completedCount:number;pendingCount:number;overdueCount:number;items:AgendaSnapshotItem[];
};
export type GmailUnreadSnapshot={
  id:string;status:'ready'|'waiting';unreadCount:number|null;stale:boolean;lastError:string;fetchedAtUtc:number;
};
export type LunarAlmanacHourSnapshot={branch:string;deity:string;category:string;luck:string};
export type LunarAlmanacSnapshot={
  status:'ready'|'clock-unsynchronized'|'clock-unavailable'|'out-of-range'|'table-error';
  synchronized:boolean;available:boolean;unixSeconds:number;solarDate:string;lunarMonth:number;lunarDay:number;
  yearGanZhi:string;zodiac:string;monthGanZhi:string;dayGanZhi:string;
  dayDeity:{name:string;category:string;luck:string};festivals:string[];solarTerms:string[];yi:string[];ji:string[];
  hours:LunarAlmanacHourSnapshot[];receivedAtMonotonicMs?:number;
};

export interface AiUsageSnapshot {
  id:string; provider:'codex'|'claude'; language:number; hasData:boolean; stale:boolean; lastError:string; fetchedAtUtc:number;
  five_hour:{used_percent:number;reset_at:number|null}|null; seven_day:{used_percent:number;reset_at:number|null}|null;
}
export type ComponentSnapshot = {
  weather: WeatherInstanceSnapshot[];
  clock: ClockInstanceSnapshot[];
  countdown?:CountdownInstanceSnapshot[];
  printers?: BambuPrinterSnapshot[];
  printer?: BambuPrinterSnapshot;
  errors?: string[];
  aiUsage?:AiUsageSnapshot[];
  dailyQuotes?:DailyQuoteInstanceSnapshot[];
  agenda?:AgendaTodaySnapshot[];
  gmail?:GmailUnreadSnapshot[];
  lunarAlmanac?:LunarAlmanacSnapshot;
};

const aiSnapshots = new Map<string,AiUsageSnapshot>();
export function getAiUsageSnapshot(id:string){return aiSnapshots.get(id);}
const snapshots = new Map<string, WeatherInstanceSnapshot>();
const clockSnapshots = new Map<string, ClockInstanceSnapshot>();
const printerSnapshots = new Map<string, BambuPrinterSnapshot>();
const countdownSnapshots=new Map<string,CountdownInstanceSnapshot>();
const dailyQuoteSnapshots=new Map<string,DailyQuoteInstanceSnapshot>();
let agendaTodaySnapshot:AgendaTodaySnapshot|undefined;
const gmailUnreadSnapshots=new Map<string,GmailUnreadSnapshot>();
let lunarAlmanacSnapshot:LunarAlmanacSnapshot|undefined;
export function getDailyQuoteSnapshot(id:string){return dailyQuoteSnapshots.get(id);}
export function getAgendaTodaySnapshot(){return agendaTodaySnapshot;}
export function getGmailUnreadSnapshot(id:string){return gmailUnreadSnapshots.get(id);}
export function getLunarAlmanacSnapshot(){return lunarAlmanacSnapshot;}
export function hasPendingGmailUnreadSnapshot(){
  for(const snapshot of gmailUnreadSnapshots.values())
    if(snapshot.status==='waiting'&&(!snapshot.lastError||snapshot.lastError==='updating'))return true;
  return false;
}

export function hasPendingDailyQuoteSnapshot(){
  if(componentSnapshotErrors.includes('daily_quote'))return true;
  for(const snapshot of dailyQuoteSnapshots.values())
    if(!snapshot.valid||!snapshot.synchronized||snapshot.stale)return true;
  return false;
}
let lastPublished = '';
let componentSnapshotErrors:string[]=[];
export type WeatherSnapshotReadState = 'idle' | 'loading' | 'ready' | 'error' | 'unsupported';
let readState: WeatherSnapshotReadState = 'idle';

function boundedString(value: unknown, maxBytes: number): value is string {
  return typeof value === 'string' && new TextEncoder().encode(value).byteLength <= maxBytes;
}

export function parseWeatherSnapshotResponse(value: unknown): WeatherInstanceSnapshot[] {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new Error('WEATHER_SNAPSHOT_INVALID');
  const response = value as {ok?: unknown; weather?: unknown};
  if (response.ok !== true || !Array.isArray(response.weather) || response.weather.length > 18) {
    throw new Error('WEATHER_SNAPSHOT_INVALID');
  }
  const result: WeatherInstanceSnapshot[] = [];
  const ids = new Set<string>();
  for (const raw of response.weather) {
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) throw new Error('WEATHER_SNAPSHOT_INVALID');
    const item = raw as Record<string, unknown>;
    if (typeof item.id !== 'string' || !/^[A-Za-z0-9_-]{1,64}$/.test(item.id) || ids.has(item.id) ||
        !boundedString(item.city, 240) || typeof item.hasData !== 'boolean' || typeof item.refreshing !== 'boolean' ||
        (item.temperatureUnit !== undefined && item.temperatureUnit !== 'c' && item.temperatureUnit !== 'f') ||
        !boundedString(item.lastError, 120) || !Number.isSafeInteger(item.fetchedAtUtc) || Number(item.fetchedAtUtc) < 0 ||
        !boundedString(item.temperature, 24) || !boundedString(item.condition, 96) || !boundedString(item.icon, 12) ||
        !boundedString(item.humidity, 24) || !boundedString(item.windScale, 24) || !boundedString(item.aqi, 24) ||
        !boundedString(item.aqiCategory, 72) || !boundedString(item.aqiStandard, 48) ||
        !Array.isArray(item.forecast) || item.forecast.length > 4) throw new Error('WEATHER_SNAPSHOT_INVALID');
    const forecast: WeatherForecastSnapshot[] = item.forecast.map(hour => {
      if (!hour || typeof hour !== 'object' || Array.isArray(hour)) throw new Error('WEATHER_SNAPSHOT_INVALID');
      const entry = hour as Record<string, unknown>;
      if (!boundedString(entry.time, 16) || !boundedString(entry.temperature, 24) || !boundedString(entry.icon, 12)) {
        throw new Error('WEATHER_SNAPSHOT_INVALID');
      }
      return {time: entry.time, temperature: entry.temperature, icon: entry.icon};
    });
    ids.add(item.id);
    result.push({
      id: item.id,
      city: item.city,
      temperatureUnit: item.temperatureUnit === 'f' ? 'f' : item.temperatureUnit === 'c' ? 'c' : undefined,
      hasData: item.hasData,
      refreshing: item.refreshing,
      lastError: item.lastError,
      fetchedAtUtc: Number(item.fetchedAtUtc),
      temperature: item.temperature,
      condition: item.condition,
      icon: item.icon,
      humidity: item.humidity,
      windScale: item.windScale,
      aqi: item.aqi,
      aqiCategory: item.aqiCategory,
      aqiStandard: item.aqiStandard,
      forecast,
    });
  }
  return result;
}

export function parseComponentSnapshotResponse(value: unknown): ComponentSnapshot {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new Error('COMPONENT_SNAPSHOT_INVALID');
  const response = value as Record<string, unknown>;
  if (response.ok !== true) throw new Error('COMPONENT_SNAPSHOT_INVALID');
  const errors=new Set<string>();
  const weather:WeatherInstanceSnapshot[]=[];
  const weatherIds=new Set<string>();
  if(!Array.isArray(response.weather)||response.weather.length>18) errors.add('weather');
  else for(const raw of response.weather){
    try{
      const item=parseWeatherSnapshotResponse({ok:true,weather:[raw]})[0];
      if(!item||weatherIds.has(item.id))throw new Error('WEATHER_SNAPSHOT_INVALID');
      weatherIds.add(item.id);weather.push(item);
    }catch{errors.add('weather');}
  }
  const clock: ClockInstanceSnapshot[] = [];
  const clockIds=new Set<string>();
  if(!Array.isArray(response.clock)||response.clock.length>18) errors.add('clock');
  else for(const raw of response.clock){
    try{
      if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
      const item=raw as Record<string,unknown>;
      if(typeof item.id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(item.id)||clockIds.has(item.id)||
         !boundedString(item.timeZone,80)||!Number.isInteger(item.language)||Number(item.language)<0||Number(item.language)>2||
         typeof item.hasData!=='boolean'||typeof item.stale!=='boolean'||!Number.isSafeInteger(item.dataRevision)||
         !boundedString(item.time,5)||(item.time!==''&&!/^\d{2}:\d{2}$/.test(item.time))||
         (item.hasData&&item.time==='')||!boundedString(item.date,63)||(item.hasData&&item.date==='')||
         !Number.isSafeInteger(item.unixSeconds)||Number(item.unixSeconds)<0||typeof item.synchronized!=='boolean')throw new Error();
      clockIds.add(item.id);
      clock.push({id:item.id,timeZone:item.timeZone,language:Number(item.language),hasData:item.hasData,
        stale:item.stale,dataRevision:Number(item.dataRevision),time:item.time,date:item.date,
        unixSeconds:Number(item.unixSeconds),synchronized:item.synchronized});
    }catch{errors.add('clock');}
  }
  const parsePrinter = (value:unknown, fallbackId='legacy-printer'):BambuPrinterSnapshot => {
    if (!value || typeof value !== 'object' || Array.isArray(value)) throw new Error('COMPONENT_SNAPSHOT_INVALID');
    const raw = value as Record<string, unknown>;
    const id=raw.id??fallbackId,name=raw.name??'';
    const nullableNumber = (fieldName:string, maximum:number) => {
      const field = raw[fieldName];
      if (field === null) return null;
      if (!Number.isSafeInteger(field) || Number(field) < 0 || Number(field) > maximum) throw new Error('COMPONENT_SNAPSHOT_INVALID');
      return Number(field);
    };
    if (typeof id !== 'string' || !/^[A-Za-z0-9_-]{1,64}$/.test(id) || !boundedString(name, 64) ||
        typeof raw.configured !== 'boolean' || typeof raw.connected !== 'boolean' ||
        typeof raw.hasData !== 'boolean' || typeof raw.stale !== 'boolean' ||
        !Number.isSafeInteger(raw.dataRevision) || typeof raw.stateKnown !== 'boolean' ||
        typeof raw.running !== 'boolean' || typeof raw.metricsKnown !== 'boolean' ||
        typeof raw.lastTerminalEventKnown !== 'boolean' || !Number.isSafeInteger(raw.lastTerminalEventAgeSeconds) ||
        Number(raw.lastTerminalEventAgeSeconds) < 0 || Number(raw.lastTerminalEventAgeSeconds) > 0xffffffff ||
        raw.bedTemperatureC !== null && (!Number.isFinite(raw.bedTemperatureC) || Number(raw.bedTemperatureC) < 0 || Number(raw.bedTemperatureC) > 150)) {
      throw new Error('COMPONENT_SNAPSHOT_INVALID');
    }
    return {id,name,configured:raw.configured,connected:raw.connected,hasData:raw.hasData,
      stale:raw.stale,dataRevision:Number(raw.dataRevision),stateKnown:raw.stateKnown,running:raw.running,
      metricsKnown:raw.metricsKnown,percent:nullableNumber('percent',100),currentLayer:nullableNumber('currentLayer',9999),
      totalLayers:nullableNumber('totalLayers',9999),remainingMinutes:nullableNumber('remainingMinutes',10080),
      lastTerminalEventKnown:raw.lastTerminalEventKnown,lastTerminalEventAgeSeconds:Number(raw.lastTerminalEventAgeSeconds),
      bedTemperatureC:raw.bedTemperatureC===null?null:Number(raw.bedTemperatureC)};
  };
  const printers:BambuPrinterSnapshot[]=[];
  const printerIds=new Set<string>();
  const addPrinter=(raw:unknown,fallbackId:string)=>{
    try{
      const printer=parsePrinter(raw,fallbackId);
      if(printerIds.has(printer.id))throw new Error('COMPONENT_SNAPSHOT_INVALID');
      printerIds.add(printer.id);printers.push(printer);
    }catch{errors.add('printers');}
  };
  if(Array.isArray(response.printers)){
    if(response.printers.length>9)errors.add('printers');
    else response.printers.forEach((raw,index)=>addPrinter(raw,`printer-${index+1}`));
  }else if(response.printers===undefined&&response.printer!==undefined)addPrinter(response.printer,'legacy-printer');
  else errors.add('printers');
  const countdown:CountdownInstanceSnapshot[]=[];
  const countdownIds=new Set<string>();
  if(response.countdown!==undefined&&(!Array.isArray(response.countdown)||response.countdown.length>18))errors.add('countdown');
  else for(const raw of Array.isArray(response.countdown)?response.countdown:[]){
    try{
      if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
      const item=raw as Record<string,unknown>;
      const mode=item.mode;
      if(typeof item.id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(item.id)||countdownIds.has(item.id)||
         !boundedString(item.name,48)||!boundedString(item.date,10)||!boundedString(item.startDate,10)||
         typeof item.repeat!=='boolean'||(mode!=='down'&&mode!=='up')||!boundedString(item.presetId,23)||!boundedString(item.icon,15)||
         typeof item.valid!=='boolean'||typeof item.synchronized!=='boolean'||typeof item.reverse!=='boolean'||
         typeof item.today!=='boolean'||typeof item.cumulative!=='boolean'||typeof item.milestone!=='boolean'||
         !Number.isSafeInteger(item.days)||!Number.isInteger(item.progressPercent)||Number(item.progressPercent)<0||Number(item.progressPercent)>100||
         !Number.isInteger(item.years)||Number(item.years)<0||!Number.isInteger(item.months)||Number(item.months)<0||Number(item.months)>11||
         !Number.isInteger(item.daysRemainder)||Number(item.daysRemainder)<0||Number(item.daysRemainder)>31||
         !boundedString(item.todayDate,10)||!boundedString(item.dateLabel,10)||!boundedString(item.prefix,7)||
         !boundedString(item.number,15)||!boundedString(item.unit,7)||!boundedString(item.side,31)||
         !boundedString(item.footerLeft,39)||!boundedString(item.footerRight,31)||typeof item.stale!=='boolean'||
         !Number.isSafeInteger(item.dataRevision)||Number(item.dataRevision)<0)throw new Error();
      countdownIds.add(item.id);
      countdown.push({id:item.id,name:item.name,date:item.date,startDate:item.startDate,repeat:item.repeat,mode,presetId:item.presetId,icon:item.icon,
        valid:item.valid,synchronized:item.synchronized,reverse:item.reverse,today:item.today,cumulative:item.cumulative,milestone:item.milestone,
        days:Number(item.days),progressPercent:Number(item.progressPercent),years:Number(item.years),months:Number(item.months),daysRemainder:Number(item.daysRemainder),
        todayDate:item.todayDate,dateLabel:item.dateLabel,prefix:item.prefix,number:item.number,unit:item.unit,side:item.side,footerLeft:item.footerLeft,footerRight:item.footerRight,
        stale:item.stale,dataRevision:Number(item.dataRevision)});
    }catch{errors.add('countdown');}
  }
  const aiUsage:AiUsageSnapshot[]=[];const aiIds=new Set<string>();
  if(response.aiUsageError===true)errors.add('ai_usage');
  if(response.aiUsage!==undefined){
    if(!Array.isArray(response.aiUsage)||response.aiUsage.length>9)errors.add('ai_usage');
    else for(const value of response.aiUsage){try{const item=parseAiUsageItem(value);if(aiIds.has(item.id))throw Error('duplicate');aiIds.add(item.id);aiUsage.push(item);}catch{errors.add('ai_usage');}}
  }
  const dailyQuotes:DailyQuoteInstanceSnapshot[]=[];const dailyQuoteIds=new Set<string>();
  if(response.dailyQuoteError===true)errors.add('daily_quote');
  if(response.dailyQuotes!==undefined){
    if(!Array.isArray(response.dailyQuotes)||response.dailyQuotes.length>1)errors.add('daily_quote');
    else for(const raw of response.dailyQuotes){
      try{
        if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
        const item=raw as Record<string,unknown>;
        if(typeof item.id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(item.id)||dailyQuoteIds.has(item.id)||
           !['auto','custom'].includes(String(item.mode))||!['zh','en'].includes(String(item.language))||
           typeof item.valid!=='boolean'||typeof item.synchronized!=='boolean'||typeof item.stale!=='boolean'||
           !boundedString(item.date,10)||(item.date!==''&&!/^\d{4}-\d{2}-\d{2}$/.test(item.date))||
           !boundedString(item.text,320)||!boundedString(item.author,64)||
           !Number.isInteger(item.catalogIndex)||Number(item.catalogIndex)<0||Number(item.catalogIndex)>0xffff||
           !Number.isSafeInteger(item.dataRevision)||Number(item.dataRevision)<0||
           (item.valid&&(!item.date||!item.text)))throw new Error();
        dailyQuoteIds.add(item.id);
        dailyQuotes.push({id:item.id,mode:item.mode as 'auto'|'custom',language:item.language as 'zh'|'en',
          valid:item.valid,synchronized:item.synchronized,stale:item.stale,date:item.date,text:item.text,
          author:item.author,catalogIndex:Number(item.catalogIndex),dataRevision:Number(item.dataRevision)});
      }catch{errors.add('daily_quote');}
    }
  }
  const agenda:AgendaTodaySnapshot[]=[];
  if(response.agendaError===true)errors.add('agenda');
  if(response.agenda!==undefined){
    if(!Array.isArray(response.agenda)||response.agenda.length>1)errors.add('agenda');
    else for(const raw of response.agenda){
      try{
        if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
        const item=raw as Record<string,unknown>;
        const truncated=item.truncated===true;
        const lastError=item.lastError===undefined?'':item.lastError;
        if(item.id!=='agenda_today'||(item.status!=='ready'&&item.status!=='waiting')||
           !['manual_http','todoist','dida365'].includes(String(item.source))||typeof item.privacy!=='boolean'||
           !['default','zh','en'].includes(String(item.language))||typeof item.synchronized!=='boolean'||
           typeof item.stale!=='boolean'||(item.truncated!==undefined&&typeof item.truncated!=='boolean')||!boundedString(lastError,39)||
           !Number.isSafeInteger(item.dataRevision)||Number(item.dataRevision)<0||
           !boundedString(item.date,10)||(item.date!==''&&!/^\d{4}-\d{2}-\d{2}$/.test(item.date))||
           !Number.isInteger(item.totalCount)||Number(item.totalCount)<0||Number(item.totalCount)>2000||
           !Number.isInteger(item.completedCount)||Number(item.completedCount)<0||Number(item.completedCount)>2000||
           !Number.isInteger(item.pendingCount)||Number(item.pendingCount)<0||Number(item.pendingCount)>2000||
           !Number.isInteger(item.overdueCount)||Number(item.overdueCount)<0||Number(item.overdueCount)>2000||
           !Array.isArray(item.items)||item.items.length>20||Number(item.totalCount)!==Number(item.completedCount)+Number(item.pendingCount)||
           (truncated?Number(item.totalCount)<=item.items.length:Number(item.totalCount)!==item.items.length))throw new Error();
        const tasks:AgendaSnapshotItem[]=item.items.map(rawTask=>{
          if(!rawTask||typeof rawTask!=='object'||Array.isArray(rawTask))throw new Error();
          const task=rawTask as Record<string,unknown>;
          if(typeof task.id!=='string'||!/^[A-Za-z0-9_-]{1,32}$/.test(task.id)||
             !boundedString(task.title,48)||!task.title.trim()||!boundedString(task.dueDate,10)||
             !/^\d{4}-\d{2}-\d{2}$/.test(task.dueDate)||!boundedString(task.dueTime,8)||
             !/^$|^\d{2}:\d{2}(?::\d{2})?$/.test(task.dueTime)||typeof task.completed!=='boolean'||
             typeof task.overdue!=='boolean'||!['normal','high'].includes(String(task.priority))||
             !Number.isSafeInteger(task.completedAtUtc)||Number(task.completedAtUtc)<0)throw new Error();
          return {id:task.id,title:task.title,dueDate:task.dueDate,dueTime:task.dueTime,completed:task.completed,
            overdue:task.overdue,priority:task.priority as 'normal'|'high',completedAtUtc:Number(task.completedAtUtc)};
        });
        const visibleOverdueCount=tasks.filter(task=>!task.completed&&task.overdue).length;
        // The ESP marks timed tasks overdue against its local clock after the
        // provider aggregate was calculated. For a complete list, task flags
        // are authoritative; for a truncated list, preserve the provider total
        // while accounting for any newly overdue visible rows.
        const overdueCount=truncated?Math.max(Number(item.overdueCount),visibleOverdueCount):visibleOverdueCount;
        if((!truncated&&(Number(item.completedCount)!==tasks.filter(task=>task.completed).length||
           Number(item.pendingCount)!==tasks.filter(task=>!task.completed).length))||
           tasks.filter(task=>task.completed).length>Number(item.completedCount)||
           tasks.filter(task=>!task.completed).length>Number(item.pendingCount)||
           overdueCount>Number(item.pendingCount))throw new Error();
        agenda.push({id:'agenda_today',status:item.status,source:item.source as AgendaTodaySnapshot['source'],
          privacy:item.privacy,language:item.language as AgendaTodaySnapshot['language'],synchronized:item.synchronized,
          stale:item.stale,truncated,lastError,dataRevision:Number(item.dataRevision),date:item.date,totalCount:Number(item.totalCount),
          completedCount:Number(item.completedCount),pendingCount:Number(item.pendingCount),overdueCount,items:tasks});
      }catch{errors.add('agenda');}
    }
  }
  const gmail:GmailUnreadSnapshot[]=[];const gmailIds=new Set<string>();
  if(response.gmailError===true)errors.add('gmail');
  if(response.gmail!==undefined){
    if(!Array.isArray(response.gmail)||response.gmail.length>1)errors.add('gmail');
    else for(const raw of response.gmail){
      try{
        if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
        const item=raw as Record<string,unknown>;
        const unreadCount=item.unreadCount===null?null:item.unreadCount;
        if(typeof item.id!=='string'||!/^[A-Za-z0-9_-]{1,32}$/.test(item.id)||gmailIds.has(item.id)||
           (item.status!=='ready'&&item.status!=='waiting')||
           (unreadCount!==null&&(!Number.isSafeInteger(unreadCount)||Number(unreadCount)<0||Number(unreadCount)>0xffffffff))||
           typeof item.stale!=='boolean'||!boundedString(item.lastError,39)||
           !Number.isSafeInteger(item.fetchedAtUtc)||Number(item.fetchedAtUtc)<0||
           (item.status==='ready'&&unreadCount===null)||(item.status==='waiting'&&unreadCount!==null))throw new Error();
        gmailIds.add(item.id);
        gmail.push({id:item.id,status:item.status,unreadCount:unreadCount===null?null:Number(unreadCount),
          stale:item.stale,lastError:item.lastError,fetchedAtUtc:Number(item.fetchedAtUtc)});
      }catch{errors.add('gmail');}
    }
  }
  let lunarAlmanac:LunarAlmanacSnapshot|undefined;
  if(response.lunarAlmanacError===true)errors.add('lunar_almanac');
  if(response.lunarAlmanac!==undefined){
    try{
      const raw=response.lunarAlmanac;
      if(!raw||typeof raw!=='object'||Array.isArray(raw))throw new Error();
      const item=raw as Record<string,unknown>;
      const status=item.status;
      const validStatuses=['ready','clock-unsynchronized','clock-unavailable','out-of-range','table-error'];
      const date=item.solarDate;
      const branches=['子','丑','寅','卯','辰','巳','午','未','申','酉','戌','亥'];
      const textList=(value:unknown):string[]=>{
        if(!Array.isArray(value)||value.length>32||value.some(entry=>!boundedString(entry,64)))throw new Error();
        return value as string[];
      };
      const deityValue=item.dayDeity;
      if(!validStatuses.includes(String(status))||typeof item.synchronized!=='boolean'||typeof item.available!=='boolean'||
         !Number.isSafeInteger(item.unixSeconds)||Number(item.unixSeconds)<0||!boundedString(date,10)||
         (date!==''&&!/^\d{4}-\d{2}-\d{2}$/.test(date))||!Number.isInteger(item.lunarMonth)||Number(item.lunarMonth)<-12||Number(item.lunarMonth)>12||
         !Number.isInteger(item.lunarDay)||Number(item.lunarDay)<0||Number(item.lunarDay)>30||
         !boundedString(item.yearGanZhi,64)||!boundedString(item.zodiac,64)||!boundedString(item.monthGanZhi,64)||!boundedString(item.dayGanZhi,64)||
         !deityValue||typeof deityValue!=='object'||Array.isArray(deityValue)||!Array.isArray(item.hours)||item.hours.length>12)throw new Error();
      const deity=deityValue as Record<string,unknown>;
      if(!boundedString(deity.name,64)||!boundedString(deity.category,64)||!boundedString(deity.luck,64))throw new Error();
      const hours:LunarAlmanacHourSnapshot[]=[];
      for(let index=0;index<item.hours.length;index++){
        const value=item.hours[index];
        if(!value||typeof value!=='object'||Array.isArray(value))throw new Error();
        const hour=value as Record<string,unknown>;
        if(hour.branch!==branches[index]||!boundedString(hour.deity,64)||!boundedString(hour.category,64)||!boundedString(hour.luck,64))throw new Error();
        hours.push({branch:hour.branch,deity:hour.deity,category:hour.category,luck:hour.luck});
      }
      const available=item.available===true;
      if(available!==(status==='ready')||available&&(!item.synchronized||!date||!Number(item.unixSeconds)||
         !Number(item.lunarMonth)||Number(item.lunarDay)<1||!item.yearGanZhi||!item.zodiac||!item.monthGanZhi||!item.dayGanZhi||
         !deity.name||!deity.category||!deity.luck||hours.length!==12))throw new Error();
      lunarAlmanac={status:status as LunarAlmanacSnapshot['status'],synchronized:item.synchronized,available,
        unixSeconds:Number(item.unixSeconds),solarDate:date,lunarMonth:Number(item.lunarMonth),lunarDay:Number(item.lunarDay),
        yearGanZhi:item.yearGanZhi,zodiac:item.zodiac,monthGanZhi:item.monthGanZhi,dayGanZhi:item.dayGanZhi,
        dayDeity:{name:deity.name,category:deity.category,luck:deity.luck},festivals:textList(item.festivals),
        solarTerms:textList(item.solarTerms),yi:textList(item.yi),ji:textList(item.ji),hours};
    }catch{errors.add('lunar_almanac');}
  }
  return {weather,clock,countdown,printers,printer:printers[0],aiUsage,dailyQuotes,agenda,gmail,lunarAlmanac,errors:[...errors]};
}

export function publishComponentSnapshot(next: ComponentSnapshot): void {
  const signature = JSON.stringify(next);
  const changed = signature !== lastPublished;
  const nextReadState:WeatherSnapshotReadState=next.errors?.includes('weather')?'error':'ready';
  if (!changed && readState === nextReadState) return;
  lastPublished = signature;
  componentSnapshotErrors=next.errors??[];
  aiSnapshots.clear();
  for(const item of next.aiUsage??[])aiSnapshots.set(item.id,item);
  snapshots.clear();
  for (const item of next.weather) snapshots.set(item.id, item);
  clockSnapshots.clear();
  for (const item of next.clock) clockSnapshots.set(item.id, item);
  countdownSnapshots.clear();
  for(const item of next.countdown??[])countdownSnapshots.set(item.id,item);
  dailyQuoteSnapshots.clear();
  for(const item of next.dailyQuotes??[])dailyQuoteSnapshots.set(item.id,item);
  agendaTodaySnapshot=next.agenda?.[0];
  gmailUnreadSnapshots.clear();
  for(const item of next.gmail??[])gmailUnreadSnapshots.set(item.id,item);
  lunarAlmanacSnapshot=next.lunarAlmanac?{...next.lunarAlmanac,
    receivedAtMonotonicMs:globalThis.performance?.now?.()??Date.now()}:undefined;
  printerSnapshots.clear();
  for (const item of next.printers??(next.printer?[next.printer]:[])) printerSnapshots.set(item.id,item);
  readState = nextReadState;
  document.dispatchEvent(new Event('msp:component-snapshot-updated'));
  document.dispatchEvent(new Event('msp:weather-snapshot-updated'));
}

export function publishWeatherSnapshots(next: WeatherInstanceSnapshot[]): void {
  publishComponentSnapshot({weather:next,clock:[]});
}

export function clearWeatherSnapshots(): void {
  lastPublished = '';
  const hadSnapshots=aiSnapshots.size>0||snapshots.size>0||clockSnapshots.size>0||printerSnapshots.size>0||countdownSnapshots.size>0||dailyQuoteSnapshots.size>0||gmailUnreadSnapshots.size>0||!!agendaTodaySnapshot||!!lunarAlmanacSnapshot;
  const hadErrors=componentSnapshotErrors.length>0;
  componentSnapshotErrors=[];
  if (!hadSnapshots&&!hadErrors) return;
  aiSnapshots.clear();
  snapshots.clear();
  clockSnapshots.clear();
  printerSnapshots.clear();
  countdownSnapshots.clear();
  dailyQuoteSnapshots.clear();
  agendaTodaySnapshot=undefined;
  gmailUnreadSnapshots.clear();
  lunarAlmanacSnapshot=undefined;
  document.dispatchEvent(new Event('msp:component-snapshot-updated'));
  document.dispatchEvent(new Event('msp:weather-snapshot-updated'));
}

export function setWeatherSnapshotReadState(next: WeatherSnapshotReadState): void {
  if (readState === next) return;
  readState = next;
  document.dispatchEvent(new Event('msp:component-snapshot-updated'));
  document.dispatchEvent(new Event('msp:weather-snapshot-updated'));
}

export function getWeatherSnapshotReadState(): WeatherSnapshotReadState {
  return readState;
}

export function getComponentSnapshotErrors():string[]{return [...componentSnapshotErrors];}

export function hasWeatherSnapshots(): boolean {
  return snapshots.size > 0 || lunarAlmanacSnapshot !== undefined;
}

export function hasRefreshingWeatherSnapshots(): boolean {
  for (const snapshot of snapshots.values()) if (snapshot.refreshing) return true;
  return false;
}

export function getWeatherSnapshot(id: string | undefined): WeatherInstanceSnapshot | undefined {
  return id ? snapshots.get(id) : undefined;
}

export function getClockSnapshot(id: string | undefined): ClockInstanceSnapshot | undefined {
  return id ? clockSnapshots.get(id) : undefined;
}

export function getCountdownSnapshot(id:string|undefined):CountdownInstanceSnapshot|undefined{return id?countdownSnapshots.get(id):undefined;}

export function getBambuPrinterSnapshot(id?:string,allowSingleFallback=false): BambuPrinterSnapshot | undefined {
  if (id) {
    const exact=printerSnapshots.get(id);
    if (exact||!allowSingleFallback||printerSnapshots.size!==1) return exact;
  }
  return printerSnapshots.size===1?[...printerSnapshots.values()][0]:undefined;
}
