// Included by sh2_native.c. Expected deltas are hand-derived from Hitachi
// table 7.2 and figures 7.9 and 7.93-97, independent of the decoder.
static void timing_branches(void) {
  // BT, BF, BT/S and BF/S. Each delay slot contains a one-state NOP.
  const unsigned expected[4][2] = {{1, 3}, {3, 1}, {1, 2}, {2, 1}};
  for (unsigned i = 0; i < 4; ++i) {
    for (unsigned t = 0; t < 2; ++t) {
      sh2_state s = {0};
      s.image = 10;
      s.pc = 0x7014 + 2 * i + (i == 3 ? 2 : 0);
      s.sr = t;
      const uint32_t pc = s.pc;
      s.deadline_enabled = 1;
      s.deadline = expected[i][t] - 1;
      assert(sh2_run(&s, 1) == SH2_DEADLINE && s.pc == pc && !s.cycles && !s.pending);
      s.deadline++;
      assert(sh2_run(&s, 1) == SH2_BUDGET && s.cycles == expected[i][t]);
      if (i >= 2) {
        assert(sh2_run(&s, 1) == SH2_DEADLINE && s.pending && s.pc == pc + 2);
        s.deadline++;
        assert(sh2_run(&s, 1) == SH2_BUDGET && !s.pending && s.pc == pc + 4);
        assert(s.cycles == expected[i][t] + 1);
      }
    }
  }
  puts("timing branches");
}

static void timing_loads(void) {
  memory mem = {0};
  mem.value = 3;
  sh2_state s = {0};
  s.image = 10;
  s.pc = 0x7000;
  s.ctx = &mem;
  s.bus = bus;
  s.load_interlock = 1;
  s.deadline_enabled = 1;
  s.wait_states = 4;
  s.deadline = 4;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && !mem.accesses && !s.cycles);
  s.deadline = 6;
  mem.fault = 1;
  assert(sh2_run(&s, 1) == SH2_BUS_ERROR && !s.cycles && s.wait_states == 4);
  mem.fault = 0;
  assert(sh2_run(&s, 2) == SH2_DEADLINE && mem.accesses == 1);
  assert(s.cycles == 5 && s.pc == 0x7002 && !s.wait_states && !s.r[2]);
  s.deadline = 7;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.cycles == 7 && s.r[2] == 3);
  s.deadline_enabled = 0;
  assert(sh2_run(&s, 3) == SH2_BUDGET && s.cycles == 10 && s.r[2] == 6);
  s.pc = 0x700c;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.cycles == 12);
  assert(sh2_run(&s, 2) == SH2_TIMING_UNAVAILABLE && s.cycles == 13 && s.pc == 0x7012);
  s.pc = 0x7020;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.cycles == 15);
  s.cycles = UINT64_MAX - 2;
  s.wait_states = UINT32_MAX;
  s.pc = 0x7000;
  unsigned before = mem.accesses;
  assert(sh2_run(&s, 1) == SH2_CYCLE_OVERFLOW && before == mem.accesses);
  puts("timing load-use");
}

static void timing_events(void) {
  event_memory mem = {0};
  sh2_state s = initial(&mem, 0x6008);
  s.deadline_enabled = 1;
  s.deadline = 10;
  s.wait_states = 3;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && !mem.depth && !s.cycles);
  s.deadline = 11;
  assert(sh2_run(&s, 1) == SH2_EVENT && mem.depth == 1 && s.cycles == 11);
  s.deadline = 14;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && mem.depth == 1 && s.r[15] == 0xff8);
  s.deadline = 16;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.cycles == 16 && s.pc == 0x600a);
  s.deadline = 19;
  assert(sh2_run(&s, 1) == SH2_SLEEPING && s.cycles == 19);
  assert(sh2_run(&s, 1) == SH2_SLEEPING && s.cycles == 19);
  s.nmi = 1;
  s.deadline = 27;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && s.sleeping && s.nmi && !mem.depth);
  s.deadline = 28;
  assert(sh2_run(&s, 1) == SH2_EVENT && !s.sleeping && !s.nmi && s.cycles == 28);
  s.reset = SH2_MANUAL;
  assert(sh2_run(&s, 1) == SH2_TIMING_UNAVAILABLE && s.reset == SH2_MANUAL);
  mem.depth = 0;
  s = initial(&mem, 0x6014);
  assert(sh2_run(&s, 1) == SH2_EVENT && s.cycles == 8);
  s.address_error = 1;
  assert(sh2_run(&s, 1) == SH2_EVENT && s.cycles == 17);
  mem.depth = 0;
  s = initial(&mem, 0x6016);
  assert(sh2_run(&s, 2) == SH2_EVENT && s.cycles == 10);
  mem.depth = 0;
  s = initial(&mem, 0x6008);
  s.cycles = UINT64_MAX - 7;
  assert(sh2_run(&s, 1) == SH2_CYCLE_OVERFLOW && !mem.depth && s.pc == 0x6008);
  puts("timing events");
}

static void timing_pairs(void) {
  pair_memory mem = {0x1000, 0x2000, 1, 1, 4, 0, 0};
  sh2_state s = {0};
  s.image = 8;
  s.pc = 0x5002;
  s.r[1] = mem.first;
  s.r[2] = mem.second;
  s.ctx = &mem;
  s.read_pair = paired;
  s.deadline_enabled = 1;
  s.wait_states = 5;
  s.deadline = 7;
  assert(sh2_run(&s, 1) == SH2_DEADLINE && !mem.reads);
  s.deadline = 8;
  assert(sh2_run(&s, 1) == SH2_BUDGET && mem.reads == 2 && s.cycles == 8 && !s.wait_states);
  puts("timing pairs");
}

// Rows follow the debugger binary in sh2_fixture.cpp. Expected costs are
// independent of the decoder. Check an uninterrupted run and all three
// deadline edges with a budget split just before the successor.
static void timing_load_matrix(void) {
  // SUB, MOV to R1, unrelated ADD, SHLL, XOR, store data, load base,
  // load overwriting R1, CMP/EQ, ADD immediate.
  static const unsigned split[] = {1, 1, 0, 1, 1, 1, 1, 0, 1, 1};
  uint32_t pc = 0x06040000;
  for (unsigned load = 0; load < 5; ++load)
    for (unsigned use = 0; use < 10; ++use)
      for (unsigned gap = 0; gap < 3; ++gap, pc += 16) {
        unsigned expected = 2 + gap + (gap == 0 && split[use]);
        for (unsigned edge = 0; edge < 4; ++edge) {
          memory mem = {0};
          mem.value = load == 4 ? 0x40000 : 4;
          sh2_state s = {0};
          s.image = 13;
          s.pc = pc;
          s.load_interlock = 1;
          s.bus = bus;
          s.ctx = &mem;
          s.r[2] = 8;
          if (edge < 3) {
            assert(sh2_run(&s, 1 + gap) == SH2_BUDGET && s.cycles == 1 + gap);
            assert(mem.accesses == 1 && mem.address == (load < 3 ? 0 : pc + 12));
            s.deadline_enabled = 1;
            s.deadline = expected - 1 + edge;
            if (!edge) {
              assert(sh2_run(&s, 1) == SH2_DEADLINE && s.cycles == 1 + gap);
              assert(s.pc == pc + 2 + 2 * gap && mem.accesses == 1 && s.r[2] == 8);
              ++s.deadline;
            }
          }
          assert(sh2_run(&s, edge == 3 ? 2 + gap : 1) == SH2_BUDGET);
          assert(s.cycles == expected && s.pc == pc + 4 + 2 * gap);
          assert(mem.accesses == 1u + (use >= 5 && use <= 7));
        }
      }
  memory mem = {0};
  sh2_state s = {0};
  s.image = 14;
  s.pc = 0x7100;
  s.load_interlock = 1;
  s.bus = bus;
  s.ctx = &mem;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.cycles == 3 && !s.pending);
  s.image = 15;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.cycles == 5);
  puts("timing load-matrix");
}

static sh2_stop factors(void *ctx, uint32_t first, uint32_t second, unsigned width,
                        uint32_t *a, uint32_t *b) {
  assert((first == 4 || first == 12) && second == first + 4 && (width == 2 || width == 4));
  ++*(unsigned *)ctx;
  *a = 3;
  *b = 7;
  return SH2_OK;
}

static void timing_multiplier(void) {
  // Rows by producer width and first/second MA consumer. Columns
  // are the number of intervening one-state instructions, figures 7.23–73.
  static const unsigned stalls[2][2][4] = {
      {{1, 0, 0, 0}, {0, 0, 0, 0}},
      {{3, 2, 1, 0}, {2, 1, 0, 0}}};
  static const unsigned long_product[] = {0, 0, 1, 1, 1, 0, 1};
  uint32_t pc = 0x06040000 + 150 * 16;
  for (unsigned product = 0; product < 7; ++product)
    for (unsigned use = 0; use < 9; ++use)
      for (unsigned gap = 0; gap < 4; ++gap, pc += 16) {
        unsigned before = (product < 2 ? 1 : 2) + gap;
        unsigned expected = before + (use < 6 ? 1 : 2) + stalls[long_product[product]][use >= 6][gap];
        for (unsigned edge = 0; edge < 4; ++edge) {
          unsigned pairs = 0;
          sh2_state s = {0};
          s.pc = pc;
          s.image = 13;
          s.multiplier_interlock = 1;
          s.ctx = &pairs;
          s.read_pair = factors;
          for (unsigned r = 1; r <= 4; ++r)
            s.r[r] = 4 * r;
          if (edge < 3) {
            assert(sh2_run(&s, gap + 1) == SH2_BUDGET && s.cycles == before);
            unsigned busy = s.multiplier_busy;
            s.deadline_enabled = 1;
            s.deadline = expected - 1 + edge;
            if (!edge) {
              assert(sh2_run(&s, 1) == SH2_DEADLINE && s.cycles == before);
              assert(s.multiplier_busy == busy && pairs == (unsigned)(product >= 5));
              ++s.deadline;
            }
          }
          assert(sh2_run(&s, edge == 3 ? gap + 2 : 1) == SH2_BUDGET);
          assert(s.cycles == expected && s.pc == pc + 4 + 2 * gap);
          assert(pairs == (unsigned)(product >= 5) + (unsigned)(use >= 7));
          if (use == 1)
            assert(s.r[5] == (product >= 5 ? 21u : 32u));
          if (use == 4)
            assert(!s.mach && !s.macl);
        }
      }
  sh2_state s = {0};
  s.image = 16;
  s.pc = 0x7200;
  s.load_interlock = s.multiplier_interlock = 1;
  assert(sh2_run(&s, 1) == SH2_BUDGET && s.multiplier_busy == 3);
  assert(sh2_run(&s, 1) == SH2_TIMING_UNAVAILABLE && s.pc == 0x7202);
  s.pc = 0x7204;
  s.wait_states = 1;
  assert(sh2_run(&s, 1) == SH2_TIMING_UNAVAILABLE && s.wait_states && s.multiplier_busy == 3);
  s.wait_states = 0;
  assert(sh2_run(&s, 2) == SH2_BUDGET && s.cycles == 8 && !s.multiplier_busy);
  puts("timing multiplier");
}

static void timing_event_edges(void) {
  // Start at the accepted boundary and stop before handler fetch.
  // Distinguish the illegal-slot path from the preceding branch.
  static const unsigned vectors[] = {255, 4, 6, 9, 10, 11, 70, 11};
  static const unsigned costs[] = {8, 8, 8, 9, 9, 9, 9, 9};
  for (unsigned kind = 0; kind < 8; ++kind)
    for (unsigned wait = 0; wait <= 4; wait += 4)
      for (unsigned edge = 0; edge < 3; ++edge) {
        event_memory mem = {0};
        sh2_state s = initial(&mem, 0x600c);
        switch (kind) {
        case 0: s.pc = 0x6008; break;
        case 1: s.pc = 0x6014; break;
        case 2:
          s.pc = 0x6016;
          assert(sh2_run(&s, 1) == SH2_BUDGET && s.pending);
          break;
        case 3: s.address_error = 1; break;
        case 4: s.dma_error = 1; break;
        case 5: s.nmi = 1; break;
        case 6:
          s.irq_level = 3;
          s.irq_vector = 70;
          break;
        case 7:
          s.pc = 0x600a;
          assert(sh2_run(&s, 1) == SH2_SLEEPING);
          s.nmi = 1;
          break;
        }
        uint64_t start = s.cycles, end = start + costs[kind] + wait;
        s.deadline_enabled = 1;
        s.deadline = end - 1 + edge;
        s.wait_states = wait;
        if (!edge) {
          assert(sh2_run(&s, 1) == SH2_DEADLINE && !mem.attempts && !mem.depth);
          assert(s.wait_states == wait && s.cycles == start && s.r[15] == 0x1000);
          ++s.deadline;
        }
        mem.fault = 3;
        assert(sh2_run(&s, 1) == SH2_FRAME_ERROR && mem.attempts == 1 && !mem.depth);
        assert(s.wait_states == wait && s.cycles == start && s.r[15] == 0x1000);
        mem.fault = 0;
        assert(sh2_run(&s, 1) == SH2_EVENT && mem.attempts == 2 && mem.depth == 1);
        assert(s.cycles == end && !s.wait_states && s.pc == 0x6010 && !s.sleeping);
        assert(mem.stack[0].vector_address == 0x8000 + 4 * vectors[kind]);
      }

  for (unsigned manual = 0; manual < 2; ++manual) {
    event_memory mem = {0};
    sh2_state s = initial(&mem, 0x600a);
    mem.reset_base = manual * 8;
    s.reset = manual ? SH2_MANUAL : SH2_POWER_ON;
    s.nmi = 1;
    s.deadline_enabled = 1;
    s.deadline = UINT64_MAX;
    assert(sh2_run(&s, 1) == SH2_TIMING_UNAVAILABLE && !mem.attempts);
    s.deadline_enabled = 0;
    s.wait_states = 1;
    assert(sh2_run(&s, 1) == SH2_TIMING_UNAVAILABLE && !mem.attempts);
    assert(s.nmi && s.reset && s.wait_states && !s.cycles);
    s.wait_states = 0;
    assert(sh2_run(&s, 1) == SH2_EVENT && mem.attempts == 1 && !s.nmi && !s.reset);
  }
  puts("timing event-edges");
}
