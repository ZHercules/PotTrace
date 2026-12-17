// MediaPipe face oval and the protected contours used by PotTrace's ModelWorker.
const oval = [10,338,297,332,284,251,389,356,454,323,361,288,397,365,379,378,400,377,
  152,148,176,149,150,136,172,58,132,93,234,127,162,21,54,103,67,109];
const features = [
  [70,63,105,66,107,336,296,334,293,300,263,373,374,380,362,168,133,153,145,144,33],
  [61,185,40,39,37,0,267,269,270,409,291,375,321,405,314,17,84,181,91,146],
  [98,2,327,326,97]
];

export function makeMask(points, video) {
  if (points.length < 468 * 2 || !points.every(Number.isFinite)) return null;
  const scale = 448 / Math.max(video.videoWidth, video.videoHeight);
  const width = Math.round(video.videoWidth * scale);
  const height = Math.round(video.videoHeight * scale);
  const x = id => points[2 * id] * width;
  const y = id => points[2 * id + 1] * height;
  const distance = (a, b) => Math.hypot(x(a) - x(b), y(a) - y(b));
  const span = distance(33, 263);
  if (span < 15 || distance(234, 454) <= span || Math.min(distance(33, 133), distance(263, 362)) < span * 0.09) {
    return null;
  }
  const mask = new OffscreenCanvas(width, height);
  const ctx = mask.getContext("2d");
  ctx.fillStyle = "white";
  ctx.lineWidth = Math.max(2, span * 0.1);
  ctx.lineJoin = "round";
  function path(ids) {
    ctx.beginPath();
    for (const i of ids) ctx.lineTo(x(i), y(i));
    ctx.closePath();
  }
  path(oval);
  ctx.fill();
  ctx.globalCompositeOperation = "destination-out";
  ctx.stroke();
  for (const ids of features) {
    path(ids);
    ctx.fill();
    ctx.stroke();
  }
  return { mask, radius: Math.max(1, span * 0.035) };
}
