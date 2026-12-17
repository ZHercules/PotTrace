import { bilibili } from "../adapters/bilibili.js";
import { youtube } from "../adapters/youtube.js";

export const sites = [bilibili, youtube];

export function matches(site, url) {
  return url.origin === site.origin && url.pathname.startsWith(site.prefix)
    && site.accepts(url.pathname.slice(site.prefix.length), url);
}

export function matchPatterns() {
  return sites.map(site => site.origin + site.prefix + "*");
}
