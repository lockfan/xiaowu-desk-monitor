export function parseAiUsageItem(value) {
  if(!value||typeof value!=='object'||Array.isArray(value))throw Error('AI_SNAPSHOT_INVALID');
  const window=value=>{
    if(value===null)return null;
    if(!value||typeof value!=='object'||!Number.isFinite(value.used_percent)||value.used_percent<0||value.used_percent>100||
      !(value.reset_at===null||Number.isSafeInteger(value.reset_at)&&value.reset_at>=0))throw Error('AI_WINDOW_INVALID');
    return {used_percent:value.used_percent,reset_at:value.reset_at};
  };
  if(typeof value.id!=='string'||!/^[A-Za-z0-9_-]{1,64}$/.test(value.id)||!['claude','codex'].includes(value.provider)||
    ![0,1,2].includes(value.language)||typeof value.hasData!=='boolean'||typeof value.stale!=='boolean'||
    typeof value.lastError!=='string'||value.lastError.length>48||!Number.isSafeInteger(value.fetchedAtUtc)||value.fetchedAtUtc<0)throw Error('AI_SNAPSHOT_INVALID');
  const five_hour=window(value.five_hour),seven_day=window(value.seven_day);
  if(value.hasData&&(!value.fetchedAtUtc||!five_hour&&!seven_day))throw Error('AI_SNAPSHOT_INVALID');
  // Explicit projection prevents an unexpected provider field entering the browser cache.
  return {id:value.id,provider:/** @type {'claude'|'codex'} */(value.provider),language:value.language,hasData:value.hasData,stale:value.stale,lastError:value.lastError,
    fetchedAtUtc:value.fetchedAtUtc,five_hour,seven_day};
}
