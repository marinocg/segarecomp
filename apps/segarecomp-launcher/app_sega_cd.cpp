// SEG-078-T002 (ADR 0204): Sega CD in the launcher window - the game's details panel (inputs, program, verification, recordings), the verification worker
// and the run of an imported viewer program. SEG-150-T005: a Sega CD game is ADDED through the one Add game review (disc verdict + the user's BIOS step below). The checks themselves live in sega_cd.cpp (no window); this file
// is the screen and the job plumbing, reusing the launcher's pickers, status badges, modals, process orchestration and failure banners.

#include "segarecomp/chd.hpp"
#include "app.hpp"

#include "app_helpers.hpp"
#include "ram_cartridge.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <thread>

namespace fs = std::filesystem;
using namespace ui;
using namespace launcher::uih;

namespace launcher {

namespace {

fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }

long long unix_now() { return static_cast<long long>(std::time(nullptr)); }

// The refusals that mean the BIOS or the disc itself is not usable (a build cannot start); every other refusal is about the program, which a build replaces.
bool inputs_unusable(scd::Refusal refusal) {
  switch (refusal) {
    case scd::Refusal::inputs_missing: case scd::Refusal::bios_missing: case scd::Refusal::bios_unreadable: case scd::Refusal::bios_too_large: case scd::Refusal::bios_changed:
    case scd::Refusal::cue_missing: case scd::Refusal::cue_changed: return true;
    case scd::Refusal::firmware_region_unrecognized: case scd::Refusal::firmware_region_unsupported: return true;   // a build would be refused for the same reason
    default: return false;
  }
}

// SEG-148-T016: the refusals about the installed package of the selected mod.
bool mod_unusable(scd::Refusal refusal) {
  return refusal == scd::Refusal::native_mod_unsupported || refusal == scd::Refusal::mod_package_missing || refusal == scd::Refusal::mod_package_changed || refusal == scd::Refusal::mod_not_approved;
}

// Test hook (like SEGARECOMP_SCD_BUILD_ARGS): hold a check's worker for N ms, polling the cancel flag, so a cancel can be exercised deterministically on a tiny synthetic disc.
void hold_for_test(const std::atomic<bool> &cancel) {
  int hold_ms = 0;
  if (const char *hold = std::getenv("SEGARECOMP_SCD_CHECK_HOLD_MS")) hold_ms = std::clamp(std::atoi(hold), 0, 60000);
  for (int waited = 0; waited < hold_ms && !cancel.load(); waited += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

}  // namespace

// ---------------------------------------------------------------- labels

std::string App::scd_label(const StatusInfo &info) { return scd::state_label(info.scd.state); }

std::string App::scd_hint(const LibraryEntry &entry, const StatusInfo &info) const {
  const bool native = entry.sega_cd.native();
  switch (info.scd.state) {
    case scd::State::ready:
      if (!info.scd.outdated_firmware.empty()) return scd::outdated_firmware_message(info.scd.outdated_firmware);
      if (native) return "Verified: the disc files and the program match each other (the program uses the Segarecomp firmware and needs no BIOS).";
      return info.variant.empty() ? "Verified: the BIOS, the disc files and the program match each other (the program is bound to exactly these two files)."
                                  : "Verified: the modded program, the BIOS and the disc it runs from match each other. It is this mod's own program; the original game has another one.";
    case scd::State::no_program:
      if (!info.variant.empty() && layout_.scd_build_problem.empty()) return "The selected mod has not been installed yet. Install builds its own version on this computer; the original game is never played in its place.";
      return layout_.scd_build_problem.empty() ? std::string("No program yet. Choose Build: Segarecomp compiles one from your " + std::string(native ? "disc" : "BIOS and disc") + " on this computer. You can also import a verified prebuilt program.")
                                               : scd::message(scd::Refusal::unsupported_build);
    default: return scd::message(info.scd.refusal, info.scd.detail);
  }
}

fs::path App::scd_dir(const LibraryEntry &entry) const { return scd_variant_dir(library_dir_, entry, entry.selected_variant); }   // SEG-148-T016: the selected variant's own folder

std::vector<fs::path> App::scd_recordings(const LibraryEntry &entry) const {
  std::vector<fs::path> out;
  std::error_code ec;
  const fs::path dir = scd_dir(entry) / "recordings";
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end && out.size() < 4096; it.increment(ec)) {
    std::error_code sec;
    if (it->is_regular_file(sec) && !it->is_symlink(sec) && it->path().extension() == ".txt") out.push_back(it->path());
  }
  std::sort(out.begin(), out.end(), [](const fs::path &a, const fs::path &b) { return a.filename() > b.filename(); });
  if (out.size() > 6) out.resize(6);
  return out;
}

// SEG-146-T006: a Genesis game's recordings live beside its Sega CD siblings, one folder per image (the first 16 hex digits of its digest).
fs::path App::session_dir(const LibraryEntry &entry) const { return library_dir_ / "sessions" / "genesis" / entry.sha256.substr(0, 16); }

std::vector<fs::path> App::session_recordings(const LibraryEntry &entry) const {
  std::vector<fs::path> out;
  std::error_code ec;
  for (fs::directory_iterator it(session_dir(entry), ec), end; !ec && it != end && out.size() < 4096; it.increment(ec)) {
    std::error_code sec;
    if (it->is_regular_file(sec) && !it->is_symlink(sec) && it->path().extension() == ".rec") out.push_back(it->path());
  }
  std::sort(out.begin(), out.end(), [](const fs::path &a, const fs::path &b) { return a.filename() > b.filename(); });
  if (out.size() > 6) out.resize(6);
  return out;
}

// ---------------------------------------------------------------- jobs

void App::scd_start_import(const std::string &target_id, const fs::path &bios, const fs::path &overlay, const fs::path &program, const std::string &variant, const std::string &overlay_sha) {
  (void)bios;   // a NEW game is added through the Add game review (commit_review); this is only the attach / re-verify of an existing entry
  if (scd_import_job_.valid()) { toast("A Sega CD check is already running.", true); return; }
  const LibraryEntry *existing = target_id.empty() ? nullptr : catalog_.find_id(target_id);
  if (existing == nullptr) return;
  scd::EntryRecord record = existing->scd_record(variant);
  if (!program.empty() && !variant.empty()) {   // ADR 0363: a just-built mod reads the user's own disc; one that edits it does so with the build's overlay over it
    record.cue_path = existing->sega_cd.cue_path;
    record.cue_size = existing->sega_cd.cue_size;
    record.cue_sha256 = existing->sega_cd.cue_sha256;
    record.overlay_path = overlay.empty() ? std::string() : u8s(overlay);
    record.overlay_sha256 = overlay.empty() ? std::string() : overlay_sha;
    record.disc_files.clear();
    record.disc_verified = false;
  }
  scd_import_variant_ = variant;
  scd_done_ = 0;
  scd_cancel_ = false;
  scd_import_target_ = target_id;
  scd_import_reverify_ = program.empty();
  std::uint64_t total = 0;
  std::error_code ec;
  const auto size_of = [&](const fs::path &p) { return p.empty() ? std::uint64_t{0} : static_cast<std::uint64_t>(fs::is_regular_file(p, ec) ? fs::file_size(p, ec) : 0); };
  total = size_of(from_u8(record.bios_path)) + size_of(from_u8(record.cue_path)) + size_of(program.empty() ? from_u8(record.program.path) : program);
  for (const auto &f : record.disc_files) total += f.size;
  scd_total_ = total;
  // Re-verify (no program given) or attach a program: both measure everything against the entry's recorded BIOS and CUE.
  const fs::path chosen = program.empty() ? from_u8(record.program.path) : program;
  scd_import_job_ = std::async(std::launch::async, [record, chosen, this] {
    hold_for_test(scd_cancel_);
    if (scd_cancel_.load()) return scd::ImportResult{};   // cancelled before it began: nothing was measured
    return scd::attach_program(record, chosen, &scd_done_, &scd_cancel_);
  });
  trace("scd=verify_started target=existing");
}

bool App::scd_can_build(const LibraryEntry &entry, const StatusInfo &info) const {
  if (!info.sega_cd || !layout_.scd_build_problem.empty() || !layout_.problem.empty()) return false;
  // SEG-109-T003: like a native game, Build is offered while another build runs or a check/cleanup is busy (the request joins the FIFO); only this game's own
  // running/queued build and a running or starting game refuse it.
  if (is_building(entry.id()) || is_queued(entry.id()) || game_ || scd_launch_job_.valid()) return false;
  if (inputs_unusable(info.scd.refusal)) return false;   // the inputs must be in place; a program problem (missing, mismatched, stale) is what a build fixes
  return (entry.sega_cd.native() || !entry.sega_cd.bios_path.empty()) && !entry.sega_cd.cue_path.empty();
}

void App::scd_start_build(const std::string &id) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || entry->platform_id != "sega-cd") return;
  if (!layout_.scd_build_problem.empty() || !layout_.problem.empty()) {
    show_message("Sega CD games cannot be built here", {scd::message(scd::Refusal::unsupported_build), layout_.scd_build_problem.empty() ? layout_.problem : layout_.scd_build_problem,
                                                          "Open the game and use Import program... to attach a prebuilt program."});
    trace("build=refused reason=unsupported_build platform=sega-cd");
    return;
  }
  if (scd_build_ || game_ || scd_import_job_.valid() || scd_launch_job_.valid() || (scd_mod_job_.valid() && scd_mod_target_ == id)) { toast("Wait for the running game, build or check to finish.", true); return; }
  scd_build_key_ = "scd-" + entry->sha256.substr(0, 16);
  if (!busy_.try_begin_build(scd_build_key_)) { scd_build_key_.clear(); toast("Cleanup is running; try again in a moment.", true); return; }
  const std::string variant = entry->selected_variant;
  const scd::Status quick = scd_variant_status(*entry, variant, library_dir_);
  if (mod_unusable(quick.refusal)) {   // SEG-148-T016: the selected mod itself: nothing is built, and nothing else is built in its place
    busy_.end_build(scd_build_key_);
    scd_build_key_.clear();
    show_message("The selected mod cannot be installed", {scd::message(quick.refusal, quick.detail)});
    trace(std::string("build=refused reason=") + scd::code(quick.refusal) + " platform=sega-cd");
    return;
  }
  if (inputs_unusable(quick.refusal)) {
    busy_.end_build(scd_build_key_);
    scd_build_key_.clear();
    if (entry->sega_cd.native()) show_message("The disc is not available", {scd::message(quick.refusal, quick.detail), "Locate the file first; the build reads it."});
    else show_message("The BIOS or the disc is not available", {scd::message(quick.refusal, quick.detail), "Locate the file first; the build reads both."});
    trace(std::string("build=refused reason=") + scd::code(quick.refusal) + " platform=sega-cd");
    return;
  }
  std::error_code ec;
  fs::create_directories(scd_dir(*entry), ec);
  ScdBuildRequest request;
  request.bios = from_u8(entry->sega_cd.bios_path);
  request.native_firmware = entry->sega_cd.native();
  request.cue = from_u8(entry->sega_cd.cue_path);
  request.out_dir = scd_variant_dir(library_dir_, *entry, variant) / "build";
  if (const InstalledPatch *mod = entry->find_patch(variant); mod != nullptr) {
    request.package = library_dir_ / "patches" / (variant + ".segapatch");
    request.package_identity = variant;
    request.edits_disc = mod->edits_disc;
  }
  {   // SEG-103-T007: the stored selection, exactly; File-first unless the user chose Compatibility or the experimental Optimized for this game (ADR 0363)
    const std::string mode = scd::selected_build_mode(entry->sega_cd);
    request.mode = mode == "file_first" ? ScdBuildMode::file_first : mode == "optimized" ? ScdBuildMode::optimized : ScdBuildMode::compatibility;
    request.default_mode = scd::build_mode_is_default(entry->sega_cd);
  }
  {   // ADR 0407: the disc's recompilation map. As for the other consoles, the official catalog is asked only when the online catalog is on; scripted runs never reach a real network.
    remote::Transport transport;
    if (catalog_enabled() && (SDL_getenv("SEGARECOMP_CATALOG_FIXTURE") != nullptr || (script_.empty() && !autoplay_ && shot_path_.empty()))) transport = catalog_transport();
    request.map = [library = library_dir_, cue = request.cue, transport] { return maps::for_disc(library, cue, transport); };
  }
  const ScdBuildMode request_mode = request.mode;
  scd_build_ = std::make_unique<ScdBuildJob>(std::move(request), layout_);
  scd_build_id_ = id;
  scd_build_variant_ = variant;
  failures_.erase(id);
  diagnostics_.erase(id);
  scd_build_notes_.erase(id);
  scd_built_.erase(id);   // a leftover result of an earlier build whose import was refused must never label another program
  trace(std::string("build=started platform=sega-cd mode=") + scd_build_mode_code(request_mode) + (variant.empty() ? "" : " variant=modded"));
}

void App::scd_finish_build() {
  scd_build_->wait();
  const BuildOutcome outcome = scd_build_->outcome();
  const std::string message = scd_build_->message(), summary = scd_build_->summary();
  const bool built_experimental = scd_build_->built_experimental();
  const std::string built_mode = scd_build_->built_mode();
  const ScdFileFirstReport inventory = scd_build_->file_first_report();
  const fs::path program = scd_build_->program(), overlay = scd_build_->disc_overlay(), failed_log = scd_build_->log_file(true);
  const std::string overlay_sha = scd_build_->disc_overlay_sha256();
  const bool no_inventory = scd_build_->file_first_unavailable();
  const std::string built_outcome = scd_build_->outcome_class(), built_stop = scd_build_->outcome_stop();
  const std::string id = scd_build_id_, variant = scd_build_variant_;
  busy_.end_build(scd_build_key_);
  scd_build_.reset();
  scd_build_id_.clear();
  scd_build_variant_.clear();
  scd_build_key_.clear();
  if (outcome != BuildOutcome::succeeded) scd_retry_id_.clear();
  if (outcome == BuildOutcome::cancelled) {
    last_build_outcome_ = "cancelled";
    trace("build=cancelled platform=sega-cd");
    toast("Build cancelled.");
    request_status_refresh();
    request_scan();
    return;
  }
  if (outcome != BuildOutcome::succeeded) {
    last_build_outcome_ = "failed";
    failures_[id] = message;
    diagnostics_[id] = read_tail(failed_log, 24000);
    trace("build=failed platform=sega-cd message=" + message);
    toast("Build failed: " + message, true);
    request_status_refresh();
    request_scan();
    return;
  }
  last_build_outcome_ = "ok";
  scd_build_notes_[id] = summary;
  scd_built_[id] = ScdBuiltInfo{built_experimental, built_mode, built_mode == "file_first" ? (inventory.complete ? "complete" : "incomplete") : no_inventory ? "unavailable" : "", built_outcome, built_stop};
  trace("scd=build_outcome class=" + (built_outcome.empty() ? std::string("-") : built_outcome) + " stop=" + (built_stop.empty() ? std::string("none") : built_stop));
  trace(std::string("build=ok platform=sega-cd policy=") + (built_experimental ? "experimental_optimized" : "compatibility") + " mode=" + built_mode +
        (built_mode == "file_first" ? std::string(" file_first_inventory=") + (inventory.complete ? "complete" : "incomplete") : no_inventory ? std::string(" file_first_inventory=unavailable") : std::string()));
  // The built program is verified exactly like an imported one: it is bound to this entry's BIOS and disc only if its own statement matches.
  scd_start_import(id, {}, overlay, program, variant, overlay_sha);
}

void App::scd_poll() {
  scd_poll_mod();
  scd_poll_identify();
  if (scd_build_ && scd_build_->finished()) scd_finish_build();
  if (scd_import_job_.valid() && scd_import_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    scd::ImportResult result = scd_import_job_.get();
    const std::string target = scd_import_target_, variant = scd_import_variant_;
    scd_import_target_.clear();
    scd_import_variant_.clear();
    if (scd_cancel_.load() && !result.program_attached) {   // the user cancelled the check: nothing is changed and no refusal is shown for what was only interrupted
      scd_cancel_ = false;
      scd_built_.erase(target);
      request_status_refresh();
      toast("Check cancelled. Nothing was changed.");
      trace("scd=verify_cancelled");
      return;
    }
    scd_cancel_ = false;
    if (LibraryEntry *entry = catalog_.find_id(target); entry != nullptr && (variant.empty() || entry->find_patch(variant) != nullptr)) {
      const scd::EntryRecord before = entry->scd_record(variant);
      // A mod's program is only ever the one this launcher built from the approved package: what "Verify again" finds at its place must be that very file.
      if (result.program_attached && !variant.empty() && scd_import_reverify_ && result.record.program.sha256 != before.program.sha256) { result = scd::ImportResult{}; result.refusal = scd::Refusal::program_changed; }
      if (result.program_attached) {
        const bool same_program = !before.program.sha256.empty() && before.program.sha256 == result.record.program.sha256;
        scd::EntryRecord after = result.record;
        after.experimental_m3 = before.experimental_m3;   // the build choice is the user's; importing a program never changes it
        after.file_first = before.file_first;
        after.ram_cartridge = before.ram_cartridge;
        after.disc_identity = before.disc_identity;
        const auto built = scd_built_.find(target);   // a program the launcher just built carries the product's structured result
        const bool just_built = built != scd_built_.end();
        if (just_built) {
          entry->last_built_at = now_seconds();   // the same "Last installed" fact a native build records
          entry->archived = false;
          // The keep-last-N / soft-limit policies run as after a native build (they only ever remove generated build folders, never a save; see storage.hpp).
          if (settings_.cleanup.mode == "keep_last_n" || settings_.cleanup.mode == "soft_limit") policy_eval_pending_ = true;
          after.program_experimental = built->second.experimental;
          after.program_built_mode = built->second.mode;
          after.program_file_first_inventory = built->second.inventory;
          after.program_outcome = built->second.outcome;
          after.program_stop = built->second.stop;
          scd_built_.erase(built);
        } else if (same_program) {   // verifying the same program again does not forget how it was built
          after.program_experimental = before.program_experimental;
          after.program_built_mode = before.program_built_mode;
          after.program_file_first_inventory = before.program_file_first_inventory;
          after.program_outcome = before.program_outcome;
          after.program_stop = before.program_stop;
        } else {   // an imported different program: how it was built is unknown and is not invented (the earlier program's label must not carry over)
          after.program_experimental = false;
          after.program_built_mode.clear();
          after.program_file_first_inventory.clear();
          after.program_outcome.clear();
          after.program_stop.clear();
        }
        entry->store_scd_record(variant, after);
        save_catalog();
        request_status_refresh();
        request_scan();
        toast(just_built ? "Build finished: " + entry->title() + "." : "Program verified and bound to this game.");
        trace("scd=program_attached");
        if (just_built && scd_retry_id_ == target) { scd_retry_id_.clear(); scd_play(target, 0); }
      } else {
        scd_built_.erase(target);   // the just-built program was refused: its build result describes nothing
        request_scan();
        if (scd_import_reverify_) {  // "Verify again" found a difference: the earlier verification no longer stands
          scd::EntryRecord unverified = before;
          unverified.disc_verified = false;
          entry->store_scd_record(variant, unverified);
          save_catalog();
          request_status_refresh();
        }
        show_message(scd_import_reverify_ ? "Verification failed" : "This program cannot be used", {scd::message(result.refusal, result.detail)});
        trace(std::string("scd=program_refused refusal=") + scd::code(result.refusal));
      }
    }
  }
  if (scd_launch_job_.valid() && scd_launch_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const scd::Plan plan = scd_launch_job_.get();
    const std::string id = scd_launch_id_, variant = scd_launch_variant_;
    scd_launch_id_.clear();
    LibraryEntry *entry = catalog_.find_id(id);
    if (entry == nullptr) return;
    if (scd::EntryRecord record = entry->scd_record(variant); scd::adopt_firmware_statement(record, plan)) { entry->store_scd_record(variant, record); save_catalog(); }   // so the cheap status check knows it, too
    if (plan.status.state != scd::State::ready) {
      failures_[id] = scd::message(plan.status.refusal, plan.status.detail);
      diagnostics_[id] = std::string("Refused before launch: ") + scd::code(plan.status.refusal) + "\n" + failures_[id];
      trace(std::string("scd=launch_refused refusal=") + scd::code(plan.status.refusal) + " state=" + scd::state_label(plan.status.state));
      request_status_refresh();
      return;
    }
    if (scd::EntryRecord record = entry->scd_record(variant); plan.program_mtime != 0 && plan.program_mtime != record.program.mtime) { record.program.mtime = plan.program_mtime; entry->store_scd_record(variant, record); save_catalog(); }
    scd_spawn(id, plan);
  }
}

// ADR 0372: the one setting of the backup RAM cartridge (Game > Advanced), for the game and its mods. It applies at the next start; the file stays when it is turned off.
void App::scd_set_ram_cartridge(const std::string &id, bool on) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || entry->platform_id != "sega-cd" || entry->sega_cd.ram_cartridge == on) return;
  if ((game_ && game_id_ == id) || (scd_launch_job_.valid() && scd_launch_id_ == id)) { toast("Close the game first.", true); trace("scd=cartridge_setting_refused reason=running"); return; }
  entry->sega_cd.ram_cartridge = on;
  save_catalog();
  trace(std::string("scd=cartridge_setting on=") + (on ? "1" : "0"));
}

void App::scd_play(const std::string &id, int mode, const fs::path &script) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || entry->platform_id != "sega-cd") return;
  if (game_ || scd_launch_job_.valid() || scd_import_job_.valid() || (scd_build_ && scd_build_id_ == id) || (scd_mod_job_.valid() && scd_mod_target_ == id)) { toast("Wait for the running game, build or check to finish.", true); return; }
  {
    std::error_code ec;
    fs::create_directories(scd_dir(*entry) / "recordings", ec);
    if (ec) { show_message("The game could not be installed", {"The folder for this game's run files cannot be written: " + ec.message()}); return; }
  }
  scd::RunOptions options;
  options.report = scd_dir(*entry) / "last-report.json";
  // Normal play loads and persists the player's save; a replay or a recording starts from a defined image and never touches it (ADR 0252).
  const scd::BackupStatus save = scd::prepare_backup_ram(options, scd_dir(*entry), mode == 0 && !scd_record_);
  if (save != scd::BackupStatus::ok && save != scd::BackupStatus::created) { show_message("The game could not be installed", {scd::describe_backup(save)}); return; }
  const scd::BackupStatus cartridge = scd::prepare_ram_cartridge(options, scd_dir(*entry), entry->sega_cd.ram_cartridge, mode == 0 && !scd_record_);
  if (cartridge != scd::BackupStatus::ok && cartridge != scd::BackupStatus::created) { show_message("The game could not be installed", {scd::describe_ram_cartridge(cartridge)}); trace("scd=cartridge_refused"); return; }
  // SEG-154: a recording and a replay get a freshly formatted scratch cartridge: the recording's of the game's setting, the replay's the one its script names.
  if ((mode == 0 && scd_record_ && entry->sega_cd.ram_cartridge) || mode != 0) {
    std::size_t bytes = 0;
    scd::BackupStatus session = scd::BackupStatus::ok;
    if (mode == 0) {
      session = scd::recording_ram_cartridge_bytes(scd_dir(*entry), bytes);
    } else {
      const scd::ScriptCartridge declared = scd::script_ram_cartridge(script);
      if (!declared.valid) { show_message("This recording cannot be replayed", {"It names a backup RAM cartridge this version does not understand. It was made by another version, or the file is damaged."}); trace("scd=replay_refused reason=cartridge"); return; }
      bytes = declared.bytes;
    }
    if (session == scd::BackupStatus::ok && bytes != 0) session = scd::prepare_session_ram_cartridge(options, scd_dir(*entry), bytes);
    if (session != scd::BackupStatus::ok) { show_message("The game could not be installed", {scd::describe_ram_cartridge(session)}); trace("scd=cartridge_refused"); return; }
  }
  if (mode == 0 && scd_record_) options.record_to = scd_dir(*entry) / "recordings" / ("session-" + std::to_string(unix_now()) + ".txt");
  if (mode != 0) options.replay_from = script;
  if (mode == 2) options.until_tick = scd::replay_end_tick(script);  // nobody closes a window that is not there: the replay ends shortly after its last event
  scd_launch_options_ = options;
  scd_launch_windowless_ = mode == 2;
  scd_launch_id_ = id;
  scd_launch_variant_ = entry->selected_variant;
  failures_.erase(id);
  diagnostics_.erase(id);
  scd_last_outcome_.erase(id);
  scd_done_ = 0;
  scd_cancel_ = false;
  // SEG-148-T016: exactly the selected variant or a typed refusal. A mod that is missing, changed, not approved, not built or out of date never becomes a run of the original game.
  scd_launch_job_ = std::async(std::launch::async, [snapshot = *entry, variant = scd_launch_variant_, library = library_dir_, this] { return prepare_scd_variant_launch(snapshot, variant, library, &scd_done_, &scd_cancel_); });
  trace(std::string("scd=play_requested mode=") + (mode == 0 ? (scd_record_ ? "record" : "live") : (mode == 1 ? "replay" : "replay_windowless")) + (scd_launch_variant_.empty() ? "" : " variant=modded"));
}

bool App::scd_spawn(const std::string &id, const scd::Plan &plan) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return false;
  // SEG-154: a program prepared before recordings named the cartridge would record without naming it, or could not read the name: refused before it runs.
  if (!scd_launch_options_.ram_cartridge.empty() && scd_launch_options_.ram_cartridge_out.empty() && !plan.claims.input_script_cartridge) {
    show_message("Update the game", {"This installed version cannot record or replay with the backup RAM cartridge. Update the game, or turn the cartridge off (Advanced) to record without it."});
    trace("scd=cartridge_refused reason=program_too_old");
    return false;
  }
  const std::string key = "scd-" + entry->sha256.substr(0, 16);
  if (!busy_.try_begin_run(key)) { toast("Cleanup is running; try again in a moment.", true); return false; }
  const std::string variant = scd_launch_variant_;
  const fs::path run_dir = scd_variant_dir(library_dir_, *entry, variant);
  std::error_code ec;
  fs::remove(scd_launch_options_.report, ec);
  std::vector<std::pair<std::string, std::string>> environment;
  if (scd_launch_windowless_) {
    environment = {{"SDL_VIDEODRIVER", "dummy"}, {"SDL_AUDIODRIVER", "dummy"}, {"SEGARECOMP_VIEWER_UNTHROTTLED", "1"}, {"SEGARECOMP_VIEWER_NO_STOP_SCREEN", "1"}};
  }
  // SEG-132 (ADR 0279): save states and rewind live in the game's own folder (<game folder>/states/) and are offered only for normal play -- the same sessions that load and persist the
  // player's backup RAM. A replay, a "No window" replay and a recording never receive the folder (and the viewer refuses a scripted or recorded input regardless).
  const bool playing = !scd_launch_options_.backup_ram_out.empty() && !scd_launch_windowless_;
  if (!scd_launch_options_.backup_ram_out.empty()) environment.emplace_back("SEGARECOMP_SAVE_DIR", run_dir.string());
  if (playing) {
    environment.emplace_back("SEGARECOMP_AUTO_SAVE", "1");
    if (resume_id_ == id && (entry->resume_key == key + "/" + variant || entry->resume_key == stop_moment_key(*entry))) environment.emplace_back("SEGARECOMP_RESUME", "1");
  }
  resume_id_.clear();
  if (entry->sha256.size() == 64U) environment.emplace_back("SEGARECOMP_PROFILE_ID", entry->sha256);  // SEG-123: the per-game widescreen profile key (platform sega-cd + this identity)
  if (const InstalledPatch *mod = entry->find_patch(variant); mod != nullptr) {   // a mod's presentation defaults and its own viewer profile (ADR 0265/0332), exactly as for a Genesis mod
    environment.emplace_back("SEGARECOMP_PATCH_ID", variant);
    if (!mod->widescreen.empty()) environment.emplace_back("SEGARECOMP_PATCH_WIDESCREEN", mod->widescreen);
    if (!mod->side_style.empty()) environment.emplace_back("SEGARECOMP_PATCH_SIDE_STYLE", mod->side_style);
    if (!mod->options.empty()) environment.emplace_back("SEGARECOMP_PATCH_OPTIONS", mod->options);
  }
  RomView view = view_from_entry(*entry);
  view.sha256.clear();  // the entry identity is not a ROM digest: the viewer's System page must not present it as one
  sv_diag_yield_exclusive_devices(diag_);  // a libusb-driven controller can be opened by one process only: free it for the viewer
  game_ = std::make_unique<GameRun>(view, layout_, plan.program, run_dir / "run.log", scd::run_arguments(plan, scd_launch_options_), environment, true);
  if (!game_->started()) {
    sv_diag_reclaim_exclusive_devices(diag_);
    busy_.end_run(key);
    game_.reset();
    failures_[id] = "The program could not be started.";
    diagnostics_[id] = failures_[id];
    trace("scd=spawn_failed");
    request_status_refresh();
    return false;
  }
  session_started_ = playing ? SDL_GetTicks() : 0;
  ran_key_ = key;
  game_is_scd_ = true;
  game_id_ = id;
  game_key_ = key;
  game_dir_ = run_dir;
  game_scd_variant_ = variant;
  game_scd_options_ = scd_launch_options_;
  game_view_ = view;
  restarted_this_play_ = false;
  trace(std::string("scd=run_started windowless=") + (scd_launch_windowless_ ? "1" : "0") + " recording=" + (scd_launch_options_.record_to.empty() ? "0" : "1") + (variant.empty() ? "" : " variant=modded"));
  return true;
}

void App::scd_finish_run() {
  const int exit_code = game_->exit_code();
  const std::string id = game_id_;
  const std::string variant = game_scd_variant_;
  const scd::RunOptions options = game_scd_options_;
  game_.reset();
  sv_diag_reclaim_exclusive_devices(diag_);
  busy_.end_run(game_key_);
  game_id_.clear();
  game_is_scd_ = false;
  const scd::Outcome outcome = scd::read_outcome(options.report, exit_code);
  const bool missing = exit_code == 10 && scd_missing_code_class(outcome.stop_class) && options.replay_from.empty();
  const bool moment = missing && session_started_ != 0 && run_log_saved_auto_state(game_dir_ / "run.log");
  std::string text = scd::describe_outcome(outcome);
  std::string save_problem;
  switch (scd::finish_backup_ram(options, exit_code)) {
    case scd::SaveOutcome::stored: text += " Save data stored."; break;
    case scd::SaveOutcome::kept_run_failed: text += " The run did not end cleanly, so its save data was not stored; the previous save was kept."; break;
    case scd::SaveOutcome::kept_commit_failed: save_problem = "The game's save data could not be stored; the previous save was kept."; break;
    case scd::SaveOutcome::not_requested: break;
  }
  const scd::SaveOutcome cartridge = scd::finish_ram_cartridge(options, exit_code);
  if (const std::string problem = scd::ram_cartridge_run_problem(options, exit_code, cartridge); !problem.empty()) save_problem += (save_problem.empty() ? "" : " ") + problem;
  if (cartridge != scd::SaveOutcome::not_requested) trace(std::string("scd=cartridge_") + (cartridge == scd::SaveOutcome::stored ? "stored" : "kept"));
  if (outcome.report_read && !options.replay_from.empty()) text += " Replay: " + std::to_string(outcome.frames) + " frames, " + std::to_string(outcome.input_events) + " input events.";
  trace("scd=run_exited code=" + std::to_string(exit_code) + " stop=" + (outcome.stop_class.empty() ? std::string("none") : outcome.stop_class) + " live=" + (outcome.live_outcome.empty() ? std::string("none") : outcome.live_outcome));
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry != nullptr) {
    catalog_.record_run(*entry, exit_code, exit_code == 0 ? "clean" : "failed", now_seconds());
    end_session(*entry, game_dir_ / "run.log");
    if (moment) entry->resume_key = stop_moment_key(*entry);
    scd::EntryRecord record = entry->scd_record(variant);
    record.last_stop = outcome.result == "stopped" ? outcome.stop_class : std::string();
    entry->store_scd_record(variant, record);
    save_catalog();
    if (!options.record_to.empty()) {
      std::error_code ec;
      if (fs::is_regular_file(options.record_to, ec)) toast("Input recording saved (" + std::to_string(outcome.input_events) + " events).");
    }
  }
  if (!save_problem.empty()) { text += " " + save_problem; failures_[id] = save_problem; toast(save_problem, true); }
  scd_last_outcome_[id] = text;
  if (missing && entry != nullptr) {
    diagnostics_[id] = read_tail(game_dir_ / "run.log", 24000);
    const scd::EntryRecord record = entry->scd_record(variant);
    const std::string mode = record.program_built_mode.empty() ? std::string(scd::selected_build_mode(entry->sega_cd)) : record.program_built_mode;
    RetryOffer offer;
    if (layout_.scd_build_problem.empty() && layout_.problem.empty()) offer = retry_offer(mode != "compatibility", mode == "file_first" && scd_uses_map(*entry));
    offer_retry(*entry, offer, outcome.stop_class, moment);
  }
  // A clean close and a typed execution stop are shown as the end of the run; a refusal or an unexpected status is a failure with its log.
  const bool typed_stop = exit_code == 10;
  if (exit_code != 0 && !typed_stop && exit_code != 11) {
    failures_[id] = text;
    diagnostics_[id] = read_tail(game_dir_ / "run.log", 24000);
  }
  request_status_refresh();
  request_scan();   // the run may have stored a save: the storage measurements follow
}

// ---------------------------------------------------------------- saves of another version of the same disc

const std::vector<App::ScdSaveOffer> &App::scd_save_offers(const LibraryEntry &entry) {
  const Uint64 now = SDL_GetTicks();
  if (scd_offers_id_ == entry.id() && now < scd_offers_at_ + 1000U) return scd_offers_;
  scd_offers_id_ = entry.id();
  scd_offers_at_ = now;
  scd_offers_.clear();
  if (!entry.selected_variant.empty()) return scd_offers_;
  for (const LibraryEntry *other : scd_siblings(catalog_.entries(), entry)) {
    const fs::path from = scd_variant_dir(library_dir_, *other, {}), to = scd_variant_dir(library_dir_, entry, {});
    ScdSaveOffer offer{other->id(), scd_firmware_name(*other), scd::plan_save_import(from / "backup-ram.bin", to / "backup-ram.bin"), scd::check_ram_cartridge_import(from, to)};
    if (offer.has_cartridge() || offer.plan.possible() || offer.plan.step == scd::SaveImport::destination_unreadable || offer.plan.step == scd::SaveImport::source_inconsistent) scd_offers_.push_back(std::move(offer));
  }
  return scd_offers_;
}

// Running, about to run, building or being checked: its save file may be written at any moment.
bool App::scd_saves_in_use(const std::string &id) const {
  return (game_ && game_id_ == id) || (scd_launch_job_.valid() && scd_launch_id_ == id) || is_building(id) || (scd_import_job_.valid() && scd_import_target_ == id);
}

void App::scd_ask_import_saves(const std::string &id, const ScdSaveOffer &offer) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || modal_.kind != Modal::Kind::none) return;
  if (!offer.plan.possible() && !offer.has_cartridge()) { show_message("The saves cannot be copied", {scd::save_import_message(offer.plan.step)}); trace(std::string("scd=saves_refused reason=") + scd::save_import_code(offer.plan.step)); return; }
  if (scd_saves_in_use(id) || scd_saves_in_use(offer.source_id)) { toast("Wait until neither version of this game is running, building or being checked.", true); trace("scd=saves_refused reason=in_use"); return; }
  modal_ = Modal{};
  modal_.kind = Modal::Kind::import_saves;
  const bool replaces = offer.plan.step == scd::SaveImport::needs_replace || offer.cartridge == scd::CartridgeImport::needs_replace;
  modal_.title = replaces ? "Replace this game's saves?" : "Copy saves?";
  modal_.ids = {id};
  modal_.target = offer.source_id;
  modal_.saves = offer.plan;
  modal_.cartridge = offer.cartridge;
  modal_.lines.clear();
  if (offer.plan.possible()) modal_.lines.push_back("Copied from the " + offer.source_name + " version: " + scd::describe_medium(offer.plan.from) + ".");
  else if (offer.plan.step != scd::SaveImport::source_missing && offer.plan.step != scd::SaveImport::source_empty && offer.plan.step != scd::SaveImport::nothing_to_do)
    modal_.lines.push_back("The console's own saves are not copied. " + scd::save_import_message(offer.plan.step));
  if (offer.has_cartridge()) modal_.lines.push_back("The backup RAM cartridge of the " + offer.source_name + " version is copied, and turned on for this game if it is on there.");
  if (offer.cartridge == scd::CartridgeImport::needs_replace)
    modal_.lines.push_back("This game already has a cartridge with data on it. It is replaced as a whole, and kept first as a ram-cartridge.kept file in this game's folder.");
  if (offer.plan.step == scd::SaveImport::needs_replace)
    modal_.lines.push_back("This game already has save data (" + scd::describe_medium(offer.plan.to) + "). It is replaced as a whole, and kept first as " + u8s(offer.plan.keep_as.filename()) + " in " + u8s(offer.plan.keep_as.parent_path()) + ".");
  modal_.lines.push_back("Only the in-game saves are copied. Save states, rewind data and recordings belong to the firmware they were made with and do not move.");
  trace(std::string("scd=saves_asked step=") + scd::save_import_code(offer.plan.step) + " files=" + std::to_string(offer.plan.from.files.size()));
}

void App::scd_import_saves_confirmed(const Modal &m) {
  const std::string id = m.ids.empty() ? std::string() : m.ids.front();
  if (catalog_.find_id(id) == nullptr || catalog_.find_id(m.target) == nullptr) return;
  if (scd_saves_in_use(id) || scd_saves_in_use(m.target)) { toast("Wait until neither version of this game is running, building or being checked.", true); trace("scd=saves_refused reason=in_use"); return; }
  if (other_launcher_running()) { show_message("The saves were not copied", {"Another Segarecomp is open and may be running or building one of the two versions. Close it, then try again."}); trace("scd=saves_refused reason=other_instance_running"); return; }
  if (maintenance_active() || restart_needed_for_move()) { toast("Finish the cleanup or the move of your data first.", true); trace("scd=saves_refused reason=maintenance"); return; }
  std::string copied, kept;
  if (m.saves.possible()) {
    const scd::SaveImportResult result = scd::import_saves(m.saves, true);   // the sheet said what is replaced and where it is kept
    scd_offers_id_.clear();
    request_scan();
    if (result.outcome != scd::SaveImport::imported) {   // the cartridge is left as it is, too
      show_message("The saves were not copied", {scd::save_import_message(result.outcome)});
      trace(std::string("scd=saves_refused reason=") + scd::save_import_code(result.outcome) + (result.kept.empty() ? "" : " kept=" + u8s(result.kept.filename())));
      return;
    }
    copied = scd::describe_medium(m.saves.from);
    if (!result.kept.empty()) kept = u8s(result.kept.filename());
    trace("scd=saves_imported" + (kept.empty() ? std::string() : " kept=" + kept));
  }
  if (m.cartridge == scd::CartridgeImport::ready || m.cartridge == scd::CartridgeImport::needs_replace) {
    const LibraryEntry *from = catalog_.find_id(m.target);
    const bool on = from->sega_cd.ram_cartridge;
    // replace only when the sheet said so: a cartridge that appeared since is not touched
    const scd::CartridgeImportResult result = scd::import_ram_cartridge(scd_variant_dir(library_dir_, *from, {}), scd_variant_dir(library_dir_, *catalog_.find_id(id), {}), m.cartridge == scd::CartridgeImport::needs_replace);
    scd_offers_id_.clear();
    request_scan();
    trace(std::string("scd=cartridge_import reason=") + scd::cartridge_import_code(result.outcome) + (result.kept.empty() ? "" : " kept=" + u8s(result.kept.filename())));
    if (result.outcome != scd::CartridgeImport::imported && result.outcome != scd::CartridgeImport::nothing_to_do) {
      show_message("The backup RAM cartridge was not copied", {"The cartridge of this game was left as it is." + (copied.empty() ? std::string() : " The console's own saves were copied.")});
      return;
    }
    if (on) scd_set_ram_cartridge(id, true);
    copied += (copied.empty() ? "" : " and ") + std::string("the backup RAM cartridge");
    if (!result.kept.empty()) kept += (kept.empty() ? "" : " and ") + u8s(result.kept.filename());
  }
  if (!copied.empty()) toast("Saves copied: " + copied + "." + (kept.empty() ? std::string() : " The previous saves are kept as " + kept + "."));
}

// After a game was added: its other version's saves are offered once, while it has none of its own. A build of the new game waits for the answer (update_jobs).
void App::scd_pump_save_offers() {
  while (!scd_save_ask_.empty()) {
    if (modal_.kind != Modal::Kind::none || picker_.open || game_ || maintenance_active()) return;
    const std::string id = scd_save_ask_.front();
    if (scd_saves_in_use(id)) return;
    scd_save_ask_.erase(scd_save_ask_.begin());
    const LibraryEntry *entry = catalog_.find_id(id);
    if (entry == nullptr) continue;
    scd_offers_id_.clear();
    const std::vector<ScdSaveOffer> offers = scd_save_offers(*entry);
    const auto offer = std::find_if(offers.begin(), offers.end(), [this](const ScdSaveOffer &o) { // only what replaces nothing is offered unasked
      return (o.plan.step == scd::SaveImport::ready || o.cartridge == scd::CartridgeImport::ready) && o.plan.step != scd::SaveImport::needs_replace && o.cartridge != scd::CartridgeImport::needs_replace && !scd_saves_in_use(o.source_id);
    });
    if (offer != offers.end()) scd_ask_import_saves(id, *offer);
  }
}

// ---------------------------------------------------------------- mods (SEG-148-T016, ADR 0359)

void App::scd_start_mod_job(const LibraryEntry &entry, const std::string &package, bool install, bool trust_native) {
  if (scd_mod_job_.valid()) { toast("A mod check is already running.", true); return; }
  if (data_move_running() || restart_needed_for_move()) { toast("Finish moving your data (and restart) before installing a mod.", true); return; }
  scd_mod_target_ = entry.id();
  if (!install) patch_notices_[entry.id()] = entry.sega_cd.native() ? "Checking the mod against your disc..." : "Checking the mod against your disc and BIOS...";
  patch_refused_.erase(entry.id());
  scd_mod_job_ = std::async(std::launch::async, [snapshot = entry, package, install, trust_native, expected = patch_expected_identity_, library = library_dir_, now = now_seconds()]() mutable {
    ScdModResult r;
    r.id = snapshot.id();
    r.package = package;
    r.install = install;
    const fs::path cue = from_u8(snapshot.sega_cd.cue_path);
    if (install) r.installed = install_patch(snapshot, from_u8(package), cue, library, now, trust_native, expected);
    else r.preview = preview_patch(snapshot, from_u8(package), cue);
    r.entry = std::move(snapshot);
    return r;
  });
  trace(install ? "scd_mod=install_started" : "scd_mod=check_started");
}

void App::scd_poll_mod() {
  if (!scd_mod_job_.valid() || scd_mod_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  if (modal_.kind != Modal::Kind::none || picker_.open) return;   // the result opens a sheet or a message: never over another one
  ScdModResult r = scd_mod_job_.get();
  scd_mod_target_.clear();
  LibraryEntry *entry = catalog_.find_id(r.id);
  if (entry == nullptr) {   // the game was removed meanwhile: a copy stored for it alone goes, too
    const std::string &identity = r.installed.identity;
    if (r.install && r.installed.ok && std::none_of(catalog_.entries().begin(), catalog_.entries().end(), [&](const LibraryEntry &o) { return o.find_patch(identity) != nullptr; })) (void)remove_patch(r.entry, identity, library_dir_);
    return;
  }
  const std::string measured = r.install ? r.entry.sega_cd.disc_identity : r.preview.disc_identity;   // a refused package still measured the disc
  if (!measured.empty() && entry->sega_cd.disc_identity.empty() && entry->sega_cd.cue_sha256 == r.entry.sega_cd.cue_sha256) { entry->sega_cd.disc_identity = measured; save_catalog(); }
  if (!r.install) {
    patch_notices_.erase(r.id);
    show_patch_preview(r.id, r.package, r.preview);
    return;
  }
  if (const InstalledPatch *installed = r.installed.ok ? r.entry.find_patch(r.installed.identity) : nullptr; installed != nullptr) {
    if (InstalledPatch *existing = entry->find_patch(installed->identity); existing != nullptr) {   // the same package again: only its approval and verified defaults can have changed
      existing->native_approved = installed->native_approved;
      existing->widescreen = installed->widescreen;
      existing->side_style = installed->side_style;
      existing->options = installed->options;
    } else {
      entry->patches.push_back(*installed);
    }
  }
  finish_patch_install(r.id, r.installed);
}

bool App::scd_identity_pending(const LibraryEntry &entry) const {
  return entry.platform_id == "sega-cd" && entry.sega_cd.disc_identity.empty() && !entry.sega_cd.cue_path.empty() && scd_identify_tried_.count(entry.id() + entry.sega_cd.cue_path) == 0;
}

void App::scd_poll_identify() {
  if (scd_identify_job_.valid()) {
    if (scd_identify_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const ScdIdentified found = scd_identify_job_.get();
    LibraryEntry *entry = catalog_.find_id(found.id);
    if (entry != nullptr) scd_identify_tried_.insert(entry->id() + entry->sega_cd.cue_path);
    if (entry != nullptr && !found.disc_identity.empty() && found.cue_sha256 == entry->sega_cd.cue_sha256 && !catalog_.read_only()) {
      entry->sega_cd.disc_identity = found.disc_identity;
      save_catalog();
    }
    trace(std::string("scd=identified known=") + (found.disc_identity.empty() ? "0" : "1"));
    return;
  }
  // Only where the answer is shown (the catalog page, or a game's Mods tab), and only while nothing else reads a disc.
  const bool mods_tab = page_ == Page::details && details_tab_ == DetailsTab::mods;
  if ((page_ != Page::catalog && !mods_tab) || !catalog_enabled() || catalog_.read_only() || scd_mod_job_.valid() || build_running() || game_ || maintenance_active()) return;
  for (const LibraryEntry &entry : catalog_.entries()) {
    if (!scd_identity_pending(entry) || (mods_tab && entry.id() != detail_id_)) continue;
    scd_identify_job_ = std::async(std::launch::async, [id = entry.id(), cue = from_u8(entry.sega_cd.cue_path), cancel = &scd_identify_cancel_] {
      const scd::DiscInspection disc = scd::inspect_disc(cue, cancel);
      return ScdIdentified{id, disc.cue_sha256, disc.disc_identity};
    });
    return;
  }
}

// ---------------------------------------------------------------- dialogs

// A mod's program is only ever the one built here from the approved package; importing one is for the original game.
bool App::scd_import_blocked(const std::string &id) {
  const LibraryEntry *target = catalog_.find_id(id);
  if (target == nullptr || target->selected_variant.empty()) return false;
  show_message("This is the modded version", {"Only the program Segarecomp builds from the approved mod package is played as the modded version. Select the original game to import a program for it."});
  trace("scd=program_refused refusal=modded_variant");
  return true;
}

void App::scd_dialog_result(const std::string &purpose, const std::string &id, const std::vector<std::string> &paths) {
  if (paths.empty()) return;
  const std::string &path = paths.front();
  if (purpose == "scd_review_bios") {   // key: "<expected sha256 or empty>:<cue path>" - the review item this BIOS is for
    const std::size_t colon = id.find(':');
    const std::string expected = colon == std::string::npos ? std::string() : id.substr(0, colon), cue = colon == std::string::npos ? id : id.substr(colon + 1);
    for (std::size_t i = 0; i < review_.size(); ++i)
      if (review_[i].sega_cd && review_[i].path == cue) { scd_review_choose_bios(i, from_u8(path), expected); break; }
  }
  else if (purpose == "scd_attach") {
    if (scd_import_blocked(id)) return;
    scd_start_import(id, {}, {}, from_u8(path), {});
  }
  else if (purpose == "scd_locate_bios" || purpose == "scd_locate_cue") {
    LibraryEntry *entry = catalog_.find_id(id);
    if (entry == nullptr) return;
    const bool bios = purpose == "scd_locate_bios";
    const scd::Digest d = scd::hash_file(from_u8(path), bios ? scd::max_bios_bytes : scd::max_cue_bytes);
    if (!d.ok) { show_message("The file could not be read", {d.error}); return; }
    if (d.sha256 != (bios ? entry->sega_cd.bios_sha256 : entry->sega_cd.cue_sha256)) {
      show_message(bios ? "That is a different BIOS" : "That is a different CUE file",
                   {"The chosen file does not match this game (its SHA-256 differs).", "Pick the original file, or add it as a separate game."});
      return;
    }
    (bios ? entry->sega_cd.bios_path : entry->sega_cd.cue_path) = path;
    if (!bios) entry->rom_paths.assign(1, path);
    if (bios) {   // the remembered profile of this BIOS follows its new location (same SHA-256, measured just above)
      scd::BiosProfile profile;
      profile.sha256 = d.sha256;
      profile.size = d.size;
      profile.region = scd::bios_region_of_file(from_u8(path));
      profile.path = path;
      profile.verified_at = unix_now();
      scd_remember_bios(profile);
    }
    save_catalog();
    request_status_refresh();
    toast(bios ? "BIOS location updated." : "Disc location updated.");
  }
}

// ---------------------------------------------------------------- Add game: a Sega CD disc (.cue)

void App::scd_start_inspect(std::vector<std::string> cue_paths) {
  if (cue_paths.empty()) return;
  if (scd_inspect_job_.valid()) { for (auto &p : cue_paths) deferred_paths_.push_back(std::move(p)); return; }
  scd_inspect_cancel_ = false;
  scd_inspect_done_ = 0;
  scd_inspect_total_ = static_cast<int>(cue_paths.size());
  std::vector<scd::BiosProfile> profiles = bios_profiles_;
  scd_inspect_job_ = std::async(std::launch::async, [paths = std::move(cue_paths), profiles = std::move(profiles), cache = cache_root() / "discs", this] {
    std::vector<ScdInspected> out;
    hold_for_test(scd_inspect_cancel_);
    for (const std::string &p : paths) {
      ScdInspected one;
      one.path = p;
      std::string refused;
      if (segarecomp::is_chd(from_u8(p))) {   // the library keeps the unpacked CUE/BIN; everything after works on that
        const segarecomp::ChdUnpacked unpacked = segarecomp::unpack_chd(from_u8(p), cache);
        if (unpacked.error.empty()) one.path = u8s(unpacked.cue);
        else refused = unpacked.error;
      }
      one.disc = scd::inspect_disc(from_u8(one.path), &scd_inspect_cancel_);
      if (!refused.empty()) {
        one.disc.detail = "The CHD could not be unpacked (" + refused + ").";
        one.disc.next_action = "Check the file and the free disk space, then add it again.";
      }
      if (one.disc.verdict == scd::DiscInspection::Verdict::ready) {
        for (const scd::BiosProfile &profile : profiles) {   // revalidated NOW: a remembered profile is only a reference to a file
          ScdReviewBios o;
          o.profile = profile;
          o.state = scd::check_bios_file(from_u8(profile.path), profile.sha256).state;
          one.options.push_back(std::move(o));
        }
      }
      out.push_back(std::move(one));
      scd_inspect_done_.fetch_add(1);
    }
    return out;
  });
  trace("scd=inspect_started count=" + std::to_string(scd_inspect_total_));
}

namespace {
// Does a BIOS header's region contradict the disc's own region characters? Unknown on either side never conflicts.
bool region_conflicts(const std::string &bios_region, const std::string &disc_region) {
  if (bios_region.empty() || disc_region.empty()) return false;
  const char letter = bios_region == "Japan" ? 'J' : bios_region == "USA" ? 'U' : 'E';
  return disc_region.find(letter) == std::string::npos;
}
std::string region_word(const std::string &region) { return region.empty() ? std::string("region not stated") : region; }
std::string file_name_of(const std::string &path) { return u8s(from_u8(path).filename()); }
}  // namespace

// The BIOS step of one review item, from what is known now: nothing chosen yet (request / ambiguity / refusal text) or a verified choice.
static void scd_refresh_review(ReviewItem &item, const std::function<const LibraryEntry *(const std::string &)> &find_identity) {
  ScdReview &r = item.scd;
  item.sega_cd = true;
  item.title = r.disc.title;
  item.entry_id.clear();
  if (r.disc.verdict != scd::DiscInspection::Verdict::ready) {
    item.verdict = ReviewItem::Verdict::invalid;
    item.message = r.disc.detail;
    item.next_action = r.disc.next_action;
    item.selected = false;
    return;
  }
  item.message = "Sega CD disc: " + r.disc.detail;
  if (r.chosen) {
    const std::string identity = r.native ? scd::native_entry_identity(r.disc.cue_sha256) : scd::entry_identity(r.bios_sha256, r.disc.cue_sha256);
    if (const LibraryEntry *existing = find_identity(identity); existing != nullptr) {
      item.verdict = ReviewItem::Verdict::duplicate;
      item.entry_id = existing->id();
      item.title = existing->title();
      item.message = std::string(r.native ? "Already in your library (same disc, with the Segarecomp firmware)." : "Already in your library (same BIOS and disc).") + " Nothing is added or replaced; its saves and recordings stay as they are.";
      item.next_action = "Open the game.";
      item.selected = false;
      return;
    }
    item.verdict = ReviewItem::Verdict::valid;
    item.selected = true;
    if (r.native) item.next_action = "Ready to add without a BIOS (experimental).";
    else item.next_action = "Ready to add with the BIOS below (experimental).";
    return;
  }
  item.verdict = ReviewItem::Verdict::needs_choice;
  item.selected = false;
  item.next_action = r.disc.native_offered() ? "Choose your own BIOS image or the Segarecomp firmware below; nothing is added until you do."
                                             : r.disc.native_detail + " Choose your own BIOS image below; nothing is added until you do.";
}

// SEG-154-T010 (ADR 0366): the native firmware is this item's choice; no BIOS file takes part.
static void use_native_firmware(ScdReview &r) {
  r.chosen = r.native = true;
  r.bios_path.clear();
  r.bios_sha256.clear();
  r.bios_region.clear();
  r.note_error = false;
  r.note = "Using the Segarecomp firmware: no BIOS file is needed. It is experimental and not generally compatible: a game that works with your own BIOS image may stop or not start with it. Mods work only when their package says so. Choose your own BIOS image below instead at any time.";
}

void App::poll_scd_inspect() {
  if (!scd_inspect_job_.valid() || scd_inspect_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  auto inspected = scd_inspect_job_.get();
  const auto find_identity = [this](const std::string &identity) { return catalog_.find("sega-cd", identity); };
  int cancelled = 0;
  for (auto &one : inspected) {
    if (one.disc.verdict == scd::DiscInspection::Verdict::cancelled) { ++cancelled; continue; }
    ReviewItem item;
    item.path = one.path;
    item.sega_cd = true;
    item.scd.disc = std::move(one.disc);
    item.scd.options = std::move(one.options);
    if (!layout_.scd_build_problem.empty() || !layout_.problem.empty()) item.prepare_blocked = "Sega CD games cannot be installed here (its Sega CD runtime is missing), so it can only be added; a verified prebuilt program can be attached on the game's page (Advanced).";
    if (std::any_of(review_.begin(), review_.end(), [&](const ReviewItem &o) { return o.sega_cd && o.path == item.path; })) continue;   // the same disc dropped twice
    if (item.scd.disc.verdict == scd::DiscInspection::Verdict::ready) {
      // Which remembered BIOS may be used without asking? Exactly one that is verified now, and whose header region does not contradict the disc.
      std::size_t usable = 0, pick = 0;
      for (std::size_t i = 0; i < item.scd.options.size(); ++i) {
        ScdReviewBios &o = item.scd.options[i];
        o.region_conflict = region_conflicts(o.profile.region, item.scd.disc.region);
        if (o.state == scd::BiosCheckState::ok) { ++usable; pick = i; }
      }
      const std::size_t total = item.scd.options.size();
      scd_refresh_review(item, find_identity);
      if (usable == 1 && !item.scd.options[pick].region_conflict) {
        item.scd.chosen = true;
        item.scd.bios_path = item.scd.options[pick].profile.path;
        item.scd.bios_sha256 = item.scd.options[pick].profile.sha256;
        item.scd.bios_region = item.scd.options[pick].profile.region;
        item.scd.note = "Using your remembered BIOS (checked just now). Choose another below if you want a different one.";
        scd_refresh_review(item, find_identity);
      } else if (usable > 1) {
        item.scd.note = "More than one verified BIOS is remembered. Choose which one this disc uses; it is never guessed.";
      } else if (usable == 1) {
        item.scd.note = "The remembered BIOS declares a different region than this disc. Use it only if you mean to, or choose another.";
      } else if (total > 0) {
        item.scd.note = "The remembered BIOS cannot be used as it is (see below). Locate it, or choose another.";
        item.scd.note_error = true;
      } else {
        // The Segarecomp firmware is offered on its own row but never preselected: an experimental, not generally compatible firmware is the user's explicit choice.
        item.scd.note = "No BIOS is remembered yet. Choose your own Sega CD BIOS image (Segarecomp does not include or download one)" +
                        std::string(item.scd.disc.native_offered() ? ", or press Use on the experimental Segarecomp firmware row to try the disc without one." : ".");
      }
    } else {
      scd_refresh_review(item, find_identity);
    }
    review_.push_back(std::move(item));
  }
  if (cancelled > 0) toast("Disc check cancelled.");
  go(Page::import_page);
  trace("scd=inspected total=" + std::to_string(inspected.size()) + " cancelled=" + std::to_string(cancelled) + " reviewed=" + std::to_string(review_.size()));
  if (!deferred_paths_.empty()) { auto next = std::move(deferred_paths_); deferred_paths_.clear(); start_import(std::move(next)); }
}

// A BIOS file chosen (or located) for review item `index`. `expected_sha256` set = "locate the remembered BIOS": the file must be that very BIOS.
void App::scd_review_choose_bios(std::size_t index, const fs::path &file, const std::string &expected_sha256) {
  if (index >= review_.size() || !review_[index].sega_cd) return;
  ReviewItem &item = review_[index];
  ScdReview &r = item.scd;
  const scd::BiosCheck check = scd::check_bios_file(file, expected_sha256);
  const auto find_identity = [this](const std::string &identity) { return catalog_.find("sega-cd", identity); };
  if (check.state != scd::BiosCheckState::ok) {
    r.note = (check.state == scd::BiosCheckState::changed ? std::string("That file is not the remembered BIOS (its SHA-256 differs).") : scd::bios_check_message(check.state)) +
             " Locate the right file, or choose another BIOS.";
    r.note_error = true;
    trace(std::string("scd=bios_refused reason=") + scd::bios_check_code(check.state));
    return;
  }
  r.chosen = true;
  r.native = false;
  r.bios_path = u8s(file);
  r.bios_sha256 = check.sha256;
  r.bios_region = check.region;
  r.note_error = false;
  r.note = (expected_sha256.empty() ? "BIOS file measured: " : "Matches the remembered BIOS: ") + file_name_of(r.bios_path) + " (" + format_bytes(check.size) + ", header region: " + region_word(check.region) + "). Only its size, checksum and header were read; it is not tested as a working BIOS. It is remembered on this computer as a reference only and checked again every time it is used.";
  if (region_conflicts(check.region, r.disc.region)) r.note += " Its header declares a different region than this disc.";
  for (auto &o : r.options)   // a located remembered BIOS is valid again
    if (o.profile.sha256 == check.sha256) { o.state = scd::BiosCheckState::ok; o.profile.path = r.bios_path; }
  scd_refresh_review(item, find_identity);
  trace(std::string("scd=bios_chosen region=") + (check.region.empty() ? "unknown" : check.region) + (expected_sha256.empty() ? " via=choose" : " via=locate"));
}

void App::scd_review_use_profile(std::size_t index, std::size_t option) {
  if (index >= review_.size() || !review_[index].sega_cd || option >= review_[index].scd.options.size()) return;
  const scd::BiosProfile profile = review_[index].scd.options[option].profile;   // used only after it is measured again, right now
  scd_review_choose_bios(index, from_u8(profile.path), profile.sha256);
}

void App::scd_review_use_native(std::size_t index) {
  if (index >= review_.size() || !review_[index].sega_cd || review_[index].scd.disc.verdict != scd::DiscInspection::Verdict::ready) return;
  ReviewItem &item = review_[index];
  if (const scd::DiscInspection &disc = item.scd.disc; !disc.native_offered()) {
    item.scd.note = scd::message(disc.native_refusal, disc.native_detail);
    item.scd.note_error = true;
    trace(std::string("scd=native_refused reason=") + scd::code(disc.native_refusal));
    return;
  }
  use_native_firmware(item.scd);
  scd_refresh_review(item, [this](const std::string &identity) { return catalog_.find("sega-cd", identity); });
  trace("scd=native_chosen");
}

void App::scd_remember_bios(const scd::BiosProfile &profile) {
  scd::remember_bios_profile(bios_profiles_, profile);
  if (!scd::save_bios_profiles(bios_profiles_, bios_profiles_file_)) toast("The BIOS could not be remembered (settings folder not writable).", true);
}

// Add / Add & prepare of one Sega CD review item. Everything is measured again NOW (the files may have changed since the review): the BIOS (none for the native firmware), the CUE and the track files.
bool App::scd_commit_review_item(ReviewItem &item, std::vector<std::string> &added_ids, std::vector<std::string> &prepare_ids) {
  ScdReview &r = item.scd;
  scd::BiosCheck bios;
  if (!r.native) bios = scd::check_bios_file(from_u8(r.bios_path), r.bios_sha256);
  if (!r.native && bios.state != scd::BiosCheckState::ok) {
    r.chosen = false;
    r.note = std::string(bios.state == scd::BiosCheckState::changed ? "The BIOS changed after you chose it. " : "") + scd::bios_check_message(bios.state) + " Choose the BIOS again.";
    r.note_error = true;
    item.verdict = ReviewItem::Verdict::needs_choice;
    item.selected = false;
    trace(std::string("scd=add_refused refusal=") + scd::bios_check_code(bios.state));
    return false;
  }
  const scd::DiscInspection disc = scd::inspect_disc(from_u8(item.path));
  if (disc.verdict != scd::DiscInspection::Verdict::ready || disc.cue_sha256 != r.disc.cue_sha256) {
    r.disc = disc;
    item.verdict = ReviewItem::Verdict::invalid;
    item.message = disc.verdict == scd::DiscInspection::Verdict::ready ? std::string("The CUE sheet changed after it was checked.") : disc.detail;
    item.next_action = disc.verdict == scd::DiscInspection::Verdict::ready ? std::string("Add the disc again.") : disc.next_action;
    item.selected = false;
    trace(std::string("scd=add_refused refusal=") + disc.reason);
    return false;
  }
  if (r.native && !disc.native_offered()) {   // the track files changed under the same CUE sheet
    r.disc = disc;
    r.chosen = r.native = false;
    r.note = scd::message(disc.native_refusal, disc.native_detail);
    r.note_error = true;
    item.verdict = ReviewItem::Verdict::needs_choice;
    item.selected = false;
    trace(std::string("scd=add_refused refusal=") + scd::code(disc.native_refusal));
    return false;
  }
  scd::ImportRequest request;
  request.bios = from_u8(r.bios_path);
  request.native_firmware = r.native;
  request.cue = from_u8(item.path);
  const scd::ImportResult imported = scd::import_entry(request);   // measures the BIOS and the CUE once more and builds the record (no program: that is Game > Advanced)
  if (imported.record.cue_sha256.empty()) {   // measured last: without it the BIOS or the CUE was refused
    r.note = scd::message(imported.refusal, imported.detail);
    r.note_error = true;
    item.verdict = ReviewItem::Verdict::needs_choice;
    item.selected = false;
    trace(std::string("scd=add_refused refusal=") + scd::code(imported.refusal));
    return false;
  }
  scd::EntryRecord added_record = imported.record;
  added_record.disc_identity = disc.disc_identity;   // measured just above: the key a mod package or a catalog entry is matched by
  const auto added = catalog_.import_sega_cd(added_record, imported.title, unix_now());
  if (added.entry == nullptr) { toast("Could not add " + item.title + ": " + added.error, true); return false; }
  if (!r.native) {
    scd::BiosProfile profile;
    profile.sha256 = bios.sha256;
    profile.size = bios.size;
    profile.region = bios.region;
    profile.path = r.bios_path;
    profile.verified_at = unix_now();
    scd_remember_bios(profile);
  }
  added_ids.push_back(added.entry->id());
  if (item.preparable()) prepare_ids.push_back(added.entry->id());
  trace(std::string("scd=added program=none new=") + (added.added ? "1" : "0") + (r.native ? " firmware=native" : " region=" + (bios.region.empty() ? "unknown" : bios.region)));
  return true;
}

}  // namespace launcher
