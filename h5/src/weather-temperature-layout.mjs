import {dashboardNumericGlyphLayout} from './dashboard-targeted-fonts.mjs';
// Coordinates are computed in panel pixels and mapped to the 800-wide SVG.
const SIZE=80, SPACING=-16/3, MAX_WIDTH=140, GAP=5, DIGIT_GAP=3, SCALE=3, START=225;
export function weatherTemperatureLayout(value,measure){
 const text=String(value),count=Array.from(text).length;
 if(measure){
  const metrics=measure(text),advance=Number.isFinite(metrics?.width)?metrics.width:count*SIZE*.65;
  const inkRight=Number.isFinite(metrics?.actualBoundingBoxRight)?metrics.actualBoundingBoxRight:advance;
  const natural=Math.max(1,advance+SPACING*Math.max(0,count-1),inkRight+SPACING*Math.max(0,count-1));
  const width=Math.min(MAX_WIDTH,natural);
  const layout=dashboardNumericGlyphLayout(text,SIZE,DIGIT_GAP);
  return {unitX:START+Math.ceil(width+GAP)*SCALE,glyphXs:layout.positions.map(position=>START+position*SCALE),textLength:natural>MAX_WIDTH?MAX_WIDTH*SCALE:null};
 }
 const layout=dashboardNumericGlyphLayout(text,SIZE,DIGIT_GAP);
 const natural=layout.width;
 const width=Math.min(MAX_WIDTH,natural);
 const scale=natural>MAX_WIDTH?MAX_WIDTH/natural:1;
 return {unitX:START+Math.ceil(width+GAP)*SCALE,glyphXs:layout.positions.map(position=>START+position*scale*SCALE),textLength:natural>MAX_WIDTH?MAX_WIDTH*SCALE:null};
}
