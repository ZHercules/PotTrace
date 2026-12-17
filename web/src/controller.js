import { matches } from "./sites/registry.js";
import { createOverlay } from "./overlay.js";
import { followFrames } from "./frame-source.js";
import { createPanel } from "./panel.js";

export function start(site, mode, onClose) {
  const events = new AbortController();
  let session;
  let failed = false;
  const panel = createPanel(mode, refresh, close);
  const unwatch = site.watch(reconcile);

  function detach() {
    if (!session) return;
    session.frames?.stop();
    session.overlay.dispose();
    session.effect?.dispose();
    session = undefined;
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
    if (!matches(site, new URL(location.href))) return close();
    const full = document.fullscreenElement;
    panel.mount(full && !(full instanceof HTMLVideoElement) ? full : document.body);
    if (failed) return;
    try {
      const target = site.resolve();
      if (!target || document.pictureInPictureElement || (full && (!site.capabilities.containerFullscreen
          || !full.contains(target.mount) || !(full.contains(target.root) || target.root.contains(full))))) {
        detach();
        panel.status("waiting", "等待可用的主视频，保持原画");
        return;
      }
      if (!session || session.key !== target.key || session.video !== target.video
          || session.mount !== target.mount || !session.overlay.canvas.isConnected) {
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
