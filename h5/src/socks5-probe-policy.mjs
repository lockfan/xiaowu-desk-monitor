export function socks5SaveAllowed({enabled, probing, currentRevision, probedRevision}) {
  return !enabled || (!probing && currentRevision === probedRevision);
}
