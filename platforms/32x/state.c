#include "state.h"
#include "genesis_snapshot.h"
#include "segarecomp/codegen/c11/runtime/state_pack.h"
#include <stdlib.h>

enum { VERSION = 1, HEAD = 96, PARTS = 4, MAX_PICTURE = 352 * 256 * 2, LINE = GENESIS_NTSC_MASTER_TICKS_PER_LINE };
static const uint64_t kGap = 1u << 26;             // SH-2 cycles a processor may be away from the machine's time
static const uint64_t kLongest = UINT64_C(1) << 46; // master clocks: fifteen days of play

// The adapter and its processors. The pictures between them and the sound belong to the host.
typedef struct {
  s32x_cpu cpu[2];
  uint8_t rest[offsetof(s32x_machine, region) - offsetof(s32x_machine, sdram)];
} board;

// Sound made and not yet handed over, oldest first, and a few counters.
typedef struct {
  int16_t pwm[S32X_AUDIO_RING][2], genesis[GENESIS_MIXER_RING_FRAMES][2];
  uint64_t audio_write, audio_mark, frames, ignored;
  int64_t audio_sum[2];
  uint32_t pwm_waiting, genesis_waiting, ignored_first, unknown;
} notes;

typedef struct {
  board b;
  notes n;
} copy;

static const size_t kSizes[PARTS] = {sizeof(s32x_cpu) * 2, offsetof(s32x_machine, region) - offsetof(s32x_machine, sdram), sizeof(notes),
                                     sizeof(s32x_machine)};

static s32x_machine *machine(void) { return calloc(1, sizeof(s32x_machine)); }

// The saved part of `c` as a machine again, for reading its members by name.
static void spread(s32x_machine *m, const copy *c) {
  memcpy(m->cpu, c->b.cpu, sizeof m->cpu);
  memcpy((uint8_t *)m + offsetof(s32x_machine, sdram), c->b.rest, sizeof c->b.rest);
}

// What points somewhere is not in a state. Connected again when one is loaded.
static void disconnect(s32x_cpu cpu[2]) {
  for (unsigned i = 0; i < 2; ++i) {
    sh2_state *s = &cpu[i].cpu;
    cpu[i].m = 0, cpu[i].span = 0, s->ctx = 0;
    s->bus = 0, s->matches = 0, s->update_byte = 0, s->read_pair = 0, s->frame = 0;
  }
}

static int known(const s32x_program *p, uint32_t image) {
  for (unsigned i = 0; i < p->code_count; ++i)
    if (p->code[i].id == image)
      return 1;
  return 0;
}

// A checksum is no proof of origin: whatever is used as an index or a length, or has to be caught up
// with, must be in range. `m` holds the saved part only.
static int sane(const s32x_machine *m, const notes *n, const s32x_program *p) {
  static const uint64_t hz = UINT64_C(53693175) * 3;
  if (!m->line || m->line > kLongest / LINE || m->now != m->line * LINE || m->until != m->now || m->line % GENESIS_NTSC_LINES_PER_FRAME != S32X_HEIGHT)
    return 0; // a state is taken where a picture ends
  const uint64_t cycle = s32x_cycles(m->now), sound = cycle * 7;
  for (unsigned i = 0; i < 2; ++i) {
    const s32x_cpu *c = &m->cpu[i];
    const uint64_t time = s32x_time(c);
    if (c->id != (int)i || (c->running != 0 && c->running != 1) || c->bindings > S32X_BINDINGS || c->wait > kGap || c->cpu.wait_states ||
        c->cpu.cycles > time || time < cycle || time - cycle > kGap || c->cpu.multiplier_busy > 64)
      return 0;
    if (c->running && (c->frt_at > time || time - c->frt_at > kGap || c->wdt_at > time || time - c->wdt_at > kGap))
      return 0;
    for (unsigned k = 0; k < c->bindings; ++k)
      if (!known(p, c->bound[k].image))
        return 0;
    for (unsigned k = 0; k < 2; ++k)
      if (c->dma[k].tcr > 0xffffff)
        return 0;
  }
  if (m->regs[2] > 3 || m->select > 1 || m->select_next > 1 || m->fifo_at >= S32X_FIFO || m->fifo_count > S32X_FIFO || m->pwm_count[0] > 3 ||
      m->pwm_count[1] > 3 || m->pwm_timer > 16 || m->pwm_next > cycle + kGap || m->main_space > p->space_count)
    return 0;
  // The sound so far ends inside the window it says it is in.
  static const int64_t most = INT64_C(1) << 40;
  if (n->pwm_waiting > S32X_AUDIO_RING || n->genesis_waiting > GENESIS_MIXER_RING_FRAMES || n->pwm_waiting > n->audio_write ||
      n->audio_write > kLongest / 1024 || n->audio_mark > sound || sound - n->audio_mark > 7 * kGap)
    return 0;
  if (n->audio_mark < (n->audio_write * hz + S32X_RATE - 1) / S32X_RATE || n->audio_mark >= ((n->audio_write + 1) * hz + S32X_RATE - 1) / S32X_RATE)
    return 0;
  for (unsigned i = 0; i < 2; ++i)
    if (n->audio_sum[i] > most || n->audio_sum[i] < -most)
      return 0;
  return 1;
}

static GenesisSnapshotMachine genesis(s32x_sound *s) {
  return (GenesisSnapshotMachine){.runtime = s->m->genesis, .z80 = &s->z80, .audio = &s->audio};
}

static GenesisSnapshotIdentity identity(const uint8_t program[32]) {
  GenesisSnapshotIdentity id;
  memset(&id, 0, sizeof id);
  memcpy(id.source_sha256, program, 32);
  return id;
}

// 0 magic, 8 version, 12 size of the Genesis part, 16 picture width and height, 24 master clock,
// 32 program, 64 sizes of the structures, 88 checksum; then the picture and the packed parts
static void layout(uint8_t sizes[24]) {
  memset(sizes, 0, 24);
  for (unsigned i = 0; i < PARTS; ++i)
    state_put(sizes + 4 * i, kSizes[i], 4);
}

const char *s32x_state_save(s32x_sound *s, const uint8_t program[32], unsigned width, unsigned height, const uint8_t *picture,
                            uint8_t **data, uint32_t *size) {
  const s32x_machine *m = s->m;
  if (m->end)
    return "the game has stopped";
  if (!picture || !width || !height || (size_t)width * height * 2 > MAX_PICTURE)
    picture = 0, width = height = 0;
  const GenesisSnapshotMachine part = genesis(s);
  const GenesisSnapshotIdentity id = identity(program);
  GenesisSnapshotBuffer inner = {0, 0};
  const GenesisSnapshotStatus status = genesis_snapshot_capture(&part, &id, 0, &inner);
  if (status != GENESIS_SNAPSHOT_OK)
    return genesis_snapshot_status_text(status);
  const size_t image = (size_t)width * height * 2;
  const char *why = "the computer is short of memory";
  copy *c = calloc(1, sizeof *c);
  s32x_machine *seen = machine();
  uint32_t *table = malloc(4096 * sizeof *table);
  uint8_t *out = malloc(HEAD + image + state_bound(inner.size) + state_bound(sizeof c->b.cpu) + state_bound(sizeof c->b.rest) + state_bound(sizeof c->n));
  if (!c || !seen || !table || !out)
    goto done;
  memcpy(c->b.cpu, m->cpu, sizeof c->b.cpu);
  disconnect(c->b.cpu);
  memcpy(c->b.rest, (const uint8_t *)m + offsetof(s32x_machine, sdram), sizeof c->b.rest);
  memset(c->b.rest + offsetof(s32x_machine, budget) - offsetof(s32x_machine, sdram), 0, sizeof m->budget);
  notes *n = &c->n;
  const GenesisMixer *mixer = &s->audio.mixer;
  why = "this machine cannot be saved now";
  if (m->audio_write - m->audio_read > S32X_AUDIO_RING)
    goto done;
  n->pwm_waiting = (uint32_t)(m->audio_write - m->audio_read);
  for (uint32_t i = 0; i < n->pwm_waiting; ++i)
    memcpy(n->pwm[i], m->audio[(m->audio_read + i) % S32X_AUDIO_RING], sizeof *n->pwm);
  n->genesis_waiting = genesis_mixer_ring_available(mixer);
  for (uint32_t i = 0; i < n->genesis_waiting; ++i)
    memcpy(n->genesis[i], mixer->ring[(mixer->ring_read + i) % GENESIS_MIXER_RING_FRAMES], sizeof *n->genesis);
  n->audio_write = m->audio_write, n->audio_mark = m->audio_mark;
  memcpy(n->audio_sum, m->audio_sum, sizeof n->audio_sum);
  n->frames = m->frames, n->ignored = m->ignored, n->ignored_first = m->ignored_first, n->unknown = s->unknown;
  spread(seen, c);
  if (!sane(seen, n, m->program))
    goto done;
  memset(out, 0, HEAD);
  memcpy(out, "S32XSTAT", 8);
  state_put(out + 8, VERSION, 4);
  state_put(out + 12, inner.size, 4);
  state_put(out + 16, width, 2);
  state_put(out + 18, height, 2);
  state_put(out + 24, m->now, 8);
  memcpy(out + 32, program, 32);
  layout(out + 64);
  if (image)
    memcpy(out + HEAD, picture, image);
  uint8_t *end = out + HEAD + image;
  end = state_pack(inner.data, inner.size, end, table);
  end = state_pack((const uint8_t *)c->b.cpu, sizeof c->b.cpu, end, table);
  end = state_pack(c->b.rest, sizeof c->b.rest, end, table);
  end = state_pack((const uint8_t *)n, sizeof *n, end, table);
  *size = (uint32_t)(end - out);
  state_put(out + 88, state_mix(out, 88) ^ state_mix(out + HEAD, *size - HEAD), 8);
  uint8_t *exact = realloc(out, *size);
  *data = exact ? exact : out;
  out = 0;
  why = 0;
done:
  free(out), free(table), free(seen), free(c);
  genesis_snapshot_buffer_free(&inner);
  return why;
}

const char *s32x_state_read(const uint8_t *data, size_t size, s32x_state_info *info) {
  if (!data || size < HEAD || size > UINT32_MAX || memcmp(data, "S32XSTAT", 8))
    return "this is not a 32X save state";
  if (state_get(data + 8, 4) != VERSION)
    return "made by another version of Segarecomp";
  const unsigned width = (unsigned)state_get(data + 16, 2), height = (unsigned)state_get(data + 18, 2);
  const size_t image = (size_t)width * height * 2;
  if (image > MAX_PICTURE || image > size - HEAD || state_get(data + 88, 8) != (state_mix(data, 88) ^ state_mix(data + HEAD, size - HEAD)))
    return "the save state is damaged";
  if (info) {
    info->master = state_get(data + 24, 8);
    info->width = width, info->height = height;
    info->picture = image ? data + HEAD : 0;
  }
  return 0;
}

const char *s32x_state_load(s32x_sound *s, const uint8_t program[32], const uint8_t *data, size_t size, int commit) {
  s32x_machine *m = s->m;
  s32x_state_info info;
  const char *why = s32x_state_read(data, size, &info);
  uint8_t sizes[24];
  if (why)
    return why;
  layout(sizes);
  if (memcmp(data + 32, program, 32) || memcmp(data + 64, sizes, sizeof sizes))
    return "made by another build of this game";
  const uint32_t length = (uint32_t)state_get(data + 12, 4);
  if (!length || length > GENESIS_SNAPSHOT_MAX_FILE_BYTES)
    return "the save state is damaged";
  copy *c = calloc(1, sizeof *c);
  s32x_machine *seen = machine();
  uint8_t *inner = malloc(length);
  why = "the computer is short of memory";
  if (!c || !seen || !inner)
    goto done;
  why = "the save state is damaged";
  const uint8_t *in = data + HEAD + (size_t)info.width * info.height * 2, *end = data + size;
  if (!state_unpack(&in, end, inner, length) || !state_unpack(&in, end, (uint8_t *)c->b.cpu, sizeof c->b.cpu) ||
      !state_unpack(&in, end, c->b.rest, sizeof c->b.rest) || !state_unpack(&in, end, (uint8_t *)&c->n, sizeof c->n) || in != end)
    goto done;
  const notes *n = &c->n;
  spread(seen, c);
  if (seen->now != info.master || !sane(seen, n, m->program))
    goto done;
  const GenesisSnapshotMachine part = genesis(s);
  const GenesisSnapshotIdentity id = identity(program);
  GenesisSnapshotInfo header;
  GenesisSnapshotStatus status = genesis_snapshot_validate(&part, &id, inner, length, &header);
  if (status != GENESIS_SNAPSHOT_OK) {
    why = genesis_snapshot_status_text(status);
    goto done;
  }
  // The 68000 ends a slice with its last instruction, a little late.
  if (header.guest_master_ticks < seen->now || header.guest_master_ticks - seen->now > 4 * GENESIS_NTSC_MASTER_TICKS_PER_FRAME)
    goto done;
  why = 0;
  if (!commit)
    goto done;
  // The one step that may still fail comes first, and changes nothing then.
  status = genesis_snapshot_restore(&part, &id, inner, length);
  if (status != GENESIS_SNAPSHOT_OK) {
    why = genesis_snapshot_status_text(status);
    goto done;
  }
  const uint64_t budget = m->budget;
  spread(m, c);
  for (unsigned i = 0; i < 2; ++i)
    s32x_cpu_connect(&m->cpu[i], m);
  s32x_vectors(m); // they follow from the registers
  m->budget = budget;
  m->frames = n->frames, m->ignored = n->ignored, m->ignored_first = n->ignored_first, s->unknown = n->unknown;
  m->audio_write = n->audio_write, m->audio_mark = n->audio_mark, m->audio_read = n->audio_write - n->pwm_waiting;
  memcpy(m->audio_sum, n->audio_sum, sizeof m->audio_sum);
  for (uint32_t i = 0; i < n->pwm_waiting; ++i)
    memcpy(m->audio[(m->audio_read + i) % S32X_AUDIO_RING], n->pwm[i], sizeof *n->pwm);
  GenesisMixer *mixer = &s->audio.mixer;
  mixer->ring_read = 0, mixer->ring_write = n->genesis_waiting;
  memcpy(mixer->ring, n->genesis, n->genesis_waiting * sizeof *n->genesis);
  m->end = S32X_RUNNING;
  m->end_pc = m->end_address = m->end_detail = m->end_cpu = 0;
done:
  free(inner), free(seen), free(c);
  return why;
}
