import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {targetedText,targetedVectorText} from './dashboard-targeted-fonts.mjs';
const escape = value => String(value).replace(/[&<>"']/g, char => ({
  '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;',
}[char]));

const SAMPLE_WINDOWS = Object.freeze([
  { hours: 5, usedPercent: 7, resetSeconds: 3 * 60 * 60 },
  { hours: 168, usedPercent: 54, resetSeconds: 3 * 24 * 60 * 60 + 22 * 60 * 60 },
]);

const CLOCK_PIXELS = {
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
  '.':['00000000','00000000','00000000','00000000','00000000','00000000','00000000','00000000','00000000','00000000','00011000','00011000'],
  '-':['00000000','00000000','00000000','00000000','00000000','01111110','01111110','00000000','00000000','00000000','00000000','00000000'],
};
let mixedMeasureContext;
function aiTextWidth(run,size=40,weight=500){
  if(typeof document!=='undefined')mixedMeasureContext??=document.createElement('canvas').getContext('2d');
  if(mixedMeasureContext){mixedMeasureContext.font=`${weight} ${size/3}px "Noto Sans SC", system-ui, sans-serif`;mixedMeasureContext.fontKerning='none';return mixedMeasureContext.measureText(run).width*3;}
  return [...run].reduce((width,char)=>width+(/[\u3400-\u9fff]/u.test(char)?size:size*.55),0);
}
function percentagePixelMarkup(value,label,separator,field,baseline){
  const labelWidth=aiTextWidth(label)+[...label].length*.2;
  const separatorWidth=aiTextWidth(separator)+[...separator].length*8;
  let cursor=Math.ceil((40+labelWidth+separatorWidth)/3)*3;
  const glyphs=[...String(value==='--'?'--':`${value}%`)].map(char=>{
    if(char==='%'){
      const symbol=targetedText('T16B',cursor,baseline,'%',`data-render-field="${field}" data-refresh-policy="mono-dynamic"`);
      cursor+=27;
      return symbol;
    }
    const rows=CLOCK_PIXELS[char];
    if(!rows)return '';
    const x=cursor;cursor+=27;
    return rows.flatMap((row,y)=>[...row].flatMap((on,col)=>on==='1'?[`<rect x="${x+col*3}" y="${baseline-36+y*3}" width="3" height="3" shape-rendering="crispEdges"/>`]:[])).join('');
  }).join('');
  return `<g data-render-field="${field}" data-refresh-policy="mono-dynamic" fill="#111" aria-label="${escape(value==='--'?'--':`${value}%`)}">${glyphs}</g>`;
}
function resetRunWidth(run){
  if(/^\d+$/.test(run))return run.length*24+Math.max(0,run.length-1)*3;
  if(typeof document!=='undefined')mixedMeasureContext??=document.createElement('canvas').getContext('2d');
  if(mixedMeasureContext){mixedMeasureContext.font='400 10px "Noto Sans SC", system-ui, sans-serif';mixedMeasureContext.fontKerning='none';return mixedMeasureContext.measureText(run).width*3;}
  return [...run].reduce((width,char)=>width+(/[\u3400-\u9fff]/u.test(char)?30:15),0);
}
function resetLineMarkup(value,field,baseline){
  const runs=String(value).match(/[0-9]+|[^0-9]+/g)??[],gap=6;
  const total=runs.reduce((sum,run,index)=>sum+resetRunWidth(run)+(index?gap:0),0);
  let cursor=Math.max(24,760-total);
  const markup=runs.map((run,index)=>{
    if(/^\d+$/.test(run)){
      const origin=Math.round(cursor/3)*3;
      const pixels=[...run].flatMap((digit,index)=>CLOCK_PIXELS[digit].flatMap((row,y)=>[...row].flatMap((on,x)=>on==='1'?[`<rect x="${origin+index*27+x*3}" y="${baseline-30+y*3}" width="3" height="3" shape-rendering="crispEdges"/>`]:[])));
      cursor+=run.length*24+Math.max(0,run.length-1)*3+(index<runs.length-1?gap:0);
      return `<g aria-hidden="true">${pixels.join('')}</g>`;
    }
    const width=resetRunWidth(run),text=`<text x="${cursor}" y="${baseline}" text-anchor="start" font-size="30" font-weight="400" fill="#444">${escape(run)}</text>`;
    cursor+=width+(index<runs.length-1?gap:0);
    return text;
  }).join('');
  return `<g data-render-field="${field}" data-refresh-policy="mono-dynamic" x="760" y="${baseline}" text-anchor="end" fill="#111">${markup}</g>`;
}

/** @param {{provider?:string,sample?:boolean,language?:string,snapshot?:import('./weather-snapshot').AiUsageSnapshot,now?:number}} [options] */
export function aiUsageWidgetSvg({ provider = 'claude', sample = false, language = 'zh', snapshot = undefined, now = Date.now()/1000 } = {}) {
  const safeProvider = provider === 'codex' ? 'codex' : 'claude';
  const english = language === 'en';
  const providerTitle = safeProvider === 'codex' ? 'ChatGPT Codex' : 'Claude';
  const usageTitle = english ? 'AI USAGE' : 'AI 使用量';
  const title = `${providerTitle} ${usageTitle}`;
  // Compact monochrome mark and one-line heading follow the Bambu tile's
  // logo/title alignment without borrowing its vendor mark.
  const logo = `<g data-render-field="ai-usage.logo" data-refresh-policy="mono-static" transform="translate(40 42)" fill="#111"><path d="M0 0h11v11H0zm15 0h11v11H15zM0 15h11v11H0zm15 0h11v11H15z"/></g>`;
  const titleMarkup = `${logo}<text data-render-policy="vector-text" data-render-field="ai-usage.title" x="82" y="76" font-size="52" font-weight="700" letter-spacing="0.5">${providerTitle}</text>${targetedVectorText('T16B',760,75,usageTitle,'text-anchor="end" data-render-field="ai-usage.caption"')}`;
  const showSample = sample && safeProvider === 'claude';
  const matchingSnapshot = snapshot?.provider === safeProvider ? snapshot : undefined;
  const hasData = matchingSnapshot?.hasData === true;
  const noWindows = matchingSnapshot?.fetchedAtUtc > 0 && !matchingSnapshot.five_hour && !matchingSnapshot.seven_day;
  const resetText = timestamp => {
    if(timestamp===null)return english?'Reset unknown':'重置时间未知';
    const minutes=Math.max(0,Math.ceil((timestamp-now)/60)), rawDays=Math.floor(minutes/1440), days=Math.min(rawDays,999), hours=Math.floor(minutes%1440/60);
    if(!minutes)return english?'Reset due':'等待重置';
    const duration=rawDays>999?(english?'999d+':'999天+'):
      days?(english?`${days}d ${hours}h`:`${days}天${hours}小时`):(english?`${hours}h ${minutes%60}m`:`${hours}小时${minutes%60 ? `${minutes%60}分` : ''}`);
    return english?`Resets in ${duration}`:`${duration}后重置`;
  };
  const windows = SAMPLE_WINDOWS.map((window,index) => {
    const data=hasData?matchingSnapshot[index===0?'five_hour':'seven_day']:null;
    return ({
    ...window,
    percent: data ? 100 - data.used_percent : showSample ? 100 - window.usedPercent : null,
    label: english ? (window.hours === 5 ? '5H REM' : '7D REM') : (window.hours === 5 ? '5 小时剩余' : '7 天剩余'),
    reset: data ? resetText(data.reset_at) : showSample
      ? (english
        ? (window.hours === 5 ? 'Resets in 3h 0m' : 'Resets in 3d 22h')
        : (window.hours === 5 ? '3 小时后重置' : '3 天 22 小时后重置'))
      : hasData||noWindows ? (english?'Not reported':'未提供此窗口') : (english ? 'Waiting for device data' : '等待设备数据'),
  });});
  const bindings={
    'ai-usage.logo':renderFieldBinding('ai-usage.layout-constants',[],'usage-mark-v1'),
    'ai-usage.title':renderFieldBinding('ai-usage.render-input',['provider'],providerTitle),
    'ai-usage.caption':renderFieldBinding('ai-usage.render-input',['language'],usageTitle),
  };
  for(const [index,window] of windows.entries()){
    const dependency=index===0?'five_hour':'seven_day';
    bindings[`ai-usage.${window.hours}h.label`]=renderFieldBinding('ai-usage.render-input',['language'],window.label);
    bindings[`ai-usage.${window.hours}h.separator`]=renderFieldBinding('ai-usage.render-input',['language'],english?' · ':'：');
    bindings[`ai-usage.${window.hours}h.percent`]=renderFieldBinding(showSample?'sample':'ai-usage.snapshot',[dependency+'.used_percent','provider','hasData'],window.percent,window.percent!==null,!!matchingSnapshot?.stale);
    bindings[`ai-usage.${window.hours}h.reset`]=renderFieldBinding(showSample?'sample':'ai-usage.snapshot',[dependency+'.reset_at','provider','hasData','now'],window.reset,window.percent!==null,!!matchingSnapshot?.stale);
  }
  const rows = windows.map((window, index) => {
    const labelY = index === 0 ? 180 : 330;
    const barY = labelY + 22;
    const fillWidth = window.percent === null ? 0 : Math.round(716 * window.percent / 100);
    const value = window.percent === null ? '--' : `${Number.isInteger(window.percent) ? window.percent : window.percent.toFixed(1)}`;
    const separator=english?' · ':'：';
    const resetY = labelY;
    const percentField=`ai-usage.${window.hours}h.percent`;
    return `<g fill="#111"><text x="40" y="${labelY}" font-size="40" font-weight="500" letter-spacing="0.2"><tspan data-render-policy="vector-text" data-render-field="ai-usage.${window.hours}h.label">${escape(window.label)}</tspan><tspan data-render-field="ai-usage.${window.hours}h.separator" data-refresh-policy="mono-static" letter-spacing="8">${separator}</tspan></text>${percentagePixelMarkup(value,window.label,separator,percentField,labelY)}${resetLineMarkup(window.reset,`ai-usage.${window.hours}h.reset`,resetY)}<g data-render-field="${percentField}" data-refresh-policy="mono-dynamic"><rect x="40" y="${barY}" width="720" height="40" fill="#fff" stroke="#111" stroke-width="3"/><rect x="42" y="${barY + 2}" width="${fillWidth}" height="36" fill="#111"/></g></g>`;
  }).join('');
  const state=hasData?(matchingSnapshot.lastError?(english?'UPDATE FAILED · PREVIOUS DATA':'更新失败 · 保留上次数据'):matchingSnapshot.stale?(english?'CACHED DATA':'缓存数据'):''):(matchingSnapshot?.lastError?(english?'FETCH FAILED':'获取失败'):noWindows?(english?'NO QUOTA WINDOWS':'未提供额度窗口'):(english?'WAITING FOR DEVICE DATA':'等待设备数据'));
  bindings['ai-usage.status']=renderFieldBinding('ai-usage.snapshot',['hasData','lastError','stale','fetchedAtUtc'],state,true,!!matchingSnapshot?.stale);
  const sampleNote = showSample||!state ? '' : `<text data-render-field="ai-usage.status" data-refresh-policy="mono-dynamic" x="760" y="450" text-anchor="end" font-size="17" fill="#555">${state}</text>`;
  const aria = showSample
    ? (english
      ? `${title}; 5-hour remaining 93 percent, resets in 3 hours; 7-day remaining 46 percent, resets in 3 days 22 hours`
      : `${title}；5 小时剩余 93%，3 小时后重置；7 天剩余 46%，3 天 22 小时后重置`)
    : hasData ? `${title}; ${windows.map(window=>`${window.label}: ${window.percent??'--'}%; ${window.reset}`).join('; ')}`
    : (english ? `${title}; waiting for device usage data` : `${title}；等待设备用量数据`);
  return `<svg lang="${english?'en':'zh'}" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" preserveAspectRatio="xMidYMid meet" role="img" aria-label="${escape(aria)}"><rect width="800" height="480" fill="#fff"/><g font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" fill="#111">${titleMarkup}${rows}${sampleNote}</g></svg>`;
}
