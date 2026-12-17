// Observe presentation as well as decoding. A slow page can miss presentation
// callbacks even while the decoder reports no dropped frames.
export function playbackBudget(report) {
  let start, count=0, level=0, healthy=0, draws=0, cost=0;
  return {
    observe(now,presented,quality,rendered=true,work=0) {
      if (!start || now-start.now > 3000 || presented<start.presented ||
          quality.totalVideoFrames<start.totalVideoFrames) {
        start={now,presented,...quality};
        count=draws=cost=0;
        return level;
      }
      const elapsed=now-start.now;
      if (rendered) draws++;
      cost+=work;
      if (++count<2 || elapsed<900) return level;
      const total=quality.totalVideoFrames-start.totalVideoFrames;
      const dropped=quality.droppedVideoFrames-start.droppedVideoFrames;
      const skipped=Math.max(0,presented-start.presented-count);
      if (total>=8 && draws) {
        if (Math.max(dropped,skipped)>total*.03 || cost>elapsed*.45) {
          level=Math.min(2,level+1);
          healthy=0;
        } else if (dropped===0 && skipped===0 && cost<elapsed*.22) {
          if (++healthy>=12) {level=Math.max(0,level-1);healthy=0;}
        } else healthy=0;
      }
      report?.({fps:draws*1000/elapsed,drop:total>0 ? dropped*100/total : 0});
      start={now,presented,...quality};
      count=draws=cost=0;
      return level;
    }
  };
}

// A cancelled frame may already be queued when the user seeks or closes the panel.
export function followFrames(video, draw, clear, fail, report) {
  const events = new AbortController();
  const on = (name, fn) => video.addEventListener(name, fn, { signal: events.signal });
  let generation = 0;
  let callback;
  let lastTime;
  let budget=playbackBudget(report), level=0;

  function invalidate(event) {
    generation++;
    if (callback != null) video.cancelVideoFrameCallback(callback);
    callback = undefined;
    lastTime = undefined;
    budget=playbackBudget(report);
    report?.(null);
    level=0;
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
      const active=draw(mediaTime,video.paused ? 0 : level);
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
      callback = undefined;
      next();
      const start=performance.now();
      const rendered=render(frame.mediaTime);
      if (current===generation && !video.paused && video.getVideoPlaybackQuality) {
        const q=video.getVideoPlaybackQuality();
        level=budget.observe(now,frame.presentedFrames,{
          totalVideoFrames:q.totalVideoFrames,droppedVideoFrames:q.droppedVideoFrames
        },!!rendered,performance.now()-start);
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
  on("pause", () => { budget=playbackBudget(report); report?.(null); render(); });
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
