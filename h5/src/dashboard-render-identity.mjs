export function inheritedRenderAttribute(node,name,root){
 for(let current=node;current&&current!==root.parentElement;current=current.parentElement){
  const value=current.getAttribute(name);if(value!==null)return value;if(current===root)break;
 }
 return null;
}

/** Export-only geometric replacements must retain the source field contract. */
export function transferRenderIdentity(source,target){
 for(const name of ['data-render-element-id','data-render-field','data-refresh-policy','data-initial-draw',
  'data-update-mode','data-classification-source','data-semantic-field-explicit']){
  const value=source.getAttribute(name);if(value!==null)target.setAttribute(name,value);
 }
}

/** Each field owns its part counter; unrelated fields never shift its IDs. */
export function renderElementIdentities(nodes,root,componentId){
 const counts=new Map(),seen=new Set();
 return nodes.map((node,index)=>{
  const field=inheritedRenderAttribute(node,'data-render-field',root);
  const key=JSON.stringify([field,node.localName]);
  const ordinal=counts.get(key)??0;counts.set(key,ordinal+1);
  const explicit=node.getAttribute('data-render-element-id')||node.id;
  const localId=explicit||(field?`${field}/${node.localName}-${ordinal}`:`node-${index}`);
  const id=localId.startsWith(`${componentId}/`)?localId:`${componentId}/${localId}`;
  if(seen.has(id))throw new Error(`组件 ${componentId} 的元素 ID 重复：${id}`);
  seen.add(id);
  return {id,fieldId:field??`element:${localId}`,semanticFieldExplicit:field!==null};
 });
}
