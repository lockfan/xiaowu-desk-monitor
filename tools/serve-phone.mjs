// Static preview. Keep the repository root, SDK and pairing credentials off the LAN.
import {proxyAiUsage} from './ai-usage-proxy.mjs';
import {createServer} from 'node:http';
import {readFile, realpath, stat} from 'node:fs/promises';
import {readFileSync} from 'node:fs';
import {networkInterfaces} from 'node:os';
import {dirname, extname, resolve, sep} from 'node:path';
import {fileURLToPath} from 'node:url';
import {createHash, randomBytes, timingSafeEqual} from 'node:crypto';
import {proxyPreview} from './preview-proxy.mjs';
import {proxyDeviceUpload} from './device-upload-proxy.mjs';
import {proxyComponentConfig} from './component-config-proxy.mjs';
import {proxyWeather, proxyWeatherSnapshot, proxyComponentSnapshot} from './weather-proxy.mjs';
import {fetchAgendaToday} from '../services/agenda-providers/src/index.mjs';
import {createProviderBackend} from './provider-backend.mjs';
import {routeAddress} from './glyph-origin-route.mjs';
const project = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const root = await realpath(resolve(project, 'h5/dist'));
const port = Number(process.env.MSP_HTTP_PORT ?? 8081);
if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error('Invalid MSP_HTTP_PORT');
const trustedProxyHops = Number(process.env.MSP_TRUSTED_PROXY_HOPS ?? 0);
if (!Number.isInteger(trustedProxyHops) || trustedProxyHops < 0 || trustedProxyHops > 8) throw new Error('Invalid MSP_TRUSTED_PROXY_HOPS');
const trustedProxyIps=new Set((process.env.MSP_TRUSTED_PROXY_IPS??'127.0.0.1,::1').split(',').map(value=>value.trim().toLowerCase()).filter(Boolean));
function logLifecycle(event,details={}){
  console.log(JSON.stringify({at:new Date().toISOString(),event,pid:process.pid,node:process.version,port,...details}));
}
logLifecycle('start');
process.on('beforeExit',code=>logLifecycle('beforeExit',{code}));
process.on('exit',code=>logLifecycle('exit',{code}));
process.on('uncaughtException',(error,origin)=>{
  logLifecycle('uncaughtException',{origin,name:error?.name,code:error?.code});
  process.exit(1);
});
process.on('unhandledRejection',reason=>{
  logLifecycle('unhandledRejection',{name:reason?.name,code:reason?.code});
  process.exit(1);
});
let shutdownStarted=false;
for(const [signal,code] of [['SIGINT',130],['SIGTERM',143],['SIGBREAK',131]]){
  process.on(signal,()=>{
    if(shutdownStarted)return;
    shutdownStarted=true;logLifecycle('signal',{signal});
    const timeout=setTimeout(()=>{process.exit(code);},25000);
    timeout.unref();
    server.close(()=>{clearTimeout(timeout);process.exit(code);});
    server.closeAllConnections();
  });
}
function configuredSecret(fileName,envName){
  const raw=process.env[envName]||(()=>{try{return readFileSync(`/run/secrets/${fileName}`,'utf8');}catch{return '';}})();
  const value=typeof raw==='string'?raw.trim():'';
  if(value.length>=2&&((value.startsWith('"')&&value.endsWith('"'))||(value.startsWith("'")&&value.endsWith("'"))))
    return value.slice(1,-1).trim();
  return value;
}
const GMAIL_OAUTH_CLIENT_ID = configuredSecret('gmail_oauth_client_id','MSP_GMAIL_OAUTH_CLIENT_ID');
const GMAIL_OAUTH_CLIENT_SECRET = configuredSecret('gmail_oauth_client_secret','MSP_GMAIL_OAUTH_CLIENT_SECRET');
const GMAIL_PUBLIC_REDIRECT_URI=process.env.MSP_GMAIL_OAUTH_REDIRECT_URI??'';
const TODOIST_PUBLIC_REDIRECT_URI=process.env.MSP_TODOIST_OAUTH_REDIRECT_URI??
  (process.env.MSP_PUBLIC_ORIGIN?`${process.env.MSP_PUBLIC_ORIGIN.replace(/\/+$/,'')}/agenda/todoist/callback`:'');
const GMAIL_DOCKER_LOCAL=process.env.MSP_GMAIL_OAUTH_DOCKER_LOCAL==='1';
if(GMAIL_PUBLIC_REDIRECT_URI){
  const callback=new URL(GMAIL_PUBLIC_REDIRECT_URI);
  if(callback.protocol!=='https:'||callback.pathname!=='/gmail/oauth/callback'||callback.search||callback.hash||
      callback.origin!==(process.env.MSP_PUBLIC_ORIGIN??''))throw new Error('Invalid MSP_GMAIL_OAUTH_REDIRECT_URI');
}
if(TODOIST_PUBLIC_REDIRECT_URI){
  const callback=new URL(TODOIST_PUBLIC_REDIRECT_URI);
  if(callback.protocol!=='https:'||callback.pathname!=='/agenda/todoist/callback'||callback.search||callback.hash||
      callback.origin!==(process.env.MSP_PUBLIC_ORIGIN??''))throw new Error('Invalid MSP_TODOIST_OAUTH_REDIRECT_URI');
}
const providerBackend = createProviderBackend({weatherHost:configuredSecret('qweather_api_host','MSP_QWEATHER_API_HOST'),
  weatherKey:configuredSecret('qweather_api_key','MSP_QWEATHER_API_KEY'),gmailClientId:GMAIL_OAUTH_CLIENT_ID,
  gmailClientSecret:GMAIL_OAUTH_CLIENT_SECRET,codexClientId:configuredSecret('codex_oauth_client_id','MSP_CODEX_OAUTH_CLIENT_ID')});
let providerRequests = 0;
const types = {'.html':'text/html; charset=utf-8', '.js':'text/javascript; charset=utf-8',
  '.css':'text/css; charset=utf-8', '.svg':'image/svg+xml', '.png':'image/png', '.ico':'image/x-icon',
  '.jpg':'image/jpeg', '.jpeg':'image/jpeg', '.webp':'image/webp',
  '.ttf':'font/ttf', '.woff':'font/woff', '.woff2':'font/woff2', '.txt':'text/plain; charset=utf-8'};
const isLoopback = address => address === '::1' || address === '127.0.0.1' || address?.startsWith('::ffff:127.');
const isTrustedProxy = address => isLoopback(address)||trustedProxyIps.has((address??'').toLowerCase().replace(/^::ffff:/,''));
const todoistOauthPending = new Map();
const todoistOauthSessions = new Map();
const todoistOauthFailures = new Map();
const gmailOauthPending = new Map();
const gmailOauthSessions = new Map();
const gmailOauthFailures = new Map();
let installationRequests = 0;

function browserSameOrigin(request, json = true) {
  const origin = request.headers.origin;
  const expected = process.env.MSP_PUBLIC_ORIGIN ?? `http://${request.headers.host}`;
  return typeof origin === 'string' && origin === expected &&
    (!request.headers['sec-fetch-site'] || request.headers['sec-fetch-site'] === 'same-origin') &&
    (!json || /^application\/json(?:;|$)/i.test(request.headers['content-type'] ?? ''));
}

function publicHttpsProxyRequest(request) {
  return trustedProxyHops===1 && isTrustedProxy(request.socket.remoteAddress) &&
    request.headers['x-forwarded-proto']==='https' && /^https:\/\//.test(process.env.MSP_PUBLIC_ORIGIN??'');
}

async function readRequestText(request, maximumBytes) {
  const chunks = [];
  let size = 0;
  for await (const chunk of request) {
    size += chunk.length;
    if (size > maximumBytes) throw Object.assign(new Error('body-too-large'), {status:413});
    chunks.push(chunk);
  }
  return Buffer.concat(chunks).toString('utf8');
}

async function readJsonBody(request, maximumBytes) {
  const text = await readRequestText(request, maximumBytes);
  try { return JSON.parse(text); }
  catch { throw Object.assign(new Error('invalid-json'), {status:400}); }
}

async function readBoundedResponseText(response, maximumBytes) {
  if (!response.body) return '';
  const reader=response.body.getReader();
  const chunks=[];
  let size=0;
  for(;;){
    const {done,value}=await reader.read();
    if(done)break;
    size+=value.byteLength;
    if(size>maximumBytes){await reader.cancel();throw new Error('gmail-token-response-too-large');}
    chunks.push(Buffer.from(value));
  }
  return Buffer.concat(chunks,size).toString('utf8');
}

function sendJson(response, status, body) {
  const payload = Buffer.from(JSON.stringify(body));
  response.writeHead(status, {'Content-Type':'application/json; charset=utf-8', 'Content-Length':payload.length, 'Cache-Control':'no-store'});
  response.end(payload);
}

function loopbackOnly(request, response) {
  if (isLoopback(request.socket.remoteAddress)) return true;
  sendJson(response, 403, {ok:false, error:'local-setup-only'});
  return false;
}

function dockerLocalhostOrigin(request) {
  if (!GMAIL_DOCKER_LOCAL) return false;
  const host = typeof request.headers.host === 'string' ? request.headers.host.toLowerCase() : '';
  if (host !== `localhost:${port}` && host !== `127.0.0.1:${port}`) return false;
  if (request.headers.origin !== `http://${host}`) return false;
  const fetchSite = request.headers['sec-fetch-site'];
  return fetchSite === undefined || fetchSite === 'same-origin';
}

function gmailLoopbackOnly(request, response) {
  if (isLoopback(request.socket.remoteAddress) || dockerLocalhostOrigin(request)) return true;
  sendJson(response, 403, {ok:false, error:'local-setup-only'});
  return false;
}

async function todoistJson(url, body) {
  const response = await fetch(url, {method:'POST',redirect:'error',signal:AbortSignal.timeout(12000),
    headers:{'Content-Type':'application/json','Accept':'application/json'},body:JSON.stringify(body)});
  const text = await response.text();
  if (text.length > 32768) throw new Error('todoist-oauth-response-too-large');
  let payload;
  try { payload = JSON.parse(text); } catch { throw new Error('todoist-oauth-invalid-response'); }
  if (!response.ok) throw new Error(payload?.error ?? 'todoist-oauth-request-failed');
  return payload;
}

async function exchangeTodoistCode(pending, code) {
  const form = new URLSearchParams({client_id:pending.clientId,grant_type:'authorization_code',code,
    redirect_uri:pending.redirectUri,code_verifier:pending.verifier});
  const response = await fetch('https://api.todoist.com/oauth/access_token', {method:'POST',redirect:'error',
    signal:AbortSignal.timeout(12000),headers:{'Content-Type':'application/x-www-form-urlencoded','Accept':'application/json'},body:form});
  const text = await response.text();
  if (text.length > 32768) throw new Error('todoist-token-response-too-large');
  let payload;
  try { payload = JSON.parse(text); } catch { throw new Error('todoist-token-invalid-response'); }
  if (!response.ok || typeof payload?.access_token!=='string' || typeof payload?.refresh_token!=='string' ||
      !Number.isSafeInteger(payload?.expires_in) || payload.expires_in <= 0)
    throw new Error(payload?.error ?? 'todoist-token-exchange-failed');
  const session={clientId:pending.clientId,refreshToken:payload.refresh_token};
  payload.access_token='';
  payload.refresh_token='';
  return session;
}

async function exchangeGmailCode(pending, code) {
  let form = new URLSearchParams({client_id:pending.clientId,code,code_verifier:pending.verifier,
    redirect_uri:pending.redirectUri,grant_type:'authorization_code'});
  form.set('client_secret',GMAIL_OAUTH_CLIENT_SECRET);
  const response = await fetch('https://oauth2.googleapis.com/token', {method:'POST',redirect:'error',
    signal:AbortSignal.timeout(12000),headers:{'Content-Type':'application/x-www-form-urlencoded','Accept':'application/json'},body:form});
  form=null;
  let text = await readBoundedResponseText(response,16384);
  let payload;
  try { payload = JSON.parse(text); } catch { throw new Error('gmail-token-invalid-response'); }
  text='';
  let refreshToken = typeof payload?.refresh_token==='string' ? payload.refresh_token : '';
  let accessToken = typeof payload?.access_token==='string' ? payload.access_token : '';
  const providerError=typeof payload?.error==='string'&&/^[a-zA-Z0-9_-]{1,64}$/.test(payload.error)?payload.error:'';
  const errorDescription=typeof payload?.error_description==='string'?payload.error_description.toLowerCase():'';
  const clearTokenPayload=()=>{
    if(payload&&typeof payload==='object'){payload.access_token='';payload.refresh_token='';}
    accessToken='';refreshToken='';
  };
  if(providerError){
    clearTokenPayload();
    const knownErrors={
      invalid_client:'google-oauth-client-invalid',
      invalid_grant:'google-authorization-expired',
      unauthorized_client:'google-oauth-client-unsupported',
      redirect_uri_mismatch:'google-oauth-redirect-mismatch',
      access_denied:'authorization-denied',
    };
    if(providerError==='invalid_request'){
      if(/client_secret/.test(errorDescription))throw new Error('google-oauth-client-secret-required');
      if(/code_verifier|pkce/.test(errorDescription))throw new Error('google-oauth-pkce-invalid');
      if(/redirect_uri/.test(errorDescription))throw new Error('google-oauth-redirect-mismatch');
      if(/grant_type/.test(errorDescription))throw new Error('google-oauth-grant-type-invalid');
      if(/\bcode\b/.test(errorDescription))throw new Error('google-authorization-code-invalid');
    }
    throw new Error(knownErrors[providerError]??`google-oauth-provider-${providerError}`);
  }
  if(!response.ok){
    clearTokenPayload();
    throw new Error(`google-token-http-${response.status}`);
  }
  if(!refreshToken){
    clearTokenPayload();
    throw new Error('google-refresh-token-missing');
  }
  if(refreshToken.length>512||!accessToken||accessToken.length>2048){
    clearTokenPayload();
    throw new Error('google-token-response-invalid');
  }
  const session={refreshToken};
  payload.access_token='';payload.refresh_token='';
  accessToken='';refreshToken='';
  return session;
}

function disposeGmailPending(state,pending) {
  if(gmailOauthPending.get(state)===pending)gmailOauthPending.delete(state);
  if(pending.expiryTimer)clearTimeout(pending.expiryTimer);
  pending.expiryTimer=undefined;
  pending.verifier='';
  if(pending.callbackServer){
    const callbackServer=pending.callbackServer;
    pending.callbackServer=null;
    if(callbackServer.listening)callbackServer.close();
  }
}

function rememberGmailFailure(state,error) {
  gmailOauthFailures.set(state,{error:String(error||'gmail-authorization-failed').slice(0,120),expiresAt:Date.now()+600000});
  while(gmailOauthFailures.size>4)gmailOauthFailures.delete(gmailOauthFailures.keys().next().value);
}

function gmailCallbackPage(response,status,message) {
  const closeScript='setTimeout(() => window.close(), 1200);';
  const closeScriptHash=createHash('sha256').update(closeScript).digest('base64');
  const body=Buffer.from(`<!doctype html><meta charset="utf-8"><meta name="referrer" content="no-referrer"><title>Gmail 授权</title><p>${message}</p><script>${closeScript}</script>`);
  response.writeHead(status,{'Content-Type':'text/html; charset=utf-8','Content-Length':body.length,
    'Cache-Control':'no-store','Referrer-Policy':'no-referrer','X-Content-Type-Options':'nosniff',
    'Content-Security-Policy':`default-src 'none'; script-src 'sha256-${closeScriptHash}'`});
  response.end(body);
}

async function handleGmailLoopbackCallback(state,pending,request,response) {
  let callbackUrl;
  try{callbackUrl=new URL(request.url,pending.redirectUri);}catch{gmailCallbackPage(response,400,'授权回调无效，请返回设置页重新登录。');return;}
  const expectedPath=new URL(pending.redirectUri).pathname;
  if(request.method!=='GET'||callbackUrl.pathname!==expectedPath){
    gmailCallbackPage(response,404,'授权回调地址无效，请返回设置页重新登录。');return;
  }
  const dockerLocalCallback=GMAIL_DOCKER_LOCAL && pending.redirectUri===`http://127.0.0.1:${port}` &&
    request.headers.host?.toLowerCase()===`127.0.0.1:${port}`;
  if(!GMAIL_PUBLIC_REDIRECT_URI&&!isLoopback(request.socket.remoteAddress)&&!dockerLocalCallback){
    gmailCallbackPage(response,403,'授权回调只允许本机访问。');return;
  }
  if(callbackUrl.searchParams.get('state')!==state){
    gmailCallbackPage(response,400,'授权状态校验失败，请返回设置页重新登录。');return;
  }
  if(pending.expiresAt<Date.now()){
    disposeGmailPending(state,pending);rememberGmailFailure(state,'oauth-session-expired');
    gmailCallbackPage(response,410,'授权等待已过期，请返回设置页重新登录。');return;
  }
  if(pending.processing){gmailCallbackPage(response,200,'正在确认授权结果，请稍候返回设置页查看。');return;}
  const providerError=callbackUrl.searchParams.get('error')??'';
  const code=callbackUrl.searchParams.get('code')??'';
  if(providerError||!code||code.length>4096){
    disposeGmailPending(state,pending);
    rememberGmailFailure(state,providerError==='access_denied'?'authorization-denied':
      providerError==='redirect_uri_mismatch'?'google-oauth-client-invalid':'google-authorization-failed');
    gmailCallbackPage(response,400,'Gmail 授权未完成，请返回设置页重新尝试。');return;
  }
  pending.processing=true;
  try{
    const session=await exchangeGmailCode(pending,code);
    disposeGmailPending(state,pending);
    gmailOauthSessions.set(state,{...session,expiresAt:Date.now()+600000});
    while(gmailOauthSessions.size>4){
      const oldest=gmailOauthSessions.keys().next().value;
      const removed=gmailOauthSessions.get(oldest);
      if(removed){removed.refreshToken='';}
      gmailOauthSessions.delete(oldest);
    }
    gmailCallbackPage(response,200,'Gmail 标签访问授权成功。请返回设置页继续保存组件。');
  }catch(error){
    disposeGmailPending(state,pending);
    const rawReason=typeof error?.message==='string'?error.message:'';
    const reason=/^[a-zA-Z0-9_-]{1,96}$/.test(rawReason)?rawReason:'gmail-oauth-failed';
    console.warn(JSON.stringify({event:'gmail-oauth-failed',reason}));
    rememberGmailFailure(state,reason);
    gmailCallbackPage(response,502,'Gmail 授权失败，请返回设置页查看原因并重新尝试。');
  }
}

async function startGmailLoopbackServer(state,pending) {
  if (GMAIL_DOCKER_LOCAL) {
    pending.redirectUri=`http://127.0.0.1:${port}`;
    return pending.redirectUri;
  }
  const callbackServer=createServer((request,response)=>{
    void handleGmailLoopbackCallback(state,pending,request,response);
  });
  pending.callbackServer=callbackServer;
  await new Promise((resolve,reject)=>{
    const onError=error=>{callbackServer.off('listening',onListening);reject(error);};
    const onListening=()=>{callbackServer.off('error',onError);resolve();};
    callbackServer.once('error',onError);
    callbackServer.once('listening',onListening);
    callbackServer.listen(0,'127.0.0.1');
  });
  const address=callbackServer.address();
  if(!address||typeof address==='string')throw new Error('gmail-loopback-listener-failed');
  pending.redirectUri=`http://127.0.0.1:${address.port}`;
  return pending.redirectUri;
}

const server = createServer(async (request, response) => {
  response.setHeader('X-Content-Type-Options', 'nosniff');
  response.setHeader('Referrer-Policy', 'no-referrer');
  response.setHeader('Cache-Control', 'no-store');
  response.setHeader('Content-Security-Policy', "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data: blob:; connect-src 'self' http:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
  response.setHeader('Permissions-Policy', 'local-network=(self)');
  let parsedUrl;
  try { parsedUrl = new URL(request.url, 'http://localhost'); } catch { response.writeHead(400).end(); return; }
  const requestPath = parsedUrl.pathname;
  if(requestPath==='/gmail/oauth/callback'){
    if(trustedProxyHops!==1||!isTrustedProxy(request.socket.remoteAddress)||request.headers['x-forwarded-proto']!=='https'){
      gmailCallbackPage(response,403,'此授权回调只允许通过受信HTTPS代理访问。');return;
    }
    const state=parsedUrl.searchParams.get('state')??'';
    const pending=gmailOauthPending.get(state);
    if(!pending||pending.redirectUri!==GMAIL_PUBLIC_REDIRECT_URI){gmailCallbackPage(response,400,'授权状态无效或已过期，请返回设置页重新登录。');return;}
    await handleGmailLoopbackCallback(state,pending,request,response);return;
  }
  if(!GMAIL_PUBLIC_REDIRECT_URI&&GMAIL_DOCKER_LOCAL&&requestPath==='/'&&request.method==='GET'&&parsedUrl.searchParams.has('state')){
    const state=parsedUrl.searchParams.get('state')??'';
    const pending=gmailOauthPending.get(state);
    if(!pending||pending.redirectUri!==`http://127.0.0.1:${port}`){gmailCallbackPage(response,400,'授权状态无效或已过期，请返回设置页重新登录。');return;}
    await handleGmailLoopbackCallback(state,pending,request,response);return;
  }
  const codexRefresh = requestPath === '/api/v1/provider/codex/refresh';
  const codexUsage = requestPath === '/api/v1/provider/codex/usage';
  const codexRequest = codexRefresh || codexUsage;
  if (codexRequest || ['/api/v1/provider/weather','/api/v1/provider/gmail/refresh','/api/v1/provider/gmail/unread'].includes(requestPath)) {
    const localDevelopment = process.env.MSP_PROVIDER_DEV_HTTP === '1';
    const forwardedHttps = trustedProxyHops === 1 && isTrustedProxy(request.socket.remoteAddress) &&
      request.headers['x-forwarded-proto'] === 'https' && /^https:\/\//.test(process.env.MSP_PUBLIC_ORIGIN ?? '');
    if (request.method !== 'POST' || (!localDevelopment && !forwardedHttps)) {
      sendJson(response,403,{ok:false,error:'secure-proxy-required'}); return;
    }
    if (providerRequests >= 8) { sendJson(response,503,{ok:false,error:'provider-busy'}); return; }
    providerRequests++;
    try {
      let result;
      if (codexRefresh) {
        if (request.headers['content-type'] !== 'application/x-www-form-urlencoded') throw new Error('invalid-request');
        const form = new URLSearchParams(await readRequestText(request,2048));
        if (form.size !== 1) throw new Error('invalid-request');
        result = await providerBackend.codexRefresh(form.get('refresh_token'));
      } else if (codexUsage) {
        result = await providerBackend.codexUsage(request.headers.authorization, request.headers['chatgpt-account-id']);
      } else {
        const body = await readJsonBody(request,2048);
        result = requestPath.endsWith('/weather')
          ? await providerBackend.weather(body?.path,body?.query)
          : requestPath.endsWith('/refresh')
            ? await providerBackend.gmailRefresh(body?.refreshToken)
            : await providerBackend.gmailUnread(body?.accessToken);
      }
      const payload=Buffer.from(result.body);
      response.writeHead(result.status,{'Content-Type':'application/json; charset=utf-8','Content-Length':payload.length,'Cache-Control':'no-store'}).end(payload);
    } catch (error) {
      const invalid = error?.message === 'invalid-request' || error?.message === 'invalid-json' || error?.message === 'body-too-large';
      sendJson(response,invalid?400:502,{ok:false,error:invalid?'invalid-request':'provider-unavailable'});
    } finally { providerRequests--; }
    return;
  }
  if (requestPath === '/agenda/todoist/authorize' && request.method === 'POST') {
    if(TODOIST_PUBLIC_REDIRECT_URI){
      if(!publicHttpsProxyRequest(request)||!browserSameOrigin(request)){sendJson(response,403,{ok:false,error:'secure-same-origin-required'});return;}
    }else if (!dockerLocalhostOrigin(request) && !loopbackOnly(request,response)) return;
    try {
      await readJsonBody(request,1024);
      const host = dockerLocalhostOrigin(request) ? request.headers.host.toLowerCase() : 'localhost:' + port;
      const redirectUri = TODOIST_PUBLIC_REDIRECT_URI || 'http://' + host + '/agenda/todoist/callback';
      const registration=await todoistJson('https://api.todoist.com/oauth/register',{
        client_name:'墨水屏今日待办',redirect_uris:[redirectUri],scope:'data:read',
        grant_types:['authorization_code','refresh_token'],response_types:['code'],token_endpoint_auth_method:'none'});
      if(typeof registration.client_id!=='string'||!registration.client_id||registration.client_id.length>96)
        throw new Error('todoist-client-registration-invalid');
      const verifier=randomBytes(32).toString('base64url');
      const state=randomBytes(24).toString('base64url');
      const challenge=createHash('sha256').update(verifier).digest('base64url');
      const pending={clientId:registration.client_id,verifier,redirectUri,expiresAt:Date.now()+600000};
      todoistOauthPending.set(state,pending);
      while(todoistOauthPending.size>4)todoistOauthPending.delete(todoistOauthPending.keys().next().value);
      const authorize=new URL('https://app.todoist.com/oauth/authorize');
      authorize.searchParams.set('client_id',pending.clientId);authorize.searchParams.set('scope','data:read');
      authorize.searchParams.set('state',state);authorize.searchParams.set('response_type','code');
      authorize.searchParams.set('redirect_uri',redirectUri);authorize.searchParams.set('code_challenge',challenge);
      authorize.searchParams.set('code_challenge_method','S256');
      sendJson(response,200,{ok:true,state,authorizeUrl:authorize.href});
    } catch(error) { sendJson(response,502,{ok:false,error:error?.message??'todoist-oauth-setup-failed'}); }
    return;
  }
  if (requestPath === '/agenda/todoist/callback' && request.method === 'GET') {
    if(TODOIST_PUBLIC_REDIRECT_URI){
      const callbackHost=new URL(TODOIST_PUBLIC_REDIRECT_URI).host.toLowerCase();
      if(!publicHttpsProxyRequest(request)||(request.headers.host??'').toLowerCase()!==callbackHost){
        response.writeHead(403,{'Content-Type':'text/html; charset=utf-8','Cache-Control':'no-store'}).end('<!doctype html><meta charset="utf-8"><title>Todoist</title><p>授权回调只允许通过配置的 HTTPS 域名访问。</p>');return;
      }
    }
    const state=parsedUrl.searchParams.get('state')??'';
    const code=parsedUrl.searchParams.get('code')??'';
    const providerError=parsedUrl.searchParams.get('error')??'';
    const pending=todoistOauthPending.get(state);
    const rememberFailure=(error)=>{
      todoistOauthFailures.set(state,{error:String(error||'todoist-authorization-failed').slice(0,180),expiresAt:Date.now()+600000});
      while(todoistOauthFailures.size>4)todoistOauthFailures.delete(todoistOauthFailures.keys().next().value);
    };
    const expectedHost = pending ? new URL(pending.redirectUri).host.toLowerCase() : '';
    const callbackHost = (request.headers.host ?? '').toLowerCase();
    const localCallback = isLoopback(request.socket.remoteAddress) ||
      (GMAIL_DOCKER_LOCAL && (expectedHost === 'localhost:' + port || expectedHost === '127.0.0.1:' + port));
    const callbackAllowed = callbackHost === expectedHost &&
      (TODOIST_PUBLIC_REDIRECT_URI ? publicHttpsProxyRequest(request) : localCallback);
    if (!callbackAllowed || !pending || pending.expiresAt <= Date.now()) {
      if(isLoopback(request.socket.remoteAddress)&&pending){todoistOauthPending.delete(state);rememberFailure('oauth-session-expired');}
      response.writeHead(400,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><meta charset="utf-8"><title>Todoist</title><p>授权回调无效或已过期。请返回控制页重新开始。</p>');return;
    }
    if(pending.processing){response.writeHead(200,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><meta charset="utf-8"><title>Todoist</title><p>正在确认授权结果，请返回控制页查看状态。</p>');return;}
    if(providerError||!code||code.length>4096){
      todoistOauthPending.delete(state);rememberFailure(providerError||'todoist-authorization-code-missing');
      response.writeHead(400,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><meta charset="utf-8"><title>Todoist 授权未完成</title><p>Todoist 授权未完成或被取消。返回控制页重新尝试。</p>');return;
    }
    pending.processing=true;
    try{
      const session=await exchangeTodoistCode(pending,code);
      todoistOauthPending.delete(state);
      todoistOauthSessions.set(state,{...session,expiresAt:Date.now()+600000});
      while(todoistOauthSessions.size>4)todoistOauthSessions.delete(todoistOauthSessions.keys().next().value);
      response.writeHead(200,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><meta charset="utf-8"><title>Todoist 已授权</title><p>Todoist 授权成功。设置页会自动确认授权并显示结果。</p>');
    }catch(error){
      todoistOauthPending.delete(state);rememberFailure(error?.message??'oauth-failed');
      response.writeHead(502,{'Content-Type':'text/html; charset=utf-8'}).end('<!doctype html><meta charset="utf-8"><title>Todoist 授权失败</title><p>Todoist 授权失败。请返回设置页查看原因并重新尝试。</p>');
    }
    return;
  }
  if (requestPath === '/agenda/todoist/session' && request.method === 'POST') {
    if(TODOIST_PUBLIC_REDIRECT_URI){
      if(!publicHttpsProxyRequest(request)||!browserSameOrigin(request)){sendJson(response,403,{ok:false,error:'secure-same-origin-required'});return;}
    }else if(!dockerLocalhostOrigin(request) && !loopbackOnly(request,response))return;
    try{
      const body=await readJsonBody(request,1024);
      const state=typeof body?.state==='string'?body.state:'';
      const failure=todoistOauthFailures.get(state);
      if(failure){
        todoistOauthFailures.delete(state);
        sendJson(response,502,{ok:false,error:failure.error});return;
      }
      const session=todoistOauthSessions.get(state);
      if(!session){
        const pending=todoistOauthPending.get(state);
        if(pending&&pending.expiresAt>=Date.now()){sendJson(response,202,{ok:false,pending:true});return;}
        if(pending)todoistOauthPending.delete(state);
        sendJson(response,410,{ok:false,error:'oauth-session-expired'});return;
      }
      if(session.expiresAt<Date.now()){todoistOauthSessions.delete(state);session.refreshToken='';sendJson(response,410,{ok:false,error:'oauth-session-expired'});return;}
      todoistOauthSessions.delete(state);
      sendJson(response,200,{ok:true,clientId:session.clientId,refreshToken:session.refreshToken});
      session.refreshToken='';
    }catch(error){sendJson(response,Number(error?.status)||400,{ok:false,error:error?.message??'invalid-request'});}
    return;
  }
  if (requestPath === '/gmail/oauth/authorize' && request.method === 'POST') {
    if(GMAIL_PUBLIC_REDIRECT_URI){if(!browserSameOrigin(request)){sendJson(response,403,{ok:false,error:'same-origin-required'});return;}}
    else if (!gmailLoopbackOnly(request,response)) return;
    if (!GMAIL_OAUTH_CLIENT_ID || !GMAIL_OAUTH_CLIENT_SECRET) {
      sendJson(response,503,{ok:false,error:'gmail-client-config-incomplete'});return;
    }
    const state=randomBytes(24).toString('base64url');
    const pending={clientId:GMAIL_OAUTH_CLIENT_ID,verifier:randomBytes(48).toString('base64url'),
      redirectUri:'',expiresAt:Date.now()+600000,callbackServer:null,expiryTimer:undefined,processing:false};
    gmailOauthPending.set(state,pending);
    while(gmailOauthPending.size>4){const oldest=gmailOauthPending.keys().next().value;const removed=gmailOauthPending.get(oldest);if(removed)disposeGmailPending(oldest,removed);}
    try {
      const redirectUri=GMAIL_PUBLIC_REDIRECT_URI
        ? (pending.redirectUri=GMAIL_PUBLIC_REDIRECT_URI)
        : await startGmailLoopbackServer(state,pending);
      const challenge=createHash('sha256').update(pending.verifier).digest('base64url');
      pending.expiryTimer=setTimeout(()=>{if(gmailOauthPending.get(state)===pending){disposeGmailPending(state,pending);rememberGmailFailure(state,'oauth-session-expired');}},600000);
      pending.expiryTimer.unref?.();
      const authorize=new URL('https://accounts.google.com/o/oauth2/v2/auth');
      authorize.searchParams.set('client_id',pending.clientId);
      authorize.searchParams.set('redirect_uri',redirectUri);
      authorize.searchParams.set('response_type','code');
      authorize.searchParams.set('scope','https://www.googleapis.com/auth/gmail.labels');
      authorize.searchParams.set('access_type','offline');
      authorize.searchParams.set('prompt','consent select_account');
      authorize.searchParams.set('include_granted_scopes','true');
      authorize.searchParams.set('state',state);
      authorize.searchParams.set('code_challenge',challenge);
      authorize.searchParams.set('code_challenge_method','S256');
      sendJson(response,200,{ok:true,state,authorizeUrl:authorize.href,redirectUri});
    } catch(error) {
      disposeGmailPending(state,pending);
      sendJson(response,502,{ok:false,error:error?.code==='EADDRINUSE'?'gmail-loopback-listener-busy':error?.message??'gmail-oauth-setup-failed'});
    }
    return;
  }
  if (requestPath === '/gmail/oauth/session' && request.method === 'POST') {
    if(GMAIL_PUBLIC_REDIRECT_URI){if(!browserSameOrigin(request)){sendJson(response,403,{ok:false,error:'same-origin-required'});return;}}
    else if(!gmailLoopbackOnly(request,response))return;
    try{
      const body=await readJsonBody(request,1024);
      const state=typeof body?.state==='string'?body.state:'';
      const failure=gmailOauthFailures.get(state);
      if(failure){gmailOauthFailures.delete(state);sendJson(response,502,{ok:false,error:failure.error});return;}
      const session=gmailOauthSessions.get(state);
      if(!session){
        const pending=gmailOauthPending.get(state);
        if(pending&&pending.expiresAt>=Date.now()){sendJson(response,202,{ok:false,pending:true});return;}
        if(pending)disposeGmailPending(state,pending);
        sendJson(response,410,{ok:false,error:'oauth-session-expired'});return;
      }
      if(session.expiresAt<Date.now()){
        gmailOauthSessions.delete(state);session.refreshToken='';
        sendJson(response,410,{ok:false,error:'oauth-session-expired'});return;
      }
      gmailOauthSessions.delete(state);
      sendJson(response,200,{ok:true,refreshToken:session.refreshToken});
      session.refreshToken='';
    }catch(error){sendJson(response,Number(error?.status)||400,{ok:false,error:error?.message??'invalid-request'});}
    return;
  }
  if (requestPath === '/agenda/dida365/verify' && request.method === 'POST') {
    if (!loopbackOnly(request,response)) return;
    try {
      const body = await readJsonBody(request, 1024);
      const apiToken = typeof body?.apiToken === 'string' ? body.apiToken : '';
      const date = typeof body?.date === 'string' ? body.date : '';
      if (!/^[\x21-\x7e]{1,256}$/.test(apiToken) || !/^\d{4}-\d{2}-\d{2}$/.test(date)) {
        sendJson(response, 400, {ok:false,error:'invalid-dida-credentials'}); return;
      }
      const snapshot = await fetchAgendaToday({provider:'dida365',accessToken:apiToken,date,timezone:'Asia/Shanghai'});
      sendJson(response, 200, {ok:true,date:snapshot.date,totalCount:snapshot.totalCount,
        completedCount:snapshot.completedCount,pendingCount:snapshot.pendingCount,countsComplete:snapshot.countsComplete});
    } catch (error) {
      const status = error?.status === 401 || error?.status === 403 ? 401 : 502;
      const code=status===401?'dida-authorization-failed':error?.code??'dida-unavailable';
      const detail=status===401?undefined:typeof error?.message==='string'?error.message.slice(0,180):undefined;
      sendJson(response, status, {ok:false,error:detail?`${code}: ${detail}`:code});
    }
    return;
  }
  if(request.url==='/device-preview') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyPreview(request,response);return;}
  if(request.url==='/device-upload') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } proxyDeviceUpload(request,response);return;}
  if(request.url==='/device-ai-usage') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyAiUsage(request,response);return;}
  if(request.url==='/device-weather') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyWeather(request,response);return;}
  if(request.url==='/device-weather-data') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyWeatherSnapshot(request,response);return;}
  if(request.url==='/device-component-data') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyComponentSnapshot(request,response);return;}
  if(request.url==='/device-component-config') {if (!browserSameOrigin(request, false)) { sendJson(response,403,{ok:false,error:"same-origin-required"}); return; } await proxyComponentConfig(request,response);return;}
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    response.writeHead(405, {Allow:'GET, HEAD'}).end(); return;
  }
  try {
    const url = new URL(request.url, 'http://localhost');
    const path = decodeURIComponent(url.pathname);
    if (path === '/health') {
      response.writeHead(200, {'Content-Type':'application/json'});
      response.end(request.method === 'HEAD' ? undefined : '{"status":"ok","mode":"static-preview"}'); return;
    }
    if (path === '/favicon.ico') { response.writeHead(204).end(); return; }
    if (path === '/provider-origin') {
      let origin = process.env.MSP_DEVICE_PROVIDER_ORIGIN?.trim() || process.env.MSP_PUBLIC_ORIGIN?.trim() || '';
      const deviceIp = url.searchParams.get('deviceIp');
      if (!origin && deviceIp && isLoopback(request.socket.remoteAddress) &&
          process.env.MSP_PROVIDER_DEV_HTTP === '1') {
        try {
          origin = `http://${await routeAddress(deviceIp)}:${port}`;
        } catch {
          sendJson(response,400,{ok:false,error:'device-route-unavailable'}); return;
        }
      }
      sendJson(response,200,{origin}); return;
    }
    if (path !== '/' && path !== '/simple.html' && path !== '/favicon.svg' &&
        !/^\/(?:assets|fonts|licenses)\/[a-zA-Z0-9._/-]+$/.test(path)) {
      response.writeHead(404).end('Not found'); return;
    }
    const filePath=path === '/' ? 'index.html' : path.slice(1);
    const target = await realpath(resolve(root, filePath));
    if (!target.startsWith(root + sep) || !(await stat(target)).isFile()) {
      response.writeHead(404).end('Not found'); return;
    }
    const content = await readFile(target);
    const cacheableStatic=filePath.startsWith("assets/")||filePath.startsWith("fonts/");
    response.writeHead(200, {'Content-Type':types[extname(target)] ?? 'application/octet-stream',
      'Content-Length':content.length,'Cache-Control':cacheableStatic?'public, max-age=86400':'no-store'});
    response.end(request.method === 'HEAD' ? undefined : content);
  } catch {
    response.writeHead(404).end('Not found');
  }
});
server.requestTimeout = 90000;
server.headersTimeout = 10000;
server.on('error', error => { logLifecycle('server-error',{code:error.code,syscall:error.syscall}); process.exit(1); });
server.on('close',()=>logLifecycle('server-close'));
server.listen(port, '0.0.0.0', () => {
  logLifecycle('listening',{address:'0.0.0.0'});
  console.log(`Static phone preview: http://localhost:${port}`);
  for (const addresses of Object.values(networkInterfaces())) {
    for (const address of addresses ?? []) {
      if (address.family === 'IPv4' && !address.internal && !address.address.startsWith('169.254.')) {
        console.log(`LAN: http://${address.address}:${port}`);
      }
    }
  }
  console.log('HTTP previews the UI; Windows pairing material is available only to localhost. iPhone browsers do not provide Web Bluetooth.');
});

