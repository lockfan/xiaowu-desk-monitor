// Opt-in replacements only. SVG coordinates remain in the legacy 800x480 space.
export const TARGET_FONTS=Object.freeze({
 T12:{size:12,weight:400,family:'"Fusion Pixel 12px Monospaced"'},
 T16R:{size:16,weight:400,family:'"Dashboard Round 16"'},
 T16B:{size:16,weight:700,family:'"Dashboard CLFN 16"'},
 T24P:{size:24,weight:400,family:'"Dashboard CLFN 24"'},
});
let context;
let numericContext;
export function dashboardNumericGlyphLayout(value,size,gap=0){
 const chars=[...String(value)];
 if(!chars.length)return {positions:[],width:0};
 if(typeof document!=='undefined')numericContext??=document.createElement('canvas').getContext('2d');
 if(!numericContext)return {positions:chars.map((_,index)=>index*size*.72),width:chars.length*size*.72+gap*(chars.length-1)};
 numericContext.font=`400 ${size}px "Dashboard Numeric"`;numericContext.fontKerning='none';
 const metrics=chars.map(char=>numericContext.measureText(char));
 const left=metrics.map(metric=>Number.isFinite(metric.actualBoundingBoxLeft)?metric.actualBoundingBoxLeft:0);
 const right=metrics.map(metric=>Number.isFinite(metric.actualBoundingBoxRight)?metric.actualBoundingBoxRight:metric.width);
 const positions=[left[0]];
 for(let index=1;index<chars.length;index++)positions.push(positions[index-1]+right[index-1]+gap+left[index]);
 return {positions,width:positions.at(-1)+right.at(-1)};
}
export function dashboardNumericTextWidth(value,size){
 if(typeof document!=='undefined')numericContext??=document.createElement('canvas').getContext('2d');
 if(numericContext){numericContext.font=`400 ${size}px "Dashboard Numeric"`;numericContext.fontKerning='none';return numericContext.measureText(String(value)).width;}
 return [...String(value)].length*size*.72;
}
export function targetedWidth(value,tier){
 const f=TARGET_FONTS[tier];
 if(typeof document!=='undefined')context??=document.createElement('canvas').getContext('2d');
 if(context){context.font=`${f.weight} ${f.size}px ${f.family}`;context.fontKerning='none';return context.measureText(String(value)).width*3;}
 return [...String(value)].reduce((n,c)=>n+(/[^\x00-\xff]/.test(c)?f.size:f.size/2),0)*3;
}
export function targetedText(tier,x,y,value,attrs='',sizeMultiplier=1){
 const f=TARGET_FONTS[tier],safe=String(value).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&apos;'}[c]));
 return `<text data-font-tier="${tier}" x="${x}" y="${y}" font-family='${f.family}' font-size="${f.size*3*sizeMultiplier}" font-weight="${f.weight}" ${attrs}>${safe}</text>`;
}
/** Preserve the previous SVG size and anchors while replacing its native font. */
export function targetedVectorText(tier,x,y,value,attrs='',sizeMultiplier=1){
 const f=TARGET_FONTS[tier],safe=String(value).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&apos;'}[c]));
 const attributes=attrs.replace(/\s*data-refresh-policy="[^"]*"/g,'');
 return `<text data-render-policy="vector-text" data-refresh-policy="mono-static" x="${x}" y="${y}" font-family="Noto Sans SC, sans-serif" font-size="${f.size*3*sizeMultiplier}" font-weight="${f.weight}" ${attributes}>${safe}</text>`;
}
export function targetedInkDescent(value,tier){
 const f=TARGET_FONTS[tier];
 if(typeof document!=='undefined')context??=document.createElement('canvas').getContext('2d');
 if(!context)return /[^\x00-\xff]/.test(String(value))?6:0;
 context.font=`${f.weight} ${f.size}px ${f.family}`;context.fontKerning='none';
 const descent=context.measureText(String(value)).actualBoundingBoxDescent;
 return Number.isFinite(descent)?Math.max(0,descent)*3:0;
}
export function targetedInkCenterOffset(value,tier){
 const f=TARGET_FONTS[tier];
 if(typeof document!=='undefined')context??=document.createElement('canvas').getContext('2d');
 if(!context)return -f.size*1.2;
 context.font=`${f.weight} ${f.size}px ${f.family}`;context.fontKerning='none';
 const metrics=context.measureText(String(value));
 const ascent=metrics.actualBoundingBoxAscent,descent=metrics.actualBoundingBoxDescent;
 return Number.isFinite(ascent)&&Number.isFinite(descent)?(descent-ascent)*1.5:-f.size*1.2;
}
let loaded;
export function loadTargetedFonts(){
 return loaded??=Promise.all([...Object.values(TARGET_FONTS).map(async f=>{
  const faces=await document.fonts.load(`${f.weight} ${f.size}px ${f.family}`,'Aa0年月');
  if(!faces.length)throw new Error(`指定字体加载失败：${f.family}`);
 }),document.fonts.load('400 80px "Dashboard Numeric"','0123456789-,').then(faces=>{
  if(!faces.length)throw new Error('指定字体加载失败：Dashboard Numeric');
 })]);
}
