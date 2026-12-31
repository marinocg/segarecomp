#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// Half the size; the first step keeps what is brighter than white paper.
layout(location = 0) in vec2 at;
IMAGE(0) sampler2D image;
UNIFORMS(0) Step { vec4 way; };   // source texel; z: 1 = the first step
layout(location = 0) out vec4 target;
vec3 take(vec2 o) {
  vec4 s = texture(image, at + o * way.xy);
  vec3 c = min(s.rgb, vec3(24.0));
  if (way.z > 0.0) { float l = max(c.r, max(c.g, c.b)); c *= max(l - 0.95, 0.0) / max(l, 1e-4); c *= clamp(2.0 - s.a, 0.0, 1.0) / (1.0 + 0.12 * l); }
  return c;
}
void main() {
  vec3 c = take(vec2(0.0)) * 0.25;
  c += (take(vec2(-1, -1)) + take(vec2(1, -1)) + take(vec2(-1, 1)) + take(vec2(1, 1))) * 0.125;
  c += (take(vec2(-2, 0)) + take(vec2(2, 0)) + take(vec2(0, -2)) + take(vec2(0, 2))) * 0.0625;
  target = vec4(c, 1.0);
}
