import {dashboardCellBounds, dashboardGridEdges, DASHBOARD_GRID_COLUMNS, DASHBOARD_GRID_ROWS} from './dashboard-grid';
import {parseRenderFieldBindings} from './dashboard-field-bindings.mjs';
import {resolveDrawLifecycle,buildDrawStages} from './dashboard-draw-lifecycle.mjs';
import {renderElementIdentities} from './dashboard-render-identity.mjs';
import type {DashboardTextRun} from './dashboard-text';

function mountedForMetrics(svg:SVGSVGElement):()=>void {
  if(svg.isConnected)return ()=>{};
  const previousClass=svg.getAttribute('class');
  const host=document.createElement('div');
  host.setAttribute('aria-hidden','true');
  host.classList.add('dashboard-metric-host');
  svg.classList.add('dashboard-metric-root');
  host.append(svg);
  document.body.append(host);
  return ()=>{
    host.remove();
    if(previousClass===null)svg.removeAttribute('class');
    else svg.setAttribute('class',previousClass);
  };
}

export type DashboardRefreshPolicy = 'mono-static' | 'mono-dynamic';
export interface DashboardDrawLifecycle {
  schema:'dashboard-draw-lifecycle-v1';
  initialDraw:'black'|'unclassified';
  updateMode:'day-fixed'|'white-black'|'unclassified';
}

export interface RenderRect {x:number;y:number;width:number;height:number}
export interface RenderGridCell {column:number;row:number;columns:number;rows:number}
export interface RenderViewBox {x:number;y:number;width:number;height:number}

export interface DashboardRenderComponent {
  instanceId:string;
  kind:string;
  language:string;
  internalLayoutVersion:string;
  grid:RenderGridCell;
  bounds:RenderRect;
  viewBox:RenderViewBox;
  source:SVGSVGElement;
  tile:HTMLElement;
}

export interface DashboardRenderDivider {
  id:string;
  orientation:'horizontal'|'vertical';
  x1:number;y1:number;x2:number;y2:number;
  bounds:RenderRect;
  refreshPolicy:'mono-static';
  drawLifecycle:DashboardDrawLifecycle;
  fadeEndPixels:6;
  thickness:2;
}

export interface DashboardRenderElement {
  id:string;
  componentId:string;
  componentKind:string;
  fieldId:string;
  tag:string;
  refreshPolicy:DashboardRefreshPolicy;
  drawLifecycle:DashboardDrawLifecycle;
  localBounds:RenderRect;
  screenBounds:RenderRect;
  clipBounds:RenderRect;
  font?:{family:string;size:number;weight:string;tier:string|null};
  text:string;
  classificationSource:'explicit'|'legacy'|'fallback';
  semanticFieldExplicit:boolean;
  paint:{fill:string;stroke:string;strokeWidth:string;opacity:number;fillRule:string;strokeDasharray:string;strokeLinecap:string;strokeLinejoin:string};
  localTransform:{a:number;b:number;c:number;d:number;e:number;f:number};
  boundsKind:'svg-geometry';
}

export interface DashboardRenderField {
  id:string;
  componentId:string;
  refreshPolicy:DashboardRefreshPolicy;
  drawLifecycle:DashboardDrawLifecycle;
  bounds:RenderRect;
  regions:RenderRect[];
  elementIds:string[];
  binding?:{source:string;dependencies:string[];value:unknown;valid:boolean;stale:boolean};
  visualRevision:string;
  rasterText:DashboardTextRun[];
  rasterTextBounds:Array<RenderRect|null>;
  rasterTextBoundsKind:'canvas-metrics-estimate';
}

export interface DashboardRenderIndex {
  schema:'dashboard-render-index-v1';
  width:number;height:number;
  layoutRevision:string;
  typographyRevision:string;
  fontAssetRevision?:string|null;
  fontAssetSession?:string|null;
  fontAssetStatus?:'served-files-observed'|'unavailable'|'unverified-fallback';
  renderRevision:string;
  contractIssues:Array<{elementId:string;fieldId?:string;code:'unclassified-policy'|'missing-semantic-field'|'missing-data-binding'}>;
  components:Omit<DashboardRenderComponent,'source'|'tile'>[];
  dividers:DashboardRenderDivider[];
  elements:DashboardRenderElement[];
  fields:DashboardRenderField[];
  drawStages:{black:Array<{elementId:string;coverage:'full-mono'}>;whiteBlack:string[];unclassified:string[]};
  dividerCollisions:Array<{componentId:string;elementId:string;dividerId:string;bounds:RenderRect}>;
  frameEvidence?:unknown;
  frameDifferenceEvidence?:unknown;
  textCoverageEvidence?:unknown;
  graphicCoverageEvidence?:unknown;
  dividerCoverageEvidence?:unknown;
  updateProtectionEvidence?:unknown;
  updateProtectionTransition?:unknown;
}

export interface DashboardRenderPlan {
  width:number;height:number;
  layoutRevision:string;
  components:DashboardRenderComponent[];
  dividers:DashboardRenderDivider[];
}

const drawableTags=new Set(['path','rect','line','circle','ellipse','polygon','polyline','text','tspan','image','use']);
const ignoredContainers=new Set(['defs','clipPath','mask','pattern','marker','linearGradient','radialGradient','style','title','desc']);
const attrPolicy=(value:string|null):DashboardRefreshPolicy|undefined=>
  value==='mono-static'||value==='mono-dynamic'?value:undefined;

export function componentIndexNodes(root:SVGSVGElement):SVGElement[] {
  return Array.from(root.querySelectorAll<SVGElement>('*')).filter(node=>{
    if(!drawableTags.has(node.localName)||node.getAttribute('data-render-index')==='false')return false;
    for(let parent:Element|null=node;parent&&parent!==root;parent=parent.parentElement)if(ignoredContainers.has(parent.localName))return false;
    return true;
  });
}

function readViewBox(svg:SVGSVGElement):RenderViewBox {
  const values=(svg.getAttribute('viewBox')??'').trim().split(/[\s,]+/).map(Number);
  if(values.length!==4||!values.every(Number.isFinite)||values[2]<=0||values[3]<=0)
    throw new Error('组件缺少有效 viewBox，无法建立渲染索引。');
  return {x:values[0],y:values[1],width:values[2],height:values[3]};
}

function buildDividers(components:readonly DashboardRenderComponent[],width:number,height:number):DashboardRenderDivider[] {
  const owner:Array<Array<string|null>>=Array.from({length:DASHBOARD_GRID_ROWS},()=>Array(DASHBOARD_GRID_COLUMNS).fill(null));
  for(const component of components){
    const {column,row,columns,rows}=component.grid;
    for(let gy=row-1;gy<row-1+rows;gy++)for(let gx=column-1;gx<column-1+columns;gx++){
      if(owner[gy][gx]!==null)throw new Error('渲染布局中有组件占格重叠。');
      owner[gy][gx]=component.instanceId;
    }
  }
  const edges=dashboardGridEdges(width,height),inset=Math.max(8,Math.round(Math.min(width/DASHBOARD_GRID_COLUMNS,height/DASHBOARD_GRID_ROWS)*0.15));
  const verticalRaw:Array<{line:number;start:number;end:number}>=[];
  const horizontalRaw:Array<{line:number;start:number;end:number}>=[];
  for(let boundary=1;boundary<DASHBOARD_GRID_COLUMNS;boundary++)for(let row=0;row<DASHBOARD_GRID_ROWS;row++){
    const left=owner[row][boundary-1],right=owner[row][boundary];
    if(left!==right&&(left!==null||right!==null))verticalRaw.push({line:edges.x[boundary],start:edges.y[row],end:edges.y[row+1]});
  }
  for(let boundary=1;boundary<DASHBOARD_GRID_ROWS;boundary++)for(let column=0;column<DASHBOARD_GRID_COLUMNS;column++){
    const top=owner[boundary-1][column],bottom=owner[boundary][column];
    if(top!==bottom&&(top!==null||bottom!==null))horizontalRaw.push({line:edges.y[boundary],start:edges.x[column],end:edges.x[column+1]});
  }
  const merge=(segments:Array<{line:number;start:number;end:number}>)=>{
    const groups=new Map<number,Array<{start:number;end:number}>>();
    for(const segment of segments){const part=groups.get(segment.line)??[];part.push({start:segment.start,end:segment.end});groups.set(segment.line,part);}
    const merged:Array<{line:number;start:number;end:number}>=[];
    for(const [line,parts] of groups){
      parts.sort((a,b)=>a.start-b.start);let start=parts[0]?.start,end=parts[0]?.end;
      for(const part of parts.slice(1)){
        if(end!==undefined&&part.start<=end)end=Math.max(end,part.end);
        else{if(start!==undefined&&end!==undefined)merged.push({line,start,end});start=part.start;end=part.end;}
      }
      if(start!==undefined&&end!==undefined)merged.push({line,start,end});
    }
    return merged;
  };
  const vertical=merge(verticalRaw).filter(line=>line.end-line.start>inset*2)
    .map(line=>({...line,start:line.start+inset,end:line.end-inset}));
  const segments:Array<{orientation:'horizontal'|'vertical';x1:number;y1:number;x2:number;y2:number}>=[];
  for(const line of vertical)segments.push({orientation:'vertical',x1:line.line,y1:line.start,x2:line.line,y2:line.end});
  for(const line of merge(horizontalRaw)){
    if(line.end-line.start<=inset*2)continue;
    const crossings=vertical.filter(v=>v.line>line.start&&v.line<line.end&&v.start<line.line&&v.end>line.line)
      .map(v=>v.line).sort((a,b)=>a-b);
    let cursor=line.start+inset;
    for(const x of crossings){if(x-inset>cursor)segments.push({orientation:'horizontal',x1:cursor,y1:line.line,x2:x-inset,y2:line.line});cursor=Math.max(cursor,x+inset);}
    if(line.end-inset>cursor)segments.push({orientation:'horizontal',x1:cursor,y1:line.line,x2:line.end-inset,y2:line.line});
  }
  return segments.map((segment,index)=>{
    const verticalLine=segment.orientation==='vertical';
    return {id:`layout-divider-${index}`,...segment,
      bounds:verticalLine?{x:Math.round(segment.x1)-1,y:Math.round(segment.y1),width:2,height:Math.round(segment.y2-segment.y1)}:
        {x:Math.round(segment.x1),y:Math.round(segment.y1)-1,width:Math.round(segment.x2-segment.x1),height:2},
      refreshPolicy:'mono-static',drawLifecycle:resolveDrawLifecycle({refreshPolicy:'mono-static'}),fadeEndPixels:6,thickness:2};
  });
}

export function buildDashboardRenderPlan(root:HTMLElement,width:number,height:number):DashboardRenderPlan {
  if(!Number.isSafeInteger(width)||!Number.isSafeInteger(height)||width<1||height<1)
    throw new Error('设备屏幕分辨率无效，无法建立渲染索引。');
  const tiles=Array.from(root.querySelectorAll<HTMLElement>(':scope > .tile[data-widget]'));
  if(!tiles.length)throw new Error('布局中还没有可发送的组件。');
  const components=tiles.map(tile=>{
    const column=Number(tile.dataset.col),row=Number(tile.dataset.row),columns=Number(tile.dataset.spanCols),rows=Number(tile.dataset.spanRows);
    const bounds=dashboardCellBounds(column,row,columns,rows,width,height);
    const source=tile.querySelector<SVGSVGElement>('svg');
    if(!source){const label=tile.getAttribute('aria-label')?.split('，')[0]??'组件';throw new Error(`${label}的预览不能导出；未发送图片。`);}
    const instanceId=tile.dataset.widget??'';
    if(!instanceId)throw new Error('组件缺少稳定实例 ID，无法建立渲染索引。');
    const kind=tile.dataset.widgetKind??source.dataset.widgetKind??source.classList[0]?.replace(/^widget-ui-/,'')??'unknown';
    const language=source.getAttribute('lang')??tile.dataset.renderLanguage??'unknown';
    const internalLayoutVersion=source.dataset.layoutVersion??'h5-layout-v1';
    return {instanceId,kind,language,internalLayoutVersion,grid:{column,row,columns,rows},bounds,viewBox:readViewBox(source),source,tile};
  });
  if(new Set(components.map(component=>component.instanceId)).size!==components.length)
    throw new Error('渲染布局中有重复组件实例 ID。');
  const layoutRevision=JSON.stringify([...components].sort((a,b)=>a.grid.row-b.grid.row||a.grid.column-b.grid.column||a.instanceId.localeCompare(b.instanceId))
    .map(c=>({instanceId:c.instanceId,kind:c.kind,grid:c.grid,language:c.language,internalLayoutVersion:c.internalLayoutVersion,
      viewBox:c.viewBox,preserveAspectRatio:c.source.getAttribute('preserveAspectRatio')??'xMidYMid meet'})));
  return {width,height,layoutRevision,components,dividers:buildDividers(components,width,height)};
}

function inheritedAttribute(element:Element,name:string,root:Element):string|null {
  for(let node:Element|null=element;node&&node!==root.parentElement;node=node.parentElement){
    const value=node.getAttribute(name);if(value!==null)return value;
    if(node===root)break;
  }
  return null;
}

function sourceViewport(component:DashboardRenderComponent,width:number,height:number){
  const vb=component.viewBox,ratio=(component.source.getAttribute('preserveAspectRatio')??'xMidYMid meet').trim().split(/\s+/);
  if(ratio[0]==='none')return {scaleX:width/vb.width,scaleY:height/vb.height,offsetX:0,offsetY:0};
  const scale=ratio.includes('slice')?Math.max(width/vb.width,height/vb.height):Math.min(width/vb.width,height/vb.height);
  const extraX=width-vb.width*scale,extraY=height-vb.height*scale,align=ratio[0]??'xMidYMid';
  return {scaleX:scale,scaleY:scale,
    offsetX:align.startsWith('xMin')?0:align.startsWith('xMax')?extraX:extraX/2,
    offsetY:align.includes('YMin')?0:align.includes('YMax')?extraY:extraY/2};
}

function intersect(a:RenderRect,b:RenderRect):RenderRect|null {
  const x=Math.max(a.x,b.x),y=Math.max(a.y,b.y),right=Math.min(a.x+a.width,b.x+b.width),bottom=Math.min(a.y+a.height,b.y+b.height);
  return right>x&&bottom>y?{x,y,width:right-x,height:bottom-y}:null;
}

type Affine2D={a:number;b:number;c:number;d:number;e:number;f:number};
function transformPoint(point:{x:number;y:number},matrix:Affine2D){
  return {x:matrix.a*point.x+matrix.c*point.y+matrix.e,y:matrix.b*point.x+matrix.d*point.y+matrix.f};
}

export function indexDashboardElements(plan:DashboardRenderPlan,textRuns:readonly DashboardTextRun[]=[],textBounds:readonly (RenderRect|null)[]=[]):DashboardRenderIndex {
  const elements:DashboardRenderElement[]=[];
  const fieldsByKey=new Map<string,DashboardRenderField>();
  for(const component of plan.components){
    const bindings=parseRenderFieldBindings(component.source.getAttribute('data-field-bindings'));
    const root=component.source,releaseMetrics=mountedForMetrics(root);
    try{
    const rootScreen=root.getScreenCTM();
    if(!rootScreen)throw new Error(`${component.kind}组件未挂载，无法测量元素位置。`);
    let rootInverse:DOMMatrix;
    try{rootInverse=rootScreen.inverse();}catch{throw new Error(`${component.kind}组件坐标变换不可逆，无法建立索引。`);}
    const viewport=sourceViewport(component,component.bounds.width,component.bounds.height);
    const nodes=componentIndexNodes(root);
    const identities=renderElementIdentities(nodes,root,component.instanceId);
    let ordinal=0;
    for(const node of nodes){
      const nodeOrdinal=ordinal++;
      let ignored=false;
      for(let parent:Element|null=node;parent&&parent!==root;parent=parent.parentElement)if(ignoredContainers.has(parent.localName)){ignored=true;break;}
      if(ignored)continue;
      const style=getComputedStyle(node);
      let ancestorHidden=false;
      for(let parent:Element|null=node;parent&&parent!==root.parentElement;parent=parent.parentElement){
        const parentStyle=getComputedStyle(parent);
        if(parentStyle.display==='none'||parentStyle.visibility==='hidden'||Number.parseFloat(parentStyle.opacity)===0){ancestorHidden=true;break;}
        if(parent===root)break;
      }
      if(ancestorHidden)continue;
      // A text node containing tspans is a layout container; index the tspans
      // separately so fields such as a changing number and its unit keep tight
      // pixel bounds instead of inheriting the entire line's bounding box.
      if(node.localName==='text'&&node.querySelector('tspan'))continue;
      const fill=style.fill,stroke=style.stroke;
      if((!fill||fill==='none'||fill==='transparent')&&(!stroke||stroke==='none'||stroke==='transparent')&&node.localName!=='image'&&node.localName!=='use')continue;
      if(node.localName==='rect'&&node.parentNode===root&&Number(node.getAttribute('x')??0)===0&&Number(node.getAttribute('y')??0)===0&&
         Number(node.getAttribute('width'))===component.viewBox.width&&Number(node.getAttribute('height'))===component.viewBox.height&&
         (fill==='white'||fill==='rgb(255, 255, 255)'||fill==='#fff'||fill==='#ffffff'))continue;
      let box:DOMRect;
      try{box=(node as SVGGraphicsElement).getBBox();}catch{continue;}
      const matrix=(node as SVGGraphicsElement).getScreenCTM();if(!matrix)continue;
      const strokeWidth=stroke&&stroke!=='none'?Math.max(0,Number.parseFloat(style.strokeWidth)||0)/2:0;
      const corners=[
        new DOMPoint(box.x-strokeWidth,box.y-strokeWidth),new DOMPoint(box.x+box.width+strokeWidth,box.y-strokeWidth),
        new DOMPoint(box.x-strokeWidth,box.y+box.height+strokeWidth),new DOMPoint(box.x+box.width+strokeWidth,box.y+box.height+strokeWidth),
      ].map(point=>transformPoint(transformPoint(point,matrix),rootInverse));
      const localLeft=Math.min(...corners.map(point=>point.x)),localTop=Math.min(...corners.map(point=>point.y));
      const localRight=Math.max(...corners.map(point=>point.x)),localBottom=Math.max(...corners.map(point=>point.y));
      const localBounds={x:localLeft,y:localTop,width:localRight-localLeft,height:localBottom-localTop};
      const screenRaw={x:component.bounds.x+viewport.offsetX+(localBounds.x-component.viewBox.x)*viewport.scaleX,
        y:component.bounds.y+viewport.offsetY+(localBounds.y-component.viewBox.y)*viewport.scaleY,
        width:localBounds.width*viewport.scaleX,height:localBounds.height*viewport.scaleY};
      const screenBounds=intersect({x:Math.floor(screenRaw.x),y:Math.floor(screenRaw.y),
        width:Math.ceil(screenRaw.x+screenRaw.width)-Math.floor(screenRaw.x),height:Math.ceil(screenRaw.y+screenRaw.height)-Math.floor(screenRaw.y)},component.bounds);
      if(!screenBounds)continue;
      const identity=identities[nodeOrdinal],fieldName=identity.fieldId;
      const rawPolicy=inheritedAttribute(node,'data-refresh-policy',root);
      const legacyPolicy=inheritedAttribute(node,'data-render-policy',root);
      const refreshPolicy=attrPolicy(rawPolicy)??'mono-static';
      const drawLifecycle=resolveDrawLifecycle({refreshPolicy,
        initialDraw:inheritedAttribute(node,'data-initial-draw',root)??undefined,
        updateMode:inheritedAttribute(node,'data-update-mode',root)??undefined,
        classified:node.getAttribute('data-classification-source')!=='fallback'&&(!!attrPolicy(rawPolicy)||legacyPolicy==='vector-text')});
      const text=node.localName==='text'||node.localName==='tspan'?(node.textContent??'').replace(/\s+/g,' ').trim():'';
      const font=node.localName==='text'||node.localName==='tspan'?{family:style.fontFamily,size:Number.parseFloat(style.fontSize)||0,weight:style.fontWeight,
        tier:node.getAttribute('data-font-tier')??node.parentElement?.getAttribute('data-font-tier')??null}:undefined;
      const id=identity.id;
      let opacity=1;
      for(let parent:Element|null=node;parent&&parent!==root.parentElement;parent=parent.parentElement){
        const alpha=Number.parseFloat(getComputedStyle(parent).opacity);if(Number.isFinite(alpha))opacity*=alpha;
        if(parent===root)break;
      }
      const localTransform={a:rootInverse.a*matrix.a+rootInverse.c*matrix.b,b:rootInverse.b*matrix.a+rootInverse.d*matrix.b,
        c:rootInverse.a*matrix.c+rootInverse.c*matrix.d,d:rootInverse.b*matrix.c+rootInverse.d*matrix.d,
        e:rootInverse.a*matrix.e+rootInverse.c*matrix.f+rootInverse.e,f:rootInverse.b*matrix.e+rootInverse.d*matrix.f+rootInverse.f};
      const indexed:DashboardRenderElement={id,componentId:component.instanceId,componentKind:component.kind,fieldId:fieldName,
        tag:node.localName,refreshPolicy,drawLifecycle,localBounds,screenBounds,clipBounds:component.bounds,font,text,
        classificationSource:node.getAttribute('data-classification-source')==='fallback'?'fallback':
          node.getAttribute('data-classification-source')==='legacy'?'legacy':attrPolicy(rawPolicy)?'explicit':legacyPolicy==='vector-text'?'legacy':'fallback',
        semanticFieldExplicit:node.getAttribute('data-semantic-field-explicit')==='false'?false:identity.semanticFieldExplicit,
        paint:{fill:style.fill,stroke:style.stroke,strokeWidth:style.strokeWidth,opacity,fillRule:style.fillRule,
          strokeDasharray:style.strokeDasharray,strokeLinecap:style.strokeLinecap,strokeLinejoin:style.strokeLinejoin},localTransform,boundsKind:'svg-geometry'};
      elements.push(indexed);
      const fieldKey=`${component.instanceId}/${fieldName}`;
      const field=fieldsByKey.get(fieldKey);
      if(field){
        if(field.refreshPolicy!==refreshPolicy)throw new Error(`字段 ${fieldKey} 的元素刷新策略不一致。`);
        if(JSON.stringify(field.drawLifecycle)!==JSON.stringify(drawLifecycle))throw new Error(`字段 ${fieldKey} 的绘制阶段策略不一致。`);
        field.regions.push(screenBounds);field.elementIds.push(id);
      }else fieldsByKey.set(fieldKey,{id:fieldName,componentId:component.instanceId,refreshPolicy,drawLifecycle,bounds:screenBounds,regions:[screenBounds],elementIds:[id],binding:bindings[fieldName],visualRevision:'',rasterText:[],rasterTextBounds:[],rasterTextBoundsKind:'canvas-metrics-estimate'});
    }
    }finally{
      releaseMetrics();
    }
  }
  const fields=[...fieldsByKey.values()].map(field=>{
    const left=Math.min(...field.regions.map(region=>region.x)),top=Math.min(...field.regions.map(region=>region.y));
    const right=Math.max(...field.regions.map(region=>region.x+region.width)),bottom=Math.max(...field.regions.map(region=>region.y+region.height));
    const members=elements.filter(element=>element.componentId===field.componentId&&element.fieldId===field.id);
    const component=plan.components.find(component=>component.instanceId===field.componentId)!;
    const nodes=componentIndexNodes(component.source);
    // Include path geometry and paint as well as text, fonts and clipped bounds.
    const indices=textRuns.flatMap((run,index)=>run.component===field.componentId&&run.fieldId===field.id?[index]:[]);
    const rasterText=indices.map(index=>textRuns[index]);
    const rasterTextBounds=indices.map(index=>textBounds[index]??null);
    const visualRevision=JSON.stringify({members,rasterText,rasterTextBounds,source:nodes.filter(node=>
      (inheritedAttribute(node,'data-render-field',component.source)??'')===field.id).map(node=>node.outerHTML)});
    return {...field,bounds:{x:left,y:top,width:right-left,height:bottom-top},visualRevision,rasterText,rasterTextBounds};
  });
  const dividerCollisions:Array<{componentId:string;elementId:string;dividerId:string;bounds:RenderRect}>=[];
  for(const element of elements)for(const divider of plan.dividers){
    const overlap=intersect(element.screenBounds,divider.bounds);
    if(overlap)dividerCollisions.push({componentId:element.componentId,elementId:element.id,dividerId:divider.id,bounds:overlap});
  }
  // Include measured geometry and resolved font styles, not only grid placement.
  // Keep the exact signature: no hash collision may reuse an obsolete index.
  const renderRevision=JSON.stringify({layout:plan.layoutRevision,width:plan.width,height:plan.height,
    sources:plan.components.map(c=>c.source.outerHTML),elements,textRuns});
  const contractIssues:DashboardRenderIndex['contractIssues']=[];
  for(const element of elements){
    if(element.classificationSource==='fallback')contractIssues.push({elementId:element.id,code:'unclassified-policy'});
    if(!element.semanticFieldExplicit)contractIssues.push({elementId:element.id,code:'missing-semantic-field'});
  }
  for(const field of fields)if(!field.binding&&!field.id.startsWith('element:'))
    contractIssues.push({elementId:field.elementIds[0],fieldId:field.id,code:'missing-data-binding'});
  const typographyRevision=JSON.stringify([...new Set(textRuns.map(run=>JSON.stringify({family:run.fontFamily,size:run.fontSize,
    weight:run.fontWeight,style:run.fontStyle,tier:run.fontTier})))].sort());
  return {schema:'dashboard-render-index-v1',width:plan.width,height:plan.height,layoutRevision:plan.layoutRevision,typographyRevision,renderRevision,contractIssues,
    components:plan.components.map(({source,tile,...component})=>component),dividers:plan.dividers,elements,fields,
    drawStages:buildDrawStages(elements,plan.dividers),dividerCollisions};
}
