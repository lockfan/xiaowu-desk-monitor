import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {dashboardNumericGlyphLayout} from './dashboard-targeted-fonts.mjs';
export interface DashboardCalendarData {
  label: string;
  today: number;
  offset: number;
  count: number;
  language: 'zh' | 'en';
}

const WIDTH = 267;
const HEIGHT = 240;
const escapeXml = (value: string) => value.replace(/[&<>"']/g, character => ({
  '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&apos;',
}[character]!));
const numericFontMarkup = (value: string) => escapeXml(value).replace(/([0-9]+)/g, '<tspan font-family="Dashboard Numeric, sans-serif">$1</tspan>');

export function dashboardCalendarSvg(data: DashboardCalendarData): string {
  const weekdays = data.language === 'en' ? ['Mo', 'Tu', 'We', 'Th', 'Fr', 'Sa', 'Su'] : ['一', '二', '三', '四', '五', '六', '日'];
  const days = [...Array(data.offset).fill(''), ...Array.from({length: data.count}, (_, index) => String(index + 1))];
  const cells = [
    ...weekdays.map((text, index) => ({text, weekday: true, today: false, index})),
    ...days.map((text, index) => ({text, weekday: false, today: Number(text) === data.today, index: index + weekdays.length})),
  ];
  const margin = 8;
  const cellWidth = (WIDTH - margin * 2) / 7;
  const firstBaseline = 70;
  const rowHeight = 26;
  const bindings:Record<string,ReturnType<typeof renderFieldBinding>>={
    'calendar.rule':renderFieldBinding('calendar.layout-constants',[],'rule-v1'),
    'calendar.title':renderFieldBinding('calendar.render-input',['label','language'],data.label,true),
  };
  const labels = cells.map(cell => {
    if (!cell.text) return '';
    const row = Math.floor(cell.index / 7);
    const column = cell.index % 7;
    const x = Math.round(margin + cellWidth * (column + 0.5));
    const baseline = Math.round(firstBaseline + rowHeight * row);
    const dayGlyphs=cell.weekday?null:dashboardNumericGlyphLayout(cell.text,16,0);
    const circle = cell.today
      ? `<circle data-render-field="calendar.today.${cell.text}" data-refresh-policy="mono-static" cx="${x}" cy="${baseline - 5}" r="13" fill="none" stroke="#111" stroke-width="2"/>`
      : '';
    const field=cell.weekday?`calendar.weekday.${cell.index}`:`calendar.day.${cell.text}`;
    const policy='mono-static';
    bindings[field]=renderFieldBinding('calendar.render-input',['offset','count','today','language'],{text:cell.text},true);
    if(cell.today)bindings[`calendar.today.${cell.text}`]=renderFieldBinding('calendar.render-input',['today'],true,true);
    const dayMarkup=dayGlyphs
      ? [...cell.text].map((digit,index)=>`<tspan x="${x-dayGlyphs.width/2+dayGlyphs.positions[index]}">${escapeXml(digit)}</tspan>`).join('')
      : escapeXml(cell.text);
    return `<g data-render-field="${field}" >${circle}<text data-render-policy="vector-text" data-refresh-policy="${policy}" x="${x}" y="${baseline}" text-anchor="${cell.weekday?'middle':'start'}" font-family="${cell.weekday?'Noto Sans SC, sans-serif':'Dashboard Numeric, sans-serif'}" font-size="16" font-weight="400" fill="#111">${dayMarkup}</text></g>`;
  }).join('');
  const safeLabel = escapeXml(data.label);
  return `<svg lang="${data.language}" data-layout-version="h5-vector-day-fixed-v2" ${renderFieldBindingsAttribute(bindings)} class="widget-ui-calendar" xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${WIDTH} ${HEIGHT}" role="img" aria-label="${safeLabel}"><rect width="${WIDTH}" height="${HEIGHT}" fill="#fff"/><text data-render-policy="vector-text" data-render-field="calendar.title" x="${Math.round(WIDTH / 2)}" y="25" text-anchor="middle" font-family="Noto Sans SC, sans-serif" font-size="18" font-weight="500" fill="#111">${numericFontMarkup(data.label)}</text><line data-render-field="calendar.rule" data-refresh-policy="mono-static" x1="8" y1="34" x2="259" y2="34" stroke="#111" stroke-width="1" shape-rendering="crispEdges"/>${labels}</svg>`;
}
