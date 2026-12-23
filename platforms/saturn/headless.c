#include "headless.h"
#include <string.h>

// The caller verifies disc identity. CD commands also compare the live
// payload against the exact compiled bytes before making a sector ready.
sh2_stop sat_start(sat_headless *h, const sat_program *p, const uint8_t *disc, size_t size) {
  if (!h || !p || !p->resident || !p->code_size || p->code_size % 2 || p->code_size > p->size ||
      p->size > SAT_SIZE - 4096 || p->count > 64 || p->sectors > SAT_MAX_SECTORS ||
      size != p->sectors * 2048 || (p->count && (!p->modules || !disc || !size)))
    return SH2_BAD_INPUT;
  if (p->preload && !p->ip_offset)
    return SH2_BAD_INPUT;
  if (p->ip_offset &&
      (!p->count || p->ip_offset < 256 || p->ip_offset % 2 || p->size > 32768 || p->size > size ||
       p->ip_offset > p->size - p->code_size || memcmp(p->resident, disc, p->size)))
    return SH2_BAD_INPUT;
  // The CD block holds its whole sector buffer, too much for a small stack.
  static sat_cd cd;
  memset(&cd, 0, sizeof cd);
  cd.modules = p->modules;
  cd.count = p->count;
  cd.disc = disc;
  cd.sectors = p->sectors;
  if (p->track_count && !sat_cd_tracks(&cd, p->tracks, p->track_count, p->leadout))
    return SH2_BAD_INPUT;
  // Check all compiled extents before resetting a live board.
  for (unsigned i = 0; i < p->count; ++i) {
    const sat_module *q = &p->modules[i];
    if (q->image != i + 1 || q->block >= p->sectors || !q->length || !q->bytes ||
        q->length > ((!i && p->preload) ? SAT_SIZE - 8192 : 2048) ||
        q->length > (p->sectors - q->block) * 2048 || ((q->address | q->length) & 3) ||
        q->address - SAT_HIGH > SAT_SIZE - 8192 - q->length)
      return SH2_BAD_INPUT;
    if (p->ip_offset && q->address < SAT_IP_BASE + p->size && q->address + q->length > SAT_IP_BASE)
      return SH2_BAD_INPUT;
    for (unsigned j = 0; j < i; ++j)
      if (q->block == p->modules[j].block)
        return SH2_BAD_INPUT;
  }
  if (p->preload) {
    const sat_module *first = p->modules;
    if (memcmp(disc + first->block * 2048, first->bytes, first->length))
      return SH2_CHANGED;
    cd.complete = first;
  }
  unsigned id = p->count + 1;
  unsigned entry = p->ip_offset ? SAT_IP_BASE + p->ip_offset : SAT_ENTRY;
  // A pair of zero IP stack fields selects the system defaults below the IP.
  int defaults = p->ip_offset && p->size >= 256 &&
                 !memcmp(p->resident + 0xe8, (const uint8_t[8]){0}, 8);
  unsigned stack = defaults ? SAT_IP_BASE : SAT_HIGH + SAT_SIZE;
  unsigned vbr = defaults ? SAT_HIGH : SAT_LOW;
  const sat_vector vectors[] = {{id, entry, stack, vbr, 0, 0, 0},
                                {id, entry, stack - 4096, vbr + 1024, 0, 0, 0}};
  sat_machine *m = &h->machine;
  sh2_stop result = sat_init(m, vectors, SAT_HZ);
  if (result != SH2_OK)
    return result;
  m->resident = id;
  m->code_size = p->code_size;
  memcpy(p->ip_offset ? m->high + (SAT_IP_BASE - SAT_HIGH) : m->low + 4096, p->resident, p->size);
  if (cd.complete)
    memcpy(m->high + (cd.complete->address - SAT_HIGH), cd.complete->bytes, cd.complete->length);
  h->cd = cd;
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
