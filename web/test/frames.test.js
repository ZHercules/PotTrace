import test from "node:test";
import assert from "node:assert/strict";
import { followFrames, playbackBudget } from "../src/frame-source.js";
import { validResult } from "../src/face-tracker.js";
import { makeMask } from "../src/skin-mask.js";
import { outputSize } from "../src/renderer.js";

test("playing effects cap fill rate, paused and probe draws keep source resolution", () => {
  const v={paused:false,videoWidth:3840,videoHeight:2160};
  assert.deepEqual(outputSize(v,true),[1920,1080]);
  assert.deepEqual(outputSize(v,true,0,3840),[1920,1080]);
  assert.deepEqual(outputSize(v,true,0,3840,"detail"),[3840,2160]);
  assert.deepEqual(outputSize(v,true,0,2560,"detail"),[2560,1440]);
  assert.deepEqual(outputSize(v,true,0,3840,"fast"),[1280,720]);
  assert.deepEqual(outputSize(v,true,1,3840),[1280,720]);
  assert.deepEqual(outputSize(v,true,1,3840,"detail"),[1920,1080]);
  assert.deepEqual(outputSize(v,true,1,1280),[1280,720]);
  assert.deepEqual(outputSize(v,false),[3840,2160]);
  assert.deepEqual(outputSize(v,true,2),[960,540]);
  assert.deepEqual(outputSize({...v,paused:true},true),[3840,2160]);
  assert.deepEqual(outputSize({...v,videoWidth:640,videoHeight:360},true),[640,360]);
});

test("4K overload downshifts in a second and reports actual effect submissions",()=>{
  const samples=[];
  const budget=playbackBudget(sample=>samples.push(sample));
  let level;
  for(let i=0;i<=30;i++) {
    level=budget.observe(i*33.34,i,{totalVideoFrames:i,droppedVideoFrames:i>12?1:0},i%2===0,24);
  }
  assert.equal(level,1);
  assert.equal(samples.length,1);
  assert.ok(samples[0].fps>=14 && samples[0].fps<=16);
  assert.ok(samples[0].drop>3 && samples[0].drop<4);
});

test("a slow renderer backs off even without decoder losses, inactive video stays at full quality",()=>{
  const run=active=>{
    const budget=playbackBudget();
    let level;
    for(let i=0;i<32;i++) {
      level=budget.observe(i*33.34,i,{totalVideoFrames:i,droppedVideoFrames:0},active,24);
    }
    return level;
  };
  assert.equal(run(true),1);
  assert.equal(run(false),0);
});

test("decode losses or skipped presentations lower load, sustained healthy playback recovers",()=>{
  const budget=playbackBudget();
  let clock=0,total=0,dropped=0,level;
  function period(missed,drops) {
    for(let i=0;i<=40;i++){
      clock+=40;
      total+=i===5 ? 1+missed : 1;
      if(i===10)dropped+=drops;
      level=budget.observe(clock,total,{totalVideoFrames:total,droppedVideoFrames:dropped});
    }
    return level;
  }
  assert.equal(period(4,0),1);
  assert.equal(period(0,4),2);
  for(let i=0;i<18;i++)period(0,0);
  assert.equal(level,0);
});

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
