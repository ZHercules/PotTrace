const interval = 1000 / 12;
const maxAge = 0.18;

// Only a URL just built from the verified scripts can enter this private policy.
// Do not install a default policy or grant trust to page-supplied URLs.
let workerPolicy;
let pendingScript;
function workerURL(url) {
  if (!globalThis.trustedTypes) return url;
  workerPolicy ??= trustedTypes.createPolicy("pottrace-face-worker", {
    createScriptURL(value) {
      if (value !== pendingScript) throw new TypeError("Unexpected worker URL");
      return value;
    }
  });
  pendingScript = url;
  try {
    return workerPolicy.createScriptURL(url);
  } finally {
    pendingScript = undefined;
  }
}

async function loadResource(name, hash, signal) {
  const url = GM_getResourceURL(name);
  if (!/^(blob:|data:)/.test(url)) throw new Error("Missing local resource");
  const bytes = await (await fetch(url, { signal })).arrayBuffer();
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  const hex = Array.from(digest, n => n.toString(16).padStart(2, "0")).join("");
  if (hex !== hash) throw new Error("Resource checksum mismatch");
  return bytes;
}

export function validResult(result, segment, mediaTime) {
  return result?.segment === segment && Math.abs(result.mediaTime - mediaTime) <= maxAge;
}

export function createTracker(video, refresh, fail) {
  const abort = new AbortController();
  const urls = [];
  const input = new OffscreenCanvas(1, 1);
  const ctx = input.getContext("2d", { alpha: false });
  let worker, ready = false, busy = false, segment = 0, last, sent = -Infinity;
  let timeout = setTimeout(() => fail("模型加载超时"), 30000);

  function blob(parts, type = "text/javascript") {
    const url = URL.createObjectURL(new Blob(parts, { type }));
    urls.push(url);
    return url;
  }

  function revoke() {
    for (const url of urls.splice(0)) URL.revokeObjectURL(url);
  }

  function receive({ data }) {
    if (abort.signal.aborted) return;
    clearTimeout(timeout);
    if (data.error) return fail(ready ? "人脸检测失败" : "模型初始化失败");
    if (data.ready) {
      ready = true;
      revoke();
      refresh();
      return;
    }
    busy = false;
    if (validResult(data, segment, video.currentTime)) last = data;
    if (video.paused || !last || !data.points) refresh();
  }

  async function load() {
    const files = {};
    await Promise.all(Object.entries(RESOURCE_HASHES).map(async ([name, hash]) => {
      files[name] = await loadResource(name, hash, abort.signal);
    }));
    if (abort.signal.aborted) return;
    const script = blob([files.vision, "\n", files.loader, "\n", WORKER_SOURCE]);
    worker = new Worker(workerURL(script), { name: "PotTrace Face" });
    worker.onerror = worker.onmessageerror = () => fail(ready ? "检测线程中断" : "检测线程无法启动");
    worker.onmessage = receive;
    worker.postMessage({
      model: files.model, wasm: blob([files.wasm], "application/wasm")
    }, [files.model]);
  }

  function submit(mediaTime) {
    const scale = Math.min(1, 448 / Math.max(video.videoWidth, video.videoHeight));
    const width = Math.max(1, Math.round(video.videoWidth * scale));
    const height = Math.max(1, Math.round(video.videoHeight * scale));
    if (input.width !== width || input.height !== height) {
      input.width = width;
      input.height = height;
    }
    ctx.drawImage(video, 0, 0, width, height);
    const bitmap = input.transferToImageBitmap();
    try {
      worker.postMessage({ bitmap, segment, mediaTime }, [bitmap]);
    } finally {
      bitmap.close();
    }
    busy = true;
    sent = performance.now();
    timeout = setTimeout(() => fail("人脸检测超时"), 5000);
  }

  load().catch(error => {
    if (!abort.signal.aborted) fail(error.name === "SecurityError" ? "检测线程无法启动" : "模型资源加载失败");
  });
  return {
    sample(mediaTime) {
      if (!ready) return undefined;
      const valid = validResult(last, segment, mediaTime);
      const due = video.paused ? !valid || Math.abs(last.mediaTime - mediaTime) > 0.001
        : performance.now() - sent >= interval;
      if (!busy && due) submit(mediaTime);
      return valid ? last.points : null;
    },
    reset() {
      segment++;
      last = undefined;
      sent = -Infinity;
    },
    dispose() {
      abort.abort();
      clearTimeout(timeout);
      worker?.terminate();
      revoke();
      last = undefined;
    }
  };
}
