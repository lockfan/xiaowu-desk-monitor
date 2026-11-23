export function parseDeviceState(bytes) {
  const state = JSON.parse(new TextDecoder('utf-8', {fatal: true}).decode(bytes));
  const wifi = state.wifi;
  const bssid = wifi?.bssid ?? '';
  const netmask = wifi?.netmask ?? '';
  const gateway = wifi?.gateway ?? '';
  const display=state.display;
  const selectedWorkModeValid = state.selectedWorkMode === undefined || state.selectedWorkMode === 'photos' || state.selectedWorkMode === 'dashboard';
  const selectedProfileValid = display?.selectedProfile === undefined || display.selectedProfile === null ||
    display.selectedProfile === 'epd037-e6' || display.selectedProfile === 'gdey075t7-gray4';
  const invalidDisplay = display !== undefined && (
    !display || typeof display.present !== 'boolean' ||
    (display.busyDetected !== undefined && typeof display.busyDetected !== 'boolean') ||
    (display.online !== undefined && typeof display.online !== 'boolean') ||
    !(display.profile === null || (typeof display.profile === 'string' && display.profile.length <= 48)) ||
    (display.checked !== undefined && typeof display.checked !== 'boolean') ||
    (display.presenceMethod !== undefined && !['unknown', 'busy-electrical-heuristic', 'assumed-online'].includes(display.presenceMethod)) ||
    !selectedProfileValid ||
    !['firmware-config', 'hardware-id', 'unknown', 'busy-line', 'busy-line-heuristic', 'assumed-online', 'uc8179-rev', 'e6-fallback'].includes(display.source) ||
    (display.probeError !== undefined && !['display-busy', 'probe-failed'].includes(display.probeError)) ||
    (display.revision !== undefined && (typeof display.revision !== 'string' || !/^[0-9A-F]{6}-[0-9A-F]{6}-0C$/i.test(display.revision)))
  );
  if (state.version !== 1 || typeof state.deviceId !== 'string' ||
      !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(state.deviceId) ||
      !Number.isSafeInteger(state.uptimeMs) || state.uptimeMs < 0 ||
      !wifi || typeof wifi.configured !== 'boolean' || typeof wifi.connected !== 'boolean' ||
      typeof wifi.ssid !== 'string' || new TextEncoder().encode(wifi.ssid).length > 32 ||
      typeof wifi.ipv4 !== 'string' || !validIPv4(wifi.ipv4) ||
      typeof bssid !== 'string' || (bssid !== '' && !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(bssid)) ||
      typeof netmask !== 'string' || (netmask !== '' && !validIPv4(netmask)) ||
      typeof gateway !== 'string' || (gateway !== '' && !validIPv4(gateway)) ||
      (wifi.rssi !== null && (!Number.isInteger(wifi.rssi) || wifi.rssi < -127 || wifi.rssi > 0)) ||
      invalidDisplay || !selectedWorkModeValid) {
    throw new Error('底座返回的网络状态无效');
  }
  // Return an explicit allowlist. Passwords and future unknown fields never enter UI state.
  const checked = display?.checked ?? false;
  const busyDetected = display?.busyDetected ?? display?.present ?? false;
  const online = display ? (display.online ?? (checked && display.present &&
    (display.presenceMethod === 'assumed-online' || busyDetected))) : false;
  return {deviceId: state.deviceId, uptimeMs: state.uptimeMs, selectedWorkMode: selectedWorkModeValid ? state.selectedWorkMode ?? null : null, display: display ? {
    checked, present: display.present, busyDetected, online, profile: display.profile,
    selectedProfile: display.selectedProfile ?? null,
    presenceMethod: display.presenceMethod ?? 'unknown',
    source: display.source, probeError: display.probeError ?? null, revision: display.revision ?? null,
  } : null, wifi: {
    configured: wifi.configured, connected: wifi.connected,
    ssid: wifi.ssid, ipv4: wifi.ipv4, rssi: wifi.rssi, bssid, netmask, gateway,
  }};
}

function validIPv4(value) {
  if (value === '') return true;
  const parts = value.split('.');
  return parts.length === 4 && parts.every(part => /^\d{1,3}$/.test(part) && Number(part) <= 255);
}
