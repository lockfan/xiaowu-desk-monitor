import {encodeAlphaRuns} from './dashboard-text';
import {compareDashboardRenderFields} from './dashboard-field-bindings.mjs';

const GRAPHIC_TAGS=new Set(['path','rect','line','circle','ellipse','polygon','polyline','image','use']);
const PROTECTED='defs,clipPath,mask,pattern,marker,linearGradient,radialGradient';

/** The source is the final export SVG. Preserve its definitions, crop and transforms. */
export function isolateGraphicSvg(source,componentId,fieldId){
 const isolated=source.cloneNode(true);
 let retained=0;
 for(const text of isolated.querySelectorAll('text'))if(!text.closest(PROTECTED))text.remove();
 for(const node of isolated.querySelectorAll('path,rect,line,circle,ellipse,polygon,polyline,image,use')){
  if(node.closest(PROTECTED))continue;
  const owner=node.closest('[data-render-component-id]')?.getAttribute('data-render-component-id')??null;
  const selected=componentId===null?
   owner===null&&node.getAttribute('data-render-element-id')===fieldId:
   owner===componentId&&node.getAttribute('data-render-field')===fieldId;
  if(!selected)node.remove();else retained++;
 }
 return {svg:isolated,retained};
}

/** Independent alpha footprints are not composited pixel ownership or a refresh mask. */
export async function collectGraphicCoverageEvidence(index,svg,loadImage,environment={}){
 const pixelBudget=8_000_000,spanBudget=40_000,fieldBudget=48;
 const targets=index.fields.filter(field=>index.elements.some(element=>element.componentId===field.componentId&&element.fieldId===field.id&&GRAPHIC_TAGS.has(element.tag)))
  .map(field=>({componentId:field.componentId,fieldId:field.id,bounds:index.components.find(c=>c.instanceId===field.componentId)?.bounds}));
 targets.push(...index.dividers.map(divider=>({componentId:null,fieldId:divider.id,bounds:divider.bounds})));
 let visited=0,usedSpans=0,attempted=0,source,context;
 try{
  const parser=environment.parse??(value=>new DOMParser().parseFromString(value,'image/svg+xml').documentElement);
  source=parser(svg);
  if(!source||source.localName!=='svg'||source.querySelector('parsererror'))throw new Error('Invalid export SVG');
  const canvas=(environment.createCanvas??(()=>document.createElement('canvas')))();canvas.width=index.width;canvas.height=index.height;
  context=canvas.getContext('2d',{willReadFrequently:true});
 }catch{/* Optional evidence must not block the existing preview. */}
 const fields=[];
 for(const target of targets){
  const base={componentId:target.componentId,fieldId:target.fieldId};
  if(!source||!context||!target.bounds){fields.push({...base,status:'unavailable'});continue;}
  const x=Math.max(0,Math.floor(target.bounds.x)),y=Math.max(0,Math.floor(target.bounds.y));
  const right=Math.min(index.width,Math.ceil(target.bounds.x+target.bounds.width));
  const bottom=Math.min(index.height,Math.ceil(target.bounds.y+target.bounds.height));
  const area=Math.max(0,right-x)*Math.max(0,bottom-y);
  if(!area){fields.push({...base,status:'outside'});continue;}
  if(attempted>=fieldBudget||area>pixelBudget-visited){fields.push({...base,status:'budget-exhausted'});continue;}
  attempted++;visited+=area;
  try{
   const isolated=isolateGraphicSvg(source,target.componentId,target.fieldId);
   if(!isolated.retained){fields.push({...base,status:'not-found'});continue;}
   const serialized=(environment.serialize??(value=>new XMLSerializer().serializeToString(value)))(isolated.svg);
   const image=await loadImage(serialized);
   context.clearRect(0,0,index.width,index.height);context.imageSmoothingEnabled=false;
   context.drawImage(image,0,0,index.width,index.height);
   const rgba=context.getImageData(x,y,right-x,bottom-y).data;
   const result=encodeAlphaRuns(rgba,right-x,bottom-y,x,y,spanBudget-usedSpans);
   usedSpans+=result.spans.length;fields.push({...base,...result});
  }catch{fields.push({...base,status:'unavailable'});}
 }
 return {schema:'isolated-graphic-alpha-v1',meaning:'alpha-coverage-not-composited-ownership',
  excludes:'all-svg-text-and-canvas-text',pixelBudget,spanBudget,fieldBudget,visited,usedSpans,fields};
}

export function compareDividerCoverage(textEvidence,graphicEvidence){
 const dividers=graphicEvidence.fields.filter(field=>field.componentId===null);
 const other=[...textEvidence.fields.map(field=>({...field,source:'text'})),
  ...graphicEvidence.fields.filter(field=>field.componentId!==null).map(field=>({...field,source:'graphic'}))];
 const complete=[...dividers,...other].every(field=>field.status==='observed');
 const hits=[];let truncated=false;
 for(const divider of dividers.filter(field=>field.status==='observed')){
  const lines=new Map();for(const [y,x1,x2] of divider.spans){const row=lines.get(y)??[];row.push([x1,x2]);lines.set(y,row);}
  for(const field of other.filter(item=>item.status==='observed')){
   let pixels=0;for(const [y,x1,x2] of field.spans)for(const [a,b] of lines.get(y)??[])pixels+=Math.max(0,Math.min(x2,b)-Math.max(x1,a));
   if(pixels){if(hits.length<1000)hits.push({componentId:field.componentId,fieldId:field.fieldId,source:field.source,dividerId:divider.fieldId,alphaOverlapPixels:pixels});else truncated=true;}
  }
 }
 return {schema:'divider-alpha-overlap-v1',meaning:'independent-alpha-overlap-not-visible-collision',
  scope:'indexed-graphics-and-extracted-text-only',status:complete&&!truncated?'observed-within-index':'partial',hits,truncated};
}

/** Conservative audit only; never authorizes an actual display update. */
export function compareUpdateProtection(index,textEvidence,graphicEvidence){
 const key=(componentId,fieldId)=>JSON.stringify([componentId,fieldId]);
 const records=[...textEvidence.fields,...graphicEvidence.fields.filter(field=>field.componentId!==null)];
 const indexed=new Map(index.fields.map(field=>[key(field.componentId,field.id),field]));
 const seenText=new Set(textEvidence.fields.filter(r=>r.status==='observed').map(r=>key(r.componentId,r.fieldId)));
 const seenGraphic=new Set(graphicEvidence.fields.filter(r=>r.componentId!==null&&r.status==='observed').map(r=>key(r.componentId,r.fieldId)));
 let complete=records.every(r=>r.status==='observed');
 for(const divider of index.dividers??[])if(!graphicEvidence.fields.some(r=>r.componentId===null&&r.fieldId===divider.id&&r.status==='observed'))complete=false;
 for(const field of index.fields){
  const id=key(field.componentId,field.id);
  if(index.elements.some(e=>e.componentId===field.componentId&&e.fieldId===field.id&&(e.tag==='text'||e.tag==='tspan'))&&!field.rasterText?.length)complete=false;
  if(field.rasterText?.length&&!seenText.has(id))complete=false;
  if(index.elements.some(e=>e.componentId===field.componentId&&e.fieldId===field.id&&GRAPHIC_TAGS.has(e.tag))&&!seenGraphic.has(id))complete=false;
 }
 const protectedRows=new Map(),allProtectedRows=new Map();
 for(const record of records){
  const field=indexed.get(key(record.componentId,record.fieldId));
  if(record.status!=='observed'||field?.drawLifecycle?.updateMode!=='day-fixed')continue;
  for(const [y,x1,x2] of record.spans){const rowKey=JSON.stringify([record.componentId,y]);const row=protectedRows.get(rowKey)??[];row.push([x1,x2,record.fieldId]);protectedRows.set(rowKey,row);
   const all=allProtectedRows.get(y)??[];all.push([x1,x2,record.componentId,record.fieldId]);allProtectedRows.set(y,all);}
 }
 for(const divider of graphicEvidence.fields.filter(r=>r.componentId===null)){
  if(divider.status!=='observed'){complete=false;continue;}
  for(const [y,x1,x2] of divider.spans){const row=allProtectedRows.get(y)??[];row.push([x1,x2,null,divider.fieldId]);allProtectedRows.set(y,row);}
 }
 const pairs=new Map();let comparisons=0,limited=false;
 outer:for(const record of records){
  const field=indexed.get(key(record.componentId,record.fieldId));
  if(record.status!=='observed'||field?.drawLifecycle?.updateMode!=='white-black')continue;
  for(const [y,x1,x2] of record.spans)for(const [a,b,protectedField] of protectedRows.get(JSON.stringify([record.componentId,y]))??[]){
   if(++comparisons>1_000_000){limited=true;break outer;}
   if(record.fieldId!==protectedField&&x1<b&&a<x2){
    const id=JSON.stringify([record.componentId,record.fieldId,protectedField]);
    if(!pairs.has(id)&&pairs.size>=1000){limited=true;break outer;}
    pairs.set(id,{componentId:record.componentId,dynamicField:record.fieldId,protectedField});
   }
  }
 }
 const windows=new Map();
 for(const field of index.fields){
  if(field.drawLifecycle?.updateMode!=='white-black')continue;
  const id=key(field.componentId,field.id);let left=Infinity,top=Infinity,right=-Infinity,bottom=-Infinity;
  const add=(x1,y1,x2,y2)=>{left=Math.min(left,x1);top=Math.min(top,y1);right=Math.max(right,x2);bottom=Math.max(bottom,y2);};
  for(const rect of [field.bounds,...(field.rasterTextBounds??[])])if(rect&&rect.width>0&&rect.height>0)add(rect.x,rect.y,rect.x+rect.width,rect.y+rect.height);
  for(const record of records)if(key(record.componentId,record.fieldId)===id&&record.status==='observed')for(const [y,x1,x2] of record.spans)add(x1,y,x2,y+1);
  if(!Number.isFinite(left))continue;
  const startX=Math.max(0,Math.floor(left/8)*8),endX=Math.min(index.width??Infinity,Math.ceil(right/8)*8);
  for(let y=Math.max(0,Math.floor(top));!limited&&y<Math.min(index.height??Infinity,Math.ceil(bottom));y++)for(const [a,b,componentId,protectedField] of allProtectedRows.get(y)??[]){
   if(++comparisons>1_000_000){limited=true;break;}
   if(startX<b&&a<endX){const pair=JSON.stringify([field.componentId,field.id,componentId,protectedField]);
    if(!windows.has(pair)&&windows.size>=1000){limited=true;break;}
    windows.set(pair,{componentId:field.componentId,dynamicField:field.id,protectedComponentId:componentId,protectedField});}
  }
  if(limited)break;
 }
 // Separate candidate rectangles expose when a field's union covers unrelated
 // protected content. They are evidence only, not a refresh plan or mask.
 const splitWindows=[];let splitComparisons=0,splitLimited=false,splitIncomplete=!complete;
 split:for(const field of index.fields){
  if(field.drawLifecycle?.updateMode!=='white-black')continue;
  const rects=[...(field.regions??[]),...(field.rasterTextBounds??[])];
  if(!rects.length){splitIncomplete=true;continue;}
  for(const rect of rects){
   if(!rect||![rect.x,rect.y,rect.width,rect.height].every(Number.isFinite)||rect.width<=0||rect.height<=0){splitIncomplete=true;continue;}
   if(splitWindows.length>=2048){splitLimited=true;break split;}
   const x=Math.max(0,Math.floor(rect.x/8)*8),right=Math.min(index.width??Infinity,Math.ceil((rect.x+rect.width)/8)*8);
   const y=Math.max(0,Math.floor(rect.y)),bottom=Math.min(index.height??Infinity,Math.ceil(rect.y+rect.height));
   if(!Number.isFinite(right)||!Number.isFinite(bottom)||right<=x||bottom<=y){splitIncomplete=true;continue;}
   const hits=new Map();
   for(let row=y;row<bottom;row++)for(const [a,b,componentId,protectedField] of allProtectedRows.get(row)??[]){
    if(++splitComparisons>1_000_000){splitLimited=true;break;}
    if(x<b&&a<right)hits.set(JSON.stringify([componentId,protectedField]),{protectedComponentId:componentId,protectedField});
   }
   splitWindows.push({componentId:field.componentId,dynamicField:field.id,bounds:{x,y,width:right-x,height:bottom-y},risks:[...hits.values()]});
   if(splitLimited)break split;
  }
 }
 return {schema:'update-protection-alpha-v1',meaning:'independent-alpha-overlap-not-final-pixel-ownership',
  status:complete&&!limited?'observed-within-index':'partial',refreshSafe:false,oldLocationsIncluded:false,
  comparisons,limited,overlaps:[...pairs.values()],alignedWindowRisks:[...windows.values()],
  splitWindowEvidence:{status:splitIncomplete||splitLimited?'partial':'observed-within-index',meaning:'independent-candidate-rectangles-not-a-refresh-plan',refreshSafe:false,comparisons:splitComparisons,limited:splitLimited,windows:splitWindows}};
}

/** Audit both historical and current coverage. This remains non-executable evidence. */
export function compareProtectionTransition(previous,next){
 const empty={schema:'update-protection-transition-v1',refreshSafe:false,oldLocationsIncluded:false};
 if(!previous||!next)return {...empty,status:'baseline-required',reason:'missing-index',changes:[]};
 const valid=index=>{
  if(!Number.isSafeInteger(index.width)||!Number.isSafeInteger(index.height)||index.width<=0||index.height<=0||
   typeof index.layoutRevision!=='string'||typeof index.typographyRevision!=='string'||
   !Array.isArray(index.fields)||!Array.isArray(index.elements)||!Array.isArray(index.dividers)||!Array.isArray(index.contractIssues))return false;
  const keys=new Set();
  for(const field of index.fields){
   if(typeof field.componentId!=='string'||!field.componentId||typeof field.id!=='string'||!field.id||
    typeof field.visualRevision!=='string'||!field.visualRevision||!Array.isArray(field.rasterText)||
    field.drawLifecycle?.initialDraw!=='black'||
    !['day-fixed','white-black'].includes(field.drawLifecycle?.updateMode))return false;
   const id=JSON.stringify([field.componentId,field.id]);if(keys.has(id))return false;keys.add(id);
  }
  return true;
 };
 if(!valid(previous)||!valid(next))return {...empty,status:'partial',reason:'invalid-index',changes:[]};
 const comparison=compareDashboardRenderFields(previous,next);
 if(!previous.fontAssetRevision||!next.fontAssetRevision||!previous.fontAssetSession||!next.fontAssetSession||
   previous.fontAssetStatus!=='served-files-observed'||next.fontAssetStatus!=='served-files-observed')
  return {...empty,status:'baseline-required',reason:'unverified-font-assets',changes:comparison.changes};
 if(comparison.requiresRebuild)return {...empty,status:'baseline-required',reason:'layout-font-or-fixed-content-changed',changes:comparison.changes};
 if(previous.contractIssues.length||next.contractIssues.length)return {...empty,status:'partial',reason:'unresolved-contract-issues',changes:comparison.changes};
 if(!Array.isArray(previous.textCoverageEvidence?.fields)||!Array.isArray(previous.graphicCoverageEvidence?.fields)||
    !Array.isArray(next.textCoverageEvidence?.fields)||!Array.isArray(next.graphicCoverageEvidence?.fields))
  return {...empty,status:'partial',reason:'missing-coverage',changes:comparison.changes};
 const validEvidence=(evidence,index)=>{
  if(evidence.fields.length>2048)return false;
  const ids=new Set();let totalSpans=0;
  for(const record of evidence.fields){
   if(!record||!(record.componentId===null||typeof record.componentId==='string')||typeof record.fieldId!=='string'||
    !['observed','unavailable','budget-exhausted','span-limit','outside','not-found'].includes(record.status))return false;
   const id=JSON.stringify([record.componentId,record.fieldId]);if(ids.has(id))return false;ids.add(id);
   if(record.status!=='observed')continue;
   if(!Array.isArray(record.spans)||(totalSpans+=record.spans.length)>40000)return false;
   for(const span of record.spans)if(!Array.isArray(span)||span.length!==3||!span.every(Number.isSafeInteger)||
    span[0]<0||span[0]>=index.height||span[1]<0||span[2]>index.width||span[1]>=span[2])return false;
  }
  return true;
 };
 if(!validEvidence(previous.textCoverageEvidence,previous)||!validEvidence(previous.graphicCoverageEvidence,previous)||
    !validEvidence(next.textCoverageEvidence,next)||!validEvidence(next.graphicCoverageEvidence,next))
  return {...empty,status:'partial',reason:'invalid-coverage',changes:comparison.changes};
 const oldRisk=compareUpdateProtection(previous,previous.textCoverageEvidence,previous.graphicCoverageEvidence);
 const newRisk=compareUpdateProtection(next,next.textCoverageEvidence,next.graphicCoverageEvidence);
 const changed=new Set(comparison.changes.filter(change=>change.visualChanged).map(change=>JSON.stringify([change.componentId,change.fieldId])));
 const select=risks=>risks.filter(risk=>changed.has(JSON.stringify([risk.componentId,risk.dynamicField])));
 const oldRisks=select(oldRisk.alignedWindowRisks),newRisks=select(newRisk.alignedWindowRisks);
 const oldFields=new Map(previous.fields.map(field=>[JSON.stringify([field.componentId,field.id]),field]));
 const newFields=new Map(next.fields.map(field=>[JSON.stringify([field.componentId,field.id]),field]));
 const oldWindows=select(oldRisk.splitWindowEvidence.windows),newWindows=select(newRisk.splitWindowEvidence.windows);
 const multiFields=[];let multiIncomplete=oldRisk.splitWindowEvidence.status!=='observed-within-index'||newRisk.splitWindowEvidence.status!=='observed-within-index';
 for(const id of changed){
  const before=oldFields.get(id),after=newFields.get(id);
  if(before?.drawLifecycle?.updateMode!=='white-black'&&after?.drawLifecycle?.updateMode!=='white-black')continue;
  const [componentId,fieldId]=JSON.parse(id);
  const old=oldWindows.filter(window=>window.componentId===componentId&&window.dynamicField===fieldId);
  const current=newWindows.filter(window=>window.componentId===componentId&&window.dynamicField===fieldId);
  if((before&&!old.length)||(after&&!current.length))multiIncomplete=true;
  multiFields.push({componentId,fieldId,oldWindows:old.map(({bounds,risks})=>({bounds,risks})),newWindows:current.map(({bounds,risks})=>({bounds,risks}))});
 }
 const multiRisk=multiFields.some(field=>[...field.oldWindows,...field.newWindows].some(window=>window.risks.length));
 const multiRegionEvidence={schema:'update-protection-multiregion-v1',meaning:'old-and-new-candidate-union-not-a-refresh-plan',refreshSafe:false,
  status:multiIncomplete?'partial':multiRisk?'risk-observed':'no-risk-observed',fields:multiFields};
 // If a caller merges old and new regions, the intervening area can hit a
 // protected element even when the two separate rectangles do not.
 const idOf=field=>JSON.stringify([field.componentId,field.id]);
 const oldById=new Map(previous.fields.map(field=>[idOf(field),field]));
 const nextIds=new Set(next.fields.map(idOf));
 const fields=[...next.fields,...previous.fields.filter(field=>!nextIds.has(idOf(field)))].map(field=>{
  const old=oldById.get(idOf(field));if(!old||!changed.has(idOf(field))||field.drawLifecycle.updateMode!=='white-black')return field;
  const rectangles=[old.bounds,field.bounds].filter(rect=>rect&&rect.width>0&&rect.height>0);
  if(!rectangles.length)return field;
  const x=Math.min(...rectangles.map(rect=>rect.x)),y=Math.min(...rectangles.map(rect=>rect.y));
  const right=Math.max(...rectangles.map(rect=>rect.x+rect.width)),bottom=Math.max(...rectangles.map(rect=>rect.y+rect.height));
  return {...field,bounds:{x,y,width:right-x,height:bottom-y},rasterTextBounds:[...(old.rasterTextBounds??[]),...(field.rasterTextBounds??[])]};
 });
 const mergedRisk=compareUpdateProtection({...next,fields},
  {fields:[...previous.textCoverageEvidence.fields,...next.textCoverageEvidence.fields]},
  {fields:[...previous.graphicCoverageEvidence.fields,...next.graphicCoverageEvidence.fields]});
 const mergedRisks=select(mergedRisk.alignedWindowRisks);
 const partial=oldRisk.status!=='observed-within-index'||newRisk.status!=='observed-within-index'||mergedRisk.status!=='observed-within-index';
 return {schema:'update-protection-transition-v1',refreshSafe:false,oldLocationsIncluded:true,
  status:partial?'partial':oldRisks.length||newRisks.length||mergedRisks.length?'risk-observed':'no-risk-observed',
  reason:partial?'incomplete-coverage':null,changes:comparison.changes,oldRisks,newRisks,mergedRisks,multiRegionEvidence};
}
