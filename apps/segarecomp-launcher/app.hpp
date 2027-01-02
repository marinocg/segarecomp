#pragma once

// The launcher window: library, import, game details, storage and settings. Thin orchestration over launcher_core, library_catalog,
// storage and covers; it owns no recompilation logic and never deletes anything except through storage.hpp's validated plans.

#include "data_location.hpp"
#include "file_picker.hpp"
#include "launcher_core.hpp"
#include "launcher_extras.hpp"
#include "launcher_settings.hpp"
#include "catalog_client.hpp"
#include "recomp_maps.hpp"
#include "library_catalog.hpp"
#include "older_build.hpp"
#include "patch_library.hpp"
#include "ram_cartridge.hpp"
#include "saturn.hpp"
#include "save_carry.hpp"
#include "sega_cd.hpp"
#include "library_view.hpp"
#include "storage.hpp"
#include "launcher_news.hpp"
#include "ui_kit.hpp"

extern "C" {
#include "sv_input_diag.h"
#include "sv_settings.h"
}

#include <SDL3/SDL.h>

#include "imgui.h"
#include "imgui_internal.h"  // ImRect

#include <atomic>
#include <ctime>
#include <functional>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

namespace launcher {

// SEG-150-T009: the notice text for what the start-up recovery of an interrupted data move did ("" when nothing needs saying).
[[nodiscard]] const char *recovery_message_text(RecoveryAction action);

// `playable_older`: the current identity has no build, but an executable built by an earlier release is verifiably playable (older_build.hpp).
enum class GameStatus { not_built, ready, metadata_only, stale, failed, playable_older };
enum class Page { library, details, import_page, storage, settings, data_location, catalog };
// The Game page's tabs (ordinary view state: nothing about them is stored). Mods exists only for a game that has real content there (Genesis patches).
enum class DetailsTab { overview = 0, mods = 1, settings = 2, advanced = 3 };

struct StatusInfo {
  GameStatus status = GameStatus::not_built;
  bool rom_missing = false;       // no tracked ROM path currently exists
  bool compat_known = false;      // ROM-hash-bound analysis metadata ships with this release
  std::string key;                // entry_dir name of the current identity
  std::filesystem::path entry;    // entry_dir
  bool has_failed_dir = false;
  BuildRecord build;              // the record of `key` when the catalog knows it (built_at == 0 && version empty when unknown)
  bool build_known = false;
  PolicyReport policy;            // of a ready build
  AudioReport audio;              // ADR 0291: the audio implementation of the build Play will launch (not_recorded when there is none or it recorded nothing)
  std::string observed_region;    // of a ready build
  bool bios_missing = false;      // a Saturn game whose map names a BIOS that was not given yet
  bool adopt = false;             // a ready build the catalog does not know yet (recorded by the UI thread)
  long long file_time = 0;        // modification time of its status.json (unix seconds), 0 when unknown
  // The build of the OTHER build mode (Compatibility <-> Optimized) for the same ROM and options: a mode switch is non-destructive, and when
  // that build is still on disk and valid, switching back makes the game playable again without recompiling.
  bool other_mode_supported = false;
  bool other_mode_ready = false;
  // SEG-069-T005: what an earlier release's build of this game is (evaluated only when the current identity has no ready build).
  OlderBuild older;
  // SEG-078-T002: a Sega CD game is judged by scd::quick_status (no cache entry, no build): `status` is only its coarse mapping (ready / needs attention).
  bool sega_cd = false;
  scd::Status scd;
  // SEG-122: `variant` is the package identity of the variant this status describes (empty = Vanilla); `vanilla_ready` and `patches` give the build state of
  // every variant, so the Patches / Variants card can show each one independently of which is selected.
  std::string variant;
  bool vanilla_ready = false;
  struct PatchBuilt { std::string identity; bool built = false; };
  std::vector<PatchBuilt> patches;
  // SEG-122-T009: the original ROM's cartridge examination, applied to the catalog on the main thread; and that the last build was made for other cartridge hardware.
  CartridgeCheck cartridge;
  unsigned cartridge_generation = 0;   // of the snapshot the examination read
  bool hardware_changed = false;
  bool map_update = false;             // ADR 0413: ready, and the official catalog has a newer recompilation map; Update uses it
  [[nodiscard]] bool runnable() const { return status == GameStatus::ready || older.playable; }
};

// The file types a game can be added from: the extensions rom_zip.cpp's rom_extension() recognises, plus ZIP archives (the content is still verified).
// The single source of the file choosers, the built-in picker and the Add game page text.
inline const std::vector<std::string> &rom_extensions() {
  static const std::vector<std::string> list = {"md", "bin", "gen", "smd", "sms", "32x", "zip"};
  return list;
}
// SEG-150-T005: what Add game accepts: the game files above plus the .cue of a Sega CD disc; ADR 0390: a Saturn disc is a .chd, .cue or .iso; ADR 0404: a mod package.
inline const std::vector<std::string> &import_extensions() {
  static const std::vector<std::string> list = {"md", "bin", "gen", "smd", "sms", "32x", "zip", "cue", "chd", "iso", "segapatch"};
  return list;
}
inline std::string import_extension_pattern(const char *separator, const char *prefix = "") {
  std::string out;
  for (const auto &e : import_extensions()) out += (out.empty() ? "" : separator) + std::string(prefix) + e;
  return out;
}
inline std::string rom_extension_pattern(const char *separator, const char *prefix = "") {
  std::string out;
  for (const auto &e : rom_extensions()) out += (out.empty() ? "" : separator) + std::string(prefix) + e;
  return out;
}

// SEG-150-T005: what the review adds for a Sega CD disc (.cue): the disc verdict and the BIOS or native firmware that will be used (shown, and changeable, before anything is added).
struct ScdReviewBios {
  scd::BiosProfile profile;             // a remembered profile
  scd::BiosCheckState state = scd::BiosCheckState::missing;   // measured at inspection (and again when it is used): ok / missing / changed ...
  bool region_conflict = false;         // the BIOS header's region differs from the disc's
};
struct ScdReview {
  scd::DiscInspection disc;
  std::vector<ScdReviewBios> options;   // remembered BIOS profiles, revalidated
  bool chosen = false;                  // a BIOS has been chosen and measured, or the native firmware is chosen
  bool native = false;                  // SEG-154-T010: the choice is the native firmware (then no BIOS is named below)
  std::string bios_path, bios_sha256, bios_region;
  std::string note;                     // what the BIOS step says (request, ambiguity, refusal)
  bool note_error = false;
};

// SEG-150-T003: one inspected file waiting in the Add game review. Nothing is in the library until the user confirms (Add & install / Add only).
// invalid: cannot be added (reason + next action); duplicate: the same game (platform + SHA-256) is already in the library, never overwritten;
// needs_choice: addable, but a required choice (the Master System mapper) is open, so it is never prepared and never guessed.
struct ReviewItem {
  enum class Verdict { valid, needs_choice, duplicate, invalid } verdict = Verdict::invalid;
  std::string path, title, message, next_action;
  std::string entry_id;   // duplicate: the existing entry
  RomView rom;
  bool selected = false;  // valid / needs_choice items start selected
  bool sega_cd = false;   // SEG-150-T005: a disc (.cue); `scd` holds its verdict and BIOS step. Without a verified BIOS or the native firmware it is needs_choice but NOT addable (that choice is part of its identity).
  ScdReview scd;
  std::string prepare_blocked;   // why Add & install is unavailable for this item although it can be added ("" = none)
  bool with_mod = true;          // an official mod for this exact image is offered in the review: set it up with the game (the player may untick it)
  [[nodiscard]] bool selectable() const { return verdict == Verdict::valid || (verdict == Verdict::needs_choice && !sega_cd); }
  [[nodiscard]] bool preparable() const { return verdict == Verdict::valid && prepare_blocked.empty(); }
};

struct Modal {
  enum class Kind { none, message, plan, remove_entries, clear_library, restore_defaults, install_patch, remove_patch, import_saves, saturn_bios, recovery } kind = Kind::none;
  std::string title;
  std::vector<std::string> lines;
  Plan plan;
  std::vector<std::string> ids;   // remove_entries
  bool delete_cache = false;      // remove_entries: also delete the owned build folders
  bool keep_logs = false;
  std::string target;             // install_patch / remove_patch: the package identity; import_saves: the game the saves come from
  scd::SaveImportPlan saves;      // import_saves: what was checked when the sheet opened
  scd::CartridgeImport cartridge = scd::CartridgeImport::nothing_to_do;   // import_saves: the other version's backup RAM cartridge (ADR 0372)
  std::vector<std::string> details;   // install_patch: the technical facts behind "Technical details"
  bool show_details = false;
  std::string retry_id;           // message: the game a "Try again" button installs, "" = no such button
  bool then_build = false;        // saturn_bios: the game is installed as soon as its BIOS is accepted
  SaveCarry carry;                // install_patch: what an older version of this mod has that can be copied (ADR 0414)
  bool carry_on = true;           // install_patch: the player's answer; on unless they clear it
  bool code_bearing = false;      // install_patch: the package carries executable source and the sheet is the user's approval of its exact identity
  RetryOffer offer;               // recovery: the broader builds it offers (`target` is the stop class)
  bool moment = false;            // recovery: a moment just before the stop was kept
};

class App;
struct DialogCtx { App *app; std::string purpose, key; };   // what an open file dialog was asked for
void dialog_trampoline(void *, const char *const *, int);
// The transport of the official catalogs (SEGARECOMP_CATALOG_FIXTURE replaces it in tests).
[[nodiscard]] remote::Transport catalog_transport();

class App {
public:
  App();
  ~App();
  App(const App &) = delete;
  App &operator=(const App &) = delete;
  int run();

private:
  // ---- startup / shutdown ----
  bool init_window();
  void init_ui();
  void shutdown();
  // ---- frame ----
  void process_events(bool &running);
  void update_jobs();
  void draw();
  void draw_background(float w, float h);
  [[nodiscard]] float hero_height(float w, float h) const;
  // A real cover when the user chose one, else the neutral hand-drawn cartridge (initials of the title, no game art).
  void draw_cover(ImDrawList *dl, const LibraryEntry &entry, ImVec2 a, ImVec2 b, float rounding, ImU32 tint = IM_COL32_WHITE);
  void draw_sidebar(float x, float y, float w, float h);
  void draw_topbar(float x, float y, float w, float h);
  void draw_library(float w, float h);
  void draw_drop_zone(float w, float h, bool compact_box);
  void draw_card(const LibraryEntry &entry, float x, float y, float w, float h);
  void draw_list_row(const LibraryEntry &entry, float w, float h);
  void draw_details(float w, float h);
  void draw_import(float w, float h);
  void draw_import_body(float w, float h);  // drop zone, accepted files, review
  void draw_storage(float w, float h);
  void draw_settings(float w, float h);
  void draw_input_diagnostics(float w);
  void update_input_diag();
  [[nodiscard]] SvPadState input_state() const;
  [[nodiscard]] std::string input_report() const;
  void draw_modal(float w, float h);
  // ---- SEG-069-T004: the built-in controller-operable file picker (file_picker.hpp). The native OS dialog stays the default for mouse and keyboard. ----
  struct PickerState {
    bool open = false;
    std::string purpose, key, title;           // import | locate | cover
    bool multi = false;
    std::vector<std::string> extensions;
    std::vector<PickerRoot> roots;
    std::filesystem::path root, dir;           // root empty: the list of roots is shown
    PickerListing listing;
    std::set<std::string> chosen;              // UTF-8 paths of files ticked (import only)
    int page = 0;
    bool focus_first = false;                  // focus the first row after the list changed
    std::string message;
  };
  PickerState picker_;
  [[nodiscard]] bool use_builtin_picker() const;
  void open_picker(const std::string &purpose, const std::string &key);
  void picker_set_dir(const std::filesystem::path &root, const std::filesystem::path &dir);
  void picker_finish(bool accept);
  void draw_file_picker(float w, float h);
  void draw_gamepad_hints(float w, float h);
  bool gamepad_is_last_input() const;
  void draw_toasts(float w, float h);
  // ---- data / actions ----
  [[nodiscard]] static long long now_seconds();
  void save_catalog();
  bool try_save_catalog(std::string *error);   // no toast: the caller words the outcome
  [[nodiscard]] static std::string probe_library_writable(const std::filesystem::path &dir);   // blocking: runs on the health worker, never per frame
  void refresh_health();
  void draw_health_notice(float w);   // the standing notice of Library and Game page: unwritable library, incomplete installation
  void save_settings();
  void request_status_refresh();
  void poll_status_refresh();
  void request_scan();
  void poll_scan();
  void start_import(std::vector<std::string> paths);
  void poll_import();
  // SEG-150-T003: the review's two explicit intents. `prepare` queues the selected, non-blocked new games; nothing is ever launched by either.
  void commit_review(bool prepare);
  void discard_review();
  [[nodiscard]] static const char *verdict_name(ReviewItem::Verdict v);
  [[nodiscard]] std::string review_summary() const;
  [[nodiscard]] int review_count(ReviewItem::Verdict v, bool selected_only) const;
  [[nodiscard]] int review_preparable_count() const;
  void draw_review(float w);
  void draw_welcome(float w, float h);
  void draw_empty_library(float w, float h);
  // The one main action of a game on a card or row (Play / Install & play / Cancel / Cancel / Find file / Retry / Details): returns its label.
  [[nodiscard]] std::string main_action_label(const LibraryEntry &entry, const StatusInfo &info) const;
  void run_main_action(const std::string &id);
  void draw_main_action(const LibraryEntry &entry, const StatusInfo &info, ImVec2 pos, ImVec2 size);   // inside the card/row's PushID scope
  // Install & play: an explicit request that builds (when needed) and then launches ONCE from the revalidated build of that exact request.
  void prepare_and_play(const std::string &id);
  void request_prepare(const std::vector<std::string> &ids);
  void open_details(const std::string &id);
  // Leaves the contextual Details page for the page it was opened from; the library keeps its search, filters, sort, view, scroll and focus.
  void close_details();
  void go(Page page);
  // The Details page's build-identity facts and sections.
  void draw_details_identity(LibraryEntry &entry, const StatusInfo &info, float w, float cover_w);
  // T004: Game > Overview / Mods / Game settings / Advanced. The tab strip, the Overview's notices and link rows, the Game settings cards, the build log panel.
  [[nodiscard]] bool details_has_mods(const LibraryEntry &) const { return true; }   // the Mods tab is there for every game: where mods are not admitted (not Genesis) it says so honestly
  void set_details_tab(DetailsTab tab);                                  // switches the tab, remembering the scroll of the one it leaves
  void draw_details_tabs(const LibraryEntry &entry, float w);
  void draw_details_overview(LibraryEntry &entry, const StatusInfo &info, float w);
  float draw_library_entry_card(LibraryEntry &entry, const StatusInfo &info, float w);
  float draw_display_audio_card(const LibraryEntry &entry, float w);
  void draw_build_log(const LibraryEntry &entry, const StatusInfo &info, float w);
  void remove_cover(LibraryEntry &entry);
  [[nodiscard]] std::string details_primary_label(const LibraryEntry &entry, const StatusInfo &info) const;   // the one primary action of the header in this state (script `expect primary_action=`)
  [[nodiscard]] std::string prepare_label(const LibraryEntry &entry, const StatusInfo &info) const;   // the Details primary action's words (the library's vocabulary)
  float draw_saturn_inputs(LibraryEntry &entry, float w);   // ADR 0390, 0421, 0432: the recompilation map (and a Saturn game's BIOS), in place of the cartridge build options
  float draw_build_config(LibraryEntry &entry, const StatusInfo &info, float w);
  void draw_provenance(LibraryEntry &entry, const StatusInfo &info, float w);
  // SEG-122 (ADR 0266): the Patches / Variants card of a Genesis game's Details page and its actions.
  float draw_variants(LibraryEntry &entry, const StatusInfo &info, float w);
  void draw_play_variants_menu(const char *popup_id, LibraryEntry &entry, const StatusInfo &info);
  bool script_open_play_menu_ = false;
  void browse_patch(const std::string &id);
  void patch_chosen(const std::string &id, const std::string &path);   // the file chooser's result: verify, then ask
  void patch_install_from_sheet(const Modal &sheet);   // the ONE install path of the confirm button and of the scripted patch_confirm: the approval is the sheet's own code_bearing flag
  void show_patch_preview(const std::string &id, const std::string &path, const PatchPreview &preview);   // the sheet (or the refusal) for a verified package
  void finish_patch_install(const std::string &id, const PatchInstall &result);
  void patch_install_confirmed(const std::string &id, const std::string &package, bool trust_native);
  void select_variant(const std::string &id, const std::string &identity);   // "" = Vanilla
  void turn_on_mod(const std::string &id, const std::string &identity);      // ADR 0435: beside the mods that are on where that is possible
  void turn_off_mod(const std::string &id, const std::string &identity);
  void change_mods(const std::string &id, const std::vector<std::string> &wanted, const std::string &said);
  void ask_remove_patch(const LibraryEntry &entry, const std::string &identity);
  void patch_remove_confirmed(const Modal &sheet);     // the confirmed "Remove patch" sheet (also what the GUI script runs)
  void patch_modal_confirm();                          // the confirm button of whichever patch sheet is open (also what the GUI script runs)
  std::map<std::string, std::string> patch_notices_;   // id -> the last patch install / removal outcome (plain language)
  std::set<std::string> patch_refused_;                // ids whose notice is a refusal (shown with its next step, in the error tone)
  // SEG-150-T006: the Mods tab's vocabulary for one installed mod of `entry` (installed / selected / needs preparation / prepared / needs approval / incompatible) and what blocks switching.
  [[nodiscard]] ModStatus mod_status_of(const LibraryEntry &entry, const StatusInfo &info, const InstalledPatch &patch) const;
  [[nodiscard]] std::string mod_switch_block(const LibraryEntry &entry) const;   // "" = the selection may change now, otherwise the plain-language reason
  void refuse_patch(const std::string &id, const std::string &error);
  std::string patch_expected_identity_;               // the identity the open install sheet showed
  // Files dropped on the window (or chosen, or named by a script): a mod package goes to the game it was made for, a BIOS to whoever asked for it, the rest to the Add game review.
  void receive_files(std::vector<std::string> paths);
  void pump_dropped_mods();
  std::vector<std::string> dropped_mods_;              // packages waiting for the open sheet to close
  std::map<std::string, std::string> mod_carry_;       // game -> the older version whose saves the mod being added gets
  // Copies them now (nothing of this game runs) and returns what to tell the player, "" = nothing was asked for.
  std::string carry_saves_now(const std::string &id, const std::string &identity);
  std::map<std::string, std::string> mod_enable_;      // game -> the mod to turn on once its running build or game has ended
  std::filesystem::path patch_pending_;                // the package the open "Install patch" sheet is about
  float draw_storage_rail(const LibraryEntry &entry, const StatusInfo &info, ImVec2 a, float w);
  void draw_game_menu(const std::string &popup_id, const std::string &id, bool include_details);
  [[nodiscard]] std::string build_action_label(const StatusInfo &info) const;
  [[nodiscard]] bool can_build(const LibraryEntry &entry, const StatusInfo &info) const;
  [[nodiscard]] bool can_play(const StatusInfo &info) const;
  void play(const std::string &id);
  // Play, continuing from the automatic state the last session left.
  void resume(const std::string &id);
  [[nodiscard]] bool can_resume(const LibraryEntry &entry, const StatusInfo &info) const;
  void end_session(LibraryEntry &entry, const std::filesystem::path &run_log);   // play time and the resume marker, after a game has ended
  void report_game(const LibraryEntry &entry, const StatusInfo &info);
  [[nodiscard]] GameReport report_facts(const LibraryEntry &entry) const;
  void open_report(const std::string &url);
  // ---- a play that ended on code its build does not contain (app_recovery.cpp) ----
  [[nodiscard]] static std::string stop_moment_key(const LibraryEntry &entry);   // the resume marker of a moment any build of this version may continue
  [[nodiscard]] bool scd_uses_map(const LibraryEntry &entry) const;
  void offer_retry(const LibraryEntry &entry, const RetryOffer &offer, const std::string &stop_class, bool moment);
  void retry_after_stop(const std::string &choice);   // without_map | compatibility | report | close
  void draw_recovery_sheet(float w, float h);
  std::string scd_retry_id_;       // the Sega CD game to start once its retry build is attached
  void show_working_games();
  void browse_folder();
  std::string resume_id_;          // the game the next launch resumes
  std::string ran_key_;            // game_key_ of the session that is running or has just ended
  Uint64 session_started_ = 0;     // ticks; 0 = the running program is not a play session
  void ask_remove(const LibraryEntry &entry);
  void toast(const std::string &text, bool error = false);
  void show_message(const std::string &title, const std::vector<std::string> &lines);
  [[nodiscard]] RomView view_for(const LibraryEntry &entry) const;
  [[nodiscard]] std::filesystem::path usable_rom_path(const LibraryEntry &entry) const;
  [[nodiscard]] const StatusInfo &status_of(const std::string &id) const;
  [[nodiscard]] std::string status_label(const StatusInfo &info) const;
  [[nodiscard]] ImU32 status_color(const StatusInfo &info) const;
  bool start_build(const std::string &id, bool restart_after = false);
  // ADR 0390: a Saturn game is built once its recompilation map is installed (looked up here, on a worker) and its BIOS image is known (asked for once).
  bool saturn_inputs_ready(const LibraryEntry &entry);
  void saturn_add_discs(RomView &view) const;   // where the further discs of the game are (ADR 0433): `more_discs` stays shorter than `disc_digests` when one is not in the library
  void saturn_ask_firmware(const std::string &id, bool then_build);   // the sheet that asks for the BIOS: drop it or choose it
  void draw_saturn_bios_sheet(float w, float h);
  void saturn_browse_firmware(const std::string &id);
  void saturn_ask_review_firmware();   // the same sheet before the game is added
  int saturn_firmware_known_ = -1;     // review: a Saturn BIOS is remembered (0 / 1; -1 = look again)
  void saturn_firmware_chosen(std::string id, const std::string &path);   // by value: the sheet that holds the id is closed meanwhile
  const RomView &saturn_inputs(const LibraryEntry &entry) const;   // the map and BIOS of the open game, looked at again after a second
  mutable RomView saturn_view_;
  mutable Uint64 saturn_view_at_ = 0;
  // The user-facing way to build: starts now when idle, otherwise joins the FIFO queue (one build at a time; the UI stays usable).
  void request_build(const std::string &id);
  void dequeue_build(const std::string &id);
  // SEG-069-T001: stops the running build of `id` (process tree shut down, this attempt's `.partial` removed, the earlier completed entry kept).
  // The job stays "stopping" until it is quiescent; finish_build() then clears the build and the FIFO continues.
  void cancel_build(const std::string &id);
  // The one entry point of the Cancel/Remove affordances (button, menu, controller): cancels the running build or removes the queued one.
  void stop_or_dequeue_build(const std::string &id);
  // SEG-109-T003: one build lifecycle for every platform. A native game's BuildJob and a Sega CD game's ScdBuildJob occupy the same single "running build" slot
  // of the same FIFO; every UI question below is answered for either job.
  [[nodiscard]] bool is_stopping(const std::string &id) const {
    return (job_ && job_id_ == id && job_->cancel_requested()) || (scd_build_ && scd_build_id_ == id && scd_build_->cancel_requested());
  }
  [[nodiscard]] bool is_building(const std::string &id) const { return (job_ && job_id_ == id) || (map_job_.valid() && map_job_build_ && map_job_id_ == id) || (scd_build_ && scd_build_id_ == id); }
  [[nodiscard]] bool is_queued(const std::string &id) const { return build_queue_.contains(id); }
  [[nodiscard]] bool build_running() const { return job_ != nullptr || scd_build_ != nullptr || (map_job_.valid() && map_job_build_); }
  [[nodiscard]] int build_count() const { return (build_running() ? 1 : 0) + static_cast<int>(build_queue_.size()); }
  // The stage chips of the running build of `id` (4 stages for a native game, 6 for a Sega CD game).
  [[nodiscard]] int build_stage_count(const std::string &id) const { return scd_build_ && scd_build_id_ == id ? ScdBuildJob::stage_count : BuildJob::stage_count; }
  [[nodiscard]] const char *build_stage_label(const std::string &id, int i) const {
    static const char *native[BuildJob::stage_count] = {"Analyze", "Generate C", "Compile", "Link"};
    return scd_build_ && scd_build_id_ == id ? ScdBuildJob::stage_label(i) : native[i];
  }
  [[nodiscard]] StageState build_stage(const std::string &id, int i) const { return scd_build_ && scd_build_id_ == id ? scd_build_->stage(i) : job_ ? job_->stage(i) : StageState::pending; }
  // The file the running build writes its log to (read live by the Details page).
  [[nodiscard]] std::filesystem::path build_live_log(const std::string &id) const;
  // Library badge of a game: Building / Queued while in the build flow, else the stored build status (+ spinner for Building).
  struct Badge { std::string label; ImU32 color; bool spinner; };
  [[nodiscard]] Badge badge_for(const LibraryEntry &entry, const StatusInfo &info) const;
  void finish_build();
  // SEG-069-T004: D-pad hops between the sidebar and the page (see ui::ZoneEntry).
  ui::ZoneEntry content_entry_;                  // where Right from the sidebar lands (the first game card on the library page, else the page's first control)
  ui::ZoneEntry card_entry_;                     // first game card/row submitted this frame
  ui::ZoneEntry settings_tab_entry_[4];          // the Settings tab column (Right enters the body, Left from the body returns to the current tab)
  ui::ZoneEntry settings_body_entry_;
  ui::ZoneEntry storage_header_, storage_first_row_, storage_last_row_, storage_after_;  // Storage: header checkbox, first/last row checkbox, first action button
  ImGuiWindow *settings_body_window_ = nullptr;
  bool settings_narrow_ = false;
  int settings_body_tab_ = -1;                    // the Settings group the body's scroll position belongs to
  ImGuiID left_pending_id_ = 0;                  // nav id when Left was pressed in the page; unchanged next frame means ImGui found nothing to the left
  bool left_pending_ = false;
  // SEG-069-T004: a sheet (modal or picker) returns keyboard/gamepad focus to the control that opened it.
  struct FocusMemory { ImGuiID id = 0; ImGuiWindow *window = nullptr; ImRect rel; bool armed = false; Page page = Page::library; };
  FocusMemory modal_return_;
  bool modal_return_stale_ = false;  // the sheet was raised in the same breath as a page change: on close focus restarts on the new page's entry
  int page_changed_frame_ = -100;   // the frame of the last page change (a sheet raised in the same breath has no control of the new page to return to)
  void remember_focus_for_sheet(bool sheet_open);
  bool modal_focus_done_ = false;  // the first-run sheet puts keyboard/gamepad focus on its first choice once, when it opens
  // SEG-069-T002: the mode the game will really build as, for display: the stored intent, except a Master System game whose Optimized the product has
  // stated it does not offer (that is Compatibility). While the capability probe is pending the stored intent is shown.
  [[nodiscard]] std::string selected_mode_label(const LibraryEntry &entry) const;
  bool launch(const std::string &id, bool restarted);
  void finish_run();
  void run_plan(const Plan &plan);
  void poll_maintenance();
  void evaluate_policy_after_scan();
  void pump_cleanup();
  void browse_import();
  void browse_locate(const std::string &id);
  void browse_cover(const std::string &id);
  // Libretro box art, only on an explicit request: one game (menus) or every game without a cover (Settings > Metadata), on a worker.
  void start_cover_download(const std::vector<std::string> &ids, bool silent = false);
  // A newly added game gets its cover looked up on Libretro automatically; every failure is silent (no toast, no dialog).
  void queue_auto_covers(const std::vector<std::string> &ids);
  void poll_cover_download();
  [[nodiscard]] bool cover_download_possible(const LibraryEntry &entry) const;
  void trace(const std::string &line);
  [[nodiscard]] std::vector<const LibraryEntry *> visible_entries() const;
  SDL_Texture *cover_texture(const LibraryEntry &entry);
  void viewer_settings_changed();
  void reload_viewer_settings();

  // ---- SEG-143-T004 (ADR 0332), SEG-153-T058 (ADR 0348): the official catalog (app_catalog.cpp). On by default unless the Settings opt-out is stored; the network is
  // used on an explicit press, plus ONE automatic first retrieval per session when there is no usable saved copy and the player opens a Mods tab or the catalog page,
  // or (ADR 0352) when an Add game review lists a Genesis game, saved copy or not. ----
  [[nodiscard]] bool catalog_enabled() const { return !settings_.online_catalog_disabled; }
  void open_catalog(const std::string &game_id);   // "" = the whole catalog; opening uses no network unless catalog_initial_fetch applies
  void close_catalog();
  void load_saved_catalog();
  void catalog_initial_fetch();   // the bounded first retrieval: at most once per session, only without a usable saved copy
  void restore_launcher_defaults();   // the confirmed Settings > Restore launcher defaults
  [[nodiscard]] std::vector<const remote::Entry *> catalog_offers(const LibraryEntry &game) const;   // the Mods tab's installable rows
  // The Add game review: the catalog is brought up to date once per session as soon as a review opens, so a game is offered its official mod before it is added;
  // the review's newest offer for a not-yet-added file (nullptr = none, or the item cannot take a mod).
  void catalog_review_fetch();
  [[nodiscard]] const remote::Entry *review_offer(const ReviewItem &item) const;
  // A game added with "Prepare with mod": its offered package is downloaded and goes through the ordinary approval sheet; once installed it is selected and (Add &
  // prepare) prepared. Declined, refused or failed: the original game is prepared instead when that was asked. One at a time, after the running transfer.
  void advance_mod_follow();
  // SEG-153-T059: how many of those rows a game has (cached per frame; 0 while the catalog is off or has no saved copy), and the small library tag that says so.
  [[nodiscard]] std::size_t catalog_offer_count(const LibraryEntry &game) const;
  [[nodiscard]] float offer_tag_width(std::size_t count, float px) const;   // the exact width draw_offer_tag will use
  float draw_offer_tag(ImDrawList *dl, ImVec2 pos, std::size_t count, float px, bool on_cover);   // returns its width; counts toward offer_marks_
  void catalog_set_enabled(bool enabled);
  void catalog_refresh();
  void catalog_download(const std::string &package_identity, const std::string &game_id);
  void catalog_cancel();
  void drop_cancelled_download(const std::string &identity);
  [[nodiscard]] bool catalog_downloading(const std::string &identity) const;   // transferring, or verified and not yet on its approval sheet
  void poll_catalog();
  void draw_catalog(float w, float h);   // app_mods.cpp, like the rest of the Mods page:
  struct ModCard { const remote::Entry *entry = nullptr; std::vector<const remote::Entry *> choices; };   // one card; more than one choice for a group ("16:9", "21:9")
  struct ModStanding { std::string code, game_id, text, note, mine, action; ImU32 tone = ui::col::text2; bool primary = false; };   // what an entry is to this player, in words
  [[nodiscard]] std::vector<ModCard> mod_cards() const;
  [[nodiscard]] ModStanding mod_standing(const remote::Entry &entry) const;
  void choose_mods_tab();
  SDL_Texture *mod_picture(const remote::Entry &entry);
  void fetch_mod_pictures();
  void draw_mod_picture(ImDrawList *dl, const remote::Entry &entry, const ModStanding &standing, ImVec2 a, ImVec2 b);
  void run_mod_action(const remote::Entry &entry, const ModStanding &standing);
  bool draw_mod_action(const remote::Entry &entry, const ModStanding &standing, ImVec2 size, bool secondary = false);
  void draw_mod_page(const ModCard &card, float w);
  void browse_mod_check();                            // "Check a game file": which version is it, and which mods fit
  void check_mod_file(const std::string &path);
  void poll_mod_check();
  [[nodiscard]] std::filesystem::path catalog_work_dir() const;
  [[nodiscard]] std::string catalog_block() const;   // "" = the network may be used now
  [[nodiscard]] std::string catalog_state_text() const;
  [[nodiscard]] const LibraryEntry *catalog_filter_game() const;   // the game the page was opened from, or null
  [[nodiscard]] std::vector<const remote::Entry *> catalog_visible() const;
  [[nodiscard]] std::pair<std::string, std::string> catalog_standing(const remote::Entry &entry) const;   // {status code, the library game id or ""}
  // ---- ADR 0404: the launcher's own news (app_news.cpp): a daily look for a newer release and for new official mods, each with its own off switch ----
  void poll_news();                                   // starts what is due, takes in what has arrived
  void check_version_now();                           // the Settings button; the daily check does the same
  void catalog_news(const std::vector<remote::Entry> &before);   // after a refresh: what is new for the games in the library
  void mark_mods_seen();                              // the Mods page was shown
  [[nodiscard]] bool automation_offline() const;      // GUI scripts, screenshots and autoplay never reach the network by themselves
  [[nodiscard]] bool is_new_mod(const remote::Entry &entry) const { return news_.mods_known && news_.seen.count(entry.package_identity) == 0; }
  [[nodiscard]] int mod_news_count() const;           // unseen installable mods for games in the library: the number beside Mods
  void draw_version_notice(float w);
  news::State news_;
  std::filesystem::path news_file_;
  Uint64 news_polled_ = 0;
  mutable int mod_news_ = 0;
  mutable Uint64 mod_news_at_ = 0;
  remote::Progress version_progress_;                 // declared before the job: its destructor joins the worker that uses it
  std::future<std::string> version_job_;
  bool version_asked_ = false;                        // the running check was asked for: its outcome is said even when there is nothing new
  std::string version_note_;                          // how the last asked-for check ended
  remote::CatalogFetch online_;
  bool online_loaded_ = false;
  bool catalog_auto_attempted_ = false;   // the automatic first retrieval has been started (or deliberately skipped) this session: never again
  bool catalog_review_attempted_ = false; // the Add game review has brought the catalog up to date (or deliberately skipped it) this session
  struct ModFollow { std::string game, identity; bool prepare = false; };
  std::vector<ModFollow> mod_follow_;      // waiting, in the order the games were added
  ModFollow mod_follow_active_;            // the one being downloaded / approved (game "" = none)
  remote::Progress catalog_progress_;   // declared before the jobs: their destructors join workers that use it
  std::future<remote::CatalogFetch> catalog_job_;
  std::future<remote::Download> download_job_;
  std::string download_game_, download_identity_;
  std::uint64_t download_size_ = 0;
  std::filesystem::path download_handover_;   // a verified file waiting for the approval sheet
  std::string handover_identity_;
  bool quarantine_in_use_ = false;            // the open approval sheet is about the quarantined file
  std::map<std::string, std::string> catalog_notes_;   // package identity -> why its last download was discarded
  Page catalog_return_ = Page::library, catalog_return_previous_ = Page::library;
  std::string catalog_game_;
  bool catalog_only_game_ = false;
  char catalog_search_[96] = "";
  int mods_tab_ = 0;                                  // 0 for your games, 1 all, 2 installed
  bool mods_older_ = false;                           // also the versions a newer one replaced
  std::string mod_open_;                              // the package identity of the mod whose page is shown; "" = the list
  std::map<std::string, std::string> mod_choice_;     // group -> the package identity the player picked
  std::set<std::string> mods_new_;                    // identities that were news when the page was opened: they keep their badge until it is left
  std::map<std::string, SDL_Texture *> mod_pictures_;   // by the picture's digest
  bool mod_pictures_asked_ = false;
  remote::Progress mod_pictures_progress_;
  std::future<int> mod_pictures_job_;
  std::future<RomView> mod_check_job_;
  // ---- recompilation maps (recomp_maps.hpp, ADR 0383, 0413): the newest map of a game is looked for when it is built and when the player asks; the official list is read with the mod list ----
  bool start_map_lookup(const std::string &id, bool then_build, bool restart_after);   // false: nothing to look for (the caller goes on at once)
  void poll_map_lookup();
  bool cancel_map_lookup(const std::string &id);
  void set_map_enabled(LibraryEntry &entry, bool enabled);
  void start_map_list();                                // after the mod list: is there a newer map for an installed game? Installs nothing.
  void poll_map_list();
  remote::Progress map_list_progress_;                  // declared before the job, as below
  std::future<std::vector<std::string>> map_list_job_;  // the games with a newer map since the last list
  [[nodiscard]] std::string map_state(const LibraryEntry &entry) const;   // off | none | file | catalog | not_applicable
  float draw_map_choice(LibraryEntry &entry, bool side_label, float label_x, float x, float y, float width, bool busy);   // returns the next y
  remote::Progress map_progress_;                       // declared before the job: its destructor joins a worker that uses it
  std::future<maps::Lookup> map_job_;
  std::string map_job_id_;
  bool map_job_build_ = false, map_job_restart_ = false;
  std::set<std::string> map_looked_;                    // games whose build's own lookup has just ended
  std::map<std::string, std::string> map_notes_;        // game id -> how its last lookup ended, when worth saying
  // ---- window ----
  SDL_Window *window_ = nullptr;
  SDL_Renderer *renderer_ = nullptr;
  ui::Ctx ctx_;
  float win_w_ = 0, win_h_ = 0;
  int frame_ = 0;
  bool dragging_ = false;
  // ---- data ----
  Layout layout_;
  std::filesystem::path library_dir_, cache_dir_, covers_dir_, catalog_file_, settings_file_, viewer_settings_file_;
  Catalog catalog_;
  LauncherSettings settings_;
  SvSettings viewer_settings_{};
  // ---- input diagnostics (one engine shared with the viewer; see libs/viewer/include/sv_input_diag.h) ----
  SvDiag *diag_ = nullptr;
  std::vector<SvDiagHid> hid_;
  int hid_state_ = -2;            // -2 not scanned, -1 failed, otherwise the number of Nintendo HID devices
  std::string hid_error_;
  struct HidResult { std::vector<SvDiagHid> devices; int count = 0; std::string error; };
  std::future<HidResult> hid_job_;
  int nav_taps_ = 0;              // the input page's menu test: activations seen by the launcher's own navigation
  std::string nav_last_source_;
  bool input_seen_gamepad_nav_ = false;
  BusyGuard busy_;
  std::string catalog_notice_;
  std::string library_unwritable_;   // non-empty while the library folder cannot be written (startup probe or a failed save), cleared when it can again
  Uint64 health_checked_ = 0;
  // SEG-150 round C: a failed save leaves the catalog dirty. The standing notice names what is pending and is cleared only by a save that really succeeded; the periodic
  // health probes run on a worker (a stalled network drive never freezes the window) and never overlap.
  bool catalog_unsaved_ = false;
  int unsaved_games_ = 0;
  std::future<std::string> health_probe_;
  std::future<Layout> layout_probe_;
  int health_probes_started_ = 0;   // test seam
  std::string health_pending_text_;   // test seam: what the library notice says is not saved yet
  std::string health_notice_text_;   // test seam: titles of the standing notices drawn in the last frame
  // ---- navigation / library view ----
  Page page_ = Page::library;
  Page previous_page_ = Page::library;
  Page storage_return_ = Page::library;  // where Back / Escape on Storage goes: Settings when Storage was opened from it
  bool compact_shell_ = false;           // below 900 logical px: icon-over-label navigation, narrower content padding
  std::string detail_id_;
  char search_[96] = "";
  int platform_filter_ = 0;   // 0 all, 1 genesis, 2 master-system
  int status_filter_ = 0;     // 0 all, 1 ready, 2 needs build, 3 failed, 4 missing ROM
  bool select_mode_ = false;
  std::set<std::string> selected_;
  float library_scroll_ = 0.0F;        // the game grid/list scroll offset, restored when Details closes
  bool restore_library_scroll_ = false;
  std::string return_focus_id_;        // the card/row that opened Details regains keyboard/gamepad focus on return
  std::string focus_card_request_;     // script aid: give this card focus when it is drawn
  std::string context_id_;             // the game of the open context menu
  bool open_context_ = false;
  bool menu_on_focus_ = false;
  std::map<std::string, ImRect> card_rects_, fav_rects_, play_rects_;  // last drawn rectangles (script aids: `mouse_card`, `mouse_fav`, `mouse_play`)
  ImVec2 script_mouse_{0, 0};
  std::pair<int, SDL_Event> script_mouse_up_{-1, SDL_Event{}};         // review aid: open the context menu of the card that receives the requested focus
  ImVec2 context_anchor_{0, 0};        // where the context menu opens: the mouse for a right click, beside the card for keyboard/gamepad
  bool show_advanced_ = false;         // Details: the Advanced build options section is expanded (Game settings)
  DetailsTab details_tab_ = DetailsTab::overview;
  float details_tab_scroll_[4] = {-1.0F, -1.0F, -1.0F, -1.0F};  // scroll of each tab when it was left (-1: never visited, keep the current position)
  float details_scroll_now_ = 0.0F;                            // the content scroll as last drawn (script `expect details_scroll=`)
  std::string details_tabs_text_;                              // the tabs drawn this frame, comma separated (script `expect details_tabs=`)
  float details_scroll_pending_ = -1.0F;                       // applied once on the next frame after a tab switch
  int settings_tab_ = 0;            // SEG-150-T007: the Settings group: 0 General, 1 Appearance & Controls, 2 Storage & Data, 3 Advanced (ordinary view state, ids tab#N)
  bool settings_scan_asked_ = false;   // the Storage & Data group asked for one measurement for this visit to Settings
  bool settings_focus_storage_ = false; // Back from the cleanup page lands on the button that opened it
  bool settings_focus_move_ = false;    // SEG-150-T009: Back from the data-location page lands on the button that opened it

  // ---- SEG-150-T009 (ADR 0317): Settings > Storage & Data > Change data location. The T008 core runs on worker threads; this is only its screen. ----
  enum class MoveStage { choose, planning, plan, running, finished, cleanup_planning, cleanup, cleaning, cleaned };
  struct DataMove {
    MoveStage stage = MoveStage::choose;
    std::filesystem::path destination, pending_destination, prev_source, prev_destination;
    std::future<MigrationPlan> plan_job;
    std::atomic<bool> plan_cancel{false};
    MigrationPlan plan;
    std::future<MigrationResult> run_job;
    std::atomic<bool> cancel{false};
    bool cancel_requested = false;
    std::mutex mutex;
    MigrationProgress progress;               // guarded by `mutex`: written by the worker's callback, read by the screen
    MigrationResult result;
    bool include_copies = false;
    std::future<CleanupPlan> cleanup_plan_job;
    CleanupPlan cleanup_plan;
    std::future<CleanupResult> cleanup_job;
    CleanupResult cleanup_result;
    std::string cleanup_refusal;              // an app-level reason ("restart_needed") that makes the cleanup unavailable
    bool focus_pending = false;               // a stage change moves keyboard / gamepad focus to that stage's safe default button
  };
  DataMove move_;
  std::future<MigrationPlan> inventory_job_;   // the measured size of the data by class (a plan without a destination), one per visit to Storage & Data
  MigrationPlan inventory_;
  bool inventory_valid_ = false, inventory_asked_ = false;
  CompletedMigration completed_move_;          // the completion record of a finished move whose previous folder has not been cleaned up or dismissed
  RecoveryResult recovery_;                    // what the start-up recovery of a pending move did (shown once, in Storage & Data)
  bool recovery_dismissed_ = false;
  std::string dm_change_state_ = "-";           // test seam: the state of the Change data location button: enabled | disabled | progress
  bool restart_needed_ = false;                // refresh_completed_move(): the saved location is not the one this process started with
  bool move_done_this_session_ = false;        // a move committed in this process: the new location is used from the next start
  void draw_data_location(float w, float h);
  void data_move_enter();
  void data_move_back();
  void data_move_choose_folder();   // the native folder dialog, or the built-in picker (always for a controller)
  void data_move_set_destination(const std::filesystem::path &destination);
  void data_move_start_plan(const std::filesystem::path &destination);
  void data_move_confirm();
  void data_move_use_subfolder();
  void data_move_request_cancel();
  void data_move_reset();
  void data_cleanup_open();
  void data_cleanup_replan();
  void data_cleanup_confirm();
  void data_dismiss_previous();
  void poll_data_move();
  void refresh_completed_move();
  void request_inventory();
  [[nodiscard]] MigrationOptions data_move_options(const std::filesystem::path &destination) const;
  [[nodiscard]] bool data_move_running() const { return move_.run_job.valid() || move_.cleanup_job.valid(); }
  [[nodiscard]] bool maintenance_active() const { return maintenance_running_ || data_move_running(); }
  [[nodiscard]] bool restart_needed_for_move() const;   // the saved location differs from the one this process resolved at start
  [[nodiscard]] const char *move_stage_name() const;
  void note_move_focus_default();                       // applies a pending default focus to the last drawn item
  bool focus_search_ = false;
  char title_edit_[200] = "";
  bool editing_title_ = false;
  bool show_log_ = false;
  bool show_fallback_details_ = false;
  // ---- status ----
  std::map<std::string, StatusInfo> statuses_;
  std::future<std::map<std::string, StatusInfo>> status_job_;
  bool status_pending_ = false, status_again_ = false;
  std::map<std::string, SDL_Texture *> cover_cache_;
  std::map<std::string, bool> cover_missing_;
  struct CoverDownload { std::string id, file_name, matched_name, source, error; };
  std::future<std::vector<CoverDownload>> cover_job_;
  bool cover_silent_ = false;                   // the running download is an automatic one: report nothing
  std::vector<std::string> auto_cover_pending_;  // new games waiting for the (single) download worker
  std::atomic<int> cover_done_{0};
  std::atomic<bool> cover_cancel_{false};
  int cover_total_ = 0;
  // ---- sms probe (experimental Optimized availability, asked of the product CLI once) ----
  bool sms_optimized_available_ = false;
  std::future<bool> sms_probe_;
  // ---- build / run ----
  std::unique_ptr<BuildJob> job_;
  std::string job_id_, job_key_;
  RomView job_view_;
  bool job_restart_after_ = false;
  std::string last_build_outcome_ = "none";  // none | ok | failed | cancelled (observed by the GUI automation script)
  int script_wait_file_frames_ = 0;
  BuildQueue build_queue_;
  std::map<std::string, std::string> failures_;      // id -> message
  std::map<std::string, std::string> diagnostics_;   // id -> log text
  std::map<std::string, std::string> notices_;       // id -> restart notice
  std::unique_ptr<GameRun> game_;
  std::string game_id_, game_key_;
  std::filesystem::path game_dir_;  // the build folder of the running game (an earlier release's folder for an older build)
  RomView game_view_;
  PolicyReport game_report_;
  bool restarted_this_play_ = false;
  std::string live_log_;
  Uint64 live_log_at_ = 0;
  // ---- SEG-078-T002 (ADR 0204): Sega CD ----
  // The "Add a Sega CD game" form of the Import page: BIOS, CUE and an optional verified program, each chosen with the file picker.
  // SEG-150-T005: a Sega CD game enters through the one Add game review; there is no separate form. A .cue is inspected on a worker (cancellable) and
  // becomes a review item; the user's BIOS is chosen in that item and remembered as a local profile (verified identity + location, revalidated at every use).
  struct ScdInspected { std::string path; scd::DiscInspection disc; std::vector<ScdReviewBios> options; };
  std::future<std::vector<ScdInspected>> scd_inspect_job_;
  std::atomic<bool> scd_inspect_cancel_{false};
  std::atomic<int> scd_inspect_done_{0};
  int scd_inspect_total_ = 0;
  std::vector<scd::BiosProfile> bios_profiles_;
  std::filesystem::path bios_profiles_file_;
  void scd_start_inspect(std::vector<std::string> cue_paths);
  void poll_scd_inspect();
  void scd_review_choose_bios(std::size_t item, const std::filesystem::path &file, const std::string &expected_sha256);
  void scd_review_use_profile(std::size_t item, std::size_t option);
  void scd_review_use_native(std::size_t item);   // SEG-154-T010: the native firmware instead of a BIOS (only for a disc whose header names a supported region)
  bool scd_commit_review_item(ReviewItem &item, std::vector<std::string> &added_ids, std::vector<std::string> &prepare_ids);
  void scd_remember_bios(const scd::BiosProfile &profile);
  std::future<scd::ImportResult> scd_import_job_;      // import / attach / re-verify on a worker (hashing a disc takes seconds)
  bool scd_import_reverify_ = false;                  // the running check is "Verify again" of the existing program
  std::string scd_import_target_;                      // entry id for attach / re-verify, empty for a new game
  std::atomic<std::uint64_t> scd_done_{0};
  std::atomic<bool> scd_cancel_{false};
  std::uint64_t scd_total_ = 0;
  std::future<scd::Plan> scd_launch_job_;              // the full check before a launch (program hash + statement + disc sizes)
  std::string scd_launch_id_;
  scd::RunOptions scd_launch_options_;
  bool scd_launch_windowless_ = false;
  bool scd_record_ = false;                            // "Record this session": the next Play writes an input script
  // SEG-146-T006: a Genesis game's input recording (the shared session recorder, libs/viewer/include/sv_session.h). The next Play records from power-on, or a Replay button replays a file once.
  bool session_record_ = false;
  bool session_allow_variant_ = false;                 // replay against a different effective image / package (the mismatch is reported)
  std::filesystem::path session_replay_;               // one-shot: set by a Replay button, consumed by the next launch
  [[nodiscard]] std::filesystem::path session_dir(const LibraryEntry &entry) const;
  [[nodiscard]] std::vector<std::filesystem::path> session_recordings(const LibraryEntry &entry) const;
  float draw_session_recordings(LibraryEntry &entry, const StatusInfo &info, float w);
  // ADR 0427: playing with someone at another computer (Genesis). What the player typed is kept while the launcher is open.
  enum class NetPlay { no, host, join };
  NetPlay netplay_ = NetPlay::no;                       // one-shot: set by Host / Join, consumed by the next launch
  char online_address_[160] = "";
  char online_code_[32] = "";
  float draw_online(LibraryEntry &entry, const StatusInfo &info, float w);
  // SEG-148-T016 (ADR 0359): the mods of a Sega CD game. Verifying or installing one hashes the whole disc, so both run on one worker with a copy of the entry; the result is merged here. Each job below
  // remembers the variant it was started for ("" = Vanilla), so its result can only reach that variant.
  struct ScdModResult { std::string id, package; bool install = false; PatchPreview preview; PatchInstall installed; LibraryEntry entry; };
  std::future<ScdModResult> scd_mod_job_;
  std::string scd_mod_target_;
  void scd_start_mod_job(const LibraryEntry &entry, const std::string &package, bool install, bool trust_native);
  void scd_poll_mod();
  std::string scd_build_variant_, scd_import_variant_, scd_launch_variant_, game_scd_variant_;
  // The canonical disc identity of a game added by an earlier release is measured once, in the background, when the catalog or the game's Mods tab needs it (one disc at a time, at most once per session).
  struct ScdIdentified { std::string id, cue_sha256, disc_identity; };
  std::future<ScdIdentified> scd_identify_job_;
  std::atomic<bool> scd_identify_cancel_{false};
  std::set<std::string> scd_identify_tried_;
  [[nodiscard]] bool scd_identity_pending(const LibraryEntry &entry) const;
  void scd_poll_identify();
  bool game_is_scd_ = false;
  scd::RunOptions game_scd_options_;
  std::string game_scd_note_;
  std::unique_ptr<ScdBuildJob> scd_build_;             // SEG-078-T003: the automatic Sega CD build of one game (independent of the Genesis/SMS queue)
  std::string scd_build_id_, scd_build_key_;           // key: the BusyGuard name of the running build ("scd-<id16>")
  std::map<std::string, std::string> scd_build_notes_; // id -> what the last successful build of this session covers (plain language)
  // SEG-097-T003 / SEG-103-T007: what a finished build actually was (the product's structured status), until its program is bound to the entry
  struct ScdBuiltInfo { bool experimental = false; std::string mode, inventory, outcome, stop; };
  std::map<std::string, ScdBuiltInfo> scd_built_;
  void scd_start_build(const std::string &id);
  void scd_finish_build();
  [[nodiscard]] bool scd_can_build(const LibraryEntry &entry, const StatusInfo &info) const;
  std::map<std::string, std::string> scd_last_outcome_;  // id -> the plain-language end of the last run of this session
  [[nodiscard]] std::filesystem::path scd_dir(const LibraryEntry &entry) const;
  [[nodiscard]] std::vector<std::filesystem::path> scd_recordings(const LibraryEntry &entry) const;
  // The Sega CD games' extra Details section (input recording and replay): a product-specific feature, drawn as a section card after the shared ones.
  float draw_scd_recordings(LibraryEntry &entry, const StatusInfo &info, float w);
  // The fields of the shared Details cards that only a Sega CD game has (BIOS, disc, program, build mode, save data), drawn into the same card slots.
  [[nodiscard]] std::string scd_save_summary(const LibraryEntry &entry) const;
  [[nodiscard]] std::string scd_cartridge_summary(const LibraryEntry &entry) const;   // ADR 0372
  void scd_set_ram_cartridge(const std::string &id, bool on);
  // Copying the in-game saves from another version of the same disc (sega_cd.hpp import_saves). Only the original game's saves: a mod keeps its own.
  struct ScdSaveOffer {
    std::string source_id, source_name;
    scd::SaveImportPlan plan;
    scd::CartridgeImport cartridge = scd::CartridgeImport::nothing_to_do;
    [[nodiscard]] bool has_cartridge() const { return cartridge == scd::CartridgeImport::ready || cartridge == scd::CartridgeImport::needs_replace; }
  };
  std::string scd_offers_id_;
  Uint64 scd_offers_at_ = 0;
  std::vector<ScdSaveOffer> scd_offers_;
  const std::vector<ScdSaveOffer> &scd_save_offers(const LibraryEntry &entry);   // read again after a second
  [[nodiscard]] bool scd_saves_in_use(const std::string &id) const;
  void scd_ask_import_saves(const std::string &id, const ScdSaveOffer &offer);
  void scd_import_saves_confirmed(const Modal &m);
  std::vector<std::string> scd_save_ask_;      // games just added whose other version may have saves
  void scd_pump_save_offers();
  void scd_browse(const std::string &purpose, const std::string &id);
  bool scd_import_blocked(const std::string &id);
  void scd_dialog_result(const std::string &purpose, const std::string &id, const std::vector<std::string> &paths);
  void scd_start_import(const std::string &target_id, const std::filesystem::path &bios, const std::filesystem::path &overlay, const std::filesystem::path &program, const std::string &variant, const std::string &overlay_sha = {});
  void scd_poll();
  // mode: 0 live (records when "Record this session" is on), 1 replay <path> in the viewer, 2 replay <path> without a window (fast)
  void scd_play(const std::string &id, int mode = 0, const std::filesystem::path &script = {});
  bool scd_spawn(const std::string &id, const scd::Plan &plan);
  void scd_finish_run();
  [[nodiscard]] static std::string scd_label(const StatusInfo &info);
  [[nodiscard]] std::string scd_hint(const LibraryEntry &entry, const StatusInfo &info) const;
  // ---- import ----
  std::future<std::vector<std::pair<std::string, RomView>>> import_job_;
  std::atomic<int> import_done_{0};
  int import_total_ = 0;
  std::vector<ReviewItem> review_;
  bool welcome_dismissed_ = false;           // session only: a fresh profile's welcome is skipped for this session
  bool welcome_armed_ = false;               // the welcome is shown while the library is empty (profile is new, or a test forced it); no question is asked before the first preparation
  std::string play_after_build_;             // Install & play in flight: launch this game once its own build succeeds and is revalidated
  // ---- dialog results ----
  struct DialogEvent { std::string purpose, key; std::vector<std::string> paths; std::string error; };
  std::mutex dialog_mutex_;
  std::vector<DialogEvent> dialog_events_;
  friend void dialog_trampoline(void *, const char *const *, int);
  // ---- storage ----
  StorageReport report_;
  bool report_valid_ = false;
  std::future<StorageReport> scan_job_;
  std::atomic<bool> scan_cancel_{false};
  bool scanning_ = false, scan_again_ = false;
  std::set<std::string> storage_selected_;
  int storage_sort_ = 0;      // 0 name, 1 size
  bool keep_failed_logs_ = true;
  bool soft_limit_exceeded_ = false;
  bool policy_eval_pending_ = false;
  std::set<std::string> pending_cleanup_ids_;   // finished builds whose older builds / intermediates still have to be removed
  // maintenance (cleanup runs on a worker under the busy guard)
  std::future<ExecResult> maint_job_;
  Plan maint_plan_;
  bool maintenance_running_ = false;
  // ---- overlays ----
  Modal modal_;
  struct Toast { std::string text; bool error; Uint64 duration; Uint64 shown_at; };   // shown_at == 0: still waiting for room, not aging
  std::vector<Toast> toasts_;
  struct Message { std::string text; bool error = false; long long at = 0; };
  std::string continue_game_;                // the title on the "Continue playing" card, "" when it is not shown
  std::deque<Message> messages_;             // the last messages of this session, newest first: a toast that went away can be read again
  int messages_unread_ = 0;                  // errors since the list was last opened
  void draw_first_games(float w, float h, bool welcome);
  void draw_messages(float x, float y, float size);
  ui::ZoneEntry messages_entry_;                 // the sidebar's last stop for the keyboard and a controller
  bool messages_reachable_ = false, messages_focus_ = false;
  void draw_continue(float w);               // the Library's top strip: the game played last and the newest mod for the player's games
  int states_clipped_ = 0;   // test seam: state labels of library cards / rows cut by an ellipsis in the last frame (must be 0)
  int offer_marks_ = 0;        // test seam (SEG-153-T059): library offer tags drawn in the last frame
  bool offer_pill_ = false;    // test seam: the game page showed its "official mod available" pill in the last frame
  mutable std::unordered_map<std::string, std::size_t> offer_counts_;   // per-frame cache of catalog_offer_count
  int toast_shown_ = 0, toast_overlap_ = 0;   // test seam: toasts drawn this frame, and how many button rectangles they cover (must be 0)
  std::vector<std::string> deferred_paths_;
  // ---- automation (review/test aids, not user features) ----
  bool autoplay_ = false, autoplay_pending_ = false, autoplay_started_ = false, autoplay_build_tried_ = false;
  std::string trace_path_;  // owned copy: SDL_getenv's pointer does not survive SDL_Quit, and the last trace lines are written after it
  std::string shot_path_;
  std::string script_shot_;  // script command `shot <file>`: save the next rendered frame
  std::string shot_page_;
  int shot_frame_ = 14;
  bool restart_pending_ = false;
  // GUI script driver (SEGARECOMP_GUI_SCRIPT): synthetic keys / gamepad presses for the keyboard- and gamepad-navigation tests.
  std::vector<std::string> script_;
  std::size_t script_at_ = 0;
  int script_wait_ = 0;
  SDL_JoystickID script_pad_ = 0;
  SDL_Joystick *script_joy_ = nullptr;
  std::vector<std::pair<int, int>> script_key_up_;  // (frame, scancode) key releases to deliver
  bool shot_modal_done_ = false;
  bool nav_was_visible_ = false;  // the navigation ring was visible at the end of the previous frame (a keyboard / pad user is navigating)
  bool nav_reset_ = true;  // put keyboard/gamepad focus on the active sidebar entry (start-up and page changes)
  std::string nav_items_;    // the primary navigation entries drawn this frame (script `expect nav_items=`)
  // SEG-069-T004: keyboard/gamepad focus follows the build controls on Details. Build -> Cancel build or Cancel (the same place), and either -> Build again,
  // instead of the focused item vanishing and ImGui's spatial scoring picking a neighbour.
  std::string details_refocus_;                  // "" | "after_build" | "build"
  bool details_cancel_focused_ = false;          // Cancel had the focus in the last frame of a running preparation
  int details_refocus_ttl_ = 0;                  // frames the request stays valid (a refused build must not leave it pending)
  void take_details_focus(const char *id);
  void claim_primary_focus(bool enabled);   // F10: a freshly opened Game page starts on its primary action (Play / Prepare / Retry / Find game file / Cancel), not on the sidebar
  bool details_focus_primary_ = false;
  bool open_by_keyboard_ = false;
  // SEG-109-T005 test aids (GUI script `layout`, `scroll_page`, `open_more`, `menu_items`): where the Details page drew its sections and actions this frame, relative to
  // the page's top-left, so three platforms' pages can be compared structurally. Never a user feature.
  struct LayoutRect { std::string name; ImRect rect; };
  std::vector<LayoutRect> details_layout_;
  ImVec2 details_origin_{0, 0};
  float script_page_scroll_ = -1.0F;      // >= 0: set the page scroll once; 1e9 = the end
  bool script_open_more_ = false;
  void note_layout(const char *name, ImVec2 a, ImVec2 b) { details_layout_.push_back({name, ImRect(ImVec2(a.x - details_origin_.x, a.y - details_origin_.y), ImVec2(b.x - details_origin_.x, b.y - details_origin_.y))}); }
  void note_item_layout(const char *name) { note_layout(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); }
  int seek_left_ = -1;       // script `pad_seek`: presses left (-1 idle)
  bool seek_pressed_ = false;
  std::string focus_label_;  // the sidebar entry holding keyboard/gamepad focus (script `expect focus=`)
  void run_script();
  [[nodiscard]] const char *page_name() const;
};

} // namespace launcher
