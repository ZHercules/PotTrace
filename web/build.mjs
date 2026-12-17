import { build } from "esbuild";
import { readFile } from "node:fs/promises";
import { fileURLToPath } from "node:url";
import { matchPatterns } from "./src/sites/registry.js";
import { resources } from "./resources.mjs";

const read = file => readFile(new URL(file, import.meta.url), "utf8");
const manifest = JSON.parse(await read("package.json"));
const hashes = Object.fromEntries(Object.entries(resources).map(([key, asset]) => [key, asset.sha256]));

for (const probe of [true, false]) {
  const banner = [
    "// ==UserScript==",
    "// @name         PotTrace 网页美颜" + (probe ? " · 读帧验证" : ""),
    "// @namespace    https://github.com/ZHercules/PotTrace",
    "// @version      " + manifest.version,
    "// @description  " + (probe ? "手动验证普通点播视频的 WebGL2 原画复制、局部着色与回退。"
      : "通过篡改猴菜单添加或删除当前站点，手动开启本机视频美颜与美体。"),
    ...(probe ? matchPatterns() : ["https://*/*"]).map(pattern => "// @match        " + pattern),
    "// @noframes",
    "// @sandbox      DOM",
    "// @run-at       document-idle",
    "// @grant        GM_registerMenuCommand",
    ...probe ? [] : [
      "// @grant        GM_unregisterMenuCommand",
      "// @grant        GM_getValue",
      "// @grant        GM_setValue",
      "// @grant        GM_addValueChangeListener",
      "// @grant        GM_getResourceURL",
      // With both models embedded Tampermonkey exceeds Edge's 64 MiB IPC limit.
      ...Object.entries(resources).filter(([, asset]) => !asset.lazy).map(([key, asset]) =>
        "// @resource     " + key + " " + asset.url + "#sha256=" + asset.sha256)
    ],
    "// ==/UserScript=="
  ].join("\n");

  await build({
    absWorkingDir: fileURLToPath(new URL(".", import.meta.url)),
    entryPoints: ["src/main.js"],
    outfile: probe ? "dist/pottrace-p0.user.js" : "dist/pottrace.user.js",
    banner: { js: banner },
    alias: { "#mode": probe ? "./src/probe.js" : "./src/beauty.js" },
    define: {
      PROBE: JSON.stringify(probe),
      MODEL_SIZES: JSON.stringify(Object.fromEntries(Object.entries(resources)
        .filter(([,asset]) => asset.size).map(([key,asset]) => [key,asset.size]))),
      REMOTE: JSON.stringify(Object.fromEntries(Object.entries(resources)
        .filter(([,asset]) => asset.lazy).map(([key,asset]) => [key,asset.url]))),
      PERSON_SOURCE: JSON.stringify((await read("src/person-worker.js")).replaceAll("\r\n", "\n")),
      RESOURCE_HASHES: JSON.stringify(hashes),
      POSE_SOURCE: JSON.stringify((await read("src/pose-worker.js")).replaceAll("\r\n", "\n")),
      WORKER_SOURCE: JSON.stringify((await read("src/face-worker.js")).replaceAll("\r\n", "\n"))
    },
    loader: { ".frag": "text" },
    bundle: true, format: "iife", charset: "utf8", target: "chrome120"
  });
}
