import { defineConfig } from 'vite';
import { patchSecurity2Browser } from './security2-browser-patch.mjs';

// esp-ble-prov bundles protobufjs's optional Node module probe. Browsers
// cannot require buffer/long; return the same null fallback without eval.
const nodeModuleProbe = 'eval("quire".replace(/^/,"re"))(moduleName)';

export default defineConfig({
  build: { rollupOptions: { input: { main: 'index.html', simple: 'simple.html' } } },
  plugins: [{
    name: 'esp-ble-prov-browser-csp',
    enforce: 'pre',
    transform(code, id) {
      if (!id.replaceAll('\\', '/').endsWith('/esp-ble-prov/dist/index.esm.js')) return;
      if (code.split(nodeModuleProbe).length !== 2) {
        throw new Error('esp-ble-prov optional module probe changed; review browser CSP adaptation');
      }
      return { code: patchSecurity2Browser(code.replace(nodeModuleProbe, 'null')), map: null };
    },
  }],
});


