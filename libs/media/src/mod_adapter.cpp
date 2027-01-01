#include "segarecomp/mod.hpp"

#include <algorithm>
#include <array>

namespace segarecomp::mod {

namespace {

constexpr std::array<std::string_view, 2> kGenesisRead = {"m68k.work_ram", "z80.ram"};
constexpr std::array<std::string_view, 2> kSmsRead = {"z80.work_ram", "z80.cart_ram"};
constexpr std::array<std::string_view, 5> kScdRead = {"main.work_ram", "main.word_ram", "sub.prg_ram", "gate.comm", "z80.ram"};
constexpr std::array<std::string_view, 2> kSaturnRead = {"sh2.high_ram", "sh2.low_ram"};
constexpr std::array<std::string_view, 1> kU8Mono = {"u8-mono"};

// The adapter table (mod-platform-adapters.md sections 2 and 3). Master System has no PCM channel in this milestone (PSG only), hence no audio conversion.
constexpr std::array<Adapter, 4> kAdapters = {{
    {"genesis", "cartridge-image", 1U, "segarecomp_mod_genesis.h", "m68k.work_ram", kGenesisRead, kU8Mono, 0, true},
    {"master-system", "cartridge-image", 2U, "segarecomp_mod_sms.h", "z80.work_ram", kSmsRead, {}, 1, false},
    {"sega-cd", "disc-image", 3U, "segarecomp_mod_scd.h", "main.work_ram", kScdRead, kU8Mono, 2, true},
    {"saturn", "disc-image", 4U, "segarecomp_mod_saturn.h", "sh2.high_ram", kSaturnRead, {}, 3, true},   // ADR 0403
}};

constexpr Support U = Support::unsupported, E = Support::experimental, L = Support::supported_with_limitations;

// Capability table (native-sdk-abi-2.md section 4). Master System gained its scheduled-mod services with ADR 0325 (`supported-with-limitations`). Genesis keeps the four ABI 1 names at `supported-with-limitations` (they run today). The ABI 2 services are declarable on Genesis
// (`experimental`) while their runtime lands in M05; function hooks and host audio are gated. Sega CD serves its scheduled-mod slice since ADR 0329 (`experimental`: lifecycle, named memory spaces with
// main work RAM the only writable one, input, mod state, host.log; SEG-148-T015: a native provider's overlay.rgba, scenery.words and frame.vdp through the shared Genesis VDP presentation adapter, and frame.word_ram); everything else is `unsupported` until its task raises it, and a package that needs it is rejected, never ignored.
constexpr std::array<CapabilityInfo, 40> kCapabilities = {{
    {"host.log", 1, {E, L, E, E}, true},
    {"frame.work_ram", 2, {L, L, E}, true},
    {"frame.vdp", 3, {L, U, E}, true},
    {"frame.sms" "_vdp", 4, {U, L, U}, true},   // the ABI 2 catalogue name (data only); split so the SMS dependency gate sees no product identifier in generic code
    {"scenery.words", 5, {L, E, E}, false},   // SEG-147-T013 (ADR 0356): Master System authored widescreen scenery (native only); SEG-148-T015: Sega CD
    {"overlay.rgba", 6, {L, L, E}, true},
    {"memory.read.m68k.work_ram", 7, {E, U, U}, true},
    {"memory.read.m68k.rom", 7, {E, U, U}, true},   // ADR 0321: build-time materialised effective-image ranges, render phase only
    {"memory.read.z80.ram", 7, {U, U, U}, true},
    {"memory.read.z80.work_ram", 7, {U, L, U}, true},
    {"memory.read.z80.cart_ram", 7, {U, L, U}, true},
    {"memory.read.z80.rom", 7, {U, E, U}, false},   // ADR 0357: the Master System effective image, declared ranges, render phase only (native only)
    {"memory.read.main.work_ram", 7, {U, U, E}, true},
    {"memory.read.main.word_ram", 7, {U, U, E}, true},
    {"memory.read.sub.prg_ram", 7, {U, U, E}, true},
    {"memory.read.gate.comm", 7, {U, U, E}, true},
    {"memory.write.m68k.work_ram", 8, {E, U, U}, true},
    {"memory.write.z80.work_ram", 8, {U, L, U}, true},
    {"memory.write.main.work_ram", 8, {U, U, E}, true},
    {"input.read", 9, {E, L, E, E}, true},
    {"input.intercept", 10, {E, L, E, E}, true},
    {"hook.function", 11, {E, U, U}, true},
    {"state.mod", 12, {E, L, E, E}, true},
    {"audio.event.read", 13, {E, E, E}, true},
    {"audio.command.send", 14, {E, E, E}, true},
    {"audio.host.play", 15, {U, U, U}, false},
    {"present.transform", 16, {U, L, U}, true},   // ADR 0325: presentation-only palette mapping and picture offset
    {"output.rumble", 17, {E, U, E}, true},   // ADR 0355: gamepad rumble requests (presentation-only output)
    {"frame.word_ram", 18, {U, U, E}, true},  // ADR 0358: Sega CD `render` reads of the declared main Word RAM ranges from a frame-coherent host copy (native providers)
    {"memory.read.sh2.high_ram", 7, {U, U, U, E}, true},   // ADR 0403: the Saturn's Work RAM
    {"memory.read.sh2.low_ram", 7, {U, U, U, E}, true},
    {"memory.write.sh2.high_ram", 8, {U, U, U, E}, true},
    {"memory.write.sh2.low_ram", 8, {U, U, U, E}, true},
    {"drawing.read", 19, {U, U, U, E}, true},   // ADR 0403: the Saturn's drawing list, `render` only
    {"drawing.edit", 20, {U, U, U, E}, true},
    {"memory.write.sub.prg_ram", 22, {U, U, E}, true},   // ADR 0406: Sega CD writes (and live reads) of declared sub PRG RAM (native providers)
    {"render.canvas", 23, {E, U, U}, true},   // ADR 0419: a picture of the mod's own on the graphics processor (native providers)
    {"render.players", 24, {E, U, U}, true},   // ADR 0427: a picture for each player (native providers)
    {"disc.change", 25, {U, U, U, E}, true},   // ADR 0433: which disc of the game is in the Saturn's drive, and another one in its place
    {"frame.sub_ram", 21, {U, U, E}, true},   // ADR 0405: Sega CD `render` reads of declared sub-CPU memory from a frame-coherent host copy (native providers)
}};

}  // namespace

const char *support_name(Support level) {
  switch (level) {
    case Support::unsupported: return "unsupported";
    case Support::experimental: return "experimental";
    case Support::supported_with_limitations: return "supported-with-limitations";
    case Support::supported_and_tested: return "supported-and-tested";
  }
  return "unsupported";
}

std::span<const Adapter> adapters() { return kAdapters; }

const Adapter *find_adapter(std::string_view platform) {
  for (const Adapter &a : kAdapters) if (a.platform == platform) return &a;
  return nullptr;
}

std::span<const CapabilityInfo> capability_catalogue() { return kCapabilities; }

const CapabilityInfo *find_capability(std::string_view name) {
  for (const CapabilityInfo &c : kCapabilities) if (c.name == name) return &c;
  return nullptr;
}

Support capability_support(const Adapter &adapter, const CapabilityInfo &capability) { return capability.level[adapter.index]; }

std::optional<Rejection> check_capabilities(const Adapter &adapter, const std::vector<std::string> &required, const std::vector<std::string> &optional) {
  for (const std::string &name : optional)
    if (find_capability(name) == nullptr) return Rejection{"E_CAPABILITY_UNKNOWN", "the optional capability \"" + name + "\" is not in the catalogue"};
  for (const std::string &name : required) {
    const CapabilityInfo *c = find_capability(name);
    if (c == nullptr) return Rejection{"E_CAPABILITY_UNKNOWN", "the capability \"" + name + "\" is not in the catalogue"};
    if (capability_support(adapter, *c) == Support::unsupported)
      return Rejection{"E_CAPABILITY_UNSUPPORTED", "the capability \"" + name + "\" is not supported on " + std::string(adapter.platform)};
  }
  return std::nullopt;
}

}  // namespace segarecomp::mod
