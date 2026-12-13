/* SEG-148-T015: a Sega CD provider written for ABI 2 minor 6 (before the presentation members of SegaCdFeatures were appended). Compiled with SEGA_MOD_TARGET_ABI_MINOR=6U it must still build against the
 * current header, see the minor-7 members only as their placeholders and run unchanged. Strict C11. */
#include <segarecomp_mod_scd.h>

unsigned g_scd_minor6_calls, g_scd_minor6_audio_null, g_scd_minor6_placeholders_null;

static void minor6_phase(void *state, const SegaModHost *host) {
  const SegaCdFeatures *f = (const SegaCdFeatures *)host->platform_features;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_FRAME_END) return;
  ++g_scd_minor6_calls;
  g_scd_minor6_audio_null = f->audio == NULL;   /* a minor-6 member */
  g_scd_minor6_placeholders_null = f->e_abi_minor_7_required_render == NULL && f->e_abi_minor_7_required_frame == NULL && f->e_abi_minor_7_required_vdp == NULL;
}

static const SegaModProvider minor6_provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 6U, SEGA_MOD_PLATFORM, "synthetic-minor6", 1U, NULL, minor6_phase, NULL, NULL, NULL,
                                                {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};

const SegaModProvider *scd_minor6_provider(void **state_out) {
  if (state_out != NULL) *state_out = NULL;
  return &minor6_provider;
}
