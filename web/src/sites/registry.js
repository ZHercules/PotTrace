import { bilibili } from "../adapters/bilibili.js";
import { youtube } from "../adapters/youtube.js";
import { genericSite } from "../adapters/generic.js";

export const sites = [bilibili, youtube];

export function siteFor(url, origins) {
  if (url.protocol !== "https:" || !Array.isArray(origins) || !origins.includes(url.origin)) return null;
  const adapter = sites.find(site => site.origin === url.origin) ?? genericSite(url.origin);
  return matches(adapter, url) ? adapter : null;
}

export function matches(site, url) {
  return url.origin === site.origin && url.pathname.startsWith(site.prefix)
    && site.accepts(url.pathname.slice(site.prefix.length), url);
}

export function matchPatterns() {
  return sites.map(site => site.origin + site.prefix + "*");
}
