/* SEG-148-T005..T007 (ADR 0329): see scd_mod_host.h. Strict C11; static storage; no clock, no host RNG. */
#include "scd_mod_host.h"

#include <stdlib.h>
#include <string.h>

#include "scd_mod_scheduler.h"
#include "scd_snapshot.h"
#ifdef SEGARECOMP_SCD_MOD_RENDER /* SEG-148-T015: the mod draws: the shared Genesis VDP presentation adapter is linked */
#include "scd_mod_render.h"
#endif

/* The build's generated artifact. */
extern const char segarecomp_scd_mod_identity[];     /* package identity, 64 hex */
extern const char segarecomp_scd_mod_id[];
extern const char segarecomp_scd_mod_capabilities[]; /* granted catalogue names, comma separated */
extern const unsigned long long segarecomp_scd_mod_caps_required[2], segarecomp_scd_mod_caps_optional[2];
extern const unsigned long segarecomp_scd_mod_spaces_read, segarecomp_scd_mod_spaces_write; /* bit 1 << SegaCdSpace */
extern const unsigned long segarecomp_scd_mod_state_schema;
extern const unsigned long segarecomp_scd_mod_range_count;
extern const unsigned long segarecomp_scd_mod_ranges[][4]; /* space, offset, length, modes */
/* SEG-145-T013: the declared audio rows of the granted audio capabilities (count 0 = no verified interface). */
extern const unsigned long segarecomp_scd_mod_audio_count;
extern const char *const segarecomp_scd_mod_audio_names[][2];
extern const unsigned long segarecomp_scd_mod_audio_rows[][5]; /* kind, space, offset, width, value */
/* Defined by the artifact (native: every phase) or by the Luau adapter (the callbacks the script defines). Valid after `segarecomp_mod_provider`. */
extern uint32_t segarecomp_scd_mod_phase_mask(void);
extern int segarecomp_scd_mod_nondeterministic(void);

#define PAD_ENTRIES_MAX 256U
#define FRAMES_MAX 100000U

typedef struct Region { uint32_t offset, length; } Region;
typedef struct PadEntry { uint32_t frame; uint8_t mask; } PadEntry;

static struct {
  uint32_t frames, checkpoint, rewind_at, rewind_run, margin;
  int have_frames, have_checkpoint, have_rewind, have_pad, have_ram, have_margin, invalid;
  const char *save_path, *load_path, *present_dir;
  PadEntry pad[PAD_ENTRIES_MAX];
  uint32_t pad_count;
  Region regions[SCD_MOD_OBSERVE_REGIONS];
  uint32_t region_count, region_bytes;
} opt;

static ScdModScheduler scheduler;
static int attached;
static uint8_t samples[SCD_MOD_OBSERVE_FRAMES][SCD_MOD_OBSERVE_BYTES];
static uint8_t sampled_frame[SCD_MOD_OBSERVE_FRAMES];
static uint64_t frames_completed;
static const char *checkpoint_status = "none", *load_status = "none", *rewind_status = "none";
static char checkpoint_sha[65], loaded_sha[65];

static void put_hex(FILE *out, const uint8_t *bytes, uint32_t n) {
  uint32_t i;
  for (i = 0U; i < n; ++i) fprintf(out, "%02x", (unsigned)bytes[i]);
}

static void hex_of(const uint8_t *data, size_t size, char out[65]) {
  GenesisSha256 sha;
  uint8_t digest[32];
  unsigned i;
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, data, (uint32_t)size);
  genesis_sha256_final(&sha, digest);
  for (i = 0U; i < 32U; ++i) snprintf(out + 2U * i, 3U, "%02x", (unsigned)digest[i]);
}

static void put_json_text(FILE *out, const char *text, uint32_t n) {
  uint32_t i;
  for (i = 0U; i < n; ++i) {
    if (text[i] == '"' || text[i] == '\\') fputc('\\', out);
    fputc(text[i] >= 0x20 && text[i] <= 0x7E ? text[i] : '?', out);
  }
}

static void log_sink(void *context, const char *line, uint32_t length) {
  (void)context;
  fputs("MOD_LOG {\"line\":\"", stderr);
  put_json_text(stderr, line, length);
  fputs("\"}\n", stderr);
}

/* SEG-144-T007: every refusal says whether a watchdog or memory fault (host-time dependent) was seen: a restore refusal can come from one. */
static const char *nondeterministic_text(void) { return segarecomp_scd_mod_nondeterministic() ? "true" : "false"; }

static int refuse(const char *cls) {
  fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\",\"nondeterministic\":%s}\n", cls, nondeterministic_text());
  return 1;
}

/* Decimal or 0x number bounded by `limit`. */
static int parse_number(const char **at, uint32_t limit, uint32_t *out) {
  const char *p = *at;
  uint32_t v = 0U, base = 10U, digits = 0U;
  if (p[0] == '0' && p[1] == 'x') { base = 16U; p += 2; }
  for (;; ++p, ++digits) {
    uint32_t d;
    if (*p >= '0' && *p <= '9') d = (uint32_t)(*p - '0');
    else if (base == 16U && *p >= 'a' && *p <= 'f') d = (uint32_t)(*p - 'a') + 10U;
    else break;
    if (v > (limit - d) / base) return 0;
    v = v * base + d;
  }
  if (digits == 0U) return 0;
  *at = p;
  *out = v;
  return 1;
}

static int parse_whole(const char *text, uint32_t limit, uint32_t *out) { return parse_number(&text, limit, out) && *text == '\0'; }

static int parse_pad(const char *p) {
  while (*p != '\0') {
    uint32_t frame, port, mask;
    if (opt.pad_count >= PAD_ENTRIES_MAX || !parse_number(&p, FRAMES_MAX, &frame) || *p++ != ':' || !parse_number(&p, 1U, &port) || port != 1U || *p++ != ':' || !parse_number(&p, 0xFFU, &mask) ||
        frame == 0U || (opt.pad_count != 0U && frame <= opt.pad[opt.pad_count - 1U].frame))
      return 0;
    opt.pad[opt.pad_count].frame = frame;
    opt.pad[opt.pad_count++].mask = (uint8_t)mask;
    if (*p == ',') ++p;
    else if (*p != '\0') return 0;
  }
  return 1;
}

static int parse_regions(const char *p) {
  while (*p != '\0') {
    Region r;
    if (opt.region_count >= SCD_MOD_OBSERVE_REGIONS || !parse_number(&p, SCD_WORK_RAM_BYTES, &r.offset) || *p++ != ':' || !parse_number(&p, SCD_MOD_OBSERVE_BYTES, &r.length) || r.length == 0U ||
        r.length > SCD_WORK_RAM_BYTES - r.offset || r.length > SCD_MOD_OBSERVE_BYTES - opt.region_bytes)
      return 0;
    opt.regions[opt.region_count++] = r;
    opt.region_bytes += r.length;
    if (*p == ',') ++p;
    else if (*p != '\0') return 0;
  }
  return 1;
}

int scd_mod_host_option(const char *name, const char *value) {
  if (strncmp(name, "--mod-", 6U) != 0) return 0;
  if (value == NULL) return -1;
  if (strcmp(name, "--mod-frames") == 0 && !opt.have_frames) {
    opt.have_frames = 1;
    return parse_whole(value, FRAMES_MAX, &opt.frames) && opt.frames != 0U ? 1 : -1;
  }
  if (strcmp(name, "--mod-pad") == 0 && !opt.have_pad) {
    opt.have_pad = 1;
    return parse_pad(value) ? 1 : -1;
  }
  if (strcmp(name, "--mod-ram") == 0 && !opt.have_ram) {
    opt.have_ram = 1;
    return parse_regions(value) ? 1 : -1;
  }
  if (strcmp(name, "--mod-checkpoint") == 0 && !opt.have_checkpoint) {
    opt.have_checkpoint = 1;
    return parse_whole(value, FRAMES_MAX, &opt.checkpoint) ? 1 : -1;
  }
  if (strcmp(name, "--mod-state-save") == 0 && opt.save_path == NULL) {
    opt.save_path = value;
    return 1;
  }
  if (strcmp(name, "--mod-state-load") == 0 && opt.load_path == NULL) {
    opt.load_path = value;
    return 1;
  }
#ifdef SEGARECOMP_SCD_MOD_RENDER
  if (strcmp(name, "--mod-margin") == 0 && !opt.have_margin) { /* SEG-148-T015: the headless presentation's per-side margin (0 = Original) */
    opt.have_margin = 1;
    return parse_whole(value, 672U, &opt.margin) ? 1 : -1;
  }
  if (strcmp(name, "--mod-present-dir") == 0 && opt.present_dir == NULL) {
    opt.present_dir = value;
    return 1;
  }
#endif
  if (strcmp(name, "--mod-rewind") == 0 && !opt.have_rewind) {
    const char *p = value;
    opt.have_rewind = 1;
    return parse_number(&p, FRAMES_MAX, &opt.rewind_at) && *p++ == ':' && parse_whole(p, FRAMES_MAX, &opt.rewind_run) && opt.rewind_run != 0U ? 1 : -1;
  }
  return -1;
}

int scd_mod_host_frame_driven(void) {
  if (opt.present_dir != NULL && !opt.have_margin) return -1;
  if (opt.have_frames) {
    if ((opt.save_path != NULL) != (opt.have_checkpoint != 0)) return -1;
    if ((opt.have_checkpoint && opt.checkpoint > opt.frames) || (opt.have_rewind && (opt.rewind_at > opt.frames || opt.rewind_run > FRAMES_MAX - opt.rewind_at))) return -1;
    return 1;
  }
  return opt.have_pad || opt.have_checkpoint || opt.have_rewind || opt.have_margin || opt.save_path != NULL || opt.load_path != NULL ? -1 : 0;
}

static void frame_done(void *context, uint64_t frame) {
  const ScdMachine *m = (const ScdMachine *)context;
  uint32_t i, at = 0U;
  frames_completed = frame + 1U;
#ifdef SEGARECOMP_SCD_MOD_RENDER
  scd_mod_render_frame_done((ScdMachine *)context, frame); /* the presentation's work-RAM copy: after this onset's frame-end */
#endif
  if (frame >= SCD_MOD_OBSERVE_FRAMES) return;
  for (i = 0U; i < opt.region_count; ++i) {
    memcpy(&samples[frame][at], &m->work_ram[opt.regions[i].offset], opt.regions[i].length);
    at += opt.regions[i].length;
  }
  sampled_frame[frame] = 1U;
}

static int parse_sha256(const char *text, uint8_t out[32]) {
  unsigned i;
  for (i = 0U; i < 64U; ++i)
    if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return 0;
  for (i = 0U; i < 32U; ++i) {
    const char hi = text[2U * i], lo = text[2U * i + 1U];
    out[i] = (uint8_t)((((hi <= '9') ? hi - '0' : hi - 'a' + 10) << 4) | ((lo <= '9') ? lo - '0' : lo - 'a' + 10));
  }
  return text[64] == '\0';
}

static uint32_t load_audio(ScdModAudioEntry *out) {
  uint32_t i;
  for (i = 0U; i < segarecomp_scd_mod_audio_count && i < SCD_MOD_AUDIO_ENTRIES_MAX; ++i) {
    out[i].mapping = segarecomp_scd_mod_audio_names[i][0];
    out[i].name = segarecomp_scd_mod_audio_names[i][1];
    out[i].kind = (uint32_t)segarecomp_scd_mod_audio_rows[i][0];
    out[i].space = (uint32_t)segarecomp_scd_mod_audio_rows[i][1];
    out[i].offset = (uint32_t)segarecomp_scd_mod_audio_rows[i][2];
    out[i].width = (uint32_t)segarecomp_scd_mod_audio_rows[i][3];
    out[i].value = (uint32_t)segarecomp_scd_mod_audio_rows[i][4];
  }
  return (uint32_t)segarecomp_scd_mod_audio_count; /* an over-long table is refused by the attach */
}

int scd_mod_host_attach(ScdMachine *machine) {
  static ScdModRange ranges[SCD_MOD_RANGES_MAX];
  static ScdModAudioEntry audio[SCD_MOD_AUDIO_ENTRIES_MAX];
  static ScdModConfig config;
  const char *rejection = "";
  void *provider_state = NULL;
  uint32_t k;
  memset(&config, 0, sizeof config);
  if (!parse_sha256(segarecomp_scd_mod_identity, config.identity_sha256) || segarecomp_scd_mod_range_count > SCD_MOD_RANGES_MAX) return refuse("E_PROVIDER_ENTRY");
  config.provider = segarecomp_mod_provider(&provider_state);
  if (config.provider == NULL) return refuse("E_ABI_ENTRY_MISSING");
  config.provider_state = provider_state;
  config.phase_mask = segarecomp_scd_mod_phase_mask();
  config.mod_id = segarecomp_scd_mod_id;
  for (k = 0U; k < 2U; ++k) {
    config.required[k] = segarecomp_scd_mod_caps_required[k];
    config.optional[k] = segarecomp_scd_mod_caps_optional[k];
  }
  config.memory_spaces_read = (uint32_t)segarecomp_scd_mod_spaces_read;
  config.memory_spaces_write = (uint32_t)segarecomp_scd_mod_spaces_write;
  for (k = 0U; k < segarecomp_scd_mod_range_count; ++k) {
    ranges[k].space = (uint32_t)segarecomp_scd_mod_ranges[k][0];
    ranges[k].offset = (uint32_t)segarecomp_scd_mod_ranges[k][1];
    ranges[k].length = (uint32_t)segarecomp_scd_mod_ranges[k][2];
    ranges[k].modes = (uint32_t)segarecomp_scd_mod_ranges[k][3];
  }
  config.ranges = ranges;
  config.range_count = (uint32_t)segarecomp_scd_mod_range_count;
  config.state_schema = (uint32_t)segarecomp_scd_mod_state_schema;
  config.log_sink = log_sink;
  config.audio = audio;
  config.audio_count = load_audio(audio);
  config.frame_done = frame_done;
  config.frame_done_context = machine;
#ifdef SEGARECOMP_SCD_MOD_RENDER
  scd_mod_render_prepare(&scheduler, &config);
#endif
  if (scd_mod_scheduler_attach(&scheduler, machine, &config, &rejection) != 0) return refuse(rejection);
  attached = 1;
#ifdef SEGARECOMP_SCD_MOD_RENDER
  if (scd_mod_render_attached(machine) != 0 && opt.have_margin) return refuse("E_PRESENT_UNAVAILABLE"); /* a headless presentation was asked of a mod that draws nothing */
  if (opt.have_margin && scd_mod_render_headless(machine, opt.margin, opt.present_dir) != 0) return refuse("E_PRESENT_UNAVAILABLE");
#endif
  fprintf(stderr, "MOD_LOADED {\"mod\":\"%s\",\"package_identity\":\"%s\",\"capabilities\":\"%s\",\"ranges\":%lu}\n", scheduler.mod_id, segarecomp_scd_mod_identity, segarecomp_scd_mod_capabilities,
          segarecomp_scd_mod_range_count);
  return 0;
}

/* Capture, prove restore(capture) captures the same bytes, hand the buffer over. */
static int verified_capture(ScdMachine *m, ScdSnapshotBuffer *out) {
  ScdSnapshotBuffer again;
  ScdSnapshotStatus st = scd_snapshot_capture(m, NULL, out);
  if (st != SCD_SNAPSHOT_OK) {
    const char *why = scd_snapshot_refusal(m);
    fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\",\"reason\":\"", m->mod_state != NULL && m->mod_state->unavailable != NULL && m->mod_state->unavailable(m->mod_state->context) != NULL ? "E_STATE_UNAVAILABLE" : "E_STATE_NOT_CAPTURABLE");
    put_json_text(stderr, why != NULL ? why : scd_snapshot_status_text(st), (uint32_t)strlen(why != NULL ? why : scd_snapshot_status_text(st)));
    fprintf(stderr, "\",\"nondeterministic\":%s}\n", nondeterministic_text());
    return 1;
  }
  if (scd_snapshot_restore(m, out->data, out->size) != SCD_SNAPSHOT_OK || scd_snapshot_capture(m, NULL, &again) != SCD_SNAPSHOT_OK) {
    scd_snapshot_buffer_free(out);
    return refuse("E_STATE_ROUNDTRIP");
  }
  if (again.size != out->size || memcmp(again.data, out->data, again.size) != 0) {
    scd_snapshot_buffer_free(&again);
    scd_snapshot_buffer_free(out);
    return refuse("E_STATE_ROUNDTRIP");
  }
  scd_snapshot_buffer_free(&again);
  return 0;
}

static int load_state(ScdMachine *m, const char *path) {
  static uint8_t data[SCD_SNAPSHOT_MAX_FILE_BYTES + 1U];
  FILE *f = fopen(path, "rb");
  size_t size;
  ScdSnapshotStatus st;
  if (f == NULL) return refuse("E_STATE_FILE");
  size = fread(data, 1U, sizeof data, f);
  fclose(f);
  st = scd_snapshot_restore(m, data, size);
  if (st != SCD_SNAPSHOT_OK) {
    const char *why = st == SCD_SNAPSHOT_NOT_CAPTURABLE ? scd_snapshot_restore_refusal(m) : NULL; /* the configuration that cannot take a state, named */
    load_status = "refused";
    fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\",\"reason\":\"",
            st == SCD_SNAPSHOT_MOD_MISMATCH ? "E_STATE_MOD_MISMATCH" : st == SCD_SNAPSHOT_MOD_REJECTED ? "E_STATE_MOD_REJECTED" : st == SCD_SNAPSHOT_WRONG_DISC ? "E_STATE_WRONG_DISC" : "E_STATE_REFUSED");
    put_json_text(stderr, why != NULL ? why : scd_snapshot_status_text(st), (uint32_t)strlen(why != NULL ? why : scd_snapshot_status_text(st)));
    fprintf(stderr, "\",\"nondeterministic\":%s}\n", nondeterministic_text());
    return 1;
  }
  load_status = "ok";
  hex_of(data, size, loaded_sha);
  frames_completed = m->vdp_frames;
  return 0;
}

static ScdRunResult advance_frame(ScdMachine *m) {
  const uint64_t ticks = scd_frame_ticks(m);
  return scd_machine_run(m, m->vdp_onset > UINT64_MAX - ticks ? UINT64_MAX : m->vdp_onset + ticks);
}

int scd_mod_host_drive(ScdMachine *m, ScdRunResult *result) {
  ScdSnapshotBuffer rewind;
  int rewind_held = 0, rewound = 0, saved = 0, rc = 1;
  uint64_t rewind_end;
  memset(&rewind, 0, sizeof rewind);
  rewind_end = (uint64_t)opt.rewind_at + opt.rewind_run;
  if (!attached) return 1;
  if (scd_input_live_begin(m, 0, 0) != 0) return refuse("E_INPUT");
  if (opt.load_path != NULL && load_state(m, opt.load_path) != 0) return 1;
  *result = opt.load_path != NULL ? SCD_RUN_DEADLINE : scd_machine_run(m, m->vdp_onset); /* the first barrier */
  while (*result == SCD_RUN_DEADLINE) {
    const uint64_t done = m->vdp_frames; /* at a barrier: the frames whose frame-end has run */
    if (opt.save_path != NULL && !saved && done == opt.checkpoint) {
      ScdSnapshotBuffer state;
      FILE *f;
      checkpoint_status = "failed";
      if (verified_capture(m, &state) != 0) goto out;
      f = fopen(opt.save_path, "wb");
      if (f == NULL || fwrite(state.data, 1U, state.size, f) != state.size) {
        if (f != NULL) fclose(f);
        scd_snapshot_buffer_free(&state);
        (void)refuse("E_STATE_FILE");
        goto out;
      }
      if (fclose(f) != 0) {
        scd_snapshot_buffer_free(&state);
        (void)refuse("E_STATE_FILE");
        goto out;
      }
      hex_of(state.data, state.size, checkpoint_sha);
      scd_snapshot_buffer_free(&state);
      checkpoint_status = "ok";
      saved = 1;
    }
    if (opt.have_rewind && !rewound) {
      if (!rewind_held && done == opt.rewind_at) {
        rewind_status = "failed";
        if (verified_capture(m, &rewind) != 0) goto out;
        rewind_held = 1;
      } else if (rewind_held && done == rewind_end) {
        if (scd_snapshot_restore(m, rewind.data, rewind.size) != SCD_SNAPSHOT_OK) {
          (void)refuse("E_STATE_REFUSED");
          goto out;
        }
        frames_completed = m->vdp_frames;
        memset(sampled_frame + (opt.rewind_at < SCD_MOD_OBSERVE_FRAMES ? opt.rewind_at : SCD_MOD_OBSERVE_FRAMES), 0,
               SCD_MOD_OBSERVE_FRAMES - (opt.rewind_at < SCD_MOD_OBSERVE_FRAMES ? opt.rewind_at : SCD_MOD_OBSERVE_FRAMES)); /* the abandoned future is not evidence */
        rewind_status = "ok";
        rewound = 1;
        continue;
      }
    }
    if (done >= opt.frames && (!opt.have_rewind || rewound)) break;
    if (opt.pad_count != 0U) { /* the onset about to run begins frame done + 1 */
      uint32_t i;
      uint8_t mask = 0U;
      for (i = 0U; i < opt.pad_count && (uint64_t)opt.pad[i].frame <= done + 1U; ++i) mask = opt.pad[i].mask;
      if (scd_input_live_sample(m, m->vdp_onset, mask) != SCD_LIVE_SAMPLE_OK) {
        (void)refuse("E_INPUT");
        goto out;
      }
    }
    *result = advance_frame(m);
#ifdef SEGARECOMP_SCD_MOD_RENDER
    scd_mod_render_headless_collect(m); /* the frame presented at the onset just run (a restore drops an awaiting one) */
#endif
  }
  if ((opt.save_path != NULL && !saved) || (opt.have_rewind && !rewound)) {
    (void)refuse("E_RUN_INCOMPLETE"); /* a requested state operation the run never reached is not a success */
    goto out;
  }
  rc = 0;
out:
  scd_snapshot_buffer_free(&rewind);
  return rc;
}

void scd_mod_host_finish(ScdMachine *m, FILE *out) {
  uint8_t digest[32];
  GenesisSha256 sha;
  ScdSnapshotBuffer state;
  uint32_t i, n = 0U;
  if (!attached) return;
  fprintf(out, "MOD_SUMMARY {\"mod\":\"%s\",\"faulted\":%s,\"fault\":\"", scheduler.mod_id, scheduler.fault.faulted ? "true" : "false");
  put_json_text(out, scheduler.fault.text, (uint32_t)strlen(scheduler.fault.text));
  scd_mod_write_log_digest(&scheduler, digest);
  fprintf(out, "\",\"callbacks\":%llu,\"committed_writes\":%llu,\"write_digest\":\"", (unsigned long long)scheduler.callbacks_run, (unsigned long long)scheduler.write_total);
  put_hex(out, digest, 32U);
  fprintf(out, "\",\"nondeterministic\":%s,\"frames_completed\":%llu", segarecomp_scd_mod_nondeterministic() ? "true" : "false", (unsigned long long)frames_completed);
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, m->work_ram, SCD_WORK_RAM_BYTES);
  genesis_sha256_final(&sha, digest);
  fprintf(out, ",\"final_work_ram_sha256\":\"");
  put_hex(out, digest, 32U);
  fprintf(out, "\",\"checkpoint\":\"%s\",\"checkpoint_sha256\":\"%s\",\"state_load\":\"%s\",\"loaded_sha256\":\"%s\",\"rewind\":\"%s\"", checkpoint_status, checkpoint_sha, load_status, loaded_sha, rewind_status);
  /* The canonical state at the final barrier, when the run ended on one (a run that ended elsewhere has no canonical state). */
  if (scd_snapshot_capture(m, NULL, &state) == SCD_SNAPSHOT_OK) {
    char text[65];
    hex_of(state.data, state.size, text);
    fprintf(out, ",\"state_sha256\":\"%s\"", text);
    scd_snapshot_buffer_free(&state);
  }
  if (opt.region_bytes != 0U) {
    fputs(",\"ram_frames\":[", out);
    for (i = 0U; i < SCD_MOD_OBSERVE_FRAMES && i < frames_completed; ++i) {
      fprintf(out, "%s\"", n++ != 0U ? "," : "");
      if (sampled_frame[i]) put_hex(out, samples[i], opt.region_bytes); /* empty: this process did not run that frame (it started from a state) */
      fputc('"', out);
    }
    fputc(']', out);
  }
#ifdef SEGARECOMP_SCD_MOD_RENDER
  scd_mod_render_summary(out);
#endif
  fputs("}\n", out);
  scd_mod_scheduler_detach(&scheduler);
  attached = 0;
}
