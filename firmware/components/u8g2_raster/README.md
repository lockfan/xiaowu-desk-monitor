# U8g2 native raster adapter — manual demo

The adapter now has ESP-IDF component registration for the explicit manual
partial-refresh demo in firmware 0.5.121. Startup does not render or refresh the
panel. Rendering runs on the existing image_store owner; no task or timer is
added. Host validation remains available independently of ESP-IDF.

Upstream: https://github.com/olikraus/u8g2

Pinned commit: `d6c8499c5f2707cac8eccd09fd8f677d12b17977`.

`vendor/` contains unmodified files from `csrc/`, the upstream `LICENSE`, and
`tools/font/build/single_font_files/u8g2_font_6x12_tr.c`. The latter is included
only by the host and explicit device demonstrations, not by the raster adapter. Its upstream header
states that it is a public-domain terminal emulator font. It is not the final
product font. U8g2 code and fonts have separate license terms; preserve the
upstream notices when adding other fonts.

Run from the project root:

```powershell
./tools/test-u8g2-raster.ps1
node tools/render-u8g2-preview.mjs .cache/host-tests/u8g2/raster.pbm .cache/host-tests/u8g2/raster.png
```

Use an elevated `exec_command` if the Windows sandbox prevents Zig cache writes.
All compiler caches, temporary files, executables and preview files remain in
the project. No new toolchain installation is required.

The caller provides a 48,000-byte native U8g2 tile buffer and a separate
48,000-byte panel output buffer. The adapter clears the tile buffer on successful
initialization. Panel output is row-major MSB-first with one meaning black.
Neither operation allocates memory. The caller must provide independent,
valid buffers and keep the context, tile buffer and selected font alive during
drawing. A single owner must serialize access to the context and buffers.

Use U8g2 drawing calls on the initialized context. Text uses each font's native
bitmap dimensions. No scaling is added. U8g2 dimensions must remain in 16-bit
mode because this canvas exceeds 255 pixels. This first stage does not establish
ESP heap/stack costs, screen timing, physical refresh success, full component
rendering, or a partial-refresh baseline.

See `docs/dashboard-auto-refresh.md` for the resource contract and stage gates.
