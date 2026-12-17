import test from "node:test";
import assert from "node:assert/strict";
import { matches, matchPatterns, sites, siteFor } from "../src/sites/registry.js";

test("manual grants are exact HTTPS origins, with no generic fallback on reserved pages", () => {
  const origins = ["https://video.test:8080", "https://www.youtube.com"];
  assert.ok(siteFor(new URL("https://video.test:8080/a"), origins));
  for (const url of [
    "https://video.test/a", "https://child.video.test:8080/a", "https://video.test.evil:8080/",
    "http://video.test:8080/a", "https://www.youtube.com/shorts/id", "https://www.bilibili.com/video/av7"
  ]) assert.equal(siteFor(new URL(url), origins), null, url);
  assert.equal(siteFor(new URL("http://video.test"), ["http://video.test"]), null);
});

test("registry matches ordinary Bilibili and YouTube watch pages", () => {
  assert.deepEqual(matchPatterns(), ["https://www.bilibili.com/video/*", "https://www.youtube.com/watch*"]);
  assert.ok(matches(sites[1], new URL("https://www.youtube.com/watch?v=dQw4w9WgXcQ&t=12")));
  for (const path of ["BV1GJ411x7h7/", "av170001?p=2", "BV1GJ411x7h7/?p=3#reply"]) {
    assert.ok(matches(sites[0], new URL("https://www.bilibili.com/video/" + path)));
  }
});

test("previews, embeds, live, malformed IDs and unregistered origins stay inactive", () => {
  for (const address of [
    "https://www.bilibili.com/", "https://www.bilibili.com/video/preview",
    "https://www.bilibili.com/video/BV1GJ411x7h7/more", "https://www.bilibili.com/video/BV",
    "https://www.bilibili.com/video/av0", "https://live.bilibili.com/123",
    "http://www.bilibili.com/video/av123", "https://player.bilibili.com/video/av123",
    "https://www.bilibili.com.example.com/video/av123", "https://www.youtube.com/watch?v=foo",
    "https://www.youtube.com/watchlater?v=dQw4w9WgXcQ", "https://www.youtube.com/shorts/dQw4w9WgXcQ",
    "https://m.youtube.com/watch?v=dQw4w9WgXcQ", "https://www.youtube.com/embed/dQw4w9WgXcQ"
  ]) assert.equal(sites.some(site => matches(site, new URL(address))), false, address);
});
