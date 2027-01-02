// The mods' scheduler of a Saturn program (ADR 0403), by a provider that does what it is told:
// memory and the processors' caches, pads, the drawing list, what is refused, and mod state.
#include "cd.h"
#include "internal.h"
#include "mod/sat_mod.h"
#include <assert.h>
#include <segarecomp_mod_saturn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The build's constants: three ranges, every capability but the log.
#define CAP(n) (UINT64_C(1) << (n))
const char sat_mod_identity[] = "0", sat_mod_id[] = "test";
const uint64_t sat_mod_required[2] = {CAP(SEGA_MOD_CAP_MEMORY_READ) |
                                      CAP(SEGA_MOD_CAP_MEMORY_WRITE) |
                                      CAP(SEGA_MOD_CAP_INPUT_READ) |
                                      CAP(SEGA_MOD_CAP_INPUT_INTERCEPT) |
                                      CAP(SEGA_MOD_CAP_STATE_MOD) | CAP(SEGA_MOD_CAP_DRAWING_READ) |
                                      CAP(SEGA_MOD_CAP_DRAWING_EDIT) |
                                      CAP(SEGA_MOD_CAP_DISC_CHANGE)},
               sat_mod_optional[2] = {0};
const uint32_t sat_mod_reads = 6, sat_mod_writes = 2; // both read, high RAM written
const uint32_t sat_mod_state_schema = 7, sat_mod_range_count = 3;
const uint32_t sat_mod_ranges[][4] = {{1, 0x100, 0x20, 3}, {1, 0x200, 4, 1}, {2, 0, 0x10, 1}};
const uint8_t sat_mod_disc[32] = {0xd1};
uint32_t sat_mod_phases(void) { return 0x19e; }

static uint8_t remembered;
static char order[256];
static void (*act)(const SegaModHost *);
static uint32_t when;
static void phase(void *state, const SegaModHost *host) {
  assert(state == &remembered && host->platform == 4);
  const char name[] = {(char)('0' + host->phase), 0};
  if (strlen(order) < sizeof order - 1)
    strcat(order, name);
  if (act && host->phase == when)
    act(host);
}
static int save(void *state, uint8_t *out, uint32_t cap, uint32_t *length) {
  assert(cap >= 1);
  *out = *(uint8_t *)state, *length = 1;
  return 0;
}
static int load(void *state, const uint8_t *in, uint32_t length) {
  if (length != 1 || *in == 0xbd)
    return 1;
  *(uint8_t *)state = *in;
  return 0;
}
const SegaModProvider *segarecomp_mod_provider(void **state) {
  static const SegaModProvider provider = {.size = sizeof provider,
                                           .abi_major = 2,
                                           .required_minor = 8,
                                           .platform = SEGA_MOD_PLATFORM_SATURN,
                                           .name = "test",
                                           .phase = phase,
                                           .save_state = save,
                                           .load_state = load};
  *state = &remembered;
  return &provider;
}

static sat_machine board;
static sat_video video;
static sat_cd cd;
static char said[4096];
static void print(const char *line) { strncat(said, line, sizeof said - strlen(said) - 1); }

static uint32_t value;
static void writes(const SegaModHost *h) {
  assert(!h->write(1, 0x100, 4, 0x11223344) && !h->write(1, 0x102, 1, 0x99));
  assert(!h->read(1, 0x100, 4, &value) && value == 0x11229944); // its own writes
  assert(!h->read(1, 0x200, 2, &value) && value == 0xabcd && !h->read(2, 2, 1, &value) &&
         value == 5);
}
static void outside(const SegaModHost *h) {
  assert(!h->write(1, 0x104, 4, 1)); // and is dropped with the rest
  assert(h->write(1, 0x11e, 4, 1) == SEGA_MOD_E_RANGE);
}
static void presses(const SegaModHost *h) {
  uint32_t pad = 0;
  assert(!h->input_get(1, &pad) && pad == SEGA_SATURN_BUTTON_START);
  assert(!h->input_set(1, SEGA_SATURN_BUTTON_A | SEGA_SATURN_BUTTON_LEFT));
}
static void draws(const SegaModHost *h) {
  const SegaSaturnDrawingApi *d = ((const SegaSaturnFeatures *)h->platform_features)->drawing;
  assert(((const SegaSaturnFeatures *)h->platform_features)->disc_identity[0] == 0xd1);
  if (!d->count())
    return;
  SegaSaturnSprite s;
  assert(d->count() == 4 && !d->get(1, &s) && s.x[2] == 30 && s.source == 0x5000 && s.flags == 1);
  assert(!d->hide(0) && !d->move(1, 5, -6) && !d->move(1, 1, 0) &&
         !d->pin(2, SEGA_SATURN_PIN_RIGHT));
  assert(!d->pin(3, SEGA_SATURN_PIN_LEFT) && !d->pin(3, SEGA_SATURN_PIN_NONE));
  assert(!d->image(3, "images/b.rgba"));
}
static void wrong_image(const SegaModHost *h) {
  const SegaSaturnDrawingApi *d = ((const SegaSaturnFeatures *)h->platform_features)->drawing;
  assert(!d->hide(1) && d->image(0, "images/c.rgba") == SEGA_MOD_E_ASSET_UNDECLARED);
}
static uint32_t wanted_disc = 2;
static void other_disc(const SegaModHost *host) {
  const SegaSaturnDiscApi *disc = ((const SegaSaturnFeatures *)host->platform_features)->disc;
  assert(disc && disc->count() == 2);
  (void)disc->change(wanted_disc);
}
static void too_late(const SegaModHost *h) { // the pads are read after input
  assert(h->input_set(1, 0) == SEGA_MOD_E_PHASE);
}

static void start(uint32_t at, void (*what)(const SegaModHost *)) {
  // One program has one scheduler: another start is another program.
  static const sat_vector boot[] = {{1, 0x20000000, 0x06100000, SAT_LOW, 0, 0, 0},
                                    {1, 0x20000000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  memset(&board, 0, sizeof board);
  assert(sat_init(&board, boot, SAT_HZ) == SH2_OK);
  sat_video_init(&video, 0);
  board.video = &video, board.cd = &cd;
  *said = *order = 0;
  when = at, act = what;
  assert(!sat_mod_start(&board, print));
}

int main(void) {
  static const sat_mod_image images[] = {{"images/a.rgba", 2, 1, 0}, {"images/b.rgba", 3, 4, 2}};

  start(SEGA_MOD_PHASE_POST_INPUT, writes);
  board.high[0x200] = 0xab, board.high[0x201] = 0xcd, board.low[2] = 5;
  // A processor holds the line of the written word in its cache.
  uint32_t x = 0x11;
  assert(sat_bus(&board.chip[0], 0xfffffe92, 1, 1, &x) == SH2_OK);
  assert(sat_bus(&board.chip[0], SAT_HIGH + 0x100, 4, 0, &x) == SH2_OK && !x);
  assert(sat_hit(&board.chip[0], SAT_HIGH + 0x100, 0));
  sat_mod_ended(0, NULL);
  sat_mod_begun(0);
  assert(!strcmp(order, "1234") && !*said); // reset, frame-begin, input, post-input
  assert(sat_read_be(board.high + 0x100, 4) == 0x11229944);
  assert(sat_bus(&board.chip[0], SAT_HIGH + 0x100, 4, 0, &x) == SH2_OK && x == 0x11229944);
  sat_mod_ended(0, NULL), sat_mod_begun(1);
  assert(!strcmp(order, "123478234"));

  // Outside its ranges: nothing of the callback stays, and the mod is over.
  act = outside;
  board.high[0x107] = 3;
  sat_mod_ended(1, NULL), sat_mod_begun(2);
  assert(!strcmp(said, "E_MOD_FAULT cause=range mod=test phase=post-input frame=2") &&
         board.high[0x107] == 3);
  *order = 0;
  sat_mod_ended(2, NULL), sat_mod_begun(3);
  assert(!*order && !sat_mod_draws());

  start(SEGA_MOD_PHASE_INPUT, presses);
  sat_pad(&board, 0, 1, SEGA_SATURN_BUTTON_START);
  sat_mod_begun(0);
  assert(board.smpc.buttons[0] == (uint16_t) ~(SEGA_SATURN_BUTTON_A | SEGA_SATURN_BUTTON_LEFT));
  start(SEGA_MOD_PHASE_POST_INPUT, too_late);
  sat_mod_begun(0);
  assert(strstr(said, "cause=phase"));

  // The disc drive: asked for once, and only a disc the game has.
  start(SEGA_MOD_PHASE_FRAME_BEGIN, other_disc);
  sat_mod_discs(1, 2);
  sat_mod_begun(0);
  assert(sat_mod_next_disc() == 2 && !sat_mod_next_disc() && !*said);
  sat_mod_discs(2, 2);
  wanted_disc = 3;
  sat_mod_ended(0, NULL), sat_mod_begun(1);
  assert(!sat_mod_next_disc() && strstr(said, "cause=range"));
  wanted_disc = 2;

  // The drawing list: edits stay, unless the callback fails.
  sat_scene_sprite sprites[4] = {
      {.flags = 1}, {.flags = 1, .source = 0x5000}, {.flags = 64}, {.flags = 1}};
  for (int i = 0; i < 4; ++i)
    for (int k = 0; k < 4; ++k)
      sprites[i].x[k] = 10 * i + 10 * k, sprites[i].y[k] = 7;
  const sat_mod_list list = {sprites, 4};
  start(SEGA_MOD_PHASE_RENDER, draws);
  sat_mod_images(images, 2);
  sat_mod_begun(0);
  assert(sat_mod_draws());
  sat_mod_ended(0, NULL); // the picture shows the old list: there is none to change
  sat_mod_ended(1, &list);
  assert(!*said && sprites[0].flags == (1 | SAT_SPRITE_HIDDEN));
  assert(sprites[1].flags == (1 | SAT_SPRITE_MOVED) && sprites[1].x[0] == 16 &&
         sprites[1].y[3] == 1);
  assert(sprites[2].flags == (64 | SAT_SPRITE_PIN_RIGHT));
  assert(sprites[3].flags == (1 | SAT_SPRITE_IMAGE) && sprites[3].clip[6] == 2 &&
         sprites[3].clip[7] == (4 << 16 | 3));
  start(SEGA_MOD_PHASE_RENDER, wrong_image);
  sat_mod_images(images, 2);
  sprites[1].flags = 1;
  sat_mod_begun(0), sat_mod_ended(0, &list);
  assert(strstr(said, "cause=image") && sprites[1].flags == 1);

  // Its state goes behind the machine's own, and comes back; what is refused changes nothing.
  start(0, NULL);
  sat_mod_begun(0);
  uint8_t *data = malloc(3);
  uint32_t size = 3;
  memcpy(data, "abc", 3);
  remembered = 42;
  assert(!sat_mod_save(&data, &size) && size == 3 + 1 + 13 && !memcmp(data, "abc*", 4));
  remembered = 0;
  size_t own = size;
  assert(!sat_mod_load(data, &own, 0) && own == 3 && !remembered);
  own = size;
  assert(!sat_mod_load(data, &own, 1) && own == 3 && remembered == 42);
  data[3] = 0xbd, own = size;
  assert(sat_mod_load(data, &own, 1) && remembered == 42);
  data[size - 12] ^= 1, own = size; // another schema
  assert(sat_mod_load(data, &own, 1));
  own = 3;
  assert(!sat_mod_load(data, &own, 1) && own == 3); // a state without one
  free(data);
  return 0;
}
