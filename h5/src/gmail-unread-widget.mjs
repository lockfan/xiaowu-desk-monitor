import {renderFieldBinding,renderFieldBindingsAttribute} from './dashboard-field-bindings.mjs';
import {dashboardNumericGlyphLayout} from './dashboard-targeted-fonts.mjs';
const escape = value => String(value).replace(/[&<>"']/g, char => ({
  '&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&#39;',
}[char]));
const LABEL_FONT_FAMILY='Noto Sans SC, sans-serif';
const LABEL_X=149;
const LABEL_TO_COUNT_GAP=30;
const LABEL_LETTER_SPACING=-3;
const COUNT_DIGIT_GAP=1;
const COUNT_DIGIT_SIZE=22;
// Keep the accepted four-digit layout independent of changing unread counts.
const LABEL_FONT_SIZE=59;
let labelMeasureContext;
function trackedWordWidth(fontSize,text){
  if(typeof document!=='undefined'){
    labelMeasureContext??=document.createElement('canvas').getContext('2d');
    if(labelMeasureContext){labelMeasureContext.font=`600 ${fontSize}px ${LABEL_FONT_FAMILY}`;return labelMeasureContext.measureText(text).width+Math.max(0,text.length-1)*LABEL_LETTER_SPACING;}
  }
  return text.length*fontSize*0.56+Math.max(0,text.length-1)*LABEL_LETTER_SPACING;
}
function naturalTextWidth(fontSize,text){
  if(typeof document!=='undefined'){
    labelMeasureContext??=document.createElement('canvas').getContext('2d');
    if(labelMeasureContext){labelMeasureContext.font=`600 ${fontSize}px ${LABEL_FONT_FAMILY}`;return labelMeasureContext.measureText(text).width;}
  }
  return text.length*fontSize*0.56;
}

/** Fixed 1×1 footprint (800×240 viewBox for the 267×80 px dashboard cell).
 * @param {{sample?: boolean, snapshot?: {status?: string, unreadCount?: number|null, stale?: boolean}}} options
 */
export function gmailUnreadWidgetSvg({sample=false,snapshot}={}){
  const hasData=!sample&&snapshot?.status==='ready'&&Number.isSafeInteger(snapshot.unreadCount);
  const unread=sample?'24':hasData?String(snapshot.unreadCount):'--';
  const label=`Unread Inbox: ${unread}`;
  const icon='<g data-render-field="gmail.icon" data-refresh-policy="mono-static" transform="translate(5.32 9.24) scale(.86)" fill="none" stroke="#111" stroke-width="8" stroke-linecap="square" stroke-linejoin="miter"><path d="M38 66h100v86H38z"/><path d="M42 72l46 37 46-37M42 148V78l46 36 46-36v70"/></g>';
  const stale=!!snapshot?.stale&&hasData;
  const aria=`Gmail, ${label}${stale?'; cached data':''}`;
  const fontSize=LABEL_FONT_SIZE;
  const labelText='Unread Inbox:';
  const firstWord='Unread',secondWord='Inbox',punctuation=':';
  const spaceWidth=naturalTextWidth(fontSize,' ');
  const firstWidth=trackedWordWidth(fontSize,firstWord),secondWidth=trackedWordWidth(fontSize,secondWord);
  const secondWordX=LABEL_X+firstWidth+spaceWidth;
  const punctuationX=secondWordX+secondWidth;
  const numberX=LABEL_X+firstWidth+spaceWidth+secondWidth+naturalTextWidth(fontSize,punctuation)+LABEL_TO_COUNT_GAP;
  const countLayout=dashboardNumericGlyphLayout(unread,COUNT_DIGIT_SIZE,COUNT_DIGIT_GAP);
  const numberMarkup=`<g data-render-field="gmail.unread-count" data-refresh-policy="mono-dynamic" aria-label="${escape(unread)}">${[...unread].map((digit,index)=>`<text x="${numberX+countLayout.positions[index]*3}" y="147" font-family="Dashboard Numeric, sans-serif" font-size="${COUNT_DIGIT_SIZE*3}" font-weight="400" font-kerning="none">${escape(digit)}</text>`).join('')}</g>`;
  const labelMarkup=`<text data-render-policy="vector-text" data-render-field="gmail.label" x="${LABEL_X}" y="147" font-size="${fontSize}" font-weight="600"><tspan letter-spacing="${LABEL_LETTER_SPACING}">${firstWord}</tspan><tspan x="${secondWordX}" letter-spacing="${LABEL_LETTER_SPACING}">${secondWord}</tspan><tspan x="${punctuationX}" letter-spacing="0">${punctuation}</tspan></text>`;
  const bindings={'gmail.icon':renderFieldBinding('gmail.layout-constants',[],'envelope-v1'),'gmail.label':renderFieldBinding('gmail.layout-constants',[],{labelText,fontSize,x:LABEL_X,letterSpacing:LABEL_LETTER_SPACING}),'gmail.unread-count':renderFieldBinding(sample?'sample':'gmail.snapshot',['status','unreadCount'],unread,sample||hasData,stale)};
  return `<svg data-layout-version="h5-bundled-vectors-v8" lang="en" ${renderFieldBindingsAttribute(bindings)} xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 240" preserveAspectRatio="xMidYMid meet" role="img" aria-label="${escape(aria)}"><rect width="800" height="240" fill="#fff"/><g fill="#111" font-family="${LABEL_FONT_FAMILY}">${icon}${labelMarkup}${numberMarkup}</g></svg>`;
}
