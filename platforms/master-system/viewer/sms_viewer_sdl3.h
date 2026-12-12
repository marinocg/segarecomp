#ifndef SEGARECOMP_MASTER_SYSTEM_SMS_VIEWER_SDL3_H
#define SEGARECOMP_MASTER_SYSTEM_SMS_VIEWER_SDL3_H
/* SEG-009-T009: optional SDL3 window, keyboard and audio adapter for the SMS viewer core. Never linked by headless
 * targets. Audio is best effort: with no device (or `want_audio` 0) the viewer is silent and the guest is identical. */
#include "sms_viewer.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct SmsSdl3Viewer SmsSdl3Viewer;
/* Returns NULL when the window cannot be created. `scale` >= 1 multiplies the 256 x 192 framebuffer. */
SmsSdl3Viewer *sms_sdl3_viewer_open(const char *title, int scale, int want_audio);
/* SEG-120 (ADR 0263): Level 2 extended backgrounds. Attaches the adapter-owned preallocated extension target to the rig's renderer (it survives resets).
 * The viewer sets the target's request from the saved Widescreen Mode once per guest frame (never inside one) and presents the surface only when its
 * stamped sequence/geometry/class are valid; otherwise the original picture is shown. Without this call the viewer stays Original and reports Level 2
 * as Unavailable. Level 2 is at best Partial: the Mode 4 name table wraps, so the extension repeats the scenery already on screen. Returns 0, or -1. */
int sms_sdl3_viewer_attach_extension(SmsSdl3Viewer *viewer, SmsViewerRig *rig);
/* The extension target (tests and automation only; NULL when not attached) and the shared host. */
SmsExtension *sms_sdl3_viewer_extension(SmsSdl3Viewer *viewer);
struct SvHost *sms_sdl3_viewer_sv_host(SmsSdl3Viewer *viewer);
void sms_sdl3_viewer_host(SmsSdl3Viewer *viewer, SmsViewerHost *host);
/* SEG-147-T006 (ADR 0325): a presentation-only composer (a scheduled mod's). It is asked for every presented frame; when it returns 1 it has written the 256 x height RGB888 picture to show (the widescreen
 * extension is then not used for that frame); 0 leaves the viewer's own picture exactly as it was. It receives only the finished framebuffer. NULL detaches. */
typedef int (*SmsSdl3Composer)(const uint8_t *framebuffer, uint32_t height, uint8_t *rgb);
void sms_sdl3_viewer_set_composer(SmsSdl3Viewer *viewer, SmsSdl3Composer composer);
/* SEG-147-T013 (ADR 0356): an AUTHORED widescreen composer (a scheduled mod's, sms_mod_host_wide_surface) and its margin planner (sms_mod_host_set_plan). Once per guest frame the viewer plans the per-side margin from the
 * saved Widescreen Mode and aspect with the shared planner (0 in Original) and hands it to `plan`; every presented frame is first offered to `wide`: 1 = an authored surface to present, 2 = a composed picture and
 * layers without genuine scenery (presented as the native picture, Original), 0 = nothing authored (the native picture). With an authored composer attached the viewer never presents its own generic
 * wrapped extension: a frame without served scenery is the original picture (ADR 0356 fallback contract). Requires sms_sdl3_viewer_attach_extension (the frame identity). NULL detaches. */
struct SvExtendedSurface;
typedef int (*SmsSdl3WideComposer)(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *native_rgb, struct SvExtendedSurface *out);
typedef void (*SmsSdl3WidePlan)(uint32_t side_192, uint32_t side_224);
void sms_sdl3_viewer_set_wide(SmsSdl3Viewer *viewer, SmsSdl3WideComposer wide, SmsSdl3WidePlan plan);
/* SEG-125 (ADR 0273): attaches the performance collector (sv_perf.h) to the shared host; NULL detaches. Presentation-side observation only. */
struct SvPerf;
void sms_sdl3_viewer_set_perf(SmsSdl3Viewer *viewer, struct SvPerf *perf);
const char *sms_sdl3_viewer_renderer_name(const SmsSdl3Viewer *viewer);
/* SEG-132: drops the host audio queued for the abandoned future after a state restore (a no-op without an audio stream). */
void sms_sdl3_viewer_audio_clear(SmsSdl3Viewer *viewer);
/* 1 when an audio stream is open; `overruns` (optional) counts chunks dropped because the queue was full. */
int sms_sdl3_viewer_audio_active(const SmsSdl3Viewer *viewer, uint64_t *overruns);
/* Shows why the guest stopped instead of a blank window; blocks until dismissed (no-op on a headless video driver). */
void sms_sdl3_viewer_stop_screen(SmsSdl3Viewer *viewer, const char *title, const char *detail);
void sms_sdl3_viewer_close(SmsSdl3Viewer *viewer);
#ifdef __cplusplus
}
#endif
#endif
