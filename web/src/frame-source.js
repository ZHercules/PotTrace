// A cancelled frame may already be queued when the user seeks or closes the panel.
export function followFrames(video, draw, clear, fail) {
  const events = new AbortController();
  const on = (name, fn) => video.addEventListener(name, fn, { signal: events.signal });
  let generation = 0;
  let callback;
  let lastTime;

  function invalidate() {
    generation++;
    if (callback != null) video.cancelVideoFrameCallback(callback);
    callback = undefined;
    lastTime = undefined;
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
      callback = undefined;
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
