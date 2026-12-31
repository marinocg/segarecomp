#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 color;
layout(location = 4) in vec4 row_x;
layout(location = 5) in vec4 row_y;
layout(location = 6) in vec4 row_z;
layout(location = 7) in vec4 tint;
layout(location = 8) in vec4 looks;   // glow, gloss
UNIFORMS(0) Scene { SCENE };
UNIFORMS(1) Draw { uvec4 draw; };     // flags, pass (0 picture, 1 and 2 shadow)
layout(location = 0) out vec3 out_place;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_color;
layout(location = 4) out vec2 out_looks;
void main() {
  vec4 p = vec4(position, 1.0);
  vec3 place = vec3(dot(row_x, p), dot(row_y, p), dot(row_z, p));
  // the normal matrix, scaled: the cofactors
  vec3 a = row_x.xyz, b = row_y.xyz, c = row_z.xyz;
  vec3 n = vec3(dot(cross(b, c), normal), dot(cross(c, a), normal), dot(cross(a, b), normal));
  if ((draw.x & F_BILLBOARD) != 0u) {
    float across = length(vec3(row_x.x, row_y.x, row_z.x)), tall = length(vec3(row_x.y, row_y.y, row_z.y));
    place = vec3(row_x.w, row_y.w, row_z.w) + right.xyz * position.x * across + up.xyz * position.y * tall;
    n = -forward.xyz;
  }
  if ((draw.x & F_SKY) != 0u) place = eye.xyz + vec3(dot(a, position), dot(b, position), dot(c, position));   // around the camera, wherever it is
  out_place = place;
  out_normal = n;
  out_uv = uv;
  out_color = vec4(pow(color.rgb * max(tint.rgb, 0.0), vec3(2.2)), color.a * tint.a);
  out_looks = looks.xy;
  gl_Position = (draw.y == 0u ? view_projection : shadow[draw.y - 1u]) * vec4(place, 1.0);
  if ((draw.x & F_SKY) != 0u) gl_Position.z = gl_Position.w * 0.999995;   // behind everything
  if (draw.y != 0u) gl_Position.z = max(gl_Position.z, 0.0);   // what stands before the light's box still throws a shadow into it
}
