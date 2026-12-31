#version 450
// ADR 0418, second pass: what a television makes of one line of the picture. The console's colours arrive as a voltage that changes only so fast, brightness faster than colour, so pixels that lie side by side
// run into each other: dots and stripes become the shade they stand for. Brightness and colour each have a kernel whose response is exactly zero for a pattern that repeats every second pixel, wherever it is sampled.
// A television does that to the whole picture. Here the player says how much of it the whole picture gets (softness, bleed); the patterns the first pass found get all of it.
// Works on the encoded values, as the television did, and along the line only: lines never mixed before the tube.
layout(set = 2, binding = 0) uniform sampler2D picture;  // the first pass: a texel is a console pixel
layout(set = 3, binding = 0) uniform Signal {
  vec4 grid;  // console pixels across, lines down, softness of brightness and bleed of colour 0 to 1
  vec4 tone;  // brightness, colour, both 1 as it is; warmth, -1 to 1
} signal;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

const vec3 LUMA = vec3(0.299, 0.587, 0.114);
float box(float d, float flat_half, float reach) { return clamp((reach - d) / (reach - flat_half), 0.0, 1.0); }
float crisp(float d) { return box(abs(d), 0.25, 0.75); }        // the pixel itself, with a short slope between two
float narrow(float d) { return 0.5 * box(abs(d), 0.5, 1.5); }   // 1 pixel wide * 2 pixels wide
float wide(float d) { return 0.25 * box(abs(d), 1.0, 3.0); }    // 2 pixels wide * 4 pixels wide


vec2 found(float alpha) { float a = floor(alpha * 255.0 + 0.5); return a >= 128.0 ? vec2(0.0, (a - 128.0) / 127.0) : vec2(a / 127.0, 0.0); }

void main() {
  float x = uv.x * signal.grid.x, last = signal.grid.x - 1.0, first = floor(x) - 3.0, part = x - first - 3.5;
  int line = int(clamp(uv.y * signal.grid.y, 0.0, signal.grid.y - 1.0));
  vec3 full = vec3(0.0), own = vec3(0.0);
  float soft = 0.0, alpha[7];
  for (int i = 0; i < 7; ++i) {
    float n = abs(first + float(i)), d = part + 3.0 - float(i);  // beyond an edge the picture is mirrored about its last pixel, which
    n = clamp(last - abs(last - n), 0.0, last);                  // continues a pattern that repeats every second pixel
    vec4 c = texelFetch(picture, ivec2(int(n), line), 0);
    alpha[i] = c.a;
    full += wide(d) * c.rgb;
    soft += narrow(d) * dot(c.rgb, LUMA);
    own += crisp(d) * c.rgb;
  }
  vec2 dots = mix(found(alpha[3]), found(alpha[part < 0.0 ? 2 : 4]), abs(part));
  float bright = mix(mix(dot(own, LUMA), soft, max(signal.grid.z, dots.x)), dot(full, LUMA), dots.y);
  vec3 color = mix(own - dot(own, LUMA), full - dot(full, LUMA), max(signal.grid.w, max(dots.x, dots.y)));
  vec3 warm = 1.0 + signal.tone.z * vec3(0.06, 0.0, -0.18);
  result = vec4(clamp((bright + signal.tone.y * color) * signal.tone.x * warm, 0.0, 1.0), 1.0);
}
