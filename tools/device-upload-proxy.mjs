import {request as httpRequest} from 'node:http';

const SUPPORTED_IMAGE_BYTES=new Set([172800,96000]);
let nextRequestId=0;

function log(logger,id,message) {
  logger?.info?.(`[device-upload #${id}] ${message}`);
}

export function uploadTarget(ip) {
  if(typeof ip!=='string' || !/^(?:\d{1,3}\.){3}\d{1,3}$/.test(ip)) throw new Error('Invalid device IP');
  const parts=ip.split('.'), octets=parts.map(Number);
  if(octets.some((value,index)=>value>255 || String(value)!==parts[index]) ||
     !(octets[0]===10 || octets[0]===192&&octets[1]===168 || octets[0]===172&&octets[1]>=16&&octets[1]<=31))
    throw new Error('Private IPv4 required');
  return {host:ip,port:80,path:'/image-upload'};
}

export function proxyDeviceUpload(request,response,{logger=console}={}) {
  const id=++nextRequestId, started=Date.now();
  const imageBytes=Number(request.headers['content-length']);
  const reject=(status,reason,body)=>{
    log(logger,id,`rejected status=${status} reason=${reason}`);
    response.writeHead(status).end(body);
  };
  const metadataFailure = request.method!=='POST' ? 'method' :
    request.headers['x-msp-upload']!=='1' ? 'upload-header' :
    request.headers['sec-fetch-site']==='cross-site' ? 'cross-site' :
    request.headers['content-type']!=='application/octet-stream' ? 'content-type' :
    !SUPPORTED_IMAGE_BYTES.has(imageBytes) ? 'content-length-value' :
    request.headers['content-length']!==String(imageBytes) ? 'content-length-format' : '';
  if(metadataFailure) {
    reject(403,`request-metadata:${metadataFailure}`,`Invalid upload request: ${metadataFailure}`); return;
  }
  const host=request.headers.host, origin=request.headers.origin;
  try {
    if(!host || !origin || new URL(origin).origin!==new URL(`${new URL(origin).protocol}//${host}`).origin) throw new Error('Same-origin upload required');
  } catch {reject(403,'origin-check','Same-origin upload required');return;}
  const ip=request.headers['x-msp-device-ip'], ticket=request.headers['x-msp-ticket'];
  if(typeof ticket!=='string' || !/^[a-f0-9]{32}$/.test(ticket)) {reject(400,'ticket-format','Invalid upload ticket');return;}
  let target;
  try {target=uploadTarget(ip);} catch {reject(400,'device-address','Invalid device address');return;}


  const upstream=httpRequest({...target,method:'POST',headers:{'Content-Type':'application/octet-stream',
    'Content-Length':String(imageBytes),'X-MSP-Ticket':ticket}},result=>{
    const chunks=[];let length=0;
    result.on('data',chunk=>{length+=chunk.length;if(length>512) {const error=new Error('Oversized device response');error.code='RESPONSE_TOO_LARGE';upstream.destroy(error);return;}chunks.push(chunk);});
    result.on('end',()=>{
      if(response.destroyed) return;
      log(logger,id,`device_response status=${result.statusCode??502} bytes=${imageBytes} duration_ms=${Date.now()-started}`);
      response.writeHead(result.statusCode??502,{'Content-Type':result.headers['content-type']??'text/plain; charset=utf-8',
        'Cache-Control':'no-store'});
      response.end(Buffer.concat(chunks));
    });
  });
  upstream.setTimeout(90000,()=>{const error=new Error('Device upload timeout');error.code='ETIMEDOUT';upstream.destroy(error);});
  upstream.on('error',error=>{
    log(logger,id,`device_error code=${error.code??'UNKNOWN'} duration_ms=${Date.now()-started}`);
    if(!response.headersSent && !response.destroyed) response.writeHead(502).end('Device upload unavailable');
  });
  request.on('aborted',()=>{log(logger,id,`browser_aborted duration_ms=${Date.now()-started}`);upstream.destroy(new Error('Browser upload aborted'));});
  request.on('error',error=>{log(logger,id,`browser_error code=${error.code??'UNKNOWN'} duration_ms=${Date.now()-started}`);upstream.destroy(error);});
  request.pipe(upstream);
}
