#version 450
// The picture: for every pixel the average of the samples drawn for it.
#include "bind.glsl"
#ifdef METAL
layout(binding = 0) uniform sampler2D samples;
#else
layout(set = STAGE_SET, binding = 0) uniform sampler2D samples;
#endif
UNIFORMS(0) Place { uint across; } place; // samples, and as many down
layout(location = 0) out vec4 result;
void main() {
  ivec2 first = ivec2(gl_FragCoord.xy) * int(place.across);
  vec3 sum = vec3(0.0);
  for (int y = 0; y < int(place.across); ++y)
    for (int x = 0; x < int(place.across); ++x) sum += texelFetch(samples, first + ivec2(x, y), 0).rgb;
  result = vec4(sum / float(place.across * place.across), 1.0);
}
