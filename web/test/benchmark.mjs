import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { resolve } from "node:path";
import { gpu, launch, state, toggle } from "./browser.mjs";
import { installBeauty } from "./assets.mjs";

const file = resolve(process.argv[2] || "../.tools/web-bench/portrait-720p.mp4");
const fixturePath = fileURLToPath(new URL("fixture.html", import.meta.url));
const url = "https://www.bilibili.com/video/av170001/";
const browser = await launch();
try {
  const page = await browser.newPage({ viewport: { width: 1600, height: 960 } });
  await page.route("**/*", route => {
    if (route.request().url() === url) return route.fulfill({ path: fixturePath, contentType: "text/html" });
    if (route.request().url() === url + "test.mp4") return route.fulfill({ path: file, contentType: "video/mp4" });
    return route.abort();
  });
  await page.goto(url);
  console.log(browser.version(), await gpu(page));
  await page.mouse.click(10, 10);
  const info = await page.evaluate(async () => {
    const root = document.querySelector("#bilibili-player");
    Object.assign(root.style, { width: "1280px", height: "720px" });
    const v = document.querySelector("video");
    v.loop = false;
    v.src = URL.createObjectURL(await (await fetch("test.mp4")).blob());
    await v.play();
    v.pause();
    return [v.videoWidth, v.videoHeight, v.duration];
  });
  assert.ok(info[0] === 1280 && info[1] === 720 && info[2] > 63);
  console.log("Source", info);
  await installBeauty(page);
  for (const enabled of [false, true]) {
    await page.evaluate(() => new Promise(resolve => {
      const v = document.querySelector("video");
      v.addEventListener("seeked", () => resolve(), { once: true });
      v.currentTime = 0.1;
    }));
    if (enabled) {
      const start = Date.now();
      await toggle(page);
      await state(page, "active");
      console.log("First result (cached assets)", Date.now() - start, "ms");
    }
    const result = await page.evaluate(async enabled => {
      const video = document.querySelector("video");
      const ui = document.querySelector("[data-pottrace=panel]")?.shadowRoot;
      const slider = ui?.getElementById("lift");
      const samples = [];
      let before, nextChange = 3, inactive = 0;
      await video.play();
      return new Promise((resolve, reject) => {
        const deadline = setTimeout(() => reject(new Error("Playback stalled")), 75000);
        function tick(_, { mediaTime }) {
          if (mediaTime >= 2 && !before) before = video.getVideoPlaybackQuality();
          if (mediaTime >= 62) {
            const after = video.getVideoPlaybackQuality();
            clearTimeout(deadline);
            video.pause();
            const total = after.totalVideoFrames - before.totalVideoFrames;
            const dropped = after.droppedVideoFrames - before.droppedVideoFrames;
            samples.sort((a, b) => a - b);
            resolve({ enabled, total, dropped, percent: dropped / total * 100, inactive,
              adjustments: samples.length, p95ms: samples[Math.ceil(samples.length * .95) - 1] });
            return;
          }
          if (before && enabled) {
            if (!ui.querySelector("[data-state=active]")) inactive++;
            else if (mediaTime >= nextChange) {
              nextChange += 1;
              const start = performance.now();
              slider.value = slider.value === "80" ? "10" : "80";
              slider.dispatchEvent(new Event("input"));
              // A paint opportunity is a proxy, not a physical display latency measurement.
              requestAnimationFrame(() => requestAnimationFrame(() => samples.push(performance.now() - start)));
            }
          }
          video.requestVideoFrameCallback(tick);
        }
        video.requestVideoFrameCallback(tick);
      });
    }, enabled);
    console.log(JSON.stringify(result));
    assert.ok(result.total >= 1750);
    if (enabled) assert.ok(result.adjustments > 50);
  }
} finally {
  await browser.close();
}
