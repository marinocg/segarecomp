/* SEG-148-T005/T007 (ADR 0329): see scd_mod_scheduler.h. Strict C11. */
#include "scd_mod_scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The ABI 2 service functions carry no context pointer: the scheduler whose callback is running, set only for the duration of that callback. */
static ScdModScheduler *g_current = NULL;

#define PHASE_BIT(p) (UINT32_C(1) << (p))
#define VALID_PHASES (PHASE_BIT(SEGA_MOD_PHASE_RESET) | PHASE_BIT(SEGA_MOD_PHASE_FRAME_BEGIN) | PHASE_BIT(SEGA_MOD_PHASE_INPUT) | PHASE_BIT(SEGA_MOD_PHASE_POST_INPUT) | \
                      PHASE_BIT(SEGA_MOD_PHASE_FRAME_END) | PHASE_BIT(SEGA_MOD_PHASE_RENDER))
#define READ_PHASES (VALID_PHASES & ~PHASE_BIT(SEGA_MOD_PHASE_RENDER))
#define WRITE_PHASES (PHASE_BIT(SEGA_MOD_PHASE_FRAME_BEGIN) | PHASE_BIT(SEGA_MOD_PHASE_POST_INPUT) | PHASE_BIT(SEGA_MOD_PHASE_FRAME_END))
#define AUDIO_COMMAND_PHASES WRITE_PHASES /* audio.command.send: the phases that may write guest memory */
#define AUDIO_EVENT_PHASES (PHASE_BIT(SEGA_MOD_PHASE_FRAME_END) | PHASE_BIT(SEGA_MOD_PHASE_RENDER))
#define INPUT_READ_PHASES (PHASE_BIT(SEGA_MOD_PHASE_FRAME_BEGIN) | PHASE_BIT(SEGA_MOD_PHASE_INPUT) | PHASE_BIT(SEGA_MOD_PHASE_POST_INPUT))

static uint64_t cap_bit(unsigned id) { return UINT64_C(1) << (id % 64U); }

void scd_mod_scheduler_supported(uint64_t out[2]) {
  out[0] = cap_bit(SEGA_MOD_CAP_OUTPUT_RUMBLE) | cap_bit(SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM) | cap_bit(SEGA_MOD_CAP_HOST_LOG) | cap_bit(SEGA_MOD_CAP_FRAME_WORK_RAM) | cap_bit(SEGA_MOD_CAP_MEMORY_READ) | cap_bit(SEGA_MOD_CAP_MEMORY_WRITE) | cap_bit(SEGA_MOD_CAP_INPUT_READ) |
           cap_bit(SEGA_MOD_CAP_STATE_MOD) | cap_bit(SEGA_MOD_CAP_INPUT_INTERCEPT) | cap_bit(SEGA_MOD_CAP_AUDIO_COMMAND_SEND) |
           cap_bit(SEGA_MOD_CAP_AUDIO_EVENT_READ) | cap_bit(SEGA_MOD_CAP_OVERLAY_RGBA) | cap_bit(SEGA_MOD_CAP_SCENERY_WORDS) | cap_bit(SEGA_MOD_CAP_FRAME_VDP) | /* these three need the presentation adapter (attach) */
           cap_bit(SEGA_MOD_CAP_FRAME_WORD_RAM) | cap_bit(SEGA_MOD_CAP_FRAME_SUB_RAM);
  out[1] = 0;
}

uint32_t scd_mod_space_bytes(uint32_t space) {
  switch (space) {
    case SEGA_SCD_SPACE_MAIN_WORK_RAM: return SCD_WORK_RAM_BYTES;
    case SEGA_SCD_SPACE_MAIN_WORD_RAM: return SCD_WORD_RAM_BYTES;
    case SEGA_SCD_SPACE_SUB_PRG_RAM: return SCD_PRG_RAM_BYTES;
    case SEGA_SCD_SPACE_GATE_COMM: return SEGA_SCD_GATE_COMM_BYTES;
    case SEGA_SCD_SPACE_SUB_WORD_RAM: return SCD_WORD_RAM_BYTES;
    default: break;
  }
  return 0U;
}

static const char *phase_name(uint32_t phase) {
  switch (phase) {
    case SEGA_MOD_PHASE_RESET: return "reset";
    case SEGA_MOD_PHASE_FRAME_BEGIN: return "frame-begin";
    case SEGA_MOD_PHASE_INPUT: return "input";
    case SEGA_MOD_PHASE_POST_INPUT: return "post-input";
    case SEGA_MOD_PHASE_FRAME_END: return "frame-end";
    case SEGA_MOD_PHASE_RENDER: return "render";
    default: break;
  }
  return "";
}

static const char *status_cause(int status) {
  static const char *const kClass[] = {"ok", "capability", "space", "range", "alignment", "readonly", "owner", "budget", "phase", "audio-target", "audio-name"};
  return status > 0 && status <= SEGA_MOD_E_AUDIO_NAME ? kClass[status] : "range";
}

static int granted(const ScdModScheduler *s, unsigned id) { return sega_mod_is_granted(&s->host, id); }

static void emit(ScdModScheduler *s, const char *line) {
  if (s->config.log_sink != NULL) s->config.log_sink(s->config.log_context, line, (uint32_t)strlen(line));
}

/* The first violation of a callback is its fault; the status goes back to the caller as well. */
static int violation(ScdModScheduler *s, int status) {
  if (s->fault_status == SEGA_MOD_OK) s->fault_status = status;
  return status;
}

/* ---- guest memory --------------------------------------------------------------------------------------------------------------------------------------------------------- */

/* Does the main processor own byte `offset` of main Word RAM under Word RAM mode `mode`? */
static int word_ram_owned(uint32_t mode, uint32_t offset) {
  if (mode & SCD_MODE_1M) return offset < SCD_WORD_RAM_BYTES / 2U; /* main sees one 128 KiB bank */
  return (mode & SCD_MODE_RET) != 0;
}

/* Does the main processor own byte `offset` of `space` at this boundary? Pure: nothing is synchronised, nothing changes (contract: mod-platform-adapters.md section 3.3). */
static int owned(const ScdMachine *m, uint32_t space, uint32_t offset) {
  if (space == SEGA_SCD_SPACE_MAIN_WORD_RAM) return word_ram_owned(m->ga.mode, offset);
  if (space == SEGA_SCD_SPACE_SUB_PRG_RAM) return m->ga.prg_window != 0U && (offset >> 17) == m->ga.prg_bank;
  return 1;
}

static uint8_t byte_at(const ScdMachine *m, uint32_t space, uint32_t offset) {
  if (space == SEGA_SCD_SPACE_MAIN_WORK_RAM) return m->work_ram[offset];
  if (space == SEGA_SCD_SPACE_MAIN_WORD_RAM)
    return m->word_ram[(m->ga.mode & SCD_MODE_1M) ? scd_word_ram_main_bank_physical(m, offset) : offset];
  if (space == SEGA_SCD_SPACE_SUB_PRG_RAM) return m->prg_ram[offset];
  if (offset == 0U) return m->ga.main_flag;
  if (offset == 1U) return m->ga.sub_flag;
  {
    const uint16_t word = offset < 18U ? m->ga.comcmd[(offset - 2U) / 2U] : m->ga.comstat[(offset - 18U) / 2U];
    return (uint8_t)((offset & 1U) ? word : word >> 8);
  }
}

static int in_declared_range(const ScdModScheduler *s, uint32_t space, uint32_t offset, uint32_t width, uint32_t mode) {
  uint32_t i;
  for (i = 0U; i < s->config.range_count; ++i) {
    const ScdModRange *r = &s->ranges[i];
    if (r->space == space && (r->modes & mode) != 0U && offset >= r->offset && (uint64_t)offset + width <= (uint64_t)r->offset + r->length) return 1;
  }
  return 0;
}

static int width_ok(uint32_t width) { return width == 1U || width == 2U || width == 4U; }

static int word_snapshot_range(const ScdModRange *r) { return r->space == SEGA_SCD_SPACE_MAIN_WORD_RAM && (r->modes & SCD_MOD_ACCESS_READ) != 0U; }

/* SEG-148-T015 (ADR 0358): the frame-coherent Word RAM copy of `render`, taken right after frame-end of frame `frame` (the point of the work-RAM render copy). Only the bytes main owns NOW are copied
 * (2M: all or nothing, by RET; 1M: main's 128 KiB bank, through main's own view); the others keep stale bytes that no read ever returns, because every read checks the ownership of this instant
 * (word_snap_mode). It reads the machine's memory and nothing else: no device is synchronised, nothing changes. */
static void snapshot_word_ram(ScdModScheduler *s, uint64_t frame) {
  const ScdMachine *m = s->machine;
  uint32_t i, k;
  int unowned = 0;
  if (!granted(s, SEGA_MOD_CAP_FRAME_WORD_RAM)) return;
  for (i = 0U; i < s->config.range_count; ++i) {
    const ScdModRange *r = &s->ranges[i];
    uint8_t *dst = &s->word_snap[s->word_snap_base[i]];
    if (!word_snapshot_range(r)) continue;
    if (!(m->ga.mode & SCD_MODE_1M)) {
      if (m->ga.mode & SCD_MODE_RET) memcpy(dst, &m->word_ram[r->offset], r->length);
      else unowned = 1;
      continue;
    }
    for (k = 0U; k < r->length; ++k) {
      if (word_ram_owned(m->ga.mode, r->offset + k)) dst[k] = byte_at(m, SEGA_SCD_SPACE_MAIN_WORD_RAM, r->offset + k);
      else unowned = 1;
    }
  }
  s->word_snap_mode = m->ga.mode;
  s->word_snap_frame = frame;
  s->word_snap_valid = 1U;
  ++s->word_snaps;
  if (unowned) ++s->word_snaps_unowned;
}

static int sub_snapshot_range(const ScdModRange *r) {
  return (r->space == SEGA_SCD_SPACE_SUB_PRG_RAM || r->space == SEGA_SCD_SPACE_SUB_WORD_RAM) && (r->modes & SCD_MOD_ACCESS_READ) != 0U;
}

/* ADR 0405 (frame.sub_ram): the sub-CPU memory copy of `render`, taken at the same point. A host copy: whichever processor holds the bus, nothing is synchronised and nothing changes. Word RAM is copied
 * only in 2M mode (the layout the sub addresses at $80000); in 1M mode its ranges are unavailable for that frame. */
static void snapshot_sub_ram(ScdModScheduler *s, uint64_t frame) {
  const ScdMachine *m = s->machine;
  uint32_t i;
  if (!granted(s, SEGA_MOD_CAP_FRAME_SUB_RAM)) return;
  for (i = 0U; i < s->config.range_count; ++i) {
    const ScdModRange *r = &s->ranges[i];
    if (!sub_snapshot_range(r)) continue;
    if (r->space == SEGA_SCD_SPACE_SUB_PRG_RAM) memcpy(&s->sub_snap[s->sub_snap_base[i]], &m->prg_ram[r->offset], r->length);
    else if (!(m->ga.mode & SCD_MODE_1M)) memcpy(&s->sub_snap[s->sub_snap_base[i]], &m->word_ram[r->offset], r->length);
  }
  s->sub_snap_word = (uint8_t)!(m->ga.mode & SCD_MODE_1M);
  s->sub_snap_frame = frame;
  s->sub_snap_valid = 1U;
}

/* As word_snapshot_read: -1 = unavailable this frame (no fault). */
static int sub_snapshot_read(ScdModScheduler *s, uint32_t space, uint32_t offset, uint32_t width, uint32_t *value) {
  uint32_t i, k, result = 0U;
  if (value == NULL || !width_ok(width)) return violation(s, SEGA_MOD_E_RANGE);
  if (width > 1U && (offset & 1U) != 0U) return violation(s, SEGA_MOD_E_ALIGNMENT);
  if ((uint64_t)offset + width > scd_mod_space_bytes(space)) return violation(s, SEGA_MOD_E_RANGE);
  for (i = 0U; i < s->config.range_count; ++i) {
    const ScdModRange *r = &s->ranges[i];
    if (r->space != space || !sub_snapshot_range(r) || offset < r->offset || (uint64_t)offset + width > (uint64_t)r->offset + r->length) continue;
    if (!s->sub_snap_valid || s->sub_snap_frame != s->frame || (space == SEGA_SCD_SPACE_SUB_WORD_RAM && !s->sub_snap_word)) return -1;
    for (k = 0U; k < width; ++k) result = (result << 8) | s->sub_snap[s->sub_snap_base[i] + (offset - r->offset) + k];
    *value = result;
    return SEGA_MOD_OK;
  }
  return violation(s, SEGA_MOD_E_RANGE); /* outside every declared range */
}

/* A `render` read of main Word RAM (frame.word_ram): from the copy of THIS callback's frame only. Returns SEGA_MOD_OK, a fault status (through violation), or -1 when the bytes are unavailable: not owned
 * by main when the copy was taken, or no copy of this frame exists (a restore before the next onset). Unavailability is reported to the provider as SEGA_MOD_E_NOT_OWNER WITHOUT a fault (the provider declines
 * what it cannot draw); it never reads through another owner. */
static int word_snapshot_read(ScdModScheduler *s, uint32_t offset, uint32_t width, uint32_t *value) {
  uint32_t i, k, result = 0U;
  if (value == NULL || !width_ok(width)) return violation(s, SEGA_MOD_E_RANGE);
  if (width > 1U && (offset & 1U) != 0U) return violation(s, SEGA_MOD_E_ALIGNMENT);
  if ((uint64_t)offset + width > SCD_WORD_RAM_BYTES) return violation(s, SEGA_MOD_E_RANGE);
  for (i = 0U; i < s->config.range_count; ++i) {
    const ScdModRange *r = &s->ranges[i];
    if (!word_snapshot_range(r) || offset < r->offset || (uint64_t)offset + width > (uint64_t)r->offset + r->length) continue;
    if (!s->word_snap_valid || s->word_snap_frame != s->frame || !word_ram_owned(s->word_snap_mode, offset) || !word_ram_owned(s->word_snap_mode, offset + width - 1U)) return -1;
    for (k = 0U; k < width; ++k) result = (result << 8) | s->word_snap[s->word_snap_base[i] + (offset - r->offset) + k];
    *value = result;
    return SEGA_MOD_OK;
  }
  return violation(s, SEGA_MOD_E_RANGE); /* outside every declared range */
}

static int service_read(uint32_t space, uint32_t offset, uint32_t width, uint32_t *value) {
  ScdModScheduler *s = g_current;
  uint32_t i, result = 0U, bytes;
  int render;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  render = s->phase == SEGA_MOD_PHASE_RENDER;
  if (render && space == SEGA_SCD_SPACE_MAIN_WORD_RAM && granted(s, SEGA_MOD_CAP_FRAME_WORD_RAM)) { /* SEG-148-T015: the frame-coherent copy, never live memory (without the grant: the space fault, unchanged) */
    const int status = word_snapshot_read(s, offset, width, value);
    return status == -1 ? SEGA_MOD_E_NOT_OWNER : status;
  }
  if (render && (space == SEGA_SCD_SPACE_SUB_PRG_RAM || space == SEGA_SCD_SPACE_SUB_WORD_RAM) && granted(s, SEGA_MOD_CAP_FRAME_SUB_RAM)) { /* ADR 0405: the copy, never live memory */
    const int status = sub_snapshot_read(s, space, offset, width, value);
    return status == -1 ? SEGA_MOD_E_NOT_OWNER : status;
  }
  if (render ? !granted(s, SEGA_MOD_CAP_FRAME_WORK_RAM) : !granted(s, SEGA_MOD_CAP_MEMORY_READ)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if (!render && (READ_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  bytes = scd_mod_space_bytes(space);
  if (bytes == 0U || space == SEGA_SCD_SPACE_SUB_WORD_RAM || (render && space != SEGA_SCD_SPACE_MAIN_WORK_RAM)) return violation(s, SEGA_MOD_E_SPACE);
  if (!render && (s->config.memory_spaces_read & (UINT32_C(1) << space)) == 0U) return violation(s, SEGA_MOD_E_CAPABILITY); /* each space has its own capability */
  if (value == NULL || !width_ok(width)) return violation(s, SEGA_MOD_E_RANGE);
  if (width > 1U && (offset & 1U) != 0U) return violation(s, SEGA_MOD_E_ALIGNMENT);
  if ((uint64_t)offset + width > bytes) return violation(s, SEGA_MOD_E_RANGE);
  if (!render && !in_declared_range(s, space, offset, width, SCD_MOD_ACCESS_READ)) return violation(s, SEGA_MOD_E_RANGE);
  if (!render && !(space == SEGA_SCD_SPACE_SUB_PRG_RAM && granted(s, SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM)) && (!owned(s->machine, space, offset) || !owned(s->machine, space, offset + width - 1U))) return violation(s, SEGA_MOD_E_NOT_OWNER);
  if (render && !s->render_ram_valid) return violation(s, SEGA_MOD_E_PHASE);
  for (i = 0U; i < width; ++i) result = (result << 8) | (uint32_t)(render ? s->render_ram[offset + i] : byte_at(s->machine, space, offset + i));
  if (!render) { /* a callback reads its own staged writes */
    uint32_t w;
    for (w = 0U; w < s->staged_count; ++w) {
      const ScdModStagedWrite *st = &s->staged[w];
      uint32_t k;
      if (st->space != space) continue;
      for (k = 0U; k < st->width; ++k) {
        const uint32_t at = st->offset + k;
        if (at >= offset && at < offset + width) {
          const uint32_t shift = 8U * (width - 1U - (at - offset));
          result = (result & ~(UINT32_C(0xFF) << shift)) | (((st->value >> (8U * (st->width - 1U - k))) & 0xFFU) << shift);
        }
      }
    }
  }
  *value = result;
  return SEGA_MOD_OK;
}

/* One budgeted staged write: a guest write of `mem.write` and an audio command are the same thing from here on. */
static int stage_write(ScdModScheduler *s, uint32_t space, uint32_t offset, uint32_t width, uint32_t value) {
  ScdModStagedWrite *w;
  if (s->staged_count >= SCD_MOD_WRITE_OPS_MAX || s->staged_bytes + width > SCD_MOD_WRITE_BYTES_MAX) return violation(s, SEGA_MOD_E_BUDGET);
  w = &s->staged[s->staged_count++];
  w->space = space;
  w->offset = offset;
  w->width = width;
  w->value = value;
  s->staged_bytes += width;
  return SEGA_MOD_OK;}

static int service_write(uint32_t space, uint32_t offset, uint32_t width, uint32_t value) {
  ScdModScheduler *s = g_current;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_MEMORY_WRITE) && !granted(s, SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if ((WRITE_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  if (scd_mod_space_bytes(space) == 0U) return violation(s, SEGA_MOD_E_SPACE);
  if (space != SEGA_SCD_SPACE_MAIN_WORK_RAM && !(space == SEGA_SCD_SPACE_SUB_PRG_RAM && granted(s, SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM))) return violation(s, SEGA_MOD_E_READONLY);
  if ((s->config.memory_spaces_write & (UINT32_C(1) << space)) == 0U) return violation(s, SEGA_MOD_E_CAPABILITY);
  if (!width_ok(width) || (width < 4U && (value >> (8U * width)) != 0U)) return violation(s, SEGA_MOD_E_RANGE);
  if (width > 1U && (offset & 1U) != 0U) return violation(s, SEGA_MOD_E_ALIGNMENT);
  if ((uint64_t)offset + width > scd_mod_space_bytes(space) || !in_declared_range(s, space, offset, width, SCD_MOD_ACCESS_WRITE)) return violation(s, SEGA_MOD_E_RANGE);
  return stage_write(s, space, offset, width, value);
}

/* ADR 0406 (output.rumble): staged per port and committed with the callback; presentation-only. */
static int service_rumble(uint32_t port, uint32_t low, uint32_t high, uint32_t duration_ms) {
  ScdModScheduler *s = g_current;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_OUTPUT_RUMBLE)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if ((WRITE_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  if (port < 1U || port > 2U || low > 0xFFFFU || high > 0xFFFFU || duration_ms > 2000U) return violation(s, SEGA_MOD_E_RANGE);
  s->staged_rumble[port - 1U][0] = low;
  s->staged_rumble[port - 1U][1] = high;
  s->staged_rumble[port - 1U][2] = duration_ms;
  s->staged_rumble_set[port - 1U] = 1U;
  return SEGA_MOD_OK;
}

static void rumble_send(ScdModScheduler *s, uint32_t port, uint32_t low, uint32_t high, uint32_t ms) {
  if (s->machine != NULL && s->machine->mod_rumble != NULL) s->machine->mod_rumble(s->machine->mod_rumble_ctx, port, low, high, ms);
}

/* Stops a rumble the mod may have left running (a fault, a restore, the end of the session). */
static void rumble_cancel(ScdModScheduler *s) {
  uint32_t i;
  for (i = 0U; i < 2U; ++i)
    if (s->rumble_live[i]) {
      s->rumble_live[i] = 0U;
      rumble_send(s, i + 1U, 0U, 0U, 0U);
    }
}

static void service_log(const char *ascii, uint32_t len) {
  ScdModScheduler *s = g_current;
  char *line;
  uint32_t i;
  if (s == NULL || !s->in_callback) return;
  if (!granted(s, SEGA_MOD_CAP_HOST_LOG)) {
    (void)violation(s, SEGA_MOD_E_CAPABILITY);
    return;
  }
  if (ascii == NULL && len != 0U) {
    (void)violation(s, SEGA_MOD_E_RANGE);
    return;
  }
  if (s->staged_log_count >= SCD_MOD_LOG_LINES_MAX) {
    (void)violation(s, SEGA_MOD_E_BUDGET);
    return;
  }
  if (len > SCD_MOD_LOG_LINE_BYTES) len = SCD_MOD_LOG_LINE_BYTES;
  line = s->staged_log[s->staged_log_count++];
  for (i = 0U; i < len; ++i) line[i] = (ascii[i] >= 0x20 && ascii[i] <= 0x7E) ? ascii[i] : '?';
  line[len] = '\0';
}

/* ---- the declared audio interface (SEG-145-T013). Names resolve only through the rows the package declared: no id, chip or driver protocol is known here. ---- */
/* One byte of main work RAM with this callback's staged writes applied in order (big-endian). */
static uint8_t staged_byte(const ScdModScheduler *s, uint32_t offset) {
  uint8_t value = s->machine->work_ram[offset];
  uint32_t i;
  for (i = 0U; i < s->staged_count; ++i) {
    const ScdModStagedWrite *w = &s->staged[i];
    if (w->space == SEGA_SCD_SPACE_MAIN_WORK_RAM && offset >= w->offset && offset < w->offset + w->width) value = (uint8_t)(w->value >> (8U * (w->width - 1U - (offset - w->offset))));
  }
  return value;
}

static int audio_name_is(const char *declared, const char *asked) { return strncmp(declared, asked, SEGA_MOD_AUDIO_NAME_BYTES) == 0; } /* declared names are NUL-terminated within the bound, so a longer `asked` never matches */

static int audio_command(const char *mapping, const char *name) {
  ScdModScheduler *s = g_current;
  uint32_t i;
  int declared = 0;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_AUDIO_COMMAND_SEND)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if ((AUDIO_COMMAND_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  if (name == NULL) return violation(s, SEGA_MOD_E_RANGE);
  for (i = 0U; i < s->audio_count; ++i) {
    const ScdModAudioRow *row = &s->audio[i];
    if (row->kind != SCD_MOD_AUDIO_COMMAND || !audio_name_is(row->mapping, mapping)) continue;
    declared = 1;
    if (audio_name_is(row->name, name)) return stage_write(s, row->space, row->offset, row->width, row->value);
  }
  return violation(s, declared ? SEGA_MOD_E_AUDIO_NAME : SEGA_MOD_E_AUDIO_TARGET);
}

static int service_audio_sfx(const char *name) { return audio_command("sfx", name); }
static int service_audio_music(const char *name) { return audio_command("music", name); }
static int service_audio_stop(void) { return audio_command("music", "stop"); }

static int service_audio_event(const char *mapping, char name_out[SEGA_MOD_AUDIO_NAME_BYTES]) {
  ScdModScheduler *s = g_current;
  uint32_t i, k;
  int declared = 0;
  if (name_out != NULL) memset(name_out, 0, SEGA_MOD_AUDIO_NAME_BYTES);
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_AUDIO_EVENT_READ)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if ((AUDIO_EVENT_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  if (mapping == NULL || name_out == NULL) return violation(s, SEGA_MOD_E_RANGE);
  for (i = 0U; i < s->audio_count; ++i) {
    const ScdModAudioRow *row = &s->audio[i];
    uint32_t value = 0U;
    if (row->kind != SCD_MOD_AUDIO_EVENT || !audio_name_is(row->mapping, mapping)) continue;
    declared = 1;
    if (s->phase == SEGA_MOD_PHASE_RENDER) {
      if (!s->audio_observed_valid) continue;
      value = s->audio_observed[i];
    } else {
      {
        uint32_t live = 0U; /* the live value with this callback's staged writes applied in order */
        for (k = 0U; k < row->width; ++k) live = (live << 8U) | staged_byte(s, row->offset + k);
        value = live;
      }
    }
    if (value == row->value) {
      memcpy(name_out, row->name, SEGA_MOD_AUDIO_NAME_BYTES);
      return SEGA_MOD_OK;
    }
  }
  return declared ? SEGA_MOD_OK : violation(s, SEGA_MOD_E_AUDIO_TARGET);
}

/* `render` observes a copy: the declared event locations only, taken after frame-end. */
static void observe_audio(ScdModScheduler *s, const uint8_t *ram) {
  uint32_t i, k;
  s->audio_observed_valid = 0U;
  if (!granted(s, SEGA_MOD_CAP_AUDIO_EVENT_READ) || ram == NULL) return;
  for (i = 0U; i < s->audio_count; ++i) {
    uint32_t value = 0U;
    if (s->audio[i].kind != SCD_MOD_AUDIO_EVENT) continue;
    for (k = 0U; k < s->audio[i].width; ++k) value = (value << 8U) | ram[s->audio[i].offset + k];
    s->audio_observed[i] = value;
  }
  s->audio_observed_valid = 1U;
}

static int bounded_name(const char *name) {
  uint32_t i;
  if (name == NULL) return 0;
  for (i = 0U; i < SEGA_MOD_AUDIO_NAME_BYTES; ++i) {
    if (name[i] == '\0') return i != 0U;
    if (name[i] < 0x21 || name[i] > 0x7E) return 0;
  }
  return 0;
}

/* Validates and copies the declared interface (defence in depth: the package layer checked the same). A required audio capability without a usable mapping is refused (E_AUDIO_TARGET); an optional one is
 * simply not granted: the capability is ABSENT, never a guess. */
static const char *attach_audio(ScdModScheduler *s, const ScdModConfig *config) {
  uint32_t i, j, kinds = 0U;
  if (config->audio_count > SCD_MOD_AUDIO_ENTRIES_MAX || (config->audio_count != 0U && config->audio == NULL)) return "E_AUDIO_MAPPING";
  for (i = 0U; i < config->audio_count; ++i) {
    const ScdModAudioEntry *e = &config->audio[i];
    ScdModAudioRow *row = &s->audio[s->audio_count];
    if (!bounded_name(e->mapping) || !bounded_name(e->name) || (e->kind != SCD_MOD_AUDIO_COMMAND && e->kind != SCD_MOD_AUDIO_EVENT) || e->space != SEGA_SCD_SPACE_MAIN_WORK_RAM ||
        !width_ok(e->width) || (e->width > 1U && (e->offset % e->width) != 0U) || (uint64_t)e->offset + e->width > SCD_WORK_RAM_BYTES || (e->width < 4U && (e->value >> (8U * e->width)) != 0U))
      return "E_AUDIO_MAPPING";
    if (e->kind == SCD_MOD_AUDIO_COMMAND && strcmp(e->mapping, "sfx") != 0 && strcmp(e->mapping, "music") != 0) return "E_AUDIO_MAPPING";
    for (j = 0U; j < s->audio_count; ++j) {
      const ScdModAudioRow *o = &s->audio[j];
      if (strcmp(o->mapping, e->mapping) != 0) continue;
      if (o->kind != e->kind || o->offset != e->offset || o->width != e->width || strcmp(o->name, e->name) == 0) return "E_AUDIO_MAPPING"; /* one mapping, one location, unique names */
    }
    if (!granted(s, e->kind == SCD_MOD_AUDIO_COMMAND ? SEGA_MOD_CAP_AUDIO_COMMAND_SEND : SEGA_MOD_CAP_AUDIO_EVENT_READ)) return "E_AUDIO_MAPPING";
    memcpy(row->mapping, e->mapping, strlen(e->mapping) + 1U);
    memcpy(row->name, e->name, strlen(e->name) + 1U);
    row->kind = e->kind;
    row->space = e->space;
    row->offset = e->offset;
    row->width = e->width;
    row->value = e->value;
    kinds |= e->kind;
    ++s->audio_count;
  }
  {
    const struct { uint32_t cap, kind; } needs[2] = {{SEGA_MOD_CAP_AUDIO_COMMAND_SEND, SCD_MOD_AUDIO_COMMAND}, {SEGA_MOD_CAP_AUDIO_EVENT_READ, SCD_MOD_AUDIO_EVENT}};
    for (i = 0U; i < 2U; ++i) {
      if ((kinds & needs[i].kind) != 0U || !granted(s, needs[i].cap)) continue;
      if ((config->required[0] & cap_bit(needs[i].cap)) != 0U) return "E_AUDIO_TARGET";
      s->host.granted[0] &= ~cap_bit(needs[i].cap);
    }
  }
  return NULL;
}

static int service_input_get(uint32_t port, uint32_t *buttons) {
  ScdModScheduler *s = g_current;
  uint32_t p;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_INPUT_READ)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if ((INPUT_READ_PHASES & PHASE_BIT(s->phase)) == 0U) return violation(s, SEGA_MOD_E_PHASE);
  if (buttons == NULL || port < 1U || port > 2U) return violation(s, SEGA_MOD_E_RANGE);
  p = port - 1U;
  if (s->phase == SEGA_MOD_PHASE_FRAME_BEGIN) *buttons = s->previous_final[p];
  else if (s->phase == SEGA_MOD_PHASE_INPUT) *buttons = s->staged_pad_set[p] ? s->staged_pad[p] : s->final_pad[p];
  else *buttons = s->final_pad[p];
  return SEGA_MOD_OK;
}

static int service_input_set(uint32_t port, uint32_t buttons) {
  ScdModScheduler *s = g_current;
  if (s == NULL || !s->in_callback) return SEGA_MOD_E_PHASE;
  if (!granted(s, SEGA_MOD_CAP_INPUT_INTERCEPT)) return violation(s, SEGA_MOD_E_CAPABILITY);
  if (s->phase != SEGA_MOD_PHASE_INPUT) return violation(s, SEGA_MOD_E_PHASE);
  if (port < 1U || port > 2U || buttons > 0xFFU) return violation(s, SEGA_MOD_E_RANGE);
  s->staged_pad[port - 1U] = (uint8_t)buttons;
  s->staged_pad_set[port - 1U] = 1U;
  return SEGA_MOD_OK;
}

void scd_mod_fault_current(const char *cause) {
  if (g_current != NULL && g_current->external_cause == NULL) g_current->external_cause = cause != NULL ? cause : "error";
}

/* ---- input interception ----------------------------------------------------------------------------------------------------------------------------------------------------- */

static uint16_t physical_pad(const ScdMachine *m, uint32_t p) { return m->input != NULL ? m->input->pad[p] : 0U; }

static void stop_intercepting(ScdModScheduler *s) {
  uint32_t p;
  if (!s->intercepting || s->machine == NULL) {
    s->intercepting = 0U;
    return;
  }
  s->intercepting = 0U;
  s->machine->pad_intercept = NULL;
  for (p = 0U; p < 2U; ++p) scd_vdp_set_pad(s->machine, p + 1U, physical_pad(s->machine, p));
}

static void intercept(ScdModScheduler *s) {
  uint32_t p;
  s->intercepting = 1U;
  s->machine->pad_intercept = s->guest_pad;
  for (p = 0U; p < 2U; ++p) scd_vdp_set_pad(s->machine, p + 1U, genesis_mod_pad_word(s->guest_pad[p], physical_pad(s->machine, p)));
}

/* ---- callbacks ----------------------------------------------------------------------------------------------------------------------------------------------------------------- */

/* Disables the mod. It writes no guest state: whoever calls it decides what happens to an active interception. */
static void record_fault(ScdModScheduler *s, const char *cause) {
  s->disabled = 1U;
  s->fault.faulted = 1U;
  s->fault.phase = s->phase;
  s->fault.frame = s->frame;
  (void)snprintf(s->fault.cause, sizeof s->fault.cause, "%s", cause);
  (void)snprintf(s->fault.text, sizeof s->fault.text, "E_MOD_FAULT cause=%s mod=%s phase=%s frame=%llu", s->fault.cause, s->mod_id, phase_name(s->phase), (unsigned long long)s->frame);
  emit(s, s->fault.text);
}

static void begin_callback(ScdModScheduler *s, uint32_t phase, uint64_t frame) {
  s->phase = phase;
  s->frame = frame;
  s->host.phase = phase;
  s->host.frame = frame;
  s->staged_count = 0U;
  s->staged_bytes = 0U;
  s->staged_log_count = 0U;
  s->staged_pad_set[0] = s->staged_pad_set[1] = 0U;
  s->staged_rumble_set[0] = s->staged_rumble_set[1] = 0U;
  s->fault_status = SEGA_MOD_OK;
  s->external_cause = NULL;
  s->in_callback = 1U;
  g_current = s;
}

static void sha_u32(GenesisSha256 *sha, uint32_t v) {
  uint8_t b[4];
  unsigned i;
  for (i = 0U; i < 4U; ++i) b[i] = (uint8_t)(v >> (8U * i));
  genesis_sha256_update(sha, b, 4U);
}
static void sha_u64(GenesisSha256 *sha, uint64_t v) {
  sha_u32(sha, (uint32_t)v);
  sha_u32(sha, (uint32_t)(v >> 32));
}

static void finish_callback(ScdModScheduler *s, int provider_failed) {
  uint32_t i, b;
  s->in_callback = 0U;
  g_current = NULL;
  ++s->callbacks_run;
  if (s->fault_status != SEGA_MOD_OK || s->external_cause != NULL || provider_failed) { /* every staged effect is discarded; the mod is disabled for the session */
    rumble_cancel(s);
    stop_intercepting(s); /* the guest goes on with the physical pads (a callback fault happens at an input boundary of the machine) */
    record_fault(s, s->fault_status != SEGA_MOD_OK ? status_cause(s->fault_status) : s->external_cause != NULL ? s->external_cause : "provider");
    return;
  }
  for (i = 0U; i < s->staged_count; ++i) { /* atomic commit in staging order */
    const ScdModStagedWrite *w = &s->staged[i];
    uint8_t *const memory = w->space == SEGA_SCD_SPACE_SUB_PRG_RAM ? s->machine->prg_ram : s->machine->work_ram;
    for (b = 0U; b < w->width; ++b) memory[w->offset + b] = (uint8_t)(w->value >> (8U * (w->width - 1U - b)));
    /* code images stay honest: a changed byte is seen exactly like a guest write */
    if (w->space == SEGA_SCD_SPACE_SUB_PRG_RAM) SCD_OVERLAY_NOTE_WRITE(s->machine, SCD_MEMORY_PRG, w->offset, w->width);
    else SCD_OVERLAY_NOTE_WRITE(s->machine, SCD_MEMORY_WORK, w->offset, w->width);
    sha_u64(&s->write_stream, s->frame);
    sha_u32(&s->write_stream, s->phase);
    sha_u32(&s->write_stream, w->space);
    sha_u32(&s->write_stream, w->offset);
    sha_u32(&s->write_stream, w->width);
    sha_u32(&s->write_stream, w->value);
    ++s->write_total;
  }
  for (i = 0U; i < 2U; ++i)
    if (s->staged_pad_set[i]) s->final_pad[i] = s->staged_pad[i];
  for (i = 0U; i < 2U; ++i)
    if (s->staged_rumble_set[i]) {
      ++s->rumble_requests;
      s->rumble_live[i] = (uint8_t)((s->staged_rumble[i][0] != 0U || s->staged_rumble[i][1] != 0U) && s->staged_rumble[i][2] != 0U);
      rumble_send(s, i + 1U, s->staged_rumble[i][0], s->staged_rumble[i][1], s->staged_rumble[i][2]);
    }
  for (i = 0U; i < s->staged_log_count; ++i) emit(s, s->staged_log[i]);
}

static int registered(const ScdModScheduler *s, uint32_t phase) { return !s->disabled && (s->config.phase_mask & PHASE_BIT(phase)) != 0U; }

static void run_phase(ScdModScheduler *s, uint32_t phase, uint64_t frame) {
  if (!registered(s, phase)) return;
  begin_callback(s, phase, frame);
  s->config.provider->phase(s->config.provider_state, &s->host);
  finish_callback(s, 0);
}

static void run_render(ScdModScheduler *s, uint64_t frame) {
  if (!registered(s, SEGA_MOD_PHASE_RENDER)) return;
  s->render_ram_valid = 0U;
  if (granted(s, SEGA_MOD_CAP_FRAME_WORK_RAM)) { /* render reads a copy taken after frame-end, never live memory */
    memcpy(s->render_ram, s->machine->work_ram, SCD_WORK_RAM_BYTES);
    s->render_ram_valid = 1U;
  }
  observe_audio(s, s->machine->work_ram);
  run_phase(s, SEGA_MOD_PHASE_RENDER, frame);
  s->render_ram_valid = 0U;
  s->audio_observed_valid = 0U;
}

/* The input side of frame `frame`: input, the interception, post-input. `physical` pads have been applied by the machine. */
static void run_input_phases(ScdModScheduler *s, uint64_t frame) {
  uint32_t p;
  for (p = 0U; p < 2U; ++p) s->sampled[p] = s->final_pad[p] = (uint8_t)physical_pad(s->machine, p); /* ADR 0426: the mod ABI covers the eight three-button bits */
  stop_intercepting(s); /* an interception holds for exactly one frame */
  run_phase(s, SEGA_MOD_PHASE_INPUT, frame);
  if (registered(s, SEGA_MOD_PHASE_INPUT) && (s->final_pad[0] != s->sampled[0] || s->final_pad[1] != s->sampled[1])) {
    /* Only a CHANGED frame is intercepted: a mod that leaves the sample alone leaves the machine's own pad timing (mid-frame script transitions included) untouched. */
    s->guest_pad[0] = s->final_pad[0];
    s->guest_pad[1] = s->final_pad[1];
    intercept(s);
  }
  run_phase(s, SEGA_MOD_PHASE_POST_INPUT, frame);
}

static void hook_start(void *context, ScdMachine *m) {
  ScdModScheduler *s = (ScdModScheduler *)context;
  if (s->started) return;
  s->started = 1U;
  if (!s->disabled && s->config.provider->init != NULL) {
    int failed;
    begin_callback(s, SEGA_MOD_PHASE_RESET, 0U);
    failed = s->config.provider->init(s->config.provider_state, &s->host) != 0;
    finish_callback(s, failed);
  }
  run_phase(s, SEGA_MOD_PHASE_RESET, 0U);
  run_phase(s, SEGA_MOD_PHASE_FRAME_BEGIN, 0U);
  scd_input_advance(m, m->now);
  run_input_phases(s, 0U);
}

static void hook_onset(void *context, ScdMachine *m) {
  ScdModScheduler *s = (ScdModScheduler *)context;
  const uint64_t ending = m->vdp_frames; /* onsets processed before this one = the frame that ends here */
  if (s->onset_done == m->vdp_onset) return; /* other device events share the onset's tick */
  s->onset_done = m->vdp_onset;
  run_phase(s, SEGA_MOD_PHASE_FRAME_END, ending);
  snapshot_word_ram(s, ending);
  snapshot_sub_ram(s, ending);  /* both copies: the point of the work-RAM render copy (run_render / frame_done) */
  if (!s->exact_frame) run_render(s, ending); /* an exact-frame provider's render runs at the presentation seam instead (scd_mod_scheduler_present) */
  if (s->config.frame_done != NULL) s->config.frame_done(s->config.frame_done_context, ending);
  s->previous_final[0] = s->final_pad[0];
  s->previous_final[1] = s->final_pad[1];
  run_phase(s, SEGA_MOD_PHASE_FRAME_BEGIN, ending + 1U);
  scd_input_advance(m, m->vdp_onset); /* the onset's input sample, applied by the machine's own rule */
  run_input_phases(s, ending + 1U);
}

int scd_mod_scheduler_present(ScdModScheduler *s, const ScdModExactFrame *f) {
  uint32_t lines;
  if (s == NULL || f == NULL || !s->exact_frame || s->disabled || s->machine == NULL || s->in_callback || (s->config.phase_mask & PHASE_BIT(SEGA_MOD_PHASE_RENDER)) == 0U) return 0;
  if (f->vram == NULL || (f->line_count != 0U && f->lines == NULL) || s->machine->vdp_frames == 0U) return 0;
  lines = f->line_count < SEGA_GEN_FRAME_MAX_LINES ? f->line_count : SEGA_GEN_FRAME_MAX_LINES;
  s->render_ram_valid = 0U;
  if (granted(s, SEGA_MOD_CAP_FRAME_WORK_RAM) && f->work_ram != NULL) { /* the copy taken after this onset's frame-end, re-copied so the provider can never alias the producer's buffer */
    memcpy(s->render_ram, f->work_ram, SCD_WORK_RAM_BYTES);
    s->render_ram_valid = 1U;
  }
  memcpy(s->view_vram, f->vram, sizeof s->view_vram);
  if (lines != 0U) memcpy(s->view_lines, f->lines, (size_t)lines * sizeof(SegaGenesisFrameLine));
  memset(&s->view, 0, sizeof s->view);
  s->view.size = (uint32_t)sizeof s->view;
  s->view.width = f->width;
  s->view.height = f->height;
  s->view.side = f->side;
  s->view.requested = f->requested;
  s->view.work_ram = s->render_ram_valid ? s->render_ram : NULL;
  s->view.flags = f->flags & SEGA_GEN_FRAME_VRAM_FRAME_START; /* a journaled frame hands out its frame-start VRAM; any other the onset's (never claimed as frame-start) */
  s->view.vram = s->view_vram;
  s->view.lines = s->view_lines;
  s->view.line_count = lines;
  s->features.frame = &s->view;
  ++s->exact_calls;
  observe_audio(s, f->work_ram);
  run_phase(s, SEGA_MOD_PHASE_RENDER, s->machine->vdp_frames - 1U); /* the frame whose frame-end ran at this onset */
  s->audio_observed_valid = 0U;
  s->features.frame = NULL;
  s->render_ram_valid = 0U;
  return s->disabled ? 0 : 1;
}

/* ------------------------------------------------------------------------------------------------------------------------------------------------------------------------
 * SEG-148-T007: the MODSTATE body, little endian: disabled, started, faulted, intercepting (u8) | sampled, final, previous final, guest pads (2 x u8 each) | callbacks_run u64 |
 * [fault: phase u32, frame u64, cause char[32], text char[192]] | write stream (state u32 x8, length u64, used u32, block x64) | write_total u64 | blob_len u32 | blob.
 * Not saved: staged data (none exists at the barrier), the render copy and the onset latch (the barrier is before the onset's callbacks).
 * ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ */
typedef struct Out { uint8_t *p; uint32_t cap, n; int error; } Out;
static void out_bytes(Out *o, const void *src, uint32_t count) {
  if (o->error || count > o->cap - o->n) { o->error = 1; return; }
  if (count != 0U) memcpy(o->p + o->n, src, count);
  o->n += count;
}
static void out_u8(Out *o, uint8_t v) { out_bytes(o, &v, 1U); }
static void out_u32(Out *o, uint32_t v) { uint8_t b[4]; unsigned i; for (i = 0U; i < 4U; ++i) b[i] = (uint8_t)(v >> (8U * i)); out_bytes(o, b, 4U); }
static void out_u64(Out *o, uint64_t v) { uint8_t b[8]; unsigned i; for (i = 0U; i < 8U; ++i) b[i] = (uint8_t)(v >> (8U * i)); out_bytes(o, b, 8U); }

typedef struct In { const uint8_t *p; uint32_t size, off; int error; } In;
static void in_bytes(In *in, void *dst, uint32_t count) {
  if (in->error || count > in->size - in->off) { in->error = 1; memset(dst, 0, count); return; }
  if (count != 0U) memcpy(dst, in->p + in->off, count);
  in->off += count;
}
static uint8_t in_u8(In *in) { uint8_t v = 0U; in_bytes(in, &v, 1U); return v; }
static uint32_t in_u32(In *in) { uint8_t b[4]; uint32_t v = 0U; unsigned i; in_bytes(in, b, 4U); for (i = 0U; i < 4U; ++i) v |= (uint32_t)b[i] << (8U * i); return v; }
static uint64_t in_u64(In *in) { uint8_t b[8]; uint64_t v = 0U; unsigned i; in_bytes(in, b, 8U); for (i = 0U; i < 8U; ++i) v |= (uint64_t)b[i] << (8U * i); return v; }

typedef struct Staged {
  uint8_t disabled, started, faulted, intercepting;
  uint8_t sampled[2], final_pad[2], previous_final[2], guest[2];
  uint64_t callbacks_run, write_total;
  ScdModFault fault;
  GenesisSha256 stream;
  uint32_t blob_len;
  uint8_t blob[SCD_MOD_BLOB_MAX];
} Staged;

#define STREAM_RECORD_BYTES 28U /* frame u64 + phase, space, offset, width, value u32 */

static int guest_affecting(const ScdModScheduler *s) { return granted(s, SEGA_MOD_CAP_MEMORY_WRITE) || granted(s, SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM) || granted(s, SEGA_MOD_CAP_INPUT_INTERCEPT) || granted(s, SEGA_MOD_CAP_AUDIO_COMMAND_SEND); }

static const char *state_unavailable(void *context) {
  const ScdModScheduler *s = (const ScdModScheduler *)context;
  if (guest_affecting(s) && !granted(s, SEGA_MOD_CAP_STATE_MOD)) return "the mod changes the game and does not support save states (it declares no state.mod)";
  return NULL;
}

static uint32_t state_put(void *context, uint8_t *out, uint32_t cap) {
  ScdModScheduler *s = (ScdModScheduler *)context;
  Out o;
  unsigned i;
  const uint32_t fail = UINT32_MAX;
  o.p = out; o.cap = cap; o.n = 0U; o.error = 0;
  if (s->machine == NULL || s->in_callback || state_unavailable(s) != NULL) return fail;
  out_u8(&o, s->disabled); out_u8(&o, s->started); out_u8(&o, (uint8_t)s->fault.faulted); out_u8(&o, s->intercepting);
  out_bytes(&o, s->sampled, 2U); out_bytes(&o, s->final_pad, 2U); out_bytes(&o, s->previous_final, 2U);
  out_u8(&o, s->intercepting ? s->guest_pad[0] : 0U); out_u8(&o, s->intercepting ? s->guest_pad[1] : 0U);
  out_u64(&o, s->callbacks_run);
  if (s->fault.faulted) {
    out_u32(&o, s->fault.phase);
    out_u64(&o, s->fault.frame);
    out_bytes(&o, s->fault.cause, (uint32_t)sizeof s->fault.cause);
    out_bytes(&o, s->fault.text, (uint32_t)sizeof s->fault.text);
  }
  for (i = 0U; i < 8U; ++i) out_u32(&o, s->write_stream.h[i]);
  out_u64(&o, s->write_stream.length);
  out_u32(&o, s->write_stream.used);
  out_bytes(&o, s->write_stream.block, 64U);
  out_u64(&o, s->write_total);
  if (granted(s, SEGA_MOD_CAP_STATE_MOD) && !s->disabled) { /* a disabled mod is inert: its flag is the whole state */
    uint32_t len = 0U, at;
    if (o.error || o.cap - o.n < SCD_MOD_BLOB_MAX + 4U) return fail;
    at = o.n + 4U;
    if (s->config.provider->save_state(s->config.provider_state, o.p + at, SCD_MOD_BLOB_MAX, &len) != 0 || len > SCD_MOD_BLOB_MAX) return fail;
    out_u32(&o, len);
    o.n += len;
  } else {
    out_u32(&o, 0U);
  }
  return o.error ? fail : o.n;
}

static void *state_stage(void *context, const uint8_t *body, uint32_t length) {
  const ScdModScheduler *s = (const ScdModScheduler *)context;
  Staged *st;
  In in;
  unsigned i;
  if (s->machine == NULL || s->in_callback || body == NULL) return NULL;
  st = (Staged *)calloc(1U, sizeof *st);
  if (st == NULL) return NULL;
  in.p = body; in.size = length; in.off = 0U; in.error = 0;
  st->disabled = in_u8(&in); st->started = in_u8(&in); st->faulted = in_u8(&in); st->intercepting = in_u8(&in);
  in_bytes(&in, st->sampled, 2U); in_bytes(&in, st->final_pad, 2U); in_bytes(&in, st->previous_final, 2U); in_bytes(&in, st->guest, 2U);
  st->callbacks_run = in_u64(&in);
  if (in.error || st->disabled > 1U || st->started > 1U || st->faulted > 1U || st->intercepting > 1U || st->disabled != st->faulted) goto bad;
  /* `disabled` and still intercepting is one reachable state only: a `state` fault whose release is pending (state_apply); it is checked against the cause below. */
  if (st->intercepting != 0U && (st->started == 0U || (s->config.phase_mask & PHASE_BIT(SEGA_MOD_PHASE_INPUT)) == 0U || !granted(s, SEGA_MOD_CAP_INPUT_INTERCEPT))) goto bad;
  if (st->intercepting == 0U && (st->guest[0] != 0U || st->guest[1] != 0U)) goto bad;
  if (st->started == 0U && st->callbacks_run != 0U) goto bad;
  if (st->faulted != 0U) {
    st->fault.faulted = 1U;
    st->fault.phase = in_u32(&in);
    st->fault.frame = in_u64(&in);
    in_bytes(&in, st->fault.cause, (uint32_t)sizeof st->fault.cause);
    in_bytes(&in, st->fault.text, (uint32_t)sizeof st->fault.text);
    if (in.error || phase_name(st->fault.phase)[0] == '\0' || st->fault.cause[sizeof st->fault.cause - 1U] != '\0' || st->fault.text[sizeof st->fault.text - 1U] != '\0' ||
        strncmp(st->fault.text, "E_MOD_FAULT cause=", 18U) != 0)
      goto bad;
    if (st->intercepting != 0U && strcmp(st->fault.cause, "state") != 0) goto bad;
    for (i = 0U; st->fault.cause[i] != '\0'; ++i) if (st->fault.cause[i] < 0x21 || st->fault.cause[i] > 0x7E) goto bad;
    for (i = 0U; st->fault.text[i] != '\0'; ++i) if (st->fault.text[i] < 0x20 || st->fault.text[i] > 0x7E) goto bad;
  }
  genesis_sha256_init(&st->stream);
  for (i = 0U; i < 8U; ++i) st->stream.h[i] = in_u32(&in);
  st->stream.length = in_u64(&in);
  st->stream.used = in_u32(&in);
  in_bytes(&in, st->stream.block, 64U);
  st->write_total = in_u64(&in);
  if (in.error || st->stream.used >= 64U || (st->stream.length & 63U) != st->stream.used || st->write_total > UINT64_MAX / STREAM_RECORD_BYTES ||
      st->stream.length != st->write_total * STREAM_RECORD_BYTES)
    goto bad;
  st->blob_len = in_u32(&in);
  if (in.error || st->blob_len > SCD_MOD_BLOB_MAX || st->blob_len != in.size - in.off) goto bad; /* exact: no trailing bytes */
  if (st->blob_len != 0U && (!granted(s, SEGA_MOD_CAP_STATE_MOD) || st->disabled != 0U)) goto bad;
  if (st->blob_len != 0U) memcpy(st->blob, in.p + in.off, st->blob_len);
  return st;
bad:
  free(st);
  return NULL;
}

/* The only fallible step: the mod's own load. A refusal puts the previous blob back when the mod can take it; otherwise the mod is disabled with cause `state`. The guest is not touched either way:
 * an interception already in force stays what the guest reads until the next input boundary, where every interception ends (run_input_phases) and a disabled mod starts none. */
static int state_apply(void *context, void *staged) {
  ScdModScheduler *s = (ScdModScheduler *)context;
  const Staged *st = (const Staged *)staged;
  uint8_t *prior;
  uint32_t prior_len = 0U;
  int have_prior = 0, ok;
  if (!granted(s, SEGA_MOD_CAP_STATE_MOD) || st->disabled != 0U) return 0;
  prior = (uint8_t *)malloc(SCD_MOD_BLOB_MAX);
  if (prior == NULL) return 1;
  if (!s->disabled && s->config.provider->save_state(s->config.provider_state, prior, SCD_MOD_BLOB_MAX, &prior_len) == 0 && prior_len <= SCD_MOD_BLOB_MAX) have_prior = 1;
  ok = s->config.provider->load_state(s->config.provider_state, st->blob, st->blob_len) == 0;
  if (!ok && !s->disabled && (!have_prior || s->config.provider->load_state(s->config.provider_state, prior, prior_len) != 0)) {
    s->phase = SEGA_MOD_PHASE_RESET;
    s->frame = s->machine->vdp_frames;
    record_fault(s, "state");
  }
  free(prior);
  return ok ? 0 : 1;
}

static void state_commit(void *context, void *staged, ScdMachine *m) {
  ScdModScheduler *s = (ScdModScheduler *)context;
  Staged *st = (Staged *)staged;
  s->started = st->started;
  s->disabled = st->disabled;
  memcpy(s->sampled, st->sampled, 2U);
  memcpy(s->final_pad, st->final_pad, 2U);
  memcpy(s->previous_final, st->previous_final, 2U);
  s->callbacks_run = st->callbacks_run;
  s->fault = st->fault;
  s->write_stream = st->stream;
  s->write_total = st->write_total;
  s->render_ram_valid = 0U;
  s->word_snap_valid = 0U; /* SEG-148-T015: the copy belongs to the abandoned timeline */
  s->sub_snap_valid = 0U;
  rumble_cancel(s); /* a restored moment never inherits a running rumble */
  s->onset_done = 0U;
  s->intercepting = st->intercepting;
  s->guest_pad[0] = st->guest[0];
  s->guest_pad[1] = st->guest[1];
  m->pad_intercept = st->intercepting ? s->guest_pad : NULL; /* the device pads themselves were restored with the machine */
  free(st);
}

static void state_discard(void *context, void *staged) {
  (void)context;
  free(staged);
}

/* Everything besides identity and schema that decides whether a state is usable. */
static void compat_digest(const ScdModScheduler *s, uint8_t out[32]) {
  static const char tag[] = "segarecomp.scd.mod.compat.v1";
  GenesisSha256 sha;
  uint32_t i;
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, (const uint8_t *)tag, (uint32_t)(sizeof tag - 1U));
  sha_u32(&sha, s->host.abi_major);
  sha_u64(&sha, s->host.granted[0]);
  sha_u64(&sha, s->host.granted[1]);
  sha_u32(&sha, s->config.memory_spaces_read);
  sha_u32(&sha, s->config.memory_spaces_write);
  sha_u32(&sha, s->config.phase_mask);
  sha_u32(&sha, s->config.provider->implementation_version);
  sha_u32(&sha, s->config.range_count);
  for (i = 0U; i < s->config.range_count; ++i) {
    sha_u32(&sha, s->ranges[i].space);
    sha_u32(&sha, s->ranges[i].offset);
    sha_u32(&sha, s->ranges[i].length);
    sha_u32(&sha, s->ranges[i].modes);
  }
  if (s->audio_count != 0U) { /* the declared audio interface decides which guest bytes a command writes (only when one exists, so other digests are unchanged) */
    sha_u32(&sha, s->audio_count);
    for (i = 0U; i < s->audio_count; ++i) {
      genesis_sha256_update(&sha, (const uint8_t *)s->audio[i].mapping, SEGA_MOD_AUDIO_NAME_BYTES);
      genesis_sha256_update(&sha, (const uint8_t *)s->audio[i].name, SEGA_MOD_AUDIO_NAME_BYTES);
      sha_u32(&sha, s->audio[i].kind);
      sha_u32(&sha, s->audio[i].space);
      sha_u32(&sha, s->audio[i].offset);
      sha_u32(&sha, s->audio[i].width);
      sha_u32(&sha, s->audio[i].value);
    }
  }
  genesis_sha256_final(&sha, out);
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

int scd_mod_scheduler_attach(ScdModScheduler *s, ScdMachine *machine, const ScdModConfig *config, const char **rejection) {
  uint64_t supported[2];
  const char *dummy = NULL;
  SegaModNegotiation n;
  uint32_t i, id_length;
  if (rejection == NULL) rejection = &dummy;
  *rejection = "";
  if (s == NULL || machine == NULL || config == NULL || config->mod_id == NULL || (config->range_count != 0U && config->ranges == NULL)) {
    *rejection = "E_PROVIDER_ENTRY";
    return 1;
  }
  for (id_length = 0U; id_length <= 64U && config->mod_id[id_length] != '\0'; ++id_length)
    if (config->mod_id[id_length] < 0x21 || config->mod_id[id_length] > 0x7E) break;
  if (id_length == 0U || id_length > 64U || config->mod_id[id_length] != '\0') {
    *rejection = "E_PROVIDER_ENTRY";
    return 1;
  }
  if (machine->bios == NULL) { /* the frame boundary the phases are defined on exists in the BIOS-image profile only */
    *rejection = "E_PROFILE_UNSUPPORTED";
    return 1;
  }
  if (machine->frame_hooks != NULL) {
    *rejection = "E_SCHEDULER_BUSY";
    return 1;
  }
  memset(s, 0, sizeof *s);
  genesis_sha256_init(&s->write_stream);
  s->config = *config;
  memcpy(s->mod_id, config->mod_id, id_length);
  scd_mod_scheduler_supported(supported);
  if (config->render_api == NULL) supported[0] &= ~(cap_bit(SEGA_MOD_CAP_OVERLAY_RGBA) | cap_bit(SEGA_MOD_CAP_SCENERY_WORDS) | cap_bit(SEGA_MOD_CAP_FRAME_VDP)); /* no presentation adapter linked */
  if (config->vdp_helpers == NULL) supported[0] &= ~cap_bit(SEGA_MOD_CAP_FRAME_VDP); /* a granted frame.vdp promises the view AND the helper table */
  s->host.size = (uint32_t)sizeof(SegaModHost);
  s->host.abi_major = SEGA_MOD_ABI_MAJOR;
  s->host.abi_minor = SEGA_MOD_ABI_MINOR;
  s->host.platform = SEGA_MOD_PLATFORM_SEGA_CD;
  s->host.granted[0] = (config->required[0] | config->optional[0]) & supported[0];
  s->host.granted[1] = (config->required[1] | config->optional[1]) & supported[1];
  n = sega_mod_negotiate(config->provider, &s->host, config->required);
  if (n == SEGA_MOD_NEG_OK && ((config->required[0] & ~supported[0]) | config->required[1]) != 0U) n = SEGA_MOD_NEG_E_CAPABILITY_UNSUPPORTED;
  if (n != SEGA_MOD_NEG_OK) {
    *rejection = sega_mod_negotiation_class(n);
    return 1;
  }
  if (config->provider->phase == NULL) {
    *rejection = "E_PROVIDER_ENTRY";
    return 1;
  }
  if (config->phase_mask == 0U || (config->phase_mask & ~VALID_PHASES) != 0U) {
    *rejection = "E_PHASE_UNSUPPORTED";
    return 1;
  }
  s->exact_frame = (uint8_t)((config->required[0] & cap_bit(SEGA_MOD_CAP_FRAME_VDP)) != 0U); /* ADR 0320 decision 2: frame.vdp is required-only and selects the exact-frame callback */
  if ((config->optional[0] & cap_bit(SEGA_MOD_CAP_FRAME_VDP)) != 0U) {
    *rejection = "E_CAPABILITY_INCONSISTENT";
    return 1;
  }
  if (s->exact_frame && (config->phase_mask & PHASE_BIT(SEGA_MOD_PHASE_RENDER)) == 0U) { /* an exact-frame provider is its render callback */
    *rejection = "E_PHASE_UNSUPPORTED";
    return 1;
  }
  if (granted(s, SEGA_MOD_CAP_STATE_MOD)) {
    if (config->provider->save_state == NULL || config->provider->load_state == NULL) {
      *rejection = "E_PROVIDER_ENTRY";
      return 1;
    }
    if (config->state_schema == 0U || config->state_schema > 2147483647U) {
      *rejection = "E_STATE_SCHEMA";
      return 1;
    }
  } else if (config->state_schema != 0U) {
    *rejection = "E_STATE_SCHEMA";
    return 1;
  }
  if (config->range_count > SCD_MOD_RANGES_MAX) {
    *rejection = "E_RANGE_DECLARATION";
    return 1;
  }
  for (i = 0U; i < config->range_count; ++i) {
    const ScdModRange *r = &config->ranges[i];
    const uint32_t bytes = scd_mod_space_bytes(r->space);
    if (bytes == 0U || r->length == 0U || (uint64_t)r->offset + r->length > bytes || r->modes == 0U || (r->modes & ~(SCD_MOD_ACCESS_READ | SCD_MOD_ACCESS_WRITE)) != 0U ||
        ((r->modes & SCD_MOD_ACCESS_WRITE) != 0U && r->space != SEGA_SCD_SPACE_MAIN_WORK_RAM && !(r->space == SEGA_SCD_SPACE_SUB_PRG_RAM && granted(s, SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM))) ||
        ((r->modes & SCD_MOD_ACCESS_READ) != 0U && (r->space == SEGA_SCD_SPACE_SUB_WORD_RAM ? !granted(s, SEGA_MOD_CAP_FRAME_SUB_RAM) : !granted(s, SEGA_MOD_CAP_MEMORY_READ) || (config->memory_spaces_read & (UINT32_C(1) << r->space)) == 0U)) ||
        ((r->modes & SCD_MOD_ACCESS_WRITE) != 0U && ((r->space == SEGA_SCD_SPACE_MAIN_WORK_RAM && !granted(s, SEGA_MOD_CAP_MEMORY_WRITE)) || (config->memory_spaces_write & (UINT32_C(1) << r->space)) == 0U))) {
      *rejection = "E_RANGE_DECLARATION";
      return 1;
    }
    s->ranges[i] = *r;
  }
  if (granted(s, SEGA_MOD_CAP_FRAME_WORD_RAM)) { /* SEG-148-T015 (ADR 0358): the copy holds the declared main.word_ram read ranges, at most SCD_MOD_WORD_SNAPSHOT_MAX bytes in all */
    uint32_t total = 0U;
    for (i = 0U; i < config->range_count; ++i) {
      if (!word_snapshot_range(&s->ranges[i])) continue;
      if (s->ranges[i].length > SCD_MOD_WORD_SNAPSHOT_MAX - total) {
        *rejection = "E_WORD_RAM_SNAPSHOT_RANGE";
        return 1;
      }
      s->word_snap_base[i] = total;
      total += s->ranges[i].length;
    }
    if (total == 0U) { /* nothing to copy: the capability would promise reads that cannot exist */
      *rejection = "E_WORD_RAM_SNAPSHOT_RANGE";
      return 1;
    }
  }
  if (granted(s, SEGA_MOD_CAP_FRAME_SUB_RAM)) { /* ADR 0405 */
    uint32_t total = 0U;
    for (i = 0U; i < config->range_count; ++i) {
      if (!sub_snapshot_range(&s->ranges[i])) continue;
      if (s->ranges[i].length > SEGA_SCD_FRAME_SUB_RAM_MAX - total) {
        *rejection = "E_SUB_RAM_SNAPSHOT_RANGE";
        return 1;
      }
      s->sub_snap_base[i] = total;
      total += s->ranges[i].length;
    }
    if (total == 0U) {
      *rejection = "E_SUB_RAM_SNAPSHOT_RANGE";
      return 1;
    }
  }
  s->sub_snap_valid = 0U;
  s->word_snap_valid = 0U;
  s->config.ranges = s->ranges;
  s->config.mod_id = s->mod_id;
  {
    const char *audio_rejection = attach_audio(s, config);
    if (audio_rejection != NULL) {
      *rejection = audio_rejection;
      return 1;
    }
  }
  s->config.audio = NULL; /* the scheduler owns copies in s->audio: the caller's array and strings need not outlive attach */
  s->audio_api.size = (uint32_t)sizeof(SegaModAudioApi);
  s->audio_api.play_sfx = service_audio_sfx;
  s->audio_api.play_music = service_audio_music;
  s->audio_api.stop_music = service_audio_stop;
  s->audio_api.read_event = service_audio_event;
  s->features.audio = granted(s, SEGA_MOD_CAP_AUDIO_COMMAND_SEND) || granted(s, SEGA_MOD_CAP_AUDIO_EVENT_READ) ? &s->audio_api : NULL;
  s->features.render = granted(s, SEGA_MOD_CAP_OVERLAY_RGBA) || granted(s, SEGA_MOD_CAP_SCENERY_WORDS) ? config->render_api : NULL; /* scenery.words is render output too */
  s->features.frame = NULL;                                                                                                       /* only inside an exact-frame callback */
  s->features.vdp = granted(s, SEGA_MOD_CAP_FRAME_VDP) ? config->vdp_helpers : NULL;
  s->features.rumble = granted(s, SEGA_MOD_CAP_OUTPUT_RUMBLE) ? service_rumble : NULL;
  s->features.size = (uint32_t)sizeof(SegaCdFeatures);
  s->features.work_ram_bytes = SCD_WORK_RAM_BYTES;
  s->features.word_ram_bytes = SCD_WORD_RAM_BYTES;
  s->features.vram_bytes = GENESIS_VDP_VRAM_BYTES;
  s->features.cram_bytes = GENESIS_VDP_CRAM_BYTES;
  s->features.vsram_bytes = GENESIS_VDP_VSRAM_BYTES;
  if (machine->program != NULL && machine->program->disc.identity != NULL && strlen(machine->program->disc.identity) == 64U)
    for (i = 0U; i < 32U; ++i) {
      const int hi = hex_digit(machine->program->disc.identity[2U * i]), lo = hex_digit(machine->program->disc.identity[2U * i + 1U]);
      s->features.disc_identity[i] = (uint8_t)((hi < 0 || lo < 0) ? 0 : (hi << 4) | lo);
    }
  s->host.platform_features = &s->features;
  s->host.platform_features_size = (uint32_t)sizeof(SegaCdFeatures);
  s->host.log = service_log;
  s->host.read = service_read;
  s->host.write = service_write;
  s->host.input_get = service_input_get;
  s->host.input_set = service_input_set;
  s->machine = machine;
  s->hooks.context = s;
  s->hooks.start = hook_start;
  s->hooks.onset = hook_onset;
  s->state_codec.context = s;
  memcpy(s->state_codec.identity, config->identity_sha256, 32U);
  s->state_codec.state_schema = config->state_schema;
  compat_digest(s, s->state_codec.compat);
  s->state_codec.unavailable = state_unavailable;
  s->state_codec.put = state_put;
  s->state_codec.stage = state_stage;
  s->state_codec.apply = state_apply;
  s->state_codec.commit = state_commit;
  s->state_codec.discard = state_discard;
  machine->frame_hooks = &s->hooks;
  machine->mod_state = &s->state_codec;
  return 0;
}

void scd_mod_scheduler_detach(ScdModScheduler *s) {
  if (s != NULL) rumble_cancel(s);
  if (s == NULL || s->machine == NULL) return;
  stop_intercepting(s);
  if (s->machine->frame_hooks == &s->hooks) s->machine->frame_hooks = NULL;
  if (s->machine->mod_state == &s->state_codec) s->machine->mod_state = NULL;
  s->machine = NULL;
}

void scd_mod_write_log_digest(const ScdModScheduler *s, uint8_t out[32]) {
  GenesisSha256 sha = s->write_stream; /* finalize a copy: the stream keeps running */
  sha_u64(&sha, s->write_total);
  genesis_sha256_final(&sha, out);
}
