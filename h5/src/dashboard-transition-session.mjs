/** A page-local diagnostic baseline; publication failures never advance it. */
export function createDashboardTransitionSession(compareProtectionTransition,auditFrameDifference){
 let previous=null,previousFrame=null;
 return {
  publish(index,publishIndex,frame){
   index.updateProtectionTransition=compareProtectionTransition(previous,index);
   if(auditFrameDifference)index.frameDifferenceEvidence=auditFrameDifference(previous,index,previousFrame,frame,index.updateProtectionTransition);
   publishIndex(index);
   previous=index;
   previousFrame=frame instanceof Uint8Array?frame.slice():null;
   return index.updateProtectionTransition;
  },
 };
}

export function describeDashboardTransition(result){
 if(result?.reason==='missing-index')return '已建立比较基线；保持页面打开，待字段变化后再次生成。';
 if(result?.reason==='unverified-font-assets')return '字体存在未验证回退，不能比较更新区域。';
 if(result?.status==='baseline-required')return '布局、语言、字体或固定内容已变化，请以本次画面建立新基线。';
 if(result?.status==='partial'||result?.multiRegionEvidence?.status==='partial')return '更新区域证据不完整，不能判断保护区风险。';
 const multi=result?.multiRegionEvidence;
 if(!multi)return '更新区域尚未完成比较。';
 if(!multi.fields.length)return '本次没有动态字段画面变化；等待数据变化后再次生成。';
 return multi.status==='risk-observed'?`已比较 ${multi.fields.length} 个变化字段，部分候选区域触及保护区；详见索引。`:
  `已比较 ${multi.fields.length} 个变化字段，候选区域未观察到保护区交叠；详见索引。`;
}
