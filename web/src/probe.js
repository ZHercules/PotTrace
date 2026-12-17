import { createRenderer } from "./renderer.js";

export const title = "读帧验证";
export const controls = [["tint", "局部着色", 45], ["copy", "仅复制原帧", false]];

const fragment = `#version 300 es
precision highp float;
uniform sampler2D source;
uniform float strength;
in vec2 uv;
out vec4 color;
void main() {
  vec3 original = texture(source, uv).rgb;
  float spot = 1.0 - smoothstep(0.12, 0.19, length((uv - 0.5) * vec2(1.3, 1.0)));
  color = vec4(mix(original, vec3(0.0, 0.86, 0.78), strength * spot), 1.0);
}`;

export function createEffect(canvas, video) {
  const renderer = createRenderer(canvas, fragment, (gl, program) => {
    const strength = gl.getUniformLocation(program, "strength");
    return tint => gl.uniform1f(strength, tint);
  });
  return {
    render(_, { copy, tint }) {
      renderer.draw(video, copy ? 0 : tint / 100);
      return ["active", copy ? "已启用 · 原帧复制" : "已启用 · 局部着色"];
    },
    dispose: renderer.dispose
  };
}
