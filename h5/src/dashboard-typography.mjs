import COVERAGE from './dashboard-font-coverage.json' with {type:'json'};
// Sizes are final panel pixels, never CSS viewport pixels.
export const FONT_TIERS=Object.freeze({
 T12:{family:'Dashboard Ark 12, Fusion Pixel 12px',size:12,weight:400,pixel:true},
 T16R:{family:'Dashboard Round 16',size:16,weight:400,pixel:true},
 T16S:{family:'Dashboard CLFN 16',size:16,weight:400,pixel:true},
 T16B:{family:'Dashboard CLFN 16',size:16,weight:700,pixel:true},
 T24P:{family:'Dashboard CLFN 24',size:24,weight:400,pixel:true},
 T24H:{family:'Dashboard Han Sans 24',size:24,weight:700},
 T24S:{family:'Dashboard Han Serif 24',size:24,weight:700},
 T32S:{family:'Dashboard Han Serif 32',size:32,weight:700},
 T24E:{family:'Dashboard Serif 24',size:24,weight:700},
 T32E:{family:'Dashboard Serif 32',size:32,weight:700},
 T20E:{family:'Dashboard Caption 20',size:20,weight:400},
 N16:{family:'Dashboard Numbers',size:24,weight:400},
 N48:{family:'Dashboard Numbers',size:72,weight:400},
 N64:{family:'Dashboard Numbers',size:97,weight:400},
});
export const xml=value=>String(value??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&apos;'}[c]));
export const fontStack=family=>family.split(',').map(name=>`"${name.trim().replace(/["']/g,'')}"`).join(', ');
export function tierTextValue(value,tier){
 const selected=COVERAGE[tier],ranges=typeof selected==='string'?COVERAGE[selected]:selected;
 return [...String(value??'')].map(c=>{
  const cp=c.codePointAt(0);if(/\s/.test(c))return ' ';
  let low=0,high=ranges.length-1;
  while(low<=high){const mid=(low+high)>>1,[a,b]=ranges[mid];if(cp<a)high=mid-1;else if(cp>b)low=mid+1;else return c;}
  return '□';
 }).join('');
}
let context;
export function tierWidth(value,tier,letterSpacing=0){
 const font=FONT_TIERS[tier];
 value=tierTextValue(value,tier);
 if(typeof document!=='undefined')context??=document.createElement('canvas').getContext('2d');
 const extra=Math.max(0,[...String(value)].length-1)*letterSpacing;
 if(context){context.font=`${font.weight} ${font.size}px "${font.family.split(',')[0]}"${tier==='T12'?', "Fusion Pixel 12px"':''}`;if('fontKerning' in context)context.fontKerning='none';return context.measureText(String(value)).width+extra;}
 return [...String(value)].reduce((n,c)=>n+(/[^\x00-\xff]/.test(c)?font.size:font.size*(font.pixel?.5:.52)),extra);
}
export function fitTier(value,tier,width,letterSpacing=0){
 const source=tierTextValue(value,tier);if(tierWidth(source,tier,letterSpacing)<=width)return source;
 let s='';for(const c of source){if(tierWidth(s+c+'…',tier,letterSpacing)>width)break;s+=c;}return s+'…';
}
export function text(tier,x,y,value,attrs=''){
 const f=FONT_TIERS[tier];
 value=tierTextValue(value,tier);
 attrs=attrs.replace(/(^|\s)(data-[\w-]+)(?=\s|$)/g,'$1$2=""');
 return `<text data-font-tier="${tier}" x="${x}" y="${y}" font-family='${fontStack(f.family)}' font-size="${f.size}" font-weight="${f.weight}" font-variant-numeric="tabular-nums" font-kerning="none"${f.pixel?' text-rendering="geometricPrecision"':''} ${attrs}>${xml(value)}</text>`;
}
export const PANEL_WIDTH=800/3;
let fontLoading;
export function loadTypographyFonts(){
 if(typeof document==='undefined'||!document.fonts)return Promise.reject(new Error('浏览器不支持本地字体加载'));
 return fontLoading??=Promise.all([...Object.values(FONT_TIERS).map(async f=>{
  const family=f.family.split(',')[0];
  const faces=await document.fonts.load(`${f.weight} ${f.size}px "${family}"`,'Aa0年月');
  if(!faces.some(face=>face.status==='loaded'))throw new Error(`字体加载失败：${family}`);
 }),document.fonts.load('400 12px "Fusion Pixel 12px"','热')]).then(()=>document.fonts.ready);
}
export function panel(body,height=160,attrs='',background='#fff'){
 return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${PANEL_WIDTH} ${height}" preserveAspectRatio="xMidYMid meet" ${attrs}><rect width="${PANEL_WIDTH}" height="${height}" fill="${background}"/><g fill="#111">${body}</g></svg>`;
}
export function progressBar(x,y,width,height,fraction,ink='#111',paper='#fff'){
 return `<rect x="${x+1}" y="${y+1}" width="${width-2}" height="${height-2}" fill="${paper}" stroke="${ink}" stroke-width="2"/><rect x="${x+2}" y="${y+2}" width="${Math.round((width-4)*Math.min(1,Math.max(0,fraction||0)))}" height="${height-4}" fill="${ink}"/>`;
}
