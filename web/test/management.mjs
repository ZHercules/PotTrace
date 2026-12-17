import assert from "node:assert/strict";
import test from "node:test";
import { readFile } from "node:fs/promises";
import { browserName, canvas, launch, panel, state, toggle } from "./browser.mjs";
import { asset, portrait, installBeauty } from "./assets.mjs";

const fixture = await readFile(new URL("fixture.html", import.meta.url), "utf8");

test(browserName + " | manual site registration, generic HTML5 player and immediate removal", async t => {
  const browser = await launch();
  t.after(() => browser.close());
  const page = await browser.newPage();
  await page.route("**/*", route => route.fulfill({ contentType: "text/html", body: fixture }));
  await page.goto("https://player.example.test:8443/view?secret=test");
  await installBeauty(page, false);
  const commands = () => page.evaluate(() => [...window.menus.keys()]);
  const manage = () => page.evaluate(() => [...window.menus].find(([key]) => key.includes("当前站点"))[1]());
  assert.deepEqual(await commands(), ["PotTrace · 添加当前站点"]);
  assert.equal(await page.locator(panel).count(), 0);
  await manage();
  assert.deepEqual(await page.evaluate(() => Object.values(window.saved)), [["https://player.example.test:8443"]]);
  assert.equal((await commands()).length, 2);
  assert.equal(page.workers().length, 0);
  assert.equal(await page.locator(panel).count(), 0);
  await page.mouse.click(10, 10);
  await page.evaluate(async data => {
    await window.record(data);
    document.querySelector("video").pause();
  }, await asset(portrait));
  await toggle(page);
  await state(page, "active");
  await manage();
  assert.equal(await page.locator(canvas + "," + panel).count(), 0);
  assert.deepEqual(await commands(), ["PotTrace · 添加当前站点"]);
  await manage();
  await toggle(page);
  await state(page, "active");
  await page.evaluate(() => window.remoteSites([]));
  assert.equal(await page.locator(panel).count(), 0);
  assert.deepEqual(await commands(), ["PotTrace · 添加当前站点"]);
});
