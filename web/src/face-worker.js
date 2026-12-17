// Classic Worker, prefixed at runtime with the verified MediaPipe Vision IIFE.
let detector;
let search;
let multiple = false;

// Overlapping square crops let the same detector see a small face at a larger
// relative scale. Start near the top center of a landscape video.
function createSearch(width, height, segment) {
  const side = Math.max(1, Math.round(Math.max(width, height) * 0.32));
  function offsets(length) {
    const end = Math.max(0, length - side);
    if (!end) return [0];
    // Allow at least 20% overlap so a face on a seam fits in one of the crops.
    const steps = Math.ceil(end / (side * 0.8));
    const positions = new Set(steps > 1 ? [Math.round(end / 2)] : []);
    for (let i = 0; i <= steps; i++) positions.add(Math.round(end * i / steps));
    return [...positions];
  }
  const regions = offsets(height).flatMap(y => offsets(width).map(x => ({
    x, y, width: Math.min(side, width), height: Math.min(side, height)
  })));
  return { width, height, segment, regions, next: 0, time: -Infinity, hint: null };
}

function followRegion(face, width, height) {
  const cx = (face[234].x + face[454].x) * width / 2;
  const cy = (face[10].y + face[152].y) * height / 2;
  const span = Math.hypot((face[33].x - face[263].x) * width, (face[33].y - face[263].y) * height);
  const side = Math.min(width, height, Math.round(Math.max(span * 8, Math.max(width, height) * 0.23)));
  const offset = (center, size) => Math.max(0, Math.min(size - side, Math.round(center - side / 2)));
  return { x: offset(cx, width), y: offset(cy, height), width: side, height: side };
}

async function detectRegion(bitmap, region) {
  const { x, y, width, height } = region;
  const crop = await createImageBitmap(bitmap, x, y, width, height);
  try {
    const face = detector.detect(crop).faceLandmarks[0];
    if (!face) return null;
    return face.map(p => ({
      x: (x + p.x * width) / bitmap.width,
      y: (y + p.y * height) / bitmap.height
    }));
  } finally {
    crop.close();
  }
}

async function findFaces({ bitmap, segment, paused, mediaTime }) {
  const { width, height } = bitmap;
  if (search?.segment !== segment || search.width !== width || search.height !== height) {
    search = createSearch(width, height, segment);
  }
  // Remember only where to look. Never reuse landmarks from another sample.
  const previous = Math.abs(mediaTime - search.time) <= 0.35 && search.hint;
  search.hint = null;
  search.time = mediaTime;
  if (previous && !multiple) {
    const face = await detectRegion(bitmap, previous);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }
  const full = detector.detect(bitmap).faceLandmarks;
  if (full.length) return full;
  if (multiple && previous) {
    const face = await detectRegion(bitmap, previous);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }

  // During playback spend at most one extra detection per sample. A paused
  // frame won't trigger another callback, so finish the scan on that frame.
  if (previous && !paused) return null;
  const count = paused ? search.regions.length : 1;
  for (let i = 0; i < count; i++) {
    const region = search.regions[search.next++ % search.regions.length];
    const face = await detectRegion(bitmap, region);
    if (face) {
      search.hint = followRegion(face, width, height);
      return [face];
    }
  }
  return null;
}

self.onmessage = async ({ data }) => {
  try {
    if (data.model) {
      detector = await Vision.FaceLandmarker.createFromOptions({
        // ModuleFactory is already loaded in the verified Worker, no secondary importScripts.
        wasmBinaryPath: data.wasm
      }, {
        baseOptions: { modelAssetBuffer: new Uint8Array(data.model), delegate: "CPU" },
        // Independent samples prevent a track from surviving a seek or a cut.
        runningMode: "IMAGE", numFaces: 1,
        minFaceDetectionConfidence: 0.6, minFacePresenceConfidence: 0.6
      });
      const edges = new Uint16Array(Vision.FaceLandmarker.FACE_LANDMARKS_TESSELATION
        .flatMap(({ start, end }) => [start, end]));
      self.postMessage({ ready: true, edges }, [edges.buffer]);
      return;
    }
    const { segment, mediaTime, paused } = data;
    if (multiple !== data.multiple) {
      multiple = data.multiple;
      await detector.setOptions({numFaces:multiple ? 4 : 1});
      search = undefined;
    }
    const found = await findFaces(data);
    const faces = (found ?? []).map(face => new Float32Array(face.flatMap(p => [p.x,p.y])));
    const bitmap = data.identify && faces.length ? data.bitmap : null;
    const transfer = faces.map(points => points.buffer);
    if (bitmap) transfer.push(bitmap);
    self.postMessage({ segment, mediaTime, paused, faces, points:faces[0] ?? null, bitmap }, transfer);
  } catch (error) {
    self.postMessage({ error: error.name || "Error" });
  } finally {
    data.bitmap?.close();
  }
};
