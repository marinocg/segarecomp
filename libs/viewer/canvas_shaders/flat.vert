#version 450
layout(location = 0) in vec4 place;   // clip space: left, top, right, bottom
layout(location = 1) in vec4 uv;
layout(location = 2) in vec4 tint;
layout(location = 3) in vec4 shape;   // size in pixels, corner radius, kind (0 plain, 1 image, 2 letter)
layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_tint;
layout(location = 2) out vec2 out_at;
layout(location = 3) flat out vec4 out_shape;
void main() {
  vec2 c = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
  gl_Position = vec4(mix(place.xy, place.zw, c), 0.0, 1.0);
  out_uv = mix(uv.xy, uv.zw, c);
  out_tint = tint;
  out_at = c * shape.xy;
  out_shape = shape;
}
