import { chromium } from "playwright-core";
import { readFile } from "node:fs/promises";

export const script = await readFile(new URL("../dist/pottrace-p0.user.js", import.meta.url), "utf8");
export const panel = '[data-pottrace="panel"]';
export const canvas = 'canvas[data-pottrace="frame"]';

const channel = process.env.POTTRACE_BROWSER || "chrome";
if (!["chrome", "msedge"].includes(channel)) throw new Error("Use POTTRACE_BROWSER=chrome or msedge");
export const browserName = channel === "msedge" ? "Edge" : "Chrome";

export function launch() {
  return chromium.launch({
    channel,
    headless: true,
    chromiumSandbox: true,
    ignoreDefaultArgs: ["--enable-unsafe-swiftshader"]
  });
}

// Exercise the published IIFE, supplying only the Tampermonkey menu API.
export async function install(page) {
  await page.evaluate(`(() => {
    function GM_registerMenuCommand(name, fn) { window.togglePotTrace = fn; }
    ${script}
  })()`);
}

export async function toggle(page) {
  await page.evaluate(() => window.togglePotTrace());
}

export async function state(page, name) {
  return page.locator(panel + ' [role=status][data-state="' + name + '"]').waitFor({ timeout: 6000 });
}

export async function gpu(page) {
  return page.evaluate(() => {
    const gl = document.createElement("canvas").getContext("webgl2");
    const ext = gl?.getExtension("WEBGL_debug_renderer_info");
    const name = ext && gl.getParameter(ext.UNMASKED_RENDERER_WEBGL);
    gl?.getExtension("WEBGL_lose_context")?.loseContext();
    return name;
  });
}
