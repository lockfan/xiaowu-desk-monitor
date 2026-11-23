import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {buildDrawStages, resolveDrawLifecycle} from '../h5/src/dashboard-draw-lifecycle.mjs';

test('the flashed dashboard archive contains one-bit glyphs and checked layout metrics', () => {
  const archive = readFileSync(new URL('../firmware/assets/dashboard-fonts.bin', import.meta.url));
  const header = readFileSync(new URL('../firmware/main/dashboard_font_bundle_hash.h', import.meta.url), 'utf8');
  const anchor = header.match(/MSP_DASHBOARD_FONT_SHA256\[32\] = \{([^}]+)\}/)[1];
  const expectedHash = Buffer.from(anchor.split(',').map(value => Number(value.trim()))).toString('hex');
  assert.equal(createHash('sha256').update(archive).digest('hex'), expectedHash);
  assert.equal(archive.readUInt16LE(4), 2);
  assert.equal(archive.readUInt32LE(12), archive.length);
  const count = archive.readUInt16LE(6);
  assert.ok(count > 0);
  let endOfPacks = 0;
  let glyphs = 0;
  for (let i = 0; i < count; i++) {
    const entry = 16 + i * 64;
    const offset = archive.readUInt32LE(entry + 16);
    const length = archive.readUInt32LE(entry + 20);
    const glyphCount = archive.readUInt32LE(entry + 24);
    assert.equal(archive.readUInt8(entry + 29), 1);
    assert.equal(archive.toString('ascii', offset, offset + 4), 'MSPF');
    assert.equal(archive.readUInt8(offset + 5), 1);
    assert.equal(archive.readUInt32LE(offset + 8), glyphCount);
    endOfPacks = Math.max(endOfPacks, offset + length);
    glyphs += glyphCount;
  }
  const nativeOffset = Number(header.match(/MSP_NATIVE_ASSET_FUSION12_U8G2_OFFSET (\d+)U/)[1]);
  assert.equal(nativeOffset, ((endOfPacks + 3) & ~3) + glyphs * 4);
  assert.ok(nativeOffset < archive.length);
});

test('dashboard text uses one monochrome draw and retains fixed and dynamic field rules', () => {
  const fixed = resolveDrawLifecycle({refreshPolicy:'mono-static'});
  const dynamic = resolveDrawLifecycle({refreshPolicy:'mono-dynamic'});
  assert.deepEqual(buildDrawStages([
    {id:'fixed',drawLifecycle:fixed}, {id:'dynamic',drawLifecycle:dynamic},
  ]), {
    black:[{elementId:'fixed',coverage:'full-mono'}, {elementId:'dynamic',coverage:'full-mono'}],
    whiteBlack:['dynamic'], unclassified:[],
  });
});

test('standalone agenda and lunar glyph packs are one-bit', () => {
  for (const file of ['dashboard_h5_agenda_label.hpp','dashboard_h5_lunar_font.hpp']) {
    const header = readFileSync(new URL('../firmware/main/' + file, import.meta.url), 'utf8');
    const pack = Buffer.from(header.match(/pack\[\] = \{([^}]+)\}/)[1].split(',').map(Number));
    assert.equal(pack.toString('ascii',0,4),'MSPF');
    assert.equal(pack[5],1);
  }
});

test('the monochrome quote font covers every built-in quote in both languages', () => {
  const archive = readFileSync(new URL('../firmware/assets/dashboard-fonts.bin', import.meta.url));
  const entry = Array.from({length:archive.readUInt16LE(6)}, (_, i) => 16 + i * 64)
    .find(offset => archive.toString('ascii', offset, offset + 16).split('\0')[0] === 'han-serif32');
  assert.ok(entry);
  const start = archive.readUInt32LE(entry + 16);
  const count = archive.readUInt32LE(entry + 24);
  const coverage = new Set(Array.from({length:count}, (_, i) => archive.readUInt32LE(start + 12 + i * 20)));
  const source = readFileSync(new URL('../firmware/main/daily_quote_catalog.cpp', import.meta.url), 'utf8');
  const quotes = source.split(/\r?\n/).filter(line => line.startsWith('    {"'));
  assert.equal(quotes.length, 365);
  for (const quote of quotes) {
    const [zh, en] = Array.from(quote.matchAll(/"(?:[^"\\]|\\.)*"/g), match => JSON.parse(match[0]));
    for (const char of zh + en.replace(/['＇]/g, '’')) {
      assert.ok(coverage.has(char.codePointAt(0)), 'Missing quote glyph ' + char);
    }
  }
});
