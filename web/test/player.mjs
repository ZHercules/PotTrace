import assert from "node:assert/strict";
import test from "node:test";
import { readFile } from "node:fs/promises";
import { browserName, canvas, gpu, install, launch, panel, state, toggle } from "./browser.mjs";

const fixture = await readFile(new URL("fixture.html", import.meta.url), "utf8");
const cases = [
  { name: "Bilibili", url: "https://www.bilibili.com/video/av170001/", html: fixture, next: "?p=2" },
  { name: "YouTube", url: "https://www.youtube.com/watch?v=abcdefghijk", next: "?v=zzzzzzzzzzz",
    html: fixture.replaceAll("bilibili-player", "movie_player")
      .replaceAll("bpx-player-video-wrap", "html5-video-container")
      .replace('<div id="movie_player">', '<ytd-watch-flexy><div id="movie_player">')
      .replace("<video loop", '<video class="html5-main-video" loop')
      .replace('<video id="preview" hidden>', '</ytd-watch-flexy><video id="preview" class="html5-main-video">') }
];
const video = "video[loop]";

async function samples(page) {
  const png = await page.screenshot({ clip: { x: 0, y: 0, width: 640, height: 480 } });
  return page.evaluate(async data => {
    const image = await createImageBitmap(new Blob([Uint8Array.fromBase64(data)], { type: "image/png" }));
    const ctx = document.createElement("canvas").getContext("2d");
    ctx.canvas.width = image.width;
    ctx.canvas.height = image.height;
    ctx.drawImage(image, 0, 0);
    return [[320, 240], [320, 20], [320, 100], [60, 280], [140, 390]]
      .map(([x, y]) => [...ctx.getImageData(x, y, 1, 1).data].slice(0, 3));
  }, png.toString("base64"));
}

function same(actual, expected) {
  assert.ok(actual.every((v, i) => Math.abs(v - expected[i]) <= 5), JSON.stringify({ actual, expected }));
}

for (const { name, url, html, next } of cases) test(browserName + " | " + name + " player lifecycle", async t => {
  const browser = await launch();
  t.after(() => browser.close());
  const page = await browser.newPage();
  page.setDefaultTimeout(6000);
  const errors = [];
  page.on("pageerror", error => errors.push(error.message));
  let recording;
  await page.route("**/*", route => {
    const address = route.request().url();
    if (address === url) return route.fulfill({ contentType: "text/html", body: html });
    if (address === "https://media.invalid/movie.webm") {
      return route.fulfill({ contentType: "video/webm", body: Buffer.from(recording, "base64") });
    }
    return route.abort();
  });
  await page.goto(url);
  t.diagnostic(browser.version() + " | " + await gpu(page));
  await install(page);
  assert.equal(await page.locator("[data-pottrace]").count(), 0);
  await page.mouse.click(10, 10);
  recording = await page.evaluate(() => window.record());
  const main = page.locator(video);
  const frame = page.locator(canvas);

  await t.test("manual activation, original copy, tint, letterboxing, controls and comparison", async () => {
    await main.evaluate(v => v.pause());
    const baseline = await samples(page);
    await toggle(page);
    await state(page, "active");
    assert.equal(await frame.count(), 1);
    assert.equal(await frame.evaluate(el => getComputedStyle(el).pointerEvents), "none");
    assert.equal(await page.evaluate(() => document.elementFromPoint(320, 240).tagName), "VIDEO");
    const tinted = await samples(page);
    assert.ok(tinted[0][1] > baseline[0][1] + 40, JSON.stringify({ tinted, baseline }));
    for (let i = 1; i < baseline.length; ++i) same(tinted[i], baseline[i]);
    same(tinted[4], [255, 255, 0]);
    const copy = page.getByLabel("仅复制原帧");
    await copy.check();
    const copied = await samples(page);
    copied.forEach((p, i) => same(p, baseline[i]));
    await copy.uncheck();
    await page.getByRole("button", { name: "按住看原画" }).hover();
    await page.mouse.down();
    await state(page, "original");
    assert.equal(await frame.isVisible(), false);
    await page.mouse.up();
    await state(page, "active");
    await page.getByLabel("局部着色").press("Home");
    await state(page, "original");
    assert.equal(await frame.isVisible(), false);
    await page.getByLabel("局部着色").press("End");
    await state(page, "active");
    same((await samples(page))[0], [0, 219, 199]);
  });

  await t.test("seeking, playback, audio state, fullscreen round trip", async () => {
    await main.evaluate(v => { v.currentTime = 0.7; });
    await page.waitForFunction(() => !document.querySelector("video").seeking);
    await state(page, "active");
    const position = await main.evaluate(v => v.currentTime);
    assert.ok(Math.abs(position - 0.7) < 0.1, "seek ended at " + position);
    await main.evaluate(v => v.play());
    await page.waitForFunction(() => document.querySelector("video").currentTime > 1.0);
    assert.deepEqual(await main.evaluate(v => [v.paused, v.volume, v.muted]), [false, 0.35, false]);
    await page.evaluate(() => document.querySelector("#bilibili-player, #movie_player").requestFullscreen());
    await state(page, "active");
    assert.ok(await frame.evaluate(el => document.fullscreenElement.contains(el)));
    assert.ok(await page.locator(panel).evaluate(el => document.fullscreenElement.contains(el)));
    await page.evaluate(() => document.exitFullscreen());
    await main.evaluate(v => v.requestFullscreen());
    await frame.waitFor({ state: "detached" });
    await page.evaluate(() => document.exitFullscreen());
    await state(page, "active");
  });

  await t.test("ambiguity, replacement, navigation, repeated toggles and context loss", async () => {
    await main.evaluate(v => v.after(v.cloneNode()));
    await frame.waitFor({ state: "detached" });
    await main.first().evaluate(v => v.remove());
    await state(page, "active");
    assert.equal(await frame.count(), 1);
    const player = page.locator("#bilibili-player, #movie_player");
    await player.evaluate(el => el.classList.add("ad-showing"));
    await frame.waitFor({ state: "detached" });
    await player.evaluate(el => el.classList.remove("ad-showing"));
    await state(page, "active");
    const first = await frame.elementHandle();
    await page.evaluate(next => history.pushState({}, "", next), next);
    await first.waitForElementState("hidden");
    await state(page, "active");
    assert.equal(await frame.count(), 1);
    await frame.evaluate(el => el.getContext("webgl2").getExtension("WEBGL_lose_context").loseContext());
    await state(page, "error");
    assert.equal(await frame.count(), 0);
    await page.getByRole("button", { name: "关闭" }).click();
    for (let i = 0; i < 3; ++i) {
      await toggle(page);
      await state(page, "active");
      await toggle(page);
      assert.equal(await page.locator("[data-pottrace]").count(), 0);
    }
  });

  await t.test("a playable cross-origin video without CORS stays on the original player", async () => {
    await main.evaluate(async v => {
      v.src = "https://media.invalid/movie.webm";
      await v.play();
    });
    await toggle(page);
    await state(page, "error");
    assert.equal(await frame.count(), 0);
    assert.deepEqual(await main.evaluate(v => [v.paused, v.crossOrigin, v.src]),
      [false, null, "https://media.invalid/movie.webm"]);
    await page.evaluate(() => history.pushState({}, "", "/"));
    await page.locator(panel).waitFor({ state: "detached" });
  });

  assert.deepEqual(errors, []);
});
