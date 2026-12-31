#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;
layout(location = 2) in vec2 at;
layout(location = 3) flat in vec4 shape;
IMAGE(0) sampler2D image;
layout(location = 0) out vec4 target;
void main() {
  vec4 t = texture(image, uv);
  target = shape.w < 0.5 ? tint : shape.w < 1.5 ? tint * t : vec4(tint.rgb, tint.a * smoothstep(0.35, 0.65, t.r));
  if (shape.z > 0.0) {
    vec2 q = abs(at - shape.xy * 0.5) - shape.xy * 0.5 + shape.z;
    target.a *= clamp(0.5 - (length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - shape.z), 0.0, 1.0);
  }
}
