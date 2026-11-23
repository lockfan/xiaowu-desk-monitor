const MAX_FIELDS=64,MAX_CHARACTERS=16384;
const escape=value=>value.replace(/[&<>"']/g,char=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[char]));

/** Only explicitly selected display data belongs here. Never pass a configuration or provider snapshot. */
export function renderFieldBinding(source,dependencies,value,valid=true,stale=false){
 return {source,dependencies,value,valid,stale};
}

export function parseRenderFieldBindings(serialized){
 if(serialized===null||serialized===undefined)return {};
 if(typeof serialized!=='string'||serialized.length>MAX_CHARACTERS)throw new Error('字段绑定超过大小上限。');
 const parsed=JSON.parse(serialized);
 if(parsed?.schema!=='render-field-bindings-v1'||!parsed.fields||Array.isArray(parsed.fields)||typeof parsed.fields!=='object')throw new Error('字段绑定格式无效。');
 const entries=Object.entries(parsed.fields);
 if(entries.length>MAX_FIELDS)throw new Error('字段绑定超过数量上限。');
 for(const [id,binding] of entries){
  if(!id||id.length>128||!binding||typeof binding.source!=='string'||!binding.source||
    !Array.isArray(binding.dependencies)||!binding.dependencies.every(path=>typeof path==='string'&&path.length>0)||
    typeof binding.valid!=='boolean'||typeof binding.stale!=='boolean'||!Object.hasOwn(binding,'value'))throw new Error(`字段 ${id} 绑定无效。`);
 }
 return parsed.fields;
}

export function serializeRenderFieldBindings(fields){
 const serialized=JSON.stringify({schema:'render-field-bindings-v1',fields});
 parseRenderFieldBindings(serialized);
 return serialized;
}

export function renderFieldBindingsAttribute(fields){
 const serialized=serializeRenderFieldBindings(fields);
 return `data-field-bindings="${escape(serialized)}"`;
}

/** Compare semantic values separately from rendered regions. This does not schedule or execute display updates. */
export function compareDashboardRenderFields(previous,next){
 const key=field=>JSON.stringify([field.componentId,field.id]);
 const old=new Map((previous?.fields??[]).map(field=>[key(field),field]));
 const changes=[];
 let protectedChanged=false;
 for(const field of next.fields){
  const before=old.get(key(field));old.delete(key(field));
  const dataChanged=JSON.stringify(before?.binding)!==JSON.stringify(field.binding);
  const visualChanged=!before||before.visualRevision!==field.visualRevision;
  if(visualChanged&&(fieldRequiresBaseline(field)||fieldRequiresBaseline(before)))protectedChanged=true;
  if(dataChanged||visualChanged)changes.push({componentId:field.componentId,fieldId:field.id,dataChanged,visualChanged,
    previousRegions:before?.regions??[],regions:field.regions});
 }
 for(const field of old.values()){
  if(fieldRequiresBaseline(field))protectedChanged=true;
  changes.push({componentId:field.componentId,fieldId:field.id,dataChanged:true,visualChanged:true,previousRegions:field.regions,regions:[]});
 }
 const hasFontEvidence=Object.hasOwn(next,'fontAssetRevision')||!!previous&&Object.hasOwn(previous,'fontAssetRevision');
 const fontEvidenceInvalid=hasFontEvidence&&(!previous?.fontAssetRevision||!next.fontAssetRevision||
  !previous.fontAssetSession||!next.fontAssetSession||previous.fontAssetSession!==next.fontAssetSession||
  previous.fontAssetStatus!=='served-files-observed'||next.fontAssetStatus!=='served-files-observed'||
  previous.fontAssetRevision!==next.fontAssetRevision);
 return {requiresRebuild:!previous||protectedChanged||fontEvidenceInvalid||previous.layoutRevision!==next.layoutRevision||
  previous.typographyRevision!==next.typographyRevision||previous.width!==next.width||previous.height!==next.height,changes};
}
import {fieldRequiresBaseline} from './dashboard-draw-lifecycle.mjs';
