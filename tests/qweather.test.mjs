import test from 'node:test';
import assert from 'node:assert/strict';
import {normalizeHost,lookupCity,mainlandCoordinates} from '../h5/src/qweather.mjs';
test('credentials only go to validated QWeather HTTPS host',()=>{
 assert.equal(normalizeHost('https://abc.xy.qweatherapi.com/'),'abc.xy.qweatherapi.com');
 for(const host of ['evil.com','abc.qweatherapi.com.evil.com','abc.qweatherapi.com/path','abc.qweatherapi.com@evil.com','http://abc.qweatherapi.com'])assert.throws(()=>normalizeHost(host));
});
test('lookup encodes Chinese query, uses credential header, validates coordinates',async()=>{
 const previous=globalThis.fetch;
 try{globalThis.fetch=async(url,options)=>{
  assert.equal(url.searchParams.get('location'),'渝北');assert.equal(url.searchParams.get('range'),'cn');assert.equal(url.searchParams.has('key'),false);
  assert.equal(options.headers['X-QW-Api-Key'],'test-only');assert.equal(options.redirect,'error');
  return new Response(JSON.stringify({code:'200',location:[{name:'渝北',lat:'29.72',lon:'106.62'},{name:'bad',lat:'999',lon:'10'}]}));
 };
 const values=await lookupCity({host:'test.qweatherapi.com',credential:'test-only',location:'渝北',range:'cn'});assert.equal(values.length,1);
 }finally{globalThis.fetch=previous;}
});
test('empty results and provider errors stay distinct',async()=>{
 const previous=globalThis.fetch;
 try{globalThis.fetch=async()=>new Response(JSON.stringify({code:'404'}));assert.deepEqual(await lookupCity({host:'test.qweatherapi.com',credential:'test-only',location:'missing'}),[]);
 globalThis.fetch=async()=>new Response(JSON.stringify({code:'403'}));await assert.rejects(lookupCity({host:'test.qweatherapi.com',credential:'test-only',location:'x'}),/403/);
 }finally{globalThis.fetch=previous;}
});
test('mainland conversion matches Beijing reference and preserves latitude/longitude order',()=>{
 const result=mainlandCoordinates(39.908823,116.39747);
 assert.ok(Math.abs(result.latitude-39.910226)<.00001);
 assert.ok(Math.abs(result.longitude-116.403714)<.00001);
});
