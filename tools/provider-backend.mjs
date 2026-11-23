// Fixed upstreams only. The caller must authenticate the device before invoking this module.
const weatherPaths = [
  /^\/geo\/v2\/city\/lookup$/,
  /^\/weather\/v1\/(?:current|hourly)\/-?\d{1,3}\.\d{2}\/-?\d{1,3}\.\d{2}$/,
  /^\/airquality\/v1\/current\/-?\d{1,3}\.\d{2}\/-?\d{1,3}\.\d{2}$/,
];

function validWeatherQuery(path, query) {
  if (typeof query !== 'string' || query.length > 768 || !/^[A-Za-z0-9%&=,+._~-]*$/.test(query)) return false;
  const params = new URLSearchParams(query);
  const permitted = path === '/geo/v2/city/lookup' ? ['location','lang','number'] :
    path.startsWith('/weather/v1/hourly/') ? ['hours','localTime','lang'] : ['lang'];
  if ([...params.keys()].some(key => !permitted.includes(key) || params.getAll(key).length !== 1)) return false;
  if (!['zh','en'].includes(params.get('lang'))) return false;
  if (path === '/geo/v2/city/lookup') {
    const location = params.get('location');
    return !!location && Buffer.byteLength(location, 'utf8') <= 240 && !/[\x00-\x1f\x7f]/.test(location) &&
      /^\d{1,2}$/.test(params.get('number') ?? '') && Number(params.get('number')) <= 20;
  }
  const coordinates = path.match(/\/(-?\d{1,3}\.\d{2})\/(-?\d{1,3}\.\d{2})$/);
  if (!coordinates || Math.abs(Number(coordinates[1])) > 90 || Math.abs(Number(coordinates[2])) > 180) return false;
  return !path.startsWith('/weather/v1/hourly/') || (params.get('hours') === '6' && params.get('localTime') === 'true');
}

async function boundedText(response, limit) {
  if (!response.body) return '';
  const reader = response.body.getReader();
  const chunks = [];
  let length = 0;
  try {
    for (;;) {
      const {done, value} = await reader.read();
      if (done) break;
      length += value.byteLength;
      if (length > limit) throw new Error('provider-response-too-large');
      chunks.push(Buffer.from(value));
    }
  } catch (error) {
    await reader.cancel().catch(() => {});
    throw error;
  }
  return Buffer.concat(chunks, length).toString('utf8');
}

export function createProviderBackend({weatherHost, weatherKey, gmailClientId, gmailClientSecret, codexClientId, fetchImpl = fetch}) {
  async function weather(path, query) {
    if (typeof path !== 'string' || !weatherPaths.some(pattern => pattern.test(path)) ||
        !validWeatherQuery(path, query)) throw new Error('invalid-request');
    if (!/^[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.qweatherapi\.com$/i.test(weatherHost) ||
        !/^[\x21-\x7e]{16,128}$/.test(weatherKey)) throw new Error('provider-unconfigured');
    const url = new URL(`https://${weatherHost}${path}`);
    url.search = query;
    const response = await fetchImpl(url, {redirect:'error', signal:AbortSignal.timeout(12000),
      headers:{'X-QW-Api-Key':weatherKey, 'Accept':'application/json', 'Accept-Encoding':'identity'}});
    const body = await boundedText(response, 8192);
    return {status:response.status, body};
  }

  async function gmailRefresh(refreshToken) {
    if (typeof refreshToken !== 'string' || !/^[\x21-\x7e]{1,512}$/.test(refreshToken)) throw new Error('invalid-request');
    if (!/^[A-Za-z0-9._-]{1,128}\.apps\.googleusercontent\.com$/.test(gmailClientId) ||
        !/^[\x21-\x7e]{1,256}$/.test(gmailClientSecret)) throw new Error('provider-unconfigured');
    const form = new URLSearchParams({client_id:gmailClientId,client_secret:gmailClientSecret,
      refresh_token:refreshToken,grant_type:'refresh_token'});
    const tokenResponse = await fetchImpl('https://oauth2.googleapis.com/token', {method:'POST',redirect:'error',
      signal:AbortSignal.timeout(12000),headers:{'Content-Type':'application/x-www-form-urlencoded','Accept':'application/json'},body:form});
    const tokenText = await boundedText(tokenResponse, 4096);
    let token;
    try { token = JSON.parse(tokenText); } catch { throw new Error('provider-invalid-response'); }
    if (!tokenResponse.ok) return {status:tokenResponse.status, body:JSON.stringify({error:token?.error === 'invalid_grant' ? 'reauthorize' : 'token-rejected'})};
    if (typeof token?.access_token !== 'string' || !/^[\x21-\x7e]{1,2047}$/.test(token.access_token)) throw new Error('provider-invalid-response');
    const accessToken=token.access_token;
    token.access_token='';
    return {status:200,body:JSON.stringify({access_token:accessToken,expires_in:token.expires_in})};
  }

  async function gmailUnread(accessToken) {
    if (typeof accessToken !== 'string' || !/^[\x21-\x7e]{1,2047}$/.test(accessToken)) throw new Error('invalid-request');
    const response = await fetchImpl('https://gmail.googleapis.com/gmail/v1/users/me/labels/INBOX', {redirect:'error',
      signal:AbortSignal.timeout(12000),headers:{Authorization:`Bearer ${accessToken}`,Accept:'application/json'}});
    const text = await boundedText(response, 4096);
    if (!response.ok) return {status:response.status,body:JSON.stringify({error:'gmail-rejected'})};
    let payload;
    try { payload = JSON.parse(text); } catch { throw new Error('provider-invalid-response'); }
    if (!Number.isInteger(payload?.messagesUnread) || payload.messagesUnread < 0 || payload.messagesUnread > 0xffffffff)
      throw new Error('provider-invalid-response');
    return {status:200,body:JSON.stringify({messagesUnread:payload.messagesUnread})};
  }
  async function codexRefresh(refreshToken) {
    if (typeof refreshToken !== 'string' || !/^[!-~]{1,512}$/.test(refreshToken)) throw new Error('invalid-request');
    if (typeof codexClientId !== 'string' || !/^[A-Za-z0-9._-]{1,128}$/.test(codexClientId)) throw new Error('provider-unconfigured');
    const form = new URLSearchParams({grant_type:'refresh_token',client_id:codexClientId,refresh_token:refreshToken});
    const response = await fetchImpl('https://auth.openai.com/oauth/token', {method:'POST',redirect:'error',
      signal:AbortSignal.timeout(12000),headers:{'Content-Type':'application/x-www-form-urlencoded',Accept:'application/json'},body:form});
    const text = await boundedText(response, 8192);
    if (!response.ok) return {status:response.status,body:JSON.stringify({error:'codex-token-rejected'})};
    const {access_token, refresh_token, expires_in} = JSON.parse(text);
    if (typeof access_token !== 'string' || !/^[!-~]{1,4096}$/.test(access_token) ||
        typeof refresh_token !== 'string' || !/^[!-~]{1,512}$/.test(refresh_token) ||
        (expires_in !== undefined && (!Number.isInteger(expires_in) || expires_in < 1 || expires_in > 0xffffffff)))
      throw new Error('provider-invalid-response');
    return {status:200,body:JSON.stringify({access_token,refresh_token,expires_in})};
  }

  async function codexUsage(authorization, accountId) {
    if (typeof authorization !== 'string' || !/^Bearer [!-~]{1,4096}$/.test(authorization) ||
        (accountId !== undefined && (typeof accountId !== 'string' || !/^[!-~]{1,128}$/.test(accountId))))
      throw new Error('invalid-request');
    const headers = {Authorization:authorization,Accept:'application/json','User-Agent':'moshuiping-codex-usage/1'};
    if (accountId) headers['ChatGPT-Account-Id'] = accountId;
    const response = await fetchImpl('https://chatgpt.com/backend-api/wham/usage', {
      redirect:'error',signal:AbortSignal.timeout(12000),headers});
    const text = await boundedText(response, 8192);
    if (!response.ok) return {status:response.status,body:JSON.stringify({error:'codex-usage-rejected'})};
    const {rate_limit} = JSON.parse(text);
    if (!rate_limit || typeof rate_limit !== 'object' || Array.isArray(rate_limit)) throw new Error('provider-invalid-response');
    const usageWindow = value => value == null ? null : {
      limit_window_seconds:value.limit_window_seconds,used_percent:value.used_percent,
      reset_after_seconds:value.reset_after_seconds,reset_at:value.reset_at,
    };
    return {status:200,body:JSON.stringify({rate_limit:{
      primary_window:usageWindow(rate_limit.primary_window),secondary_window:usageWindow(rate_limit.secondary_window),
    }})};
  }

  return {weather,gmailRefresh,gmailUnread,codexRefresh,codexUsage};
}
