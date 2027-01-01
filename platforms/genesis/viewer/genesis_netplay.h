#ifndef SEGARECOMP_VIEWER_GENESIS_NETPLAY_H
#define SEGARECOMP_VIEWER_GENESIS_NETPLAY_H

/*
 * ADR 0427: the Genesis adapter of online play (libs/viewer/include/sv_rollback.h).
 *
 * The machine: one frame is one run from a VBlank onset to the next. Both controllers are staged (genesis_runtime_stage_pad1/2), so the runner yields on the very dispatch that
 * crossed the onset and the saved state is taken there. The controllers of frame k take effect at the onset that ends its run, before the mod phases of the next frame read them.
 * A state is the snapshot container (genesis_snapshot.h): every device, the sound and the mods' own state. In memory it is not hashed; the one that travels is sealed, and the
 * joining program restores it through the same validation as a file.
 *
 * Frames that are run again are neither rendered nor heard: the frame observer is detached meanwhile, and sound the player has heard is dropped. Rendering goes on with the newest.
 *
 * Environment (the generated argv ABI is unchanged; the launcher maps --host / --join / --net-delay / --net-code onto it):
 *   SEGARECOMP_NET_HOST=<port or 1>   be player 1 and let somebody join (1 = the default port)
 *   SEGARECOMP_NET_JOIN=<address>     be player 2 of the game at name[:port]
 *   SEGARECOMP_NET_DELAY=<0..8>       frames between a button and its effect (the host's counts)
 *   SEGARECOMP_NET_CODE=<text>        a word both players agreed on
 *   SEGARECOMP_NET_REHEARSE=<1..8>    no line and nobody else: every frame is put back that many frames and run again, and must come out the same (ADR 0428)
 *
 * Header-only; nothing here uses SDL. Strict C11.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "genesis_snapshot.h"
#include "runtime.h"
#include "sv_net.h"
#include "sv_perf.h"
#include "sv_rollback.h"
#include "viewer.h"
#ifdef SEGARECOMP_GENESIS_SOUND
#include "genesis_sound.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* What the window does for the adapter; every entry may be NULL. */
typedef struct GenesisNetplayView {
  void *ctx;
  void (*notice)(void *ctx, const char *text);     /* a line that stays until it is replaced; NULL or "" = none */
  void (*toast)(void *ctx, const char *text);      /* a line that goes by itself */
  void (*refresh)(void *ctx);                      /* draw the window again although the game stands still */
  void (*session)(void *ctx, int online);          /* two computers play from here on (1), or one again (0); between two frames */
  void (*again)(void *ctx, int running);           /* frames the player has seen already are being run again (1 .. 0) */
} GenesisNetplayView;

typedef struct GenesisNetplay {
  SvNetplay np;
  SvNet *net;
  SvNetplayMachine machine;
  SvNetplayRehearsal rehearsal;      /* depth 0 = none */
  GenesisRuntime *runtime;
  GenesisDispatchFunction dispatch;
  GenesisSnapshotMachine parts;
  GenesisSnapshotIdentity identity;
  GenesisNetplayView view;
  GenesisLiveFrameObserver *observer;
  uint64_t allowance, dispatches;
  uint32_t slices;
  GenesisControlTransfer transfer;   /* the last runner transfer */
  int stopped, exhausted;            /* why a frame could not be run */
  uint64_t heard;                    /* sound frames handed to the host so far, in the mixer's own count */
  int was_online;
  uint64_t refreshed_ms;
  SvPerf *perf;                      /* ADR 0428: the viewer's collector, NULL = none */
  char notice[128];
} GenesisNetplay;

#define GENESIS_NETPLAY_SLICE 8192U
#define GENESIS_NETPLAY_FRAME_DISPATCHES 4000000U   /* far more than a frame can take: a machine whose clock stands still ends the session instead of hanging it */

static inline const char *genesis_netplay_env(const char *name) {
  const char *text = getenv(name);
  return text != NULL && *text != '\0' ? text : NULL;
}
static inline int genesis_netplay_hosting(void) { return genesis_netplay_env("SEGARECOMP_NET_HOST") != NULL; }
static inline int genesis_netplay_joining(void) { return genesis_netplay_env("SEGARECOMP_NET_JOIN") != NULL; }
static inline int genesis_netplay_rehearsing(void) { return genesis_netplay_env("SEGARECOMP_NET_REHEARSE") != NULL; }

/* ---- sound: what was heard once is not played again ---- */
static inline void genesis_netplay_drop_heard(GenesisNetplay *n) {
#ifdef SEGARECOMP_GENESIS_SOUND
  GenesisMixer *mixer = genesis_sound_mixer();
  if (mixer != NULL) {
    int16_t chunk[256 * GENESIS_MIXER_CHANNELS];
    uint64_t first = mixer->frames - genesis_mixer_ring_available(mixer);
    while (first < n->heard) {
      const uint64_t left = n->heard - first;
      const uint32_t got = genesis_mixer_ring_read(mixer, chunk, left < 256U ? (uint32_t)left : 256U);
      if (got == 0U) break;
      first += got;
    }
  }
#else
  (void)n;
#endif
}
static inline void genesis_netplay_mark_heard(GenesisNetplay *n, int anew) {
#ifdef SEGARECOMP_GENESIS_SOUND
  const GenesisMixer *mixer = genesis_sound_mixer();
  if (mixer != NULL && (anew || mixer->frames > n->heard)) n->heard = mixer->frames;
#else
  (void)n;
  (void)anew;
#endif
}

/* ---- the machine ---- */
static inline uint64_t genesis_netplay_frame(void *ctx) { return ((GenesisNetplay *)ctx)->runtime->virtual_frame_count; }

static inline int genesis_netplay_run_frame(void *ctx, const uint16_t pad[SV_NETPLAY_PLAYERS], unsigned flags) {
  GenesisNetplay *n = (GenesisNetplay *)ctx;
  GenesisRuntime *rt = n->runtime;
  const uint64_t from = rt->virtual_frame_count;
  const int again = (flags & SV_NETPLAY_RUN_AGAIN) != 0U;
  uint32_t spent = 0U;
  int rc = -1;
  if (again) { rt->live_frame_observer = NULL; if (n->view.again != NULL) n->view.again(n->view.ctx, 1); }
  genesis_runtime_stage_pad1(rt, pad[0]);
  genesis_runtime_stage_pad2(rt, pad[1]);
  while (spent < GENESIS_NETPLAY_FRAME_DISPATCHES) {
    const uint64_t left = n->allowance - n->dispatches;
    uint32_t slice = GENESIS_NETPLAY_SLICE;
    if (left == 0U) { n->exhausted = 1; break; }
    if (left < slice) slice = (uint32_t)left;
    n->transfer = genesis_runtime_run(rt, n->dispatch, slice);
    ++n->slices;
    if (n->transfer.kind != GENESIS_RUNNER_RESOURCE_LIMIT) { ++n->dispatches; n->stopped = 1; break; }
    n->dispatches += n->transfer.runner_dispatch_count;
    spent += n->transfer.runner_dispatch_count;
    if (rt->virtual_frame_count != from) { rc = 0; break; }
  }
  if (again) {
    rt->live_frame_observer = n->observer;
    if (n->view.again != NULL) n->view.again(n->view.ctx, 0);
    genesis_netplay_drop_heard(n);   /* anything past the newest heard sample stays for the next picture */
  }
  return rc;
}

/* A save state leaves the held buttons and the kind of pad out: they are the player's, not the machine's. The guest reads them until the next onset, so here they follow the container: two bytes of buttons for each
 * port, then a byte for each port's pad (ADR 0426). While two play both computers have the host's pads, whatever either player has chosen. They are put in place before the container: a pad that is plugged in starts
 * its count anew, and a mod's input keeps the buttons it does not know from the pad. */
#define GENESIS_NETPLAY_PADS 6U
static inline int genesis_netplay_hold(GenesisNetplay *n, const uint8_t *pads) {
  unsigned port;
  if (pads[1] > (GENESIS_PAD_ALL_MASK >> 8) || pads[3] > (GENESIS_PAD_ALL_MASK >> 8) || pads[4] > (uint8_t)GENESIS_PAD_SIX_BUTTON || pads[5] > (uint8_t)GENESIS_PAD_SIX_BUTTON) return -1;
  for (port = 0U; port < 2U; ++port) if (genesis_runtime_set_pad_type(n->runtime, port, (GenesisPadType)pads[4U + port]) != 0) return -1;
  genesis_runtime_set_pad1(n->runtime, (uint16_t)(pads[0] | pads[1] << 8));
  genesis_runtime_set_pad2(n->runtime, (uint16_t)(pads[2] | pads[3] << 8));
  return 0;
}
/* The pads this computer's player has chosen, while nobody else plays. */
static inline void genesis_netplay_plug(GenesisNetplay *n, const GenesisViewerHost *host) {
  GenesisPadType types[2] = {GENESIS_PAD_THREE_BUTTON, GENESIS_PAD_THREE_BUTTON};
  unsigned port;
  if (host->pad_types == NULL) return;
  host->pad_types(host->ctx, n->runtime, types);
  for (port = 0U; port < 2U; ++port) (void)genesis_runtime_set_pad_type(n->runtime, port, types[port]);
}
static inline int genesis_netplay_save(void *ctx, uint8_t **data, uint32_t *size) {
  GenesisNetplay *n = (GenesisNetplay *)ctx;
  GenesisSnapshotBuffer buffer;
  if (genesis_snapshot_capture_unsealed(&n->parts, &n->identity, NULL, &buffer) != GENESIS_SNAPSHOT_OK) return -1;
  {
    uint8_t *with_pads = (uint8_t *)realloc(buffer.data, (size_t)buffer.size + GENESIS_NETPLAY_PADS);
    if (with_pads == NULL) { genesis_snapshot_buffer_free(&buffer); return -1; }
    with_pads[buffer.size] = (uint8_t)n->runtime->pad1;
    with_pads[buffer.size + 1U] = (uint8_t)(n->runtime->pad1 >> 8);
    with_pads[buffer.size + 2U] = (uint8_t)n->runtime->pad2;
    with_pads[buffer.size + 3U] = (uint8_t)(n->runtime->pad2 >> 8);
    with_pads[buffer.size + 4U] = n->runtime->pad_type[0];
    with_pads[buffer.size + 5U] = n->runtime->pad_type[1];
    *data = with_pads;
    *size = buffer.size + GENESIS_NETPLAY_PADS;
  }
  return 0;
}
static inline void genesis_netplay_release(void *ctx, uint8_t *data) {
  GenesisSnapshotBuffer buffer;
  (void)ctx;
  buffer.data = data;
  buffer.size = 0U;
  genesis_snapshot_buffer_free(&buffer);
}
static inline int genesis_netplay_load(void *ctx, const uint8_t *data, uint32_t size) {
  GenesisNetplay *n = (GenesisNetplay *)ctx;
  GenesisSnapshotStatus status;
  if (size <= GENESIS_NETPLAY_PADS) return -1;
  size -= GENESIS_NETPLAY_PADS;
  if (genesis_netplay_hold(n, data + size) != 0) return -1;
  if (n->view.again != NULL) n->view.again(n->view.ctx, 1);   /* a restore stops what the mods had running (a rumble): that is not the player's concern here */
  status = genesis_snapshot_restore_unsealed(&n->parts, &n->identity, data, size);
  if (n->view.again != NULL) n->view.again(n->view.ctx, 0);
  if (status != GENESIS_SNAPSHOT_OK) return -1;
  return 0;
}
static inline int genesis_netplay_pack(void *ctx, uint8_t *data, uint32_t size) {
  GenesisSnapshotBuffer buffer;
  (void)ctx;
  if (size <= GENESIS_NETPLAY_PADS) return -1;
  buffer.data = data;
  buffer.size = size - GENESIS_NETPLAY_PADS;
  genesis_snapshot_seal(&buffer);
  return 0;
}
static inline int genesis_netplay_unpack(void *ctx, const uint8_t *data, uint32_t size) {
  GenesisNetplay *n = (GenesisNetplay *)ctx;
  const GenesisSnapshotStatus status = size <= GENESIS_NETPLAY_PADS || genesis_netplay_hold(n, data + size - GENESIS_NETPLAY_PADS) != 0 ? GENESIS_SNAPSHOT_TRUNCATED : genesis_snapshot_restore(&n->parts, &n->identity, data, size - GENESIS_NETPLAY_PADS);
  if (status != GENESIS_SNAPSHOT_OK) { fprintf(stderr, "netplay: the host's state was refused (%s)\n", genesis_snapshot_status_text(status)); return -1; }
  genesis_netplay_mark_heard(n, 1);
  return 0;
}
static inline void genesis_netplay_digest(void *ctx, const uint8_t *data, size_t size, uint8_t out[32]) {
  GenesisSha256 sha;
  (void)ctx;
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, data, (uint32_t)size);
  genesis_sha256_final(&sha, out);
}

/* What two programs must have in common: the image, the variant, and the header of a state (region, devices, mods and their grants, execution fingerprint). -1: this machine cannot be saved. */
static inline int genesis_netplay_identity(const GenesisNetplay *n, uint8_t out[32], char *error, size_t cap) {
  GenesisSnapshotBuffer buffer;
  GenesisSnapshotInfo info;
  uint8_t text[32 + 32 + 32 + 8];
  GenesisSnapshotStatus status = genesis_snapshot_capture_unsealed(&n->parts, &n->identity, NULL, &buffer);
  if (status == GENESIS_SNAPSHOT_OK) {
    status = genesis_snapshot_inspect_unsealed(buffer.data, buffer.size, &info);
    genesis_snapshot_buffer_free(&buffer);
  }
  if (status != GENESIS_SNAPSHOT_OK) {
    if (status == GENESIS_SNAPSHOT_MOD_UNAVAILABLE) snprintf(error, cap, "this mod cannot be played online: it changes the game but does not say how to save its own state (state.mod)");
    else snprintf(error, cap, "this game cannot be played online: its state cannot be saved (%s)", genesis_snapshot_status_text(status));
    return -1;
  }
  memcpy(text, info.source_sha256, 32U);
  memcpy(text + 32, info.variant_sha256, 32U);
  memcpy(text + 64, info.exec_fingerprint, 32U);
  text[96] = (uint8_t)info.region_profile; text[97] = (uint8_t)(info.region_profile >> 8); text[98] = (uint8_t)(info.region_profile >> 16); text[99] = (uint8_t)(info.region_profile >> 24);
  text[100] = (uint8_t)info.machine_flags; text[101] = (uint8_t)(info.machine_flags >> 8); text[102] = text[103] = 0U;
  genesis_netplay_digest(NULL, text, sizeof text, out);
  return 0;
}

/* The same four, timed for the viewer's collector (a branch each when nobody asked for figures). */
static inline int genesis_netplay_timed_run(void *ctx, const uint16_t pad[SV_NETPLAY_PLAYERS], unsigned flags) {
  SvPerf *perf = ((GenesisNetplay *)ctx)->perf;
  const uint64_t t = (flags & SV_NETPLAY_RUN_AGAIN) != 0U ? sv_perf_span_begin(perf) : 0U;
  const int rc = genesis_netplay_run_frame(ctx, pad, flags);
  sv_perf_span_end(perf, SV_SPAN_NET_AGAIN, t);
  return rc;
}
static inline int genesis_netplay_timed_save(void *ctx, uint8_t **data, uint32_t *size) {
  SvPerf *perf = ((GenesisNetplay *)ctx)->perf;
  const uint64_t t = sv_perf_span_begin(perf);
  const int rc = genesis_netplay_save(ctx, data, size);
  sv_perf_span_end(perf, SV_SPAN_NET_SAVE, t);
  return rc;
}
static inline int genesis_netplay_timed_load(void *ctx, const uint8_t *data, uint32_t size) {
  SvPerf *perf = ((GenesisNetplay *)ctx)->perf;
  const uint64_t t = sv_perf_span_begin(perf);
  const int rc = genesis_netplay_load(ctx, data, size);
  sv_perf_span_end(perf, SV_SPAN_NET_LOAD, t);
  return rc;
}
static inline uint64_t genesis_netplay_timed_checksum(void *ctx, const uint8_t *data, size_t size) {
  SvPerf *perf = ((GenesisNetplay *)ctx)->perf;
  const uint64_t t = sv_perf_span_begin(perf);
  const uint64_t sum = sv_netplay_checksum(data, size);
  sv_perf_span_end(perf, SV_SPAN_NET_CHECK, t);
  return sum;
}

static inline void genesis_netplay_machine(GenesisNetplay *n, SvNetplayMachine *m) {
  m->ctx = n;
  m->frame = genesis_netplay_frame;
  m->run = genesis_netplay_timed_run;
  m->save = genesis_netplay_timed_save;
  m->load = genesis_netplay_timed_load;
  m->release = genesis_netplay_release;
  m->pack = genesis_netplay_pack;
  m->unpack = genesis_netplay_unpack;
  m->digest = genesis_netplay_digest;
  m->checksum = genesis_netplay_timed_checksum;
}

/* A whole number of at most `most` from the environment; -1 = not one. */
static inline long genesis_netplay_number(const char *text, long most) {
  long value = 0;
  if (*text == '\0') return -1;
  for (; *text != '\0'; ++text) {
    if (*text < '0' || *text > '9') return -1;
    value = value * 10 + (*text - '0');
    if (value > most) return -1;
  }
  return value;
}

/* Reads the environment and opens the connection. `parts` and `identity` as for save states. 0 = nobody asked for online play, 1 = opened, -1 = refused (`error`). */
static inline int genesis_netplay_open(GenesisNetplay *n, const GenesisSnapshotMachine *parts, const GenesisSnapshotIdentity *identity, GenesisDispatchFunction dispatch,
                                       GenesisLiveFrameObserver *observer, const GenesisNetplayView *view, char *error, size_t cap) {
  const char *host = genesis_netplay_env("SEGARECOMP_NET_HOST"), *join = genesis_netplay_env("SEGARECOMP_NET_JOIN");
  const char *delay = genesis_netplay_env("SEGARECOMP_NET_DELAY"), *code = genesis_netplay_env("SEGARECOMP_NET_CODE");
  const char *rehearse = genesis_netplay_env("SEGARECOMP_NET_REHEARSE");
  SvNetplayConfig config;
  SvNetplayLink link;
  memset(n, 0, sizeof *n);
  if (host == NULL && join == NULL && rehearse == NULL) return 0;
  if (rehearse != NULL && (host != NULL || join != NULL)) { snprintf(error, cap, "a rehearsal has no other player"); return -1; }
  if (host != NULL && join != NULL) { snprintf(error, cap, "a game is either hosted or joined, not both"); return -1; }
  n->runtime = parts->runtime;
  n->dispatch = dispatch;
  n->parts = *parts;
  n->identity = *identity;
  n->observer = observer;
  if (view != NULL) n->view = *view;
  if (rehearse != NULL) {
    const long depth = genesis_netplay_number(rehearse, (long)SV_NETPLAY_ROLLBACK_MAX);
    uint8_t unused[32];
    if (depth < 1) { snprintf(error, cap, "a rehearsal goes back 1 to %u frames", (unsigned)SV_NETPLAY_ROLLBACK_MAX); return -1; }
    if (genesis_netplay_identity(n, unused, error, cap) != 0) return -1;
    genesis_netplay_machine(n, &n->rehearsal.machine);
    n->rehearsal.depth = (uint32_t)depth;
    return 1;
  }
  memset(&config, 0, sizeof config);
  config.host = host != NULL;
  config.pad_mask = GENESIS_PAD_ALL_MASK;
  config.delay = SV_NETPLAY_DELAY_DEFAULT;
  if (delay != NULL) {
    const long value = genesis_netplay_number(delay, (long)SV_NETPLAY_DELAY_MAX);
    if (value < 0) { snprintf(error, cap, "the delay is a number of frames from 0 to %u", (unsigned)SV_NETPLAY_DELAY_MAX); return -1; }
    config.delay = (uint32_t)value;
  }
  if (code != NULL) {
    if (strlen(code) > SV_NETPLAY_CODE_MAX) { snprintf(error, cap, "the code has at most %u characters", (unsigned)SV_NETPLAY_CODE_MAX); return -1; }
    snprintf(config.code, sizeof config.code, "%s", code);
  }
  if (genesis_netplay_identity(n, config.identity, error, cap) != 0) return -1;
  if (host != NULL) {
    const long port = genesis_netplay_number(host, 65535L);
    if (port < 0) { snprintf(error, cap, "the port to host on is a number from 1 to 65535"); return -1; }
    n->net = sv_net_host(port <= 1 ? 0U : (uint16_t)port, error, cap);
  } else {
    n->net = sv_net_join(join, error, cap);
  }
  if (n->net == NULL) return -1;
  sv_net_link(n->net, &link);
  genesis_netplay_machine(n, &n->machine);
  if (sv_netplay_open(&n->np, &config, &n->machine, &link) != 0) {
    snprintf(error, cap, "this computer gave no random numbers");
    sv_net_close(n->net);
    n->net = NULL;
    return -1;
  }
  return 1;
}

static inline void genesis_netplay_close(GenesisNetplay *n) {
  if (n->rehearsal.depth != 0U) sv_netplay_rehearse_forget(&n->rehearsal);
  if (n->net == NULL) return;
  sv_netplay_close(&n->np);
  sv_net_close(n->net);
  n->net = NULL;
}

/* Two machines run together at this moment (or one is being handed over): nothing may put this one elsewhere. */
static inline int genesis_netplay_busy(const GenesisNetplay *n) { return n->rehearsal.depth != 0U || (n->net != NULL && (n->np.phase != SV_NETPLAY_LISTENING && n->np.phase != SV_NETPLAY_ENDED)); }
/* The player at this computer (0 or 1) while two play, -1 otherwise. */
static inline int genesis_netplay_local(const GenesisNetplay *n) { return n->net != NULL && n->np.phase == SV_NETPLAY_RUNNING ? (int)n->np.local : -1; }

/* From the pause menu's loop: the other side hears that this one is still there. */
static inline void genesis_netplay_idle(GenesisNetplay *n) {
  if (n->net == NULL) return;
  sv_netplay_set_paused(&n->np, 1);
  sv_netplay_poll(&n->np);
}

static inline void genesis_netplay_say(GenesisNetplay *n, const char *text) {
  if (strcmp(n->notice, text) == 0) return;
  snprintf(n->notice, sizeof n->notice, "%s", text);
  if (n->view.notice != NULL) n->view.notice(n->view.ctx, n->notice);
}

/* What the session's phase means for the player, after every poll and step. */
static inline void genesis_netplay_tell(GenesisNetplay *n) {
  const SvNetplay *np = &n->np;
  const int online = np->phase == SV_NETPLAY_RUNNING;
  char text[128];
  if (online != n->was_online) {
    n->was_online = online;
    if (n->view.session != NULL) n->view.session(n->view.ctx, online);
    if (n->view.toast != NULL) {
      if (online) snprintf(text, sizeof text, "Playing online: you are player %u", (unsigned)np->local + 1U);
      else snprintf(text, sizeof text, "%s", sv_netplay_end_text(np->last_end));
      n->view.toast(n->view.ctx, text);
    }
    fprintf(stderr, "NETPLAY {\"event\":\"%s\",\"frame\":%llu,\"player\":%u,\"delay\":%u,\"reason\":\"%s\"}\n", online ? "begin" : "end", (unsigned long long)n->runtime->virtual_frame_count, (unsigned)np->local + 1U,
            (unsigned)np->delay, online ? "" : sv_netplay_end_text(np->last_end));
  }
  switch (np->phase) {
    case SV_NETPLAY_CONNECTING: genesis_netplay_say(n, np->welcomed ? "Connected: the game is on its way" : "Calling the other player ..."); break;
    case SV_NETPLAY_SENDING: genesis_netplay_say(n, "Player 2 is joining ..."); break;
    case SV_NETPLAY_RECEIVING: genesis_netplay_say(n, "Taking over the game ..."); break;
    case SV_NETPLAY_RUNNING:
      if (np->peer_paused) genesis_netplay_say(n, "The other player paused the game");
      else if (sv_netplay_silence_ms(np) >= SV_NETPLAY_SILENCE_MS) genesis_netplay_say(n, "Waiting for the other player ...");
      else genesis_netplay_say(n, "");
      break;
    case SV_NETPLAY_LISTENING: case SV_NETPLAY_ENDED: genesis_netplay_say(n, ""); break;
  }
}

/* The standing picture, a few times a second (the notice, a window that was covered). */
static inline void genesis_netplay_wait(GenesisNetplay *n, const GenesisViewerHost *host) {
  const uint64_t ms = host->now_ns(host->ctx) / 1000000U;
  if (n->view.refresh != NULL && ms - n->refreshed_ms >= 50U && n->notice[0] != '\0') { n->refreshed_ms = ms; n->view.refresh(n->view.ctx); }
  if (host->sleep_ns != NULL) host->sleep_ns(host->ctx, UINT64_C(1000000));
}

/* The time until the next picture, with an ear on the line: a datagram is noted when it comes and not when the next frame begins. Otherwise the ping would hold up to a frame of waiting at either end, and with
 * it the estimate of which side is ahead. */
#define GENESIS_NETPLAY_EAR_NS UINT64_C(4000000)
typedef struct GenesisNetplayPace { GenesisNetplay *n; const GenesisViewerHost *host; } GenesisNetplayPace;
static inline uint64_t genesis_netplay_pace_now(void *ctx) { const GenesisViewerHost *h = ((GenesisNetplayPace *)ctx)->host; return h->now_ns(h->ctx); }
static inline void genesis_netplay_pace_sleep(void *ctx, uint64_t ns) {
  const GenesisNetplayPace *p = (const GenesisNetplayPace *)ctx;
  const uint64_t end = p->host->now_ns(p->host->ctx) + ns;
  uint64_t left = ns;
  while (p->n->net != NULL && p->n->np.phase == SV_NETPLAY_RUNNING && left > GENESIS_NETPLAY_EAR_NS + GENESIS_NETPLAY_EAR_NS / 2U) {
    uint64_t t;
    p->host->sleep_ns(p->host->ctx, GENESIS_NETPLAY_EAR_NS);
    sv_netplay_poll(&p->n->np);
    t = p->host->now_ns(p->host->ctx);
    if (t >= end) return;
    left = end - t;
  }
  p->host->sleep_ns(p->host->ctx, left);
}

/* The loop of a program that plays online, in place of genesis_viewer_run. It returns for the same reasons; a joiner's also returns (outcome RUNNER_EXHAUSTED with `*alone` = 1) when the session is
 * over: the caller then goes on with the ordinary loop, or says why nothing began (`np.stats.sessions` == 0). */
static inline GenesisViewerResult genesis_netplay_run(GenesisNetplay *n, const GenesisViewerHost *host, GenesisPacer *pacer, uint64_t allowance, int *alone) {
  GenesisViewerResult r;
  const GenesisLiveFrameObserver *obs = n->observer;
  uint64_t presented = obs->sequence;
  GenesisNetplayPace ear;
  GenesisViewerHost pace;   /* what the pacer sees: the clock, and a sleep that listens */
  ear.n = n;
  ear.host = host;
  memset(&pace, 0, sizeof pace);
  pace.ctx = &ear;
  pace.now_ns = genesis_netplay_pace_now;
  pace.sleep_ns = host->sleep_ns != NULL ? genesis_netplay_pace_sleep : NULL;
  memset(&r, 0, sizeof r);
  *alone = 0;
  n->allowance = allowance;
  n->dispatches = 0U;
  genesis_netplay_mark_heard(n, 1);
  genesis_netplay_plug(n, host);
  for (;;) {
    int ran = 0;
    if (host->window_closed(host->ctx)) { r.outcome = GENESIS_VIEWER_WINDOW_CLOSED; break; }
    sv_netplay_set_paused(&n->np, 0);
    if (host->discontinuity != NULL && host->discontinuity(host->ctx)) {   /* a state was loaded or rewound (only possible while nobody has joined) */
      genesis_runtime_set_pad1(n->runtime, host->pad1 != NULL ? host->pad1(host->ctx) : 0U);
      genesis_runtime_set_pad2(n->runtime, host->pad2 != NULL ? host->pad2(host->ctx) : 0U);
      genesis_netplay_mark_heard(n, 1);
      if (n->rehearsal.depth != 0U) sv_netplay_rehearse_forget(&n->rehearsal);
      presented = obs->sequence;
    }
    if (n->rehearsal.depth != 0U) {
      uint16_t pad[SV_NETPLAY_PLAYERS];
      pad[0] = host->pad1 != NULL ? host->pad1(host->ctx) : 0U;
      pad[1] = host->pad2 != NULL ? host->pad2(host->ctx) : 0U;
      ran = sv_netplay_rehearse(&n->rehearsal, pad) == 0;
      if (!ran && !n->stopped && !n->exhausted) { r.outcome = GENESIS_VIEWER_HOST_ERROR; break; }
    } else {
      sv_netplay_poll(&n->np);
      genesis_netplay_tell(n);
      if (n->np.phase == SV_NETPLAY_ENDED) { *alone = 1; r.outcome = GENESIS_VIEWER_RUNNER_EXHAUSTED; break; }
      if (n->np.phase == SV_NETPLAY_LISTENING) {   /* alone, with both controllers of this computer */
        uint16_t pad[SV_NETPLAY_PLAYERS];
        genesis_netplay_plug(n, host);
        pad[0] = host->pad1 != NULL ? host->pad1(host->ctx) : 0U;
        pad[1] = host->pad2 != NULL ? host->pad2(host->ctx) : 0U;
        ran = genesis_netplay_run_frame(n, pad, 0U) == 0;
      } else if (n->np.phase == SV_NETPLAY_RUNNING) {   /* player 1's controller at this computer, whichever player it is */
        const SvNetplayStep step = sv_netplay_step(&n->np, host->pad1 != NULL ? host->pad1(host->ctx) : 0U);
        ran = step == SV_NETPLAY_STEP_NEW;
        if (step == SV_NETPLAY_STEP_OVER) genesis_netplay_tell(n);
      }
    }
    r.transfer = n->transfer;
    if (n->stopped || n->exhausted) { r.outcome = n->exhausted ? GENESIS_VIEWER_RUNNER_EXHAUSTED : n->transfer.kind == GENESIS_COMPLETE ? GENESIS_VIEWER_GUEST_COMPLETE : GENESIS_VIEWER_GUEST_STOP; break; }
    if (!ran) {
      if (n->np.phase == SV_NETPLAY_LISTENING) { r.outcome = GENESIS_VIEWER_GUEST_STOP; break; }   /* no frame ended within the bound */
      genesis_netplay_wait(n, host);
      continue;
    }
    genesis_netplay_drop_heard(n);
    if (host->after_slice != NULL) host->after_slice(host->ctx, n->runtime);
    genesis_netplay_mark_heard(n, 0);
    if (genesis_pacer_wait(pacer, &pace) != 0) { r.outcome = GENESIS_VIEWER_HOST_ERROR; break; }
    ++r.frames_paced;
    {
      const uint64_t hold = genesis_pacer_period_floor_ns() * sv_netplay_hold_back(&n->np) / 1000000U;
      if (hold != 0U && host->sleep_ns != NULL && !pacer->unthrottled) { host->sleep_ns(host->ctx, hold); pacer->deadline_ns += hold; }
    }
    if (obs->sequence != presented && genesis_frame_artifact_is_populated(obs->latest)) {
      if (host->present(host->ctx, obs->latest) != 0) { r.outcome = GENESIS_VIEWER_HOST_ERROR; break; }
      presented = obs->sequence;
      ++r.frames_presented;
    }
  }
  genesis_netplay_say(n, "");
  if (n->was_online) { n->was_online = 0; if (n->view.session != NULL) n->view.session(n->view.ctx, 0); }
  r.dispatches = n->dispatches;
  r.slices = n->slices;
  return r;
}

/* The figures of the session for the performance report (sv_perf.h): counts and times only. Returns how many were written; `out` has room for GENESIS_NETPLAY_FIGURES. */
#define GENESIS_NETPLAY_FIGURES 32U
static inline unsigned genesis_netplay_figures(const GenesisNetplay *n, SvPerfFigure out[GENESIS_NETPLAY_FIGURES]) {
  static const char *const depth[SV_NETPLAY_ROLLBACK_MAX + 1U] = {"", "rollbacks_1", "rollbacks_2", "rollbacks_3", "rollbacks_4", "rollbacks_5", "rollbacks_6", "rollbacks_7", "rollbacks_8"};
  const SvNetplayStats *s = &n->np.stats;
  unsigned c = 0U, i;
#define FIGURE(name_, value_) (out[c].name = (name_), out[c].value = (uint64_t)(value_), ++c)
  if (n->rehearsal.depth != 0U) {
    FIGURE("rehearsal_depth", n->rehearsal.depth); FIGURE("frames", n->rehearsal.frames); FIGURE("frames_again", n->rehearsal.frames_again); FIGURE("frames_different", n->rehearsal.different);
    return c;
  }
  if (s->sessions == 0U) return 0U;
  FIGURE("sessions", s->sessions); FIGURE("delay_frames", n->np.delay); FIGURE("frames", s->frames); FIGURE("rollbacks", s->rollbacks); FIGURE("frames_again", s->frames_again); FIGURE("deepest", s->deepest);
  for (i = 1U; i <= SV_NETPLAY_ROLLBACK_MAX; ++i) FIGURE(depth[i], s->depth[i]);
  FIGURE("wait_ms", s->wait_ms); FIGURE("checks", s->checks); FIGURE("saves_spared", s->saves_spared);
  FIGURE("ping_avg_ms", s->ping_count != 0U ? s->ping_sum_ms / s->ping_count : 0U); FIGURE("ping_max_ms", s->ping_max_ms);
  FIGURE("sent", s->sent); FIGURE("sent_bytes", s->sent_bytes); FIGURE("received", s->received); FIGURE("received_bytes", s->received_bytes); FIGURE("missing", s->missing); FIGURE("late", s->late);
  FIGURE("handover_ms", s->handover_ms); FIGURE("handover_bytes", s->handover_bytes);
#undef FIGURE
  return c;
}

static inline void genesis_netplay_summary(const GenesisNetplay *n, FILE *out) {
  const SvNetplayStats *s = &n->np.stats;
  if (n->rehearsal.depth != 0U) {
    const SvNetplayRehearsal *h = &n->rehearsal;
    fprintf(out, "NETPLAY_REHEARSAL {\"depth\":%u,\"frames\":%llu,\"frames_again\":%llu,\"different\":%llu,\"first_different\":%llu}\n", (unsigned)h->depth, (unsigned long long)h->frames,
            (unsigned long long)h->frames_again, (unsigned long long)h->different, (unsigned long long)h->first_different);
    return;
  }
  fprintf(out, "NETPLAY_SUMMARY {\"sessions\":%u,\"frames\":%llu,\"rollbacks\":%llu,\"frames_again\":%llu,\"deepest\":%u,\"waits\":%llu,\"wait_ms\":%llu,\"checks\":%llu,\"ping_ms\":%u,\"missing\":%llu,\"end\":\"%s\"}\n", (unsigned)s->sessions, (unsigned long long)s->frames,
          (unsigned long long)s->rollbacks, (unsigned long long)s->frames_again, (unsigned)s->deepest, (unsigned long long)s->waits, (unsigned long long)s->wait_ms, (unsigned long long)s->checks,
          (unsigned)(s->ping_count != 0U ? s->ping_sum_ms / s->ping_count : 0U), (unsigned long long)s->missing, sv_netplay_end_text(n->np.last_end));
}

#ifdef __cplusplus
}
#endif
#endif
