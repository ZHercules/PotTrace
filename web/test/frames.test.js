import test from "node:test";
import assert from "node:assert/strict";
import { followFrames } from "../src/frame-source.js";
import { validResult } from "../src/face-tracker.js";
import { makeMask } from "../src/skin-mask.js";

test("a late frame cannot draw or restart scheduling after seeking and closing", () => {
  const callbacks = [], cancelled = [], log = [];
  const video = Object.assign(new EventTarget(), {
    videoWidth: 1280, videoHeight: 720, readyState: 4, currentTime: 2,
    requestVideoFrameCallback(fn) { return callbacks.push(fn); },
    cancelVideoFrameCallback(id) { cancelled.push(id); }
  });
  const frames = followFrames(video, time => log.push(time), () => log.push("clear"), () => log.push("error"));
  frames.refresh();
  video.dispatchEvent(new Event("seeking"));
  callbacks[0](0, { mediaTime: 2.1 });
  video.currentTime = 21;
  video.dispatchEvent(new Event("seeked"));
  callbacks[1](0, { mediaTime: 21.02 });
  frames.stop();
  callbacks[2](0, { mediaTime: 21.04 });
  video.dispatchEvent(new Event("playing"));
  assert.deepEqual(log, [2, "clear", 21, 21.02, "clear"]);
  assert.deepEqual(cancelled, [1, 3]);
  assert.equal(callbacks.length, 3);
});

test("obsolete landmarks are invalid even near the same timestamp", () => {
  const result = { segment: 7, mediaTime: 12 };
  assert.equal(validResult(result, 7, 12.12), true);
  assert.equal(validResult(result, 8, 12), false);
  assert.equal(validResult(result, 7, 12.19), false);
  assert.equal(validResult(result, 7, 11.2), false);
  assert.equal(validResult(null, 7, 12), false);
});

test("incomplete, non-finite and collapsed face contours cannot produce a mask", () => {
  const video = { videoWidth: 1280, videoHeight: 720 };
  for (const points of [[], new Float32Array(956), new Float32Array(956).fill(NaN)]) {
    assert.equal(makeMask(points, video), null);
  }
});
