export const DASHBOARD_PRESETS = Object.freeze([
  {kind:'weather', title:'天气', w:1, h:3, dataReady:false, firmwareCapability:'dashboard-widget-weather-v1'},
  {kind:'clock', title:'时间日期', w:1, h:2, dataReady:true, firmwareCapability:'dashboard-widget-clock-v1', maxInstances:1},
  {kind:'lunar_almanac', title:'农历黄历', w:1, h:2, dataReady:false},
  {kind:'agenda_today', title:'今日待办', w:1, h:2, dataReady:false, firmwareCapability:'agenda-today-v1', maxInstances:1},
  {kind:'countdown_anniversary', title:'倒计时 / 纪念日', w:1, h:2, dataReady:true, firmwareCapability:'dashboard-widget-countdown-anniversary-v1', maxInstances:18},
  {kind:'calendar', title:'日历', w:1, h:3, dataReady:true, firmwareCapability:'dashboard-widget-calendar-v1'},
  {kind:'bambu', title:'Bambu 打印机', w:1, h:2, dataReady:false, firmwareCapability:'dashboard-widget-bambu-v1', maxInstances:9},
  {kind:'ai_usage', title:'AI 使用量', w:1, h:2, dataReady:false, firmwareCapability:'ai-gpt-v1', maxInstances:9},
  {kind:'gmail_unread', title:'Gmail 未读数', w:1, h:1, dataReady:false, firmwareCapability:'gmail-v1', maxInstances:1},
  {kind:'daily_quote', title:'一言（每日一句）', w:2, h:1, dataReady:true, firmwareCapability:'quote-v1', maxInstances:1},
]);

// Snapshot transport and live device rendering are separately gated by the
// running firmware's advertised capabilities.
export const DASHBOARD_FIRMWARE_COMPATIBILITY = Object.freeze([
  {from:'0.2.0', through:'0.5.21', gray4Snapshot:false, staticPresets:[], dynamicWidgets:[]},
  {from:'0.5.22', through:'0.5.45', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.46', through:'0.5.46', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.47', through:'0.5.47', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.48', through:'0.5.48', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.49', through:'0.5.49', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.50', through:'0.5.50', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.51', through:'0.5.51', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},

  {from:'0.5.52', through:'0.5.52', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.53', through:'0.5.53', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.54', through:'0.5.56', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.57', through:'0.5.80', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.81', through:'0.5.86', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.87', through:'0.5.87', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.88', through:'0.5.88', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.89', through:'0.5.89', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.90', through:'0.5.90', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.91', through:'0.5.91', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.92', through:'0.5.92', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.93', through:'0.5.93', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.94', through:'0.5.94', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.95', through:'0.5.95', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.96', through:'0.5.96', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.97', through:'0.5.97', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.98', through:'0.5.98', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.99', through:'0.5.99', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.100', through:'0.5.100', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.101', through:'0.5.112', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.113', through:'0.5.113', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.114', through:'0.5.115', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.116', through:'0.5.116', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.117', through:'0.5.117', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.118', through:'0.5.119', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.120', through:'0.5.131', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:[]},
  {from:'0.5.132', through:'0.5.237', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:['weather','clock','lunar_almanac','agenda_today','countdown_anniversary','calendar','bambu','ai_usage','gmail_unread','daily_quote']},
  {from:'0.5.238', through:'0.5.351', gray4Snapshot:true,
    staticPresets:['clock','calendar','weather'], dynamicWidgets:['weather','clock','lunar_almanac','agenda_today','countdown_anniversary','calendar','bambu','ai_usage','gmail_unread','daily_quote']},

]);

function compareVersion(a,b) {
  const left=String(a).split('.').map(Number),right=String(b).split('.').map(Number);
  for(let i=0;i<3;i++)if((left[i]??0)!==(right[i]??0))return (left[i]??0)-(right[i]??0);
  return 0;
}

export function dashboardFirmwareCompatibility(version, capabilities, presetKind) {
  if(!version)return {mapped:false,snapshot:false,dynamic:false,message:'连接并认证底座后读取固件版本'};
  const row=DASHBOARD_FIRMWARE_COMPATIBILITY.find(item=>compareVersion(version,item.from)>=0&&compareVersion(version,item.through)<=0);
  if(!row)return {mapped:false,snapshot:false,dynamic:false,message:`固件 ${version} 尚未录入兼容映射`};
  const caps=new Set(Array.isArray(capabilities)?capabilities:[]);
  const preset=DASHBOARD_PRESETS.find(item=>item.kind===presetKind);
  const hasSnapshotPipeline=!!preset&&row.gray4Snapshot&&row.staticPresets.includes(presetKind)&&caps.has('image-wifi-upload')&&
    (caps.has('display-profile-gdey075t7-gray4')||caps.has('gdey075t7-gray4')||caps.has('gdey-gray4'))&&
    (caps.has('image-gray4-2bpp-msb')||caps.has('gray4-2bpp-msb')||caps.has('gray4-msb2'));
  const clockConfig=!!preset&&presetKind==='clock'&&(caps.has('clock-v1')||caps.has('clock'));
  const bambuMaxPrinters=(caps.has('bambu9-v1')||caps.has('bambu9'))?9:caps.has('bambu2-v1')?2:0;
  const bambuConfig=!!preset&&presetKind==='bambu'&&bambuMaxPrinters>0;
  const countdownConfig=!!preset&&presetKind==='countdown_anniversary'&&caps.has('countdown-v1');
  const quoteConfig=!!preset&&presetKind==='daily_quote'&&caps.has('quote-v1');
  const agendaConfig=!!preset&&presetKind==='agenda_today'&&caps.has('agenda-v1');
  const gmailConfig=!!preset&&presetKind==='gmail_unread'&&caps.has('gmail-v1');
  const agendaDirect=agendaConfig&&caps.has('ag-net-v1');
  const agendaTodoist=agendaDirect;
  const agendaDida=agendaDirect;
  const dynamic=!!preset&&row.dynamicWidgets.includes(presetKind)&&caps.has('dash-v1')&&(caps.has('layout-v1')||caps.has('cfg-v1'));
  const snapshot=hasSnapshotPipeline;
  const message=presetKind==='lunar_almanac'
    ? '中国黄历结合农历、节气和传统择日习俗，提供每日宜忌与时辰参考。'
    : presetKind==='daily_quote'
    ? quoteConfig
      ? '固件 '+version+'：语录库存于 Flash，ESP 离线选句并回读快照；动态屏幕运行未接入，可从布局页发送当前静态预览'
      : '固件 '+version+'：不支持固件内语录存储和离线选句；屏幕显示未实现'
    : presetKind==='ai_usage'
    ? (caps.has('ai-v3') ? `固件 ${version}：支持 GPT 与 Claude 授权、保存和设备用量回读` : caps.has('ai-v2') ? `固件 ${version}：支持 GPT 与 Claude 临时授权预览；Claude 暂不保存，动态屏幕运行未接入` : caps.has('ai-gpt-v1') ? `固件 ${version}：支持 GPT 账号预览、保存和用量回读；动态屏幕运行未接入` : `固件 ${version}：尚不支持 GPT 账号配置`)
    : presetKind==='bambu'
    ? bambuConfig
      ? `固件 ${version}：支持最多 ${bambuMaxPrinters} 台打印机 LAN 配置；动态屏幕组件仍未接入`
      : `固件 ${version}：不支持打印机 LAN 配置保存；动态屏幕组件仍未接入`
    : presetKind==='countdown_anniversary'
      ? countdownConfig
        ? `固件 ${version}：支持最多 18 个倒计时实例的保存与数据回读；动态屏幕运行未接入`
        : `固件 ${version}：不支持倒计时设置保存和设备端计算`
    : snapshot
    ? clockConfig
      ? `固件 ${version}：支持时间日期配置保存和四灰静态快照；不支持底座动态组件运行`
      : `固件 ${version}：支持四灰静态快照上传；不支持底座动态组件运行`
    : presetKind==='agenda_today'
    ? agendaConfig
      ? agendaTodoist
        ? agendaDida
          ? `固件 ${version}：支持 Todoist OAuth、滴答清单 MCP 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入`
          : `固件 ${version}：支持 Todoist OAuth 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入`
        : `固件 ${version}：支持手动事项设备存储与当天快照回读；Todoist 授权暂不支持`
      : `固件 ${version}：今日待办预览可用；手动事项设备存储和当天快照读取尚未接入`
    : presetKind==='gmail_unread'
    ? gmailConfig
      ? `固件 ${version}：支持一个 Gmail 只读账户；ESP 定时拉取收件箱未读数并回读缓存，不自动刷新屏幕`
      : `固件 ${version}：不支持 Gmail 授权和未读数读取`
    : `固件 ${version}：不支持 GDEY075T7 四灰静态快照上传；不支持底座动态组件运行`;
  const dynamicStatus='设备端动态绘制已接入：每天按本地日期做黑白初始化，之后每分钟按字段局刷（GDEY075T7）';
  const statusMessage=dynamic&&presetKind!=='lunar_almanac'
    ? `${message.replace(/(?:；|，)?(?:动态屏幕运行未接入|动态屏幕组件仍未接入|动态屏幕绘制尚未接入|动态屏幕运行尚未接入|不支持底座动态组件运行|不自动刷新屏幕)/g,'').replace(/；{2,}/g,'；')}；${dynamicStatus}`
    : message;
  return {mapped:true,snapshot,dynamic,bambuConfig,bambuMaxPrinters,countdownConfig,quoteConfig,agendaConfig,agendaDirect,agendaTodoist,agendaDida,gmailConfig,message:statusMessage};
}
