#ifndef SEGARECOMP_VIEWER_SV_PLAYERS_H
#define SEGARECOMP_VIEWER_SV_PLAYERS_H

/* ADR 0427: which picture goes where when a mod draws one for each player. Pure arithmetic: the adapter records the pictures, the host draws them. */

#ifdef __cplusplus
extern "C" {
#endif

/* The player's choice (SvVideoSettings.other_player). Auto: a small picture when the other player is at another computer. When both are here: one above the other when
 * the pictures are widescreen ones, else, and where the window has room for two widescreen pictures side by side (from 8:3), side by side. */
typedef enum SvOtherPlayer { SV_OTHER_AUTO = 0, SV_OTHER_SMALL, SV_OTHER_BESIDE, SV_OTHER_OFF, SV_OTHER_STACKED, SV_OTHER_COUNT } SvOtherPlayer;

/* How the two share the window: not at all (one fills it, the other is small in the corner or hidden), each the left / right half, or each the upper / lower half. */
typedef enum SvPlayersParts { SV_PARTS_WHOLE = 0, SV_PARTS_BESIDE, SV_PARTS_STACKED } SvPlayersParts;

typedef struct SvPlayerPicture {
  int drawn;      /* the mod drew a picture for this player; otherwise the game's own picture is theirs */
  int secret;     /* only that player may see it */
} SvPlayerPicture;

enum { SV_PICTURE_NONE = -2, SV_PICTURE_GAME = -1 };   /* or 0 / 1: the picture drawn for player 1 / 2 */
typedef struct SvPlayersPlan { int main, second; SvPlayersParts parts; } SvPlayersPlan;

/* `local`: 0 / 1 = online, this computer is that player's; -1 = both players look at this screen. `stack`: the player asked for widescreen, the mod drew it, and
 * half the window's width is not enough for it. */
static inline SvPlayersPlan sv_players_plan(const SvPlayerPicture picture[2], int local, SvOtherPlayer choice, int stack) {
  SvPlayersPlan p;
  const int me = local == 1 ? 1 : 0, other = 1 - me;
  p.main = picture[me].drawn && (local >= 0 || !picture[me].secret) ? me : SV_PICTURE_GAME;   /* a secret picture never reaches a shared screen */
  p.second = picture[other].drawn ? (picture[other].secret ? SV_PICTURE_NONE : other) : SV_PICTURE_GAME;
  if (p.second == p.main || choice == SV_OTHER_OFF) p.second = SV_PICTURE_NONE;
  p.parts = SV_PARTS_WHOLE;
  if (p.second != SV_PICTURE_NONE) {
    if (choice == SV_OTHER_BESIDE) p.parts = SV_PARTS_BESIDE;
    else if (choice == SV_OTHER_STACKED) p.parts = SV_PARTS_STACKED;
    else if (choice == SV_OTHER_AUTO && local < 0) p.parts = stack ? SV_PARTS_STACKED : SV_PARTS_BESIDE;
  }
  return p;
}

/* What the NEXT picture is made for, given how this one was shown: a mod draws as wide as it is asked to, so Auto asks for what stacking needs and stands them side by side when it gets no widescreen picture. */
static inline SvPlayersParts sv_players_next(SvPlayersPlan shown, SvOtherPlayer choice, int stack) {
  return shown.parts == SV_PARTS_BESIDE && choice == SV_OTHER_AUTO && stack ? SV_PARTS_STACKED : shown.parts;
}

/* The first frame on which two share the window was still made for the whole of it, too narrow for their halves: it shows the first picture alone, and the next one has both. `made_for`, `next`: what this frame was
 * asked for, and what the next one is. Only for widescreen; a 4:3 picture fits every part. */
static inline SvPlayersPlan sv_players_settle(SvPlayersPlan plan, SvPlayersParts made_for, SvPlayersParts next) {
  if (made_for == SV_PARTS_WHOLE && next != SV_PARTS_WHOLE) { plan.second = SV_PICTURE_NONE; plan.parts = SV_PARTS_WHOLE; }
  return plan;
}

#ifdef __cplusplus
}
#endif
#endif
