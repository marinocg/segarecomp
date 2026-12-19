// Included by the native fixture. Expected states come from sh2_oracle.py,
// not the product decoder or lowering. No external CPU runs in CI.
#include "sh2_oracle_inputs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned steps, nominal_cycles;
  uint32_t r1, r2, r3, pc, pr, sr;
  unsigned width;
  int write;
  uint32_t address, value, r0, mach, macl, vbr, gbr;
} oracle_result;

static const oracle_result oracle_vectors[] = {
#include "sh2_oracle_expected.inc"
};

typedef struct {
  uint32_t sp, sr, pc;
  uint32_t payload, second, address, value;
  unsigned width;
  int write;
} oracle_trace;

static sh2_stop oracle_bus(void *ctx, uint32_t address, unsigned width, int write,
                           uint32_t *value) {
  oracle_trace *trace = ctx;
  if (trace->width != 0 || (width != 1 && width != 2 && width != 4))
    abort();
  trace->width = width;
  trace->write = write;
  trace->address = address;
  if (!write)
    *value = trace->payload & (UINT32_MAX >> (32u - 8u * width));
  trace->value = *value;
  return SH2_OK;
}

static sh2_stop oracle_update(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                              uint8_t *old) {
  oracle_trace *trace = ctx;
  (void)locked;
  if (trace->width)
    abort();
  *old = (uint8_t)trace->payload;
  trace->width = 1;
  trace->write = 2;
  trace->address = address;
  trace->value = (*old & keep) ^ flip;
  return SH2_OK;
}

static sh2_stop oracle_pair(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                            uint32_t *b) {
  oracle_trace *trace = ctx;
  if (trace->width)
    abort();
  trace->width = width;
  trace->write = 3;
  trace->address = first;
  trace->value = second;
  *a = trace->payload;
  *b = trace->second;
  return SH2_OK;
}

static sh2_stop oracle_frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  oracle_trace *trace = ctx;
  if (f->sr_address != trace->sp - 4 || f->pc_address != trace->sp - 8 || f->sr != trace->sr ||
      f->pc != trace->pc + 2)
    abort();
  return oracle_bus(ctx, f->vector_address, 4, 0, handler);
}

static void oracle(void) {
  const unsigned count = sizeof oracle_vectors / sizeof oracle_vectors[0];
  if (!count || count % oracle_trials)
    abort();
  for (unsigned i = 0; i < count; ++i) {
    oracle_input v = oracle_seed(i / oracle_trials, i % oracle_trials);
    const oracle_result *e = &oracle_vectors[i];
    oracle_trace trace = {0};
    trace.payload = v.payload;
    trace.second = v.second;
    sh2_state s = {0};
    s.pc = v.pc;
    s.image = 3;
    memcpy(s.r, v.r, sizeof v.r);
    s.sr = v.sr;
    s.pr = v.pr;
    s.mach = v.mach;
    s.macl = v.macl;
    s.vbr = v.vbr;
    s.gbr = v.gbr;
    s.ctx = &trace;
    s.bus = oracle_bus;
    s.frame = oracle_frame;
    trace.sp = v.r[15];
    trace.sr = v.sr;
    trace.pc = v.pc;
    unsigned row = i / oracle_trials;
    if (row == 213 || row == 214)
      v.r[15] += 8;
    int trap = row == 215 || row == 216;
    if (trap)
      v.r[15] -= 8;
    s.read_pair = oracle_pair;
    s.update_byte = oracle_update;
    v.r[0] = e->r0;
    v.r[1] = e->r1;
    v.r[2] = e->r2;
    v.r[3] = e->r3;
    if (sh2_run(&s, e->steps) != (trap ? SH2_EVENT : SH2_BUDGET) || s.pending ||
        s.cycles != e->nominal_cycles || memcmp(s.r, v.r, sizeof v.r) || s.sr != e->sr ||
        s.pc != e->pc || s.pr != e->pr || s.mach != e->mach || s.macl != e->macl ||
        s.vbr != e->vbr || s.gbr != e->gbr || trace.width != e->width || trace.write != e->write ||
        trace.address != e->address || trace.value != e->value) {
      fprintf(stderr, "SH-2 differential mismatch at row %u trial %u\n", i / oracle_trials,
              i % oracle_trials);
      abort();
    }
  }
  printf("oracle trials %u\n", count);
}
