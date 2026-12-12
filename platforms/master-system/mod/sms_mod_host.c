/* SEG-147-T004/T006 (ADR 0325): see sms_mod_host.h. Strict C11; static storage; no clock, no host RNG. */
#include "sms_mod_host.h"

#include <stdlib.h>
#include <string.h>

#include "sms_mod_scheduler.h"
#include "sms_mod_set_artifact.h"
#include "sms_mod_widescreen.h"

/* The build's generated artifact. */
#ifdef SEGARECOMP_SMS_MOD_SET
extern const char segarecomp_sms_mod_effective_sha256[]; /* the composed cartridge image, 64 hex */
#else
extern const char segarecomp_sms_mod_identity[];         /* package identity, 64 hex */
extern const char segarecomp_sms_mod_effective_sha256[]; /* the effective cartridge image, 64 hex */
extern const char segarecomp_sms_mod_id[];
extern const char segarecomp_sms_mod_capabilities[];     /* granted catalogue names, comma separated */
extern const unsigned long long segarecomp_sms_mod_caps_required[2], segarecomp_sms_mod_caps_optional[2];
extern const unsigned long segarecomp_sms_mod_state_schema;
extern const unsigned long segarecomp_sms_mod_range_count;
extern const unsigned long segarecomp_sms_mod_ranges[][4]; /* space, offset, length, modes */
/* Defined by the artifact (native: every phase) or by the Luau adapter (the callbacks the script defines). Valid after `segarecomp_mod_provider`. */
extern uint32_t segarecomp_sms_mod_phase_mask(void);
extern int segarecomp_sms_mod_nondeterministic(void);
/* SEG-145-T013: the declared audio rows of the granted audio capabilities (count 0 = no verified interface). */
extern const unsigned long segarecomp_sms_mod_audio_count;
extern const char *const segarecomp_sms_mod_audio_names[][2];
extern const unsigned long segarecomp_sms_mod_audio_rows[][5]; /* kind, space, offset, width, value */
#endif

typedef struct Region { uint32_t offset, length; } Region;

#ifdef SEGARECOMP_SMS_MOD_SET
#define MEMBERS_MAX SMS_MOD_SET_MEMBERS_MAX
static SmsModSet set;
#else
#define MEMBERS_MAX 1U
#endif
static SmsModScheduler schedulers[MEMBERS_MAX];
static SegarecompSmsModMemberRow rows[MEMBERS_MAX];
static void *provider_states[MEMBERS_MAX];
static uint32_t member_count, lead; /* `lead`: the one member that draws (a build refuses a set with two) */
static SmsModState state;
static SmsRenderer *frame_renderer;
static SmsMachine *frame_machine;
static int attached;

static int observing;
static Region regions[SMS_MOD_OBSERVE_REGIONS];
static uint32_t region_count, region_bytes, sample_count;
static uint8_t samples[SMS_MOD_OBSERVE_FRAMES][SMS_MOD_OBSERVE_BYTES];
static uint8_t frame_digests[SMS_MOD_OBSERVE_FRAMES][32];
static SmsSha256 stream;
static uint64_t presented_frames, active_frames;
static uint8_t presented[SMS_MOD_RGB_MAX_BYTES];
static uint32_t presented_height;
static uint8_t overlay_frame[SMS_MOD_RGB_MAX_BYTES];
/* SEG-147-T013: the exact-frame journal (only for a drawing mod granted frame.sms_vdp) and the headless evidence of the authored surface */
static SmsRasterJournal journal;
static int journal_attached;
static uint8_t wide_rgb[SMS_WIDE_MAX_BYTES];
static SmsWideResult wide_last;
static SmsModWideTrace wide_trace[SMS_MOD_WIDE_TRACE_MAX];
static uint32_t wide_trace_count;
static uint64_t wide_trace_dropped;
static SmsSha256 wide_stream;
static uint64_t wide_frames, wide_scenery_frames, wide_reason_counts[16], wide_vs_verified, wide_vs_authored, wide_spill, wide_pool_pixels, wide_hud_frames, wide_layers_dropped, wide_sprite_frames;
/* Per scene token (the provider's coverage claim): frames, served frames, scenery reasons and provider decline reasons. Bounded: tokens past the table are counted under "(more)". */
#define WIDE_SCENES_MAX 48U
typedef struct WideScene {
  char id[33];
  uint64_t frames, served, reasons[16], declines[8];
} WideScene;
static WideScene wide_scenes[WIDE_SCENES_MAX];
static uint32_t wide_scene_count;
static void wide_scene_count_frame(const SmsWideResult *r) {
  const char *id = r->scene[0] != '\0' ? r->scene : "(none)";
  WideScene *e = NULL;
  uint32_t i;
  for (i = 0U; i < wide_scene_count && e == NULL; ++i)
    if (strcmp(wide_scenes[i].id, id) == 0) e = &wide_scenes[i];
  if (e == NULL && wide_scene_count + 1U < WIDE_SCENES_MAX) {
    e = &wide_scenes[wide_scene_count++];
    memset(e, 0, sizeof *e);
    (void)snprintf(e->id, sizeof e->id, "%s", id);
  } else if (e == NULL) {
    for (i = 0U; i < wide_scene_count && e == NULL; ++i)
      if (strcmp(wide_scenes[i].id, "(more)") == 0) e = &wide_scenes[i];
    if (e == NULL) {
      e = &wide_scenes[wide_scene_count++];
      memset(e, 0, sizeof *e);
      (void)snprintf(e->id, sizeof e->id, "(more)");
    }
  }
  ++e->frames;
  if (r->scenery_served) ++e->served;
  ++e->reasons[(unsigned)r->scenery_reason & 15U];
  if (r->scenery_reason == SMS_WIDE_DECLINED) ++e->declines[r->decline_reason & 7U];
}
static const char *decline_name(uint32_t reason) {
  switch (reason) {
    case SEGA_SMS_REASON_UNSUPPORTED_SCENE: return "unsupported_scene";
    case SEGA_SMS_REASON_BAD_STATE: return "bad_state";
    case SEGA_SMS_REASON_BAD_SCROLL: return "bad_scroll";
    case SEGA_SMS_REASON_MISMATCH: return "mismatch";
    default: return "other";
  }
}

static int hex_digit(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static int parse_sha256(const char *text, uint8_t out[32]) {
  unsigned i;
  for (i = 0U; i < 32U; ++i) {
    const int hi = hex_digit(text[2U * i]), lo = hi < 0 ? -1 : hex_digit(text[2U * i + 1U]);
    if (hi < 0 || lo < 0) return 0;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return text[64] == '\0';
}

static void put_hex(FILE *out, const uint8_t *bytes, uint32_t n) {
  uint32_t i;
  for (i = 0U; i < n; ++i) fprintf(out, "%02x", (unsigned)bytes[i]);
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

static void refuse(const char *cls) { fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\"}\n", cls); }

static void frame_done(void *context, uint64_t frame) {
  const SmsModPresentation *p;
  uint32_t height, i, at = 0U;
  uint8_t sha_digest[32];
  SmsSha256 sha;
  (void)context;
  if (!observing) return;
  if (sample_count < SMS_MOD_OBSERVE_FRAMES && frame == sample_count) {
    for (i = 0U; i < region_count; ++i) {
      memcpy(&samples[sample_count][at], &frame_machine->mem.ram[regions[i].offset], regions[i].length);
      at += regions[i].length;
    }
  }
  height = frame_renderer->last_height;
  memset(sha_digest, 0, sizeof sha_digest);
  if (journal_attached && height != 0U) { /* SEG-147-T013: the authored surface of the same frame, with its layers as the shared host plans them */
    SvOverlayLayer layers[SMS_MOD_LAYERS_MAX];
    int count = 0;
    (void)sms_mod_host_compose_wide(frame_renderer->last, height, frame_renderer->frames_completed, wide_rgb, &wide_last, layers, &count);
    sms_mod_widescreen_blend_layers(layers, count, wide_rgb, &wide_last);
    ++wide_frames;
    if (wide_trace_count < SMS_MOD_WIDE_TRACE_MAX) {
      SmsModWideTrace *t = &wide_trace[wide_trace_count++];
      t->sequence = wide_last.sequence;
      t->scenery_reason = (uint8_t)wide_last.scenery_reason;
      t->hud_served = wide_last.hud_served;
      t->left = (uint16_t)wide_last.left;
      t->width = (uint16_t)wide_last.width;
    } else {
      ++wide_trace_dropped;
    }
    if (wide_last.scenery_served) ++wide_scenery_frames;
    ++wide_reason_counts[(unsigned)wide_last.scenery_reason & 15U];
    wide_scene_count_frame(&wide_last);
    wide_vs_verified += wide_last.vs_verified_picture + wide_last.vs_verified_left + wide_last.vs_verified_right;
    wide_vs_authored += wide_last.vs_authored_picture + wide_last.vs_authored_left + wide_last.vs_authored_right;
    wide_spill += wide_last.hardware_spill_pixels;
    wide_pool_pixels += wide_last.scenery_pool_pixels;
    if (wide_last.hud_served) ++wide_hud_frames;
    wide_layers_dropped += wide_last.layers_dropped;
    if (wide_last.vs_verified_picture + wide_last.vs_verified_left + wide_last.vs_verified_right + wide_last.vs_authored_picture + wide_last.vs_authored_left + wide_last.vs_authored_right != 0U) ++wide_sprite_frames;
    sms_sha256_update_u64(&wide_stream, frame);
    sms_sha256_update_u32(&wide_stream, wide_last.width);
    sms_sha256_update(&wide_stream, wide_rgb, (size_t)wide_last.width * height * 3U);
  }
  if (height != 0U) {
    p = sms_mod_scheduler_presentation(&schedulers[lead]);
    if (p != NULL && !sms_mod_present_is_empty(p)) ++active_frames;
    sms_mod_present_compose(p, frame_renderer->last, height, presented);
    presented_height = height;
    sms_sha256_init(&sha);
    sms_sha256_update(&sha, presented, (size_t)SMS_FB_WIDTH * height * 3U);
    sms_sha256_final(&sha, sha_digest);
    sms_sha256_update_u64(&stream, frame);
    sms_sha256_update(&stream, sha_digest, sizeof sha_digest);
    ++presented_frames;
  }
  if (sample_count < SMS_MOD_OBSERVE_FRAMES && frame == sample_count) {
    memcpy(frame_digests[sample_count], sha_digest, 32U);
    ++sample_count;
  }
}

/* The build identity a save state is bound to: one mod's package identity, or the set's composite identity. */
static const char *variant_text(void) {
#ifdef SEGARECOMP_SMS_MOD_SET
  return segarecomp_sms_mod_set_identity;
#else
  return segarecomp_sms_mod_identity;
#endif
}

#ifndef SEGARECOMP_SMS_MOD_SET
static uint32_t load_audio(SmsModAudioEntry *out) {
  uint32_t i;
  for (i = 0U; i < segarecomp_sms_mod_audio_count && i < SMS_MOD_AUDIO_ENTRIES_MAX; ++i) {
    out[i].mapping = segarecomp_sms_mod_audio_names[i][0];
    out[i].name = segarecomp_sms_mod_audio_names[i][1];
    out[i].kind = (uint32_t)segarecomp_sms_mod_audio_rows[i][0];
    out[i].space = (uint32_t)segarecomp_sms_mod_audio_rows[i][1];
    out[i].offset = (uint32_t)segarecomp_sms_mod_audio_rows[i][2];
    out[i].width = (uint32_t)segarecomp_sms_mod_audio_rows[i][3];
    out[i].value = (uint32_t)segarecomp_sms_mod_audio_rows[i][4];
  }
  return (uint32_t)segarecomp_sms_mod_audio_count; /* an over-long table is refused by the attach */
}

#endif

static int draws(const char *capabilities) {
  return strstr(capabilities, "overlay.rgba") != NULL || strstr(capabilities, "present.transform") != NULL || strstr(capabilities, "scenery.words") != NULL;
}
static int draws_wide(const char *capabilities) { return strstr(capabilities, "overlay.rgba") != NULL || strstr(capabilities, "scenery.words") != NULL; }

static int load_rows(void) {
#ifdef SEGARECOMP_SMS_MOD_SET
  uint32_t i;
  if (segarecomp_sms_mod_set_count == 0UL || segarecomp_sms_mod_set_count > MEMBERS_MAX) return 0;
  member_count = (uint32_t)segarecomp_sms_mod_set_count;
  for (i = 0U; i < member_count; ++i) rows[i] = segarecomp_sms_mod_set_members[i];
#else
  member_count = 1U;
  memset(&rows[0], 0, sizeof rows[0]);
  rows[0].id = segarecomp_sms_mod_id;
  rows[0].identity = segarecomp_sms_mod_identity;
  rows[0].capabilities = segarecomp_sms_mod_capabilities;
  rows[0].required[0] = segarecomp_sms_mod_caps_required[0]; rows[0].required[1] = segarecomp_sms_mod_caps_required[1];
  rows[0].optional[0] = segarecomp_sms_mod_caps_optional[0]; rows[0].optional[1] = segarecomp_sms_mod_caps_optional[1];
  rows[0].state_schema = segarecomp_sms_mod_state_schema;
  rows[0].range_count = segarecomp_sms_mod_range_count;
  rows[0].ranges = segarecomp_sms_mod_ranges;
#endif
  return 1;
}

static const SegaModProvider *open_provider(uint32_t i, uint32_t *phase_mask) {
  const SegaModProvider *provider;
#ifdef SEGARECOMP_SMS_MOD_SET
  if (rows[i].native_entry != NULL) {
    provider = rows[i].native_entry(&provider_states[i]);
    *phase_mask = (1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 7) | (1U << 8); /* a native provider is called in every phase */
  } else {
    provider = segarecomp_sms_mod_luau_open(&rows[i], &provider_states[i], phase_mask);
  }
#else
  provider = segarecomp_mod_provider(&provider_states[i]);
  *phase_mask = segarecomp_sms_mod_phase_mask();
#endif
  return provider;
}

int sms_mod_host_attach(SmsMachine *machine, SmsPad *pad, SmsVdp *vdp, SmsRenderer *renderer) {
  static SmsModRange ranges[MEMBERS_MAX][SMS_MOD_RANGES_MAX];
  static SmsModConfig configs[MEMBERS_MAX];
  const char *rejection = "";
  uint32_t i, k;
  if (!load_rows() || renderer == NULL) {
    refuse("E_PROVIDER_ENTRY");
    return 1;
  }
  lead = 0U;
  for (i = 0U; i < member_count; ++i)
    if (draws(rows[i].capabilities)) {
      lead = i;
      break;
    }
  for (i = 0U; i < member_count; ++i) {
    SmsModConfig *config = &configs[i];
    memset(config, 0, sizeof *config);
    if (!parse_sha256(rows[i].identity, config->identity_sha256) || rows[i].range_count > SMS_MOD_RANGES_MAX) {
      refuse("E_PROVIDER_ENTRY");
      return 1;
    }
    config->provider = open_provider(i, &config->phase_mask);
    if (config->provider == NULL) {
      refuse("E_ABI_ENTRY_MISSING");
      return 1;
    }
    config->provider_state = provider_states[i];
    config->mod_id = rows[i].id;
    for (k = 0U; k < 2U; ++k) {
      config->required[k] = rows[i].required[k];
      config->optional[k] = rows[i].optional[k];
    }
    for (k = 0U; k < rows[i].range_count; ++k) {
      ranges[i][k].space = (uint32_t)rows[i].ranges[k][0];
      ranges[i][k].offset = (uint32_t)rows[i].ranges[k][1];
      ranges[i][k].length = (uint32_t)rows[i].ranges[k][2];
      ranges[i][k].modes = (uint32_t)rows[i].ranges[k][3];
    }
    config->ranges = ranges[i];
    config->range_count = (uint32_t)rows[i].range_count;
    config->state_schema = (uint32_t)rows[i].state_schema;
    config->log_sink = log_sink;
  }
  frame_renderer = renderer;
  frame_machine = machine;
#ifdef SEGARECOMP_SMS_MOD_SET
  {
    SmsModScheduler *pointers[MEMBERS_MAX];
    uint8_t identity[32];
    uint32_t member = 0U;
    for (i = 0U; i < member_count; ++i) pointers[i] = &schedulers[i];
    if (!parse_sha256(segarecomp_sms_mod_set_identity, identity) ||
        sms_mod_set_attach(&set, machine, pad, vdp, pointers, configs, member_count, identity, frame_done, NULL, &rejection, &member) != 0) {
      refuse(rejection[0] != '\0' ? rejection : "E_SET_IDENTITY");
      return 1;
    }
    sms_mod_set_state(&set, &state);
  }
#else
  {
    static SmsModAudioEntry audio[SMS_MOD_AUDIO_ENTRIES_MAX]; /* a built mod set serves no audio (E_SET_AUDIO_UNSUPPORTED) */
    configs[0].audio = audio;
    configs[0].audio_count = load_audio(audio);
  }
  configs[0].frame_done = frame_done;
  if (sms_mod_scheduler_attach(&schedulers[0], machine, pad, vdp, &configs[0], &rejection) != 0) {
    refuse(rejection);
    return 1;
  }
  sms_mod_scheduler_state(&schedulers[0], &state);
#endif
  sms_sha256_init(&stream);
  sms_sha256_init(&wide_stream);
  wide_scene_count = 0U;
  wide_trace_count = 0U;
  wide_trace_dropped = 0U;
  if (strstr(rows[lead].capabilities, "frame.sms_vdp") != NULL && draws_wide(rows[lead].capabilities) && configs[lead].provider != NULL && configs[lead].provider->required_minor >= 7U) {
    /* SEG-147-T013: only an authored widescreen mod pays for the journal: a native provider built for ABI minor 7 or later (an older package, or a Luau script, cannot reach the widescreen API:
     * it keeps the legacy presentation path, scroll included, with no journal cost) */
    memset(&journal, 0, sizeof journal);
    renderer->journal = &journal;
    journal_attached = 1;
    for (i = 0U; i < member_count; ++i) sms_mod_scheduler_set_journal(&schedulers[i], i == lead ? &journal : NULL);
  }
  attached = 1;
  for (i = 0U; i < member_count; ++i)
    fprintf(stderr, "MOD_LOADED {\"mod\":\"%s\",\"package_identity\":\"%s\",\"capabilities\":\"%s\",\"ranges\":%lu}\n", schedulers[i].mod_id, rows[i].identity, rows[i].capabilities, rows[i].range_count);
#ifdef SEGARECOMP_SMS_MOD_SET
  fprintf(stderr, "MOD_SET_LOADED {\"set_identity\":\"%s\",\"mods\":%u}\n", segarecomp_sms_mod_set_identity, (unsigned)member_count);
#endif
  return 0;
}

const SmsModState *sms_mod_host_state(void) { return attached ? &state : NULL; }

void sms_mod_host_identity(uint8_t source_sha256[32], uint8_t variant_sha256[32]) {
  if (!parse_sha256(segarecomp_sms_mod_effective_sha256, source_sha256)) memset(source_sha256, 0, 32U);
  if (!parse_sha256(variant_text(), variant_sha256)) memset(variant_sha256, 0, 32U);
}

int sms_mod_host_compose(const uint8_t *framebuffer, uint32_t height, uint8_t *rgb) {
  const SmsModPresentation *p = attached ? sms_mod_scheduler_presentation(&schedulers[lead]) : NULL;
  if (p == NULL || sms_mod_present_is_empty(p) || framebuffer == NULL || height == 0U || height > SEGA_SMS_SCREEN_MAX_HEIGHT) return 0;
  sms_mod_present_compose(p, framebuffer, height, overlay_frame);
  memcpy(rgb, overlay_frame, (size_t)SMS_FB_WIDTH * height * 3U);
  return 1;
}

SmsRasterJournal *sms_mod_host_journal(void) { return journal_attached ? &journal : NULL; }

int sms_mod_host_plan_aspect(const char *text, char *json, size_t json_size) {
  char ratio[32];
  const char *square = text != NULL ? strstr(text, ":square") : NULL;
  const size_t n = text == NULL ? 0u : square != NULL ? (size_t)(square - text) : strlen(text);
  SvDisplayRatio target;
  SvGeomPlan p192, p224;
  const SvAspect pixels = square != NULL ? SV_ASPECT_ORIGINAL : SV_ASPECT_4_3;
  if (n == 0u || n >= sizeof ratio || (square != NULL && strcmp(square, ":square") != 0)) return 1;
  memcpy(ratio, text, n);
  ratio[n] = '\0';
  if (sv_ratio_parse(ratio, &target) != 0 || sv_geom_plan((int)SMS_FB_WIDTH, 192, pixels, target, &p192) != SV_GEOM_OK || sv_geom_plan((int)SMS_FB_WIDTH, 224, pixels, target, &p224) != SV_GEOM_OK)
    return 1;
  if (sms_mod_host_journal() == NULL) return 2;
  sms_mod_host_set_plan((uint32_t)p192.side, (uint32_t)p224.side);
  if (json != NULL && json_size != 0u)
    (void)snprintf(json, json_size, "{\"aspect\":\"%s\",\"pixels\":\"%s\",\"side_192\":%d,\"side_224\":%d}", ratio, square != NULL ? "square" : "4:3", p192.side, p224.side);
  return 0;
}

void sms_mod_host_set_plan(uint32_t side_192, uint32_t side_224) {
  journal.request_side_192 = side_192 <= SEGA_SMS_MARGIN_MAX ? side_192 : 0U;
  journal.request_side_224 = side_224 <= SEGA_SMS_MARGIN_MAX ? side_224 : 0U;
}

int sms_mod_host_compose_wide(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *rgb, SmsWideResult *res, SvOverlayLayer *layers, int *layer_count) {
  const SmsModScheduler *s = &schedulers[lead];
  const SmsModPresentation *p = attached ? sms_mod_scheduler_presentation(s) : NULL;
  const uint64_t p_sequence = sms_mod_scheduler_presentation_sequence(s);
  int drew;
  *layer_count = 0;
  if (framebuffer == NULL || height == 0U || height > SEGA_SMS_SCREEN_MAX_HEIGHT) {
    memset(res, 0, sizeof *res);
    return 0;
  }
  drew = sms_mod_widescreen_compose(p, p_sequence, journal_attached ? sms_raster_journal_frame(&journal) : NULL, framebuffer, height, sequence, rgb, res);
  *layer_count = sms_mod_widescreen_layers(p, p_sequence, sequence, res->scenery_served, layers);
  return drew || *layer_count != 0;
}

int sms_mod_host_wide_surface(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *native_rgb, SvExtendedSurface *out) {
  static SvOverlayLayer layers[SMS_MOD_LAYERS_MAX];
  static SmsWideResult res;
  int count = 0, drew;
  uint32_t y;
  memset(out, 0, sizeof *out);
  if (!journal_attached) return 0;
  drew = sms_mod_host_compose_wide(framebuffer, height, sequence, wide_rgb, &res, layers, &count);
  wide_last = res;
  if (!drew) return 0;
  for (y = 0U; y < height; ++y) memcpy(&native_rgb[(size_t)y * SMS_FB_WIDTH * 3U], &wide_rgb[((size_t)y * res.width + res.left) * 3U], (size_t)SMS_FB_WIDTH * 3U);
  out->sequence = sequence;
  out->layers = count != 0 ? layers : NULL;
  out->layer_count = count;
  {
    const uint32_t verified = res.vs_verified_picture + res.vs_verified_left + res.vs_verified_right, authored = res.vs_authored_picture + res.vs_authored_left + res.vs_authored_right;
    if (verified + authored != 0U) { /* the compositor's own drawn-pixel report; provenance 1 only when every drawn actor pixel came from this frame's own VRAM */
      out->actor_stage = SV_ACT_COMPOSED;
      /* The host checks only the ART of a VERIFIED sprite (this frame's VRAM); it never verifies that the actor exists, sits where it is drawn or takes part in gameplay. In the shared vocabulary that
       * is provider-asserted (provenance 2), never game-state verified (provenance 1, which requires a verified guest-state snapshot): every drawn pixel is reported as authored. */
      out->actor_provenance = 2U;
      out->actor_state_verified = 0U;
      out->actor_pixels_verified = 0U;
      out->actor_pixels_authored = verified + authored;
      out->actor_left_verified = out->actor_right_verified = 0U;
      out->actor_left_authored = res.vs_verified_left + res.vs_authored_left;
      out->actor_right_authored = res.vs_verified_right + res.vs_authored_right;
      out->actor_picture = native_rgb;
    }
  }
  if (res.scenery_served) { /* genuine provider-answered world columns: the AUTHORED surface, placed as the provider asked */
    out->rgb24 = wide_rgb;
    out->size = (size_t)res.width * height * 3U;
    out->width = (int)res.width;
    out->height = (int)height;
    out->pitch = (int)res.width * 3;
    out->side = (int)res.side;
    out->shift = (int)res.left - (int)res.side;
    out->mode = SV_WIDESCREEN_EXTENDED_BACKGROUNDS;
    out->status = SV_WS_AVAILABLE;
    out->source = SV_EXTSRC_AUTHORED;
    return 1;
  }
  /* nothing genuine outside the picture: the picture (and the independent layers) only, presented as Original (the viewer never substitutes its generic extension, ADR 0356) */
  out->rgb24 = native_rgb;
  out->size = (size_t)SMS_FB_WIDTH * height * 3U;
  out->width = (int)SMS_FB_WIDTH;
  out->height = (int)height;
  out->pitch = (int)SMS_FB_WIDTH * 3;
  out->mode = SV_WIDESCREEN_ORIGINAL;
  out->status = SV_WS_PARTIAL;
  return 2;
}

static int parse_number(const char **at, uint32_t *out) {
  uint32_t v = 0U;
  const char *p = *at;
  if (*p < '0' || *p > '9') return 0;
  for (; *p >= '0' && *p <= '9'; ++p) {
    if (v > 100000U) return 0;
    v = v * 10U + (uint32_t)(*p - '0');
  }
  *at = p;
  *out = v;
  return 1;
}

int sms_mod_host_observe(const char *list) {
  region_count = 0U;
  region_bytes = 0U;
  while (list != NULL && *list != '\0') {
    Region r;
    if (region_count >= SMS_MOD_OBSERVE_REGIONS || !parse_number(&list, &r.offset) || *list++ != ':' || !parse_number(&list, &r.length) || r.length == 0U || r.offset > SMS_RAM_SIZE ||
        r.length > SMS_RAM_SIZE - r.offset || r.length > SMS_MOD_OBSERVE_BYTES - region_bytes)
      return 0;
    regions[region_count++] = r;
    region_bytes += r.length;
    if (*list == ',') ++list;
    else if (*list != '\0') return 0;
  }
  observing = 1;
  return 1;
}

const SmsModWideTrace *sms_mod_host_wide_trace(uint32_t *count, uint64_t *dropped) {
  *count = wide_trace_count;
  *dropped = wide_trace_dropped;
  return journal_attached ? wide_trace : NULL;
}

const uint8_t *sms_mod_host_last_wide(uint32_t *width, uint32_t *height) {
  *width = wide_last.width;
  *height = wide_last.height;
  return journal_attached && wide_last.width != 0U ? wide_rgb : NULL;
}

const uint8_t *sms_mod_host_last_presented(uint32_t *height) {
  if (height != NULL) *height = presented_height;
  return presented_height != 0U ? presented : NULL;
}

static int member_nondeterministic(uint32_t i) {
#ifdef SEGARECOMP_SMS_MOD_SET
  return rows[i].native_entry == NULL && segarecomp_sms_mod_luau_nondeterministic(provider_states[i]);
#else
  (void)i;
  return segarecomp_sms_mod_nondeterministic();
#endif
}

int sms_mod_host_nondeterministic(void) {
  uint32_t i;
#ifdef SEGARECOMP_SMS_MOD_SET
  for (i = 0U; i < member_count; ++i)
    if (member_nondeterministic(i)) return 1;
  return 0;
#else
  i = 0U;
  return attached && member_nondeterministic(i);
#endif
}

/* One mod's report: the fields of a single-mod MOD_SUMMARY that belong to the mod itself. */
static void put_member(FILE *out, uint32_t i) {
  const SmsModScheduler *s = &schedulers[i];
  uint8_t digest[32];
  const int nondeterministic = member_nondeterministic(i);
  fprintf(out, "\"mod\":\"%s\",\"faulted\":%s,\"fault\":\"", s->mod_id, s->fault.faulted ? "true" : "false");
  put_json_text(out, s->fault.text, (uint32_t)strlen(s->fault.text));
  sms_mod_write_log_digest(s, digest);
  fprintf(out, "\",\"callbacks\":%llu,\"committed_writes\":%llu,\"write_digest\":\"", (unsigned long long)s->callbacks_run, (unsigned long long)s->write_total);
  put_hex(out, digest, 32U);
  fprintf(out, "\",\"nondeterministic\":%s", nondeterministic ? "true" : "false");
}

void sms_mod_host_summary(FILE *out, const char *extra) {
  uint8_t digest[32];
  SmsSha256 sha;
  uint32_t i;
  if (!attached) return;
#ifdef SEGARECOMP_SMS_MOD_SET
  fprintf(out, "MOD_SET_SUMMARY {\"set_identity\":\"%s\",\"members\":[", segarecomp_sms_mod_set_identity);
  for (i = 0U; i < member_count; ++i) {
    fputs(i != 0U ? ",{" : "{", out);
    put_member(out, i);
    fputc('}', out);
  }
  fputc(']', out);
#else
  fputs("MOD_SUMMARY {", out);
  put_member(out, 0U);
#endif
  if (observing) {
    sha = stream; /* finalize a copy */
    sms_sha256_final(&sha, digest);
    fprintf(out, ",\"presented_frames\":%llu,\"active_frames\":%llu,\"presentation_stream_sha256\":\"", (unsigned long long)presented_frames, (unsigned long long)active_frames);
    put_hex(out, digest, 32U);
    sms_sha256_init(&sha);
    sms_sha256_update(&sha, presented, (size_t)SMS_FB_WIDTH * presented_height * 3U);
    sms_sha256_final(&sha, digest);
    fprintf(out, "\",\"last_presented_sha256\":\"");
    put_hex(out, digest, 32U);
    sms_sha256_init(&sha);
    sms_sha256_update(&sha, frame_machine->mem.ram, SMS_RAM_SIZE);
    sms_sha256_final(&sha, digest);
    fprintf(out, "\",\"final_work_ram_sha256\":\"");
    put_hex(out, digest, 32U);
    fprintf(out, "\",\"digests\":[");
    for (i = 0U; i < sample_count; ++i) {
      fprintf(out, "%s\"", i != 0U ? "," : "");
      put_hex(out, frame_digests[i], 32U);
      fputc('"', out);
    }
    fprintf(out, "],\"ram_frames\":[");
    for (i = 0U; region_bytes != 0U && i < sample_count; ++i) {
      fprintf(out, "%s\"", i != 0U ? "," : "");
      put_hex(out, samples[i], region_bytes);
      fputc('"', out);
    }
    fputc(']', out);
    if (journal_attached) { /* SEG-147-T013: the authored widescreen evidence (stream of every composed surface, per-reason frame counts, the last surface) */
      uint32_t r;
      sha = wide_stream;
      sms_sha256_final(&sha, digest);
      fprintf(out, ",\"widescreen\":{\"frames\":%llu,\"scenery_frames\":%llu,\"stream_sha256\":\"", (unsigned long long)wide_frames, (unsigned long long)wide_scenery_frames);
      put_hex(out, digest, 32U);
      fprintf(out, "\",\"last\":{\"width\":%u,\"height\":%u,\"left\":%u,\"right\":%u,\"side\":%u,\"scenery\":\"%s\",\"sprites\":\"%s\",\"scene\":\"", (unsigned)wide_last.width,
              (unsigned)wide_last.height, (unsigned)wide_last.left, (unsigned)wide_last.right, (unsigned)wide_last.side, sms_wide_reason_name(wide_last.scenery_reason), sms_wide_reason_name(wide_last.sprite_reason));
      put_json_text(out, wide_last.scene, (uint32_t)strlen(wide_last.scene));
      /* Delivered output only: sprite pixels actually drawn, by what the host checked (vram_art: the art is this frame's VRAM; the actor itself is provider-asserted, never game-state verified),
       * HUD frames with at least one composed layer, geometry-dependent layers dropped with an unserved scenery, scenery pixels drawn from provider-owned patterns. `reasons` counts every frame's scenery
       * result: `declined` is the provider's own decline (its reasons per scene under `declines`), every other non-`ok` reason is a host rejection. */
      fprintf(out, "\"},\"sprite_frames\":%llu,\"vram_art_sprite_pixels\":%llu,\"authored_sprite_pixels\":%llu,\"actor_state\":\"provider_asserted\",\"hardware_spill_pixels\":%llu,\"scenery_pool_pixels\":%llu,\"hud_frames\":%llu,\"layers_dropped_with_scenery\":%llu,\"reasons\":{",
              (unsigned long long)wide_sprite_frames, (unsigned long long)wide_vs_verified, (unsigned long long)wide_vs_authored, (unsigned long long)wide_spill, (unsigned long long)wide_pool_pixels,
              (unsigned long long)wide_hud_frames, (unsigned long long)wide_layers_dropped);
      for (r = 0U, i = 0U; r < 16U; ++r)
        if (wide_reason_counts[r] != 0U) fprintf(out, "%s\"%s\":%llu", i++ != 0U ? "," : "", sms_wide_reason_name((SmsWideReason)r), (unsigned long long)wide_reason_counts[r]);
      fputs("},\"scenes\":[", out);
      for (i = 0U; i < wide_scene_count; ++i) {
        const WideScene *e = &wide_scenes[i];
        uint32_t n = 0U;
        fprintf(out, "%s{\"scene\":\"", i != 0U ? "," : "");
        put_json_text(out, e->id, (uint32_t)strlen(e->id));
        fprintf(out, "\",\"frames\":%llu,\"served\":%llu,\"reasons\":{", (unsigned long long)e->frames, (unsigned long long)e->served);
        for (r = 0U; r < 16U; ++r)
          if (e->reasons[r] != 0U) fprintf(out, "%s\"%s\":%llu", n++ != 0U ? "," : "", sms_wide_reason_name((SmsWideReason)r), (unsigned long long)e->reasons[r]);
        fputs("},\"declines\":{", out);
        for (r = 0U, n = 0U; r < 8U; ++r)
          if (e->declines[r] != 0U) fprintf(out, "%s\"%s\":%llu", n++ != 0U ? "," : "", decline_name(r), (unsigned long long)e->declines[r]);
        fputs("}}", out);
      }
      fputs("]}", out);
    }
  }
  fprintf(out, "%s}\n", extra);
}
