// ==UserScript==
// @name         PotTrace 网页美颜 · 读帧验证
// @namespace    https://github.com/ZHercules/PotTrace
// @version      0.1.0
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
  function createRenderer(canvas, fragment2, setup) {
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
      const bind = setup(gl, program, texture);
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
  var site = sites.find((candidate) => matches(candidate, new URL(location.href)));
  if (window.top === window && site) {
    let close;
    GM_registerMenuCommand("PotTrace · 开启 / 关闭" + title, () => {
      if (close) close();
      else if (matches(site, new URL(location.href))) close = start(site, probe_exports, () => {
        close = void 0;
      });
    });
  }
})();
