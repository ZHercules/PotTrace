import test from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { browserName, canvas, install, launch, panel, state, toggle } from "./browser.mjs";
import { asset, body, portrait, installBeauty } from "./assets.mjs";

const fixture = await readFile(new URL("fixture.html", import.meta.url), "utf8");
async function sample(t, source, mode = source === body ? "body" : false) {
  const browser = await launch();
  t.after(() => browser.close());
  const page = await browser.newPage();
  page.setDefaultTimeout(7000);
  page.on("pageerror", e => t.diagnostic(e.message));
  const url = "https://www.bilibili.com/video/av170001/";
  await page.route("**/*", route => route.request().url() === url ?
    route.fulfill({ contentType:"text/html", body:fixture }) : route.abort());
  await page.goto(url);
  await page.mouse.click(10,10);
  await page.evaluate(async ([data, wide]) => {
    await window.record(data, wide);
    document.querySelector("video").pause();
  }, [await asset(source), mode]);
  await install(page);
  await toggle(page);
  await state(page, "active");
  await page.evaluate(() => {
    const root = () => document.querySelector("[data-pottrace=panel]").shadowRoot;
    window.turn = (id, value) => {
      const control = root().getElementById(id);
      control.value = value;
      control.dispatchEvent(new Event("input"));
    };
    window.readVideo = () => {
      const gl = document.querySelector("[data-pottrace=frame]").getContext("webgl2");
      const result = new Uint8Array(640*360*4);
      gl.readPixels(0, 0, 640, 360, gl.RGBA, gl.UNSIGNED_BYTE, result);
      return result;
    };
    root().querySelector("[type=checkbox]").click();
    const baseline = window.readVideo();
    window.measure = (id, value, box) => {
      window.turn(id, value);
      const image = window.readVideo();
      const [x0,y0,x1,y1] = box;
      let changed = 0, outside = 0;
      for (let i = 0; i < baseline.length; i += 4) {
        if (![0,1,2].some(c => Math.abs(baseline[i+c]-image[i+c]) > 1)) continue;
        const x = i/4%640, y = 359-Math.floor(i/2560);
        if (x >= x0 && x <= x1 && y >= y0 && y <= y1) changed++;
        if (x < 45 || x > 595 || y < 5) outside++;
      }
      window.turn(id, 0);
      return { changed, outside };
    };
  });
  await toggle(page);
  await installBeauty(page);
  await toggle(page);
  return page;
}

test(browserName + " | tone, jaw, eye, face size, grid and presets", async t => {
  const page = await sample(t, portrait);
  await state(page, "active");
  const strength = () => page.locator(panel + " input[type=range]").evaluateAll(nodes =>
    nodes.slice(0,2).map(node=>node.valueAsNumber));
  assert.deepEqual(await strength(),[65,38]);
  await page.getByRole("button",{name:"加强",exact:true}).click();
  assert.deepEqual(await strength(),[90,60]);
  await page.getByLabel("播放画质").selectOption("fast");
  const result = await page.evaluate(() => {
    turn("smooth",0);
    turn("lift",0);
    return {
      tone:measure("tone",-50,[250,170,296,210]), eyes:measure("eyes",100,[255,140,308,175]),
      slim:measure("slim",100,[210,180,270,250]), smallFace:measure("smallFace",100,[272,228,350,297])
    };
  });
  t.diagnostic(JSON.stringify(result));
  for (const value of Object.values(result)) assert.ok(value.changed > 10 && !value.outside);
  await page.getByRole("button", {name:"清透"}).click();
  assert.deepEqual(await page.locator(panel + " input[type=range]").evaluateAll(nodes =>
    nodes.slice(0,3).map(node => node.valueAsNumber)), [12,18,3]);
  await page.getByRole("button", {name:"美颜归零"}).click();
  await state(page,"original");
  await page.getByRole("button", {name:"精修", exact:true}).click();
  await page.getByLabel("显示面部网格").check();
  await state(page,"active");
  await page.getByLabel("在画面上精修").check();
  const frame = page.locator(canvas);
  assert.equal(await frame.evaluate(c => getComputedStyle(c).pointerEvents), "auto");
  await page.evaluate(() => {
    const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
    root.querySelector("input[type=color]").dispatchEvent(new Event("input"));
    window.meshBefore = readVideo();
  });
  await page.mouse.move(272,238);
  await page.mouse.down();
  await page.mouse.move(283,242);
  await page.mouse.up();
  const undo = page.getByRole("button", { name:"撤销" });
  assert.ok(await undo.isEnabled());
  assert.ok(await page.evaluate(() => {
    const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
    root.querySelector("input[type=color]").dispatchEvent(new Event("input"));
    return readVideo().some((v,i) => v !== meshBefore[i]);
  }), "a push stroke should move pixels");
  await undo.click();
  assert.equal(await undo.isEnabled(),false);
  assert.ok(await page.evaluate(() => {
    const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
    root.querySelector("input[type=color]").dispatchEvent(new Event("input"));
    return readVideo().every((v,i) => v === meshBefore[i]);
  }), "undo should restore the grid and video");
  await page.getByRole("button", {name:"重做"}).click();
  assert.ok(await undo.isEnabled());
  await page.getByLabel("在画面上精修").uncheck();
  assert.equal(await frame.evaluate(c => getComputedStyle(c).pointerEvents), "none");
  await page.getByRole("button", {name:"清空"}).click();
  await page.getByLabel("显示面部网格").uncheck();
  await state(page,"original");
  await page.getByRole("button",{name:"美颜",exact:true}).click();
  await page.getByRole("button",{name:"自然",exact:true}).click();
  await page.evaluate(()=>document.querySelector("video").play());
  await state(page,"active");
  const pixels=await page.evaluate(()=>{
    turn("lift",100);
    const rgba=readVideo();
    const transparent = rgba.filter((v,i)=>i%4===3 && v!==255).length;
    document.querySelector("video").pause();
    return {transparent};
  });
  assert.equal(pixels.transparent,0,"playing a face must not expose the underlying video");
  await toggle(page);
  await page.evaluate(() => { window.testResources.pose = "data:,bad"; });
  await toggle(page);
  await state(page,"active");
  await page.evaluate(() => turn("waist",100));
  await page.locator(panel + ' [data-state=active]').filter({hasText:"美体模型不可用"}).waitFor();
  assert.ok(await frame.isVisible());
  await toggle(page);
});

test(browserName + " | six independent body effects on a real pose, reset and seek", async t => {
  const page = await sample(t, body);
  await page.getByRole("button", { name:"美体", exact:true }).click();
  await page.evaluate(() => { turn("smooth",0); turn("lift",0); turn("waist",100); });
  await state(page,"active");
  const measurements = await page.evaluate(() => {
    turn("waist",0);
    return {
      smallHead:measure("smallHead",100,[275,110,345,174]),
      waist:measure("waist",100,[272,182,358,249]),
      thinLeg:measure("thinLeg",100,[202,247,259,314]),
      legLength:measure("legLength",100,[365,261,465,334]),
      bodySmooth:measure("bodySmooth",100,[195,155,285,191]),
      white:measure("white",100,[195,155,285,191])
    };
  });
  t.diagnostic(JSON.stringify(measurements));
  for (const [name,m] of Object.entries(measurements)) {
    assert.ok(m.changed > 5, name);
    assert.equal(m.outside,0,name);
  }
  await page.evaluate(() => { turn("waist",100); turn("thinLeg",100); });
  const compare = page.getByRole("button",{name:"按住看原画"});
  await compare.hover();
  await page.mouse.down();
  await state(page,"original");
  await page.mouse.up();
  await state(page,"active");
  await page.getByRole("button",{name:"美体归零"}).click();
  await state(page,"original");
  await page.evaluate(() => turn("white",100));
  await state(page,"active");
  await page.evaluate(() => { document.querySelector("video").currentTime = 1.85; });
  await state(page,"waiting");
  await page.waitForTimeout(400);
  assert.equal(await page.locator(canvas).isVisible(),false);
  await page.evaluate(() => {
    const v = document.querySelector("video");
    v.currentTime = .1;
    return v.play();
  });
  await state(page,"active");
  await page.waitForFunction(() => document.querySelector("video").currentTime > .6);
  await state(page,"active");
  assert.ok(await page.evaluate(()=>{
    turn("waist",80);
    return readVideo().every((v,i)=>i%4!==3 || v===255);
  }), "body effects must also output a complete frame");
  await toggle(page);
});

test(browserName + " | a moving face and its background stay in one opaque frame", async t => {
  const page = await sample(t, portrait, "motion");
  await state(page, "active");
  const result = await page.evaluate(async () => {
    const v=document.querySelector("video");
    const gl=document.querySelector("[data-pottrace=frame]").getContext("webgl2");
    const draw=gl.drawArrays;
    const program=gl.getParameter(gl.CURRENT_PROGRAM);
    const verify=gl.getUniformLocation(program,"verify");
    const anchors=gl.getUniformLocation(program,"anchors");
    const colors=new Set();
    let frames=0, holes=0, wrong=0;
    gl.drawArrays=function(...args) {
      if (!v.paused && frames===4) {
        // Force the same mismatch as stale identity landmarks after a cut.
        // Even this path must return the original frame instead of black.
        gl.uniform1i(verify,true);
        gl.uniform3fv(anchors,new Float32Array(48).fill(2));
      }
      draw.apply(this,args);
      if (v.paused) return;
      const rgba=readVideo();
      const stamp=(x,y)=>{
        const i=((359-y)*640+x)*4;
        return rgba[i]>190 ? "red" : rgba[i+2]>190 ? "blue" : "missing";
      };
      const color=stamp(10,10);
      colors.add(color);
      if (color==="missing" || color!==stamp(630,350)) wrong++;
      for (let i=3;i<rgba.length;i+=4) if (rgba[i]!==255) holes++;
      frames++;
    };
    await v.play();
    await new Promise((resolve,reject)=>{
      const stop=setTimeout(()=>reject(Error("No moving frames")),5000);
      let reshaped=false;
      function next(_,frame) {
        if(!reshaped && frame.mediaTime>.45) {
          turn("eyes",55);
          reshaped=true;
        }
        if(frame.mediaTime<1.25) return v.requestVideoFrameCallback(next);
        clearTimeout(stop);
        resolve();
      }
      v.requestVideoFrameCallback(next);
    });
    gl.drawArrays=draw;
    const stats=document.querySelector("[data-pottrace=panel]").shadowRoot.querySelector("[data-performance]").textContent;
    v.pause();
    return {frames,holes,wrong,colors:[...colors].sort(),stats};
  });
  t.diagnostic(JSON.stringify(result));
  assert.ok(result.frames>=8);
  assert.equal(result.holes,0,"no background or eye contour may reveal a frame at another time");
  assert.equal(result.wrong,0);
  assert.deepEqual(result.colors,["blue","red"]);
  assert.match(result.stats,/特效 \d+ fps · 640×360 · 掉帧/);
  await toggle(page);
});
