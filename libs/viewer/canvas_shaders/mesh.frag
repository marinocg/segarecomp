#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec3 place;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 color;
layout(location = 4) in vec2 looks;
IMAGE(0) sampler2D image;
IMAGE(1) sampler2DShadow shadows;   // two squares side by side
IMAGE(2) sampler2D reflection;
UNIFORMS(0) Scene { SCENE };
UNIFORMS(1) Draw { uvec4 draw; };
layout(location = 0) out vec4 target;
#include "sky.glsl"

float shadow_in(int which, vec3 p, float bias) {
  vec3 q = (shadow[which] * vec4(p, 1.0)).xyz;
  vec2 at = q.xy * vec2(0.5, -0.5) + 0.5;
  float texel = shade.x, sum = 0.0;
  int n = int(shade.y);
  float turn = hash(gl_FragCoord.xy) * 6.2832;
  for (int i = 0; i < n; ++i) {
    float r = sqrt((float(i) + 0.5) / float(n)) * 1.7 * texel, a = float(i) * 2.39996 + turn;
    vec2 s = clamp(at + vec2(cos(a), sin(a)) * r, texel, 1.0 - texel);
    sum += texture(shadows, vec3((s.x + float(which)) * 0.5, s.y, q.z - bias));
  }
  return sum / float(n);
}
float sunlight(vec3 p, vec3 n) {
  if (shade.y < 1.0) return 1.0;
  p += n * shade.z * 0.0022;
  vec3 near = (shadow[0] * vec4(p, 1.0)).xyz, wide = (shadow[1] * vec4(p, 1.0)).xyz;
  float in_near = max(max(abs(near.x), abs(near.y)), near.z), in_wide = max(max(abs(wide.x), abs(wide.y)), wide.z);
  if (in_wide > 0.98) return 1.0;
  float far_part = smoothstep(0.85, 0.97, in_near), fade = smoothstep(0.80, 0.98, in_wide);
  float s = far_part < 1.0 ? shadow_in(0, p, 0.0006) : 0.0;
  if (far_part > 0.0) s = mix(s, shadow_in(1, p + n * shade.z * 0.006, 0.0008), far_part);
  return mix(s, 1.0, fade);
}

// What the last step's tone curve (final.frag) turns into this colour, short of white
vec3 unfilmed(vec3 y) {
  y = clamp(y, vec3(0.0), vec3(0.97));
  vec3 a = 2.51 - 2.43 * y, b = 0.03 - 0.59 * y;
  return (sqrt(b * b + 4.0 * a * 0.14 * y) - b) / (2.0 * a) / 0.72;
}
vec3 before_film(vec3 y) {   // and before the touch of grey that final.frag adds
  float l = dot(unfilmed(y), vec3(0.25, 0.62, 0.13)) * 0.72;
  l = l * (2.51 * l + 0.03) / (l * (2.43 * l + 0.59) + 0.14);
  return unfilmed((y - 0.04 * l) / 0.96);
}

void main() {
  if ((draw.x & F_SKY) != 0u) {   // shown as it was given; 2 keeps it out of the bloom
    vec4 c = vec4(color.rgb * (1.0 + max(looks.x, 0.0)), color.a) * vec4(pow(texture(image, uv).rgb, vec3(2.2)), texture(image, uv).a);
    if ((draw.x & F_CUTOUT) != 0u && c.a < 0.5) discard;
    target = vec4(before_film(c.rgb), (draw.x & F_BLEND) != 0u ? c.a : 2.0);
    return;
  }
  if (shade.w > 0.0 && place.y < up.w) discard;
  vec4 texel = texture(image, uv);
  vec4 base = vec4(color.rgb * pow(texel.rgb, vec3(2.2)), color.a * texel.a);
  if ((draw.x & F_CUTOUT) != 0u && base.a < 0.5) discard;
  vec3 view = place - eye.xyz;
  float away = length(view);
  view /= max(away, 1e-6);
  vec3 lit = base.rgb;
  if ((draw.x & F_UNLIT) == 0u) {
    vec3 n = normalize(normal);
    if ((draw.x & F_DOUBLE) != 0u && dot(n, view) > 0.0) n = -n;
    float facing = dot(n, sun.xyz);
    float direct = facing > 0.0 ? facing * sunlight(place, n) : 0.0;
    vec3 around = mix(ground.rgb * (top.rgb + horizon.rgb) * 0.5 + sun_color.rgb * ground.rgb * 0.06, mix(horizon.rgb, top.rgb, 0.6), n.y * 0.5 + 0.5) * sun.w;
    vec3 light = around + sun_color.rgb * direct;
    vec3 shine = vec3(0.0);
    float gloss = clamp(looks.y, 0.0, 1.0), sharp = exp2(3.0 + 7.0 * gloss);
    vec3 half_way = normalize(sun.xyz - view);
    if (gloss > 0.0 && direct > 0.0) shine += sun_color.rgb * direct * pow(max(dot(n, half_way), 0.0), sharp) * gloss * (0.25 + 1.2 * gloss);
    for (int i = 0; i < int(screen.w); ++i) {
      vec3 to = lamp_place[i].xyz - place;
      float d = length(to), range = lamp_place[i].w;
      if (d >= range) continue;
      to /= max(d, 1e-4);
      float fall = 1.0 - (d / range) * (d / range);
      fall *= fall / (1.0 + 8.0 * (d / range) * (d / range));
      if (lamp_color[i].w > -1.5) fall *= smoothstep(lamp_color[i].w, mix(lamp_color[i].w, 1.0, 0.5), dot(-to, lamp_way[i].xyz));
      float wrap = max(dot(n, to) * 0.85 + 0.15, 0.0);
      light += lamp_color[i].rgb * fall * wrap;
      if (gloss > 0.0) shine += lamp_color[i].rgb * fall * pow(max(dot(n, normalize(to - view)), 0.0), sharp) * gloss;
    }
    lit = base.rgb * light;
    if (gloss > 0.0) {
      vec3 bounce = reflect(view, n);
      float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(n, -view), 0.0), 5.0);
      vec3 seen;
      if ((draw.x & F_MIRROR) != 0u) {
        float t = eye.w, ripple = forward.w;
        vec2 slope = vec2(noise(place.xz * 0.045 + vec2(t * 0.9, t * 0.35)) + noise(place.xz * 0.11 - vec2(t * 0.6, t * 1.1)) - 1.0,
                          noise(place.zx * 0.050 + vec2(t * 0.5, -t * 0.8)) + noise(place.zx * 0.12 + vec2(t, t * 0.7)) - 1.0) * ripple;
        vec3 m = normalize(vec3(slope.x * 0.22, 1.0, slope.y * 0.22));
        bounce = reflect(view, m);
        bounce.y = abs(bounce.y);
        fresnel = 0.05 + 0.95 * pow(1.0 - max(dot(m, -view), 0.0), 4.0);
        seen = screen.z > 0.0 ? texture(reflection, clamp(gl_FragCoord.xy * screen.xy + slope * vec2(0.035, 0.05) , 0.001, 0.999)).rgb : sky(bounce, false);
        shine += sun_color.rgb * pow(max(dot(bounce, sun.xyz), 0.0), 220.0) * ripple * 2.0;
      } else {   // a dull surface shows no sharp sun, only the brightness of the sky
        vec3 b = normalize(vec3(bounce.x, max(bounce.y, 0.0), bounce.z));
        seen = bounce.y > -0.05 ? mix(air(b), sky(b, false), smoothstep(0.35, 0.85, gloss)) : ground.rgb * (top.rgb + horizon.rgb) * 0.5;
      }
      float amount = gloss * mix(fresnel, 1.0, 0.18 * gloss);
      lit = mix(lit, seen, amount);
    }
    lit += shine;
  }
  lit += base.rgb * max(looks.x, 0.0);
  float mist = ground.w > 0.0 ? 1.0 - exp(-max(away - right.w, 0.0) * ground.w) : 0.0;
  lit = mix(lit, air(normalize(vec3(view.x, max(view.y, 0.0), view.z))), mist);
  target = vec4(min(lit, vec3(60.0)), base.a);
}
