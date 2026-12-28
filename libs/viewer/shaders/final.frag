#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec2 place;
IMAGE(0) sampler2D image;
IMAGE(1) sampler2D glow;
UNIFORMS(0) Final { vec4 with; vec4 size; vec4 more; };   // exposure, bloom, look (0 natural, 1 vivid, 2 console colours), 1 = two by two pixels to one; size: of the image, and of the picture it stands for; more.x: 1 = its pixels stay squares
layout(location = 0) out vec4 target;
vec3 film(vec3 x) { return clamp(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
void main() {
  vec2 at = more.x > 0.0 ? (floor(place * size.zw) + 0.5) / size.zw : place;
  vec3 c;
  if (with.w > 0.0) {   // supersampled: the mean of the finished colours, so that a bright pixel does not eat an edge
    vec2 t = 0.5 / size.xy;
    c = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
      vec3 s = texture(image, at + vec2((i & 1) * 2 - 1, (i >> 1) * 2 - 1) * t).rgb;
      c += s / (1.0 + max(s.r, max(s.g, s.b)));
    }
    c *= 0.25;
    c /= max(1.0 - max(c.r, max(c.g, c.b)), 0.01);
  } else c = texture(image, at).rgb;
  c = (c + texture(glow, at).rgb * with.y) * with.x;
  c = mix(film(c * 0.72), film(vec3(dot(c, vec3(0.25, 0.62, 0.13))) * 0.72), 0.04);
  c = pow(c, vec3(1.0 / 2.2));
  if (with.z == 1.0) {
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    c = clamp(mix(vec3(l), c, 1.28), 0.0, 1.0);
    c = mix(c, c * c * (3.0 - 2.0 * c), 0.35);
  } else if (with.z == 2.0) {   // eight steps a channel, as the console has, with a pattern of dots between them
    ivec2 q = ivec2(at * size.zw) & 3;
    int m = ((q.x ^ q.y) & 1) * 8 + (q.y & 1) * 4 + (((q.x ^ q.y) >> 1) & 1) * 2 + ((q.y >> 1) & 1);
    c = floor(clamp(c, 0.0, 1.0) * 7.0 + (float(m) + 0.5) / 16.0) / 7.0;
  } else c += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
  vec2 v = place - 0.5;
  if (with.z != 2.0) c *= 1.0 - 0.28 * dot(v, v);
  target = vec4(c, 1.0);
}
