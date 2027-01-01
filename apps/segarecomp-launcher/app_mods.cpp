// ADR 0404: the Mods page. The official list as cards (picture, game, one line, one button) and one page per mod with the exact game file it needs. Which entry
// belongs to which game, and what may be downloaded, stays app_catalog.cpp's and catalog_client.cpp's decision: this file only shows it. Install downloads the
// package and opens the ordinary approval sheet; nothing is installed from here without it.

#include "app.hpp"

#include "app_helpers.hpp"
#include "pixel_assets.hpp"
#include "rom_zip.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>

namespace fs = std::filesystem;

namespace launcher {

using namespace ui;
using namespace uih;

namespace {

const char *console_name(const std::string &platform) {
  if (platform == "genesis") return "Genesis";
  if (platform == "master-system") return "Master System";
  if (platform == "game-gear") return "Game Gear";
  if (platform == "sega-cd") return "Sega CD";
  if (platform == "saturn") return "Saturn";
  if (platform == "32x") return "32X";
  if (platform == "dreamcast") return "Dreamcast";
  return "";
}

std::string plain(const std::string &title) {   // "Sonic the Hedgehog 2 (World)" and "SONIC THE HEDGEHOG 2" are one name; only words on a card depend on it
  std::string out;
  for (const char c : title.substr(0, title.find('('))) if (std::isalnum(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

// The first sentence of the long text of an entry without a summary (a list in an older format).
std::string first_sentence(const std::string &text) {
  const std::size_t end = text.find(". ");
  return end == std::string::npos ? text : text.substr(0, end + 1);
}

std::string size_text(std::uint64_t bytes) {
  if (bytes >= (1U << 20U) && bytes % (1U << 20U) == 0) return std::to_string(bytes >> 20U) + " MB";
  return std::to_string((bytes + 1023) >> 10U) + " KB";
}

std::string title_of(const remote::Entry &e) { return e.shown.title.empty() ? e.name : e.shown.title; }
std::string summary_of(const remote::Entry &e) { return e.shown.summary.empty() ? first_sentence(e.supported_scope) : e.shown.summary; }
std::string image_name(const remote::Image &image) { return image.name.empty() ? image.label : image.name; }

}  // namespace

// ---------------------------------------------------------------- what is listed

// Entries of one group are one card with a choice; an installed choice, then the player's own, then the first is the one shown.
std::vector<App::ModCard> App::mod_cards() const {
  std::vector<ModCard> cards;
  for (const remote::Entry *e : catalog_visible()) {
    const auto same = e->shown.group.empty() ? cards.end() : std::find_if(cards.begin(), cards.end(), [&](const ModCard &c) { return c.choices.front()->shown.group == e->shown.group; });
    if (same == cards.end()) cards.push_back({e, {e}});
    else same->choices.push_back(e);
  }
  for (ModCard &card : cards) {
    if (card.choices.size() < 2U) continue;
    const auto picked = mod_choice_.find(card.entry->shown.group);
    for (const remote::Entry *e : card.choices) if (catalog_standing(*e).first == "installed") card.entry = e;
    for (const remote::Entry *e : card.choices) if (picked != mod_choice_.end() && picked->second == e->package_identity) card.entry = e;
  }
  return cards;
}

App::ModStanding App::mod_standing(const remote::Entry &e) const {
  const auto [code, game_id] = catalog_standing(e);
  ModStanding s;
  s.code = code;
  s.game_id = game_id;
  const LibraryEntry *game = nullptr;
  for (const auto &g : catalog_.entries()) if (!game_id.empty() && g.id() == game_id) game = &g;
  const LibraryEntry *filter = catalog_filter_game();
  if (code == "installed") { s.text = "Installed"; s.tone = col::ok; s.action = "Open game"; }
  else if (code == "not_installed") { s.text = "Works with your copy"; s.tone = col::ok; s.action = "Install"; s.primary = true; }
  else if (code == "update_available") { s.text = "Newer than the one you have"; s.tone = col::info; s.action = "Update"; s.primary = true; }
  else if (code == "older_than_installed") { s.text = "Older than the one you have"; s.tone = col::text2; s.action = "Install"; }
  else if (code == "superseded") { s.text = "Replaced by a newer version"; s.tone = col::text2; s.action = "Install"; }
  else if (code == "compatibility_unconfirmed") { s.text = "May need a newer Segarecomp"; s.tone = col::warn; s.action = "Install"; }
  else if (code == "requires_update") { s.text = "Needs Segarecomp " + e.minimum_product_version; s.tone = col::warn; s.action = "Get it"; }
  else if (code == "unsupported_format" || code == "unsupported_platform") { s.text = "Not supported by this Segarecomp"; s.tone = col::warn; }
  else if (code == "bios_missing") { s.text = "Needs this game with your own BIOS"; s.tone = col::warn; }
  else {
    // Not the exact file. When the player has the same game in another version, that is worth saying: it is the usual reason a mod "does not work".
    const std::string wanted = plain(e.game);
    const LibraryEntry *other = nullptr;
    std::string mine;
    for (const auto &g : catalog_.entries()) {
      if (g.platform_id != e.platform || (filter != nullptr && filter->id() != g.id())) continue;
      const std::string digest = remote::local_image(g).digest;
      for (const auto &o : online_.catalog.entries)   // the list itself knows this file as another version of the same game
        if (o.platform == e.platform && o.game == e.game)
          for (const auto &image : o.images) if (image.sha256 == digest) { other = &g; mine = image_name(image); }
      if (other == nullptr && !wanted.empty() && plain(g.title()) == wanted) other = &g;
      if (!mine.empty()) break;
    }
    if (other != nullptr) {
      s.code = "other_version";
      s.game_id = other->id();
      s.text = "You have a different version";
      s.mine = mine;
      s.tone = col::warn;
    } else if (e.platform == "sega-cd" && std::any_of(catalog_.entries().begin(), catalog_.entries().end(), [&](const LibraryEntry &g) { return scd_identity_pending(g) && (filter == nullptr || filter->id() == g.id()); })) {
      s.text = "Checking your discs...";
    } else {
      s.text = "Game not in your library";
      s.tone = col::dim;
    }
  }
  if (game != nullptr && s.code != "installed") s.note = game->title();
  return s;
}

// ---------------------------------------------------------------- pictures

SDL_Texture *App::mod_picture(const remote::Entry &e) {
  if (e.shown.screenshot_size == 0) return nullptr;
  const auto found = mod_pictures_.find(e.shown.screenshot_sha256);
  if (found != mod_pictures_.end()) return found->second;
  static int loaded_frame = -1;
  std::error_code ec;
  const fs::path file = remote::screenshot_file(e, catalog_work_dir());
  if (loaded_frame == frame_ || !fs::is_regular_file(file, ec)) return nullptr;   // at most one decode per frame; a missing file is asked for again when it arrives
  loaded_frame = frame_;
  return mod_pictures_[e.shown.screenshot_sha256] = load_file_texture(renderer_, file, false);
}

// The screenshots the list names and this computer does not have yet: fetched once per session, one after another, while the page is open.
void App::fetch_mod_pictures() {
  if (mod_pictures_job_.valid()) {
    if (mod_pictures_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const int got = mod_pictures_job_.get();
    trace("mods=pictures " + std::to_string(got));
  }
  if (mod_pictures_asked_ || !online_.catalog.ok || catalog_job_.valid() || !catalog_block().empty() || automation_offline()) return;
  std::vector<remote::Entry> wanted;
  for (const auto &e : online_.catalog.entries)
    if (e.shown.screenshot_size != 0 && std::none_of(wanted.begin(), wanted.end(), [&](const remote::Entry &w) { return w.shown.screenshot_sha256 == e.shown.screenshot_sha256; })) wanted.push_back(e);
  mod_pictures_asked_ = true;
  if (wanted.empty()) return;
  mod_pictures_progress_.cancel.store(false);
  mod_pictures_job_ = std::async(std::launch::async, [wanted = std::move(wanted), dir = catalog_work_dir(), transport = catalog_transport(), progress = &mod_pictures_progress_] {
    int got = 0;
    for (const auto &e : wanted) {
      if (progress->cancel.load()) break;
      if (remote::fetch_screenshot(e, dir, transport, *progress)) ++got;
    }
    return got;
  });
}

void App::draw_mod_picture(ImDrawList *dl, const remote::Entry &e, const ModStanding &standing, ImVec2 a, ImVec2 b) {
  const float round = ctx_.u(6.0F), w = b.x - a.x, h = b.y - a.y;
  dl->AddRectFilled(a, b, rgba(7, 16, 38), round);
  if (SDL_Texture *shot = mod_picture(e)) {
    float tw = 0, th = 0;
    SDL_GetTextureSize(shot, &tw, &th);
    // Fills the frame; what does not fit is cut evenly at both sides.
    const float scale = std::max(w / std::max(tw, 1.0F), h / std::max(th, 1.0F));
    const float cx = (1.0F - w / (tw * scale)) * 0.5F, cy = (1.0F - h / (th * scale)) * 0.5F;
    dl->AddImageRounded(reinterpret_cast<ImTextureID>(shot), a, b, ImVec2(cx, cy), ImVec2(1.0F - cx, 1.0F - cy), IM_COL32_WHITE, round);
    return;
  }
  const LibraryEntry *game = standing.game_id.empty() ? nullptr : catalog_.find_id(standing.game_id);
  dl->AddRectFilledMultiColor(ImVec2(a.x + ctx_.u(2.0F), a.y + ctx_.u(2.0F)), ImVec2(b.x - ctx_.u(2.0F), b.y - ctx_.u(2.0F)), rgba(16, 44, 104), rgba(42, 30, 92), rgba(18, 16, 52), rgba(9, 24, 60));
  if (game != nullptr && !game->cover.empty()) {   // no picture of the mod: the player's own box art says which game it is
    const float ch = h - ctx_.u(16.0F), cw = ch * 479.0F / 680.0F;
    const ImVec2 c((a.x + b.x - cw) * 0.5F, a.y + ctx_.u(8.0F));
    draw_cover(dl, *game, c, ImVec2(c.x + cw, c.y + ch), ctx_.u(3.0F));
    return;
  }
  const float px = std::min(ctx_.u(15.0F), h * 0.16F), small = ctx_.u(11.0F);
  const auto lines = wrap(ctx_.display, px, w - ctx_.u(28.0F), e.game);
  const std::size_t n = std::min<std::size_t>(lines.size(), 3U);
  float y = a.y + (h - static_cast<float>(n) * px * 1.35F - small - ctx_.u(6.0F)) * 0.5F;
  for (std::size_t i = 0; i < n; ++i, y += px * 1.35F) draw_text(dl, ctx_.display, px, rgba(206, 224, 255), ImVec2((a.x + b.x - text_width(ctx_.display, px, lines[i].c_str())) * 0.5F, y), lines[i].c_str());
  const char *console = console_name(e.platform);
  draw_text(dl, ctx_.regular, small, col::dim, ImVec2((a.x + b.x - text_width(ctx_.regular, small, console)) * 0.5F, y + ctx_.u(6.0F)), console);
}

// ---------------------------------------------------------------- actions

void App::run_mod_action(const remote::Entry &e, const ModStanding &standing) {
  if (catalog_downloading(e.package_identity)) catalog_cancel();
  else if (standing.code == "installed") { open_details(standing.game_id); details_tab_ = DetailsTab::mods; }
  else if (standing.code == "requires_update") SDL_OpenURL(news::release_page(news_.latest).c_str());
  else if (!standing.action.empty()) catalog_download(e.package_identity, standing.game_id);
}

bool App::draw_mod_action(const remote::Entry &e, const ModStanding &standing, ImVec2 size, bool secondary) {
  const bool downloading = catalog_downloading(e.package_identity);
  if (!downloading && standing.action.empty()) return false;
  const bool busy = catalog_job_.valid() || download_job_.valid() || !download_handover_.empty();
  const bool local = standing.code == "installed" || standing.code == "requires_update";
  const std::string label = downloading ? "Cancel" : standing.action;
  if (!button(ctx_, "cat_action", label.c_str(), size, standing.primary && !downloading && !secondary ? Style::primary : Style::secondary, downloading || local || (catalog_block().empty() && !busy && !catalog_.read_only()))) return false;
  run_mod_action(e, standing);
  return true;
}

// "Which version is this file?": a game file is read and compared with every image the list names. Nothing is added to the library.
void App::check_mod_file(const std::string &path) {
  if (mod_check_job_.valid()) return;
  mod_check_job_ = std::async(std::launch::async, [file = fs::path(std::u8string(reinterpret_cast<const char8_t *>(path.c_str()))), layout = layout_, dir = catalog_work_dir() / "check"] {
    RomView view = inspect_rom_or_zip(file, layout, dir);
    std::error_code ec;
    fs::remove_all(dir, ec);   // a ROM unpacked from a ZIP only to be read
    return view;
  });
}

void App::poll_mod_check() {
  if (!mod_check_job_.valid() || mod_check_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  const RomView view = mod_check_job_.get();
  if (!view.error.empty()) { show_message("This file could not be read", {view.error}); return; }
  std::vector<std::string> lines;
  std::string name;
  for (const auto &e : online_.catalog.entries) {
    if (e.platform != view.platform_id || e.shown.example || !e.superseded_by.empty()) continue;
    for (const auto &image : e.images)
      if (image.sha256 == view.sha256) { name = e.game + " (" + image_name(image) + ")"; lines.push_back("Works with: " + title_of(e) + (e.shown.choice.empty() ? "" : " " + e.shown.choice)); }
  }
  trace("mods=file_checked matches=" + std::to_string(lines.size()));
  if (lines.empty()) lines.push_back("No official mod is made for this exact file. Other versions of the same game do not match.");
  else lines.insert(lines.begin(), "This is " + name + ".");
  lines.push_back("SHA-256: " + view.sha256);
  show_message(name.empty() ? "No mods for this file" : "Mods for this file", lines);
}

// ---------------------------------------------------------------- the page

void App::draw_catalog(float w, float h) {
  (void)h;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float bh = ctx_.u(32.0F), gap = ctx_.u(8.0F);
  const auto text = [&](ImU32 color, const std::string &value, float px = 12.5F, ImFont *font = nullptr) { paragraph(ctx_, font != nullptr ? font : ctx_.regular, ctx_.u(px), color, w, value); };
  if (!catalog_enabled()) {
    page_header(ctx_, w, "MODS", "");
    text(col::text, "Official mods are turned off.");
    text(col::text2, "You can still drop a .segapatch file on this window.");
    ImGui::Dummy(ImVec2(1, ctx_.u(6.0F)));
    if (button(ctx_, "cat_enable", "Show official mods", ImVec2(ctx_.u(190.0F), bh), Style::primary)) catalog_set_enabled(true);
    ImGui::SameLine(0.0F, gap);
    if (button(ctx_, "cat_back", "Back", ImVec2(ctx_.u(90.0F), bh), Style::ghost)) close_catalog();
    return;
  }
  load_saved_catalog();   // e.g. turned on again after a cancelled transfer finished
  catalog_initial_fetch();
  fetch_mod_pictures();
  if (!mod_open_.empty()) {
    const std::vector<ModCard> cards = mod_cards();
    const auto open = std::find_if(cards.begin(), cards.end(), [&](const ModCard &c) { return std::any_of(c.choices.begin(), c.choices.end(), [&](const remote::Entry *e) { return e->package_identity == mod_open_; }); });
    if (open != cards.end()) { draw_mod_page(*open, w); return; }
    mod_open_.clear();   // a refresh took it away
  }
  page_header(ctx_, w, "MODS", "");
  const LibraryEntry *game = catalog_filter_game();
  if (game != nullptr) {
    if (button(ctx_, "cat_back", "Back", ImVec2(ctx_.u(90.0F), bh), Style::ghost)) { close_catalog(); return; }
    ImGui::SameLine(0.0F, gap);
    if (chip(ctx_, "cat_only", ("Only " + ellipsize(ctx_.regular, ctx_.u(12.0F), ctx_.u(220.0F), game->title())).c_str(), catalog_only_game_, bh)) catalog_only_game_ = !catalog_only_game_;
    ImGui::Dummy(ImVec2(1, ctx_.u(2.0F)));
  }
  const bool busy = catalog_job_.valid() || download_job_.valid() || !download_handover_.empty();
  const std::string block = catalog_block();
  if (game == nullptr || !catalog_only_game_) {
    segmented(ctx_, "mods_tab", {"For your games", "All", "Installed"}, &mods_tab_, w < ctx_.u(520.0F) ? (w - ctx_.u(8.0F)) / 3.0F : ctx_.u(130.0F));
    ImGui::Dummy(ImVec2(1, ctx_.u(2.0F)));
  }
  const float refresh_w = ctx_.u(110.0F);
  input_text(ctx_, "cat_search", catalog_search_, sizeof catalog_search_, std::min(w - refresh_w - gap, ctx_.u(420.0F)), "Search mods or games");
  ImGui::SameLine(0.0F, gap);
  if (catalog_job_.valid()) { if (button(ctx_, "cat_refresh", "Cancel", ImVec2(refresh_w, bh), Style::secondary)) catalog_cancel(); }
  else if (button(ctx_, "cat_refresh", online_.catalog.ok ? "Refresh" : "Try again", ImVec2(refresh_w, bh), online_.catalog.ok ? Style::ghost : Style::primary, block.empty() && !busy)) catalog_refresh();
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  if (!block.empty()) text(col::warn, block);
  if (catalog_job_.valid()) text(col::info, "Looking for mods...");
  else if (!online_.error.empty()) text(col::warn, online_.catalog.ok ? "Offline: showing the list from last time." : "The list of mods could not be loaded. Are you online?");
  if (!online_.error.empty() && !catalog_job_.valid()) learn_more(ctx_, "cat_error", w, online_.error, "What happened");
  if (!online_.catalog.ok) return;

  const std::vector<ModCard> cards = mod_cards();
  const LibraryEntry *only = catalog_only_game_ ? game : nullptr;
  if (cards.empty()) {
    ImGui::Dummy(ImVec2(1, ctx_.u(10.0F)));
    const bool searched = catalog_search_[0] != '\0';
    text(col::text, searched ? "Nothing matches your search." : only != nullptr ? "No official mod for this version of the game yet." : mods_tab_ == 2 ? "You have no official mods installed." : catalog_.entries().empty() ? "Add a game to see its mods here." : "No official mods for your games yet.", 14.0F, ctx_.bold);
    if (!searched && mods_tab_ != 1) {
      ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
      if (button(ctx_, "cat_all", "See all mods", ImVec2(ctx_.u(150.0F), bh), Style::primary)) { mods_tab_ = 1; catalog_only_game_ = false; }
    }
  }
  const float min_w = ctx_.u(250.0F), card_gap = ctx_.u(14.0F);
  const int columns = std::max(1, static_cast<int>((w + card_gap) / (min_w + card_gap)));
  const float cw = std::floor((w - card_gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
  const float pic_h = std::floor(cw * 9.0F / 16.0F), pad = ctx_.u(12.0F), px = ctx_.u(14.0F), small = ctx_.u(12.0F), foot = ctx_.u(30.0F);
  const float ch = pic_h + pad + px * 1.3F + small * 1.4F + ctx_.u(4.0F) + 2.0F * small * 1.35F + ctx_.u(8.0F) + small * 1.5F + ctx_.u(6.0F) + foot + pad;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  for (std::size_t i = 0; i < cards.size(); ++i) {
    const remote::Entry &e = *cards[i].entry;
    const ModStanding s = mod_standing(e);
    const ImVec2 a(origin.x + static_cast<float>(static_cast<int>(i) % columns) * (cw + card_gap), origin.y + static_cast<float>(static_cast<int>(i) / columns) * (ch + card_gap));
    const ImVec2 b(a.x + cw, a.y + ch);
    ImGui::PushID(e.shown.group.empty() ? e.package_identity.c_str() : e.shown.group.c_str());
    ImGui::SetCursorScreenPos(a);
    const bool open = nav_button("##mod_card", ImVec2(cw, ch - foot - pad - ctx_.u(3.0F)));   // everything above the button row opens the mod's page
    const bool hot = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    if (ImGui::IsItemFocused()) focus_id = "mod_card";
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsRectVisible(a, b)) {
      card(ctx_, dl, a, b, false, hot, 0);
      draw_mod_picture(dl, e, s, ImVec2(a.x + 1.0F, a.y + 1.0F), ImVec2(b.x - 1.0F, a.y + pic_h));
      if (s.code == "update_available") badge(ctx_, dl, ImVec2(a.x + ctx_.u(8.0F), a.y + ctx_.u(8.0F)), "UPDATE", col::info, ctx_.u(10.5F));
      else if (mods_new_.count(e.package_identity) != 0 && s.code != "installed") badge(ctx_, dl, ImVec2(a.x + ctx_.u(8.0F), a.y + ctx_.u(8.0F)), "NEW", rgba(190, 160, 255), ctx_.u(10.5F));
      const float x = a.x + pad, inner = cw - 2 * pad;
      float y = a.y + pic_h + pad;
      draw_text(dl, ctx_.bold, px, col::text, ImVec2(x, y), ellipsize(ctx_.bold, px, inner, e.game).c_str());
      y += px * 1.3F;
      draw_text(dl, ctx_.regular, small, col::text2, ImVec2(x, y), ellipsize(ctx_.regular, small, inner, title_of(e) + " · " + console_name(e.platform)).c_str());
      y += small * 1.4F + ctx_.u(4.0F);
      auto lines = wrap(ctx_.regular, small, inner, summary_of(e));
      if (lines.size() > 2U) { std::string rest = lines[1]; for (std::size_t k = 2; k < lines.size(); ++k) rest += " " + lines[k]; lines.resize(2); lines[1] = ellipsize(ctx_.regular, small, inner, rest); }
      for (std::size_t k = 0; k < lines.size(); ++k) draw_text(dl, ctx_.regular, small, col::text, ImVec2(x, y + static_cast<float>(k) * small * 1.35F), lines[k].c_str());
      y += 2.0F * small * 1.35F + ctx_.u(8.0F);
      tone_mark(ctx_, dl, ImVec2(x + ctx_.u(7.0F), y + small * 0.55F), ctx_.u(13.0F), s.tone);
      const auto note = catalog_notes_.find(e.package_identity);
      draw_text(dl, ctx_.regular, small, note != catalog_notes_.end() ? col::err : s.tone, ImVec2(x + ctx_.u(20.0F), y), ellipsize(ctx_.regular, small, inner - ctx_.u(20.0F), note != catalog_notes_.end() ? "Download failed. See details." : s.text).c_str());
      if (catalog_downloading(e.package_identity)) {
        const float by = b.y - pad - foot * 0.5F - ctx_.u(4.0F);
        progress_bar(ctx_, dl, ImVec2(x + ctx_.u(110.0F), by), ImVec2(b.x - pad, by + ctx_.u(8.0F)), download_size_ == 0 ? 0.0F : static_cast<float>(catalog_progress_.received.load()) / static_cast<float>(download_size_), col::info);
      }
    }
    if (focused) focus_ring(ctx_, dl, a, ImVec2(b.x, b.y - foot - pad));
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, b.y - pad - foot));
    if (s.action.empty() && !catalog_downloading(e.package_identity)) { if (button(ctx_, "cat_details", "Details", ImVec2(ctx_.u(100.0F), foot), Style::ghost)) mod_open_ = e.package_identity; }
    else (void)draw_mod_action(e, s, ImVec2(ctx_.u(100.0F), foot));
    ImGui::PopID();
    if (open) { mod_open_ = e.package_identity; ImGui::SetScrollY(0.0F); trace("mods=open " + e.id); }
    if (page_ != Page::catalog) return;   // "Open game"
  }
  const int rows = (static_cast<int>(cards.size()) + columns - 1) / columns;
  ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(rows) * (ch + card_gap)));
  ImGui::Dummy(ImVec2(w, ctx_.u(6.0F)));
  text(col::text2, "Have a mod file or want to know if a game file fits? Drop a .segapatch anywhere to add it, or check your game file.");
  if (button(ctx_, "cat_file", "Add mod file", ImVec2(ctx_.u(140.0F), bh), Style::secondary, true, ctx_.icon("import"))) browse_import();
  ImGui::SameLine(0.0F, gap);
  if (button(ctx_, "cat_check", mod_check_job_.valid() ? "Checking..." : "Check a game file", ImVec2(ctx_.u(170.0F), bh), Style::secondary, !mod_check_job_.valid(), ctx_.icon("search"))) browse_mod_check();
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  (void)toggle(ctx_, "cat_older", "Show replaced versions", &mods_older_, std::min(w, ctx_.u(260.0F)));
  if (online_.catalog.skipped > 0) text(col::dim, std::to_string(online_.catalog.skipped) + (online_.catalog.skipped == 1 ? " mod needs" : " mods need") + " a newer Segarecomp.", 11.5F);
}

void App::draw_mod_page(const ModCard &shown, float w) {
  const remote::Entry &e = *shown.entry;
  const ModStanding s = mod_standing(e);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float bh = ctx_.u(36.0F), gap = ctx_.u(18.0F);
  if (button(ctx_, "mod_back", "Back", ImVec2(ctx_.u(90.0F), ctx_.u(32.0F)), Style::ghost)) { mod_open_.clear(); return; }
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  const bool wide = w > ctx_.u(700.0F);
  const float pic_w = wide ? std::min(w * 0.52F, ctx_.u(560.0F)) : w, pic_h = std::floor(pic_w * 9.0F / 16.0F);
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  draw_mod_picture(dl, e, s, origin, ImVec2(origin.x + pic_w, origin.y + pic_h));
  const float x = wide ? origin.x + pic_w + gap : origin.x, tw = wide ? w - pic_w - gap : w;
  float y = wide ? origin.y : origin.y + pic_h + ctx_.u(12.0F);
  const auto line = [&](ImFont *font, float px, ImU32 color, const std::string &value, float after = 4.0F) {
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    y += paragraph(ctx_, font, ctx_.u(px), color, tw, value) + ctx_.u(after);
  };
  line(ctx_.bold, 20.0F, col::text, e.game, 2.0F);
  line(ctx_.regular, 13.0F, col::text2, title_of(e) + " · " + console_name(e.platform), 10.0F);
  line(ctx_.regular, 14.0F, col::text, summary_of(e), 10.0F);
  if (shown.choices.size() > 1U) {
    std::vector<std::string> names;
    int at = 0;
    for (std::size_t i = 0; i < shown.choices.size(); ++i) { names.push_back(shown.choices[i]->shown.choice); if (shown.choices[i] == &e) at = static_cast<int>(i); }
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (segmented(ctx_, "mod_choice", names, &at, std::min(ctx_.u(90.0F), tw / static_cast<float>(names.size())))) { mod_choice_[e.shown.group] = shown.choices[static_cast<std::size_t>(at)]->package_identity; mod_open_ = shown.choices[static_cast<std::size_t>(at)]->package_identity; }
    y = ImGui::GetCursorScreenPos().y + ctx_.u(8.0F);
  }
  tone_mark(ctx_, dl, ImVec2(x + ctx_.u(8.0F), y + ctx_.u(8.0F)), ctx_.u(15.0F), s.tone);
  ImGui::SetCursorScreenPos(ImVec2(x + ctx_.u(24.0F), y));
  y += paragraph(ctx_, ctx_.bold, ctx_.u(13.0F), s.tone, tw - ctx_.u(24.0F), s.text + (s.note.empty() ? "" : ": " + s.note)) + ctx_.u(8.0F);
  if (const auto note = catalog_notes_.find(e.package_identity); note != catalog_notes_.end()) line(ctx_.regular, 12.5F, col::err, note->second, 8.0F);
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  if (!s.action.empty() || catalog_downloading(e.package_identity)) {
    if (draw_mod_action(e, s, ImVec2(ctx_.u(150.0F), bh)) && page_ != Page::catalog) return;
    if (catalog_downloading(e.package_identity)) {
      const ImVec2 bar(x + ctx_.u(162.0F), y + bh * 0.5F - ctx_.u(4.0F));
      progress_bar(ctx_, dl, bar, ImVec2(x + tw, bar.y + ctx_.u(8.0F)), download_size_ == 0 ? 0.0F : static_cast<float>(catalog_progress_.received.load()) / static_cast<float>(download_size_), col::info);
    }
    y += bh + ctx_.u(8.0F);
  }
  if (e.executable_code) line(ctx_.regular, 11.5F, col::dim, "Contains code that runs on your computer. You approve it before it is added.", 4.0F);
  y = std::max(y, wide ? origin.y + pic_h : y) + ctx_.u(16.0F);

  const auto section = [&](const char *title) { ImGui::SetCursorScreenPos(ImVec2(origin.x, y)); y += paragraph(ctx_, ctx_.display, ctx_.u(12.5F), rgba(120, 205, 255), w, title) + ctx_.u(6.0F); ImGui::SetCursorScreenPos(ImVec2(origin.x, y)); };
  section("THE GAME FILE IT NEEDS");
  for (std::size_t i = 0; i < e.images.size(); ++i) {
    const remote::Image &image = e.images[i];
    ImGui::PushID(static_cast<int>(i));
    const ImVec2 a(origin.x, y);
    const float pad = ctx_.u(12.0F), copy_w = ctx_.u(84.0F), px = ctx_.u(13.0F), small = ctx_.u(11.5F);
    const auto hash = wrap(ctx_.regular, small, w - 2 * pad - copy_w - ctx_.u(10.0F), (e.identity_kind == "disc-image-identity" ? "Disc identity " : "SHA-256 ") + image.sha256.substr(0, 32) + " " + image.sha256.substr(32));
    const float box = pad * 2 + px * 1.5F + static_cast<float>(hash.size()) * small * 1.35F;
    card(ctx_, dl, a, ImVec2(a.x + w, a.y + box), false, false, rgba(8, 19, 46, 240));
    draw_text(dl, ctx_.bold, px, col::text, ImVec2(a.x + pad, a.y + pad), ellipsize(ctx_.bold, px, w - 2 * pad - copy_w - ctx_.u(10.0F), e.game + ": " + image_name(image) + (image.size == 0 ? "" : ", " + size_text(image.size))).c_str());
    for (std::size_t k = 0; k < hash.size(); ++k) draw_text(dl, ctx_.regular, small, col::text2, ImVec2(a.x + pad, a.y + pad + px * 1.5F + static_cast<float>(k) * small * 1.35F), hash[k].c_str());
    ImGui::SetCursorScreenPos(ImVec2(a.x + w - pad - copy_w, a.y + (box - ctx_.u(28.0F)) * 0.5F));
    if (button(ctx_, "mod_copy", "Copy", ImVec2(copy_w, ctx_.u(28.0F)), Style::ghost)) { SDL_SetClipboardText(image.sha256.c_str()); toast("Copied."); }
    y = a.y + box + ctx_.u(8.0F);
    ImGui::PopID();
  }
  if (s.code == "other_version") {
    const LibraryEntry *mine = catalog_.find_id(s.game_id);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
    y += paragraph(ctx_, ctx_.regular, ctx_.u(12.5F), col::warn, w, "Yours is " + (s.mine.empty() ? std::string("another version") : s.mine) + (mine != nullptr ? " (SHA-256 " + remote::local_image(*mine).digest.substr(0, 16) + "...)" : std::string()) + ". A mod changes exact places in one file, so it cannot work with another.") + ctx_.u(6.0F);
  }
  ImGui::SetCursorScreenPos(ImVec2(origin.x, y));
  if (e.identity_kind == "cartridge-image-sha256" && button(ctx_, "cat_check", mod_check_job_.valid() ? "Checking..." : "Check a game file", ImVec2(ctx_.u(170.0F), ctx_.u(30.0F)), Style::secondary, !mod_check_job_.valid(), ctx_.icon("search"))) browse_mod_check();
  ImGui::Dummy(ImVec2(1, ctx_.u(10.0F)));
  y = ImGui::GetCursorScreenPos().y;
  if (!e.limitations.empty()) {
    section("GOOD TO KNOW");
    const std::size_t first = std::min<std::size_t>(e.limitations.size(), 2U);
    for (std::size_t i = 0; i < first; ++i) paragraph(ctx_, ctx_.regular, ctx_.u(12.5F), col::text2, w, "- " + e.limitations[i]);
    std::string rest;
    for (std::size_t i = first; i < e.limitations.size(); ++i) rest += (rest.empty() ? "- " : "\n- ") + e.limitations[i];
    if (!rest.empty()) learn_more(ctx_, "mod_limits", w, rest, "Show all");
    ImGui::Dummy(ImVec2(1, ctx_.u(8.0F)));
    y = ImGui::GetCursorScreenPos().y;
  }
  section("MORE");
  learn_more(ctx_, "mod_what", w, e.supported_scope + "\n" + e.gameplay, "Everything it does");
  std::string names;
  for (const auto &c : e.capabilities) names += (names.empty() ? "" : ", ") + c;
  learn_more(ctx_, "mod_technical", w,
             "Package: " + e.id + " " + e.version + ", " + size_text(e.package_size) + ", released in " + e.release + "\nSHA-256: " + e.package_sha256 + "\nIdentity: " + e.package_identity +
                 "\nLicence: " + e.license + "\nCode: " + (!e.executable_code ? std::string("none") : e.trust == "trusted-luau-source" ? std::string("Luau script, runs with your account's permissions") : "C source, native ABI " + std::to_string(e.native_abi) + ", runs with your account's permissions") +
                 (names.empty() ? "" : "\nUses: " + names) + "\nTested by the publisher: " + e.evidence_tier + "\nSource: " + e.source_repository + " at " + e.source_commit +
                 (e.minimum_product_version.empty() ? "" : "\nNeeds Segarecomp " + e.minimum_product_version + " or newer"),
             "Technical details");
  if (button(ctx_, "mod_web", "Open web page", ImVec2(ctx_.u(150.0F), ctx_.u(30.0F)), Style::ghost)) SDL_OpenURL(("https://marinocg.github.io/segarecomp-patches/catalog/" + e.id + "/" + e.version + "/").c_str());
  ImGui::Dummy(ImVec2(1, ctx_.u(16.0F)));
}

}  // namespace launcher
