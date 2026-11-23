export type DisplayProfileId = 'epd037-e6' | 'gdey075t7-gray4';

export interface DisplayProfile {
  id: DisplayProfileId;
  name: string;
  width: number;
  height: number;
  frameBytes: number;
  aspectRatio: number;
  format: 'six-color-4bpp' | 'gray4-2bpp-msb';
  paletteName: string;
}

export const DISPLAY_PROFILES: Record<DisplayProfileId, DisplayProfile> = {
  'epd037-e6': {
    id: 'epd037-e6', name: '3.7 英寸 E6 六色屏', width: 720, height: 480,
    frameBytes: 172800, aspectRatio: 3 / 2, format: 'six-color-4bpp', paletteName: '六色',
  },
  'gdey075t7-gray4': {
    id: 'gdey075t7-gray4', name: '7.5 英寸 GDEY075T7 黑白四灰屏', width: 800, height: 480,
    frameBytes: 96000, aspectRatio: 5 / 3, format: 'gray4-2bpp-msb', paletteName: '黑白四阶灰度',
  },
};

export function getDisplayProfile(id: DisplayProfileId | null | undefined): DisplayProfile | null {
  return id ? DISPLAY_PROFILES[id] ?? null : null;
}
