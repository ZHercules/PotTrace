const base = "https://cdn.jsdelivr.net/npm/@mediapipe/tasks-vision@1.4.0/";
export const resources = {
  vision: {
    url: base + "vision_bundle.js",
    sha256: "245ac2d460ffe5aacc2d84fcb86a615bda69f98fb30eda9e69c14b108dc04da6"
  },
  loader: {
    url: base + "wasm/vision_wasm_internal.js",
    sha256: "6923fb81cd329cc178bf6431810b075a5318ed82d4727ed0c14b99b4657159bb"
  },
  wasm: {
    url: base + "wasm/vision_wasm_internal.wasm",
    sha256: "f576c8eb51efd419e700b13c5802cfb9df1d150e1ada442a73eb1194bb2683e3"
  },
  model: {
    url: "https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task",
    sha256: "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff"
  }
};
