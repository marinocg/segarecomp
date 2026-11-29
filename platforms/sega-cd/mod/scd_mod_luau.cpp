// SEG-148-T006 (ADR 0329): the Luau provider of a Sega CD program. `segarecomp sega-cd build --mod-package` links this file, the Luau VM, the verified compiled scripts (the generated artifact) and the
// SAME scheduler a native package uses; this file only defines the `segarecomp_mod_provider` entry a native package would export. So a script reaches the machine through exactly the SegaModHost
// services a C11 provider calls: one set of capability, phase, ownership, range and budget rules.
extern "C" {   // the SDK core declares the provider entry for C: this definition must have C linkage, and so must the declaration every other include sees
#include <segarecomp_mod.h>
}
#include "segarecomp/luau_api.hpp"
#include "segarecomp/luau_phase_provider.hpp"

#include <segarecomp_mod_scd.h>

#include <cstddef>
#include <cstdio>
#include <memory>
#include <span>
#include <string>

extern "C" {
extern const unsigned char segarecomp_luau_artifact[];
extern const unsigned long segarecomp_luau_artifact_size;
extern const char segarecomp_luau_bytecode_digest[];
extern const unsigned long segarecomp_luau_memory_bytes, segarecomp_luau_budget_units;
extern const char segarecomp_scd_mod_identity[];
extern const char segarecomp_scd_mod_capabilities[];
void scd_mod_fault_current(const char *cause);   // scd_mod_scheduler.h
}

namespace {

using namespace segarecomp;

std::unique_ptr<luau::PhaseProvider> g_provider;

// SEG-145-T013: the SAME SegaModAudioApi a native provider reaches through this platform's feature table; NULL when neither audio capability is granted.
const SegaModAudioApi *audio_table(void *ctx) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  const auto *f = static_cast<const SegaCdFeatures *>(h->platform_features);
  if (f == nullptr || h->platform_features_size < offsetof(SegaCdFeatures, audio) + sizeof f->audio) return nullptr;
  return f->audio;
}
int audio_command(void *ctx, int op, const char *name) {
  const SegaModAudioApi *a = audio_table(ctx);
  if (a == nullptr) return SEGA_MOD_E_CAPABILITY;
  return op == 0 ? a->play_sfx(name) : op == 1 ? a->play_music(name) : a->stop_music();
}
int audio_event(void *ctx, const char *mapping, char name_out[33]) {
  const SegaModAudioApi *a = audio_table(ctx);
  return a == nullptr ? SEGA_MOD_E_CAPABILITY : a->read_event(mapping, name_out);
}

void fill(luau::HostServices &services) {
  services.audio_command = audio_command;
  services.audio_event = audio_event;
}

std::unique_ptr<luau::PhaseProvider> open_script() {
  const std::span<const std::uint8_t> stored(segarecomp_luau_artifact, static_cast<std::size_t>(segarecomp_luau_artifact_size));
  const luau::CompileResult loaded = luau::load_stored(segarecomp_scd_mod_identity, stored, segarecomp_luau_bytecode_digest);
  if (!loaded.ok) {
    std::fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\"}\n", loaded.rejection.code.c_str());
    return nullptr;
  }
  luau::HostConfig host;
  host.platform = "sega-cd";
  const std::string names = segarecomp_scd_mod_capabilities;
  for (std::size_t from = 0; from < names.size();) {
    std::size_t to = names.find(',', from);
    if (to == std::string::npos) to = names.size();
    host.capabilities.push_back(names.substr(from, to - from));
    from = to + 1;
  }
  luau::Limits limits = luau::policy_limits();   // a package may only lower the policy (the reader refused anything above it)
  if (segarecomp_luau_memory_bytes != 0 && segarecomp_luau_memory_bytes < limits.memory_bytes) limits.memory_bytes = segarecomp_luau_memory_bytes;
  if (segarecomp_luau_budget_units != 0 && segarecomp_luau_budget_units < limits.callback_units) limits.callback_units = segarecomp_luau_budget_units;
  std::string error;
  std::unique_ptr<luau::PhaseProvider> provider = luau::PhaseProvider::create(segarecomp_scd_mod_identity, loaded.compiled, limits, host, scd_mod_fault_current, error);
  if (provider == nullptr) std::fprintf(stderr, "MOD_REFUSED {\"class\":\"E_VM_CREATE\"}\n");
  else provider->set_service_fill(fill);
  return provider;
}

}  // namespace

extern "C" const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (g_provider == nullptr) g_provider = open_script();
  if (g_provider == nullptr) return nullptr;
  if (state_out != nullptr) *state_out = g_provider->state();
  return g_provider->provider();
}
extern "C" std::uint32_t segarecomp_scd_mod_phase_mask(void) { return g_provider != nullptr ? g_provider->phase_mask() : 0U; }
extern "C" int segarecomp_scd_mod_nondeterministic(void) { return g_provider != nullptr && g_provider->nondeterministic() ? 1 : 0; }
