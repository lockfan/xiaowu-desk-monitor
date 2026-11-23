import {espHttpRequest} from './esp-http';

export async function decodeDevicePreview(value: unknown, id:number):Promise<string> {
  const ticket=value as {version:number;id:number;ip:string;token:string;key:string;iv:string;digest:string;width?:number;height?:number;format?:number;bytes?:number};
  if(ticket?.version!==1 || ticket.id!==id || !/^[a-f0-9]{64}$/.test(ticket.key) ||
     !/^[a-f0-9]{24}$/.test(ticket.iv) || !/^[a-f0-9]{64}$/.test(ticket.digest) ||
     typeof ticket.ip!=='string' || !/^[a-f0-9]{32}$/.test(ticket.token)) throw new Error('设备预览凭据无效');
  // Legacy firmware's preview ticket had no format fields and only stored E6 images.
  const format=ticket.format??1;
  const expected=format===1?{width:720,height:480,bytes:172800}:format===2?{width:800,height:480,bytes:96000}:null;
  const width=ticket.width??expected?.width, height=ticket.height??expected?.height, imageBytes=ticket.bytes??expected?.bytes;
  if(!expected || width!==expected.width || height!==expected.height || imageBytes!==expected.bytes)
    throw new Error('设备图片格式暂不支持预览');
  const unhex=(s:string)=>Uint8Array.from(s.match(/../g)!,v=>parseInt(v,16));
  const result=await espHttpRequest<ArrayBuffer>({ip:ticket.ip,path:'/image-preview',method:'GET',
    headers:{'X-MSP-Ticket':ticket.token},responseType:'arraybuffer',timeoutMs:12000,
    signal:AbortSignal.timeout(12000),browserProxy:{path:'/device-preview',method:'POST',headers:{'Content-Type':'application/json','X-MSP-Preview':'1'},
      body:JSON.stringify({ip:ticket.ip,token:ticket.token,bytes:imageBytes})}});
  if(result.status<200||result.status>=300) throw new Error('Wi-Fi 图片读取失败，请确认底座与网页服务器处于同一网络');
  const ciphertext=result.data;
  if(ciphertext.byteLength!==imageBytes+16) throw new Error('设备预览长度无效');
  const key=await crypto.subtle.importKey('raw',unhex(ticket.key),'AES-GCM',false,['decrypt']);
  const raw=await crypto.subtle.decrypt({name:'AES-GCM',iv:unhex(ticket.iv)},key,ciphertext);
  const digest=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',raw)),b=>b.toString(16).padStart(2,'0')).join('');
  if(digest!==ticket.digest) throw new Error('设备预览校验失败');
  const canvas=document.createElement('canvas');canvas.width=width!;canvas.height=height!;
  const context=canvas.getContext('2d');if(!context) throw new Error('无法绘制设备图片');
  const image=context.createImageData(width!,height!), bytes=new Uint8Array(raw);
  const palette:Record<number,number[]>={0:[0,0,0],1:[255,255,255],2:[255,255,0],3:[255,0,0],5:[0,0,255],6:[0,255,0]};
  for(let n=0;n<width!*height!;n++) {
    if(format===1) {
      const code=n%2?bytes[n>>1]&15:bytes[n>>1]>>4,color=palette[code];
      if(!color) throw new Error('设备图片像素格式无效');
      image.data.set([...color,255],n*4);
    } else {
      const level=(bytes[n>>2]>>(6-((n&3)*2)))&3, gray=level*85;
      image.data.set([gray,gray,gray,255],n*4);
    }
  }
  context.putImageData(image,0,0);return canvas.toDataURL('image/png');
}
