import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {targetedText,targetedWidth,targetedInkDescent,targetedInkCenterOffset} from './dashboard-targeted-fonts.mjs';
import {glyphs,unitsPerEm} from './bambu-glyphs.mjs';

// Same Bambu Lab mark used by the reference, from Simple Icons (CC0).
// Attribution and source are shipped in public/licenses/Bambu-UI-ATTRIBUTION.txt.
const LOGO='M12.662 24V8.959l8.535 3.369V24zm-9.859-.003v-7.521l8.534-3.371-.001 10.892zM2.803 0h8.533l.001 11.672-8.534 3.369zm9.859 0h8.535v10.892l-8.535-3.371z';
const escape=value=>String(value).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const bounded=(value,max)=>Math.round(Math.min(max,Math.max(0,Number.isFinite(value)?value:0)));
const missingGlyph=glyphs['—']??{advance:unitsPerEm,path:''};
const glyphFor=char=>glyphs[char]??missingGlyph;
const textWidth=(text,size)=>[...text].reduce((width,char)=>width+glyphFor(char).advance,0)*size/unitsPerEm;
const CLOCK_PIXELS={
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
const pixelGlyphWidth=27; // 8 native pixels plus one native pixel to the next digit, in the 3× viewBox.
let numericMeasure;
function numericGlyphMetrics(character,size){
 if(typeof document!=='undefined')numericMeasure??=document.createElement('canvas').getContext('2d');
 if(numericMeasure){
  numericMeasure.font=`400 ${size}px "Dashboard Numeric"`;numericMeasure.fontKerning='none';
  const metrics=numericMeasure.measureText(character);
  return {left:Number.isFinite(metrics.actualBoundingBoxLeft)?metrics.actualBoundingBoxLeft:0,
   right:Number.isFinite(metrics.actualBoundingBoxRight)?metrics.actualBoundingBoxRight:metrics.width};
 }
 const width=size*(character==='1'?.38:.58);
 return {left:size*.035,right:width-size*.035};
}
function aldrichPercentMarkup(digits,x,baseline,size){
 const digitGap=3,percentGap=9;let previous=null,lastRight=x;const markup=[];
 for(const digit of digits){
  const bounds=numericGlyphMetrics(digit,size);
  const glyphX=previous?previous.x+previous.bounds.right+digitGap+bounds.left:x;
  markup.push(`<text data-dashboard-export-font="svg" x="${glyphX}" y="${baseline}" font-family="Dashboard Numeric" font-size="${size}" font-weight="400" font-kerning="none">${digit}</text>`);
  previous={x:glyphX,bounds};lastRight=glyphX+bounds.right;
 }
 const percentBounds=outlineInkBounds('%'),scale=size/unitsPerEm;
 const percentX=lastRight+percentGap-(percentBounds?.x??0)*scale;
 markup.push(lettering('%',percentX,baseline,size,Math.max(1,762-percentX)));
 return markup.join('');
}
function pixelDetailValue(text,x,baseline,englishLast=false){
 const runs=[...String(text).matchAll(/[0-9]+|[^0-9]+/g)].map(match=>match[0]);
 const segments=runs.map(run=>({run,numeric:/^[0-9]+$/.test(run),cjk:/[\u3400-\u9fff]/u.test(run),width:/^[0-9]+$/.test(run)?run.length*24+(run.length-1)*3:targetedWidth(run,'T12')}));
 const joinsCjk=(left,right)=>!!left&&!!right&&((left.numeric&&right.cjk)||(left.cjk&&right.numeric));
 const gaps=segments.slice(0,-1).map((segment,index)=>joinsCjk(segment,segments[index+1])?9:englishLast&&segment.numeric!==segments[index+1].numeric?6:3);
 const total=segments.reduce((sum,segment)=>sum+segment.width,0)+gaps.reduce((sum,gap)=>sum+gap,0);
 let cursor=x-total;const markup=[];
 for(let index=0;index<segments.length;index++){
  const segment=segments[index],touchesCjk=segment.numeric&&(segments[index-1]?.cjk||segments[index+1]?.cjk),touchesDigits=segment.cjk&&(segments[index-1]?.numeric||segments[index+1]?.numeric);
  if(segment.numeric){
   // Native dots must stay on whole panel pixels (3 SVG units per pixel).
   cursor=Math.round(cursor/3)*3;
   [...segment.run].forEach((digit,index)=>CLOCK_PIXELS[digit].forEach((row,rowIndex)=>[...row].forEach((on,colIndex)=>{
    if(on==='1')markup.push(`<rect x="${cursor+index*pixelGlyphWidth+colIndex*3}" y="${baseline-36+(touchesCjk?3:0)+rowIndex*3}" width="3" height="3" shape-rendering="crispEdges"/>`);
   })));
  }else markup.push(targetedText('T12',cursor,baseline-(touchesDigits?3:0),segment.run));
  cursor+=segment.width+(gaps[index]??0);
 }
 return `<g data-printer-detail="value" aria-hidden="true">${markup.join('')}</g>`;
}
const inkBoundsCache=new Map();
function outlineInkBounds(text){
 if(inkBoundsCache.has(text))return inkBoundsCache.get(text);
 if(typeof document==='undefined'||!document.body)return null;
 const svg=document.createElementNS('http://www.w3.org/2000/svg','svg');
 svg.setAttribute('width','1');svg.setAttribute('height','1');
 svg.classList.add('dashboard-bambu-measure');
 const group=document.createElementNS('http://www.w3.org/2000/svg','g');let cursor=0;
 for(const char of text){
  const glyph=glyphFor(char);
  if(glyph.path){const path=document.createElementNS('http://www.w3.org/2000/svg','path');path.setAttribute('d',glyph.path);path.setAttribute('transform',`translate(${cursor} 0)`);group.append(path);}
  cursor+=glyph.advance;
 }
 svg.append(group);document.body.append(svg);
 let bounds=null;
 try{const box=group.getBBox();if(box.width>0&&box.height>0)bounds={x:box.x,y:box.y,width:box.width,height:box.height};}
 catch{/* Use advance-based placement when browser SVG metrics are unavailable. */}
 svg.remove();inkBoundsCache.set(text,bounds);return bounds;
}
function lastEventValue(ageSeconds,english,known){
 if(!known)return '—';
 if(ageSeconds<3600){const minutes=Math.max(1,Math.floor(ageSeconds/60));return english?`${minutes}m ago`:`${minutes}分钟前`;}
 if(ageSeconds<86400){const hours=Math.floor(ageSeconds/3600);return english?`${hours}h ago`:`${hours}小时前`;}
 const days=Math.floor(ageSeconds/86400);
 if(days<=30)return english?`${days}d ago`:`${days}天前`;
 if(days<365){const months=Math.min(11,Math.floor(days/30));return english?`${months}mo ago`:`${months}个月前`;}
 return english?'1 year ago':'1年前';
}
function lastEventLabel(ageSeconds,english,known){
 return `${english?'Last: ':'上次结束：'}${lastEventValue(ageSeconds,english,known)}`;
}
function remainingTimeLabel(minutes,english){
 const hours=Math.floor(minutes/60),remainder=minutes%60;
 if(!hours)return english?`Rem ${minutes}m`:`余${minutes}分`;
 if(!remainder)return english?`Rem ${hours}h`:`余${hours}时`;
 return english?`Rem ${hours}h ${remainder}m`:`余${hours}时${remainder}分`;
}

function lettering(text,x,y,size,maxWidth,align='left',vectorText=false,field=''){
 const width=textWidth(text,size);
 const scale=Math.min(size/unitsPerEm,maxWidth/Math.max(width,1)*size/unitsPerEm);
 const origin=align==='right'?x-Math.min(width,maxWidth):x;
 let cursor=0;
 const paths=[...text].map(char=>{
  const glyph=glyphFor(char),path=glyph.path?`<path d="${glyph.path}" transform="translate(${cursor} 0)"/>`:'';
  cursor+=glyph.advance;
  return path;
 }).join('');
 return `<g ${field?`data-render-field="${field}"`:""} ${vectorText?'data-render-policy="vector-text" shape-rendering="geometricPrecision"':''} aria-hidden="true" transform="translate(${origin} ${y}) scale(${scale} ${-scale})">${paths}</g>`;
}

/** Fixed 1×2 footprint: 800/3 × 160 physical pixels on the 800×480 screen.
 * All previews use this SVG unchanged. Viewports only scale the whole image.
 */
export function bambuWidgetSvg({language='zh',printerName='',running=true,stateKnown=true,readbackError=false,metricsKnown=true,stale=false,percent=68,remainingMinutes=13,currentLayer=21,totalLayers=64,lastEventAgeSeconds=7200,lastEventKnown=true,bedTemperatureC=60,bedTemperatureKnown=true}={}){
 const english=language==='en';
 const rawProgress=bounded(percent,100),progress=Math.min(rawProgress,99),minutes=bounded(remainingMinutes,10080);
 const displayRunning=running&&!(metricsKnown&&rawProgress>=100);
 const total=bounded(totalLayers,9999),layers=Math.min(bounded(currentLayer,9999),total);
 const lastAgeSeconds=bounded(lastEventAgeSeconds,4294967295),bedTemp=bounded(bedTemperatureC,150);
 const stateLabel=!stateKnown?(readbackError?(english?'READ FAILED':'读回失败'):'—'):displayRunning?'RUNNING':'IDLE';
 const title=english?`PRINTER: ${stateLabel}`:`打印机：${!stateKnown?'—':displayRunning?'运行中':'空闲'}`;
 const nameLabel=String(printerName??'').trim().slice(0,16);
 const mainValue=!stateKnown?'--':displayRunning?`${metricsKnown?progress:'--'}%`:(english?'READY':'就绪');
 const mainSize=displayRunning||!stateKnown?180:(english?180:162);
 const firstDetail=!stateKnown?(english?'Last: —':'上次结束：—'):displayRunning
  ?(metricsKnown?remainingTimeLabel(minutes,english):(english?'Rem —':'余—'))
  :lastEventLabel(lastAgeSeconds,english,lastEventKnown);
 const bedDetail=bedTemperatureKnown?`${english?'Bed':'热床'} ${bedTemp}°C`:(english?'Bed —':'热床 —');
 const secondDetail=!stateKnown?bedDetail:displayRunning
  ?(metricsKnown?(english?`Layer ${layers}/${total}`:`层 ${layers}/${total}`):(english?'Layer —/—':'层 —/—'))
  :bedDetail;
 // 800×480 maps to the real 267×160 px tile. The three visual levels follow
 // the requested hierarchy: compact mark/title row, dominant progress value
 // with three evenly spaced, right-aligned detail rows, then a full-width bar.
 const progressWidth=Math.round(714*progress/100/3)*3;
 const bar=displayRunning&&metricsKnown
  ?`<rect x="36" y="390" width="726" height="36" fill="#fff" stroke="#111" stroke-width="6" shape-rendering="crispEdges"/><rect x="42" y="396" width="${progressWidth}" height="24" fill="#111" shape-rendering="crispEdges"/>`
  :`<rect x="36" y="390" width="726" height="36" fill="#fff" stroke="#111" stroke-width="6" stroke-dasharray="18 12" shape-rendering="crispEdges"/>`;
 const detailRight=764,detailValueWidth=240,detailLabelX=470,detailLabelWidth=130,detailSize=40;
 // 20 native px baseline pitch (60 viewBox units) leaves 8 native px
 // between the third 12px detail line and the progress bar.
 const detailRows=[246,306,366];
 const detailPair=(field,label,value,y)=>`<g data-render-field="printer.${field}" data-refresh-policy="mono-dynamic">${targetedText('T12',detailLabelX,y-targetedInkDescent(label,'T12'),label,'data-printer-detail="label"')}${pixelDetailValue(value,detailRight,y-targetedInkDescent(value,'T12'),english&&field==='last')}</g>`;
 const remainingValue=metricsKnown?remainingTimeLabel(minutes,english).slice(english?4:1):'—';
 const layerValue=metricsKnown?`${layers}/${total}`:'—/—';
 const lastValue=lastEventValue(lastAgeSeconds,english,lastEventKnown);
 const details=stateKnown&&displayRunning
  ?`${detailPair('remaining',english?'Rem':'余',remainingValue,detailRows[0])}${detailPair('layer',english?'Layer':'层',layerValue,detailRows[1])}${bedTemperatureKnown?detailPair('bed',english?'Bed':'热床',`${bedTemp}°C`,detailRows[2]):''}`
  :firstDetail?detailPair('last',english?'Last:':'上次：',!stateKnown?'—':lastValue,detailRows[0])+detailPair('bed',english?'Bed':'热床',bedTemperatureKnown?`${bedTemp}°C`:'—',detailRows[1]):'';
 const freshnessLabel=stale?`<text data-render-field="printer.freshness" data-refresh-policy="mono-dynamic" x="36" y="365" font-family="system-ui, sans-serif" font-size="22" fill="#555">${english?'STALE DATA':'数据已过期'}</text>`:'';
 // Measure the outline label's visible bounds, then center the native T16 Bold
 // state on its actual ink center and place it just after the visible colon.
 const titleBaseline=102,titleSize=48;
 const titleLabel=english?'PRINTER:':'打印机：';
 const stateText=!stateKnown?(english&&readbackError?'READ FAILED':'—'):displayRunning?(english?'RUNNING':'运行中'):(english?'IDLE':'空闲');
 const titleBounds=outlineInkBounds(titleLabel),titleScale=titleSize/unitsPerEm;
 const titleInkRight=titleBounds?142+(titleBounds.x+titleBounds.width)*titleScale:142+textWidth(titleLabel,titleSize)-12;
 const titleInkCenter=titleBounds?titleBaseline-(titleBounds.y+titleBounds.height/2)*titleScale:titleBaseline-titleSize*.38;
 const stateBaseline=titleInkCenter-targetedInkCenterOffset(stateText,'T16B');
 const stateX=titleInkRight+32; // 8px additional screen-space offset at 800→267 scale.
 const stateLetterSpacing=english&&(stateText==='RUNNING'||stateText==='IDLE')?10:english?4:null;
 const titleMarkup=lettering(titleLabel,142,titleBaseline,titleSize,622,'left',true,'printer.title')+
  targetedText('T16B',stateX,stateBaseline,stateText,`data-render-field="printer.state" data-refresh-policy="mono-dynamic" ${stateLetterSpacing===null?'':`letter-spacing="${stateLetterSpacing}"`}`);
 const binding=(dependencies,value,valid=true)=>renderFieldBinding('printer.render-input',dependencies,value,valid,stale);
 const bindings={
  'printer.title':binding(['language'],titleLabel),'printer.logo':renderFieldBinding('printer.layout-constants',[], 'bambu-mark-v1'),
  'printer.state':binding(['stateKnown','running','readbackError'],stateText,stateKnown),
  'printer.freshness':binding(['stale'],stale),
  'printer.model':binding(['printerName'],nameLabel),
  'printer.progress':binding(['stateKnown','running','metricsKnown','percent'],{text:mainValue,bar:displayRunning&&metricsKnown?progressWidth:null},stateKnown&&(!displayRunning||metricsKnown)),
  'printer.remaining':binding(['metricsKnown','remainingMinutes'],remainingValue,metricsKnown),
  'printer.layer':binding(['metricsKnown','currentLayer','totalLayers'],layerValue,metricsKnown),
  'printer.bed':binding(['bedTemperatureKnown','bedTemperatureC'],bedTemperatureKnown?bedTemp:null,bedTemperatureKnown),
  'printer.last':binding(['stateKnown','lastEventKnown','lastEventAgeSeconds'],stateKnown?lastValue:'—',stateKnown&&lastEventKnown),
 };
 const aria=title+(displayRunning?`，${metricsKnown?`${progress}%`:'--'}，${firstDetail}，${secondDetail}${bedTemperatureKnown?`，${bedDetail}`:''}`:`，${mainValue}，${firstDetail}，${secondDetail}`);
 const progressMarkup=displayRunning&&stateKnown&&metricsKnown
  ?`<g aria-hidden="true">${aldrichPercentMarkup(String(progress),30,333,mainSize)}</g>`
  :lettering(mainValue,36,333,mainSize,360);
 return `<svg data-layout-version="h5-bundled-vectors-v5" lang="${english?'en':'zh'}" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" preserveAspectRatio="xMidYMid meet" role="img" aria-label="${escape(aria)}"><rect width="800" height="480" fill="#fff"/><g fill="#111"><path data-render-field="printer.logo" data-refresh-policy="mono-static" data-bambu-mark="true" d="${LOGO}" transform="translate(27 27) scale(3.2)"/>${titleMarkup}<text data-render-field="printer.model" data-render-policy="vector-text" x="142" y="145" font-family="Noto Sans SC, sans-serif" font-size="33" font-weight="400">${escape(nameLabel)}</text><g data-render-field="printer.progress" data-refresh-policy="mono-dynamic">${progressMarkup}${bar}</g>${details}${freshnessLabel}</g></svg>`;
}
