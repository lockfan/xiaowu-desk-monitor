import type {DashboardRenderDiagnostic, DashboardTextRun} from './dashboard-text';

interface CmapCoverage {
  has(codePoint: number): boolean;
}

let notoCoveragePromise: Promise<CmapCoverage> | null = null;

function parseTrueTypeCoverage(buffer: ArrayBuffer): CmapCoverage {
  const view = new DataView(buffer);
  const tables = view.getUint16(4);
  let cmapOffset = -1;
  for (let index = 0; index < tables; index++) {
    const offset = 12 + index * 16;
    if (String.fromCharCode(...new Uint8Array(buffer, offset, 4)) === 'cmap') {
      cmapOffset = view.getUint32(offset + 8);
      break;
    }
  }
  if (cmapOffset < 0) throw new Error('Noto 字体缺少 cmap 表');

  const records = view.getUint16(cmapOffset + 2);
  const subtables: Array<{offset: number; format: number; rank: number}> = [];
  for (let index = 0; index < records; index++) {
    const record = cmapOffset + 4 + index * 8;
    const platform = view.getUint16(record);
    const encoding = view.getUint16(record + 2);
    const offset = cmapOffset + view.getUint32(record + 4);
    const format = view.getUint16(offset);
    if (format === 12) subtables.push({offset, format, rank: platform === 3 && encoding === 10 ? 0 : platform === 0 ? 1 : 2});
    else if (format === 4) subtables.push({offset, format, rank: platform === 3 && encoding === 1 ? 3 : platform === 0 ? 4 : 5});
  }
  subtables.sort((left, right) => left.rank - right.rank);
  const table = subtables[0];
  if (!table) throw new Error('Noto 字体不含支持的 cmap 格式');

  if (table.format === 12) {
    const groups = view.getUint32(table.offset + 12);
    const ranges: Array<{start: number; end: number; firstGlyph: number}> = [];
    for (let index = 0; index < groups; index++) {
      const entry = table.offset + 16 + index * 12;
      const start = view.getUint32(entry);
      const end = view.getUint32(entry + 4);
      const firstGlyph = view.getUint32(entry + 8);
      if (firstGlyph !== 0 || start !== end) ranges.push({start, end, firstGlyph});
    }
    return {has: codePoint => {
      let low = 0;
      let high = ranges.length - 1;
      while (low <= high) {
        const middle = (low + high) >>> 1;
        const range = ranges[middle];
        if (codePoint < range.start) high = middle - 1;
        else if (codePoint > range.end) low = middle + 1;
        else return range.firstGlyph + codePoint - range.start !== 0;
      }
      return false;
    }};
  }

  const segmentCount = view.getUint16(table.offset + 6) / 2;
  const endCodes = table.offset + 14;
  const startCodes = endCodes + segmentCount * 2 + 2;
  const deltas = startCodes + segmentCount * 2;
  const rangeOffsets = deltas + segmentCount * 2;
  return {has: codePoint => {
    if (codePoint < 0 || codePoint > 0xffff) return false;
    for (let index = 0; index < segmentCount; index++) {
      const end = view.getUint16(endCodes + index * 2);
      if (codePoint > end) continue;
      const start = view.getUint16(startCodes + index * 2);
      if (codePoint < start) return false;
      const delta = view.getInt16(deltas + index * 2);
      const range = view.getUint16(rangeOffsets + index * 2);
      if (range === 0) return ((codePoint + delta) & 0xffff) !== 0;
      const glyphAddress = rangeOffsets + index * 2 + range + (codePoint - start) * 2;
      const glyph = view.getUint16(glyphAddress);
      return glyph !== 0 && ((glyph + delta) & 0xffff) !== 0;
    }
    return false;
  }};
}

async function loadNotoCoverage(): Promise<CmapCoverage> {
  if (!notoCoveragePromise) {
    notoCoveragePromise = fetch('/fonts/NotoSansSC-date-500.ttf').then(response => {
      if (!response.ok) throw new Error(`字体读取失败：HTTP ${response.status}`);
      return response.arrayBuffer();
    }).then(parseTrueTypeCoverage);
  }
  return notoCoveragePromise;
}

export async function dashboardFontCoverageDiagnostics(runs: readonly DashboardTextRun[]): Promise<DashboardRenderDiagnostic[]> {
  const vectorRuns = runs.filter(run => run.fontTier === 'vector' && /Noto Sans SC/i.test(run.fontFamily));
  if (!vectorRuns.length) return [];
  let coverage: CmapCoverage;
  try {
    coverage = await loadNotoCoverage();
  } catch {
    return [{kind: 'font-fallback', component: '全局字体', text: '', reason: '无法验证本地 Noto 字形覆盖；将按组件声明的字体链回退。'}];
  }
  return vectorRuns.flatMap(run => {
    const missing = [...new Set(Array.from(run.text, character => character.codePointAt(0) ?? 0)
      .filter(codePoint => !/\s/u.test(String.fromCodePoint(codePoint)) && !coverage.has(codePoint)))];
    if (!missing.length) return [];
    const sample = missing.slice(0, 12).map(codePoint => String.fromCodePoint(codePoint)).join('');
    const suffix = missing.length > 12 ? '…' : '';
    return [{
      kind: 'font-fallback' as const,
      component: run.component,
      text: run.text.slice(0, 120),
      reason: `Noto Sans SC 子集缺少 ${missing.length} 个字形（${sample}${suffix}），将使用组件字体链中的系统中文字体回退。`,
    }];
  });
}
