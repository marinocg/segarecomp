#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec2 at;
IMAGE(0) sampler2D image;
UNIFORMS(0) Step { vec4 way; };   // source texel; z: strength
layout(location = 0) out vec4 target;
void main() {
  vec3 c = vec3(0.0);
  for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) c += texture(image, at + vec2(x, y) * way.xy).rgb * float((2 - abs(x)) * (2 - abs(y)));
  target = vec4(c / 16.0 * way.z, 1.0);
}
