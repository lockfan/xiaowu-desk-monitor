/** Language actually used to draw each supported component. */
export function dashboardLayoutLanguage(widget,globalLanguage){
 if(widget.kind==='lunar_almanac')return 'zh';
 if(widget.kind==='gmail_unread')return 'en';
 const selected=widget.kind==='daily_quote'?widget.dailyQuoteLanguage:widget.language;
 return selected==='zh'||selected==='en'?selected:globalLanguage==='en'?'en':'zh';
}
