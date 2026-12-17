export function visibleVideo(v) {
  return v instanceof HTMLVideoElement && v.checkVisibility({ opacityProperty: true, visibilityProperty: true })
    && v.clientWidth && v.clientHeight;
}

export function watchPlayer(selector, onChange) {
  const events = new AbortController();
  const options = { signal: events.signal };
  window.addEventListener("popstate", onChange, options);
  window.navigation?.addEventListener("navigatesuccess", onChange, options);

  const relevant = selector + ", video";
  const touchesPlayer = node => node.nodeType === 1 && (node.matches(relevant) || node.querySelector(relevant));
  const observer = new MutationObserver(records => {
    // Ignore frequent subtitle, danmaku and control mutations.
    const changed = records.some(record => record.type === "attributes" ?
      record.target.matches(relevant) :
      [...record.addedNodes, ...record.removedNodes].some(touchesPlayer));
    if (changed) onChange();
  });
  observer.observe(document.documentElement, {
    subtree: true, childList: true, attributeFilter: ["class", "style", "src", "hidden", "video-id"]
  });
  return () => {
    events.abort();
    observer.disconnect();
  };
}
