// SEG-147-T013 (ADR 0356): synthetic acceptance of Master System AUTHORED widescreen, end to end below the program drivers: the real machine, VDP, renderer, exact-frame raster journal, mod scheduler,
// the shipped example provider (platforms/master-system/sdk/examples/widescreen-native) and the one composer, over a project-authored fixture game wider than the 32-column name table.
//
// The fixture game is scripted per frame from the VDP line hook (the conformance CPU only lets guest time pass): it streams its world into the wrapped name table exactly as an SMS game does, splits the
// horizontal scroll for a floor band, swaps palette 0 at a water line, blanks the left column, moves hardware sprites across both picture edges, switches 192/224-line modes and goes to a menu. Every
// presented outside column is then compared against an INDEPENDENT reference model computed from the level data alone (never from VRAM, the journal or the composer), and every failure path must refuse
// the whole frame's scenery with its stable reason. The native picture, its digest and the sprite flags must be byte-identical to a run without any mod or journal. Synthetic data only.
#include "sms_mod_scheduler.h"
#include "sms_mod_widescreen.h"
#include "sms_psg.h"
#include "sms_render.h"
#include "sms_snapshot.h"

#include "fixture_world.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern "C" const SegaModProvider *widescreen_example_provider(void **state_out);   // the example provider, compiled into this test unchanged (entry renamed)
#define segarecomp_mod_provider widescreen_example_provider
namespace {

int failures = 0;
void check(bool value, const std::string &message) {
  if (!value) {
    std::printf("FAIL: %s\n", message.c_str());
    ++failures;
  }
}
constexpr std::uint64_t cap(unsigned id) { return std::uint64_t{1} << id; }
constexpr std::uint32_t bit(std::uint32_t phase) { return 1U << phase; }
constexpr std::uint64_t kWideCaps = cap(SEGA_MOD_CAP_FRAME_SMS_VDP) | cap(SEGA_MOD_CAP_FRAME_WORK_RAM) | cap(SEGA_MOD_CAP_OVERLAY_RGBA) | cap(SEGA_MOD_CAP_SCENERY_WORDS);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The fixture game's script: everything is a pure function of the frame index.
struct Actor { std::int32_t x, y; std::uint8_t active, tile; };
struct FrameScript {
  unsigned scene = FW_SCENE_LEVEL_H;
  std::uint32_t camx = 0, camy = 0, floorx = 0;
  unsigned facing = 0, streamed = 1;
  bool vram_poke = false, vram_poke_used = false, vram_poke_twice = false, vram_poke_flood = false, vram_poke_sprite = false, vscroll_lock = false, extra_split = false;
  std::array<Actor, FW_ACTORS> actors{};
};

constexpr unsigned kFrames = 30;
constexpr std::uint8_t kP0[16] = {0x00, 0x03, 0x0C, 0x30, 0x0F, 0x33, 0x3C, 0x15, 0x2A, 0x05, 0x14, 0x11, 0x22, 0x07, 0x1D, 0x3F};
constexpr std::uint8_t kWater[16] = {0x10, 0x20, 0x30, 0x34, 0x24, 0x38, 0x39, 0x25, 0x35, 0x21, 0x31, 0x3A, 0x26, 0x36, 0x2D, 0x3E};
constexpr std::uint8_t kP1[16] = {0x01, 0x3F, 0x30, 0x0C, 0x03, 0x2B, 0x17, 0x1B, 0x06, 0x19, 0x29, 0x0D, 0x37, 0x2F, 0x1F, 0x13};

FrameScript script(std::uint64_t f) {
  FrameScript s;
  if (f < 17) {
    s.scene = FW_SCENE_LEVEL_H;
    s.camx = 180 + 13 * static_cast<std::uint32_t>(f);
    s.floorx = 2 * s.camx + 5;
    s.facing = f % 3 == 1 ? 1 : 0;
    s.streamed = f < 7 ? 0 : 1;   // frames 5 and 6 see world columns >= 64 in the right extension before the game streamed their patterns: the provider pools them
    s.vram_poke = f == 12;          // a pattern no presented column uses: the frame is still served
    s.vram_poke_used = f == 9;      // the world's patterns, rewritten once at line 100: served, each line with the bytes the VDP drew it with
    s.vram_poke_twice = f == 10;    // rewritten at line 60 and back at line 120: served, lines 60..119 with the rewritten bytes
    s.vram_poke_flood = f == 2;     // more rewrites of the world's patterns than the journal holds: refused
    s.vram_poke_sprite = f == 11;   // the journal filled by unused patterns, then an outside actor's pattern rewritten: its verified sprite is refused, the scenery is served
    s.vscroll_lock = f == 14;
    s.extra_split = f == 15;
    if (f == 16) { s.camx = 10; s.floorx = 30; }   // the left extension leaves the world: no truthful answer exists
  } else if (f < 24) {
    s.scene = FW_SCENE_LEVEL_V;
    s.camx = 300 + 7 * static_cast<std::uint32_t>(f);
    s.camy = 40 + 9 * static_cast<std::uint32_t>(f);
    s.facing = f % 2;
  } else if (f < 26) {
    s.scene = FW_SCENE_MENU;
  } else {
    s.scene = FW_SCENE_LEVEL_H;
    s.camx = 260 + 3 * static_cast<std::uint32_t>(f);
    s.floorx = s.camx + 77;
    s.facing = 1;
  }
  if (s.scene != FW_SCENE_MENU) {
    const std::int32_t cx = static_cast<std::int32_t>(s.camx), cy = static_cast<std::int32_t>(s.camy), k = static_cast<std::int32_t>(f % 5);
    s.actors[0] = {cx + 250 - k, cy + 40 + k, 1, 0};   // a hardware sprite spilling past the right edge
    s.actors[1] = {cx - 20 + k, cy + 70, 1, 1};        // left of the picture: a VERIFIED virtual sprite
    s.actors[2] = {cx + 256 + 9 + k, cy + 100, 1, 2};  // right of the picture
    s.actors[3] = {cx + 3, cy + 120, 1, 3};            // a hardware sprite under the left-column blank
  }
  return s;
}

std::uint8_t art_plane_byte(unsigned pattern, unsigned row, unsigned plane) {
  std::uint8_t b = 0;
  for (unsigned col = 0; col < 8; ++col) b = static_cast<std::uint8_t>(b | (((fw_art(pattern, row, col) >> plane) & 1U) << (7U - col)));
  return b;
}
void put_pattern(SmsVdp *v, unsigned pattern) {
  for (unsigned row = 0; row < 8; ++row)
    for (unsigned plane = 0; plane < 4; ++plane) v->vram[(pattern * 32U + row * 4U + plane) & 0x3FFFU] = art_plane_byte(pattern, row, plane);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// A machine running the fixture game, with or without the mod.
struct Rig {
  std::vector<std::uint8_t> rom = std::vector<std::uint8_t>(0x8000, 0);
  std::unique_ptr<SmsMachine> machine = std::make_unique<SmsMachine>();
  std::unique_ptr<SmsVdp> vdp = std::make_unique<SmsVdp>();
  std::unique_ptr<SmsRenderer> renderer = std::make_unique<SmsRenderer>();
  std::unique_ptr<SmsPsg> psg = std::make_unique<SmsPsg>();
  std::unique_ptr<SmsModScheduler> sched = std::make_unique<SmsModScheduler>();
  std::unique_ptr<SmsRasterJournal> journal = std::make_unique<SmsRasterJournal>();
  SmsPad pad{};
  SmsModState state{};
  SmsSnapshotMachine snapshot{};
  SmsSnapshotIdentity id{};
  SmsVdpLineHook render_hook = nullptr;
  void *render_context = nullptr;
  bool attached = false;
  std::vector<std::array<std::uint8_t, 32>> native_sha;
  std::vector<std::uint8_t> sprite_flags;
  SegaModProvider custom{};
  void *provider_state = nullptr;
  void (*extra)(SmsVdp *v, std::uint32_t line, std::uint64_t f) = nullptr;   // a test's own writes on top of the game's

  Rig() {
    std::memset(vdp.get(), 0, sizeof(SmsVdp));
    std::memset(journal.get(), 0, sizeof(SmsRasterJournal));
    sms_machine_init(machine.get(), rom.data(), static_cast<std::uint32_t>(rom.size()), SMS_MAPPER_ROM_ONLY);
    sms_vdp_install(machine.get(), vdp.get());
    sms_renderer_init(renderer.get(), vdp.get(), nullptr, 0);
    sms_renderer_attach(renderer.get());
    sms_psg_attach(psg.get(), machine.get(), nullptr, nullptr);
    sms_pad_attach(machine.get(), &pad);
    id.source_sha256[0] = 0x5A;
    snapshot = {machine.get(), vdp.get(), renderer.get(), psg.get(), &pad, 0, nullptr};
  }
  static void game_hook(void *context, const SmsVdp *, std::uint32_t line, std::uint64_t cycles) {
    Rig &r = *static_cast<Rig *>(context);
    r.game_line(line);
    r.render_hook(r.render_context, r.vdp.get(), line, cycles);
    if (line + 1U == r.renderer->height) r.frame_finished();
  }
  void frame_finished() {
    if (renderer->frames_completed != native_sha.size() + 1U) return;
    std::array<std::uint8_t, 32> d{};
    sms_renderer_last_sha256(renderer.get(), d.data());
    native_sha.push_back(d);
    sprite_flags.push_back(static_cast<std::uint8_t>(vdp->sprite_overflow | (vdp->sprite_collision << 1U)));
  }
  // The game: what it does on line `line` of the frame being rendered (its index is the renderer's completed-frame count, so a restore rewinds it too).
  void game_line(std::uint32_t line) {
    const std::uint64_t f = renderer->frames_completed;
    const FrameScript s = script(f);
    SmsVdp *v = vdp.get();
    if (line == 0) {
      const bool tall = s.scene == FW_SCENE_LEVEL_V;
      v->reg[0] = static_cast<std::uint8_t>(0x06U | (s.scene != FW_SCENE_MENU ? 0x20U : 0U) | (s.vscroll_lock ? 0x80U : 0U));
      v->reg[1] = static_cast<std::uint8_t>(0x40U | (tall ? 0x10U : 0U));
      v->reg[2] = 0xFF;
      v->reg[5] = 0xFF;
      v->reg[6] = 0xFF;
      v->reg[7] = 0x00;
      v->reg[8] = static_cast<std::uint8_t>((256U - (s.camx & 255U)) & 255U);
      v->reg[9] = static_cast<std::uint8_t>(tall ? (s.camy & 255U) : (s.camy % 224U));
      std::memcpy(v->cram, kP0, 16);
      std::memcpy(v->cram + 16, kP1, 16);
      for (unsigned p = 1; p < 57; ++p) put_pattern(v, p);
      for (unsigned p = 0; p < FW_STREAM_COUNT; ++p) {
        if (s.streamed) put_pattern(v, FW_STREAM_BASE + p);
        else std::memset(&v->vram[(FW_STREAM_BASE + p) * 32U], 0, 32);
      }
      for (unsigned p = 0; p < 4; ++p) put_pattern(v, FW_SPRITE_BASE + p);
      // stream the world into the wrapped name table
      if (s.scene != FW_SCENE_MENU) {
        const unsigned rows = tall ? 32U : 24U;
        const std::uint32_t nt = tall ? 0x3700U : 0x3800U;
        for (unsigned row = 0; row < rows; ++row)
          for (unsigned col = 0; col < 32; ++col) {
            const bool floor = !tall && row >= FW_FLOOR_LINE / 8U;
            const std::int32_t cam_cell = static_cast<std::int32_t>((floor ? s.floorx : s.camx) / 8U) + 1;
            const std::int32_t wx = cam_cell + static_cast<std::int32_t>((col - static_cast<unsigned>(cam_cell) % 32U + 32U) % 32U);
            const std::int32_t first_row = static_cast<std::int32_t>(s.camy / 8U);
            const std::int32_t wy = tall ? first_row + static_cast<std::int32_t>((row - static_cast<unsigned>(first_row) % 32U + 32U) % 32U) : static_cast<std::int32_t>(row);
            std::uint32_t word = fw_cell(floor ? 1U : 0U, wx, wy);
            if (word == 0xFFFFU) word = 0;
            v->vram[nt + row * 64U + col * 2U] = static_cast<std::uint8_t>(word);
            v->vram[nt + row * 64U + col * 2U + 1U] = static_cast<std::uint8_t>(word >> 8U);
          }
      } else {
        std::memset(&v->vram[0x3800], 0, 0x600);
      }
      // the hardware sprites: actors whose screen x is inside the picture
      const std::uint32_t sat = 0x3F00U;
      unsigned n = 0;
      for (const Actor &a : s.actors) {
        const std::int32_t sx = a.x - static_cast<std::int32_t>(s.camx), sy = a.y - static_cast<std::int32_t>(s.camy);
        if (!a.active || sx < 0 || sx >= 256) continue;
        v->vram[sat + n] = static_cast<std::uint8_t>(sy - 1);
        v->vram[sat + 0x80U + 2U * n] = static_cast<std::uint8_t>(sx);
        v->vram[sat + 0x81U + 2U * n] = a.tile;
        ++n;
      }
      for (unsigned i = n; i < 64; ++i) v->vram[sat + i] = tall ? 0xE0 : 0xD0;
      // the game's RAM: what the provider reads
      std::uint8_t *ram = machine->mem.ram;
      std::memset(ram, 0, FW_RAM_BYTES);
      ram[FW_RAM_CAMX] = static_cast<std::uint8_t>(s.camx);
      ram[FW_RAM_CAMX + 1] = static_cast<std::uint8_t>(s.camx >> 8U);
      ram[FW_RAM_CAMY] = static_cast<std::uint8_t>(s.camy);
      ram[FW_RAM_CAMY + 1] = static_cast<std::uint8_t>(s.camy >> 8U);
      ram[FW_RAM_SCENE] = static_cast<std::uint8_t>(s.scene);
      ram[FW_RAM_STREAMED] = static_cast<std::uint8_t>(s.streamed);
      ram[FW_RAM_FLOORX] = static_cast<std::uint8_t>(s.floorx);
      ram[FW_RAM_FLOORX + 1] = static_cast<std::uint8_t>(s.floorx >> 8U);
      ram[FW_RAM_FACING] = static_cast<std::uint8_t>(s.facing);
      for (unsigned i = 0; i < FW_ACTORS; ++i) {
        std::uint8_t *a = &ram[FW_RAM_ACTORS + i * FW_ACTOR_BYTES];
        a[0] = static_cast<std::uint8_t>(s.actors[i].x);
        a[1] = static_cast<std::uint8_t>(s.actors[i].x >> 8);
        a[2] = static_cast<std::uint8_t>(s.actors[i].y);
        a[3] = static_cast<std::uint8_t>(s.actors[i].y >> 8);
        a[4] = s.actors[i].active;
        a[5] = s.actors[i].tile;
      }
    }
    if (s.scene == FW_SCENE_LEVEL_H) {
      if (line == FW_WATER_LINE) std::memcpy(v->cram, kWater, 16);
      if (line == FW_FLOOR_LINE) v->reg[8] = static_cast<std::uint8_t>((256U - (s.floorx & 255U)) & 255U);
      if (line == 50 && s.extra_split) v->reg[8] = static_cast<std::uint8_t>(v->reg[8] + 3U);
      if (line == 100 && s.vram_poke) v->vram[300U * 32U] ^= 0x5AU;   // a pattern write during the active display
      if ((line == 100 && s.vram_poke_used) || ((line == 60 || line == 120) && s.vram_poke_twice))
        for (unsigned p = 1; p < 57; ++p) v->vram[p * 32U + 5U] ^= 0x5AU;
      if (s.vram_poke_flood && line >= 1 && line <= 6)
        for (unsigned p = 1; p < 57; ++p) v->vram[p * 32U + line] ^= 0x5AU;   // 6 x 56 unit changes: past the journal's records
      if (s.vram_poke_sprite && line >= 1 && line <= 3)
        for (unsigned p = 300; p < 400; ++p) v->vram[p * 32U + line] ^= 0x5AU;   // 300 changes of patterns nothing presents
      if (s.vram_poke_sprite && line == 50) v->vram[(FW_SPRITE_BASE + 1U) * 32U + 9U] ^= 0x5AU;
    }
    if (extra != nullptr) extra(v, line, f);
  }
  std::vector<SmsModRange> ranges;   // ADR 0357 tests: declared ranges handed to the scheduler
  std::string attach(std::uint64_t caps, const SegaModProvider *provider, void **pstate_out, std::uint32_t phases = bit(SEGA_MOD_PHASE_RESET) | bit(SEGA_MOD_PHASE_RENDER) | bit(SEGA_MOD_PHASE_FRAME_END)) {
    SmsModConfig c{};
    c.ranges = ranges.empty() ? nullptr : ranges.data();
    c.range_count = static_cast<std::uint32_t>(ranges.size());
    c.mod_id = "wide";
    c.identity_sha256[0] = 0x42;
    c.provider = provider;
    c.provider_state = *pstate_out;
    c.phase_mask = phases;
    c.required[0] = caps;
    const char *why = "";
    if (sms_mod_scheduler_attach(sched.get(), machine.get(), &pad, vdp.get(), &c, &why) != 0) return why;
    sms_mod_scheduler_state(sched.get(), &state);
    snapshot.mod = &state;
    attached = true;
    return "";
  }
  void start(bool with_journal) {
    sms_renderer_init(renderer.get(), vdp.get(), nullptr, 0);
    sms_renderer_attach(renderer.get());
    render_hook = vdp->line_hook;
    render_context = vdp->line_hook_context;
    vdp->line_hook = game_hook;
    vdp->line_hook_context = this;
    sms_machine_reset(machine.get());
    vdp->reg[0] = 0x26;
    vdp->reg[1] = 0x40;
    if (with_journal) {
      renderer->journal = journal.get();
      if (attached) sms_mod_scheduler_set_journal(sched.get(), journal.get());
    }
  }
  void run(std::uint64_t frame) {
    const SmsStop stop = sms_run_until_frame(machine.get(), frame);
    sms_psg_sync(psg.get(), stop.cycles);
  }
  // The authored surface of the last finished frame.
  int compose(std::vector<std::uint8_t> &rgb, SmsWideResult &res, std::uint64_t sequence_offset = 0) {
    rgb.assign(SMS_WIDE_MAX_BYTES, 0);
    const SmsModPresentation *p = attached ? sms_mod_scheduler_presentation(sched.get()) : nullptr;
    return sms_mod_widescreen_compose(p, sms_mod_scheduler_presentation_sequence(sched.get()), sms_raster_journal_frame(journal.get()), renderer->last, renderer->last_height,
                                      renderer->frames_completed + sequence_offset, rgb.data(), &res);
  }
  std::vector<std::uint8_t> capture() {
    SmsSnapshotBuffer b{nullptr, 0};
    (void)sms_snapshot_capture(&snapshot, &id, nullptr, &b);
    std::vector<std::uint8_t> out(b.data, b.data + b.size);
    sms_snapshot_buffer_free(&b);
    return out;
  }
  SmsSnapshotStatus restore(const std::vector<std::uint8_t> &bytes) { return sms_snapshot_restore(&snapshot, &id, bytes.data(), bytes.size()); }
  ~Rig() { if (attached) sms_mod_scheduler_detach(sched.get()); }
};

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The independent reference model: the expected 6-bit colour of an extension (or blanked) pixel, from the level data and the script only.
struct Expect {
  bool answerable = true;
  std::vector<std::uint8_t> cram;   // width x height, 255 = the native picture's own pixel
  std::uint32_t width = 0, left = 0, right = 0, height = 0;
};

std::int32_t fdiv8(std::int32_t v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); }

Expect model(std::uint64_t f, std::uint32_t side) {
  const FrameScript s = script(f);
  Expect e;
  const bool tall = s.scene == FW_SCENE_LEVEL_V;
  e.height = tall ? 224U : 192U;
  e.left = s.facing ? side / 2U : side;
  e.right = 2U * side - e.left;
  e.width = 256U + e.left + e.right;
  e.cram.assign(static_cast<std::size_t>(e.width) * e.height, 255);
  std::vector<std::uint8_t> front(e.cram.size(), 0);
  for (std::uint32_t y = 0; y < e.height; ++y) {
    const bool floor = !tall && y >= FW_FLOOR_LINE;
    const std::uint8_t *p0 = (!tall && y >= FW_WATER_LINE) ? kWater : kP0;
    for (std::int32_t x = -static_cast<std::int32_t>(e.left); x < static_cast<std::int32_t>(256U + e.right); ++x) {
      if (x >= 8 && x < 256) continue;   // the VDP's own picture (every level line has the left-column blank)
      const std::int32_t wx = x + static_cast<std::int32_t>(floor ? s.floorx : s.camx), wy = static_cast<std::int32_t>(y + s.camy);
      const std::uint32_t word = fw_cell(floor ? 1U : 0U, fdiv8(wx), wy / 8);
      if (word == 0xFFFFU) { e.answerable = false; continue; }
      unsigned row = static_cast<unsigned>(wy) & 7U, col = static_cast<unsigned>(wx - fdiv8(wx) * 8);
      if (word & 0x400U) row = 7U - row;
      if (word & 0x200U) col = 7U - col;
      unsigned idx = fw_art(word & 0x1FFU, row, col);
      if (((s.vram_poke_used && y >= 100U) || (s.vram_poke_twice && y >= 60U && y < 120U)) && (word & 0x1FFU) >= 1U && (word & 0x1FFU) < 57U && row == 1U)
        idx ^= ((0x5AU >> (7U - col)) & 1U) << 1U;   // byte 5 = row 1, plane 1
      const std::size_t at = static_cast<std::size_t>(y) * e.width + static_cast<std::size_t>(x + static_cast<std::int32_t>(e.left));
      e.cram[at] = (word & 0x800U) ? kP1[idx] : p0[idx];
      front[at] = (word & 0x1000U) && idx != 0U;
    }
  }
  // sprites: the hardware ones (spill right, and under the blank), then the virtual ones outside the picture; first opaque hardware sprite in SAT order wins, behind priority scenery
  std::vector<std::uint8_t> hw(e.cram.size(), 0);
  for (const Actor &a : s.actors) {
    const std::int32_t sx = a.x - static_cast<std::int32_t>(s.camx), sy = a.y - static_cast<std::int32_t>(s.camy);
    if (!a.active) continue;
    const bool hardware = sx >= 0 && sx < 256;
    for (std::int32_t yy = 0; yy < 8; ++yy)
      for (std::int32_t xx = 0; xx < 8; ++xx) {
        const std::int32_t px = sx + xx, py = sy + yy;
        if (py < 0 || py >= static_cast<std::int32_t>(e.height) || px < -static_cast<std::int32_t>(e.left) || px >= static_cast<std::int32_t>(256U + e.right)) continue;
        if (px >= 8 && px < 256) continue;
        if (!hardware && px >= 0 && px < 256) continue;   // OUTSIDE_ONLY
        const unsigned idx = fw_art(FW_SPRITE_BASE + a.tile, static_cast<unsigned>(yy), static_cast<unsigned>(xx));
        if (idx == 0) continue;
        const std::size_t at = static_cast<std::size_t>(py) * e.width + static_cast<std::size_t>(px + static_cast<std::int32_t>(e.left));
        if (hardware) {
          if (hw[at] || front[at]) continue;
          hw[at] = 1;
        }
        e.cram[at] = kP1[idx];
      }
  }
  return e;
}

std::uint32_t side_for(unsigned height) { return height == 224U ? 56U : 48U; }

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
struct RunLog {
  std::vector<SmsWideResult> results;
  std::vector<std::vector<std::uint8_t>> surfaces;
  std::vector<std::vector<std::uint8_t>> native;   // the finished native frame (CRAM values) each surface extends
};

RunLog run_with_mod(Rig &r) {
  RunLog log;
  r.journal->request_side_192 = side_for(192);
  r.journal->request_side_224 = side_for(224);
  r.start(true);
  for (unsigned f = 1; f <= kFrames; ++f) {
    r.run(f);
    std::vector<std::uint8_t> rgb;
    SmsWideResult res{};
    (void)r.compose(rgb, res);
    rgb.resize(static_cast<std::size_t>(res.width) * res.height * 3U);
    log.results.push_back(res);
    log.surfaces.push_back(rgb);
    log.native.emplace_back(r.renderer->last, r.renderer->last + static_cast<std::size_t>(256U) * r.renderer->last_height);
  }
  return log;
}

void test_native_identity_and_model() {
  Rig plain;
  plain.start(false);
  for (unsigned f = 1; f <= kFrames; ++f) plain.run(f);
  std::uint8_t plain_digest[32];
  sms_machine_digest(plain.machine.get(), plain_digest);

  void *pstate = nullptr;
  const SegaModProvider *provider = segarecomp_mod_provider(&pstate);
  Rig wide;
  check(wide.attach(kWideCaps, provider, &pstate).empty(), "the example provider attaches with frame.sms_vdp, frame.work_ram, overlay.rgba, scenery.words");
  const RunLog log = run_with_mod(wide);
  std::uint8_t wide_digest[32];
  sms_machine_digest(wide.machine.get(), wide_digest);
  check(plain.native_sha.size() == kFrames && plain.native_sha == wide.native_sha, "every native frame is byte-identical with and without the mod and the journal");
  check(plain.sprite_flags == wide.sprite_flags, "the sprite overflow/collision flags are those of Vanilla");
  check(std::memcmp(plain_digest, wide_digest, 32) == 0, "the machine digest is that of Vanilla (presentation only)");
  check(wide.sched->fault.faulted == 0U, std::string("the provider never faults: ") + wide.sched->fault.text);

  unsigned served = 0, pooled_frames = 0, wrapped_differs = 0;
  for (unsigned i = 0; i < kFrames; ++i) {
    const std::uint64_t f = i;   // frame index of the i-th finished frame
    const FrameScript s = script(f);
    const SmsWideResult &res = log.results[i];
    const std::string tag = "frame " + std::to_string(f) + ": ";
    check(res.sequence == f + 1U, tag + "the surface describes exactly the finished frame");
    if (s.scene == FW_SCENE_MENU) {
      check(!res.scenery_served && res.scenery_reason == SMS_WIDE_DECLINED && res.decline_reason == SEGA_SMS_REASON_UNSUPPORTED_SCENE && std::string(res.scene) == "menu" && res.hud_served && res.width == 256U,
            tag + "the menu is declined (scenery and sprites), presented centred, its HUD kept");
      continue;
    }
    if (s.vram_poke_flood) { check(!res.scenery_served && res.scenery_reason == SMS_WIDE_VRAM_UNSTABLE && res.width == 256U, tag + "more rewrites of used patterns than the journal records refuse the scenery"); continue; }
    if (s.vscroll_lock) { check(!res.scenery_served && res.scenery_reason == SMS_WIDE_VSCROLL_LOCK, tag + "the vertical-scroll lock refuses the scenery"); continue; }
    if (s.extra_split) {
      check(!res.scenery_served && res.scenery_reason == SMS_WIDE_DECLINED && res.decline_reason == SEGA_SMS_REASON_BAD_SCROLL, tag + "a raster split the provider does not model is declined as BAD_SCROLL");
      continue;
    }
    const Expect e = model(f, side_for(res.height));
    if (!e.answerable) {
      check(!res.scenery_served && res.scenery_reason == SMS_WIDE_UNAVAILABLE_CELL && res.width == 256U && res.vs_verified_left + res.vs_verified_right == 0U,
            tag + "a cell outside the world refuses the whole frame's scenery (no partial column, nothing drawn outside)");
      continue;
    }
    check(res.scenery_served && res.scenery_reason == SMS_WIDE_OK, tag + "scenery served (" + sms_wide_reason_name(res.scenery_reason) + ")");
    if (!res.scenery_served) continue;
    if (s.vram_poke_sprite) {
      check(res.sprite_reason == SMS_WIDE_VRAM_UNSTABLE && !res.sprites_served && res.vs_verified_left + res.vs_verified_right == 0U, tag + "an actor pattern whose rewrite the journal could not record refuses the verified sprites (the scenery is still served)");
      continue;
    }
    ++served;
    check(res.width == e.width && res.left == e.left && res.right == e.right && res.height == e.height, tag + "geometry: the planned margin and the provider's placement");
    check(std::string(res.scene) == (s.scene == FW_SCENE_LEVEL_H ? "level_h" : "level_v"), tag + "scene token");
    // compare every pixel: authored columns against the model, the picture against the native frame
    unsigned bad = 0, wrapped = 0;
    for (std::uint32_t y = 0; y < res.height; ++y)
      for (std::uint32_t x = 0; x < res.width; ++x) {
        const std::size_t at = static_cast<std::size_t>(y) * res.width + x;
        const std::uint8_t want_cram = e.cram[at] != 255 ? e.cram[at] : log.native[i][y * 256U + (x - res.left)];
        const std::uint32_t want = sms_render_rgb888(want_cram);
        const std::uint8_t *got = &log.surfaces[i][at * 3U];
        if (got[0] != static_cast<std::uint8_t>(want >> 16U) || got[1] != static_cast<std::uint8_t>(want >> 8U) || got[2] != static_cast<std::uint8_t>(want)) ++bad;
        // the wrapped name table would repeat the picture's left part on the right: count the right-side pixels where the world differs from that repetition
        if (x >= res.left + 256U && e.cram[at] != 255) {
          const std::uint32_t wrap_x = (x - res.left - 256U) & 255U;
          if (log.native[i][y * 256U + wrap_x] != e.cram[at]) ++wrapped;
        }
      }
    check(bad == 0U, tag + std::to_string(bad) + " presented pixels differ from the reference model");
    if (wrapped != 0U) ++wrapped_differs;
    if (!s.streamed && res.right != 0U && s.camx + 256U + res.right > static_cast<std::uint32_t>(FW_STREAM_FROM) * 8U) ++pooled_frames;
    check(res.hardware_spill_pixels > 0U, tag + "hardware sprites spilling past the right edge and under the blank are presented");
    check(res.vs_verified_left > 0U && res.vs_verified_right > 0U && res.vs_verified_picture == 0U, tag + "actors beyond both edges are VERIFIED virtual sprites drawn outside the picture only");
    check(res.vs_authored_left + res.vs_authored_right + res.vs_authored_picture == 0U, tag + "no AUTHORED decoration is claimed");
  }
  check(served >= 18U, "most frames are genuinely served (" + std::to_string(served) + ")");
  check(pooled_frames >= 1U, "a frame needed patterns the game had not streamed: served from the provider's pool");
  check(wrapped_differs == served, "the right extension is the world, never the wrapped name table");
  // a 224-line frame, a placed (asymmetric) one and a centred one were all served
  bool tall = false, placed = false, centred = false;
  for (const SmsWideResult &res : log.results) {
    tall = tall || (res.scenery_served && res.height == 224U);
    placed = placed || (res.scenery_served && res.left != res.right);
    centred = centred || (res.scenery_served && res.left == res.right);
  }
  check(tall && placed && centred, "224-line, placed and centred frames are served");

  // determinism: the same script gives the same surfaces
  void *pstate2 = nullptr;
  Rig again;
  check(again.attach(kWideCaps, segarecomp_mod_provider(&pstate2), &pstate2).empty(), "second attach");
  const RunLog log2 = run_with_mod(again);
  check(log2.surfaces == log.surfaces, "the authored surfaces are deterministic");

  // HUD: the shared layers, anchored to the presented surface, follow the widened edge
  {
    std::vector<std::uint8_t> rgb;
    SmsWideResult res{};
    (void)again.compose(rgb, res);
    SvOverlayLayer layers[SMS_MOD_LAYERS_MAX];
    const int n = sms_mod_widescreen_layers(sms_mod_scheduler_presentation(again.sched.get()), sms_mod_scheduler_presentation_sequence(again.sched.get()), again.renderer->frames_completed, res.scenery_served, layers);
    sms_mod_widescreen_blend_layers(layers, n, rgb.data(), &res);
    const std::uint8_t *corner = &rgb[(2U * res.width + 2U) * 3U];
    check(n == 1 && res.scenery_served && corner[0] == 255 && corner[1] == 255 && corner[2] == 255, "the HUD layer is drawn at the presented surface's top-left corner");
    // stale: the same presentation is not bound to another frame
    SmsWideResult stale{};
    (void)again.compose(rgb, stale, 1);
    check(!stale.scenery_served && stale.scenery_reason == SMS_WIDE_STALE && stale.width == 256U &&
              sms_mod_widescreen_layers(sms_mod_scheduler_presentation(again.sched.get()), sms_mod_scheduler_presentation_sequence(again.sched.get()), again.renderer->frames_completed + 1U, 1, layers) == 0,
          "a presentation never describes another frame (stale)");
  }
}

void test_restore_and_aspect() {
  void *pstate = nullptr;
  Rig r;
  check(r.attach(kWideCaps, segarecomp_mod_provider(&pstate), &pstate).empty(), "attach");
  r.journal->request_side_192 = 48;
  r.journal->request_side_224 = 56;
  r.start(true);
  r.run(4);
  const std::vector<std::uint8_t> snap = r.capture();
  r.run(8);
  std::vector<std::uint8_t> rgb;
  SmsWideResult res{};
  (void)r.compose(rgb, res);
  check(res.scenery_served, "served before the restore");
  check(r.restore(snap) == SMS_SNAPSHOT_OK, "restore");
  (void)r.compose(rgb, res);
  check(!res.scenery_served && res.width == 256U, "right after a restore nothing authored of another timeline is presented");
  r.run(6);
  (void)r.compose(rgb, res);
  check(res.scenery_served && res.sequence == 6U, "the next finished frame is served again");
  // an aspect change between frames: the next frame is planned and described for the new margin
  r.journal->request_side_192 = 32;
  r.run(9);   // frames 6 (already started: still 48), 7 and 8
  (void)r.compose(rgb, res);
  const Expect e = model(8, 32);
  check(res.scenery_served && res.side == 32U && res.width == e.width && res.left == e.left, "an aspect change re-plans the next frame; the provider follows the frame's own margin");
  // Original: no margin, nothing to widen, still the HUD
  r.journal->request_side_192 = 0;   // the plan of a frame is latched at its first active line: the frame already started keeps its margin
  r.run(11);
  (void)r.compose(rgb, res);
  check(!res.scenery_served && res.scenery_reason == SMS_WIDE_NO_PLAN && res.width == 256U && res.hud_served, std::string("Original: no plan, the picture and HUD only: ") + sms_wide_reason_name(res.scenery_reason) + " w=" + std::to_string(res.width) + " hud=" + std::to_string(res.hud_served));
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// Capability, phase and budget refusals of the widescreen table.
struct Probe { int mode = 0; };
void probe_phase(void *state, const SegaModHost *h) {
  const Probe &p = *static_cast<Probe *>(state);
  const auto *f = static_cast<const SegaMasterSystemFeatures *>(h->platform_features);
  if (f == nullptr || f->widescreen == nullptr) return;
  if (p.mode == 0 && h->phase == SEGA_MOD_PHASE_FRAME_END) (void)f->widescreen->scene("x", 1);
  if (p.mode == 1 && h->phase == SEGA_MOD_PHASE_RENDER) {
    SegaSmsVirtualSprite s{0, 0, 1, 1, 0, SEGA_SMS_VSPRITE_POOL, SEGA_SMS_ACTOR_AUTHORED, 0};
    for (unsigned i = 0; i <= SEGA_SMS_VSPRITES_MAX; ++i)
      if (f->widescreen->vsprite_add(&s) != SEGA_MOD_OK) return;
  }
  if (p.mode == 2 && h->phase == SEGA_MOD_PHASE_RENDER) {
    SegaSmsVirtualSprite s{0, 0, 1, 1, 0, SEGA_SMS_VSPRITE_POOL, SEGA_SMS_ACTOR_VERIFIED, 0};   // mod-made art claimed as a verified actor
    (void)f->widescreen->vsprite_add(&s);
  }
}

void test_refusals() {
  {
    void *pstate = nullptr;
    Rig r;
    check(r.attach(kWideCaps & ~cap(SEGA_MOD_CAP_SCENERY_WORDS), segarecomp_mod_provider(&pstate), &pstate).empty(), "attach without scenery.words");
    r.journal->request_side_192 = 48;
    r.start(true);
    r.run(3);
    check(r.sched->disabled == 1 && std::string(r.sched->fault.cause) == "capability", std::string("a scenery window without scenery.words is a capability fault: ") + r.sched->fault.text);
    std::vector<std::uint8_t> rgb;
    SmsWideResult res{};
    check(r.compose(rgb, res) == 0 && !res.scenery_served, "a faulted provider presents nothing authored");
  }
  {
    void *pstate = nullptr;
    Rig r;
    check(r.attach(kWideCaps & ~cap(SEGA_MOD_CAP_FRAME_SMS_VDP), segarecomp_mod_provider(&pstate), &pstate).empty(), "attach without frame.sms_vdp");
    r.start(false);   // the host attaches no journal without frame.sms_vdp
    r.run(3);
    std::vector<std::uint8_t> rgb;
    SmsWideResult res{};
    (void)r.compose(rgb, res);
    check(r.sched->fault.faulted == 0U && !res.scenery_served && res.width == 256U, "without the exact frame the provider presents no world");
  }
  const char *expect[] = {"phase", "budget", "range"};
  for (int mode = 0; mode < 3; ++mode) {
    Probe probe{mode};
    SegaModProvider provider{};
    provider.size = sizeof provider;
    provider.abi_major = SEGA_MOD_ABI_MAJOR;
    provider.required_minor = 7;
    provider.platform = SEGA_MOD_PLATFORM_MASTER_SYSTEM;
    provider.name = "probe";
    provider.implementation_version = 1;
    provider.phase = probe_phase;
    Rig r;
    void *probe_state = &probe;
    check(r.attach(kWideCaps, &provider, &probe_state).empty(), "probe attach");
    r.start(true);
    r.run(3);
    check(r.sched->disabled == 1 && std::string(r.sched->fault.cause) == expect[mode], std::string("probe fault: ") + r.sched->fault.text);
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The composer's own refusals on a real journaled frame and its committed presentation.
void test_composer_paths() {
  void *pstate = nullptr;
  Rig r;
  check(r.attach(kWideCaps, segarecomp_mod_provider(&pstate), &pstate).empty(), "attach");
  r.journal->request_side_192 = 48;
  r.start(true);
  r.run(7);   // frame 6 is described: the not-yet-streamed patterns came from the pool
  const auto p = std::make_unique<SmsModPresentation>(*sms_mod_scheduler_presentation(r.sched.get()));
  const std::uint64_t seq = sms_mod_scheduler_presentation_sequence(r.sched.get());
  const SmsRasterFrame *frame = sms_raster_journal_frame(r.journal.get());
  std::vector<std::uint8_t> rgb(SMS_WIDE_MAX_BYTES);
  SmsWideResult res{};
  const auto compose = [&](const SmsModPresentation *q, const SmsRasterFrame *fr) { return sms_mod_widescreen_compose(q, seq, fr, r.renderer->last, r.renderer->last_height, seq, rgb.data(), &res); };
  check(compose(p.get(), frame) == 1 && res.scenery_served && p->window_count == 2U, "baseline: served with two windows (the scroll bands)");
  bool pooled = false;
  for (unsigned i = 0; i < p->window_words_used; ++i) pooled = pooled || (p->window_words[i] & SEGA_SMS_CELL_POOL) != 0U;
  check(pooled, "the baseline frame used pool patterns");
  {
    auto q = std::make_unique<SmsModPresentation>(*p);
    q->window_count = 1;
    (void)compose(q.get(), frame);
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_MISSING_CELL && res.width == 256U, "a band without a window: missing cell, nothing served");
  }
  {
    auto q = std::make_unique<SmsModPresentation>(*p);
    std::memset(q->scenery_set, 0, sizeof q->scenery_set);
    (void)compose(q.get(), frame);
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_POOL_PATTERN, "a pool cell whose pattern was not submitted this frame is unanswered");
  }
  {
    auto q = std::make_unique<SmsModPresentation>(*p);
    q->has_placement = 1;
    q->left_px = 10;
    q->margin_px = 40;
    (void)compose(q.get(), frame);
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_PLACEMENT, "a placement computed for another margin is refused");
    q->has_placement = 0;
    q->has_scroll = 1;
    q->dx = 3;
    q->has_overlay = 1;   // with an overlay, palette or sprites too, the wide path must not draw an unscrolled picture (the legacy composer owns it)
    check(compose(q.get(), frame) == 0, "a legacy picture offset: the wide composer draws nothing");
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_PLACEMENT && res.sprite_reason == SMS_WIDE_PLACEMENT, "a legacy picture offset detaches the picture from its world: refused");
  }
  (void)compose(p.get(), nullptr);
  check(!res.scenery_served && res.scenery_reason == SMS_WIDE_NO_FRAME && (p->vsprite_count == 0U || res.sprite_reason == SMS_WIDE_UNVERIFIED), "no journaled frame: no scenery, verified actors refused");
  {
    auto f2 = std::make_unique<SmsRasterFrame>(*frame);
    f2->side = 0;
    (void)compose(p.get(), f2.get());
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_NO_PLAN, "no planned margin: nothing to serve");
  }
  // BEHIND: an authored pool sprite behind priority scenery in the left extension is hidden exactly where the scenery has priority and colour
  {
    auto q = std::make_unique<SmsModPresentation>(*p);
    q->vsprite_count = 0;
    std::uint8_t solid[32];
    std::memset(solid, 0x11, sizeof solid);
    check(sms_mod_present_sprite_pattern(q.get(), 0, solid) == SEGA_MOD_OK, "pool pattern");
    const std::uint8_t colours[16] = {0, 0x2A};
    check(sms_mod_present_sprite_colors(q.get(), colours) == SEGA_MOD_OK, "pool colours");
    unsigned drawn[2] = {0, 0};
    for (int behind = 0; behind < 2; ++behind) {
      q->vsprite_count = 0;
      for (std::int32_t y = 0; y < 152; y += 8) {
        SegaSmsVirtualSprite s{-48, y, 1, 1, 0, SEGA_SMS_VSPRITE_POOL, SEGA_SMS_ACTOR_AUTHORED, behind ? SEGA_SMS_VSPRITE_BEHIND : 0U};
        for (std::int32_t x = -48; x < 0; x += 8) {
          s.x = x;
          check(sms_mod_present_vsprite(q.get(), &s) == SEGA_MOD_OK, "vsprite");
        }
      }
      (void)compose(q.get(), frame);
      drawn[behind] = res.vs_authored_left;
    }
    // the model's front pixels in the left extension, lines 0..151
    unsigned front = 0;
    const FrameScript s = script(6);
    for (std::int32_t y = 0; y < 152; ++y)
      for (std::int32_t x = -48; x < 0; ++x) {
        const std::int32_t wx = x + static_cast<std::int32_t>(s.camx);
        const std::uint32_t word = fw_cell(0, fdiv8(wx), y / 8);
        unsigned row = static_cast<unsigned>(y) & 7U, col = static_cast<unsigned>(wx - fdiv8(wx) * 8);
        if (word & 0x400U) row = 7U - row;
        if (word & 0x200U) col = 7U - col;
        if ((word & 0x1000U) && fw_art(word & 0x1FFU, row, col) != 0U) ++front;
      }
    check(drawn[0] == 48U * 152U && drawn[1] == drawn[0] - front && front > 0U, "BEHIND hides an authored sprite exactly under the priority scenery (" + std::to_string(drawn[0]) + " " + std::to_string(drawn[1]) + " front " + std::to_string(front) + ")");
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// SEGA_SMS_LAYER_WITH_SCENERY: geometry-dependent layers (a HUD moved into the margin and the cover of its native place) are composed only with the frame's served scenery; independent layers are kept
// over whatever geometry the frame gets. Asserted on the composed pixels: each layer is a solid 8 x 8 block of a colour no Mode 4 palette can produce.
void test_dependent_layers() {
  void *pstate = nullptr;
  Rig r;
  check(r.attach(kWideCaps, segarecomp_mod_provider(&pstate), &pstate).empty(), "attach");
  r.journal->request_side_192 = 48;
  r.start(true);
  r.run(7);
  const auto base = std::make_unique<SmsModPresentation>(*sms_mod_scheduler_presentation(r.sched.get()));
  const std::uint64_t seq = sms_mod_scheduler_presentation_sequence(r.sched.get());
  const SmsRasterFrame *frame = sms_raster_journal_frame(r.journal.get());
  struct Block { std::uint32_t index, anchor, reference, z; std::int32_t dx, dy; std::uint8_t rgb[3]; };
  const Block blocks[3] = {{1, 0, 0, SEGA_SMS_LAYER_WITH_SCENERY, 16, 4, {201, 7, 9}},     // cover of the native HUD place (picture-anchored, dependent)
                           {2, 0, 1, 1U | SEGA_SMS_LAYER_WITH_SCENERY, 4, 4, {7, 201, 13}}, // the moved HUD (surface-anchored, dependent)
                           {3, 2, 0, 2, -12, 4, {9, 9, 203}}};                               // an independent overlay on the picture
  const auto with_layers = [&](const SmsModPresentation &from) {
    auto q = std::make_unique<SmsModPresentation>(from);
    std::memset(q->layers, 0, sizeof q->layers);   // only this test's layers
    q->layer_pixels_used = 0;
    for (const Block &b : blocks) {
      std::uint8_t px[8 * 8 * 4];
      for (int i = 0; i < 64; ++i) { px[i * 4] = b.rgb[0]; px[i * 4 + 1] = b.rgb[1]; px[i * 4 + 2] = b.rgb[2]; px[i * 4 + 3] = 255; }
      check(sms_mod_present_layer(q.get(), b.index, b.anchor, b.reference, b.dx, b.dy, 8, 8, b.z) == SEGA_MOD_OK, "layer " + std::to_string(b.index));
      check(sms_mod_present_bitmap(q.get(), b.index, 0, 0, 8, 8, px, 32) == SEGA_MOD_OK, "bitmap " + std::to_string(b.index));
    }
    return q;
  };
  std::vector<std::uint8_t> rgb(SMS_WIDE_MAX_BYTES), plain(SMS_WIDE_MAX_BYTES);
  SmsWideResult res{}, res_plain{};
  // Composes `q` against `fr` (bound to `frame_seq`), blends its layers as the host does, and counts the pixels of each block's colour; the rest must equal the same composition without layers.
  const auto run = [&](const SmsModPresentation &q, const SmsRasterFrame *fr, std::uint64_t frame_seq, std::array<unsigned, 3> &count) {
    (void)sms_mod_widescreen_compose(&q, seq, fr, r.renderer->last, r.renderer->last_height, frame_seq, rgb.data(), &res);
    auto bare = std::make_unique<SmsModPresentation>(q);
    std::memset(bare->layers, 0, sizeof bare->layers);
    (void)sms_mod_widescreen_compose(bare.get(), seq, fr, r.renderer->last, r.renderer->last_height, frame_seq, plain.data(), &res_plain);
    SvOverlayLayer layers[SMS_MOD_LAYERS_MAX];
    const int n = sms_mod_widescreen_layers(&q, seq, frame_seq, res.scenery_served, layers);
    sms_mod_widescreen_blend_layers(layers, n, rgb.data(), &res);
    count = {0, 0, 0};
    unsigned other = 0;
    for (std::size_t i = 0; i < static_cast<std::size_t>(res.width) * res.height; ++i) {
      const std::uint8_t *c = &rgb[i * 3];
      bool hit = false;
      for (std::size_t b = 0; b < 3; ++b)
        if (c[0] == blocks[b].rgb[0] && c[1] == blocks[b].rgb[1] && c[2] == blocks[b].rgb[2]) { ++count[b]; hit = true; }
      if (!hit && std::memcmp(c, &plain[i * 3], 3) != 0) ++other;
    }
    check(res.width == res_plain.width && other == 0U, "no pixel outside the layers changes (" + std::to_string(other) + ")");
  };
  std::array<unsigned, 3> c{};
  const auto served = with_layers(*base);
  run(*served, frame, seq, c);
  check(res.scenery_served && c[0] == 64U && c[1] == 64U && c[2] == 64U && res.layers_composed == 3U && res.layers_dropped == 0U && res.hud_served,
        "served scenery: the cover, the moved HUD and the independent overlay are all composed");
  // every way the scenery is not served drops exactly the two dependent layers and keeps the independent one, on the plain picture
  const auto expect_dropped = [&](const char *name, SmsWideReason reason, const SmsModPresentation &q, const SmsRasterFrame *fr) {
    run(q, fr, seq, c);
    check(!res.scenery_served && res.scenery_reason == reason && res.width == 256U && c[0] == 0U && c[1] == 0U && c[2] == 64U && res.layers_dropped == 2U && res.layers_composed == 1U && res.hud_served,
          std::string(name) + ": dependent layers dropped, the independent overlay kept (" + sms_wide_reason_name(res.scenery_reason) + " " + std::to_string(c[0]) + "/" + std::to_string(c[1]) + "/" +
              std::to_string(c[2]) + ")");
  };
  {
    auto q = with_layers(*base);
    q->window_count = 1;
    expect_dropped("missing cell", SMS_WIDE_MISSING_CELL, *q, frame);
  }
  {
    auto q = with_layers(*base);
    for (unsigned i = 0; i < q->window_words_used; ++i) q->window_words[i] = static_cast<std::uint16_t>(q->window_words[i] | SEGA_SMS_CELL_UNAVAILABLE);
    expect_dropped("unavailable cell", SMS_WIDE_UNAVAILABLE_CELL, *q, frame);
  }
  {
    auto f2 = std::make_unique<SmsRasterFrame>(*frame);
    std::memset(f2->unit_state, SMS_RASTER_UNIT_UNSTABLE, sizeof f2->unit_state);
    auto q = with_layers(*base);
    for (unsigned i = 0; i < q->window_words_used; ++i) q->window_words[i] = static_cast<std::uint16_t>(q->window_words[i] & ~SEGA_SMS_CELL_POOL);   // every cell from the frame's VRAM
    expect_dropped("unstable pattern", SMS_WIDE_VRAM_UNSTABLE, *q, f2.get());
  }
  {
    auto f2 = std::make_unique<SmsRasterFrame>(*frame);
    f2->lines[100].flags = static_cast<std::uint8_t>(f2->lines[100].flags | SMS_RASTER_VSCROLL_LOCK);
    expect_dropped("vertical-scroll lock", SMS_WIDE_VSCROLL_LOCK, *served, f2.get());
  }
  {
    auto f2 = std::make_unique<SmsRasterFrame>(*frame);
    f2->sequence = seq + 1U;   // the journal describes another frame than the presented one
    expect_dropped("stale frame", SMS_WIDE_STALE, *served, f2.get());
  }
  {
    auto q = with_layers(*base);
    q->has_placement = 1;
    q->left_px = 40;
    q->margin_px = 48;
    auto f2 = std::make_unique<SmsRasterFrame>(*frame);
    f2->side = 64;   // the host planned another margin for this frame (aspect change)
    expect_dropped("aspect change", SMS_WIDE_PLACEMENT, *q, f2.get());
  }
  {
    auto q = with_layers(*base);
    q->has_scroll = 1;   // a legacy picture offset cannot be combined with authored columns: the legacy composer owns the whole picture
    q->dx = 3;
    run(*q, frame, seq, c);
    check(!res.scenery_served && res.scenery_reason == SMS_WIDE_PLACEMENT && res.layers_composed == 0U && !res.hud_served,
          "legacy picture offset: nothing widened or layered by the wide path");
    SvOverlayLayer none[SMS_MOD_LAYERS_MAX];
    check(sms_mod_widescreen_layers(q.get(), seq, seq, 0, none) == 0, "legacy picture offset: no layer reaches the viewer (the legacy composer keeps the overlay and the scroll)");
  }
  {
    auto q = with_layers(*base);
    q->declined = SEGA_SMS_COMPONENT_SCENERY;
    q->decline_reason = SEGA_SMS_REASON_MISMATCH;
    expect_dropped("scenery declined by the provider (independent HUD overlay kept)", SMS_WIDE_DECLINED, *q, frame);
  }
  {
    auto q = with_layers(*base);
    q->declined = SEGA_SMS_COMPONENT_HUD;   // the provider declined its HUD: no layer at all, the scenery is still served
    run(*q, frame, seq, c);
    check(res.scenery_served && c[0] + c[1] + c[2] == 0U && !res.hud_served && res.layers_composed == 0U, "HUD declined: no layer composed, scenery served");
  }
  run(*served, frame, seq + 1U, c);   // a presentation of another frame (restore, rewind, skipped callback) composes nothing of the mod
  check(!res.scenery_served && res.scenery_reason == SMS_WIDE_STALE && c[0] + c[1] + c[2] == 0U, "a presentation bound to another frame composes no layer");
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// ADR 0357: `z80.rom` reads. Byte offsets into the machine's own cartridge image, render phase only, inside one declared range, width 1/2 little-endian, bounded per callback, never writable.
struct RomProbe {
  int mode;
  std::vector<std::uint32_t> got;
  int status = SEGA_MOD_OK;
};
void rom_probe_phase(void *state, const SegaModHost *h) {
  RomProbe &p = *static_cast<RomProbe *>(state);
  std::uint32_t v = 0;
  if (p.mode == 4 && h->phase == SEGA_MOD_PHASE_FRAME_END && h->frame == 1U) { p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x110U, 1U, &v); return; }   // outside render
  if (p.mode == 5 && h->phase == SEGA_MOD_PHASE_FRAME_END && h->frame == 1U) { p.status = h->write(SEGA_SMS_SPACE_Z80_ROM, 0x100U, 1U, 1U); return; }   // a write phase: still read-only
  if (h->phase != SEGA_MOD_PHASE_RENDER || h->frame != 1U) return;
  switch (p.mode) {
    case 0:   // reads at both ends of each range, both widths
      for (const std::uint32_t at : {0x100U, 0x13FU, 0x7FF0U, 0x7FFEU}) { h->read(SEGA_SMS_SPACE_Z80_ROM, at, 1U, &v); p.got.push_back(v); }
      h->read(SEGA_SMS_SPACE_Z80_ROM, 0x13EU, 2U, &v); p.got.push_back(v);
      p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x7FFEU, 2U, &v); p.got.push_back(v);
      break;
    case 1: p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x13FU, 2U, &v); break;   // straddles the end of a range
    case 2: p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U, 4U, &v); break;   // width 4 does not exist on this platform
    case 3:
      for (unsigned i = 0; i <= SEGA_SMS_ROM_READS_MAX; ++i)
        if ((p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U + (i & 63U), 1U, &v)) != SEGA_MOD_OK) return;
      break;
    case 6: p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x0FFU, 1U, &v); break;   // just before a range
    case 7:   // the byte budget with width-2 reads: 4096 reads of 2 bytes exceed 8192 bytes only at the last read
      for (unsigned i = 0; i <= SEGA_SMS_ROM_READ_BYTES_MAX / 2U; ++i)
        if ((p.status = h->read(SEGA_SMS_SPACE_Z80_ROM, 0x100U + (i & 31U) * 2U, 2U, &v)) != SEGA_MOD_OK) return;
      break;
    default: break;
  }
}

void test_rom_reads() {
  constexpr std::uint32_t kRead = 1U, kWrite = 2U, kRom = SEGA_SMS_SPACE_Z80_ROM;
  constexpr std::uint64_t kCaps = cap(SEGA_MOD_CAP_MEMORY_READ) | cap(SEGA_MOD_CAP_FRAME_WORK_RAM);
  const auto rom_byte = [](std::uint32_t at) { return static_cast<std::uint8_t>((at * 7U + 3U) ^ (at >> 8)); };
  SegaModProvider provider{};
  provider.size = sizeof provider;
  provider.abi_major = SEGA_MOD_ABI_MAJOR;
  provider.required_minor = 7;
  provider.platform = SEGA_MOD_PLATFORM_MASTER_SYSTEM;
  provider.name = "rom-probe";
  provider.implementation_version = 1;
  provider.phase = rom_probe_phase;
  const auto rig = [&](Rig &r, std::vector<SmsModRange> ranges) {
    for (std::uint32_t i = 0; i < r.rom.size(); ++i) r.rom[i] = rom_byte(i);
    r.ranges = std::move(ranges);
  };
  const std::vector<SmsModRange> good = {{kRom, 0x100U, 64U, kRead}, {kRom, 0x7FF0U, 16U, kRead}};
  {
    Rig r;
    rig(r, good);
    RomProbe probe{0, {}, SEGA_MOD_OK};
    void *st = &probe;
    check(r.attach(kCaps, &provider, &st).empty(), "rom probe attach");
    r.start(false);
    r.run(3);
    const std::vector<std::uint32_t> want = {rom_byte(0x100U), rom_byte(0x13FU), rom_byte(0x7FF0U), rom_byte(0x7FFEU), static_cast<std::uint32_t>(rom_byte(0x13EU) | (rom_byte(0x13FU) << 8)),
                                             static_cast<std::uint32_t>(rom_byte(0x7FFEU) | (rom_byte(0x7FFFU) << 8))};
    check(r.sched->fault.faulted == 0U && probe.status == SEGA_MOD_OK && probe.got == want, std::string("z80.rom reads return the image's bytes, little-endian: ") + r.sched->fault.text);
  }
  const char *cause[] = {nullptr, "range", "range", "budget", "phase", "readonly", "range", "budget"};
  for (int mode = 1; mode < 8; ++mode) {
    Rig r;
    rig(r, good);
    RomProbe probe{mode, {}, SEGA_MOD_OK};
    void *st = &probe;
    check(r.attach(kCaps | cap(SEGA_MOD_CAP_MEMORY_WRITE), &provider, &st).empty(), "rom probe attach " + std::to_string(mode));
    r.start(false);
    r.run(3);
    check(probe.status != SEGA_MOD_OK && r.sched->disabled == 1 && std::string(r.sched->fault.cause) == cause[mode],
          "z80.rom refusal mode " + std::to_string(mode) + " faults as " + cause[mode] + ": " + r.sched->fault.text);
  }
  {
    Rig r;
    rig(r, good);
    RomProbe probe{0, {}, SEGA_MOD_OK};
    void *st = &probe;
    check(r.attach(cap(SEGA_MOD_CAP_FRAME_WORK_RAM), &provider, &st) == "E_RANGE_DECLARATION", "a readable z80.rom range without memory.read is refused at attach");
  }
  const std::vector<std::vector<SmsModRange>> bad = {
      {{kRom, 0x100U, 64U, kRead | kWrite}},                                  // the cartridge image is never writable
      {{kRom, 0x7FF0U, 17U, kRead}},                                          // past the end of the image
      {{kRom, 0U, 0U, kRead}},                                                // empty
  };
  for (std::size_t i = 0; i < bad.size(); ++i) {
    Rig r;
    rig(r, bad[i]);
    RomProbe probe{0, {}, SEGA_MOD_OK};
    void *st = &probe;
    check(r.attach(kCaps | cap(SEGA_MOD_CAP_MEMORY_WRITE), &provider, &st) == "E_RANGE_DECLARATION", "a malformed z80.rom range is refused at attach (" + std::to_string(i) + ")");
  }
  {   // the 32 KiB declared total (here a 64 KiB image so the bound, not the image, decides)
    Rig r;
    r.rom.assign(0x10000, 0);
    sms_machine_init(r.machine.get(), r.rom.data(), static_cast<std::uint32_t>(r.rom.size()), SMS_MAPPER_SEGA);
    sms_vdp_install(r.machine.get(), r.vdp.get());
    sms_pad_attach(r.machine.get(), &r.pad);
    r.ranges = {{kRom, 0U, 0x4000U, kRead}, {kRom, 0x8000U, 0x4001U, kRead}};
    RomProbe probe{0, {}, SEGA_MOD_OK};
    void *st = &probe;
    check(r.attach(kCaps, &provider, &st) == "E_RANGE_DECLARATION", "more than 32768 declared z80.rom bytes are refused at attach");
    r.ranges = {{kRom, 0U, 0x4000U, kRead}, {kRom, 0x8000U, 0x4000U, kRead}};
    check(r.attach(kCaps, &provider, &st).empty(), "exactly 32768 declared z80.rom bytes attach");
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// SEG-147-T013 B: the exact-frame view states which sources every line was drawn from: SEGA_SMS_FRAME_VRAM_STABLE, SEGA_SMS_FRAME_REGISTERS_STABLE and the per-unit `vram_units`.
struct ViewRecord { std::uint32_t flags = 0; std::vector<std::uint8_t> units; bool seen = false; };
std::array<ViewRecord, 16> g_views;
void view_probe_phase(void *, const SegaModHost *h) {
  const auto *f = static_cast<const SegaMasterSystemFeatures *>(h->platform_features);
  if (h->phase != SEGA_MOD_PHASE_RENDER || f == nullptr || f->frame == nullptr || f->frame->sequence == 0U || f->frame->sequence > g_views.size()) return;
  ViewRecord &r = g_views[f->frame->sequence - 1U];
  r.seen = true;
  r.flags = f->frame->flags;
  r.units.assign(f->frame->vram_units, f->frame->vram_units + 512);
}
void stability_writes(SmsVdp *v, std::uint32_t line, std::uint64_t f) {
  switch (f) {
    case 0: if (line == 80) v->vram[400U * 32U + 3U] ^= 0x5AU; break;                                   // an unrelated pattern streamed during the display
    case 1: if (line == 50) v->reg[2] = 0xFD; if (line == 51) v->reg[2] = 0xFF; break;                  // the name-table base moved for one line, then back
    case 3: if (line == 80) v->vram[0x3800U + 10U * 64U + 6U] ^= 0x01U; break;                          // a name-table word changed during the display
    case 4: if (line == 80) v->vram[0x3F00U + 0x80U] ^= 0x10U; break;                                   // a sprite table entry (x) changed
    case 7: if (line == 80) v->reg[6] ^= 0x04U; if (line == 120) v->reg[6] ^= 0x04U; break;            // the sprite pattern base switched and back
    case 8: if (line == 80) v->cram[3] ^= 0x15U; break;                                                 // palette only
    case 13: if (line == 60 || line == 120) v->vram[0x3800U + 12U * 64U + 8U] ^= 0x40U; break;         // a name-table word changed and restored: the final bytes equal the first
    default: break;
  }
}
void test_frame_view_stability() {
  SegaModProvider provider{};
  provider.size = sizeof provider;
  provider.abi_major = SEGA_MOD_ABI_MAJOR;
  provider.required_minor = 7;
  provider.platform = SEGA_MOD_PLATFORM_MASTER_SYSTEM;
  provider.name = "view-probe";
  provider.implementation_version = 1;
  provider.phase = view_probe_phase;
  void *st = nullptr;
  Rig r;
  for (ViewRecord &v : g_views) v = ViewRecord{};
  check(r.attach(kWideCaps, &provider, &st).empty(), "attach the view probe");
  r.journal->request_side_192 = 48;
  r.start(true);
  r.extra = stability_writes;
  r.run(15);
  const auto changed = [](const ViewRecord &v) { std::vector<unsigned> u; for (unsigned i = 0; i < v.units.size(); ++i) if (v.units[i] != 0U) u.push_back(i); return u; };
  const unsigned nt = 0x3800U / 32U;
  for (unsigned f : {0U, 1U, 3U, 4U, 7U, 8U, 13U}) check(g_views[f].seen && g_views[f].units.size() == 512U, "frame " + std::to_string(f) + " is described");
  check(changed(g_views[0]) == std::vector<unsigned>{400U} && (g_views[0].flags & SEGA_SMS_FRAME_VRAM_STABLE) == 0U && (g_views[0].flags & SEGA_SMS_FRAME_REGISTERS_STABLE) != 0U,
        "an unrelated pattern write marks only its unit (VRAM not stable, registers stable)");
  check((g_views[1].flags & SEGA_SMS_FRAME_REGISTERS_STABLE) == 0U && (g_views[1].flags & SEGA_SMS_FRAME_VRAM_STABLE) != 0U, "a name-table base changed for one line (even back) clears REGISTERS_STABLE");
  check(changed(g_views[3]) == std::vector<unsigned>{nt + 10U * 2U} && (g_views[3].flags & SEGA_SMS_FRAME_VRAM_STABLE) == 0U, "a name-table word written mid-frame marks exactly its unit");
  check(changed(g_views[4]) == std::vector<unsigned>{0x3F80U / 32U}, "a sprite table write marks the sprite table unit");
  check((g_views[7].flags & SEGA_SMS_FRAME_REGISTERS_STABLE) == 0U, "the sprite pattern base switched mid-frame and back clears REGISTERS_STABLE");
  check(g_views[8].flags == (SEGA_SMS_FRAME_VRAM_STABLE | SEGA_SMS_FRAME_REGISTERS_STABLE) && changed(g_views[8]).empty(), "a palette-only change keeps both flags (colours are per line)");
  check(changed(g_views[13]) == std::vector<unsigned>{nt + 12U * 2U} && (g_views[13].flags & SEGA_SMS_FRAME_VRAM_STABLE) == 0U, "a unit written and restored to its first bytes is still marked");
  check(g_views[2].seen && g_views[2].flags != 0U, "frame 2 (the script's flood) is described too");
  check(g_views[5].seen && g_views[5].flags == (SEGA_SMS_FRAME_VRAM_STABLE | SEGA_SMS_FRAME_REGISTERS_STABLE) && changed(g_views[5]).empty(), "an untouched frame: both flags, no unit");
}

}  // namespace

int main() {
  test_rom_reads();
  test_native_identity_and_model();
  test_restore_and_aspect();
  test_refusals();
  test_composer_paths();
  test_dependent_layers();
  test_frame_view_stability();
  if (failures != 0) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("ok\n");
  return 0;
}
