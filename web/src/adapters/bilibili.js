import { watchPlayer, visibleVideo } from "./shared.js";

const playerSelector = "#bilibili-player";
const wrapSelector = ".bpx-player-video-wrap";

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
  const videos = [...root.querySelectorAll(wrapSelector + " > video")]
    .filter(visibleVideo);
  if (videos.length !== 1) return null;
  const video = videos[0];
  return { video, mount: video.parentElement, root, key: playerKey(new URL(location.href)) };
}

export const bilibili = {
  origin: "https://www.bilibili.com",
  prefix: "/video/",
  accepts: path => /^(?:BV[a-zA-Z0-9]{10}|av[1-9]\d*)\/?$/.test(path),
  capabilities: { containerFullscreen: true },
  resolve,
  watch: onChange => watchPlayer("#bilibili-player, .bpx-player-container, .bpx-player-video-wrap", onChange)
};
