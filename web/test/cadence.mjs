import { fileURLToPath } from "node:url";
import { resolve } from "node:path";
import { launch, state, toggle, panel } from "./browser.mjs";
import { installBeauty } from "./assets.mjs";
import assert from "node:assert/strict";

const file = resolve(process.argv[2] ?? "../.tools/web-bench/portrait-720p.mp4");
const fixture = fileURLToPath(new URL("fixture.html",import.meta.url));
const url = "https://www.bilibili.com/video/av170001/";
const browser = await launch();
try {
  const page = await browser.newPage({ viewport:{width:1920,height:1080},
    deviceScaleFactor:process.argv.includes("--uhd") ? 2 : 1 });
  await page.route("**/*", r => {
    if (r.request().url() === url) return r.fulfill({path:fixture, contentType:"text/html"});
    if (r.request().url() === url+"clip.mp4") return r.fulfill({path:file,contentType:"video/mp4"});
    return r.abort();
  });
  await page.goto(url);
  await page.mouse.click(8,8);
  console.log(browser.version(),await page.evaluate(async () => {
    const v = document.querySelector("video");
    Object.assign(document.querySelector("#bilibili-player").style,{width:"1920px",height:"1080px"});
    v.loop = false;
    v.src = URL.createObjectURL(await (await fetch("clip.mp4")).blob());
    await v.play();
    v.pause();
    return [v.videoWidth,v.videoHeight,v.duration];
  }));
  await installBeauty(page);
  for (const mode of (process.argv.includes("--face-only") ? ["face"] : ["original","face","grid","combined"])) {
    await page.evaluate(() => new Promise(done=>{
      const v = document.querySelector("video");
      v.addEventListener("seeked",done,{once:true});
      v.currentTime = .1;
    }));
    if (mode === "face") {
      await toggle(page);
      const quality = process.argv.find(arg=>arg.startsWith("--quality="));
      if (quality) await page.getByLabel("播放画质").selectOption(quality.split("=")[1]);
    }
    if (mode === "grid") {
      await page.getByRole("button",{name:"精修",exact:true}).click();
      await page.getByLabel("显示面部网格").check();
    }
    if (mode === "combined") {
      await page.evaluate(() => {
        const root=document.querySelector("[data-pottrace=panel]").shadowRoot;
        for (const id of ["slim","eyes","smallHead","waist","bodySmooth","thinLeg"]) {
          const input=root.getElementById(id);
          input.value=60;
          input.dispatchEvent(new Event("input"));
        }
      });
      await page.waitForTimeout(1200);
    }
    if (mode !== "original") await state(page,"active");
    const result = await page.evaluate(async selector => {
      const v = document.querySelector("video");
      const ui = document.querySelector(selector)?.shadowRoot;
      const canvas = document.querySelector("[data-pottrace=frame]");
      let before, previous, frames = 0, active = 0, slow = 0, draws = 0;
      const gl = canvas?.getContext("webgl2");
      const draw = gl?.drawArrays;
      const upload = gl?.texImage2D, update = gl?.texSubImage2D;
      const uploads = [], sources = new Set();
      function measure(fn) {
        return function(...args) {
          const input=args.at(-1);
          const width=input?.videoWidth || input?.width;
          if (!before || !width || width<=640) return fn.apply(this,args);
          const start=performance.now();
          const result=fn.apply(this,args);
          uploads.push(performance.now()-start);
          sources.add([width,input.videoHeight || input.height].join("x"));
          return result;
        };
      }
      if (gl) {
        gl.texImage2D=measure(upload);
        gl.texSubImage2D=measure(update);
      }
      if (gl) gl.drawArrays = function(...args) {
        if (before && args[0] === gl.TRIANGLES) draws++;
        return draw.apply(this,args);
      };
      const delays = [];
      await v.play();
      return new Promise((done,reject)=>{
        const timeout = setTimeout(()=>reject(Error("Playback stalled")),25000);
        function tick(now,{mediaTime}) {
          if (mediaTime >= 2 && !before) before = v.getVideoPlaybackQuality();
          if (mediaTime >= 12) {
            const after = v.getVideoPlaybackQuality();
            if (gl) {
              gl.drawArrays = draw;
              gl.texImage2D = upload;
              gl.texSubImage2D = update;
            }
            clearTimeout(timeout);
            const output=canvas && [canvas.width,canvas.height];
            const panelStats=ui?.querySelector("[data-performance]")?.textContent;
            v.pause();
            delays.sort((a,b)=>a-b);
            uploads.sort((a,b)=>a-b);
            done({total:after.totalVideoFrames-before.totalVideoFrames,
              dropped:after.droppedVideoFrames-before.droppedVideoFrames, frames, active, slow, draws,
              p95ms:Math.round(delays[Math.floor(delays.length*.95)]),maxMs:Math.round(delays.at(-1)),
              output, sources:[...sources], panelStats,
              uploadP95:uploads.length ?
                Math.round(10*uploads[Math.floor(uploads.length*.95)])/10 : null});
            return;
          }
          if (before) {
            frames++;
            if (ui?.querySelector("[data-state=active]")) active++;
            if (previous) {
              delays.push(now-previous);
              if (now-previous>50) slow++;
            }
            previous = now;
          }
          v.requestVideoFrameCallback(tick);
        }
        v.requestVideoFrameCallback(tick);
      });
    },panel);
    console.log(mode, JSON.stringify(result));
    assert.ok(result.frames > 0);
    if (mode!=="original") assert.ok(result.active>0 && result.draws>0, "No active effect samples");
  }
} finally { await browser.close(); }
