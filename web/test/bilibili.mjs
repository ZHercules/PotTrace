import assert from "node:assert/strict";
import { canvas, gpu, install, launch, panel, state, toggle } from "./browser.mjs";
import { matches, sites } from "../src/sites/registry.js";
import { installBeauty } from "./assets.mjs";

const url = process.argv[2] || "https://www.bilibili.com/video/BV1GJ411x7h7/";
assert.ok(matches(sites[0], new URL(url)), "Please provide an ordinary Bilibili BV or av video URL.");
const browser = await launch();
try {
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } });
  page.setDefaultTimeout(15000);
  const response = await page.goto(url, { waitUntil: "domcontentloaded" });
  console.log(browser.version(), await gpu(page), response.status(), await page.title());
  assert.equal(response.ok(), true);
  const main = page.locator("#bilibili-player .bpx-player-video-wrap > video");
  const frame = page.locator(canvas);
  await main.waitFor();
  await page.waitForFunction(() => document.querySelector("#bilibili-player .bpx-player-video-wrap > video")?.readyState >= 2);
  await main.evaluate(v => v.paused ? v.play() : undefined);
  await page.waitForFunction(() => document.querySelector("#bilibili-player video").currentTime > 0.35);
  const audio = () => main.evaluate(v => [v.muted, v.volume, v.playbackRate]);
  const before = await audio();
  console.log("Source", await main.evaluate(v => [v.videoWidth, v.videoHeight, v.currentSrc.split(":")[0]]));
  await install(page);
  await toggle(page);
  await state(page, "active");
  assert.equal(await frame.count(), 1);
  assert.deepEqual(await audio(), before);
  await main.evaluate(v => v.pause());
  await page.waitForFunction(() => document.querySelector("#bilibili-player video").paused);

  // Sample only in page memory. Neither frames nor pixel values leave the page.
  const checks = await page.evaluate(() => {
    const root = document.querySelector("[data-pottrace=panel]").shadowRoot;
    const canvas = document.querySelector("canvas[data-pottrace=frame]");
    const video = document.querySelector("#bilibili-player video");
    const gl = canvas.getContext("webgl2");
    const x = Math.floor(canvas.width / 2), y = Math.floor(canvas.height / 2);
    const ctx = document.createElement("canvas").getContext("2d");
    ctx.drawImage(video, x, y, 1, 1, 0, 0, 1, 1);
    const source = ctx.getImageData(0, 0, 1, 1).data;
    function read() {
      const pixel = new Uint8Array(4);
      gl.readPixels(x, canvas.height - y - 1, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
      return pixel;
    }
    const copy = root.querySelector("input[type=checkbox]");
    copy.click();
    const original = read();
    copy.click();
    const slider = root.querySelector("input[type=range]");
    slider.value = "100";
    slider.dispatchEvent(new Event("input"));
    const tinted = read();
    const a = video.getBoundingClientRect(), b = canvas.getBoundingClientRect();
    return {
      copy: original.every((value, i) => Math.abs(value - source[i]) < 6),
      tint: tinted.every((value, i) => Math.abs(value - [0, 219, 199, 255][i]) < 3),
      aligned: ["x", "y", "width", "height"].every(k => Math.abs(a[k] - b[k]) < 1),
      clickThrough: getComputedStyle(canvas).pointerEvents === "none"
    };
  });
  console.log("Paused frame", checks);
  assert.ok(Object.values(checks).every(Boolean));
  await main.evaluate(v => { v.currentTime = 7; });
  await page.waitForFunction(() => {
    const v = document.querySelector("#bilibili-player video");
    return !v.seeking && Math.abs(v.currentTime - 7) < 0.25;
  });
  await state(page, "active");
  await main.evaluate(v => v.play());
  await page.waitForFunction(() => document.querySelector("#bilibili-player video").currentTime > 7.5);
  const fullscreen = page.locator(".bpx-player-ctrl-full").first();
  await main.hover({ force: true });
  await fullscreen.click();
  await page.waitForFunction(() => !!document.fullscreenElement);
  await state(page, "active");
  assert.ok(await frame.evaluate(el => document.fullscreenElement.contains(el)));
  await page.evaluate(() => document.exitFullscreen());
  await page.waitForFunction(() => !document.fullscreenElement);
  await state(page, "active");
  await toggle(page);
  assert.equal(await page.locator("[data-pottrace]").count(), 0);
  assert.deepEqual(await audio(), before);
  const time = await main.evaluate(v => v.currentTime);
  await page.waitForFunction(t => document.querySelector("#bilibili-player video").currentTime > t + 0.35, time);
  console.log("Seek, resume, site fullscreen, exit, audio settings and playback after close passed.");
  if (process.env.BEAUTY === "1") {
    await installBeauty(page);
    const start = Date.now();
    await toggle(page);
    await page.locator(panel + ' [data-state=active]').waitFor();
    console.log("First active face", Date.now() - start, "ms including wait for a face");
    await main.evaluate(v => v.pause());
    await state(page, "active");
    await page.getByLabel("磨皮", { exact: true }).press("Home");
    await page.getByLabel("肤色提亮", { exact: true }).press("Home");
    await state(page, "original");
    await page.getByLabel("肤色提亮", { exact: true }).press("End");
    await state(page, "active");
    await main.evaluate(v => v.play());
    await main.evaluate(v => { v.currentTime = 22; });
    await page.waitForFunction(() => document.querySelector("#bilibili-player video").currentTime > 22.4);
    await page.locator(panel + ' [data-state=active]').waitFor();
    assert.equal(await frame.count(), 1);
    await toggle(page);
    assert.deepEqual(await audio(), before);
    console.log("Beauty, paused adjustment, seek and close passed.");
  }
} finally {
  await browser.close();
}
