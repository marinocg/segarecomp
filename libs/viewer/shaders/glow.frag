#version 450
// ADR 0418, for the glow: the light around each console pixel, which strays in the glass. As its square root, which eight bits hold better.
layout(set = 2, binding = 0) uniform sampler2D picture;  // the lines the signal pass made
layout(set = 3, binding = 0) uniform Glow {
  vec4 grid;  // console pixels across, lines down, the part of the texture that holds them
} glow;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

void main() {
  vec2 at = uv / vec2(1.0, glow.grid.z) * glow.grid.xy;
  vec3 stray = vec3(0.0);
  float total = 0.0;
  for (int j = -3; j <= 3; ++j)
    for (int i = -3; i <= 3; ++i) {
      float w = exp(-0.22 * float(i * i + j * j));
      vec2 p = clamp((at + 1.5 * vec2(i, j)), vec2(0.5), glow.grid.xy - 0.5) / glow.grid.xy * vec2(1.0, glow.grid.z);
      vec3 c = textureLod(picture, p, 0.0).rgb;
      stray += w * c * c;
      total += w;
    }
  result = vec4(sqrt(stray / total), 1.0);
}
