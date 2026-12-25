/* The same rules as ../gameplay, as an ABI 2 provider. A native provider is trusted code, not a
 * sandbox. */
#include <segarecomp_mod_saturn.h>

#define WORD 983040U
static uint32_t fields;

static void phase(void *state, const SegaModHost *host) {
  const SegaSaturnDrawingApi *drawing =
      ((const SegaSaturnFeatures *)host->platform_features)->drawing;
  uint32_t value = 0;
  (void)state;
  switch (host->phase) {
  case SEGA_MOD_PHASE_INPUT:
    host->input_set(1, SEGA_SATURN_BUTTON_A);
    break;
  case SEGA_MOD_PHASE_POST_INPUT:
    if (host->input_get(1, &value) == SEGA_MOD_OK)
      host->write(SEGA_SATURN_SPACE_LOW_RAM, WORD, 4,
                  0x5a000000U + ++fields * 256U + value / 1024U);
    break;
  case SEGA_MOD_PHASE_FRAME_END:
    if (host->frame == 1 && host->read(SEGA_SATURN_SPACE_LOW_RAM, WORD, 4, &value) == SEGA_MOD_OK &&
        value == 0x5a000201U)
      host->log("read 5a000201", 13);
    break;
  case SEGA_MOD_PHASE_RENDER:
    for (uint32_t i = 0, count = drawing->count(); i < count; ++i)
      drawing->image(i, "images/dot.rgba");
    break;
  default:
    break;
  }
}

static int save(void *state, uint8_t *out, uint32_t capacity, uint32_t *length) {
  (void)state;
  if (capacity < 4)
    return 1;
  for (int i = 0; i < 4; ++i)
    out[i] = (uint8_t)(fields >> 8 * i);
  *length = 4;
  return 0;
}

static int load(void *state, const uint8_t *in, uint32_t length) {
  (void)state;
  if (length != 4)
    return 1;
  fields = 0;
  for (int i = 0; i < 4; ++i)
    fields |= (uint32_t)in[i] << 8 * i;
  return 0;
}

const SegaModProvider *segarecomp_mod_provider(void **state) {
  static const SegaModProvider provider = {.size = sizeof provider,
                                           .abi_major = 2,
                                           .required_minor = 8,
                                           .platform = SEGA_MOD_PLATFORM_SATURN,
                                           .name = "saturn-example",
                                           .phase = phase,
                                           .save_state = save,
                                           .load_state = load};
  *state = &fields;
  return &provider;
}
