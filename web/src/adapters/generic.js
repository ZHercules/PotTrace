import { visibleVideo, watchPlayer } from "./shared.js";

export function genericSite(origin) {
  return {
    origin, prefix: "/", accepts: () => true,
    capabilities: { containerFullscreen: true },
    watch: onChange => watchPlayer("video", onChange),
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
