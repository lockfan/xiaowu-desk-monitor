import {countdownAnniversarySvg} from '../h5/src/countdown-anniversary.mjs';
import {quoteTextLayout} from '../h5/src/daily-quote.mjs';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {provisioningCompatibility} from '../h5/src/provisioning-compat.mjs';
import {dashboardFirmwareCompatibility} from '../h5/src/dashboard-presets.mjs';
import {parseOwnerState} from '../h5/src/owner-store.mjs';

test('firmware advertises authenticated owner and preserved image formats', () => {
  const cmake = readFileSync(new URL('../firmware/CMakeLists.txt', import.meta.url), 'utf8');
  const version = cmake.match(/VERSION (\d+\.\d+\.\d+)/)[1];
  const network = readFileSync(new URL('../firmware/main/network_manager.cpp', import.meta.url), 'utf8');
  const definition = network.match(/capabilities\[\] = \{([^}]+)\}/)[1];
  const cap = Array.from(definition.matchAll(/"([^"]+)"/g), match => match[1]);
  const endpoints = new Set(['owner', 'device-state', 'weather-auth', 'img-library', 'img-control', 'img-data', 'dashboard-layout']);
  const result = provisioningCompatibility({prov:{sec_ver:2},moshuiping:{ver:version,cap}}, endpoints);
  assert.equal(result.ownerRequired, true);
  assert.equal(result.componentSnapshotReadback, true);
  assert.ok(result.firmwareCapabilities.includes('ai-v3'));
  assert.match(dashboardFirmwareCompatibility(version, cap, 'ai_usage').message, /Claude 授权、保存/);
  assert.equal(dashboardFirmwareCompatibility(version, cap, 'weather').dynamic, true);
  assert.ok(cap.includes('gdey-gray4'));
  assert.ok(!cap.some(value => /^(auth|inst|glyph)-/.test(value)));
});

test('fresh owner status parses without server activation fields', () => {
  const input = {version:2, deviceId:'02:00:00:00:00:00', bound:false, claimable:true, pending:false, generation:0, error:0};
  const result = parseOwnerState(new TextEncoder().encode(JSON.stringify(input)));
  assert.equal(result.claimable, true);
  assert.equal(result.bound, false);
});

test('Shakespeare quote joins the contraction and leaves room for the author', () => {
  for (const opening of ['All the world’s a stage,', 'All the world ‘s a stage,']) {
    const tail = 'and all the men and women merely players.';
    const layout = quoteTextLayout(opening + ' ' + tail, 'en');
    assert.deepEqual(layout.lines, ['All the world’s a stage, and all the men', 'and women merely players.']);
    assert.equal(layout.fontSize, 25);
    assert.deepEqual(layout.anchors, ['start', 'start']);
    assert.equal(layout.xs[0], layout.xs[1]);
    assert.deepEqual(layout.ys, [28, 55]);
  }
});

test('near-due countdown backgrounds are inset and rounded',()=>{
 const today=new Date(2026,10,12,12);
 const widget=day=>({name:'Event',date:'2026-11-'+day,startDate:'2026-11-12',repeat:false});
 assert.match(countdownAnniversarySvg(widget(15),today),/x="12" y="12" width="776" height="456" rx="12" fill="#171717"/);
 assert.doesNotMatch(countdownAnniversarySvg(widget(16),today),/rx="12" fill="#171717"/);
});
