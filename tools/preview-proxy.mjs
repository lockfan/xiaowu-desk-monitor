export function previewTarget(ip, token) {
  if (typeof ip !== 'string' || !/^(?:\d{1,3}\.){3}\d{1,3}$/.test(ip) ||
      typeof token !== 'string' || !/^[a-f0-9]{32}$/.test(token)) throw new Error('Invalid preview ticket');
  const octets=ip.split('.').map(Number);
  if(octets.some((n,i)=>n>255 || String(n)!==ip.split('.')[i]) ||
     !(octets[0]===10 || octets[0]===192&&octets[1]===168 || octets[0]===172&&octets[1]>=16&&octets[1]<=31))
    throw new Error('Private IPv4 required');
  return `http://${ip}/image-preview`;
}
export async function proxyPreview(request,response) {
  // Browser-generated custom header prevents cross-origin forms from using this
  // fixed-path LAN relay. No cookies, redirects, arbitrary URLs or headers.
  if(request.method!=='POST' || request.headers['x-msp-preview']!=='1' ||
     request.headers['sec-fetch-site']==='cross-site') {response.writeHead(403).end();return;}
  try {
    let body='';
    for await(const chunk of request) {body+=chunk;if(body.length>256) throw new Error('Request too large');}
    const {ip,token,bytes}=JSON.parse(body);
    if(![172800,96000].includes(bytes)) throw new Error('Invalid image size');
    const upstream=await fetch(previewTarget(ip,token),{redirect:'error',signal:AbortSignal.timeout(10000),headers:{'X-MSP-Ticket':token}});
    const encryptedBytes=bytes+16;
    if(!upstream.ok || upstream.headers.get('content-length')!==String(encryptedBytes)) throw new Error('Preview unavailable');
    const reader=upstream.body.getReader(), output=new Uint8Array(encryptedBytes);let offset=0;
    try {
      for(;;) {const {done,value}=await reader.read();if(done)break;
        if(offset+value.length>output.length) throw new Error('Oversized frame');
        output.set(value,offset);offset+=value.length;
      }
    } finally {await reader.cancel();}
    if(offset!==encryptedBytes) throw new Error('Invalid frame');
    response.writeHead(200,{'Content-Type':'application/octet-stream','Content-Length':output.length});response.end(output);
  } catch {response.writeHead(502).end('Device preview unavailable');}
}
