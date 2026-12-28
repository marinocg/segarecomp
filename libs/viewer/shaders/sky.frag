#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec2 at;
UNIFORMS(0) Scene { SCENE };
UNIFORMS(1) Draw { vec4 lens; };   // tangents of half the field of view, across and up
layout(location = 0) out vec4 target;
#include "sky.glsl"
void main() {
  vec2 p = vec2(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0) * lens.xy;
  target = vec4(sky(normalize(forward.xyz + right.xyz * p.x + up.xyz * p.y), true), 1.0);
}
