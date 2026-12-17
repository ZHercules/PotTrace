export function createOverlay({ video, mount }, onResize) {
  const canvas = document.createElement("canvas");
  canvas.dataset.pottrace = "frame";
  canvas.setAttribute("aria-hidden", "true");
  // Stay in the video layer, before the site's controls, subtitles and danmaku.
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
    if (!video.isConnected || canvas.parentElement !== mount || !video.offsetWidth || !video.offsetHeight
        || video.offsetParent !== canvas.offsetParent || style.transform !== "none"
        || video.clientWidth !== video.offsetWidth || video.clientHeight !== video.offsetHeight) {
      return false;
    }
    // The canvas keeps the video's aspect ratio at each playback resolution.
    // Mirror the same object-fit and object-position, including letterbox/crop.
    Object.assign(canvas.style, {
      left: video.offsetLeft + "px", top: video.offsetTop + "px",
      width: video.offsetWidth + "px", height: video.offsetHeight + "px",
      objectFit: style.objectFit, objectPosition: style.objectPosition,
      borderRadius: style.borderRadius, zIndex: style.zIndex
    });
    alignMesh();
    return true;
  }

  const resize = new ResizeObserver(onResize);
  resize.observe(video);
  resize.observe(mount);
  return {
    canvas, align,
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
