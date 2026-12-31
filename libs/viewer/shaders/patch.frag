#version 450
// ADR 0418, second pass, at the console's resolution: is the pattern the first pass saw large enough to be one? The strokes of a small M alternate too, but over few pixels, and letters must be told from their ground,
// so they are strong. A faint pattern counts at any size; a strong one only where it is ten lines high, five strokes wide on three of its lines, or six
// strokes along a slant, and where it repeats: an outline beside a pattern is none.
// Dots on every second line are mixed with the lines next to them here, the only place where lines mix before the tube. Alpha: 0 to 127 dots at every second pixel, 128 to 255 at every fourth.
layout(set = 2, binding = 0) uniform sampler2D picture;  // the first pass
layout(set = 3, binding = 0) uniform Patch {
  vec4 grid;  // console pixels across, lines down, blending of dots and stripes 0 to 1; 1 = show what was decided instead (alpha then says which, 255 down to 251)
} patches;
layout(location = 0) in vec4 tint;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec4 result;

ivec2 at, last;
vec4 texel(int x, int y) { return texelFetch(picture, last - abs(last - abs(at + ivec2(x, y))), 0); }
int kind(float alpha) { return int(alpha * 255.0 + 0.5) >> 6; }
float strength(float alpha) { return float(int(alpha * 255.0 + 0.5) & 63) / 63.0; }
bool marked(float alpha, bool second) { return strength(alpha) > 0.3 && (kind(alpha) > 0) == second; }
int extent(int x, int y, ivec2 way, bool second) {  // how far the pattern reaches along a line or down a column, eleven at most, one more at each end than its dots
  if (!marked(texel(x, y).a, second)) return 0;
  int n = 1;
  for (int side = -1; side <= 1; side += 2)
    for (int i = 1; i <= 11 && n < 11; ++i) { if (!marked(texel(x + side * i * way.x, y + side * i * way.y).a, second)) break; ++n; }
  return n;
}
int winding(float wave) {  // how far it reaches sideways when it may rise or fall by a line from pixel to pixel, as a slanted tail does; its strokes keep their colour
  int n = 1;
  for (int side = -1; side <= 1; side += 2) {
    vec3 second = texel(0, 0).rgb, first = second;  // the pixels two before and one before
    for (int i = 1, y = 0; i <= 13 && n < 13; ++i, ++n) {
      if (!marked(texel(side * i, y).a, true)) {
        if (marked(texel(side * i, y - 1).a, true)) --y;
        else if (marked(texel(side * i, y + 1).a, true)) ++y;
        else break;
        if (2 * abs(y) > i + 3) break;  // steeper than one in two: the arm of a letter
      }
      vec3 now = texel(side * i, y).rgb;
      if (i > 1 && distance(now, second) > 0.45 * wave) break;
      second = first; first = now;
    }
  }
  return n;
}
bool large(bool second, float wave) {
  if (!second) return extent(0, 0, ivec2(1, 0), second) >= 11;  // dots at every fourth pixel need not stand on every line
  if (winding(wave) >= 13) return true;
  int tall = 0, wide = 0;  // up and down from here as far as the pattern goes: its lines, and those of them that are wide
  for (int side = -1; side <= 1; side += 2)
    for (int i = side < 0 ? 0 : 1; i <= 9; ++i) {
      int n = extent(0, side * i, ivec2(1, 0), second);
      if (n == 0) break;
      ++tall;
      if (n >= 11) ++wide;
      if (tall >= 10 || wide >= 3) return true;
    }
  return false;
}
bool repeats(vec3 c[11], float wave) {  // five pixels in a line, this one among them, each like the second next
  for (int first = 1; first <= 5; ++first) {
    float most = 0.0;
    for (int i = first; i < first + 3; ++i) most = max(most, distance(c[i], c[i + 2]));
    if (most < 0.5 * wave) return true;
  }
  return false;
}

void main() {
  vec4 own = texelFetch(picture, at = ivec2(uv * patches.grid.xy), 0);
  last = ivec2(patches.grid.xy) - 1;
  float second = 0.0, fourth = 0.0, spaced = 0.0, found = strength(own.a);
  if (patches.grid.z > 0.0) {
    vec3 c[11];
    float around = 0.0, rise = 0.0, wave = 0.0;
    for (int i = 0; i < 11; ++i) c[i] = texel(i - 5, 0).rgb;
    for (int i = 1; i < 9; ++i) rise = max(rise, distance(c[i], c[i + 1]));
    for (int i = 4; i <= 6; ++i) wave = max(wave, length(c[i] - 0.5 * (c[i - 1] + c[i + 1])));
    for (int y = -1; y <= 1; ++y)
      for (int x = -1; x <= 1; ++x) { float a = texel(x, y).a; if ((x != 0 || y != 0) && kind(a) > 0) around += strength(a) / 8.0; }
    float faint = 1.0 - smoothstep(0.75, 1.0, wave);
    int what = kind(own.a);
    if (found > 0.0) {
      if (what == 0) fourth = found * max(1.0 - smoothstep(0.45, 0.65, rise), large(false, wave) ? 1.0 : 0.0);
      else second = found * (what == 2 || faint == 1.0 ? 1.0 : max(faint, repeats(c, wave) && large(true, wave) ? 1.0 : 0.0));
      if (what == 3) spaced = second;
    }
    second = max(second, faint * smoothstep(0.45, 0.7, around));  // a gap in a pattern
    second *= patches.grid.z; fourth *= patches.grid.z; spaced *= patches.grid.z;
  }
  if (patches.grid.w > 0.5) {
    int what = max(second, fourth) > 0.3 ? (fourth > second ? 2 : found > 0.0 ? 1 : 3) : found > 0.3 ? 4 : 0;
    vec3 shown[5] = vec3[5](vec3(0.0), vec3(0.15, 1.0, 0.35), vec3(0.3, 0.6, 1.0), vec3(1.0, 0.9, 0.2), vec3(1.0, 0.2, 0.2));
    result = vec4(mix(vec3(0.05 + 0.5 * dot(own.rgb, vec3(0.299, 0.587, 0.114))), shown[what], what > 0 ? 0.75 : 0.0), 1.0 - float(what) / 255.0);
    return;
  }
  vec3 color = mix(own.rgb, 0.5 * own.rgb + 0.25 * (texel(0, -1).rgb + texel(0, 1).rgb), spaced);
  result = vec4(color, fourth > second ? (128.0 + 127.0 * fourth) / 255.0 : 127.0 * second / 255.0);
}
