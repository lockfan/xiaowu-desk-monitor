const DEFAULT_PIXEL_BUDGET=8_000_000;

/** Samples final frame in shared field candidate rectangles. It cannot attribute pixels to a field. */
export function auditDashboardFrame(index,frame,pixelBudget=DEFAULT_PIXEL_BUDGET){
 const {width,height}=index;
 if(!Number.isSafeInteger(width)||!Number.isSafeInteger(height)||width<=0||height<=0||
    !(frame instanceof Uint8Array)||frame.length!==Math.ceil(width*height/4)||
    !Number.isSafeInteger(pixelBudget)||pixelBudget<0)throw new Error('仪表盘帧证据输入无效。');
 let visited=0;
 const fields=index.fields.map(field=>{
  const rects=[field.bounds,...(field.rasterTextBounds??[])].filter(rect=>rect&&[rect.x,rect.y,rect.width,rect.height].every(Number.isFinite)&&rect.width>0&&rect.height>0);
  if(!rects.length)return {componentId:field.componentId,fieldId:field.id,status:'no-candidate'};
  const x=Math.max(0,Math.floor(Math.min(...rects.map(r=>r.x))));
  const y=Math.max(0,Math.floor(Math.min(...rects.map(r=>r.y))));
  const right=Math.min(width,Math.ceil(Math.max(...rects.map(r=>r.x+r.width))));
  const bottom=Math.min(height,Math.ceil(Math.max(...rects.map(r=>r.y+r.height))));
  if(right<=x||bottom<=y)return {componentId:field.componentId,fieldId:field.id,status:'no-candidate'};
  const candidate={x,y,width:right-x,height:bottom-y},area=candidate.width*candidate.height;
  if(area>pixelBudget-visited)return {componentId:field.componentId,fieldId:field.id,status:'budget-exhausted',candidate};
  visited+=area;let black=0,gray=0,left=right,top=bottom,lastX=x-1,lastY=y-1;
  for(let py=y;py<bottom;py++)for(let px=x;px<right;px++){
   const pixel=py*width+px,level=(frame[pixel>>2]>>(6-2*(pixel&3)))&3;
   if(level===3)continue;if(level===0)black++;else gray++;
   left=Math.min(left,px);top=Math.min(top,py);lastX=Math.max(lastX,px);lastY=Math.max(lastY,py);
  }
  return {componentId:field.componentId,fieldId:field.id,status:'observed',candidate,blackPixels:black,grayPixels:gray,
   nonWhiteBounds:lastX>=left?{x:left,y:top,width:lastX-left+1,height:lastY-top+1}:null};
 });
 return {schema:'dashboard-frame-region-evidence-v1',attribution:'shared-region-not-field-ownership',pixelBudget,visited,fields};
}
