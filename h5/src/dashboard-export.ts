import {buildDashboardRenderPlan, componentIndexNodes} from './dashboard-render-model';
import {resolveDrawLifecycle} from './dashboard-draw-lifecycle.mjs';
import {renderElementIdentities,transferRenderIdentity} from './dashboard-render-identity.mjs';
import type {DashboardRenderDivider} from './dashboard-render-model';
import {collectDashboardTextRuns, inlineSvgComputedStyles, mountedForMetrics, namespaceEmbeddedSvgCss} from './dashboard-text';
import type {DashboardExport, DashboardRenderDiagnostic, DashboardTextRun} from './dashboard-text';
export {dashboardTextOverflowDiagnostics, drawDashboardTextRuns, loadDashboardTextFonts} from './dashboard-text';
export type {DashboardExport, DashboardRenderDiagnostic, DashboardTextRun} from './dashboard-text';
const SVG_NS = 'http://www.w3.org/2000/svg';
function inheritedRenderAttribute(node:Element,name:string,root:Element){
  for(let current:Element|null=node;current&&current!==root.parentElement;current=current.parentElement){
    const value=current.getAttribute(name);if(value!==null)return value;if(current===root)break;
  }
  return null;
}
function cloneRenderIdentity(source:SVGSVGElement,clone:SVGSVGElement,componentId:string,kind:string){
  clone.setAttribute('data-render-component-id',componentId);clone.setAttribute('data-render-component-kind',kind);
  const sourceNodes=componentIndexNodes(source),cloneNodes=componentIndexNodes(clone);
  if(sourceNodes.length!==cloneNodes.length)throw new Error(`${kind}组件克隆前后元素索引数量不一致。`);
  const identities=renderElementIdentities(sourceNodes,source,componentId);
  sourceNodes.forEach((node,index)=>{
    const target=cloneNodes[index],identity=identities[index];
    const field=identity.fieldId;
    const explicit=inheritedRenderAttribute(node,'data-refresh-policy',source);
    const legacy=inheritedRenderAttribute(node,'data-render-policy',source);
    const policy=explicit??'mono-static';
    const lifecycle=resolveDrawLifecycle({refreshPolicy:policy,classified:!!explicit||legacy==='vector-text',
      initialDraw:inheritedRenderAttribute(node,'data-initial-draw',source)??undefined,
      updateMode:inheritedRenderAttribute(node,'data-update-mode',source)??undefined});
    target.setAttribute('data-render-element-id',identity.id);
    target.setAttribute('data-render-field',field);
    target.setAttribute('data-refresh-policy',policy);
    target.setAttribute('data-initial-draw',lifecycle.initialDraw);
    target.setAttribute('data-update-mode',lifecycle.updateMode);
    target.setAttribute('data-classification-source',explicit?'explicit':legacy==='vector-text'?'legacy':'fallback');
    target.setAttribute('data-semantic-field-explicit',inheritedRenderAttribute(node,'data-render-field',source)!==null?'true':'false');
  });
}
function svgViewportScale(svg:SVGSVGElement,width:number,height:number){
  const values=(svg.getAttribute('viewBox')??'').trim().split(/[\s,]+/).map(Number);
  if(values.length!==4||!values.every(Number.isFinite)||values[2]<=0||values[3]<=0)return 1;
  return Math.min(width/values[2],height/values[3]);
}
function applyExportOnlyComponentAdjustments(svg:SVGSVGElement,kind:string,width:number,height:number){
  const scale=svgViewportScale(svg,width,height);
  if(kind==='lunar_almanac'||svg.classList.contains('widget-ui-lunar-almanac')){
    // Render the two inner rules as exactly one physical pixel. Sub-pixel
    // strokes disappeared in the export rasterizer, while scaled strokes looked heavy.
    svg.querySelectorAll<SVGLineElement>('g[stroke-width="1"] > line').forEach(line=>{
      const x1=Number(line.getAttribute('x1')),x2=Number(line.getAttribute('x2'));
      const y1=Number(line.getAttribute('y1')),y2=Number(line.getAttribute('y2'));
      if(![x1,x2,y1,y2].every(Number.isFinite))return;
      const rule=document.createElementNS(SVG_NS,'rect');
      rule.setAttribute('x',String(Math.min(x1,x2)));
      rule.setAttribute('y',String(Math.min(y1,y2)));
      rule.setAttribute('width',String(Math.max(1,Math.abs(x2-x1))));
      rule.setAttribute('height',String(1/scale));
      rule.setAttribute('fill','#000');rule.setAttribute('stroke','none');rule.setAttribute('shape-rendering','crispEdges');
      rule.setAttribute('data-render-element-id',line.getAttribute('data-render-element-id')??'lunar-rule');
      rule.setAttribute('data-render-field',line.getAttribute('data-render-field')??'lunar.rule');
      rule.setAttribute('data-refresh-policy','mono-static');
      line.replaceWith(rule);
    });
    const currentLabel=svg.querySelector('[data-current-shichen-label]')?.textContent?.trim()??'';
    const currentBranch=currentLabel.endsWith('时')?currentLabel.slice(0,-1):'';
    const rings=Array.from(svg.querySelectorAll<SVGCircleElement>('.lunar-almanac-hour-ring'));
    const currentCell=Array.from(svg.querySelectorAll<SVGGElement>('g[data-render-field]'))
      .find(group=>group.getAttribute('data-render-field')===`lunar.hour.${currentBranch}`&&
        Array.from(group.querySelectorAll('text')).some(text=>text.textContent?.trim()===currentBranch));
    rings.forEach(ring=>ring.remove());
    if(currentCell){
      const branchText=Array.from(currentCell.querySelectorAll<SVGTextElement>('text'))
        .find(text=>text.textContent?.trim()===currentBranch);
      const center=Number(branchText?.getAttribute('x'));
      if(Number.isFinite(center)){
        const branch=currentBranch||'current';
        const frame=document.createElementNS(SVG_NS,'rect');
        frame.setAttribute('x',String(center-28));frame.setAttribute('y','366');
        frame.setAttribute('width','56');frame.setAttribute('height','112');
        frame.setAttribute('fill','none');frame.setAttribute('stroke','#000');
        frame.setAttribute('stroke-width',String(1/scale));frame.setAttribute('shape-rendering','crispEdges');
        frame.setAttribute('data-render-element-id','lunar-current-hour-frame');
        frame.setAttribute('data-render-field',`lunar.hour-marker.${branch}`);frame.setAttribute('data-refresh-policy','mono-dynamic');
        currentCell.append(frame);
      }
    }
  }
  if(kind==='weather'||kind==='forecast'){
    svg.querySelectorAll<SVGGElement>('g[data-render-field^="weather.metric."]').forEach(metric=>{
      const value=metric.querySelectorAll<SVGTextElement>(':scope > text')[1];
      if(!value)return;
      // Explicitly share the same optical center and column center in the PNG
      // path pass, including values containing a separately spaced percent sign.
      value.setAttribute('text-anchor','middle');
      value.setAttribute('dominant-baseline','middle');
    });
  }
  if(kind==='ai_usage'||kind==='ai-usage'){
    svg.querySelectorAll<SVGGElement>('g[data-render-field$=".percent"]').forEach(field=>{
      const [outline,fill]=Array.from(field.querySelectorAll<SVGRectElement>(':scope > rect'));
      if(!outline||!fill)return;
      const x=Number(outline.getAttribute('x')),y=Number(outline.getAttribute('y'));
      const outerWidth=Number(outline.getAttribute('width')),outerHeight=Number(outline.getAttribute('height'));
      const stroke=Number(outline.getAttribute('stroke-width'))||0;
      const oldX=Number(fill.getAttribute('x')),oldWidth=Number(fill.getAttribute('width'));
      if(![x,y,outerWidth,outerHeight,oldX,oldWidth].every(Number.isFinite)||outerWidth<=0||outerHeight<=0)return;
      const oldInset=Math.max(0,oldX-x),oldInterior=Math.max(1,outerWidth-oldInset*2);
      const ratio=Math.max(0,Math.min(1,oldWidth/oldInterior));
      const inset=stroke/2+1/scale;
      const innerWidth=Math.max(0,outerWidth-2*inset),innerHeight=Math.max(0,outerHeight-2*inset);
      fill.setAttribute('x',String(x+inset));fill.setAttribute('y',String(y+inset));
      fill.setAttribute('width',String(innerWidth*ratio));fill.setAttribute('height',String(innerHeight));
    });
  }
  if(kind==='bambu'||kind==='printer'){
    const mark=svg.querySelector<SVGPathElement>('[data-bambu-mark]');
    if(mark)mark.setAttribute('transform','translate(42 56) scale(3.2)');
  }
}
export function createDashboardSvg(root: HTMLElement, width: number, height: number): string {
  return createDashboardExport(root, width, height, false).svg;
}

export function createDashboardExport(root: HTMLElement, width: number, height: number, captureText = true): DashboardExport {
  if (!Number.isSafeInteger(width) || !Number.isSafeInteger(height) || width < 1 || height < 1) {
    throw new Error('设备屏幕分辨率无效，无法生成布局图片。');
  }
  const renderPlan=buildDashboardRenderPlan(root,width,height);

  const output = document.createElementNS(SVG_NS, 'svg');
  output.setAttribute('xmlns', SVG_NS);
  output.setAttribute('width', String(width));
  output.setAttribute('height', String(height));
  output.setAttribute('viewBox', `0 0 ${width} ${height}`);
  output.setAttribute('preserveAspectRatio', 'none');
  output.setAttribute('font-family', 'sans-serif');
  output.setAttribute('shape-rendering', 'crispEdges');
  output.setAttribute('data-render-schema','dashboard-render-index-v1');
  output.setAttribute('data-layout-revision',renderPlan.layoutRevision);
  const textRuns: DashboardTextRun[] = [];
  const diagnostics: DashboardRenderDiagnostic[] = [];

  const background = document.createElementNS(SVG_NS, 'rect');
  background.setAttribute('width', String(width));
  background.setAttribute('height', String(height));
  background.setAttribute('fill', '#fff');
  output.append(background);

  renderPlan.components.forEach((component, index) => {
    const {tile,source,instanceId,kind}=component;
    const {x,y,width:tileWidth,height:tileHeight}=component.bounds;
    const releaseMetrics = captureText ? mountedForMetrics(source) : () => {};
    try {
    const svg = source.cloneNode(true) as SVGSVGElement;
    inlineSvgComputedStyles(source, svg);
    cloneRenderIdentity(source,svg,instanceId,kind);
    svg.setAttribute('x', String(x));
    svg.setAttribute('y', String(y));
    svg.setAttribute('width', String(tileWidth));
    svg.setAttribute('height', String(tileHeight));
    svg.setAttribute('overflow', 'hidden');
    svg.removeAttribute('style');
    applyExportOnlyComponentAdjustments(svg,kind,tileWidth,tileHeight);
    let indexSource:SVGSVGElement|undefined;
    svg.querySelectorAll<SVGTextElement>('[data-dashboard-export-fill]').forEach(text => {
      const fill = text.getAttribute('data-dashboard-export-fill');
      if (fill && /^#(?:[\da-f]{3}|[\da-f]{6})$/i.test(fill)) text.setAttribute('fill', fill);
    });
    const weatherScale = Math.min(tileWidth / 800, tileHeight / 720);
    const weatherOffsetX = (tileWidth - 800 * weatherScale) / 2;
    const weatherOffsetY = (tileHeight - 720 * weatherScale) / 2;
    svg.querySelectorAll<SVGLineElement>('[data-dashboard-export-divider="weather-metric"]').forEach(sourceLine => {
      const sourceX = Number.parseFloat(sourceLine.getAttribute('x1') ?? 'NaN');
      const sourceShiftY = Number.parseFloat(sourceLine.getAttribute('data-dashboard-export-shift-y') ?? '0');
      const sourceY1 = Number.parseFloat(sourceLine.getAttribute('y1') ?? 'NaN') + sourceShiftY;
      const sourceY2 = Number.parseFloat(sourceLine.getAttribute('y2') ?? 'NaN') + sourceShiftY;
      if (![sourceX, sourceY1, sourceY2].every(Number.isFinite) || Math.abs(sourceShiftY) > 180) return;
      const pixelX = Math.round(weatherOffsetX + sourceX * weatherScale);
      const pixelY1 = Math.round(weatherOffsetY + sourceY1 * weatherScale);
      const pixelY2 = Math.round(weatherOffsetY + sourceY2 * weatherScale);
      const divider = document.createElementNS(SVG_NS, 'rect');
      divider.setAttribute('x', String((pixelX - weatherOffsetX) / weatherScale));
      divider.setAttribute('y', String((pixelY1 - weatherOffsetY) / weatherScale));
      divider.setAttribute('width', String(1 / weatherScale));
      divider.setAttribute('height', String((pixelY2 - pixelY1) / weatherScale));
      divider.setAttribute('fill', sourceLine.getAttribute('stroke') ?? '#777');
      divider.setAttribute('shape-rendering', 'crispEdges');
      transferRenderIdentity(sourceLine,divider);
      sourceLine.replaceWith(divider);
    });
    const weatherDivider = svg.querySelector<SVGLineElement>('[data-dashboard-export-divider="weather"]');
    if (weatherDivider) {
      const pixelY = Math.round(weatherOffsetY + 418 * weatherScale);
      const divider = document.createElementNS(SVG_NS, 'rect');
      divider.setAttribute('x', String(18 / weatherScale));
      divider.setAttribute('y', String((pixelY - weatherOffsetY) / weatherScale));
      divider.setAttribute('width', String(800 - 36 / weatherScale));
      divider.setAttribute('height', String(1 / weatherScale));
      divider.setAttribute('fill', '#171717');
      divider.setAttribute('shape-rendering', 'crispEdges');
      transferRenderIdentity(weatherDivider,divider);
      weatherDivider.replaceWith(divider);
    }
    svg.querySelectorAll<SVGGElement>('[data-dashboard-export-shift-y]').forEach(group => {
      const shift = Number.parseFloat(group.getAttribute('data-dashboard-export-shift-y') ?? '0');
      if (!Number.isFinite(shift) || Math.abs(shift) > 180) return;
      const existing = group.getAttribute('transform')?.trim() ?? '';
      group.setAttribute('transform', `translate(0 ${shift})${existing ? ` ${existing}` : ''}`);
    });
    // Keep the coordinate index tied to the exact export-side component tree,
    // before text-path extraction hides the SVG text nodes in the PNG pass.
    indexSource=svg.cloneNode(true) as SVGSVGElement;
    indexSource.querySelectorAll<SVGTextElement>('[data-dashboard-export-dy]').forEach(text=>{
      const dy=Number.parseFloat(text.getAttribute('data-dashboard-export-dy')??'0');
      const y=Number.parseFloat(text.getAttribute('y')??'NaN');
      if(Number.isFinite(dy)&&Number.isFinite(y)){text.setAttribute('y',String(y+dy));text.removeAttribute('data-dashboard-export-dy');}
    });
    if (captureText) textRuns.push(...collectDashboardTextRuns(source, svg, x, y, tileWidth, tileHeight, diagnostics, tile.dataset.widget ?? '未知组件'));

    const nodes = [svg, ...Array.from(svg.querySelectorAll<SVGElement>('*'))];
    const ids = new Map<string, string>();
    nodes.forEach(node => {
      const id = node.getAttribute('id');
      if (id) ids.set(id, `dashboard-${index}-${id}`);
    });
    namespaceEmbeddedSvgCss(nodes, ids, index);
    nodes.forEach(node => {
      for (const name of node.getAttributeNames()) {
        const value = node.getAttribute(name);
        if (!value) continue;
        if (name === 'id' && ids.has(value)) {
          node.setAttribute(name, ids.get(value)!);
          continue;
        }
        const rewritten = value
          .replace(/url\(#([^)]+)\)/g, (match, id: string) => ids.has(id) ? `url(#${ids.get(id)})` : match)
          .replace(/^#(.+)$/, (match, id: string) => ids.has(id) ? `#${ids.get(id)}` : match);
        if (rewritten !== value) node.setAttribute(name, rewritten);
      }
    });
    output.append(svg);
    if(indexSource)component.source=indexSource;
    } finally {
      releaseMetrics();
    }
  });

  const dividerDefs = document.createElementNS(SVG_NS, 'defs');
  output.append(dividerDefs);
  const appendDivider = (dividerPlan:DashboardRenderDivider) => {
    const {id,x1,y1,x2,y2}=dividerPlan;
    const vertical = dividerPlan.orientation==='vertical';
    const gradient = document.createElementNS(SVG_NS, 'linearGradient');
    gradient.id = id;
    gradient.setAttribute('x2', vertical ? '0%' : '100%');
    gradient.setAttribute('y2', vertical ? '100%' : '0%');
    // Fade only the last six physical pixels at either end, independently
    // of segment length. The rest remains a solid black divider.
    const length = Math.hypot(x2 - x1, y2 - y1);
    const fadePercent = Math.min(25, 6 / Math.max(1, length) * 100);
    for (const [offset, color] of [['0%', '#fff'], [`${fadePercent}%`, '#000'], [`${100 - fadePercent}%`, '#000'], ['100%', '#fff']]) {
      const stop = document.createElementNS(SVG_NS, 'stop');
      stop.setAttribute('offset', offset); stop.setAttribute('stop-color', color); gradient.append(stop);
    }
    dividerDefs.append(gradient);
    const line = document.createElementNS(SVG_NS, 'rect');
    line.setAttribute('x', String(Math.round(x1) - (vertical ? 1 : 0)));
    line.setAttribute('y', String(Math.round(y1) - (vertical ? 0 : 1)));
    line.setAttribute('width', String(vertical ? 2 : Math.round(x2 - x1)));
    line.setAttribute('height', String(vertical ? Math.round(y2 - y1) : 2));
    line.setAttribute('fill', `url(#${id})`);
    line.setAttribute('data-divider-gradient', 'true');
    line.setAttribute('data-render-element-id',id);
    line.setAttribute('data-render-field',id);
    line.setAttribute('data-refresh-policy','mono-static');
    line.setAttribute('shape-rendering', 'crispEdges'); output.append(line);
  };
  renderPlan.dividers.forEach(appendDivider);

  const debugOutput = output.cloneNode(true) as SVGSVGElement;
  debugOutput.querySelectorAll<SVGTextElement>('[data-dashboard-fallback]').forEach(text => {
    [text, ...Array.from(text.querySelectorAll<SVGElement>('*'))].forEach(node => {
      node.setAttribute('fill', '#d000d0');
      node.setAttribute('stroke', '#d000d0');
      node.setAttribute('stroke-width', '0.35px');
    });
    text.removeAttribute('data-dashboard-fallback');
  });
  output.querySelectorAll('[data-dashboard-fallback]').forEach(text => text.removeAttribute('data-dashboard-fallback'));
  let dividerMaskSvg: string | undefined;
  if (output.querySelector('[data-divider-gradient]')) {
    const mask = output.cloneNode(false) as SVGSVGElement;
    output.querySelectorAll('[data-divider-gradient]').forEach(divider => {
      const marker = divider.cloneNode(false) as SVGElement;
      marker.setAttribute('fill', '#fff');
      marker.setAttribute('opacity', '0.5');
      marker.setAttribute('shape-rendering', 'geometricPrecision');
      mask.append(marker);
    });
    dividerMaskSvg = new XMLSerializer().serializeToString(mask);
  }
  return {
    svg: new XMLSerializer().serializeToString(output),
    dividerMaskSvg,
    debugSvg: new XMLSerializer().serializeToString(debugOutput),
    textRuns,
    diagnostics,
    renderPlan,
  };
}
