// Home identifies a picture only after the device reports display success.
export function displaySummary(snapshot) {
  if (!snapshot) return {id: 0, name: '', status: 'offline', label: '连接后读取当前图片记录'};
  if (snapshot.op === 3 && snapshot.state === 5) {
    return {id: 0, name: '', status: 'updating', label: '正在刷新；完成前无法确认当前图片'};
  }
  if (snapshot.appliedResult === 2 || snapshot.op === 3 && snapshot.state === 4) {
    return {id: 0, name: '', status: 'unverified', label: '刷新结果未确认，无法确定屏幕当前图片'};
  }
  const id = snapshot.appliedResult === 1 && snapshot.applied ? snapshot.applied : snapshot.displayed || 0;
  const item = snapshot.items.find(item => item.id === id);
  if (!id) return {id: 0, name: '', status: 'unknown', label: '设备尚无可确认的已显示图片记录'};
  return {id, name: item?.name ?? '图片名称不可用',
    status: 'confirmed', label: '设备已确认刷屏成功'};
}
