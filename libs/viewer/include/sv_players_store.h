#ifndef SEGARECOMP_VIEWER_SV_PLAYERS_STORE_H
#define SEGARECOMP_VIEWER_SV_PLAYERS_STORE_H
/* ADR 0427: what a mod drew for each player in the frame just rendered (sv_players_record.hpp writes it, the console's presenter reads it). */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct SvPlayersPicture { const uint8_t *rgb; int w, h, secret; } SvPlayersPicture;   /* RGB24, tightly packed; rgb NULL = none: the game's own picture is this player's */
#define SV_PLAYERS_WIDTH 320   /* SEGA_MOD_PLAYERS_VIEW_WIDTH: a wider picture is a widescreen one around its middle columns */
typedef struct SvPlayersStore {
  SvPlayersPicture picture[2];
  SvPlayersPicture small[2];   /* what the small picture shows for that player instead */
} SvPlayersStore;
#ifdef __cplusplus
}
#endif
#endif
