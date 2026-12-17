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
      : "手动启用单脸局部磨皮和肤色提亮。MediaPipe 在本机处理，按住可对比原画。"),
    ...matchPatterns().map(pattern => "// @match        " + pattern),
    "// @noframes",
    "// @sandbox      DOM",
    "// @run-at       document-idle",
    "// @grant        GM_registerMenuCommand",
    ...probe ? [] : [
      "// @grant        GM_getResourceURL",
      ...Object.entries(resources).map(([key, asset]) =>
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
      RESOURCE_HASHES: JSON.stringify(hashes),
      WORKER_SOURCE: JSON.stringify((await read("src/face-worker.js")).replaceAll("\r\n", "\n"))
    },
    bundle: true, format: "iife", charset: "utf8", target: "chrome120"
  });
}
