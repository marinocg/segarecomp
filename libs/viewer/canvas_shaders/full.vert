#version 450
// One triangle over the whole target, at the far end of its depth.
layout(location = 0) out vec2 at;
void main() {
  gl_Position = vec4(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0, 1.0, 1.0);
  at = gl_Position.xy * vec2(0.5, -0.5) + 0.5;
}
