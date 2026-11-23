/** Capture current sources, not retained DOM nodes, before asynchronous export work. */
export function captureDashboardSnapshot(plan){
 return {layoutRevision:plan.layoutRevision,sources:[...plan.components]
  .sort((a,b)=>a.instanceId.localeCompare(b.instanceId))
  .map(component=>[component.instanceId,component.source.outerHTML])};
}

export function dashboardSnapshotMatches(snapshot,plan){
 return snapshot.layoutRevision===plan.layoutRevision&&
  JSON.stringify(snapshot.sources)===JSON.stringify(captureDashboardSnapshot(plan).sources);
}

export function requireFreshDashboardSnapshot(snapshot,root,readPlan){
 if(!root.isConnected||!dashboardSnapshotMatches(snapshot,readPlan()))
  throw new Error('布局或组件内容在生成期间已变化，请重新生成预览。');
}
