#version 450
// ADR 0418, first pass, at the console's own resolution: which pixels belong to a pattern of dots or stripes. The colour passes through; alpha tells what was found, which the next pass reads.
// The lines above and below only tell whether something is a pattern; they are never mixed.
layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 3, binding = 0) uniform Pattern {
  vec4 crop;  // the shown part: left, top, width, height, as parts of the texture
  vec4 grid;  // console pixels across it, lines down it, blending of dots and stripes 0 to 1
} pattern;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

vec3 pixel(float x, float row) {  // beyond an edge the picture is mirrored about its last pixel, which continues a pattern that repeats every second pixel
  float last = pattern.grid.x - 1.0, bottom = pattern.grid.y - 1.0, n = abs(x);
  n = clamp(last - abs(last - n), 0.0, last);
  float line = abs(row);
  line = clamp(bottom - abs(bottom - line), 0.0, bottom);
  return textureLod(picture, pattern.crop.xy + (vec2(n, line) + 0.5) / pattern.grid.xy * pattern.crop.zw, 0.0).rgb;
}

vec3 c[11], up[7], down[7];       // this line, five pixels to each side; the lines above and below, three to each side
vec3 h[11], hu[7], hd[7];         // of each pixel the part that alternates with its neighbours
float square(vec3 v) { return dot(v, v); }

// Does the pixel belong to a pattern of every second pixel? There that part changes sign from pixel to pixel at full strength. At an edge or a thin line it dies out after one or two.
float alternating() {
  float found = 0.0;
  for (int k = 2; k <= 5; ++k) {  // the four rows of four pixels that contain it
    float least = min(-dot(h[k], h[k + 1]), min(-dot(h[k + 1], h[k + 2]), -dot(h[k + 2], h[k + 3])));
    float most = max(max(square(h[k]), square(h[k + 1])), max(square(h[k + 2]), square(h[k + 3])));
    found = max(found, smoothstep(0.10, 0.35, least / max(most, 1e-6)));
  }
  for (int k = 4; k <= 5; ++k) {  // a checkerboard of two by three; a slanted line has nothing in two of the six
    int j = k - 2;
    float least = min(min(-dot(h[k], h[k + 1]), min(-dot(hu[j], hu[j + 1]), -dot(hd[j], hd[j + 1]))), min(min(-dot(h[k], hu[j]), -dot(h[k], hd[j])), min(-dot(h[k + 1], hu[j + 1]), -dot(h[k + 1], hd[j + 1]))));
    float most = max(max(max(square(h[k]), square(h[k + 1])), max(square(hu[j]), square(hu[j + 1]))), max(square(hd[j]), square(hd[j + 1])));
    found = max(found, smoothstep(0.08, 0.25, least / max(most, 1e-6)));
  }
  return found;
}
// Does it belong to dots at every fourth pixel? The line repeats after four pixels, one of the four stands out, and the lines above and below have none there (or it would be a fence).
float sparse() {
  vec3 k[4], mean = vec3(0.0);
  float change = 0.0, all = 0.0, most = 0.0, above = 0.0, below = 0.0;
  for (int n = 0; n < 4; ++n) {
    vec3 a = c[1 + n], b = c[5 + n];
    k[n] = 0.5 * (a + b); mean += 0.25 * k[n];
    change = max(change, square(a - b));
  }
  change = max(change, square(c[5] - c[9]));
  for (int n = 0; n < 4; ++n) { float e = square(k[n] - mean); all += e; most = max(most, e); }
  for (int n = -2; n < 2; ++n) { above = max(above, square(c[5 + n] - up[3 + n])); below = max(below, square(c[5 + n] - down[3 + n])); }
  float power = max(all, 1e-6);
  return smoothstep(0.60, 0.70, most / power) * (1.0 - smoothstep(0.05, 0.25, change / power)) * smoothstep(0.3, 0.7, min(above, below) / power) * step(1e-5, all);
}

void main() {
  vec2 at = floor((uv - pattern.crop.xy) / pattern.crop.zw * pattern.grid.xy);
  for (int i = 0; i < 11; ++i) c[i] = pixel(at.x + float(i - 5), at.y);
  float every_second = 0.0, every_fourth = 0.0;
  if (pattern.grid.z > 0.0) {
    for (int i = 0; i < 7; ++i) { up[i] = pixel(at.x + float(i - 3), at.y - 1.0); down[i] = pixel(at.x + float(i - 3), at.y + 1.0); }
    h[0] = h[10] = hu[0] = hu[6] = hd[0] = hd[6] = vec3(0.0);
    for (int i = 1; i < 10; ++i) h[i] = 0.5 * c[i] - 0.25 * (c[i - 1] + c[i + 1]);
    for (int i = 1; i < 6; ++i) { hu[i] = 0.5 * up[i] - 0.25 * (up[i - 1] + up[i + 1]); hd[i] = 0.5 * down[i] - 0.25 * (down[i - 1] + down[i + 1]); }
    every_second = pattern.grid.z * alternating();
    every_fourth = pattern.grid.z * sparse();
  }
  // the stronger of the two: 0 to 127 dots at every second pixel, 128 to 255 at every fourth
  result = vec4(c[5], every_fourth > every_second ? (128.0 + 127.0 * every_fourth) / 255.0 : 127.0 * every_second / 255.0);
}
