import type {DisplayProfile} from './display-profile';
import {DISPLAY_PROFILES} from './display-profile';
import type {DashboardTextMasks} from './dashboard-text';

// Legacy constants remain for the E6 device-preview decoder.
export const PANEL_WIDTH = DISPLAY_PROFILES['epd037-e6'].width;
export const PANEL_HEIGHT = DISPLAY_PROFILES['epd037-e6'].height;
export const IMAGE_BYTES = DISPLAY_PROFILES['epd037-e6'].frameBytes;
export const IMAGE_CHUNK_BYTES = 400;

interface PaletteColor {code: number; r: number; g: number; b: number}
export function prepareDashboardFrame(crop: CanvasImageSource, canvas: HTMLCanvasElement, profile: DisplayProfile,
                                      masks: DashboardTextMasks, dividerCoverage?: Uint8Array) {
  return prepareDisplayFrame(crop, canvas, profile, false, 'dashboard', masks, dividerCoverage);
}

const SIX_COLOR_PALETTE: PaletteColor[] = [
  {code: 0x0, r: 0, g: 0, b: 0},
  {code: 0x1, r: 255, g: 255, b: 255},
  {code: 0x2, r: 255, g: 255, b: 0},
  {code: 0x3, r: 255, g: 0, b: 0},
  {code: 0x5, r: 0, g: 0, b: 255},
  {code: 0x6, r: 0, g: 255, b: 0},
];

export async function prepareDisplayFrame(
  crop: CanvasImageSource,
  canvas: HTMLCanvasElement,
  profile: DisplayProfile,
  dither: boolean,
  intent: 'photo' | 'dashboard' = 'photo',
  textMasks?: DashboardTextMasks,
  dividerCoverage?: Uint8Array,
  photoContrastStrength = 0,
): Promise<Uint8Array> {
  canvas.width = profile.width;
  canvas.height = profile.height;
  const context = canvas.getContext('2d', {willReadFrequently: true});
  if (!context) throw new Error('浏览器无法创建图片处理画布');
  const pixels = profile.width * profile.height;
  const {monochromeText} = textMasks ?? {};
  if ([monochromeText, dividerCoverage].some(mask => mask && mask.length !== pixels)) {
    throw new Error('布局遮罩尺寸无效，未生成屏幕图片。');
  }
  // CropperJS returns transparent pixels outside a PNG's opaque content. Composite on white.
  context.fillStyle = '#fff';
  context.fillRect(0, 0, profile.width, profile.height);
  if (intent === 'dashboard') context.imageSmoothingEnabled = false;
  context.drawImage(crop, 0, 0, profile.width, profile.height);
  const source = context.getImageData(0, 0, profile.width, profile.height).data;
  const preview = context.createImageData(profile.width, profile.height);

  if (profile.id === 'epd037-e6') {
    const frame = new Uint8Array(profile.frameBytes);
    let currentError = new Float32Array((profile.width + 2) * 3);
    let nextError = new Float32Array((profile.width + 2) * 3);
    for (let y = 0; y < profile.height; y++) {
      for (let x = 0; x < profile.width; x++) {
        const pixel = y * profile.width + x;
        const sourceOffset = pixel * 4;
        const errorOffset = (x + 1) * 3;
        const r = clamp(source[sourceOffset] + (dither ? currentError[errorOffset] : 0));
        const g = clamp(source[sourceOffset + 1] + (dither ? currentError[errorOffset + 1] : 0));
        const b = clamp(source[sourceOffset + 2] + (dither ? currentError[errorOffset + 2] : 0));
        const color = nearestColor(r, g, b);
        const packedOffset = pixel >> 1;
        if ((x & 1) === 0) frame[packedOffset] = color.code << 4;
        else frame[packedOffset] |= color.code;
        preview.data[sourceOffset] = color.r;
        preview.data[sourceOffset + 1] = color.g;
        preview.data[sourceOffset + 2] = color.b;
        preview.data[sourceOffset + 3] = 255;
        if (dither) {
          const er = r - color.r, eg = g - color.g, eb = b - color.b;
          diffuse(currentError, errorOffset + 3, er, eg, eb, 7 / 16);
          diffuse(nextError, x * 3, er, eg, eb, 3 / 16);
          diffuse(nextError, (x + 1) * 3, er, eg, eb, 5 / 16);
          diffuse(nextError, (x + 2) * 3, er, eg, eb, 1 / 16);
        }
      }
      [currentError, nextError] = [nextError, currentError];
      nextError.fill(0);
    }
    context.putImageData(preview, 0, 0);
    return frame;
  }

  // GDEY075T7 Gray4 source frame: 4 pixels per byte, MSB first. The device
  // expands this compact source into the UC8179's two 48,000-byte RAM planes.
  const frame = new Uint8Array(profile.frameBytes);
  let currentError = new Float32Array(profile.width + 2);
  let nextError = new Float32Array(profile.width + 2);
  const contrastStrength = intent === 'photo' && profile.id === 'gdey075t7-gray4'
    ? clamp(Number.isFinite(photoContrastStrength) ? photoContrastStrength : 0) / 100
    : 0;
  const contrastRange = contrastStrength > 0 ? photoContrastRange(source) : null;
  for (let y = 0; y < profile.height; y++) {
    for (let x = 0; x < profile.width; x++) {
      const pixel = y * profile.width + x;
      const sourceOffset = pixel * 4;
      const errorOffset = x + 1;
      const sourceLuminance = 0.299 * source[sourceOffset] + 0.587 * source[sourceOffset + 1] + 0.114 * source[sourceOffset + 2];
      const stretchedLuminance = contrastRange
        ? clamp((sourceLuminance - contrastRange.black) * 255 / (contrastRange.white - contrastRange.black))
        : sourceLuminance;
      const luminance = clamp(sourceLuminance + (stretchedLuminance - sourceLuminance) * contrastStrength +
        (dither ? currentError[errorOffset] : 0));
      const textPixel = monochromeText?.[pixel];
      const level = intent === 'photo' || dividerCoverage?.[pixel]
        ? Math.max(0, Math.min(3, Math.round(luminance / 85)))
        : luminance < (textPixel ? 170 : 128) ? 0 : 3;
      const gray = level * 85;
      const packedOffset = pixel >> 2;
      frame[packedOffset] |= level << (6 - ((pixel & 3) * 2));
      preview.data[sourceOffset] = gray;
      preview.data[sourceOffset + 1] = gray;
      preview.data[sourceOffset + 2] = gray;
      preview.data[sourceOffset + 3] = 255;
      if (dither) {
        const error = luminance - gray;
        currentError[x + 2] += error * 7 / 16;
        nextError[x] += error * 3 / 16;
        nextError[x + 1] += error * 5 / 16;
        nextError[x + 2] += error / 16;
      }
    }
    [currentError, nextError] = [nextError, currentError];
    nextError.fill(0);
  }
  context.putImageData(preview, 0, 0);
  return frame;
}

/** Photo-only Gray4 conversion. Contrast is a 0..100 blend over a robust histogram stretch. */
export function preparePhotoDisplayFrame(
  crop: CanvasImageSource,
  canvas: HTMLCanvasElement,
  profile: DisplayProfile,
  dither: boolean,
  contrastStrength = 0,
) {
  return prepareDisplayFrame(crop, canvas, profile, dither, 'photo', undefined, undefined, contrastStrength);
}

function photoContrastRange(data: Uint8ClampedArray) {
  const histogram = new Uint32Array(256);
  const pixels = data.length >> 2;
  for (let offset = 0; offset < data.length; offset += 4) {
    const luminance = Math.round(0.299 * data[offset] + 0.587 * data[offset + 1] + 0.114 * data[offset + 2]);
    histogram[luminance]++;
  }
  const lowRank = Math.floor((pixels - 1) * 0.02);
  const highRank = Math.ceil((pixels - 1) * 0.98);
  let cumulative = 0, black = 0, white = 255, foundBlack = false;
  for (let level = 0; level < histogram.length; level++) {
    cumulative += histogram[level];
    if (!foundBlack && cumulative > lowRank) { black = level; foundBlack = true; }
    if (cumulative > highRank) { white = level; break; }
  }
  return white > black ? {black, white} : null;
}

export async function prepareSixColorFrame(
  crop: CanvasImageSource,
  canvas: HTMLCanvasElement,
  dither: boolean,
): Promise<Uint8Array> {
  return prepareDisplayFrame(crop, canvas, DISPLAY_PROFILES['epd037-e6'], dither);
}

function nearestColor(r: number, g: number, b: number) {
  let best = SIX_COLOR_PALETTE[0];
  let bestDistance = Number.POSITIVE_INFINITY;
  for (const color of SIX_COLOR_PALETTE) {
    const dr = r - color.r, dg = g - color.g, db = b - color.b;
    const distance = 2 * dr * dr + 4 * dg * dg + db * db;
    if (distance < bestDistance) { bestDistance = distance; best = color; }
  }
  return best;
}

function diffuse(errors: Float32Array, offset: number, r: number, g: number, b: number, factor: number) {
  errors[offset] += r * factor;
  errors[offset + 1] += g * factor;
  errors[offset + 2] += b * factor;
}

function clamp(value: number) { return Math.max(0, Math.min(255, value)); }

export async function sha256(bytes: Uint8Array): Promise<Uint8Array> {
  const copy = new Uint8Array(bytes.length);
  copy.set(bytes);
  return new Uint8Array(await crypto.subtle.digest('SHA-256', copy.buffer));
}
