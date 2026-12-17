import { matches, sites, siteFor } from "./sites/registry.js";
import { start } from "./controller.js";
import * as mode from "#mode";

const label = "PotTrace · 开启 / 关闭" + mode.title;
let close;

function toggle(site) {
  if (close) return close();
  if (site && matches(site, new URL(location.href))) {
    close = start(site, mode, () => { close = undefined; });
  }
}

function manageSites() {
  // Keep the list in the userscript sandbox. Never expose it in the page DOM.
  const key = "approved-origins";
  const origin = location.origin;
  const read = () => {
    const list = GM_getValue(key, []);
    return Array.isArray(list) ? list : [];
  };
  let enabled;
  const commands = [];
  function sync(list) {
    const allowed = list.includes(origin);
    if (allowed === enabled) return;
    enabled = allowed;
    if (!enabled) close?.();
    for (const id of commands.splice(0)) GM_unregisterMenuCommand(id);
    if (enabled) {
      commands.push(GM_registerMenuCommand(label, () => {
        const site = siteFor(new URL(location.href), read());
        if (close || site) toggle(site);
        else alert("PotTrace 仅支持该站点的普通点播视频页。");
      }));
    }
    const action = allowed ? "删除" : "添加";
    commands.push(GM_registerMenuCommand("PotTrace · " + action + "当前站点", () => {
      const next = new Set(read());
      if (allowed) next.delete(origin);
      else next.add(origin);
      GM_setValue(key, [...next]);
      sync([...next]);
    }));
  }
  GM_addValueChangeListener(key, (_key, _old, list, remote) => {
    if (remote) sync(Array.isArray(list) ? list : []);
  });
  sync(read());
}

if (window.top === window && location.protocol === "https:") {
  if (PROBE) {
    const site = sites.find(candidate => matches(candidate, new URL(location.href)));
    if (site) GM_registerMenuCommand(label, () => toggle(site));
  } else manageSites();
}
