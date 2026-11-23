/** Compare quantized frames with independent alpha candidates, not pixel ownership. */
export function auditFrameDifference(previous,next,oldFrame,newFrame,transition){
 const base={schema:'dashboard-frame-difference-v1',refreshSafe:false,meaning:'final-pixel-difference-with-independent-alpha-candidates-not-ownership'};
 if(!previous||!oldFrame)return {...base,status:'baseline-required',reason:'missing-frame'};
 if(!transition||transition.status==='baseline-required'||transition.status==='partial')return {...base,status:'baseline-required',reason:'transition-unavailable'};
 const {width,height}=next??{},pixels=width*height;
 if(!Number.isSafeInteger(width)||!Number.isSafeInteger(height)||width<=0||height<=0||pixels>384000||
  previous.width!==width||previous.height!==height||!(oldFrame instanceof Uint8Array)||!(newFrame instanceof Uint8Array)||
  oldFrame.length!==Math.ceil(pixels/4)||newFrame.length!==oldFrame.length)return {...base,status:'partial',reason:'invalid-frame'};
 const mask=new Uint8Array(pixels);let spans=0,visits=0;
 for(const index of [previous,next]){
  const lookup=new Map((index.fields??[]).map(f=>[JSON.stringify([f.componentId,f.id]),f]));
  for(const evidence of [index.textCoverageEvidence,index.graphicCoverageEvidence]){
   if(!Array.isArray(evidence?.fields))return {...base,status:'partial',reason:'missing-coverage'};
   for(const record of evidence.fields){
    if(record.status!=='observed'||!Array.isArray(record.spans)||(spans+=record.spans.length)>160000)return {...base,status:'partial',reason:'incomplete-coverage'};
    const field=lookup.get(JSON.stringify([record.componentId,record.fieldId]));
    const flag=record.componentId===null||field?.drawLifecycle?.updateMode==='day-fixed'?2:field?.drawLifecycle?.updateMode==='white-black'?1:0;
    if(!flag)continue;
    for(const span of record.spans){
     if(!Array.isArray(span)||span.length!==3||!span.every(Number.isSafeInteger))return {...base,status:'partial',reason:'invalid-coverage'};
     const [y,x1,x2]=span;if(y<0||y>=height||x1<0||x2>width||x1>=x2)return {...base,status:'partial',reason:'invalid-coverage'};
     if((visits+=x2-x1)>8_000_000)return {...base,status:'partial',reason:'coverage-budget'};
     for(let x=x1;x<x2;x++)mask[y*width+x]|=flag;
    }
   }
  }
 }
 let windowStatus='observed-within-index',windowCount=0,windowVisits=0;
 const multi=transition.multiRegionEvidence;
 if(!multi||multi.status==='partial'||!Array.isArray(multi.fields))windowStatus='partial';
 else for(const field of multi.fields){
  if(!Array.isArray(field.oldWindows)||!Array.isArray(field.newWindows)){windowStatus='partial';break;}
  for(const window of [...field.oldWindows,...field.newWindows]){
   const rect=window?.bounds;
   if(++windowCount>4096||!rect||![rect.x,rect.y,rect.width,rect.height].every(Number.isSafeInteger)||rect.x<0||rect.y<0||rect.width<=0||rect.height<=0||rect.x+rect.width>width||rect.y+rect.height>height||
     (windowVisits+=rect.width*rect.height)>8_000_000){windowStatus='partial';break;}
   for(let y=rect.y;y<rect.y+rect.height;y++)for(let x=rect.x;x<rect.x+rect.width;x++)mask[y*width+x]|=4;
  }
  if(windowStatus==='partial')break;
 }
 let changed=0,dynamicCandidateOnly=0,protectedCandidate=0,sharedCandidate=0,noCandidate=0,outsideChangedWindows=0;
 for(let p=0;p<pixels;p++){
  const shift=6-2*(p&3);if(((oldFrame[p>>2]>>shift)&3)===((newFrame[p>>2]>>shift)&3))continue;
  changed++;if(!(mask[p]&4))outsideChangedWindows++;const candidate=mask[p]&3;
  if(candidate===1)dynamicCandidateOnly++;else if(candidate===2)protectedCandidate++;else if(candidate===3)sharedCandidate++;else noCandidate++;
 }
 return {...base,status:'observed-within-index',changedPixels:changed,dynamicCandidateOnly,protectedCandidate,sharedCandidate,noCandidate,
  windowComparison:{status:windowStatus,windowCount,outsideChangedWindows:windowStatus==='observed-within-index'?outsideChangedWindows:null}};
}
