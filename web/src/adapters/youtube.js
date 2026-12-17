import { watchPlayer, visibleVideo } from "./shared.js";

function resolve() {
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

export const youtube = {
  origin: "https://www.youtube.com",
  prefix: "/watch",
  accepts: (path, url) => !path && /^[a-zA-Z0-9_-]{11}$/.test(url.searchParams.get("v") || ""),
  capabilities: { containerFullscreen: true },
  resolve,
  watch(onChange) {
    const stop = watchPlayer("ytd-watch-flexy, #movie_player, .html5-video-container", onChange);
    document.addEventListener("yt-navigate-finish", onChange);
    return () => {
      document.removeEventListener("yt-navigate-finish", onChange);
      stop();
    };
  }
};
