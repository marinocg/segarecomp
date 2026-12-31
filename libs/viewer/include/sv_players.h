#ifndef SEGARECOMP_VIEWER_SV_PLAYERS_H
#define SEGARECOMP_VIEWER_SV_PLAYERS_H

/* ADR 0420: which picture goes where when a mod draws one for each player. Pure arithmetic: the adapter records the pictures, the host draws them. */

#ifdef __cplusplus
extern "C" {
#endif

/* The player's choice (SvVideoSettings.other_player). Auto: a small picture when the other player is at another computer, side by side when both are here. */
typedef enum SvOtherPlayer { SV_OTHER_AUTO = 0, SV_OTHER_SMALL, SV_OTHER_BESIDE, SV_OTHER_OFF, SV_OTHER_COUNT } SvOtherPlayer;

typedef struct SvPlayerPicture {
  int drawn;      /* the mod drew a picture for this player; otherwise the game's own picture is theirs */
  int secret;     /* only that player may see it */
} SvPlayerPicture;

enum { SV_PICTURE_NONE = -2, SV_PICTURE_GAME = -1 };   /* or 0 / 1: the picture drawn for player 1 / 2 */
typedef struct SvPlayersPlan { int main, second, beside; } SvPlayersPlan;

/* `local`: 0 / 1 = online, this computer is that player's; -1 = both players look at this screen. */
static inline SvPlayersPlan sv_players_plan(const SvPlayerPicture picture[2], int local, SvOtherPlayer choice) {
  SvPlayersPlan p;
  const int me = local == 1 ? 1 : 0, other = 1 - me;
  p.main = picture[me].drawn && (local >= 0 || !picture[me].secret) ? me : SV_PICTURE_GAME;   /* a secret picture never reaches a shared screen */
  p.second = picture[other].drawn ? (picture[other].secret ? SV_PICTURE_NONE : other) : SV_PICTURE_GAME;
  if (p.second == p.main || choice == SV_OTHER_OFF) p.second = SV_PICTURE_NONE;
  p.beside = p.second != SV_PICTURE_NONE && (choice == SV_OTHER_BESIDE || (choice == SV_OTHER_AUTO && local < 0));
  return p;
}

#ifdef __cplusplus
}
#endif
#endif
