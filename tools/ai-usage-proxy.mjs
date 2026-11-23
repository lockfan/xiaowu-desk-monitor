import {request as httpRequest} from 'node:http';

const actions = new Set(['codex-auth','pending','commit','cancel','remove','refresh','token-test','settings','oauth-start','oauth-finish']);
export function validAiTarget(ip) {
  if (typeof ip !== 'string') return false;
  const parts=ip.split('.'), bytes=parts.map(Number);
  return parts.length===4 && parts.every((p,i)=>/^\d{1,3}$/.test(p)&&String(bytes[i])===p&&bytes[i]<=255) &&
    (bytes[0]===10 || bytes[0]===192&&bytes[1]===168 || bytes[0]===172&&bytes[1]>=16&&bytes[1]<=31);
}

// Same-origin, bounded relay to the user's LAN device. Never contacts a provider.
export async function proxyAiUsage(request,response,{httpRequestFn=httpRequest}={}) {
  const reject=(status,message)=>{if(!response.headersSent&&!response.destroyed)response.writeHead(status,{'Content-Type':'text/plain','Cache-Control':'no-store'}).end(message);};
  let sameOrigin=false;
  try{sameOrigin=new URL(request.headers.origin).origin===new URL(`http://${request.headers.host}`).origin;}catch{}
  if(request.method!=='POST')return reject(405,'POST required');
  if(!sameOrigin||request.headers['sec-fetch-site']==='cross-site'||request.headers['x-msp-ai']!=='1')return reject(403,'Same-origin device request required');
  const action=request.headers['x-msp-ai-action'],ip=request.headers['x-msp-device-ip'];
  const ticket=request.headers['x-msp-weather-token'],id=request.headers['x-msp-ai-instance-id'],pending=request.headers['x-msp-ai-pending-id'];
  const language=request.headers['x-msp-ai-language']??'default';
  if(!actions.has(action)||!validAiTarget(ip)||typeof ticket!=='string'||!/^[a-f0-9]{32}$/.test(ticket))return reject(400,'Invalid device request');
  if(!['default','zh','en'].includes(language))return reject(400,'Invalid language');
  if(['pending','commit','cancel','oauth-finish'].includes(action)){
    if(typeof pending!=='string'||!/^[a-f0-9]{32}$/.test(pending))return reject(400,'Invalid pending id');
  }else if(typeof id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(id))return reject(400,'Invalid instance id');
  if(action==='oauth-finish'&&(typeof id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(id)))return reject(400,'Invalid instance id');
  const chunks=[];let bytes=0,body;
  try{
    for await(const chunk of request){bytes+=chunk.length;if(bytes>8192){chunk.fill(0);return reject(413,'auth.json exceeds 8 KiB');}chunks.push(chunk);}
    if(action==='codex-auth'||action==='oauth-finish' ? bytes===0 : bytes!==0)return reject(400,'Invalid body size');
    if(action==='oauth-finish'&&bytes>2048)return reject(413,'Callback exceeds 2 KiB');
    body=Buffer.concat(chunks,bytes);chunks.forEach(c=>c.fill(0));
    const headers={'X-MSP-Weather-Token':ticket,'Content-Type':'application/json','Content-Length':String(bytes),'X-MSP-AI-Language':language};
    if(action==='token-test')headers['X-MSP-AI-Token-Test']='1';
    if(action==='oauth-start'||action==='oauth-finish')headers['X-MSP-AI-OAuth-Step']=action==='oauth-start'?'start':'finish';
    if(id)headers['X-MSP-AI-Instance-ID']=id;if(pending)headers['X-MSP-AI-Pending-ID']=pending;
    const deviceAction=action.startsWith('oauth-')?'oauth':action==='token-test'?'refresh':action;
    const upstream=httpRequestFn({host:ip,port:80,path:`/ai-usage/${deviceAction}`,method:action==='pending'?'GET':'POST',headers},result=>{
      let size=0;const output=[];
      result.on('data',chunk=>{size+=chunk.length;if(size>4096){upstream.destroy();reject(502,'Device response too large');}else output.push(chunk);});
      result.on('end',()=>{if(response.destroyed||response.writableEnded)return;response.writeHead(result.statusCode??502,{'Content-Type':'application/json','Cache-Control':'no-store'}).end(Buffer.concat(output));});
      result.on('error',()=>reject(502,'Device response interrupted'));
    });
    upstream.setTimeout(15000,()=>upstream.destroy(new Error('timeout')));
    upstream.on('error',()=>reject(502,'Device AI endpoint unavailable'));
    request.on('aborted',()=>upstream.destroy());
    response.on('close',()=>{if(!response.writableFinished)upstream.destroy();});
    upstream.end(body,()=>{body?.fill(0);body=undefined;});
  }catch{body?.fill(0);reject(400,'Invalid device request');}
  finally{chunks.forEach(c=>c.fill(0));}
}
