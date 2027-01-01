#ifndef SEGARECOMP_SV_NET_TEXT_H
#define SEGARECOMP_SV_NET_TEXT_H
/*
 * ADR 0428: the connection to the other player in words, for the overlay of the shared viewer host. Pure functions of SvNetplayInfo (sv_rollback.h): no drawing, no clock. Header-only strict C11.
 *   simple    one line for everybody: the time there and back, and what is wrong when something is
 *   advanced  every figure, for finding out why
 */
#include <stdio.h>

#include "sv_rollback.h"

/* The player's choice (SvVideoSettings.net_info). */
typedef enum SvNetInfoMode { SV_NET_INFO_OFF = 0, SV_NET_INFO_SIMPLE, SV_NET_INFO_ADVANCED, SV_NET_INFO_COUNT } SvNetInfoMode;

#define SV_NET_TEXT_LINES 9
#define SV_NET_TEXT_WIDTH 64

static inline const char *sv_net_quality_name(SvNetplayQuality q) {
  return q == SV_NETPLAY_QUALITY_GOOD ? "good" : q == SV_NETPLAY_QUALITY_FAIR ? "fair" : q == SV_NETPLAY_QUALITY_POOR ? "poor" : "";
}

static inline void sv_net_text_simple(const SvNetplayInfo *i, char out[SV_NET_TEXT_WIDTH]) {
  const char *why = "";
  if (i->silence_ms >= SV_NETPLAY_SILENCE_MS) { snprintf(out, SV_NET_TEXT_WIDTH, "No answer"); return; }
  if (i->ping_ms == SV_NETPLAY_UNKNOWN) { snprintf(out, SV_NET_TEXT_WIDTH, "Connected"); return; }
  if (i->quality == SV_NETPLAY_QUALITY_FAIR || i->quality == SV_NETPLAY_QUALITY_POOR) {   /* the reason a player can do something about */
    if (i->loss_in != SV_NETPLAY_UNKNOWN && i->loss_in >= 50U) why = "  Unstable";
    else why = i->quality == SV_NETPLAY_QUALITY_POOR ? "  Very slow" : "  Slow";
  }
  snprintf(out, SV_NET_TEXT_WIDTH, "%u ms%s", (unsigned)i->ping_ms, why);
}

static inline void sv_net_text_share(uint32_t permille, char out[16]) {
  if (permille == SV_NETPLAY_UNKNOWN) snprintf(out, 16U, "-");
  else snprintf(out, 16U, "%u.%u%%", (unsigned)(permille / 10U), (unsigned)(permille % 10U));
}

/* Returns the number of lines. */
static inline int sv_net_text_advanced(const SvNetplayInfo *i, char out[SV_NET_TEXT_LINES][SV_NET_TEXT_WIDTH]) {
  char a[16], b[16];
  int n = 0;
  if (i->silence_ms >= SV_NETPLAY_SILENCE_MS) snprintf(out[n++], SV_NET_TEXT_WIDTH, "No answer for %u.%u s", (unsigned)(i->silence_ms / 1000U), (unsigned)(i->silence_ms % 1000U / 100U));
  else if (i->ping_ms == SV_NETPLAY_UNKNOWN) snprintf(out[n++], SV_NET_TEXT_WIDTH, "Ping -");
  else snprintf(out[n++], SV_NET_TEXT_WIDTH, "Ping %u ms, varies by %u%s%s", (unsigned)i->ping_ms, (unsigned)i->jitter_ms, i->quality != SV_NETPLAY_QUALITY_NONE ? "   " : "", sv_net_quality_name(i->quality));
  sv_net_text_share(i->loss_in, a);
  sv_net_text_share(i->loss_out, b);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Lost %s in, %s out", a, b);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Guessed %.1f frames ahead, most %u", (double)i->ahead_q4 / 16.0, (unsigned)i->ahead_max);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Corrected %.1f/s, %.0f frames again/s, most %u", (double)i->rollbacks_q4 / 16.0, (double)i->again_q4 / 16.0, (unsigned)i->deepest);
  sv_net_text_share(i->wait_permille, a);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Waited %s of the time", a);
  if (i->delay_needed > i->delay) snprintf(out[n++], SV_NET_TEXT_WIDTH, "Delay %u, no guessing from %u", (unsigned)i->delay, (unsigned)i->delay_needed);
  else snprintf(out[n++], SV_NET_TEXT_WIDTH, "Delay %u", (unsigned)i->delay);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Out %u/s %.1f kB/s, in %u/s %.1f kB/s", (unsigned)i->sent, (double)i->sent_bytes / 1000.0, (unsigned)i->received, (double)i->received_bytes / 1000.0);
  snprintf(out[n++], SV_NET_TEXT_WIDTH, "Player %u, %.1f frames %s, compared %llu times", (unsigned)i->local + 1U, (double)(i->lead_q4 < 0 ? -i->lead_q4 : i->lead_q4) / 16.0, i->lead_q4 < 0 ? "behind" : "ahead", (unsigned long long)i->checks);
  return n;
}

#endif
