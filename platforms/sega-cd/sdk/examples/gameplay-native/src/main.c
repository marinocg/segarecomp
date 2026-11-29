/* Sega CD gameplay example, native C11 form (SEG-148-T012, ADR 0329): the SAME rules as ../../gameplay/scripts/main.luau through the same host services. A test requires the two programs to produce the
 * identical guest state and write witness. A native provider is trusted code compiled into the program; it is not sandboxed. */
#include <segarecomp_mod_scd.h>

#define SPEED 0xC104U /* main work RAM: the game's speed byte */
#define POSITION 0xC102U

typedef struct State {
  uint32_t running, wrote, boosted;
} State;

static State g_state;

/* Appends `text`, or the decimal form of `value`, to a bounded line (the SDK include allowlist has no <stdio.h>). */
static void append(char line[96], uint32_t *at, const char *text) {
  while (*text != '\0' && *at < 95U) line[(*at)++] = *text++;
  line[*at] = '\0';
}
static void append_number(char line[96], uint32_t *at, uint32_t value) {
  char digits[11];
  uint32_t i = 10U;
  digits[10] = '\0';
  do {
    digits[--i] = (char)('0' + value % 10U);
    value /= 10U;
  } while (value != 0U);
  append(line, at, &digits[i]);
}

static void phase(void *state, const SegaModHost *host) {
  State *s = (State *)state;
  uint32_t pad = 0U;
  switch (host->phase) {
    case SEGA_MOD_PHASE_RESET:
      s->running = 0U;
      s->wrote = 0U;
      s->boosted = 0U;
      break;
    case SEGA_MOD_PHASE_INPUT:
      if (host->input_get(1U, &pad) != SEGA_MOD_OK) return;
      s->running = (pad & SEGA_SCD_BUTTON_C) != 0U ? 1U : 0U;
      if (s->running != 0U) (void)host->input_set(1U, (pad & (0xFFU - SEGA_SCD_BUTTON_C)) | SEGA_SCD_BUTTON_RIGHT);
      break;
    case SEGA_MOD_PHASE_POST_INPUT:
      if (s->running != 0U) {
        if (host->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, SPEED, 1U, 3U) != SEGA_MOD_OK) return;
        s->wrote = 1U;
        ++s->boosted;
      } else if (s->wrote != 0U) {
        if (host->write(SEGA_SCD_SPACE_MAIN_WORK_RAM, SPEED, 1U, 1U) != SEGA_MOD_OK) return;
        s->wrote = 0U;
      }
      break;
    case SEGA_MOD_PHASE_RENDER:
      if (host->frame == 40U) {
        char line[96];
        uint32_t at = 0U, position = 0U;
        if (host->read(SEGA_SCD_SPACE_MAIN_WORK_RAM, POSITION, 2U, &position) != SEGA_MOD_OK) return;
        append(line, &at, "frame 40: position ");
        append_number(line, &at, position);
        append(line, &at, ", boosted frames ");
        append_number(line, &at, s->boosted);
        host->log(line, at);
      }
      break;
    default:
      break;
  }
}

/* The mod's own saved state: three little-endian words. */
static int save_state(void *state, uint8_t *out, uint32_t cap, uint32_t *len) {
  const State *s = (const State *)state;
  uint32_t i;
  if (cap < 12U) return 1;
  for (i = 0U; i < 4U; ++i) {
    out[i] = (uint8_t)(s->running >> (8U * i));
    out[4U + i] = (uint8_t)(s->wrote >> (8U * i));
    out[8U + i] = (uint8_t)(s->boosted >> (8U * i));
  }
  *len = 12U;
  return 0;
}

static int load_state(void *state, const uint8_t *in, uint32_t len) {
  State *s = (State *)state;
  uint32_t i, running = 0U, wrote = 0U, boosted = 0U;
  if (len != 12U) return 1;
  for (i = 0U; i < 4U; ++i) {
    running |= (uint32_t)in[i] << (8U * i);
    wrote |= (uint32_t)in[4U + i] << (8U * i);
    boosted |= (uint32_t)in[8U + i] << (8U * i);
  }
  if (running > 1U || wrote > 1U) return 1;
  s->running = running;
  s->wrote = wrote;
  s->boosted = boosted;
  return 0;
}

static const SegaModProvider provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 0U, SEGA_MOD_PLATFORM, "scd-runner-example-native", 1U, NULL, phase, NULL, save_state, load_state, {NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = &g_state;
  return &provider;
}
