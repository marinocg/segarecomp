#version 450
// ADR 0418, first pass, at the console's own resolution: which pixels look like part of a pattern of dots or stripes. The colour passes through; alpha tells what was found. The next pass decides whether the
// pattern is large enough to be one.
layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 3, binding = 0) uniform Pattern {
  vec4 crop;  // the shown part: left, top, width, height, as parts of the texture
  vec4 grid;  // console pixels across it, lines down it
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

const int M = 10;                 // the pixel itself in c
vec3 c[21], up[7], down[7];       // this line, ten pixels to each side; the lines above and below, three to each side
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
  return found;
}
// A checkerboard of two by three; a slanted line has nothing in two of the six.
float checkered() {
  float found = 0.0;
  for (int k = 4; k <= 5; ++k) {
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
    vec3 a = c[M - 4 + n], b = c[M + n];
    k[n] = 0.5 * (a + b); mean += 0.25 * k[n];
    change = max(change, square(a - b));
  }
  change = max(change, square(c[M] - c[M + 4]));
  for (int n = 0; n < 4; ++n) { float e = square(k[n] - mean); all += e; most = max(most, e); }
  for (int n = -2; n < 2; ++n) { above = max(above, square(c[M + n] - up[3 + n])); below = max(below, square(c[M + n] - down[3 + n])); }
  float power = max(all, 1e-6);
  return smoothstep(0.60, 0.70, most / power) * (1.0 - smoothstep(0.05, 0.25, change / power)) * smoothstep(0.3, 0.7, min(above, below) / power) * step(1e-5, all);
}

// Dots on every second pixel of every second line: of the four places in a square of two by two, which repeats, one stands out. Then the differences across, down and across the diagonal are equally large.
float spaced(vec2 at) {
  vec3 row[25], mean[4] = vec3[4](vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0));
  float change = 0.0;
  for (int i = 0; i < 25; ++i) {
    int x = i % 5, y = i / 5;
    row[i] = y == 2 ? c[M - 2 + x] : y == 1 ? up[1 + x] : y == 3 ? down[1 + x] : pixel(at.x + float(x - 2), at.y + float(y - 2));
    mean[(y & 1) * 2 + (x & 1)] += row[i];
  }
  mean[0] /= 9.0; mean[1] /= 6.0; mean[2] /= 6.0; mean[3] /= 4.0;
  for (int i = 0; i < 25; ++i) change += square(row[i] - mean[((i / 5) & 1) * 2 + ((i % 5) & 1)]) / 25.0;
  float across = square(mean[0] + mean[2] - mean[1] - mean[3]) / 16.0, apart = square(mean[0] + mean[1] - mean[2] - mean[3]) / 16.0, diagonal = square(mean[0] + mean[3] - mean[1] - mean[2]) / 16.0;
  float all = across + apart + diagonal, power = max(all, 1e-6);
  return smoothstep(0.15, 0.27, min(across, min(apart, diagonal)) / power) * (1.0 - smoothstep(0.35, 0.7, change / power)) * step(1e-5, all);
}
// Is it, or is it beside, a single faint dot on an even ground, with another like it four or eight pixels away?
float single() {
  float found = 0.0;
  for (int q = -2; q <= 2; ++q) {
    vec3 ground = c[M + q - 1], spot = c[M + q];
    float d = square(spot - ground), other = square(c[M + q + 1] - ground);
    for (int n = -1; n <= 1; ++n) other = max(other, max(square(up[3 + q + n] - ground), square(down[3 + q + n] - ground)));
    if (d < 1e-4 || other > 0.05 * d) continue;
    for (int n = -8; n <= 8; n += 4)
      if (n != 0 && square(c[M + q + n] - spot) < 0.02 * d && square(c[M + q + min(n + 1, 10 - q)] - ground) < 0.05 * d) found = max(found, 1.0 - smoothstep(0.35, 0.55, sqrt(d)));
  }
  return found;
}

void main() {
  vec2 at = floor((uv - pattern.crop.xy) / pattern.crop.zw * pattern.grid.xy);
  for (int i = 0; i < 21; ++i) c[i] = pixel(at.x + float(i - M), at.y);
  for (int i = 0; i < 7; ++i) { up[i] = pixel(at.x + float(i - 3), at.y - 1.0); down[i] = pixel(at.x + float(i - 3), at.y + 1.0); }
  h[0] = h[10] = hu[0] = hu[6] = hd[0] = hd[6] = vec3(0.0);
  for (int i = 1; i < 10; ++i) h[i] = 0.5 * c[M - 5 + i] - 0.25 * (c[M - 6 + i] + c[M - 4 + i]);
  for (int i = 1; i < 6; ++i) { hu[i] = 0.5 * up[i] - 0.25 * (up[i - 1] + up[i + 1]); hd[i] = 0.5 * down[i] - 0.25 * (down[i - 1] + down[i + 1]); }
  float found[4] = float[4](max(sparse(), single()), alternating(), checkered(), spaced(at));
  int kind = 0;
  for (int i = 1; i < 4; ++i) if (found[i] >= found[kind]) kind = i;
  // the strongest, 0 to 63, plus 64 times what it is: 0 dots at every fourth pixel or further, 1 stripes, 2 a checkerboard, 3 dots on every second pixel of every second line
  float strength = floor(63.0 * found[kind] + 0.5);
  result = vec4(c[M], strength > 0.0 ? (float(kind) * 64.0 + strength) / 255.0 : 0.0);
}
