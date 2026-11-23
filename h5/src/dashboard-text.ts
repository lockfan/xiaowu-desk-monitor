import {QUOTE_SERIF_FONT_FAMILY} from './daily-quote.mjs';
import {TARGET_FONTS,loadTargetedFonts} from './dashboard-targeted-fonts.mjs';
import {resolveDrawLifecycle} from './dashboard-draw-lifecycle.mjs';
const SVG_NS = 'http://www.w3.org/2000/svg';
const PIXEL_FONT_FAMILY = '"Fusion Pixel 12px Monospaced"';
const QUOTE_FONT_FAMILY = '"Noto Sans SC", system-ui, "Microsoft YaHei", "PingFang SC", "Noto Sans CJK SC", Arial, sans-serif';

export function dashboardTextRenderingSpec(node:Element,style:CSSStyleDeclaration,finalSize:number,quoteBody=false){
  const nearest=(attribute:string)=>node.closest(`[${attribute}]`)?.getAttribute(attribute)??undefined;
  const namedTier=nearest('data-font-tier');
  const declared=namedTier?TARGET_FONTS[namedTier as keyof typeof TARGET_FONTS]:undefined;
  const vectorText=nearest('data-render-policy')==='vector-text';
  const preserveSvgFont=vectorText||nearest('data-dashboard-export-font')==='svg';
  const fontSize=declared?.size??(preserveSvgFont?Math.max(1,Math.round(finalSize)):finalSize<=16?12:Math.max(1,Math.round(finalSize)));
  const fontTier=declared?'pixel12' as const:preserveSvgFont?'vector' as const:finalSize<=16?'pixel12' as const:'vector' as const;
  const rawWeight=Number.parseInt(style.fontWeight,10);
  const policy=nearest('data-refresh-policy')??(vectorText?'mono-static':undefined);
  const lifecycle=resolveDrawLifecycle({refreshPolicy:policy,classified:!!policy,
    initialDraw:nearest('data-initial-draw'),updateMode:nearest('data-update-mode')});
  return {fontSize,fontTier,monoOnly:lifecycle.initialDraw==='black',
    fontWeight:declared?String(declared.weight):preserveSvgFont&&Number.isFinite(rawWeight)?String(rawWeight):quoteBody?'700':finalSize<=16?'400':Number.isFinite(rawWeight)&&rawWeight>=600?'700':'500',
    fontStyle:fontTier==='pixel12'?'normal':style.fontStyle==='italic'?'italic':'normal',
    fontFamily:declared?.family??(preserveSvgFont?style.fontFamily||QUOTE_FONT_FAMILY:fontSize===12?PIXEL_FONT_FAMILY:quoteBody?QUOTE_SERIF_FONT_FAMILY:style.fontFamily||QUOTE_FONT_FAMILY)};
}

export interface DashboardTextRun {
  fieldId?:string;
  text: string;
  x: number;
  y: number;
  fontSize: number;
  fontWeight: string;
  fontStyle: string;
  fontFamily: string;
  quoteBody: boolean;
  monoOnly?: boolean;
  fill: string;
  anchor: 'start' | 'middle' | 'end';
  letterSpacing: number;
  opacity: number;
  baseline: 'alphabetic' | 'middle';
  maxWidth: number | null;
  fontTier: 'pixel12' | 'vector';
  component: string;
  clip: {x: number; y: number; width: number; height: number};
}

export interface DashboardRenderDiagnostic {
  kind: 'svg-fallback' | 'overflow' | 'font-fallback' | 'divider-collision' | 'render-index';
  component: string;
  text: string;
  reason: string;
}

export interface DashboardTextMasks {
  monochromeText: Uint8Array;
}

export interface DashboardExport {
  svg: string;
  dividerMaskSvg?: string;
  debugSvg: string;
  textRuns: DashboardTextRun[];
  diagnostics: DashboardRenderDiagnostic[];
  renderPlan: import('./dashboard-render-model').DashboardRenderPlan;
  renderIndex?: import('./dashboard-render-model').DashboardRenderIndex;
}

export async function loadDashboardTextFonts(runs: readonly DashboardTextRun[] = []): Promise<void> {
  if (!document.fonts) throw new Error('当前浏览器不支持加载布局字体，未生成屏幕图片。');
  await loadTargetedFonts();
  const baseFonts = await Promise.all([
    document.fonts.load('400 12px "Fusion Pixel 12px Monospaced"', '还有天'),
    document.fonts.load('500 24px "Noto Sans SC"', '知书'),
    document.fonts.load('700 24px "Noto Sans SC"', '223'),
    document.fonts.load('700 24px "Noto Serif SC Quote"', '尽信书'),
  ]);
  if (!baseFonts[0].some(face => face.status === 'loaded')) throw new Error('Fusion Pixel 12px Monospaced 字体加载失败，未生成屏幕图片。');
  if (runs.length && (!baseFonts[1].some(face => face.status === 'loaded') || !baseFonts[2].some(face => face.status === 'loaded'))) {
    throw new Error('Noto Sans SC 本地字形文件未能加载，未生成屏幕图片。');
  }
  if (runs.some(run => run.fontFamily.includes('Noto Serif SC Quote')) && !baseFonts[3].some(face => face.status === 'loaded')) {
    throw new Error('思源宋体重字重文件未能加载，未生成屏幕图片。');
  }
  const requests = new Map<string, string[]>();
  for (const run of runs) {
    const family = run.fontFamily;
    const descriptor = `${run.fontStyle} ${run.fontWeight} ${run.fontSize}px ${family}`;
    const texts = requests.get(descriptor) ?? [];
    texts.push(run.text);
    requests.set(descriptor, texts);
  }
  const loadedRuns = await Promise.all([...requests].map(async ([descriptor, texts]) =>
    document.fonts.load(descriptor, texts.join(''))));
  if (loadedRuns.some(faces => faces.some(face => face.status !== 'loaded'))) {
    throw new Error('布局文字使用的字体未能加载，未生成屏幕图片。');
  }
  await document.fonts.ready;
}

function svgNumber(element: Element, name: string): number | null {
  const value = element.getAttribute(name)?.trim() ?? '';
  if (!value || value.includes('%')) return null;
  const match = /^[-+]?(?:\d+\.?\d*|\.\d+)$/.exec(value);
  if (!match) return null;
  const number = Number(match[0]);
  return Number.isFinite(number) ? number : null;
}

function supportedSvgFill(fill: string): boolean {
  return /^#(?:[\da-f]{3}|[\da-f]{6})$/i.test(fill) ||
    /^rgba?\(\s*[-+\d.%]+[, ]+\s*[-+\d.%]+[, ]+\s*[-+\d.%]+(?:\s*[,/]\s*[-+\d.%]+)?\s*\)$/i.test(fill);
}

function svgViewport(svg: SVGSVGElement, width: number, height: number) {
  const values = (svg.getAttribute('viewBox') ?? '').trim().split(/[\s,]+/).map(Number);
  if (values.length !== 4 || !values.every(Number.isFinite) || values[2] <= 0 || values[3] <= 0) return null;
  const [minX, minY, viewWidth, viewHeight] = values;
  const alignment = (svg.getAttribute('preserveAspectRatio') ?? 'xMidYMid meet').trim().split(/\s+/);
  if (alignment[0] === 'none') return {minX, minY, scaleX: width / viewWidth, scaleY: height / viewHeight, offsetX: 0, offsetY: 0};
  const scale = alignment.includes('slice') ? Math.max(width / viewWidth, height / viewHeight) : Math.min(width / viewWidth, height / viewHeight);
  const extraX = width - viewWidth * scale;
  const extraY = height - viewHeight * scale;
  const offsetX = alignment[0]?.startsWith('xMin') ? 0 : alignment[0]?.startsWith('xMax') ? extraX : extraX / 2;
  const alignName = alignment[0] ?? 'xMidYMid';
  const yAlign = alignName.includes('YMin') ? 'YMin' : alignName.includes('YMax') ? 'YMax' : 'YMid';
  const offsetY = yAlign === 'YMin' ? 0 : yAlign === 'YMax' ? extraY : extraY / 2;
  return {minX, minY, scaleX: scale, scaleY: scale, offsetX, offsetY};
}

export function mountedForMetrics(svg: SVGSVGElement): () => void {
  if (svg.isConnected) return () => {};
  const previousClass = svg.getAttribute('class');
  const host = document.createElement('div');
  host.setAttribute('aria-hidden', 'true');
  host.classList.add('dashboard-metric-host');
  svg.classList.add('dashboard-metric-root');
  host.append(svg);
  document.body.append(host);
  return () => {
    host.remove();
    if (previousClass === null) svg.removeAttribute('class');
    else svg.setAttribute('class', previousClass);
  };
}

const SVG_RENDER_PROPERTIES = [
  'color', 'fill', 'fill-opacity', 'fill-rule', 'stroke', 'stroke-width', 'stroke-opacity',
  'stroke-linecap', 'stroke-linejoin', 'stroke-dasharray', 'stroke-dashoffset', 'opacity',
  'font-family', 'font-size', 'font-weight', 'font-style', 'font-variant', 'letter-spacing',
  'text-anchor', 'dominant-baseline', 'alignment-baseline', 'visibility', 'display',
  'writing-mode', 'direction', 'shape-rendering', 'text-rendering', 'paint-order',
  'clip-path', 'mask', 'filter',
];

export function inlineSvgComputedStyles(source: SVGSVGElement, clone: SVGSVGElement) {
  const sources: SVGElement[] = [source, ...Array.from(source.querySelectorAll<SVGElement>('*'))];
  const clones: SVGElement[] = [clone, ...Array.from(clone.querySelectorAll<SVGElement>('*'))];
  sources.forEach((node, index) => {
    const target = clones[index];
    if (!target) return;
    const computed = getComputedStyle(node);
    for (const property of SVG_RENDER_PROPERTIES) {
      const value = computed.getPropertyValue(property);
      if (value && value !== 'initial' && value !== 'unset') target.setAttribute(property, value);
    }
  });
}

export function namespaceEmbeddedSvgCss(nodes: SVGElement[], ids: Map<string, string>, tileIndex: number) {
  const classes = new Map<string, string>();
  nodes.forEach(node => (node.getAttribute('class') ?? '').split(/\s+/).filter(Boolean).forEach(name => {
    if (!classes.has(name)) classes.set(name, `dashboard-${tileIndex}-${name}`);
  }));
  nodes.forEach(node => {
    const value = node.getAttribute('class');
    if (value) node.setAttribute('class', value.split(/\s+/).map(name => classes.get(name) ?? name).join(' '));
  });
  nodes.filter(node => node.localName === 'style').forEach(style => {
    let css = style.textContent ?? '';
    css = css.replace(/\.([A-Za-z_][\w-]*)/g, (match, name: string) => classes.has(name) ? `.${classes.get(name)}` : match);
    css = css.replace(/#([A-Za-z_][\w-]*)/g, (match, name: string) => ids.has(name) ? `#${ids.get(name)}` : match);
    style.textContent = css;
  });
}

function recordSvgFallback(
  cloneText: SVGTextElement | undefined,
  diagnostics: DashboardRenderDiagnostic[],
  component: string,
  text: SVGTextElement,
  reason: string,
) {
  const value = (text.textContent ?? '').replace(/\s+/g, ' ').trim();
  if (!value) return;
  cloneText?.setAttribute('data-dashboard-fallback', reason);
  diagnostics.push({kind: 'svg-fallback', component, text: value.slice(0, 120), reason});
}

function unsupportedSvgPosition(node: Element): string | null {
  for (const attribute of ['dy', 'rotate']) {
    if (node.hasAttribute(attribute)) return `属性 ${attribute} 未纳入像素坐标映射`;
  }
  if (node.hasAttribute('dx')) {
    const dx = Number.parseFloat(node.getAttribute('dx') ?? '');
    const exportGap = Number.parseFloat(node.getAttribute('data-dashboard-export-gap-before') ?? '');
    if (node.localName !== 'tspan' || !Number.isFinite(dx) || !Number.isFinite(exportGap) || exportGap < 0 || exportGap > 32)
      return 'dx 只支持带有效屏幕间距映射的 tspan';
  }
  for (const attribute of ['x', 'y']) {
    const value = node.getAttribute(attribute);
    if (value !== null && svgNumber(node, attribute) === null) return `属性 ${attribute} 含单位或多个坐标值`;
  }
  return null;
}

function textOpacity(element: Element, source: SVGSVGElement, style: CSSStyleDeclaration): number {
  let opacity = Number.parseFloat(style.fillOpacity);
  if (!Number.isFinite(opacity)) opacity = 1;
  const rgba = style.fill.match(/^rgba\([^)]*[,/]\s*([-+\d.]+%?)\s*\)$/i);
  if (rgba) {
    const alpha = rgba[1].endsWith('%') ? Number.parseFloat(rgba[1]) / 100 : Number.parseFloat(rgba[1]);
    if (Number.isFinite(alpha)) opacity *= alpha;
  }
  for (let node: Element | null = element; node; node = node.parentElement) {
    const value = Number.parseFloat(getComputedStyle(node).opacity);
    if (Number.isFinite(value)) opacity *= value;
    if (node === source) break;
  }
  return Math.max(0, Math.min(1, opacity));
}

export function collectDashboardTextRuns(
  source: SVGSVGElement,
  clone: SVGSVGElement,
  originX: number,
  originY: number,
  tileWidth: number,
  tileHeight: number,
  diagnostics: DashboardRenderDiagnostic[],
  component: string,
): DashboardTextRun[] {
  const sourceTexts = Array.from(source.querySelectorAll<SVGTextElement>('text'));
  const cloneTexts = Array.from(clone.querySelectorAll<SVGTextElement>('text'));
  const runs: DashboardTextRun[] = [];
  const failAll = (reason: string) => sourceTexts.forEach((text, index) => recordSvgFallback(cloneTexts[index], diagnostics, component, text, reason));
  const viewport = svgViewport(source, tileWidth, tileHeight);
  const rootMatrix = source.getScreenCTM();
  if (!viewport || !rootMatrix) {
    failAll(!viewport ? 'SVG 缺少有效 viewBox 或目标尺寸' : 'SVG 未挂载，无法取得屏幕变换矩阵');
    return runs;
  }
  if (Math.abs(viewport.scaleX - viewport.scaleY) > 0.01) {
    failAll('SVG 视口使用非等比缩放');
    return runs;
  }
  let inverse: DOMMatrix;
  try { inverse = rootMatrix.inverse(); } catch {
    failAll('SVG 根矩阵不可逆');
    return runs;
  }

  sourceTexts.forEach((text, index) => {
    const cloneText = cloneTexts[index];
    if (!cloneText) {
      recordSvgFallback(undefined, diagnostics, component, text, '克隆SVG中找不到对应文字节点');
      return;
    }
    const positionError = unsupportedSvgPosition(text);
    if (positionError) {
      recordSvgFallback(cloneText, diagnostics, component, text, positionError);
      return;
    }
    const textScreen = text.getScreenCTM();
    if (!textScreen) {
      recordSvgFallback(cloneText, diagnostics, component, text, '文字节点没有屏幕变换矩阵');
      return;
    }
    const matrix = inverse.multiply(textScreen);
    const scaleX = Math.hypot(matrix.a, matrix.b);
    const scaleY = Math.hypot(matrix.c, matrix.d);
    if (!Number.isFinite(scaleX) || !Number.isFinite(scaleY) || scaleY <= 0 ||
        Math.abs(matrix.b) > 0.001 || Math.abs(matrix.c) > 0.001 || Math.abs(scaleX - scaleY) > 0.01) {
      recordSvgFallback(cloneText, diagnostics, component, text, '文字包含旋转、倾斜或非等比缩放');
      return;
    }

    const spans = Array.from(text.children).filter((child): child is SVGTSpanElement => child.localName === 'tspan');
    if (text.children.length && spans.length !== text.children.length) {
      recordSvgFallback(cloneText, diagnostics, component, text, '文字节点混有非 tspan 子元素');
      return;
    }
    const spanTextOnly = spans.every(span => !span.children.length &&
      Array.from(span.childNodes).every(node => node.nodeType === Node.TEXT_NODE));
    if (!spanTextOnly) {
      recordSvgFallback(cloneText, diagnostics, component, text, 'tspan 含嵌套元素或混合节点');
      return;
    }
    const parentPositionError = unsupportedSvgPosition(text);
    if (parentPositionError) {
      recordSvgFallback(cloneText, diagnostics, component, text, parentPositionError);
      return;
    }
    const spanPositionError = spans.map(unsupportedSvgPosition).find(Boolean);
    if (spanPositionError) {
      recordSvgFallback(cloneText, diagnostics, component, text, spanPositionError);
      return;
    }

    const baseStyle = getComputedStyle(text);
    const positionedRuns = spans.length > 0 && spans.every(span => svgNumber(span, 'x') !== null && svgNumber(span, 'y') !== null);
    const inlineRuns = spans.length > 0 && spans.every(span =>
      !span.hasAttribute('x') && !span.hasAttribute('y') && !span.hasAttribute('textLength') && !span.hasAttribute('lengthAdjust') &&
      !span.hasAttribute('baseline-shift'));
    if (spans.length > 0 && !positionedRuns && !inlineRuns) {
      recordSvgFallback(cloneText, diagnostics, component, text, 'tspan 坐标组合不受支持');
      return;
    }

    const makeRun = (value: string, style: CSSStyleDeclaration, coordinateNode: Element, x: number | null, y: number | null, preserveWhitespace = false) => {
      const collapsed = value.replace(/\s+/g, ' ');
      const normalized = preserveWhitespace ? collapsed : collapsed.trim();
      const writingMode = style.getPropertyValue('writing-mode') || 'horizontal-tb';
      const dominantBaseline = style.getPropertyValue('dominant-baseline') || 'auto';
      const requestedWidth = svgNumber(coordinateNode, 'textLength');
      const fail = (reason: string) => { failureReason = reason; return false; };
      if (!normalized || style.display === 'none' || style.visibility === 'hidden') return true;
      const exportFill = coordinateNode.getAttribute('data-dashboard-export-fill') ?? style.fill;
      if (!supportedSvgFill(exportFill)) return fail('填充颜色不是可直接绘制的纯色');
      if (writingMode !== 'horizontal-tb') return fail('竖排文字暂不支持 Canvas 映射');
      if (dominantBaseline !== 'auto' && dominantBaseline !== 'alphabetic' && dominantBaseline !== 'middle') return fail(`基线 ${dominantBaseline} 暂不支持`);
      if (style.direction !== 'ltr') return fail('当前仅支持从左到右的文字方向');
      if (requestedWidth !== null && coordinateNode.getAttribute('lengthAdjust') !== 'spacingAndGlyphs') return fail('textLength 未使用 spacingAndGlyphs');
      if (coordinateNode.hasAttribute('textLength') && requestedWidth === null) return fail('textLength 含单位或格式不受支持');
      const rawSize = Number.parseFloat(style.fontSize);
      if (!Number.isFinite(rawSize) || rawSize <= 0) return fail('字号无效');
      if (x === null || y === null) return fail('文字缺少可解析的单一 x/y 坐标');
      const letterSpacingRaw = style.letterSpacing === 'normal' ? 0 : Number.parseFloat(style.letterSpacing);
      if (!Number.isFinite(letterSpacingRaw)) return fail('字距无法解析');
      const quoteBody = coordinateNode.matches('.quote-body') || coordinateNode.parentElement?.matches('.quote-body') === true;
      const ownExportDy=Number.parseFloat(coordinateNode.getAttribute('data-dashboard-export-dy')??'0');
      const parentExportDy=coordinateNode.localName==='tspan'
        ?Number.parseFloat(coordinateNode.parentElement?.getAttribute('data-dashboard-export-dy')??'0'):0;
      const exportDy=ownExportDy+parentExportDy;
      if (!Number.isFinite(exportDy) || Math.abs(exportDy) > 180) return fail('屏幕导出文字偏移超出安全范围');
      const localX = matrix.a * x + matrix.c * y + matrix.e;
      const localY = matrix.b * x + matrix.d * (y + exportDy) + matrix.f;
      const finalSize = rawSize * scaleY * viewport.scaleY;
      if (!Number.isFinite(finalSize) || finalSize < 5 || finalSize > 180) return fail('映射后的字号超出安全范围 5–180px');
      const renderingSpec=dashboardTextRenderingSpec(coordinateNode,style,finalSize,quoteBody);
      let opacity = textOpacity(coordinateNode, source, style);
      if (opacity <= 0) return false;
      runs.push({
        fieldId:coordinateNode.closest('[data-render-field]')?.getAttribute('data-render-field')??undefined,
        text: normalized,
        x: Math.round(originX + viewport.offsetX + (localX - viewport.minX) * viewport.scaleX),
        y: Math.round(originY + viewport.offsetY + (localY - viewport.minY) * viewport.scaleY),
        ...renderingSpec,
        quoteBody,
        fill: exportFill,
        anchor: style.textAnchor === 'middle' ? 'middle' : style.textAnchor === 'end' ? 'end' : 'start',
        letterSpacing: Math.round(letterSpacingRaw * scaleY * viewport.scaleY),
        opacity,
        baseline: dominantBaseline === 'middle' ? 'middle' : 'alphabetic',
        maxWidth: requestedWidth === null ? null : requestedWidth * scaleX * viewport.scaleX,
        clip: {x: originX, y: originY, width: tileWidth, height: tileHeight},
        component,
      });
      return true;
    };

    const firstRun = runs.length;
    let extracted = false;
    let failureReason = '';
    if (positionedRuns) {
      const allSpansExtracted = spans.map(span => {
        const x = svgNumber(span, 'x');
        const y = svgNumber(span, 'y');
        if (x === null || y === null) { failureReason = 'tspan 缺少可解析的单一 x/y 坐标'; return false; }
        return makeRun(span.textContent ?? '', getComputedStyle(span), span, x, y);
      });
      extracted = allSpansExtracted.length > 0 && allSpansExtracted.every(Boolean);
    } else if (inlineRuns) {
      const x = svgNumber(text, 'x');
      const y = svgNumber(text, 'y');
      if (x !== null && y !== null) {
        const parts = Array.from(text.childNodes).flatMap(node => {
          if (node.nodeType === Node.TEXT_NODE) {
            const value = node.textContent ?? '';
            return value ? [{value, style: baseStyle, element: text}] : [];
          }
          const span = node as SVGTSpanElement;
          return [{value: span.textContent ?? '', style: getComputedStyle(span), element: span}];
        });
        const extractedParts = parts.map(part => makeRun(part.value, part.style, part.element, x, y, true));
        extracted = extractedParts.length > 0 && extractedParts.every(Boolean);
        if (extracted) {
          const group = runs.slice(firstRun);
          const widths = group.map(measureDashboardRunWidth);
          const gaps = spans.map(span => Number.parseFloat(span.getAttribute('data-dashboard-export-gap-before') ?? '0'));
          if (gaps.some(gap => !Number.isFinite(gap) || gap < 0 || gap > 32)) {
            extracted = false;
            failureReason = 'tspan 的导出间距超出安全范围';
          }
          const totalWidth = widths.reduce((sum, width) => sum + width, 0) + gaps.reduce((sum, gap) => sum + gap, 0);
          const anchor = baseStyle.textAnchor === 'middle' ? 'middle' : baseStyle.textAnchor === 'end' ? 'end' : 'start';
          let cursor = group[0].x - (anchor === 'middle' ? totalWidth / 2 : anchor === 'end' ? totalWidth : 0);
          group.forEach((run, runIndex) => {
            cursor += gaps[runIndex] ?? 0;
            run.x = Math.round(cursor);
            run.anchor = 'start';
            cursor += widths[runIndex];
          });
        }
      } else failureReason = 'text 缺少可解析的单一 x/y 坐标';
    } else {
      const x = svgNumber(text, 'x');
      const y = svgNumber(text, 'y');
      if (x !== null && y !== null) extracted = makeRun(text.textContent ?? '', baseStyle, text, x, y);
      else failureReason = 'text 缺少可解析的单一 x/y 坐标';
    }
    if (extracted) {
      cloneText.setAttribute('visibility', 'hidden');
      cloneText.querySelectorAll<SVGElement>('*').forEach(descendant => descendant.setAttribute('visibility', 'hidden'));
    }
    else {
      runs.splice(firstRun);
      if (failureReason) {
        recordSvgFallback(cloneText, diagnostics, component, text, failureReason);
      }
    }
  });
  return runs;
}

function dashboardCanvasFont(run: DashboardTextRun) {
  const fontFamily = run.fontTier === 'pixel12' && !run.fontFamily.includes('Dashboard') ? `${PIXEL_FONT_FAMILY}, ${run.fontFamily}` : run.fontFamily;
  return `${run.fontStyle} ${run.fontWeight} ${run.fontSize}px ${fontFamily}`;
}

function configureDashboardCanvasFont(context: CanvasRenderingContext2D, run: DashboardTextRun) {
  context.font = dashboardCanvasFont(run);
  const kerningContext = context as CanvasRenderingContext2D & {fontKerning?: string};
  if (run.fontTier === 'pixel12') kerningContext.fontKerning = 'none';
}

let dashboardMeasureContext: CanvasRenderingContext2D | null | undefined;

function measureDashboardRunWidth(run: DashboardTextRun): number {
  if (dashboardMeasureContext === undefined) dashboardMeasureContext = document.createElement('canvas').getContext('2d');
  const context = dashboardMeasureContext;
  if (!context) return run.fontSize * Array.from(run.text).length;
  configureDashboardCanvasFont(context, run);
  return Math.max(0, context.measureText(run.text).width + run.letterSpacing * Math.max(0, Array.from(run.text).length - 1));
}

/** Canvas text metrics are a conservative estimate, not a raster pixel mask. */
export function measureDashboardTextBounds(run:DashboardTextRun):{x:number;y:number;width:number;height:number}|null {
  if(dashboardMeasureContext===undefined)dashboardMeasureContext=document.createElement('canvas').getContext('2d');
  const context=dashboardMeasureContext;if(!context)return null;
  configureDashboardCanvasFont(context,run);context.textBaseline=run.baseline;
  const metrics=context.measureText(run.text);
  if(![metrics.width,metrics.actualBoundingBoxLeft,metrics.actualBoundingBoxRight,metrics.actualBoundingBoxAscent,metrics.actualBoundingBoxDescent].every(Number.isFinite))return null;
  const spacing=run.letterSpacing*Math.max(0,Array.from(run.text).length-1);
  const natural=metrics.width+spacing,scale=run.maxWidth!==null&&natural>0?run.maxWidth/natural:1;
  const width=natural*scale,origin=Math.round(run.anchor==='middle'?run.x-width/2:run.anchor==='end'?run.x-width:run.x);
  const left=Math.floor(origin-metrics.actualBoundingBoxLeft*scale-2);
  const right=Math.ceil(origin+(metrics.actualBoundingBoxRight+Math.max(0,spacing))*scale+2);
  const top=Math.floor(run.y-metrics.actualBoundingBoxAscent-2),bottom=Math.ceil(run.y+metrics.actualBoundingBoxDescent+2);
  const x=Math.max(left,run.clip.x),y=Math.max(top,run.clip.y);
  const endX=Math.min(right,run.clip.x+run.clip.width),endY=Math.min(bottom,run.clip.y+run.clip.height);
  return endX>x&&endY>y?{x,y,width:endX-x,height:endY-y}:null;
}

export function dashboardTextOverflowDiagnostics(runs: readonly DashboardTextRun[]): DashboardRenderDiagnostic[] {
  if (dashboardMeasureContext === undefined) dashboardMeasureContext = document.createElement('canvas').getContext('2d');
  const context = dashboardMeasureContext;
  if (!context) return [];
  return runs.flatMap(run => {
    configureDashboardCanvasFont(context, run);
    context.textBaseline = run.baseline;
    const metrics = context.measureText(run.text);
    const measuredWidth = measureDashboardRunWidth(run);
    const width = run.maxWidth ?? measuredWidth;
    const originX = run.anchor === 'middle' ? run.x - width / 2 : run.anchor === 'end' ? run.x - width : run.x;
    const scaleX = measuredWidth > 0 ? width / measuredWidth : 1;
    const left = originX - Math.max(0, metrics.actualBoundingBoxLeft) * scaleX;
    const right = originX + Math.max(width, metrics.actualBoundingBoxRight * scaleX);
    const top = run.y - (metrics.actualBoundingBoxAscent || run.fontSize);
    const bottom = run.y + (metrics.actualBoundingBoxDescent || Math.ceil(run.fontSize * 0.25));
    const {x, y, width: clipWidth, height: clipHeight} = run.clip;
    if (left >= x && right <= x + clipWidth && top >= y && bottom <= y + clipHeight) return [];
    return [{kind: 'overflow' as const, component: run.component, text: run.text.slice(0, 120), reason: '文字超出组件边界，超出部分会被裁切'}];
  });
}

function drawTextRun(context: CanvasRenderingContext2D, run: DashboardTextRun) {
  configureDashboardCanvasFont(context, run);
  context.textAlign = 'left';
  context.textBaseline = run.baseline;
  context.direction = 'ltr';
  context.fillStyle = run.fill;
  context.globalAlpha = run.opacity;
  const metrics = context.measureText(run.text);
  const spacing = run.letterSpacing;
  const glyphs = Array.from(run.text);
  const width = metrics.width + spacing * Math.max(0, glyphs.length - 1);
  const scaleX = run.maxWidth !== null && width > 0 ? run.maxWidth / width : 1;
  const paintedWidth = width * scaleX;
  const originX = run.anchor === 'middle' ? run.x - paintedWidth / 2 : run.anchor === 'end' ? run.x - paintedWidth : run.x;
  context.save();
  context.translate(Math.round(originX), 0);
  context.scale(scaleX, 1);
  if (Math.abs(spacing) < 0.001) {
    context.fillText(run.text, 0, run.y);
    context.restore();
    return;
  }
  let x = 0;
  glyphs.forEach(glyph => {
    context.fillText(glyph, Math.round(x), run.y);
    x += context.measureText(glyph).width + spacing;
  });
  context.restore();
}

/** Isolated alpha footprint only: not composited ownership or a refresh mask. */
export function encodeAlphaRuns(rgba:Uint8ClampedArray,width:number,height:number,originX:number,originY:number,maxSpans:number){
  if(rgba.length!==width*height*4||maxSpans<0)throw new Error('像素覆盖数据无效。');
  const spans:number[][]=[];let pixels=0;
  for(let y=0;y<height;y++){
    let start=-1;
    for(let x=0;x<=width;x++){
      const covered=x<width&&rgba[(y*width+x)*4+3]>0;
      if(covered){pixels++;if(start<0)start=x;}
      if(!covered&&start>=0){
        if(spans.length>=maxSpans)return {status:'span-limit',pixels:null,spans:[]};
        spans.push([originY+y,originX+start,originX+x]);start=-1;
      }
    }
  }
  return {status:'observed',pixels,spans};
}

export function drawDashboardTextRuns(
  context: CanvasRenderingContext2D,
  runs: DashboardTextRun[],
  width: number,
  height: number,
): DashboardTextMasks {
  const monochromeMaskCanvas = document.createElement('canvas');
  monochromeMaskCanvas.width = width;
  monochromeMaskCanvas.height = height;
  const monochromeMaskContext = monochromeMaskCanvas.getContext('2d', {willReadFrequently: true});
  if (!monochromeMaskContext) throw new Error('浏览器无法创建单色文字遮罩。');
  context.imageSmoothingEnabled = false;
  monochromeMaskContext.imageSmoothingEnabled = false;
  for (const run of runs) {
    context.save();
    context.beginPath();
    context.rect(run.clip.x, run.clip.y, run.clip.width, run.clip.height);
    context.clip();
    drawTextRun(context, run);
    context.restore();
    // The old masks were ORed as booleans by the frame quantizer. Keep the
    // same covered-pixel set in one binary mask; text never carries gray levels.
    if (run.fontTier === 'pixel12' || run.monoOnly ||
        (isEndpointTextColor(run.fill) && run.opacity >= 0.98)) {
      monochromeMaskContext.save();
      monochromeMaskContext.beginPath();
      monochromeMaskContext.rect(run.clip.x, run.clip.y, run.clip.width, run.clip.height);
      monochromeMaskContext.clip();
      drawTextRun(monochromeMaskContext, {...run, fill: '#fff'});
      monochromeMaskContext.restore();
    }
  }
  const alpha = monochromeMaskContext.getImageData(0, 0, width, height).data;
  const monochromeText = new Uint8Array(width * height);
  for (let pixel = 0; pixel < monochromeText.length; pixel++) {
    monochromeText[pixel] = alpha[pixel * 4 + 3] > 0 ? 1 : 0;
  }
  return {monochromeText};
}

function isEndpointTextColor(fill: string): boolean {
  const hex = /^#([\da-f]{3}|[\da-f]{6})$/i.exec(fill.trim());
  let channels: number[] | null = null;
  if (hex) {
    channels = hex[1].length === 3
      ? [...hex[1]].map(channel => Number.parseInt(channel + channel, 16))
      : [0, 2, 4].map(index => Number.parseInt(hex[1].slice(index, index + 2), 16));
  } else {
    const rgb = /^rgba?\(\s*(\d+(?:\.\d+)?)\s*[, ]+\s*(\d+(?:\.\d+)?)\s*[, ]+\s*(\d+(?:\.\d+)?)/i.exec(fill.trim());
    if (rgb) channels = rgb.slice(1, 4).map(Number);
  }
  if (!channels) return false;
  return channels.every(channel => channel <= 32) || channels.every(channel => channel >= 235);
}

