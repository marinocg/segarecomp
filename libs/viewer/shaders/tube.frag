#version 450
// ADR 0418, second pass: the tube, at the size of the window. Each line of the signal is drawn by a beam that is wider the brighter it is, on a screen of red, green and blue stripes. In light, not in encoded values.
// Beam and stripes only move light about: an even area is as bright as without them, so no brightness control is needed.
layout(set = 2, binding = 0) uniform sampler2D lines;  // as wide as the target, one row a line
layout(set = 3, binding = 0) uniform Tube {
  vec4 size;  // target width and height, lines, output pixels a phosphor stripe
  vec4 look;  // scanlines, mask, curvature, 0 to 1
} tube;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

void main() {
  vec2 p = uv * 2.0 - 1.0;
  p *= 1.0 + tube.look.z * vec2(0.10, 0.14) * p.yx * p.yx;  // the glass bulges: the middle of each edge stays, the corners go in
  vec2 inside = tube.look.z > 0.0 ? clamp((1.0 - abs(p)) * tube.size.xy * 0.5, 0.0, 1.0) : vec2(1.0);
  float count = tube.size.z, pitch = tube.size.y / count, y = (p.y * 0.5 + 0.5) * count - 0.5;
  // Lines too close together for the window to show are drawn as an even picture instead of as a false pattern.
  float depth = tube.look.x * smoothstep(1.75, 3.0, pitch), pixel = 1.0 / (12.0 * pitch * pitch);
  vec3 light = vec3(0.0);
  for (int i = -1; i <= 2; ++i) {
    float n = floor(y) + float(i), d = y - n;
    vec3 c = pow(textureLod(lines, vec2(p.x * 0.5 + 0.5, (clamp(n, 0.0, count - 1.0) + 0.5) / count), 0.0).rgb, vec3(2.2));
    vec3 beam = mix(vec3(0.5), 0.20 + 0.21 * c, depth);
    vec3 spread = beam * beam + pixel;  // the beam as wide as a window pixel averages it
    light += c * exp(-d * d / (2.0 * spread)) / sqrt(6.2831853 * spread);
  }
  light = min(light, vec3(1.0));
  vec3 stripe = vec3(equal(ivec3(int(uv.x * tube.size.x / tube.size.w) % 3), ivec3(0, 1, 2)));
  vec3 mask = min(vec3(tube.look.y), (1.0 / max(light, vec3(0.001)) - 1.0) * 0.5);  // as deep as the lit stripe can make up for
  light *= 1.0 + mask * (3.0 * stripe - 1.0);
  result = vec4(pow(light, vec3(1.0 / 2.2)) * inside.x * inside.y, 1.0);
}
