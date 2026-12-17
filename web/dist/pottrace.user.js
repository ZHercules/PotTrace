// ==UserScript==
// @name         PotTrace 网页美颜
// @namespace    https://github.com/ZHercules/PotTrace
// @version      0.1.0
// @description  手动启用单脸局部磨皮和肤色提亮。MediaPipe 在本机处理，按住可对比原画。
// @match        https://www.bilibili.com/video/*
// @match        https://www.youtube.com/watch*
// @noframes
// @sandbox      DOM
// @run-at       document-idle
// @grant        GM_registerMenuCommand
// @grant        GM_getResourceURL
// @resource     vision https://cdn.jsdelivr.net/npm/@mediapipe/tasks-vision@1.4.0/vision_bundle.js#sha256=245ac2d460ffe5aacc2d84fcb86a615bda69f98fb30eda9e69c14b108dc04da6
// @resource     loader https://cdn.jsdelivr.net/npm/@mediapipe/tasks-vision@1.4.0/wasm/vision_wasm_internal.js#sha256=6923fb81cd329cc178bf6431810b075a5318ed82d4727ed0c14b99b4657159bb
// @resource     wasm https://cdn.jsdelivr.net/npm/@mediapipe/tasks-vision@1.4.0/wasm/vision_wasm_internal.wasm#sha256=f576c8eb51efd419e700b13c5802cfb9df1d150e1ada442a73eb1194bb2683e3
// @resource     model https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task#sha256=64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff
// ==/UserScript==
(() => {
  var __defProp = Object.defineProperty;
  var __export = (target, all) => {
    for (var name in all)
      __defProp(target, name, { get: all[name], enumerable: true });
  };

  // <define:RESOURCE_HASHES>
  var define_RESOURCE_HASHES_default = { vision: "245ac2d460ffe5aacc2d84fcb86a615bda69f98fb30eda9e69c14b108dc04da6", loader: "6923fb81cd329cc178bf6431810b075a5318ed82d4727ed0c14b99b4657159bb", wasm: "f576c8eb51efd419e700b13c5802cfb9df1d150e1ada442a73eb1194bb2683e3", model: "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff" };

  // src/adapters/shared.js
  function visibleVideo(v) {
    return v instanceof HTMLVideoElement && v.checkVisibility({ opacityProperty: true, visibilityProperty: true }) && v.clientWidth && v.clientHeight;
  }
  function watchPlayer(selector, onChange) {
    const events = new AbortController();
    const options = { signal: events.signal };
    window.addEventListener("popstate", onChange, options);
    window.navigation?.addEventListener("navigatesuccess", onChange, options);
    const relevant = selector + ", video";
    const touchesPlayer = (node) => node.nodeType === 1 && (node.matches(relevant) || node.querySelector(relevant));
    const observer = new MutationObserver((records) => {
      const changed = records.some((record) => record.type === "attributes" ? record.target.matches(relevant) : [...record.addedNodes, ...record.removedNodes].some(touchesPlayer));
      if (changed) onChange();
    });
    observer.observe(document.documentElement, {
      subtree: true,
      childList: true,
      attributeFilter: ["class", "style", "src", "hidden", "video-id"]
    });
    return () => {
      events.abort();
      observer.disconnect();
    };
  }

  // src/adapters/bilibili.js
  var playerSelector = "#bilibili-player";
  var wrapSelector = ".bpx-player-video-wrap";
  function playerKey(url) {
    return url.pathname + "?" + (url.searchParams.get("p") || "1");
  }
  function resolve() {
    const players = document.querySelectorAll(playerSelector);
    if (players.length !== 1) return null;
    const root = players[0];
    if (root.matches(".bpx-state-ad, .ad-showing") || root.querySelector(".bpx-state-ad, .ad-showing")) {
      return null;
    }
    const videos = [...root.querySelectorAll(wrapSelector + " > video")].filter(visibleVideo);
    if (videos.length !== 1) return null;
    const video = videos[0];
    return { video, mount: video.parentElement, root, key: playerKey(new URL(location.href)) };
  }
  var bilibili = {
    origin: "https://www.bilibili.com",
    prefix: "/video/",
    accepts: (path) => /^(?:BV[a-zA-Z0-9]{10}|av[1-9]\d*)\/?$/.test(path),
    capabilities: { containerFullscreen: true },
    resolve,
    watch: (onChange) => watchPlayer("#bilibili-player, .bpx-player-container, .bpx-player-video-wrap", onChange)
  };

  // src/adapters/youtube.js
  function resolve2() {
    const players = document.querySelectorAll("ytd-watch-flexy #movie_player");
    if (players.length !== 1) return null;
    const root = players[0];
    if (root.matches(".ad-showing, .ad-interrupting, .ytp-live, .ytp-player-minimized, .unstarted-mode, .ended-mode")) {
      return null;
    }
    const videos = [...root.querySelectorAll(".html5-video-container > video.html5-main-video")].filter(visibleVideo);
    if (videos.length !== 1) return null;
    const video = videos[0];
    const key = new URL(location.href).searchParams.get("v");
    const loaded = root.closest("ytd-watch-flexy").getAttribute("video-id");
    if (loaded && loaded !== key) return null;
    return { video, mount: video.parentElement, root, key };
  }
  var youtube = {
    origin: "https://www.youtube.com",
    prefix: "/watch",
    accepts: (path, url) => !path && /^[a-zA-Z0-9_-]{11}$/.test(url.searchParams.get("v") || ""),
    capabilities: { containerFullscreen: true },
    resolve: resolve2,
    watch(onChange) {
      const stop = watchPlayer("ytd-watch-flexy, #movie_player, .html5-video-container", onChange);
      document.addEventListener("yt-navigate-finish", onChange);
      return () => {
        document.removeEventListener("yt-navigate-finish", onChange);
        stop();
      };
    }
  };

  // src/sites/registry.js
  var sites = [bilibili, youtube];
  function matches(site2, url) {
    return url.origin === site2.origin && url.pathname.startsWith(site2.prefix) && site2.accepts(url.pathname.slice(site2.prefix.length), url);
  }

  // src/overlay.js
  function createOverlay({ video, mount }, onResize) {
    const canvas = document.createElement("canvas");
    canvas.dataset.pottrace = "frame";
    canvas.setAttribute("aria-hidden", "true");
    canvas.style.cssText = "position:absolute;display:block;pointer-events:none;visibility:hidden;margin:0;border:0;padding:0;max-width:none;max-height:none";
    video.after(canvas);
    function align() {
      const style = getComputedStyle(video);
      if (!video.isConnected || canvas.parentElement !== mount || !video.offsetWidth || !video.offsetHeight || video.offsetParent !== canvas.offsetParent || style.transform !== "none" || video.clientWidth !== video.offsetWidth || video.clientHeight !== video.offsetHeight) {
        return false;
      }
      Object.assign(canvas.style, {
        left: video.offsetLeft + "px",
        top: video.offsetTop + "px",
        width: video.offsetWidth + "px",
        height: video.offsetHeight + "px",
        objectFit: style.objectFit,
        objectPosition: style.objectPosition,
        borderRadius: style.borderRadius,
        zIndex: style.zIndex
      });
      return true;
    }
    const resize = new ResizeObserver(onResize);
    resize.observe(video);
    resize.observe(mount);
    return {
      canvas,
      align,
      show(visible) {
        canvas.style.visibility = visible ? "visible" : "hidden";
      },
      dispose() {
        resize.disconnect();
        canvas.remove();
      }
    };
  }

  // src/frame-source.js
  function followFrames(video, draw, clear, fail) {
    const events = new AbortController();
    const on = (name, fn) => video.addEventListener(name, fn, { signal: events.signal });
    let generation = 0;
    let callback;
    let lastTime;
    function invalidate() {
      generation++;
      if (callback != null) video.cancelVideoFrameCallback(callback);
      callback = void 0;
      lastTime = void 0;
      clear();
    }
    function render(mediaTime = video.currentTime) {
      if (events.signal.aborted) return;
      if (video.mediaKeys || video.error) return fail();
      if (video.seeking || video.readyState < 2 || !video.videoWidth || !video.videoHeight) {
        clear();
        return;
      }
      try {
        draw(mediaTime);
        lastTime = mediaTime;
      } catch {
        fail();
      }
    }
    function next() {
      if (events.signal.aborted || callback != null) return;
      const current = generation;
      callback = video.requestVideoFrameCallback((_, frame) => {
        if (current !== generation) return;
        callback = void 0;
        render(frame.mediaTime);
        next();
      });
    }
    function refresh() {
      render();
      next();
    }
    on("seeking", invalidate);
    on("emptied", invalidate);
    on("loadstart", invalidate);
    on("seeked", refresh);
    on("loadeddata", refresh);
    on("playing", refresh);
    on("pause", () => render());
    on("resize", () => render());
    on("error", fail);
    on("encrypted", fail);
    on("timeupdate", () => {
      if (lastTime != null && Math.abs(video.currentTime - lastTime) > 0.4) clear();
    });
    return {
      refresh,
      stop() {
        events.abort();
        invalidate();
      }
    };
  }

  // src/panel.js
  var css = `
  :host { all: initial; position: fixed; right: 18px; top: 76px; z-index: 2147483647; color-scheme: dark; }
  section { box-sizing: border-box; width: min(260px, 95vw); padding: 16px; border-radius: 14px;
    color: #f5f7fb; background: #17202bf5; border: 1px solid #ffffff21; box-shadow: 0 8px 32px #0004;
    font: 14px/1.5 system-ui, "Microsoft YaHei", sans-serif; }
  header, label, div { display: flex; align-items: center; gap: 6px; }
  header, div { justify-content: space-between; }
  button { color: inherit; font: inherit; border: 0; border-radius: 8px; padding: 4px 8px; background: #ffffff14; cursor: pointer; }
  button:hover, button:focus-visible { background: #ffffff26; }
  .compare { width: 100%; padding: 8px; margin-top: 12px; touch-action: none; user-select: none; }
  button:active { color: #70e9d3; }
  p { margin: 6px 0 14px; color: #88e5d7; font-size: 13px; }
  p[data-state="error"] { color: #ffc9a8; }
  input { accent-color: #59d6c2; margin: 0; }
  input[type="range"] { display: block; width: 100%; margin: 6px 0 12px; }
  output { color: #c2ceda; font-variant-numeric: tabular-nums; }
`;
  function createPanel(mode, update, close) {
    const host = document.createElement("div");
    host.dataset.pottrace = "panel";
    const shadow = host.attachShadow({ mode: "open" });
    function add(parent, tag, text = "") {
      const node = document.createElement(tag);
      node.textContent = text;
      parent.append(node);
      return node;
    }
    add(shadow, "style", css);
    const section = add(shadow, "section");
    const header = add(section, "header");
    add(header, "strong", "PotTrace · " + mode.title);
    add(header, "button", "关闭").onclick = close;
    const message = add(section, "p");
    message.setAttribute("role", "status");
    const values = {};
    for (const [id, name, value] of mode.controls) {
      const row = add(section, "div");
      const label = add(row, "label");
      values[id] = value;
      if (typeof value === "boolean") {
        const input = add(label, "input");
        input.type = "checkbox";
        label.append(name);
        input.onchange = () => {
          values[id] = input.checked;
          update();
        };
      } else {
        label.textContent = name;
        label.htmlFor = id;
        const output = add(row, "output", value + "%");
        const slider = add(section, "input");
        Object.assign(slider, { type: "range", id, min: "0", max: "100", value });
        slider.oninput = () => {
          output.value = slider.value + "%";
          values[id] = slider.valueAsNumber;
          update();
        };
      }
    }
    const compare = add(section, "button", "按住看原画");
    compare.className = "compare";
    let holding = false;
    function hold(active) {
      if (holding === active) return;
      holding = active;
      update();
    }
    compare.onpointerdown = (event) => {
      if (event.button !== 0) return;
      compare.setPointerCapture(event.pointerId);
      hold(true);
    };
    const release = () => hold(false);
    compare.onpointerup = compare.onpointercancel = compare.onlostpointercapture = compare.onblur = release;
    compare.onkeydown = compare.onkeyup = (event) => {
      if (event.key !== " " && event.key !== "Enter") return;
      event.preventDefault();
      hold(event.type === "keydown");
    };
    section.onkeydown = section.onkeyup = (event) => event.stopPropagation();
    window.addEventListener("blur", release);
    return {
      get settings() {
        return holding || !Object.values(values).some(Boolean) ? null : values;
      },
      status(state, text) {
        if (message.dataset.state === state && message.textContent === text) return;
        message.dataset.state = state;
        message.textContent = text;
      },
      mount(root) {
        if (host.parentElement !== root) root.append(host);
      },
      dispose() {
        window.removeEventListener("blur", release);
        host.remove();
      }
    };
  }

  // src/controller.js
  function start(site2, mode, onClose) {
    const events = new AbortController();
    let session;
    let failed = false;
    const panel = createPanel(mode, refresh, close);
    const unwatch = site2.watch(reconcile);
    function detach() {
      if (!session) return;
      session.frames?.stop();
      session.overlay.dispose();
      session.effect?.dispose();
      session = void 0;
    }
    function close() {
      events.abort();
      unwatch();
      detach();
      panel.dispose();
      onClose();
    }
    function fail(reason) {
      failed = true;
      detach();
      const detail = typeof reason === "string" ? "（" + reason + "）" : "";
      panel.status("error", "当前视频无法处理" + detail + "，已恢复原画");
    }
    function refresh() {
      session?.frames.refresh();
    }
    function attach(target) {
      const { video } = target;
      const overlay = createOverlay(target, reconcile);
      const current = { ...target, overlay };
      session = current;
      function clear() {
        overlay.show(false);
        current.effect?.reset?.();
        panel.status("waiting", "等待可用画面");
      }
      function draw(mediaTime) {
        const settings = panel.settings;
        if (!settings) {
          overlay.show(false);
          panel.status("original", "原播放器画面");
          return;
        }
        const [state, message] = current.effect.render(mediaTime, settings);
        overlay.show(state === "active");
        panel.status(state, message);
      }
      function failedFrame(reason) {
        if (session === current) fail(reason);
      }
      overlay.canvas.addEventListener("webglcontextlost", failedFrame, { once: true });
      current.effect = mode.createEffect(overlay.canvas, video, refresh, failedFrame);
      current.frames = followFrames(video, draw, clear, failedFrame);
    }
    function reconcile() {
      if (events.signal.aborted) return;
      if (!matches(site2, new URL(location.href))) return close();
      const full = document.fullscreenElement;
      panel.mount(full && !(full instanceof HTMLVideoElement) ? full : document.body);
      if (failed) return;
      try {
        const target = site2.resolve();
        if (!target || document.pictureInPictureElement || full && (!site2.capabilities.containerFullscreen || !full.contains(target.mount) || !(full.contains(target.root) || target.root.contains(full)))) {
          detach();
          panel.status("waiting", "等待可用的主视频，保持原画");
          return;
        }
        if (!session || session.key !== target.key || session.video !== target.video || session.mount !== target.mount || !session.overlay.canvas.isConnected) {
          detach();
          attach(target);
        }
        if (!session.overlay.align()) {
          detach();
          panel.status("waiting", "无法对齐视频，保持原画");
          return;
        }
        refresh();
      } catch {
        fail();
      }
    }
    const options = { signal: events.signal, capture: true };
    for (const event of ["fullscreenchange", "enterpictureinpicture", "leavepictureinpicture"]) {
      document.addEventListener(event, reconcile, options);
    }
    window.addEventListener("resize", reconcile, options);
    window.addEventListener("pagehide", close, options);
    reconcile();
    return close;
  }

  // src/beauty.js
  var beauty_exports = {};
  __export(beauty_exports, {
    controls: () => controls,
    createEffect: () => createEffect,
    title: () => title
  });

  // src/renderer.js
  var vertex = `#version 300 es
out vec2 uv;
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}`;
  function compile(gl, program, type, source) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
    gl.deleteShader(shader);
  }
  function createRenderer(canvas, fragment2, setup2) {
    const gl = canvas.getContext("webgl2", { alpha: false, antialias: false, depth: false });
    if (!gl) throw new Error("WebGL2 unavailable");
    const program = gl.createProgram();
    const textures = [];
    function texture(unit) {
      const handle = gl.createTexture();
      textures.push(handle);
      gl.activeTexture(unit);
      gl.bindTexture(gl.TEXTURE_2D, handle);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    }
    function dispose() {
      for (const handle of textures) gl.deleteTexture(handle);
      gl.deleteProgram(program);
      gl.getExtension("WEBGL_lose_context")?.loseContext();
    }
    try {
      let draw = function(video, settings) {
        if (canvas.width !== video.videoWidth || canvas.height !== video.videoHeight) {
          canvas.width = video.videoWidth;
          canvas.height = video.videoHeight;
          gl.viewport(0, 0, canvas.width, canvas.height);
        }
        gl.activeTexture(gl.TEXTURE0);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, video);
        bind(settings);
        gl.drawArrays(gl.TRIANGLES, 0, 3);
        if (gl.isContextLost() || gl.getError() !== gl.NO_ERROR) throw new Error("Frame unavailable");
      };
      compile(gl, program, gl.VERTEX_SHADER, vertex);
      compile(gl, program, gl.FRAGMENT_SHADER, fragment2);
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
      gl.useProgram(program);
      texture(gl.TEXTURE0);
      const bind = setup2(gl, program, texture);
      return { draw, dispose };
    } catch (error) {
      dispose();
      throw error;
    }
  }

  // src/face-tracker.js
  var interval = 1e3 / 12;
  var maxAge = 0.18;
  var workerPolicy;
  var pendingScript;
  function workerURL(url) {
    if (!globalThis.trustedTypes) return url;
    workerPolicy ??= trustedTypes.createPolicy("pottrace-face-worker", {
      createScriptURL(value) {
        if (value !== pendingScript) throw new TypeError("Unexpected worker URL");
        return value;
      }
    });
    pendingScript = url;
    try {
      return workerPolicy.createScriptURL(url);
    } finally {
      pendingScript = void 0;
    }
  }
  async function loadResource(name, hash, signal) {
    const url = GM_getResourceURL(name);
    if (!/^(blob:|data:)/.test(url)) throw new Error("Missing local resource");
    const bytes = await (await fetch(url, { signal })).arrayBuffer();
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
    const hex = Array.from(digest, (n) => n.toString(16).padStart(2, "0")).join("");
    if (hex !== hash) throw new Error("Resource checksum mismatch");
    return bytes;
  }
  function validResult(result, segment, mediaTime) {
    return result?.segment === segment && Math.abs(result.mediaTime - mediaTime) <= maxAge;
  }
  function createTracker(video, refresh, fail) {
    const abort = new AbortController();
    const urls = [];
    const input = new OffscreenCanvas(1, 1);
    const ctx = input.getContext("2d", { alpha: false });
    let worker, ready = false, busy = false, segment = 0, last, sent = -Infinity;
    let timeout = setTimeout(() => fail("模型加载超时"), 3e4);
    function blob(parts, type = "text/javascript") {
      const url = URL.createObjectURL(new Blob(parts, { type }));
      urls.push(url);
      return url;
    }
    function revoke() {
      for (const url of urls.splice(0)) URL.revokeObjectURL(url);
    }
    function receive({ data }) {
      if (abort.signal.aborted) return;
      clearTimeout(timeout);
      if (data.error) return fail(ready ? "人脸检测失败" : "模型初始化失败");
      if (data.ready) {
        ready = true;
        revoke();
        refresh();
        return;
      }
      busy = false;
      if (validResult(data, segment, video.currentTime)) last = data;
      if (video.paused || !last || !data.points) refresh();
    }
    async function load() {
      const files = {};
      await Promise.all(Object.entries(define_RESOURCE_HASHES_default).map(async ([name, hash]) => {
        files[name] = await loadResource(name, hash, abort.signal);
      }));
      if (abort.signal.aborted) return;
      const script = blob([files.vision, "\n", files.loader, "\n", '// Classic Worker, prefixed at runtime with the verified MediaPipe Vision IIFE.\nlet detector;\nself.onmessage = async ({ data }) => {\n  try {\n    if (data.model) {\n      detector = await Vision.FaceLandmarker.createFromOptions({\n        // ModuleFactory is already loaded in the verified Worker, no secondary importScripts.\n        wasmBinaryPath: data.wasm\n      }, {\n        baseOptions: { modelAssetBuffer: new Uint8Array(data.model), delegate: "CPU" },\n        // Independent samples prevent a track from surviving a seek or a cut.\n        runningMode: "IMAGE", numFaces: 1,\n        minFaceDetectionConfidence: 0.6, minFacePresenceConfidence: 0.6\n      });\n      self.postMessage({ ready: true });\n      return;\n    }\n    const { bitmap, segment, mediaTime } = data;\n    const face = detector.detect(bitmap).faceLandmarks[0];\n    const points = face ? new Float32Array(face.flatMap(p => [p.x, p.y])) : null;\n    self.postMessage({ segment, mediaTime, points }, points ? [points.buffer] : []);\n  } catch (error) {\n    self.postMessage({ error: error.name || "Error" });\n  } finally {\n    data.bitmap?.close();\n  }\n};\n']);
      worker = new Worker(workerURL(script), { name: "PotTrace Face" });
      worker.onerror = worker.onmessageerror = () => fail(ready ? "检测线程中断" : "检测线程无法启动");
      worker.onmessage = receive;
      worker.postMessage({
        model: files.model,
        wasm: blob([files.wasm], "application/wasm")
      }, [files.model]);
    }
    function submit(mediaTime) {
      const scale = Math.min(1, 448 / Math.max(video.videoWidth, video.videoHeight));
      const width = Math.max(1, Math.round(video.videoWidth * scale));
      const height = Math.max(1, Math.round(video.videoHeight * scale));
      if (input.width !== width || input.height !== height) {
        input.width = width;
        input.height = height;
      }
      ctx.drawImage(video, 0, 0, width, height);
      const bitmap = input.transferToImageBitmap();
      try {
        worker.postMessage({ bitmap, segment, mediaTime }, [bitmap]);
      } finally {
        bitmap.close();
      }
      busy = true;
      sent = performance.now();
      timeout = setTimeout(() => fail("人脸检测超时"), 5e3);
    }
    load().catch((error) => {
      if (!abort.signal.aborted) fail(error.name === "SecurityError" ? "检测线程无法启动" : "模型资源加载失败");
    });
    return {
      sample(mediaTime) {
        if (!ready) return void 0;
        const valid = validResult(last, segment, mediaTime);
        const due = video.paused ? !valid || Math.abs(last.mediaTime - mediaTime) > 1e-3 : performance.now() - sent >= interval;
        if (!busy && due) submit(mediaTime);
        return valid ? last.points : null;
      },
      reset() {
        segment++;
        last = void 0;
        sent = -Infinity;
      },
      dispose() {
        abort.abort();
        clearTimeout(timeout);
        worker?.terminate();
        revoke();
        last = void 0;
      }
    };
  }

  // src/skin-mask.js
  var oval = [
    10,
    338,
    297,
    332,
    284,
    251,
    389,
    356,
    454,
    323,
    361,
    288,
    397,
    365,
    379,
    378,
    400,
    377,
    152,
    148,
    176,
    149,
    150,
    136,
    172,
    58,
    132,
    93,
    234,
    127,
    162,
    21,
    54,
    103,
    67,
    109
  ];
  var features = [
    [70, 63, 105, 66, 107, 336, 296, 334, 293, 300, 263, 373, 374, 380, 362, 168, 133, 153, 145, 144, 33],
    [61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291, 375, 321, 405, 314, 17, 84, 181, 91, 146],
    [98, 2, 327, 326, 97]
  ];
  function makeMask(points, video) {
    if (points.length < 468 * 2 || !points.every(Number.isFinite)) return null;
    const scale = 448 / Math.max(video.videoWidth, video.videoHeight);
    const width = Math.round(video.videoWidth * scale);
    const height = Math.round(video.videoHeight * scale);
    const x = (id) => points[2 * id] * width;
    const y = (id) => points[2 * id + 1] * height;
    const distance = (a, b) => Math.hypot(x(a) - x(b), y(a) - y(b));
    const span = distance(33, 263);
    if (span < 15 || distance(234, 454) <= span || Math.min(distance(33, 133), distance(263, 362)) < span * 0.09) {
      return null;
    }
    const mask = new OffscreenCanvas(width, height);
    const ctx = mask.getContext("2d");
    ctx.fillStyle = "white";
    ctx.lineWidth = Math.max(2, span * 0.1);
    ctx.lineJoin = "round";
    function path(ids) {
      ctx.beginPath();
      for (const i of ids) ctx.lineTo(x(i), y(i));
      ctx.closePath();
    }
    path(oval);
    ctx.fill();
    ctx.globalCompositeOperation = "destination-out";
    ctx.stroke();
    for (const ids of features) {
      path(ids);
      ctx.fill();
      ctx.stroke();
    }
    return { mask, radius: Math.max(1, span * 0.035) };
  }

  // src/beauty.js
  var title = "网页美颜";
  var controls = [["smooth", "磨皮", 45], ["lift", "肤色提亮", 25]];
  var fragment = `#version 300 es
precision highp float;
uniform sampler2D source;
uniform sampler2D mask;
uniform vec2 strength;
uniform float radius;
in vec2 uv;
out vec4 color;

float skin(vec3 c) {
  float y = dot(c, vec3(.2126, .7152, .0722));
  vec2 chroma = vec2((c.b-y)/1.8556, (c.r-y)/1.5748);
  vec2 d = (chroma - vec2(-.083,.108)) / vec2(.115,.125);
  return (1. - smoothstep(.4, 1., dot(d,d))) * smoothstep(.05,.21,y) * (1. - smoothstep(.79,.98,y));
}

const vec2 offsets[8] = vec2[8](
  vec2(1.,0.), vec2(-1.,0.), vec2(0.,1.), vec2(0.,-1.),
  vec2(.71,.71), vec2(-.71,.71), vec2(-.71,-.71), vec2(.71,-.71)
);
void main() {
  vec3 base = texture(source, uv).rgb;
  color = vec4(base, 1.);
  float amount = texture(mask, uv).a * skin(base);
  if (amount < .001) return;

  // Feather inward only. Never blur into a protected feature or outside the oval.
  vec2 stepUV = radius / vec2(textureSize(mask, 0));
  float coverage = 0.;
  vec3 sum = base;
  float total = 1.;
  for (int i=0; i<8; ++i) {
    vec2 delta = offsets[i] * stepUV;
    float inside = texture(mask, uv + delta).a;
    coverage += inside;
    vec3 neighbor = texture(source, uv + delta * .65).rgb;
    vec3 difference = neighbor - base;
    float weight = inside * exp(-dot(difference,difference) * 75.);
    sum += neighbor * weight;
    total += weight;
  }
  amount *= smoothstep(.42, 1., coverage / 8.);
  vec3 softened = mix(base, sum / total, strength.x);
  vec3 lifted = softened + strength.y * .32 * softened * (1. - softened);
  color.rgb = mix(base, lifted, amount);
}`;
  function setup(gl, program, texture) {
    const strength = gl.getUniformLocation(program, "strength");
    const radius = gl.getUniformLocation(program, "radius");
    gl.uniform1i(gl.getUniformLocation(program, "mask"), 1);
    texture(gl.TEXTURE1);
    let previous;
    return ({ region, smooth, lift }) => {
      if (region !== previous) {
        gl.activeTexture(gl.TEXTURE1);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, region.mask);
        gl.uniform1f(radius, region.radius);
        previous = region;
      }
      gl.uniform2f(strength, smooth / 100, lift / 100);
    };
  }
  function createEffect(canvas, video, refresh, fail) {
    const renderer = createRenderer(canvas, fragment, setup);
    const tracker = createTracker(video, refresh, fail);
    let previous, region;
    return {
      render(mediaTime, settings) {
        const points = tracker.sample(mediaTime);
        if (points === void 0) return ["loading", "正在加载人脸模型，保持原画"];
        if (previous !== points) {
          previous = points;
          region = points && makeMask(points, video);
        }
        if (!region) return ["waiting", "未定位到清晰人脸，保持原画"];
        renderer.draw(video, { region, ...settings });
        return ["active", "已启用 · 单脸美颜"];
      },
      reset() {
        tracker.reset();
        previous = region = null;
      },
      dispose() {
        tracker.dispose();
        renderer.dispose();
      }
    };
  }

  // src/main.js
  var site = sites.find((candidate) => matches(candidate, new URL(location.href)));
  if (window.top === window && site) {
    let close;
    GM_registerMenuCommand("PotTrace · 开启 / 关闭" + title, () => {
      if (close) close();
      else if (matches(site, new URL(location.href))) close = start(site, beauty_exports, () => {
        close = void 0;
      });
    });
  }
})();
