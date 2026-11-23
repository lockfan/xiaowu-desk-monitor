/** First appearance and subsequent updates are independent. No device operations happen here.
 * @param {{initialDraw?:string,updateMode?:string,refreshPolicy?:string,classified?:boolean}} options
 * @returns {import('./dashboard-render-model').DashboardDrawLifecycle}
 */
export function resolveDrawLifecycle({initialDraw,updateMode,refreshPolicy,classified=true}={}){
 const mapped=classified?{
  'mono-static':{initialDraw:'black',updateMode:'day-fixed'},
  'mono-dynamic':{initialDraw:'black',updateMode:'white-black'},
 }[refreshPolicy]:undefined;
 const initial=initialDraw??mapped?.initialDraw??'unclassified';
 const update=updateMode??mapped?.updateMode??'unclassified';
 if(!['black','unclassified'].includes(initial)||!['day-fixed','white-black','unclassified'].includes(update))
  throw new Error('绘制阶段策略无效。');
 if(mapped&&((initialDraw&&initial!==mapped.initialDraw)||(updateMode&&update!==mapped.updateMode)))
  throw new Error('绘制阶段策略与兼容刷新标记不一致。');
 return /** @type {import('./dashboard-render-model').DashboardDrawLifecycle} */ ({schema:'dashboard-draw-lifecycle-v1',initialDraw:initial,updateMode:update});
}

export function buildDrawStages(elements,dividers=[]){
 const stages={black:[],whiteBlack:[],unclassified:[]};
 for(const item of [...elements,...dividers]){
  const lifecycle=item.drawLifecycle;
  if(!lifecycle||lifecycle.initialDraw==='unclassified'||lifecycle.updateMode==='unclassified'){
   stages.unclassified.push(item.id);continue;
  }
  stages.black.push({elementId:item.id,coverage:'full-mono'});
  if(lifecycle.updateMode==='white-black')stages.whiteBlack.push(item.id);
 }
 return stages;
}

export function fieldRequiresBaseline(field){
 return field?.drawLifecycle?.updateMode==='day-fixed'||
  (!field?.drawLifecycle&&field?.refreshPolicy==='mono-static');
}
