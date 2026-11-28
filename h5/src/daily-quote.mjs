import {renderFieldBinding,renderFieldBindingsAttribute,serializeRenderFieldBindings} from './dashboard-field-bindings.mjs';
import {catalogQuoteLayouts,shortQuoteAuthorIndices} from './daily-quote-catalog-layout.mjs';
// Layout is calculated in final panel pixels, then scaled into the 800x120 SVG viewBox.
// The 2x1 dashboard export scales that viewBox back to 533 1/3 x 80, so net scale is 1:1.
const SVG_SCALE = 1.5;
const PANEL_WIDTH = 2 * 800 / 3;
const PANEL_HEIGHT = 80;
const CJK_FONT_FAMILY = '"Microsoft YaHei", "PingFang SC", "Noto Sans CJK SC", sans-serif';
export const QUOTE_SERIF_FONT_FAMILY = '"Noto Serif SC Quote", "Noto Serif SC", Georgia, serif';
const QUOTE_FONT_FAMILY = QUOTE_SERIF_FONT_FAMILY;
const AUTHOR_FONT_FAMILY = '"Fusion Pixel 12px Monospaced"';
const AUTHOR_RULE_FONT_FAMILY = `"Noto Sans SC", ${CJK_FONT_FAMILY}`;
const SAFE_X = 15;
const CONTENT_WIDTH = PANEL_WIDTH - SAFE_X * 2;
const BODY_TOP = 9;
const BODY_BOTTOM = 66;
const BODY_HEIGHT = BODY_BOTTOM - BODY_TOP;
const AUTHOR_X = PANEL_WIDTH - SAFE_X;
const AUTHOR_Y = 76;
const AUTHOR_SIZE = 12;
const AUTHOR_STAMP_HEIGHT = 16;
const AUTHOR_STAMP_PAD_X = 4;
const MAX_SINGLE = 36;
const MIN_SINGLE = 18;
const MIN_WRAP = 14;
const MAX_LINES = 5;
const MIN_LAYOUT_FONT = 7;
const LINE_HEIGHT_RATIO = 1.08;
const OPENING_PUNCTUATION = new Set(['(', '[', '{', '“', '‘', '「', '『', '（', '【', '《', '〈']);
const CLOSING_PUNCTUATION = new Set([')', ']', '}', '，', '。', '、', '；', '：', '！', '？', '…', '”', '’', '」', '』', '）', '】', '》', '〉', ',', '.', ';', ':', '!', '?']);
const ENGLISH_FUNCTION_WORD = /^(?:a|an|the|of|to|from|in|on|at|for|and|or|but|nor|so|yet|with|by|as|than|that|which|who|whom|whose|because|if|when|while|although|though|unless|until|into|upon|over|under|after|before)$/i;
const ENGLISH_AUXILIARY = /^(?:is|are|was|were|be|been|being|has|have|had|will|would|can|could|should|must|may|might)$/i;
const ENGLISH_CONJUNCTION = /^(?:and|or|but|yet|so|for|nor)$/i;
const ENGLISH_BAD_LINE_START = /^(?:a|an|the|of|to|for|from|in|on|at|by|with|and|or|but|nor|so|yet|as|than|that|which|who|whom|whose|because|if|when|while|although|though|unless|until|into|upon|over|under|after|before)$/i;
const CHINESE_FUNCTION_END = new Set(['的', '了', '而', '与', '和', '或', '但', '却', '则', '故', '也', '都', '很', '在', '于', '之', '其']);
const CHINESE_CONJUNCTION = new Set(['而', '与', '和', '或', '但', '却', '则', '故']);

const fontMeasureCache = new Map();
function measureAuthor(text) {
  const fallback = graphemes(text).reduce((sum, char) => sum + (/[\u0000-\u00ff]/u.test(char) ? AUTHOR_SIZE * 0.56 : AUTHOR_SIZE), 0);
  if (typeof document === 'undefined') return fallback;
  const canvas = measureAuthor.canvas || (measureAuthor.canvas = document.createElement('canvas'));
  const context = canvas.getContext('2d');
  if (!context) return fallback;
  context.font = `400 ${AUTHOR_SIZE}px ${AUTHOR_FONT_FAMILY}`;
  return context.measureText(text).width || fallback;
}
function authorBaseline(text, centerY) {
  if (typeof document === 'undefined') return centerY + 4;
  const canvas = measureAuthor.canvas || (measureAuthor.canvas = document.createElement('canvas'));
  const context = canvas.getContext('2d');
  if (!context) return centerY + 4;
  context.font = `400 ${AUTHOR_SIZE}px ${AUTHOR_FONT_FAMILY}`;
  context.textBaseline = 'alphabetic';
  const {actualBoundingBoxAscent: ascent, actualBoundingBoxDescent: descent} = context.measureText(text);
  return Number.isFinite(ascent) && Number.isFinite(descent) && ascent + descent > 0
    ? Math.round(centerY + (ascent - descent) / 2) : centerY + 4;
}
function authorMarkup(author) {
  if (!author) return '';
  const lineGap = 4;
  const dashWidth = measureAuthor('—');
  const maxNameWidth=AUTHOR_X-SAFE_X-AUTHOR_STAMP_PAD_X*2-lineGap-dashWidth-1;
  const units=graphemes(author);
  let visibleAuthor=units.join('');
  if(measureAuthor(visibleAuthor)>maxNameWidth){
    while(units.length&&measureAuthor(`${units.join('')}…`)>maxNameWidth)units.pop();
    visibleAuthor=units.length?`${units.join('')}…`:'';
  }
  if(!visibleAuthor)return '';
  const nameWidth = measureAuthor(visibleAuthor);
  const badgeWidth = Math.ceil(nameWidth + AUTHOR_STAMP_PAD_X * 2);
  const badgeX = AUTHOR_X - badgeWidth;
  const lineX = badgeX - lineGap - dashWidth;
  const badgeY = AUTHOR_Y - AUTHOR_SIZE - 2;
  const textY = authorBaseline(visibleAuthor, badgeY + AUTHOR_STAMP_HEIGHT / 2);
  const ruleCenterY = badgeY + AUTHOR_STAMP_HEIGHT / 2;
  return `<text data-dashboard-export-font="svg" class="quote-author-rule" x="${lineX}" y="${ruleCenterY}" dominant-baseline="middle" font-family='${AUTHOR_RULE_FONT_FAMILY}' font-size="10" font-weight="600" fill="#111">—</text><rect class="quote-author-stamp" x="${badgeX}" y="${badgeY}" width="${badgeWidth}" height="${AUTHOR_STAMP_HEIGHT}" fill="#111" shape-rendering="crispEdges"/><text class="quote-author-name" data-font-tier="T12" x="${AUTHOR_X - AUTHOR_STAMP_PAD_X}" y="${textY}" text-anchor="end" dominant-baseline="alphabetic" font-family='${AUTHOR_FONT_FAMILY}' font-size="${AUTHOR_SIZE}" font-weight="400" fill="#fff">${escapeXml(visibleAuthor)}</text>`;
}

export function clearDailyQuoteFontMetrics() {
  fontMeasureCache.clear();
}

function normalizeText(value) {
  return String(value ?? '').replace(/\s+/gu, ' ').trim();
}

function normalizeQuoteSource(value, language) {
  const text = normalizeText(value);
  return language === 'en'
    ? text.replace(/(\p{L}) *‘ *(s|d|m|re|ll|ve|t)(?![\p{L}’'”])/giu, "$1’$2")
    : text;
}

function normalizeQuoteText(value, language) {
  const text = normalizeQuoteSource(value, language);
  return language === 'en' ? text.replace(/[\u2019\uff07]/gu, "'") : text;
}

function graphemes(text) {
  if (typeof Intl !== 'undefined' && Intl.Segmenter) {
    const segmenter = new Intl.Segmenter(undefined, { granularity: 'grapheme' });
    return Array.from(segmenter.segment(text), item => item.segment);
  }
  return Array.from(text);
}

function measure(text, size, language) {
  const cacheKey = `${language}:${size}:${text}`;
  if (fontMeasureCache.has(cacheKey)) return fontMeasureCache.get(cacheKey);
  const isEnglish = language === 'en';
  const fallbackWidth = graphemes(text).reduce((sum, char) => {
    if (/\s/u.test(char)) return sum + size * 0.28;
    if (/[ilI.,'`:;]/u.test(char)) return sum + size * 0.3;
    if (/[mwMW@%&]/u.test(char)) return sum + size * 0.78;
    if (/[A-Z]/u.test(char)) return sum + size * 0.64;
    return sum + size * (isEnglish ? 0.54 : 1);
  }, 0);
  let result = { width: fallbackWidth, ascent: size * 0.79, descent: size * 0.22 };
  if (typeof document !== 'undefined') {
    const canvas = measure.canvas || (measure.canvas = document.createElement('canvas'));
    const ctx = canvas.getContext('2d');
    if (ctx) {
      ctx.font = `700 ${size}px ${QUOTE_FONT_FAMILY}`;
      const metrics = ctx.measureText(text);
      result = {
        width: metrics.width,
        ascent: metrics.actualBoundingBoxAscent || size * 0.79,
        descent: metrics.actualBoundingBoxDescent || size * 0.22,
      };
    }
  }
  if (fontMeasureCache.size > 12000) fontMeasureCache.clear();
  fontMeasureCache.set(cacheKey, result);
  return result;
}

function splitUnits(text, language) {
  return language === 'en' ? text.split(' ').filter(Boolean) : graphemes(text);
}

function joinUnits(units, language, start = 0, end = units.length) {
  return language === 'en' ? units.slice(start, end).join(' ') : units.slice(start, end).join('');
}

function legalBreak(units, end, language) {
  if (end <= 0 || end >= units.length) return true;
  if (language === 'en') return true;
  return !OPENING_PUNCTUATION.has(units[end - 1]) && !CLOSING_PUNCTUATION.has(units[end]);
}

function contentBox(maxWidth) {
  const left = (PANEL_WIDTH - maxWidth) / 2;
  return { left, center: left + maxWidth / 2, width: maxWidth };
}

function lineStart(maxWidth, alignment = 'start') {
  const box = contentBox(maxWidth);
  return alignment === 'center'
    ? { x: Math.round(box.center), anchor: 'middle', available: maxWidth }
    : { x: Math.round(box.left), anchor: 'start', available: maxWidth };
}

function semanticPenalty(units, end, language) {
  if (end <= 0 || end >= units.length) return 0;
  const previous = units[end - 1];
  const next = units[end];
  if (/[。！？.!?]$/u.test(previous)) return 0;
  if (/[，、；：,;:]$/u.test(previous)) return 0.1;
  if (language === 'en') {
    if (ENGLISH_CONJUNCTION.test(previous.replace(/[.,!?;:]$/u, '')) || ENGLISH_CONJUNCTION.test(next.replace(/^[“‘([{]+/u, ''))) return 0.2;
    return 0.3;
  }
  if (CHINESE_CONJUNCTION.has(previous) || CHINESE_CONJUNCTION.has(next)) return 0.2;
  return 0.3;
}

function visualCount(text, language) {
  if (language === 'en') return splitUnits(text, language).length;
  return graphemes(text).filter(unit => !/[\s\p{P}\p{S}]/u.test(unit)).length;
}

function countForLine(text, language) {
  if (language === 'en') {
    const chars = graphemes(text).filter(unit => !/\s/u.test(unit)).length;
    return { words: splitUnits(text, language).length, chars };
  }
  return { chars: visualCount(text, language) };
}

function danglingFunctionEnding(text, language, completeQuote = false) {
  if (language === 'en') {
    const last = text.replace(/[.!?;:,”’"')\]]+$/u, '').trim().split(/\s+/u).at(-1) || '';
    return ENGLISH_FUNCTION_WORD.test(last) || (!completeQuote && ENGLISH_AUXILIARY.test(last));
  }
  const rawLast = graphemes(text).at(-1) || '';
  if (completeQuote && /[。！？.!?]$/u.test(rawLast)) return false;
  return CHINESE_FUNCTION_END.has(rawLast);
}

function badLineStart(text, language) {
  if (language !== 'en') return false;
  const first = text.trim().split(/\s+/u)[0]?.replace(/^[“‘([{]+/u, '') || '';
  return ENGLISH_BAD_LINE_START.test(first);
}

function clauseBreakBefore(units, end, language) {
  if (language !== 'en' || end <= 0) return false;
  return /[;:]$/u.test(units[end - 1]) ||
    (/,$/u.test(units[end - 1]) && ENGLISH_CONJUNCTION.test(units[end] || ''));
}

function minimumLineCount(language, priorCount, firstLine = false) {
  if (language === 'en') return firstLine ? 3 : Math.max(3, Math.ceil(priorCount * 0.4));
  return firstLine ? 4 : Math.max(6, Math.ceil(priorCount * 0.45));
}

function makeLayout(lines, size, maxWidth, maxHeight, language, alignment = 'start', mode = 'multiline') {
  const lineHeight = size * LINE_HEIGHT_RATIO;
  const metrics = lines.map(line => {
    const startInfo = lineStart(maxWidth, alignment);
    return { ...measure(line, size, language), ...startInfo };
  });
  const totalHeight = metrics[0].ascent + lineHeight * (lines.length - 1) + metrics.at(-1).descent;
  if (totalHeight > maxHeight) return null;
  if (metrics.some(item => item.width > item.available)) return null;

  const verticallyCentered = alignment === 'center' || (language === 'en' && lines.length > 1);
  const firstBaseline = verticallyCentered
    ? BODY_TOP + (maxHeight - totalHeight) / 2 + metrics[0].ascent
    : BODY_TOP + metrics[0].ascent;
  const ys = metrics.map((_, index) => Math.round(firstBaseline + lineHeight * index));
  if (ys.at(-1) + metrics.at(-1).descent > BODY_BOTTOM) return null;
  return {
    lines,
    xs: metrics.map(item => item.x),
    anchors: metrics.map(item => item.anchor),
    ys: language === 'en' && lines.length === 2 ? ys.map(y => y - 3) : ys,
    fontSize: size,
    lineHeight,
    mode,
    coordinateScale: SVG_SCALE,
  };
}

function shortQuoteSize(text, language) {
  if (language === 'en') {
    const words = splitUnits(text, language).length;
    const chars = graphemes(text).length;
    if (words <= 3) return 20;
    if (words <= 5 && chars <= 30) return 18;
    return null;
  }
  const count = visualCount(text, language);
  if (count >= 1 && count <= 8) return MAX_SINGLE;
  return null;
}

function candidateTwoLines(units, size, maxWidth, language, allowCoordinatedStart = false) {
  let best = null;
  for (let end = 1; end < units.length; end += 1) {
    if (!legalBreak(units, end, language)) continue;
    const lines = [joinUnits(units, language, 0, end), joinUnits(units, language, end)];
    const metrics = lines.map(line => measure(line, size, language));
    if (metrics.some(item => item.width > maxWidth)) {
      if (metrics[0].width > maxWidth) break;
      continue;
    }
    const coordinatedStart = allowCoordinatedStart && ENGLISH_CONJUNCTION.test(units[end] || '') &&
      !!units[end + 1] && !badLineStart(units[end + 1], language);
    if (badLineStart(lines[1], language) && !clauseBreakBefore(units, end, language) && !coordinatedStart) continue;
    const counts = lines.map(line => countForLine(line, language));
    const firstCount = language === 'en' ? counts[0].words : counts[0].chars;
    const tailCount = language === 'en' ? counts[1].words : counts[1].chars;
    if (firstCount < minimumLineCount(language, 0, true)) continue;
    if (tailCount < minimumLineCount(language, firstCount)) continue;
    if (language === 'en' && counts[1].chars < 8) continue;
    if (metrics[1].width < maxWidth * 0.5) continue;
    if (danglingFunctionEnding(lines[0], language) || danglingFunctionEnding(lines[1], language, true)) continue;
    const balance = Math.abs(metrics[0].width - metrics[1].width) / maxWidth;
    const tail = metrics[1].width / maxWidth;
    const cost = 2 * Math.max(0, 0.55 - tail) ** 2 + 1.2 * balance ** 2 + semanticPenalty(units, end, language);
    if (!best || cost < best.score) best = { lines, score: cost };
  }
  return best;
}

function balancedSegments(units, size, maxWidth, count, language) {
  if (count < 3 || count > MAX_LINES || count > units.length) return null;
  const memo = new Map();

  function solve(start, row, priorCount) {
    const key = `${start}:${row}:${priorCount}`;
    if (memo.has(key)) return memo.get(key);
    const rowsLeft = count - row;
    const unitsLeft = units.length - start;
    if (unitsLeft < rowsLeft) return null;

    if (rowsLeft === 1) {
      const line = joinUnits(units, language, start);
      const metric = measure(line, size, language);
      const lineCount = countForLine(line, language);
      const visualCountValue = language === 'en' ? lineCount.words : lineCount.chars;
      if (metric.width > maxWidth || metric.width < maxWidth * 0.5 || visualCountValue < minimumLineCount(language, priorCount)) return null;
      if (language === 'en' && lineCount.chars < 8) return null;
      if (danglingFunctionEnding(line, language, true)) return null;
      const tail = metric.width / maxWidth;
      const result = { score: 2 * Math.max(0, 0.55 - tail) ** 2, lines: [line], widths: [metric.width] };
      memo.set(key, result);
      return result;
    }

    let best = null;
    const lastEnd = units.length - rowsLeft + 1;
    for (let end = start + 1; end <= lastEnd; end += 1) {
      if (!legalBreak(units, end, language)) continue;
      const line = joinUnits(units, language, start, end);
      const metric = measure(line, size, language);
      if (metric.width > maxWidth) break;
      if (row > 0 && badLineStart(line, language) && !clauseBreakBefore(units, end, language)) continue;
      const lineCount = countForLine(line, language);
      const visualCountValue = language === 'en' ? lineCount.words : lineCount.chars;
      if (visualCountValue < minimumLineCount(language, priorCount, row === 0)) continue;
      if (row > 0 && metric.width < maxWidth * 0.45) continue;
      if (row === 0 && (language === 'en' ? visualCountValue < 3 : visualCountValue < 4)) continue;
      if (danglingFunctionEnding(line, language)) continue;
      const tail = solve(end, row + 1, visualCountValue);
      if (!tail) continue;
      const ratio = metric.width / maxWidth;
      const balancePenalty = 1.2 * (ratio - 0.7) ** 2;
      const candidate = {
        score: balancePenalty + semanticPenalty(units, end, language) + tail.score,
        lines: [line, ...tail.lines],
        widths: [metric.width, ...tail.widths],
      };
      if (!best || candidate.score < best.score) best = candidate;
    }
    memo.set(key, best);
    return best;
  }

  const result = solve(0, 0, 0);
  if (!result) return null;
  return { ...result, score: result.score + (count - 2) * 0.025 };
}

function wrapOverlongEnglishWords(units, size, maxWidth) {
  const fits = text => measure(text, size, 'en').width <= maxWidth;
  const lines = [];
  let line = '';
  for (const word of units) {
    const joined = line ? `${line} ${word}` : word;
    if (fits(joined)) {
      line = joined;
      continue;
    }
    if (line) lines.push(line);
    line = '';
    for (const glyph of graphemes(word)) {
      if (!fits(line + glyph)) {
        if (!line || lines.length === MAX_LINES - 1) return null;
        lines.push(line);
        line = '';
        if (!fits(glyph)) return null;
      }
      line += glyph;
    }
    if (lines.length >= MAX_LINES) return null;
  }
  if (line) lines.push(line);
  return lines;
}

export function quoteTextLayout(value, language = 'zh', options = {}) {
  const text = normalizeQuoteSource(value, language);
  const maxWidth = Math.max(1, Number(options.maxWidth) || CONTENT_WIDTH);
  const maxHeight = Math.max(1, Number(options.maxHeight) || BODY_HEIGHT);
  if (!text) return { lines: [], xs: [], anchors: [], ys: [], fontSize: MIN_SINGLE, lineHeight: MIN_SINGLE, mode: 'empty', coordinateScale: SVG_SCALE };
  const units = splitUnits(text, language);

  const shortSize = shortQuoteSize(text, language);
  if (shortSize) {
    for (let size = shortSize; size >= MIN_SINGLE; size -= 1) {
      const layout = makeLayout([text], size, maxWidth, maxHeight, language, 'center', 'short');
      if (layout && measure(text, size, language).width <= maxWidth) return layout;
    }
  }

  let singleLayout = null;
  for (let size = MAX_SINGLE; size >= MIN_SINGLE; size -= 1) {
    const metrics = measure(text, size, language);
    if (metrics.width <= maxWidth && metrics.ascent + metrics.descent <= maxHeight) {
      const layout = makeLayout([text], size, maxWidth, maxHeight, language, 'center', 'single');
      if (layout) {
        singleLayout = layout;
        break;
      }
    }
  }
  if (singleLayout?.fontSize >= 22) return singleLayout;

  let bestMulti = null;
  const chineseSizeReduction = language === 'en' ? 0 : 1;
  const maxTwoLineFont = Math.floor(maxHeight / (0.79 + LINE_HEIGHT_RATIO + 0.22)) - chineseSizeReduction;
  for (let size = maxTwoLineFont; size >= MIN_LAYOUT_FONT; size -= 1) {
    const candidate = candidateTwoLines(units, size, maxWidth, language);
    if (!candidate) continue;
    const layout = makeLayout(candidate.lines, size, maxWidth, maxHeight, language, 'start', 'multiline');
    if (layout) {
      // Consider a conjunction-led continuation at the already selected size.
      const coordinated = language === 'en' ? candidateTwoLines(units, size, maxWidth, language, true) : null;
      const balanced = coordinated && makeLayout(coordinated.lines, size, maxWidth, maxHeight, language, 'start', 'multiline');
      bestMulti = balanced ? { ...balanced, score: coordinated.score } : { ...layout, score: candidate.score };
      break;
    }
  }
  // At 19 px and above a two-line layout is larger than any 3+ line fit in this slot.
  if (bestMulti?.fontSize >= 19) {
    delete bestMulti.score;
    return bestMulti;
  }

  for (let count = 3; count <= MAX_LINES; count += 1) {
    const maxSizeForCount = Math.floor(maxHeight / (0.79 + LINE_HEIGHT_RATIO * (count - 1) + 0.22)) - chineseSizeReduction;
    for (let size = maxSizeForCount; size >= MIN_LAYOUT_FONT; size -= 1) {
      const candidate = balancedSegments(units, size, maxWidth, count, language);
      if (!candidate) continue;
      const layout = makeLayout(candidate.lines, size, maxWidth, maxHeight, language, 'start', 'multiline');
      if (layout && (!bestMulti || layout.fontSize > bestMulti.fontSize || (layout.fontSize === bestMulti.fontSize && candidate.score < bestMulti.score))) {
        bestMulti = { ...layout, score: candidate.score };
      }
      if (layout) break;
    }
  }

  if (bestMulti && (!singleLayout || bestMulti.fontSize >= singleLayout.fontSize)) {
    delete bestMulti.score;
    return bestMulti;
  }
  if (singleLayout) return singleLayout;

  // Preserve the whole quotation if a pathological long line has no balanced split.
  for (let size = MIN_WRAP; size >= 8; size -= 1) {
    const metrics = measure(text, size, language);
    if (metrics.width <= maxWidth) {
      const layout = makeLayout([text], size, maxWidth, maxHeight, language, 'center', 'single');
      if (layout) return layout;
    }
  }
  if (language === 'en' && units.some(word => measure(word, 8, language).width > maxWidth)) {
    for (let size = maxTwoLineFont; size >= MIN_LAYOUT_FONT; size -= 1) {
      const lines = wrapOverlongEnglishWords(units, size, maxWidth);
      const layout = lines && makeLayout(lines, size, maxWidth, maxHeight, language);
      if (layout) return layout;
    }
  }
  return { lines: [text], xs: [contentBox(maxWidth).center], anchors: ['middle'], ys: [BODY_TOP + measure(text, MIN_WRAP, language).ascent], fontSize: Math.max(8, MIN_WRAP), lineHeight: MIN_WRAP, mode: 'overflow', coordinateScale: SVG_SCALE };
}

function dailyQuoteBindings(text,author){
  return {'daily-quote.body':renderFieldBinding('daily-quote.render-input',['text','language'],text,!!text),
    'daily-quote.author':renderFieldBinding('daily-quote.render-input',['author'],author,true)};
}

export function dailyQuoteDisplayLayout(quote, language) {
  const index = quote.catalogIndex;
  const text = String(quote.text ?? '');
  const plan = Number.isInteger(index) && index >= 0
    ? catalogQuoteLayouts[index * 2 + Number(language === 'en')] : undefined;
  if (plan) {
    const bytes = new TextEncoder().encode(text);
    let fingerprint = 2166136261;
    for (const byte of bytes) fingerprint = Math.imul(fingerprint ^ byte, 16777619) >>> 0;
    if (fingerprint === plan[0]) {
      const decoder = new TextDecoder();
      const lines = [], xs = [], ys = [], anchors = [];
      let start = 0;
      for (let i = 2; i < plan.length; i += 2) {
        const end = plan[i], position = plan[i+1];
        lines.push(decoder.decode(bytes.subarray(start,end)).trim());
        xs.push(position >> 7);
        ys.push(position & 127);
        anchors.push('start');
        start = end;
      }
      const shortAuthor = language === 'en' && shortQuoteAuthorIndices.has(index);
      return {lines,xs,ys,anchors,fontSize:plan[1],shortAuthor};
    }
  }
  return quoteTextLayout(text,language);
}

function displayedQuoteAuthor(quote, layout) {
  const author = normalizeText(quote.author);
  const suffix = layout.shortAuthor ? author.indexOf(' (') : -1;
  return suffix > 0 ? author.slice(0, suffix) : author;
}

export function dailyQuoteSvg(quote = {}) {
  const language = quote.language === 'en' ? 'en' : 'zh';
  const text = normalizeText(quote.text);
  const layout = dailyQuoteDisplayLayout(quote, language);
  const author = displayedQuoteAuthor(quote, layout);
  const lines = layout.lines.map((line, index) =>
    `<tspan x="${layout.xs[index]}" y="${layout.ys[index]}" text-anchor="${layout.anchors[index]}">${escapeXml(normalizeQuoteText(line, language))}</tspan>`).join('');
  const authorLabel = author ? `— ${author}` : '';
  const bindings=dailyQuoteBindings(text,author);
  const ariaText=normalizeQuoteText(text,language);
  return `<svg data-layout-version="h5-author-t12-v10" lang="${language}" ${renderFieldBindingsAttribute(bindings)} viewBox="0 0 800 120" role="img" aria-label="${escapeXml([ariaText, authorLabel].filter(Boolean).join(' '))}" xmlns="http://www.w3.org/2000/svg"><rect width="800" height="120" fill="#fff"/><g transform="scale(${SVG_SCALE})"><text class="quote-body" data-render-policy="gray-ink" data-render-field="daily-quote.body" font-family='${QUOTE_FONT_FAMILY}' font-size="${layout.fontSize}" font-weight="700" fill="#171717">${lines}</text><g class="quote-author" data-render-field="daily-quote.author" data-refresh-policy="mono-static">${authorMarkup(author)}</g></g></svg>`;
}

export function updateDailyQuoteSvg(root, quote = {}) {
  if (!root || root.querySelector(':focus')) return false;
  const language = quote.language === 'en' ? 'en' : 'zh';
  const text = normalizeText(quote.text);
  const layout = dailyQuoteDisplayLayout(quote, language);
  const author = displayedQuoteAuthor(quote, layout);
  const serializedBindings=serializeRenderFieldBindings(dailyQuoteBindings(text,author));
  const body = root.querySelector('.quote-body');
  const credit = root.querySelector('.quote-author');
  if (!body || !credit) return false;
  body.setAttribute('font-size', String(layout.fontSize));
  body.setAttribute('font-family', QUOTE_FONT_FAMILY);
  body.setAttribute('font-weight', '700');
  const contentGroup = body.parentElement;
  if (contentGroup?.tagName.toLowerCase() === 'g') contentGroup.setAttribute('transform', `scale(${SVG_SCALE})`);
  body.replaceChildren(...layout.lines.map((line, index) => {
    const tspan = document.createElementNS('http://www.w3.org/2000/svg', 'tspan');
    tspan.setAttribute('x', String(layout.xs[index]));
    tspan.setAttribute('y', String(layout.ys[index]));
    tspan.setAttribute('text-anchor', layout.anchors[index]);
    tspan.textContent = normalizeQuoteText(line, language);
    return tspan;
  }));
  credit.innerHTML = authorMarkup(author);
  const label = [normalizeQuoteText(text,language), author ? `— ${author}` : ''].filter(Boolean).join(' ');
  root.setAttribute('aria-label', label);
  const svg=root.matches?.('svg')?root:root.querySelector('svg');
  svg?.setAttribute('data-field-bindings',serializedBindings);
  svg?.setAttribute('lang',language);
  return true;
}

export function escapeXml(value) {
  return String(value ?? '').replace(/[&<>"']/g, char => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&apos;' })[char]);
}
