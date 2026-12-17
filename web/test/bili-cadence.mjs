import assert from "node:assert/strict";
import { launch, toggle, panel } from "./browser.mjs";
import { installBeauty } from "./assets.mjs";
import { sites, matches } from "../src/sites/registry.js";

const url = process.argv[2] || "https://www.bilibili.com/video/BV1GJ411x7h7/";
assert.ok(matches(sites[0], new URL(url)));
const browser = await launch();
try {
  // A new browser context for each run keeps the player's resume position out
  // of the measurement. Both samples must cover the same media interval.
  for (const enabled of [false, true]) {
    const page = await browser.newPage({ viewport:{width:1600,height:960} });
    page.setDefaultTimeout(25000);
    await page.goto(url, { waitUntil:"domcontentloaded" });
    const main = page.locator("#bilibili-player .bpx-player-video-wrap > video").first();
    await main.evaluate(v => v.play());
    await page.waitForFunction(() => document.querySelector("#bilibili-player video")?.currentTime > .4);
    await main.evaluate(v => v.pause());
    const source = await main.evaluate(v => [v.videoWidth, v.videoHeight, v.duration]);
    console.log(browser.version(), source);
    assert.ok(source[2] > 25, "Expected a video longer than 25 seconds");
    await installBeauty(page);
    if (enabled) {
      await toggle(page);
      await page.locator(panel+" :is([data-state=waiting],[data-state=active])").waitFor();
      await page.waitForTimeout(600);
    }
    const report=await main.evaluate(async (v,selector)=>{
      const ui = document.querySelector(selector)?.shadowRoot;
      const c = document.querySelector("canvas[data-pottrace=frame]");
      let active=0,frames=0,draws=0,skipped=0,flips=0,previous=0,prevCount=0,shown,late=0,longest=0;
      const gaps=[],cost=[];
      const gl=c?.getContext("webgl2");
      const draw=gl?.drawArrays;
      if (gl) gl.drawArrays=function(...args){
        if(args[0]===gl.TRIANGLES)draws++;
        return draw.apply(this,args);
      };
      const events = [], longTasks=[];
      const listen=e=>events.push([e.type,+v.currentTime.toFixed(2),v.videoWidth,v.readyState]);
      const types=["seeking","waiting","playing","resize","emptied","stalled","ratechange"];
      for(const type of types)v.addEventListener(type,listen);
      const observer = new PerformanceObserver(list=>{
        for(const task of list.getEntries()) if(task.duration>100)longTasks.push([+v.currentTime.toFixed(2),Math.round(task.duration)]);
      });
      observer.observe({type:"longtask"});
      const request=v.requestVideoFrameCallback.bind(v);
      v.requestVideoFrameCallback=fn=>request((now,frame)=>{
        const start=performance.now();
        fn(now,frame);
        cost.push(performance.now()-start);
      });
      let q,start;
      await v.play();
      return new Promise((done,reject)=>{
        const timeout=setTimeout(()=>reject(Error("Playback stalled")),37000);
        function tick(now,{mediaTime,presentedFrames}) {
          if(mediaTime<5){request(tick);return;}
          if(!q) {
            if (mediaTime > 5.5) return reject(Error("Missed beginning of sample"));
            q=v.getVideoPlaybackQuality();
            start=performance.now();
            draws=0;
            cost.length=0;
          }
          const visible=!!ui?.querySelector("[data-state=active]");
          if(visible)active++;
          if(shown!==undefined && shown!==visible)flips++;
          shown=visible;
          frames++;
          if(previous){
            gaps.push(now-previous);
            if(now-previous>70)late++;
            if(now-previous>125)events.push(["gap",+mediaTime.toFixed(2),v.videoWidth,v.readyState,Math.round(now-previous)]);
            longest=Math.max(longest,now-previous);
            skipped+=presentedFrames-prevCount-1;
          }
          prevCount=presentedFrames;previous=now;
          if(mediaTime<25){request(tick);return}
          clearTimeout(timeout);
          const after=v.getVideoPlaybackQuality();
          for(const type of types)v.removeEventListener(type,listen);
          observer.disconnect();
          v.pause();
          delete v.requestVideoFrameCallback;
          if(gl)gl.drawArrays=draw;
          const p95=a=>a.length ? Math.round(10*a.sort((a,b)=>a-b)[Math.floor(a.length*.95)])/10 : null;
          done({elapsed:Math.round(performance.now()-start),total:after.totalVideoFrames-q.totalVideoFrames,
            dropped:after.droppedVideoFrames-q.droppedVideoFrames,frames,skipped,draws,active,flips,late,
            maxGap:Math.round(longest),gapP95:p95(gaps),callbackP95:p95(cost),sameCanvas:c?.isConnected,events,longTasks});
        }
        request(tick);
      });
    },panel);
    console.log(enabled?"default":"off",JSON.stringify(report));
    await page.close();
    assert.ok(report.elapsed>18500 && report.elapsed<29000,"sample playback interrupted");
    if (enabled) assert.ok(report.active && report.draws && report.sameCanvas, "No active beauty sample");
  }
} finally {await browser.close();}
