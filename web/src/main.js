import { matches, sites } from "./sites/registry.js";
import { start } from "./controller.js";
import * as mode from "#mode";

const site = sites.find(candidate => matches(candidate, new URL(location.href)));
if (window.top === window && site) {
  let close;
  GM_registerMenuCommand("PotTrace · 开启 / 关闭" + mode.title, () => {
    if (close) close();
    else if (matches(site, new URL(location.href))) close = start(site, mode, () => { close = undefined; });
  });
}
