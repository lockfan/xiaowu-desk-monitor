import test from 'node:test';
import assert from 'node:assert/strict';
import {createProviderBackend} from '../tools/provider-backend.mjs';

const config = {weatherHost:'example.qweatherapi.com',weatherKey:'weather-key-123456',
  gmailClientId:'fixture-only.apps.googleusercontent.com',gmailClientSecret:'client-secret'};

test('weather proxy restricts destinations and attaches server key', async () => {
  let captured;
  const backend = createProviderBackend({...config, fetchImpl:async (url, options) => {
    captured = {url:String(url),options};
    return new Response('{"code":"200"}',{status:200});
  }});
  const result = await backend.weather('/geo/v2/city/lookup','location=Shanghai&lang=en&number=5');
  assert.equal(result.status,200);
  assert.equal(captured.url,'https://example.qweatherapi.com/geo/v2/city/lookup?location=Shanghai&lang=en&number=5');
  assert.equal(captured.options.headers['X-QW-Api-Key'],config.weatherKey);
  const cityQuery = new URLSearchParams({location:'New York',lang:'en',number:'5'}).toString();
  await backend.weather('/geo/v2/city/lookup',cityQuery);
  assert.equal(new URL(captured.url).searchParams.get('location'),'New York');
  await assert.rejects(backend.weather('/../../secret',''),/invalid-request/);
  await assert.rejects(backend.weather('/geo/v2/city/lookup','location=x#fragment'),/invalid-request/);
  await assert.rejects(backend.weather('/weather/v1/current/91.00/120.00','lang=zh'),/invalid-request/);
  await assert.rejects(backend.weather('/weather/v1/current/30.00/120.00','lang=zh&lang=en'),/invalid-request/);
});

test('gmail returns only unread count and sends refresh token only to Google token endpoint', async () => {
  const calls=[];
  const backend = createProviderBackend({...config,fetchImpl:async (url, options) => {
    calls.push({url:String(url),options});
    return calls.length === 1 ? new Response(JSON.stringify({access_token:'short-token'})) :
      new Response(JSON.stringify({messagesUnread:7,name:'INBOX',private:'discard'}));
  }});
  const refresh=await backend.gmailRefresh('refresh-token');
  assert.equal(JSON.parse(refresh.body).access_token,'short-token');
  const result=await backend.gmailUnread(JSON.parse(refresh.body).access_token);
  assert.deepEqual(JSON.parse(result.body),{messagesUnread:7});
  assert.equal(calls[0].url,'https://oauth2.googleapis.com/token');
  assert.equal(calls[0].options.body.get('refresh_token'),'refresh-token');
  assert.equal(calls[1].options.headers.Authorization,'Bearer short-token');
  assert.ok(!result.body.includes('private'));
});

test('invalid or excessive provider responses fail closed', async () => {
  const backend=createProviderBackend({...config,fetchImpl:async()=>new Response('x'.repeat(8193))});
  await assert.rejects(backend.weather('/geo/v2/city/lookup','location=x&lang=zh&number=5'),/provider-response-too-large/);
  await assert.rejects(backend.gmailRefresh('bad\nvalue'),/invalid-request/);
});



test('Codex refresh uses the server OAuth client and returns rotated tokens only', async () => {
  let calls=0;
  const fetchImpl=async (url,options)=>{
    calls++;
    assert.equal(url,'https://auth.openai.com/oauth/token');
    assert.equal(options.redirect,'error');
    assert.deepEqual(Object.fromEntries(options.body),{
      grant_type:'refresh_token',client_id:'test-client',refresh_token:'current+token',
    });
    return Response.json({access_token:'access',refresh_token:'rotated',expires_in:3600,id_token:'omit'});
  };
  await assert.rejects(createProviderBackend({fetchImpl}).codexRefresh('current+token'),/provider-unconfigured/);
  assert.equal(calls,0);
  const result=await createProviderBackend({codexClientId:'test-client',fetchImpl}).codexRefresh('current+token');
  assert.deepEqual(JSON.parse(result.body),{access_token:'access',refresh_token:'rotated',expires_in:3600});
});

test('Codex proxy keeps the 5-hour and 7-day windows and sanitizes upstream failures',async()=>{
  const primary_window={limit_window_seconds:18000,used_percent:25,reset_after_seconds:1800};
  const secondary_window={limit_window_seconds:604800,used_percent:50,reset_at:1800000000};
  const usage=createProviderBackend({fetchImpl:async (url,options)=>{
    assert.equal(url,'https://chatgpt.com/backend-api/wham/usage');
    assert.equal(options.redirect,'error');
    assert.equal(options.headers.Authorization,'Bearer access');
    assert.equal(options.headers['ChatGPT-Account-Id'],'account-1');
    return Response.json({email:'omit',rate_limit:{primary_window:{...primary_window,extra:'omit'},secondary_window}});
  }});
  assert.deepEqual(JSON.parse((await usage.codexUsage('Bearer access','account-1')).body),
    {rate_limit:{primary_window,secondary_window}});
  await assert.rejects(usage.codexUsage('Bearer bad\nvalue'),/invalid-request/);
  const denied=createProviderBackend({fetchImpl:async()=>new Response('private response',{status:401})});
  assert.deepEqual(await denied.codexUsage('Bearer access'),{status:401,body:'{"error":"codex-usage-rejected"}'});
});
