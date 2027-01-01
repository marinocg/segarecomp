#include "state.h"
#include "cd.h"
#include "segarecomp/codegen/c11/runtime/state_pack.h"
#include "synth.h"
#include "video.h"
#include <stdlib.h>
#include <string.h>

enum { VERSION = 1, HEAD = 96, PARTS = 7, MAX_PICTURE = 352 * 256 * 2 };

// The live structures in order. The picture the host shows and its notes are not machine state.
typedef struct {
  uint8_t *at;
  size_t size;
} part;

static size_t parts(const sat_machine *m, part p[PARTS]) {
  sat_video *v = m->video;
  const part all[PARTS] = {
      {(uint8_t *)(uintptr_t)m, sizeof *m},
      {(uint8_t *)m->cd, sizeof *m->cd},
      {(uint8_t *)v, offsetof(sat_video, frame)},
      {(uint8_t *)&v->erase, offsetof(sat_video, note) - offsetof(sat_video, erase)},
      {(uint8_t *)&v->edge, sizeof *v - offsetof(sat_video, edge)},
      {(uint8_t *)m->synth, sizeof *m->synth},
      {m->expansion,
       m->expansion ? SAT_EXPANSION_SIZE : 0}, // its size is in the header's total only
  };
  size_t total = 0;
  for (unsigned i = 0; i < PARTS; ++i)
    total += (p[i] = all[i]).size;
  return total;
}

// Copies of the live structures, aligned, for changing or checking before use.
typedef struct {
  sat_machine board;
  sat_cd cd;
  sat_video video;
  sat_synth synth;
} copy;

static copy *copy_of(const sat_machine *m) {
  copy *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->board = *m;
  c->cd = *m->cd;
  if (m->synth)
    c->synth = *m->synth;
  else
    sat_synth_init(&c->synth);
  c->board.cd = &c->cd;
  c->board.video = &c->video;
  c->board.synth = &c->synth;
  return c;
}

// Everything that points somewhere or belongs to the host. Taken from `live`, or cleared for a
// state.
static void outside(copy *c, const sat_machine *live) {
  static const sat_machine none;
  static const sat_cd no_disc;
  const sat_machine *m = live ? live : &none;
  const sat_cd *cd = live ? live->cd : &no_disc;
  sat_machine *b = &c->board;
  b->fast = m->fast;
  b->field_yield = m->field_yield;
  b->lead = m->lead;
  b->cd = m->cd;
  b->video = m->video;
  b->synth = m->synth;
  b->audio.step = m->audio.step;
  b->dsp.image = m->dsp.image;
  b->dsp.active = NULL;
  b->unit = m->unit;
  b->stage_entries = m->stage_entries;
  b->dynamic = m->dynamic;
  b->dynamic_count = m->dynamic_count;
  b->rom = m->rom;
  b->expansion = m->expansion;
  b->serial_tx = m->serial_tx;
  b->trace = m->trace;
  b->boundary = m->boundary;
  b->observer = m->observer;
  memset(b->idle, 0, sizeof b->idle);
  for (unsigned i = 0; i < 2; ++i) {
    sat_chip *to = &b->chip[i];
    const sat_chip *from = &m->chip[i];
    to->board = from->board;
    to->attempt = NULL;
    to->cpu.ctx = from->cpu.ctx;
    to->cpu.bus = from->cpu.bus;
    to->cpu.matches = from->cpu.matches;
    to->cpu.update_byte = from->cpu.update_byte;
    to->cpu.read_pair = from->cpu.read_pair;
    to->cpu.frame = from->cpu.frame;
  }
  sat_cd *d = &c->cd;
  memcpy(d->tracks, cd->tracks, sizeof d->tracks);
  d->track_count = cd->track_count;
  d->leadout = cd->leadout;
  d->raw = cd->raw;
  d->frame = cd->frame;
  d->frame_context = cd->frame_context;
  d->file_frames = cd->file_frames;
  d->raw_frames = cd->raw_frames;
  d->audio = cd->audio;
  d->audio_context = cd->audio_context;
  d->subheaders = cd->subheaders;
  d->modules = cd->modules;
  d->count = cd->count;
  d->disc = cd->disc;
  d->sectors = cd->sectors;
  d->data_port.bytes = NULL;
  d->buffered = NULL;
}

// 0 magic, 8 version, 12 size of the structures, 16 which DSP program runs, 17 a CD transfer is
// open, 20 picture width and height, 24 tick, 32 program, 64 sizes of the structures, 88 checksum
static void layout(const sat_machine *m, uint8_t sizes[24]) {
  part p[PARTS];
  parts(m, p);
  for (unsigned i = 0; i < 6; ++i)
    state_put(sizes + 4 * i, p[i].size, 4);
}

const char *sat_state_save(const sat_machine *m, const uint8_t program[32], unsigned width,
                           unsigned height, const uint8_t *picture, uint8_t **data,
                           uint32_t *size) {
  unsigned running = 0;
  if (m->dsp.active) {
    const sat_dsp_image *image = m->dsp.image;
    for (running = 1; image && image != m->dsp.active; image = image->next)
      ++running;
    if (!image || running > 255)
      return "the game is using a DSP program that cannot be saved";
  }
  const sat_cd *cd = m->cd;
  if (!cd || !m->video || cd->complete || cd->active[0] || cd->active[1] ||
      (cd->buffered && cd->buffered != &cd->data_port))
    return "this machine cannot be saved";
  if (!picture || !width || !height || (size_t)width * height * 2 > MAX_PICTURE)
    picture = NULL, width = height = 0;
  copy *c = copy_of(m);
  part p[PARTS];
  const size_t total = c ? parts(&c->board, p) : 0;
  const size_t image = (size_t)width * height * 2;
  uint8_t *out = c ? malloc(HEAD + image + state_bound(total) + PARTS * 32) : NULL;
  uint32_t *table = out ? malloc(4096 * sizeof *table) : NULL;
  if (!table) {
    free(out), free(c);
    return "the computer is short of memory";
  }
  memset(out, 0, HEAD);
  memcpy(out, "SATSTATE", 8);
  state_put(out + 8, VERSION, 4);
  state_put(out + 12, total, 4);
  out[16] = (uint8_t)running;
  out[17] = cd->buffered != NULL;
  state_put(out + 20, width, 2);
  state_put(out + 22, height, 2);
  state_put(out + 24, m->now, 8);
  memcpy(out + 32, program, 32);
  layout(&c->board, out + 64);
  if (image)
    memcpy(out + HEAD, picture, image);
  // The video memories hold nothing of the host, so they are read where they are.
  parts(m, p);
  outside(c, NULL);
  p[0].at = (uint8_t *)&c->board;
  p[1].at = (uint8_t *)&c->cd;
  p[5].at = (uint8_t *)&c->synth;
  p[5].size = sizeof c->synth;
  uint8_t *end = out + HEAD + image;
  sat_video *v = m->video;
  const int reference = v->reference, defer = v->defer;
  const unsigned noted = v->noted;
  v->reference = v->defer = 0;
  v->noted = 0;
  for (unsigned i = 0; i < PARTS; ++i)
    end = state_pack(p[i].at, p[i].size, end, table);
  v->reference = reference;
  v->defer = defer;
  v->noted = noted;
  free(table), free(c);
  *size = (uint32_t)(end - out);
  state_put(out + 88, state_mix(out, 88) ^ state_mix(out + HEAD, *size - HEAD), 8);
  uint8_t *exact = realloc(out, *size);
  *data = exact ? exact : out;
  return NULL;
}

const char *sat_state_read(const uint8_t *data, size_t size, sat_state_info *info) {
  if (!data || size < HEAD || size > UINT32_MAX || memcmp(data, "SATSTATE", 8))
    return "this is not a Saturn save state";
  if (state_get(data + 8, 4) != VERSION)
    return "made by another version of Segarecomp";
  const unsigned width = (unsigned)state_get(data + 20, 2), height = (unsigned)state_get(data + 22, 2);
  const size_t image = (size_t)width * height * 2;
  if (image > MAX_PICTURE || image > size - HEAD ||
      state_get(data + 88, 8) != (state_mix(data, 88) ^ state_mix(data + HEAD, size - HEAD)))
    return "the save state is damaged";
  if (info) {
    info->tick = state_get(data + 24, 8);
    info->width = width;
    info->height = height;
    info->picture = image ? data + HEAD : NULL;
  }
  return NULL;
}

// A checksum is no proof of origin: whatever is used as an index or a length must be in range.
static int sane(const copy *c) {
  const sat_machine *m = &c->board;
  const sat_cd *cd = &c->cd;
  const sat_video *v = &c->video;
  const sat_synth *s = &c->synth;
  unsigned pool = 0, good = 1;
  for (unsigned i = 0; i < 2; ++i) {
    const sat_chip *k = &m->chip[i];
    good &= k->id == i && k->bindings <= SAT_BINDINGS && k->fetched_way < 4 &&
            m->smpc.connected[i] <= 1;
  }
  for (unsigned i = 0; i < 4; ++i) {
    const struct sat_transfer *t = i < 3 ? &m->waiting[i] : &m->dma;
    good &=
        t->index <= SAT_DMA_SPANS && t->count <= SAT_DMA_SPANS && t->level < 3 && m->dsp.ct[i] < 64;
  }
  for (unsigned i = 0; i < SAT_FILTERS; ++i) {
    const sat_partition *p = &cd->partitions[i];
    good &= p->front < SAT_DEPTH && p->count <= SAT_DEPTH && cd->filters[i].next <= SAT_FILTERS &&
            cd->filters[i].partition <= SAT_FILTERS + 1;
    for (unsigned k = 0; k < SAT_DEPTH; ++k)
      good &= p->slot[k] < SAT_DEPTH;
    pool += p->count;
  }
  good &= m->smpc.hz >= SAT_HZ / 2 && m->smpc.hz <= SAT_HZ * 2 && m->smpc.position <= 86 &&
          m->smpc.length <= 86 && m->completed_dma <= 0xffff && m->dsp.pc < 256 &&
          m->dsp.port < 256 && m->dsp.loaded <= 256 && m->dsp.dma_bank <= 4 &&
          m->dsp.dma_position <= 256 && m->dsp.dma_count <= 256;
  const unsigned end = cd->track_count ? cd->leadout : 150 + (unsigned)cd->sectors;
  const unsigned places[] = {cd->next_fad, cd->stop_fad, cd->play_from, cd->play_to, cd->fad};
  for (unsigned i = 0; i < 5; ++i)
    good &= !places[i] || (places[i] >= 150 && places[i] <= end);
  good &= !cd->stop_fad || (cd->next_fad >= 150 && cd->next_fad < cd->stop_fad);
  good &= pool <= SAT_DEPTH && cd->first < SAT_FILTERS && cd->file_partition <= SAT_FILTERS &&
          cd->put <= SAT_FILTERS && cd->index < 4 && cd->consumed <= cd->data_port.length &&
          cd->data_port.length <= sizeof cd->sector && cd->directory <= cd->sectors &&
          cd->dir_size <= (cd->sectors - cd->directory) * 2048 && cd->actual <= 0xffffff &&
          cd->get_length < 4 && cd->put_length < 4 && cd->last_buffer <= SAT_FILTERS;
  good &= v->front < 2 && v->line < v->lines && (v->lines == SAT_LINES || v->lines == 313) &&
          v->field < 2 && v->height <= 256 && v->output_height <= 512 && v->width >= 320 &&
          v->width <= 704 && v->cursor < SAT_DRAW_LIMIT;
  good &= s->cd_at < SAT_SYNTH_CD && s->cd_count <= SAT_SYNTH_CD && s->count <= SAT_SYNTH_FRAMES;
  for (unsigned i = 0; i < 32; ++i)
    good &= s->voice[i].stage < 4 && s->voice[i].level < 1024;
  return (int)good;
}

const char *sat_state_load(sat_machine *m, const uint8_t program[32], const uint8_t *data,
                           size_t size, int commit) {
  sat_state_info info;
  const char *why = sat_state_read(data, size, &info);
  if (why)
    return why;
  if (!m->cd || !m->video)
    return "this machine cannot be restored";
  uint8_t sizes[24];
  copy *c = calloc(1, sizeof *c);
  if (!c)
    return "the computer is short of memory";
  c->board.cd = &c->cd;
  c->board.video = &c->video;
  c->board.synth = &c->synth;
  layout(&c->board, sizes);
  if (memcmp(data + 32, program, 32) || memcmp(data + 64, sizes, sizeof sizes)) {
    free(c);
    return "made by another build of this game";
  }
  part p[PARTS];
  parts(&c->board, p);
  const uint8_t *in = data + HEAD + (size_t)info.width * info.height * 2;
  int good = 1;
  for (unsigned i = 0; good && i < 6; ++i)
    good = state_unpack(&in, data + size, p[i].at, p[i].size);
  uint8_t *expansion = NULL;
  if (m->expansion) {
    good = good && (expansion = malloc(SAT_EXPANSION_SIZE)) != NULL &&
           state_unpack(&in, data + size, expansion, SAT_EXPANSION_SIZE);
  } else
    good = good && in != data + size && !*in++; // the empty run of an absent one
  const sat_dsp_image *active = NULL;
  if (good) {
    outside(c, m);
    if (data[16]) {
      active = m->dsp.image;
      for (unsigned n = data[16]; active && n > 1; --n)
        active = active->next;
      good = active != NULL;
    }
    good = good && in == data + size && data[17] <= 1 && sane(c);
  }
  if (good && commit) {
    c->board.dsp.active = active;
    if (data[17])
      c->cd.buffered = &m->cd->data_port;
    sat_video *v = m->video;
    c->video.reference = v->reference;
    c->video.defer = v->defer;
    *m = c->board;
    *m->cd = c->cd;
    part live[PARTS];
    parts(m, live);
    for (unsigned i = 2; i < 5; ++i)
      memcpy(live[i].at, p[i].at, p[i].size);
    if (expansion)
      memcpy(m->expansion, expansion, SAT_EXPANSION_SIZE);
    v->noted = 0;
    memset(v->early, 0, sizeof v->early);
    if (v->buffers)
      v->buffers(v->buffers_context, v, SAT_BUFFER_LOST);
    v->followed = 0;
    v->colored = 0;
    v->logged = 0;
    if (m->synth) {
      *m->synth = c->synth;
      m->synth->count = 0; // sound already handed over belongs to the time left behind
    }
  }
  free(expansion);
  free(c);
  return good ? NULL : "the save state is damaged";
}
