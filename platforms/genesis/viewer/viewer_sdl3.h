#ifndef SEGARECOMP_VIEWER_GENESIS_VIEWER_SDL3_H
#define SEGARECOMP_VIEWER_GENESIS_VIEWER_SDL3_H
/* SEG-007-T254: optional SDL3 presenter/clock/sleeper for the viewer core. */
#include "genesis_audio_sink.h"
#include "frame_extension.h"
#include "viewer.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct GenesisSdl3Viewer GenesisSdl3Viewer;
/* Returns NULL on failure (SDL unavailable etc.). */
GenesisSdl3Viewer *genesis_sdl3_viewer_open(const char *title, int scale);
/* SEG-123: the same viewer for another platform namespace of the per-game widescreen profile ("sega-cd"). */
GenesisSdl3Viewer *genesis_sdl3_viewer_open_platform(const char *title, int scale, const char *platform_id);
/* SEG-032-T009: opens the audio output (stereo s16, the mixer's frozen rate) when the audio subsystem and a device are available.
 * Returns NULL (a silent viewer) on any failure; never fatal. The sink stays valid until genesis_sdl3_viewer_close. */
const GenesisAudioSink *genesis_sdl3_viewer_audio_open(GenesisSdl3Viewer *viewer);
/* SEG-131: drops everything already queued for playback (audio of an abandoned future after a restore). */
void genesis_sdl3_viewer_audio_clear(GenesisSdl3Viewer *viewer);
/* The audio presenter's overrun counter, shown in the System page (optional; the pointer must outlive the viewer). */
void genesis_sdl3_viewer_report_audio_drops(GenesisSdl3Viewer *viewer, const uint64_t *overrun_dropped);
/* Shows why the guest stopped instead of a blank window; blocks until dismissed (no-op on a headless video driver). */
void genesis_sdl3_viewer_stop_screen(GenesisSdl3Viewer *viewer, const char *title, const char *detail);
/* SEG-118 (ADR 0262) / SEG-121: Level 2 extended backgrounds and Level 3 sprites. Returns the adapter-owned, preallocated extension target the caller attaches to
 * `GenesisRasterCapture::extension`; `frame_sequence` must point at the live-frame observer's `sequence` (it identifies the frame being presented) and,
 * with the target, must outlive the viewer. The viewer sets the target's `request` from the saved Widescreen Mode once per host slice (never inside a
 * frame) and presents the surface only when its stamped sequence/geometry/status are valid; otherwise the original picture is shown. Not calling this
 * keeps the viewer Original and reports Level 2 as Unavailable (Sega CD, Master System and tools never call it). */
GenesisFrameExtension *genesis_sdl3_viewer_extension(GenesisSdl3Viewer *viewer, const uint64_t *frame_sequence);
/* SEG-124 (ADR 0267): attaches the native compatibility provider the build linked from a verified package to the extension target returned by genesis_sdl3_viewer_extension.
 * `caps` is the GENESIS_CAP_* set the package declared (the host grants exactly those). Allocation-free (adapter-owned snapshot and overlay buffers). Returns 0, or -1 for an
 * invalid argument or a provider with another ABI version (the viewer then stays generic). */
int genesis_sdl3_viewer_attach_native_compat(GenesisSdl3Viewer *viewer, GenesisFrameExtension *extension, const GenesisNativeCompat *compat, void *state, unsigned caps);
/* SEG-152-T007: the TRUSTED attach of the scheduled-mod adapter's own table (the only caller is viewer_main_hook.c, in a build whose provider is mod_capture.cpp's host table). Identical to
 * genesis_sdl3_viewer_attach_native_compat and, only when that returns 0, additionally honours the host-private answer code 3 (GenesisFrameExtension::compat_private_words = 1). Never derived from
 * the table's name or any provider-controlled data: the sole input is which function the host calls. A refused attach leaves the flag 0. */
int genesis_sdl3_viewer_attach_scheduled_mod_compat(GenesisSdl3Viewer *viewer, GenesisFrameExtension *extension, const GenesisNativeCompat *compat, void *state, unsigned caps);
/* Counters over the presented frames of a run, for the end-of-run summary: frames the provider served (authored), declined by reason, and HUD frames. */
typedef struct GenesisNativeCompatStats {
  uint64_t frames, authored, hud_frames;
  uint64_t declined[8];   /* indexed by GenesisCompatReason */
} GenesisNativeCompatStats;
void genesis_sdl3_viewer_native_compat_stats(const GenesisSdl3Viewer *viewer, GenesisNativeCompatStats *out);
/* ADR 0377: offers the presentation effects (stereo views, pictures between two guest frames, dither blending) in the video menu. The caller then reports every frame it rendered from per-line state through
 * genesis_sdl3_viewer_frame_rendered, inside its raster producer (the state must still be valid). Without the attach nothing changes. Presentation only: a guest, a replay or a state never depends on it. */
void genesis_sdl3_viewer_attach_effects(GenesisSdl3Viewer *viewer);
/* ADR 0436: Smooth Motion so far: pictures planned, presented, and skipped because the host was late. */
typedef struct GenesisSmoothStats { uint64_t planned, shown, skipped; } GenesisSmoothStats;
void genesis_sdl3_viewer_smooth_stats(const GenesisSdl3Viewer *viewer, GenesisSmoothStats *out);
/* ADR 0419: the picture the program's mod draws itself (sv_canvas_store.h); NULL = none. The store must live until it is replaced. */
struct SvCanvasStore;
void genesis_sdl3_viewer_set_canvas(GenesisSdl3Viewer *viewer, const struct SvCanvasStore *store);
/* ADR 0427: asked at every presented frame for the pictures the program's mod drew for each player (sv_players_store.h; NULL function = none), and at which of the two computers of an online game this one is: 0 / 1 = player
 * 1's / 2's, -1 = both players are here. */
struct SvPlayersStore;
void genesis_sdl3_viewer_set_players(GenesisSdl3Viewer *viewer, const struct SvPlayersStore *(*players)(void));
void genesis_sdl3_viewer_set_local(GenesisSdl3Viewer *viewer, int local);
/* The same, offering dither blending only: the Sega CD, whose other effects are not proven (ADR 0406). */
void genesis_sdl3_viewer_attach_blend(GenesisSdl3Viewer *viewer);
void genesis_sdl3_viewer_frame_rendered(GenesisSdl3Viewer *viewer, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, const GenesisFrameArtifact *native);
/* The shared host (tests and automation only). */
struct SvHost *genesis_sdl3_viewer_sv_host(GenesisSdl3Viewer *viewer);
/* ADR 0426: the pad each port has now, for a game whose own header asks for `game`: SEGARECOMP_GENESIS_PADS when it is set, else the player's choice in Controls. */
void genesis_sdl3_viewer_pad_types(GenesisSdl3Viewer *viewer, GenesisPadType game, GenesisPadType out[2]);
/* Fills `host` with SDL3-backed callbacks bound to `viewer`. */
void genesis_sdl3_viewer_host(GenesisSdl3Viewer *viewer, GenesisViewerHost *host);
/* SEG-125 (ADR 0273): attaches the performance collector (sv_perf.h) to the shared host and to the RGB conversion of this adapter; NULL detaches.
 * Presentation-side only: it observes host time and never changes what is shown or what the guest does. */
struct SvPerf;
void genesis_sdl3_viewer_set_perf(GenesisSdl3Viewer *viewer, struct SvPerf *perf);
const char *genesis_sdl3_viewer_renderer_name(const GenesisSdl3Viewer *viewer);
void genesis_sdl3_viewer_close(GenesisSdl3Viewer *viewer);
#ifdef __cplusplus
}
#endif
#endif
