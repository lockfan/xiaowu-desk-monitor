import { coordinateSystemForLocation, mainlandCoordinates } from './qweather.mjs';

export type WeatherLocation={city?:string;latitude?:number;longitude?:number;locationMode?:'geo'|'city';coordinateSystem?:'WGS84'|'GCJ02';locationSource?:string;locationId?:string;language?:'zh'|'en'};
export type WeatherCityCandidate={name:string;id:string;adm2:string;adm1:string;country:string;lat:number;lon:number};
export type WeatherCityLookup=(query:string,signal:AbortSignal)=>Promise<WeatherCityCandidate[]>;

const escape=(s:string)=>s.replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]!));
export function locationMarkup(w:WeatherLocation){const saved=!!w.city?.trim()&&Number.isFinite(w.latitude)&&Number.isFinite(w.longitude)&&!!w.coordinateSystem;return `<div id="weather-location-editor" class="weather-location-editor">
<button id="weather-locate" type="button" class="secondary">${w.city?'重新获取当前位置':'使用当前位置'}</button>
<label>城市或区县<input id="weather-search" value="${escape(w.city?.trim()??'')}" placeholder="例如：渝北区、丰都县" maxlength="80" autocomplete="off" aria-describedby="weather-location-help"></label>
<button id="weather-search-button" type="button" class="secondary">搜索城市</button>
<small id="weather-location-help" class="weather-location-help">输入完整城市或区县名称，点击“搜索城市”或按回车，再从候选中选择。定位不准或想换城市时也可以在这里搜索。</small>
<div id="weather-candidates" class="weather-candidates" aria-label="搜索结果"></div>
<small id="weather-location-status" role="status" aria-live="polite">${saved?'已载入此浏览器保存的城市设置。':w.city?'已载入城市名，请搜索并选择以确认坐标。':'使用当前位置，或输入城市后搜索。'}</small></div>`;}

export function bindLocation(root:HTMLElement,w:WeatherLocation,changed:()=>void,lookup:WeatherCityLookup){
 const el=<T extends HTMLElement>(id:string)=>root.querySelector<T>(`#${id}`)!;
 const search=el<HTMLInputElement>('weather-search'),status=el('weather-location-status'),results=el('weather-candidates');
 const locate=el<HTMLButtonElement>('weather-locate'),searchButton=el<HTMLButtonElement>('weather-search-button');
 const resetSearchButton=()=>{searchButton.disabled=false;searchButton.textContent='搜索城市';};
 let sequence=0,controller:AbortController|undefined;
 const alive=()=>root.isConnected;
 const describeError=(error:unknown)=>{
  if(!(error instanceof Error))return '城市识别失败，请重试或手动搜索城市。';
  if(error.message==='WEATHER_DEVICE_NOT_CONNECTED')return '蓝牙尚未完成设备认证，暂时无法查询天气。等待设备状态显示“已连接 · 当前浏览器是主人”后，再重新点击定位或搜索；当前坐标已保留。';
  if(error.message==='WEATHER_DEVICE_DISCONNECTED')return '城市查询期间蓝牙连接断开；当前坐标已保留，请等待设备自动重连认证后重试。';
  if(error.message==='WEATHER_GEO_TIMEOUT')return '云端城市搜索超时，请重试。';
  if(error.message==='WEATHER_GEO_FAILED')return '云端城市搜索失败，请重试。';
  if(error.message==='WEATHER_GEO_BAD_RESULT')return '云端返回的城市结果无效，请重试。';
  if(/^WEATHER_HTTP_\d+$/.test(error.message))return `云端城市搜索请求失败（${error.message.replace('WEATHER_HTTP_','HTTP ')}）；请重试。`;
  return error.message;
 };
 let confirmed=!!w.city?.trim()&&Number.isFinite(w.latitude)&&Number.isFinite(w.longitude)&&!!w.coordinateSystem;
 const paint=()=>{changed();};
 const cancel=()=>{sequence++;controller?.abort();locate.disabled=false;resetSearchButton();results.replaceChildren();};
 const request=async(query:string,id:number)=>{
  controller?.abort();controller=new AbortController();const requestController=controller;
  const timeout=setTimeout(()=>requestController.abort(),12000);
  try{return await lookup(query,requestController.signal);}
  catch(error){if(id===sequence&&alive())status.textContent=error instanceof DOMException&&error.name==='AbortError'?'城市查询超时或已取消，请重试。':error instanceof TypeError?'云端城市搜索请求失败，请检查网络后重试。':describeError(error);return null;}
  finally{clearTimeout(timeout);}
 };
 const identifyCity=async(id:number,raw:{latitude:number;longitude:number})=>{
  status.textContent='坐标已取得，正在通过云端识别城市…';
  const items=await request(`${raw.longitude.toFixed(2)},${raw.latitude.toFixed(2)}`,id);
  if(!alive()||id!==sequence)return;
  if(!items)return;
  if(items?.length){
   const item=items[0];
   const detected=coordinateSystemForLocation(item);
   if(!detected){status.textContent='已取得位置，但没有识别出城市；原城市设置已保留，可搜索城市。';return;}
   const coordinates=detected==='GCJ02'?mainlandCoordinates(raw.latitude,raw.longitude):raw;
   Object.assign(w,coordinates,{coordinateSystem:detected,locationMode:'geo',locationSource:'browser-geolocation'});
   delete w.locationId;w.city=item.name;search.value=item.name;confirmed=true;
   status.textContent=`当前位置：${item.name}`;paint();
  }
  else status.textContent='未识别出当前位置对应的城市；原城市设置已保留，可搜索城市。';
 };
 const runSearch=async()=>{
  if(searchButton.disabled)return;
  cancel();const query=search.value.trim();if(query.length<2){status.textContent='请输入至少两个字符。';return;}
  const id=sequence;searchButton.disabled=true;searchButton.textContent='正在搜索…';status.textContent='正在通过云端搜索城市…';const items=await request(query,id);if(!alive()||id!==sequence)return;resetSearchButton();if(!items)return;
  status.textContent=items.length?'请选择城市；地区和坐标系将自动识别。':'和风城市库没有找到这个名称。可试试上一级城市名（如“重庆”），或使用当前位置；选中候选后才会替换地点。';
  for(const item of items){const button=document.createElement('button');button.type='button';button.className='secondary';button.textContent=[item.name,item.adm2,item.adm1,item.country].filter(Boolean).join(' · ');
   button.onclick=()=>{cancel();const detected=coordinateSystemForLocation(item);if(!detected){confirmed=false;status.textContent='无法确认该城市的坐标系，请换一个搜索结果。';return;}w.latitude=Number(item.lat);w.longitude=Number(item.lon);w.coordinateSystem=detected;w.locationMode='city';w.locationSource='qweather';w.locationId=String(item.id??'');w.city=item.name;search.value=item.name;confirmed=true;status.textContent=`已选择${item.name}`;paint();};results.append(button);}
 };
 search.oninput=()=>{cancel();confirmed=search.value.trim()===(w.city?.trim()??'')&&Number.isFinite(w.latitude)&&Number.isFinite(w.longitude)&&!!w.coordinateSystem;status.textContent=confirmed?'':'城市文字已修改；搜索并选择候选后才会更新坐标。';};
 search.onkeydown=e=>{if(e.key==='Enter'){e.preventDefault();void runSearch();}};
 el<HTMLButtonElement>('weather-search-button').onclick=()=>void runSearch();
 const acquireLocation=async()=>{
  cancel();if(!window.isSecureContext||!navigator.geolocation){status.textContent='定位需要 HTTPS 或 localhost 及浏览器支持；可直接搜索城市。';return;}
  const id=sequence;locate.disabled=true;searchButton.disabled=true;searchButton.textContent='正在识别…';
  let permission:PermissionState='prompt';
  try{if(navigator.permissions)permission=(await navigator.permissions.query({name:'geolocation'})).state;}catch{/* Some embedded browsers omit the Permissions API. */}
  if(!alive()||id!==sequence)return;
  if(permission==='denied'){locate.disabled=false;resetSearchButton();status.textContent='定位权限已被浏览器阻止。请在地址栏的网站权限中允许定位，再点击定位；也可搜索城市。';return;}
  status.textContent=permission==='granted'?'定位已授权，正在获取当前位置…':'请允许浏览器定位，然后确认城市名。';
  navigator.geolocation.getCurrentPosition(async position=>{
   if(!alive()||id!==sequence)return;
   const raw={latitude:position.coords.latitude,longitude:position.coords.longitude};
   await identifyCity(id,raw);locate.disabled=false;resetSearchButton();
  },error=>{if(!alive()||id!==sequence)return;locate.disabled=false;resetSearchButton();status.textContent=error.code===1?'未获定位授权。请在浏览器网站权限中允许定位后重试，或搜索城市。':'定位失败或超时，请重试或搜索城市。';},{enableHighAccuracy:false,timeout:15000,maximumAge:300000});
 };
 locate.onclick=()=>void acquireLocation();
 paint();
 return {isConfirmed:()=>confirmed};
}
