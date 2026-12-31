#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
// The shadow of a texture with holes.
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 color;
IMAGE(0) sampler2D image;
void main() { if (texture(image, uv).a * color.a < 0.5) discard; }
