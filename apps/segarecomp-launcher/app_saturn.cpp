// ADR 0390: the Saturn side of Prepare. The disc is already identified by its data track and its recompilation map was looked for like any console's (app_catalog.cpp);
// what remains is the player's BIOS image, asked for once and then remembered for every game that needs the same one.
#include "app.hpp"
#include "app_helpers.hpp"

namespace launcher {

namespace fs = std::filesystem;

namespace {
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
}  // namespace

bool App::saturn_inputs_ready(const LibraryEntry &entry) {
  const RomView view = view_for(entry);
  if (!view.firmware.empty()) return true;
  trace("saturn=firmware_needed");
  saturn_browse_firmware(entry.id());
  return false;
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
  const std::string problem = saturn::Firmwares(library_dir_).remember(from_u8(path), maps::find(library_dir_, "saturn", entry->sha256).firmware);
  trace(std::string("saturn=firmware_") + (problem.empty() ? "accepted" : "refused"));
  if (!problem.empty()) { show_message("That BIOS image cannot be used", {problem, "Nothing was changed. Prepare the game again to choose another file."}); return; }
  request_status_refresh();
  map_looked_.insert(id);   // it was looked for a moment ago
  (void)start_build(id);
}

} // namespace launcher
