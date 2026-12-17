import { createHash } from "node:crypto";
import { readFile } from "node:fs/promises";
import { resources } from "../resources.mjs";

export const portrait = {
  url: "https://raw.githubusercontent.com/scikit-image/scikit-image/v0.22.0/skimage/data/astronaut.png",
  sha256: "88431cd9653ccd539741b555fb0a46b61558b301d4110412b5bc28b5e3ea6cb5"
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

export async function installBeauty(page) {
  const script = await readFile(new URL("../dist/pottrace.user.js", import.meta.url), "utf8");
  const cache = {};
  for (const [name, spec] of Object.entries(resources)) cache[name] = await asset(spec);
  await page.evaluate(data => {
    window.testResources = Object.fromEntries(Object.entries(data).map(([name, value]) =>
      [name, URL.createObjectURL(new Blob([Uint8Array.fromBase64(value)]))]));
  }, cache);
  await page.evaluate(`(() => {
    function GM_getResourceURL(name) { return window.testResources[name]; }
    function GM_registerMenuCommand(name, fn) { window.togglePotTrace = fn; }
    ${script}
  })()`);
}
