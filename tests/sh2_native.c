#include "native.h"
#include "sh2_oracle.c"
#include <assert.h>

typedef struct {
  uint32_t address, value;
  uint16_t visible;
  int fault;
  unsigned guards, accesses;
} memory;
static sh2_stop bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  memory *mem = ctx;
  if (mem->fault)
    return SH2_BUS_ERROR;
  ++mem->accesses;
  assert(width == 4 || width == 2 || width == 1);
  mem->address = address;
  if (write)
    mem->value = *value;
  else
    *value = mem->value;
  return SH2_OK;
}
static int matches(void *ctx, uint32_t id, uint32_t pc, uint16_t expected) {
  memory *mem = ctx;
  assert(id == 2 && (pc == 0x06000000u || pc == 0x06000010u || pc == 0x06020100u));
  ++mem->guards;
  return mem->visible == expected;
}
static void program(void) {
  memory mem = {0};
  sh2_state s = {0};
  const uint32_t base = 0x06000000u;
  s.pc = base;
  s.image = 1;
  s.bus = bus;
  s.ctx = &mem;
  s.r[3] = 0x100;
  s.r[4] = 0x200;
  assert(sh2_run(&s, 0) == SH2_BUDGET && s.pc == base);
  assert(sh2_run(&s, 6) == SH2_BUDGET);
  assert(mem.address == 0x100 && mem.value == 0xfffffffeu && s.sr == 1);
  assert(s.pending && s.target == base + 16 && s.pc == base + 12 && s.pr == base + 14 &&
         s.cycles == 7);
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == UINT32_MAX && !s.pending && s.pc == base + 16);
  assert(sh2_run(&s, 4) == SH2_BUDGET && s.pending && s.target == 0x200 && s.r[2] == 2);
  assert(sh2_run(&s, 2) == SH2_MISSING && s.pc == 0x200 && s.r[2] == 5 && !s.pending);
  printf("%u %u %u %u %u %u\n", s.pc, s.pr, s.sr, s.r[1], s.r[2], (unsigned)s.cycles);

  for (unsigned i = 0; i < 16; ++i)
    printf("%u ", s.r[i]);
  printf("%u %u %u %u %u %d\n", s.gbr, s.vbr, s.mach, s.macl, s.target, s.pending);
  s.image = 2;
  s.pc = base;
  assert(sh2_run(&s, 1) == SH2_CHANGED);
  s.matches = matches;
  mem.visible = 0xe108;
  assert(sh2_run(&s, 1) == SH2_CHANGED && s.r[1] == UINT32_MAX && s.pc == base);
  mem.visible = 0xe107;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == 7);
  s.pc++;
  assert(sh2_run(&s, 1) == SH2_ALIGNMENT);
  s.pc--;
  s.image = 5;
  assert(sh2_run(&s, 1) == SH2_MISSING);
}
static void image_handoff(void) {
  const uint32_t jump = 0x0600000eu, target = 0x06020100u;
  memory mem = {0};
  mem.visible = 0xe107;
  sh2_state s = {0};
  s.image = 1;
  s.pc = jump;
  s.r[4] = target;
  s.ctx = &mem;
  s.matches = matches;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending && s.target == target);
  const uint64_t before = s.cycles;

  // Image 2 has a valid MOV at this exact PC. Reject it before even calling its guard.
  s.image = 2;
  assert(sh2_run(&s, 1) == SH2_SLOT_MISMATCH && !mem.guards);
  assert(s.pc == jump + 2 && s.pending && s.target == target && s.cycles == before);
  assert(s.r[1] == 0 && s.r[2] == 0);
  s.image = 1;
  s.pc = jump + 6;
  assert(sh2_run(&s, 1) == SH2_SLOT_MISMATCH && s.pending && s.cycles == before);
  s.pc = jump + 2;
  s.r[4] = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.pending && s.pc == target && s.r[2] == 3);
  assert(sh2_run(&s, 1) == SH2_MISSING && s.pc == target);

  // Only the selector changes. The indirect target remains the one captured by JMP.
  s.image = 2;
  mem.visible = 0xe108;
  assert(sh2_run(&s, 1) == SH2_CHANGED && s.pc == target && s.r[1] == 0);
  assert(s.cycles == before + 1 && mem.guards == 1);
  mem.visible = 0xe107;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pc == target + 2 && s.r[1] == 7);
  assert(s.cycles == before + 2 && mem.guards == 2);
}
static void addressing(void) {
  sh2_state s = {0};
  memory mem = {0};
  s.image = 5;
  s.bus = bus;
  s.ctx = &mem;
  s.pc = 0x2000;
  s.r[15] = 0x100;
  mem.fault = 1;
  assert(sh2_run(&s, 2) == SH2_BUS_ERROR && s.pending && s.pc == 0x2002);
  assert(s.r[15] == 0x100 && s.cycles == 2 && !mem.accesses);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.pending && s.pc == 0x2004);
  assert(mem.address == 0xfc && mem.value == 0x100 && s.r[15] == 0xfc && mem.accesses == 1);
  mem.fault = 1;
  assert(sh2_run(&s, 1) == SH2_BUS_ERROR && s.r[15] == 0xfc && s.r[0] == 0);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x100 && s.r[15] == 0x100);
  assert(mem.accesses == 2 && s.cycles == 4);
  s.r[3] = 1;
  s.gbr = 1;
  for (uint32_t pc = 0x2006; pc <= 0x200a; pc += 2) {
    s.pc = pc;
    assert(sh2_run(&s, 1) == SH2_ALIGNMENT && s.pc == pc);
    assert(mem.accesses == 2 && s.r[1] == 0 && s.r[0] == 0x100 && s.cycles == 4);
  }
  s.pc = 0x200c;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x2010);
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x240c);
  for (unsigned t = 0; t < 2; ++t) {
    s.pc = 0x2010;
    s.sr = t;
    assert(sh2_run(&s, 2) == SH2_BUDGET && !s.pending);
    assert(s.pc == (t ? 0x201cu : 0x2014u));
    assert(s.r[0] == (t ? 0x2020u : 0x2018u) && mem.accesses == 2);
  }
  s.pc = 0x2014;
  s.r[0] = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && mem.address == UINT32_MAX && mem.value == 0);
  mem.value = 0x80;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0xffffff80u);
}
static void slots(void) {
  memory mem = {0};
  sh2_state s = {0};
  s.image = 4;
  s.pc = 0x1000;
  s.ctx = &mem;
  s.bus = bus;
  mem.value = 0x8001;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.pc == 0x1006 && mem.address == 0x100a &&
         s.r[1] == 0xffff8001u);
  for (unsigned t = 0; t < 2; t++) {
    s.sr = t;
    s.pc = 0x1008;
    assert(sh2_run(&s, 2) == SH2_BUDGET && s.pc == (t ? 0x1014u : 0x100cu));
    assert(mem.address == (t ? 0x1014u : 0x100cu));
  }
  s.pc = 0x1010;
  assert(sh2_run(&s, 2) == SH2_ILLEGAL_SLOT && s.pc == 0x1012 && s.pending);
  s.pending = 0;
  s.pc = 0x1014;
  assert(sh2_run(&s, 2) == SH2_UNSUPPORTED_SLOT && s.pc == 0x1016);
  s.pending = 0;
  assert(sh2_run(&s, 1) == SH2_SLEEPING && s.sleeping);
  s.sleeping = 0;
  s.pc = 0x1018;
  mem.fault = 1;
  assert(sh2_run(&s, 2) == SH2_BUS_ERROR && s.pc == 0x101a && s.pending);
  const uint64_t before = s.cycles;
  mem.fault = 0;
  s.r[3] = 1;
  assert(sh2_run(&s, 1) == SH2_ALIGNMENT && s.cycles == before && s.pending);
  s.r[3] = 4;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.pending && s.pc == 0x101c);
  assert(sh2_run(&s, 1) == SH2_ILLEGAL);
  s.pc = 0x101e;
  assert(sh2_run(&s, 2) == SH2_MISSING_SLOT && s.pending);
  s.pending = 0;
  s.pc = 0x1000;
  s.cycles = UINT64_MAX;
  assert(sh2_run(&s, 1) == SH2_CYCLE_OVERFLOW && !s.pending);
}
// Fixed independent edge vectors. The oracle corpus supplies randomized coverage.
static void alu_edges(void) {
  sh2_state s = {0};
  s.image = 6;
  const uint32_t flags = 0x3f2u;
  const uint32_t edge[] = {0, 0x7fffffffu, 0x80000000u, UINT32_MAX};
  const uint32_t bits[] = {1, 0x8000, 0x10000, 0x80000000u};
  for (uint32_t t = 0; t < 2; t++) {
    for (unsigned a = 0; a < 4; a++) {
      for (unsigned b = 0; b < 4; b++) {
        const int64_t sum = (int64_t)edge[a] + edge[b] + t;
        const int64_t difference = (int64_t)edge[a] - edge[b] - t;
        s.pc = 0x3000;
        s.sr = flags | t;
        s.r[1] = edge[a];
        s.r[2] = edge[b];
        assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == (uint32_t)sum);
        assert(s.sr == (flags | (sum > UINT32_MAX)));
        s.sr = flags | t;
        s.r[1] = edge[a];
        assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == (uint32_t)difference);
        assert(s.sr == (flags | (difference < 0)));
      }
      s.pc = 0x3004;
      s.sr = flags | t;
      s.r[1] = bits[a];
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == (bits[a] * 2u + t));
      assert(s.sr == (flags | (a == 3)));
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == bits[a] && s.sr == (flags | t));
      assert(sh2_run(&s, 1) == SH2_BUDGET);
      assert(s.r[1] == (a == 3 ? 0xc0000000u : bits[a] / 2) && s.sr == (flags | (a == 0)));
      s.r[1] = 0;
      s.r[2] = UINT32_MAX ^ (0xffu << (8 * a));
      s.sr = flags | t;
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == (flags | 1u));
    }
  }
  s.pc = 0x300c;
  s.r[1] = 1;
  s.sr = flags;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == 0 && s.sr == (flags | 1u));
  s.r[0] = 0xffffff80u;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == (flags | 1u));
  s.r[2] = 0xaa55aa55u;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == 0xaa5555aau && s.sr == (flags | 1u));
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x80 && s.sr == (flags | 1u));
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x80 && s.sr == flags);
  s.r[0] = 0x100;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[0] == 0x100 && s.sr == (flags | 1u));
}
static sh2_stop update(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                       uint8_t *old) {
  memory *mem = ctx;
  assert(locked == (address == 0x123u));
  if (locked && mem->fault == 3)
    return SH2_UPDATE_UNAVAILABLE;
  if (mem->fault == 1)
    return SH2_BUS_ERROR;
  *old = (uint8_t)mem->value;
  if (mem->fault == 2)
    return SH2_BUS_ERROR;
  mem->address = address;
  mem->value = (*old & keep) ^ flip;
  mem->accesses += 2;
  return SH2_OK;
}

static void byte_operations(void) {
  memory mem = {0};
  sh2_state s = {0};
  s.image = 7;
  s.pc = 0x4000;
  s.ctx = &mem;
  s.bus = bus;
  s.r[3] = 0x123;
  s.sr = 0x3f2;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending && s.target == 0x4004);
  assert(sh2_run(&s, 1) == SH2_UPDATE_UNAVAILABLE && !mem.accesses);
  s.update_byte = update;
  for (int fault = 3; fault; --fault) {
    mem.fault = fault;
    assert(sh2_run(&s, 1) == (fault == 3 ? SH2_UPDATE_UNAVAILABLE : SH2_BUS_ERROR));
    assert(s.pending && s.pc == 0x4002 && s.cycles == 2 && s.sr == 0x3f2);
    assert(!mem.accesses && !mem.value);
  }
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.pending && s.pc == 0x4004);
  assert(mem.accesses == 2 && mem.value == 128 && s.sr == 0x3f3 && s.cycles == 6);
  assert(sh2_run(&s, 1) == SH2_BUDGET && mem.value == 128 && s.sr == 0x3f2);
  s.gbr = UINT32_MAX;
  s.r[0] = 4;
  mem.fault = 2;
  assert(sh2_run(&s, 1) == SH2_BUS_ERROR && mem.value == 128 && mem.accesses == 4);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && mem.address == 3 && mem.value == 127);
  assert(s.sr == 0x3f2 && mem.accesses == 6);
  s.update_byte = NULL;
  mem.fault = 1;
  assert(sh2_run(&s, 1) == SH2_BUS_ERROR && s.sr == 0x3f2 && s.pc == 0x4008);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == 0x3f3 && mem.value == 127 && mem.accesses == 7);
}

static void special_transfers(void) {
  memory mem = {0};
  sh2_state s = {0};
  s.image = 7;
  s.ctx = &mem;
  s.bus = bus;
  s.pr = 0xabcdef01;
  s.sr = 0x3f2;
  s.pc = 0x400a;
  for (unsigned i = 0; i < 4; ++i) {
    uint32_t sp = (i & 1u) ? 0xfffffffcu : 0;
    s.r[15] = sp + 1;
    assert(sh2_run(&s, 1) == SH2_ALIGNMENT && s.r[15] == sp + 1);
    s.r[15] = sp;
    mem.fault = 1;
    assert(sh2_run(&s, 1) == SH2_BUS_ERROR && s.r[15] == sp && mem.accesses == i);
    assert(s.pc == 0x400a + i * 2 && s.sr == (i < 2 ? 0x3f2u : 0x3f3u) && s.pr == 0xabcdef01);
    mem.fault = 0;
    if (i == 1)
      mem.value = UINT32_MAX;
    assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[15] == ((i & 1u) ? 0u : 0xfffffffcu));
    assert(mem.address == 0xfffffffcu && mem.accesses == i + 1);
    if (!(i & 1u))
      assert(mem.value == (i ? s.pr : s.sr));
  }
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.pr == 0x4016 && s.r[1] == s.pr);
  s.r[1] = 0x1234;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.pc == 0x4016 && s.pr == 0x1234);
  for (unsigned bit = 0; bit < 32; ++bit) {
    s.pc = 0x401a;
    s.r[1] = UINT32_C(1) << bit;
    s.sr = bit != 0;
    assert(sh2_run(&s, 1) == SH2_BUDGET);
    assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == (s.r[1] & 0x3f3u));
    assert(s.pc == (bit ? 0x4022u : 0x401eu));
  }
}
typedef struct {
  uint32_t first, second, a, b;
  unsigned width, fault, reads;
} pair_memory;

static sh2_stop paired(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                       uint32_t *b) {
  pair_memory *p = ctx;
  assert(first == p->first && second == p->second && width == p->width);
  if (p->fault == 3)
    return SH2_PAIR_UNAVAILABLE;
  if (p->fault == 1)
    return SH2_BUS_ERROR;
  *a = p->a;
  ++p->reads;
  if (p->fault == 2)
    return SH2_BUS_ERROR;
  *b = p->b;
  ++p->reads;
  return SH2_OK;
}

static void mac_faults(void) {
  for (unsigned w = 2; w <= 4; w += 2) {
    pair_memory p = {0x1000, 0x2000, UINT32_MAX, 3, w, 0, 0};
    sh2_state s = {0};
    s.image = 8;
    s.ctx = &p;
    s.pc = w == 2 ? 0x5000 : 0x5010;
    s.r[1] = p.first;
    s.r[2] = p.second;
    s.macl = 2;
    if (w == 4)
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending && s.target == 0x5014);
    assert(sh2_run(&s, 1) == SH2_PAIR_UNAVAILABLE);
    s.read_pair = paired;
    s.r[2]++;
    assert(sh2_run(&s, 1) == SH2_ALIGNMENT && p.reads == 0);
    s.r[2]--;
    for (p.fault = 3; p.fault; --p.fault) {
      assert(sh2_run(&s, 1) == (p.fault == 3 ? SH2_PAIR_UNAVAILABLE : SH2_BUS_ERROR));
      assert(p.reads == (p.fault == 3 ? 0u : 1u));
      assert(s.r[1] == p.first && s.r[2] == p.second && !s.mach && s.macl == 2);
      assert(s.pc == (w == 2 ? 0x5000u : 0x5012u) && s.pending == (w == 4));
      assert(s.cycles == (w == 2 ? 0u : 2u));
    }
    assert(sh2_run(&s, 1) == SH2_BUDGET && p.reads == 3 && !s.pending);
    assert(s.mach == UINT32_MAX && s.macl == UINT32_MAX && s.pc == (w == 2 ? 0x5002u : 0x5014u));
    assert(s.r[1] == p.first + w && s.r[2] == p.second + w);
    // Same register selects consecutive addresses across the wrap.
    s.pc = w == 2 ? 0x5004 : 0x5006;
    s.r[1] = p.first = 0u - w;
    p.second = 0;
    p.a = p.b = 1;
    assert(sh2_run(&s, 1) == SH2_BUDGET && !s.mach && !s.macl && s.r[1] == w);
  }
}

// The callback is a snapshot of ordinary RAM. These address observations
// describe the native ABI only. An order-sensitive device must refuse it.
static void accumulator_boundaries(void) {
  for (unsigned w = 2; w <= 4; w += 2) {
    for (unsigned sign = 0; sign < 2; ++sign) {
      pair_memory p = {0x400, 0x400 + w, sign ? UINT32_MAX : 1, 1, w, 0, 0};
      sh2_state s = {0};
      s.image = 8;
      s.pc = w == 2 ? 0x5004 : 0x5006;
      s.read_pair = paired;
      s.ctx = &p;
      s.r[1] = p.first;
      s.sr = 0x3f3;
      s.mach = sign ? 0xffff8000u : 0x7fffu;
      s.macl = sign ? 0 : UINT32_MAX;
      uint32_t high = s.mach, low = s.macl;
      if (w == 4) {
        s.mach ^= 0x80000000u;
        assert(sh2_run(&s, 1) == SH2_MAC_CONTEXT && !p.reads && !s.cycles);
        assert(s.mach == (high ^ 0x80000000u) && s.macl == low && s.r[1] == p.first);
        s.mach = high;
      }
      s.sr &= ~2u;
      for (p.fault = 1; p.fault <= 3; p.fault++) {
        p.reads = 0;
        assert(sh2_run(&s, 1) == (p.fault == 3 ? SH2_PAIR_UNAVAILABLE : SH2_BUS_ERROR));
        assert(p.reads == (unsigned)(p.fault == 2) && s.r[1] == p.first);
        assert(s.mach == high && s.macl == low && s.sr == 0x3f1 && !s.cycles);
      }
      p.fault = 0;
      assert(sh2_run(&s, 1) == SH2_BUDGET && p.reads == 2);
      assert(s.mach == (sign ? 0xffff7fffu : 0x8000u));
      assert(s.macl == (sign ? UINT32_MAX : 0) && s.sr == 0x3f1 && s.r[1] == p.second + w);
    }
  }
}

static void saturation(void) {
  // Manual signed limits. Reach each limit exactly, then push past it.
  for (unsigned w = 2; w <= 4; w += 2) {
    for (unsigned negative = 0; negative <= 1; ++negative) {
      uint32_t high = w == 2 ? 0xace01234u : (negative ? 0xffff8000u : 0x7fffu);
      uint32_t low = w == 2 ? (negative ? 0x80000000u : 0x7fffffffu) : (negative ? 0u : UINT32_MAX);
      pair_memory p = {0x1000, 0x2000, negative ? UINT32_MAX : 1u, 1, w, 0, 0};
      sh2_state s = {0};
      s.image = 8;
      s.ctx = &p;
      s.read_pair = paired;
      s.sr = 0x3f3;
      s.mach = high;
      s.macl = negative ? low + 1 : low - 1;
      for (unsigned step = 0; step < 2; ++step) {
        s.pc = w == 2 ? 0x5000 : 0x5002;
        s.r[1] = p.first;
        s.r[2] = p.second;
        assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == 0x3f3);
        assert(s.mach == high && s.macl == low);
      }
    }
  }
  pair_memory p = {0, 4, 1, 1, 4, 0, 0};
  sh2_state s = {0};
  s.image = 8;
  s.ctx = &p;
  s.read_pair = paired;
  s.sr = 2;
  s.pc = 0x5002;
  s.r[2] = 4;
  s.mach = 0x8000;
  assert(sh2_run(&s, 1) == SH2_MAC_CONTEXT && p.reads == 0 && !s.cycles);
  s.mach = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.mach && s.macl == 1);
}

static void division_init(void) {
  // DIV0S followed by DIV0U, including all four operand sign combinations.
  for (uint32_t q = 0; q < 2; ++q) {
    for (uint32_t m = 0; m < 2; ++m) {
      sh2_state s = {0};
      s.image = 8;
      s.pc = 0x5018;
      s.sr = 0x3f3;
      s.r[1] = q << 31;
      s.r[2] = m << 31;
      assert(sh2_run(&s, 1) == SH2_BUDGET);
      assert(s.sr == (0xf2u | (q << 8) | (m << 9) | (q != m)));
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.sr == 0xf2);
      assert(s.r[1] == (q << 31) && s.r[2] == (m << 31));
    }
  }
}

static void products(void) {
  sh2_state s = {0};
  s.image = 8;
  s.pc = 0x5008;
  s.sr = 0x3f3;
  s.mach = 42;
  s.r[1] = 0xaaaa8000;
  s.r[2] = 0x5555ffff;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.macl == 32768 && s.mach == 42);
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.macl == 0x7fff8000 && s.mach == 42);
  s.r[1] = 0x80000000;
  s.r[2] = UINT32_MAX;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.mach && s.macl == 0x80000000);
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.mach == 0x7fffffff && s.macl == 0x80000000);
  s.pc = 0x5014;
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.mach && !s.macl);
  assert(sh2_run(&s, 1) == SH2_BUDGET && !s.mach && s.macl == 0x80000000 && s.sr == 0x3f3);
}
static void relative_transfers(void) {
  memory mem = {0};
  sh2_state s = {0};
  s.image = 9;
  s.pc = 0x6000;
  s.r[1] = 0u - 0x6006u;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.target == 0xfffffffeu && s.pending);
  s.image = 2;
  assert(sh2_run(&s, 1) == SH2_SLOT_MISMATCH);
  s.image = 9;
  assert(sh2_run(&s, 2) == SH2_MISSING && s.pc == 0xfffffffeu && s.r[1] == 0u - 0x6005u);
  s.pc = 0x6000;
  s.r[1] = 0xfffffffdu;
  assert(sh2_run(&s, 3) == SH2_ALIGNMENT && s.pc == 0x6001);
  s.pc = 0x6004;
  s.r[1] = 0x06020100u - 0x6008u;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.pc == 0x06020100u);
  assert(s.r[2] == 0x6008 && s.pr == s.r[2]);
  s.ctx = &mem;
  s.matches = matches;
  s.image = 2;
  assert(sh2_run(&s, 1) == SH2_CHANGED);
  mem.visible = 0xe107;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == 7 && mem.guards == 2);
}

typedef struct {
  sh2_frame stack[4];
  unsigned depth, fault, attempts;
  uint32_t handler, reset_base;
} event_memory;

static sh2_stop stack_frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  event_memory *mem = ctx;
  ++mem->attempts;
  assert(mem->depth < 4);
  assert(f->sr_address == 0xffcu - 8u * mem->depth);
  if (mem->fault == 1)
    return SH2_BUS_ERROR;
  assert(f->pc_address == f->sr_address - 4u);
  if (mem->fault == 2)
    return SH2_BUS_ERROR;
  assert(!(f->vector_address & 3u));
  if (mem->fault == 3)
    return SH2_BUS_ERROR;
  mem->stack[mem->depth++] = *f;
  *handler = mem->handler;
  return SH2_OK;
}

static sh2_stop read_frame(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *pc,
                           uint32_t *sr_or_sp) {
  event_memory *mem = ctx;
  ++mem->attempts;
  assert(width == 4 && second == first + 4);
  if (first < 16) {
    assert(first == mem->reset_base);
    *pc = 0x600c;
    *sr_or_sp = 0x1000;
    return SH2_OK;
  }
  assert(mem->depth);
  const sh2_frame *f = &mem->stack[mem->depth - 1];
  assert(first == f->pc_address && second == f->sr_address);
  if (mem->fault == 2)
    return SH2_BUS_ERROR;
  *pc = f->pc;
  if (mem->fault)
    return SH2_BUS_ERROR;
  *sr_or_sp = f->sr;
  --mem->depth;
  return SH2_OK;
}

static sh2_state initial(event_memory *mem, uint32_t pc) {
  sh2_state s = {0};
  mem->handler = 0x6010;
  s.image = 9;
  s.pc = pc;
  s.r[15] = 0x1000;
  s.vbr = 0x8000;
  s.sr = 0x323;
  s.ctx = mem;
  s.frame = stack_frame;
  s.read_pair = read_frame;
  return s;
}

static void exceptions(void) {
  event_memory mem = {0};
  sh2_state s = initial(&mem, 0x6008);
  for (mem.fault = 1; mem.fault <= 3; mem.fault++) {
    assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && mem.depth == 0);
    assert(s.r[15] == 0x1000 && s.pc == 0x6008 && !s.cycles && s.sr == 0x323);
  }
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_EVENT && s.pc == 0x6010 && s.cycles == 8);
  assert(mem.stack[0].vector_address == 0x83fc && mem.stack[0].pc == 0x600a);
  assert(mem.stack[0].sr == 0x323 && s.r[15] == 0xff8);
  s.nmi = 1;
  mem.fault = 2;
  assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && s.nmi && mem.depth == 1);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_EVENT && s.sr == 0x3f3 && !s.nmi && s.r[15] == 0xff0);
  assert(mem.stack[1].vector_address == 0x802c && mem.stack[1].pc == 0x6010);
  mem.fault = 1;
  assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && s.r[15] == 0xff0 && !s.pending);
  mem.fault = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending && s.sr == 0x323 && s.r[15] == 0xff8);
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pc == 0x6010 && s.r[2] == 0x323);
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.pc == 0x600a && s.r[15] == 0x1000);
  assert(sh2_run(&s, 1) == SH2_SLEEPING && s.pc == 0x600c);
  assert(!mem.depth);
  s = initial(&mem, 0x6014);
  s.r[15]++;
  assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && !mem.depth);
  s.r[15]--;
  mem.handler = 0x7000;
  assert(sh2_run(&s, 1) == SH2_EVENT && mem.stack[0].pc == 0x6014);
  assert(mem.stack[0].vector_address == 0x8010 && sh2_run(&s, 1) == SH2_MISSING);
  assert(mem.depth == 1);
  for (unsigned t = 0; t <= 1; t++) {
    mem.depth = 0;
    s = initial(&mem, 0x6016);
    s.sr = t;
    if (t) {
      assert(sh2_run(&s, 2) == SH2_EVENT && !s.pending);
      assert(mem.stack[0].vector_address == 0x8018 && mem.stack[0].pc == 0x601eu);
    } else {
      assert(sh2_run(&s, 2) == SH2_UNSUPPORTED_SLOT && s.pending && !mem.depth);
    }
    mem.depth = 0;
    s = initial(&mem, 0x6020);
    s.sr = t;
    if (!t) {
      assert(sh2_run(&s, 2) == SH2_EVENT && mem.stack[0].vector_address == 0x8018);
      assert(mem.stack[0].pc == 0x6028u);
    } else {
      assert(sh2_run(&s, 2) == SH2_UNSUPPORTED_SLOT && s.pending && !mem.depth);
    }
  }
}

static sh2_stop completed_error(void *ctx, uint32_t address, unsigned width, int write,
                                uint32_t *value) {
  (void)ctx;
  assert(address == 0x400 && width == 4 && !write);
  *value = 7;
  return SH2_ADDRESS_ERROR;
}

// H §§4.5.3–4.5.4. Keep disputed untaken priority out of the accepted set.
static void conditional_events(void) {
  for (unsigned i = 0; i < 8; ++i) {
    for (unsigned t = 0; t < 2; ++t) {
      event_memory mem = {0};
      uint32_t pc = 0x6028 + 4 * i;
      sh2_state s = initial(&mem, pc);
      s.sr = t;
      s.bus = completed_error;
      s.r[3] = 0x400;
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending && s.target == pc + 4);
      assert(s.untaken == (int)((i & 1u) == t));
      s.image++;
      assert(sh2_run(&s, 1) == SH2_SLOT_MISMATCH);
      s.image--;
      s.deadline_enabled = 1;
      s.deadline = s.cycles;
      if (i < 4 && s.untaken) {
        assert(sh2_run(&s, 1) == SH2_UNSUPPORTED_SLOT && s.pending && !mem.depth);
      } else if (i >= 6) {
        s.deadline_enabled = 0;
        assert(sh2_run(&s, 1) == SH2_UNSUPPORTED_SLOT && !s.sleeping && s.pending);
      } else {
        assert(sh2_run(&s, 1) == SH2_DEADLINE && !mem.depth && s.pc == pc + 2 && !s.address_error);
        s.deadline_enabled = 0;
        if (i >= 4) {
          assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[1] == 7 && s.address_error);
          assert(!s.pending && s.pc == pc + 4);
        }
        assert(sh2_run(&s, 1) == SH2_EVENT && mem.depth == 1 && s.pc == 0x6010);
        assert(!s.pending && !s.untaken && !s.slot_image && !s.slot_pc && !s.target);
        const sh2_frame *f = &mem.stack[0];
        assert(f->pc == pc + 4 && f->pc != pc + 2 && f->sr == t);
        assert(f->vector_address == (i < 4 ? 0x8018u : 0x8024u));
      }
      if (s.pending) {
        s.deadline_enabled = 0;
        s.reset = SH2_POWER_ON;
        assert(sh2_run(&s, 1) == SH2_EVENT && !s.pending && !s.untaken);
        assert(!s.slot_image && !s.slot_pc && !s.target && s.pc == 0x600c);
      }
    }
  }
}

// An NMI arriving between issue and slot execution must not consume
// the request on refusal, or displace a taken slot exception.
static void slot_priority(void) {
  for (unsigned branch = 0; branch < 2; ++branch) {
    for (unsigned t = 0; t < 2; ++t) {
      event_memory mem = {0};
      uint32_t pc = 0x6028 + 4 * branch;
      sh2_state s = initial(&mem, pc);
      s.sr = t;
      assert(sh2_run(&s, 1) == SH2_BUDGET);
      s.nmi = 1;
      s.irq_level = 15;
      mem.fault = 2;
      int taken = branch != t;
      assert(sh2_run(&s, 1) == (taken ? SH2_FRAME_ERROR : SH2_UNSUPPORTED_SLOT));
      assert(!mem.depth && s.pending && s.nmi && s.pc == pc + 2 && s.target == pc + 4);
      assert(s.slot_pc == s.pc && s.slot_image == 9 && s.r[15] == 0x1000 && s.sr == t);
      if (!taken)
        continue;
      mem.fault = 0;
      assert(sh2_run(&s, 1) == SH2_EVENT && mem.depth == 1 && s.nmi && !s.pending);
      assert(mem.stack[0].vector_address == 0x8018 && mem.stack[0].pc == pc + 4);
      assert(sh2_run(&s, 1) == SH2_EVENT && mem.depth == 2 && !s.nmi);
      assert(mem.stack[1].vector_address == 0x802c && mem.stack[1].pc == 0x6010);
    }
  }
}

static void wake_retry(void) {
  event_memory mem = {0};
  sh2_state s = initial(&mem, 0x600a);
  s.irq_level = 2;
  s.irq_vector = 70;
  assert(sh2_run(&s, 1) == SH2_SLEEPING);
  s.nmi = 1;
  s.deadline_enabled = 1;
  s.deadline = s.cycles + 8;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && s.nmi && s.sleeping && !mem.depth);
  ++s.deadline;
  assert(sh2_run(&s, 1) == SH2_EVENT && !s.nmi && !s.sleeping && mem.depth == 1);
  assert(mem.stack[0].pc == 0x600c && mem.stack[0].vector_address == 0x802c);
  s.deadline_enabled = 0;
  for (mem.fault = 1; mem.fault <= 2; ++mem.fault) {
    assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && mem.depth == 1 && !s.pending);
    assert(s.r[15] == 0xff8 && s.pc == 0x6010 && s.cycles == 12 && s.sr == 0x3f3);
  }
  mem.fault = 0;
  assert(sh2_run(&s, 2) == SH2_BUDGET && !mem.depth && s.pc == 0x600c);
  assert(s.r[15] == 0x1000 && s.sr == 0x323 && s.irq_level == 2);
}
static void events(void) {
  for (unsigned manual = 0; manual < 2; ++manual) {
    event_memory mem = {0};
    sh2_state s = initial(&mem, 0x600a);
    assert(sh2_run(&s, 1) == SH2_SLEEPING);
    s.reset = manual ? SH2_MANUAL : SH2_POWER_ON;
    mem.reset_base = manual * 8;
    s.nmi = s.address_error = 1;
    assert(sh2_run(&s, 0) == SH2_BUDGET && s.sleeping);
    assert(sh2_run(&s, 1) == SH2_EVENT && !s.sleeping && !s.nmi && !s.address_error);
    assert(s.sr == 0xf0 && !s.vbr && s.pc == 0x600c && s.r[15] == 0x1000);
  }
  event_memory mem = {0};
  sh2_state s = initial(&mem, 0x600a);
  s.irq_level = 2;
  s.irq_vector = 70;
  assert(sh2_run(&s, 4) == SH2_SLEEPING && s.cycles == 3);
  assert(sh2_run(&s, 4) == SH2_SLEEPING && s.cycles == 3 && !mem.depth);
  s.irq_level = 3;
  assert(sh2_run(&s, 1) == SH2_EVENT && !s.sleeping && s.sr == 0x333);
  assert(mem.stack[0].pc == 0x600c && mem.stack[0].vector_address == 0x8118);
  s.irq_level = 0;
  assert(sh2_run(&s, 3) == SH2_BUDGET && s.r[3] == 1 && s.pc == 0x600e);
  s = initial(&mem, 0x6016);
  s.sr = 0;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.untaken);
  s.nmi = 1;
  assert(sh2_run(&s, 1) == SH2_UNSUPPORTED_SLOT && s.nmi && !mem.depth);
  s = initial(&mem, 0x6000);
  s.r[1] = 1;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending);
  s.nmi = 1;
  s.irq_level = 15;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.pc == 0x6005 && s.nmi);
  assert(sh2_run(&s, 1) == SH2_EVENT && mem.stack[0].vector_address == 0x8024);
  assert(mem.stack[0].pc == 0x6005 && s.nmi);
  assert(sh2_run(&s, 1) == SH2_EVENT && mem.stack[1].vector_address == 0x802c);
  mem.depth = 0;
  s = initial(&mem, 0x1018);
  s.image = 4;
  s.bus = completed_error;
  s.r[3] = 0x400;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.address_error && s.r[1] == 7);
  assert(sh2_run(&s, 1) == SH2_EVENT && !s.address_error);
  assert(mem.stack[0].pc == 0x101c && mem.stack[0].vector_address == 0x8024);
  for (unsigned split = 0; split < 2; split++) {
    mem.depth = 0;
    s = initial(&mem, 0x601a);
    s.irq_level = 16;
    assert(sh2_run(&s, 1) == SH2_BAD_INPUT && !mem.depth);
    s.irq_level = 2;
    s.irq_vector = 67;
    if (split) {
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.inhibit && !s.sr);
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.r[3] == 1);
    }
    assert(sh2_run(&s, split ? 1 : 3) == SH2_EVENT && s.cycles == 11);
    assert(s.r[3] == 1 && s.pc == 0x6010 && s.sr == 0x20 && s.r[15] == 0xff8);
    assert(mem.stack[0].pc == 0x601e && mem.stack[0].sr == 0 &&
           mem.stack[0].vector_address == 0x810c);
  }
  s = initial(&mem, 0x600a);
  mem.depth = 0;
  assert(sh2_run(&s, 1) == SH2_SLEEPING);
  s.nmi = 1;
  assert(sh2_run(&s, 1) == SH2_EVENT && !s.sleeping && mem.stack[0].pc == 0x600c);
  assert(sh2_run(&s, 3) == SH2_BUDGET && s.r[3] == 1 && s.pc == 0x600e);
  printf("SH7604 sleep/wake and event replay passed %u %u %u %u\n", s.pc, s.sr, s.r[15],
         (unsigned)s.cycles);
}
// Both programs start at the same PC. Only these two words are shared.
typedef struct {
  uint32_t *words;
  unsigned reads, writes;
} endpoint;

static sh2_stop mailbox(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  endpoint *port = ctx;
  if (width != 4 || (address != 0x100 && address != 0x104))
    return SH2_BUS_ERROR;
  uint32_t *word = &port->words[(address - 0x100) / 4];
  if (write) {
    ++port->writes;
    *word = *value;
  } else {
    ++port->reads;
    *value = *word;
  }
  return SH2_OK;
}

static void two_instances(void) {
  for (int split = 0; split < 2; ++split) {
    uint32_t words[2] = {0};
    endpoint ports[2] = {{words, 0, 0}, {words, 0, 0}};
    sh2_state a = {0}, b = {0};
    a.image = 11;
    b.image = 12;
    a.pc = b.pc = 0x8000;
    a.ctx = &ports[0];
    b.ctx = &ports[1];
    a.bus = b.bus = mailbox;
    a.r[3] = b.r[3] = 0x100;
    a.r[4] = b.r[4] = 0x104;
    a.sr = 0x301;
    b.sr = 0x22;
    a.r[15] = 0x1000;
    b.r[15] = 0x2000;
    if (split) {
      assert(sh2_run(&a, 2) == SH2_BUDGET && a.pending && a.pc == 0x8004);
      assert(a.r[1] == 41 && !b.r[1] && !b.cycles && !words[0]);
      a.image = b.image;
      assert(sh2_run(&a, 1) == SH2_SLOT_MISMATCH && !ports[0].writes);
      a.image = 11;
    }
    assert(sh2_run(&a, split ? 1 : 3) == SH2_BUDGET && words[0] == 41 && a.cycles == 4);
    if (split) {
      assert(sh2_run(&b, 3) == SH2_BUDGET && b.pending && !words[1]);
      // A's next instruction shares B's slot PC but has a different effect.
      assert(a.pc == b.pc && b.r[1] == 42 && a.r[1] == 41);
      a.deadline_enabled = 1;
      a.deadline = 4;
      assert(sh2_run(&a, 1) == SH2_DEADLINE && !ports[0].reads && b.pending);
    }
    assert(sh2_run(&b, split ? 2 : 5) == SH2_SLEEPING && words[1] == 42);
    assert(b.cycles == 8 && !a.sleeping && a.cycles == 4);
    a.deadline = 8;
    assert(sh2_run(&a, 2) == SH2_SLEEPING && a.r[2] == 42 && !b.r[2]);
    assert(a.cycles == 8 && a.pc == 0x800a && b.pc == a.pc);
    assert(a.sr == 0x301 && b.sr == 0x22 && a.r[15] == 0x1000 && b.r[15] == 0x2000);
    for (unsigned i = 0; i < 2; ++i)
      assert(ports[i].reads == 1 && ports[i].writes == 1);
    printf("dual %u %u %u %u\n", a.r[1], b.r[1], words[0], words[1]);
  }
}

#include "sh2_timing.c"
int main(int argc, char **argv) {
  assert(argc == 3 && !strcmp(argv[1], "--instruction-budget") && !strcmp(argv[2], "6"));
  program();
  image_handoff();
  addressing();
  slots();
  alu_edges();
  byte_operations();
  special_transfers();
  division_init();
  products();
  mac_faults();
  saturation();
  accumulator_boundaries();
  relative_transfers();
  exceptions();
  events();
  conditional_events();
  slot_priority();
  wake_retry();
  timing_branches();
  timing_loads();
  timing_events();
  timing_pairs();
  timing_load_matrix();
  timing_multiplier();
  timing_event_edges();
  two_instances();
  oracle();
  return 0;
}
