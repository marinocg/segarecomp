#version 450
// The VDP2 picture (ADR 0398): draw_line of video.c for one dot, in the same integers. On a grid
// finer than the console's, a dot lies `sub` of a console dot further right and down; layers are
// read there, and what a line's registers decide stays the line's.
#include "bind.glsl"
READ_IMAGE(0, r32ui, uimage2D, sprite_codes);
READ_IMAGE(1, rgba8, image2D, sprite_colors);
READ_IMAGE(2, r32ui, uimage2D, mesh_codes); // see sprite.frag
READ_IMAGE(3, rgba8, image2D, mesh_colors);
READ_WORDS(4, Lines, lines);
READ_WORDS(5, Surfaces, surfaces);
READ_WORDS(6, Palettes, palettes);
READ_WORDS(7, Memory, memory); // VRAM, then colour RAM, then the frame buffer
UNIFORMS(0) Place {
  uint width, height, target_width, target_height; // of the picture, in console dots and here
  uint own_sprites, smoothing, side, ends; // the sprites are in the images; 0 to 2; dots shown
                                         // beside the picture, left and right; and how many of
                                         // them the layers fill, the left ones in the high half
} place;
layout(location = 0) out vec4 result;

const uint LINE = 184u, SURFACE = 40u, CLEAR = 1u << 24, CRAM = 524288u, BUFFER = 528384u;
uint line_at;
ivec2 dot_at;
bool beyond; // past the end of the room the layers show (ADR 0434)
vec2 sub;
uint L(uint i) { return lines.words[line_at + i]; }
int LI(uint i) { return int(L(i)); }
// Both in console dots, the sides included.
vec2 shown_size() { return vec2(place.width + 2u * place.side, place.height); }
uint memory_byte(uint a) { return memory.words[a >> 2] >> (8u * (a & 3u)) & 255u; }
uint memory_word(uint a) { return memory_byte(a) << 8 | memory_byte(a + 1u); }
uint vr(uint a) { return memory_word(a & 0x7fffeu); }
int signbits(uint x, uint bits) {
  uint high = 1u << (bits - 1u);
  return int(x & (high - 1u)) - int(x & high);
}
int fixed_at(uint a, uint bits) { return signbits(vr(a) << 16 | vr(a + 2u), bits); }
uint expand(uint c) { return (c & 31u) << 3 | (c & 0x3e0u) << 6 | (c & 0x7c00u) << 9; }
uint color_of(uint index) { return palettes.words[L(15u) * 2048u + (index & 2047u)] & 0xffffffu; }

bool shows(uint w, int x, bool sprite) {
  if (L(w + 1u) != 0u)
    return true;
  uint control = L(w);
  int seen = -1;
  if (place.side != 0u) // beside the picture as just inside it: the very edge often shows what a title hid
    x = clamp(x, 1, int(place.width) - 2);
  for (uint i = 0u; i < 3u; ++i) {
    uint field = control >> (2u * i) & 3u;
    if ((field & 2u) == 0u)
      continue;
    bool inside = i < 2u ? (L(w + 6u) >> i & 1u) != 0u && x >= LI(w + 2u + i) && x <= LI(w + 4u + i) : sprite;
    bool pass = inside == ((field & 1u) != 0u);
    seen = seen < 0 ? int(pass) : (control & 128u) != 0u ? int(seen != 0 || pass) : int(seen != 0 && pass);
  }
  return seen != 0;
}

uint surface_at;
uint S(uint i) { return surfaces.words[surface_at + i]; }

// pixel_of: the colour at a place of a layer, CLEAR where it shows nothing.
uint pixel_of(uint x, uint y, inout uint priority) {
  uint fmt = S(0u), addr, pixel, pal, special;
  if (S(1u) != 0u) {
    if (S(16u) >= 2u && (x >= S(17u) || y >= S(18u)))
      return CLEAR;
    addr = S(4u);
    pixel = (y & (S(3u) - 1u)) * S(2u) + (x & (S(2u) - 1u));
    pal = S(5u);
    special = S(6u);
  } else {
    uint shift = S(7u), size = 1u << shift;
    bool beyond = S(16u) != 0u && (x >= S(17u) || y >= S(18u));
    if (beyond && S(16u) >= 2u)
      return CLEAR;
    uint px = x / 512u, py = y / 512u, wide = S(9u), tall = S(10u), planes = S(11u);
    uint map = (py / tall % planes) * planes + px / wide % planes;
    uint page = S(24u + map) + py % tall * wide + px % wide, side = 512u >> shift;
    uint name = (page * side * side + (y % 512u >> shift) * side + (x % 512u >> shift)) * S(8u);
    if (!beyond && (S(14u) >> (name >> 17 & 3u) & 1u) == 0u)
      return CLEAR;
    uint data = beyond ? S(19u) : vr(name), tile, flip, ctl = S(20u);
    if (S(8u) == 4u && !beyond) {
      tile = vr(name + 2u) & 32767u;
      flip = data >> 14;
      pal = (data & 127u) * 16u;
      special = data >> 13 & 1u;
    } else {
      bool extended = (ctl & 16384u) != 0u;
      flip = extended ? 0u : data >> 10 & 3u;
      tile = data & (extended ? 4095u : 1023u);
      if (size == 16u)
        tile = tile * 4u + (ctl & 3u) + ((ctl & (extended ? 16u : 28u)) << 10);
      else
        tile |= (ctl & (extended ? 28u : 31u)) << 10;
      pal = fmt != 0u ? (data >> 12) * 256u : (data >> 12 | (ctl >> 1 & 112u)) * 16u;
      special = ctl >> 9 & 1u;
    }
    if ((flip & 1u) != 0u)
      x ^= size - 1u;
    if ((flip & 2u) != 0u)
      y ^= size - 1u;
    pixel = (((y & (size - 1u)) >> 3) * (size >> 3) + ((x & (size - 1u)) >> 3)) * 64u + (y & 7u) * 8u + (x & 7u);
    addr = tile * 32u;
  }
  if (S(21u) != 0u)
    priority = (priority & 6u) | special;
  uint data;
  if (fmt == 0u) {
    addr += pixel / 2u;
    data = memory_byte(addr & 0x7ffffu) >> ((pixel & 1u) != 0u ? 0u : 4u) & 15u;
  } else if (fmt == 1u) {
    addr += pixel;
    data = memory_byte(addr & 0x7ffffu);
  } else {
    addr += pixel * (fmt == 4u ? 4u : 2u);
    data = vr(addr);
  }
  if ((S(15u) >> (addr >> 17 & 3u) & 1u) == 0u)
    return CLEAR;
  if (fmt == 2u)
    data &= 2047u;
  if (S(12u) == 0u && (fmt >= 3u ? (data & 32768u) == 0u : data == 0u))
    return CLEAR;
  if (fmt == 4u) {
    uint low = vr(addr + 2u);
    return low | (data & 255u) << 16;
  }
  if (fmt == 3u)
    return expand(data);
  return color_of(S(13u) + (fmt == 2u ? 0u : pal) + data);
}

// The high half of a signed 32 by 32 bit product, down 16.
int product16(int a, int b) {
  int high, low;
  imulExtended(a, b, high, low);
  return high << 16 | int(uint(low) >> 16);
}
uint coefficient(uint t, uint x) {
  bool inside = L(22u) != 0u;
  uint ctl = L(t + 10u), longer = (ctl >> 1 & 1u) ^ 1u, limit = inside ? 0x3ffu : 0x3ffffu;
  uint a = ((L(t + 8u) + x * L(t + 9u)) >> 10 << longer) & limit;
  if (!inside && (L(t + 11u) >> (a >> 16) & 1u) == 0u)
    a = (L(t + 8u) >> 10 << longer) & 0x3ffffu;
  uint high = inside ? memory_word(CRAM + 2048u + 2u * a) : vr(2u * a);
  if (longer == 0u)
    return (uint(signbits(high, 15u) * 64) & 0xffffffu) | (high & 0x8000u) << 16;
  return high << 16 | (inside ? memory_word(CRAM + 2048u + 2u * ((a + 1u) & 0x3ffu)) : vr(2u * a + 2u));
}
// Where a dot of a line lies in a rotating layer, in 1/1024. False if the coefficient hides it.
vec2 turn_step; // of a dot along the line, in the layer's dots
bool turned(uint t, uint x, float part, out ivec2 at) {
  int k[2] = int[2](LI(t + 6u), LI(t + 7u));
  int origin = LI(t + 4u);
  uint ctl = L(t + 10u);
  if ((ctl & 1u) != 0u) {
    uint factor = coefficient(t, x);
    if (factor >> 31 != 0u)
      return false;
    int k_of = signbits(factor, 24u);
    uint use = ctl >> 2 & 3u;
    if (use == 3u)
      origin = k_of * 4;
    else {
      if (use != 2u)
        k[0] = k_of;
      if (use != 1u)
        k[1] = k_of;
    }
  }
  for (uint i = 0u; i < 2u; ++i) {
    int step_of = LI(t + 2u + i), along = LI(t + i) + int(x) * step_of + int(floor(part * float(step_of)));
    at[i] = (i == 0u ? origin : LI(t + 5u)) + product16(k[i], along);
    turn_step[i] = float(k[i]) / 65536.0 * float(step_of) / 1024.0;
  }
  return true;
}

// The colour at a place in units of 1 / `unit` of a layer's dot, `step_of` dots from the next pixel's.
uint sampled(uvec2 at, uint unit, vec2 step_of, inout uint priority) {
  if (place.smoothing == 0u)
    return pixel_of(at.x / unit, at.y / unit, priority);
  vec2 half_way = step_of * 0.5;
  at += uvec2(ivec2(vec2(float(unit)) * (min(half_way, vec2(8.0)) - 0.5)));
  vec2 share = vec2(at % unit) / float(unit);
  if (place.smoothing == 1u)
    share = clamp((share - 0.5) / max(step_of, vec2(1e-4)) + 0.5, vec2(0.0), vec2(1.0));
  uint kept = priority;
  float sum = 0.0, most = 0.0;
  vec3 mixed = vec3(0.0);
  for (uint i = 0u; i < 4u; ++i) {
    uvec2 q = uvec2(i & 1u, i >> 1);
    float weight = (q.x == 1u ? share.x : 1.0 - share.x) * (q.y == 1u ? share.y : 1.0 - share.y);
    if (weight <= 0.0)
      continue;
    uint p = kept, c = pixel_of(at.x / unit + q.x, at.y / unit + q.y, p);
    if (c == CLEAR)
      continue;
    mixed += vec3(uvec3(c, c >> 8, c >> 16) & 255u) * weight;
    sum += weight;
    if (weight > most) {
      most = weight;
      priority = p;
    }
  }
  if (sum < 0.5)
    return CLEAR;
  uvec3 c = uvec3(mixed / sum + 0.5);
  return c.r | c.g << 8 | c.b << 16;
}
uint blend_of(uint a, uint b, float part) {
  uvec3 c = uvec3(mix(vec3(uvec3(a, a >> 8, a >> 16) & 255u), vec3(uvec3(b, b >> 8, b >> 16) & 255u), part) + 0.5);
  return c.r | c.g << 8 | c.b << 16;
}

// Vertical cell scroll: one table entry a column of eight dots.
uint column(uint l, uint x) {
  uint at = uint(clamp(int(x), 0, int(place.width) - 1)) / 8u;
  return L(l + 12u) == 0u ? 0u : uint(fixed_at(L(l + 12u) - 1u + 4u * at * (1u + L(l + 13u)), 27u));
}
// A layer whose dots lie side by side on the screen only: smoothed between the console's dots,
// `off` from the middle of this one.
uint screened(uint l, vec2 off, vec2 fine_step, inout uint priority) {
  vec2 share = abs(off);
  if (place.smoothing == 1u)
    share = clamp(0.5 - (0.5 - share) / fine_step, vec2(0.0), vec2(0.5));
  ivec2 way = ivec2(off.x < 0.0 ? -1 : 1, off.y < 0.0 ? -1 : 1);
  uint kept = line_at, wanted = priority;
  float sum = 0.0;
  vec3 mixed = vec3(0.0);
  for (int i = 0; i < 4; ++i) {
    ivec2 q = dot_at + ivec2(i & 1, i >> 1) * way;
    float weight = ((i & 1) != 0 ? share.x : 1.0 - share.x) * (i > 1 ? share.y : 1.0 - share.y);
    if (weight <= 0.0)
      continue;
    q = clamp(q, ivec2(-int(place.side), 0), ivec2(int(place.width + place.side), int(place.height)) - 1);
    line_at = uint(q.y) * LINE;
    uint p = wanted, c = CLEAR;
    if (L(l) != 0u && L(l + 6u) == 0u) {
      surface_at = L(l + 4u) * SURFACE;
      c = pixel_of((L(l + 8u) + uint(q.x) * L(l + 10u)) >> 16, (L(l + 9u) + column(l, uint(q.x))) >> 16, p);
    }
    line_at = kept;
    if (i == 0)
      priority = p;
    if (c == CLEAR)
      continue;
    mixed += vec3(uvec3(c, c >> 8, c >> 16) & 255u) * weight;
    sum += weight;
  }
  if (sum < 0.5)
    return CLEAR;
  uvec3 c = uvec3(mixed / sum + 0.5);
  return c.r | c.g << 8 | c.b << 16;
}

uint layer_color(uint n, bool sprite, out uint priority) {
  uint l = 64u + 24u * n;
  priority = L(l + 1u);
  if (beyond || L(l) == 0u || !shows(l + 16u, dot_at.x, sprite))
    return CLEAR;
  uint blocks = L(l + 7u), x = uint(dot_at.x);
  vec2 part = sub;
  if (blocks != 0u) {
    x -= uint((int(x) % int(blocks) + int(blocks)) % int(blocks));
    part = vec2(0.0);
  }
  if (L(l + 6u) != 0u) {
    uint mode = L(21u), param = n == 0u ? 1u : mode == 3u ? uint(!shows(32u, dot_at.x, false)) : mode & 1u;
    ivec2 at;
    if (!turned(40u + 12u * param, x, part.x, at)) {
      if (n != 4u || mode != 2u || !turned(52u, x, part.x, at))
        return CLEAR;
      param = 1u;
    }
    if (part.y > 0.0 && uint(dot_at.y) + 1u < place.height) { // between this line and the next
      uint here = line_at;
      line_at += LINE;
      ivec2 below;
      bool same = L(l) != 0u && L(l + 6u) != 0u && turned(40u + 12u * param, x, part.x, below);
      line_at = here;
      ivec2 far = abs(below - at);
      if (same && max(far.x, far.y) < 64 * 1024) // else a horizon or another picture begins
        at += ivec2(floor(vec2(below - at) * part.y));
    }
    surface_at = L(l + 4u + param) * SURFACE;
    if (blocks != 0u)
      return pixel_of(uint(at.x) >> 10, uint(at.y) >> 10, priority);
    float span = length(turn_step) * shown_size().x / float(place.target_width);
    // Beyond the last whole number the division would not wrap as the shift does: it need not.
    return sampled(uvec2(at), 1024u, vec2(span), priority);
  }
  uint sx = L(l + 8u), sy = L(l + 9u), dx = L(l + 10u), dy = L(l + 11u);
  // Rows that do not follow each other, as those of a film packed into a bitmap, have nothing
  // between them.
  bool packed = L(l + 12u) != 0u;
  if (part.y > 0.0 || place.smoothing != 0u)
    for (int way = place.smoothing != 0u ? -1 : 1; way < 2; way += 2) {
      int other = dot_at.y + way;
      if (other < 0 || other >= int(place.height))
        continue;
      uint there = l + uint(way) * LINE;
      ivec2 far = abs(ivec2(int(L(there + 8u) - sx), int(L(there + 9u) - sy) - way * int(dy)));
      if (max(far.x, far.y) > 8 * 65536) {
        packed = true;
        if (way > 0)
          part.y = 0.0;
      }
    }
  vec2 fine_step = shown_size() / vec2(place.target_width, place.target_height);
  if (blocks == 0u && place.smoothing != 0u && packed)
    return screened(l, sub + fine_step * 0.5 - 0.5, fine_step, priority);
  surface_at = L(l + 4u) * SURFACE;
  uvec2 at = uvec2(sx + x * dx + uint(int(floor(part.x * float(int(dx))))),
                   sy + uint(int(floor(part.y * float(int(dy))))) + column(l, x));
  if (blocks != 0u)
    return pixel_of(at.x >> 16, at.y >> 16, priority);
  return sampled(at, 65536u, abs(vec2(int(dx), int(dy))) / 65536.0 * fine_step, priority);
}

// `rank`: the priority, and which comes first where that is equal.
struct Dot { uint color, rank, layer, ratio; bool mixes, direct; };
Dot dots[4];
void pile(Dot d) {
  int at = 0;
  while (at < 4 && dots[at].rank > d.rank)
    ++at;
  if (at == 4)
    return;
  for (int i = 3; i > at; --i)
    dots[i] = dots[i - 1];
  dots[at] = d;
}
uint halfway(uint a, uint b) { return (a & b) + (((a ^ b) & 0xfefefeu) >> 1); }
uint add_bytes(uint a, uint b) {
  uint result = 0u;
  for (uint i = 0u; i < 24u; i += 8u)
    result |= min((a >> i & 255u) + (b >> i & 255u), 255u) << i;
  return result;
}
uint shifted(uint color, uint layer) {
  if ((L(7u) >> layer & 1u) == 0u)
    return color;
  uint set_of = L(7u) >> (8u + layer) & 1u;
  color = add_bytes(color, L(8u + set_of));
  return add_bytes(color ^ 0xffffffu, L(10u + set_of)) ^ 0xffffffu;
}
// The line colour, which the coefficients of a rotation may choose dot by dot.
uint line_color() {
  uint haze = L(23u), mode = haze >> 1 & 3u;
  uint turn = 40u + (mode == 3u ? 12u * uint(!shows(32u, dot_at.x, false)) : 12u * (mode & 1u));
  if (haze == 0u || (L(turn + 10u) & 16u) == 0u)
    return L(2u);
  return color_of((haze & 0x780u) | (coefficient(turn, uint(dot_at.x)) >> 24 & 127u)) & 0xffffffu;
}
uint mix_dots() {
  uint top = dots[0].color, control = L(5u);
  if (dots[0].mixes) {
    bool small = L(19u) != 0u, extended = L(20u) != 0u;
    bool takes = dots[1].layer != 5u && (control >> dots[1].layer & 1u) != 0u;
    uint second = dots[1].color, ratio = dots[1].ratio;
    if ((L(6u) >> dots[0].layer & 1u) != 0u) {
      ratio = L(3u);
      second = line_color();
      if (extended && (control & 32u) != 0u) {
        uint third = dots[1].color;
        if (small) {
          if (takes)
            third = third >> 1 & 0x7f7f7fu;
          second = halfway(second, third);
        } else if (dots[1].direct) {
          if (takes && dots[2].direct)
            third = halfway(third, dots[2].color);
          second = halfway(second, third);
        }
      }
    } else if (extended && takes && (small || dots[2].direct))
      second = halfway(second, dots[2].color);
    uint mine = 31u - ((control & 0x200u) != 0u ? ratio : dots[0].ratio), result = 0u;
    for (uint b = 0u; b < 24u; b += 8u) {
      uint a = top >> b & 255u, c = second >> b & 255u;
      uint sum = (control & 0x100u) != 0u ? a + c : (a * mine + c * (32u - mine)) >> 5;
      result |= min(sum, 255u) << b;
    }
    top = result;
  }
  return shifted(top, dots[0].layer);
}

const uint BITS[16] = uint[16](11u, 11u, 11u, 11u, 10u, 11u, 10u, 9u, 7u, 6u, 6u, 6u, 8u, 8u, 8u, 8u);
const uint SHIFT[16] = uint[16](14u, 13u, 14u, 13u, 13u, 12u, 12u, 12u, 7u, 7u, 6u, 8u, 7u, 7u, 6u, 8u);
const uint MASKS[8] = uint[8](0u, 1u, 0u, 3u, 0u, 1u, 0u, 3u);

uint composed(uint pixel, uint own_color) {
  uint sp = L(13u), type = sp & 15u;
  bool resolved = (pixel & 0x10000u) != 0u;
  pixel &= 0xffffu;
  bool window = (sp & 16u) != 0u && type >= 2u && type < 8u && (pixel & 0x8000u) != 0u;
  for (int i = 0; i < 4; ++i)
    dots[i] = Dot(0u, 0u, 5u, 0u, false, false);
  dots[0] = Dot(beyond ? 0u : L(1u), 0u, 5u, L(4u), false, true);
  uint casts = 0u; // the priority of a sprite that is only a shadow
  bool dark = false, any = false;
  if (pixel != 0u && !window && shows(24u, dot_at.x, false)) {
    uint mask = (1u << BITS[type]) - 1u, end = type < 2u ? 16u : type < 8u ? 15u : 8u;
    uint id = pixel >> SHIFT[type] & ((1u << (end - SHIFT[type])) - 1u);
    uint calc = pixel >> (type >= 12u ? 6u : BITS[type]) & 7u;
    calc &= type < 8u ? (1u << (SHIFT[type] - BITS[type])) - 1u : MASKS[type - 8u];
    bool normal = (pixel & mask) == mask - 1u, msb = type >= 2u && type < 8u && (pixel & 0x8000u) != 0u;
    bool own = (sp & 32u) != 0u && (pixel & 0x8000u) != 0u;
    if (own)
      id = calc = 0u;
    uint p = L(16u) >> (4u * (id & 7u)) & 7u;
    if (!own && (normal || (msb && pixel == 0x8000u))) {
      casts = p;
      any = normal || (L(12u) & 256u) != 0u;
    } else if (p != 0u) {
      uint raw = own ? 0x80000000u | own_color : palettes.words[L(15u) * 2048u + (((pixel & mask) + L(14u)) & 2047u)];
      uint threshold = sp >> 8 & 7u, condition = sp >> 12 & 3u;
      bool mixes = (L(5u) & 64u) != 0u && (condition == 0u ? p <= threshold : condition == 1u ? p == threshold :
                                           condition == 2u ? p >= threshold : raw >> 31 != 0u);
      dark = !own && msb;
      pile(Dot(resolved ? own_color : raw & 0xffffffu, p * 8u + 7u, 6u, L(17u + (calc >> 2)) >> (8u * (calc & 3u)) & 31u, mixes, own));
    }
  }
  // From the front. What lies behind matters only to a dot that is mixed with it.
  const uint order[5] = uint[5](3u, 2u, 1u, 0u, 4u);
  uint highest[5];
  for (uint i = 0u; i < 5u; ++i) {
    uint l = 64u + 24u * order[i];
    highest[i] = L(l) != 0u ? (L(l + 1u) | 1u) * 8u + i + 1u : 0u;
  }
  for (uint round = 0u; round < 5u; ++round) {
    uint i = 0u;
    for (uint k = 1u; k < 5u; ++k)
      if (highest[k] > highest[i])
        i = k;
    if (highest[i] == 0u || (dots[0].rank > highest[i] && !dots[0].mixes))
      break;
    highest[i] = 0u;
    uint n = order[i], l = 64u + 24u * n, priority;
    uint c = layer_color(n, window, priority);
    if (c != CLEAR && priority != 0u)
      pile(Dot(c, priority * 8u + i, n, L(l + 2u), (L(5u) >> n & 1u) != 0u, L(l + 3u) != 0u));
  }
  bool shadow = casts != 0u ? any && casts >= dots[0].rank >> 3 && (L(12u) >> dots[0].layer & 1u) != 0u
                            : dark && dots[0].layer == 6u;
  uint color = mix_dots();
  if (shadow)
    color = color >> 1 & 0x7f7f7fu;
  return color;
}

void main() {
  uvec2 fine = uvec2(gl_FragCoord.xy), size = uvec2(place.target_width, place.target_height);
  uvec2 along = fine * uvec2(shown_size());
  dot_at = ivec2(along / size) - ivec2(int(place.side), 0);
  beyond = dot_at.x < -int(place.ends >> 16) || dot_at.x >= int(place.width + (place.ends & 65535u));
  sub = vec2(along % size) / vec2(size);
  line_at = uint(dot_at.y) * LINE;
  uint color = 0u;
  if (L(0u) != 0u) {
    uint pixel, own_color = 0u;
    if (place.own_sprites != 0u) {
      pixel = imageLoad(sprite_codes, ivec2(fine)).r;
      vec4 c = imageLoad(sprite_colors, ivec2(fine));
      own_color = packUnorm4x8(vec4(c.rgb, 0.0));
    } else {
      uint wide = place.width > 352u ? 1u : 0u;
      pixel = memory_word(BUFFER + 2u * ((uint(dot_at.y) & 255u) * 512u + (uint(dot_at.x) >> wide)));
      own_color = expand(pixel);
    }
    color = composed(pixel, own_color);
    if (place.own_sprites != 0u) { // half of the picture as if the mesh were solid
      uint over = imageLoad(mesh_codes, ivec2(fine)).r;
      if (over != 0u) {
        vec4 c = imageLoad(mesh_colors, ivec2(fine));
        color = blend_of(color, composed(over, packUnorm4x8(vec4(c.rgb, 0.0))), 0.5);
      }
    }
  }
  // Five-bit channels end at 248, which is full brightness here.
  uvec3 bright = uvec3(color, color >> 8, color >> 16) & 255u;
  result = vec4(vec3(min(bright * 255u / 248u, uvec3(255u))) / 255.0, 1.0);
}
