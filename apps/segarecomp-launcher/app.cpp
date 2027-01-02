#include "app.hpp"

#include <sstream>

#include "cover_download.hpp"
#include "covers.hpp"
#include "pixel_assets.hpp"
#include "rom_zip.hpp"

#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"
#include "imgui_impl_sdlrenderer3.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

namespace launcher {

namespace {

std::string u8s(const fs::path &path) {
  const auto text = path.u8string();
  return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }


// ADR 0413: a game that is ready while the official catalog has a newer map for it.
bool map_update(const LibraryEntry &entry, const StatusInfo &info) {
  if (info.status != GameStatus::ready) return false;
  const auto game = maps::watch(entry);
  return game && !maps::official_update(library_root(), *game).empty();
}

std::map<std::string, StatusInfo> compute_statuses(std::vector<LibraryEntry> entries, Layout layout, bool sms_optimized) {
  std::map<std::string, StatusInfo> out;
  for (auto &e : entries) {
    StatusInfo info;
    // SEG-122-T009: once per session per game, off the main thread, and before anything derives the build identity from this copy, so one refresh gives the correct status.
    if (e.platform_id == "genesis" && !e.mapper_explicit && !e.cartridge_examined) {
      info.cartridge = check_entry_cartridge(e);
      info.cartridge_generation = e.cartridge_generation;
      if (info.cartridge.verified) apply_cartridge_finding(e, info.cartridge.finding);
    }
    if (e.platform_id == "sega-cd") {  // SEG-078-T002: no cache entry and no build; the cheap checks of sega_cd.hpp decide
      info.sega_cd = true;
      info.variant = e.selected_variant;   // SEG-148-T016: the SELECTED variant decides; a mod without a usable program is never ready because the original game is
      info.scd = scd_variant_status(e, info.variant, library_root());
      info.key = "scd-" + e.sha256.substr(0, 16);
      info.entry = scd_variant_dir(library_root(), e, info.variant) / "build";   // the build folder (log, status, program), like a native game's entry_dir
      info.rom_missing = info.scd.state == scd::State::inputs_not_configured;
      std::error_code scd_ec;
      info.has_failed_dir = fs::is_directory(info.entry.parent_path() / "build.failed", scd_ec);
      info.status = info.scd.state == scd::State::ready ? GameStatus::ready
                    : (info.scd.state == scd::State::inputs_not_configured || info.scd.state == scd::State::no_program) ? GameStatus::not_built : GameStatus::stale;
      // A build removed on purpose by Storage cleanup (archive): the library keeps the game, a new build restores it. Never a save: user data is not part of a build.
      if (e.archived && info.scd.refusal == scd::Refusal::program_file_missing) info.status = GameStatus::metadata_only;
      if (!info.variant.empty() && info.has_failed_dir && (info.scd.state == scd::State::no_program || info.scd.state == scd::State::stale) && info.status != GameStatus::metadata_only) info.status = GameStatus::failed;
      info.vanilla_ready = info.variant.empty() ? info.scd.state == scd::State::ready : scd::quick_status(e.sega_cd).state == scd::State::ready;
      for (const auto &p : e.patches) info.patches.push_back({p.identity, (p.identity == info.variant ? info.scd : scd_variant_status(e, p.identity, library_root())).state == scd::State::ready});
      info.map_update = map_update(e, info);
      out[e.id()] = info;
      continue;
    }
    RomView view = view_from_entry(e);
    view.sms_optimized_available = sms_optimized;
    std::error_code ec;
    info.rom_missing = true;
    for (const auto &p : e.rom_paths)
      if (fs::is_regular_file(from_u8(p), ec)) { info.rom_missing = false; break; }
    info.compat_known = fs::is_regular_file(layout.runtime / "compat" / (e.sha256 + ".json"), ec);
    info.entry = entry_dir(view, layout);
    info.key = u8s(info.entry.filename());
    info.bios_missing = e.platform_id == "saturn" && !view.automatic_map && !view.firmware_sha256.empty() && view.firmware.empty();
    info.variant = view.variant_id();
    if (e.platform_id == "genesis" || e.platform_id == "master-system" || e.platform_id == "saturn" || e.platform_id == "32x" || e.platform_id == "dreamcast") {  // SEG-122: every variant's build state, whichever is selected (SEG-147-T016: Master System mods too)
      info.vanilla_ready = entry_ready_for(entry_dir(view_for_variant(e, std::string()), layout), view_for_variant(e, std::string()), layout);
      for (const auto &p : e.patches) {
        const RomView pv = view_for_variant(e, p.identity);
        info.patches.push_back({p.identity, entry_ready_for(entry_dir(pv, layout), pv, layout)});
      }
    }
    info.has_failed_dir = fs::is_directory(info.entry.parent_path() / (info.key + ".failed"), ec);
    for (const auto &b : e.builds)
      if (b.key == info.key) { info.build = b; info.build_known = true; }
    const bool mapper_needed = e.platform_id == "master-system" && e.mapper.empty() && e.mapper_manifest_sha256.empty();
    if (!mapper_needed && entry_ready_for(info.entry, view, layout)) {
      info.status = GameStatus::ready;
      info.policy = read_policy_report(info.entry);
      info.audio = read_audio_report(info.entry);
      info.observed_region = read_observed_region(info.entry);
      if (!info.build_known) {
        info.adopt = true;
        SDL_PathInfo path_info;
        if (SDL_GetPathInfo(u8s(info.entry / "status.json").c_str(), &path_info)) info.file_time = static_cast<long long>(path_info.modify_time / 1000000000LL);
      }
    } else if (e.archived) {
      info.status = GameStatus::metadata_only;
    } else if (info.has_failed_dir && !mapper_needed) {
      info.status = GameStatus::failed;
    } else if (std::any_of(e.builds.begin(), e.builds.end(), [&](const BuildRecord &b) { return b.variant == view.variant_id(); }) || (!view.patched() && !view.luau_mod() && !e.current_build_key.empty())) {
      info.status = GameStatus::stale;   // SEG-122: only a build of THIS variant makes it stale; a Patched variant that was never built is simply not built
    } else {
      info.status = GameStatus::not_built;
    }
    // SEG-069-T005: no ready build of the CURRENT identity. An executable an earlier release built may still be playable; this is a separate,
    // fail-closed question (older_build.hpp) and never relaxes the exact identity check above.
    if (!mapper_needed && !e.archived && !view.luau_mod() && info.status != GameStatus::ready && !e.builds.empty()) {   // a schema 3 mod is exact-identity only: no earlier-release fallback
      info.older = find_playable_older_build(e, info.key, view.optimized() ? "optimized" : "compatibility", layout, cache_root() / "games", view.patch_identity);
      if (info.older.playable && info.status == GameStatus::stale) info.status = GameStatus::playable_older;
      if (info.older.playable) info.audio = read_audio_report(info.older.dir);   // the build Play will launch is that one
    }
    if (e.platform_id == "genesis" && (info.status == GameStatus::stale || info.status == GameStatus::playable_older)) {
      // SEG-122-T009: say so when the reason a build no longer counts is the cartridge hardware.
      const InstalledPatch *selected = e.selected_patch();
      const std::string last_key = selected != nullptr ? selected->build_key : e.current_build_key;
      const fs::path last = cache_root() / "games" / last_key;
      info.hardware_changed = !last_key.empty() && entry_ready(last) && recorded_cartridge_mapper(last) != e.mapper;
    }
    if (!mapper_needed && view.supports_optimized()) {
      RomView other = view;
      other.aot_policy = view.optimized() ? "compatibility" : "optimized";
      other.aot_model = other.aot_policy == "optimized" && other.platform_id == "genesis" ? "gen2" : "v1";
      info.other_mode_supported = true;
      info.other_mode_ready = entry_ready_for(entry_dir(other, layout), other, layout);
    }
    info.map_update = map_update(e, info);
    out[e.id()] = info;
  }
  return out;
}

} // namespace

void dialog_trampoline(void *userdata, const char *const *files, int) {
  std::unique_ptr<DialogCtx> ctx(static_cast<DialogCtx *>(userdata));
  App::DialogEvent event;
  event.purpose = ctx->purpose;
  event.key = ctx->key;
  if (files == nullptr) event.error = SDL_GetError();
  else
    for (int i = 0; files[i] != nullptr; ++i) event.paths.emplace_back(files[i]);
  if (files != nullptr && event.paths.empty()) return;  // the user cancelled: nothing changes
  std::lock_guard<std::mutex> lock(ctx->app->dialog_mutex_);
  ctx->app->dialog_events_.push_back(std::move(event));
}

App::App() : catalog_(fs::path{}) {
  layout_ = locate_layout();
  cache_dir_ = cache_root();
  recovery_ = startup_recovery();   // SEG-150-T009: what the start-up recovery of an interrupted data move did (resolved with the roots, before any of them is used)
  library_dir_ = library_root();
  covers_dir_ = library_dir_ / "covers";
  catalog_file_ = library_dir_ / "library.json";
  settings_file_ = library_dir_ / "launcher-settings.json";
  bios_profiles_file_ = library_dir_ / "sega-cd-bios.json";
  viewer_settings_file_ = library_dir_ / "viewer-settings.cfg";
  news_file_ = library_dir_ / "news.json";
  news_ = news::load(news_file_);
  catalog_ = Catalog(catalog_file_);
}

App::~App() = default;

long long App::now_seconds() { return static_cast<long long>(std::time(nullptr)); }

void App::trace(const std::string &line) {
  if (!trace_path_.empty()) std::ofstream(trace_path_, std::ios::app) << line << '\n';
}

void App::toast(const std::string &text, bool error) {
  trace(std::string("toast=") + (error ? "error " : "") + text);   // test seam: what the user was told
  toasts_.push_back({text, error, error ? 6500U : 4200U, 0});
  messages_.push_front({text, error, static_cast<long long>(std::time(nullptr))});
  if (messages_.size() > 20) messages_.pop_back();
  if (error) ++messages_unread_;
  // A toast waits (without aging) until the band has room for it. When many pile up the oldest already-seen or plain one goes first; an error is never dropped unseen.
  while (toasts_.size() > 8) {
    auto victim = std::find_if(toasts_.begin(), toasts_.end(), [](const Toast &t) { return !t.error; });
    if (victim == toasts_.end()) victim = std::find_if(toasts_.begin(), toasts_.end(), [](const Toast &t) { return t.shown_at != 0; });
    if (victim == toasts_.end()) break;
    toasts_.erase(victim);
  }
}

void App::show_message(const std::string &title, const std::vector<std::string> &lines) {
  modal_ = Modal{};
  modal_.kind = Modal::Kind::message;
  modal_.title = title;
  modal_.lines = lines;
}

// Saves the library without reporting: the caller words the outcome (an import must not say "added" and "not saved" together). A failure arms the standing
// library notice; the next successful save (or a probe that finds the folder writable again) clears it.
bool App::try_save_catalog(std::string *error) {
  if (catalog_.read_only()) return true;
  std::string why;
  if (!catalog_.save(&why)) {
    catalog_unsaved_ = true;
    library_unwritable_ = "it cannot be written";   // the system's own wording names a local path: it is kept for the trace / the typed callers, not for the notice
    if (error != nullptr) *error = why.empty() ? library_unwritable_ : why;
    return false;
  }
  library_unwritable_.clear();
  catalog_unsaved_ = false;
  unsaved_games_ = 0;
  return true;
}

void App::save_catalog() {
  std::string error;
  if (!try_save_catalog(&error)) toast("The library could not be saved: " + error, true);
}

// The library folder can be created and written (a throw-away file is created and removed in an existing folder). Empty text when it can, else why not.
std::string App::probe_library_writable(const fs::path &dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    fs::create_directories(dir, ec);
    return ec || !fs::is_directory(dir, ec) ? "it cannot be created" : std::string();
  }
  const fs::path probe = dir / ".write-probe";
  fs::remove(probe, ec);   // a leftover of a crash between write and remove
  {
    std::ofstream out(probe, std::ios::binary | std::ios::trunc);
    out << 'x';
    if (!out) return "it cannot be written";
  }
  fs::remove(probe, ec);
  return std::string();
}

// Standing health of the installation and of the library folder, re-checked every few seconds so a notice disappears once its cause is fixed (no restart). The checks run on
// a worker and are polled; one is never started while another is pending. A library that became writable again first saves what a failed save left in memory: the notice
// goes away only when that save really succeeded.
void App::refresh_health() {
  if (health_probe_.valid() && health_probe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const std::string why = health_probe_.get();
    if (!why.empty()) library_unwritable_ = why;
    else if (catalog_unsaved_) { std::string error; if (try_save_catalog(&error)) trace("health=saved_pending"); else trace("health=save_still_failing"); }
    else library_unwritable_.clear();
  }
  if (layout_probe_.valid() && layout_probe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const Layout fresh = layout_probe_.get();
    if (fresh.problem.empty() && !layout_.problem.empty()) {   // an installation that was repaired while the window is open
      layout_ = fresh;
      sms_probe_ = std::async(std::launch::async, [lay = layout_] { return sms_optimized_available_blocking(lay); });
    }
  }
  const Uint64 now = SDL_GetTicks();
  if (health_checked_ != 0 && now - health_checked_ < 3000U) return;
  health_checked_ = now;
  if (!layout_.problem.empty() && !layout_probe_.valid()) layout_probe_ = std::async(std::launch::async, [] { return locate_layout(); });
  if (!library_unwritable_.empty() && !catalog_.read_only() && !health_probe_.valid()) {   // only a standing failure is polled; a healthy library is not
    ++health_probes_started_;
    trace("health=probe_started");
    health_probe_ = std::async(std::launch::async, [dir = library_dir_] {
      if (const char *delay = SDL_getenv("SEGARECOMP_GUI_PROBE_DELAY_MS")) std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(delay)));   // test seam: a stalled drive
      return probe_library_writable(dir);
    });
  }
}

void App::save_settings() {
  if (!save_launcher_settings(settings_, settings_file_)) toast("Settings could not be saved.", true);
}

// The viewer (a separate process) owns edits made in its in-game menu and writes the same file. The launcher re-reads it at the two seams where such an
// edit can have happened (a game exited; the Settings screen is entered) so a later launcher save never writes back stale values. A missing or damaged
// file keeps what the launcher holds.
void App::reload_viewer_settings() {
  // sv_settings_load reports success for any file it can open (a damaged one parses to defaults), so the content must hold at least one recognised key.
  std::ifstream in(viewer_settings_file_, std::ios::binary);
  if (!in) return;
  std::string text(32768, '\0');
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<std::size_t>(in.gcount()));
  SvSettings fresh;
  sv_settings_defaults(&fresh);
  if (sv_settings_parse(&fresh, text.data(), text.size()) > 0) viewer_settings_ = fresh;
}

void App::viewer_settings_changed() {
  sv_settings_sanitize(&viewer_settings_);
  std::error_code ec;
  fs::create_directories(library_dir_, ec);
  if (sv_settings_save(&viewer_settings_, u8s(viewer_settings_file_).c_str()) != 0) toast("Viewer settings could not be saved.", true);
}

// ---------------------------------------------------------------- window / UI setup

bool App::init_window() {
  diag_ = sv_diag_create();
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
    const std::string why = SDL_GetError();
    if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError()); return false; }
    sv_diag_note_init(diag_, 1, 0, why.c_str());  // visible on the Input diagnostics page and logged: the launcher continues keyboard/mouse-only
  }
  {
    // A user-supplied gamecontrollerdb.txt (library folder, or SEGARECOMP_GAMEPAD_MAPPINGS) turns a raw joystick into an explicit gamepad.
    const char *env = SDL_getenv("SEGARECOMP_GAMEPAD_MAPPINGS");
    std::error_code ec;
    if (env != nullptr && *env != '\0') (void)sv_diag_load_mapping_file(env);
    else if (fs::is_regular_file(library_dir_ / "gamecontrollerdb.txt", ec)) (void)sv_diag_load_mapping_file(u8s(library_dir_ / "gamecontrollerdb.txt").c_str());
  }
  sv_diag_scan(diag_);
  sv_diag_log_summary(diag_, "launcher start");
  const float base_w = 1080.0F, base_h = 740.0F;
  window_ = SDL_CreateWindow("Segarecomp", static_cast<int>(base_w), static_cast<int>(base_h), SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (window_ == nullptr) { std::fprintf(stderr, "window failed: %s\n", SDL_GetError()); return false; }
  // The application icon (title bar / taskbar / dock): the largest size first, smaller sizes as alternates the OS picks from.
  if (SDL_Surface *icon = load_asset_surface("icons/Segarecomp-256.png")) {
    for (const char *alt : {"icons/Segarecomp-128.png", "icons/Segarecomp-48.png", "icons/Segarecomp-32.png", "icons/Segarecomp-16.png"})
      if (SDL_Surface *s = load_asset_surface(alt)) { SDL_AddSurfaceAlternateImage(icon, s); SDL_DestroySurface(s); }
    SDL_SetWindowIcon(window_, icon);
    SDL_DestroySurface(icon);
  }
  // SDL3 sizes windows in points: on a DPI-aware Windows/Linux window a point is a physical pixel, so the default size follows the display scale.
  float window_scale = 1.0F;
  const float display_scale = SDL_GetWindowDisplayScale(window_), density = SDL_GetWindowPixelDensity(window_);
  if (display_scale > 0.0F && density > 0.0F) window_scale = std::clamp(display_scale / density, 1.0F, 4.0F);
  SDL_Rect usable{};
  if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window_), &usable) && usable.h > 0 && base_h * window_scale > static_cast<float>(usable.h) * 0.92F)
    window_scale = std::max(1.0F, static_cast<float>(usable.h) * 0.92F / base_h);
  int w = static_cast<int>(base_w * window_scale), h = static_cast<int>(base_h * window_scale);
  if (const char *size = SDL_getenv("SEGARECOMP_SHOT_SIZE")) { int sw = 0, sh = 0; if (std::sscanf(size, "%dx%d", &sw, &sh) == 2 && sw >= 320 && sh >= 240) { w = sw; h = sh; } }
  if (window_scale > 1.01F || SDL_getenv("SEGARECOMP_SHOT_SIZE")) { SDL_SetWindowSize(window_, w, h); SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED); }
  SDL_SetWindowMinimumSize(window_, static_cast<int>(720.0F * std::max(1.0F, window_scale * 0.75F)), static_cast<int>(520.0F * std::max(1.0F, window_scale * 0.75F)));
  renderer_ = SDL_CreateRenderer(window_, nullptr);
  if (renderer_ == nullptr) { std::fprintf(stderr, "renderer failed: %s\n", SDL_GetError()); return false; }
  SDL_SetRenderVSync(renderer_, 1);
  return true;
}

void App::init_ui() {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
  ImGui::GetCurrentContext()->ConfigNavWindowingWithGamepad = false;  // holding West/Y must not open Dear ImGui's "(Untitled)" window switcher over a single-window UI
  ImGui::StyleColorsDark();
  ImGui::GetStyle().FontScaleDpi = 1.0F;
  ImGuiStyle &style = ImGui::GetStyle();
  style.ScrollbarRounding = 0.0F;
  style.Colors[ImGuiCol_ScrollbarBg] = ImColor(5, 12, 30, 120);
  style.Colors[ImGuiCol_ScrollbarGrab] = ImColor(35, 62, 120);
  style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImColor(77, 103, 167);
  style.Colors[ImGuiCol_ScrollbarGrabActive] = ImColor(64, 191, 245);
  style.Colors[ImGuiCol_NavHighlight] = ImColor(0, 0, 0, 0);  // the widgets draw their own focus ring
  ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
  ImGui_ImplSDLRenderer3_Init(renderer_);
  // Body text: the bundled Inter Regular and Inter SemiBold (true faces, anti-aliased, rasterized by ImGui at the framebuffer density the SDL3 backend
  // reports). Titles and section headings: the repository's Silkscreen Bold. A missing font file falls back to the embedded vector face.
  auto load_font = [&](const char *relative) -> ImFont * {
    const fs::path path = asset_path(relative);
    std::error_code ec;
    return fs::is_regular_file(path, ec) ? io.Fonts->AddFontFromFileTTF(path.string().c_str(), 0.0F) : nullptr;
  };
  ctx_.regular = load_font("fonts/Inter-Regular.ttf");
  if (ctx_.regular == nullptr) ctx_.regular = io.Fonts->AddFontDefaultVector();
  ctx_.bold = load_font("fonts/Inter-SemiBold.ttf");
  if (ctx_.bold == nullptr) ctx_.bold = ctx_.regular;
  ctx_.display = load_font("fonts/Silkscreen-Bold.ttf");
  if (ctx_.display == nullptr) ctx_.display = ctx_.regular;
  ctx_.renderer = renderer_;
}

void App::shutdown() {
  trace("shutdown=workers");
  if (job_) job_->wait();
  if (scd_build_) scd_build_->wait();   // SEG-109-T003: like a native build, closing the launcher waits for the running build (Cancel build stops it first)
  game_.reset();
  sv_diag_reclaim_exclusive_devices(diag_);
  scan_cancel_ = true;
  if (scan_job_.valid()) scan_job_.wait();
  if (status_job_.valid()) status_job_.wait();
  if (import_job_.valid()) import_job_.wait();
  scd_identify_cancel_ = true;
  if (scd_identify_job_.valid()) scd_identify_job_.wait();
  if (scd_mod_job_.valid()) {   // a finished install is a record and a file: keep both or neither
    scd_mod_job_.wait();
    modal_ = Modal{};
    picker_.open = false;
    scd_poll_mod();
  }
  if (maint_job_.valid()) maint_job_.wait();
  // SEG-150-T009: closing during a data move cancels it (honoured until the final switch: the partial copy is rolled back and the current location stays in use; a move already
  // past the switch finishes) and waits for the worker, like every other job. An interrupted process is recovered at the next start by the T008 journal.
  move_.cancel = true;
  move_.plan_cancel = true;
  if (move_.run_job.valid()) move_.run_job.wait();
  if (move_.cleanup_job.valid()) move_.cleanup_job.wait();
  if (move_.plan_job.valid()) move_.plan_job.wait();
  if (move_.cleanup_plan_job.valid()) move_.cleanup_plan_job.wait();
  if (inventory_job_.valid()) inventory_job_.wait();
  if (sms_probe_.valid()) sms_probe_.wait();
  if (health_probe_.valid()) health_probe_.wait();
  if (layout_probe_.valid()) layout_probe_.wait();
  if (catalog_unsaved_) {   // a last attempt at what a failed save left in memory
    std::string error;
    trace(try_save_catalog(&error) ? "shutdown=saved_pending" : "shutdown=unsaved_lost");
  }
  if (hid_job_.valid()) hid_job_.wait();
  cover_cancel_ = true;
  if (cover_job_.valid()) cover_job_.wait();
  catalog_progress_.cancel.store(true);
  mod_pictures_progress_.cancel.store(true);
  version_progress_.cancel.store(true);
  map_progress_.cancel.store(true);
  map_list_progress_.cancel.store(true);
  if (catalog_job_.valid()) catalog_job_.wait();
  if (download_job_.valid()) download_job_.wait();
  if (!cache_dir_.empty()) remote::clear_quarantine(catalog_work_dir());
  trace("shutdown=textures");
  for (auto &entry : cover_cache_)
    if (entry.second != nullptr) SDL_DestroyTexture(entry.second);
  cover_cache_.clear();
  for (auto &picture : mod_pictures_) if (picture.second != nullptr) SDL_DestroyTexture(picture.second);
  mod_pictures_.clear();
  ctx_.release();
  if (ImGui::GetCurrentContext() != nullptr) {
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
  }
  if (renderer_ != nullptr) SDL_DestroyRenderer(renderer_);
  if (window_ != nullptr) SDL_DestroyWindow(window_);
  trace("shutdown=input");
  sv_diag_destroy(diag_);
  diag_ = nullptr;
  trace("shutdown=sdl");
  SDL_Quit();
}

// ---------------------------------------------------------------- data

RomView App::view_for(const LibraryEntry &entry) const {
  RomView view = view_from_entry(entry);
  view.sms_optimized_available = sms_optimized_available_;
  saturn_add_discs(view);
  return view;
}

fs::path App::usable_rom_path(const LibraryEntry &entry) const {
  std::error_code ec;
  for (const auto &p : entry.rom_paths)
    if (fs::is_regular_file(from_u8(p), ec)) return from_u8(p);
  return {};
}

const StatusInfo &App::status_of(const std::string &id) const {
  static const StatusInfo unknown;
  const auto found = statuses_.find(id);
  return found == statuses_.end() ? unknown : found->second;
}

std::string App::status_label(const StatusInfo &info) const {
  if (info.sega_cd) {   // the same words as a native game where the state is the same; the BIOS/disc/program diagnostics keep their own
    if (info.status == GameStatus::metadata_only) return "Metadata only";
    if (!info.scd.outdated_firmware.empty()) return "Playable (older firmware)";
    if (info.scd.state == scd::State::ready) return "Ready";
    if (info.scd.state == scd::State::no_program) return "Not built";
    return scd_label(info);
  }
  switch (info.status) {
    case GameStatus::ready: return "Ready";
    case GameStatus::metadata_only: return "Metadata only";
    case GameStatus::stale: return "Needs rebuild";
    case GameStatus::playable_older: return "Playable (older build)";
    case GameStatus::failed: return info.older.playable ? "Playable (older build)" : "Build failed";
    case GameStatus::not_built: return "Not built";
  }
  return {};
}

ImU32 App::status_color(const StatusInfo &info) const {
  if (info.sega_cd) return info.scd.state == scd::State::ready && info.scd.outdated_firmware.empty() ? ui::col::ok : (info.scd.state == scd::State::mismatched ? ui::col::err : ui::col::warn);
  switch (info.status) {
    case GameStatus::ready: return ui::col::ok;
    case GameStatus::failed: return ui::col::err;
    case GameStatus::stale: return ui::col::warn;
    case GameStatus::playable_older: return ui::col::warn;
    case GameStatus::metadata_only: return ui::col::info;
    case GameStatus::not_built: return ui::col::text2;
  }
  return ui::col::text2;
}

void App::request_status_refresh() {
  if (status_pending_) { status_again_ = true; return; }
  status_pending_ = true;
  status_job_ = std::async(std::launch::async, compute_statuses, catalog_.entries(), layout_, sms_optimized_available_);
}

void App::poll_status_refresh() {
  if (!status_pending_ || status_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  statuses_ = status_job_.get();
  status_pending_ = false;
  bool changed = false;
  for (auto &[id, info] : statuses_) {
    if (info.cartridge.examined) {
      // A newer request (Automatic chosen, ROM located) after this snapshot stands: the queued refresh examines again.
      if (LibraryEntry *entry = catalog_.find_id(id); entry != nullptr && entry->cartridge_generation == info.cartridge_generation) {
        entry->cartridge_examined = true;
        if (info.cartridge.verified && apply_cartridge_finding(*entry, info.cartridge.finding)) changed = true;
      }
    }
    if (!info.adopt) continue;
    if (LibraryEntry *entry = catalog_.find_id(id)) {
      BuildRecord record;
      record.key = info.key;
      record.variant = info.variant;
      record.built_at = info.file_time;
      record.mode = info.policy.present && info.policy.requested == "optimized" ? "optimized" : "compatibility";
      catalog_.record_build(*entry, record);
      info.build = record;
      info.build_known = true;
      changed = true;
    }
    info.adopt = false;
  }
  if (changed) save_catalog();
  if (status_again_) { status_again_ = false; request_status_refresh(); }
}

void App::request_scan() {
  if (scanning_) { scan_again_ = true; return; }
  scanning_ = true;
  scan_cancel_ = false;
  // The scan reads a snapshot of the catalog (it must not touch the live one from a worker).
  scan_job_ = std::async(std::launch::async, [snapshot = catalog_.entries(), cache = cache_dir_, lib = library_dir_, cancel = &scan_cancel_] {
    Catalog copy{fs::path{}};
    copy.entries() = snapshot;
    return scan_storage(copy, cache, lib, cancel);
  });
}

void App::poll_scan() {
  if (!scanning_ || scan_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  report_ = scan_job_.get();
  scanning_ = false;
  report_valid_ = report_.complete;
  if (settings_.cleanup.mode == "soft_limit") soft_limit_exceeded_ = report_.builds_total() > static_cast<std::uintmax_t>(settings_.cleanup.soft_limit_mb) * 1024U * 1024U;
  else soft_limit_exceeded_ = false;
  if (scan_again_) { scan_again_ = false; request_scan(); }
}

// Sequential post-build maintenance, one step per call: (1) the finished games' cleanup, (2) the keep-last-N policy on a fresh scan. Each step waits
// (its flag stays set) until the maintenance guard is available; nothing is dropped, and nothing blocks gameplay or starts another worker.
void App::pump_cleanup() {
  if (maintenance_active() || busy_.any_activity()) return;
  if (!pending_cleanup_ids_.empty()) {
    const std::vector<std::string> ids(pending_cleanup_ids_.begin(), pending_cleanup_ids_.end());
    pending_cleanup_ids_.clear();
    Catalog copy{fs::path{}};
    copy.entries() = catalog_.entries();
    const StorageReport fresh = scan_storage(copy, cache_dir_, library_dir_);
    Plan plan;
    plan.kind = settings_.keep_old_artifacts ? PlanKind::intermediates : PlanKind::superseded;
    // Recompiling replaces the game's older builds (Settings > General > Preparation > "Keep old build artifacts" opts out); the build just produced
    // is the current one and stays. Intermediates inside a folder that is deleted whole are not scheduled twice.
    if (!settings_.keep_old_artifacts) plan = plan_superseded(fresh, ids, busy_);
    if (settings_.cleanup.mode == "intermediates") plan = merge_plans_non_overlapping(std::move(plan), plan_intermediates(fresh, ids, busy_));
    if (!plan.items.empty()) run_plan(plan);
    return;  // the policy step waits for this cleanup and the rescan that follows it
  }
  if (policy_eval_pending_ && !scanning_ && !scan_again_) {
    policy_eval_pending_ = false;
    if (report_valid_) evaluate_policy_after_scan();
  }
}

void App::evaluate_policy_after_scan() {
  if (settings_.cleanup.mode != "keep_last_n" || maintenance_running_) return;
  std::set<std::string> active;
  if (!job_id_.empty()) active.insert(job_id_);
  if (!scd_build_id_.empty()) active.insert(scd_build_id_);
  if (!game_id_.empty()) active.insert(game_id_);
  const auto victims = policy_eviction_candidates(catalog_, report_, settings_.cleanup, active);
  if (victims.empty()) return;
  Plan plan = plan_archive(report_, victims, busy_);
  if (plan.items.empty()) return;
  toast("Cleanup policy: reducing " + std::to_string(plan.entry_ids.size()) + " older game(s) to metadata only.");
  run_plan(plan);
}

// ---------------------------------------------------------------- maintenance

void App::run_plan(const Plan &plan) {
  if (maintenance_running_) { toast("Another cleanup is already running.", true); return; }
  if (!busy_.try_begin_maintenance()) { toast("Cleanup is not possible while a build or game is running.", true); return; }
  maintenance_running_ = true;
  maint_plan_ = plan;
  maint_job_ = std::async(std::launch::async, [plan, cache = cache_dir_, library = library_dir_, this] { return execute_plan(plan, cache, busy_, library); });
}

void App::poll_maintenance() {
  if (!maintenance_running_ || maint_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  const ExecResult result = maint_job_.get();
  busy_.end_maintenance();
  maintenance_running_ = false;
  apply_plan_to_catalog(maint_plan_, catalog_);
  if (maint_plan_.kind == PlanKind::remove_from_library)
    for (const auto &id : maint_plan_.entry_ids) { selected_.erase(id); storage_selected_.erase(id); if (detail_id_ == id) go(Page::library); }
  save_catalog();
  request_status_refresh();
  request_scan();
  if (result.ok()) toast("Freed " + format_bytes(result.bytes_freed) + ".");
  else {
    std::vector<std::string> lines{"Freed " + format_bytes(result.bytes_freed) + ", but some items were not removed:"};
    for (std::size_t i = 0; i < result.problems.size() && i < 8; ++i) lines.push_back("- " + result.problems[i]);
    if (result.problems.size() > 8) lines.push_back("... and " + std::to_string(result.problems.size() - 8) + " more.");
    lines.push_back("Nothing outside the Segarecomp cache was touched.");
    trace("cleanup=problems count=" + std::to_string(result.problems.size()) + " first=" + result.problems[0]);   // the sheet below takes the next Escape
    show_message("Cleanup finished with problems", lines);
  }
}

// ---------------------------------------------------------------- import

void App::browse_import() {
  if (use_builtin_picker()) { open_picker("import", ""); return; }
  static const std::string all_games = import_extension_pattern(";");   // the SDL filter keeps the pointer: the pattern outlives the dialog
  static const SDL_DialogFileFilter filters[] = {{"Games and mods", all_games.c_str()}, {"Genesis / Mega Drive ROMs", "md;bin;gen;smd"}, {"Master System ROMs", "sms"}, {"Zipped ROMs", "zip"}, {"Discs", "cue;chd;iso"}, {"Mods", "segapatch"}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "import", ""}, window_, filters, 7, nullptr, true);
}

void App::browse_locate(const std::string &id) {
  if (use_builtin_picker()) { open_picker("locate", id); return; }
  static const std::string all_games = rom_extension_pattern(";");
  static const SDL_DialogFileFilter filters[] = {{"Game files", all_games.c_str()}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "locate", id}, window_, filters, 2, nullptr, false);
}

void App::scd_browse(const std::string &purpose, const std::string &id) {
  if (purpose == "scd_attach" && scd_import_blocked(id)) return;
  if (use_builtin_picker()) { open_picker(purpose, id); return; }
  static const SDL_DialogFileFilter bios_filters[] = {{"BIOS images", "bin;md;rom"}, {"All files", "*"}};
  static const SDL_DialogFileFilter cue_filters[] = {{"CUE sheets", "cue"}, {"All files", "*"}};
  static const SDL_DialogFileFilter program_filters[] = {{"Programs and all files", "*"}};
  const bool bios = purpose == "scd_review_bios" || purpose == "scd_locate_bios", cue = purpose == "scd_locate_cue";
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, purpose, id}, window_, bios ? bios_filters : (cue ? cue_filters : program_filters), bios || cue ? 2 : 1, nullptr, false);
}

void App::data_move_choose_folder() {
  if (data_move_running()) return;
  if (use_builtin_picker()) { open_picker("data_folder", ""); return; }
  SDL_ShowOpenFolderDialog(dialog_trampoline, new DialogCtx{this, "data_folder", ""}, window_, nullptr, false);
}

void App::browse_cover(const std::string &id) {
  if (use_builtin_picker()) { open_picker("cover", id); return; }
  static const SDL_DialogFileFilter filters[] = {{"Images (PNG, JPEG)", "png;jpg;jpeg"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "cover", id}, window_, filters, 1, nullptr, false);
}

void App::browse_mod_check() {
  if (use_builtin_picker()) { open_picker("mod_check", ""); return; }
  static const std::string all_games = rom_extension_pattern(";");
  static const SDL_DialogFileFilter filters[] = {{"Game files", all_games.c_str()}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "mod_check", ""}, window_, filters, 2, nullptr, false);
}

void App::browse_patch(const std::string &id) {
  if (use_builtin_picker()) { open_picker("patch", id); return; }
  static const SDL_DialogFileFilter filters[] = {{"Segarecomp mods", "segapatch"}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "patch", id}, window_, filters, 2, nullptr, false);
}

bool App::cover_download_possible(const LibraryEntry &entry) const {
  return !cover_job_.valid() && !libretro_system_dir(entry.platform_id).empty() && !entry.title().empty();
}

void App::queue_auto_covers(const std::vector<std::string> &ids) {
  // Automation (GUI scripts, screenshots, autoplay) and SEGARECOMP_NO_COVER_FETCH never touch the network.
  if (SDL_getenv("SEGARECOMP_NO_COVER_FETCH") != nullptr || !script_.empty() || autoplay_ || !shot_path_.empty()) return;
  for (const auto &id : ids)
    if (std::find(auto_cover_pending_.begin(), auto_cover_pending_.end(), id) == auto_cover_pending_.end()) auto_cover_pending_.push_back(id);
}

void App::start_cover_download(const std::vector<std::string> &ids, bool silent) {
  if (cover_job_.valid()) return;
  std::vector<std::pair<std::string, std::pair<std::string, CoverQuery>>> work;  // id -> (sha256, query)
  for (const auto &id : ids) {
    const LibraryEntry *entry = catalog_.find_id(id);
    if (entry == nullptr || !cover_download_possible(*entry)) continue;
    CoverQuery q;
    q.platform_id = entry->platform_id;
    if (!entry->display_title.empty()) q.titles.push_back(entry->display_title);
    if (!entry->detected_title.empty()) q.titles.push_back(entry->detected_title);
    for (const auto &rom : entry->rom_paths) q.rom_names.push_back(rom);  // only the file name is used
    if (entry->platform_id == "sega-cd" && !entry->sega_cd.cue_path.empty()) q.rom_names.push_back(entry->sega_cd.cue_path);   // the disc's CUE name carries its region/disc tags
    q.preferred_regions = settings_.preferred_regions;
    work.push_back({id, {entry->sha256, std::move(q)}});
  }
  if (work.empty()) { if (!silent) toast("No game here can be looked up on Libretro."); return; }
  cover_silent_ = silent;
  cover_total_ = static_cast<int>(work.size());
  cover_done_ = 0;
  cover_cancel_ = false;
  trace("cover=started count=" + std::to_string(work.size()));
  cover_job_ = std::async(std::launch::async, [work = std::move(work), dir = cache_dir_ / "cover-downloads", covers = covers_dir_, done = &cover_done_, cancel = &cover_cancel_] {
    std::vector<CoverDownload> results;
    std::string why;
    const HttpGet get = curl_http_get(&why);
    const bool have_curl = !remote::system_curl().empty();
    for (const auto &[id, item] : work) {
      if (cancel->load()) break;
      CoverDownload r;
      r.id = id;
      if (!have_curl) r.error = "curl is not available on this computer, so nothing can be downloaded. Choose a local image instead.";
      else {
        const CoverFetch fetched = fetch_libretro_cover(item.second, dir, get);
        r.matched_name = fetched.matched_name;
        r.source = fetched.source;
        if (!fetched.ok) r.error = fetched.unreachable && !why.empty() ? "Libretro thumbnails could not be reached: " + why + "." : fetched.error;
        else {  // the same validation as a local image (PNG/JPEG signature, size and dimensions), then an atomic copy
          const CoverImport imported = import_cover(fetched.image, covers, item.first);
          if (imported.ok) r.file_name = imported.file_name;
          else r.error = "The downloaded image cannot be used: " + imported.error;
          std::error_code ec;
          fs::remove(fetched.image, ec);
        }
      }
      results.push_back(std::move(r));
      ++*done;
    }
    return results;
  });
}

void App::poll_cover_download() {
  if (!cover_job_.valid() || cover_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  const std::vector<CoverDownload> results = cover_job_.get();
  int added = 0;
  std::vector<std::string> problems;
  for (const auto &r : results) {
    LibraryEntry *entry = catalog_.find_id(r.id);
    if (!r.error.empty() || entry == nullptr) {
      trace("cover=failed id=" + r.id + " reason=" + r.error);
      if (entry != nullptr) problems.push_back(entry->title() + ": " + r.error);
      continue;
    }
    if (!entry->cover.empty() && entry->cover != r.file_name) remove_cover_file(covers_dir_, entry->cover);
    entry->cover = r.file_name;
    if (auto it = cover_cache_.find(r.file_name); it != cover_cache_.end()) { if (it->second) SDL_DestroyTexture(it->second); cover_cache_.erase(it); }
    cover_missing_.erase(r.file_name);
    trace("cover=downloaded id=" + r.id + " name=" + r.matched_name + " source=" + r.source);
    ++added;
  }
  if (added > 0) save_catalog();
  if (cover_silent_) return;  // automatic lookups fail silently
  if (results.size() == 1) {
    if (added == 1) toast("Cover downloaded: \"" + results[0].matched_name + "\" from " + results[0].source + ".");
    else if (!problems.empty()) show_message("No cover was downloaded", {problems[0]});
  } else if (!results.empty()) {
    toast(std::to_string(added) + " of " + std::to_string(results.size()) + " covers downloaded.", added == 0);
    if (!problems.empty()) { problems.resize(std::min<std::size_t>(problems.size(), 8)); show_message("Some covers were not downloaded", problems); }
  }
}

void App::start_import(std::vector<std::string> paths) {
  {   // SEG-150-T005: the .cue of a Sega CD disc takes its own (cancellable) disc check; the review below is the same
    std::vector<std::string> discs, others;
    for (auto &p : paths) {
      std::string ext = u8s(from_u8(p).extension());
      std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      ((ext == ".cue" || ext == ".chd") && !one_file_disc(from_u8(p)) ? discs : others).push_back(std::move(p));   // ADR 0390, 0432: a Saturn or Dreamcast disc is an ordinary one-file game
    }
    paths = std::move(others);
    if (!discs.empty()) scd_start_inspect(std::move(discs));
  }
  if (import_job_.valid()) { for (auto &p : paths) deferred_paths_.push_back(std::move(p)); return; }
  if (paths.empty()) return;
  import_total_ = static_cast<int>(paths.size());
  import_done_ = 0;
  import_job_ = std::async(std::launch::async, [paths = std::move(paths), lay = layout_, roms = library_dir_ / "roms", done = &import_done_] {
    std::vector<std::pair<std::string, RomView>> out;
    for (const auto &p : paths) {
      out.emplace_back(p, inspect_rom_or_zip(from_u8(p), lay, roms));
      done->fetch_add(1);
    }
    return out;
  });
}

const char *App::verdict_name(ReviewItem::Verdict v) {
  switch (v) {
    case ReviewItem::Verdict::valid: return "valid";
    case ReviewItem::Verdict::needs_choice: return "needs_choice";
    case ReviewItem::Verdict::duplicate: return "duplicate";
    case ReviewItem::Verdict::invalid: return "invalid";
  }
  return "invalid";
}

// Inspected files become review items. The catalog is NOT touched here: a file is only added when the user confirms the review.
void App::poll_import() {
  if (import_job_.valid() && SDL_getenv("SEGARECOMP_GUI_IMPORT_AT_ONCE") != nullptr) import_job_.wait();   // test seam: the inspection is done by the first frame after the picker closes
  if (!import_job_.valid() || import_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  auto inspected = import_job_.get();
  for (auto &[path, rom] : inspected) {
    ReviewItem item;
    item.path = path;
    item.title = rom.title.empty() ? u8s(from_u8(path).filename()) : rom.title;
    const auto same_in_review = [&](const ReviewItem &o) { return o.verdict != ReviewItem::Verdict::invalid && o.rom.platform_id == rom.platform_id && o.rom.sha256 == rom.sha256; };
    if (!rom.error.empty()) {
      item.message = "Could not be read: " + rom.error;
      item.next_action = "Check that the file is not damaged, then add it again.";
    } else if (!rom.supported_platform) {
      item.message = rom.platform == "Unrecognized disc" ? "Not a Saturn disc image." : "Not a Genesis / Mega Drive, Master System or 32X game file.";
      item.next_action = rom.platform == "Unrecognized disc" ? "Add a Sega CD disc from its .cue file." : "Choose a game file (.md .bin .gen .smd .sms .32x) or a ZIP that contains one.";
    } else if (const LibraryEntry *existing = catalog_.find(rom.platform_id, rom.sha256); existing != nullptr) {
      item.verdict = ReviewItem::Verdict::duplicate;
      item.entry_id = existing->id();
      item.title = existing->title();
      item.message = "Already in your library (same game). Nothing is added or replaced; its saves and settings stay as they are.";
      item.next_action = "Open the game, or use Find game file on it if this is a moved copy.";
    } else if (std::any_of(review_.begin(), review_.end(), same_in_review)) {
      item.verdict = ReviewItem::Verdict::duplicate;
      item.message = "The same game is already in this selection.";
      item.next_action = "It will be added once.";
    } else {
      item.rom = rom;
      const bool needs_mapper = rom.platform_id == "master-system" && rom.mapper_manifest.empty();
      item.verdict = needs_mapper ? ReviewItem::Verdict::needs_choice : ReviewItem::Verdict::valid;
      item.selected = true;
      item.message = needs_mapper ? "Master System game: its cartridge mapper is not declared." : rom.platform_id == "saturn" ? "Saturn disc." : rom.platform_id == "dreamcast" ? "Dreamcast disc." : "Valid game file.";
      item.next_action = needs_mapper ? "It can be added now; choose the mapper on the game's page before installing it. It is never guessed." : "Ready to add.";
    }
    if (std::any_of(review_.begin(), review_.end(), [&](const ReviewItem &o) { return o.path == item.path && o.verdict == item.verdict && o.message == item.message; })) continue;  // the same file dropped twice
    review_.push_back(std::move(item));
  }
  go(Page::import_page);
  trace("import=reviewed total=" + std::to_string(review_.size()) + " valid=" + std::to_string(review_count(ReviewItem::Verdict::valid, false)) + " needs_choice=" + std::to_string(review_count(ReviewItem::Verdict::needs_choice, false)) +
        " duplicate=" + std::to_string(review_count(ReviewItem::Verdict::duplicate, false)) + " invalid=" + std::to_string(review_count(ReviewItem::Verdict::invalid, false)));
  trace("import=summary " + review_summary());   // test seam: the sentence the review shows
  catalog_review_fetch();   // the official mods for these games are known before they are added
  if (!deferred_paths_.empty()) { auto next = std::move(deferred_paths_); deferred_paths_.clear(); start_import(std::move(next)); }
}

int App::review_count(ReviewItem::Verdict v, bool selected_only) const {
  return static_cast<int>(std::count_if(review_.begin(), review_.end(), [&](const ReviewItem &i) { return i.verdict == v && (!selected_only || i.selected); }));
}

std::string App::review_summary() const {
  const int add = review_count(ReviewItem::Verdict::valid, true), choice = static_cast<int>(std::count_if(review_.begin(), review_.end(), [](const ReviewItem &i) { return i.selectable() && i.verdict == ReviewItem::Verdict::needs_choice && i.selected; }));
  const int prep = review_preparable_count();
  const int dup = review_count(ReviewItem::Verdict::duplicate, false), bad = review_count(ReviewItem::Verdict::invalid, false);
  const int bios = static_cast<int>(std::count_if(review_.begin(), review_.end(), [](const ReviewItem &i) { return i.sega_cd && i.verdict == ReviewItem::Verdict::needs_choice; }));
  std::string text = std::to_string(add + choice) + " selected to add";
  if (add + choice > 0) text += ": " + std::to_string(prep) + " can be installed" + (choice > 0 ? ", " + std::to_string(choice) + (choice == 1 ? " needs" : " need") + " a choice first (added, not installed)" : std::string()) + (add - prep > 0 ? ", " + std::to_string(add - prep) + " can only be added here" : std::string());
  text += ".";
  if (bios > 0) text += " " + std::to_string(bios) + (bios == 1 ? " disc needs" : " discs need") + " a BIOS choice before it can be added.";
  if (dup > 0) text += " " + std::to_string(dup) + " already in your library (skipped).";
  if (bad > 0) text += " " + std::to_string(bad) + " cannot be added.";
  return text;
}

int App::review_preparable_count() const {
  return static_cast<int>(std::count_if(review_.begin(), review_.end(), [](const ReviewItem &i) { return i.preparable() && i.selected; }));
}

void App::discard_review() {
  review_.clear();
  trace("import=declined");
}

// The one place a review becomes library entries. Re-checks identity against the catalog at this moment (it may have changed since inspection):
// an existing game is never overwritten, and only new, fully-determined games are prepared. A Sega CD disc is measured again here (BIOS, CUE, tracks).
void App::commit_review(bool prepare) {
  // The same rule as the buttons: nothing selectable selected means nothing to add, and Add & install needs at least one game that can be prepared.
  if (review_count(ReviewItem::Verdict::valid, true) + review_count(ReviewItem::Verdict::needs_choice, true) == 0) return;
  if (prepare && review_preparable_count() == 0) return;
  std::vector<std::string> added_ids, prepare_ids;
  std::size_t with_mod = 0;
  // a game added "with mod" while the catalog is still being fetched has its offer decided when the list arrives (the review showed that it was looking)
  const bool offers_pending = catalog_enabled() && catalog_job_.valid();
  std::vector<ReviewItem> kept;   // a Sega CD item whose BIOS or disc no longer verifies stays in the review with its new state
  int skipped = 0;
  for (ReviewItem &item : review_) {
    if (!item.selectable() || !item.selected) { ++skipped; continue; }
    if (item.sega_cd) {
      if (!scd_commit_review_item(item, added_ids, prepare_ids)) { kept.push_back(std::move(item)); continue; }
      continue;
    }
    if (catalog_.find(item.rom.platform_id, item.rom.sha256) != nullptr) { ++skipped; continue; }
    const auto result = catalog_.import_rom(item.rom, now_seconds());
    if (result.entry == nullptr) { toast("Could not add " + item.title + ": " + result.error, true); ++skipped; continue; }
    if (const std::string cover = existing_cover_for(covers_dir_, item.rom.sha256); !cover.empty()) result.entry->cover = cover;
    added_ids.push_back(result.entry->id());
    const remote::Entry *offer = review_offer(item);
    if (item.with_mod && item.verdict == ReviewItem::Verdict::valid && item.rom.platform_id == "genesis" && (offer != nullptr || offers_pending)) {
      // its official mod is set up first (download, the ordinary approval sheet, select); it is prepared after that, or as the original game when it is not installed
      mod_follow_.push_back({result.entry->id(), offer != nullptr ? offer->package_identity : std::string(), prepare});
      ++with_mod;
    } else if (item.verdict == ReviewItem::Verdict::valid) {
      prepare_ids.push_back(result.entry->id());
    }
  }
  const int total = static_cast<int>(review_.size());
  const std::string first_added = added_ids.empty() ? std::string() : added_ids.front();
  review_.clear();
  for (ReviewItem &k : kept) review_.push_back(std::move(k));
  std::string save_error;
  const bool saved = try_save_catalog(&save_error);
  request_status_refresh();
  request_scan();
  queue_auto_covers(added_ids);
  trace("import=done added=" + std::to_string(added_ids.size()) + " total=" + std::to_string(total) + " prepare=" + (prepare ? std::to_string(prepare_ids.size()) : std::string("0")));
  if (!saved) unsaved_games_ += static_cast<int>(added_ids.size());
  if (!saved && !added_ids.empty()) {   // the truthful outcome only: nothing is claimed as added, nothing starts, the standing notice explains the next step
    trace("import=not_saved added=" + std::to_string(added_ids.size()));
    mod_follow_.clear();   // nothing starts for games that are not saved
    if (review_.empty()) go(Page::library);
    toast("Could not save the library, so " + std::to_string(added_ids.size()) + (added_ids.size() == 1 ? " game" : " games") + " will be lost when you close Segarecomp.", true);
    trace("import=save_error " + save_error);
    return;
  }
  std::string note = std::to_string(added_ids.size()) + (added_ids.size() == 1 ? " game added" : " games added");
  if (skipped > 0) note += ", " + std::to_string(skipped) + " skipped";
  if (!kept.empty()) note += ", " + std::to_string(kept.size()) + " need attention";
  if (prepare && !prepare_ids.empty()) note += "; installing " + std::to_string(prepare_ids.size());
  if (with_mod > 0) note += "; " + std::string(with_mod == 1 ? "1 official mod" : std::to_string(with_mod) + " official mods") + " to approve";
  if (review_.empty()) go(Page::library);
  toast(note + ".", !kept.empty() && added_ids.empty());
  for (const std::string &id : added_ids)
    if (const LibraryEntry *e = catalog_.find_id(id); e != nullptr && e->platform_id == "sega-cd") scd_save_ask_.push_back(id);
  scd_pump_save_offers();
  if (prepare) request_prepare(prepare_ids);
}

void App::open_details(const std::string &id) {
  if (page_ == Page::details && detail_id_ == id) return;
  if (page_ == Page::catalog) mark_mods_seen();
  detail_id_ = id;
  details_cancel_focused_ = false;
  nav_reset_ = true;
  editing_title_ = false;
  show_log_ = false;
  show_fallback_details_ = false;
  show_advanced_ = false;
  details_tab_ = DetailsTab::overview;
  details_focus_primary_ = std::exchange(open_by_keyboard_, false);   // F10: only a keyboard activation (Return / Space on a card) starts on the primary action; mouse and pad flows are unchanged
  for (float &scroll : details_tab_scroll_) scroll = -1.0F;
  details_scroll_pending_ = -1.0F;
  if (page_ != Page::details) previous_page_ = page_;
  page_ = Page::details;
  trace("details=open title=" + (catalog_.find_id(id) != nullptr ? catalog_.find_id(id)->title() : std::string("?")));
}

void App::close_details() {
  if (page_ != Page::details) return;
  editing_title_ = false;
  page_ = previous_page_ == Page::details ? Page::library : previous_page_;
  if (page_ == Page::library) {
    // Back to exactly where the user was: search, filters, sort and view are untouched members; scroll and focus are restored here.
    restore_library_scroll_ = true;
    return_focus_id_ = detail_id_;
    nav_reset_ = false;
  } else {
    nav_reset_ = true;
  }
  trace(std::string("details=close page=") + page_name());
}

void App::go(Page page) {
  if (page == page_) return;
  const Page page_before_ = page_;
  if (page_before_ == Page::catalog && page != Page::catalog) { mark_mods_seen(); mod_open_.clear(); }
  if (page == Page::catalog && page_before_ != Page::catalog) {   // what is new keeps its badge while the page is open
    load_saved_catalog();
    mods_new_.clear();
    for (const auto &e : online_.catalog.entries) if (is_new_mod(e)) mods_new_.insert(e.package_identity);
  }
  if (page_ == Page::details && page == previous_page_) { close_details(); return; }
  if (page_ != Page::details) previous_page_ = page_;
  page_ = page;
  page_changed_frame_ = frame_;
  if (page == Page::settings) reload_viewer_settings();
  if (page == Page::settings && page_before_ == Page::storage) settings_focus_storage_ = true;   // Back from the cleanup page: focus returns to "Review usage and clean up"
  if (page == Page::settings && page_before_ == Page::data_location) settings_focus_move_ = true;   // Back from the data-location page: focus returns to "Change data location"
  if (page != Page::settings && page != Page::storage && page != Page::data_location) { settings_scan_asked_ = false; inventory_asked_ = false; }
  nav_reset_ = true;
  editing_title_ = false;
  if (page == Page::storage) {
    storage_return_ = previous_page_ == Page::settings ? Page::settings : Page::library;  // Back returns to the area Storage was opened from
    if (storage_return_ == Page::settings) settings_tab_ = 2;                              // ... which is the Storage & Data group
    request_scan();
  }
  if (page == Page::data_location) {
    settings_tab_ = 2;   // Back returns to the Storage & Data group
    data_move_enter();
  }
}

// ---------------------------------------------------------------- build / run

bool App::start_build(const std::string &id, bool restart_after) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return false;
  if (build_running()) { toast("A build is already running.", true); return false; }
  if (entry->platform_id == "sega-cd") {  // SEG-078-T003 (ADR 0205): the automatic Sega CD build (a typed refusal when this installation cannot)
    scd_start_build(id);
    return scd_build_ != nullptr;
  }
  if (start_map_lookup(id, true, restart_after)) return true;   // ADR 0383: the game's map first; the build starts when the lookup ends, whatever it found
  if (!layout_.problem.empty()) { show_message("Installation incomplete", {layout_.problem}); return false; }
  if (entry->platform_id == "saturn" && !usable_rom_path(*entry).empty() && !saturn_inputs_ready(*entry)) return false;
  const fs::path rom_path = usable_rom_path(*entry);
  if (rom_path.empty()) {
    show_message("The ROM file is missing", {"Segarecomp keeps only a reference to your ROM, and it is not at its recorded location.", "Use Locate ROM to point to it again; the game's library data is unchanged."});
    return false;
  }
  // A Saturn disc is hundreds of megabytes and is read by the build itself, which refuses any disc but the one the map (chosen by this entry's digest) is for.
  RomView view = entry->platform_id == "saturn" ? view_for(*entry) : inspect_rom_file(rom_path, layout_);
  view.path = rom_path;
  if (entry->platform_id == "32x" || entry->platform_id == "dreamcast") maps::attach(view, library_dir_);
  if (!view.error.empty()) { show_message("The ROM could not be read", {view.error}); return false; }
  if (view.sha256 != entry->sha256) {
    show_message("The ROM file has changed", {"The file at this location no longer matches the game in the library (its SHA-256 differs).", "Use Locate ROM to choose the original file, or import the changed file as a different game."});
    return false;
  }
  // stored per-game options, then product-stated availability
  view.title = entry->title();
  // SEG-069-T002: a Master System game whose stored intent is Optimized must not be built as Compatibility only because the asynchronous
  // capability probe has not answered yet: wait for the product's statement (the worker is already running it; the result is memoized).
  if (view.platform_id == "master-system" && entry->aot_policy == "optimized" && sms_probe_.valid()) {
    sms_optimized_available_ = sms_probe_.get();
    request_status_refresh();
  }
  view.sms_optimized_available = sms_optimized_available_;
  if (view.platform_id == "master-system") { if (!entry->mapper.empty()) view.mapper = entry->mapper; if (view.sms_optimized_available) view.aot_policy = entry->aot_policy; }
  if (view.supports_optimized() && view.platform_id == "genesis") { view.aot_policy = entry->aot_policy; view.aot_model = "gen2"; }  // Genesis Optimized is always the gen2 model
  if (view.platform_id == "genesis") {
    // SEG-122-T009: this file's digest was just verified, so its recognition describes this game; an explicit choice still wins. A patch never takes part: it is not read here.
    entry->cartridge_examined = true;
    if (apply_cartridge_finding(*entry, finding_of(view))) save_catalog();
    view.mapper = entry->mapper;
  }
  if (view.supports_hint_alias_discovery()) view.hint_alias_discovery = entry->hint_alias_discovery;
  if (view.supports_region()) view.region = entry->region;
  {  // SEG-122: the selected variant. The ROM file itself stays the original; a Patched variant is materialized by the build from the installed package.
    const RomView variant = view_from_entry(*entry);
    view.patch_identity = variant.patch_identity;
    view.patch_package = variant.patch_package;
    view.patch_target_sha256 = variant.patch_target_sha256;
    view.patch_native_source_sha256 = variant.patch_native_source_sha256;
    view.patch_native_abi = variant.patch_native_abi;
    view.patch_native_caps = variant.patch_native_caps;
    view.patch_native_approved = variant.patch_native_approved;
    view.patch_label = variant.patch_label;
    view.patch_widescreen = variant.patch_widescreen;
    view.patch_side_style = variant.patch_side_style;
    view.patch_options = variant.patch_options;
    view.luau_identity = variant.luau_identity;   // SEG-143-T008: a selected schema 3 mod
    view.luau_package = variant.luau_package;
    view.luau_members = variant.luau_members;
    view.luau_effective_sha256 = variant.luau_effective_sha256;
    view.luau_native = variant.luau_native;
    view.luau_data = variant.luau_data;
    view.luau_approved = variant.luau_approved;
    view.luau_pin = variant.luau_pin;
    view.luau_label = variant.luau_label;
    view.recomp_map = variant.recomp_map;   // ADR 0383
    view.recomp_map_sha256 = variant.recomp_map_sha256;
    if (view.patched()) {
      std::error_code pec;
      if (!fs::is_regular_file(view.patch_package, pec)) { show_message("The mod file is missing", {"The mod that is on cannot be found in the library, so it cannot be installed.", "Turn on the original game in the Mods tab, or add the mod file again."}); return false; }
    }
  }
  if (view.needs_mapper()) { show_message("Declare the cartridge mapper", {"The Master System header never identifies the mapper, so it is not guessed.", "Choose Sega mapper or ROM only (32 KiB) in the game's build options."}); return false; }
  const fs::path dir = entry_dir(view, layout_);
  const std::string key = u8s(dir.filename());
  if (!busy_.try_begin_build(key)) { toast("Cleanup is running; try again in a moment.", true); return false; }
  job_view_ = view;
  job_ = std::make_unique<BuildJob>(view, layout_);
  job_id_ = id;
  job_key_ = key;
  job_restart_after_ = restart_after;
  failures_.erase(id);
  diagnostics_.erase(id);
  trace(std::string("build=started mode=") + (view.optimized() ? "optimized" : "compatibility") + (view.patched() ? " variant=patched" : " variant=vanilla"));
  return true;
}

fs::path App::build_live_log(const std::string &id) const {
  const auto partial_log = [](const fs::path &entry) { return entry.parent_path() / (u8s(entry.filename()) + ".partial") / "build.log"; };
  if (scd_build_ && scd_build_id_ == id) return scd_build_->log_file(false);
  if (job_ && job_id_ == id) return partial_log(job_->entry());
  return {};
}

void App::dequeue_build(const std::string &id) {
  // A queued entry owns nothing yet (no process, no folder), so removing it touches nothing but the FIFO.
  if (!build_queue_.remove(id)) return;
  if (play_after_build_ == id) play_after_build_.clear();  // a withdrawn Install & play never launches
  if (const LibraryEntry *e = catalog_.find_id(id)) toast("Removed from the build queue: " + e->title() + ".");
  trace("build=dequeued");
}

void App::cancel_build(const std::string &id) {
  if (!is_building(id) || is_stopping(id)) return;  // a second request while stopping is ignored
  if (scd_build_ && scd_build_id_ == id) {
    trace("build=cancel_requested platform=sega-cd");
    if (scd_build_->request_cancel()) toast("Stopping the build...");
    else toast("The build has just finished; it was not cancelled.");
    return;
  }
  trace("build=cancel_requested");
  if (cancel_map_lookup(id)) return;
  if (job_->request_cancel()) {
    // The cancelled attempt must not auto-continue into a play or a restart.
    restart_pending_ = false;
    job_restart_after_ = false;
    resume_id_.clear();
    toast("Stopping the build...");
  } else {
    toast("The build has just finished; it was not cancelled.");
  }
}

void App::stop_or_dequeue_build(const std::string &id) {
  if (is_building(id)) cancel_build(id);
  else if (is_queued(id)) dequeue_build(id);
}

void App::request_prepare(const std::vector<std::string> &ids) {
  for (const auto &id : ids) request_build(id);
}

void App::prepare_and_play(const std::string &id) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || entry->platform_id == "sega-cd") return;  // a Sega CD game keeps its own Play flow
  if (!can_build(*entry, status_of(id))) return;
  play_after_build_ = id;
  notices_.erase(id);
  request_build(id);
  trace("prepare_and_play=requested");
}

std::string App::main_action_label(const LibraryEntry &entry, const StatusInfo &info) const {
  const std::string &id = entry.id();
  if (is_stopping(id)) return "Stopping...";
  if (is_building(id)) return "Cancel";
  if (is_queued(id)) return "Cancel";
  if (info.rom_missing && !info.runnable() && !info.sega_cd) return "Find game file";
  if (info.runnable()) return "Play";
  if (info.bios_missing) return "Add BIOS";
  if (!info.sega_cd && entry.platform_id == "master-system" && entry.mapper.empty() && entry.mapper_manifest_sha256.empty()) return "Choose mapper";   // required, never guessed: on the game's page
  if (info.sega_cd) {   // SEG-150-T005: the same state words as every other game; the BIOS / disc diagnostics and Locate actions live on the game's page
    const bool program_problem = info.scd.state == scd::State::no_program || info.scd.state == scd::State::headless_only || info.scd.state == scd::State::stale || info.scd.state == scd::State::mismatched;
    if (program_problem && can_build(entry, info)) return failures_.count(id) != 0 ? "Retry" : "Install";
    return "Details";
  }
  if (!can_build(entry, info)) return "Details";
  switch (info.status) {
    case GameStatus::failed: return "Retry";
    case GameStatus::stale:
    case GameStatus::metadata_only:
    case GameStatus::playable_older: return "Install";
    default: return "Install & play";
  }
}

void App::run_main_action(const std::string &id) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  const StatusInfo &info = status_of(id);
  const std::string label = main_action_label(*entry, info);
  if (label == "Cancel") stop_or_dequeue_build(id);
  else if (label == "Find game file") browse_locate(id);
  else if (label == "Add BIOS") { play_after_build_ = id; saturn_ask_firmware(id, true); }
  else if (label == "Play") { if (can_play(info)) play(id); }
  else if (label == "Retry" || label == "Install") { notices_.erase(id); request_build(id); }
  else if (label == "Install & play") prepare_and_play(id);
  else if (label == "Details" || label == "Choose mapper") open_details(id);
}

void App::request_build(const std::string &id) {
  if (is_building(id) || is_queued(id)) return;
  if (build_running() || !build_queue_.empty() || maintenance_active() || scd_import_job_.valid() || modal_.kind == Modal::Kind::import_saves) {   // the question about the saves comes first
    build_queue_.push(id);
    if (const LibraryEntry *e = catalog_.find_id(id)) toast("Queued: " + e->title() + " (build " + std::to_string(build_count()) + ").");
    return;
  }
  start_build(id);
}

App::Badge App::badge_for(const LibraryEntry &entry, const StatusInfo &info) const {
  if (is_building(entry.id())) return {is_stopping(entry.id()) ? "Stopping" : "Installing", ui::col::warn, true};
  if (is_queued(entry.id())) return {"Queued", ui::col::info, false};
  if (info.sega_cd && game_ && game_id_ == entry.id()) return {"Running", ui::col::ok, false};
  if (info.rom_missing && !info.runnable() && !info.sega_cd) return {"Game file missing", ui::col::warn, false};
  if (!info.runnable() && !info.sega_cd && entry.platform_id == "master-system" && entry.mapper.empty() && entry.mapper_manifest_sha256.empty()) return {"Needs a mapper choice", ui::col::warn, false};
  if (info.bios_missing && !info.runnable()) return {"BIOS needed", ui::col::warn, false};
  // The user-facing words (the library and the Game page): the technical labels of status_label() (script `expect status=`) say Built / rebuild.
  std::string label = status_label(info);
  if (label == "Not built" || label == "Metadata only") label = "Not installed";
  else if (label == "Needs rebuild") label = "Needs update";
  else if (label == "Ready" && info.map_update) return {"Update available", ui::col::warn, false};
  else if (label == "Build failed") label = "Failed";
  else if (label.rfind("Playable (older ", 0) == 0) label = "Older version";   // short on purpose: the compact library card must not cut the state
  return {label, status_color(info), false};
}

void App::finish_build() {
  job_->wait();
  const bool ok = job_->succeeded();
  const std::string message = job_->message();
  const fs::path entry_path = job_->entry();
  const BuildOutcome outcome = job_->outcome();
  busy_.end_build(job_key_);
  const std::string id = job_id_;
  const bool restart = job_restart_after_;
  job_.reset();
  job_id_.clear();
  LibraryEntry *entry = catalog_.find_id(id);
  if (outcome == BuildOutcome::cancelled) {
    // Neither a success nor a failure: no failure record, no diagnostics, no restart/autoplay continuation; the game keeps its prior state.
    restart_pending_ = false;
    if (play_after_build_ == id) play_after_build_.clear();   // a cancelled Install & play never launches
    failures_.erase(id);
    diagnostics_.erase(id);
    last_build_outcome_ = "cancelled";
    trace("build=cancelled");
    request_status_refresh();
    request_scan();
    toast("Install cancelled.");
    if (autoplay_) {
      autoplay_pending_ = false;
      trace("final=cancelled");
      SDL_Event quit;
      quit.type = SDL_EVENT_QUIT;
      SDL_PushEvent(&quit);
    }
    return;
  }
  last_build_outcome_ = ok ? "ok" : "failed";
  if (ok) {
    if (entry != nullptr) {
      BuildRecord record;
      record.key = u8s(entry_path.filename());
      record.variant = job_view_.variant_id();
      record.built_at = now_seconds();
      record.mode = job_view_.optimized() ? "optimized" : "compatibility";
      record.version = SEGARECOMP_LAUNCHER_VERSION;
      record.toolchain = std::string("zig ") + SEGARECOMP_ZIG_VERSION;
      catalog_.record_build(*entry, record);
      save_catalog();
      toast(entry->title() + " is ready to play.");
    }
    request_status_refresh();
    request_scan();
    // Post-build cleanup is DEFERRED work, retained until it has run: it needs the maintenance guard, which is unavailable while any game runs
    // (the UI lets you play another game during a build). pump_cleanup() performs it, then the keep-last-N policy, strictly in that order.
    if (!settings_.keep_old_artifacts || settings_.cleanup.mode == "intermediates") pending_cleanup_ids_.insert(id);
    if (settings_.cleanup.mode == "keep_last_n" || settings_.cleanup.mode == "soft_limit") policy_eval_pending_ = true;
    if (restart) { restart_pending_ = false; launch(id, true); }
    else if (play_after_build_ == id) {
      // Install & play: one launch, and only from a build that is valid for the game's CURRENT identity right now (launch() would otherwise fall back to an older build).
      play_after_build_.clear();
      const LibraryEntry *again = catalog_.find_id(id);
      const RomView now_view = again != nullptr ? view_for(*again) : RomView{};
      if (again != nullptr && entry_ready_for(entry_dir(now_view, layout_), now_view, layout_) && !game_) { trace("prepare_and_play=launching"); launch(id, false); }
      else { trace("prepare_and_play=not_launched"); toast("Installed, but not started: another game is running, or this one changed meanwhile.", true); }
    }
  } else {
    if (play_after_build_ == id) play_after_build_.clear();   // a failed build never launches
    failures_[id] = message;
    const fs::path failed_dir = entry_path.parent_path() / (u8s(entry_path.filename()) + ".failed");
    diagnostics_[id] = (restart ? notices_[id] + "\nThe new build then failed:\n" : std::string()) + read_tail(failed_dir / "build.log", 24000);
    trace(std::string("build=failed restart_pending=") + (restart ? "1" : "0") + " message=" + message);
    restart_pending_ = false;
    if (restart) resume_id_.clear();   // the retry did not happen: a later install must not resume by itself
    request_status_refresh();
    request_scan();
    toast((catalog_.find_id(id) != nullptr ? catalog_.find_id(id)->title() + ": install failed. " : std::string("Install failed. ")) + message, true);
  }
}

bool App::launch(const std::string &id, bool restarted) {
  LibraryEntry *entry = catalog_.find_id(id);
  const NetPlay online = std::exchange(netplay_, NetPlay::no);   // ADR 0427
  if (entry == nullptr || game_) return false;
  if (entry->platform_id == "sega-cd") { scd_play(id, 0); return true; }  // SEG-078-T002: verified program, not a cache entry
  RomView view = view_for(*entry);
  bool record_changed = false;
  if (const std::string refusal = prepare_variant_launch(*entry, view, &record_changed); !refusal.empty()) { failures_[id] = refusal; diagnostics_[id] = refusal; return false; }
  if (record_changed && !catalog_.read_only()) save_catalog();   // a record stored by an earlier release was corrected from its verified package; saved once, never rewritten when unchanged
  fs::path dir = entry_dir(view, layout_);
  bool older_build = false;
  if (!entry_ready_for(dir, view, layout_)) {
    // Never start an executable that does not match the entry's current identity (stale, foreign or removed) -- except an earlier release's build that
    // is verified playable RIGHT NOW (not from the possibly outdated status list): it runs exactly as recorded, never relabelled as the current request.
    const OlderBuild older = view.luau_mod() ? OlderBuild{} : find_playable_older_build(*entry, u8s(dir.filename()), view.optimized() ? "optimized" : "compatibility", layout_, cache_root() / "games", view.patch_identity);   // a schema 3 mod has no earlier-release fallback
    if (!older.playable) {
      show_message("This build cannot be played", {"The stored build no longer matches this game's current identity (a different release, option set or a removed build).",
                                                   older.candidate_seen ? "An earlier build cannot be used: " + older.reason + "." : std::string("There is no earlier build to fall back on."), "Update the game to play it."});
      request_status_refresh();
      return false;
    }
    if (online != NetPlay::no) {   // it may not know online play, or not play it like the other computer does
      show_message("Update the game first", {"This game was built by an earlier version. Both computers need the same version of Segarecomp, and the game built with it, to play together."});
      return false;
    }
    dir = older.dir;
    older_build = true;
    trace("run=older_build version=" + (older.version.empty() ? std::string("unknown") : older.version) + " mode=" + older.mode);
  }
  const std::string key = u8s(dir.filename());
  if (!busy_.try_begin_run(key)) { toast("Cleanup is running; try again in a moment.", true); return false; }
  sv_diag_yield_exclusive_devices(diag_);  // a libusb-driven controller can be opened by one process only: free it for the game
  std::vector<std::pair<std::string, std::string>> session_env;   // SEG-146-T006: --record / --replay of the shared session recorder (Genesis only), via the environment the viewer reads
  if (entry->platform_id == "genesis" && (session_record_ || !session_replay_.empty())) {
    if (!session_replay_.empty()) {
      session_env.emplace_back("SEGARECOMP_REPLAY", u8s(session_replay_));
      if (session_allow_variant_) session_env.emplace_back("SEGARECOMP_ALLOW_VARIANT", "1");
      trace(std::string("session=replay allow_variant=") + (session_allow_variant_ ? "1" : "0"));
    } else {
      std::error_code ec;
      fs::create_directories(session_dir(*entry), ec);
      session_env.emplace_back("SEGARECOMP_RECORD", u8s(session_dir(*entry) / ("session-" + std::to_string(static_cast<long long>(std::time(nullptr))) + ".rec")));
      trace("session=record");
    }
  }
  if (online != NetPlay::no && entry->platform_id == "genesis") {
    session_env.clear();   // never recorded
    if (online == NetPlay::host) session_env.emplace_back("SEGARECOMP_NET_HOST", "0");
    else session_env.emplace_back("SEGARECOMP_NET_JOIN", online_address_);
    if (online_code_[0] != '\0') session_env.emplace_back("SEGARECOMP_NET_CODE", online_code_);
    trace(online == NetPlay::host ? "online=host" : "online=join");
  }
  const bool playing = online == NetPlay::join ? false : online == NetPlay::host || (!session_record_ && session_replay_.empty());   // a recording or a replay is not a session to time or resume
  session_replay_.clear();
  if (playing) {
    session_env.emplace_back("SEGARECOMP_AUTO_SAVE", "1");
    if (resume_id_ == id && (entry->resume_key == key || entry->resume_key == stop_moment_key(*entry))) session_env.emplace_back("SEGARECOMP_RESUME", "1");
  }
  resume_id_.clear();
  std::vector<std::string> arguments;
  if (view.platform_id == "saturn") {   // ADR 0390: the BIOS image and the data track the build kept; no instruction budget: the game runs until its window is closed
    const fs::path save = saturn::save_file(library_dir_, view.sha256, view.luau_identity);
    std::error_code ec;
    fs::create_directories(save.parent_path(), ec);
    fs::remove_all(fs::path(save).concat(".writing"), ec);   // left by a run that was killed while saving; the save itself is replaced only by a complete one
    arguments = {u8s(view.firmware), u8s(dir / "disc.track"), "--clock-set", "--backup=" + u8s(save)};
    if (view.automatic_map) arguments.push_back("--found=" + u8s(view.found_folder));
  }
  if (view.platform_id == "dreamcast") arguments = {u8s(view.path), "--instruction-budget", "0"};   // ADR 0432: the disc itself; played until the window is closed
  if (view.platform_id == "32x") {   // ADR 0421: the cartridge itself (the program holds only its code) and its battery memory; played until the window is closed
    const fs::path save = s32x_save_file(view);
    std::error_code ec;
    fs::create_directories(save.parent_path(), ec);
    arguments = {u8s(view.path), "--instruction-budget", "0", "--save", u8s(save)};
  }
  game_ = std::make_unique<GameRun>(view, layout_, entry_executable(dir), dir / "run.log", arguments, session_env, older_build);
  if (!game_->started()) {
    sv_diag_reclaim_exclusive_devices(diag_);
    busy_.end_run(key);
    game_.reset();
    failures_[id] = "The game could not be started.";
    diagnostics_[id] = failures_[id];
    request_status_refresh();
    return false;
  }
  game_id_ = id;
  game_key_ = key;
  game_dir_ = dir;
  session_started_ = playing ? SDL_GetTicks() : 0;
  ran_key_ = key;
  game_view_ = view;
  game_report_ = read_policy_report(dir);
  restarted_this_play_ = restarted;
  failures_.erase(id);
  trace(std::string("run=started mode=") + effective_mode(game_report_) + " restarted=" + (restarted ? "1" : "0") + " requested=" + (view.optimized() ? "optimized" : "compatibility") +
        " label=" + running_label(game_report_, restarted));
  return true;
}

void App::finish_run() {
  reload_viewer_settings();
  if (game_is_scd_) { scd_finish_run(); return; }
  const int exit_code = game_->exit_code();
  const std::string id = game_id_;
  const RomView ran = game_view_;
  const PolicyReport report = game_report_;
  const RomView running = running_view(ran, report);
  const std::string missing = missing_code_stop(running, exit_code, game_dir_ / "run.log");
  const bool moment = !missing.empty() && session_started_ != 0 && run_log_saved_auto_state(game_dir_ / "run.log");
  game_.reset();
  sv_diag_reclaim_exclusive_devices(diag_);
  busy_.end_run(game_key_);
  game_id_.clear();
  trace("run=exited code=" + std::to_string(exit_code) + " mode=" + effective_mode(report));
  LibraryEntry *entry = catalog_.find_id(id);
  const std::string verdict = !missing.empty() ? "unadmitted_pc" : (exit_code == 0 ? "clean" : "failed");
  if (entry != nullptr) {
    catalog_.record_run(*entry, exit_code, verdict, now_seconds());
    end_session(*entry, game_dir_ / "run.log");
    if (moment) entry->resume_key = stop_moment_key(*entry);
    save_catalog();
  }
  {  // SEG-131: the player's data. Nothing here claims a save that did not happen.
    const SaveOutcome saved = read_save_outcome((game_dir_.empty() && entry != nullptr ? entry_dir(view_for(*entry), layout_) : game_dir_) / "run.log");
    trace(std::string("save=") + (saved.load_refused ? "load_refused" : saved.committed ? "stored" : saved.commit_failed ? "kept_previous" : "none"));
    if (saved.load_refused) {
      failures_[id] = "The game was not started: its save file was refused (" + saved.detail + "). The file was left untouched.";
      diagnostics_[id] = "The save data of this game could not be used and was not changed. Fix or move it away: " + saved.detail;
      request_status_refresh();
      return;
    }
    if (saved.commit_failed) toast("Your game data could not be saved (" + saved.detail + "). The previous save was kept.", true);
    else if (saved.not_saved) toast("This session ended without being saved (the game stopped). Your previous save was kept.", true);
    else if (saved.committed && exit_code == 0) toast("Save data stored.");
  }
  if (!missing.empty() && entry != nullptr) {
    diagnostics_[id] = read_tail(game_dir_ / "run.log", 24000);
    offer_retry(*entry, retry_offer(running.optimized(), running.uses_map()), missing, moment);
    request_status_refresh();
    return;
  }
  if (exit_code == 0) { request_status_refresh(); return; }
  failures_[id] = "The game stopped unexpectedly.";
  if (ran.automatic_map && saturn::found_programs(ran.found_folder) > ran.found_programs)   // another key now: Play builds it again
    failures_[id] = "The game reached a program it unpacks from its disc, which the build did not know. It is known now: play again to rebuild with it.";
  diagnostics_[id] = read_tail((game_dir_.empty() ? entry_dir(view_for(*entry), layout_) : game_dir_) / "run.log", 24000);
  trace("state=failed reason=game_stopped_unexpectedly");
  request_status_refresh();
}

// ---------------------------------------------------------------- frame

void App::process_events(bool &running) {
  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    sv_diag_event(diag_, &event);
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) sv_diag_release(diag_);
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (event.type == SDL_EVENT_QUIT) running = false;
    if (event.type == SDL_EVENT_DROP_BEGIN) dragging_ = true;
    if (event.type == SDL_EVENT_DROP_COMPLETE) dragging_ = false;
    if (event.type == SDL_EVENT_DROP_FILE && event.drop.data != nullptr) {
      std::vector<std::string> one{event.drop.data};
      receive_files(std::move(one));
    }
  }
}

void App::update_jobs() {
  {
    std::vector<DialogEvent> events;
    { std::lock_guard<std::mutex> lock(dialog_mutex_); events.swap(dialog_events_); }
    for (auto &e : events) {
      if (!e.error.empty() && e.paths.empty()) {
        // No native chooser is available (no portal under WSL, a minimal desktop): the built-in picker does the same job.
        if (e.purpose == "import" || e.purpose == "locate" || e.purpose == "cover" || e.purpose == "patch" || e.purpose == "mod_check" || e.purpose == "data_folder" || e.purpose == "saturn_firmware" || e.purpose.rfind("scd_", 0) == 0) { toast("The system file chooser is not available; using the built-in picker."); open_picker(e.purpose, e.key); continue; }
        show_message("The file picker could not be opened", {"SDL: " + e.error, "On Linux this usually means no file-chooser service (XDG Desktop Portal) is available - common under WSL/WSLg.", "Drop the file onto this window instead."});
        continue;
      }
      if (e.purpose == "import" || e.purpose == "import_folder") receive_files(e.paths);
      else if (e.purpose == "saturn_firmware" && !e.paths.empty()) saturn_firmware_chosen(e.key, e.paths[0]);
      else if (e.purpose == "data_folder" && !e.paths.empty()) data_move_set_destination(from_u8(e.paths[0]));
      else if (e.purpose == "mod_check" && !e.paths.empty()) check_mod_file(e.paths[0]);
      else if (e.purpose == "patch" && !e.paths.empty()) patch_chosen(e.key, e.paths[0]);
      else if (e.purpose.rfind("scd_", 0) == 0) scd_dialog_result(e.purpose, e.key, e.paths);
      else if (e.purpose == "locate" && !e.paths.empty()) {
        const RomView view = inspect_rom_or_zip(from_u8(e.paths[0]), layout_, library_dir_ / "roms");
        LibraryEntry *entry = catalog_.find_id(e.key);
        if (entry == nullptr) continue;
        if (!view.error.empty()) show_message("The file could not be read", {view.error});
        else if (!catalog_.relocate(*entry, view.path, view.sha256)) show_message("That is a different ROM", {"The chosen file does not match this game (its SHA-256 differs).", "Pick the original file, or import it as a separate game."});
        else { save_catalog(); request_status_refresh(); toast("ROM location updated."); }
      } else if (e.purpose == "cover" && !e.paths.empty()) {
        LibraryEntry *entry = catalog_.find_id(e.key);
        if (entry == nullptr) continue;
        const CoverImport result = import_cover(from_u8(e.paths[0]), covers_dir_, entry->sha256);
        if (!result.ok) show_message("That image cannot be used", {result.error});
        else {
          if (!entry->cover.empty() && entry->cover != result.file_name) remove_cover_file(covers_dir_, entry->cover);
          entry->cover = result.file_name;
          if (auto it = cover_cache_.find(result.file_name); it != cover_cache_.end()) { if (it->second) SDL_DestroyTexture(it->second); cover_cache_.erase(it); }
          cover_missing_.erase(result.file_name);
          save_catalog();
          toast("Cover updated.");
        }
      }
    }
  }
  poll_status_refresh();
  poll_scan();
  poll_import();
  poll_scd_inspect();
  scd_poll();
  poll_maintenance();
  poll_data_move();
  poll_cover_download();
  poll_catalog();
  poll_news();
  poll_mod_check();
  pump_dropped_mods();
  if (!cover_job_.valid() && !auto_cover_pending_.empty()) {
    std::vector<std::string> ids;
    ids.swap(auto_cover_pending_);
    ids.erase(std::remove_if(ids.begin(), ids.end(), [this](const std::string &id) { const LibraryEntry *e = catalog_.find_id(id); return e == nullptr || !e->cover.empty(); }), ids.end());
    if (!ids.empty()) start_cover_download(ids, true);
  }
  if (sms_probe_.valid() && sms_probe_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    sms_optimized_available_ = sms_probe_.get();
    request_status_refresh();
  }
  poll_map_lookup();
  poll_map_list();
  if (job_ && job_->finished()) finish_build();
  if (game_ && game_->poll()) finish_run();
  pump_cleanup();
  scd_pump_save_offers();
  if (!build_running() && !scd_import_job_.valid() && !build_queue_.empty() && !maintenance_active() && modal_.kind == Modal::Kind::none) {
    const std::string next = build_queue_.pop_front();
    start_build(next);
  }
  // Automation: answer the recovery sheet of an autoplayed game (tests).
  if (const char *choice = autoplay_ && modal_.kind == Modal::Kind::recovery ? SDL_getenv("SEGARECOMP_AUTOPLAY_RECOVERY") : nullptr) retry_after_stop(choice);
  // Automation: press Play once the selected game is ready (building first when there is no matching build); quit when the run is over.
  if (autoplay_ && !status_pending_ && !detail_id_.empty() && !build_running() && !game_ && !maintenance_active() && !restart_pending_) {
    const StatusInfo &info = status_of(detail_id_);
    const LibraryEntry *entry = catalog_.find_id(detail_id_);
    if (autoplay_pending_) {
      if (info.status == GameStatus::ready) {
        autoplay_pending_ = false;
        autoplay_started_ = true;
        trace(std::string("autoplay=press mode=") + (entry != nullptr && view_for(*entry).optimized() ? "optimized" : "compatibility"));
        launch(detail_id_, false);
      } else if (!autoplay_build_tried_) {
        autoplay_build_tried_ = true;
        trace(std::string("autoplay=build mode=") + (entry != nullptr && view_for(*entry).optimized() ? "optimized" : "compatibility"));
        if (!start_build(detail_id_)) { trace("state=failed reason=build_not_started"); autoplay_pending_ = false; autoplay_started_ = true; }
      } else if (failures_.count(detail_id_) != 0) {
        autoplay_pending_ = false;  // the build failed: report it as the final state
        autoplay_started_ = true;
      }
    } else if (autoplay_started_) {
      const bool failed = failures_.count(detail_id_) != 0;
      const RomView view = entry != nullptr ? view_for(*entry) : RomView{};
      const PolicyReport report = entry != nullptr ? read_policy_report(entry_dir(view, layout_)) : PolicyReport{};
      trace(std::string("final=") + (failed ? "failed" : "ready") + " mode=" + (view.optimized() ? "optimized" : "compatibility") + " restarted=" + (restarted_this_play_ ? "1" : "0") + " entry_requested=" + report.requested +
            " effective=" + effective_mode(report));
      autoplay_started_ = false;
      SDL_Event quit;
      quit.type = SDL_EVENT_QUIT;
      SDL_PushEvent(&quit);
    }
  }
}

const char *App::page_name() const {
  switch (page_) {
    case Page::library: return "library";
    case Page::details: return "details";
    case Page::import_page: return "import";
    case Page::storage: return "storage";
    case Page::settings: return "settings";
    case Page::data_location: return "data_location";
    case Page::catalog: return "catalog";
  }
  return "?";
}

// Test seam: the screen rectangle of the item that has navigation focus ("x,y,w,h", window units), "-" when none.
static std::string nav_rect_text() {
  const ImGuiContext &g = *ImGui::GetCurrentContext();
  if (g.NavWindow == nullptr || g.NavId == 0) return "-";
  const ImRect r = g.NavWindow->NavRectRel[g.NavLayer];
  char buffer[96];
  std::snprintf(buffer, sizeof(buffer), "%d,%d,%d,%d", static_cast<int>(g.NavWindow->Pos.x + r.Min.x), static_cast<int>(g.NavWindow->Pos.y + r.Min.y), static_cast<int>(r.GetWidth()), static_cast<int>(r.GetHeight()));
  return buffer;
}

// One command per few frames. Commands: `key <Tab|Return|Escape|Down|Up|Left|Right|Space|F>` (F with Ctrl), `text <string>`, `frames <n>`,
// `pad_attach`, `pad <south|east|dpad_up|dpad_down|dpad_left|dpad_right|start|back> [down|up]`, `expect page=<name>`, `expect visible=<n>`, `expect modal=<0|1>`, `quit`.
void App::run_script() {
  if (script_at_ >= script_.size()) return;
  if (script_wait_ > 0) { --script_wait_; return; }
  const std::string line = script_[script_at_++];
  script_wait_ = 4;
  std::string cmd = line.substr(0, line.find(' ')), arg = line.find(' ') == std::string::npos ? std::string() : line.substr(line.find(' ') + 1);
  const auto push_key = [&](SDL_Scancode sc, bool down, SDL_Keymod mod = SDL_KMOD_NONE) {
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.common.timestamp = SDL_GetTicksNS();
    e.key.windowID = SDL_GetWindowID(window_);
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, mod, false);
    e.key.mod = mod;
    e.key.down = down;
    SDL_PushEvent(&e);
  };
  if (cmd == "key") {
    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
    SDL_Keymod mod = SDL_KMOD_NONE;
    if (arg == "Tab") sc = SDL_SCANCODE_TAB; else if (arg == "Return") sc = SDL_SCANCODE_RETURN; else if (arg == "Escape") sc = SDL_SCANCODE_ESCAPE;
    else if (arg == "Down") sc = SDL_SCANCODE_DOWN; else if (arg == "Up") sc = SDL_SCANCODE_UP; else if (arg == "Left") sc = SDL_SCANCODE_LEFT;
    else if (arg == "Right") sc = SDL_SCANCODE_RIGHT; else if (arg == "Space") sc = SDL_SCANCODE_SPACE; else if (arg == "Menu") sc = SDL_SCANCODE_APPLICATION; else if (arg == "F") { sc = SDL_SCANCODE_F; mod = ImGui::GetIO().ConfigMacOSXBehaviors ? SDL_KMOD_LGUI : SDL_KMOD_LCTRL; }  // the shortcut modifier: Cmd on macOS (ImGui swaps Ctrl/Cmd), Ctrl elsewhere
    if (sc == SDL_SCANCODE_UNKNOWN) { trace("script=unknown_key " + arg); return; }
    const SDL_Scancode mod_key = mod == SDL_KMOD_LGUI ? SDL_SCANCODE_LGUI : SDL_SCANCODE_LCTRL;
    if (mod != SDL_KMOD_NONE) push_key(mod_key, true, mod);
    push_key(sc, true, mod);
    script_key_up_.push_back({frame_ + 2, static_cast<int>(sc)});
    if (mod != SDL_KMOD_NONE) script_key_up_.push_back({frame_ + 3, static_cast<int>(mod_key)});
  } else if (cmd == "text") {
    SDL_Event e;
    SDL_zero(e);
    e.type = SDL_EVENT_TEXT_INPUT;
    e.common.timestamp = SDL_GetTicksNS();
    e.text.windowID = SDL_GetWindowID(window_);
    static std::string keep;
    keep = arg;
    e.text.text = keep.c_str();
    SDL_PushEvent(&e);
  } else if (cmd == "frames") {
    script_wait_ = std::max(1, std::atoi(arg.c_str()));
  } else if (cmd == "pad_attach") {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Script Pad";
    script_pad_ = SDL_AttachVirtualJoystick(&desc);
    script_joy_ = script_pad_ != 0 ? SDL_OpenJoystick(script_pad_) : nullptr;
    script_wait_ = 20;
  } else if (cmd == "pad_detach") {
    if (script_joy_ != nullptr) { SDL_CloseJoystick(script_joy_); script_joy_ = nullptr; }
    if (script_pad_ != 0) { SDL_DetachVirtualJoystick(script_pad_); script_pad_ = 0; }
    script_wait_ = 12;
  } else if (cmd == "pad_raw_attach") {  // a joystick SDL has no gamepad mapping for (input diagnostics state B)
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_UNKNOWN;
    desc.naxes = 4;
    desc.nbuttons = 12;
    desc.vendor_id = 0x1234;
    desc.product_id = 0x0001;
    desc.name = "Script Raw Stick";
    script_pad_ = SDL_AttachVirtualJoystick(&desc);
    script_joy_ = script_pad_ != 0 ? SDL_OpenJoystick(script_pad_) : nullptr;
    script_wait_ = 20;
  } else if (cmd == "pad_lock") {  // SDL_OpenGamepad will fail for the next gamepad (input diagnostics state C)
    if (arg == "on") sv_diag_set_open_hook([](SDL_JoystickID) -> SDL_Gamepad * { SDL_SetError("simulated: the device is locked by another program"); return nullptr; });
    else sv_diag_set_open_hook(nullptr);
  } else if (cmd == "pad_axis" && script_joy_ != nullptr) {  // pad_axis <leftx|lefty|rightx|righty> <-32768..32767>
    const std::string name = arg.substr(0, arg.find(' '));
    const int value = std::atoi(arg.substr(arg.find(' ') + 1).c_str());
    const int axis = name == "leftx" ? SDL_GAMEPAD_AXIS_LEFTX : (name == "lefty" ? SDL_GAMEPAD_AXIS_LEFTY : (name == "rightx" ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_RIGHTY));
    SDL_SetJoystickVirtualAxis(script_joy_, axis, static_cast<Sint16>(value));
    script_wait_ = 2;
  } else if (cmd == "focus_card") {  // give card/row <n> of the visible list keyboard focus (then `key Return` activates it the normal way)
    const auto vis = visible_entries();
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    if (n < vis.size()) focus_card_request_ = vis[n]->id();
  } else if (cmd == "mouse_card" || cmd == "mouse_fav" || cmd == "mouse_play") {  // move the pointer to card <n>'s centre / favorite star / Play button
    const auto vis = visible_entries();
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    const auto &rects = cmd == "mouse_card" ? card_rects_ : (cmd == "mouse_fav" ? fav_rects_ : play_rects_);
    if (n < vis.size()) {
      if (const auto found = rects.find(vis[n]->id()); found != rects.end()) {
        script_mouse_ = found->second.GetCenter();
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.common.timestamp = SDL_GetTicksNS();
        e.motion.windowID = SDL_GetWindowID(window_);
        e.motion.x = script_mouse_.x;
        e.motion.y = script_mouse_.y;
        SDL_PushEvent(&e);
      } else trace("script=no_rect " + cmd + " " + arg);
    }
  } else if (cmd == "mouse_action") {  // SEG-109-T005: move the pointer to the centre of the open game's Play / Build / More button (then `click`)
    const auto found = std::find_if(details_layout_.begin(), details_layout_.end(), [&](const LayoutRect &item) { return item.name == arg; });
    if (found != details_layout_.end()) {
      const ImVec2 centre(details_origin_.x + found->rect.GetCenter().x, details_origin_.y + found->rect.GetCenter().y);
      script_mouse_ = centre;
      SDL_Event e;
      SDL_zero(e);
      e.type = SDL_EVENT_MOUSE_MOTION;
      e.common.timestamp = SDL_GetTicksNS();
      e.motion.windowID = SDL_GetWindowID(window_);
      e.motion.x = centre.x;
      e.motion.y = centre.y;
      SDL_PushEvent(&e);
    } else trace("script=no_rect mouse_action " + arg);
  } else if (cmd == "mode") {          // select the build mode of the open game as its tile would: compatibility | optimized | file_first
    if (LibraryEntry *e = catalog_.find_id(detail_id_)) {
      if (e->platform_id == "sega-cd") scd::select_build_mode(e->sega_cd, arg);
      else { e->aot_policy = arg == "optimized" ? "optimized" : "compatibility"; e->aot_model = e->platform_id == "master-system" ? "v1" : "gen2"; }
      save_catalog();
      request_status_refresh();
    }
  } else if (cmd == "advanced") {      // SEG-122-T009: open or close the "Advanced build options" expander of the open game (it lives on Game settings): 1 | 0
    show_advanced_ = arg == "1";
    if (arg == "1" && page_ == Page::details) set_details_tab(DetailsTab::settings);
  } else if (cmd == "details_tab") {   // T004: the Game page's tab, as its tab button would select it: overview | mods | settings | advanced
    set_details_tab(arg == "mods" ? DetailsTab::mods : arg == "settings" ? DetailsTab::settings : arg == "advanced" ? DetailsTab::advanced : DetailsTab::overview);
  } else if (cmd == "cartridge") {     // SEG-122-T009: select the cartridge hardware of the open game as its tile would: auto | standard | lock_on
    if (LibraryEntry *e = catalog_.find_id(detail_id_)) { select_cartridge(*e, arg == "lock_on" ? 2 : (arg == "standard" ? 1 : 0)); save_catalog(); request_status_refresh(); }
  } else if (cmd == "report") {        // trace the measured storage of the open game
    const EntryUsage *u = report_valid_ ? report_.find(detail_id_) : nullptr;
    trace(u != nullptr ? "storage total=" + std::to_string(u->total.total()) + " user=" + std::to_string(u->user_data) + " intermediates=" + std::to_string(u->intermediates) + " dirs=" + std::to_string(u->dirs.size())
                       : std::string("storage unavailable"));
  } else if (cmd == "click") {  // a left click at the pointer: press now, release a few frames later
    for (const bool down : {true, false}) {
      SDL_Event e;
      SDL_zero(e);
      e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
      e.common.timestamp = SDL_GetTicksNS();
      e.button.windowID = SDL_GetWindowID(window_);
      e.button.button = SDL_BUTTON_LEFT;
      e.button.down = down;
      e.button.clicks = 1;
      e.button.x = script_mouse_.x;
      e.button.y = script_mouse_.y;
      if (down) SDL_PushEvent(&e); else script_mouse_up_ = {frame_ + 3, e};
    }
  } else if (cmd == "build") {  // request a build of the open game (starts now or joins the FIFO)
    if (!detail_id_.empty()) request_build(detail_id_);
  } else if (cmd == "pad_seek" && script_joy_ != nullptr) {
    // pad_seek <focus-id-or-label> <dpad_down|dpad_up|dpad_left|dpad_right> [max presses]: press that D-pad direction until the control is focused. Real virtual-
    // gamepad button events only; it proves a control is reachable in that direction, and records `expect ok|FAIL seek=<target>`.
    std::istringstream words(arg);
    std::string target, dir;
    int limit = 40;
    words >> target >> dir >> limit;
    const std::string have_id = ui::focus_id, have_label = focus_label_;
    const bool here = have_id == target || have_label == target;
    static const std::pair<const char *, int> dirs[] = {{"dpad_down", SDL_GAMEPAD_BUTTON_DPAD_DOWN}, {"dpad_up", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpad_left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpad_right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}};
    int button = -1;
    for (const auto &d : dirs) if (dir == d.first) button = d.second;
    if (seek_left_ < 0) seek_left_ = limit;
    if (seek_pressed_) {  // release what the previous step pressed, then look again
      for (const auto &d : dirs) SDL_SetJoystickVirtualButton(script_joy_, d.second, false);
      seek_pressed_ = false;
      --script_at_;
      script_wait_ = 3;
    } else if (here) {
      trace("expect ok seek=" + target + " presses=" + std::to_string(limit - seek_left_));
      seek_left_ = -1;
    } else if (seek_left_ == 0 || button < 0) {
      trace("expect FAIL seek=" + target + " actual=" + (have_id.empty() ? have_label : have_id));
      seek_left_ = -1;
    } else {
      SDL_SetJoystickVirtualButton(script_joy_, button, true);
      --seek_left_;
      seek_pressed_ = true;
      --script_at_;
      script_wait_ = 2;
    }
  } else if (cmd == "play") {  // the Play action of the open game (does nothing when it cannot be played)
    if (!detail_id_.empty() && can_play(status_of(detail_id_))) play(detail_id_);
  } else if (cmd == "shot") {
    script_shot_ = arg;
  } else if (cmd == "page") {  // go to a page: library | import | storage | settings
    go(arg == "import" ? Page::import_page : arg == "storage" ? Page::storage : arg == "settings" ? Page::settings : Page::library);
  } else if (cmd == "review_bios") {  // SEG-150-T005: `<n> <path>`: choose this BIOS file for review item n, exactly as the chooser's result would
    const std::size_t sp = arg.find(' ');
    if (sp != std::string::npos) scd_review_choose_bios(static_cast<std::size_t>(std::atoi(arg.c_str())), from_u8(arg.substr(sp + 1)), {});
  } else if (cmd == "review_use_profile") {  // `<n> <k>`: use the k-th remembered BIOS for review item n (measured again first)
    const std::size_t sp = arg.find(' ');
    if (sp != std::string::npos) scd_review_use_profile(static_cast<std::size_t>(std::atoi(arg.c_str())), static_cast<std::size_t>(std::atoi(arg.c_str() + sp + 1)));
  } else if (cmd == "review_use_native") {  // SEG-154-T010: `<n>`: the Segarecomp firmware row's Use button of review item n
    scd_review_use_native(static_cast<std::size_t>(std::atoi(arg.c_str())));
  } else if (cmd == "review_locate_profile") {  // `<n> <k> <path>`: locate the k-th remembered BIOS at this path (it must be the same file)
    std::size_t sp = arg.find(' '), sp2 = sp == std::string::npos ? sp : arg.find(' ', sp + 1);
    if (sp2 != std::string::npos) {
      const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str())), k = static_cast<std::size_t>(std::atoi(arg.c_str() + sp + 1));
      if (n < review_.size() && review_[n].sega_cd && k < review_[n].scd.options.size()) scd_review_choose_bios(n, from_u8(arg.substr(sp2 + 1)), review_[n].scd.options[k].profile.sha256);
    }
  } else if (cmd == "scd_cancel") {  // the Cancel check button of the open game's program verification
    scd_cancel_ = true;
  } else if (cmd == "scd_inspect_cancel") {  // the Cancel button of the disc check
    scd_inspect_cancel_ = true;
  } else if (cmd == "wait_scd_inspect") {  // hold the script until the disc check has finished
    if (scd_inspect_job_.valid()) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "scd_attach") {  // "Import program..." for the open game, with this path
    if (!detail_id_.empty()) scd_dialog_result("scd_attach", detail_id_, {arg});
  } else if (cmd == "scd_verify") {  // "Verify again" for the open game
    if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr) scd_start_import(detail_id_, {}, {}, {}, e->selected_variant);
  } else if (cmd == "session_record") {  // SEG-146-T006: the Genesis "Record this session" switch
    session_record_ = arg == "on";
  } else if (cmd == "online_code") {  // ADR 0427: the Play Online card's fields and buttons
    std::snprintf(online_code_, sizeof online_code_, "%s", arg.c_str());
  } else if (cmd == "online_host" || cmd == "online_join") {
    if (cmd == "online_join") std::snprintf(online_address_, sizeof online_address_, "%s", arg.c_str());
    netplay_ = cmd == "online_host" ? NetPlay::host : NetPlay::join;
    if (!detail_id_.empty()) launch(detail_id_, false);
  } else if (cmd == "session_variant") {  // SEG-146-T006: "Allow another version" for replays
    session_allow_variant_ = arg == "on";
  } else if (cmd == "session_replay") {  // SEG-146-T006: replay the newest recording of the open Genesis game
    if (const LibraryEntry *e = detail_id_.empty() ? nullptr : catalog_.find_id(detail_id_)) {
      const auto recordings = session_recordings(*e);
      if (!recordings.empty() && e->platform_id == "genesis") { session_replay_ = recordings.front(); launch(detail_id_, false); }
      else trace("session=no_recording");
    }
  } else if (cmd == "scd_record") {  // the "Record this session" switch
    scd_record_ = arg == "on";
  } else if (cmd == "scd_replay") {  // replay the newest recording of the open game: `viewer` or `windowless`
    if (const LibraryEntry *e = detail_id_.empty() ? nullptr : catalog_.find_id(detail_id_)) {
      const auto recordings = scd_recordings(*e);
      if (!recordings.empty()) scd_play(detail_id_, arg == "windowless" ? 2 : 1, recordings.front());
      else trace("script=no_recording");
    }
  } else if (cmd == "scd_mode") {  // SEG-103-T007: select the build mode of the open Sega CD game: compatibility | file_first | optimized
    if (LibraryEntry *e = detail_id_.empty() ? nullptr : catalog_.find_id(detail_id_)) {
      if (e->platform_id == "sega-cd") { scd::select_build_mode(e->sega_cd, arg); save_catalog(); trace(std::string("scd=mode_selected mode=") + scd::selected_build_mode(e->sega_cd)); }
    }
  } else if (cmd == "scd_cartridge") {  // ADR 0372: the backup RAM cartridge setting of the open game: on | off
    scd_set_ram_cartridge(detail_id_, arg == "on");
  } else if (cmd == "wait_scd") {  // hold the script until no Sega CD check or program is running
    if (scd_import_job_.valid() || scd_launch_job_.valid() || scd_build_ || game_ || scd_mod_job_.valid() || scd_identify_job_.valid()) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "wait_play_end") {  // hold the script until no game is running
    if (game_) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "import_files") {  // SEG-150-T003: inspect these files (`;`-separated), exactly as a drop or the chooser's result would
    std::vector<std::string> paths;
    for (std::string rest = arg; !rest.empty();) {
      const std::size_t cut = rest.find(';');
      paths.push_back(rest.substr(0, cut));
      rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
    }
    receive_files(std::move(paths));
  } else if (cmd == "toast" || cmd == "toast_error") {   // round C: raise a notification as the product does (the toast seams then show what the user saw)
    toast(arg, cmd == "toast_error");
  } else if (cmd == "wait_import") {  // hold the script until the inspection has finished
    if (import_job_.valid()) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "review_toggle") {  // flip the selection of review item <n> (selectable items only)
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    if (n < review_.size() && review_[n].selectable()) review_[n].selected = !review_[n].selected;
  } else if (cmd == "review_mod_toggle") {  // flip "Install with its mod" of review item <n>
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    if (n < review_.size()) review_[n].with_mod = !review_[n].with_mod;
  } else if (cmd == "review_add") {      // the Add only button
    commit_review(false);
  } else if (cmd == "review_prepare") {  // the Add & install button
    commit_review(true);
  } else if (cmd == "review_decline") {  // Cancel on the review: nothing is added
    discard_review();
  } else if (cmd == "main_action") {     // the library card's main action of the game with this title (`n:<index>` = the n-th visible game)
    const auto vis = visible_entries();
    const LibraryEntry *target = nullptr;
    if (arg.rfind("n:", 0) == 0) { const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str() + 2)); if (n < vis.size()) target = vis[n]; }
    else for (const auto *e : vis) if (e->title() == arg) target = e;
    if (target != nullptr) { trace("main_action=" + main_action_label(*target, status_of(target->id()))); run_main_action(target->id()); }
  } else if (cmd == "cancel_build") {  // the Cancel build / Cancel action for the open game
    if (!detail_id_.empty()) stop_or_dequeue_build(detail_id_);
  } else if (cmd == "saturn_firmware") {  // the BIOS image chosen for the first Saturn game waiting for one (what the file chooser reports)
    for (const auto &e : catalog_.entries()) if (e.platform_id == "saturn") { saturn_firmware_chosen(e.id(), arg); break; }
  } else if (cmd == "wait_idle") {  // hold the script until no build is running or queued
    if (build_running() || scd_import_job_.valid() || !build_queue_.empty() || status_pending_ || maintenance_active()) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "wait_file") {  // hold the script until a file exists (at most ~20 s of frames)
    std::error_code ec;
    if (!fs::exists(fs::path(arg), ec) && ++script_wait_file_frames_ < 1200) { --script_at_; script_wait_ = 1; }
    else script_wait_file_frames_ = 0;
  } else if (cmd == "cover") {         // SEG-109-T005: choose a local cover image for the open game, exactly as the file chooser's result would
    if (!detail_id_.empty()) {
      std::lock_guard<std::mutex> lock(dialog_mutex_);
      dialog_events_.push_back(DialogEvent{"cover", detail_id_, {arg}, {}});
    }
  } else if (cmd == "patch_pick") {    // SEG-122: choose a .segapatch for the open game, exactly as the file chooser's result would
    if (!detail_id_.empty()) {
      std::lock_guard<std::mutex> lock(dialog_mutex_);
      dialog_events_.push_back(DialogEvent{"patch", detail_id_, {arg}, {}});
    }
  } else if (cmd == "recover") {   // a button of the recovery sheet: `recover without_map|compatibility|report|close`
    retry_after_stop(arg);
  } else if (cmd == "patch_confirm") {   // the confirm button of the open patch sheet: `patch_confirm` | `patch_confirm delete` (remove sheet: also delete the patched build)
    if (modal_.kind == Modal::Kind::remove_patch && arg == "delete") modal_.delete_cache = true;
    patch_modal_confirm();
  } else if (cmd == "patch_carry") {   // the "Copy your saves" box of the open install sheet: `patch_carry 0|1`
    modal_.carry_on = arg != "0";
  } else if (cmd == "patch_cancel") {   // the Cancel button of the open patch sheet
    if (modal_.kind == Modal::Kind::install_patch) trace(modal_.code_bearing ? "patch=declined_approval" : "patch=declined");
    if (modal_.kind == Modal::Kind::install_patch || modal_.kind == Modal::Kind::remove_patch) modal_ = Modal{};
  } else if (cmd == "patch_install_open") {   // the "Install patch..." button: opens the chooser
    if (!detail_id_.empty()) browse_patch(detail_id_);
  } else if (cmd == "scd_copy_saves") {   // the Copy... button of the open game's first "Saves of another version" row
    if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr)
      if (const std::vector<ScdSaveOffer> offers = scd_save_offers(*e); !offers.empty()) scd_ask_import_saves(detail_id_, offers.front());
  } else if (cmd == "variant") {       // select a variant of the open game as its tile would: vanilla | patched (the first installed patch) | patched=<n>
    if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr) {
      if (arg == "vanilla") select_variant(e->id(), std::string());
      else if (!e->patches.empty()) {
        const std::size_t n = arg.rfind("patched=", 0) == 0 ? static_cast<std::size_t>(std::max(0, std::atoi(arg.c_str() + 8))) : 0U;
        if (n < e->patches.size()) select_variant(e->id(), e->patches[n].identity);
      }
    }
  } else if (cmd == "mod_on" || cmd == "mod_off") {   // the Turn on / Turn off button of the n-th installed mod of the open game
    if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr)
      if (const std::size_t n = static_cast<std::size_t>(std::max(0, std::atoi(arg.c_str()))); n < e->patches.size()) { const std::string which = e->patches[n].identity; cmd == "mod_on" ? turn_on_mod(e->id(), which) : turn_off_mod(e->id(), which); }
  } else if (cmd == "patch_remove") {  // the Remove button of the n-th installed patch of the open game (opens the sheet)
    if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr) {
      const std::size_t n = static_cast<std::size_t>(std::max(0, std::atoi(arg.c_str())));
      if (n < e->patches.size()) ask_remove_patch(*e, e->patches[n].identity);
    }
  } else if (cmd == "scan") {          // a fresh storage measurement; `wait_scan` holds the script until it is done
    report_valid_ = false;
    request_scan();
  } else if (cmd == "wait_scan") {
    if (scanning_ || scan_again_ || !report_valid_) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "cleanup") {       // run the Storage plan of the open game (the plan the confirmation sheet would run): archive | failed | cache | intermediates | remove
    const LibraryEntry *e = catalog_.find_id(detail_id_);
    if (e != nullptr && report_valid_) {
      Plan plan;
      if (arg == "archive") plan = plan_archive(report_, {e->id()}, busy_);
      else if (arg == "failed") plan = plan_failed_partial(report_, false, busy_);
      else if (arg == "cache") plan = plan_zig_cache(report_, cache_dir_, busy_);
      else if (arg == "intermediates") plan = plan_intermediates(report_, {e->id()}, busy_);
      else if (arg == "remove") plan = plan_remove_from_library(report_, {e->id()}, true, busy_);
      trace("cleanup=" + arg + " items=" + std::to_string(plan.items.size()));
      run_plan(plan);
    } else trace("cleanup=refused");
  } else if (cmd == "scroll_page") {   // SEG-109-T005: scroll the current page (`end` = to the bottom)
    script_page_scroll_ = arg == "end" ? 1e9F : static_cast<float>(std::atof(arg.c_str()));
  } else if (cmd == "open_play_menu") {   // SEG-122: open the Play button's version dropdown of the open game
    script_open_play_menu_ = true;
  } else if (cmd == "open_more") {     // open the More menu of the open game
    script_open_more_ = true;
  } else if (cmd == "menu_items") {    // trace the items of the menu drawn in the previous frame
    std::string items;
    for (const auto &label : ui::menu_log) items += (items.empty() ? "" : "|") + label;
    trace("menu_items " + items);
  } else if (cmd == "layout") {        // trace where the Details page drew its sections and actions (relative to its origin)
    std::string text;
    for (const auto &item : details_layout_) {
      char rect[96];
      std::snprintf(rect, sizeof rect, "%s:%d,%d,%d,%d", item.name.c_str(), static_cast<int>(std::lround(item.rect.Min.x)), static_cast<int>(std::lround(item.rect.Min.y)),
                    static_cast<int>(std::lround(item.rect.GetWidth())), static_cast<int>(std::lround(item.rect.GetHeight())));
      text += (text.empty() ? "" : ";") + std::string(rect);
    }
    trace("layout " + text);
  } else if (cmd == "scroll_library") {
    library_scroll_ = static_cast<float>(std::atof(arg.c_str()));
    restore_library_scroll_ = true;
  } else if (cmd == "platform_filter") {
    platform_filter_ = std::atoi(arg.c_str());
  } else if (cmd == "view") {
    settings_.view = arg == "list" ? "list" : "grid";
  } else if (cmd == "dm_open") {        // SEG-150-T009: the Change data location page, as the Settings button opens it
    go(Page::data_location);
  } else if (cmd == "dm_choose") {      // the Choose folder button (opens the native or the built-in folder picker)
    data_move_choose_folder();
  } else if (cmd == "dm_destination") { // the folder the chooser would return: `dm_destination <absolute path>`
    data_move_set_destination(from_u8(arg));
  } else if (cmd == "dm_use_sub") {     // "Use a new folder inside it" (a refused, non-empty destination)
    data_move_use_subfolder();
  } else if (cmd == "dm_confirm") {     // the Move my data button of the plan screen
    data_move_confirm();
  } else if (cmd == "dm_cancel") {      // the Cancel move button of the progress screen
    data_move_request_cancel();
  } else if (cmd == "dm_back") {        // Back / Esc / B on the data-location page
    data_move_back();
  } else if (cmd == "dm_wait") {        // hold the script until no plan, move or cleanup is running
    if (move_.plan_job.valid() || data_move_running() || move_.cleanup_plan_job.valid() || move_.stage == MoveStage::planning || move_.stage == MoveStage::cleanup_planning) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "dm_wait_phase") {  // hold the script until the move reports this phase (or has ended): `dm_wait_phase copy`
    std::lock_guard<std::mutex> lock(move_.mutex);
    if (move_.run_job.valid() && move_.progress.phase != arg && script_wait_file_frames_++ < 1500) { --script_at_; script_wait_ = 1; }
    else script_wait_file_frames_ = 0;
  } else if (cmd == "dm_cleanup_open") {    // the Clean up the previous location button
    data_cleanup_open();
  } else if (cmd == "dm_cleanup_copies") {  // the include-migrated-copies option: `dm_cleanup_copies 0|1`
    move_.include_copies = arg == "1";
    data_cleanup_replan();
  } else if (cmd == "dm_cleanup_confirm") {
    data_cleanup_confirm();
  } else if (cmd == "dm_dismiss") {         // Keep it (forget the previous location)
    data_dismiss_previous();
  } else if (cmd == "dm_notice_dismiss") {
    recovery_dismissed_ = true;
  } else if (cmd == "dm_change") {          // the Change data location button of Storage & Data (disabled under an environment override)
    const EffectivePaths ep = effective_paths(layout_);
    if (ep.cache_overridden || ep.library_overridden || ep.saved_location_unavailable) trace("data_move=control_disabled");
    else go(Page::data_location);
  } else if (cmd == "update_check") {        // ADR 0404: the Settings switch: `update_check 0|1`, or `update_check now`
    if (arg == "now") check_version_now(); else { settings_.update_check_disabled = arg == "0"; save_settings(); }
  } else if (cmd == "online_catalog") {      // SEG-143-T004, SEG-153-T058: the Settings > General switch: `online_catalog 0|1` (0 stores the opt-out)
    catalog_set_enabled(arg == "1");
  } else if (cmd == "settings_restore") {   // SEG-153-T058: "Restore launcher defaults" and its confirmation
    restore_launcher_defaults();
  } else if (cmd == "catalog_open") {        // the "Official catalog" buttons: `catalog_open [game]` (game = the open Game page's game)
    open_catalog(arg == "game" ? detail_id_ : std::string());
  } else if (cmd == "catalog_back") {
    close_catalog();
  } else if (cmd == "catalog_refresh") {
    catalog_refresh();
  } else if (cmd == "catalog_download") {    // the "Download and review" button of the <n>-th shown entry
    const auto shown = catalog_visible();
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    if (n < shown.size()) catalog_download(shown[n]->package_identity, catalog_standing(*shown[n]).second);
    else trace("catalog=download_blocked");
  } else if (cmd == "mod_offer_install") {   // the "Install..." button of the <n>-th installable catalog row of the open game's Mods tab
    const LibraryEntry *game = catalog_.find_id(detail_id_);
    const auto offers = game == nullptr ? std::vector<const remote::Entry *>{} : catalog_offers(*game);
    const std::size_t n = static_cast<std::size_t>(std::atoi(arg.c_str()));
    if (n < offers.size()) catalog_download(offers[n]->package_identity, detail_id_);
    else trace("catalog=download_blocked");
  } else if (cmd == "catalog_complete_then") {   // `catalog_complete_then <download|refresh> <cancel|disable|enable|sheet>[,...]`: start it (download = the first offer of the
    const std::size_t space = arg.find(' ');     // open game), wait for the worker to FINISH, then act in this same step: no poll can have consumed the result
    if (arg.substr(0, space) == "refresh") catalog_refresh();
    else if (const LibraryEntry *game = catalog_.find_id(detail_id_)) {
      const auto offers = catalog_offers(*game);
      if (!offers.empty()) catalog_download(offers.front()->package_identity, detail_id_);
    }
    const bool started = catalog_job_.valid() || download_job_.valid();
    if (catalog_job_.valid()) catalog_job_.wait();
    if (download_job_.valid()) download_job_.wait();
    trace(started ? "catalog=completed_unconsumed" : "catalog=completion_not_started");
    for (std::string rest = space == std::string::npos ? std::string() : arg.substr(space + 1); !rest.empty();) {
      const std::size_t cut = rest.find(',');
      const std::string action = rest.substr(0, cut);
      rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
      if (action == "cancel") catalog_cancel();
      else if (action == "disable") catalog_set_enabled(false);
      else if (action == "enable") catalog_set_enabled(true);
      else if (action == "sheet") show_message("Test sheet", {"Another sheet is open while the download waits."});
    }
  } else if (cmd == "catalog_cancel") {
    catalog_cancel();
  } else if (cmd == "mods_tab") {            // the Mods page: `mods_tab 0|1|2` (for your games, all, installed), `mods_older 0|1`, `mod_open <package id>|-`, `mod_check <file>`
    mods_tab_ = std::clamp(std::atoi(arg.c_str()), 0, 2);
  } else if (cmd == "mods_older") {
    mods_older_ = arg == "1";
  } else if (cmd == "mod_open") {
    mod_open_.clear();
    for (const auto *e : catalog_visible()) if (e->id == arg) mod_open_ = e->package_identity;
    trace("mods=open " + (mod_open_.empty() ? std::string("-") : arg));
  } else if (cmd == "mod_check") {
    check_mod_file(arg);
  } else if (cmd == "catalog_search") {
    SDL_strlcpy(catalog_search_, arg.c_str(), sizeof catalog_search_);
  } else if (cmd == "catalog_only") {        // the "Only mods for this game" switch
    catalog_only_game_ = arg == "1";
  } else if (cmd == "catalog_wait") {        // hold the script until no catalog transfer is running or waiting for its sheet
    if (catalog_job_.valid() || map_list_job_.valid() || download_job_.valid() || !download_handover_.empty()) { --script_at_; script_wait_ = 2; }
  } else if (cmd == "map") {                 // ADR 0383: `map on|off` (the switch of the open game's options), `map check` (its button), `map wait`
    LibraryEntry *e = catalog_.find_id(detail_id_);
    if (arg == "wait") { if (map_job_.valid()) { --script_at_; script_wait_ = 2; } }
    else if (e != nullptr && arg == "check") (void)start_map_lookup(e->id(), false, false);
    else if (e != nullptr) set_map_enabled(*e, arg == "on");
  } else if (cmd == "settings_tab") {
    settings_tab_ = std::clamp(std::atoi(arg.c_str()), 0, 3);
    go(Page::settings);
  } else if (cmd == "pad" && script_joy_ != nullptr) {
    const std::string name = arg.substr(0, arg.find(' '));
    const bool down = arg.size() < name.size() + 3 || arg.substr(name.size() + 1) != "up";
    static const std::pair<const char *, int> buttons[] = {{"south", SDL_GAMEPAD_BUTTON_SOUTH}, {"east", SDL_GAMEPAD_BUTTON_EAST}, {"dpad_up", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpad_down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
                                                           {"dpad_left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpad_right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT}, {"start", SDL_GAMEPAD_BUTTON_START}, {"back", SDL_GAMEPAD_BUTTON_BACK}, {"west", SDL_GAMEPAD_BUTTON_WEST}, {"north", SDL_GAMEPAD_BUTTON_NORTH},
                                                           {"lshoulder", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {"rshoulder", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}};
    for (const auto &b : buttons)
      if (name == b.first) SDL_SetJoystickVirtualButton(script_joy_, b.second, down);
    script_wait_ = down ? 2 : 3;  // a press is one frame long: a longer hold would auto-repeat in real time
  } else if (cmd == "expect") {
    const std::string key = arg.substr(0, arg.find('=')), value = arg.substr(arg.find('=') + 1);
    std::string actual;
    if (key == "page") actual = page_name();
    else if (key == "visible") actual = std::to_string(visible_entries().size());
    else if (key == "focus") actual = focus_label_;
    else if (key == "focus_id") actual = ui::focus_id;
    else if (key == "details_tab") actual = details_tab_ == DetailsTab::mods ? "mods" : details_tab_ == DetailsTab::settings ? "settings" : details_tab_ == DetailsTab::advanced ? "advanced" : "overview";
    else if (key == "map") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : map_state(*e); }
    else if (key == "catalog_state") actual = catalog_state_text();
    else if (key == "catalog_entries") actual = std::to_string(catalog_visible().size());
    else if (key == "catalog_status") { actual.clear(); for (const auto *e : catalog_visible()) actual += (actual.empty() ? "" : ",") + catalog_standing(*e).first; if (actual.empty()) actual = "-"; }
    else if (key == "mod_offers") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = "-"; if (e != nullptr) { std::string list; for (const auto *o : catalog_offers(*e)) list += (list.empty() ? "" : ",") + o->id; if (!list.empty()) actual = list; } }
    else if (key == "mods_tab") actual = std::to_string(mods_tab_);
    else if (key == "mod_cards") actual = std::to_string(mod_cards().size());
    else if (key == "mod_standing") { actual.clear(); for (const auto &c : mod_cards()) actual += (actual.empty() ? "" : ",") + mod_standing(*c.entry).code; if (actual.empty()) actual = "-"; }
    else if (key == "mod_page") { actual = "-"; for (const auto &e : online_.catalog.entries) if (!mod_open_.empty() && e.package_identity == mod_open_) actual = e.id; }
    else if (key == "catalog_pending") actual = !download_handover_.empty() ? "1" : "0";
    else if (key == "catalog_downloading") actual = download_job_.valid() ? "1" : "0";
    else if (key == "details_scroll") actual = std::to_string(static_cast<int>(std::lround(details_scroll_now_)));
    else if (key == "details_tabs") { actual = details_tabs_text_; }
    else if (key == "primary_action") { const LibraryEntry *e = detail_id_.empty() ? nullptr : catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : details_primary_label(*e, status_of(detail_id_)); }
    else if (key == "cartridge") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : (e->mapper.empty() ? "standard" : e->mapper) + (e->mapper_explicit ? ":manual" : ":auto"); }
    else if (key == "hardware_changed") actual = statuses_.count(detail_id_) != 0 && statuses_[detail_id_].hardware_changed ? "1" : "0";
    else if (key == "modal") actual = modal_.kind == Modal::Kind::none ? "0" : "1";
    else if (key == "input_state") actual = sv_pad_state_code(input_state());
    else if (key == "pad_count") actual = std::to_string(sv_diag_count(diag_));
    else if (key == "pad_events") { unsigned long total = 0; for (int i = 0; i < sv_diag_count(diag_); ++i) total += sv_diag_device(diag_, i)->events; actual = std::to_string(total); }
    else if (key == "pad_error") actual = sv_diag_count(diag_) > 0 ? sv_diag_device(diag_, 0)->open_error : "";
    else if (key == "nav_taps") actual = std::to_string(nav_taps_);
    else if (key == "search") actual = search_;
    else if (key == "favorites") actual = std::to_string(std::count_if(catalog_.entries().begin(), catalog_.entries().end(), [](const LibraryEntry &e) { return e.favorite; }));
    else if (key == "view") actual = settings_.view;
    else if (key == "platform_filter") actual = std::to_string(platform_filter_);
    else if (key == "library_scroll") actual = std::to_string(static_cast<int>(std::lround(library_scroll_)));
    else if (key == "detail") actual = page_ == Page::details && catalog_.find_id(detail_id_) != nullptr ? catalog_.find_id(detail_id_)->title() : "-";
    else if (key == "nav_items") actual = nav_items_;
    else if (key == "version_notice") actual = !settings_.update_check_disabled && news::version_notice(news_, remote::running_product_version()) ? news_.latest : "-";
    else if (key == "mod_news") actual = std::to_string((mod_news_at_ = 0, mod_news_count()));
    else if (key == "status") actual = !detail_id_.empty() ? status_label(status_of(detail_id_)) : "-";
    else if (key == "map_update") actual = !detail_id_.empty() && status_of(detail_id_).map_update ? "1" : "0";
    else if (key == "can_play") actual = !detail_id_.empty() && can_play(status_of(detail_id_)) ? "1" : "0";
    else if (key == "playing") actual = game_ != nullptr ? "1" : "0";
    else if (key == "scd_state") actual = !detail_id_.empty() && status_of(detail_id_).sega_cd ? scd_label(status_of(detail_id_)) : "-";
    else if (key == "modal_title") actual = modal_.kind == Modal::Kind::none ? "-" : modal_.title;
    else if (key == "modal_has") { actual = "-"; if (modal_.kind != Modal::Kind::none) for (const auto *list : {&modal_.lines, &modal_.details}) for (const auto &l : *list) if (l.find(value) != std::string::npos) actual = value; }
    else if (key == "scd_saves") {   // the open game's offers: "<firmware name>:<step>" joined by ";"
      actual.clear();
      if (const LibraryEntry *e = catalog_.find_id(detail_id_); e != nullptr) for (const auto &o : scd_save_offers(*e)) actual += (actual.empty() ? "" : ";") + o.source_name + ":" + scd::save_import_code(o.plan.step);
      if (actual.empty()) actual = "-";
    }
    else if (key == "scd_outdated") actual = !detail_id_.empty() && !status_of(detail_id_).scd.outdated_firmware.empty() ? status_of(detail_id_).scd.outdated_firmware : "-";
    else if (key == "scd_refusal") actual = !detail_id_.empty() && status_of(detail_id_).sega_cd ? scd::code(status_of(detail_id_).scd.refusal) : "-";
    else if (key == "scd_outcome") actual = scd_last_outcome_.count(detail_id_) != 0 ? scd_last_outcome_.at(detail_id_) : "-";
    else if (key == "scd_building") actual = scd_build_ ? "1" : "0";
    else if (key == "scd_build_note") actual = scd_build_notes_.count(detail_id_) != 0 ? scd_build_notes_.at(detail_id_).substr(0, 20) : "-";
    else if (key == "scd_selected_mode") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr ? scd::selected_build_mode(catalog_.find_id(detail_id_)->sega_cd) : "-";
    else if (key == "scd_built_mode") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr && !catalog_.find_id(detail_id_)->sega_cd.program_built_mode.empty() ? catalog_.find_id(detail_id_)->sega_cd.program_built_mode : "-";
    else if (key == "scd_built_outcome") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr && !catalog_.find_id(detail_id_)->sega_cd.program_outcome.empty() ? catalog_.find_id(detail_id_)->sega_cd.program_outcome : "-";
    else if (key == "scd_built_inventory") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr && !catalog_.find_id(detail_id_)->sega_cd.program_file_first_inventory.empty() ? catalog_.find_id(detail_id_)->sega_cd.program_file_first_inventory : "-";
    else if (key == "scd_cartridge") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr ? scd_cartridge_summary(*catalog_.find_id(detail_id_)) : "-";
    else if (key == "scd_failure") actual = failures_.count(detail_id_) != 0 ? failures_.at(detail_id_) : "-";
    else if (key == "scd_recordings") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr ? std::to_string(scd_recordings(*catalog_.find_id(detail_id_)).size()) : "-";
    else if (key.rfind("review_disc.", 0) == 0 || key.rfind("review_bios.", 0) == 0 || key.rfind("review_options.", 0) == 0) {   // SEG-150-T005: `<what>.<n>` for review item n
      const std::size_t n = static_cast<std::size_t>(std::atoi(key.c_str() + key.find('.') + 1));
      const bool item = n < review_.size() && review_[n].sega_cd;
      if (!item) actual = "-";
      else if (key[7] == 'd') actual = review_[n].scd.disc.reason;   // review_disc: the typed reason of the disc check
      else if (key[7] == 'b') actual = review_[n].scd.native ? "native" : review_[n].scd.chosen ? "chosen:" + (review_[n].scd.bios_region.empty() ? std::string("unknown") : review_[n].scd.bios_region) : "none";   // review_bios
      else {   // review_options: the remembered BIOS profiles and their measured state, e.g. ok,bios_missing
        for (const auto &o : review_[n].scd.options) actual += (actual.empty() ? "" : ",") + std::string(scd::bios_check_code(o.state));
        if (actual.empty()) actual = "-";
      }
    }
    else if (key == "scd_profiles") actual = std::to_string(bios_profiles_.size());
    else if (key == "hints") actual = gamepad_is_last_input() && modal_.kind == Modal::Kind::none && !picker_.open ? "1" : "0";
    else if (key == "want_text") actual = ImGui::GetIO().WantTextInput ? "1" : "0";
    else if (key == "settings_tab") actual = std::to_string(settings_tab_);
    else if (key == "effective_paths") {   // SEG-150-T007: where the three locations come from, e.g. cache=env,library=default,home=default
      const EffectivePaths ep = effective_paths(layout_);
      actual = std::string("cache=") + (ep.cache_overridden ? "env" : "default") + ",library=" + (ep.library_overridden ? "env" : "default") + ",home=" + (ep.home_overridden ? "env" : "default");
    }
    else if (key == "cleanup_policy") actual = settings_.cleanup.mode + ":" + std::to_string(settings_.cleanup.keep_last_n) + ":" + std::to_string(settings_.cleanup.soft_limit_mb);   // the loaded policy, e.g. keep_last_n:7:4096
    else if (key == "data_move") actual = move_stage_name();
    else if (key == "data_notice") { const std::string n = effective_paths(layout_).data_location_notice; actual = n.empty() ? "-" : n.substr(0, 23); }   // the start of the saved-location notice
    else if (key == "data_root") actual = u8s(cache_dir_);   // the data folder this process resolved at start
    else if (key == "data_library") actual = u8s(library_dir_);
    else if (key == "dm_plan") {   // the plan screen's verdict: ok, or refused:<typed codes>
      actual = move_.stage == MoveStage::plan || move_.stage == MoveStage::running || move_.stage == MoveStage::finished ? (move_.plan.ok() ? "ok" : "refused") : "-";
      if (actual == "refused") { actual += ":"; for (const auto &r : move_.plan.refusals) actual += refusal_name(r.code) + std::string(r.code == move_.plan.refusals.back().code ? "" : ","); }
    }
    else if (key == "dm_plan_files") actual = move_.stage == MoveStage::choose || move_.stage == MoveStage::planning ? "-" : std::to_string(move_.plan.items.size());
    else if (key == "dm_plan_bytes") actual = move_.stage == MoveStage::choose || move_.stage == MoveStage::planning ? "-" : std::to_string(move_.plan.durable_bytes);
    else if (key == "dm_outcome") {
      actual = move_.stage == MoveStage::finished ? [&] {
        const char *names[] = {"completed", "refused", "busy", "cancelled", "failed", "interrupted"};
        return std::string(names[static_cast<int>(move_.result.outcome)]) + ":" + move_.result.reason;
      }() : "-";
    }
    else if (key == "dm_phase") { std::lock_guard<std::mutex> lock(move_.mutex); actual = move_.progress.phase.empty() ? "-" : move_.progress.phase; }
    else if (key == "dm_restart") actual = restart_needed_for_move() ? "1" : "0";
    else if (key == "dm_change") actual = dm_change_state_;
    else if (key == "dm_previous") actual = completed_move_.present ? "present" : "-";
    else if (key == "dm_cleanup") {
      actual = "-";
      if (move_.stage == MoveStage::cleanup || move_.stage == MoveStage::cleanup_planning)
        actual = move_.cleanup_plan.eligible ? "eligible:" + std::to_string(move_.cleanup_plan.items.size()) + ":" + std::to_string(move_.cleanup_plan.bytes) : "refused:" + (move_.cleanup_refusal.empty() ? move_.cleanup_plan.reason : move_.cleanup_refusal);
    }
    else if (key == "dm_cleanup_result") actual = move_.stage == MoveStage::cleaned ? (move_.cleanup_result.refused ? "refused:" + move_.cleanup_result.reason : "removed:" + std::to_string(move_.cleanup_result.bytes_freed) + ":problems=" + std::to_string(move_.cleanup_result.problems.size())) : "-";
    else if (key == "dm_notice") actual = recovery_.action == RecoveryAction::none || recovery_.action == RecoveryAction::kept_completed || recovery_dismissed_ ? "-" : recovery_action_name(recovery_.action);
    else if (key == "settings_focus_return") actual = settings_focus_storage_ ? "pending" : "none";
    else if (key == "widescreen") actual = viewer_settings_.video.widescreen == SV_WIDESCREEN_EXTENDED_BACKGROUNDS ? "extended_backgrounds" : (viewer_settings_.video.widescreen == SV_WIDESCREEN_ENHANCED_GAMEPLAY ? "enhanced_gameplay" : "original");
    else if (key == "ws_width") actual = std::to_string(viewer_settings_.video.widescreen_width);
    else if (key == "side_style") actual = viewer_settings_.video.widescreen_side_style == SV_SIDE_BORDERS ? "borders" : (viewer_settings_.video.widescreen_side_style == SV_SIDE_RAW ? "raw" : "comfort");
    else if (key == "variant") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : (e->selected_patch() != nullptr ? "patched" : "vanilla"); }
    else if (key == "mod_status") {   // SEG-150-T006: the status code of each installed mod of the open game, in order (installed, selected_needs_preparation, ...)
      const LibraryEntry *e = catalog_.find_id(detail_id_);
      if (e == nullptr || e->patches.empty()) actual = "-";
      else for (const auto &p : e->patches) actual += (actual.empty() ? "" : ",") + mod_status_of(*e, status_of(detail_id_), p).code;
    }
    else if (key == "mods_available") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : (mods_unavailable_reason(e->platform_id).empty() ? "1" : "0"); }
    else if (key == "mod_switch") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : (mod_switch_block(*e).empty() ? "enabled" : "blocked"); }
    else if (key == "refusal") actual = !detail_id_.empty() && patch_refused_.count(detail_id_) != 0 ? "1" : "0";
    else if (key == "mods_on") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : std::to_string(e->mods_on().size()); }   // ADR 0435
    else if (key == "patches") { const LibraryEntry *e = catalog_.find_id(detail_id_); actual = e == nullptr ? "-" : std::to_string(e->mod_count()); }
    else if (key == "patch_built") { const StatusInfo &si = status_of(detail_id_); actual = si.patches.empty() ? "-" : (si.patches.front().built ? "1" : "0"); }
    else if (key == "vanilla_ready") actual = !detail_id_.empty() && status_of(detail_id_).vanilla_ready ? "1" : "0";
    else if (key == "modal_carry") actual = modal_.kind != Modal::Kind::install_patch || !modal_.carry.any() ? "-" : std::string(modal_.carry_on ? "on" : "off") + ":" + modal_.carry.version;
    else if (key == "modal_code") actual = modal_.kind == Modal::Kind::install_patch && modal_.code_bearing ? "1" : "0";
    else if (key == "approved") { const LibraryEntry *e = catalog_.find_id(detail_id_); const InstalledPatch *ip = e == nullptr ? nullptr : e->find_patch(e->selected_variant); actual = ip == nullptr ? "-" : (!ip->has_native() ? "n/a" : (ip->native_approved ? "1" : "0")); }
    else if (key == "patch_notice") actual = patch_notices_.count(detail_id_) != 0 ? patch_notices_.at(detail_id_).substr(0, 12) : "-";
    else if (key == "picker") actual = picker_.open ? "1" : "0";
    else if (key == "picker_chosen") actual = std::to_string(picker_.chosen.size());
    else if (key == "picker_level") actual = !picker_.open ? "-" : (picker_.root.empty() ? "locations" : (picker_.dir == picker_.root ? "root" : "sub"));
    else if (key == "library_size") actual = std::to_string(catalog_.entries().size());
    else if (key == "health_notice") actual = health_notice_text_.empty() ? "-" : health_notice_text_;
    else if (key == "states_clipped") actual = std::to_string(states_clipped_);
    else if (key == "offer_marks") actual = std::to_string(offer_marks_);
    else if (key == "offer_pill") actual = offer_pill_ ? "1" : "0";
    else if (key == "toasts") actual = toast_shown_ > 0 ? "1" : "0";
    else if (key == "messages") actual = std::to_string(messages_.size());
    else if (key == "continue_game") actual = continue_game_.empty() ? "-" : continue_game_;
    else if (key == "toasts_shown") actual = std::to_string(toast_shown_);
    else if (key == "toasts_hidden") actual = static_cast<int>(toasts_.size()) > toast_shown_ ? "some" : "none";   // waiting for room
    else if (key == "toasts_pending") actual = std::to_string(toasts_.size());
    else if (key == "health_pending") actual = health_pending_text_.empty() ? "-" : health_pending_text_;
    else if (key == "unsaved_games") actual = std::to_string(unsaved_games_);
    else if (key == "health_probes") actual = std::to_string(health_probes_started_);
    else if (key == "toast_overlap") actual = std::to_string(toast_overlap_);
    else if (key == "toast_text") { actual = "-"; if (!toasts_.empty()) actual = toasts_.back().text.substr(0, 40); }
    else if (key == "welcome") actual = page_ == Page::library && catalog_.entries().empty() && welcome_armed_ && !welcome_dismissed_ ? "1" : "0";
    else if (key == "review") { actual.clear(); for (const auto &i : review_) actual += (actual.empty() ? "" : ",") + std::string(verdict_name(i.verdict)); if (actual.empty()) actual = "-"; }
    else if (key == "review_mod") { actual.clear(); for (const auto &i : review_) { const remote::Entry *o = review_offer(i); actual += (actual.empty() ? "" : ",") + (o == nullptr ? std::string("-") : o->id + (i.with_mod ? "" : ":off")); } if (actual.empty()) actual = "-"; }
    else if (key == "mod_follow") actual = std::to_string(mod_follow_.size() + (mod_follow_active_.game.empty() ? 0U : 1U));
    else if (key == "review_selected") actual = std::to_string(std::count_if(review_.begin(), review_.end(), [](const ReviewItem &i) { return i.selected; }));
    else if (key == "main_action") { const auto vis = visible_entries(); actual = vis.empty() ? "-" : main_action_label(*vis.front(), status_of(vis.front()->id())); }
    else if (key == "queue") actual = std::to_string(build_queue_.size());
    else if (key == "cleanup_mode") actual = settings_.cleanup.mode;
    else if (key == "intermediates_choice") actual = settings_.intermediates_choice_made ? "1" : "0";
    else if (key == "mode") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr ? selected_mode_label(*catalog_.find_id(detail_id_)) : "-";
    else if (key == "building") actual = !detail_id_.empty() && is_building(detail_id_) ? "1" : "0";
    else if (key == "stopping") actual = !detail_id_.empty() && is_stopping(detail_id_) ? "1" : "0";
    else if (key == "queued") actual = !detail_id_.empty() && is_queued(detail_id_) ? "1" : "0";
    else if (key == "build_count") actual = std::to_string(build_count());
    else if (key == "build_outcome") actual = last_build_outcome_;
    else if (key == "audio") {   // ADR 0291: the primary Audio implementation row of the open game's Build provenance (only a launchable build has one)
      if (detail_id_.empty()) actual = "-";
      else {
        const StatusInfo &si = status_of(detail_id_);
        const bool launchable = si.status == GameStatus::ready || si.status == GameStatus::playable_older;
        actual = audio_headline(launchable ? si.audio : AudioReport{});
      }
    }
    else if (key == "audio_has") {   // ADR 0291: the explanatory text under the Audio implementation row contains this phrase (prints the phrase when it does, "-" otherwise)
      actual = "-";
      if (!detail_id_.empty()) {
        const StatusInfo &si = status_of(detail_id_);
        const bool launchable = si.status == GameStatus::ready || si.status == GameStatus::playable_older;
        if (launchable && audio_detail(si.audio).find(value) != std::string::npos) actual = value;
      }
    }
    else if (key == "storage_bytes") actual = !detail_id_.empty() && report_valid_ && report_.find(detail_id_) != nullptr ? std::to_string(report_.find(detail_id_)->total.total()) : "-";
    else if (key == "user_data_bytes") actual = !detail_id_.empty() && report_valid_ && report_.find(detail_id_) != nullptr ? std::to_string(report_.find(detail_id_)->user_data) : "-";
    else if (key == "failure") actual = failures_.count(detail_id_) != 0 ? "1" : "0";
    else if (key == "maintenance") actual = maintenance_running_ ? "1" : "0";
    else if (key == "cover") actual = !detail_id_.empty() && catalog_.find_id(detail_id_) != nullptr && !catalog_.find_id(detail_id_)->cover.empty() ? "1" : "0";
    else if (key == "menu_has") actual = [&] { const std::string want = value; for (const auto &l : ui::menu_log) if (l == want) return std::string(value); return std::string("-"); }();
    else if (key == "menu") actual = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) ? "1" : "0";
    trace(std::string("expect ") + (actual == value ? "ok " : "FAIL ") + arg + " actual=" + actual);
  } else if (cmd == "dump") {
    const ImGuiContext &g = *ImGui::GetCurrentContext();
    trace(std::string("dump nav_window=") + (g.NavWindow != nullptr ? g.NavWindow->Name : "-") + " nav_id=" + std::to_string(g.NavId) + " nav_active=" + std::to_string(g.NavCursorVisible ? 1 : 0) +
          " want_text=" + std::to_string(ImGui::GetIO().WantTextInput ? 1 : 0) + " focus=" + focus_label_ + " focus_id=" + ui::focus_id + " nav_rect=" + nav_rect_text());
  } else if (cmd == "dump") {
    const ImGuiContext &g = *ImGui::GetCurrentContext();
    trace(std::string("dump nav_window=") + (g.NavWindow != nullptr ? g.NavWindow->Name : "-") + " nav_id=" + std::to_string(g.NavId) + " nav_cursor=" + std::to_string(g.NavCursorVisible ? 1 : 0) +
          " want_text=" + std::to_string(ImGui::GetIO().WantTextInput ? 1 : 0) + " focus=" + focus_label_ + " focus_id=" + ui::focus_id + " nav_rect=" + nav_rect_text());
  } else if (cmd == "quit") {
    SDL_Event quit;
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
  }
}

int App::run() {
  if (const char *path = SDL_getenv("SEGARECOMP_GUI_TRACE")) trace_path_ = path;
  trace("startup=window");
  if (!init_window()) return 1;
  trace("startup=ui");
  init_ui();
  trace("startup=catalog");
  // Library: load the persistent catalog, then (once, read-only) adopt verifiable finished builds of the product-owned cache folder.
  // SEG-069-T003: a genuinely new profile has no settings, library or viewer-settings file yet (checked before anything creates them).
  std::error_code profile_ec;
  bool fresh_profile = !fs::exists(settings_file_, profile_ec) && !fs::exists(catalog_.file(), profile_ec) && !fs::exists(viewer_settings_file_, profile_ec);
  catalog_.load();
  catalog_notice_ = catalog_.notice();
  settings_ = load_launcher_settings(settings_file_);
  bios_profiles_ = scd::load_bios_profiles(bios_profiles_file_);
  sv_settings_defaults(&viewer_settings_);
  (void)sv_settings_load(&viewer_settings_, u8s(viewer_settings_file_).c_str());
  if (settings_.adopt_cache_on_start && !catalog_.read_only()) {
    // Adoption can add new entries or only new build records to existing entries: persist either (records were lost on exit before).
    const auto records = [&] { std::size_t n = 0; for (const auto &e : catalog_.entries()) n += e.builds.size(); return n; };
    const std::size_t before = records();
    if (catalog_.migrate_cache(cache_dir_, now_seconds()) != 0 || records() != before) save_catalog();
  }
  if (!catalog_.entries().empty()) fresh_profile = false;  // adoption of an existing product cache means this is not a new installation
  {
    // The first-run question is interactive only: scripted/automated windows (GUI scripts, screenshots, autoplay) are never blocked by it unless a
    // test asks for it explicitly with SEGARECOMP_GUI_ONBOARDING=1. Everything else counts as already answered, in memory, so a later settings
    // save cannot turn an existing or automated profile into a "new" one.
    const bool automated = SDL_getenv("SEGARECOMP_GUI_SCRIPT") != nullptr || SDL_getenv("SEGARECOMP_GUI_AUTOPLAY") != nullptr || SDL_getenv("SEGARECOMP_SHOT_PATH") != nullptr || SDL_getenv("SEGARECOMP_SHOT_ROM") != nullptr;
    // SEGARECOMP_GUI_ONBOARDING=1 lets an automated window ask on a genuinely new profile; =always asks regardless of the profile (test seam).
    const char *onboarding_env = SDL_getenv("SEGARECOMP_GUI_ONBOARDING");
    const bool forced = onboarding_env != nullptr, always = forced && std::string(onboarding_env) == "always";
    // The welcome (a brand-new profile only); a settings file is never rewritten at start, whatever its legacy `intermediates_choice_made` says.
    if (always || (fresh_profile && (!automated || forced))) {
      welcome_armed_ = true;
      trace("onboarding=armed");
    }
  }
  if (const std::string why = probe_library_writable(library_dir_); !why.empty()) { library_unwritable_ = why; }   // the one synchronous probe: a fresh profile must know before its first frame
  if (layout_.problem.empty()) sms_probe_ = std::async(std::launch::async, [lay = layout_] { return sms_optimized_available_blocking(lay); });
  if (!catalog_notice_.empty()) toast(catalog_notice_, true);
  autoplay_ = SDL_getenv("SEGARECOMP_GUI_AUTOPLAY") != nullptr;
  autoplay_pending_ = autoplay_;
  if (const char *script = SDL_getenv("SEGARECOMP_GUI_SCRIPT")) {
    std::ifstream in(script);
    for (std::string line; std::getline(in, line);)
      if (!line.empty() && line[0] != '#') script_.push_back(line);
    script_wait_ = 10;
    ImGui::GetIO().KeyRepeatDelay = 30.0F;  // a scripted press is frame-counted: never let real elapsed time auto-repeat it on a slow runner
  }
  if (const char *shot = SDL_getenv("SEGARECOMP_SHOT")) shot_path_ = shot;
  if (const char *page = SDL_getenv("SEGARECOMP_SHOT_PAGE")) shot_page_ = page;
  if (const char *frames = SDL_getenv("SEGARECOMP_SHOT_FRAMES")) shot_frame_ = std::max(2, std::atoi(frames));
  request_status_refresh();
  request_scan();  // sizes for the library cards (bounded, read-only, background)
  // Review/automation aids (not user features): preselect a ROM, optionally with a policy/model/region, like the original window did.
  if (const char *preselect = SDL_getenv("SEGARECOMP_SHOT_ROM")) {
    if (sms_probe_.valid()) { sms_optimized_available_ = sms_probe_.get(); }
    RomView rom = inspect_rom_file(from_u8(preselect), layout_);
    const auto result = catalog_.import_rom(rom, now_seconds());
    if (result.entry != nullptr) {
      LibraryEntry &entry = *result.entry;
      // The automation hook states the session's choice explicitly (as the original window's per-session selection did): Compatibility unless asked.
      const char *p = SDL_getenv("SEGARECOMP_SHOT_POLICY");
      entry.aot_policy = (p != nullptr && std::string(p) == "optimized" && view_for(entry).supports_optimized()) ? "optimized" : "compatibility";
      const char *m = SDL_getenv("SEGARECOMP_SHOT_MODEL");
      entry.aot_model = (m != nullptr && std::string(m) == "gen2" && entry.platform_id == "genesis" && entry.aot_policy == "optimized") ? "gen2" : "v1";
      if (const char *r = SDL_getenv("SEGARECOMP_SHOT_REGION"); r != nullptr && rom.supports_region()) entry.region = r;
      if (rom.platform_id == "master-system" && !rom.mapper_manifest.empty() && entry.mapper.empty()) entry.mapper_manifest_sha256 = rom.mapper_manifest_sha256;
      save_catalog();
      open_details(entry.id());
      request_status_refresh();
      if (SDL_getenv("SEGARECOMP_SHOT_BUILD")) { while (status_pending_) { poll_status_refresh(); SDL_Delay(5); } start_build(entry.id()); }
    }
  }
  if (shot_page_ == "storage" || shot_page_ == "storage-modal") {
    go(Page::storage);
    if (const auto vis = visible_entries(); shot_page_ == "storage-modal" || SDL_getenv("SEGARECOMP_SHOT_SELECT")) for (std::size_t i = 0; i < vis.size() && i < 2; ++i) storage_selected_.insert(vis[i]->id());
  }
  else if (shot_page_ == "import") go(Page::import_page);
  else if (shot_page_.rfind("settings", 0) == 0) { settings_tab_ = shot_page_.size() > 8 ? std::clamp(std::atoi(shot_page_.c_str() + 8), 0, 3) : 0; go(Page::settings); }
  else if (shot_page_.rfind("details:", 0) == 0) {
    const std::size_t index = static_cast<std::size_t>(std::atoi(shot_page_.c_str() + 8));
    const auto visible = visible_entries();
    if (index < visible.size()) open_details(visible[index]->id());
    if (SDL_getenv("SEGARECOMP_SHOT_LOG") != nullptr) show_log_ = true;  // review aid: the log panel expanded
    if (const char *tab = SDL_getenv("SEGARECOMP_SHOT_TAB"))   // review aid: a Game tab other than Overview (mods | settings | advanced)
      set_details_tab(std::string(tab) == "mods" ? DetailsTab::mods : std::string(tab) == "settings" ? DetailsTab::settings : std::string(tab) == "advanced" ? DetailsTab::advanced : DetailsTab::overview);
    if (SDL_getenv("SEGARECOMP_SHOT_ADVANCED") != nullptr) show_advanced_ = true;  // review aid: the Advanced build options expander
  } else if (shot_page_ == "list") { settings_.view = "list"; }
  if (const char *drop = SDL_getenv("SEGARECOMP_SHOT_DROP")) {  // review aid: import several files at once, as a drag-and-drop would
    std::vector<std::string> paths;
    for (std::string rest = drop; !rest.empty();) {
      const std::size_t cut = rest.find(';');
      paths.push_back(rest.substr(0, cut));
      rest = cut == std::string::npos ? std::string() : rest.substr(cut + 1);
    }
    start_import(std::move(paths));
    go(Page::import_page);
  }
  if (SDL_getenv("SEGARECOMP_SHOT_MENU") != nullptr && page_ == Page::library)  // review aid: the context menu of the first game
    if (const auto vis = visible_entries(); !vis.empty()) { focus_card_request_ = vis.front()->id(); menu_on_focus_ = true; }
  if (SDL_getenv("SEGARECOMP_SHOT_SELECT")) { select_mode_ = true; for (const auto *e : visible_entries()) { selected_.insert(e->id()); if (selected_.size() >= 2) break; } }
  bool running = true;
  refresh_completed_move();
  if (recovery_.action != RecoveryAction::none && recovery_.action != RecoveryAction::kept_completed) {   // SEG-150-T009: once, non-blocking; the full text is in Settings > Storage & Data
    trace(std::string("data_move=recovery action=") + recovery_action_name(recovery_.action));
    toast(recovery_.action == RecoveryAction::owner_alive ? "Another Segarecomp window is moving your data. Details: Settings > Storage & Data." : "An interrupted data move was dealt with when Segarecomp started. Details: Settings > Storage & Data.");
  }
  trace("startup=ready");
  while (running) {
    ++frame_;
    const bool capture_trace = !shot_path_.empty() && (frame_ <= shot_frame_ || (frame_ & (frame_ - 1)) == 0);
    if (capture_trace) trace("frame=" + std::to_string(frame_) + " phase=events");
    process_events(running);
    update_jobs();
    if (capture_trace) trace("frame=" + std::to_string(frame_) + " phase=jobs status=" + std::to_string(status_pending_) + " scan=" + std::to_string(scanning_));
    for (auto it = script_key_up_.begin(); it != script_key_up_.end();) {
      if (frame_ >= it->first) {
        SDL_Event e;
        SDL_zero(e);
        e.type = SDL_EVENT_KEY_UP;
        e.common.timestamp = SDL_GetTicksNS();
        e.key.windowID = SDL_GetWindowID(window_);
        e.key.scancode = static_cast<SDL_Scancode>(it->second);
        e.key.key = SDL_GetKeyFromScancode(e.key.scancode, SDL_KMOD_NONE, false);
        e.key.down = false;
        SDL_PushEvent(&e);
        it = script_key_up_.erase(it);
      } else ++it;
    }
    if (script_mouse_up_.first >= 0 && frame_ >= script_mouse_up_.first) { SDL_PushEvent(&script_mouse_up_.second); script_mouse_up_.first = -1; }
    run_script();
    if (shot_page_ == "storage-modal" && report_valid_ && !scanning_ && modal_.kind == Modal::Kind::none && !shot_modal_done_) {  // review aid: the confirmation sheet of a real plan
      shot_modal_done_ = true;
      modal_.kind = Modal::Kind::plan;
      modal_.title = "Remove build intermediates?";
      modal_.plan = plan_intermediates(report_, std::vector<std::string>(storage_selected_.begin(), storage_selected_.end()), busy_);
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    update_input_diag();
    focus_label_.clear();
    draw();
    if (capture_trace) trace("frame=" + std::to_string(frame_) + " phase=drawn");
    ImGui::Render();
    int win_w_pt = 0, win_h_pt = 0, output_w = 0, output_h = 0;
    SDL_GetWindowSize(window_, &win_w_pt, &win_h_pt);
    SDL_GetCurrentRenderOutputSize(renderer_, &output_w, &output_h);
    SDL_SetRenderScale(renderer_, win_w_pt > 0 ? static_cast<float>(output_w) / static_cast<float>(win_w_pt) : 1.0F, win_h_pt > 0 ? static_cast<float>(output_h) / static_cast<float>(win_h_pt) : 1.0F);
    SDL_SetRenderDrawColor(renderer_, 8, 11, 26, 255);
    SDL_RenderClear(renderer_);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
    if (!script_shot_.empty()) {  // script command `shot <file.bmp>`: a review aid, the window keeps running
      if (SDL_Surface *surface = SDL_RenderReadPixels(renderer_, nullptr)) { SDL_SaveBMP(surface, script_shot_.c_str()); SDL_DestroySurface(surface); }
      trace("script=shot_saved");
      script_shot_.clear();
    }
    if (!shot_path_.empty() && frame_ >= shot_frame_ && !status_pending_ && !scanning_ && (!job_ || SDL_getenv("SEGARECOMP_SHOT_DURING_BUILD") != nullptr) && !import_job_.valid()) {
      trace("capture=read_pixels page=" + shot_page_);
      if (SDL_Surface *surface = SDL_RenderReadPixels(renderer_, nullptr)) { SDL_SaveBMP(surface, shot_path_.c_str()); SDL_DestroySurface(surface); }
      trace("capture=saved");
      running = false;
    }
    SDL_RenderPresent(renderer_);
    if (capture_trace) trace("frame=" + std::to_string(frame_) + " phase=presented");
  }
  trace("shutdown=begin");
  shutdown();
  trace("shutdown=done");
  return 0;
}

} // namespace launcher

int gui_main() {
  launcher::App app;
  return app.run();
}
