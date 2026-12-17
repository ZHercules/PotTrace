import { createHash } from "node:crypto";
import { readFile } from "node:fs/promises";
import { resources } from "../resources.mjs";

export const portrait = {
  url: "https://raw.githubusercontent.com/scikit-image/scikit-image/v0.22.0/skimage/data/astronaut.png",
  sha256: "88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5"
};

export const body = {
  url: "https://storage.googleapis.com/mediapipe-assets/pose.jpg",
  sha256: "c8a830ed683c0276d713dd5aeda28f415f10cd6291972084a40d0d8b934ed62b"
};
export const otherPortrait = {
  url:"https://raw.githubusercontent.com/matplotlib/matplotlib/v3.9.2/lib/matplotlib/mpl-data/sample_data/grace_hopper.jpg",
  sha256:"a8ca6d734765703b09728ab47fe59f473d93ae3967fc24c7c0288c3c7adb7130"
};

export async function asset({ url, sha256 }) {
  const local = url.includes("tasks-vision@") ?
    "../node_modules/@mediapipe/tasks-vision/" + url.split("1.4.0/")[1] :
    "../../.tools/beauty-runtime/" + url.split("/").pop();
  const data = await readFile(new URL(local, import.meta.url)).catch(async error => {
    if (error.code !== "ENOENT") throw error;
    const response = await fetch(url);
    if (!response.ok) throw new Error("Failed to load " + url);
    return Buffer.from(await response.arrayBuffer());
  });
  if (createHash("sha256").update(data).digest("hex") !== sha256) {
    throw new Error("Unexpected content for " + url);
  }
  return data.toString("base64");
}

export async function installBeauty(page, registered = true, localPose = true, person = false) {
  const script = await readFile(new URL("../dist/pottrace.user.js", import.meta.url), "utf8");
  const cache = {};
  const lazy = {};
  for (const [name, spec] of Object.entries(resources)) {
    if (!person && ["ort","ortWasm","sface"].includes(name)) continue;
    if (person === "remote" && ["ortWasm","sface"].includes(name)) continue;
    cache[name] = await asset(spec);
    if (spec.lazy && (name!=="pose" || localPose)) lazy[spec.url]=name;
  }
  await page.evaluate(data => {
    window.testResources = Object.fromEntries(Object.entries(data).map(([name, value]) =>
      [name, URL.createObjectURL(new Blob([Uint8Array.fromBase64(value)]))]));
  }, cache);
  await page.evaluate(`(() => {
    const local = ${JSON.stringify(lazy)};
    const fetch = (url, options) => window.fetch(local[url] ? window.testResources[local[url]] : url, options);
    function GM_getResourceURL(name) { return window.testResources[name]; }
    window.menus = new Map();
    window.saved = {};
    function GM_getValue(key, fallback) { return window.saved[key] ?? fallback; }
    function GM_setValue(key, value) { window.saved[key] = value; }
    function GM_addValueChangeListener(key, fn) {
      window.remoteSites = sites => {
        const old = window.saved[key];
        window.saved[key] = sites;
        fn(key, old, sites, true);
      };
    }
    function GM_registerMenuCommand(name, fn) {
      window.menus.set(name, fn);
      if (name.includes("开启")) window.togglePotTrace = fn;
      return name;
    }
    function GM_unregisterMenuCommand(id) { window.menus.delete(id); }
    ${script}
  })()`);
  if (registered) await page.evaluate(() => window.menus.get("PotTrace · 添加当前站点")?.());
}
