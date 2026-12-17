import assert from "node:assert/strict";
import test from "node:test";
import { readFile } from "node:fs/promises";
import { browserName, canvas, install, launch, panel, state, toggle } from "./browser.mjs";
import { asset, portrait, installBeauty } from "./assets.mjs";

const fixture = await readFile(new URL("fixture.html", import.meta.url), "utf8");

test(browserName + " | wide shots locate a small face and keep the effect on it after a seek", async t => {
  const browser = await launch();
  t.after(() => browser.close());
  const page = await browser.newPage();
  const url = "https://www.bilibili.com/video/av170001/";
  await page.route("**/*", route => route.request().url() === url ?
    route.fulfill({ contentType: "text/html", body: fixture }) : route.abort());
  await page.goto(url);
  await page.mouse.click(10, 10);
  await page.evaluate(async bytes => {
    await window.record(bytes, true);
    document.querySelector("video").pause();
  }, await asset(portrait));
  await installBeauty(page);
  await toggle(page);

  for (const [time, x, y] of [[0, 320, 55], [1.0, 95, 78], [1.8, 548, 265]]) {
    if (time) await page.evaluate(t => new Promise(resolve => {
      const video = document.querySelector("video");
      video.addEventListener("seeked", () => resolve(), { once: true });
      video.currentTime = t;
    }), time);
    await state(page, "active");
    const change = await page.evaluate(([cx, cy]) => {
      const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
      const gl = document.querySelector("[data-pottrace=frame]").getContext("webgl2");
      function pixels(lift) {
        const slider = root.getElementById("lift");
        slider.value = lift;
        slider.dispatchEvent(new Event("input"));
        const output = new Uint8Array(640 * 360 * 4);
        gl.readPixels(0, 0, 640, 360, gl.RGBA, gl.UNSIGNED_BYTE, output);
        return output;
      }
      const before = pixels(0), after = pixels(100);
      let face = 0, elsewhere = 0;
      for (let i = 0; i < before.length; i += 4) {
        if (before[i + 1] === after[i + 1]) continue;
        const x = (i / 4) % 640, y = 359 - Math.floor(i / 2560);
        if (Math.abs(x - cx) <= 23 && Math.abs(y - cy) <= 28) face++;
        else elsewhere++;
      }
      return { face, elsewhere };
    }, [x, y]);
    assert.ok(change.face > 30, "too few pixels changed in the face");
    assert.equal(change.elsewhere, 0, "misplaced mask after crop");
  }
  await toggle(page);
});

test(browserName + " | MediaPipe Worker, beauty controls and fallback", async t => {
  const browser = await launch();
  t.after(() => browser.close());
  const page = await browser.newPage();
  page.setDefaultTimeout(6000);
  const errors = [];
  page.on("pageerror", e => errors.push(e.message));
  page.on("console", msg => {
    if (msg.type() === "error") t.diagnostic(msg.text().slice(0, 240));
  });
  const url = "https://www.bilibili.com/video/av170001/";
  await page.route("**/*", route => route.request().url() === url ?
    route.fulfill({
      contentType: "text/html", body: fixture,
      headers: { "Content-Security-Policy": "require-trusted-types-for 'script'" }
    }) : route.abort());
  await page.goto(url);
  await page.mouse.click(10, 10);
  await page.evaluate(async bytes => {
    await window.record(bytes);
    document.querySelector("video").pause();
  }, await asset(portrait));
  // Compare against the same WebGL video conversion, not a separate Canvas2D YUV path.
  await install(page);
  await toggle(page);
  await state(page, "active");
  await page.evaluate(() => {
    const gl = document.querySelector("[data-pottrace=frame]").getContext("webgl2");
    document.querySelector("[data-pottrace=panel]").shadowRoot.querySelector("[type=checkbox]").click();
    window.copy = new Uint8Array(640 * 360 * 4);
    gl.readPixels(0, 0, 640, 360, gl.RGBA, gl.UNSIGNED_BYTE, window.copy);
  });
  await toggle(page);
  await installBeauty(page);
  assert.equal(await page.locator(panel).count(), 0);
  assert.equal(page.workers().length, 0);
  const start = Date.now();
  await toggle(page);
  await state(page, "active");
  t.diagnostic("First local result " + (Date.now() - start) + " ms");
  assert.equal(page.workers().length, 1);

  // Inspect the mask itself so color and compression differences cannot
  // conceal a hard line between the eyebrows or around the hairline.
  const mask = await page.evaluate(()=>{
    const gl=document.querySelector("[data-pottrace=frame]").getContext("webgl2");
    const program=gl.getParameter(gl.CURRENT_PROGRAM);
    const [x1,y1,x2,y2]=gl.getUniform(program,gl.getUniformLocation(program,"eyes"));
    const fb=gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER,fb);
    gl.activeTexture(gl.TEXTURE1);
    gl.framebufferTexture2D(gl.FRAMEBUFFER,gl.COLOR_ATTACHMENT0,gl.TEXTURE_2D,
      gl.getParameter(gl.TEXTURE_BINDING_2D),0);
    const data=new Uint8Array(640*360*4);
    gl.readPixels(0,0,640,360,gl.RGBA,gl.UNSIGNED_BYTE,data);
    gl.bindFramebuffer(gl.FRAMEBUFFER,null);
    gl.deleteFramebuffer(fb);
    gl.activeTexture(gl.TEXTURE0);
    const at=(x,y)=>data[4*(Math.round(y)*640+Math.round(x))+3];
    const column=Array.from({length:Math.round((y1+y2)/2)},(_,y)=>at((x1+x2)/2,y));
    const ramp=column.slice(0,column.findIndex(x=>x>240));
    return {bridge:column.at(-1), eyes:[at(x1,y1),at(x2,y2)],
      shades:new Set(ramp.filter(x=>x>5 && x<235)).size};
  });
  t.diagnostic(JSON.stringify(mask));
  assert.ok(mask.bridge>150 && mask.shades>=5);
  assert.deepEqual(mask.eyes,[0,0]);

  const changes = await page.evaluate(() => {
    const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
    const gl = document.querySelector("[data-pottrace=frame]").getContext("webgl2");
    const original = window.copy;
    const turn = (id, value) => {
      const input = root.getElementById(id);
      input.value = value;
      input.dispatchEvent(new Event("input"));
    };
    function diff() {
      const pixels = new Uint8Array(original.length);
      gl.readPixels(0, 0, 640, 360, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
      let cheek = 0, eye = 0, mouth = 0, outside = 0;
      for (let y = 0; y < 360; ++y) for (let x = 0; x < 640; ++x) {
        const inverted = 4 * (640 * (359 - y) + x);
        const delta = Math.max(...[0,1,2].map(c => Math.abs(original[inverted+c] - pixels[inverted+c])));
        if (delta === 0) continue;
        if (x < 190 || x > 450) outside++;
        if (x > 255 && x < 283 && y > 175 && y < 205) cheek++;
        if (x > 268 && x < 288 && y > 150 && y < 162) eye++;
        if (x > 300 && x < 335 && y > 227 && y < 239) mouth++;
      }
      return { cheek, eye, mouth, outside };
    }
    turn("smooth", 0);
    turn("lift", 100);
    const lift = diff();
    turn("smooth", 100);
    turn("lift", 0);
    return { lift, smooth: diff() };
  });
  t.diagnostic(JSON.stringify(changes));
  for (const measurement of Object.values(changes)) {
    assert.ok(measurement.cheek > 0);
    assert.equal(measurement.eye + measurement.mouth + measurement.outside, 0);
  }

  const frame = page.locator(canvas);
  await page.getByLabel("磨皮", {exact:true}).press("Home");
  await state(page, "original");
  assert.equal(await frame.isVisible(), false);
  await page.getByLabel("肤色提亮").press("End");
  await state(page, "active");
  const seek = time => page.evaluate(t => new Promise(resolve => {
    const v = document.querySelector("video");
    v.addEventListener("seeked", () => resolve(), { once: true });
    v.currentTime = t;
  }), time);
  await seek(1.0);
  await state(page, "waiting");
  await page.waitForTimeout(300);
  assert.equal(await frame.isVisible(), false);
  await seek(1.8);
  await state(page, "waiting");
  await page.waitForTimeout(300);
  assert.equal(await frame.isVisible(), false);
  await seek(0.2);
  await state(page, "active");
  const closed = new Promise(resolve => page.workers()[0].once("close", resolve));
  await toggle(page);
  await closed;
  assert.equal(await frame.count(), 0);
  await page.evaluate(() => { window.testResources.model = "data:,corrupt"; });
  await toggle(page);
  await state(page, "error");
  assert.equal(page.workers().length, 0);
  assert.equal(await frame.count(), 0);
  await page.getByLabel("精准面部").uncheck();
  await state(page,"active");
  assert.equal(page.workers().length, 0, "basic mode needs no model");
  assert.ok(await frame.isVisible());
  await toggle(page);
  assert.deepEqual(errors, []);
});
