// Preserve the byte strings hashed by ESP-IDF's C SRP implementation.
// Patch the pinned dependency at build time; do not modify node_modules or
// relax authentication. Reject dependency drift instead of applying blindly.
export function patchSecurity2Browser(source) {
  const replacements = [
    ['const innerHash = await srpH([IpBytes]);', 'const innerHash = await sha512Bytes(IpBytes);'],
    ['async function calculateM(username, salt, A, B, K)', 'async function calculateM(username, saltBytes, A, BBytes, K)'],
    ['return sha512Bytes(hNxG, hI, bigIntToBytes(salt), bigIntToBytes(A), bigIntToBytes(B), K);',
      'return sha512Bytes(hNxG, hI, saltBytes, bigIntToPaddedBytes(A, N_BYTES), BBytes, K);'],
    ['return sha512Bytes(bigIntToBytes(A), M, K);', 'return sha512Bytes(bigIntToPaddedBytes(A, N_BYTES), M, K);'],
    ['const x = await calculateX(s, this.username, this.password);', 'const x = await calculateX(saltBytes, this.username, this.password);'],
    ['this.M = await calculateM(this.username, s, this.A, B, this.K);',
      'this.M = await calculateM(this.username, saltBytes, this.A, BBytes, this.K);'],
  ];
  for (const [before, after] of replacements) {
    if (source.split(before).length !== 2) throw new Error('esp-ble-prov SRP source changed; review byte-preserving patch');
    source = source.replace(before, after);
  }
  return source;
}
