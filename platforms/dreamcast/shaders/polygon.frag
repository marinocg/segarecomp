#version 450
// What the PowerVR's texture and shading processor does with a dot. `mode` is made in hardware.hpp.
#include "bind.glsl"
#ifdef METAL
layout(binding = 0) uniform sampler2D picture;
#else
layout(set = STAGE_SET, binding = 0) uniform sampler2D picture;
#endif
UNIFORMS(0) Scene { float reference; } scene; // the alpha that a dot with holes needs
layout(location = 0) in vec2 at;
layout(location = 1) in vec4 color;
layout(location = 2) in vec4 more;
layout(location = 3) flat in uint mode;
layout(location = 0) out vec4 result;

vec4 sampled() {
  if ((mode & 128u) == 0u) return texture(picture, at);
  // Square texels whose joints are one pixel wide.
  vec2 size = vec2(textureSize(picture, 0)), place = at * size - 0.5, whole = floor(place);
  vec2 part = clamp((place - whole - 0.5) / max(fwidth(place), vec2(1e-5)) + 0.5, 0.0, 1.0);
  return textureGrad(picture, (whole + part + 0.5) / size, dFdx(at), dFdy(at));
}

void main() {
  vec4 dot = clamp(color, 0.0, 1.0);
  if ((mode & 8u) == 0u) dot.a = 1.0;
  if ((mode & 4u) != 0u) {
    vec4 texel = sampled();
    if ((mode & 16u) != 0u) texel.a = 1.0;
    switch (mode & 3u) {
      case 0u: dot = texel; break;
      case 1u: dot = vec4(dot.rgb * texel.rgb, texel.a); break;
      case 2u: dot.rgb = mix(dot.rgb, texel.rgb, texel.a); break;
      default: dot *= texel; break;
    }
    if ((mode & 32u) != 0u) dot.rgb = clamp(dot.rgb + clamp(more.rgb, 0.0, 1.0), 0.0, 1.0);
  }
  if ((mode & 64u) != 0u) {
    if (dot.a < scene.reference) discard;
    dot.a = 1.0;
  }
  result = dot;
}
