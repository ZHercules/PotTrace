import { createRenderer } from "./renderer.js";
import { createTracker } from "./face-tracker.js";
import { makeMask } from "./skin-mask.js";

export const title = "网页美颜";
export const controls = [["smooth", "磨皮", 45], ["lift", "肤色提亮", 25]];

const fragment = `#version 300 es
precision highp float;
uniform sampler2D source;
uniform sampler2D mask;
uniform vec2 strength;
uniform float radius;
in vec2 uv;
out vec4 color;

float skin(vec3 c) {
  float y = dot(c, vec3(.2126, .7152, .0722));
  vec2 chroma = vec2((c.b-y)/1.8556, (c.r-y)/1.5748);
  vec2 d = (chroma - vec2(-.083,.108)) / vec2(.115,.125);
  return (1. - smoothstep(.4, 1., dot(d,d))) * smoothstep(.05,.21,y) * (1. - smoothstep(.79,.98,y));
}

const vec2 offsets[8] = vec2[8](
  vec2(1.,0.), vec2(-1.,0.), vec2(0.,1.), vec2(0.,-1.),
  vec2(.71,.71), vec2(-.71,.71), vec2(-.71,-.71), vec2(.71,-.71)
);
void main() {
  vec3 base = texture(source, uv).rgb;
  color = vec4(base, 1.);
  float amount = texture(mask, uv).a * skin(base);
  if (amount < .001) return;

  // Feather inward only. Never blur into a protected feature or outside the oval.
  vec2 stepUV = radius / vec2(textureSize(mask, 0));
  float coverage = 0.;
  vec3 sum = base;
  float total = 1.;
  for (int i=0; i<8; ++i) {
    vec2 delta = offsets[i] * stepUV;
    float inside = texture(mask, uv + delta).a;
    coverage += inside;
    vec3 neighbor = texture(source, uv + delta * .65).rgb;
    vec3 difference = neighbor - base;
    float weight = inside * exp(-dot(difference,difference) * 75.);
    sum += neighbor * weight;
    total += weight;
  }
  amount *= smoothstep(.42, 1., coverage / 8.);
  vec3 softened = mix(base, sum / total, strength.x);
  vec3 lifted = softened + strength.y * .32 * softened * (1. - softened);
  color.rgb = mix(base, lifted, amount);
}`;

function setup(gl, program, texture) {
  const strength = gl.getUniformLocation(program, "strength");
  const radius = gl.getUniformLocation(program, "radius");
  gl.uniform1i(gl.getUniformLocation(program, "mask"), 1);
  texture(gl.TEXTURE1);
  let previous;
  return ({ region, smooth, lift }) => {
    if (region !== previous) {
      gl.activeTexture(gl.TEXTURE1);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, region.mask);
      gl.uniform1f(radius, region.radius);
      previous = region;
    }
    gl.uniform2f(strength, smooth / 100, lift / 100);
  };
}

export function createEffect(canvas, video, refresh, fail) {
  const renderer = createRenderer(canvas, fragment, setup);
  const tracker = createTracker(video, refresh, fail);
  let previous, region;
  return {
    render(mediaTime, settings) {
      const points = tracker.sample(mediaTime);
      if (points === undefined) return ["loading", "正在加载人脸模型，保持原画"];
      if (previous !== points) {
        previous = points;
        region = points && makeMask(points, video);
      }
      if (!region) return ["waiting", "未定位到清晰人脸，保持原画"];
      renderer.draw(video, { region, ...settings });
      return ["active", "已启用 · 单脸美颜"];
    },
    reset() {
      tracker.reset();
      previous = region = null;
    },
    dispose() {
      tracker.dispose();
      renderer.dispose();
    }
  };
}
