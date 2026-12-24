#version 450
// A corner of a piece of a VDP1 sprite, in dots of the frame buffer.
#ifdef METAL
layout(std140, binding = 0) uniform Place { vec2 size; } place;
#else
layout(std140, set = 1, binding = 0) uniform Place { vec2 size; } place;
#endif
layout(location = 0) in vec2 at;
layout(location = 1) in vec2 along;
layout(location = 2) in uint index;
layout(location = 0) out vec2 part;
layout(location = 1) flat out uint sprite;
void main() {
  part = along;
  sprite = index;
  gl_Position = vec4(at.x / place.size.x * 2.0 - 1.0, 1.0 - at.y / place.size.y * 2.0, 0.0, 1.0);
}
