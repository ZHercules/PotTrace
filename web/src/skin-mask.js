import { analysisSize } from "./face-tracker.js";

// Separate the eyes and eyebrows so the bridge of the nose remains skin.
const oval = [10,338,297,332,284,251,389,356,454,323,361,288,397,365,379,378,400,377,
  152,148,176,149,150,136,172,58,132,93,234,127,162,21,54,103,67,109];
const features = [
  [70,63,105,66,107,55,65,52,53,46],
  [336,296,334,293,300,276,283,282,295,285],
  [33,246,161,160,159,158,157,173,133,155,154,153,145,144,163,7],
  [362,398,384,385,386,387,388,466,263,249,390,373,374,380,381,382],
  [98,2,327,326,97]
];
const lips = [61,185,40,39,37,0,267,269,270,409,291,375,321,405,314,17,84,181,91,146];

export function makeMask(points, video, previous) {
  if (points.length < 468 * 2 || !points.every(Number.isFinite)) return null;
  const { width, height } = analysisSize(video);
  const x = id => points[2 * id] * width;
  const y = id => points[2 * id + 1] * height;
  const distance = (a, b) => Math.hypot(x(a) - x(b), y(a) - y(b));
  const span = distance(33, 263);
  if (span < 15 || distance(234, 454) <= span || Math.min(distance(33, 133), distance(263, 362)) < span * 0.09) {
    return null;
  }
  const mask = previous?.width === width && previous.height === height ? previous : new OffscreenCanvas(width, height);
  const ctx = mask.getContext("2d");
  ctx.globalCompositeOperation = "source-over";
  ctx.clearRect(0,0,width,height);
  ctx.fillStyle = "white";
  ctx.globalAlpha = 1;
  ctx.lineJoin = "round";
  function path(ids) {
    ctx.moveTo(x(ids[0]),y(ids[0]));
    for (let i=1;i<ids.length;i++) ctx.lineTo(x(ids[i]), y(ids[i]));
    ctx.closePath();
  }
  // Erase nested strokes for a smooth transition without reading pixels back
  // or blurring the video. The inner band remains completely protected.
  function feather(core,falloff) {
    let remaining=1;
    const steps=Math.min(12,Math.ceil(falloff));
    for (let i=steps; i>=0; --i) {
      const t=i/(steps+1);
      const alpha=t*t*(3-2*t);
      ctx.globalAlpha=1-alpha/remaining;
      ctx.lineWidth=2*(core+falloff*t);
      ctx.stroke();
      remaining=alpha;
    }
    ctx.globalAlpha=1;
  }
  ctx.beginPath();
  path(oval);
  ctx.fill();
  ctx.globalCompositeOperation = "destination-out";
  feather(Math.max(.5,span*.012),span*.21);
  ctx.beginPath();
  for (const ids of features) path(ids);
  ctx.fill();
  feather(Math.max(.8,span*.03),span*.105);
  // Keep the lip line fully protected even on a smile or an open mouth.
  ctx.beginPath();
  path(lips);
  ctx.fill();
  feather(Math.max(1.3,span*.077),span*.075);
  return { mask, radius: Math.max(1, span * 0.045) };
}
