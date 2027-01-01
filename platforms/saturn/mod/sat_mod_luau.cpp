// The Luau provider of a Saturn program (ADR 0403). It only defines the `segarecomp_mod_provider` a
// native package would export, so a script reaches the machine through exactly the services a C11
// provider calls: one set of rules.
extern "C" { // the SDK declares the provider's entry for C
#include <segarecomp_mod.h>
}
#include "segarecomp/luau_api.hpp"
#include "segarecomp/luau_phase_provider.hpp"

#include <segarecomp_mod_saturn.h>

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
extern const char sat_mod_identity[], sat_mod_capabilities[];
void sat_mod_fault(const char *cause); // sat_mod.h
}

namespace {

using namespace segarecomp;

std::unique_ptr<luau::PhaseProvider> provider;

int drawing(void *ctx, luau::DrawingOp op, const std::int64_t *args, const char *text,
            luau::DrawnSprite *out) {
  const auto *host = static_cast<const SegaModHost *>(ctx);
  const auto *f = static_cast<const SegaSaturnFeatures *>(host->platform_features);
  const SegaSaturnDrawingApi *d = f ? f->drawing : nullptr;
  if (!d)
    return SEGA_MOD_E_CAPABILITY;
  const auto index = args ? static_cast<std::uint32_t>(args[0]) : 0;
  switch (op) {
  case luau::DrawingOp::count:
    out->flags = d->count();
    return SEGA_MOD_OK;
  case luau::DrawingOp::get: {
    SegaSaturnSprite s;
    const int bad = d->get(index, &s);
    if (bad)
      return bad;
    for (int k = 0; k < 4; ++k)
      out->x[k] = s.x[k], out->y[k] = s.y[k];
    out->flags = s.flags, out->source = s.source, out->width = s.width, out->height = s.height;
    out->color = s.color, out->mode = s.mode, out->address = s.address;
    return SEGA_MOD_OK;
  }
  case luau::DrawingOp::hide:
    return d->hide(index);
  case luau::DrawingOp::move:
    return d->move(index, static_cast<std::int32_t>(args[1]), static_cast<std::int32_t>(args[2]));
  case luau::DrawingOp::pin:
    return d->pin(index, static_cast<std::uint32_t>(args[1]));
  case luau::DrawingOp::image:
    return d->image(index, text);
  }
  return SEGA_MOD_E_RANGE;
}

int disc(void *ctx, luau::DiscOp op, std::uint32_t number, std::uint32_t *out) {
  const auto *host = static_cast<const SegaModHost *>(ctx);
  const auto *f = static_cast<const SegaSaturnFeatures *>(host->platform_features);
  const SegaSaturnDiscApi *d = f ? f->disc : nullptr;
  if (!d)
    return SEGA_MOD_E_CAPABILITY;
  if (op == luau::DiscOp::change)
    return d->change(number);
  *out = op == luau::DiscOp::number ? d->number() : d->count();
  return SEGA_MOD_OK;
}

std::unique_ptr<luau::PhaseProvider> open_script() {
  const std::span<const std::uint8_t> stored(
      segarecomp_luau_artifact, static_cast<std::size_t>(segarecomp_luau_artifact_size));
  const luau::CompileResult loaded =
      luau::load_stored(sat_mod_identity, stored, segarecomp_luau_bytecode_digest);
  if (!loaded.ok) {
    std::fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\"}\n", loaded.rejection.code.c_str());
    return nullptr;
  }
  luau::HostConfig host;
  host.platform = "saturn";
  const std::string names = sat_mod_capabilities;
  for (std::size_t from = 0; from < names.size();) {
    std::size_t to = names.find(',', from);
    if (to == std::string::npos)
      to = names.size();
    host.capabilities.push_back(names.substr(from, to - from));
    from = to + 1;
  }
  luau::Limits limits = luau::policy_limits(); // a package may only lower the policy
  if (segarecomp_luau_memory_bytes != 0 && segarecomp_luau_memory_bytes < limits.memory_bytes)
    limits.memory_bytes = segarecomp_luau_memory_bytes;
  if (segarecomp_luau_budget_units != 0 && segarecomp_luau_budget_units < limits.callback_units)
    limits.callback_units = segarecomp_luau_budget_units;
  std::string error;
  auto made = luau::PhaseProvider::create(sat_mod_identity, loaded.compiled, limits, host,
                                          sat_mod_fault, error);
  if (!made)
    std::fprintf(stderr, "MOD_REFUSED {\"class\":\"E_VM_CREATE\"}\n");
  else
    made->set_service_fill(
        [](luau::HostServices &services) { services.drawing = drawing, services.disc = disc; });
  return made;
}

} // namespace

extern "C" const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (!provider)
    provider = open_script();
  if (!provider)
    return nullptr;
  if (state_out)
    *state_out = provider->state();
  return provider->provider();
}
extern "C" std::uint32_t sat_mod_phases(void) { return provider ? provider->phase_mask() : 0; }
