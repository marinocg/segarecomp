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
