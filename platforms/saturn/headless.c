#include "headless.h"
#include <string.h>

// The caller verifies disc identity. CD commands also compare the live
// payload against the exact compiled bytes before making a sector ready.
sh2_stop sat_start(sat_headless *h, const sat_program *p, const uint8_t *disc, size_t size) {
  if (!h || !p || !p->resident || !p->code_size || p->code_size % 2 ||
      p->code_size > p->size || p->size > SAT_SIZE - 4096 || p->count > 64 ||
      p->sectors > SAT_MAX_SECTORS || size != p->sectors * 2048 ||
      (p->count && (!p->modules || !disc || !size)))
    return SH2_BAD_INPUT;
  for (unsigned i = 0; i < p->count; ++i)
    if (p->modules[i].image != i + 1 || p->modules[i].block >= p->sectors)
      return SH2_BAD_INPUT;
  unsigned id = p->count + 1;
  const sat_vector vectors[] = {{id, SAT_ENTRY, 0x06100000, SAT_LOW, 0, 0, 0},
                                {id, SAT_ENTRY, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  sat_machine *m = &h->machine;
  sh2_stop result = sat_init(m, vectors, SAT_HZ);
  if (result != SH2_OK)
    return result;
  m->resident = id;
  m->code_size = p->code_size;
  memcpy(m->low + 4096, p->resident, p->size);
  h->cd = (sat_cd){.modules = p->modules, .count = p->count, .disc = disc, .sectors = p->sectors};
  m->cd = p->count ? &h->cd : NULL;
  sat_video_init(&h->video, 0);
  m->video = &h->video;
  return SH2_OK;
}

sh2_stop sat_frame(sat_headless *h, uint64_t budget) {
  unsigned start = h->video.frames;
  while (budget--) {
    sh2_stop result = sat_run(&h->machine, 1);
    if (result != SH2_BUDGET)
      return result;
    if (h->video.frames != start)
      return SH2_OK;
  }
  return SH2_BUDGET;
}
