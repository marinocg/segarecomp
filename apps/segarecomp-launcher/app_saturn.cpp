// ADR 0390: the Saturn side of Install. The disc is already identified by its data track and its recompilation map was looked for like any console's (app_catalog.cpp);
// what remains is the player's BIOS image, asked for once (the sheet below: drop the file or choose it) and then remembered for every game that needs the same one.
#include "app.hpp"
#include "app_helpers.hpp"

#include <algorithm>

namespace launcher {

namespace fs = std::filesystem;
using namespace ui;
using namespace uih;

namespace {
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
}  // namespace

bool App::saturn_inputs_ready(const LibraryEntry &entry) {
  const RomView view = view_for(entry);
  if (view.more_discs.size() < view.disc_digests.size()) {
    const std::string all = std::to_string(view.disc_digests.size() + 1), missing = std::to_string(view.more_discs.size() + 2);
    trace("saturn=disc_needed number=" + missing);
    show_message("Add the other discs", {entry.title() + " is on " + all + " discs, and Segarecomp makes one game of them.", "Disc " + missing + " is not in your library yet. Add it like any game, then install this one."});
    return false;
  }
  if (!view.firmware.empty()) return true;
  saturn_ask_firmware(entry.id(), true);
  return false;
}

void App::saturn_add_discs(RomView &view) const {
  for (const auto &digest : view.disc_digests) {
    const auto &all = catalog_.entries();
    const auto one = std::find_if(all.begin(), all.end(), [&](const LibraryEntry &e) { return e.platform_id == "saturn" && e.sha256 == digest; });
    const fs::path path = one == all.end() ? fs::path() : usable_rom_path(*one);
    if (path.empty()) return;
    view.more_discs.push_back(path);
  }
}

void App::saturn_ask_firmware(const std::string &id, bool then_build) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  trace("saturn=firmware_needed");
  request_status_refresh();   // the map that names the BIOS may have arrived a moment ago: the card says "Add BIOS" from now on
  const std::string name = saturn::firmware_name(view_for(*entry).firmware_sha256);
  modal_ = Modal{};
  modal_.kind = Modal::Kind::saturn_bios;
  modal_.title = "One more file: your Saturn BIOS";
  modal_.ids = {id};
  modal_.target = name;
  modal_.then_build = then_build;
}

// The same sheet from the Add game review: the disc is not in the library yet, so no map has named a version; any known Saturn BIOS is remembered.
void App::saturn_ask_review_firmware() {
  modal_ = Modal{};
  modal_.kind = Modal::Kind::saturn_bios;
  modal_.title = "Add your Saturn BIOS";
  modal_.ids = {std::string()};
}

void App::saturn_browse_firmware(const std::string &id) {
  if (use_builtin_picker()) { open_picker("saturn_firmware", id); return; }
  static const SDL_DialogFileFilter filters[] = {{"BIOS images", "bin;rom"}, {"All files", "*"}};
  SDL_ShowOpenFileDialog(dialog_trampoline, new DialogCtx{this, "saturn_firmware", id}, window_, filters, 2, nullptr, false);
}

void App::saturn_firmware_chosen(std::string id, const std::string &path) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr && !id.empty()) return;
  const bool asked = modal_.kind == Modal::Kind::saturn_bios && modal_.ids.front() == id;
  const bool build = asked && modal_.then_build;
  std::string problem;
  if (entry == nullptr) {   // from the review: only a version Segarecomp knows, so a wrong file is not remembered as "the BIOS"
    const std::string digest = saturn::firmware_digest(from_u8(path));
    if (!digest.empty() && saturn::firmware_name(digest).empty()) problem = "This file is not a Saturn BIOS version Segarecomp knows.";
  }
  if (problem.empty()) problem = saturn::Firmwares(library_dir_).remember(from_u8(path), entry != nullptr ? view_for(*entry).firmware_sha256 : std::string());
  trace(std::string("saturn=firmware_") + (problem.empty() ? "accepted" : "refused"));
  if (!problem.empty()) {   // the sheet stays open with the reason: another file can be dropped at once
    if (!asked) saturn_ask_firmware(id, false);
    modal_.lines = {problem};
    return;
  }
  if (asked) modal_ = Modal{};
  saturn_firmware_known_ = -1;
  saturn_view_at_ = 0;
  request_status_refresh();
  toast("Saturn BIOS added. You will not be asked for it again.");
  if (!build) return;
  map_looked_.insert(id);   // it was looked for a moment ago
  (void)start_build(id);
}

void App::draw_saturn_bios_sheet(float w, float h) {
  const LibraryEntry *entry = catalog_.find_id(modal_.ids.front());
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float pw = std::min(w - ctx_.u(40.0F), ctx_.u(560.0F)), pad = ctx_.u(24.0F), inner = pw - 2 * pad, px = ctx_.u(13.0F);
  const std::string game = entry != nullptr ? entry->title() : std::string("A Saturn game");
  const auto intro = wrap(ctx_.regular, px, inner, game + " needs " + (modal_.target.empty() ? std::string("your Saturn BIOS file.") : "the Saturn BIOS, version " + modal_.target + ".") + " You only do this once.");
  const auto problem = modal_.lines.empty() ? std::vector<std::string>{} : wrap(ctx_.bold, px, inner - ctx_.u(26.0F), modal_.lines.front());
  const float line = px + ctx_.u(5.0F), zone_h = ctx_.u(h < ctx_.u(480.0F) ? 116.0F : 168.0F);
  const float ph = pad + ctx_.u(30.0F) + static_cast<float>(intro.size() + problem.size()) * line + (problem.empty() ? 0.0F : ctx_.u(10.0F)) + ctx_.u(12.0F) + zone_h + ctx_.u(14.0F) + ctx_.u(18.0F) + ctx_.u(12.0F) + ctx_.u(36.0F) + pad;
  const ImVec2 a((w - pw) * 0.5F, std::max(ctx_.u(8.0F), (h - ph) * 0.5F)), b(a.x + pw, a.y + ph);
  dl->AddRectFilled(a, b, rgba(9, 21, 48), ctx_.u(8.0F));
  dl->AddRect(a, b, col::glow, ctx_.u(8.0F), 0, std::max(1.0F, ctx_.u(1.5F)));
  const float x = a.x + pad;
  float y = a.y + pad;
  draw_text(dl, ctx_.bold, ctx_.u(18.0F), col::text, ImVec2(x, y), modal_.title.c_str());
  y += ctx_.u(30.0F);
  for (const auto &l : intro) { draw_text(dl, ctx_.regular, px, col::text2, ImVec2(x, y), l.c_str()); y += line; }
  if (!problem.empty()) {
    y += ctx_.u(10.0F);
    icon_image(dl, ctx_.icon("warning"), ImVec2(x, y - ctx_.u(1.0F)), ctx_.u(17.0F), col::warn);
    for (const auto &l : problem) { draw_text(dl, ctx_.bold, px, col::warn, ImVec2(x + ctx_.u(26.0F), y), l.c_str()); y += line; }
  }
  y += ctx_.u(12.0F);
  const ImVec2 za(x, y), zb(x + inner, y + zone_h);
  dl->AddRectFilled(za, zb, dragging_ ? rgba(10, 34, 70) : rgba(8, 18, 42), ctx_.u(8.0F));
  dashed_rect(dl, za, zb, dragging_ ? col::dash_hover : col::dash, std::max(1.0F, std::round(ctx_.u(2.0F))), ctx_.u(10.0F), ctx_.u(7.0F));
  const float mid = (za.x + zb.x) * 0.5F, isz = ctx_.u(48.0F), button_h = ctx_.u(36.0F), hpx = ctx_.u(16.0F);
  const bool icon = zone_h > ctx_.u(140.0F);
  float zy = za.y + (zone_h - (icon ? isz + ctx_.u(6.0F) : 0.0F) - hpx - ctx_.u(12.0F) - button_h) * 0.5F;
  if (SDL_Texture *drop = icon ? ctx_.asset("icon-drop.png") : nullptr) { icon_image(dl, drop, ImVec2(mid - isz * 0.5F, zy), isz); zy += isz + ctx_.u(6.0F); }
  const char *head = dragging_ ? "Let go to use this file" : "Drop the BIOS file here";
  draw_text(dl, ctx_.bold, hpx, col::text, ImVec2(mid - text_width(ctx_.bold, hpx, head) * 0.5F, zy), head);
  zy += hpx + ctx_.u(12.0F);
  const float bw = ctx_.u(170.0F);
  ImGui::SetCursorScreenPos(ImVec2(mid - bw * 0.5F, zy));
  if (button(ctx_, "bios_choose", "Choose file", ImVec2(bw, button_h), Style::primary, true, ctx_.icon("folder"))) saturn_browse_firmware(modal_.ids.front());
  y = zb.y + ctx_.u(14.0F);
  draw_text(dl, ctx_.regular, ctx_.u(11.5F), col::dim, ImVec2(x, y), ellipsize(ctx_.regular, ctx_.u(11.5F), inner, "A 512 KiB file, often .bin. It stays where it is: nothing is copied or uploaded.").c_str());
  y += ctx_.u(30.0F);
  ImGui::SetCursorScreenPos(ImVec2(b.x - pad - ctx_.u(120.0F), y));
  const bool later = button(ctx_, "bios_later", "Later", ImVec2(ctx_.u(120.0F), button_h), Style::secondary);
  if (later || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
    if (!modal_.ids.front().empty() && play_after_build_ == modal_.ids.front()) play_after_build_.clear();
    trace("saturn=firmware_later");
    modal_ = Modal{};
  }
}

} // namespace launcher
