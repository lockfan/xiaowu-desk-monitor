import {createSocket} from 'node:dgram';

export function privateIpv4(value) {
  if (typeof value !== 'string' || !/^(?:\d{1,3}\.){3}\d{1,3}$/.test(value)) return false;
  const parts=value.split('.'), n=parts.map(Number);
  return parts.every((part,i)=>n[i]<=255&&String(n[i])===part) &&
    (n[0]===10 || n[0]===192&&n[1]===168 || n[0]===172&&n[1]>=16&&n[1]<=31);
}

export function routeAddress(deviceIp) {
  if (!privateIpv4(deviceIp)) return Promise.reject(new Error('invalid-device-ip'));
  return new Promise((resolve,reject)=>{
    const socket=createSocket('udp4');
    let settled=false;
    const finish=(error,address)=>{
      if(settled)return;
      settled=true;
      socket.close();
      if(error)reject(error);else resolve(address);
    };
    socket.once('error',error=>finish(error));
    socket.connect(9,deviceIp,()=>{
      const address=socket.address().address;
      if(!privateIpv4(address))return finish(new Error('no-lan-route'));
      finish(null,address);
    });
  });
}
