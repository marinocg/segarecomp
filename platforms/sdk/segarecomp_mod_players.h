/* segarecomp_mod_players.h -- a picture for each player (ADR 0420). Capability `render.players`, ABI 2 minor 10; the same for every platform whose feature table has `players`.
 *
 * Two people play on one screen, or each on their own computer. A mod describes, in its `render` callback, the picture of a player who should see something else than the game's own picture; the host puts each one where
 * that player looks: online the player's own is the whole window and the other's is a small one in the corner, on a shared screen the two share it, one above the other or side by side, and the player can choose otherwise.
 *
 * The mod is never told at which computer it runs. Online both computers run the same game with the same mod, and everything that follows from the game must follow alike on both. */
#ifndef SEGARECOMP_MOD_PLAYERS_H
#define SEGARECOMP_MOD_PLAYERS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEGA_MOD_PLAYERS_VIEW_WIDTH 320U      /* up to here a picture is shown whole wherever it stands */
#define SEGA_MOD_PLAYERS_VIEW_MAX_WIDTH 1664U /* a wider one is a widescreen picture: its middle 320 columns are the picture, the rest lies beside it; an even width */
#define SEGA_MOD_PLAYERS_VIEW_MAX_HEIGHT 240U
#define SEGA_MOD_PLAYERS_SECRET 1U /* only that player may see it: shown online to that player alone, and never on a shared screen (hidden hands, fog of war) */
#define SEGA_MOD_PLAYERS_SMALL 2U  /* what the small picture in the corner shows for that player, where it should be less than the whole one: without a status display that nobody could read there. At most 320 wide */

#define SEGA_MOD_PLAYERS_PROCESSOR_MAX 233U

typedef struct SegaModPlayersApi {
  uint32_t size; /* the host's sizeof */
  uint32_t reserved;
  /* Any phase. 1 while two computers play this game together, 0 otherwise. It changes between two frames, at the same frame on both computers, so a rule of the game may depend on it. */
  uint32_t (*online)(void);
  /* `render` only. The picture of `player` (1 or 2) for the frame this callback describes: width x height pixels of 4 bytes (R, G, B, unused), rows top to bottom, tightly packed. It is copied. A player without one sees
   * the game's own picture. The last call for a player wins, for the whole picture and for the small one (`flags` SMALL, which goes with no other flag). SEGA_MOD_OK; a wrong player, a size of 0 or above the maximum, an odd width above 320, NULL or unknown flags are a range fault, another phase is a phase
   * fault.
   *
   * Widescreen: draw 320 + 2 * margin columns, the margin being the one the console's frame view reports for this frame (Genesis: `SegaGenesisFrameView::side`, 0 when nothing is shown beside the picture). They fill
   * the player's part of the window: all of it, or one half where two share it. The margin is the one that this part needs, and 0 where it is no wider than the console's picture. The small picture in the corner (without one of
   * its own) shows the middle 320 columns, and so does a width that does not fit the player's widescreen setting. */
  int (*view)(uint32_t player, uint32_t width, uint32_t height, const uint8_t *rgba, uint32_t flags);
  /* `frame-begin`, `input`, `post-input` and `frame-end` (ADR 0422). The console's main processor at no less than `percent` of its speed, 100 to SEGA_MOD_PLAYERS_PROCESSOR_MAX, for a game that has to run the world around
   * two players who are apart, which its own processor cannot always do in a frame. It holds from the end of this callback until it is asked for again, is part of the saved state, and ends with a reset or a fault; 100
   * is the console's own. Pictures, sound and interrupts keep their time. It changes the game, so let it follow from the game's memory alone, and ask for no more than is needed. SEGA_MOD_OK; another number is a range
   * fault, another phase a phase fault. Present when `size` reaches it. */
  int (*processor)(uint32_t percent);
} SegaModPlayersApi;

#ifdef __cplusplus
}
#endif
#endif
