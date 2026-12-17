import assert from "node:assert/strict";
import { canvas, gpu, install, launch, panel, state, toggle } from "./browser.mjs";
import { installBeauty } from "./assets.mjs";
import { matches, sites } from "../src/sites/registry.js";

const url = process.argv[2] || "https://www.youtube.com/watch?v=dQw4w9WgXcQ";
assert.ok(matches(sites[1], new URL(url)));
const browser = await launch();
try {
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } });
  page.setDefaultTimeout(20000);
  let workerBlocked = false;
  page.on("console", msg => {
    if (/Creating a worker.*violates.*Content Security Policy/i.test(msg.text())) workerBlocked = true;
    if (/TrustedScript|Content Security Policy|Content-Security-Policy/i.test(msg.text())) {
      console.log(msg.text().slice(0, 160));
    }
  });
  const response = await page.goto(url, { waitUntil: "domcontentloaded" });
  console.log(browser.version(), await gpu(page), response.status(), await page.title());
  const main = page.locator("ytd-watch-flexy #movie_player .html5-video-container > video.html5-main-video");
  await main.waitFor();
  await main.evaluate(v => v.play());
  await page.waitForFunction(() => {
    const player = document.querySelector("ytd-watch-flexy #movie_player");
    return player && !player.matches(".ad-showing, .ad-interrupting, .unstarted-mode")
      && player.querySelector("video.html5-main-video")?.currentTime > 0.5;
  }, null, { timeout: 60000 });
  console.log("Source", await main.evaluate(v => [v.videoWidth, v.videoHeight, v.currentSrc.split(":")[0]]));
  await install(page);
  await toggle(page);
  await state(page, "active");
  const frame = page.locator(canvas);
  assert.equal(await frame.count(), 1);
  assert.ok(await frame.evaluate(c => {
    const a = c.previousElementSibling.getBoundingClientRect(), b = c.getBoundingClientRect();
    return ["x", "y", "width", "height"].every(k => Math.abs(a[k] - b[k]) < 1);
  }));
  await main.hover({ force: true });
  await page.locator("#movie_player .ytp-fullscreen-button").first().click();
  await page.waitForFunction(() => !!document.fullscreenElement);
  await state(page, "active");
  assert.ok(await frame.evaluate(c => document.fullscreenElement.contains(c)));
  await page.evaluate(() => document.exitFullscreen());
  await state(page, "active");
  await toggle(page);
  assert.equal(await frame.count(), 0);
  console.log("P0, placement, container fullscreen and exit passed.");

  await installBeauty(page);
  const start = Date.now();
  await toggle(page);
  await page.locator(panel + " [data-state=active], " + panel + " [data-state=error]").waitFor();
  console.log(await page.locator(panel + " p").textContent(), Date.now() - start, "ms");
  if (await page.locator(panel + " [data-state=error]").count()) {
    assert.ok(workerBlocked, "Unexpected failure unrelated to the site's Worker CSP");
    assert.equal(await frame.count(), 0);
    const time = await main.evaluate(v => v.currentTime);
    await page.waitForFunction(t => document.querySelector("#movie_player .html5-main-video").currentTime > t + 0.4, time);
    await page.getByLabel("精准面部").uncheck();
    await state(page, "active");
    assert.ok(await frame.isVisible());
    await main.evaluate(v => v.pause());
    await page.getByLabel("肤色提亮", { exact: true }).press("End");
    await state(page, "active");
    await main.evaluate(v => v.play());
    await toggle(page);
    assert.equal(await page.locator(panel).count(), 0);
    console.log("AI blocked by Worker CSP. Original playback, manual basic mode and cleanup verified.");
    if (process.env.REQUIRE_BEAUTY === "1") assert.fail("YouTube beauty unavailable");
  } else {
    await main.evaluate(v => { v.currentTime = 22; });
    await page.waitForFunction(() => document.querySelector("#movie_player .html5-main-video").currentTime > 22.4);
    await page.locator(panel + " [data-state=active]").waitFor();
    assert.equal(await frame.count(), 1);
    await toggle(page);
    assert.equal(await page.locator("[data-pottrace]").count(), 0);
    console.log("Beauty, seek and close passed.");
  }
} finally {
  await browser.close();
}
