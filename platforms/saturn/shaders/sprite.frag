#version 450
// One dot of a VDP1 sprite: texel_of and put of video.c. What a dot means to VDP2 goes to
// `code`, as the frame buffer would hold it; its colour, if it is one, to `color`, where alpha says
// one half for a colour and zero for a palette code: the blending needs no more to know what
// half transparency and shadows do to it.
#include "bind.glsl"
READ_WORDS(0, Sprites, sprites);
READ_WORDS(1, Memory, memory);
UNIFORMS(0) Place { vec2 scale; } place; // target pixels a dot
layout(location = 0) in vec2 part;
layout(location = 1) flat in uint sprite;
layout(location = 0) out uint code;
layout(location = 1) out vec4 color;

uint P(uint i) { return sprites.words[sprite * 36u + i]; }
uint memory_byte(uint a) { a &= 0x7ffffu; return memory.words[a >> 2] >> (8u * (a & 3u)) & 255u; }
uint memory_word(uint a) { a &= 0x7fffeu; return memory_byte(a) << 8 | memory_byte(a + 1u); }

const uint HIDDEN = 0x10000u, END = 0x20000u;
uint texel(uint row, uint x, uint format, uint mode) {
  uint raw;
  if (format >= 5u) {
    raw = memory_word(format > 5u ? 0u : row + 2u * x);
    if ((mode & 128u) == 0u && (raw & 0xc000u) == 0x4000u)
      return END;
    return (mode & 64u) == 0u && raw < 0x4000u ? HIDDEN : raw;
  }
  if (format < 2u)
    raw = memory_byte(row + (x >> 1)) >> ((x & 1u) != 0u ? 0u : 4u) & 15u;
  else
    raw = memory_byte(row + x);
  if ((mode & 128u) == 0u && raw == (format < 2u ? 15u : 255u))
    return END;
  if ((mode & 64u) == 0u && raw == 0u)
    return HIDDEN;
  if (format == 1u)
    return P(28u + (raw >> 1)) >> (16u * (raw & 1u)) & 0xffffu;
  return P(18u) | (raw & (format == 2u ? 63u : format == 3u ? 127u : format == 4u ? 255u : 15u));
}

void main() {
  uint mode = P(12u), pixel = P(13u), width = P(15u), height = P(16u), flags = P(17u);
  ivec2 dot_at = ivec2(floor(gl_FragCoord.xy / place.scale));
  ivec2 last = ivec2(int(P(20u)), int(P(21u)));
  ivec4 window = ivec4(int(P(22u)), int(P(23u)), int(P(24u)), int(P(25u)));
  if (any(greaterThan(dot_at, last)))
    discard;
  bool inside = all(greaterThanEqual(dot_at, window.xy)) && all(lessThanEqual(dot_at, window.zw));
  if (((mode & 0x600u) == 0x400u && !inside) || ((mode & 0x600u) == 0x600u && inside))
    discard;
  if ((mode & 0x100u) != 0u && ((dot_at.x ^ dot_at.y) & 1) != 0)
    discard;
  vec2 along = clamp(part, vec2(0.0), vec2(1.0));
  if ((flags & 1u) != 0u) {
    uint format = mode >> 3 & 7u;
    uvec2 at = min(uvec2(along * vec2(width, height)), uvec2(width, height) - 1u);
    if ((flags & 4u) != 0u)
      at.y = height - 1u - at.y;
    uint row = P(14u) + at.y * (width >> (format < 2u ? 1u : 0u) << (format == 5u ? 1u : 0u));
    // The chip reads a row from its left edge on the screen; the second end code ends it.
    uint x = (flags & 2u) != 0u ? width - 1u - at.x : at.x;
    pixel = texel(row, x, format, mode);
    if (pixel >= HIDDEN)
      discard;
    if ((flags & 8u) != 0u) {
      uint ends = 0u;
      for (uint i = 0u; i < at.x && ends < 2u; ++i)
        ends += uint(texel(row, (flags & 2u) != 0u ? width - 1u - i : i, format, mode) == END);
      if (ends >= 2u)
        discard;
    }
  }
  vec3 bright = vec3(uvec3(pixel, pixel >> 5, pixel >> 10) & 31u) * 8.0;
  if ((flags & 16u) != 0u) {
    vec3 corner[4];
    for (uint i = 0u; i < 4u; ++i) {
      uint shade = P(8u + i);
      corner[i] = vec3(uvec3(shade, shade >> 5, shade >> 10) & 31u) - 16.0;
    }
    vec3 shade = mix(mix(corner[0], corner[1], along.x), mix(corner[3], corner[2], along.x), along.y);
    bright = clamp(bright + shade * 8.0, 0.0, 248.0);
    if ((pixel & 0x8000u) == 0u) { // a palette code is shaded as if it were a colour
      uvec3 bits = uvec3(clamp(vec3(uvec3(pixel, pixel >> 5, pixel >> 10) & 31u) + floor(shade), 0.0, 31.0));
      pixel = bits.r | bits.g << 5 | bits.b << 10;
    }
  }
  uint effect = mode & 7u;
  if (effect == 5u) {
    pixel = 0u;
    bright = vec3(0.0);
  } else if (effect == 2u || effect == 6u) {
    bright *= 0.5;
    if ((pixel & 0x8000u) == 0u)
      pixel = (pixel & 0x7bdeu) >> 1;
  }
  code = pixel;
  color = vec4(bright / 255.0, (pixel & 0x8000u) != 0u ? 0.5 : 0.0);
}
