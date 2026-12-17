export function createOverlay({ video, mount }, onResize) {
  const canvas = document.createElement("canvas");
  canvas.dataset.pottrace = "frame";
  canvas.setAttribute("aria-hidden", "true");
  // Stay in the video layer, before the site's controls, subtitles and danmaku.
  canvas.style.cssText = "position:absolute;display:block;pointer-events:none;visibility:hidden;margin:0;border:0;padding:0;max-width:none;max-height:none";
  video.after(canvas);

  function align() {
    const style = getComputedStyle(video);
    if (!video.isConnected || canvas.parentElement !== mount || !video.offsetWidth || !video.offsetHeight
        || video.offsetParent !== canvas.offsetParent || style.transform !== "none"
        || video.clientWidth !== video.offsetWidth || video.clientHeight !== video.offsetHeight) {
      return false;
    }
    // The canvas has the same intrinsic dimensions as the video. Let the browser
    // apply the same object-fit and object-position, including letterbox/crop.
    Object.assign(canvas.style, {
      left: video.offsetLeft + "px", top: video.offsetTop + "px",
      width: video.offsetWidth + "px", height: video.offsetHeight + "px",
      objectFit: style.objectFit, objectPosition: style.objectPosition,
      borderRadius: style.borderRadius, zIndex: style.zIndex
    });
    return true;
  }

  const resize = new ResizeObserver(onResize);
  resize.observe(video);
  resize.observe(mount);
  return {
    canvas, align,
    show(visible) {
      canvas.style.visibility = visible ? "visible" : "hidden";
    },
    dispose() {
      resize.disconnect();
      canvas.remove();
    }
  };
}
