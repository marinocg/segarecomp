// The mods of a Saturn program (ADR 0403): the one phase scheduler that a native C11 provider and
// the Luau adapter share. A program without a mod links none of this.
//
// The host calls it where a field of the picture starts, both processors between instructions. A
// callback takes no guest time. What it asks for is checked against the capabilities, the phase and
// the ranges the package declared; what is refused is a fault: the changes of that callback are
// dropped, the mod is off for the rest of the session and the game goes on without it.
#ifndef SEGARECOMP_SATURN_MOD_H
#define SEGARECOMP_SATURN_MOD_H
#include "../machine.h"
#include "../scene.h"
#include <stdint.h>

// An image of the package, in one buffer with the others: RGBA, a word a dot.
typedef struct {
  const char *path;
  uint32_t width, height, at;
} sat_mod_image;

// The drawing list of a picture and what the mod wants of it. `sprites` is changed in place.
typedef struct {
  sat_scene_sprite *sprites;
  uint32_t count;
} sat_mod_list;

// Attaches the program's mod. NULL, or why not (a stable class). `print` gets its log lines.
const char *sat_mod_start(sat_machine *, void (*print)(const char *line));
int sat_mod_images(const sat_mod_image *, uint32_t count); // before the first field
// The two halves of a boundary. After the first, the pads of the new field are set; `list` is NULL
// when the picture shows no new list.
void sat_mod_ended(uint64_t field, const sat_mod_list *list);
void sat_mod_begun(uint64_t field);
// Does the mod want the drawing list?
int sat_mod_draws(void);
// The mod's own state behind a save state: appended to it, or taken off its end again (`size`
// becomes the state's own). NULL, or why not.
const char *sat_mod_save(uint8_t **data, uint32_t *size);
const char *sat_mod_load(const uint8_t *data, size_t *size, int commit);
// The console was switched off and on: `reset` runs again.
void sat_mod_reset(void);
void sat_mod_summary(void (*print)(const char *line));
// The disc in the drive and how many the game has (ADR 0433): the host says so at the start and
// after every change. What a callback asked for, once: the disc to put in, or 0.
void sat_mod_discs(unsigned number, unsigned count);
unsigned sat_mod_next_disc(void);
// The Luau adapter reports a fault of the script.
void sat_mod_fault(const char *cause);
#endif
