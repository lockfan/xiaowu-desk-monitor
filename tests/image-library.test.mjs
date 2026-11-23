import test from 'node:test';
import assert from 'node:assert/strict';
import {parseImageLibrary, imageFileName, readImageLibraryPages, waitImageOperation, libraryError} from '../h5/src/image-library.mjs';

const encode = value => new TextEncoder().encode(JSON.stringify(value));
const item = id => ({id, name: `照片${id}`, bytes: 172800});
const state = changes => ({version: 1, capacity: 20, count: 0, revision: 1, state: 0,
  op: 0, id: 0, error: 0, displayed: 0, next: -1, waveformMs: 0, totalMs: 0, items: [], ...changes});

test('Gallery rejects impossible capacity, invalid IDs and oversized pages', () => {
  for (const change of [{capacity: 21}, {count: 21}, {state: 6}, {items: [item(0)]},
    {count: 2, items: [item(1), item(2)]}, {count: 1, items: [{...item(1), bytes: 176129}]}]) {
    assert.throws(() => parseImageLibrary(encode(state(change))));
  }
  assert.equal(parseImageLibrary(encode(state({count: 20}))).count, 20);
  const unknownFormat=parseImageLibrary(encode(state({count:1,items:[{...item(1),bytes:172799}]}))).items[0];
  assert.equal(unknownFormat.format,0);
  assert.equal(unknownFormat.profile,null);
  assert.match(libraryError(5), /20/);
});
test('Gallery accepts partial-demo and scheduled dashboard-refresh operation states',()=>{
 const parsed=parseImageLibrary(encode(state({op:4,state:3})));
 assert.equal(parsed.op,4);
 const dashboardRefresh=parseImageLibrary(encode(state({op:5,state:3})));
 assert.equal(dashboardRefresh.op,5);
});
test('Gallery reads the RAM-only dashboard renderer state and rejects malformed flags',()=>{
 assert.equal(parseImageLibrary(encode(state({dashboardRunning:true}))).dashboardRunning,true);
 assert.equal(parseImageLibrary(encode(state({dashboardRunning:false}))).dashboardRunning,false);
 assert.throws(()=>parseImageLibrary(encode(state({dashboardRunning:1}))),/渲染状态/);
});
test('Gallery supports legacy state and validates persistent application records',()=>{
 assert.equal(parseImageLibrary(encode(state({}))).applied,undefined);
 const parsed=parseImageLibrary(encode(state({applied:123,appliedResult:2,preview:true})));
 assert.equal(parsed.applied,123);assert.equal(parsed.appliedResult,2);assert.equal(parsed.preview,true);
 for(const change of [{applied:-1,appliedResult:2},{applied:123,appliedResult:3},{applied:123}])
   assert.throws(()=>parseImageLibrary(encode(state(change))));
});
test('Wi-Fi upload tickets accept private device addresses and a one-time 128-bit token',()=>{
 const ticket={ip:'192.168.3.46',token:'a'.repeat(32)};
 assert.deepEqual(parseImageLibrary(encode(state({upload:ticket}))).upload,ticket);
 for(const upload of [{...ticket,ip:'8.8.8.8'},{...ticket,ip:'192.168.3.999'},
   {...ticket,ip:'192.168.003.46'},{...ticket,token:'a'.repeat(31)}])
   assert.throws(()=>parseImageLibrary(encode(state({upload}))));
 assert.equal(libraryError(9),'底座尚未连接 Wi-Fi，无法通过 Wi-Fi 上传图片。');
});

test('Twenty-image pagination is bounded, complete and strips unexpected fields', async () => {
  const offsets = [];
  const result = await readImageLibraryPages(async offset => {
    offsets.push(offset);
    return parseImageLibrary(encode(state({count: 20, items: [{...item(offset + 1), secret: 'omit'}], next: offset < 19 ? offset + 1 : -1})));
  });
  assert.equal(result.items.length, 20);
  assert.deepEqual(offsets, Array.from({length: 20}, (_, index) => index));
  assert.equal('secret' in result.items[0], false);
});

test('Pagination rejects revision changes, duplicate IDs and loops', async () => {
  await assert.rejects(readImageLibraryPages(async offset => state({count: 2, revision: offset + 1, items: [item(offset + 1)], next: offset ? -1 : 1})), /变化/);
  await assert.rejects(readImageLibraryPages(async offset => state({count: 2, items: [item(1)], next: offset ? -1 : 1})), /不完整/);
  await assert.rejects(readImageLibraryPages(async () => state({count: 2, items: [item(1)], next: 0})), /顺序/);
});

test('Image filenames are clipped by UTF-8 code points, not UTF-16 length', () => {
  assert.equal(imageFileName('中'.repeat(30)), '中'.repeat(16));
  assert.equal(imageFileName('😀'.repeat(30)), '😀'.repeat(12));
  assert.equal(imageFileName('x\u0000\ny'), 'x  y');
  assert.equal(imageFileName(''), '图片');
});

test('A queued display request is not reported successful until the matching job completes', async () => {
  const requests = [];
  let ticks = 0;
  const result = await waitImageOperation(async command => {
    requests.push(command);
    return state({op: 3, id: 12, state: requests.length < 3 ? 5 : 3});
  }, 'show', 12, () => false, {now: () => ticks, pause: async ms => {ticks += ms;}});
  assert.equal(result.state, 3);
  assert.deepEqual(requests, [{op: 'show', id: 12}, {op: 'status'}, {op: 'status'}]);
});

test('Display failure, stale job identity and lost connection never become success', async () => {
  await assert.rejects(waitImageOperation(async () => state({op: 3, id: 1, state: 4, error: 7}), 'show', 1, () => false), /刷新失败/);
  await assert.rejects(waitImageOperation(async () => state({op: 3, id: 2, state: 3}), 'show', 1, () => false), /不匹配/);
  await assert.rejects(waitImageOperation(async () => state({op: 3, id: 1, state: 5}), 'show', 1, () => true), /中断/);
});

test('Quiet refresh sends show once and no further request for 65 seconds, then reads the actual failure', async () => {
  let ticks = 0;
  const requests = [];
  await assert.rejects(waitImageOperation(async command => {
    requests.push({at:ticks,...command});
    return state({op:3,id:12,state:requests.length===1?5:4,error:requests.length===1?0:8});
  }, 'show', 12, () => false, {
    now:()=>ticks, firstPollDelayMs:65000,
    pause:async ms=>{assert.deepEqual(requests,[{at:0,op:'show',id:12}]);ticks+=ms;},
  }), /BUSY/);
  assert.deepEqual(requests,[{at:0,op:'show',id:12},{at:65000,op:'status'}]);
});

test('Disconnect during the polling delay prevents any follow-up BLE request', async () => {
  let cancelled = false;
  const requests = [];
  await assert.rejects(waitImageOperation(async command => {
    requests.push(command);
    return state({op:3,id:12,state:5});
  }, 'show', 12, ()=>cancelled, {pause:async()=>{cancelled=true;}}), /连接已中断/);
  assert.deepEqual(requests,[{op:'show',id:12}]);
});

test('Missing BUSY feedback stays pending through the protection period and is never success', async () => {
  let ticks = 0;
  let calls = 0;
  await assert.rejects(waitImageOperation(async () => {
    calls++;
    return parseImageLibrary(encode(state({op: 3, id: 12,
      state: ticks < 60000 ? 5 : 4, error: ticks < 60000 ? 0 : 8, totalMs: ticks})));
  }, 'show', 12, () => false, {now: () => ticks, pause: async ms => {ticks += ms;}}), /BUSY.*无法确认/);
  assert.ok(ticks >= 60000);
  assert.ok(calls > 80);
  assert.equal(parseImageLibrary(encode(state({error: 10}))).error,10);
  assert.match(libraryError(10),/屏型不匹配/);
});

test('A valid unverified device result has a typed operation error, not a transport error', async () => {
  const {ImageOperationError} = await import('../h5/src/image-library.mjs');
  await assert.rejects(waitImageOperation(async () => state({op: 3, id: 12, state: 4, error: 8}),
    'show', 12, () => false), error => error instanceof ImageOperationError && error.code === 8 &&
      /当前图片未确认/.test(error.message));
  await assert.rejects(waitImageOperation(async () => { throw new Error('GATT disconnected'); },
    'show', 12, () => false), error => !(error instanceof ImageOperationError));
});
