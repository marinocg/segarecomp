#include "sat_mod.h"
#include "../cd.h"
#include "../internal.h"
#include "../video.h"
#include <segarecomp_mod_saturn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The build's generated artifact.
extern const char sat_mod_identity[], sat_mod_id[];
extern const uint64_t sat_mod_required[2], sat_mod_optional[2];
extern const uint32_t sat_mod_reads, sat_mod_writes; // bit 1 << SegaSaturnSpace
extern const uint32_t sat_mod_range_count, sat_mod_state_schema;
extern const uint32_t sat_mod_ranges[][4]; // space, offset, length, 1 read | 2 write
extern const uint8_t sat_mod_disc[32];
extern uint32_t sat_mod_phases(void); // valid after segarecomp_mod_provider

enum { WRITES = 1024, WRITE_BYTES = 16384, LINES = 16, LINE = 256, STATE = 65536, FAR = 4096 };
#define PHASE(p) (1u << (p))
enum {
  READING = PHASE(SEGA_MOD_PHASE_RESET) | PHASE(SEGA_MOD_PHASE_FRAME_BEGIN) |
            PHASE(SEGA_MOD_PHASE_INPUT) | PHASE(SEGA_MOD_PHASE_POST_INPUT) |
            PHASE(SEGA_MOD_PHASE_FRAME_END),
  WRITING = PHASE(SEGA_MOD_PHASE_FRAME_BEGIN) | PHASE(SEGA_MOD_PHASE_POST_INPUT) |
            PHASE(SEGA_MOD_PHASE_FRAME_END),
  PADS = PHASE(SEGA_MOD_PHASE_FRAME_BEGIN) | PHASE(SEGA_MOD_PHASE_INPUT) |
         PHASE(SEGA_MOD_PHASE_POST_INPUT)
};

typedef struct {
  uint32_t space, offset, width, value;
} staged_write;

static struct {
  sat_machine *machine;
  const SegaModProvider *provider;
  void *state;
  SegaModHost host;
  SegaSaturnFeatures features;
  SegaSaturnDrawingApi drawing;
  SegaSaturnDiscApi disc;
  unsigned disc_number, disc_count, disc_wanted, disc_next;
  void (*print)(const char *);
  int running, off, begun;
  int status; // the first refusal of the callback
  const char *cause;
  staged_write writes[WRITES];
  uint32_t written, bytes;
  char lines[LINES][LINE + 1];
  uint32_t logged;
  uint32_t pads[2], earlier[2], wanted[2];
  int changed[2];
  const sat_mod_image *images;
  uint32_t image_count;
  const sat_mod_list *list;
  sat_scene_sprite *edited; // a copy that is kept only if the callback ends well
  uint32_t room;
  uint64_t callbacks, commits, edits, lists;
  char fault[160];
} mod;

static const char *phase_name(uint32_t phase) {
  static const char *const names[] = {"",          "reset",      "frame-begin",
                                      "input",     "post-input", "hook-entry",
                                      "hook-exit", "frame-end",  "render"};
  return phase < sizeof names / sizeof *names ? names[phase] : "";
}
static const char *status_name(int status) {
  static const char *const names[] = {"ok",        "capability",   "space",      "range",
                                      "alignment", "readonly",     "owner",      "budget",
                                      "phase",     "audio-target", "audio-name", "image"};
  return status > 0 && (unsigned)status < sizeof names / sizeof *names ? names[status] : "range";
}
static int granted(unsigned id) { return sega_mod_is_granted(&mod.host, id); }
static int refuse(int status) {
  if (!mod.status)
    mod.status = status;
  return status;
}

// ---- memory ----

static uint8_t *ram_of(uint32_t space) {
  return space == SEGA_SATURN_SPACE_HIGH_RAM  ? mod.machine->high
         : space == SEGA_SATURN_SPACE_LOW_RAM ? mod.machine->low
                                              : NULL;
}
static int declared(uint32_t space, uint32_t offset, uint32_t width, uint32_t mode) {
  for (uint32_t i = 0; i < sat_mod_range_count; ++i) {
    const uint32_t *r = sat_mod_ranges[i];
    if (r[0] == space && r[3] & mode && offset >= r[1] &&
        (uint64_t)offset + width <= (uint64_t)r[1] + r[2])
      return 1;
  }
  return 0;
}
// What a read and a write are refused for alike.
static int legal(uint32_t space, uint32_t offset, uint32_t width, uint32_t mode, uint32_t spaces) {
  if (space != SEGA_SATURN_SPACE_HIGH_RAM && space != SEGA_SATURN_SPACE_LOW_RAM)
    return SEGA_MOD_E_SPACE;
  if (!(spaces >> space & 1))
    return SEGA_MOD_E_CAPABILITY; // each space has its own
  if (width != 1 && width != 2 && width != 4)
    return SEGA_MOD_E_RANGE;
  if (width > 1 && offset & 1)
    return SEGA_MOD_E_ALIGNMENT;
  return declared(space, offset, width, mode) ? SEGA_MOD_OK : SEGA_MOD_E_RANGE;
}

static int service_read(uint32_t space, uint32_t offset, uint32_t width, uint32_t *value) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(SEGA_MOD_CAP_MEMORY_READ))
    return refuse(SEGA_MOD_E_CAPABILITY);
  if (!(READING & PHASE(mod.host.phase)))
    return refuse(SEGA_MOD_E_PHASE);
  const int bad = legal(space, offset, width, 1, sat_mod_reads);
  if (bad || !value)
    return refuse(bad ? bad : SEGA_MOD_E_RANGE);
  uint32_t out = sat_read_be(ram_of(space) + offset, width);
  for (uint32_t i = 0; i < mod.written; ++i) { // a callback sees its own writes
    const staged_write *w = &mod.writes[i];
    for (uint32_t k = 0; w->space == space && k < w->width; ++k)
      if (w->offset + k >= offset && w->offset + k < offset + width) {
        const uint32_t up = 8 * (width - 1 - (w->offset + k - offset));
        out = (out & ~(255u << up)) | (w->value >> 8 * (w->width - 1 - k) & 255u) << up;
      }
  }
  *value = out;
  return SEGA_MOD_OK;
}

static int service_write(uint32_t space, uint32_t offset, uint32_t width, uint32_t value) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(SEGA_MOD_CAP_MEMORY_WRITE))
    return refuse(SEGA_MOD_E_CAPABILITY);
  if (!(WRITING & PHASE(mod.host.phase)))
    return refuse(SEGA_MOD_E_PHASE);
  const int bad = legal(space, offset, width, 2, sat_mod_writes);
  if (bad || (width < 4 && value >> 8 * width))
    return refuse(bad ? bad : SEGA_MOD_E_RANGE);
  if (mod.written == WRITES || mod.bytes + width > WRITE_BYTES)
    return refuse(SEGA_MOD_E_BUDGET);
  mod.writes[mod.written++] = (staged_write){space, offset, width, value};
  mod.bytes += width;
  return SEGA_MOD_OK;
}

static void commit(const staged_write *w) {
  const uint32_t base = w->space == SEGA_SATURN_SPACE_HIGH_RAM ? SAT_HIGH : SAT_LOW;
  uint8_t *ram = ram_of(w->space) + w->offset;
  for (uint32_t k = 0; k < w->width; ++k) {
    ram[k] = (uint8_t)(w->value >> 8 * (w->width - 1 - k));
    // A processor that has the word in its cache would go on with the old one.
    for (unsigned i = 0; i < 2; ++i) {
      uint8_t *held = sat_hit(&mod.machine->chip[i], base + w->offset + k, 0);
      if (held)
        *held = ram[k];
    }
  }
  sat_changed(mod.machine, ram, w->width);
}

// ---- pads and log ----

static int service_pad(uint32_t port, uint32_t *buttons) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(SEGA_MOD_CAP_INPUT_READ))
    return refuse(SEGA_MOD_E_CAPABILITY);
  if (!(PADS & PHASE(mod.host.phase)))
    return refuse(SEGA_MOD_E_PHASE);
  if (!buttons || port < 1 || port > 2)
    return refuse(SEGA_MOD_E_RANGE);
  *buttons = mod.host.phase == SEGA_MOD_PHASE_FRAME_BEGIN ? mod.earlier[port - 1]
             : mod.changed[port - 1]                      ? mod.wanted[port - 1]
                                                          : mod.pads[port - 1];
  return SEGA_MOD_OK;
}
static int service_press(uint32_t port, uint32_t buttons) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(SEGA_MOD_CAP_INPUT_INTERCEPT))
    return refuse(SEGA_MOD_E_CAPABILITY);
  if (mod.host.phase != SEGA_MOD_PHASE_INPUT)
    return refuse(SEGA_MOD_E_PHASE);
  if (port < 1 || port > 2 || buttons & ~0xfff8u)
    return refuse(SEGA_MOD_E_RANGE);
  mod.wanted[port - 1] = buttons;
  mod.changed[port - 1] = 1;
  return SEGA_MOD_OK;
}
static void service_log(const char *text, uint32_t length) {
  if (!mod.running)
    return;
  if (!granted(SEGA_MOD_CAP_HOST_LOG) || (!text && length) || mod.logged == LINES) {
    (void)refuse(!granted(SEGA_MOD_CAP_HOST_LOG) ? SEGA_MOD_E_CAPABILITY
                 : mod.logged == LINES           ? SEGA_MOD_E_BUDGET
                                                 : SEGA_MOD_E_RANGE);
    return;
  }
  char *line = mod.lines[mod.logged++];
  if (length > LINE)
    length = LINE;
  for (uint32_t i = 0; i < length; ++i)
    line[i] = text[i] >= 0x20 && text[i] <= 0x7e ? text[i] : '?';
  line[length] = 0;
}

// ---- the drawing list ----

static int listing(unsigned capability) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(capability))
    return refuse(SEGA_MOD_E_CAPABILITY);
  return mod.host.phase == SEGA_MOD_PHASE_RENDER ? SEGA_MOD_OK : refuse(SEGA_MOD_E_PHASE);
}
static uint32_t drawing_count(void) {
  return listing(SEGA_MOD_CAP_DRAWING_READ) || !mod.list ? 0 : mod.list->count;
}
static int one(uint32_t index, unsigned capability, sat_scene_sprite **out) {
  const int bad = listing(capability);
  if (bad)
    return bad;
  if (!mod.list || index >= mod.list->count)
    return refuse(SEGA_MOD_E_RANGE);
  *out = &mod.edited[index];
  return SEGA_MOD_OK;
}
static int drawing_get(uint32_t index, SegaSaturnSprite *out) {
  sat_scene_sprite *s;
  const int bad = one(index, SEGA_MOD_CAP_DRAWING_READ, &s);
  if (bad || !out)
    return bad ? bad : refuse(SEGA_MOD_E_RANGE);
  memset(out, 0, sizeof *out);
  memcpy(out->x, s->x, sizeof out->x);
  memcpy(out->y, s->y, sizeof out->y);
  out->flags =
      s->flags & (SAT_SPRITE_TEXTURED | SAT_SPRITE_GOURAUD | SAT_SPRITE_LINE | SAT_SPRITE_MESH);
  out->source = s->source, out->width = s->width, out->height = s->height;
  out->color = s->color, out->mode = s->mode, out->address = s->address;
  return SEGA_MOD_OK;
}
static int drawing_hide(uint32_t index) {
  sat_scene_sprite *s;
  const int bad = one(index, SEGA_MOD_CAP_DRAWING_EDIT, &s);
  if (!bad)
    s->flags |= SAT_SPRITE_HIDDEN;
  return bad;
}
static int drawing_move(uint32_t index, int32_t dx, int32_t dy) {
  sat_scene_sprite *s;
  const int bad = one(index, SEGA_MOD_CAP_DRAWING_EDIT, &s);
  if (bad || dx < -FAR || dx > FAR || dy < -FAR || dy > FAR)
    return bad ? bad : refuse(SEGA_MOD_E_RANGE);
  for (unsigned k = 0; k < 4; ++k)
    s->x[k] += dx, s->y[k] += dy;
  s->flags |= SAT_SPRITE_MOVED;
  return SEGA_MOD_OK;
}
static int drawing_pin(uint32_t index, uint32_t pin) {
  sat_scene_sprite *s;
  const int bad = one(index, SEGA_MOD_CAP_DRAWING_EDIT, &s);
  if (bad || pin > SEGA_SATURN_PIN_RIGHT)
    return bad ? bad : refuse(SEGA_MOD_E_RANGE);
  s->flags &= ~(uint32_t)(SAT_SPRITE_PIN_LEFT | SAT_SPRITE_PIN_RIGHT);
  s->flags |= pin == SEGA_SATURN_PIN_LEFT    ? SAT_SPRITE_PIN_LEFT
              : pin == SEGA_SATURN_PIN_RIGHT ? SAT_SPRITE_PIN_RIGHT
                                             : 0u;
  return SEGA_MOD_OK;
}
static int drawing_image(uint32_t index, const char *path) {
  sat_scene_sprite *s;
  const int bad = one(index, SEGA_MOD_CAP_DRAWING_EDIT, &s);
  if (bad)
    return bad;
  for (uint32_t i = 0; path && i < mod.image_count; ++i)
    if (!strcmp(mod.images[i].path, path)) {
      s->flags |= SAT_SPRITE_IMAGE;
      s->clip[6] = (int32_t)mod.images[i].at;
      s->clip[7] = (int32_t)(mod.images[i].width | mod.images[i].height << 16);
      return SEGA_MOD_OK;
    }
  return refuse(SEGA_MOD_E_ASSET_UNDECLARED);
}

// ---- the disc ----

static uint32_t disc_number(void) { return mod.disc_number; }
static uint32_t disc_count(void) { return mod.disc_count; }
static int disc_change(uint32_t number) {
  if (!mod.running)
    return SEGA_MOD_E_PHASE;
  if (!granted(SEGA_MOD_CAP_DISC_CHANGE))
    return refuse(SEGA_MOD_E_CAPABILITY);
  if (!(WRITING & PHASE(mod.host.phase)))
    return refuse(SEGA_MOD_E_PHASE);
  if (!number || number > mod.disc_count)
    return refuse(SEGA_MOD_E_RANGE);
  mod.disc_wanted = number;
  return SEGA_MOD_OK;
}
void sat_mod_discs(unsigned number, unsigned count) {
  mod.disc_number = number, mod.disc_count = count;
}
unsigned sat_mod_next_disc(void) {
  const unsigned next = mod.disc_next;
  mod.disc_next = 0;
  return next;
}

// ---- callbacks ----

static void fail(const char *cause) {
  mod.off = 1;
  snprintf(mod.fault, sizeof mod.fault, "E_MOD_FAULT cause=%s mod=%s phase=%s frame=%llu", cause,
           sat_mod_id, phase_name(mod.host.phase), (unsigned long long)mod.host.frame);
  if (mod.print)
    mod.print(mod.fault);
}
void sat_mod_fault(const char *cause) {
  if (mod.running && !mod.cause)
    mod.cause = cause ? cause : "error";
}

static int run(uint32_t phase, uint64_t field) {
  if (mod.off || !mod.provider || !(sat_mod_phases() & PHASE(phase)))
    return 0;
  mod.host.phase = phase, mod.host.frame = field;
  mod.written = mod.bytes = mod.logged = 0;
  mod.changed[0] = mod.changed[1] = 0;
  mod.status = 0, mod.cause = NULL;
  mod.disc_wanted = 0;
  mod.running = 1;
  mod.provider->phase(mod.state, &mod.host);
  mod.running = 0;
  ++mod.callbacks;
  if (mod.status || mod.cause) {
    fail(mod.status == SEGA_MOD_E_ASSET_UNDECLARED ? "image"
         : mod.status                              ? status_name(mod.status)
                                                   : mod.cause);
    return 0;
  }
  for (uint32_t i = 0; i < mod.written; ++i)
    commit(&mod.writes[i]);
  mod.commits += mod.written;
  if (mod.disc_wanted)
    mod.disc_next = mod.disc_wanted;
  for (uint32_t i = 0; i < mod.logged && mod.print; ++i)
    mod.print(mod.lines[i]);
  return 1;
}

static uint32_t pressed(unsigned port) {
  return mod.machine->smpc.connected[port] ? (uint16_t)~mod.machine->smpc.buttons[port] & 0xfff8u
                                           : 0;
}

void sat_mod_ended(uint64_t field, const sat_mod_list *list) {
  if (!mod.provider || mod.off)
    return;
  const sat_video *v = mod.machine->video;
  mod.features.picture_width = v->width, mod.features.picture_height = v->output_height;
  if (mod.begun)
    (void)run(SEGA_MOD_PHASE_FRAME_END, field);
  if (list && list->count > mod.room) {
    sat_scene_sprite *more = realloc(mod.edited, list->count * sizeof *more);
    if (!more)
      return;
    mod.edited = more, mod.room = list->count;
  }
  mod.list = list;
  if (list) {
    if (list->count)
      memcpy(mod.edited, list->sprites, list->count * sizeof *mod.edited);
    ++mod.lists;
  }
  if (mod.begun && run(SEGA_MOD_PHASE_RENDER, field) && list &&
      granted(SEGA_MOD_CAP_DRAWING_EDIT)) {
    for (uint32_t i = 0; i < list->count; ++i)
      mod.edits += !!(mod.edited[i].flags & SAT_SPRITE_EDITED);
    if (list->count)
      memcpy(list->sprites, mod.edited, list->count * sizeof *mod.edited);
  }
  mod.list = NULL;
}

void sat_mod_begun(uint64_t field) {
  if (!mod.provider || mod.off)
    return;
  if (!mod.begun)
    (void)run(SEGA_MOD_PHASE_RESET, field);
  mod.begun = 1;
  (void)run(SEGA_MOD_PHASE_FRAME_BEGIN, field);
  for (unsigned p = 0; p < 2; ++p)
    mod.pads[p] = pressed(p);
  if (run(SEGA_MOD_PHASE_INPUT, field))
    for (unsigned p = 0; p < 2; ++p)
      if (mod.changed[p] && mod.wanted[p] != mod.pads[p]) {
        // The 3D Control Pad keeps its stick; only its buttons are other ones.
        uint8_t *device = mod.machine->smpc.peripheral[p][0];
        const uint16_t wire = (uint16_t)(~mod.wanted[p] | 7);
        if (mod.machine->smpc.connected[p] && device[0]) {
          device[1] = (uint8_t)(wire >> 8), device[2] = (uint8_t)wire;
          mod.machine->smpc.buttons[p] = wire;
        } else
          sat_pad(mod.machine, p, 1, (uint16_t)mod.wanted[p]);
        mod.pads[p] = mod.wanted[p];
      }
  mod.changed[0] = mod.changed[1] = 0;
  (void)run(SEGA_MOD_PHASE_POST_INPUT, field);
  memcpy(mod.earlier, mod.pads, sizeof mod.earlier);
}

int sat_mod_draws(void) {
  return mod.provider && !mod.off && granted(SEGA_MOD_CAP_DRAWING_READ) &&
         sat_mod_phases() & PHASE(SEGA_MOD_PHASE_RENDER);
}
int sat_mod_images(const sat_mod_image *images, uint32_t count) {
  mod.images = images, mod.image_count = count;
  return 1;
}

const char *sat_mod_start(sat_machine *machine, void (*print)(const char *)) {
  free(mod.edited);
  memset(&mod, 0, sizeof mod);
  mod.machine = machine, mod.print = print;
  mod.drawing =
      (SegaSaturnDrawingApi){sizeof mod.drawing, drawing_count, drawing_get,   drawing_hide,
                             drawing_move,       drawing_pin,   drawing_image, {0}};
  mod.features.size = sizeof mod.features;
  memcpy(mod.features.disc_identity, sat_mod_disc, sizeof sat_mod_disc);
  mod.host = (SegaModHost){.size = sizeof mod.host,
                           .abi_major = SEGA_MOD_ABI_MAJOR,
                           .abi_minor = SEGA_MOD_ABI_MINOR,
                           .platform = SEGA_MOD_PLATFORM_SATURN,
                           .granted = {sat_mod_required[0] | sat_mod_optional[0],
                                       sat_mod_required[1] | sat_mod_optional[1]},
                           .platform_features = &mod.features,
                           .platform_features_size = sizeof mod.features,
                           .log = service_log,
                           .read = service_read,
                           .write = service_write,
                           .input_get = service_pad,
                           .input_set = service_press};
  if (granted(SEGA_MOD_CAP_DRAWING_READ))
    mod.features.drawing = &mod.drawing;
  mod.disc = (SegaSaturnDiscApi){sizeof mod.disc, disc_number, disc_count, disc_change, {0}};
  if (granted(SEGA_MOD_CAP_DISC_CHANGE))
    mod.features.disc = &mod.disc;
  const SegaModProvider *provider = segarecomp_mod_provider(&mod.state);
  const SegaModNegotiation n = sega_mod_negotiate(provider, &mod.host, sat_mod_required);
  if (n != SEGA_MOD_NEG_OK)
    return sega_mod_negotiation_class(n);
  if (!provider->phase || !sat_mod_phases())
    return "E_ABI_ENTRY_MISSING";
  if (provider->init && provider->init(mod.state, &mod.host))
    return "E_MOD_INIT";
  mod.provider = provider;
  return NULL;
}

// ---- state ----
// After the machine's own state: the mod's bytes, their number, and "SMOD". A mod that does not
// declare state.mod has none.

static uint8_t kept[STATE];
const char *sat_mod_save(uint8_t **data, uint32_t *size) {
  uint32_t length = 0;
  if (!mod.provider || mod.off)
    return NULL; // as the program is without it
  const int keeps = granted(SEGA_MOD_CAP_STATE_MOD) && mod.provider->save_state;
  if (keeps && mod.provider->save_state(mod.state, kept, sizeof kept, &length))
    return "The mod in use could not be saved.";
  uint8_t *more = realloc(*data, (size_t)*size + length + 13);
  if (!more)
    return "There is not enough memory.";
  uint8_t *at = more + *size;
  memcpy(at, kept, length);
  at += length;
  *at++ = (uint8_t)mod.begun;
  for (unsigned i = 0; i < 4; ++i)
    *at++ = (uint8_t)(sat_mod_state_schema >> 8 * i);
  for (unsigned i = 0; i < 4; ++i)
    *at++ = (uint8_t)(length >> 8 * i);
  memcpy(at, "SMOD", 4);
  *data = more, *size += length + 13;
  return NULL;
}

void sat_mod_reset(void) { mod.begun = 0; }

const char *sat_mod_load(const uint8_t *data, size_t *size, int commit_it) {
  uint32_t length = 0, schema = 0;
  if (*size < 13 || memcmp(data + *size - 4, "SMOD", 4))
    return NULL; // saved without it, or after it was switched off
  const uint8_t *tail = data + *size - 13;
  for (unsigned i = 0; i < 4; ++i)
    schema |= (uint32_t)tail[1 + i] << 8 * i, length |= (uint32_t)tail[5 + i] << 8 * i;
  if (length > STATE || length > *size - 13)
    return "The mod's part of the state is damaged.";
  if (schema != sat_mod_state_schema)
    return "The state is of another version of the mod.";
  *size -= length + 13;
  if (!commit_it || !mod.provider || mod.off)
    return NULL;
  if (mod.provider->load_state && granted(SEGA_MOD_CAP_STATE_MOD) &&
      mod.provider->load_state(mod.state, data + *size, length))
    return "The mod refused its part of the state.";
  mod.begun = tail[0] != 0;
  return NULL;
}

void sat_mod_summary(void (*print)(const char *)) {
  char line[256];
  if (!mod.provider)
    return;
  snprintf(line, sizeof line,
           "MOD_SUMMARY {\"id\":\"%s\",\"faulted\":%s,\"callbacks\":%llu,\"writes\":%llu,"
           "\"lists\":%llu,\"edited_sprites\":%llu}",
           sat_mod_id, mod.off ? "true" : "false", (unsigned long long)mod.callbacks,
           (unsigned long long)mod.commits, (unsigned long long)mod.lists,
           (unsigned long long)mod.edits);
  print(line);
}
