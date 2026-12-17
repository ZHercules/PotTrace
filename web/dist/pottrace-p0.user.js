// ==UserScript==
// @name         PotTrace 网页美颜 · 读帧验证
// @namespace    https://github.com/ZHercules/PotTrace
// @version      0.3.3
// @description  手动验证普通点播视频的 WebGL2 原画复制、局部着色与回退。
// @match        https://www.bilibili.com/video/*
// @match        https://www.youtube.com/watch*
// @noframes
// @sandbox      DOM
// @run-at       document-idle
// @grant        GM_registerMenuCommand
// ==/UserScript==
(() => {
  var __defProp = Object.defineProperty;
  var __export = (target, all) => {
    for (var name in all)
      __defProp(target, name, { get: all[name], enumerable: true });
  };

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

  // src/probe.js
  var probe_exports = {};
  __export(probe_exports, {
    controls: () => controls,
    createEffect: () => createEffect,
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
  function createRenderer(canvas, fragment2, setup, adaptive = false) {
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
      compile(gl, program, gl.FRAGMENT_SHADER, fragment2);
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
      gl.useProgram(program);
      texture(gl.TEXTURE0);
      bind = setup(gl, program, texture);
      const verify = gl.getUniformLocation(program, "verify");
      const anchors = gl.getUniformLocation(program, "anchors");
      let check = true;
      return { draw, dispose };
    } catch (error) {
      dispose();
      throw error;
    }
  }

  // src/probe.js
  var title = "读帧验证";
  var controls = [["tint", "局部着色", 45], ["copy", "仅复制原帧", false]];
  var fragment = `#version 300 es
precision highp float;
uniform sampler2D source;
uniform float strength;
in vec2 uv;
out vec4 color;
void main() {
  vec3 original = texture(source, uv).rgb;
  float spot = 1.0 - smoothstep(0.12, 0.19, length((uv - 0.5) * vec2(1.3, 1.0)));
  color = vec4(mix(original, vec3(0.0, 0.86, 0.78), strength * spot), 1.0);
}`;
  function createEffect(canvas, video) {
    const renderer = createRenderer(canvas, fragment, (gl, program) => {
      const strength = gl.getUniformLocation(program, "strength");
      return (tint) => gl.uniform1f(strength, tint);
    });
    return {
      render(_, { copy, tint }) {
        renderer.draw(video, copy ? 0 : tint / 100);
        return ["active", copy ? "已启用 · 原帧复制" : "已启用 · 局部着色"];
      },
      dispose: renderer.dispose
    };
  }

  // src/main.js
  var label = "PotTrace · 开启 / 关闭" + title;
  var close;
  function toggle(site) {
    if (close) return close();
    if (site && matches(site, new URL(location.href))) {
      close = start(site, probe_exports, () => {
        close = void 0;
      });
    }
  }
  if (window.top === window && location.protocol === "https:") {
    if (true) {
      const site = sites.find((candidate) => matches(candidate, new URL(location.href)));
      if (site) GM_registerMenuCommand(label, () => toggle(site));
    } else manageSites();
  }
})();
