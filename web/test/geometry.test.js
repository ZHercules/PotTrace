import test from "node:test";
import assert from "node:assert/strict";
import { poseGeometry } from "../src/geometry.js";

const size = { width: 640, height: 360 };
function subject() {
  const joints = [];
  for (const [id, x, y] of [
    [0,320,42], [7,330,38], [8,310,38], [11,350,80], [12,290,80],
    [23,340,160], [24,300,160], [25,350,232], [26,290,232], [27,360,324], [28,280,324]
  ]) joints[id] = { x:x/640, y:y/360, visibility:0.98 };
  return joints;
}

test("body geometry needs visible shoulders, validates hips and can estimate a distant head", () => {
  const joints = subject();
  const pose = poseGeometry(joints, size);
  assert.ok(pose.head && pose.torso > 0 && pose.reach > 0 && pose.legs);
  joints[23].x = NaN;
  const incomplete = poseGeometry(joints, size);
  assert.equal(incomplete.torso, 0);
  assert.equal(incomplete.reach, 0);
  assert.ok(incomplete.head);
  joints[11].visibility = 0.4;
  assert.equal(poseGeometry(joints, size), null);
});

test("crossed, occluded and non-upright legs suppress unsafe adjustments", () => {
  const joints = subject();
  joints[27].x = joints[28].x - 0.01;
  const crossed = poseGeometry(joints, size);
  assert.ok(!crossed.legs && crossed.torso);
  assert.equal(crossed.reach, 0);
  joints[27].visibility = 0.2;
  assert.equal(poseGeometry(joints, size).reach, 0);
  const tilted = subject().map(p => ({ ...p, x:p.y, y:p.x }));
  assert.equal(poseGeometry(tilted, size).reach, 0);
});
