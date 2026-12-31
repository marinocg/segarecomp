#version 450
// ADR 0418, first pass: what a television makes of one line of the picture. The console's colours arrive as a voltage that changes only so fast, brightness faster than colour, so pixels that lie side by side
// run into each other: dots and stripes become the shade they stand for. Brightness and colour each have a kernel whose response is exactly zero for a pattern that repeats every second pixel, wherever it is sampled.
// Works on the encoded values, as the television did, and along the line only: lines never mixed before the tube.
layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 3, binding = 0) uniform Signal {
  vec4 crop;  // the shown part: left, top, width, height, as parts of the texture
  vec4 grid;  // console pixels across it, lines down it, sharpness 0 to 1
} signal;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

float box(float d, float flat_half, float reach) { return clamp((reach - d) / (reach - flat_half), 0.0, 1.0); }
float narrow(float d) { return 0.5 * box(abs(d), 0.5, 1.5); }   // 1 pixel wide * 2 pixels wide
float wide(float d) { return 0.25 * box(abs(d), 1.0, 3.0); }    // 2 pixels wide * 4 pixels wide

void main() {
  vec2 at = (uv - signal.crop.xy) / signal.crop.zw * signal.grid.xy;
  float line = clamp(floor(at.y), 0.0, signal.grid.y - 1.0) + 0.5, first = floor(at.x) - 3.0, last = signal.grid.x - 1.0, part = at.x - first - 3.5;
  vec3 color = vec3(0.0);
  float y[7];
  for (int i = 0; i < 7; ++i) {
    float n = abs(first + float(i));            // beyond an edge the picture is mirrored about its last pixel, which
    n = clamp(last - abs(last - n), 0.0, last); // continues a pattern that repeats every second pixel
    vec3 c = textureLod(picture, signal.crop.xy + vec2(n + 0.5, line) / signal.grid.xy * signal.crop.zw, 0.0).rgb;
    color += wide(part + 3.0 - float(i)) * c;
    y[i] = dot(c, vec3(0.299, 0.587, 0.114));
  }
  // The set's sharpness control gives back what the brightness kernel takes from detail wider than such a pattern: once what the kernel removed, then once more what is still missing.
  float once = min(signal.grid.z * 2.0, 1.0), twice = max(signal.grid.z * 2.0 - 1.0, 0.0), bright = 0.0;
  for (int i = 2; i < 5; ++i) {
    float lost = 0.5 * y[i] - 0.25 * (y[i - 1] + y[i + 1]);
    float still = 0.375 * y[i] - 0.25 * (y[i - 1] + y[i + 1]) + 0.0625 * (y[i - 2] + y[i + 2]);
    bright += narrow(part + 3.0 - float(i)) * (y[i] + once * lost + twice * still);
  }
  // But no brighter and no darker than the pixels it is made of, or edges would get a halo. The outer two count for less the farther they are, so that nothing jumps between two pixels.
  float low = min(y[3], min(y[2], y[4])), high = max(y[3], max(y[2], y[4]));
  float before = mix(y[1], clamp(y[1], low, high), 0.5 + part), after = mix(y[5], clamp(y[5], low, high), 0.5 - part);
  bright = clamp(bright, min(low, min(before, after)), max(high, max(before, after)));
  result = vec4(clamp(color + bright - dot(color, vec3(0.299, 0.587, 0.114)), 0.0, 1.0), 1.0);
}
