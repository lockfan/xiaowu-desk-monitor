// Dashboard configuration is loaded from ESP. These helpers only operate on
// the in-memory snapshot and never read or write browser storage.
export const defaults = () => ({version:1, mode:'photos', agendaSourceMode:'manual_http', widgets:[]});
export const kinds = {clock:'时间日期',lunar_almanac:'农历黄历',agenda_today:'今日待办',countdown_anniversary:'倒计时 / 纪念日',calendar:'日历',weather:'天气',bambu:'Bambu 打印机',ai_usage:'AI 使用量',gmail_unread:'Gmail 未读数',daily_quote:'一言（每日一句）',forecast:'逐时天气（已合并）',note:'备忘（旧版）',blank:'留白'};
export function fits(widgets, candidate, ignore = candidate.id) {
 return Number.isInteger(candidate.col)&&Number.isInteger(candidate.row)&&Number.isInteger(candidate.w)&&Number.isInteger(candidate.h)&&candidate.w>=1&&candidate.w<=3&&candidate.h>=1&&candidate.h<=6&&candidate.col>=1&&candidate.col+candidate.w<=4&&candidate.row>=1&&candidate.row+candidate.h<=7&&!widgets.some(v=>v.id!==ignore&&candidate.col<v.col+v.w&&candidate.col+candidate.w>v.col&&candidate.row<v.row+v.h&&candidate.row+candidate.h>v.row);
}
export function move(widgets,id,col,row) {
 const original=widgets.find(v=>v.id===id); if(!original)return null;
 const candidate={...original,col,row};
 if(fits(widgets,candidate))return widgets.map(v=>v.id===id?candidate:{...v});
 const other=widgets.find(v=>v.id!==id&&v.col===col&&v.row===row&&v.w===original.w&&v.h===original.h);
 if(!other)return null;
 const swapped=widgets.map(v=>v.id===id?candidate:v.id===other.id?{...v,col:original.col,row:original.row}:{...v});
 return swapped.every(v=>fits(swapped,v))?swapped:null;
}
