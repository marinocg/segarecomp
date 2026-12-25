#version 450
// One dot of a VDP1 sprite: texel_of and put of video.c. What a dot means to VDP2 goes to
// `code`, as the frame buffer would hold it; its colour, if it is one, to `color`, where alpha says
// one half for a colour and zero for a palette code: the blending needs no more to know what
// half transparency and shadows do to it. A mesh, if it is to be blended, goes with all its dots to
// a second pair, which the picture is mixed with half and half; what is drawn over it removes it
// there. A code with bit 16 set has its colour in `color` too, smoothed from several texels.
#include "bind.glsl"
READ_WORDS(0, Sprites, sprites);
READ_WORDS(1, Memory, memory);
READ_WORDS(2, Lines, lines);
READ_WORDS(3, Palettes, palettes);
READ_WORDS(4, Images, images); // a mod's own (ADR 0403), RGBA
UNIFORMS(0) Place {
  vec2 scale; // target pixels a dot
  uint height, blend, polygons, sprites, side, width; // blend meshes; smoothing, 0 to 2;
                                                        // dots beside the frame buffer's own
} place;
layout(location = 0) in vec2 part;
layout(location = 1) flat in uint sprite;
layout(location = 0) out uint code;
layout(location = 1) out vec4 color;
layout(location = 2) out uint mesh_code;
layout(location = 3) out vec4 mesh_color;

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

const uint BITS[16] = uint[16](11u, 11u, 11u, 11u, 10u, 11u, 10u, 9u, 7u, 6u, 6u, 6u, 8u, 8u, 8u, 8u);
// The colour of a frame buffer code on this line, 0 to 248; false for one that stands for a shadow.
bool colored(uint value, uint line, out vec3 bright) {
  uint sp = lines.words[line * 184u + 13u];
  uint raw;
  if ((value & 0x8000u) != 0u && (sp & 32u) != 0u) {
    bright = vec3(uvec3(value, value >> 5, value >> 10) & 31u) * 8.0;
    return true;
  }
  uint mask = (1u << BITS[sp & 15u]) - 1u;
  if ((value & mask) == mask - 1u || value == 0x8000u)
    return false;
  raw = palettes.words[lines.words[line * 184u + 15u] * 2048u + (((value & mask) + lines.words[line * 184u + 14u]) & 2047u)];
  bright = vec3(uvec3(raw, raw >> 8, raw >> 16) & 255u);
  return true;
}

// An image of the mod where the sprite's texture was, mixed from the four dots around.
vec4 painted(vec2 along, uint at, ivec2 size) {
  vec2 place_of = along * vec2(size) - 0.5, share = fract(place_of);
  ivec2 first = ivec2(floor(place_of));
  vec4 sum = vec4(0.0);
  for (int i = 0; i < 4; ++i) {
    ivec2 q = ivec2(i & 1, i >> 1), t = clamp(first + q, ivec2(0), size - 1);
    vec4 c = unpackUnorm4x8(images.words[at + uint(t.y * size.x + t.x)]);
    float weight = (q.x == 1 ? share.x : 1.0 - share.x) * (q.y == 1 ? share.y : 1.0 - share.y);
    sum += vec4(c.rgb * c.a, c.a) * weight; // a hidden dot lends no colour
  }
  return sum;
}

void main() {
  vec2 step_of = fwidth(part * vec2(P(15u), P(16u)));
  uint mode = P(12u), pixel = P(13u), width = P(15u), height = P(16u), flags = P(17u);
  ivec2 dot_at = ivec2(floor(gl_FragCoord.xy / place.scale)) - ivec2(int(place.side), 0);
  ivec2 last = ivec2(int(P(20u)), int(P(21u)));
  ivec4 window = ivec4(int(P(22u)), int(P(23u)), int(P(24u)), int(P(25u)));
  if (place.side != 0u) { // what is cut at the edge of the picture goes on beside it
    int edge = int(place.width) - 1;
    if (last.x >= edge - 1)
      last.x = 4096;
    if (window.x <= 1)
      window.x = -4096;
    if (window.z >= edge - 1)
      window.z = 4096;
  }
  if (any(greaterThan(dot_at, last)))
    discard;
  bool inside = all(greaterThanEqual(dot_at, window.xy)) && all(lessThanEqual(dot_at, window.zw));
  if (((mode & 0x600u) == 0x400u && !inside) || ((mode & 0x600u) == 0x600u && inside))
    discard;
  bool mesh = (mode & 0x100u) != 0u && place.blend != 0u;
  if (!mesh && (mode & 0x100u) != 0u && ((dot_at.x ^ dot_at.y) & 1) != 0)
    discard;
  vec2 along = clamp(part, vec2(0.0), vec2(1.0));
  uint effect = mode & 7u;
  bool smoothed = false;
  vec3 bright = vec3(0.0);
  bool image = (flags & 128u) != 0u;
  if (image) {
    vec2 at = mix(along, 1.0 - along, vec2((flags & 2u) != 0u, (flags & 4u) != 0u));
    vec4 c = painted(at, P(26u), ivec2(int(P(27u) & 0xffffu), int(P(27u) >> 16)));
    if (c.a < 0.5)
      discard;
    // The game's code, for the priority it says, and the image's colour.
    uint format = mode >> 3 & 7u;
    if ((flags & 1u) != 0u)
      pixel = format >= 5u ? 0x8000u : format == 1u ? P(28u) >> 16 : P(18u) | 1u;
    smoothed = true;
    bright = c.rgb / c.a * 248.0;
  } else if ((flags & 1u) != 0u) {
    uint format = mode >> 3 & 7u;
    uvec2 at = min(uvec2(along * vec2(width, height)), uvec2(width, height) - 1u);
    if ((flags & 4u) != 0u)
      at.y = height - 1u - at.y;
    uint row = P(14u) + at.y * (width >> (format < 2u ? 1u : 0u) << (format == 5u ? 1u : 0u));
    // The chip reads a row from its left edge on the screen; the second end code ends it.
    uint x = (flags & 2u) != 0u ? width - 1u - at.x : at.x;
    pixel = texel(row, x, format, mode);
    uint level = (flags & 64u) != 0u ? place.polygons : place.sprites;
    if (level != 0u && pixel != END) {
      // The four texels around, each as much as it is near; a hidden one leaves its share out, and
      // the shape ends where less than half is left.
      vec2 place_of = along * vec2(width, height) - 0.5, share = fract(place_of);
      ivec2 first = ivec2(floor(place_of));
      if (level == 1u)
        share = clamp((share - 0.5) / max(step_of, vec2(1e-4)) + 0.5, vec2(0.0), vec2(1.0));
      uint line = uint(clamp(dot_at.y, 0, int(place.height) - 1)), best = HIDDEN;
      float sum = 0.0, most = 0.0;
      vec3 mixed = vec3(0.0);
      for (int i = 0; i < 4; ++i) {
        ivec2 q = ivec2(i & 1, i >> 1);
        float weight = (q.x == 1 ? share.x : 1.0 - share.x) * (q.y == 1 ? share.y : 1.0 - share.y);
        uvec2 t = uvec2(clamp(first + q, ivec2(0), ivec2(width, height) - 1));
        uint row_of = (flags & 4u) != 0u ? height - 1u - t.y : t.y;
        uint value = texel(P(14u) + row_of * (width >> (format < 2u ? 1u : 0u) << (format == 5u ? 1u : 0u)),
                           (flags & 2u) != 0u ? width - 1u - t.x : t.x, format, mode);
        vec3 c;
        if (weight <= 0.0 || value >= HIDDEN || !colored(value, line, c))
          continue;
        mixed += c * weight;
        sum += weight;
        if (weight > most) {
          most = weight;
          best = value;
        }
      }
      vec3 c;
      if (pixel >= HIDDEN || colored(pixel, line, c)) { // else a shadow: as it is
        if (sum < 0.5)
          discard;
        if (pixel >= HIDDEN)
          pixel = best;
        // What is computed on the bits of a palette code has no colour to smooth.
        smoothed = (pixel & 0x8000u) != 0u || (effect == 0u && (flags & 16u) == 0u);
        bright = mixed / sum;
      }
    }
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
  if (!smoothed)
    bright = vec3(uvec3(pixel, pixel >> 5, pixel >> 10) & 31u) * 8.0;
  if ((flags & 16u) != 0u) {
    vec3 corner[4];
    for (uint i = 0u; i < 4u; ++i) {
      uint shade = P(8u + i);
      corner[i] = vec3(uvec3(shade, shade >> 5, shade >> 10) & 31u) - 16.0;
    }
    vec3 shade = mix(mix(corner[0], corner[1], along.x), mix(corner[3], corner[2], along.x), along.y);
    bright = clamp(bright + shade * 8.0, 0.0, 248.0);
    if ((pixel & 0x8000u) == 0u && !image) { // a palette code is shaded as if it were a colour
      uvec3 bits = uvec3(clamp(vec3(uvec3(pixel, pixel >> 5, pixel >> 10) & 31u) + floor(shade), 0.0, 31.0));
      pixel = bits.r | bits.g << 5 | bits.b << 10;
    }
  }
  if (effect == 5u) {
    pixel = 0u;
    smoothed = false;
    bright = vec3(0.0);
  } else if (effect == 2u || effect == 6u) {
    bright *= 0.5;
    if ((pixel & 0x8000u) == 0u && !image)
      pixel = (pixel & 0x7bdeu) >> 1;
  }
  vec4 value = vec4(bright / 255.0, (pixel & 0x8000u) != 0u ? 0.5 : 0.0);
  code = mesh ? 0u : pixel | (smoothed ? 0x10000u : 0u);
  color = value;
  mesh_code = mesh ? pixel | (smoothed ? 0x10000u : 0u) : 0u;
  mesh_color = mesh || (effect & 3u) == 3u ? value : vec4(0.0);
}
