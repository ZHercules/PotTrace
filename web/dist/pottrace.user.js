// ==UserScript==
// @name         PotTrace 网页美颜
// @namespace    https://github.com/ZHercules/PotTrace
// @version      0.3.3
// @description  通过篡改猴菜单添加或删除当前站点，手动开启本机视频美颜与美体。
// @match        https://*/*
// @noframes
// @sandbox      DOM
// @run-at       document-idle
// @grant        GM_registerMenuCommand
// @grant        GM_unregisterMenuCommand
// @grant        GM_getValue
// @grant        GM_setValue
// @grant        GM_addValueChangeListener
// @grant        GM_getResourceURL
// @resource     ort https://cdn.jsdelivr.net/npm/onnxruntime-web@1.17.3/dist/ort.wasm.min.js#sha256=654435ead2d823e56d5893ec53be49f6ddb7e827096561aae63501071470cf23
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

  // <define:MODEL_SIZES>
  var define_MODEL_SIZES_default = { ortWasm: 10551547, sface: 38696353 };

  // <define:REMOTE>
  var define_REMOTE_default = { ortWasm: "https://cdn.jsdelivr.net/npm/onnxruntime-web@1.17.3/dist/ort-wasm-simd.wasm", sface: "https://media.githubusercontent.com/media/opencv/opencv_zoo/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/face_recognition_sface/face_recognition_sface_2021dec.onnx", pose: "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task" };

  // <define:RESOURCE_HASHES>
  var define_RESOURCE_HASHES_default = { ort: "654435ead2d823e56d5893ec53be49f6ddb7e827096561aae63501071470cf23", ortWasm: "6783fcd6647ce1b426a527c31412a9c40894552faa609e9c931b3239a3438071", sface: "0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79", pose: "59929e1d1ee95287735ddd833b19cf4ac46d29bc7afddbbf6753c459690d574a", vision: "245ac2d460ffe5aacc2d84fcb86a615bda69f98fb30eda9e69c14b108dc04da6", loader: "6923fb81cd329cc178bf6431810b075a5318ed82d4727ed0c14b99b4657159bb", wasm: "f576c8eb51efd419e700b13c5802cfb9df1d150e1ada442a73eb1194bb2683e3", model: "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff" };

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

  // src/adapters/generic.js
  function genericSite(origin) {
    return {
      origin,
      prefix: "/",
      accepts: () => true,
      capabilities: { containerFullscreen: true },
      watch: (onChange) => watchPlayer("video", onChange),
      resolve() {
        const candidates = [...document.querySelectorAll("video")].filter(visibleVideo);
        if (candidates.length !== 1) return null;
        const video = candidates[0];
        const mount = video.parentElement;
        if (!mount || video.srcObject || video.duration === Infinity) return null;
        return { video, mount, root: mount, key: location.pathname + location.search };
      }
    };
  }

  // src/sites/registry.js
  var sites = [bilibili, youtube];
  function siteFor(url, origins) {
    if (url.protocol !== "https:" || !Array.isArray(origins) || !origins.includes(url.origin)) return null;
    const adapter = sites.find((site) => site.origin === url.origin) ?? genericSite(url.origin);
    return matches(adapter, url) ? adapter : null;
  }
  function matches(site, url) {
    return url.origin === site.origin && url.pathname.startsWith(site.prefix) && site.accepts(url.pathname.slice(site.prefix.length), url);
  }

  // src/overlay.js
  function createOverlay({ video, mount }, onResize) {
    const canvas = document.createElement("canvas");
    canvas.dataset.pottrace = "frame";
    canvas.setAttribute("aria-hidden", "true");
    canvas.style.cssText = "position:absolute;display:block;pointer-events:none;visibility:hidden;margin:0;border:0;padding:0;max-width:none;max-height:none";
    video.after(canvas);
    function alignMesh() {
      const mesh = canvas.nextElementSibling;
      if (mesh?.dataset.pottrace !== "mesh") return;
      mesh.style.cssText = canvas.style.cssText;
      mesh.style.pointerEvents = "none";
      mesh.style.visibility = mesh.hidden ? "hidden" : canvas.style.visibility;
    }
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
      alignMesh();
      return true;
    }
    const resize = new ResizeObserver(onResize);
    resize.observe(video);
    resize.observe(mount);
    return {
      canvas,
      align,
      show(visible) {
        const value = visible ? "visible" : "hidden";
        if (canvas.style.visibility !== value) {
          canvas.style.visibility = value;
          alignMesh();
        }
      },
      dispose() {
        resize.disconnect();
        canvas.remove();
      }
    };
  }

  // src/frame-source.js
  function playbackBudget(report) {
    let start2, count = 0, level = 0, healthy = 0, draws = 0, cost = 0;
    return {
      observe(now, presented, quality, rendered = true, work = 0) {
        if (!start2 || now - start2.now > 3e3 || presented < start2.presented || quality.totalVideoFrames < start2.totalVideoFrames) {
          start2 = { now, presented, ...quality };
          count = draws = cost = 0;
          return level;
        }
        const elapsed = now - start2.now;
        if (rendered) draws++;
        cost += work;
        if (++count < 2 || elapsed < 900) return level;
        const total = quality.totalVideoFrames - start2.totalVideoFrames;
        const dropped = quality.droppedVideoFrames - start2.droppedVideoFrames;
        const skipped = Math.max(0, presented - start2.presented - count);
        if (total >= 8 && draws) {
          if (Math.max(dropped, skipped) > total * 0.03 || cost > elapsed * 0.45) {
            level = Math.min(2, level + 1);
            healthy = 0;
          } else if (dropped === 0 && skipped === 0 && cost < elapsed * 0.22) {
            if (++healthy >= 12) {
              level = Math.max(0, level - 1);
              healthy = 0;
            }
          } else healthy = 0;
        }
        report?.({ fps: draws * 1e3 / elapsed, drop: total > 0 ? dropped * 100 / total : 0 });
        start2 = { now, presented, ...quality };
        count = draws = cost = 0;
        return level;
      }
    };
  }
  function followFrames(video, draw, clear, fail, report) {
    const events = new AbortController();
    const on = (name, fn) => video.addEventListener(name, fn, { signal: events.signal });
    let generation = 0;
    let callback;
    let lastTime;
    let budget = playbackBudget(report), level = 0;
    function invalidate(event) {
      generation++;
      if (callback != null) video.cancelVideoFrameCallback(callback);
      callback = void 0;
      lastTime = void 0;
      budget = playbackBudget(report);
      report?.(null);
      level = 0;
      clear(event?.type === "emptied" || event?.type === "loadstart" || !event);
    }
    function render(mediaTime = video.currentTime) {
      if (events.signal.aborted) return;
      if (video.mediaKeys || video.error) return fail();
      if (video.seeking || video.readyState < 2 || !video.videoWidth || !video.videoHeight) {
        clear();
        return;
      }
      try {
        const active = draw(mediaTime, video.paused ? 0 : level);
        lastTime = mediaTime;
        return active;
      } catch {
        fail();
      }
    }
    function next() {
      if (events.signal.aborted || callback != null) return;
      const current = generation;
      callback = video.requestVideoFrameCallback((now, frame) => {
        if (current !== generation) return;
        callback = void 0;
        next();
        const start2 = performance.now();
        const rendered = render(frame.mediaTime);
        if (current === generation && !video.paused && video.getVideoPlaybackQuality) {
          const q = video.getVideoPlaybackQuality();
          level = budget.observe(now, frame.presentedFrames, {
            totalVideoFrames: q.totalVideoFrames,
            droppedVideoFrames: q.droppedVideoFrames
          }, !!rendered, performance.now() - start2);
        }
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
    on("pause", () => {
      budget = playbackBudget(report);
      report?.(null);
      render();
    });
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
  :host { all: initial; position: fixed; right: min(18px, 2vw); top: min(76px, 8vh); z-index: 2147483647; color-scheme: dark; }
  section { box-sizing: border-box; width: min(310px, 95vw); max-height: 90vh; overflow:auto; overscroll-behavior:contain;
    padding: 16px; border-radius: 14px;
    color: #f5f7fb; background: #17202bf5; border: 1px solid #ffffff21; box-shadow: 0 8px 32px #0004;
    font: 14px/1.5 system-ui, "Microsoft YaHei", sans-serif; }
  header, label, div { display: flex; align-items: center; gap: 6px; }
  header, div { justify-content: space-between; }
  button { color: inherit; font: inherit; border: 0; border-radius: 8px; padding: 4px 8px; background: #ffffff14; cursor: pointer; }
  button:hover, button:focus-visible { background: #ffffff26; }
  button:disabled { opacity:.45; cursor:default; }
  nav { display:flex; gap:4px; margin:10px 0; }
  nav button { flex:1; }
  nav button[aria-pressed=true] { background:#6ddcc9; color:#0e2225; font-weight:600; }
  article > button { width:100%; }
  article > label { padding-block:6px; }
  select { margin:6px 0; padding:5px; background:#2c3e4e; color:inherit; border:1px solid #567; border-radius:6px; }
  small { display:block; color:#b4c6da; margin: 6px 0; }
  [data-performance] { font-size:11px; font-variant-numeric:tabular-nums; }
  [hidden] { display:none; }
  .compare { width: 100%; padding: 8px; margin-top: 12px; touch-action: none; user-select: none; }
  button:active { color: #70e9d3; }
  p { margin: 6px 0 14px; color: #88e5d7; font-size: 13px; }
  p[data-state="error"] { color: #ffc9a8; }
  input { accent-color: #59d6c2; margin: 0; }
  input[type="range"] { display: block; width: 100%; margin: 6px 0 12px; }
  output { color: #c2ceda; font-variant-numeric: tabular-nums; }
`;
  function createPanel(mode, update, close2) {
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
    add(header, "button", "关闭").onclick = close2;
    const message = add(section, "p");
    message.setAttribute("role", "status");
    const values = {};
    function control(parent, [id, name, value, min = 0, max = 100]) {
      const row = add(parent, "div");
      const label2 = add(row, "label");
      values[id] = value;
      if (typeof value === "boolean") {
        const input = add(label2, "input");
        input.type = "checkbox";
        label2.append(name);
        input.onchange = () => {
          values[id] = input.checked;
          update();
        };
      } else {
        label2.textContent = name;
        label2.htmlFor = id;
        const output = add(row, "output", value + "%");
        const slider = add(parent, "input");
        Object.assign(slider, { type: "range", id, min, max, value });
        const set = (next) => {
          slider.value = next;
          output.value = slider.value + (min < 0 ? "" : "%");
          values[id] = slider.valueAsNumber;
        };
        set(value);
        slider.oninput = () => {
          set(slider.value);
          update();
        };
        return set;
      }
    }
    const studio = mode.customize?.({ section, control, values, add, update });
    if (!studio) for (const spec of mode.controls) control(section, spec);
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
        if (holding) return null;
        if (studio) return studio.settings();
        return Object.values(values).some(Boolean) ? values : null;
      },
      resetEdits(keepTarget) {
        studio?.clear(keepTarget);
      },
      get comparing() {
        return holding;
      },
      stats(sample, w, h) {
        studio?.stats(sample, w, h);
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
  function start(site, mode, onClose) {
    const events = new AbortController();
    let session;
    let failed = false;
    const panel = createPanel(mode, () => {
      if (failed && panel.settings?.basic) {
        failed = false;
        reconcile();
      } else refresh();
    }, close2);
    const unwatch = site.watch(reconcile);
    function detach() {
      if (!session) return;
      session.frames?.stop();
      session.overlay.dispose();
      session.effect?.dispose();
      session = void 0;
    }
    function close2() {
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
      function clear(replaced = false) {
        overlay.show(false);
        panel.resetEdits(!replaced);
        current.effect?.reset?.(replaced);
        panel.status("waiting", "等待可用画面");
      }
      function draw(mediaTime, level) {
        const settings = panel.settings;
        if (!settings) {
          current.effect.suspend?.(panel.comparing);
          overlay.show(false);
          panel.status("original", "原播放器画面");
          return;
        }
        const [state, message] = current.effect.render(mediaTime, settings, level);
        overlay.show(state === "active");
        panel.status(state, message + (level && state === "active" ? " · 流畅优先" : ""));
        return state === "active";
      }
      function failedFrame(reason) {
        if (session === current) fail(reason);
      }
      overlay.canvas.addEventListener("webglcontextlost", failedFrame, { once: true });
      current.effect = mode.createEffect(overlay.canvas, video, refresh, failedFrame);
      current.frames = followFrames(
        video,
        draw,
        clear,
        failedFrame,
        (sample) => panel.stats(sample, overlay.canvas.width, overlay.canvas.height)
      );
    }
    function reconcile() {
      if (events.signal.aborted) return;
      if (!matches(site, new URL(location.href))) return close2();
      const full = document.fullscreenElement;
      panel.mount(full && !(full instanceof HTMLVideoElement) ? full : document.body);
      if (failed) return;
      try {
        const target = site.resolve();
        if (!target || document.pictureInPictureElement || full && (!site.capabilities.containerFullscreen || !full.contains(target.mount) || !(full.contains(target.root) || target.root.contains(full)))) {
          detach();
          panel.status("waiting", "等待可用的主视频，保持原画");
          return;
        }
        const changed = !session || session.key !== target.key || session.video !== target.video || session.mount !== target.mount || !session.overlay.canvas.isConnected;
        if (changed) {
          detach();
          attach(target);
        }
        if (!session.overlay.align()) {
          detach();
          panel.status("waiting", "无法对齐视频，保持原画");
          return;
        }
        if (changed || target.video.paused) refresh();
      } catch {
        fail();
      }
    }
    const options = { signal: events.signal, capture: true };
    for (const event of ["fullscreenchange", "enterpictureinpicture", "leavepictureinpicture"]) {
      document.addEventListener(event, reconcile, options);
    }
    window.addEventListener("resize", reconcile, options);
    window.addEventListener("pagehide", close2, options);
    reconcile();
    return close2;
  }

  // src/beauty.js
  var beauty_exports = {};
  __export(beauty_exports, {
    createEffect: () => createEffect,
    customize: () => customize,
    title: () => title
  });

  // src/renderer.js
  var vertex = `#version 300 es
out vec2 uv;
flat out float matchFrame;
uniform sampler2D source;
uniform bool verify;
uniform vec3 anchors[16];
void main() {
  matchFrame=1.;
  if (verify) {
    float diff=0.;
    for (int i=0; i<16; i++) {
      vec3 rgb=textureLod(source,anchors[i].xy,0.).rgb;
      diff+=abs(dot(rgb,vec3(.25,.5,.25))-anchors[i].z);
    }
    matchFrame=1.-smoothstep(.08,.16,diff/16.);
  }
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
  function outputSize(video, adaptive, level = 0, displayEdge = 1920, quality = "auto") {
    const { videoWidth: w, videoHeight: h } = video;
    const detail = quality === "detail" && displayEdge > 1920 && Math.max(w, h) > 1920;
    const cap = detail ? [Math.min(3840, displayEdge), 1920, 1280][level] : quality === "fast" ? [1280, 960, 720][level] : [1920, 1280, 960][level];
    const scale = adaptive && !video.paused ? Math.min(1, cap / Math.max(w, h)) : 1;
    return [Math.max(1, Math.round(w * scale)), Math.max(1, Math.round(h * scale))];
  }
  function createRenderer(canvas, fragment, setup2, adaptive = false) {
    const gl = canvas.getContext("webgl2", { alpha: false, antialias: false, depth: false });
    if (!gl) throw new Error("WebGL2 unavailable");
    const program = gl.createProgram();
    const textures = [];
    let bind, staging;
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
      staging = void 0;
      bind?.dispose?.();
      for (const handle of textures) gl.deleteTexture(handle);
      gl.deleteProgram(program);
      gl.getExtension("WEBGL_lose_context")?.loseContext();
    }
    try {
      let draw = function(video, settings) {
        const displayEdge = Math.ceil(Math.max(
          parseFloat(canvas.style.width) || 0,
          parseFloat(canvas.style.height) || 0
        ) * devicePixelRatio);
        const [w, h] = outputSize(video, adaptive, settings.level, displayEdge, settings.settings?.quality);
        if (canvas.width !== w || canvas.height !== h) {
          canvas.width = w;
          canvas.height = h;
          gl.viewport(0, 0, canvas.width, canvas.height);
          check = true;
        }
        if (verify) {
          const probes = !video.paused && settings.region?.check;
          gl.uniform1i(verify, !!probes);
          if (probes) gl.uniform3fv(anchors, probes);
        }
        let source = video;
        if (w < video.videoWidth || h < video.videoHeight) {
          staging ??= new OffscreenCanvas(w, h).getContext("2d", { alpha: false });
          if (staging.canvas.width !== w) staging.canvas.width = w;
          if (staging.canvas.height !== h) staging.canvas.height = h;
          staging.drawImage(video, 0, 0, w, h);
          source = staging.canvas;
        }
        gl.activeTexture(gl.TEXTURE0);
        if (source !== video && !check) {
          gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, gl.RGBA, gl.UNSIGNED_BYTE, source);
        } else {
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, source);
        }
        bind(settings);
        gl.drawArrays(gl.TRIANGLES, 0, 3);
        bind.after?.(settings);
        if (check || video.paused) {
          if (gl.isContextLost() || gl.getError() !== gl.NO_ERROR) throw new Error("Frame unavailable");
          check = false;
        }
      };
      compile(gl, program, gl.VERTEX_SHADER, vertex);
      compile(gl, program, gl.FRAGMENT_SHADER, fragment);
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
      gl.useProgram(program);
      texture(gl.TEXTURE0);
      bind = setup2(gl, program, texture);
      const verify = gl.getUniformLocation(program, "verify");
      const anchors = gl.getUniformLocation(program, "anchors");
      let check = true;
      return { draw, dispose };
    } catch (error) {
      dispose();
      throw error;
    }
  }

  // src/person.js
  function createGallery() {
    const profiles = [];
    let previous = /* @__PURE__ */ new Set();
    function cut() {
      previous.clear();
    }
    return {
      cut,
      clear() {
        cut();
        for (const profile of profiles) profile.fill(0);
        profiles.length = 0;
      },
      observe(features2) {
        const matches2 = features2.map((feature) => {
          if (!feature) return -1;
          let first = -1, second = -1, id = -1;
          profiles.forEach((profile, i) => {
            let similarity = 0;
            for (let j = 0; j < feature.length; j++) similarity += profile[j] * feature[j];
            if (similarity > first) {
              second = first;
              first = similarity;
              id = i;
            } else second = Math.max(second, similarity);
          });
          if (first < 0.35 && profiles.length < 26) return profiles.push(feature.slice()) - 1;
          if (first < 0.58 || first - second < 0.12) return -1;
          return id;
        });
        const seen = /* @__PURE__ */ new Set();
        const labels = matches2.map((id) => {
          if (id < 0 || matches2.indexOf(id) !== matches2.lastIndexOf(id)) return null;
          seen.add(id);
          return previous.has(id) ? String.fromCharCode(65 + id) : null;
        });
        previous = seen;
        return labels;
      }
    };
  }

  // src/download.js
  async function download(url, options, size, progress = () => {
  }, request = fetch) {
    const chunk = 2 * 1024 * 1024;
    async function read(start2) {
      const end = Math.min(size, start2 + chunk) - 1;
      for (let attempt = 0; ; attempt++) {
        options.signal?.throwIfAborted();
        try {
          const response = await request(url, {
            ...options,
            headers: { Range: "bytes=" + start2 + "-" + end }
          });
          if (response.status === 200 || response.status === 206) {
            const bytes = new Uint8Array(await response.arrayBuffer());
            if (response.status === 200 && bytes.length === size) return bytes;
            if (response.status === 206 && bytes.length === end - start2 + 1) return bytes;
            throw new Error("Model size mismatch");
          }
          if (response.status < 500 && response.status !== 408) throw new Error("Model unavailable");
          throw new TypeError("Temporary server failure");
        } catch (error) {
          if (attempt >= 2 || options.signal?.aborted || !(error instanceof TypeError)) throw error;
          await new Promise((resolve3) => setTimeout(resolve3, 350 * (attempt + 1)));
        }
      }
    }
    const first = await read(0);
    progress(first.length);
    if (first.length === size) return first.buffer;
    const data = new Uint8Array(size);
    data.set(first);
    let next = first.length;
    async function receive() {
      while (next < size) {
        const offset = next;
        next += chunk;
        const part = await read(offset);
        if (part.length === size) throw new Error("Range support changed");
        data.set(part, offset);
        progress(part.length);
      }
    }
    await Promise.all([receive(), receive(), receive()]);
    return data.buffer;
  }

  // src/face-tracker.js
  var interval = 1e3 / 12;
  var maxAge = 0.18;
  function analysisSize({ videoWidth, videoHeight }) {
    const scale = Math.min(1, 640 / Math.max(videoWidth, videoHeight));
    return {
      width: Math.max(1, Math.round(videoWidth * scale)),
      height: Math.max(1, Math.round(videoHeight * scale))
    };
  }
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
  async function loadResource(name, hash, signal, progress) {
    const remote = define_REMOTE_default[name];
    const url = remote || GM_getResourceURL(name);
    if (!remote && !/^(blob:|data:)/.test(url)) throw new Error("Missing local resource");
    const options = remote ? {
      signal,
      credentials: "omit",
      referrerPolicy: "no-referrer",
      redirect: "error",
      cache: "force-cache"
    } : { signal };
    let bytes;
    if (define_MODEL_SIZES_default[name]) {
      bytes = await download(url, options, define_MODEL_SIZES_default[name], progress);
    } else {
      const response = await fetch(url, options);
      if (!response.ok) throw new Error("Resource unavailable");
      bytes = await response.arrayBuffer();
    }
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
    const hex = Array.from(digest, (n) => n.toString(16).padStart(2, "0")).join("");
    if (hex !== hash) throw new Error("Resource checksum mismatch");
    return bytes;
  }
  function validResult(result, segment, mediaTime) {
    return result?.segment === segment && Math.abs(result.mediaTime - mediaTime) <= maxAge;
  }
  function createRecognition(onReady, onResult, onProgress) {
    const abort = new AbortController();
    const urls = [];
    const gallery = createGallery();
    let worker, pending, state = "loading", received = 0;
    const total = define_MODEL_SIZES_default.sface + define_MODEL_SIZES_default.ortWasm;
    function progress(bytes) {
      if (abort.signal.aborted) return;
      received += bytes;
      state = Math.floor(100 * received / total);
      onProgress(state);
    }
    const deadline = setTimeout(failure, 48e4);
    function release() {
      clearTimeout(deadline);
      for (const url of urls.splice(0)) URL.revokeObjectURL(url);
    }
    function dispose() {
      abort.abort();
      release();
      worker?.terminate();
      gallery.clear();
      clearTimeout(pending?.deadline);
      pending = null;
    }
    function failure() {
      if (abort.signal.aborted) return;
      const data = pending;
      dispose();
      state = "error";
      if (data) onResult(data);
      onReady();
    }
    async function load() {
      const [runtime, wasm, model] = await Promise.all(["ort", "ortWasm", "sface"].map((name) => loadResource(name, define_RESOURCE_HASHES_default[name], abort.signal, progress)));
      if (abort.signal.aborted) return;
      urls.push(URL.createObjectURL(new Blob([runtime, "\n", '// ONNX Runtime Web is prefixed only in the optional, isolated SFace worker.\nlet session;\nconst side=112, plane=side*side;\nconst target=[[38.2946,51.6963],[73.5318,51.5014],[56.0252,71.7366],[41.5493,92.3655],[70.7299,92.2041]];\nconst ctx=new OffscreenCanvas(side,side).getContext("2d",{willReadFrequently:true});\nconst mean = points => [0,1].map(i=>points.reduce((sum,p)=>sum+p[i],0)/points.length);\nconst [cx,cy]=mean(target);\n\nasync function describe(frame,points) {\n  const pt=id=>[points[id*2]*frame.width,points[id*2+1]*frame.height];\n  const src=[mean([pt(33),pt(133)]),mean([pt(263),pt(362)]),pt(1),pt(61),pt(291)];\n  const span=Math.hypot(src[0][0]-src[1][0],src[0][1]-src[1][1]);\n  if (!(span>=17)) return null;\n  // Fit the same five-point similarity transform as the desktop SFace path.\n  const [mx,my]=mean(src);\n  let re=0,im=0,scale=0;\n  for(let i=0;i<5;i++){\n    const x=target[i][0]-cx,y=target[i][1]-cy,u=src[i][0]-mx,v=src[i][1]-my;\n    re+=x*u+y*v; im+=x*v-y*u; scale+=x*x+y*y;\n  }\n  re/=scale; im/=scale;\n  for(let i=0;i<5;i++){\n    const x=target[i][0]-cx,y=target[i][1]-cy;\n    if(!(Math.hypot(mx+re*x-im*y-src[i][0],my+im*x+re*y-src[i][1])<.32*span))return null;\n  }\n  const d=re*re+im*im;\n  if(!(d>0))return null;\n  ctx.resetTransform();\n  ctx.clearRect(0,0,side,side);\n  ctx.setTransform(re/d,-im/d,im/d,re/d,cx-(re*mx+im*my)/d,cy+(im*mx-re*my)/d);\n  ctx.drawImage(frame,0,0);\n  const rgba=ctx.getImageData(0,0,side,side).data;\n  let valid=0;\n  const rgb=new Float32Array(plane*3);\n  for(let i=0;i<plane;i++){\n    if(rgba[4*i+3]===255)valid++;\n    for(let c=0;c<3;c++)rgb[c*plane+i]=rgba[4*i+c];\n  }\n  if(valid<plane*.82)return null;\n  const input = new ort.Tensor("float32",rgb,[1,3,side,side]);\n  const outputs=await session.run({[session.inputNames[0]]:input});\n  const vec=outputs[session.outputNames[0]].data;\n  const norm=Math.hypot(...vec);\n  if(vec.length!==128 || !Number.isFinite(norm) || norm<1e-5)return null;\n  // A sparse luma check lets the renderer reject stale strokes immediately\n  // across a hard cut, even before the next identification job completes.\n  const check=[];\n  for (const y of [30,50,72,92]) for (const x of [25,44,66,86]) {\n    const i=4*(y*side+x);\n    check.push((mx+re*(x-cx)-im*(y-cy))/frame.width,\n      (my+im*(x-cx)+re*(y-cy))/frame.height,\n      (rgba[i]+2*rgba[i+1]+rgba[i+2])/1020);\n  }\n  return {descriptor:vec.map(v=>v/norm),check};\n}\n\nself.onmessage=async ({data})=>{\n  try {\n    if (data.model) {\n      ort.env.logLevel="error";\n      ort.env.wasm.numThreads=1;\n      ort.env.wasm.proxy=false;\n      ort.env.wasm.simd=true;\n      ort.env.wasm.wasmPaths={"ort-wasm-simd.wasm":data.wasm};\n      session=await ort.InferenceSession.create(new Uint8Array(data.model), {executionProviders:["wasm"],logSeverityLevel:3});\n      self.postMessage({ready:true});\n      return;\n    }\n    const features=[];\n    for(const points of data.faces)features.push(await describe(data.bitmap,points));\n    self.postMessage({features:features.map(item=>item?.descriptor),checks:features.map(item=>item?.check)});\n  } catch(error) {\n    self.postMessage({error:error.name || "Error"});\n  } finally {\n    data.bitmap?.close();\n  }\n};\n'], { type: "text/javascript" })));
      urls.push(URL.createObjectURL(new Blob([wasm], { type: "application/wasm" })));
      worker = new Worker(workerURL(urls[0]), { name: "PotTrace Person" });
      worker.onerror = worker.onmessageerror = failure;
      worker.onmessage = ({ data }) => {
        if (abort.signal.aborted) return;
        if (data.error) return failure();
        if (data.ready) {
          release();
          state = "ready";
          onReady();
          return;
        }
        const frame = pending;
        pending = null;
        clearTimeout(frame.deadline);
        frame.checks = data.checks;
        onResult(frame, data.features);
      };
      worker.postMessage({ wasm: urls[1], model }, [model]);
    }
    load().catch(failure);
    return {
      gallery,
      dispose,
      get state() {
        return state;
      },
      get busy() {
        return !!pending;
      },
      submit(frame) {
        pending = frame;
        frame.deadline = setTimeout(failure, 5e3);
        worker.postMessage({ bitmap: frame.bitmap, faces: frame.faces }, [frame.bitmap]);
      }
    };
  }
  function createTracker(video, refresh, fail, body2 = false) {
    const abort = new AbortController();
    const urls = [];
    const input = new OffscreenCanvas(1, 1);
    const ctx = input.getContext("2d", { alpha: false });
    let worker, edges, ready = false, busy = false, segment = 0, last, sent = -Infinity;
    let multiple = false, recognition, visible, verified;
    let timeout = setTimeout(() => fail("模型加载超时"), body2 ? 9e4 : 3e4);
    function blob(parts, type = "text/javascript") {
      const url = URL.createObjectURL(new Blob(parts, { type }));
      urls.push(url);
      return url;
    }
    function revoke() {
      for (const url of urls.splice(0)) URL.revokeObjectURL(url);
    }
    function annotate(frame) {
      if (!verified || !frame || !frame.faces.length || frame.faces.length !== verified.faces.length || Math.abs(frame.mediaTime - verified.mediaTime) > 0.32) return;
      const continuous = frame.faces.every((p, i) => {
        const q = verified.faces[i];
        const width = Math.hypot(q[2 * 234] - q[2 * 454], q[2 * 234 + 1] - q[2 * 454 + 1]);
        return Math.hypot(p[2] - q[2], p[3] - q[3]) < width * 0.34;
      });
      if (continuous) {
        frame.letters = verified.letters;
        frame.checks = verified.checks;
      } else {
        verified = null;
        recognition.gallery.cut();
      }
    }
    function identified(data, features2) {
      if (data.segment === segment && features2 && Math.abs(video.currentTime - data.mediaTime) < 0.5) {
        const gallery = recognition.gallery;
        if (!verified || Math.abs(data.mediaTime - verified.mediaTime) > 0.5) gallery.cut();
        data.letters = gallery.observe(features2);
        verified = data;
        if (data.paused && validResult(data, segment, video.currentTime)) {
          data.confirm = !!(!last?.confirm && features2.some((v, i) => v && !data.letters[i]));
          last = data;
        } else annotate(last);
      }
      if (video.paused) refresh();
    }
    function receive({ data }) {
      if (abort.signal.aborted) return;
      clearTimeout(timeout);
      if (data.error) return fail(ready ? "人脸检测失败" : "模型初始化失败");
      if (data.ready) {
        edges = data.edges;
        ready = true;
        revoke();
        refresh();
        return;
      }
      busy = false;
      if (validResult(data, segment, video.currentTime)) {
        if (data.bitmap && recognition?.state === "ready" && !recognition.busy) {
          recognition.submit(data);
          if (data.paused) return;
        }
        if (recognition && !data.points) {
          verified = null;
          recognition.gallery.cut();
        } else if (recognition) annotate(data);
        last = data;
      }
      data.bitmap?.close();
      if (video.paused) refresh();
    }
    async function load() {
      const files = {};
      const model = body2 ? "pose" : "model";
      await Promise.all(["vision", "loader", "wasm", model].map(async (name) => {
        files[name] = await loadResource(name, define_RESOURCE_HASHES_default[name], abort.signal);
      }));
      if (abort.signal.aborted) return;
      const script = blob([files.vision, "\n", files.loader, "\n", body2 ? '// A separate CPU task keeps optional pose inference off the face queue.\nlet detector;\nself.onmessage = async ({ data }) => {\n  try {\n    if (data.model) {\n      detector = await Vision.PoseLandmarker.createFromOptions({ wasmBinaryPath: data.wasm }, {\n        baseOptions: { modelAssetBuffer: new Uint8Array(data.model), delegate: "CPU" },\n        runningMode: "IMAGE", numPoses: 2, outputSegmentationMasks: true,\n        minPoseDetectionConfidence: .6, minPosePresenceConfidence: .6\n      });\n      self.postMessage({ ready:true });\n      return;\n    }\n    const { bitmap, segment, mediaTime, paused } = data;\n    detector.detect(bitmap, result => {\n      let points = null;\n      const mask = result.segmentationMasks?.[0];\n      if (result.landmarks.length === 1 && mask) {\n        // The mask owned by MediaPipe is valid only inside this callback.\n        const values = mask.getAsFloat32Array();\n        const alpha = new Uint8ClampedArray(values.length);\n        for (let i = 0; i < values.length; i++) alpha[i] = values[i] * 255;\n        points = { joints: result.landmarks[0], alpha, width: mask.width, height: mask.height };\n      }\n      self.postMessage({ segment, mediaTime, paused, points }, points ? [points.alpha.buffer] : []);\n    });\n  } catch (error) {\n    self.postMessage({ error: error.name || "Error" });\n  } finally {\n    data.bitmap?.close();\n  }\n};\n' : `// Classic Worker, prefixed at runtime with the verified MediaPipe Vision IIFE.
let detector;
let search;
let multiple = false;

// Overlapping square crops let the same detector see a small face at a larger
// relative scale. Start near the top center of a landscape video.
function createSearch(width, height, segment) {
  const side = Math.max(1, Math.round(Math.max(width, height) * 0.32));
  function offsets(length) {
    const end = Math.max(0, length - side);
    if (!end) return [0];
    // Allow at least 20% overlap so a face on a seam fits in one of the crops.
    const steps = Math.ceil(end / (side * 0.8));
    const positions = new Set(steps > 1 ? [Math.round(end / 2)] : []);
    for (let i = 0; i <= steps; i++) positions.add(Math.round(end * i / steps));
    return [...positions];
  }
  const regions = offsets(height).flatMap(y => offsets(width).map(x => ({
    x, y, width: Math.min(side, width), height: Math.min(side, height)
  })));
  return { width, height, segment, regions, next: 0, time: -Infinity, hint: null };
}

function followRegion(face, width, height) {
  const cx = (face[234].x + face[454].x) * width / 2;
  const cy = (face[10].y + face[152].y) * height / 2;
  const span = Math.hypot((face[33].x - face[263].x) * width, (face[33].y - face[263].y) * height);
  const side = Math.min(width, height, Math.round(Math.max(span * 8, Math.max(width, height) * 0.23)));
  const offset = (center, size) => Math.max(0, Math.min(size - side, Math.round(center - side / 2)));
  return { x: offset(cx, width), y: offset(cy, height), width: side, height: side };
}

async function detectRegion(bitmap, region) {
  const { x, y, width, height } = region;
  const crop = await createImageBitmap(bitmap, x, y, width, height);
  try {
    const face = detector.detect(crop).faceLandmarks[0];
    if (!face) return null;
    return face.map(p => ({
      x: (x + p.x * width) / bitmap.width,
      y: (y + p.y * height) / bitmap.height
    }));
  } finally {
    crop.close();
  }
}

async function findFaces({ bitmap, segment, paused, mediaTime }) {
  const { width, height } = bitmap;
  if (search?.segment !== segment || search.width !== width || search.height !== height) {
    search = createSearch(width, height, segment);
  }
  // Remember only where to look. Never reuse landmarks from another sample.
  const previous = Math.abs(mediaTime - search.time) <= 0.35 && search.hint;
  search.hint = null;
  search.time = mediaTime;
  if (previous && !multiple) {
    const face = await detectRegion(bitmap, previous);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }
  const full = detector.detect(bitmap).faceLandmarks;
  if (full.length) return full;
  if (multiple && previous) {
    const face = await detectRegion(bitmap, previous);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }

  // During playback spend at most one extra detection per sample. A paused
  // frame won't trigger another callback, so finish the scan on that frame.
  if (previous && !paused) return null;
  const count = paused ? search.regions.length : 1;
  for (let i = 0; i < count; i++) {
    const region = search.regions[search.next++ % search.regions.length];
    const face = await detectRegion(bitmap, region);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }
  return null;
}

self.onmessage = async ({ data }) => {
  try {
    if (data.model) {
      detector = await Vision.FaceLandmarker.createFromOptions({
        // ModuleFactory is already loaded in the verified Worker, no secondary importScripts.
        wasmBinaryPath: data.wasm
      }, {
        baseOptions: { modelAssetBuffer: new Uint8Array(data.model), delegate: "CPU" },
        // Independent samples prevent a track from surviving a seek or a cut.
        runningMode: "IMAGE", numFaces: 1,
        minFaceDetectionConfidence: 0.6, minFacePresenceConfidence: 0.6
      });
      const edges = new Uint16Array(Vision.FaceLandmarker.FACE_LANDMARKS_TESSELATION
        .flatMap(({ start, end }) => [start, end]));
      self.postMessage({ ready: true, edges }, [edges.buffer]);
      return;
    }
    const { segment, mediaTime, paused } = data;
    if (multiple !== data.multiple) {
      multiple = data.multiple;
      await detector.setOptions({numFaces:multiple ? 4 : 1});
      search = undefined;
    }
    const found = await findFaces(data);
    const faces = (found ?? []).map(face => new Float32Array(face.flatMap(p => [p.x,p.y])));
    const bitmap = data.identify && faces.length ? data.bitmap : null;
    const transfer = faces.map(points => points.buffer);
    if (bitmap) transfer.push(bitmap);
    self.postMessage({ segment, mediaTime, paused, faces, points:faces[0] ?? null, bitmap }, transfer);
  } catch (error) {
    self.postMessage({ error: error.name || "Error" });
  } finally {
    data.bitmap?.close();
  }
};
`]);
      worker = new Worker(workerURL(script), { name: body2 ? "PotTrace Pose" : "PotTrace Face" });
      worker.onerror = worker.onmessageerror = () => fail(ready ? "检测线程中断" : "检测线程无法启动");
      worker.onmessage = receive;
      worker.postMessage({
        model: files[model],
        wasm: blob([files.wasm], "application/wasm")
      }, [files[model]]);
    }
    function submit(mediaTime) {
      const { width, height } = analysisSize(video);
      if (input.width !== width || input.height !== height) {
        input.width = width;
        input.height = height;
      }
      ctx.drawImage(video, 0, 0, width, height);
      const bitmap = input.transferToImageBitmap();
      try {
        worker.postMessage({
          bitmap,
          segment,
          mediaTime,
          paused: video.paused,
          multiple,
          identify: recognition?.state === "ready" && !recognition.busy
        }, [bitmap]);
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
    function reset() {
      segment++;
      last = visible = verified = void 0;
      sent = -Infinity;
      recognition?.gallery.cut();
    }
    function configure(sync, multi, report) {
      if (sync === !!recognition && multiple === multi) return;
      if (!sync && recognition) {
        recognition.dispose();
        recognition = void 0;
      }
      if (sync && !recognition) recognition = createRecognition(() => {
        reset();
        refresh();
      }, identified, (percent) => report(percent, []));
      multiple = multi;
      reset();
    }
    return {
      get edges() {
        return edges;
      },
      get visible() {
        return visible;
      },
      get identification() {
        return recognition?.state;
      },
      configure,
      sample(mediaTime, level = 0) {
        if (!ready) return void 0;
        const valid = validResult(last, segment, mediaTime);
        const due = video.paused ? !valid || !last.paused || last.confirm || Math.abs(last.mediaTime - mediaTime) > 1e-3 : performance.now() - sent >= interval + level * 20;
        if (!busy && due && !(video.paused && recognition?.busy)) submit(mediaTime);
        visible = valid ? last : void 0;
        return valid ? last.points : null;
      },
      reset,
      dispose() {
        abort.abort();
        recognition?.dispose();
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
    [70, 63, 105, 66, 107, 55, 65, 52, 53, 46],
    [336, 296, 334, 293, 300, 276, 283, 282, 295, 285],
    [33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7],
    [362, 398, 384, 385, 386, 387, 388, 466, 263, 249, 390, 373, 374, 380, 381, 382],
    [98, 2, 327, 326, 97]
  ];
  var lips = [61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291, 375, 321, 405, 314, 17, 84, 181, 91, 146];
  function makeMask(points, video, previous) {
    if (points.length < 468 * 2 || !points.every(Number.isFinite)) return null;
    const { width, height } = analysisSize(video);
    const x = (id) => points[2 * id] * width;
    const y = (id) => points[2 * id + 1] * height;
    const distance2 = (a, b) => Math.hypot(x(a) - x(b), y(a) - y(b));
    const span = distance2(33, 263);
    if (span < 15 || distance2(234, 454) <= span || Math.min(distance2(33, 133), distance2(263, 362)) < span * 0.09) {
      return null;
    }
    const mask = previous?.width === width && previous.height === height ? previous : new OffscreenCanvas(width, height);
    const ctx = mask.getContext("2d");
    ctx.globalCompositeOperation = "source-over";
    ctx.clearRect(0, 0, width, height);
    ctx.fillStyle = "white";
    ctx.globalAlpha = 1;
    ctx.lineJoin = "round";
    function path(ids) {
      ctx.moveTo(x(ids[0]), y(ids[0]));
      for (let i = 1; i < ids.length; i++) ctx.lineTo(x(ids[i]), y(ids[i]));
      ctx.closePath();
    }
    function feather(core, falloff) {
      let remaining = 1;
      const steps = Math.min(12, Math.ceil(falloff));
      for (let i = steps; i >= 0; --i) {
        const t = i / (steps + 1);
        const alpha = t * t * (3 - 2 * t);
        ctx.globalAlpha = 1 - alpha / remaining;
        ctx.lineWidth = 2 * (core + falloff * t);
        ctx.stroke();
        remaining = alpha;
      }
      ctx.globalAlpha = 1;
    }
    ctx.beginPath();
    path(oval);
    ctx.fill();
    ctx.globalCompositeOperation = "destination-out";
    feather(Math.max(0.5, span * 0.012), span * 0.21);
    ctx.beginPath();
    for (const ids of features) path(ids);
    ctx.fill();
    feather(Math.max(0.8, span * 0.03), span * 0.105);
    ctx.beginPath();
    path(lips);
    ctx.fill();
    feather(Math.max(1.3, span * 0.077), span * 0.075);
    return { mask, radius: Math.max(1, span * 0.045) };
  }

  // src/geometry.js
  var midpoint = (a, b) => [(a[0] + b[0]) / 2, (a[1] + b[1]) / 2];
  var distance = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]);
  var axis = (a, b, span) => [(b[0] - a[0]) / span, (b[1] - a[1]) / span];
  function faceGeometry(points, { width, height }) {
    const point = (id) => [points[id * 2] * width, points[id * 2 + 1] * height];
    const left = midpoint(point(33), point(133)), right = midpoint(point(263), point(362));
    const mid = midpoint(left, right);
    const span = distance(left, right);
    const [x, y] = axis(left, right, span);
    const nose = point(1);
    const yaw = Math.abs((nose[0] - mid[0]) * x + (nose[1] - mid[1]) * y) / span;
    const radius = Math.min(span * 1.75, Math.max(span * 0.82, distance(point(234), point(454)) / 2));
    const center = [mid[0] - y * radius * 0.32, mid[1] + x * radius * 0.32];
    return {
      head: [...center, radius, Math.atan2(y, x)],
      eyes: [...left, ...right],
      jaw: [...point(172), ...point(397)],
      span,
      // Gradually disable automatic warping on profiles.
      confidence: Math.max(0, Math.min(1, (0.42 - yaw) / 0.22))
    };
  }
  function poseGeometry(joints, { width, height }) {
    const joint = (i) => {
      const p = joints[i];
      return p && p.visibility >= 0.6 && p.x >= 0 && p.x < 1 && p.y >= 0 && p.y < 1 ? [p.x * width, p.y * height] : null;
    };
    const a = joint(11), b = joint(12);
    if (!a || !b) return null;
    const breadth = distance(a, b);
    if (breadth < 9 || breadth >= 0.85 * Math.max(width, height)) return null;
    const shoulder = midpoint(a, b);
    const nose = joint(0), ear = joint(7) || joint(8);
    let head;
    if (nose && ear) {
      const ears = joint(7) && joint(8) ? midpoint(joint(7), joint(8)) : ear;
      const center = midpoint(nose, ears);
      const d = distance(center, shoulder);
      if (d > 0.2 * breadth && d < 1.5 * breadth) {
        const [dx, dy] = axis(center, shoulder, d);
        head = [...center, Math.min(0.45 * breadth, Math.max(0.22 * breadth, 0.53 * d)), Math.atan2(-dx, dy)];
      }
    }
    const hip = joint(23), other = joint(24);
    const pelvis = hip && other && midpoint(hip, other);
    const len = pelvis && distance(shoulder, pelvis);
    const torso = len > 0.4 * breadth && len < 3.5 * breadth ? len : 0;
    const down = torso ? axis(shoulder, pelvis, torso) : [0, 1];
    const along = (p) => (p[0] - pelvis[0]) * down[0] + (p[1] - pelvis[1]) * down[1];
    const lateral = (p) => p[0] * down[1] - p[1] * down[0];
    const crossed = torso && [25, 27].some((i) => joint(i) && joint(i + 1) && (lateral(joint(i)) - lateral(joint(i + 1))) * (lateral(hip) - lateral(other)) <= 0);
    const limbs = new Float32Array(8 * 4);
    function segment(i, start2, end) {
      const u = joint(start2), v = joint(end);
      if (!u || !v || distance(u, v) < 5 || distance(u, v) > 2.4 * breadth) return false;
      limbs.set([...u, ...v], i * 4);
      return true;
    }
    let reach = 0, visible = 0;
    for (let i = 0; i < 2; i++) {
      segment(i * 2, 11 + i, 13 + i);
      segment(i * 2 + 1, 13 + i, 15 + i);
      if (torso) {
        if (segment(4 + i * 2, 23 + i, 25 + i)) visible++;
        if (segment(5 + i * 2, 25 + i, 27 + i)) visible++;
      }
    }
    if (visible === 4 && !crossed && down[1] > 0.72 && [0, 1].every((i) => along(joint(25 + i)) > 0.08 * breadth && along(joint(27 + i)) - along(joint(25 + i)) > 0.12 * breadth)) {
      reach = Math.max(along(joint(27)), along(joint(28)));
    }
    return {
      head,
      shoulder,
      down,
      breadth,
      torso,
      hipWidth: torso ? distance(hip, other) : 0,
      limbs,
      legs: visible > 0 && !crossed,
      reach
    };
  }

  // src/retouch.js
  function local(point, size, i) {
    return [point[2 * i] * size.width, point[2 * i + 1] * size.height];
  }
  function brush(stroke, geometry, points, size) {
    const { index, u, v, radius, power, tool } = stroke;
    const [x, y] = local(points, size, index);
    const c = Math.cos(geometry.head[3]), s = Math.sin(geometry.head[3]);
    const scale = geometry.span * power;
    return { x, y, r: radius * geometry.span, dx: (u * c - v * s) * scale, dy: (v * c + u * s) * scale, power, tool };
  }
  function correct(points, size, edits) {
    if (!edits.some((e) => e.tool === "correct")) return points;
    const result = points.slice();
    const frame = faceGeometry(points, size);
    for (const edit of edits) {
      if (edit.tool !== "correct") continue;
      const { x, y, dx, dy, r } = brush(edit, frame, result, size);
      for (let i = 0; i < result.length; i += 2) {
        const d = Math.hypot(result[i] * size.width - x, result[i + 1] * size.height - y);
        const weight = Math.max(0, 1 - d / r) ** 2;
        result[i] += weight * dx / size.width;
        result[i + 1] += weight * dy / size.height;
      }
    }
    return result;
  }
  function decorate(region, points, geometry, size, settings) {
    const { width, height } = size;
    const brushes = [], pushes = [];
    let protection;
    for (const edit of settings.edits) {
      const { x, y, dx, dy, r, power, tool } = brush(edit, geometry, points, size);
      if (tool === "correct") continue;
      if (tool === "protect" || tool === "restore") {
        protection ??= new OffscreenCanvas(width, height).getContext("2d");
        protection.globalCompositeOperation = tool === "protect" ? "source-over" : "destination-out";
        const gradient = protection.createRadialGradient(x, y, 0, x, y, r);
        gradient.addColorStop(0, "rgba(0,0,0," + power + ")");
        gradient.addColorStop(1, "transparent");
        protection.fillStyle = gradient;
        protection.fillRect(x - r, y - r, 2 * r, 2 * r);
      } else {
        brushes.push(x, y, r, tool === "grow" ? -0.35 * power : tool === "shrink" ? 0.35 * power : 0);
        pushes.push(tool === "push" ? -dx : 0, tool === "push" ? -dy : 0);
      }
    }
    if (protection) {
      const ctx = region.mask.getContext("2d");
      ctx.globalCompositeOperation = "destination-out";
      ctx.drawImage(protection.canvas, 0, 0);
    }
    return { ...region, geometry, points, brushes, pushes };
  }
  function createEditor(canvas) {
    let current, drag;
    function position(event) {
      const r = canvas.getBoundingClientRect();
      const style = getComputedStyle(canvas);
      const { width, height } = current.size;
      const ratio = [r.width / width, r.height / height];
      const fit = style.objectFit;
      const scale = fit === "cover" ? Math.max(...ratio) : Math.min(...ratio);
      const [px, py] = style.objectPosition.split(" ");
      function origin(value, gap) {
        return value.endsWith("%") ? parseFloat(value) * gap / 100 : parseFloat(value);
      }
      const sx = fit === "fill" ? ratio[0] : scale, sy = fit === "fill" ? ratio[1] : scale;
      return [
        (event.clientX - r.left - origin(px, r.width - width * sx)) / sx,
        (event.clientY - r.top - origin(py, r.height - height * sy)) / sy
      ];
    }
    function nearest(x, y) {
      let best = Infinity, hit;
      for (const region of current.faces) {
        for (let i = 0; i < region.display.length / 2; i++) {
          const [a, b] = local(region.display, current.size, i);
          const d = Math.hypot(x - a, y - b);
          if (d < best && d < region.geometry.span * 0.38) {
            best = d;
            hit = { region, index: i };
          }
        }
      }
      return hit;
    }
    canvas.onpointermove = (event) => {
      if (current && !drag) current.mark(nearest(...position(event)));
    };
    canvas.onpointerleave = () => current?.mark(null);
    canvas.oncontextmenu = (e) => {
      if (current) {
        e.preventDefault();
        drag = null;
      }
    };
    canvas.onpointerdown = (event) => {
      if (!current || event.button !== 0) {
        drag = null;
        return;
      }
      const { settings } = current;
      const [x, y] = position(event);
      const hit = nearest(x, y);
      if (!hit) return;
      const { region, index } = hit;
      current.mark(hit);
      event.stopPropagation();
      canvas.setPointerCapture(event.pointerId);
      drag = { x, y, index, geometry: region.geometry, settings, letter: region.letter };
    };
    canvas.onlostpointercapture = canvas.onpointercancel = () => {
      drag = null;
    };
    canvas.onpointerup = (event) => {
      if (!current || !drag || event.button !== 0) return;
      event.stopPropagation();
      const { x, y, index, geometry, settings, letter } = drag;
      drag = null;
      const [endX, endY] = position(event);
      const dx = endX - x, dy = endY - y;
      const c = Math.cos(geometry.head[3]), s = Math.sin(geometry.head[3]);
      const scale = Math.max(geometry.span, Math.hypot(dx, dy) * 3);
      if (settings.sync && !current.faces.some((f) => f.letter === letter)) return;
      settings.commit({
        index,
        u: (dx * c + dy * s) / scale,
        v: (dy * c - dx * s) / scale,
        radius: settings.size / 100,
        power: settings.power / 100,
        tool: settings.tool
      }, letter);
    };
    canvas.onclick = (event) => {
      if (current) event.stopPropagation();
    };
    return (faces, size, settings, mark) => {
      const wasActive = !!current;
      current = faces?.length && settings.editing ? { faces, size, settings, mark } : null;
      if (!current) drag = null;
      if (wasActive === !!current) return;
      canvas.style.pointerEvents = current ? "auto" : "none";
      canvas.style.touchAction = current ? "none" : "auto";
      canvas.style.cursor = current ? "crosshair" : "";
    };
  }

  // src/mesh.js
  var ramp = (lo, hi, x) => {
    const t = Math.min(1, Math.max(0, (x - lo) / (hi - lo)));
    return t * t * (3 - 2 * t);
  };
  var band = (a, b, x) => 1 - ramp(a, b, x);
  var limit = (x) => Math.max(-0.035, Math.min(0.035, x));
  function displayPoints(region, size, settings) {
    const { points, geometry: g, brushes, pushes } = region;
    const { width: w, height: h } = size;
    if (!(settings.slim || settings.eyes || settings.smallFace || settings.smallHead || brushes.length)) return points;
    const result = points.slice();
    const [cx, cy, r, angle] = g.head;
    const c = Math.cos(angle), s = Math.sin(angle);
    const scale = g.confidence / 100;
    for (let i = 0; i < points.length; i += 2) {
      const sx = points[i] * w, sy = points[i + 1] * h;
      let x = sx, y = sy;
      for (let k = 0; k < 6; k++) {
        const dx = x - cx, dy = y - cy, u = (c * dx + s * dy) / r, v = (c * dy - s * dx) / r;
        const head = 155e-5 * settings.smallHead * band(1.18, 2.28, Math.hypot(u, (v + 0.28) * 0.82)) * band(1, 1.8, v);
        const face2 = 0.15 * settings.smallFace * scale * band(0.65, 1.58, Math.hypot(u, 0.855 * v)) * band(0.92, 1.45, v) * ramp(0.12, 0.79, Math.abs(u) + 0.5 * Math.abs(v));
        const j = u < 0 ? 0 : 2;
        const ex = x - g.eyes[j], ey = y - g.eyes[j + 1];
        const eye = band(0.05, 0.36, Math.hypot(ex, ey) / g.span);
        const jaw = Math.sign(u) * 0.1 * g.span * settings.slim * scale * (1 - eye) * band(0.05, 0.58, Math.hypot(x - g.jaw[j], y - g.jaw[j + 1]) / g.span);
        let tx = (dx - s * r * 0.28) * head + (dx + s * 0.3 * v * r) * face2 - ex * 0.36 * settings.eyes * scale * eye + c * jaw;
        let ty = (dy + c * r * 0.28) * head + (dy - c * 0.3 * v * r) * face2 - ey * 0.36 * settings.eyes * scale * eye + s * jaw;
        for (let b = 0; b < brushes.length; b += 4) {
          const a = x - brushes[b], d = y - brushes[b + 1];
          const weight = band(0, brushes[b + 2], Math.hypot(a, d));
          tx += (pushes[b / 2] + a * brushes[b + 3]) * weight;
          ty += (pushes[b / 2 + 1] + d * brushes[b + 3]) * weight;
        }
        const edge = ramp(0, 0.065, Math.min(x / w, y / h, 1 - x / w, 1 - y / h));
        const nx = sx - limit(tx / w) * edge * w, ny = sy - limit(ty / h) * edge * h;
        const delta = Math.abs(nx - x) + Math.abs(ny - y);
        x = nx;
        y = ny;
        if (delta < 0.02) break;
      }
      result[i] = x / w;
      result[i + 1] = y / h;
    }
    return result;
  }
  function createMesh(canvas) {
    let layer, ctx, last, style, lastEdges, segments;
    function hide() {
      if (layer && !layer.hidden) {
        layer.hidden = true;
        layer.style.visibility = "hidden";
      }
      last = null;
    }
    function render(faces, edges, settings, size, marker) {
      if (!settings.grid && !marker || !faces.length || !edges) return hide();
      if (!layer) {
        layer = document.createElement("canvas");
        layer.dataset.pottrace = "mesh";
        layer.style.cssText = canvas.style.cssText;
        layer.style.pointerEvents = "none";
        layer.setAttribute("aria-hidden", "true");
        canvas.after(layer);
        ctx = layer.getContext("2d");
      }
      const key = [
        settings.color,
        settings.opacity,
        settings.bold,
        settings.grid,
        settings.target,
        settings.size,
        marker?.index,
        marker?.region?.letter,
        ...faces.map((f) => f.letter)
      ].join("/");
      if (last === faces && key === style) return;
      last = faces;
      style = key;
      layer.hidden = false;
      layer.style.visibility = canvas.style.visibility;
      if (edges !== lastEdges) {
        const seen = /* @__PURE__ */ new Set();
        segments = [];
        for (let i = 0; i < edges.length; i += 2) {
          const a = edges[i], b = edges[i + 1], key2 = Math.min(a, b) * 512 + Math.max(a, b);
          if (!seen.has(key2)) segments.push(2 * a, 2 * b);
          seen.add(key2);
        }
        lastEdges = edges;
      }
      const w = size.width * 3, h = size.height * 3;
      if (layer.width !== w || layer.height !== h) {
        layer.width = w;
        layer.height = h;
      }
      ctx.clearRect(0, 0, w, h);
      ctx.lineJoin = "round";
      ctx.lineWidth = settings.bold ? 2 : 1;
      for (const region of faces) {
        const p = region.display;
        const span = region.geometry.span * 3;
        if (settings.grid) {
          ctx.beginPath();
          for (let i = 0; i < segments.length; i += 2) {
            const a = segments[i], b = segments[i + 1];
            ctx.moveTo(p[a] * w, p[a + 1] * h);
            ctx.lineTo(p[b] * w, p[b + 1] * h);
          }
          ctx.globalAlpha = settings.opacity / 100 * Math.min(1, Math.max(0.32, span / 130));
          ctx.strokeStyle = settings.color;
          ctx.stroke();
          ctx.globalAlpha = 1;
          if (region.letter) {
            const x = p[20] * w, y = Math.max(34, p[21] * h - 14);
            ctx.fillStyle = region.letter === settings.target ? "#ffcf70" : "#74eaff";
            ctx.font = "bold 32px system-ui";
            ctx.textAlign = "center";
            ctx.strokeStyle = "#152330";
            ctx.lineWidth = 4;
            ctx.strokeText(region.letter, x, y);
            ctx.fillText(region.letter, x, y);
            ctx.lineWidth = settings.bold ? 2 : 1;
          }
        }
        if (marker?.region === region) {
          const x = p[2 * marker.index] * w, y = p[2 * marker.index + 1] * h;
          ctx.strokeStyle = ctx.fillStyle = "#ffcf70";
          ctx.beginPath();
          ctx.arc(x, y, 5, 0, 2 * Math.PI);
          ctx.fill();
          ctx.beginPath();
          ctx.arc(x, y, span * settings.size / 100, 0, 2 * Math.PI);
          ctx.stroke();
        }
      }
    }
    return { render, hide, dispose() {
      layer?.remove();
    } };
  }

  // src/beauty.frag
  var beauty_default = "#version 300 es\nprecision highp float;\nuniform sampler2D source, mask, person;\nuniform vec4 bounds;\nuniform vec2 size;\nuniform vec4 head, eyes, jaw, shape;\nuniform vec4 trunk, torso, legs;\nuniform vec4 limb[8];\nuniform vec3 beauty;\nuniform vec2 body;\nuniform float radius;\nuniform int edits;\nuniform vec4 brushes[24];\nuniform vec2 pushes[24];\nin vec2 uv;\nflat in float matchFrame;\nout vec4 color;\n\nfloat skin(vec3 c) {\n  float y = dot(c, vec3(.2126, .7152, .0722));\n  vec2 chroma = vec2((c.b-y)/1.8556, (c.r-y)/1.5748);\n  vec2 d = (chroma - vec2(-.083,.108)) / vec2(.115,.125);\n  return (1. - smoothstep(.4, 1., dot(d,d))) * smoothstep(.05,.21,y) * (1. - smoothstep(.79,.98,y));\n}\n\nfloat band(float lo, float hi, float x) { return 1. - smoothstep(lo,hi,x); }\nvec2 faceOffset(vec2 p) {\n  vec2 across = vec2(cos(head.w),sin(head.w));\n  vec2 down = vec2(-across.y,across.x);\n  vec2 d = p - head.xy;\n  float u = dot(d,across)/head.z, v = dot(d,down)/head.z;\n  if (abs(u) > 2.5 || abs(v) > 3.2) return vec2(0.);\n  // Small head includes hair. Small face tapers at cheeks and chin.\n  vec2 offset = (d + down*head.z*.28) * (.155 * shape.w *\n    band(1.18,2.28,length(vec2(u,(v+.28)*.82))) * band(1.,1.8,v));\n  offset += (d-down*.3*dot(d,down)) * (.15 * shape.z * band(.65,1.58,length(vec2(u,.855*v))) *\n    band(.92,1.45,v) * smoothstep(.12,.79,abs(u)+.5*abs(v)));\n  float span = distance(eyes.xy, eyes.zw);\n  if (span > 0.) {\n    vec2 eye = p - (u < 0. ? eyes.xy : eyes.zw);\n    float eyeWeight = band(.05,.36,length(eye)/span);\n    float cheek = distance(p,u < 0. ? jaw.xy : jaw.zw)/span;\n    offset -= eye * (.36 * shape.y * eyeWeight);\n    offset += across * (sign(u) * .1 * span * shape.x * band(.05,.58,cheek) * (1.-eyeWeight));\n  }\n  return offset;\n}\n\n// Pose coordinates follow the shoulder-to-pelvis axis, including a tilted torso.\n// Blend overlapping leg capsules at the knee instead of narrowing it twice.\nvec2 bodyOffset(vec2 p, out float support) {\n  support = 0.;\n  vec2 down = trunk.zw, lateral = vec2(down.y,-down.x);\n  float width = torso.x, height = torso.y;\n  float y = dot(p-trunk.xy,down), x = dot(p-trunk.xy,lateral);\n  if (width == 0. || y < -.28 * width) return vec2(0.);\n  vec2 shift = vec2(0.);\n  if (height > 0.) {\n    float t = y / height;\n    float r = mix(.56*width,.68*torso.z,clamp(t,0.,1.));\n    float u = abs(x)/max(r,.25*width);\n    float waist = smoothstep(-.04,.43,t)*band(.83,1.26,t)*band(.89,1.91,u);\n    shift = lateral * (.195 * legs.x * x * waist);\n    support = smoothstep(-.18,.04,t)*band(.98,1.17,t)*band(.9,1.18,u);\n  }\n  float weight = 0.;\n  vec2 narrow = vec2(0.);\n  for (int i=0; i<8; i++) {\n    vec2 a = limb[i].xy, line = limb[i].zw-a;\n    float len2 = dot(line,line);\n    if (len2 < 1.) continue;\n    float at = dot(p-a,line)/len2;\n    vec2 delta = p-a-line*clamp(at,0.,1.);\n    float r = width * (i<4 ? (i%2==0 ? .17 : .135) : (i%2==0 ? .235 : .17));\n    float dist = length(delta)/r;\n    support = max(support,band(.82,1.22,dist));\n    if (i >= 4) {\n      float w = band(.72,2.2,dist);\n      narrow += (p-a-line*at) * w;\n      weight += w;\n    }\n  }\n  if (y < .05*width && abs(x) < .42*width) support = 0.;\n  shift += narrow * (.25 * legs.y / max(1.,weight));\n  if (torso.w > 0.) {\n    float z = (y-height)/torso.w;\n    float stretch = smoothstep(-.26,.68,z)*band(.9,1.22,z)*min(1.,weight);\n    shift -= down * (min(.032*size.y,.074*torso.w)*legs.z*stretch);\n  }\n  return shift;\n}\n\nconst vec2 taps[8] = vec2[8](\n  vec2(1.,0.), vec2(-1.,0.), vec2(0.,1.), vec2(0.,-1.),\n  vec2(.71,.71), vec2(-.71,.71), vec2(-.71,-.71), vec2(.71,-.71)\n);\nfloat coverage(vec2 pos, bool face) {\n  if (radius < 0.) return 1.;\n  return face ? texture(mask,pos).a : smoothstep(.55,.91,texture(person,pos).r);\n}\n\nvoid main() {\n  // The fast path copies the same video texture as the effect, including\n  // when the identity guard rejects a stale result after a camera cut.\n  if (matchFrame==0. || any(lessThan(uv,bounds.xy)) || any(greaterThan(uv,bounds.zw))) {\n    color=vec4(texture(source,uv).rgb,1.);\n    return;\n  }\n  vec2 p = uv*size;\n  float support = 0.;\n  vec2 shift = vec2(0.);\n  if (torso.x > 0.) shift = bodyOffset(p,support);\n  if (head.z > 0. && any(greaterThan(shape,vec4(0.)))) shift += faceOffset(p);\n  for (int i=0; i<edits; i++) {\n    vec4 brush = brushes[i];\n    vec2 delta = p-brush.xy;\n    shift += (pushes[i]+brush.w*delta) * band(0.,brush.z,length(delta));\n  }\n  vec2 edge = min(uv,1.-uv);\n  vec2 pos = uv + matchFrame*clamp(shift/size,vec2(-.035),vec2(.035))*smoothstep(0.,.065,min(edge.x,edge.y));\n  float maskAlpha = radius > 0. ? texture(mask,pos).a : 0.;\n  bool face = radius < 0. || maskAlpha > 0.;\n  vec3 base = texture(source,pos).rgb;\n  color = vec4(base,1.);\n  if (face || support > 0.) {\n    bool preciseFace = maskAlpha > 0.;\n    float amount = preciseFace ? maskAlpha * skin(base) : coverage(pos,face) * skin(base) * (face ? 1. : support);\n    if (amount > .001) {\n      float r = face ? abs(radius) : max(1.,torso.x*.025);\n      float smoothing=face ? beauty.x : min(1.,body.x+.14*body.y);\n      vec3 soft=base;\n      if (smoothing>0.) {\n        vec3 sum = base;\n        float total = 1.;\n        for (int i=0; i<8; i++) {\n          // Two distances remove fine grain and larger blemishes without\n          // increasing the tap count. The mask excludes eyes and lips.\n          vec2 stepUV = taps[i]*r/size;\n          vec2 offset = stepUV * (preciseFace ? (i<4 ? .43 : 1.) : .65);\n          vec3 c = texture(source,pos+offset).rgb;\n          float confidence = coverage(pos+offset,face);\n          float w = confidence*exp(-dot(c-base,c-base)*(preciseFace ? 48. : 75.));\n          sum += c*w;\n          total += w;\n        }\n        if (preciseFace) smoothing *= 1.+.45*(1.-smoothing);\n        soft = mix(base,sum/total,smoothing);\n      }\n      float lift = face ? (preciseFace ? .50 : .32)*beauty.y : .38*body.y;\n      vec3 c = soft + lift*soft*(1.-soft);\n      if (face) c += beauty.z*vec3(.06,.008,-.07);\n      else c = mix(c,vec3(dot(c,vec3(.2126,.7152,.0722))),body.y*.13);\n      color = vec4(mix(base,c,amount*matchFrame),1.);\n    }\n  }\n}\n";

  // src/studio.js
  var face = [
    ["smooth", "磨皮", 65],
    ["lift", "肤色提亮", 38],
    ["tone", "肤色冷暖", 0, -50, 50],
    ["slim", "瘦脸", 0],
    ["eyes", "大眼", 0],
    ["smallFace", "小脸", 0]
  ];
  var body = [
    ["smallHead", "小头", 0],
    ["waist", "瘦身", 0],
    ["thinLeg", "瘦腿", 0],
    ["legLength", "长腿", 0],
    ["bodySmooth", "身体磨皮", 0],
    ["white", "身体美白", 0]
  ];
  var presets = { 自然: [20, 8, 0], 清透: [12, 18, 3], 柔和: [35, 10, 5], 加强: [90, 60, 2] };
  function customize({ section, control, values, add, update }) {
    const button = (parent, text, action) => {
      const el = add(parent, "button", text);
      el.onclick = action;
      return el;
    };
    const tabs = add(section, "nav");
    const options = add(section, "div");
    const display = add(section, "div");
    const quality = add(display, "select");
    quality.setAttribute("aria-label", "播放画质");
    for (const [value, text] of [["auto", "自动"], ["fast", "流畅"], ["detail", "高清"]]) {
      add(quality, "option", text).value = value;
    }
    quality.onchange = update;
    const stats = add(display, "small", "播放时显示特效帧率");
    stats.dataset.performance = "";
    stats.title = "每秒提交美颜画面的次数、浏览器报告的掉帧比例和美颜输出尺寸";
    const identity = add(section, "small");
    identity.hidden = true;
    identity.dataset.person = "";
    let target = null;
    const pages = ["美颜", "美体", "精修"].map((label2, index) => {
      const tab = button(tabs, label2, () => select(index));
      return { tab, view: add(section, "article") };
    });
    function select(index) {
      pages.forEach(({ tab, view }, i) => {
        tab.setAttribute("aria-pressed", i === index);
        view.hidden = i !== index;
      });
      if (index !== 2 && edit.checked) {
        edit.checked = false;
        update();
      }
    }
    const precise = check("精准面部", pages[0].view);
    precise.checked = true;
    const hint = add(pages[0].view, "small", "基础模式按肤色处理整幅画面，可能影响相近颜色的背景。");
    hint.hidden = true;
    const looks = add(pages[0].view, "nav");
    const setters = {};
    function apply(list, preset = list.map(() => 0)) {
      preset.forEach((v, i) => setters[list[i][0]](v));
      update();
    }
    for (const [name, preset] of Object.entries(presets)) button(looks, name, () => apply(face, preset));
    for (const [i, list] of [face, body].entries()) {
      const parent = pages[i].view;
      for (const spec of list) setters[spec[0]] = control(parent, spec);
      button(parent, i ? "美体归零" : "美颜归零", () => apply(list));
    }
    const tools = pages[2].view;
    function check(name, parent = tools) {
      const label2 = add(parent, "label");
      const input = add(label2, "input");
      input.type = "checkbox";
      input.onchange = update;
      label2.append(name);
      return input;
    }
    const grid = check("显示面部网格", options);
    const person = check("同一人物精修同步", options);
    person.parentElement.title = "首次使用按需加载约 49 MB。本片内匹配，关闭或换片即清除。";
    const edit = check("在画面上精修");
    person.onchange = () => {
      clear();
      identity.hidden = !person.checked;
      identity.textContent = "正在加载人物模型 · 首次约 49 MB";
      update();
    };
    precise.onchange = () => {
      hint.hidden = precise.checked;
      options.hidden = !precise.checked;
      pages[1].tab.disabled = pages[2].tab.disabled = !precise.checked;
      for (const [id] of face.slice(3)) section.querySelector("#" + id).disabled = !precise.checked;
      if (!precise.checked) {
        edit.checked = grid.checked = person.checked = false;
        identity.hidden = true;
        clear();
      }
      update();
    };
    edit.onchange = () => {
      if (edit.checked) grid.checked = true;
      update();
    };
    const row = add(tools, "div");
    const tool = add(row, "select");
    tool.setAttribute("aria-label", "精修工具");
    for (const [id, name] of Object.entries({
      push: "推移塑形",
      grow: "局部放大",
      shrink: "局部收缩",
      correct: "校正定位",
      protect: "保护肤质",
      restore: "恢复肤质处理"
    })) add(tool, "option", name).value = id;
    const color = add(row, "input");
    color.type = "color";
    color.value = "#75e2ff";
    color.setAttribute("aria-label", "网格颜色");
    color.oninput = tool.onchange = update;
    control(tools, ["size", "精修范围", 45, 10, 100]);
    control(tools, ["power", "精修力度", 50, 1, 100]);
    control(tools, ["opacity", "网格透明度", 65, 10, 100]);
    const bold = check("加粗网格");
    const bar = add(tools, "nav");
    const edits = [], future = [];
    function sync() {
      undo.disabled = !edits.length;
      redo.disabled = !future.length;
      reset.disabled = !edits.length && !future.length;
    }
    function clear() {
      target = null;
      edits.length = future.length = 0;
      sync();
    }
    function report(state, letters) {
      if (!person.checked) return;
      const names = letters.map((name) => name || "待确认").join("、") || "无人脸";
      const text = state === "error" ? "人物模型不可用，取消同步可继续普通精修" : typeof state === "number" ? state === 100 ? "正在校验并初始化人物模型" : "正在加载人物模型 · " + state + "% / 约 49 MB" : state !== "ready" ? "正在加载人物模型 · 首次约 49 MB" : "当前画面 " + names + " · " + (target ? "精修目标 " + target : "首次精修绑定人物");
      if (identity.textContent !== text) identity.textContent = text;
    }
    function move(source, target2) {
      if (source.length) {
        target2.push(source.pop());
        sync();
        update();
      }
    }
    const undo = button(bar, "撤销", () => move(edits, future));
    const redo = button(bar, "重做", () => move(future, edits));
    const reset = button(bar, "清空", () => {
      clear();
      update();
    });
    tools.addEventListener("keydown", (e) => {
      if (!e.ctrlKey || !["z", "y"].includes(e.key.toLowerCase())) return;
      e.preventDefault();
      (e.key.toLowerCase() === "z" ? undo : redo).click();
    });
    function commit(stroke, letter) {
      if (person.checked) {
        if (!letter || target && letter !== target) {
          identity.textContent = target ? "已绑定 " + target + "，请先清空再换人" : "等待清晰正脸并确认编号后再精修";
          return;
        }
        target = letter;
      }
      if (edits.length === 24) edits.shift();
      edits.push(stroke);
      future.length = 0;
      sync();
      update();
    }
    add(tools, "small", "建议暂停后点按或拖动。最多 24 步。同步只在本片生效，换人前请清空。");
    select(0);
    sync();
    return {
      stats(sample, w, h) {
        stats.textContent = sample ? (sample.fps > 0 ? "特效 " + Math.round(sample.fps) + " fps · " + w + "×" + h : "原画") + " · 掉帧 " + sample.drop.toFixed(1) + "%" : "播放时显示特效帧率";
      },
      clear(keepTarget) {
        if (!keepTarget || !person.checked) clear();
      },
      settings() {
        if (!precise.checked) {
          const { smooth, lift, tone } = values;
          return smooth || lift || tone ? { basic: true, smooth, lift, tone, quality: quality.value } : null;
        }
        const needFace = face.some(([key]) => values[key]) || grid.checked || edit.checked || person.checked || edits.length > 0;
        const needBody = body.some(([key]) => values[key]);
        if (!needFace && !needBody) return null;
        return {
          ...values,
          needFace,
          needBody,
          quality: quality.value,
          grid: grid.checked,
          editing: edit.checked,
          tool: tool.value,
          color: color.value,
          bold: bold.checked,
          edits,
          commit,
          clear,
          sync: person.checked,
          target,
          report
        };
      }
    };
  }

  // src/beauty.js
  var title = "网页美颜";
  var zero = [0, 0, 0, 0];
  var fullFrame = [0, 0, 1, 1];
  function setup(gl, program, texture) {
    const u = Object.fromEntries([
      "size",
      "head",
      "eyes",
      "jaw",
      "shape",
      "trunk",
      "torso",
      "legs",
      "limb",
      "beauty",
      "body",
      "radius",
      "edits",
      "brushes",
      "pushes",
      "bounds"
    ].map((name) => [name, gl.getUniformLocation(program, name)]));
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    for (const [name, index] of [["mask", 1], ["person", 2]]) {
      gl.uniform1i(gl.getUniformLocation(program, name), index);
      texture(gl.TEXTURE0 + index);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
    }
    let lastFace, lastPose;
    function upload(unit, image) {
      gl.activeTexture(unit);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, image);
    }
    return ({ region, pose, size, settings: s }) => {
      const face2 = region?.geometry;
      if (region !== lastFace) {
        if (region) {
          upload(gl.TEXTURE1, region.mask);
          if (region.brushes.length) {
            gl.uniform4fv(u.brushes, region.brushes);
            gl.uniform2fv(u.pushes, region.pushes);
          }
        }
        lastFace = region;
      }
      if (pose !== lastPose) {
        if (pose) {
          gl.activeTexture(gl.TEXTURE2);
          gl.texImage2D(gl.TEXTURE_2D, 0, gl.R8, pose.width, pose.height, 0, gl.RED, gl.UNSIGNED_BYTE, pose.alpha);
          gl.uniform4fv(u.limb, pose.limbs);
        }
        lastPose = pose;
      }
      gl.uniform2f(u.size, size.width, size.height);
      gl.uniform1f(u.radius, s.basic ? -1.5 : region?.radius ?? 0);
      gl.uniform1i(u.edits, (region?.brushes.length ?? 0) / 4);
      gl.uniform4fv(u.eyes, face2?.eyes ?? zero);
      gl.uniform4fv(u.jaw, face2?.jaw ?? zero);
      gl.uniform4fv(u.head, face2?.head ?? pose?.head ?? zero);
      const warp = (face2?.confidence ?? 0) / 100;
      gl.uniform4fv(u.shape, s.basic ? zero : [s.slim * warp, s.eyes * warp, s.smallFace * warp, s.smallHead / 100]);
      gl.uniform3f(u.beauty, s.smooth / 100, s.lift / 100, s.tone / 50);
      gl.uniform2f(u.body, (s.bodySmooth ?? 0) / 100, (s.white ?? 0) / 100);
      gl.uniform4fv(u.trunk, pose ? [...pose.shoulder, ...pose.down] : zero);
      gl.uniform4fv(u.torso, pose ? [pose.breadth, pose.torso, pose.hipWidth, pose.reach] : zero);
      gl.uniform4fv(u.legs, pose ? [s.waist / 100, pose.legs ? s.thinLeg / 100 : 0, s.legLength / 100, 0] : zero);
      let bounds = fullFrame;
      if (!pose && face2 && !region.brushes.length) {
        const [x, y, r] = face2.head;
        const margin = r * (s.smallHead ? 3.3 : 2.25);
        bounds = [(x - margin) / size.width, (y - margin) / size.height, (x + margin) / size.width, (y + margin) / size.height];
      }
      gl.uniform4fv(u.bounds, bounds);
    };
  }
  function createEffect(canvas, video, refresh, fail) {
    const renderer = createRenderer(canvas, beauty_default, setup, true);
    let tracker;
    const editor = createEditor(canvas);
    const mesh = createMesh(canvas);
    let faces = [], maskCanvas, marker;
    let bodyTracker, poseError = false;
    let previous, region, lastStyle, lastPose, pose;
    function faceResult(frame, size, s) {
      const samples = frame?.faces ?? [];
      const letters = frame?.letters ?? samples.map(() => null);
      s.report(tracker?.identification, letters);
      const selected = s.target ? letters.indexOf(s.target) : -1;
      const points = samples[Math.max(0, selected)];
      const style = JSON.stringify([s.grid, s.editing, s.slim, s.eyes, s.smallFace, s.smallHead, s.target, letters, s.edits]);
      if (previous === points && lastStyle === style) return;
      if (!s.sync && previous && points && s.edits.length) {
        const move = Math.hypot((points[2] - previous[2]) * size.width, (points[3] - previous[3]) * size.height);
        if (move > region.geometry.span * 0.65) s.clear();
      }
      faces = [];
      region = null;
      marker = null;
      const apply = !s.sync || selected >= 0 && letters.every(Boolean);
      const options = apply ? s : { ...s, edits: [] };
      for (const sample of samples) {
        const primary = sample === points;
        const corrected = primary ? correct(sample, size, options.edits) : sample;
        const geometry = faceGeometry(corrected, size);
        if (!(geometry.span >= 6 && Number.isFinite(geometry.span))) continue;
        const letter = letters[samples.indexOf(sample)];
        if (primary) {
          const mask = makeMask(corrected, video, maskCanvas);
          if (!mask) continue;
          maskCanvas = mask.mask;
          region = decorate(mask, corrected, geometry, size, options);
          if (apply && selected >= 0 && s.edits.length) region.check = frame.checks?.[selected];
          region.letter = letter;
          if (s.grid || s.editing) region.display = displayPoints(region, size, s);
          faces.unshift(region);
        } else {
          faces.push({ points: sample, display: sample, geometry, letter });
        }
      }
      if (!region && !s.sync && s.edits.length) s.clear();
      lastStyle = style;
      previous = region ? points : void 0;
    }
    function bodyResult(mediaTime, size, needed, level) {
      if (!needed || poseError) {
        lastPose = pose = null;
        return;
      }
      bodyTracker ??= createTracker(video, refresh, () => {
        poseError = true;
        bodyTracker.dispose();
        refresh();
      }, true);
      const sample = bodyTracker.sample(mediaTime, level);
      if (sample !== lastPose) {
        const geometry = sample && poseGeometry(sample.joints, size);
        pose = geometry && { ...sample, ...geometry };
        lastPose = sample;
      }
    }
    return {
      render(mediaTime, s, level = 0) {
        const size = analysisSize(video);
        if (s.basic) {
          mesh.hide();
          tracker?.dispose();
          bodyTracker?.dispose();
          tracker = bodyTracker = void 0;
          previous = region = lastPose = pose = null;
          poseError = false;
          editor(null);
          renderer.draw(video, { size, settings: s, level });
          return ["active", "已启用 · 基础美颜"];
        }
        if (s.needFace || s.smallHead) tracker ??= createTracker(video, refresh, fail);
        tracker?.configure(s.sync, s.grid || s.sync, s.report);
        const points = s.needFace || s.smallHead ? tracker.sample(mediaTime, level) : null;
        faceResult(points && tracker.visible, size, s);
        const mark = (hit) => {
          marker = hit;
          mesh.render(faces, tracker?.edges, s, size, marker);
        };
        editor(s.sync ? faces : faces.slice(0, 1), size, s, mark);
        mark(s.editing ? marker : null);
        const needPose = !!(s.waist || s.thinLeg || s.legLength || s.bodySmooth || s.white || s.smallHead && !region);
        bodyResult(mediaTime, size, needPose, level);
        const faceActive = region && s.needFace;
        const headActive = s.smallHead && (region || pose?.head);
        const bodyActive = headActive || pose && (s.waist && pose.torso || s.legLength && pose.reach || s.thinLeg && pose.legs || s.bodySmooth || s.white);
        const loading = points === void 0 || needPose && !poseError && lastPose === void 0;
        const missing = s.thinLeg && !pose?.legs || s.legLength && !pose?.reach || s.waist && !pose?.torso || s.smallHead && !headActive;
        let notice = "";
        if (needPose && poseError) notice = "美体模型不可用";
        else if (loading) notice = "正在加载模型";
        else if (needPose && !pose) notice = "等待清晰的单人姿态";
        else if (missing) notice = "部分身体定位不清，已跳过";
        else if (s.needFace && !region) notice = "未定位到清晰人脸";
        if (!faceActive && !bodyActive) {
          return [loading ? "loading" : "waiting", notice + "，保持原画"];
        }
        renderer.draw(video, { region, pose, size, settings: s, level });
        const active = faceActive && bodyActive ? "美颜与美体" : faceActive ? "单脸美颜" : "美体";
        return ["active", "已启用 · " + active + (notice ? " · " + notice : "")];
      },
      suspend(comparing) {
        if (!comparing) tracker?.configure(false, false);
        editor(null);
        mesh.hide();
      },
      reset(replaced) {
        if (replaced) tracker?.configure(false, false);
        tracker?.reset();
        bodyTracker?.reset();
        editor(null);
        mesh.hide();
        faces = [];
        marker = null;
        previous = region = lastPose = pose = null;
      },
      dispose() {
        tracker?.dispose();
        bodyTracker?.dispose();
        mesh.dispose();
        renderer.dispose();
      }
    };
  }

  // src/main.js
  var label = "PotTrace · 开启 / 关闭" + title;
  var close;
  function toggle(site) {
    if (close) return close();
    if (site && matches(site, new URL(location.href))) {
      close = start(site, beauty_exports, () => {
        close = void 0;
      });
    }
  }
  function manageSites() {
    const key = "approved-origins";
    const origin = location.origin;
    const read = () => {
      const list = GM_getValue(key, []);
      return Array.isArray(list) ? list : [];
    };
    let enabled;
    const commands = [];
    function sync(list) {
      const allowed = list.includes(origin);
      if (allowed === enabled) return;
      enabled = allowed;
      if (!enabled) close?.();
      for (const id of commands.splice(0)) GM_unregisterMenuCommand(id);
      if (enabled) {
        commands.push(GM_registerMenuCommand(label, () => {
          const site = siteFor(new URL(location.href), read());
          if (close || site) toggle(site);
          else alert("PotTrace 仅支持该站点的普通点播视频页。");
        }));
      }
      const action = allowed ? "删除" : "添加";
      commands.push(GM_registerMenuCommand("PotTrace · " + action + "当前站点", () => {
        const next = new Set(read());
        if (allowed) next.delete(origin);
        else next.add(origin);
        GM_setValue(key, [...next]);
        sync([...next]);
      }));
    }
    GM_addValueChangeListener(key, (_key, _old, list, remote) => {
      if (remote) sync(Array.isArray(list) ? list : []);
    });
    sync(read());
  }
  if (window.top === window && location.protocol === "https:") {
    if (false) {
      const site = sites.find((candidate) => matches(candidate, new URL(location.href)));
      if (site) GM_registerMenuCommand(label, () => toggle(site));
    } else manageSites();
  }
})();
