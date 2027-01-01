// The parts of the SH-4 that generated code calls but no device owns.
#include "segarecomp/codegen/c11/runtime/sh4_runtime.h"
#include <fenv.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

void sh4_set_sr(sh4_cpu *c, uint32_t value) {
  const int before = (c->sr & 0x60000000u) == 0x60000000u, after = (value & 0x60000000u) == 0x60000000u;  // privileged and RB
  if (before != after)
    for (unsigned n = 0; n < 8; ++n) {
      const uint32_t v = c->r[n];
      c->r[n] = c->bank[n];
      c->bank[n] = v;
    }
  c->sr = value & 0x700083f3u;
}

void sh4_host_rounding(uint32_t fpscr) {
#if defined(__SSE2__) || defined(_M_X64)
  // Exceptions masked. RM 1 is toward zero; DN makes denormals zero on both sides.
  _mm_setcsr(0x1f80u | ((fpscr & 3u) == 1u ? 0x6000u : 0u) | ((fpscr & 0x40000u) ? 0x8040u : 0u));
#else
  fesetround((fpscr & 3u) == 1u ? FE_TOWARDZERO : FE_TONEAREST);
#endif
}

void sh4_set_fpscr(sh4_cpu *c, uint32_t value) {
  value &= 0x3fffffu;
  if ((c->fpscr ^ value) & 0x200000u)
    for (unsigned n = 0; n < 16; ++n) {
      const float v = c->fr[n];
      c->fr[n] = c->xf[n];
      c->xf[n] = v;
    }
  if ((c->fpscr ^ value) & 0x40003u) sh4_host_rounding(value);
  c->fpscr = value;
}

void sh4_trap(sh4_cpu *c, uint32_t code) {
  (void)code;  // the machine keeps TRA; see machine.c
  c->ssr = c->sr;
  c->spc = c->pc;
  c->sgr = c->r[15];
  sh4_set_sr(c, c->sr | 0x70000000u);
  c->pc = c->vbr + 0x100u;
}

void sh4_sincos(uint32_t angle, float *s, float *co) {
  const double a = (double)(angle & 0xffffu) * (6.283185307179586476925 / 65536.0);
  *s = (float)sin(a);
  *co = (float)cos(a);
}
