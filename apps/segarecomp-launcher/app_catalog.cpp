// SEG-143-T004 (ADR 0332): the optional official catalog page. Opt-in (off by default); the network is used only when the player presses "Refresh catalog" or
// "Download and review". Every rule is catalog_client.cpp's; a verified download goes to the SAME preview and approval sheet as a chosen file
// (patch_chosen -> patch_install_confirmed -> install_patch). This page installs, approves, selects and builds nothing by itself.

#include "app.hpp"

#include "app_helpers.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <utility>

namespace fs = std::filesystem;
using namespace ui;

namespace launcher {

using namespace uih;

namespace {

fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
std::string to_u8(const fs::path &path) { const auto s = path.u8string(); return std::string(reinterpret_cast<const char *>(s.data()), s.size()); }

std::string lower_text(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

// The test seam: with SEGARECOMP_CATALOG_FIXTURE=<folder> "the server" is that folder (the last URL segment names the file) and every request is appended to
// <folder>/requests.log; `<file>.hold` keeps a transfer open until it is cancelled; `<file>.fail-once` (SEG-153-T058) makes the next request for it fail as
// unavailable and is consumed. Validation, digests and approval are exactly the product's.
remote::Transport fixture_transport(fs::path folder) {
  return [folder = std::move(folder)](const std::string &url, const fs::path &out, std::uint64_t max_bytes, remote::Progress &progress) {
    { std::ofstream log(folder / "requests.log", std::ios::binary | std::ios::app); log << url << '\n'; }
    const fs::path source = folder / from_u8(url.substr(url.find_last_of('/') + 1));
    std::error_code ec;
    if (fs::remove(fs::path(source).concat(".fail-once"), ec)) return remote::Fetch::unavailable;
    while (fs::exists(fs::path(source).concat(".hold"), ec)) {
      if (progress.cancel.load()) return remote::Fetch::cancelled;
      SDL_Delay(10);
    }
    const std::uintmax_t size = fs::file_size(source, ec);
    if (ec) return remote::Fetch::unavailable;
    if (size > max_bytes) return remote::Fetch::too_large;
    fs::copy_file(source, out, fs::copy_options::overwrite_existing, ec);
    progress.received.store(size);
    return ec ? remote::Fetch::unavailable : remote::Fetch::ok;
  };
}

}  // namespace

remote::Transport catalog_transport() {
  if (const char *fixture = SDL_getenv("SEGARECOMP_CATALOG_FIXTURE")) return fixture_transport(from_u8(fixture));
  return remote::curl_transport();
}

namespace {

// Whether the player may ask for the download: compatible by the metadata, or only the package can tell (it is then validated before any approval). ADR 0351: an entry
// that needs a newer Segarecomp (requires_update) is never downloadable, so it is never offered, marked as available, picked as the newest offer or fetched.
bool downloadable(remote::Match match) { return match == remote::Match::compatible || match == remote::Match::unconfirmed; }

std::string unconfirmed_text(const remote::Entry &entry) {
  std::string names;
  for (const auto &c : remote::unconfirmed_capabilities(entry)) names += (names.empty() ? "" : ", ") + c;
  return "The catalog lists " + names + ", which this release does not provide to a mod. It installs only if the package declares that optional; the downloaded package is checked before you are asked to approve it.";
}

// Where one catalog entry stands against the player's library: the games holding one of its exact images (never matched by title).
struct Standing {
  const LibraryEntry *game = nullptr;
  remote::Match match = remote::Match::other_image;
  remote::State state = remote::State::not_installed;
};

Standing standing_in(const remote::Entry &entry, const LibraryEntry &game) {
  Standing s;
  s.match = remote::match_entry(entry, remote::local_image(game));
  if (s.match == remote::Match::other_image) return s;
  s.game = &game;
  s.state = remote::catalog_state(entry, game);
  return s;
}

std::string standing_code(const Standing &s) {
  if (s.game == nullptr) return "no_match";
  // "unconfirmed" never hides an update, rollback, supersession or installed state: it is the status of a plain new offer, and is added to every other one.
  if (s.match == remote::Match::unconfirmed) return s.state == remote::State::not_installed ? remote::match_code(s.match) : remote::state_code(s.state);
  // ADR 0351: a package already installed (e.g. from a file) stays "installed": the minimum gates only the official offer and download.
  if (s.match == remote::Match::requires_update && s.state == remote::State::installed) return remote::state_code(s.state);
  if (s.match != remote::Match::compatible) return remote::match_code(s.match);
  return remote::state_code(s.state);
}

}  // namespace

fs::path App::catalog_work_dir() const { return cache_dir_ / "catalog-downloads"; }

std::string App::catalog_block() const {
  if (!catalog_enabled()) return "The online catalog is off.";
  if (data_move_running() || restart_needed_for_move()) return "Finish moving your data (and restart) before using the online catalog.";
  return {};
}

void App::open_catalog(const std::string &game_id) {
  if (page_ != Page::catalog) {
    catalog_return_ = page_;
    catalog_return_previous_ = previous_page_;
  }
  catalog_game_ = game_id;
  catalog_only_game_ = !game_id.empty();
  go(Page::catalog);
  load_saved_catalog();
  catalog_initial_fetch();   // no usable saved copy yet: the one automatic first retrieval of this session
}

// SEG-153-T058 (ADR 0348): with the catalog on by default, a player who has never pressed Refresh still sees the official mods: entering a game's Mods tab or the
// catalog page without a usable saved copy starts ONE ordinary refresh (same transport, progress, cancellation, cache and error reporting). It is attempted at most
// once per session whatever its outcome (no retry loop): a failure is shown, and Refresh / Get catalog retries explicitly. Never while off, blocked or busy.
void App::catalog_initial_fetch() {
  if (catalog_auto_attempted_ || !catalog_enabled() || !online_loaded_ || online_.catalog.ok) return;
  if (!catalog_block().empty() || catalog_job_.valid() || download_job_.valid() || !download_handover_.empty()) return;
  catalog_auto_attempted_ = true;
  // like the automatic cover lookup: automation (GUI scripts, screenshots, autoplay) never reaches the real network by itself; only the catalog test seam may answer
  if (SDL_getenv("SEGARECOMP_CATALOG_FIXTURE") == nullptr && (!script_.empty() || autoplay_ || !shot_path_.empty())) {
    trace("catalog=initial_refresh_skipped reason=automation");
    return;
  }
  trace("catalog=initial_refresh");
  catalog_refresh();
}

// Mods are the point of adding a game: as soon as the Add game review shows a file that can take one (a Genesis cartridge), the catalog list is brought up to date
// ONCE per session (an ordinary refresh: same transport, progress, cancellation, cache and error reporting), even when a saved copy exists, so the review can offer
// the game's official mod before it is added. Only the catalog list is fetched; no package is downloaded until the player adds the game with the mod.
void App::catalog_review_fetch() {
  if (catalog_review_attempted_ || !catalog_enabled()) return;
  if (std::none_of(review_.begin(), review_.end(), [](const ReviewItem &i) { return i.verdict == ReviewItem::Verdict::valid && !i.sega_cd && i.rom.platform_id == "genesis"; })) return;
  load_saved_catalog();
  if (!catalog_block().empty() || catalog_job_.valid() || download_job_.valid() || !download_handover_.empty()) return;   // a later review tries again
  catalog_review_attempted_ = true;
  catalog_auto_attempted_ = true;   // this is also the session's automatic first retrieval
  if (online_.catalog.ok && !online_.from_cache && online_.error.empty()) return;   // already fetched this session
  if (SDL_getenv("SEGARECOMP_CATALOG_FIXTURE") == nullptr && (!script_.empty() || autoplay_ || !shot_path_.empty())) {
    trace("catalog=review_refresh_skipped reason=automation");
    return;
  }
  trace("catalog=review_refresh");
  catalog_refresh();
}

// The official mod the review offers for a file that is not in the library yet: made for exactly this image, compatible (an "unconfirmed" entry is left to the
// Mods tab, where the player decides knowingly), not replaced by its publisher; the newest version of the first such package.
const remote::Entry *App::review_offer(const ReviewItem &item) const {
  if (!catalog_enabled() || !online_.catalog.ok || item.sega_cd || item.verdict != ReviewItem::Verdict::valid || item.rom.platform_id != "genesis") return nullptr;
  const remote::LocalImage image{item.rom.platform_id, "cartridge-image-sha256", item.rom.sha256, false};
  const remote::Entry *best = nullptr;
  for (const auto &e : online_.catalog.entries) {
    if (remote::match_entry(e, image) != remote::Match::compatible || !e.superseded_by.empty()) continue;
    if (best == nullptr) best = &e;
    else if (e.id == best->id && remote::compare_versions(e.version, best->version) > 0) best = &e;
  }
  return best;
}

void App::advance_mod_follow() {
  const auto fallback = [&](const ModFollow &f, const char *why) {
    trace(std::string("mod_follow=fallback reason=") + why);
    if (f.prepare && catalog_.find_id(f.game) != nullptr) request_prepare({f.game});   // the original game is still prepared, as asked
  };
  if (!mod_follow_active_.game.empty()) {
    if (download_job_.valid() || !download_handover_.empty() || quarantine_in_use_ || modal_.kind == Modal::Kind::install_patch) return;   // downloading or awaiting approval
    const ModFollow f = std::exchange(mod_follow_active_, ModFollow{});
    const LibraryEntry *game = catalog_.find_id(f.game);
    if (game == nullptr || game->find_patch(f.identity) == nullptr) { fallback(f, "not_installed"); return; }   // declined, refused or failed: nothing was installed
    select_variant(f.game, f.identity);
    trace("mod_follow=selected");
    if (f.prepare) request_prepare({f.game});
    return;
  }
  if (mod_follow_.empty()) return;
  if (!catalog_enabled() || !catalog_block().empty() || catalog_.read_only()) {
    for (const ModFollow &f : std::exchange(mod_follow_, {})) fallback(f, "catalog_unavailable");
    return;
  }
  if (catalog_job_.valid() || download_job_.valid() || !download_handover_.empty() || quarantine_in_use_ || modal_.kind != Modal::Kind::none || picker_.open || maintenance_active()) return;
  ModFollow f = mod_follow_.front();
  mod_follow_.erase(mod_follow_.begin());
  const LibraryEntry *game = catalog_.find_id(f.game);
  if (game == nullptr) return;
  if (f.identity.empty()) {   // added while the catalog was still being fetched: the offer is decided now, by the same rule as the review
    const auto offers = catalog_offers(*game);
    const auto it = std::find_if(offers.begin(), offers.end(), [&](const remote::Entry *e) { return remote::match_entry(*e, remote::local_image(*game)) == remote::Match::compatible && e->superseded_by.empty(); });
    if (it == offers.end()) { fallback(f, "no_offer"); return; }
    f.identity = (*it)->package_identity;
  }
  catalog_download(f.identity, f.game);
  if (!catalog_downloading(f.identity)) { fallback(f, "download_blocked"); return; }
  mod_follow_active_ = f;
  trace("mod_follow=download_started");
}

// The copy saved by the last refresh, read once (no network). "No saved copy yet" is not an error to show.
void App::load_saved_catalog() {
  if (!catalog_enabled() || online_loaded_ || catalog_job_.valid()) return;
  online_ = remote::load_cached_catalog(catalog_work_dir());
  online_loaded_ = true;
}

// The official mods a game's Mods tab offers: made for exactly this image, installable here, not installed, not replaced and not older than an installed one;
// the newest version of each package id. Everything else (superseded, older, other images) stays on the catalog page.
std::vector<const remote::Entry *> App::catalog_offers(const LibraryEntry &game) const {
  std::vector<const remote::Entry *> out;
  if (!catalog_enabled() || !online_.catalog.ok) return out;
  for (const auto &e : online_.catalog.entries) {
    if (!downloadable(remote::match_entry(e, remote::local_image(game)))) continue;
    const remote::State state = remote::catalog_state(e, game);
    if (state != remote::State::not_installed && state != remote::State::update_available) continue;
    const auto same = std::find_if(out.begin(), out.end(), [&](const remote::Entry *o) { return o->id == e.id; });
    if (same == out.end()) out.push_back(&e);
    else if (remote::compare_versions(e.version, (*same)->version) > 0) *same = &e;
  }
  return out;
}

std::size_t App::catalog_offer_count(const LibraryEntry &game) const {
  if (!catalog_enabled() || !online_.catalog.ok) return 0;
  const auto cached = offer_counts_.find(game.id());
  if (cached != offer_counts_.end()) return cached->second;
  const std::size_t n = catalog_offers(game).size();
  offer_counts_.emplace(game.id(), n);
  return n;
}

// SEG-153-T059: the library's quiet "there is an official mod for this game" mark: a small violet dot and a short word on a dark chip. Violet is used for nothing
// else, so it never reads as a build/health status; the colour always travels with the text.
static std::string offer_tag_text(std::size_t count) { return count == 1 ? "Mod available" : std::to_string(count) + " mods available"; }

float App::offer_tag_width(std::size_t count, float px) const {
  return ctx_.u(8.0F) + px * 0.84F + ctx_.u(5.0F) + text_width(ctx_.bold, px, offer_tag_text(count).c_str()) + ctx_.u(7.0F);
}

float App::draw_offer_tag(ImDrawList *dl, ImVec2 pos, std::size_t count, float px, bool on_cover) {
  const ImU32 accent = rgba(190, 160, 255);
  const std::string text = offer_tag_text(count);
  const float dot = px * 0.42F, w = offer_tag_width(count, px), h = px + ctx_.u(7.0F);
  const ImVec2 b(pos.x + w, pos.y + h);
  dl->AddRectFilled(pos, b, on_cover ? rgba(8, 14, 34, 215) : rgba(36, 26, 70, 150), ctx_.u(4.0F));
  dl->AddRect(pos, b, rgba(190, 160, 255, 110), ctx_.u(4.0F), 0, std::max(1.0F, ctx_.u(1.0F)));
  dl->AddCircleFilled(ImVec2(pos.x + ctx_.u(8.0F) + dot, pos.y + h * 0.5F), dot, accent);
  draw_text(dl, ctx_.bold, px, accent, ImVec2(pos.x + ctx_.u(8.0F) + dot * 2.0F + ctx_.u(5.0F), pos.y + (h - px) * 0.5F - px * 0.08F), text.c_str());
  if (ImGui::IsMouseHoveringRect(pos, b)) tooltip(ctx_, count == 1 ? "An official mod made for your exact game image can be installed from this game's Mods tab." : "Official mods made for your exact game image can be installed from this game's Mods tab.");
  ++offer_marks_;
  return w;
}

void App::close_catalog() {
  go(catalog_return_);
  previous_page_ = catalog_return_previous_;
}

void App::catalog_set_enabled(bool enabled) {
  settings_.online_catalog_disabled = !enabled;   // the explicit opt-out is stored; enabling removes it (missing = on)
  save_settings();
  if (!enabled) {
    catalog_progress_.cancel.store(true);   // a running transfer stops; nothing else is started while off
    if (!download_handover_.empty()) {   // a verified file still waiting for its sheet is dropped with its copy
      download_handover_.clear();
      remote::clear_quarantine(catalog_work_dir());
    }
    online_ = {};
    online_loaded_ = false;
  }
  trace(enabled ? "catalog=enabled" : "catalog=disabled");
}

void App::catalog_refresh() {
  if (!catalog_block().empty() || catalog_job_.valid() || download_job_.valid() || !download_handover_.empty()) { trace("catalog=refresh_blocked"); return; }
  catalog_progress_.cancel.store(false);
  catalog_progress_.received.store(0);
  catalog_job_ = std::async(std::launch::async, [dir = catalog_work_dir(), transport = catalog_transport(), progress = &catalog_progress_] {
    return remote::refresh_catalog(dir, remote::Policy{}, transport, *progress);
  });
  trace("catalog=refresh_started");
}

void App::catalog_download(const std::string &package_identity, const std::string &game_id) {
  const LibraryEntry *game = catalog_.find_id(game_id);
  const auto entry = std::find_if(online_.catalog.entries.begin(), online_.catalog.entries.end(), [&](const remote::Entry &e) { return e.package_identity == package_identity; });
  const bool allowed = catalog_block().empty() && !catalog_job_.valid() && !download_job_.valid() && download_handover_.empty() && !catalog_.read_only() &&
                       modal_.kind == Modal::Kind::none && game != nullptr && entry != online_.catalog.entries.end() &&
                       downloadable(remote::match_entry(*entry, remote::local_image(*game))) && remote::catalog_state(*entry, *game) != remote::State::installed;
  if (!allowed) { trace("catalog=download_blocked"); return; }
  download_game_ = game_id;
  download_identity_ = package_identity;
  download_size_ = entry->package_size;
  catalog_notes_.erase(package_identity);
  catalog_progress_.cancel.store(false);
  catalog_progress_.received.store(0);
  remote::clear_quarantine(catalog_work_dir());
  download_job_ = std::async(std::launch::async, [wanted = *entry, dir = catalog_work_dir(), transport = catalog_transport(), progress = &catalog_progress_] {
    return remote::download_package(wanted, dir, transport, *progress);
  });
  trace("catalog=download_started");
}

// A cancel holds until the approval sheet has the file: running transfers stop, and a verified file still waiting for its sheet is dropped.
void App::catalog_cancel() {
  if (catalog_job_.valid() || download_job_.valid() || !download_handover_.empty()) catalog_progress_.cancel.store(true);
  if (!download_handover_.empty()) drop_cancelled_download(handover_identity_);
}

void App::drop_cancelled_download(const std::string &identity) {
  download_handover_.clear();
  remote::clear_quarantine(catalog_work_dir());
  catalog_notes_[identity] = "The download was cancelled. Nothing was installed or approved.";
  trace("catalog=download_failed code=cancelled");
}

bool App::catalog_downloading(const std::string &identity) const {
  return (download_job_.valid() && download_identity_ == identity) || (!download_handover_.empty() && handover_identity_ == identity);
}

void App::poll_catalog() {
  const auto ready = [](const auto &job) { return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
  // A data move (running, or done and waiting for the restart) leaves no place to install into: running transfers stop and a verified file is dropped, never handed over.
  const bool moving = data_move_running() || restart_needed_for_move();
  if (moving && (catalog_job_.valid() || download_job_.valid())) catalog_progress_.cancel.store(true);
  const auto drop_for_move = [&](const std::string &identity) {
    catalog_notes_[identity] = "The download was discarded because your data is being moved. Finish the move, restart Segarecomp and download it again. Nothing was installed or approved.";
    remote::clear_quarantine(catalog_work_dir());
    trace("catalog=download_discarded reason=data_move");
  };
  if (ready(catalog_job_)) {
    remote::CatalogFetch result = catalog_job_.get();
    if (catalog_progress_.cancel.load()) {
      trace("catalog=refresh_cancelled");   // also a result that completed before the cancel (or before off and on again): it is not applied
      online_loaded_ = false;
      load_saved_catalog();                 // the screen shows exactly the saved copy there is now
    } else if (catalog_enabled()) {
      online_ = std::move(result);
      online_loaded_ = true;
      trace(!online_.error.empty() ? std::string("catalog=refresh_failed") : std::string("catalog=refreshed"));
    }
  }
  if (ready(download_job_)) {
    const remote::Download result = download_job_.get();
    if (!result.ok) {
      catalog_notes_[download_identity_] = result.error + " Nothing was installed or approved.";
      trace("catalog=download_failed code=" + result.code);
    } else if (!catalog_enabled()) {
      remote::clear_quarantine(catalog_work_dir());   // turned off after the transfer had finished
    } else if (moving) {
      drop_for_move(download_identity_);
    } else if (catalog_progress_.cancel.load()) {   // cancelled after the worker had published the verified file (also: off and on again meanwhile)
      drop_cancelled_download(download_identity_);
    } else {
      download_handover_ = result.file;
      handover_identity_ = download_identity_;
      trace("catalog=download_verified");
    }
    download_identity_.clear();
  }
  if (!download_handover_.empty() && moving) {
    download_handover_.clear();
    drop_for_move(handover_identity_);
  }
  // The verified file goes to the ordinary approval flow as soon as no other sheet is open.
  if (!download_handover_.empty() && !scd_mod_job_.valid() && !maintenance_active() && modal_.kind == Modal::Kind::none && !picker_.open) {
    const fs::path file = download_handover_;
    download_handover_.clear();
    quarantine_in_use_ = true;
    patch_chosen(download_game_, to_u8(file));
  }
  // A Sega CD package is verified and installed by a worker (the whole disc is hashed): the file stays in quarantine until that is over, too.
  // The sheet is gone (approved and installed, declined, or refused): nothing stays in quarantine. An installed package is the library's own copy.
  if (quarantine_in_use_ && modal_.kind != Modal::Kind::install_patch && !scd_mod_job_.valid()) {
    quarantine_in_use_ = false;
    remote::clear_quarantine(catalog_work_dir());
  }
  advance_mod_follow();
}

std::string App::catalog_state_text() const {
  if (!catalog_enabled()) return "off";
  if (catalog_job_.valid()) return "refreshing";
  if (!online_.catalog.ok) return online_.error.empty() ? "empty" : "failed";
  return !online_.error.empty() ? "offline_saved" : (online_.from_cache ? "saved" : "fresh");
}

std::vector<const remote::Entry *> App::catalog_visible() const {
  std::vector<const remote::Entry *> out;
  if (!catalog_enabled()) return out;
  const std::string wanted = lower_text(catalog_search_);
  const LibraryEntry *only = catalog_only_game_ ? catalog_filter_game() : nullptr;
  for (const auto &e : online_.catalog.entries) {
    if (!wanted.empty() && lower_text(e.name + " " + e.id + " " + e.game).find(wanted) == std::string::npos) continue;   // browsing only: never compatibility
    if (only != nullptr && standing_in(e, *only).game == nullptr) continue;
    out.push_back(&e);
  }
  return out;
}

const LibraryEntry *App::catalog_filter_game() const {
  for (const auto &game : catalog_.entries())
    if (game.id() == catalog_game_) return &game;
  return nullptr;
}

// The best standing of an entry: against the filtered game when the page was opened from one, else against every game of the library.
std::pair<std::string, std::string> App::catalog_standing(const remote::Entry &entry) const {
  if (const LibraryEntry *game = catalog_filter_game()) {
    const Standing s = standing_in(entry, *game);
    return {standing_code(s), s.game == nullptr ? std::string() : game->id()};
  }
  Standing best;
  for (const auto &game : catalog_.entries()) {
    const Standing s = standing_in(entry, game);
    if (s.game != nullptr && (best.game == nullptr || s.match == remote::Match::compatible || (best.match == remote::Match::bios_missing && s.match != remote::Match::bios_missing))) best = s;
    if (best.match == remote::Match::compatible) break;
  }
  return {standing_code(best), best.game == nullptr ? std::string() : best.game->id()};
}

void App::draw_catalog(float w, float h) {
  (void)h;
  page_header(ctx_, w, "OFFICIAL MOD CATALOG", "");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const auto text = [&](ImU32 color, const std::string &value, float px = 12.0F, ImFont *font = nullptr) { paragraph(ctx_, font != nullptr ? font : ctx_.regular, ctx_.u(px), color, w, value); };
  const float bh = ctx_.u(32.0F);
  if (button(ctx_, "cat_back", "Back", ImVec2(ctx_.u(90.0F), bh), Style::ghost)) { close_catalog(); return; }
  if (!catalog_enabled()) {
    ImGui::Dummy(ImVec2(1, ctx_.u(6.0F)));
    text(col::text, "You turned the online catalog off. Segarecomp contacts nothing for it until you turn it on again.");
    text(col::text2, "Turn \"Online mod catalog\" back on in Settings > General. You can always install a .segapatch file you already have from a game's Mods tab.");
    if (button(ctx_, "cat_settings", "Open Settings", ImVec2(ctx_.u(160.0F), bh), Style::primary)) { settings_tab_ = 0; go(Page::settings); }
    return;
  }
  load_saved_catalog();   // e.g. turned on again after a cancelled transfer finished
  catalog_initial_fetch();
  ImGui::SameLine(0.0F, ctx_.u(8.0F));
  const std::string block = catalog_block();
  const bool busy = catalog_job_.valid() || download_job_.valid() || !download_handover_.empty();
  if (button(ctx_, "cat_refresh", online_.catalog.ok ? "Refresh catalog" : "Get catalog", ImVec2(ctx_.u(170.0F), bh), online_.catalog.ok ? Style::secondary : Style::primary, block.empty() && !busy)) catalog_refresh();
  if (catalog_job_.valid()) {
    ImGui::SameLine(0.0F, ctx_.u(8.0F));
    if (button(ctx_, "cat_cancel_refresh", "Cancel", ImVec2(ctx_.u(100.0F), bh), Style::secondary)) catalog_cancel();
  }
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  text(col::dim, "The catalog list is fetched once when you add a game, and once without a saved copy when you open this page or a Mods tab; otherwise it, and every mod package, is downloaded only when you press a button. Matching happens on this computer by the exact SHA-256 of your game image: no game data, names or hashes are sent. There are no automatic updates.", 11.5F);
  if (!block.empty()) text(col::warn, block);
  if (catalog_job_.valid()) text(col::info, "Getting the catalog...");
  else if (!online_.error.empty()) text(col::warn, online_.error + (online_.catalog.ok ? " Showing the copy saved by your last successful refresh." : " The catalog is unavailable: press Get catalog to try again."));
  else if (online_.catalog.ok) text(col::text2, online_.from_cache ? "Showing the copy saved by your last refresh." : "Catalog refreshed.", 11.5F);
  else text(col::text2, "No catalog yet. Press Get catalog.");
  if (!online_.catalog.ok) return;
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  input_text(ctx_, "cat_search", catalog_search_, sizeof catalog_search_, std::min(w, ctx_.u(420.0F)), "Search the catalog...");
  if (const LibraryEntry *game = catalog_game_.empty() ? nullptr : catalog_.find_id(catalog_game_))
    (void)toggle(ctx_, "cat_only", ("Only mods for " + ellipsize(ctx_.regular, ctx_.u(12.0F), ctx_.u(220.0F), game->title())).c_str(), &catalog_only_game_, std::min(w, ctx_.u(420.0F)));
  ImGui::Dummy(ImVec2(1, ctx_.u(8.0F)));
  const std::vector<const remote::Entry *> shown = catalog_visible();
  if (shown.empty()) {
    text(col::text, catalog_search_[0] != '\0' ? "Nothing in the catalog matches that search." : (catalog_only_game_ ? "No mod in the catalog is made for this exact game image. A mod for another revision of the same title is not compatible." : "The catalog lists no packages."));
    return;
  }
  std::string download_identity, download_game;
  const float pad = ctx_.u(14.0F), inner = w - 2 * pad;
  for (const remote::Entry *e : shown) {
    const auto [code, game_id] = catalog_standing(*e);
    const LibraryEntry *game = game_id.empty() ? nullptr : catalog_.find_id(game_id);
    ImGui::PushID(e->package_identity.c_str());
    const ImVec2 a = ImGui::GetCursorScreenPos();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    float y = a.y + ctx_.u(10.0F);
    const auto line = [&](ImU32 color, const std::string &value, float px = 11.5F, ImFont *font = nullptr) {
      ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y));
      y += paragraph(ctx_, font != nullptr ? font : ctx_.regular, ctx_.u(px), color, inner, value) + ctx_.u(2.0F);
    };
    line(col::text, e->name + "  " + e->version, 13.0F, ctx_.bold);
    line(col::text2, e->game + " (as named by the publisher)");
    std::string status;
    ImU32 tone = col::text2;
    const std::string mine = game != nullptr ? game->title() : std::string();
    const LibraryEntry *filter = catalog_filter_game();
    const bool scd_pending = e->platform == "sega-cd" && std::any_of(catalog_.entries().begin(), catalog_.entries().end(), [&](const LibraryEntry &g) { return scd_identity_pending(g) && (filter == nullptr || filter->id() == g.id()); });
    if (code == "no_match" && scd_pending) status = "Checking the exact identity of your Sega CD discs; this takes a moment.";
    else if (code == "no_match") status = catalog_game_.empty() ? (e->platform == "sega-cd" ? "No game in your library has the exact disc this package was made for." : "No game in your library has an exact image this package was made for.") : "Not for this game: your image is not one this package was made for.";
    else if (code == "not_installed") { status = "Matches your game: " + mine + " (exact image)."; tone = col::ok; }
    else if (code == "installed") { status = "Installed on " + mine + "."; tone = col::ok; }
    else if (code == "update_available") { status = "Update available for " + mine + ": you have an older version. This one installs beside it with its own approval and starts with its own saves; the older version and its saves are kept."; tone = col::info; }
    else if (code == "older_than_installed") { status = "Older than the version installed on " + mine + ". Installing it adds it beside that version; no newer save is changed."; tone = col::warn; }
    else if (code == "superseded") { status = "Matches " + mine + ", but the publisher replaced this version with " + e->superseded_by + "."; tone = col::warn; }
    else if (code == "compatibility_unconfirmed") { status = "Your image matches (" + mine + "), but compatibility is not confirmed. " + unconfirmed_text(*e); tone = col::warn; }
    else if (code == "unsupported_format") { status = "Matches " + mine + ", but this Segarecomp cannot install it: " + remote::unsupported_format_reason(*e) + "."; tone = col::warn; }
    else if (code == "requires_update") { status = "Matches " + mine + ", but this Segarecomp cannot install it from the catalog: " + remote::requires_update_reason(*e) + ". Update Segarecomp first."; tone = col::warn; }
    else if (code == "unsupported_platform") { status = "Matches " + mine + ", but the launcher installs mods for Genesis, Master System and Sega CD games only."; tone = col::warn; }
    else { status = "Matches " + mine + ", but this game uses the Segarecomp firmware, and mods do not work with it yet. Add the same disc with your own BIOS image to use this mod."; tone = col::warn; }
    line(tone, status, 12.0F);
    if (game != nullptr && code != "installed" && code != "compatibility_unconfirmed" && remote::match_entry(*e, remote::local_image(*game)) == remote::Match::unconfirmed)
      line(col::warn, "Compatibility is not confirmed. " + unconfirmed_text(*e), 12.0F);
    if (!e->minimum_product_version.empty()) line(col::dim, "Needs Segarecomp " + e->minimum_product_version + " or newer.", 11.0F);
    if (e->executable_code) line(col::warn, "Executable code: contains C source that runs with the full permissions of your user account (not sandboxed). A matching hash proves the file, not that the code is safe. You approve each exact package before it is installed.");
    else line(col::text2, "Data only: changes game data, no executable code.");
    line(col::text2, "What it does: " + e->supported_scope);
    line(col::text2, "Gameplay: " + e->gameplay);
    for (const auto &limitation : e->limitations) line(col::dim, "Limitation: " + limitation, 11.0F);
    line(col::dim, "Evidence (stated by the publisher, not checked by Segarecomp): " + e->evidence_tier + ". License: " + e->license + ". Size: " + std::to_string((e->package_size + 1023) / 1024) + " KB.", 11.0F);
    line(col::dim, "Source commit " + e->source_commit.substr(0, 12) + ", package " + e->package_identity.substr(0, 16) + "...", 11.0F);
    if (const auto note = catalog_notes_.find(e->package_identity); note != catalog_notes_.end()) line(col::err, note->second, 12.0F);
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, y + ctx_.u(4.0F)));
    const bool downloading = catalog_downloading(e->package_identity);
    if (downloading || code == "compatibility_unconfirmed" || code == "not_installed" || code == "update_available" || code == "older_than_installed" || code == "superseded") {
      // one button identity for both states: focus stays on it while the download runs
      if (button(ctx_, "cat_action", downloading ? "Cancel download" : "Download and review...", ImVec2(ctx_.u(220.0F), bh),
                 downloading || code == "compatibility_unconfirmed" || code == "superseded" || code == "older_than_installed" ? Style::secondary : Style::primary, downloading || (block.empty() && !busy && !catalog_.read_only()))) {
        if (downloading) catalog_cancel();
        else { download_identity = e->package_identity; download_game = game_id; }
      }
      if (downloading) {
        const std::uint64_t got = catalog_progress_.received.load();
        const ImVec2 bar(a.x + pad + ctx_.u(232.0F), y + ctx_.u(16.0F));
        progress_bar(ctx_, dl, bar, ImVec2(bar.x + std::max(ctx_.u(60.0F), inner - ctx_.u(240.0F)), bar.y + ctx_.u(8.0F)),
                     download_size_ == 0 ? 0.0F : static_cast<float>(got) / static_cast<float>(download_size_), col::info);
      }
      y += bh + ctx_.u(8.0F);
    }
    const float end = y + ctx_.u(8.0F);
    dl->ChannelsSetCurrent(0);
    card(ctx_, dl, a, ImVec2(a.x + w, end), false, false, rgba(8, 19, 46, 240));
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(a.x, end + ctx_.u(10.0F)));
    ImGui::Dummy(ImVec2(w, 0.0F));
    ImGui::PopID();
  }
  if (!download_identity.empty()) catalog_download(download_identity, download_game);
}

// ---------------------------------------------------------------- recompilation maps (ADR 0383)
// Lookup, cancel, choice and wording for every console with maps (recomp_maps.cpp).

bool App::start_map_lookup(const std::string &id, bool then_build, bool restart_after) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || map_job_.valid() || data_move_running() || restart_needed_for_move()) return false;
  const RomView view = view_for(*entry);
  if (!maps::applicable(view)) return false;
  const maps::Installed now = maps::find(library_dir_, view.platform_id, view.sha256);
  const bool required = maps::platform(view.platform_id)->required;
  if (then_build && required && map_looked_.erase(id) != 0) return false;   // this build's own lookup has just ended
  if (then_build && !required && (!view.optimized() || !now.enabled || !now.path.empty() || map_looked_.count(id) != 0)) return false;
  // The official catalog is asked only when the online catalog is on; scripts and automated runs never reach a real network.
  remote::Transport transport;
  if (catalog_enabled() && (SDL_getenv("SEGARECOMP_CATALOG_FIXTURE") != nullptr || (script_.empty() && !autoplay_ && shot_path_.empty()))) transport = catalog_transport();
  map_progress_.cancel.store(false);
  map_job_id_ = id;
  map_job_build_ = then_build;
  map_job_restart_ = restart_after;
  map_notes_.erase(id);
  map_job_ = std::async(std::launch::async, [library = library_dir_, platform = view.platform_id, identity = view.sha256, file = usable_rom_path(*entry), transport, again = !then_build || required, progress = &map_progress_] {
    return maps::ensure(library, platform, identity, file, transport, *progress, again);
  });
  trace("map=lookup");
  return true;
}

bool App::cancel_map_lookup(const std::string &id) {
  if (!map_job_.valid() || map_job_id_ != id) return false;
  map_progress_.cancel.store(true);
  return true;
}

void App::poll_map_lookup() {
  if (!map_job_.valid() || map_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  const maps::Lookup lookup = map_job_.get();
  const std::string id = map_job_id_;
  const bool cancelled = map_progress_.cancel.load();
  trace(std::string("map=") + (cancelled ? "cancelled" : maps::found_code(lookup.found)));
  map_job_id_.clear();
  if (cancelled) { restart_pending_ = false; toast("Preparation cancelled."); return; }
  map_looked_.insert(id);
  if (!lookup.note.empty()) map_notes_[id] = lookup.note;
  if (lookup.found == maps::Found::refused) toast(lookup.note, true);
  if (const LibraryEntry *entry = catalog_.find_id(id); map_job_build_ && entry != nullptr && maps::platform(entry->platform_id)->required &&
                                                        maps::find(library_dir_, entry->platform_id, entry->sha256).path.empty()) {
    map_looked_.erase(id);
    restart_pending_ = false;
    show_message("This game cannot be prepared yet", {lookup.note.empty() ? "No recompilation map was found for it, and this console's games cannot be built without one." : lookup.note,
                                                      "A recompilation map (a .map.json file) placed beside the game file is used automatically."});
    return;
  }
  if (map_job_build_) { if (!start_build(id, map_job_restart_)) restart_pending_ = false; return; }
  if (lookup.found == maps::Found::beside || lookup.found == maps::Found::catalog) toast("A recompilation map was installed for this game. Prepare applies it.");
  else if (lookup.found == maps::Found::installed) toast("The installed map is the current one.");
  else if (lookup.found == maps::Found::none) map_notes_[id] = "No map was found for this game.";
  request_status_refresh();
}

void App::set_map_enabled(LibraryEntry &entry, bool enabled) {
  if (!maps::set_enabled(library_dir_, entry.platform_id, entry.sha256, enabled)) toast("The choice could not be saved.", true);
  trace(std::string("map=") + (enabled ? "on" : "off"));
  request_status_refresh();
}

std::string App::map_state(const LibraryEntry &entry) const {
  if (!maps::applicable(view_for(entry))) return "not_applicable";
  const maps::Installed r = maps::find(library_dir_, entry.platform_id, entry.sha256);
  return !r.enabled ? "off" : r.path.empty() ? "none" : r.origin;
}

float App::draw_map_choice(LibraryEntry &entry, bool side_label, float label_x, float x, float y, float width, bool busy) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (side_label) draw_text(dl, ctx_.bold, ctx_.u(12.5F), col::text, ImVec2(label_x, y + ctx_.u(6.0F)), "Recompilation map");
  const maps::Installed r = maps::find(library_dir_, entry.platform_id, entry.sha256);
  const std::string state = map_state(entry);
  const bool looking = map_job_.valid() && map_job_id_ == entry.id();
  bool on = r.enabled;
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  if (toggle(ctx_, "map_use", side_label ? "Use when available" : "Use this game's recompilation map", &on, width, !busy && !looking && state != "not_applicable")) set_map_enabled(entry, on);
  y = ImGui::GetCursorScreenPos().y + ctx_.u(2.0F);
  std::string text;
  if (state == "not_applicable") text = "The selected patch replaces the cartridge image, so the map of the original game does not apply to it.";
  else if (state == "off") text = "Off. Optimized picks the code to compile without a map.";
  else if (looking) text = "Looking for a map of this game...";
  else if (state == "none") text = "A map lists where this game's code starts, so Optimized compiles only that. None is installed: Prepare looks beside the game file and in the official catalog.";
  else text = std::string(state == "catalog" ? "Installed from the official catalog" : "Installed from a file beside the game") + " (" + std::to_string(r.roots) + " code starts, " + r.evidence + "). " +
              (entry.aot_policy == "optimized" ? "Optimized compiles only the code it leads to, with or without a mod." : "Used when Optimized is selected; Compatibility compiles everything.");
  if (const auto note = map_notes_.find(entry.id()); note != map_notes_.end() && !looking) text += " " + note->second;
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  y += paragraph(ctx_, ctx_.regular, ctx_.u(11.5F), col::dim, width, text) + ctx_.u(4.0F);
  if (state != "not_applicable" && state != "off") {
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (button(ctx_, "map_check", state == "none" ? "Look for a map" : "Check for another map", ImVec2(std::min(width, ctx_.u(210.0F)), ctx_.u(28.0F)), Style::secondary, !busy && !looking)) (void)start_map_lookup(entry.id(), false, false);
    y = ImGui::GetCursorScreenPos().y;
  }
  return y + ctx_.u(8.0F);
}

}  // namespace launcher
