#version 450
// ADR 0418, first pass: what a television makes of one line of the picture. The console's colours arrive as a voltage that changes only so fast, brightness faster than colour, so pixels that lie side by side
// run into each other: dots and stripes become the shade they stand for. Brightness and colour each have a kernel whose response is exactly zero for a pattern that repeats every second pixel, wherever it is sampled.
// Works on the encoded values, as the television did, and along the line only: lines never mixed before the tube.
layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 3, binding = 0) uniform Signal {
  vec4 crop;  // the shown part: left, top, width, height, as parts of the texture
  vec4 grid;  // console pixels across it, lines down it
} signal;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

const float PEAKING = 0.1;  // a set's sharpness control: restores the edges the brightness kernel softens
float box(float d, float flat_half, float reach) { return clamp((reach - d) / (reach - flat_half), 0.0, 1.0); }
float narrow(float d) { return 0.5 * box(abs(d), 0.5, 1.5); }   // 1 pixel wide * 2 pixels wide
float wide(float d) { return 0.25 * box(abs(d), 1.0, 3.0); }    // 2 pixels wide * 4 pixels wide
float bright(float d) { return (1.0 + 2.0 * PEAKING) * narrow(d) - PEAKING * (narrow(d - 2.0) + narrow(d + 2.0)); }

void main() {
  vec2 at = (uv - signal.crop.xy) / signal.crop.zw * signal.grid.xy;
  float line = clamp(floor(at.y), 0.0, signal.grid.y - 1.0) + 0.5, first = floor(at.x) - 3.0, last = signal.grid.x - 1.0;
  vec3 color = vec3(0.0);
  float lift = 0.0;
  for (int i = 0; i < 7; ++i) {
    float n = first + float(i), d = at.x - n - 0.5;
    n = abs(n);                                 // beyond an edge the picture is mirrored about its last pixel, which
    n = clamp(last - abs(last - n), 0.0, last); // continues a pattern that repeats every second pixel
    vec3 c = textureLod(picture, signal.crop.xy + vec2(n + 0.5, line) / signal.grid.xy * signal.crop.zw, 0.0).rgb;
    color += wide(d) * c;
    lift += (bright(d) - wide(d)) * dot(c, vec3(0.299, 0.587, 0.114));
  }
  result = vec4(clamp(color + lift, 0.0, 1.0), 1.0);
}
