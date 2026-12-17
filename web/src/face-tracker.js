import { createGallery } from "./person.js";
import { download } from "./download.js";
const interval = 1000 / 12;
const maxAge = 0.18;

// Keep a small face's eyes and mouth separate on the same grid used for masking.
export function analysisSize({ videoWidth, videoHeight }) {
  const scale = Math.min(1, 640 / Math.max(videoWidth, videoHeight));
  return {
    width: Math.max(1, Math.round(videoWidth * scale)),
    height: Math.max(1, Math.round(videoHeight * scale))
  };
}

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

async function loadResource(name, hash, signal, progress) {
  const remote = REMOTE[name];
  const url = remote || GM_getResourceURL(name);
  if (!remote && !/^(blob:|data:)/.test(url)) throw new Error("Missing local resource");
  const options = remote ? {
    signal, credentials:"omit", referrerPolicy:"no-referrer", redirect:"error", cache:"force-cache"
  } : { signal };
  let bytes;
  if (MODEL_SIZES[name]) {
    bytes = await download(url,options,MODEL_SIZES[name],progress);
  } else {
    const response = await fetch(url,options);
    if (!response.ok) throw new Error("Resource unavailable");
    bytes = await response.arrayBuffer();
  }
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
  const hex = Array.from(digest, n => n.toString(16).padStart(2, "0")).join("");
  if (hex !== hash) throw new Error("Resource checksum mismatch");
  return bytes;
}

export function validResult(result, segment, mediaTime) {
  return result?.segment === segment && Math.abs(result.mediaTime - mediaTime) <= maxAge;
}

function createRecognition(onReady, onResult, onProgress) {
  const abort = new AbortController();
  const urls = [];
  const gallery = createGallery();
  let worker, pending, state = "loading", received = 0;
  const total = MODEL_SIZES.sface + MODEL_SIZES.ortWasm;
  function progress(bytes) {
    if (abort.signal.aborted) return;
    received += bytes;
    state = Math.floor(100*received/total);
    onProgress(state);
  }
  const deadline = setTimeout(failure,480000);
  function release() {
    clearTimeout(deadline);
    for (const url of urls.splice(0)) URL.revokeObjectURL(url);
  }
  function dispose() {
    abort.abort();
    release();
    worker?.terminate();
    gallery.clear();
    clearTimeout(pending?.deadline);
    pending = null;
  }
  function failure() {
    if (abort.signal.aborted) return;
    const data = pending;
    dispose();
    state = "error";
    if (data) onResult(data);
    onReady();
  }
  async function load() {
    const [runtime, wasm, model] = await Promise.all(["ort","ortWasm","sface"].map(name =>
      loadResource(name,RESOURCE_HASHES[name],abort.signal,progress)));
    if (abort.signal.aborted) return;
    urls.push(URL.createObjectURL(new Blob([runtime,"\n",PERSON_SOURCE],{type:"text/javascript"})));
    urls.push(URL.createObjectURL(new Blob([wasm],{type:"application/wasm"})));
    worker = new Worker(workerURL(urls[0]),{name:"PotTrace Person"});
    worker.onerror = worker.onmessageerror = failure;
    worker.onmessage = ({data})=>{
      if (abort.signal.aborted) return;
      if (data.error) return failure();
      if (data.ready) { release(); state="ready"; onReady(); return; }
      const frame = pending;
      pending = null;
      clearTimeout(frame.deadline);
      frame.checks=data.checks;
      onResult(frame, data.features);
    };
    worker.postMessage({wasm:urls[1],model},[model]);
  }
  load().catch(failure);
  return {
    gallery,dispose,
    get state(){return state;},
    get busy(){return !!pending;},
    submit(frame) {
      pending = frame;
      frame.deadline = setTimeout(failure,5000);
      worker.postMessage({ bitmap:frame.bitmap, faces:frame.faces },[frame.bitmap]);
    }
  };
}

export function createTracker(video, refresh, fail, body = false) {
  const abort = new AbortController();
  const urls = [];
  const input = new OffscreenCanvas(1, 1);
  const ctx = input.getContext("2d", { alpha: false });
  let worker, edges, ready = false, busy = false, segment = 0, last, sent = -Infinity;
  let multiple = false, recognition, visible, verified;
  let timeout = setTimeout(() => fail("模型加载超时"), body ? 90000 : 30000);

  function blob(parts, type = "text/javascript") {
    const url = URL.createObjectURL(new Blob(parts, { type }));
    urls.push(url);
    return url;
  }

  function revoke() {
    for (const url of urls.splice(0)) URL.revokeObjectURL(url);
  }

  // Never replace the current landmarks with an older recognition result.
  // Carry labels only on a short, spatially continuous track with the same
  // candidate order. The shader also checks that the source still matches.
  function annotate(frame) {
    if (!verified || !frame || !frame.faces.length || frame.faces.length!==verified.faces.length ||
        Math.abs(frame.mediaTime-verified.mediaTime)>.32) return;
    const continuous=frame.faces.every((p,i)=>{
      const q=verified.faces[i];
      const width=Math.hypot(q[2*234]-q[2*454],q[2*234+1]-q[2*454+1]);
      return Math.hypot(p[2]-q[2],p[3]-q[3]) < width*.34;
    });
    if (continuous) {
      frame.letters=verified.letters;
      frame.checks=verified.checks;
    } else {
      verified=null;
      recognition.gallery.cut();
    }
  }
  function identified(data,features) {
    if (data.segment===segment && features && Math.abs(video.currentTime-data.mediaTime)<.5) {
      const gallery=recognition.gallery;
      if (!verified || Math.abs(data.mediaTime-verified.mediaTime)>.5) gallery.cut();
      data.letters=gallery.observe(features);
      verified=data;
      if (data.paused && validResult(data,segment,video.currentTime)) {
        // Re-run the detector once to confirm a paused reacquisition.
        data.confirm=!!(!last?.confirm && features.some((v,i)=>v && !data.letters[i]));
        last=data;
      } else annotate(last);
    }
    if (video.paused) refresh();
  }

  function receive({ data }) {
    if (abort.signal.aborted) return;
    clearTimeout(timeout);
    if (data.error) return fail(ready ? "人脸检测失败" : "模型初始化失败");
    if (data.ready) {
      edges = data.edges;
      ready = true;
      revoke();
      refresh();
      return;
    }
    busy=false;
    if (validResult(data,segment,video.currentTime)) {
      if (data.bitmap && recognition?.state==="ready" && !recognition.busy) {
        recognition.submit(data);
        if (data.paused) return;
      }
      if (recognition && !data.points) {
        verified=null;
        recognition.gallery.cut();
      } else if (recognition) annotate(data);
      last=data;
    }
    data.bitmap?.close();
    if (video.paused) refresh();
  }

  async function load() {
    const files = {};
    const model = body ? "pose" : "model";
    await Promise.all(["vision", "loader", "wasm", model].map(async name => {
      files[name] = await loadResource(name, RESOURCE_HASHES[name], abort.signal);
    }));
    if (abort.signal.aborted) return;
    const script = blob([files.vision, "\n", files.loader, "\n", body ? POSE_SOURCE : WORKER_SOURCE]);
    worker = new Worker(workerURL(script), { name: body ? "PotTrace Pose" : "PotTrace Face" });
    worker.onerror = worker.onmessageerror = () => fail(ready ? "检测线程中断" : "检测线程无法启动");
    worker.onmessage = receive;
    worker.postMessage({
      model: files[model], wasm: blob([files.wasm], "application/wasm")
    }, [files[model]]);
  }

  function submit(mediaTime) {
    const { width, height } = analysisSize(video);
    if (input.width !== width || input.height !== height) {
      input.width = width;
      input.height = height;
    }
    ctx.drawImage(video, 0, 0, width, height);
    const bitmap = input.transferToImageBitmap();
    try {
      worker.postMessage({ bitmap, segment, mediaTime, paused: video.paused,
        multiple, identify:recognition?.state==="ready" && !recognition.busy }, [bitmap]);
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
  function reset() {
    segment++;
    last=visible=verified=undefined;
    sent=-Infinity;
    recognition?.gallery.cut();
  }
  function configure(sync, multi, report) {
    if (sync===!!recognition && multiple===multi) return;
    if (!sync && recognition) {
      recognition.dispose();
      recognition=undefined;
    }
    if (sync && !recognition) recognition=createRecognition(()=>{
      reset();
      refresh();
    },identified,percent => report(percent,[]));
    multiple=multi;
    reset();
  }
  return {
    get edges() { return edges; },
    get visible() { return visible; },
    get identification() { return recognition?.state; },
    configure,
    sample(mediaTime,level=0) {
      if (!ready) return undefined;
      const valid = validResult(last, segment, mediaTime);
      const due = video.paused ? !valid || !last.paused || last.confirm || Math.abs(last.mediaTime - mediaTime) > 0.001
        : performance.now() - sent >= interval + level*20;
      if (!busy && due && !(video.paused && recognition?.busy)) submit(mediaTime);
      visible = valid ? last : undefined;
      return valid ? last.points : null;
    },
    reset,
    dispose() {
      abort.abort();
      recognition?.dispose();
      clearTimeout(timeout);
      worker?.terminate();
      revoke();
      last = undefined;
    }
  };
}
