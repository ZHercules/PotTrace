const vertex = `#version 300 es
out vec2 uv;
flat out float matchFrame;
uniform sampler2D source;
uniform bool verify;
uniform vec3 anchors[16];
void main() {
  matchFrame=1.;
  if (verify) {
    float diff=0.;
    for (int i=0; i<16; i++) {
      vec3 rgb=textureLod(source,anchors[i].xy,0.).rgb;
      diff+=abs(dot(rgb,vec3(.25,.5,.25))-anchors[i].z);
    }
    matchFrame=1.-smoothstep(.08,.16,diff/16.);
  }
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  uv = vec2(p.x, 1.0 - p.y);
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}`;

function compile(gl, program, type, source) {
  const shader = gl.createShader(type);
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  gl.attachShader(program, shader);
  gl.deleteShader(shader);
}

export function outputSize(video, adaptive, level=0, displayEdge=1920, quality="auto") {
  const { videoWidth:w, videoHeight:h } = video;
  const detail = quality==="detail" && displayEdge>1920 && Math.max(w,h)>1920;
  const cap = detail ? [Math.min(3840,displayEdge),1920,1280][level] :
    quality==="fast" ? [1280,960,720][level] : [1920,1280,960][level];
  const scale = adaptive && !video.paused ? Math.min(1,cap/Math.max(w,h)) : 1;
  return [Math.max(1,Math.round(w*scale)),Math.max(1,Math.round(h*scale))];
}

export function createRenderer(canvas, fragment, setup, adaptive = false) {
  // Video and WebGL can be composited one or more frames apart. Only present
  // complete frames, including the unmodified pixels around a moving subject.
  const gl = canvas.getContext("webgl2", { alpha: false, antialias: false, depth: false });
  if (!gl) throw new Error("WebGL2 unavailable");
  const program = gl.createProgram();
  const textures = [];
  let bind, staging;
  function texture(unit) {
    const handle = gl.createTexture();
    textures.push(handle);
    gl.activeTexture(unit);
    gl.bindTexture(gl.TEXTURE_2D, handle);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  }

  function dispose() {
    staging = undefined;
    bind?.dispose?.();
    for (const handle of textures) gl.deleteTexture(handle);
    gl.deleteProgram(program);
    gl.getExtension("WEBGL_lose_context")?.loseContext();
  }

  try {
    compile(gl, program, gl.VERTEX_SHADER, vertex);
    compile(gl, program, gl.FRAGMENT_SHADER, fragment);
    gl.linkProgram(program);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
    gl.useProgram(program);
    texture(gl.TEXTURE0);
    bind = setup(gl, program, texture);
    const verify = gl.getUniformLocation(program,"verify");
    const anchors = gl.getUniformLocation(program,"anchors");
    let check = true;

    function draw(video, settings) {
      // align() already measured the player. Reading inline sizes avoids a
      // forced layout on every frame and allows 4K output on large displays.
      const displayEdge = Math.ceil(Math.max(parseFloat(canvas.style.width)||0,
        parseFloat(canvas.style.height)||0) * devicePixelRatio);
      const [w,h] = outputSize(video,adaptive,settings.level,displayEdge,settings.settings?.quality);
      if (canvas.width !== w || canvas.height !== h) {
        canvas.width = w;
        canvas.height = h;
        gl.viewport(0, 0, canvas.width, canvas.height);
        check = true;
      }
      if (verify) {
        const probes=!video.paused && settings.region?.check;
        gl.uniform1i(verify,!!probes);
        if (probes) gl.uniform3fv(anchors,probes);
      }
      // Reducing the viewport alone still uploads a full 4K texture. Scale on
      // the browser's canvas path before upload. Never read pixels on the CPU.
      let source=video;
      if (w<video.videoWidth || h<video.videoHeight) {
        staging ??= new OffscreenCanvas(w,h).getContext("2d",{alpha:false});
        if (staging.canvas.width!==w) staging.canvas.width=w;
        if (staging.canvas.height!==h) staging.canvas.height=h;
        staging.drawImage(video,0,0,w,h);
        source=staging.canvas;
      }
      // Browser origin/DRM checks apply to both upload paths.
      gl.activeTexture(gl.TEXTURE0);
      if (source!==video && !check) {
        gl.texSubImage2D(gl.TEXTURE_2D,0,0,0,gl.RGBA,gl.UNSIGNED_BYTE,source);
      } else {
        gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,source);
      }
      bind(settings);
      gl.drawArrays(gl.TRIANGLES, 0, 3);
      bind.after?.(settings);
      // Avoid a synchronous GPU round trip on every video frame. Context loss
      // is also reported by the canvas event and origin checks throw on upload.
      if (check || video.paused) {
        if (gl.isContextLost() || gl.getError() !== gl.NO_ERROR) throw new Error("Frame unavailable");
        check = false;
      }
    }
    return { draw, dispose };
  } catch (error) {
    dispose();
    throw error;
  }
}
