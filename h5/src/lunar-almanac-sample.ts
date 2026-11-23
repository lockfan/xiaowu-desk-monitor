import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import type {LunarAlmanacHourSnapshot,LunarAlmanacSnapshot} from './weather-snapshot';

type ShichenRecord = LunarAlmanacHourSnapshot;

const SAMPLE_DATE = '2026-10-18';
const SAMPLE = {
  lunarDate: '九月初九',
  yearGanZhi: '丙午',
  zodiac: '马',
  monthGanZhi: '戊戌',
  dayGanZhi: '乙丑',
  festival: '重阳节',
  dayCategory: '黑道',
  yi: ['解除', '祭祀', '修饰垣墙', '平治道涂', '造畜稠', '馀事勿取'],
  ji: ['嫁娶', '开市', '交易', '入宅', '入学', '安葬'],
};

const SAMPLE_HOURS: ShichenRecord[] = [
  { branch: '子', deity: '青龙', category: '黄道', luck: '吉' },
  { branch: '丑', deity: '朱雀', category: '黑道', luck: '凶' },
  { branch: '寅', deity: '金匮', category: '黄道', luck: '吉' },
  { branch: '卯', deity: '天德', category: '黄道', luck: '吉' },
  { branch: '辰', deity: '白虎', category: '黑道', luck: '凶' },
  { branch: '巳', deity: '玉堂', category: '黄道', luck: '吉' },
  { branch: '午', deity: '天牢', category: '黑道', luck: '凶' },
  { branch: '未', deity: '玄武', category: '黑道', luck: '凶' },
  { branch: '申', deity: '司命', category: '黄道', luck: '吉' },
  { branch: '酉', deity: '勾陈', category: '黑道', luck: '凶' },
  { branch: '戌', deity: '青龙', category: '黄道', luck: '吉' },
  { branch: '亥', deity: '明堂', category: '黄道', luck: '吉' },
];

const BRANCHES = ['子','丑','寅','卯','辰','巳','午','未','申','酉','戌','亥'];

function currentShichenIndex(now: Date): number {
  const parts = new Intl.DateTimeFormat('en-US', {
    timeZone: 'Asia/Shanghai', hour: '2-digit', hourCycle: 'h23',
  }).formatToParts(now);
  const hour = Number(parts.find(part => part.type === 'hour')?.value ?? '0');
  return Math.floor((hour + 1) / 2) % 12;
}

export function lunarAlmanacCurrentHour(now = new Date(), records: readonly ShichenRecord[] = SAMPLE_HOURS): ShichenRecord {
  return records[currentShichenIndex(now)] ?? records[0] ?? SAMPLE_HOURS[0];
}

export function lunarAlmanacEstimatedNow(snapshot: LunarAlmanacSnapshot): Date | undefined {
  if (!snapshot.available || !snapshot.synchronized || !snapshot.unixSeconds) return undefined;
  const performanceNow=globalThis.performance?.now?.();
  const currentClock=performanceNow??Date.now();
  const received=snapshot.receivedAtMonotonicMs??currentClock;
  const elapsedMs=Math.max(0,currentClock-received);
  return new Date(snapshot.unixSeconds*1000+elapsedMs);
}

export function lunarAlmanacShanghaiDate(now: Date): string {
  const parts = new Intl.DateTimeFormat('en-CA', {
    timeZone: 'Asia/Shanghai', year: 'numeric', month: '2-digit', day: '2-digit',
  }).formatToParts(now);
  const part=(type:string)=>parts.find(item=>item.type===type)?.value??'';
  return `${part('year')}-${part('month')}-${part('day')}`;
}

export function lunarAlmanacMatchesCurrentDate(snapshot:LunarAlmanacSnapshot):boolean{
  const now=lunarAlmanacEstimatedNow(snapshot);
  return !!now&&snapshot.solarDate===lunarAlmanacShanghaiDate(now);
}

function textUnits(text: string): number {
  let units = 0;
  for (const char of text) {
    if (/\s/u.test(char)) units += 0.28;
    else if (/[\u2e80-\u9fff\uf900-\ufaff]/u.test(char)) units += 1;
    else units += 0.55;
  }
  return units;
}

function actionLine(items: string[], maxUnits: number): string {
  const visible: string[] = [];
  for (const item of items) {
    const candidate = [...visible, item].join(' ');
    const complete = visible.length + 1 === items.length;
    if (textUnits(candidate) + (complete ? 0 : textUnits(' …')) <= maxUnits) visible.push(item);
    else break;
  }
  return `${visible.join(' ')}${visible.length < items.length ? ' …' : ''}`;
}

function xml(value:string):string{
  return value.replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;').replaceAll("'",'&apos;');
}

function lunarDateText(month:number,day:number):string{
  const months=['','正','二','三','四','五','六','七','八','九','十','冬','腊'];
  const days=['','初一','初二','初三','初四','初五','初六','初七','初八','初九','初十',
    '十一','十二','十三','十四','十五','十六','十七','十八','十九','二十',
    '廿一','廿二','廿三','廿四','廿五','廿六','廿七','廿八','廿九','三十'];
  const absoluteMonth=Math.abs(month);
  if(absoluteMonth<1||absoluteMonth>=months.length||day<1||day>=days.length)return '黄历日期不可用';
  return `${month<0?'闰':''}${months[absoluteMonth]}月${days[day]}`;
}

type CardData={date:string;lunarDate:string;yearGanZhi:string;zodiac:string;monthGanZhi:string;dayGanZhi:string;
  festival:string;dayCategory:string;yi:string[];ji:string[];hours:readonly ShichenRecord[];sample?:boolean};

function cardSvg(data:CardData,now:Date):string{
  const current=lunarAlmanacCurrentHour(now,data.hours);
  const hourCells=data.hours.map((record,index)=>{
    const x=70+index*60;
    const highlighted=record.branch===current.branch?'1':'0';
    const marker=record.luck==='凶'?`<rect x="${x-26}" y="429" width="52" height="46" fill="#000" shape-rendering="crispEdges"/>`:'';
    const color=record.luck==='凶'?'#fff':'#000';
    return `<g data-render-field="lunar.hour.${record.branch}" data-refresh-policy="mono-static" text-anchor="middle"><title>${xml(record.branch)}时 ${xml(record.deity)} ${xml(record.category)} ${xml(record.luck)}</title><circle data-render-field="lunar.hour-marker.${record.branch}" data-refresh-policy="mono-dynamic" class="lunar-almanac-hour-ring" data-shichen-ring="${xml(record.branch)}" cx="${x}" cy="390" r="28" fill="none" stroke="#000" stroke-width="6" opacity="${highlighted}"/><text x="${x}" y="408" font-family="Fusion Pixel 12px" font-size="36" font-weight="400">${xml(record.branch)}</text><line x1="${x-24}" y1="425" x2="${x+24}" y2="425" stroke="#000" stroke-width="3" shape-rendering="crispEdges"/>${marker}<text x="${x}" y="452" dominant-baseline="middle" font-family="Fusion Pixel 12px" font-size="36" font-weight="400" fill="${color}">${xml(record.luck)}</text></g>`;
  }).join('');
  const yiText=actionLine(data.yi,10.4);
  const jiText=actionLine(data.ji,10.4);
  const currentDetail=`${current.deity} ${current.luck}`;
  const festivalSize=Math.min(28,Math.max(18,136/Math.max(1,textUnits(data.festival))));
  const festivalBadge=data.festival?`<rect data-render-field="lunar.festival-paper" data-refresh-policy="mono-static" x="556" y="128" width="142" height="50" fill="#000" shape-rendering="crispEdges"/><text data-render-field="lunar.festival" data-render-policy="vector-text" data-refresh-policy="mono-static" x="627" y="153" dominant-baseline="middle" text-anchor="middle" fill="#fff" font-family="Noto Sans SC, Microsoft YaHei, sans-serif" font-size="${festivalSize}" font-weight="700">${xml(data.festival)}</text>`:'';
  const darkDayCategory=data.dayCategory==='黑道';
  const dayCategoryPaper=darkDayCategory?`<rect data-render-field="lunar.day-category-paper" data-refresh-policy="mono-static" x="710" y="128" width="76" height="50" fill="#000" shape-rendering="crispEdges"/>`:'';
  const yiFull=data.yi.join('、');
  const jiFull=data.ji.join('、');
  const sampleAttr=data.sample?'data-lunar-almanac-sample="true"':'data-lunar-almanac-device="true" data-solar-date="'+xml(data.date)+'"';
  const source=data.sample?'sample':'lunar.render-input';
  const bind=(dependencies:string[],value:unknown)=>renderFieldBinding(source,dependencies,value,true);
  const bindings:Record<string,ReturnType<typeof renderFieldBinding>>={
    'lunar.festival-paper':bind(['festival'],!!data.festival),'lunar.yi-paper':bind([],true),'lunar.ji-paper':bind([],true),'lunar.day-category-paper':bind([],true),'lunar.rules':bind([],'rules-v1'),
    'lunar.date':bind(['lunarDate'],data.lunarDate),'lunar.year':bind(['yearGanZhi','zodiac'],[data.yearGanZhi,data.zodiac]),
    'lunar.ganzhi':bind(['monthGanZhi','dayGanZhi'],[data.monthGanZhi,data.dayGanZhi]),'lunar.festival':bind(['festival'],data.festival),'lunar.day-category':bind(['dayCategory'],data.dayCategory),'lunar.yi-label':bind([], '宜'),'lunar.ji-label':bind([], '忌'),'lunar.yi':bind(['yi'],yiText),'lunar.ji':bind(['ji'],jiText),
    'lunar.current-hour':bind(['hours','now'],current.branch),'lunar.current-hour-detail':bind(['hours','now'],currentDetail),
  };
  for(const record of data.hours){
    bindings[`lunar.hour.${record.branch}`]=bind(['hours'],{branch:record.branch,luck:record.luck});
    bindings[`lunar.hour-marker.${record.branch}`]=bind(['hours','now'],record.branch===current.branch);
  }
  const titlePrefix=data.sample?'黄历版式示例':'设备黄历';
  return `<svg lang="zh" data-layout-version="h5-vector-day-fixed-v2" ${renderFieldBindingsAttribute(bindings)} class="widget-ui-lunar-almanac" ${sampleAttr} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" role="img" aria-label="${titlePrefix}，公历${xml(data.date)}，${xml(data.lunarDate)}，1乘2格中文布局">
    <title data-almanac-title="true">${titlePrefix}：${xml(data.date)}，${xml(data.lunarDate)}</title>
    <desc data-almanac-description="true">宜：${xml(yiFull)}。忌：${xml(jiFull)}。时辰神煞与吉凶来自设备内置黄历表。</desc>
    <rect width="800" height="480" fill="#fff"/>
    <g transform="translate(0,-18)">
    <g fill="#000" font-family="Noto Sans SC, Microsoft YaHei, sans-serif">
      <text data-lunar-date="true" data-render-policy="vector-text" data-render-field="lunar.date" x="36" y="105" font-size="70" font-weight="700">${xml(data.lunarDate)}</text>
      <text data-lunar-year="true" data-render-field="lunar.year" data-render-policy="vector-text" data-refresh-policy="mono-static" x="730" y="91" text-anchor="end" font-size="35" font-weight="500">${xml(data.yearGanZhi)}年 属${xml(data.zodiac)}</text>
      <text data-lunar-ganzhi="true" data-render-field="lunar.ganzhi" data-render-policy="vector-text" data-refresh-policy="mono-static" x="36" y="171" font-size="33" font-weight="500">${xml(data.monthGanZhi)}月 ${xml(data.dayGanZhi)}日</text>
      <text data-lunar-yi="true" data-render-field="lunar.yi" data-render-policy="vector-text" data-refresh-policy="mono-static" x="108" y="251" font-size="42" font-weight="500">${xml(yiText)}</text>
      <text data-lunar-ji="true" data-render-field="lunar.ji" data-render-policy="vector-text" data-refresh-policy="mono-static" x="108" y="319" font-size="42" font-weight="500">${xml(jiText)}</text>
      <text data-current-shichen-label="true" data-render-field="lunar.current-hour" data-refresh-policy="mono-dynamic" data-font-tier="T16B" x="766" y="286" text-anchor="end" font-family="Dashboard CLFN 16" font-size="48" font-weight="700">${xml(current.branch)}时</text>
      <text data-current-shichen-detail="true" data-render-field="lunar.current-hour-detail" data-refresh-policy="mono-dynamic" x="766" y="337" text-anchor="end" font-size="28" font-weight="500">${xml(currentDetail)}</text>
    </g>
    <g>
      <rect data-render-field="lunar.yi-paper" data-refresh-policy="mono-static" x="32" y="218" width="56" height="48" fill="#000" shape-rendering="crispEdges"/>
      <text data-render-field="lunar.yi-label" data-render-policy="vector-text" data-refresh-policy="mono-static" x="60" y="242" dominant-baseline="middle" text-anchor="middle" fill="#fff" font-family="Noto Sans SC, Microsoft YaHei, sans-serif" font-size="30" font-weight="700">宜</text>
      <rect data-render-field="lunar.ji-paper" data-refresh-policy="mono-static" x="32" y="286" width="56" height="48" fill="#000" shape-rendering="crispEdges"/>
      <text data-render-field="lunar.ji-label" data-render-policy="vector-text" data-refresh-policy="mono-static" x="60" y="310" dominant-baseline="middle" text-anchor="middle" fill="#fff" font-family="Noto Sans SC, Microsoft YaHei, sans-serif" font-size="30" font-weight="700">忌</text>
      ${festivalBadge}
      ${dayCategoryPaper}
      <text data-day-category="true" data-render-field="lunar.day-category" data-render-policy="vector-text" data-refresh-policy="mono-static" x="748" y="153" dominant-baseline="middle" text-anchor="middle" fill="${darkDayCategory?'#fff':'#000'}" font-family="Noto Sans SC, Microsoft YaHei, sans-serif" font-size="28" font-weight="700">${xml(data.dayCategory)}</text>
    </g>
    <g data-render-field="lunar.rules" data-refresh-policy="mono-static" stroke="#000" stroke-width="1" shape-rendering="crispEdges"><line x1="64" y1="192" x2="736" y2="192" vector-effect="non-scaling-stroke"/><line x1="64" y1="350" x2="736" y2="350" vector-effect="non-scaling-stroke"/></g>
    <g fill="#000" font-family="Noto Sans SC, Microsoft YaHei, sans-serif">${hourCells}</g>
    </g>
  </svg>`;
}

export function lunarAlmanacUnavailableSvg(status:'waiting'|'clock-unsynchronized'|'clock-unavailable'|'out-of-range'|'table-error'|'stale'):string{
  const title=status==='clock-unsynchronized'?'设备时间尚未同步':status==='clock-unavailable'?'设备当前时间不可用':
    status==='out-of-range'?'日期超出内置表范围（2026–2050）':status==='table-error'?'设备黄历表读取失败':
    status==='stale'?'日期已切换，正在重新读取':'连接设备读取当天黄历';
  const detail=status==='waiting'?'连接并认证底座后，从固件内置数据表读取':'当前不显示过期或未确认的日期数据';
  const bindings={'lunar.status':renderFieldBinding('lunar.status',['status'],{status,title,detail},false)};
  return `<svg lang="zh" ${renderFieldBindingsAttribute(bindings)} class="widget-ui-lunar-almanac" data-lunar-almanac-unavailable="${status}" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" role="img" aria-label="${title}"><rect width="800" height="480" fill="#fff"/><g data-render-field="lunar.status" data-refresh-policy="mono-dynamic" fill="#000" font-family="Noto Sans SC, Microsoft YaHei, sans-serif" text-anchor="middle"><text x="400" y="222" font-size="38" font-weight="700">${title}</text><text x="400" y="274" font-size="24">${detail}</text></g></svg>`;
}

export function lunarAlmanacDeviceSvg(snapshot:LunarAlmanacSnapshot|undefined,now=new Date()):string{
  if(!snapshot||!snapshot.available||!snapshot.synchronized){
    const status=snapshot?.status==='ready'?'stale':snapshot?.status??'waiting';
    return lunarAlmanacUnavailableSvg(status);
  }
  const estimatedNow=lunarAlmanacEstimatedNow(snapshot)??now;
  if(!lunarAlmanacMatchesCurrentDate(snapshot))return lunarAlmanacUnavailableSvg('stale');
  const monthName=lunarDateText(snapshot.lunarMonth,snapshot.lunarDay);
  const festival=snapshot.festivals[0]??snapshot.solarTerms[0]??'';
  return cardSvg({date:snapshot.solarDate,lunarDate:monthName,yearGanZhi:snapshot.yearGanZhi,zodiac:snapshot.zodiac,
    monthGanZhi:snapshot.monthGanZhi,dayGanZhi:snapshot.dayGanZhi,festival,dayCategory:snapshot.dayDeity.category,
    yi:snapshot.yi,ji:snapshot.ji,hours:snapshot.hours},estimatedNow);
}

/** Source-backed sample used only by the compact preset thumbnail. */
export function lunarAlmanacSampleSvg(now = new Date()): string {
  return cardSvg({date:SAMPLE_DATE,...SAMPLE,dayCategory:SAMPLE.dayCategory,hours:SAMPLE_HOURS,sample:true},now);
}
