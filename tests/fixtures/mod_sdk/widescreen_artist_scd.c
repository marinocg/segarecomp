/* SEG-148-T015: the Sega CD build of the widescreen artist (widescreen_artist.h); the package source of tests/mod_scd_widescreen_test.py (entry segarecomp_mod_provider) and, renamed with
 * -DWS_ENTRY=widescreen_scd_provider, a unit of the in-process parity test. */
#include <segarecomp_mod_scd.h>
typedef SegaCdFeatures WsFeatures;
#define WS_STATE g_widescreen_scd
#ifndef WS_ENTRY
#define WS_ENTRY segarecomp_mod_provider
#endif
#include "widescreen_artist.h"
