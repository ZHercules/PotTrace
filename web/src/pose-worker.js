// A separate CPU task keeps optional pose inference off the face queue.
let detector;
self.onmessage = async ({ data }) => {
  try {
    if (data.model) {
      detector = await Vision.PoseLandmarker.createFromOptions({ wasmBinaryPath: data.wasm }, {
        baseOptions: { modelAssetBuffer: new Uint8Array(data.model), delegate: "CPU" },
        runningMode: "IMAGE", numPoses: 2, outputSegmentationMasks: true,
        minPoseDetectionConfidence: .6, minPosePresenceConfidence: .6
      });
      self.postMessage({ ready:true });
      return;
    }
    const { bitmap, segment, mediaTime, paused } = data;
    detector.detect(bitmap, result => {
      let points = null;
      const mask = result.segmentationMasks?.[0];
      if (result.landmarks.length === 1 && mask) {
        // The mask owned by MediaPipe is valid only inside this callback.
        const values = mask.getAsFloat32Array();
        const alpha = new Uint8ClampedArray(values.length);
        for (let i = 0; i < values.length; i++) alpha[i] = values[i] * 255;
        points = { joints: result.landmarks[0], alpha, width: mask.width, height: mask.height };
      }
      self.postMessage({ segment, mediaTime, paused, points }, points ? [points.alpha.buffer] : []);
    });
  } catch (error) {
    self.postMessage({ error: error.name || "Error" });
  } finally {
    data.bitmap?.close();
  }
};
