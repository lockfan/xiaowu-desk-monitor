export function recoverDisplayOperation(pending, snapshot) {
  if (!pending || pending.op !== 'show') return null;
  if (snapshot.state === 5 && snapshot.op === 3 && snapshot.id === pending.id) {
    return {pending: true, message: `已重连：设备仍在刷新“${pending.name}”，请等待设备状态确认。`};
  }
  if (snapshot.applied === pending.id) {
    if (snapshot.appliedResult === 1) {
      if (snapshot.state === 3 && snapshot.op === 3 && snapshot.id === pending.id &&
          (pending.previousApplied !== pending.id || pending.previousAppliedResult !== 1)) {
        return {pending: false, message: `已重连：设备已确认“${pending.name}”刷新完成。`};
      }
      return {pending: false, message: `已重连：设备保留着“${pending.name}”的成功记录，但当前协议无法确认它是否来自这次点击。`};
    }
    if (pending.previousApplied === pending.id && pending.previousAppliedResult === snapshot.appliedResult) {
      return {pending: false, message: `已重连：设备保留着“${pending.name}”的既有未确认记录，无法判断这次点击是否已开始。`};
    }
    return {pending: false, message: `已重连：设备记录了“${pending.name}”刷新尝试，但未确认刷新完成；请检查屏幕。`};
  }
  return {pending: false, message: `已重连：设备没有“${pending.name}”的刷新记录，屏幕未确认更新。`};
}
