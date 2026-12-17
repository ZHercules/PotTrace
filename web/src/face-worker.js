// Classic Worker, prefixed at runtime with the verified MediaPipe Vision IIFE.
let detector;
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
      self.postMessage({ ready: true });
      return;
    }
    const { bitmap, segment, mediaTime } = data;
    const face = detector.detect(bitmap).faceLandmarks[0];
    const points = face ? new Float32Array(face.flatMap(p => [p.x, p.y])) : null;
    self.postMessage({ segment, mediaTime, points }, points ? [points.buffer] : []);
  } catch (error) {
    self.postMessage({ error: error.name || "Error" });
  } finally {
    data.bitmap?.close();
  }
};
