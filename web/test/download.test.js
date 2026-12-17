import test from "node:test";
import assert from "node:assert/strict";
import { download } from "../src/download.js";

test("model download retries only interrupted ranges, checks boundaries and keeps order", async () => {
  const requests = [];
  const options = { credentials:"omit", referrerPolicy:"no-referrer", signal:new AbortController().signal };
  const size = 4*1024*1024+1;
  let received = 0, fault = true;
  const data = await download("https://example.org/model",options,size,n=>{received+=n;},async (url,opt)=>{
    const [,lo,hi] = opt.headers.Range.match(/^bytes=(\d+)-(\d+)$/).map(Number);
    assert.equal(opt.credentials,"omit");
    assert.equal(opt.referrerPolicy,"no-referrer");
    assert.ok(hi < size);
    requests.push(lo);
    if (lo && fault) { fault=false; throw new TypeError("network reset"); }
    return new Response(new Uint8Array(hi-lo+1).fill(lo/1048576),{status:206});
  });
  assert.equal(received,size);
  assert.equal(data.byteLength,size);
  assert.equal(new Uint8Array(data).at(-1),4);
  assert.equal(requests.filter(n=>n===0).length,1);
  assert.equal(requests.length,4);
});

test("model download accepts a complete response, rejects truncation and honors cancellation", async () => {
  const full = async () => new Response(new Uint8Array(50));
  assert.equal((await download("model",{},50,undefined,full)).byteLength,50);
  await assert.rejects(download("model",{},51,undefined,full));
  const stop = new AbortController();
  let count = 0;
  await assert.rejects(download("model",{signal:stop.signal},51,undefined,async ()=>{
    count++; stop.abort(); throw new Error("stopped");
  }));
  assert.equal(count,1);
});
