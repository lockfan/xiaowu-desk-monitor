// Legacy provider helper retained for isolated tests and offline experiments.
// Product code must use the ESP relay via esp-http.ts; never put credentials here.
export function normalizeHost(value) {
 const host=value.trim().replace(/^https:\/\//,'').replace(/\/$/,'');
 if(!/^[a-z0-9-]+(?:\.[a-z0-9-]+)*\.qweatherapi\.com$/i.test(host))throw new Error('请输入控制台中的 API Host，例如 xxx.qweatherapi.com；不要填写路径。');
 return host;
}
export async function lookupCity({host,credential,auth='key',location,range='',language='zh',signal}) {
 host=normalizeHost(host);
 if(!credential.trim())throw new Error('请先填写和风 API Key 或 JWT。');
 const url=new URL(`https://${host}/geo/v2/city/lookup`);
 url.search=new URLSearchParams({location,lang:language,number:'10',...(range?{range}: {})}).toString();
 const response=await fetch(url,{headers:auth==='jwt'?{Authorization:`Bearer ${credential.trim()}`}:{'X-QW-Api-Key':credential.trim()},signal,credentials:'omit',redirect:'error',referrerPolicy:'no-referrer'});
 if(!response.ok)throw new Error(`和风请求失败（HTTP ${response.status}）。请检查凭据、Host 和接口权限。`);
 const data=await response.json();
 if(data.code==='404')return [];
 if(data.code!=='200')throw new Error(`和风返回错误 ${String(data.code??'未知')}，请检查权限和额度。`);
 return (Array.isArray(data.location)?data.location:[]).filter(v=>typeof v.name==='string'&&v.name.length<=80&&v.lat!=null&&v.lon!=null&&v.lat!==''&&v.lon!==''&&Number.isFinite(Number(v.lat))&&Math.abs(Number(v.lat))<=90&&Number.isFinite(Number(v.lon))&&Math.abs(Number(v.lon))<=180).slice(0,10);
}
const MAINLAND_ADM1=new Set([
 '北京市','北京','天津市','天津','河北省','河北','山西省','山西','内蒙古自治区','内蒙古','辽宁省','辽宁','吉林省','吉林','黑龙江省','黑龙江',
 '上海市','上海','江苏省','江苏','浙江省','浙江','安徽省','安徽','福建省','福建','江西省','江西','山东省','山东','河南省','河南','湖北省','湖北','湖南省','湖南','广东省','广东',
 '广西壮族自治区','广西','海南省','海南','重庆市','重庆','四川省','四川','贵州省','贵州','云南省','云南','西藏自治区','西藏','陕西省','陕西','甘肃省','甘肃','青海省','青海',
 '宁夏回族自治区','宁夏','新疆维吾尔自治区','新疆',
 'Beijing','Tianjin','Hebei','Shanxi','Inner Mongolia','Liaoning','Jilin','Heilongjiang','Shanghai','Jiangsu','Zhejiang','Anhui','Fujian','Jiangxi','Shandong','Henan','Hubei','Hunan',
 'Guangdong','Guangxi','Guangxi Zhuang Autonomous Region','Hainan','Chongqing','Sichuan','Guizhou','Yunnan','Tibet','Tibet Autonomous Region','Shaanxi','Gansu','Qinghai','Ningxia','Ningxia Hui Autonomous Region','Xinjiang','Xinjiang Uyghur Autonomous Region','Inner Mongolia Autonomous Region'
].map(value=>value.toLocaleLowerCase()));
const OUTSIDE_MAINLAND_ADM1=new Set(['台湾','台湾省','香港','香港特别行政区','澳门','澳门特别行政区','taiwan','hong kong','macao','macau'].map(value=>value.toLocaleLowerCase()));

// QWeather provides country and first-level administrative area for each GeoAPI result.
// Use both so Taiwan, Hong Kong and Macao are never mistaken for mainland China.
export function coordinateSystemForLocation(location) {
 const country=String(location?.country??'').trim().toLocaleLowerCase();
 const adm1=String(location?.adm1??'').trim().toLocaleLowerCase();
 if(!['中国','china'].includes(country))return 'WGS84';
 if(MAINLAND_ADM1.has(adm1))return 'GCJ02';
 if(OUTSIDE_MAINLAND_ADM1.has(adm1))return 'WGS84';
 return undefined;
}

// Browser geolocation is WGS84. Apply only after GeoAPI identifies a mainland-China location.
export function mainlandCoordinates(latitude,longitude) {
 const x=longitude-105,y=latitude-35,pi=Math.PI;
 let a=-100+2*x+3*y+.2*y*y+.1*x*y+.2*Math.sqrt(Math.abs(x));
 a+=(20*Math.sin(6*x*pi)+20*Math.sin(2*x*pi))*2/3;
 a+=(20*Math.sin(y*pi)+40*Math.sin(y/3*pi))*2/3;
 a+=(160*Math.sin(y/12*pi)+320*Math.sin(y*pi/30))*2/3;
 let b=300+x+2*y+.1*x*x+.1*x*y+.1*Math.sqrt(Math.abs(x));
 b+=(20*Math.sin(6*x*pi)+20*Math.sin(2*x*pi))*2/3;
 b+=(20*Math.sin(x*pi)+40*Math.sin(x/3*pi))*2/3;
 b+=(150*Math.sin(x/12*pi)+300*Math.sin(x/30*pi))*2/3;
 const rad=latitude*pi/180,magic=1-.00669342162296594323*Math.sin(rad)**2,sqrt=Math.sqrt(magic);
 return {latitude:latitude+a*180/((6378245*(1-.00669342162296594323))/(magic*sqrt)*pi),longitude:longitude+b*180/(6378245/sqrt*Math.cos(rad)*pi)};
}

// Approximate the original browser WGS84 point when migrating a legacy geo record
// that was incorrectly transformed as mainland China.
export function wgs84Coordinates(latitude,longitude) {
 let point={latitude,longitude};
 for(let i=0;i<5;i++){
  const converted=mainlandCoordinates(point.latitude,point.longitude);
  point={latitude:point.latitude+(latitude-converted.latitude),longitude:point.longitude+(longitude-converted.longitude)};
 }
 return point;
}
