import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {dashboardNumericGlyphLayout,targetedVectorText} from './dashboard-targeted-fonts.mjs';
const DAY_MS = 86_400_000;
const NAME_LIMIT = 12;
const ENGLISH_PRESET_NAMES = Object.freeze({
  gaokao: {zh: '高考', en: 'College Exam', legacy: 'College Entr'},
  birthday: {zh: '生日', en: 'Birthday'},
  wedding: {zh: '结婚纪念日', en: 'Wedding', legacy: 'Wedding Anni'},
  together: {zh: '在一起', en: 'Together', legacy: 'Together Sin'},
});
export const COUNTDOWN_ICON_OPTIONS = Object.freeze([
  {value: 'hourglass', label: '沙漏'},
  {value: 'graduation', label: '毕业'},
  {value: 'cake', label: '蛋糕'},
  {value: 'rings', label: '对戒'},
  {value: 'heart', label: '爱心'},
  {value: 'star', label: '星星'},
  {value: 'calendar', label: '日历'},
]);
const ICON_VALUES = new Set(COUNTDOWN_ICON_OPTIONS.map(option => option.value));
const PRESET_ICONS = Object.freeze({countdown: 'hourglass', gaokao: 'graduation', birthday: 'cake', wedding: 'rings', together: 'heart'});

function parseDate(value) {
  if (typeof value !== 'string') return null;
  const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(value);
  if (!match) return null;
  const year = Number(match[1]);
  const month = Number(match[2]);
  const day = Number(match[3]);
  const date = new Date(0);
  date.setUTCHours(0, 0, 0, 0);
  date.setUTCFullYear(year, month - 1, day);
  if (date.getUTCFullYear() !== year || date.getUTCMonth() !== month - 1 || date.getUTCDate() !== day) return null;
  return {year, month, day, ordinal: Math.floor(date.getTime() / DAY_MS)};
}

function fromOrdinal(ordinal) {
  return new Date(ordinal * DAY_MS).toISOString().slice(0, 10);
}

export function localDateString(now = new Date()) {
  return `${String(now.getFullYear()).padStart(4, '0')}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')}`;
}

export function countdownConfigForSave(config, now = new Date()) {
  return {...config, startDate: localDateString(now)};
}

export function isGregorianDate(value) {
  return !!parseDate(value);
}

export function eventNameUnits(value) {
  let units = 0;
  for (const char of String(value ?? '')) units += /[\u2e80-\u9fff\uf900-\ufaff]/u.test(char) ? 2 : 1;
  return units;
}

export function sanitizeEventName(value) {
  const cleaned = String(value ?? '')
    .replace(/\p{Extended_Pictographic}/gu, '')
    .replace(/[\u200d\ufe0e\ufe0f\r\n\t]/gu, '');
  let result = '';
  let units = 0;
  for (const char of cleaned) {
    const next = /[\u2e80-\u9fff\uf900-\ufaff]/u.test(char) ? 2 : 1;
    if (units + next > NAME_LIMIT) break;
    result += char;
    units += next;
  }
  return result;
}

export function localizeCountdownPresetName(name, presetId) {
  const preset = ENGLISH_PRESET_NAMES[presetId];
  return preset && (name === preset.zh || name === preset.legacy) ? preset.en : name;
}

export function inferCountdownDefaults(name) {
  const text = String(name ?? '');
  if (['在一起', '相识', '认识', '恋爱', '出生'].some(word => text.includes(word))) return {repeat: true, mode: 'up'};
  if (['生日', '纪念', '周年', '结婚', '婚'].some(word => text.includes(word))) return {repeat: true, mode: 'down'};
  return {repeat: false, mode: 'down'};
}

function leapYear(year) {
  return year % 4 === 0 && (year % 100 !== 0 || year % 400 === 0);
}

function annualDate(original, year) {
  const day = original.month === 2 && original.day === 29 && !leapYear(year) ? 28 : original.day;
  return parseDate(`${String(year).padStart(4, '0')}-${String(original.month).padStart(2, '0')}-${String(day).padStart(2, '0')}`);
}

function addMonthsClamped(value, count) {
  const monthIndex = value.year * 12 + value.month - 1 + count;
  const year = Math.floor(monthIndex / 12);
  const month = monthIndex - year * 12 + 1;
  const first = parseDate(`${String(year).padStart(4, '0')}-${String(month).padStart(2, '0')}-01`);
  const nextMonth = month === 12
    ? parseDate(`${String(year + 1).padStart(4, '0')}-01-01`)
    : parseDate(`${String(year).padStart(4, '0')}-${String(month + 1).padStart(2, '0')}-01`);
  const monthLength = nextMonth.ordinal - first.ordinal;
  const day = Math.min(value.day, monthLength);
  return parseDate(`${String(year).padStart(4, '0')}-${String(month).padStart(2, '0')}-${String(day).padStart(2, '0')}`);
}

function elapsedCalendarParts(start, today) {
  let years = today.year - start.year;
  let cursor = annualDate(start, start.year + years);
  if (cursor.ordinal > today.ordinal) {
    years--;
    cursor = annualDate(start, start.year + years);
  }
  let months = Math.max(0, (today.year - cursor.year) * 12 + today.month - cursor.month);
  let monthCursor = addMonthsClamped(cursor, months);
  if (monthCursor.ordinal > today.ordinal) {
    months--;
    monthCursor = addMonthsClamped(cursor, months);
  }
  return {years, months, days: Math.max(0, today.ordinal - monthCursor.ordinal)};
}

function milestoneSet(start, elapsed, today, annualOnly = false) {
  const dayIndex = Math.floor(elapsed / 100);
  const previous = [];
  const next = annualOnly ? [] : [{ordinal: start.ordinal + (dayIndex + 1) * 100, label: `下一个 ${(dayIndex + 1) * 100} 天`, type: 'days'}];
  if (!annualOnly && dayIndex > 0) previous.push({ordinal: start.ordinal + dayIndex * 100});
  const yearDifference = today.year - start.year;
  let completedYears = Math.max(0, yearDifference);
  let anniversary = annualDate(start, start.year + completedYears);
  if (anniversary.ordinal > today.ordinal) {
    completedYears--;
    anniversary = annualDate(start, start.year + completedYears);
  }
  if (completedYears > 0) previous.push({ordinal: anniversary.ordinal});
  const nextAnniversary = annualDate(start, start.year + completedYears + 1);
  if (nextAnniversary.ordinal > today.ordinal) next.push({ordinal: nextAnniversary.ordinal, label: `距离 ${completedYears + 1} 周年`, type: 'anniversary'});
  const exact = [...previous, ...next].find(item => item.ordinal === today.ordinal);
  const future = next.sort((a, b) => a.ordinal - b.ordinal)[0];
  const past = previous.sort((a, b) => b.ordinal - a.ordinal)[0] ?? {ordinal: start.ordinal};
  return {exact, previous: past.ordinal, next: future};
}

function comma(value) {
  return Math.max(0, value).toLocaleString('en-US');
}

function isEnglish(widget) {
  if (widget?.language === 'en') return true;
  if (widget?.language === 'zh') return false;
  const locale = globalThis.document?.documentElement?.lang || globalThis.navigator?.language || 'zh-CN';
  return /^en(?:-|$)/i.test(locale);
}

function englishSide(value) {
  let match = /^(\d+)岁$/.exec(value);
  if (match) return `Age ${match[1]}`;
  match = /^第\s*(\d+)\s*年$/.exec(value);
  if (match) return `Year ${match[1]}`;
  match = /^约\s*(\d+)\s*周$/.exec(value);
  if (match) return `~${match[1]} weeks`;
  match = /^(\d+)年(\d+)(?:个月|月)$/.exec(value);
  if (match) return `${match[1]} years, ${match[2]} months`;
  match = /^(\d+)(?:个月|月)(\d+)天$/.exec(value);
  if (match) return `${match[1]} months, ${match[2]} days`;
  return value;
}

function localizeCountdownState(state, widget) {
  if (!isEnglish(widget)) return state;
  const title = localizeCountdownPresetName(state.title, widget?.presetId);
  if (!state.configured) return {...state, title: title || 'Countdown'};
  if (state.pending) return {...state, title, number: 'Waiting for sync', footerLeft: 'ESP calculates dates'};
  if (state.today) {
    const phrase = ({gaokao:'Good luck!',birthday:'Happy Birthday!',wedding:'Happy Anniversary!',together:'Happy Anniversary!'})[widget?.presetId] ?? '';
    return {...state, title, number: 'Today', footerLeft: phrase};
  }
  const side = englishSide(state.side);
  if (state.cumulative && state.milestone) {
    return {...state, title, prefix:state.unit==='周年'?'Year':'Day', unit:'', side,
      footerLeft:'Milestone reached', footerRight:''};
  }
  if (state.cumulative) {
    const dayMilestone = /^下一个\s*(\d+)\s*天$/.exec(state.footerLeft);
    const anniversary = /^距离\s*(\d+)\s*周年$/.exec(state.footerLeft);
    const remaining = /^还有\s*(\d+)\s*天$/.exec(state.footerRight);
    return {...state, title, prefix:'For', unit:'days', side,
      footerLeft:dayMilestone?`Next ${dayMilestone[1]}-day milestone`:anniversary?`${anniversary[1]}-year anniversary`:state.footerLeft,
      footerRight:remaining?`${remaining[1]} days left`:state.footerRight};
  }
  const last = /^上次\s*(\d{2}\.\d{2})$/.exec(state.footerLeft);
  const since = /^自\s*(\d{2}\.\d{2})\s*开始$/.exec(state.footerLeft);
  const elapsed = /^已过\s*(\d+)%$/.exec(state.footerRight);
  return {...state, title, prefix:'In', unit:state.days===1?'day':'days', side,
    footerLeft:last?`Last ${last[1]}`:since?`Since ${since[1]}`:state.footerLeft,
    footerRight:elapsed?`${elapsed[1]}% elapsed`:state.footerRight};
}

export function countdownDateFeedback(value, now = new Date(), language = 'zh') {
  const english = language === 'en';
  const target = parseDate(value);
  const today = parseDate(localDateString(now));
  if (!target || !today) return english?'Choose a valid Gregorian date.':'请选择有效的公历日期。';
  const distance = target.ordinal - today.ordinal;
  if (distance === 0) return english?'Today':'就是今天';
  if (english) return distance>0?`${distance} days remaining`:`${Math.abs(distance)} days elapsed`;
  return distance > 0 ? `还有 ${distance} 天` : `已过 ${Math.abs(distance)} 天`;
}

export function countdownPresetValues(presetId, now = new Date()) {
  const today = parseDate(localDateString(now));
  const june7 = parseDate(`${String(today.year).padStart(4, '0')}-06-07`);
  const examYear = june7.ordinal >= today.ordinal ? today.year : today.year + 1;
  const preset = {
    countdown: {name: '', date: today, repeat: false, mode: 'down', startDate: today, presetId: 'countdown', icon: PRESET_ICONS.countdown},
    gaokao: {name: '高考', date: annualDate({month: 6, day: 7}, examYear), repeat: false, mode: 'down', startDate: today, presetId: 'gaokao', icon: PRESET_ICONS.gaokao},
    birthday: {name: '生日', date: today, repeat: true, mode: 'down', startDate: today, presetId: 'birthday', icon: PRESET_ICONS.birthday},
    wedding: {name: '结婚纪念日', date: today, repeat: true, mode: 'down', startDate: today, presetId: 'wedding', icon: PRESET_ICONS.wedding},
    together: {name: '在一起', date: today, repeat: true, mode: 'up', startDate: today, presetId: 'together', icon: PRESET_ICONS.together},
  }[presetId];
  if (!preset) return null;
  return {...preset, date: fromOrdinal(preset.date.ordinal), startDate: fromOrdinal(preset.startDate.ordinal)};
}

export function countdownIconFor(widget = {}) {
  if (ICON_VALUES.has(widget.icon)) return widget.icon;
  if (PRESET_ICONS[widget.presetId]) return PRESET_ICONS[widget.presetId];
  const name = String(widget.name ?? '');
  if (name.includes('生日')) return 'cake';
  if (name.includes('高考')) return 'graduation';
  if (['结婚', '婚', '周年'].some(word => name.includes(word))) return 'rings';
  if (['在一起', '相识', '认识', '恋爱'].some(word => name.includes(word))) return 'heart';
  return 'hourglass';
}

function iconPaths(type) {
  if (type === 'cake') return '<path d="M8 24h32v16H8zM5 41h38v6H5zM15 20c-5-4 4-6 0-11M28 20c-5-4 4-6 0-11"/><path d="M8 30c5 5 8-5 16 0s9-5 16 0"/>';
  if (type === 'heart') return '<path d="M24 42 8 26C0 18 12 7 24 18 36 7 48 18 40 26z"/>';
  if (type === 'rings') return '<circle cx="17" cy="27" r="11"/><circle cx="31" cy="27" r="11"/><path d="m11 17 6-7 6 7M25 17l6-7 6 7"/>';
  if (type === 'graduation') return '<path d="m4 18 20-10 20 10-20 10zM12 23v10c7 6 17 6 24 0V23M44 19v13"/><circle cx="44" cy="35" r="2"/>';
  if (type === 'star') return '<path d="m24 5 5.8 12 13.2 1.8-9.5 9.2 2.3 13-11.8-6.2-11.8 6.2 2.3-13L5 18.8 18.2 17z"/>';
  if (type === 'calendar') return '<rect x="7" y="10" width="34" height="32" rx="3"/><path d="M15 6v9M33 6v9M7 20h34M15 27h5M27 27h5M15 34h5M27 34h5"/>';
  return '<path d="M10 6h28M10 42h28M13 8c0 9 11 11 11 16S13 31 13 40M35 8c0 9-11 11-11 16s11 7 11 16"/>';
}

export function countdownIconSvg(type, color = 'currentColor') {
  const icon = ICON_VALUES.has(type) ? type : 'hourglass';
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48" aria-hidden="true" fill="none" stroke="${color}" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round">${iconPaths(icon)}</svg>`;
}

export function deriveCountdownState(widget, now = new Date()) {
  const today = parseDate(localDateString(now));
  const target = parseDate(widget?.date);
  const configured = String(widget?.name ?? '').trim().length > 0 && !!today && !!target;
  const empty = {configured, reverse: false, today: false, cumulative: false, days: 0, progress: 0, title: String(widget?.name ?? '').trim(), dateLabel: '', prefix: '', number: '', unit: '天', side: '', footerLeft: '', footerRight: '', milestone: false};
  if (!configured) return empty;
  const repeat = widget.repeat === true;
  const mode = widget.mode === 'up' ? 'up' : 'down';
  const presetId = String(widget.presetId ?? '');
  let start = parseDate(widget.startDate) ?? today;
  let next = target;
  let previous = null;
  let countdown = !repeat;
  let cumulative = false;
  let remaining = target.ordinal - today.ordinal;
  if (repeat) {
    const candidate = annualDate(target, today.year);
    next = candidate.ordinal >= today.ordinal ? candidate : annualDate(target, today.year + 1);
    previous = annualDate(target, next.year - 1);
    if (target.ordinal < today.ordinal && mode === 'up') cumulative = true;
    else countdown = true;
    remaining = next.ordinal - today.ordinal;
  } else if (remaining < 0) {
    cumulative = true;
  }
  if (cumulative) {
    const cumulativeStart = repeat ? target : target;
    const days = Math.max(0, today.ordinal - cumulativeStart.ordinal);
    const annualOnly = repeat && mode === 'up';
    const marks = milestoneSet(cumulativeStart, days, today, annualOnly);
    const total = marks.next.ordinal - marks.previous;
    const progress = marks.exact ? 1 : total > 0 ? (today.ordinal - marks.previous) / total : 0;
    const elapsed = elapsedCalendarParts(cumulativeStart, today);
    const together = presetId === 'together';
    const side = elapsed.years >= 1
      ? `${elapsed.years}年${elapsed.months}${together ? '个月' : '月'}`
      : elapsed.months >= 1 ? `${elapsed.months}${together ? '个月' : '月'}${elapsed.days}天` : '';
    const exactDayMilestone = !annualOnly && days > 0 && days % 100 === 0;
    const exactAnniversary = elapsed.years > 0 && annualDate(cumulativeStart, cumulativeStart.year + elapsed.years).ordinal === today.ordinal;
    const milestone = exactDayMilestone || exactAnniversary;
    const exactValue = exactDayMilestone ? days : elapsed.years;
    const exactUnit = exactDayMilestone ? '天' : '周年';
    return {...empty, cumulative: true, reverse: milestone, days, progress: Math.max(0, Math.min(1, progress)), dateLabel: `${target.year}.${String(target.month).padStart(2, '0')}.${String(target.day).padStart(2, '0')}`, prefix: milestone ? '第' : '已', number: comma(milestone ? exactValue : days), unit: milestone ? exactUnit : '天', side, footerLeft: milestone ? '里程碑达成' : marks.next.label, footerRight: milestone ? '' : `还有 ${marks.next.ordinal - today.ordinal} 天`, milestone};
  }
  if (remaining === 0) {
    const phrase = ({gaokao: '加油！', birthday: '生日快乐', wedding: '纪念日快乐', together: '纪念日快乐'})[presetId] ?? '';
    return {...empty, reverse: true, today: true, days: 0, progress: 1, dateLabel: `${next.year}.${String(next.month).padStart(2, '0')}.${String(next.day).padStart(2, '0')}`, prefix: '', number: '就是今天', unit: '', side: '', footerLeft: phrase, footerRight: ''};
  }
  let progress = 0;
  let footerLeft = '';
  if (repeat) {
    const span = next.ordinal - previous.ordinal;
    progress = span > 0 ? (today.ordinal - previous.ordinal) / span : 0;
    footerLeft = `上次 ${String(previous.month).padStart(2, '0')}.${String(previous.day).padStart(2, '0')}`;
  } else {
    if (start.ordinal >= next.ordinal) start = parseDate(fromOrdinal(next.ordinal - 365));
    const span = next.ordinal - start.ordinal;
    progress = span > 0 ? (today.ordinal - start.ordinal) / span : 0;
    footerLeft = `自 ${String(start.month).padStart(2, '0')}.${String(start.day).padStart(2, '0')} 开始`;
  }
  const dateLabel = `${next.year}.${String(next.month).padStart(2, '0')}.${String(next.day).padStart(2, '0')}`;
  let side = '';
  if (repeat && target.ordinal < today.ordinal) {
    const yearNumber = next.year - target.year;
    side = presetId === 'birthday' ? `${yearNumber}岁` : `第 ${yearNumber} 年`;
  } else if (remaining >= 14) side = `约 ${Math.ceil(remaining / 7)} 周`;
  return {...empty, cumulative: false, reverse: remaining <= 3, today: false, days: remaining, progress: Math.max(0, Math.min(1, progress)), dateLabel, prefix: '还有', number: comma(remaining), unit: '天', side, footerLeft, footerRight: `已过 ${Math.round(Math.max(0, Math.min(1, progress)) * 100)}%`};
}

function esc(value) {
  return String(value).replace(/[&<>"']/g, char => ({'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[char]));
}

function renderSvg(state, widget, now) {
  const english = isEnglish(widget);
  const ink = state.reverse ? '#fff' : '#171717';
  const paper = state.reverse ? '#171717' : '#fff';
  const muted = state.reverse ? '#e6e6e6' : '#484848';
  const name = state.title || (english?'Countdown':'倒计时');
  const icon = countdownIconFor(widget);
  const header = `<g font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" fill="${ink}"><g data-render-field="countdown.icon" data-refresh-policy="mono-static" transform="translate(34 45) scale(.94)" stroke="${ink}" stroke-width="3.4" stroke-linecap="round" stroke-linejoin="round" fill="none">${iconPaths(icon)}</g>${targetedVectorText('T16B',96,90,name,'data-render-field="countdown.title" data-refresh-policy="mono-static"')}${state.dateLabel ? targetedVectorText('T12',764,75,state.dateLabel,`text-anchor="end" fill="${ink}" data-countdown-small="date" data-render-field="countdown.date" data-refresh-policy="mono-static"`) : ''}</g>`;
  let body;
  if (!state.configured) {
    body = `<text data-render-policy="vector-text" data-refresh-policy="mono-static" data-render-field="countdown.message" x="400" y="250" text-anchor="middle" font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" font-size="50" font-weight="500" fill="${ink}">${english?'Click to configure this event':'点击设置事件'}</text>`;
  } else if (state.pending) {
    body = `<text data-render-policy="vector-text" data-refresh-policy="mono-static" x="400" y="250" text-anchor="middle" font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" font-size="42" font-weight="500" fill="${ink}">${esc(state.number)}</text>`;
  } else if (state.today) {
    body = `<text data-render-policy="vector-text" data-refresh-policy="mono-static" data-render-field="countdown.days" x="40" y="238" font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" font-size="132" font-weight="700" fill="${ink}">${esc(state.number|| (english?'Today':'就是今天'))}</text>`;
  } else {
    const prefix = state.prefix;
    const prefixFontSize = english?38:44;
    const unitFontSize = english?38:44;
    const prefixWidth = english?[...prefix].length*34*.56:[...prefix].length*prefixFontSize;
    const number = state.number;
    const unitWidth = english?[...state.unit].length*34*.56:[...state.unit].length*unitFontSize;
    const numberX = 40 + prefixWidth + 16;
    const maxNumberWidth = 525 - prefixWidth - unitWidth - 25;
    const digitGap = 8;
    const digitGapWidth = Math.max(0,[...number].length-1)*digitGap;
    const maxGlyphWidth = dashboardNumericGlyphLayout(number,100,0).width;
    const numberSize = (maxNumberWidth-digitGapWidth) / Math.max(1,maxGlyphWidth/100);
    const fontSize = Math.max(66, Math.min(174, numberSize));
    const numberLayout = dashboardNumericGlyphLayout(number,fontSize,digitGap);
    const numberWidth = numberLayout.width;
    const unitX = numberX + numberWidth + 14;
    const togetherDuration = english && state.cumulative && widget?.presetId === 'together'
      ? /^(\d+) years, (\d+) months$/.exec(state.side)
      : null;
    const sideText = togetherDuration
      ? `<g data-countdown-small="side" data-render-field="countdown.side">${targetedVectorText('T16B',764,141,`${togetherDuration[1]} years`,`text-anchor="end" fill="${ink}"`)}${targetedVectorText('T12',764,196,`${togetherDuration[2]} months`,`text-anchor="end" fill="${ink}"`,.9)}</g>`
      : english && widget?.presetId === 'wedding' && /^Year \d+$/.test(state.side)
        ? targetedVectorText('T16B',764,141,state.side,`text-anchor="end" fill="${ink}" data-countdown-small="side" data-render-field="countdown.side"`)
        : state.side
        ? targetedVectorText('T12',764,145,state.side,`text-anchor="end" fill="${ink}" data-countdown-small="side" data-render-field="countdown.side"`)
        : '';
    const numberGlyphs=[...number].map((digit,index)=>`<tspan x="${numberX+numberLayout.positions[index]}">${esc(digit)}</tspan>`).join('');
    body = `<text data-render-policy="vector-text" data-refresh-policy="mono-static" data-render-field="countdown.prefix" x="40" y="235" font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" font-size="${prefixFontSize}" font-weight="500" fill="${ink}">${esc(prefix)}</text><text data-render-policy="vector-text" data-render-field="countdown.days" y="255" font-family="Dashboard Numeric, sans-serif" font-size="${fontSize}" font-weight="400" fill="${ink}">${numberGlyphs}</text><text data-render-policy="vector-text" data-refresh-policy="mono-static" data-render-field="countdown.unit" x="${Math.min(unitX, 620)}" y="236" font-family="Noto Sans SC, system-ui, 'Microsoft YaHei', sans-serif" font-size="${unitFontSize}" font-weight="500" fill="${ink}">${esc(state.unit)}</text>${sideText}`;
  }
  const barX = 36, barY = 316, barWidth = 728, barHeight = 36;
  const inner = Math.max(0, Math.min(1, state.progress)) * (barWidth - 12);
  const left = state.configured && state.progress > 0 ? `<rect x="${barX + 6}" y="${barY + 6}" width="${inner}" height="${barHeight - 12}" fill="${ink}"/>` : '';
  const progress = `<g data-render-field="countdown.progress" data-refresh-policy="mono-static"><rect x="${barX}" y="${barY}" width="${barWidth}" height="${barHeight}" rx="3" fill="none" stroke="${ink}" stroke-width="6"/>${left}</g>`;
  const footer = `<g fill="${ink}"><g data-render-field="countdown.footer-left">${targetedVectorText('T12',40,422,state.footerLeft,'data-countdown-small="footer-left"')}</g><g data-render-field="countdown.footer-right">${targetedVectorText('T12',760,422,state.footerRight,'text-anchor="end" data-countdown-small="footer-right"')}</g></g>`;
  const bind=(dependencies,value)=>renderFieldBinding('countdown.render-state',dependencies,value,!!state.configured&&!state.pending);
  const bindings={
    'countdown.paper':bind(['reverse'],paper),'countdown.icon':bind(['icon'],icon),
    'countdown.title':bind(['title'],name),'countdown.date':bind(['dateLabel'],state.dateLabel),
    'countdown.prefix':bind(['prefix'],state.prefix),'countdown.unit':bind(['unit'],state.unit),'countdown.side':bind(['side'],state.side),'countdown.message':bind(['configured','pending','number'],state.number),'countdown.days':bind(['number'],state.number),'countdown.progress':bind(['progress'],state.progress),
    'countdown.footer-left':bind(['footerLeft'],state.footerLeft),'countdown.footer-right':bind(['footerRight'],state.footerRight),
  };
  return `<svg lang="${english?'en':'zh'}" data-layout-version="h5-vector-day-fixed-v4" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480" preserveAspectRatio="xMidYMid meet" aria-hidden="true"><rect width="800" height="480" fill="#fff"/><rect data-render-field="countdown.paper" data-refresh-policy="mono-static" ${state.reverse?'x="12" y="12" width="776" height="456" rx="12"':'width="800" height="480"'} fill="${paper}"/>${header}${body}${progress}${footer}</svg>`;
}

export function countdownAnniversarySvg(widget, now = new Date(), deviceSnapshot) {
  const localState=deriveCountdownState(widget,now);
  const matches=deviceSnapshot!=null&&deviceSnapshot.id===widget?.id&&
    deviceSnapshot.name===String(widget?.name??'').trim()&&deviceSnapshot.date===widget?.date&&
    deviceSnapshot.startDate===(widget?.startDate??widget?.date)&&deviceSnapshot.repeat===(widget?.repeat===true)&&
    deviceSnapshot.mode===(widget?.mode==='up'?'up':'down')&&deviceSnapshot.presetId===(widget?.presetId??'');
  const state=matches&&deviceSnapshot.valid?{...localState,title:deviceSnapshot.name,dateLabel:deviceSnapshot.dateLabel,
    prefix:deviceSnapshot.prefix,number:deviceSnapshot.number,unit:deviceSnapshot.unit,
    side:widget?.presetId==='together'?localState.side:deviceSnapshot.side,
    footerLeft:!widget?.repeat&&!localState.cumulative?localState.footerLeft:deviceSnapshot.footerLeft,footerRight:deviceSnapshot.footerRight,
    progress:deviceSnapshot.progressPercent/100,reverse:deviceSnapshot.reverse,today:deviceSnapshot.today,
    configured:true}:matches?{...localState,title:deviceSnapshot.name,dateLabel:deviceSnapshot.date,
      prefix:'',number:'等待时间同步',unit:'',side:'',footerLeft:'由 ESP 计算日期',footerRight:'',progress:0,
    reverse:false,today:false,pending:true,configured:true}:localState;
  return renderSvg(localizeCountdownState(state,widget), widget, now);
}

export function countdownCatalogExample(now = new Date()) {
  const current = parseDate(localDateString(now));
  const nextJune = annualDate({month: 6, day: 7}, current.month < 6 || current.month === 6 && current.day <= 7 ? current.year : current.year + 1);
  return {name: '高考', date: fromOrdinal(nextJune.ordinal), repeat: false, mode: 'down', presetId: 'gaokao', startDate: localDateString(now)};
}
