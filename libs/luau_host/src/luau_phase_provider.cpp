// SEG-138-T001/T002 (ADR 0297): the Luau adapter of the mod phase scheduler. See luau_phase_provider.hpp.
#include "segarecomp/luau_phase_provider.hpp"

#include "segarecomp/mod.hpp"

#include <segarecomp_mod_genesis.h>

#include <cstddef>
#include <cstring>

namespace segarecomp::luau {

struct PhaseProvider::Impl {
  std::unique_ptr<Vm> vm;
  SegaModProvider table{};
  std::uint32_t mask = 0;
  std::uint64_t caps[2] = {0, 0};
  std::vector<OverlayOp> overlay;
  std::vector<OverlayLayerDecl> layers;   // SEG-140-T004 layers and the scene claim of the last successful `render` (the viewer presents them through the existing compatibility seam)
  std::string scene;
  SpriteSubmission sprites;   // SEG-140-T008: the virtual-sprite submission of the last successful `render`
  FaultSink sink = nullptr;
  PhaseProvider::ServiceFill fill = nullptr;
};

namespace {

struct Mapping {
  std::uint32_t phase;
  const char *callback;
  std::uint32_t index;   // deterministic callback index (seeds math.random; 0 and 1 are the historical reset/render)
};
constexpr Mapping kPhases[] = {
    {SEGA_MOD_PHASE_RESET, "reset", 0},         {SEGA_MOD_PHASE_FRAME_BEGIN, "frame_begin", 4}, {SEGA_MOD_PHASE_INPUT, "input", 5},
    {SEGA_MOD_PHASE_POST_INPUT, "post_input", 6}, {SEGA_MOD_PHASE_FRAME_END, "frame_end", 7},     {SEGA_MOD_PHASE_RENDER, "render", 1},
};

int svc_read(void *ctx, std::uint32_t space, std::uint32_t offset, std::uint32_t width, std::uint32_t *value) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  return h->read != nullptr ? h->read(space, offset, width, value) : SEGA_MOD_E_CAPABILITY;
}
int svc_write(void *ctx, std::uint32_t space, std::uint32_t offset, std::uint32_t width, std::uint32_t value) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  return h->write != nullptr ? h->write(space, offset, width, value) : SEGA_MOD_E_CAPABILITY;
}
int svc_input_get(void *ctx, std::uint32_t port, std::uint32_t *buttons) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  return h->input_get != nullptr ? h->input_get(port, buttons) : SEGA_MOD_E_CAPABILITY;
}
int svc_input_set(void *ctx, std::uint32_t port, std::uint32_t buttons) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  return h->input_set != nullptr ? h->input_set(port, buttons) : SEGA_MOD_E_CAPABILITY;
}

// SEG-145-T008: the same SegaModAudioApi a native provider reaches through the Genesis feature table; NULL when neither audio capability is granted (capability status, as the VM's own absent binding).
const SegaModAudioApi *audio_of(void *ctx) {
  const auto *h = static_cast<const SegaModHost *>(ctx);
  if (h->platform != SEGA_MOD_PLATFORM_GENESIS) return nullptr;   // the Master System and Sega CD adapters replace these two services with their own feature table (SEG-145-T013)
  const auto *f = static_cast<const SegaGenesisFeatures *>(h->platform_features);
  if (f == nullptr || h->platform_features_size < offsetof(SegaGenesisFeatures, audio) + sizeof f->audio) return nullptr;
  return f->audio;
}
int svc_audio_command(void *ctx, int op, const char *name) {
  const SegaModAudioApi *a = audio_of(ctx);
  if (a == nullptr) return SEGA_MOD_E_CAPABILITY;
  return op == 0 ? a->play_sfx(name) : op == 1 ? a->play_music(name) : a->stop_music();
}
int svc_audio_event(void *ctx, const char *mapping, char name_out[33]) {
  static_assert(SEGA_MOD_AUDIO_NAME_BYTES == 33U);
  const SegaModAudioApi *a = audio_of(ctx);
  return a == nullptr ? SEGA_MOD_E_CAPABILITY : a->read_event(mapping, name_out);
}

void phase_entry(void *state, const SegaModHost *host) {
  auto *impl = static_cast<PhaseProvider::Impl *>(state);
  const Mapping *map = nullptr;
  for (const Mapping &m : kPhases)
    if (m.phase == host->phase) map = &m;
  if (map == nullptr || impl->vm == nullptr) return;
  HostServices services;
  services.ctx = const_cast<SegaModHost *>(host);
  services.read = svc_read;
  services.write = svc_write;
  services.input_get = svc_input_get;
  services.input_set = svc_input_set;
  services.audio_command = svc_audio_command;
  services.audio_event = svc_audio_event;
  if (impl->fill != nullptr) impl->fill(services);
  FrameInput in;
  in.number = host->frame;
  in.services = &services;
  Output out;
  if (host->phase == SEGA_MOD_PHASE_RENDER) { impl->overlay.clear(); impl->layers.clear(); impl->scene.clear(); impl->sprites = SpriteSubmission{}; }
  const CallResult r = impl->vm->run_callback(map->callback, in, map->index, out);
  if (!r.ok) {
    if (impl->sink != nullptr) impl->sink(fault_name(r.fault));
    return;
  }
  for (const std::string &line : out.log)
    if (host->log != nullptr) host->log(line.data(), static_cast<std::uint32_t>(line.size()));
  if (host->phase == SEGA_MOD_PHASE_RENDER) {
    impl->overlay = std::move(out.overlay);
    impl->layers = std::move(out.layers);
    impl->scene = std::move(out.scene);
    impl->sprites = std::move(out.sprites);
  }
}

// SEG-138-T006 (ADR 0299): the mod-state entries of the provider table. The state is the VM's one canonical serialized value (`save()` / `load(value)`); both entries return 0 on success.
// A failing save or load is a `state` fault of the VM (it stays disabled); the scheduler turns a refused restore into E_STATE_MOD_REJECTED and leaves the guest untouched.
int state_save(void *state, std::uint8_t *out, std::uint32_t cap, std::uint32_t *len) {
  auto *impl = static_cast<PhaseProvider::Impl *>(state);
  if (impl->vm == nullptr || out == nullptr || len == nullptr) return 1;
  const StateResult r = impl->vm->save_state();
  if (!r.ok || r.blob.size() > cap) return 1;
  if (!r.blob.empty()) std::memcpy(out, r.blob.data(), r.blob.size());
  *len = static_cast<std::uint32_t>(r.blob.size());
  return 0;
}
int state_load(void *state, const std::uint8_t *in, std::uint32_t len) {
  auto *impl = static_cast<PhaseProvider::Impl *>(state);
  if (impl->vm == nullptr || (in == nullptr && len != 0)) return 1;
  return impl->vm->load_state(std::span<const std::uint8_t>(in, len)).ok ? 0 : 1;
}

}  // namespace

PhaseProvider::PhaseProvider(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PhaseProvider::~PhaseProvider() = default;

std::unique_ptr<PhaseProvider> PhaseProvider::create(std::string_view identity, const CompiledMod &compiled, const Limits &limits, const HostConfig &host, FaultSink sink, std::string &error) {
  auto impl = std::make_unique<Impl>();
  impl->sink = sink;
  impl->vm = Vm::create(identity, limits, host);
  if (!impl->vm) {
    error = "E_VM_CREATE";
    return nullptr;
  }
  const CallResult loaded = impl->vm->load(compiled);
  if (!loaded.ok) {
    error = std::string("E_MOD_FAULT cause=") + fault_name(loaded.fault) + " callback=load: " + loaded.message;
    return nullptr;
  }
  for (const Mapping &m : kPhases)
    if (impl->vm->defines(m.callback)) impl->mask |= 1U << m.phase;
  // Looking a callback up interns its name, which can hit the memory quota. A provider made after that would register no phase, so it would never be called and nothing would report the fault.
  if (impl->vm->fault() != Fault::none) {
    error = std::string("E_MOD_FAULT cause=") + fault_name(impl->vm->fault()) + " callback=load: the mod faulted while its callbacks were looked up";
    return nullptr;
  }
  for (const std::string &name : host.capabilities)
    if (const mod::CapabilityInfo *info = mod::find_capability(name)) impl->caps[info->id / 64U] |= std::uint64_t{1} << (info->id % 64U);
  impl->table.size = sizeof(SegaModProvider);
  impl->table.abi_major = SEGA_MOD_ABI_MAJOR;
  impl->table.required_minor = 0;
  impl->table.platform = host.platform == "master-system" ? SEGA_MOD_PLATFORM_MASTER_SYSTEM : host.platform == "sega-cd" ? SEGA_MOD_PLATFORM_SEGA_CD : host.platform == "saturn" ? SEGA_MOD_PLATFORM_SATURN : SEGA_MOD_PLATFORM_GENESIS;
  impl->table.name = "luau";
  impl->table.implementation_version = 1;
  impl->table.phase = phase_entry;
  impl->table.save_state = state_save;
  impl->table.load_state = state_load;
  return std::unique_ptr<PhaseProvider>(new PhaseProvider(std::move(impl)));
}

void PhaseProvider::set_service_fill(ServiceFill fill) { impl_->fill = fill; }
const SegaModProvider *PhaseProvider::provider() const { return &impl_->table; }
void *PhaseProvider::state() { return impl_.get(); }
std::uint32_t PhaseProvider::phase_mask() const { return impl_->mask; }
void PhaseProvider::capabilities(std::uint64_t out[2]) const {
  out[0] = impl_->caps[0];
  out[1] = impl_->caps[1];
}
const std::vector<OverlayOp> &PhaseProvider::overlay() const { return impl_->overlay; }
const std::vector<OverlayLayerDecl> &PhaseProvider::layers() const { return impl_->layers; }
const std::string &PhaseProvider::scene() const { return impl_->scene; }
const SpriteSubmission &PhaseProvider::sprites() const { return impl_->sprites; }
bool PhaseProvider::nondeterministic() const { return impl_->vm != nullptr && impl_->vm->nondeterministic(); }
Fault PhaseProvider::fault() const { return impl_->vm != nullptr ? impl_->vm->fault() : Fault::none; }

}  // namespace segarecomp::luau
