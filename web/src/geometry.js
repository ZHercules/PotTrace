// Coordinates are in pixels of the analysis image, to preserve aspect ratio.
const midpoint = (a, b) => [(a[0] + b[0]) / 2, (a[1] + b[1]) / 2];
const distance = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]);
const axis = (a, b, span) => [(b[0] - a[0]) / span, (b[1] - a[1]) / span];

export function faceGeometry(points, { width, height }) {
  const point = id => [points[id * 2] * width, points[id * 2 + 1] * height];
  const left = midpoint(point(33), point(133)), right = midpoint(point(263), point(362));
  const mid = midpoint(left, right);
  const span = distance(left, right);
  const [x, y] = axis(left, right, span);
  const nose = point(1);
  const yaw = Math.abs((nose[0] - mid[0]) * x + (nose[1] - mid[1]) * y) / span;
  const radius = Math.min(span * 1.75, Math.max(span * .82, distance(point(234), point(454)) / 2));
  const center = [mid[0] - y * radius * .32, mid[1] + x * radius * .32];
  return {
    head: [...center, radius, Math.atan2(y, x)], eyes: [...left, ...right],
    jaw: [...point(172), ...point(397)], span,
    // Gradually disable automatic warping on profiles.
    confidence: Math.max(0, Math.min(1, (.42 - yaw) / .22))
  };
}

// Keep the same joint indices, visibility checks and limb limits as Body.cpp.
export function poseGeometry(joints, { width, height }) {
  const joint = i => {
    const p = joints[i];
    return p && p.visibility >= .6 && p.x >= 0 && p.x < 1 && p.y >= 0 && p.y < 1 ?
      [p.x * width, p.y * height] : null;
  };
  const a = joint(11), b = joint(12);
  if (!a || !b) return null;
  const breadth = distance(a, b);
  if (breadth < 9 || breadth >= .85 * Math.max(width, height)) return null;
  const shoulder = midpoint(a, b);
  const nose = joint(0), ear = joint(7) || joint(8);
  let head;
  if (nose && ear) {
    const ears = joint(7) && joint(8) ? midpoint(joint(7), joint(8)) : ear;
    const center = midpoint(nose, ears);
    const d = distance(center, shoulder);
    if (d > .2 * breadth && d < 1.5 * breadth) {
      const [dx, dy] = axis(center, shoulder, d);
      head = [...center, Math.min(.45 * breadth, Math.max(.22 * breadth, .53 * d)), Math.atan2(-dx, dy)];
    }
  }
  const hip = joint(23), other = joint(24);
  const pelvis = hip && other && midpoint(hip, other);
  const len = pelvis && distance(shoulder, pelvis);
  const torso = len > .4 * breadth && len < 3.5 * breadth ? len : 0;
  const down = torso ? axis(shoulder, pelvis, torso) : [0, 1];
  const along = p => (p[0] - pelvis[0]) * down[0] + (p[1] - pelvis[1]) * down[1];
  const lateral = p => p[0] * down[1] - p[1] * down[0];
  const crossed = torso && [25, 27].some(i => joint(i) && joint(i+1) &&
    (lateral(joint(i)) - lateral(joint(i+1))) * (lateral(hip) - lateral(other)) <= 0);
  const limbs = new Float32Array(8 * 4);
  function segment(i, start, end) {
    const u = joint(start), v = joint(end);
    if (!u || !v || distance(u, v) < 5 || distance(u, v) > 2.4 * breadth) return false;
    limbs.set([...u, ...v], i * 4);
    return true;
  }
  let reach = 0, visible = 0;
  for (let i = 0; i < 2; i++) {
    segment(i * 2, 11+i, 13+i);
    segment(i * 2+1, 13+i, 15+i);
    if (torso) {
      if (segment(4+i*2, 23+i, 25+i)) visible++;
      if (segment(5+i*2, 25+i, 27+i)) visible++;
    }
  }
  if (visible === 4 && !crossed && down[1] > .72 && [0,1].every(i =>
    along(joint(25+i)) > .08 * breadth && along(joint(27+i)) - along(joint(25+i)) > .12 * breadth)) {
    reach = Math.max(along(joint(27)), along(joint(28)));
  }
  return {
    head, shoulder, down, breadth, torso, hipWidth: torso ? distance(hip, other) : 0,
    limbs, legs: visible > 0 && !crossed, reach
  };
}
