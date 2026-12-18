/*
 * Independent reference side of the native Sega CD firmware validation (SEG-154-T008, docs/testing/sega-cd-native-firmware-reference.md).
 *
 * It runs one disc under an ORIGINAL BIOS on an independent emulator (Genesis Plus GX, a third-party program that is NOT part of this repository and is never linked into any product; its
 * path is given on the compiler command line) and writes the machine's memories, so tools/sega_cd_reference_check.py can compare them with a native run of the same disc. Nothing here is
 * compiled by the product build or CI; the BIOS image, the disc and every dump stay in ignored local storage.
 *
 *   reference <system dir with bios_CD_U/E/J.bin> <save dir> <disc.cue> <frames> <out dir> [--pad "<from>-<to>:<mask hex>"]... [--bram <8192-byte image>] [--until <work RAM offset>=<word>]
 *             [--dump-at <frame>]... [--cart <image>|none] [--cart-id <hex>]
 *
 * --cart: the external backup RAM cartridge: an image of 2^n bytes, 8 KiB to 512 KiB (its size gives the identification byte), or `none` for an empty slot. Without it the slot holds what the
 * emulator puts there by itself (a formatted 512 KiB cartridge). --cart-id replaces the identification byte alone. The cartridge after the run is cart.bin.
 *
 * Outputs (guest byte order): work_ram.bin, vram.bin, prg_ram.bin, word_ram.bin, bram.bin, cram.bin (the emulator's packed 9-bit colours, little-endian), vsram.bin,
 * vdp_regs.bin, regs.json; with --dump-at also NNNNNN.ppm frames.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shared.h"
#include "libretro.h"

static const char *g_system, *g_save;
static unsigned g_frame;
static struct { unsigned from, to, mask; } g_pad[256];
static int g_pads;
static const void *g_video;
static unsigned g_w, g_h;
static size_t g_pitch;

static void log_cb_(enum retro_log_level level, const char *fmt, ...) {
  va_list ap;
  if (level < RETRO_LOG_WARN) return;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}

static bool environment(unsigned cmd, void *data) {
  switch (cmd) {
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = g_system; return true;
  case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = g_save; return true;
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return true;
  case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = log_cb_; return true;
  case RETRO_ENVIRONMENT_GET_VARIABLE: {
    struct retro_variable *v = data;
    v->value = NULL;
    if (strcmp(v->key, "genesis_plus_gx_system_hw") == 0) v->value = "mega drive";
    if (strcmp(v->key, "genesis_plus_gx_bios") == 0) v->value = "disabled";
    if (strcmp(v->key, "genesis_plus_gx_add_on") == 0) v->value = "sega/mega cd";
    return v->value != NULL;
  }
  default: return false;
  }
}

static void video(const void *data, unsigned w, unsigned h, size_t pitch) {
  if (data != NULL) g_video = data;
  g_w = w;
  g_h = h;
  g_pitch = pitch;
}
static void audio(int16_t l, int16_t r) { (void)l; (void)r; }
static size_t audio_batch(const int16_t *d, size_t n) { (void)d; return n; }
static void poll(void) {}
static int16_t state(unsigned port, unsigned device, unsigned index, unsigned id) { /* mask: the guest's order, bit 0 up 1 down 2 left 3 right 4 B 5 C 6 A 7 start */
  static const int map[16] = {4, -1, -1, 7, 0, 1, 2, 3, 5, 6, -1, -1, -1, -1, -1, -1}; /* RetroPad B=MD B, A=MD C, Y=MD A */
  unsigned mask = 0U;
  int i;
  (void)index;
  if (port != 0U || (device & RETRO_DEVICE_MASK) != RETRO_DEVICE_JOYPAD) return 0;
  for (i = 0; i < g_pads; ++i)
    if (g_frame >= g_pad[i].from && g_frame <= g_pad[i].to) mask |= g_pad[i].mask;
  if (id == RETRO_DEVICE_ID_JOYPAD_Y) return (int16_t)((mask >> 6) & 1U);
  if (id == RETRO_DEVICE_ID_JOYPAD_X) return 0;
  if (id >= 16U || map[id] < 0) return 0;
  return (int16_t)((mask >> map[id]) & 1U);
}

static void dump(const char *dir, const char *name, const uint8_t *data, size_t size, int swap) {
  char path[1024];
  FILE *f;
  size_t i;
  snprintf(path, sizeof path, "%s/%s", dir, name);
  f = fopen(path, "wb");
  if (f == NULL) { perror(path); exit(2); }
  for (i = 0; i < size; ++i) fputc(data[swap ? i ^ 1U : i], f);
  fclose(f);
}

/* The cartridge slot: nothing (unused reads and writes), or a backup RAM cartridge holding an image. The emulator's own cartridge is already mapped; its state is replaced. */
static int cartridge(const char *path, const char *id) {
  FILE *f;
  long size;
  unsigned i;
  if (strcmp(path, "none") == 0) {
    for (i = 0x40U; i < 0x80U; ++i) {
      m68k.memory_map[i].base = NULL;
      m68k.memory_map[i].read8 = m68k_read_bus_8;
      m68k.memory_map[i].read16 = m68k_read_bus_16;
      m68k.memory_map[i].write8 = m68k_unused_8_w;
      m68k.memory_map[i].write16 = m68k_unused_16_w;
    }
    scd.cartridge.id = 0;
    return 0;
  }
  f = fopen(path, "rb");
  if (f == NULL) return -1;
  fseek(f, 0, SEEK_END);
  size = ftell(f);
  fseek(f, 0, SEEK_SET); /* the emulator replaces the file functions, but not rewind */
  for (i = 0; i < 7U && size != 8192L << i; ++i) {}
  if (i == 7U || fread(scd.cartridge.area, 1, (size_t)size, f) != (size_t)size) { fclose(f); return -1; }
  fclose(f);
  scd.cartridge.id = (uint8)(id != NULL ? strtoul(id, NULL, 16) : i);
  scd.cartridge.mask = (uint32)size - 1U;
  return 0;
}

static void picture(const char *dir) {
  char path[1024];
  FILE *f;
  unsigned x, y;
  snprintf(path, sizeof path, "%s/%06u.ppm", dir, g_frame);
  f = fopen(path, "wb");
  if (f == NULL || g_video == NULL) return;
  fprintf(f, "P6\n%u %u\n255\n", g_w, g_h);
  for (y = 0; y < g_h; ++y)
    for (x = 0; x < g_w; ++x) {
      const uint16_t p = ((const uint16_t *)((const uint8_t *)g_video + y * g_pitch))[x];
      fputc((p >> 11) << 3, f);
      fputc(((p >> 5) & 63) << 2, f);
      fputc((p & 31) << 3, f);
    }
  fclose(f);
}

int main(int argc, char **argv) {
  struct retro_game_info game;
  unsigned frames, until_at = 0U, until_value = 0U, shots[256], i;
  int arg, has_until = 0, nshots = 0, hit = 0;
  const char *bram = NULL, *image = NULL, *cart_id = NULL, *out;
  FILE *f;
  char path[1024];
  if (argc < 6) return 2;
  g_system = argv[1];
  g_save = argv[2];
  frames = (unsigned)strtoul(argv[4], NULL, 0);
  out = argv[5];
  for (arg = 6; arg + 1 < argc; arg += 2) {
    if (strcmp(argv[arg], "--pad") == 0 && g_pads < 256) {
      if (sscanf(argv[arg + 1], "%u-%u:%x", &g_pad[g_pads].from, &g_pad[g_pads].to, &g_pad[g_pads].mask) != 3) return 2;
      g_pads += 1;
    } else if (strcmp(argv[arg], "--bram") == 0) {
      bram = argv[arg + 1];
    } else if (strcmp(argv[arg], "--cart") == 0) {
      image = argv[arg + 1];
    } else if (strcmp(argv[arg], "--cart-id") == 0) {
      cart_id = argv[arg + 1];
    } else if (strcmp(argv[arg], "--until") == 0) {
      if (sscanf(argv[arg + 1], "%x=%x", &until_at, &until_value) != 2) return 2;
      has_until = 1;
    } else if (strcmp(argv[arg], "--dump-at") == 0 && nshots < 256) {
      shots[nshots++] = (unsigned)strtoul(argv[arg + 1], NULL, 0);
    } else {
      return 2;
    }
  }
  retro_set_environment(environment);
  retro_set_video_refresh(video);
  retro_set_audio_sample(audio);
  retro_set_audio_sample_batch(audio_batch);
  retro_set_input_poll(poll);
  retro_set_input_state(state);
  retro_init();
  memset(&game, 0, sizeof game);
  game.path = argv[3];
  if (!retro_load_game(&game)) { fprintf(stderr, "load failed\n"); return 3; }
  if (system_hw != SYSTEM_MCD) { fprintf(stderr, "not started as a Sega CD\n"); return 3; }
  if (bram != NULL) {
    f = fopen(bram, "rb");
    if (f == NULL || fread(scd.bram, 1, sizeof scd.bram, f) != sizeof scd.bram) { fprintf(stderr, "bad backup RAM image\n"); return 2; }
    fclose(f);
  }
  if (image != NULL && cartridge(image, cart_id) != 0) { fprintf(stderr, "bad cartridge image\n"); return 2; }
  for (g_frame = 0; g_frame < frames; ++g_frame) {
    retro_run();
    for (i = 0; i < (unsigned)nshots; ++i)
      if (shots[i] == g_frame) picture(out);
    if (has_until && ((unsigned)work_ram[(until_at & 0xFFFFU) ^ 1U] << 8 | work_ram[((until_at + 1U) & 0xFFFFU) ^ 1U]) == until_value) { hit = 1; break; }
  }
  for (i = 0; hit && i < 4U; ++i) retro_run();
  dump(out, "work_ram.bin", work_ram, 0x10000, 1);
  dump(out, "vram.bin", vram, 0x10000, 1);
  dump(out, "cram.bin", cram, 0x80, 0);
  dump(out, "vsram.bin", vsram, 0x80, 1);
  dump(out, "vdp_regs.bin", reg, 0x20, 0);
  dump(out, "prg_ram.bin", scd.prg_ram, sizeof scd.prg_ram, 1);
  dump(out, "word_ram.bin", scd.word_ram_2M, sizeof scd.word_ram_2M, 1);
  dump(out, "bram.bin", scd.bram, sizeof scd.bram, 0);
  if (image != NULL && strcmp(image, "none") != 0) dump(out, "cart.bin", scd.cartridge.area, scd.cartridge.mask + 1U, 0);
  snprintf(path, sizeof path, "%s/regs.json", out);
  f = fopen(path, "w");
  if (f == NULL) return 2;
  fprintf(f, "{\"frames\": %u, \"until\": %s, \"main_pc\": %u, \"sub_pc\": %u, \"main_sp\": %u, \"pal\": %d, \"cart_write\": %u, \"gate_array\": [", g_frame, hit ? "true" : "false", m68k.pc, s68k.pc, m68k.dar[15], (int)vdp_pal, (unsigned)scd.cartridge.prot);
  for (i = 0; i < 0x40U; ++i) fprintf(f, "%s%u", i != 0U ? ", " : "", scd.regs[i].w);
  fprintf(f, "]}\n");
  fclose(f);
  return 0;
}
