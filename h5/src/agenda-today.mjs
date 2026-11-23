import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {targetedVectorText} from './dashboard-targeted-fonts.mjs';
import {nativeClockPixelMarkup} from './native-clock-pixels.mjs';

const SAMPLE_TASKS = Object.freeze([
  { id:'sample-1', title:'给打印机换耗材', dueKind:'date', overdue:true, priority:'normal', status:'open' },
  { id:'sample-2', title:'提交周报', dueKind:'instant', dueTime:'09:30', overdue:false, priority:'high', status:'open' },
  { id:'sample-3', title:'回复客户邮件', dueKind:'instant', dueTime:'14:00', overdue:false, priority:'normal', status:'open' },
  { id:'sample-4', title:'下班前整理桌面', dueKind:'date', overdue:false, priority:'normal', status:'open' },
  { id:'sample-5', title:'买牛奶', dueKind:'date', overdue:false, priority:'normal', status:'open' },
]);

const SAMPLE_ENGLISH_TASKS = Object.freeze([
  { id:'sample-1', title:'Swap printer filament', dueKind:'date', overdue:true, priority:'normal', status:'open' },
  { id:'sample-2', title:'Ship the weekly report', dueKind:'instant', dueTime:'09:30', overdue:false, priority:'high', status:'open' },
  { id:'sample-3', title:'Reply to client', dueKind:'instant', dueTime:'14:00', overdue:false, priority:'normal', status:'open' },
  { id:'sample-4', title:'Tidy the desk', dueKind:'date', overdue:false, priority:'normal', status:'open' },
  { id:'sample-5', title:'Buy milk', dueKind:'date', overdue:false, priority:'normal', status:'open' },
]);

const VECTOR_FONT_STACK = "'Noto Sans SC', system-ui, 'Microsoft YaHei', 'PingFang SC', 'Noto Sans CJK SC', Arial, sans-serif";
const POINT_SONG_FONT_STACK = "'Dashboard CLFN 16'";
const AGENDA_PIXEL_UNIT = 3/0.92;
const AGENDA_SAFE_MARGIN_PX = 12;
const AGENDA_SAFE_LEFT = (AGENDA_SAFE_MARGIN_PX*3-32)/0.92;
const AGENDA_SAFE_RIGHT = (800-AGENDA_SAFE_MARGIN_PX*3-32)/0.92;
const AGENDA_CHECK_SIZE = 13*AGENDA_PIXEL_UNIT;
const AGENDA_CHECK_STROKE = 2*AGENDA_PIXEL_UNIT;
const AGENDA_TASK_X = AGENDA_SAFE_LEFT+AGENDA_CHECK_SIZE+2*AGENDA_PIXEL_UNIT;
const AGENDA_FIRST_ROW_BASELINE = 143;
const AGENDA_ROW_STEP = 94;
const AGENDA_BODY_TOP = AGENDA_FIRST_ROW_BASELINE-18-AGENDA_CHECK_SIZE/2;
const AGENDA_BODY_BOTTOM = AGENDA_FIRST_ROW_BASELINE+3*AGENDA_ROW_STEP;
const AGENDA_DIVIDER_BOTTOM = 84+2;
const AGENDA_SAFE_BOTTOM = (480-AGENDA_SAFE_MARGIN_PX*3-31)/0.92;
const AGENDA_BODY_OFFSET_Y = ((AGENDA_SAFE_BOTTOM-AGENDA_BODY_BOTTOM)-(AGENDA_BODY_TOP-AGENDA_DIVIDER_BOTTOM))/2 + 20;
const CLFN16_DIGIT_BEARINGS = Object.freeze({
  '0':{left:1,right:0},'1':{left:1,right:1},'2':{left:1,right:0},
  '3':{left:0,right:0},'4':{left:0,right:0},'5':{left:0,right:0},
  '6':{left:0,right:0},'7':{left:0,right:0},'8':{left:0,right:0},'9':{left:0,right:0},
});

function xml(value) {
  return String(value ?? '').replace(/[&<>"']/g, char => ({ '&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&apos;' })[char]);
}

function naturalTextWidth(fontPx,text){
  const value=String(text??'');
  const context=typeof document==='undefined'?null:document.createElement('canvas').getContext('2d');
  if(!context)return Array.from(value).length*fontPx;
  context.font=`400 ${fontPx}px ${VECTOR_FONT_STACK}`;
  return context.measureText(value).width;
}

function digitPairAdjustment(previous,current,fontPx){
  const before=CLFN16_DIGIT_BEARINGS[previous],after=CLFN16_DIGIT_BEARINGS[current];
  if(!before||!after)return 0;
  return (1-before.right-after.left)*(fontPx/16);
}

function englishLetterPairAdjustment(previous,current,fontPx){
  return /^[A-Za-z]$/.test(previous)&&/^[A-Za-z]$/.test(current)?fontPx/(16*3):0;
}

function taskTextWidth(context,text,fontPx){
  const chars=Array.from(String(text));
  let width=context.measureText(String(text)).width;
  for(let index=1;index<chars.length;index++)width+=digitPairAdjustment(chars[index-1],chars[index],fontPx)+englishLetterPairAdjustment(chars[index-1],chars[index],fontPx);
  return width;
}

function taskTextMarkup(text){
  const chars=Array.from(String(text)),unit=3/0.92;
  return chars.map((char,index)=>{
    const adjustment=index?digitPairAdjustment(chars[index-1],char,16)+englishLetterPairAdjustment(chars[index-1],char,16):0;
    return adjustment?`<tspan dx="${adjustment*unit}">${xml(char)}</tspan>`:xml(char);
  }).join('');
}

function fitText(text, maxWidthPx, fontPx, weight) {
  const value = String(text ?? '').trim();
  if (typeof document === 'undefined') return value;
  const context = document.createElement('canvas').getContext('2d');
  if (!context) return value;
  context.font = `${weight} ${fontPx}px ${POINT_SONG_FONT_STACK}`;
  if (taskTextWidth(context,value,fontPx) <= maxWidthPx) return value;
  const segmenter = typeof Intl.Segmenter === 'function' ? new Intl.Segmenter(undefined, { granularity:'grapheme' }) : null;
  const parts = segmenter ? [...segmenter.segment(value)].map(part => part.segment) : Array.from(value);
  while (parts.length && taskTextWidth(context,`${parts.join('')}…`,fontPx) > maxWidthPx) parts.pop();
  return `${parts.join('')}…`;
}

function header(language, completed, total, updatedAt = '', stale = false, context) {
  const english = language === 'en';
  const title = english ? 'TODAY' : '今日待办';
  const count = updatedAt
    ? `${updatedAt}${english ? ' updated' : ' 更新'}`
    : english ? `${completed}/${total} done` : `已完成 ${completed}/${total}`;
  const freshness = stale ? (english ? ' · cached' : ' · 缓存') : '';
  if(context){
    context.fields['agenda.rule']=renderFieldBinding('agenda.layout-constants',[],'rule-v1');
    context.fields['agenda.title']=renderFieldBinding(context.source,['language'],title,true);
    context.fields['agenda.count']=renderFieldBinding(context.source,['completedCount','totalCount','updatedAt','stale'],count+freshness,true,stale);
    if(!updatedAt)context.fields['agenda.count-label']=renderFieldBinding('agenda.render-input',['language'],english?' done':'已完成 ',true);
  }
  const titleText=targetedVectorText('T16B',36-5*AGENDA_PIXEL_UNIT,58,title,'data-render-field="agenda.title" data-refresh-policy="mono-static"',1/0.92);
  const countText=updatedAt
    ? `<text data-render-field="agenda.count" data-refresh-policy="mono-dynamic" x="764" y="55" text-anchor="end" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${xml(count+freshness)}</text>`
    : `<text data-render-field="agenda.count-label" data-render-policy="vector-text" data-refresh-policy="mono-static" x="${english?764:650}" y="55" text-anchor="end" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${english?'done':'已完成'}</text>${agendaCountMarkup(completed,total,freshness,english)}`;
  return `${titleText}${countText}<line data-render-field="agenda.rule" data-refresh-policy="mono-static" x1="36" y1="84" x2="764" y2="84" stroke="currentColor" stroke-width="4"/>`;
}

function agendaCountMarkup(completed,total,freshness,english){
  const count=`${completed}/${total}`;
  // The card is displayed at one third size and its content matrix is .92.
  // 3.26 viewBox units therefore produce one crisp panel pixel per bitmap bit.
  const unit=3/0.92,gap=1;
  const result=nativeClockPixelMarkup(count,0,0,unit,gap);
  const right=english?650:764;
  const freshnessWidth=freshness?naturalTextWidth(39,freshness):0;
  const countRight=right-freshnessWidth-(freshness?8:0);
  const x=countRight-result.width;
  const y=55-10*unit;
  const marks=nativeClockPixelMarkup(count,x,y,unit,gap).markup;
  const freshnessMarkup=freshness
    ? `<text x="${right}" y="55" text-anchor="end" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${xml(freshness)}</text>`
    : '';
  return `<g data-render-field="agenda.count" data-refresh-policy="mono-dynamic" aria-label="${xml(count+freshness)}">${marks}${freshnessMarkup}</g>`;
}

function errorCard(language, provider, updatedAt, context) {
  const english = language === 'en';
  const source = provider === 'todoist' ? 'Todoist' : english ? 'TickTick' : '滴答清单';
  const message = english ? 'Authorization expired. Reconnect.' : '凭证失效，请重新授权';
  return `<rect width="800" height="480" fill="#171717"/><g fill="#fff" color="#fff" font-family="${VECTOR_FONT_STACK}">${header(language, 0, 0, updatedAt || (english ? 'Last sync' : '最近更新'),false,context)}<text x="400" y="257" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="500">${message}</text><text x="400" y="322" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${xml(source)}</text></g>`;
}

function sampleFor(state, language) {
  const english = language === 'en' || state === 'english';
  const overflow = state === 'overflow';
  const complete = state === 'complete';
  const total = overflow ? 8 : complete ? 8 : 8;
  const completed = overflow ? 1 : complete ? 8 : 3;
  const tasks = (english ? SAMPLE_ENGLISH_TASKS : SAMPLE_TASKS).map(task => ({ ...task }));
  if (overflow) {
    tasks.push(
      { id:'sample-6', title:english ? 'Plan next week' : '整理下周计划', dueKind:'date', overdue:false, priority:'normal', status:'open' },
      { id:'sample-7', title:english ? 'Water the plants' : '给植物浇水', dueKind:'date', overdue:false, priority:'normal', status:'open' },
    );
  }
  if (complete) tasks.forEach(task => { task.status = 'completed'; });
  return { completedCount:completed, totalCount:total, pendingCount:total-completed, overdueCount:overflow?1:complete?0:1, items:tasks };
}

function displayTasks(items, english, pendingCount = 0, context) {
  const tasks = items.filter(item => item && item.status !== 'completed' && item.status !== 'cancelled' && item.completed !== true)
    .slice()
    .sort((left, right) => Number(!!right.overdue)-Number(!!left.overdue) ||
      Number(!(left.dueTime || left.dueKind === 'instant'))-Number(!(right.dueTime || right.dueKind === 'instant')) ||
      String(left.dueTime ?? '').localeCompare(String(right.dueTime ?? '')));
  const overflow = tasks.length > 4 || pendingCount > 4;
  const shown = tasks.slice(0, overflow ? 3 : 4);
  const rows = shown.map((task, index) => {
    const baseline = AGENDA_FIRST_ROW_BASELINE + index * AGENDA_ROW_STEP + AGENDA_BODY_OFFSET_Y;
    const high = ['high','highest','urgent'].includes(task.priority);
    const timeText=task.dueTime?String(task.dueTime).slice(0,5):'';
    const timeLayout=timeText?agendaTimeLayout(timeText):null;
    const timeX=timeLayout?AGENDA_SAFE_RIGHT-timeLayout.width:AGENDA_SAFE_RIGHT;
    const badgeWidth=task.overdue?96:0;
    const badgeX=task.overdue?(timeLayout?timeX-AGENDA_PIXEL_UNIT-badgeWidth:AGENDA_SAFE_RIGHT-badgeWidth):0;
    const gap=2*AGENDA_PIXEL_UNIT;
    const titleRight=task.overdue?badgeX-gap:timeLayout?timeX-gap:AGENDA_SAFE_RIGHT;
    const titleWidth=Math.max(0,(titleRight-AGENDA_TASK_X)*0.92/3);
    const title = fitText(task.title, titleWidth, 16, '700');
    const marker = high ? `<text x="${AGENDA_SAFE_LEFT+AGENDA_CHECK_SIZE/2}" y="${baseline-7-1/0.92}" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="700">!</text>` : '';
    const overdue = task.overdue
      ? overdueMarkup(english?'Late':'逾期',badgeX+badgeWidth/2,baseline-5-2*AGENDA_PIXEL_UNIT,badgeX,baseline-40-2*AGENDA_PIXEL_UNIT,badgeWidth,48)
      : '';
    const time = timeLayout ? agendaTimeMarkup(timeText,AGENDA_SAFE_RIGHT,baseline,timeLayout) : '';
    const checkboxY=baseline-18-AGENDA_CHECK_SIZE/2-1/0.92;
    const checkbox=`<rect x="${AGENDA_SAFE_LEFT}" y="${checkboxY}" width="${AGENDA_CHECK_SIZE}" height="${AGENDA_CHECK_STROKE}" shape-rendering="crispEdges"/><rect x="${AGENDA_SAFE_LEFT}" y="${checkboxY+AGENDA_CHECK_SIZE-AGENDA_CHECK_STROKE}" width="${AGENDA_CHECK_SIZE}" height="${AGENDA_CHECK_STROKE}" shape-rendering="crispEdges"/><rect x="${AGENDA_SAFE_LEFT}" y="${checkboxY+AGENDA_CHECK_STROKE}" width="${AGENDA_CHECK_STROKE}" height="${AGENDA_CHECK_SIZE-2*AGENDA_CHECK_STROKE}" shape-rendering="crispEdges"/><rect x="${AGENDA_SAFE_LEFT+AGENDA_CHECK_SIZE-AGENDA_CHECK_STROKE}" y="${checkboxY+AGENDA_CHECK_STROKE}" width="${AGENDA_CHECK_STROKE}" height="${AGENDA_CHECK_SIZE-2*AGENDA_CHECK_STROKE}" shape-rendering="crispEdges"/>`;
    const taskId=xml(String(task.id??index));
    if(context)context.fields[`agenda.task.${String(task.id??index)}`]=renderFieldBinding(context.source,['items'],{title,high,overdue:!!task.overdue,dueTime:task.dueTime?String(task.dueTime).slice(0,5):null},true,context.stale);
    return `<g data-render-field="agenda.task.${taskId}" data-refresh-policy="mono-dynamic">${checkbox}${marker}<text x="${AGENDA_TASK_X}" y="${baseline}" font-family="${POINT_SONG_FONT_STACK}" font-size="${48/0.92}" font-weight="700">${taskTextMarkup(title)}</text>${overdue}${time}</g>`;
  }).join('');
  if (!overflow) return rows;
  const baseline = AGENDA_FIRST_ROW_BASELINE + 3 * AGENDA_ROW_STEP + AGENDA_BODY_OFFSET_Y;
  const more = Math.max(tasks.length, pendingCount) - shown.length;
  if(context)context.fields['agenda.more']=renderFieldBinding(context.source,['items','pendingCount'],more,true,context.stale);
  const moreText=english?`+${more} more`:`+${more} 项`;
  return `${rows}<text data-render-field="agenda.more" data-refresh-policy="mono-dynamic" x="${AGENDA_TASK_X}" y="${baseline}" font-family="${POINT_SONG_FONT_STACK}" font-size="${48/0.92}" font-weight="700">${taskTextMarkup(moreText)}</text>`;
}

function agendaTimeLayout(value){
  const digits=value.replace(':','').slice(0,4);
  if(digits.length!==4||/\D/.test(digits))return null;
  const unit=AGENDA_PIXEL_UNIT,gap=unit,digitPair=nativeClockPixelMarkup(digits.slice(0,2),0,0,unit,1);
  const tail=nativeClockPixelMarkup(digits.slice(2),0,0,unit,1);
  const colonWidth=4*unit;
  return {digits,unit,gap,digitPairWidth:digitPair.width,tailWidth:tail.width,width:digitPair.width+gap+colonWidth+gap+tail.width};
}

function agendaTimeMarkup(value,right,baseline,layout=agendaTimeLayout(value)){
  if(!layout)return '';
  const {digits,unit,gap,digitPairWidth,width}=layout,x=right-width,y=baseline-12*unit;
  const first=nativeClockPixelMarkup(digits.slice(0,2),x,y,unit,1).markup;
  const colonX=x+digitPairWidth+gap+unit;
  const secondX=x+digitPairWidth+gap+4*unit+gap;
  const second=nativeClockPixelMarkup(digits.slice(2),secondX,y,unit,1).markup;
  const colon=`<rect x="${colonX}" y="${y+3*unit}" width="${unit}" height="${2*unit}" shape-rendering="crispEdges"/><rect x="${colonX}" y="${y+8*unit}" width="${unit}" height="${2*unit}" shape-rendering="crispEdges"/>`;
  return `<g aria-label="${xml(value)}">${first}${colon}${second}</g>`;
}

function overdueMarkup(label,textX,textY,rectX,rectY,width,height){
  const background=`<rect x="${rectX}" y="${rectY}" width="${width}" height="${height}" fill="currentColor"/>`;
  const text=`<text x="${textX}" y="${textY}" text-anchor="middle" font-family="'Fusion Pixel 12px Monospaced'" font-size="39" font-weight="400" fill="#fff">${xml(label)}</text>`;
  return `${background}<g aria-label="${xml(label)}">${text}</g>`;
}

function readyCard(snapshot, language, privacy, context) {
  const completed = Number.isSafeInteger(snapshot.completedCount) ? snapshot.completedCount : 0;
  const total = Number.isSafeInteger(snapshot.totalCount) ? snapshot.totalCount : completed;
  const pending = Number.isSafeInteger(snapshot.pendingCount) ? snapshot.pendingCount : Math.max(0, total-completed);
  const overdue = Number.isSafeInteger(snapshot.overdueCount) ? snapshot.overdueCount : 0;
  const english = language === 'en';
  if (snapshot.authState === 'expired') return errorCard(language, snapshot.provider, snapshot.updatedAt, context);
  const isPrivacy = privacy || snapshot.view === 'privacy';
  if (isPrivacy) {
    return `${header(language, completed, total, '', snapshot.stale===true,context)}<text x="400" y="276" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="163" font-weight="700">${pending}</text><text x="400" y="350" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${english?'items to do':'项待办'}</text>${overdue?`<text x="400" y="405" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${english?`${overdue} overdue`:`其中 ${overdue} 项已逾期`}</text>`:''}`;
  }
  const centeredMessage = message => `<text x="400" y="${(84+((480-12*3-31)/0.92))/2}" text-anchor="middle" dominant-baseline="central" font-family="'Dashboard CLFN 16'" font-size="${48/0.92}" font-weight="700">${xml(message)}</text>`;
  if (pending === 0 && total > 0) {
    return `${header(language, completed, total, '', snapshot.stale===true,context)}${centeredMessage(english?'All done. Great work today.':'都搞定啦，辛苦了')}`;
  }
  if (total === 0) {
    return `${header(language, 0, 0, '', snapshot.stale===true,context)}${centeredMessage(english?'A free day is a gift too.':'没有安排的一天，也很珍贵')}`;
  }
  return `${header(language, completed, total, '', snapshot.stale===true,context)}${displayTasks(Array.isArray(snapshot.items)?snapshot.items:[],english,pending,context)}`;
}

/** @param {{language?:string,privacy?:boolean,snapshot?:any,state?:string}} [options] */
export function agendaTodaySvg({ language='zh', privacy=false, snapshot, state='unavailable' } = {}) {
  const selectedLanguage = state === 'english' ? 'en' : language === 'en' ? 'en' : 'zh';
  const context={source:snapshot?.status==='ready'?'agenda.snapshot':['normal','overflow','complete','privacy','english'].includes(state)?'sample':'agenda.unavailable',stale:snapshot?.stale===true,fields:{}};
  context.fields['agenda.summary']=renderFieldBinding(context.source,['status','authState','view','privacy','pendingCount','overdueCount'],{
    status:snapshot?.status??state,authState:snapshot?.authState??'',privacy:privacy||state==='privacy'||snapshot?.view==='privacy',
    pending:snapshot?.pendingCount??null,overdue:snapshot?.overdueCount??null},snapshot?.status==='ready'||context.source==='sample',context.stale);
  let contents;
  if (state === 'auth-expired') {
    contents = errorCard(selectedLanguage, snapshot?.provider ?? 'todoist', selectedLanguage === 'en' ? '10:32' : '10:32',context);
  } else if (snapshot && snapshot.status === 'ready') {
    contents = readyCard(snapshot, selectedLanguage, privacy || state === 'privacy',context);
  } else if (['normal','overflow','complete','privacy','english'].includes(state)) {
    const sample = sampleFor(state, selectedLanguage);
    contents = readyCard({ ...sample, status:'ready' }, selectedLanguage, privacy || state === 'privacy',context);
  } else {
    contents = `<text x="400" y="270" text-anchor="middle" font-family="${VECTOR_FONT_STACK}" font-size="39" font-weight="400">${selectedLanguage==='en'?'Waiting for agenda data':'等待事项数据'}</text>`;
  }
  const authorizationExpired = state === 'auth-expired' || (snapshot?.status === 'ready' && snapshot.authState === 'expired');
  const background = authorizationExpired ? '#171717' : '#fff';
  const foreground = authorizationExpired ? '#fff' : '#171717';
  context.fields['agenda.paper']=renderFieldBinding(context.source,['authState'],background);
  return `<svg lang="${selectedLanguage}" data-layout-version="h5-vector-day-fixed-v4" ${renderFieldBindingsAttribute(context.fields)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" preserveAspectRatio="xMidYMid meet" role="img" aria-label="${selectedLanguage==='en'?'Today agenda':'今日待办'}"><rect data-render-field="agenda.paper" data-refresh-policy="mono-dynamic" width="800" height="480" fill="${background}"/><g data-render-field="agenda.summary" data-refresh-policy="mono-dynamic" fill="${foreground}" color="${foreground}" font-family="${VECTOR_FONT_STACK}" transform="matrix(0.92 0 0 0.92 32 31)">${contents}</g></svg>`;
}
