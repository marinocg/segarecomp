// SEG-137-T004/T007 (ADR 0295/0296): what a package declared -> what the VM grants, and what the live generated-native path supports. Needs libs/media; the game program does not link this file.
#include "segarecomp/luau_api.hpp"

#include <algorithm>

namespace segarecomp::luau {

Limits limits_for(const mod::Manifest &manifest) {
  Limits l = policy_limits();
  if (manifest.luau_memory_bytes != 0) l.memory_bytes = std::min(l.memory_bytes, manifest.luau_memory_bytes);
  if (manifest.luau_budget_units != 0) l.callback_units = std::min(l.callback_units, manifest.luau_budget_units);
  return l;
}

HostConfig host_config_for(const mod::Manifest &manifest) {
  HostConfig h;
  h.platform = manifest.platform;
  const mod::Adapter *adapter = mod::find_adapter(manifest.platform);
  const auto grant = [&](const std::string &name) {
    const mod::CapabilityInfo *c = mod::find_capability(name);
    if (adapter != nullptr && c != nullptr && mod::capability_support(*adapter, *c) != mod::Support::unsupported && std::find(h.capabilities.begin(), h.capabilities.end(), name) == h.capabilities.end())
      h.capabilities.push_back(name);
  };
  for (const std::string &n : manifest.capabilities) grant(n);
  for (const std::string &n : manifest.capabilities_optional) grant(n);
  return h;
}


std::vector<std::string> live_capabilities() { return {"host.log", "overlay.rgba"}; }

std::optional<mod::Rejection> live_support(const mod::Package &package) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "genesis") return mod::Rejection{"E_LIVE_PLATFORM", "Luau scripts run in the generated-native path of Genesis programs only"};
  if (mod::trust_class(m) != "luau") return mod::Rejection{"E_LIVE_TRUST", "only a Luau-only package runs here; native and data-only packages are not scripts"};
  bool has_luau = false;
  for (const mod::Payload &p : m.payloads) has_luau = has_luau || p.kind == "luau-source";
  if (!has_luau) return mod::Rejection{"E_LIVE_TRUST", "the package has no Luau source"};
  for (const mod::Payload &p : m.payloads)   // nothing the live path does not use may be silently dropped: only the scripts and the data that make the effective image
    if (p.kind != "luau-source" && p.kind != "rom-edit-set" && p.kind != "guest-code" && p.kind != "bps-image")
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the live path; remove it or use a package without it"};
  if (m.has_hooks) return mod::Rejection{"E_HOOK_CALLBACK_UNSUPPORTED", "function hook callbacks are native ABI 2 only; a Luau callback for a hook is not supported"};
  if (m.abi_native != 0) return mod::Rejection{"E_LIVE_ABI", "a native ABI 2 provider does not run here"};
  const std::vector<std::string> live = live_capabilities();
  for (const std::string &c : m.capabilities)
    if (std::find(live.begin(), live.end(), c) == live.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the live path (supported: host.log, overlay.rgba)"};
  return std::nullopt;
}

// SEG-138-T009 (ADR 0300): the headless scheduled path (`segarecomp build --luau-package` without a viewer) runs the ONE mod scheduler's phases, so it additionally grants the work-RAM and input services,
// bounded by the manifest's declared memory ranges for the exact source image. Everything else is refused at build.
std::vector<std::string> scheduled_capabilities() {
  return {"host.log", "overlay.rgba", "memory.read.m68k.work_ram", "memory.write.m68k.work_ram", "input.read", "input.intercept", "state.mod", "audio.command.send", "audio.event.read"};
}

std::optional<mod::Rejection> scheduled_support(const mod::Package &package) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "genesis") return mod::Rejection{"E_LIVE_PLATFORM", "Luau scripts run in the generated-native path of Genesis programs only"};
  if (mod::trust_class(m) != "luau") return mod::Rejection{"E_LIVE_TRUST", "only a Luau-only package runs here; native and data-only packages are not scripts"};
  bool has_luau = false;
  for (const mod::Payload &p : m.payloads) has_luau = has_luau || p.kind == "luau-source";
  if (!has_luau) return mod::Rejection{"E_LIVE_TRUST", "the package has no Luau source"};
  for (const mod::Payload &p : m.payloads)
    if (p.kind != "luau-source" && p.kind != "rom-edit-set" && p.kind != "guest-code" && p.kind != "guest-asm" && p.kind != "bps-image")
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the scheduled path; remove it or use a package without it"};
  if (m.has_hooks) return mod::Rejection{"E_HOOK_CALLBACK_UNSUPPORTED", "function hook callbacks are native ABI 2 only; a Luau callback for a hook is not supported"};
  if (m.abi_native != 0) return mod::Rejection{"E_LIVE_ABI", "a native ABI 2 provider does not run here"};
  if (auto r = mod::check_audio_interface(m)) return r;
  const std::vector<std::string> live = scheduled_capabilities();
  for (const std::string &c : m.capabilities)
    if (std::find(live.begin(), live.end(), c) == live.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the scheduled path (supported: host.log, overlay.rgba, memory.read/write.m68k.work_ram, input.read, input.intercept, state.mod, audio.command.send, audio.event.read)"};
  return std::nullopt;
}

namespace {
// The scheduled grant set: what the package declared and the platform supports, restricted to what this execution path serves. An audio capability without a servable mapping is not granted (a REQUIRED one was
// already refused by check_audio_interface), so the artifact, the build status, the VM bindings, the native capability bits, the scheduler grant and MOD_LOADED all come from this one list (ADR 0323).
HostConfig restricted_config(const mod::Manifest &manifest, const std::vector<std::string> &served) {
  HostConfig h = host_config_for(manifest);
  h.capabilities.erase(std::remove_if(h.capabilities.begin(), h.capabilities.end(),
                                      [&](const std::string &c) { return std::find(served.begin(), served.end(), c) == served.end() || !mod::audio_capability_servable(manifest, c); }),
                       h.capabilities.end());
  return h;
}
}  // namespace

std::vector<std::string> native_scheduled_capabilities();

std::optional<mod::Rejection> native_scheduled_support(const mod::Package &package) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "genesis") return mod::Rejection{"E_LIVE_PLATFORM", "native providers run in the generated-native path of Genesis programs only"};
  if (mod::trust_class(m) != "native") return mod::Rejection{"E_LIVE_TRUST", "only a native ABI 2 package runs here; Luau-only and data-only packages use their own paths"};
  if (m.abi_native != 2) return mod::Rejection{"E_LIVE_ABI", "only the native ABI 2 provider is linked into a built program"};
  bool has_native = false;
  for (const mod::Payload &p : m.payloads) has_native = has_native || p.kind == "native-c11";
  if (!has_native) return mod::Rejection{"E_LIVE_TRUST", "the package has no native-c11 source"};
  for (const mod::Payload &p : m.payloads)   // nothing the program does not use may be silently dropped: the native units, the data that make the effective image and (SEG-153-T085, ADR 0355) the data assets the provider reads
    if (p.kind != "native-c11" && p.kind != "rom-edit-set" && p.kind != "guest-code" && p.kind != "guest-asm" && p.kind != "bps-image" && !(p.kind == "asset" && p.asset_class == "data"))
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the scheduled path; remove it or use a package without it"};
  if (auto r = mod::check_audio_interface(m)) return r;
  const std::vector<std::string> live = native_scheduled_capabilities();
  for (const std::string &c : m.capabilities)
    if (std::find(live.begin(), live.end(), c) == live.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the scheduled path (supported: host.log, overlay.rgba, scenery.words, frame.work_ram, memory.read/write.m68k.work_ram, memory.read.m68k.rom, input.read, input.intercept, state.mod, hook.function, audio.command.send, audio.event.read, output.rumble, render.canvas)"};
  if (m.has_hooks && std::find(m.capabilities.begin(), m.capabilities.end(), "hook.function") == m.capabilities.end())
    return mod::Rejection{"E_LIVE_CAPABILITY", "a package with function hooks must require hook.function"};
  return std::nullopt;
}

// SEG-138-T012 (ADR 0308): a native provider additionally gets `hook.function` (statically resolved function hooks, ADR 0298); a Luau package never does.
std::vector<std::string> native_scheduled_capabilities() {
  std::vector<std::string> caps = scheduled_capabilities();
  caps.push_back("hook.function");
  caps.push_back("frame.work_ram");   // W04 gap B: the render-phase copy of end-of-frame work RAM; it is what binds a game-art virtual-sprite set to its frame epoch (mod_capture.cpp)
  caps.push_back("scenery.words");   // SEG-140-T011: authored offscreen scenery through the typed render feature
  caps.push_back("memory.read.m68k.rom");   // SEG-152-T018 (ADR 0321): declared effective-image ranges, render phase only
  caps.push_back("render.canvas");   // ADR 0419: a picture of the mod's own, recorded in the render phase and drawn by the viewer
  caps.push_back("render.players");   // ADR 0427
  caps.push_back("output.rumble");   // SEG-153-T085 (ADR 0355): presentation-only gamepad rumble requests
  caps.push_back("frame.vdp");   // SEG-152-T003 (ADR 0320): REQUIRED-only; selects the exact-frame render callback at the producer seam (the package layer refuses an optional declaration)
  return caps;
}

HostConfig native_scheduled_host_config(const mod::Manifest &manifest) { return restricted_config(manifest, native_scheduled_capabilities()); }

HostConfig scheduled_host_config(const mod::Manifest &manifest) { return restricted_config(manifest, scheduled_capabilities()); }

namespace {
const std::vector<std::string> kSmsScheduled = {"host.log",        "overlay.rgba",   "present.transform", "frame.work_ram", "frame.sms" "_vdp", "memory.read.z80.work_ram", "memory.read.z80.cart_ram",
                                                "memory.write.z80.work_ram", "input.read", "input.intercept", "state.mod", "audio.command.send", "audio.event.read",
                                                "scenery.words", "memory.read.z80.rom"};   // SEG-147-T013 (ADR 0356, 0357): native only (the catalogue has no Luau binding; a Luau package declaring them is inconsistent)
}

std::optional<mod::Rejection> sms_scheduled_support(const mod::Package &package, bool native) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "master-system") return mod::Rejection{"E_LIVE_PLATFORM", "this route builds Master System programs"};
  if (mod::trust_class(m) != (native ? "native" : "luau")) return mod::Rejection{"E_LIVE_TRUST", native ? "only a native ABI 2 package runs here" : "only a Luau-only package runs here"};
  if (native && m.abi_native != 2) return mod::Rejection{"E_LIVE_ABI", "only the native ABI 2 provider is linked into a built program"};
  if (!native && m.abi_native != 0) return mod::Rejection{"E_LIVE_ABI", "a native ABI 2 provider does not run here"};
  const std::string source = native ? "native-c11" : "luau-source";
  bool has_source = false;
  for (const mod::Payload &p : m.payloads) has_source = has_source || p.kind == source;
  if (!has_source) return mod::Rejection{"E_LIVE_TRUST", "the package has no " + source};
  for (const mod::Payload &p : m.payloads)   // nothing the program does not use may be silently dropped: the scripts or units and the data that make the effective image
    if (p.kind != source && p.kind != "rom-edit-set" && p.kind != "guest-code" && p.kind != "guest-asm" && p.kind != "bps-image")
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the scheduled path; remove it or use a package without it"};
  if (m.has_hooks) return mod::Rejection{"E_HOOK_CPU_UNSUPPORTED", "function hooks have no Z80 implementation"};
  if (auto r = mod::check_audio_interface(m)) return r;
  for (const std::string &c : m.capabilities)
    if (std::find(kSmsScheduled.begin(), kSmsScheduled.end(), c) == kSmsScheduled.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the Master System scheduled path"};
  return std::nullopt;
}

HostConfig sms_scheduled_host_config(const mod::Manifest &manifest) { return restricted_config(manifest, kSmsScheduled); }

namespace {
// ADR 0329: what the Sega CD scheduled path serves.
const std::vector<std::string> kScdScheduled = {"host.log", "frame.work_ram", "memory.read.main.work_ram", "memory.read.main.word_ram", "memory.read.sub.prg_ram", "memory.read.gate.comm",
                                                "memory.write.main.work_ram", "input.read", "input.intercept", "state.mod", "audio.command.send",
                                                "audio.event.read"};
// SEG-148-T015: a NATIVE Sega CD provider also draws through the shared Genesis VDP presentation adapter (the Sega CD video is the Genesis VDP). frame.vdp stays required-only (the package layer refuses an
// optional declaration). A Luau script has no Sega CD presentation binding yet: these stay refused for it. frame.word_ram (ADR 0358): the render-phase Word RAM copy, native providers only as well.
const std::vector<std::string> kScdNativePresentation = {"overlay.rgba", "scenery.words", "frame.vdp", "frame.word_ram", "frame.sub_ram", "output.rumble", "memory.write.sub.prg_ram"};
std::vector<std::string> scd_served(const mod::Manifest &m) {
  std::vector<std::string> served = kScdScheduled;
  if (std::any_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &p) { return p.kind == "native-c11"; })) served.insert(served.end(), kScdNativePresentation.begin(), kScdNativePresentation.end());
  return served;
}
}

std::vector<std::string> scd_native_scheduled_capabilities() {
  std::vector<std::string> served = kScdScheduled;
  served.insert(served.end(), kScdNativePresentation.begin(), kScdNativePresentation.end());
  return served;
}

std::optional<mod::Rejection> scd_scheduled_support(const mod::Package &package) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "sega-cd") return mod::Rejection{"E_LIVE_PLATFORM", "this route builds Sega CD programs"};
  bool native = false, script = false;
  for (const mod::Payload &p : m.payloads) {
    native = native || p.kind == "native-c11";
    script = script || p.kind == "luau-source";
    if (p.kind != "native-c11" && p.kind != "luau-source" && !mod::is_disc_kind(p.kind) && p.kind != "guest-asm")   // nothing the program does not use may be silently dropped
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the Sega CD scheduled path; remove it or use a package without it"};
  }
  if (native == script) return mod::Rejection{"E_LIVE_TRUST", "a Sega CD runtime mod carries either Luau scripts or a native ABI 2 provider"};
  if (native && m.abi_native != 2) return mod::Rejection{"E_LIVE_ABI", "only the native ABI 2 provider is linked into a built program"};
  if (!native && m.abi_native != 0) return mod::Rejection{"E_LIVE_ABI", "a native ABI 2 provider does not run here"};
  if (m.has_hooks) return mod::Rejection{"E_HOOK_CPU_UNSUPPORTED", "function hooks have no Sega CD implementation"};
  if (auto r = mod::check_audio_interface(m)) return r;
  const std::vector<std::string> served = scd_served(m);
  for (const std::string &c : m.capabilities)
    if (std::find(served.begin(), served.end(), c) == served.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the Sega CD scheduled path"};
  for (const std::string &c : restricted_config(m, served).capabilities)   // a memory capability alone never authorizes an offset
    for (const auto &[prefix, write] : {std::pair<std::string_view, bool>{"memory.read.", false}, std::pair<std::string_view, bool>{"memory.write.", true}}) {
      if (c.rfind(prefix, 0) != 0) continue;
      const std::string space = c.substr(prefix.size());
      if (std::none_of(m.memory.begin(), m.memory.end(), [&](const mod::MemoryRange &r) { return r.space == space && (write ? r.access != "read" : r.access != "write"); }))
        return mod::Rejection{"E_RANGE_DECLARATION", "the package declares a memory capability but no memory range with that access: " + c};
    }
  // SEG-148-T015 (ADR 0358): frame.word_ram copies the declared main.word_ram read ranges at every onset: at least one, at most 65536 bytes in all (the scheduler refuses the same at attach)
  const std::vector<std::string> granted = restricted_config(m, served).capabilities;
  if (std::find(granted.begin(), granted.end(), "frame.word_ram") != granted.end()) {
    std::uint64_t total = 0;
    for (const mod::MemoryRange &r : m.memory)
      if (r.space == "main.word_ram" && r.access != "write") total += r.length;
    if (total == 0U || total > 65536U) return mod::Rejection{"E_WORD_RAM_SNAPSHOT_RANGE", "frame.word_ram needs main.word_ram read ranges of 1 to 65536 bytes in all (declared " + std::to_string(total) + ")"};
  }
  if (std::find(granted.begin(), granted.end(), "frame.sub_ram") != granted.end()) {   // ADR 0405: the same rule for the sub-CPU memory copy
    std::uint64_t total = 0;
    for (const mod::MemoryRange &r : m.memory)
      if ((r.space == "sub.prg_ram" || r.space == "sub.word_ram") && r.access != "write") total += r.length;
    if (total == 0U || total > 393216U) return mod::Rejection{"E_SUB_RAM_SNAPSHOT_RANGE", "frame.sub_ram needs sub.prg_ram or sub.word_ram read ranges of 1 to 393216 bytes in all (declared " + std::to_string(total) + ")"};
  }
  return std::nullopt;
}

HostConfig scd_scheduled_host_config(const mod::Manifest &manifest) { return restricted_config(manifest, scd_served(manifest)); }

namespace {
// ADR 0403: what the Saturn scheduled path serves, to a script and to a native provider alike.
const std::vector<std::string> kSaturnScheduled = {"host.log", "memory.read.sh2.high_ram", "memory.read.sh2.low_ram", "memory.write.sh2.high_ram", "memory.write.sh2.low_ram",
                                                   "input.read", "input.intercept", "state.mod", "drawing.read", "drawing.edit", "disc.change"};
}

std::optional<mod::Rejection> saturn_scheduled_support(const mod::Package &package) {
  const mod::Manifest &m = package.manifest;
  if (m.platform != "saturn") return mod::Rejection{"E_LIVE_PLATFORM", "this route builds Saturn programs"};
  bool native = false, script = false, edits = false;
  for (const mod::Payload &p : m.payloads) {
    native = native || p.kind == "native-c11";
    script = script || p.kind == "luau-source";
    if (p.kind == "disc-extent-edit") {   // ADR 0435: applied by the build, before the program exists
      edits = true;
      if (!p.code_cpu.empty()) return mod::Rejection{"E_LIVE_PAYLOAD", "the edit " + p.path + " names a processor; a Saturn disc edit has no code_cpu (the build compiles the edited file)"};
      if (p.iso_file.empty()) return mod::Rejection{"E_DISC_ISO_FILE", "the edit " + p.path + " does not name the file of the disc it changes"};
      continue;
    }
    if (p.kind != "native-c11" && p.kind != "luau-source" && !(p.kind == "asset" && p.asset_class == "image"))   // nothing the program does not use may be silently dropped
      return mod::Rejection{"E_LIVE_PAYLOAD", "the payload " + p.path + " (" + p.kind + ") is not used by the Saturn scheduled path; remove it or use a package without it"};
  }
  if (edits && !native && !script) {
    if (m.abi_native != 0 || m.has_hooks || !m.capabilities.empty() || !m.capabilities_optional.empty() || !m.memory.empty() || std::any_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &p) { return p.kind == "asset"; }))
      return mod::Rejection{"E_LIVE_PAYLOAD", "a Saturn mod without a script only edits the disc; it declares no capability, memory range, hook or image"};
    return std::nullopt;
  }
  if (native == script) return mod::Rejection{"E_LIVE_TRUST", "a Saturn mod carries either Luau scripts or a native ABI 2 provider"};
  if (native && m.abi_native != 2) return mod::Rejection{"E_LIVE_ABI", "only the native ABI 2 provider is linked into a built program"};
  if (!native && m.abi_native != 0) return mod::Rejection{"E_LIVE_ABI", "a native ABI 2 provider does not run here"};
  if (m.has_hooks) return mod::Rejection{"E_HOOK_CPU_UNSUPPORTED", "function hooks have no SH-2 implementation"};
  for (const std::string &c : m.capabilities)
    if (std::find(kSaturnScheduled.begin(), kSaturnScheduled.end(), c) == kSaturnScheduled.end())
      return mod::Rejection{"E_LIVE_CAPABILITY", "the capability " + c + " is not supported by the Saturn scheduled path"};
  const std::vector<std::string> granted = restricted_config(m, kSaturnScheduled).capabilities;
  const auto has = [&](std::string_view name) { return std::find(granted.begin(), granted.end(), name) != granted.end(); };
  if (has("drawing.edit") && !has("drawing.read")) return mod::Rejection{"E_LIVE_CAPABILITY", "drawing.edit needs drawing.read"};
  if (native && !has("state.mod") && (has("input.intercept") || has("memory.write.sh2.high_ram") || has("memory.write.sh2.low_ram")))   // native-sdk-abi-2.md section 4: loading a state would leave its statics behind
    return mod::Rejection{"E_STATE_UNAVAILABLE", "a native mod that changes memory or the controls must declare state.mod"};
  for (const std::string &c : granted)   // a memory capability alone never authorizes an offset
    for (const auto &[prefix, write] : {std::pair<std::string_view, bool>{"memory.read.", false}, std::pair<std::string_view, bool>{"memory.write.", true}}) {
      if (c.rfind(prefix, 0) != 0) continue;
      const std::string space = c.substr(prefix.size());
      if (std::none_of(m.memory.begin(), m.memory.end(), [&](const mod::MemoryRange &r) { return r.space == space && (write ? r.access != "read" : r.access != "write"); }))
        return mod::Rejection{"E_RANGE_DECLARATION", "the package declares a memory capability but no memory range with that access: " + c};
    }
  return std::nullopt;
}

HostConfig saturn_scheduled_host_config(const mod::Manifest &manifest) { return restricted_config(manifest, kSaturnScheduled); }

HostConfig live_host_config(const mod::Manifest &manifest) {
  HostConfig h = host_config_for(manifest);
  const std::vector<std::string> live = live_capabilities();
  h.capabilities.erase(std::remove_if(h.capabilities.begin(), h.capabilities.end(), [&](const std::string &c) { return std::find(live.begin(), live.end(), c) == live.end(); }), h.capabilities.end());
  return h;
}

}  // namespace segarecomp::luau
