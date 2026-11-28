import {createAiUsageSession} from './main';
import {espHttpRequest} from './esp-http';
import {aiUsageWidgetSvg} from './ai-usage-widget.mjs';
import {parseAiUsageItem} from './ai-usage-data.mjs';
import {getAiUsageSnapshot, type AiUsageSnapshot} from './weather-snapshot';

type Widget={id:string;aiProvider?:'claude'|'codex';language?:'zh'|'en'};
type Session=Awaited<ReturnType<typeof createAiUsageSession>>;
type Action='codex-auth'|'pending'|'cancel'|'refresh'|'token-test'|'oauth-start'|'oauth-finish';
const sleep=(ms:number)=>new Promise<void>(resolve=>setTimeout(resolve,ms));
const errorText=(error:unknown,english=false)=>{
 const key=error instanceof Error?error.message:'';
 if(/^CLAUDE_AUTH_OK_USAGE_\d+$/.test(key)){const code=key.split('_').at(-1);if(code==='429')return english?'Claude authorization succeeded; usage is rate limited (HTTP 429). Try later. The account has not been saved.':'Claude 授权成功；用量接口限流（HTTP 429），请稍后重试。账号尚未保存。';return english?`Claude authorization succeeded. Usage HTTP ${code}; usage access has not been verified. The account has not been saved.`:`Claude 授权成功；用量接口 HTTP ${code}，尚未验证用量读取权限。账号尚未保存。`;}
 const messages:Record<string,[string,string]>={
  AI_DEVICE_NOT_CONNECTED:['请先连接并认证设备，确认设备 Wi-Fi 在线。','Connect and authenticate the device; check its Wi-Fi.'],
  AI_FIRMWARE_UNSUPPORTED:['当前固件不支持 GPT 配置，请更新固件和网页。','Update the firmware and page to configure GPT.'],
  AI_DEVICE_BUSY:['设备正在处理其他操作，请稍后重试。','The device is busy. Try again shortly.'],
  AI_CONNECTION_CHANGED:['连接已变化，请重新进入配置页。','Connection changed. Reopen this page.'],
  AI_HTTP_403:['设备授权已过期，请重新连接后操作。','Device authorization expired. Reconnect first.'],
  AI_HTTP_500:['设备保存失败；账号和组件没有保存，请查看设备状态后重试。','Device save failed. The account and component were not saved. Check the device and retry.'],
  AI_HTTP_409:['设备仍有待处理预览；请取消或等候其结束。','Another preview is pending. Cancel it or wait.'],
  AI_HTTP_400:['auth.json 或请求格式不正确；请使用 ChatGPT 登录后的完整文件。','Invalid auth.json or request. Use the complete file from a ChatGPT login.'],
  AI_HTTP_413:['auth.json 超过 8 KiB 上限。','auth.json exceeds the 8 KiB limit.'],
  AI_TIMEOUT:['设备预览超时；凭证不会自动重发。','Preview timed out. Credentials will not be resent automatically.'],
  AI_SAVE_UNKNOWN:['设备没有返回保存确认，结果暂时无法确定。请重新连接并检查实例状态；不要重复粘贴令牌。','The device did not confirm the save. Reconnect and check the instance before retrying; do not paste the token again.'],
  reauthorize:['登录已失效；请重新 codex login 后导入。','Sign in again with codex login, then import the file.'],
  OAUTH_NOT_STARTED:['授权尚未开始或已过期，请重新开始。','Authorization was not started or expired. Start again.'],
  OAUTH_BAD_CALLBACK:['回调地址或 state 不匹配，请复制本次授权的完整回调。','Invalid callback or state. Copy the full callback from this authorization.'],
  OAUTH_EXCHANGE_FAILED:['设备交换 Claude 令牌失败，请查看设备日志中的 HTTP 状态。','Claude token exchange failed. Check the HTTP status in device logs.'],
  RATE_LIMITED:['Claude 用量接口限流，请稍后重新测试。','Claude usage is rate limited. Try again later.'],
  'rate-limited':['供应商限流，请稍后手动重试。','Provider rate limit reached. Retry later.'],
 };
 return messages[key]?.[english?1:0]??(english?'Device request failed. Check the connection and retry manually.':'设备请求失败，请检查连接后手动重试。');
};
async function request(session:Session,action:Action,widget:Widget,pending?:string,body?:string):Promise<Record<string,any>>{
 if(!session.isCurrent())throw Error('AI_CONNECTION_CHANGED');
 const headers:Record<string,string>={'X-MSP-Weather-Token':session.ticket,'X-MSP-AI-Instance-ID':widget.id,'X-MSP-AI-Language':widget.language??currentGlobalLanguage(),'Content-Type':'application/json'};
 if(pending)headers['X-MSP-AI-Pending-ID']=pending;
 const deviceAction=action.startsWith('oauth-')?'oauth':action==='token-test'?'refresh':action;
 if(action.startsWith('oauth-'))headers['X-MSP-AI-OAuth-Step']=action==='oauth-start'?'start':'finish';
 if(action==='token-test')headers['X-MSP-AI-Token-Test']='1';
 const response=await espHttpRequest({ip:session.ip,path:`/ai-usage/${deviceAction}`,method:action==='pending'?'GET':'POST',headers,body,
  timeoutMs:15000,directBrowser:true});
 if(response.status<200||response.status>=300){const detail=typeof response.data==='string'?response.data:'';throw Error(/^OAUTH_[A-Z_]+$/.test(detail)?detail:`AI_HTTP_${response.status}`);}
 if(!session.isCurrent())throw Error('AI_CONNECTION_CHANGED');
 const parsed=response.data as Record<string,any>;
 if(!parsed||typeof parsed!=='object'||(parsed.ok!==true&&!(action==='pending'&&parsed.status==='failed')))throw Error('AI_RESPONSE_INVALID');
 return parsed;
}

function currentGlobalLanguage():'zh'|'en'{const locale=(document.documentElement.lang||navigator.language||'zh-CN').trim().toLowerCase();return locale.startsWith('en')?'en':'zh';}

export function aiUsageSettingsMarkup(widget:Widget,visualOnly=false){
 const saved=getAiUsageSnapshot(widget.id);
 return `<div class="ai-usage-settings"><label>组件语言 / Language<select id="ai-usage-language"><option value="default" ${!widget.language?'selected':''}>跟随全局（${currentGlobalLanguage()==='en'?'English':'中文'}）</option><option value="zh" ${widget.language==='zh'?'selected':''}>中文</option><option value="en" ${widget.language==='en'?'selected':''}>English</option></select></label>
 <div class="ai-usage-provider-options"><button type="button" class="secondary" data-ai-provider="codex" aria-pressed="${widget.aiProvider==='codex'}">ChatGPT Codex</button><button type="button" class="secondary" data-ai-provider="claude" aria-pressed="${widget.aiProvider!=='codex'}">Claude</button></div>
 <p data-ai-copy="boundary"></p>
 <div ${visualOnly?'hidden':''} class="ai-usage-auth-step"><details class="ai-usage-auth-guide" ${saved?'':'open'}><summary>获取 auth.json / Get auth.json</summary><ol><li>安装 <a href="https://learn.chatgpt.com/docs/cli" target="_blank" rel="noreferrer">Codex CLI</a>，运行 <code>codex login</code>，选择 ChatGPT 登录。</li><li>复制完整文件：Windows <code>%USERPROFILE%\\.codex\\auth.json</code>；macOS/Linux <code>~/.codex/auth.json</code>。设置了 <code>CODEX_HOME</code> 时在其目录查找。</li></ol><p>找不到文件：在同一目录的 <code>config.toml</code> 添加 <code>cli_auth_credentials_store = "file"</code>，重新运行 <code>codex login</code>。</p><p lang="en">Run <code>codex login</code> with ChatGPT, then copy the entire auth.json from your Codex home. If credentials use the OS keyring, set <code>cli_auth_credentials_store = "file"</code> in config.toml and sign in again.</p><a href="https://learn.chatgpt.com/docs/auth" target="_blank" rel="noreferrer">官方说明 / Authentication guide</a></details>
 <div data-ai-claude class="ai-usage-claude-guide" hidden>
 <h3 data-ai-copy="claudeGuideTitle"></h3><p data-ai-copy="claudeRequirement"></p>
 <ol class="ai-usage-oauth-steps">
 <li><strong data-ai-copy="claudeStep1"></strong><p data-ai-copy="claudeStep1Body"></p><button type="button" id="ai-oauth-start" data-ai-copy="startOAuth"></button></li>
 <li><strong data-ai-copy="claudeStep2"></strong><p data-ai-copy="claudeStep2Body"></p><span id="ai-oauth-link-hint" class="hint" data-ai-copy="claudeLinkHint"></span><button type="button" id="ai-oauth-link" hidden data-ai-copy="openOAuth"></button></li>
 <li><strong data-ai-copy="claudeStep3"></strong><p data-ai-copy="claudeStep3Body"></p><code>http://localhost:18924/callback?code=…&amp;state=…</code><p data-ai-copy="claudeCallbackHelp"></p></li>
 <li><strong data-ai-copy="claudeStep4"></strong><p data-ai-copy="claudeStep4Body"></p></li>
 </ol></div>
 <label><span data-ai-copy="input">auth.json</span><textarea id="ai-auth-json" rows="5" autocomplete="off" autocapitalize="off" spellcheck="false" placeholder="粘贴完整 JSON / Paste the complete JSON"></textarea></label>
 <div class="actions"><button type="button" id="ai-validate" data-ai-copy="validate"></button><button type="button" id="ai-refresh" class="secondary" ${saved?'':'disabled'} data-ai-copy="refresh"></button><button type="button" id="ai-token-test" class="secondary" ${saved?'':'disabled'} data-ai-copy="tokenTest"></button><button type="button" id="ai-cancel" class="secondary" hidden data-ai-copy="cancel"></button></div><p id="ai-account-status" class="ai-usage-save-result" data-state="info" role="status" aria-live="polite"></p><p data-ai-claude class="hint" data-ai-copy="claudeSaveAvailability" hidden></p></div>
 <h2 data-ai-copy="preview"></h2><div class="component-ai-usage-preview" role="img" aria-label="AI usage 1×2">${aiUsageWidgetSvg({provider:widget.aiProvider,sample:visualOnly,language:widget.language??currentGlobalLanguage(),snapshot:saved})}</div><p id="ai-device-diagnostics" class="hint" role="status" hidden></p><p data-ai-copy="screen"></p></div>`;
}

export function bindAIUsageSettings(container:HTMLElement,widget:Widget,visualOnly=false){
 let disposed=false,working=false,cancelRequested=false,session:Session|undefined,pending:string|undefined,pendingSaved=false,ready=false;
 let awaitingCallback=false;
 let authorizationUrl:string|undefined;
 let expiryTimer:ReturnType<typeof setTimeout>|undefined;
 let preview:AiUsageSnapshot|undefined=getAiUsageSnapshot(widget.id);
 if(preview?.provider!==widget.aiProvider)preview=undefined;
 let claudeSaveSupported=false;
 let previewDiagnostic='';
 let configured=!!preview;
 const language=container.querySelector<HTMLSelectElement>('#ai-usage-language')!;
 const input=container.querySelector<HTMLTextAreaElement>('#ai-auth-json')!;
 const validate=container.querySelector<HTMLButtonElement>('#ai-validate')!;
 const refresh=container.querySelector<HTMLButtonElement>('#ai-refresh')!;
 const tokenTest=container.querySelector<HTMLButtonElement>('#ai-token-test')!;
 const cancel=container.querySelector<HTMLButtonElement>('#ai-cancel')!;
 const saveButton=container.querySelector<HTMLButtonElement>('#save-component');
 const status=container.querySelector<HTMLElement>('#ai-account-status')!;
 const english=()=> (widget.language??currentGlobalLanguage())==='en';
 const claude=()=>widget.aiProvider==='claude';
 const oauthStart=container.querySelector<HTMLButtonElement>('#ai-oauth-start')!;
 const oauthLink=container.querySelector<HTMLButtonElement>('#ai-oauth-link')!;
 const text=(zh:string,en:string)=>english()?en:zh;
 const setStatus=(message:string,state='info')=>{status.textContent=message;status.dataset.state=state;};
 const diagnostic=container.querySelector<HTMLElement>('#ai-device-diagnostics')!;
 const drawDiagnostic=()=>{
  const savedError=preview?.lastError;
  const code=previewDiagnostic|| (savedError&&/^[A-Za-z0-9_:-]{1,48}$/.test(savedError)?savedError:'');
  const message=code ? 'ESP · Claude Code · '+code : '';
  const hidden=visualOnly||!claude()||!message;
  if(diagnostic.hidden!==hidden)diagnostic.hidden=hidden;
  if(diagnostic.textContent!==message)diagnostic.textContent=message;
 };
 const showPreviewError=(error:unknown)=>{
  if(!claude()||previewDiagnostic)return;
  const code=error instanceof Error?error.message:'';
  previewDiagnostic=/^[A-Z0-9_-]{1,48}$/i.test(code)?code:'AI_PREVIEW_FAILED';
  drawDiagnostic();
 };
 const draw=()=>{drawDiagnostic();const target=container.querySelector<HTMLElement>('.component-ai-usage-preview');if(target&&!target.contains(document.activeElement))target.innerHTML=aiUsageWidgetSvg({provider:widget.aiProvider,language:widget.language??currentGlobalLanguage(),sample:visualOnly,snapshot:preview});};
 const labels=()=>{
  const copy:Record<string,string>={boundary:visualOnly?text('此页仅预览版式；请从仪表盘添加 AI 使用量来配置账号。','Layout preview only. Add AI Usage from the dashboard to configure an account.'):text('凭证只提交给设备一次。预览成功后，点击下方“保存设置”才持久保存；每个实例独立。','Credentials are sent to the device once. After preview, Save settings persists this independent account.'),validate:text('验证并预览','Validate and preview'),refresh:text('刷新用量','Refresh usage'),tokenTest:text('测试 Token 刷新','Test Token Refresh'),cancel:text('丢弃预览','Discard preview'),preview:text('屏幕效果预览','Screen preview'),screen:text('固定 1×2；保留安全留白。保存与回读不会刷新实体屏幕。','Fixed 1×2 with safe margins. Saving and reading do not refresh the screen.')};
  container.querySelectorAll<HTMLElement>('[data-ai-copy]').forEach(node=>node.textContent=copy[node.dataset.aiCopy!]??'');draw();
  const put=(key:string,value:string)=>{const node=container.querySelector<HTMLElement>(`[data-ai-copy="${key}"]`);if(node)node.textContent=value;};
  put('input',claude()?text('粘贴授权后的完整回调地址','Paste the complete callback URL after authorization'):'auth.json');
  input.placeholder=claude()?text('从 Claude 授权后的地址栏复制，需包含 code；无需自行填写回调地址','Copy the full URL after Claude authorization, including code. Do not enter the callback address manually.'):text('粘贴完整 JSON','Paste the complete JSON');
  input.rows=claude()?3:5;
  put('startOAuth',text('生成授权链接','Generate authorization link'));
  put('openOAuth',text('前往 Claude 授权','Continue to Claude'));
  const claudeCopy:Record<string,string>={
   claudeGuideTitle:text('连接 Claude 账号','Connect your Claude account'),
   claudeRequirement:text('请准备已订阅 Claude Pro 或 Max 的账号。免费账号会在授权页被拦截，无法继续；API 密钥不能用于查询订阅剩余额度。','Use an account with an active Claude Pro or Max subscription. Free accounts cannot complete this authorization. API keys cannot retrieve subscription quota.'),
   claudeStep1:text('生成授权链接','Generate an authorization link'),
   claudeStep1Body:text('为当前组件生成专属链接，请在生成后 10 分钟内完成后续步骤。','Generate a link for this component, then complete the following steps within 10 minutes.'),
   claudeStep2:text('登录 Claude 并同意授权','Sign in to Claude and approve access'),
   claudeStep2Body:text('点击下方按钮，在新标签页登录 Claude 并同意授权。若只显示“升级到 Max 或 Pro”，请确认当前登录账号有相应订阅。','Use the button below to sign in to Claude and approve access in a new tab. If you only see an upgrade prompt, check that you signed in with a subscribed account.'),
   claudeLinkHint:text('完成第 1 步后，授权链接会显示在这里。','Your authorization link will appear here after step 1.'),
   claudeStep3:text('复制授权后的完整地址','Copy the full URL after authorization'),
   claudeStep3Body:text('授权后，浏览器会跳转到类似下方的地址。复制地址栏全部内容，保留 code 和 state 参数；不需要手动设置回调地址。','After approval, your browser redirects to a URL like the example below. Copy the entire address, including code and state. You do not need to configure a callback URL.'),
   claudeCallbackHelp:text('如果跳转后提示“无法访问此网站”或“连接被拒绝”，仍可复制地址栏，这是正常情况。不要只复制固定的 localhost 地址，也不要复制本页示例。','If the redirected page says it cannot be reached or the connection was refused, you can still copy its address. This is expected. Do not copy just the fixed localhost address or this example.'),
   claudeStep4:text('粘贴地址并获取用量','Paste the URL and retrieve usage'),
   claudeStep4Body:text('回到此页，将完整地址粘贴到下方，点击“验证并获取用量”。成功后，下方预览会显示账号的剩余额度；授权过期时请重新开始。','Return here, paste the full URL below, and select Verify and retrieve usage. The preview will show your remaining quota when available. Start again if authorization expires.'),
   claudeSaveAvailability:text('取数异常时，错误会显示在用量预览下方。','Device errors appear below the usage preview.'),
  };
  for(const [key,value] of Object.entries(claudeCopy))put(key,value);
  if(claude()){put('boundary',text('连接 Claude，查看 5 小时和每周剩余额度。请按下方步骤完成授权。','Connect Claude to view your remaining five-hour and weekly quota. Follow the steps below.'));put('cancel',text('取消授权','Cancel authorization'));}
  container.querySelectorAll<HTMLElement>('[data-ai-claude]').forEach(node=>node.hidden=!claude());
  const guide=container.querySelector<HTMLElement>('.ai-usage-auth-guide');if(guide)guide.hidden=claude();
  if(claude())put('validate',text('验证并获取用量','Verify and retrieve usage'));
 };
 const controls=()=>{if(disposed)return;const locked=working||!!pending;input.disabled=working||!!pending&&!awaitingCallback||claude()&&!awaitingCallback;language.disabled=locked;validate.disabled=working||!!pending&&!awaitingCallback||claude()&&!awaitingCallback||visualOnly;refresh.hidden=claude();tokenTest.hidden=claude();refresh.disabled=locked||!configured||visualOnly;tokenTest.disabled=locked||!configured||visualOnly;oauthStart.disabled=locked||visualOnly;oauthLink.disabled=working||!awaitingCallback;oauthStart.textContent=pending?text('授权链接已生成','Authorization link ready'):working?text('正在生成…','Generating…'):text('生成授权链接','Generate authorization link');const linkHint=container.querySelector<HTMLElement>('#ai-oauth-link-hint');if(linkHint)linkHint.hidden=!oauthLink.hidden;cancel.hidden=!pending;cancel.disabled=cancelRequested;if(saveButton)saveButton.disabled=working||claude()&&!visualOnly&&!configured&&!(claudeSaveSupported&&ready&&pending);container.querySelectorAll<HTMLButtonElement>('[data-ai-provider]').forEach(node=>node.disabled=locked);};
 const release=()=>{session?.release();session=undefined;};
 const discard=async()=>{clearTimeout(expiryTimer);const current=session,id=pending;pending=undefined;ready=false;awaitingCallback=false;oauthLink.hidden=true;authorizationUrl=undefined;try{if(current&&id)await request(current,'cancel',widget,id);}finally{release();}};
 oauthLink.onclick=()=>{if(authorizationUrl&&awaitingCallback&&!working)window.open(authorizationUrl,'_blank','noopener,noreferrer');};
 const onSnapshot=()=>{if(disposed||working||pending)return;const saved=getAiUsageSnapshot(widget.id);if(saved&&saved.provider===widget.aiProvider){configured=true;preview=saved;if(!claude())refresh.disabled=false;draw();}};
 document.addEventListener('msp:component-snapshot-updated',onSnapshot);
 language.onchange=()=>{if(language.value==='default')delete widget.language;else widget.language=language.value==='en'?'en':'zh';labels();};
 container.querySelectorAll<HTMLButtonElement>('[data-ai-provider]').forEach(button=>button.onclick=()=>{widget.aiProvider=button.dataset.aiProvider==='codex'?'codex':'claude';input.value='';previewDiagnostic='';const saved=getAiUsageSnapshot(widget.id);preview=saved?.provider===widget.aiProvider?saved:undefined;configured=!!preview;container.querySelectorAll<HTMLButtonElement>('[data-ai-provider]').forEach(node=>node.setAttribute('aria-pressed',String(node.dataset.aiProvider===widget.aiProvider)));labels();controls();setStatus(claude()?text('请按上方步骤开始授权。','Follow the steps above to start authorization.'):text('请导入账号或刷新已有用量。','Import an account or refresh saved usage.'));});
 oauthStart.onclick=async()=>{
  if(working||pending||visualOnly)return;
  working=true;previewDiagnostic='';drawDiagnostic();controls();
  try{
   session=await createAiUsageSession(true);if(disposed){release();return;}if(!session.supportsClaude)throw Error('AI_FIRMWARE_UNSUPPORTED');
   claudeSaveSupported=session.supportsClaudeSave;
   const result=await request(session,'oauth-start',widget);
   if(typeof result.pending_id!=='string'||!/^[a-f0-9]{32}$/.test(result.pending_id))throw Error('AI_RESPONSE_INVALID');
   pending=result.pending_id;pendingSaved=false;awaitingCallback=true;
   const url=new URL(result.authorization_url);
   if(url.protocol!=='https:'||url.hostname!=='claude.ai'||url.pathname!=='/oauth/authorize'||url.username||url.password)throw Error('AI_RESPONSE_INVALID');
   if(disposed){await discard();return;}
   authorizationUrl=url.href;oauthLink.hidden=false;
   setStatus(text('授权链接已生成。请打开 Claude 授权页，登录并同意授权，再复制完整回调地址。','Your authorization link is ready. Open it, sign in and approve access, then copy the full callback URL.'));
   expiryTimer=setTimeout(()=>{if(!working)void discard().catch(()=>{}).finally(()=>{if(!disposed){setStatus(text('授权已过期，请重新开始。','Authorization expired. Start again.'));controls();}});},590000);
  }catch(error){if(!disposed){setStatus(errorText(error,english()));showPreviewError(error);}try{await discard();}catch{}}
  finally{working=false;controls();}
 };
 const run=async(saved:boolean,tokenTestOnly=false)=>{
  if(working||pending&&!awaitingCallback||visualOnly)return;
  if(!saved&&(!input.value.trim()||new TextEncoder().encode(input.value).byteLength>(claude()?2048:8192))){status.textContent=claude()?text('请粘贴不超过 2 KiB 的完整回调地址。','Paste the complete callback URL, up to 2 KiB.'):text('请粘贴不超过 8 KiB 的完整 auth.json。','Paste the complete auth.json, up to 8 KiB.');return;}
  working=true;cancelRequested=false;controls();status.textContent=tokenTestOnly?text('设备正在测试 Token 刷新…','Device is testing token refresh…'):text('设备正在验证并取数…','Device is validating and fetching usage…');
  try{
   session??=await createAiUsageSession();
   if(disposed){release();return;}
   // No retry or persistence of the raw credentials, including after a lost response.
   let body=saved?undefined:input.value;input.value='';
   let response;try{response=await request(session,claude()?'oauth-finish':tokenTestOnly?'token-test':saved?'refresh':'codex-auth',widget,claude()?pending:undefined,claude()?body?.trim():body);}finally{body=undefined;}
   if(typeof response.pending_id!=='string'||!/^[a-f0-9]{32}$/.test(response.pending_id))throw Error('AI_RESPONSE_INVALID');
   pending=response.pending_id;pendingSaved=saved;awaitingCallback=false;clearTimeout(expiryTimer);
   controls();
   expiryTimer=setTimeout(()=>{if(!working)void discard().catch(()=>{}).finally(()=>{if(!disposed){status.textContent=text('预览已过期，请重新验证。','Preview expired. Validate again.');controls();}});},285000);
   if(disposed){await discard();return;}
   const deadline=Date.now()+95000;
   while(!disposed&&!cancelRequested){
    if(Date.now()>deadline)throw Error('AI_TIMEOUT');
    await sleep(1200);if(disposed||cancelRequested)break;
    const result=await request(session,'pending',widget,pending);
    if(disposed||cancelRequested)break;
    if(result.status==='ready'&&result.token_refresh===true){
     const id=pending;clearTimeout(expiryTimer);await request(session,'cancel',widget,id);pending=undefined;configured=true;ready=false;release();status.textContent=text('Token 刷新成功；设备已保存轮换后的令牌。','Token refresh succeeded. The device saved the rotated token.');break;
    }
    if(result.status==='ready'){
     const value=result.preview;
     preview=parseAiUsageItem({id:widget.id,provider:claude()?'claude':'codex',language:0,hasData:!!(value?.five_hour||value?.seven_day),stale:false,lastError:'',fetchedAtUtc:value?.fetchedAtUtc,five_hour:value?.five_hour,seven_day:value?.seven_day});
     ready=true;previewDiagnostic='';draw();status.textContent=claude()&&claudeSaveSupported?text('预览成功。保存设置后，ESP 将定时获取 Claude 用量。','Preview ready. Save settings to let the ESP fetch Claude usage periodically.'):claude()?(preview?.hasData?text('Claude 授权与用量请求成功（HTTP 200）。套餐：未知。账号尚未保存。','Claude authorization and usage succeeded (HTTP 200). Plan: unknown. The account has not been saved.'):text('Claude 授权成功，用量接口 HTTP 200，但未提供额度窗口；不能据此判断无限额度。套餐：未知。','Claude authorization succeeded; usage HTTP 200 reported no quota windows. This does not mean unlimited usage. Plan: unknown.')):saved?text('设备快照已更新。','Device snapshot updated.'):text('预览成功。点击“保存设置”将账号保存到设备。','Preview ready. Save settings to keep this account on the device.');break;
    }
    if(result.status==='failed'){
     if(claude()){
      const reason=typeof result.error==='string'&&/^[A-Z0-9_-]{1,48}$/i.test(result.error)?result.error:'AI_PREVIEW_FAILED';
      const tokenStatus=Number(result.token_http_status)||0,usageStatus=Number(result.usage_http_status)||0;
      previewDiagnostic=`${reason} · OAuth HTTP ${tokenStatus||'–'} · Usage HTTP ${usageStatus||'–'}`;
      drawDiagnostic();
      if(result.oauth_succeeded===true&&usageStatus&&usageStatus!==200)throw Error(`CLAUDE_AUTH_OK_USAGE_${usageStatus}`);
     }
     throw Error(result.error??'AI_PREVIEW_FAILED');
    }
   }
  }catch(error){if(!disposed){status.textContent=errorText(error,english());showPreviewError(error);}try{await discard();}catch{};}
  finally{if(disposed||cancelRequested){try{await discard();}catch{}if(!disposed){preview=getAiUsageSnapshot(widget.id);draw();status.textContent=text('预览已取消；设备会在请求停止后释放资源。','Preview cancelled. The device releases resources after the request stops.');}}working=false;controls();}
 };
 validate.onclick=()=>{void run(false);};refresh.onclick=()=>{void run(true);};tokenTest.onclick=()=>{void run(true,true);};
 cancel.onclick=async()=>{if(working){cancelRequested=true;cancel.disabled=true;status.textContent=text('正在取消…','Cancelling…');return;}working=true;cancelRequested=true;controls();try{await discard();preview=getAiUsageSnapshot(widget.id);draw();status.textContent=text('预览已丢弃。','Preview discarded.');}catch(error){status.textContent=errorText(error,english());}finally{working=false;cancelRequested=false;controls();}};
 labels();controls();status.textContent=claude()&&!preview?text('请按上方步骤开始授权。','Follow the steps above to start authorization.'):preview?text('此实例已在设备保存；无需重复导入。','This instance is saved on the device. No import needed.'):text('此实例尚未保存账号。','No account saved for this instance.');
 return {
  stagedCredentialHandle(){
   if(visualOnly||(claude()&&!claudeSaveSupported)||working||!ready||!pending||pendingSaved)return '';
   return pending;
  },
  async discardAfterGenericSave(){clearTimeout(expiryTimer);pending=undefined;pendingSaved=false;ready=false;awaitingCallback=false;authorizationUrl=undefined;previewDiagnostic='';release();input.value='';},
  dispose(){disposed=true;document.removeEventListener('msp:component-snapshot-updated',onSnapshot);input.value='';if(!working)void discard().catch(()=>{});},
 };
}
