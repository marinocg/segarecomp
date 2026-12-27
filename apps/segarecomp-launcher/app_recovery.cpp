// A play that ended on code its build does not contain: the sheet that says so, the broader build it can try next, and the bug report. Nothing restarts by itself.
#include "app.hpp"
#include "app_helpers.hpp"

#include <algorithm>

namespace launcher {

using namespace ui;
using namespace uih;

namespace {
std::filesystem::path from_u8(const std::string &text) { return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
}  // namespace

void App::offer_retry(const LibraryEntry &entry, const RetryOffer &offer, const std::string &stop_class, bool moment) {
  modal_ = Modal{};
  modal_.kind = Modal::Kind::recovery;
  modal_.ids = {entry.id()};
  modal_.title = "The game stopped";
  modal_.target = stop_class;
  modal_.offer = offer;
  modal_.moment = moment;
  modal_.lines = {entry.title() + " reached code that this build does not contain, so it stopped instead of guessing."};
  if (offer.without_map) modal_.lines.push_back("You can try Optimized without the recompilation map, which picks more code, or Compatibility, which compiles everything.");
  else if (offer.compatibility) modal_.lines.push_back("You can try Compatibility, which compiles everything.");
  else modal_.lines.push_back("There is no broader build to try. Please report it so it can be fixed.");
  if (moment) modal_.lines.push_back(offer.compatibility || offer.without_map ? "The new build continues from a moment just before the game stopped." : "A moment just before it stopped was kept.");
  else if (offer.compatibility || offer.without_map) modal_.lines.push_back("No recent moment could be kept, so the game starts from the beginning.");
  trace(std::string("recovery=offered stop=") + stop_class + " without_map=" + (offer.without_map ? "1" : "0") + " compatibility=" + (offer.compatibility ? "1" : "0") + " moment=" + (moment ? "1" : "0"));
}

bool App::scd_uses_map(const LibraryEntry &entry) const {
  const std::string identity = maps::disc_identity(from_u8(entry.sega_cd.cue_path));
  if (identity.empty()) return false;
  const maps::Installed map = maps::find(library_dir_, "sega-cd", identity);
  return map.enabled && !map.path.empty();
}

void App::retry_after_stop(const std::string &choice) {
  if (modal_.kind != Modal::Kind::recovery) return;
  const std::string id = modal_.ids.front();
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || choice == "close") { modal_ = Modal{}; trace("recovery=closed"); return; }
  if (choice == "report") {   // the sheet stays: a report does not decide what to do next
    open_report(bug_report_url(report_facts(*entry), "The game stopped on code that its build does not contain (" + modal_.target + ")."));
    return;
  }
  const bool without_map = choice == "without_map";
  if (!(without_map ? modal_.offer.without_map : choice == "compatibility" && modal_.offer.compatibility)) return;
  if (game_ || build_running() || !build_queue_.empty() || maintenance_active() || scd_import_job_.valid()) { toast("Wait for the running game or build to finish.", true); return; }
  const bool moment = modal_.moment;
  modal_ = Modal{};
  trace("recovery=retry choice=" + choice);
  failures_.erase(id);
  notices_[id] = without_map ? "The game stopped on code the map left out. The recompilation map is now off for this game (Game settings turns it on again)."
                             : "The game stopped on code its build left out. This game is now set to Compatibility.";
  resume_id_ = moment ? id : std::string();
  if (entry->platform_id == "sega-cd") {
    if (without_map) {
      if (!maps::set_enabled(library_dir_, "sega-cd", maps::disc_identity(from_u8(entry->sega_cd.cue_path)), false)) toast("The choice could not be saved.", true);
      scd::select_build_mode(entry->sega_cd, "file_first");
    } else {
      scd::select_build_mode(entry->sega_cd, "compatibility");
    }
    save_catalog();
    scd_retry_id_ = id;
    request_build(id);
    if (!is_building(id) && !is_queued(id)) scd_retry_id_.clear();   // refused: a later build of the player's own must not start the game by itself
    return;
  }
  if (without_map) set_map_enabled(*entry, false);
  else { entry->aot_policy = "compatibility"; entry->aot_model = "v1"; }
  save_catalog();
  restarted_this_play_ = !without_map;
  const RomView view = view_for(*entry);
  restart_pending_ = true;
  if (entry_ready_for(entry_dir(view, layout_), view, layout_)) { restart_pending_ = false; launch(id, restarted_this_play_); }
  else if (!start_build(id, true)) restart_pending_ = false;
}

void App::draw_recovery_sheet(float w, float h) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float pw = std::min(w - ctx_.u(40.0F), ctx_.u(560.0F)), pad = ctx_.u(24.0F), inner = pw - 2 * pad, px = ctx_.u(13.0F), line = px + ctx_.u(5.0F), bh = ctx_.u(36.0F), gap = ctx_.u(8.0F);
  std::vector<std::string> text;
  for (const auto &paragraph_text : modal_.lines) {
    for (const auto &l : wrap(ctx_.regular, px, inner, paragraph_text)) text.push_back(l);
    text.emplace_back();
  }
  const int buttons = 1 + (modal_.offer.without_map ? 1 : 0) + (modal_.offer.compatibility ? 1 : 0);
  const float ph = std::min(h - ctx_.u(16.0F), pad + ctx_.u(30.0F) + static_cast<float>(text.size()) * line + static_cast<float>(buttons) * (bh + gap) + pad);
  const ImVec2 a((w - pw) * 0.5F, std::max(ctx_.u(8.0F), (h - ph) * 0.5F)), b(a.x + pw, a.y + ph);
  dl->AddRectFilled(a, b, rgba(9, 21, 48), ctx_.u(8.0F));
  dl->AddRect(a, b, col::glow, ctx_.u(8.0F), 0, std::max(1.0F, ctx_.u(1.5F)));
  const float x = a.x + pad;
  float y = a.y + pad;
  icon_image(dl, ctx_.icon("warning"), ImVec2(x, y), ctx_.u(20.0F), col::warn);
  draw_text(dl, ctx_.bold, ctx_.u(18.0F), col::text, ImVec2(x + ctx_.u(30.0F), y), modal_.title.c_str());
  y += ctx_.u(30.0F);
  for (const auto &l : text) { draw_text(dl, ctx_.regular, px, col::text2, ImVec2(x, y), l.c_str()); y += line; }
  std::string choice;
  const auto row = [&](const char *button_id, const char *label, const char *value, Style style, const char *icon) {
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    if (button(ctx_, button_id, label, ImVec2(inner, bh), style, true, icon != nullptr ? ctx_.icon(icon) : nullptr)) choice = value;
    y += bh + gap;
  };
  if (modal_.offer.without_map) row("recovery_no_map", "Retry Optimized without the map", "without_map", Style::primary, "reset");
  if (modal_.offer.compatibility) row("recovery_compat", "Retry in Compatibility", "compatibility", modal_.offer.without_map ? Style::secondary : Style::primary, "reset");
  const float half = (inner - gap) * 0.5F;
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  if (button(ctx_, "recovery_report", "Report on GitHub", ImVec2(half, bh), Style::secondary, true, ctx_.icon("heart"))) choice = "report";
  ImGui::SetCursorScreenPos(ImVec2(x + half + gap, y));
  if (button(ctx_, "recovery_close", "Close", ImVec2(half, bh), Style::ghost)) choice = "close";
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) choice = "close";
  ImGui::End();
  if (!choice.empty()) retry_after_stop(choice);   // after End: a retry may raise another sheet
}

} // namespace launcher
