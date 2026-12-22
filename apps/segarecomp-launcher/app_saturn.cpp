// ADR 0382: the Saturn side of Prepare. The disc is already identified by its data track; what remains is its recompilation map, found without asking, and the
// player's BIOS image, asked for once and then remembered for every game that needs the same one.
#include "app.hpp"
#include "app_helpers.hpp"

namespace launcher {

namespace fs = std::filesystem;

namespace {
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
}  // namespace

bool App::saturn_inputs_ready(const LibraryEntry &entry) {
  if (saturn_map_job_.valid()) { toast("Looking for a game's recompilation map; try again in a moment."); return false; }
  const saturn::Store store(library_dir_);
  const saturn::Map map = store.map_for(entry.sha256);
  if (std::exchange(saturn_checked_, {}) != entry.id()) {   // once for every build: a map may have been corrected since it was installed
    saturn_map_id_ = entry.id();
    saturn_progress_.received = 0;
    saturn_progress_.cancel = false;
    saturn_map_job_ = std::async(std::launch::async, [library = library_dir_, disc = entry.sha256, file = usable_rom_path(entry), transport = catalog_transport(), progress = &saturn_progress_] {
      return saturn::ensure_map(library, disc, file, transport, *progress);
    });
    toast(map.found() ? "Checking for a newer recompilation map..." : "Looking for this disc's recompilation map...");
    trace("saturn=map_lookup");
    return false;
  }
  if (store.firmware(map.firmware).empty()) {
    trace("saturn=firmware_needed");
    saturn_browse_firmware(entry.id());
    return false;
  }
  return true;
}

void App::saturn_poll() {
  if (!saturn_map_job_.valid() || saturn_map_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  const std::string problem = saturn_map_job_.get(), id = std::exchange(saturn_map_id_, {});
  trace(std::string("saturn=map_") + (problem.empty() ? "installed" : "missing"));
  if (!problem.empty()) {
    show_message("This disc cannot be prepared yet", {problem, "A recompilation map (a .map.json file) placed beside the disc is used automatically."});
    return;
  }
  request_status_refresh();
  saturn_checked_ = id;
  if (!build_running()) (void)start_build(id);   // the player asked for it: go on to the BIOS question or the build
}

void App::saturn_browse_firmware(const std::string &id) {
  toast("Choose your Saturn BIOS image. It is asked for once.");
  if (use_builtin_picker()) { open_picker("saturn_firmware", id); return; }
  static const SDL_DialogFileFilter filters[] = {{"BIOS images", "bin;rom"}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "saturn_firmware", id}, window_, filters, 2, nullptr, false);
}

void App::saturn_firmware_chosen(const std::string &id, const std::string &path) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  saturn::Store store(library_dir_);
  const std::string problem = store.remember_firmware(from_u8(path), store.map_for(entry->sha256).firmware);
  trace(std::string("saturn=firmware_") + (problem.empty() ? "accepted" : "refused"));
  if (!problem.empty()) { show_message("That BIOS image cannot be used", {problem, "Nothing was changed. Prepare the game again to choose another file."}); return; }
  request_status_refresh();
  saturn_checked_ = id;
  (void)start_build(id);
}

} // namespace launcher
