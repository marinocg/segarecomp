#ifndef SEGARECOMP_SATURN_DSP_H
#define SEGARECOMP_SATURN_DSP_H
#include <stdint.h>

typedef struct sat_dsp sat_dsp;
typedef struct sat_dsp_image {
  const uint32_t *words;
  unsigned count;
  void (*step)(sat_dsp *);
  const struct sat_dsp_image *next; // another program the guest may load
} sat_dsp_image;

struct sat_dsp {
  const sat_dsp_image *image;  // every compiled program
  const sat_dsp_image *active; // the one last started
  uint32_t program[256], ram[4][64], a, p, x, y, ah, ph, top, flags;
  uint32_t read_address, write_address, dma_address;
  unsigned dma_bank, dma_count, dma_position, dma_stride, dma_write, dma_hold;
  uint64_t due;
  unsigned pc, port, ct[4], loaded, target, loops;
  int delayed, pending;
};

extern const sat_dsp_image sat_compiled_dsp;
#endif
