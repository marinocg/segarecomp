float hash(vec2 p) { p = fract(p * vec2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.x); }
float hash3(vec3 p) { p = fract(p * vec3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return fract((p.x + p.y) * p.z); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}
// The colour of the air in a direction: what fog and matt light take.
vec3 air(vec3 d) {
  float h = clamp(d.y, 0.0, 1.0);
  vec3 c = mix(horizon.rgb, top.rgb, 1.0 - pow(1.0 - h, 3.0));
  float s = max(dot(d, sun.xyz), 0.0);
  return c + sun_color.rgb * (0.10 * pow(s, 6.0) + 0.10 * pow(s, 60.0)) * (1.0 - 0.6 * h);
}
vec3 sky(vec3 d, bool detail) {
  vec3 c = air(d);
  if (d.y < 0.0) return mix(c, ground.rgb * (top.rgb + horizon.rgb) * 0.5, smoothstep(0.0, 0.5, -d.y));
  vec3 w = vec3(d.x * turn.x - d.z * turn.y, d.y, d.x * turn.y + d.z * turn.x);   // where it is in the turned sky
  if (detail && top.w > 0.0) {
    vec3 cell = floor(w * 220.0), in_cell = fract(w * 220.0) - 0.5;
    float star = hash3(cell);
    if (star > 0.9965) c += top.w * smoothstep(0.35, 0.05, length(in_cell)) * (0.35 + 0.65 * sin(eye.w * (1.0 + 3.0 * fract(star * 977.0)) + star * 6283.0) * 0.5 + 0.35) * smoothstep(0.02, 0.25, d.y) * vec3(0.9, 0.95, 1.1) * 1.6;
  }
  float s = dot(d, sun.xyz);
  if (sun_color.w <= 1.0) {
    float edge = max((1.0 - sun_color.w) * 0.12, 1e-6);
    c += sun_color.rgb * (detail ? 2.2 : 1.2) * smoothstep(sun_color.w - edge, sun_color.w + edge, s);
  }
  if (horizon.w > 0.0) {
    vec2 p = w.xz / (d.y + 0.12) * 1.5 + eye.w * vec2(0.010, 0.004);
    float n = noise(p) * 0.55 + noise(p * 2.1 + 7.3) * 0.28 + noise(p * 4.3 + 1.7) * 0.17;
    float amount = smoothstep(0.78 - 0.45 * horizon.w, 1.0 - 0.30 * horizon.w, n) * smoothstep(0.02, 0.22, d.y);
    vec3 lit = (top.rgb + horizon.rgb) * 0.55 + sun_color.rgb * (0.16 + 0.5 * pow(max(s, 0.0), 8.0));
    c = mix(c, lit, amount * 0.85);
  }
  return c;
}
