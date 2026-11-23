import roadRest from './assets/screensaver-01.png';
import beGentle from './assets/screensaver-02.png';
import wearinessHome from './assets/screensaver-03.png';
import allThingsQuiet from './assets/screensaver-04.png';
import sweetDream from './assets/screensaver-05.png';
import legacyJiangnan from './assets/screensaver-jiangnan.png';

export const screensaverDefaultImages = [
  {name: '路还很长，休息也是前行', src: roadRest},
  {name: '敬每一个认真生活的你', src: beGentle},
  {name: '山水有归处，疲惫也有', src: wearinessHome},
  {name: '万物休歇，愿此间唯余安宁', src: allThingsQuiet},
  {name: '今日待办：做个好梦', src: sweetDream},
] as const;

export const screensaverDefaultImage = screensaverDefaultImages[0].src;
export const screensaverLegacyDefaultImage = legacyJiangnan;
