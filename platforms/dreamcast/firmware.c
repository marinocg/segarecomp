// The calls of the Dreamcast's firmware that programs make, answered here so that no firmware image is needed: disc reads, settings
// and system information. Also the controller bus, whose protocol is small. From the public descriptions of the calls (KallistiOS,
// Marcus Comstedt's pages).
#include "machine.h"

static dc_disc disc;
static struct { uint32_t id, command, state, result[4]; uint64_t ready; } request;
static uint32_t last_id, sector_mode[4];

enum { IDLE = 0, BUSY = 1, DONE = 2 };
static const uint32_t FAILED = 0xffffffffu;

static uint32_t get(uint32_t a) { return sh4_r32(a); }

void dc_firmware_start(const dc_disc *d) {
  disc = *d;
  last_id = 0;
  memset(&request, 0, sizeof request);
  sector_mode[0] = 0, sector_mode[1] = 0x2000, sector_mode[2] = 0x400, sector_mode[3] = 2048;
  static const uint8_t vectors[] = {0xb0, 0xb4, 0xb8, 0xbc, 0xc0, 0xe0};
  for (uint32_t k = 0; k < sizeof vectors; ++k) sh4_w32(0x8c000000u + vectors[k], 0x8c001000u + 16 * k);
  // The machine's identification, as the firmware copies it.
  static const uint8_t id[8] = {0x53, 0x45, 0x47, 0x41, 0, 0, 0, 1};
  memcpy(sh4_ram + 0x68, id, 8);
  memcpy(sh4_ram + 0x70, "00110", 5);  // America, English, NTSC
}

static void execute(void) {
  const uint32_t parameters = dc_cpu.r[5];
  uint32_t cycles = 20000;
  switch (request.command) {
    case 16: case 17: case 28: case 37: {  // read blocks, by the CPU or by DMA
      const uint32_t at = get(parameters), count = get(parameters + 4), to = get(parameters + 8);
      uint8_t block[2048];
      for (uint32_t k = 0; k < count; ++k) {
        if (!disc.read(disc.context, at + k, 1, block)) { request.state = FAILED; request.result[0] = 5; return; }
        dc_copy_in(to + 2048 * k, block, 2048);
      }
      request.result[2] = count * 2048;
      request.result[3] = 0;
      cycles = 200000 + count * 2048 * 110;  // about 1.8 MB a second
      if (request.command == 17) dc_raise_later(DC_GD_DMA, cycles);
      break;
    }
    case 18: case 19: {
      const uint32_t area = get(parameters) & 1u, to = get(parameters + 4);
      dc_copy_in(to, disc.toc[area], 102 * 4);
      break;
    }
    case 20: case 21: case 22: case 23: case 24: case 27: case 29: case 33: break;  // audio tracks are not played yet
    case 30: for (uint32_t k = 0; k < 4; ++k) sh4_w32(get(parameters) + 4 * k, 0); break;
    case 31: break;
    case 34: {  // subcode: the format, then nothing playing
      const uint32_t format = get(parameters), size = get(parameters + 4), to = get(parameters + 8);
      for (uint32_t k = 0; k < size; ++k) sh4_w8(to + k, k == 1 ? 0x15 : k == 3 ? size : 0);
      (void)format;
      break;
    }
    case 35: {  // sessions
      const uint32_t to = get(parameters + 8);
      static const uint8_t answer[6] = {2, 0, 2, 0, 0, 0};
      for (uint32_t k = 0; k < 6; ++k) sh4_w8(to + k, answer[k]);
      break;
    }
    case 36: for (uint32_t k = 0; k < 4; ++k) { const uint32_t to = get(parameters + 4 * k); if (to) sh4_w32(to, k == 0 ? 2 : 0); } break;
    case 40: { static const char version[] = "GDC Version 1.10 1999-03-31 "; for (uint32_t k = 0; k < 28; ++k) sh4_w8(get(parameters) + k, (uint8_t)version[k]); break; }
    default: sh4_fail(SH4_DEVICE, 0xbc000000u | request.command);
  }
  request.state = BUSY;
  request.ready = dc_now() + cycles;
}

static uint32_t drive_call(void) {
  sh4_cpu *c = &dc_cpu;
  if (c->r[6] == 0xffffffffu) return 0;
  switch (c->r[7]) {
    case 0:
      if (request.state == BUSY && dc_now() < request.ready) return 0;
      memset(&request, 0, sizeof request);
      request.command = c->r[4];
      if (!++last_id) ++last_id;
      request.id = last_id;
      execute();
      return request.id;
    case 1: {
      if (request.state == BUSY && dc_now() >= request.ready) request.state = DONE;
      if (c->r[4] != request.id || request.state == IDLE) return IDLE;
      for (uint32_t k = 0; k < 4; ++k) sh4_w32(c->r[5] + 4 * k, request.result[k]);
      const uint32_t state = request.state;
      if (state != BUSY) request.state = IDLE;
      return state;
    }
    case 2: case 3: case 9: case 11: return 0;
    case 5:  // from the program's interrupt: the transfer's end is acknowledged, then its function r4 runs with r5
      sh4_bus_write(0xa05f6900u, 1u << DC_GD_DMA, 4);
      if (c->r[4]) dc_cpu.pc = c->r[4], c->r[4] = c->r[5];
      return 0;
    case 4: sh4_w32(c->r[4], 1), sh4_w32(c->r[4] + 4, 0x80); return 0;  // paused; a GD-ROM
    case 8: request.state = IDLE; return 0;
    case 10: {
      const uint32_t p = c->r[4];
      if (get(p)) for (uint32_t k = 0; k < 4; ++k) sh4_w32(p + 4 * k, sector_mode[k]);
      else for (uint32_t k = 0; k < 4; ++k) sector_mode[k] = get(p + 4 * k);
      return 0;
    }
    default: sh4_fail(SH4_DEVICE, 0xbc00ff00u | c->r[7]);
  }
}

static uint32_t flash_call(void) {
  sh4_cpu *c = &dc_cpu;
  static const uint32_t parts[5][2] = {{0x1a000, 0x2000}, {0x18000, 0x2000}, {0x1c000, 0x4000}, {0x10000, 0x8000}, {0, 0x10000}};
  switch (c->r[7]) {
    case 0:
      if (c->r[4] > 4) return 0xffffffffu;
      sh4_w32(c->r[5], parts[c->r[4]][0]), sh4_w32(c->r[5] + 4, parts[c->r[4]][1]);
      return 0;
    case 1:
      for (uint32_t k = 0; k < c->r[6]; ++k) {
        static const char factory[] = "00110Dreamcast  ";
        const uint32_t at = c->r[4] + k;
        sh4_w8(c->r[5] + k, at >= 0x1a000 && at < 0x1a010 ? (uint8_t)factory[at - 0x1a000] : 0xffu);
      }
      return c->r[6];
    case 2: return c->r[6];  // accepted and not kept
    default: return 0;
  }
}

void dc_call(unsigned vector) {
  sh4_cpu *c = &dc_cpu;
  switch (vector) {
    case 0: c->r[0] = c->r[7] == 3 ? 0x8c000068u : 0; return;
    case 1: c->r[0] = c->r[1] == 0 ? 0xa0100020u : 0; return;  // the font, which reads as blank
    case 2: c->r[0] = flash_call(); return;
    case 3: case 4: c->r[0] = drive_call(); return;
    default: sh4_fail(SH4_DEVICE, 0xe0000000u | c->r[4]);  // back to the firmware's menu
  }
}

// --- Controllers -------------------------------------------------------------------------------------------------------------

uint32_t dc_maple(uint32_t list) {
  uint32_t moved = 0;
  for (unsigned frames = 0; frames < 256; ++frames) {
    const uint32_t head = get(list), pattern = head >> 8 & 7u, words = (head & 0xffu) + 1;
    if (pattern) {  // no transfer: light gun, reset
      list += 4;
      if (head >> 31) break;
      continue;
    }
    const uint32_t to = (get(list + 4) & 0x1fffffffu) | 0x80000000u, frame = get(list + 8), command = frame & 0xffu, device = frame >> 8 & 0xffu, from = frame >> 16 & 0xffu;
    const unsigned port = head >> 16 & 3u;
    uint32_t answer[30] = {0}, count = 0, code = 0;
    if (dc_pads[port].connected && (device & 0x3fu) == 0x20u) {
      answer[0] = 0x01000000u;  // a controller, high byte first
      if (command == 1 || command == 2) {
        code = 5, count = 28;
        answer[1] = 0x000f06feu;
        uint8_t *text = (uint8_t *)(answer + 4);
        text[0] = 0xff;
        memset(text + 2, ' ', 90);
        memcpy(text + 2, "Dreamcast Controller", 20);
        memcpy(text + 32, "Produced By or Under License From SEGA ENTERPRISES,LTD.", 55);
        answer[27] = 0x01f401aeu;
      } else if (command == 9) {
        code = 8, count = 3;
        const dc_pad *pad = dc_pads + port;
        answer[1] = (~(uint32_t)pad->buttons & 0xffffu) | (uint32_t)pad->right << 16 | (uint32_t)pad->left << 24;
        answer[2] = (uint32_t)pad->x | (uint32_t)pad->y << 8 | 0x80800000u;
      } else if (command == 3 || command == 4) code = 7;
      else code = 0xfe;  // not understood
    }
    if (!code) sh4_w32(to, 0xffffffffu);
    else {
      sh4_w32(to, code | from << 8 | device << 16 | count << 24);
      for (uint32_t k = 0; k < count; ++k) sh4_w32(to + 4 + 4 * k, answer[k]);
    }
    moved += words + count + 1;
    list += 8 + 4 * words;
    if (head >> 31) break;
  }
  return moved;
}
