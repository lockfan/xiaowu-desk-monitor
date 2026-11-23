const FONT_PATHS=Object.freeze([
 '/fonts/NotoSansSC-date-500.ttf','/fonts/NotoSansSC-date-700.ttf',
 '/fonts/NotoSerifSC-quote-700.woff','/fonts/FusionPixel-zh-Hans-12px-monospaced.woff2',
 '/fonts/dashboard/round16.woff2','/fonts/dashboard/clfn16-bold.woff2','/fonts/dashboard/clfn24.woff2',
]);
const MAX_FONT_BYTES=4*1024*1024;
let documentSession;
export function fontRevisionSession(){
 if(documentSession!==undefined)return documentSession;
 if(typeof globalThis.crypto?.getRandomValues!=='function')return documentSession=null;
 const bytes=new Uint8Array(16);globalThis.crypto.getRandomValues(bytes);
 return documentSession=Array.from(bytes,value=>value.toString(16).padStart(2,'0')).join('');
}

/** Hash served local assets; this cannot prove which bytes a previously loaded FontFace contains. */
export async function readDashboardFontRevision(fetcher=globalThis.fetch,digest=globalThis.crypto?.subtle?.digest?.bind(globalThis.crypto.subtle)){
 if(typeof fetcher!=='function'||typeof digest!=='function')return {status:'unavailable',revision:null};
 try{
  const files=[];
  for(const path of FONT_PATHS){
   const response=await fetcher(path,{cache:'no-store'});
   if(!response.ok)throw new Error('font fetch failed');
   const length=Number(response.headers?.get('content-length')??0);
   if(length>MAX_FONT_BYTES)throw new Error('font too large');
   const bytes=await response.arrayBuffer();
   if(bytes.byteLength===0||bytes.byteLength>MAX_FONT_BYTES)throw new Error('invalid font size');
   const hash=new Uint8Array(await digest('SHA-256',bytes));
   files.push([path,Array.from(hash,value=>value.toString(16).padStart(2,'0')).join('')]);
  }
  return {status:'served-files-observed',revision:JSON.stringify(files)};
 }catch{return {status:'unavailable',revision:null};}
}

/** Unknown system font selection or missing glyphs must never authorize reuse. */
export function fontAssetsReusable(runs,diagnostics){
 return !diagnostics.some(item=>item.kind==='font-fallback')&&runs.every(run=>{
  const first=run.fontFamily.split(',')[0].trim().replace(/^['"]|['"]$/g,'');
  return ['Noto Sans SC','Noto Serif SC Quote','Fusion Pixel 12px Monospaced','Dashboard Round 16','Dashboard CLFN 16','Dashboard CLFN 24'].includes(first);
 });
}
