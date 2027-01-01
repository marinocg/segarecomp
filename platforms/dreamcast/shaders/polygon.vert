#version 450
// A corner of a triangle of the display lists, in dots of the picture. `along.w` is the distance, so that textures and colours are
// in perspective; `along.z` is what the depth buffer holds.
#ifdef METAL
layout(std140, binding = 0) uniform Place { vec2 first, size; } place;
#else
layout(std140, set = 1, binding = 0) uniform Place { vec2 first, size; } place;
#endif
layout(location = 0) in vec4 along;
layout(location = 1) in vec2 texel;
layout(location = 2) in vec4 base;
layout(location = 3) in vec4 offset;
layout(location = 4) in uint how;
layout(location = 0) out vec2 at;
layout(location = 1) out vec4 color;
layout(location = 2) out vec4 more;
layout(location = 3) flat out uint mode;
void main() {
  at = texel, color = base, more = offset, mode = how;
  vec2 to = (along.xy - place.first) / place.size;
  gl_Position = vec4((to.x * 2.0 - 1.0) * along.w, (1.0 - to.y * 2.0) * along.w, along.z * along.w, along.w);
}
