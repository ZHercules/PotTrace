const base = "https://cdn.jsdelivr.net/npm/@mediapipe/tasks-vision@1.4.0/";
export const resources = {
  ort: {
    url: "https://cdn.jsdelivr.net/npm/onnxruntime-web@1.17.3/dist/ort.wasm.min.js",
    sha256:"654435ead2d823e56d5893ec53be49f6ddb7e827096561aae63501071470cf23"
  },
  ortWasm: {
    lazy:true,
    size:10551547,
    url:"https://cdn.jsdelivr.net/npm/onnxruntime-web@1.17.3/dist/ort-wasm-simd.wasm",
    sha256:"6783fcd6647ce1b426a527c31412a9c40894552faa609e9c931b3239a3438071"
  },
  sface: {
    lazy:true,
    size:38696353,
    url:"https://media.githubusercontent.com/media/opencv/opencv_zoo/48b10fa505aeb51fbd127fc60a5c660040e823b7/models/face_recognition_sface/face_recognition_sface_2021dec.onnx",
    sha256:"0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79"
  },
  pose: {
    lazy:true,
    url: "https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_lite/float16/1/pose_landmarker_lite.task",
    sha256: "59929e1d1ee95287735ddd833b19cf4ac46d29bc7afddbbf6753c459690d574a"
  },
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
