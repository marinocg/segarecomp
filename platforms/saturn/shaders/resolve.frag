#version 450
// Anti-aliasing: the average of the samples drawn for a pixel.
#include "bind.glsl"
READ_IMAGE(0, rgba8, image2D, samples);
UNIFORMS(0) Place { uint across; } place; // samples, and as many down
layout(location = 0) out vec4 result;
void main() {
  ivec2 first = ivec2(gl_FragCoord.xy) * int(place.across);
  vec3 sum = vec3(0.0);
  for (int y = 0; y < int(place.across); ++y)
    for (int x = 0; x < int(place.across); ++x)
      sum += imageLoad(samples, first + ivec2(x, y)).rgb;
  result = vec4(sum / float(place.across * place.across), 1.0);
}
