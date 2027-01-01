// The launcher's screens. Every control here does something real: no placeholder buttons, no fabricated status or metrics.

#include "app.hpp"

#include "app_helpers.hpp"
#include "imgui_internal.h"
#include "covers.hpp"
#include "pixel_assets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace fs = std::filesystem;
using namespace ui;

namespace launcher {

using namespace uih;

namespace {
// "Genesis - USA": the platform with the game's region, as shown on library cards and rows.
std::string platform_region(const LibraryEntry &entry) { return std::string(platform_short(entry.platform_id)) + " - " + region_label(entry.platform_id, entry.region); }
} // namespace

// ---------------------------------------------------------------- data views

std::vector<const LibraryEntry *> App::visible_entries() const {
  std::vector<const LibraryEntry *> out;
  const std::string needle = lower(search_);
  for (const auto &e : catalog_.entries()) {
    if (platform_filter_ == 1 && e.platform_id != "genesis") continue;
    if (platform_filter_ == 2 && e.platform_id != "master-system") continue;
    if (platform_filter_ == 3 && e.platform_id != "sega-cd") continue;
    if (platform_filter_ == 4 && e.platform_id != "saturn") continue;
    if (platform_filter_ == 5 && e.platform_id != "32x") continue;
    if (platform_filter_ == 6 && e.platform_id != "dreamcast") continue;
    const StatusInfo &info = status_of(e.id());
    if (status_filter_ == 1 && info.status != GameStatus::ready) continue;
    if (status_filter_ == 2 && info.status == GameStatus::ready) continue;
    if (status_filter_ == 3 && info.status != GameStatus::failed) continue;
    if (status_filter_ == 4 && !info.rom_missing) continue;
    if (!needle.empty() && lower(e.title()).find(needle) == std::string::npos && lower(platform_short(e.platform_id)).find(needle) == std::string::npos) continue;
    out.push_back(&e);
  }
  const auto size_of = [&](const LibraryEntry *e) { const EntryUsage *u = report_valid_ ? report_.find(e->id()) : nullptr; return u != nullptr ? u->total.total() : std::uintmax_t{0}; };
  std::stable_sort(out.begin(), out.end(), [&](const LibraryEntry *a, const LibraryEntry *b) {
    if (settings_.sort == "title") return lower(a->title()) < lower(b->title());
    if (settings_.sort == "last_built") return a->last_built_at > b->last_built_at;
    if (settings_.sort == "added") return a->added_at > b->added_at;
    if (settings_.sort == "size") return size_of(a) > size_of(b);
    if (a->last_played_at != b->last_played_at) return a->last_played_at > b->last_played_at;
    return lower(a->title()) < lower(b->title());
  });
  return out;
}

SDL_Texture *App::cover_texture(const LibraryEntry &entry) {
  if (!entry.cover.empty() && cover_missing_.count(entry.cover) == 0) {
    const auto found = cover_cache_.find(entry.cover);
    if (found != cover_cache_.end()) { if (found->second != nullptr) return found->second; }
    else {
      static int loaded_frame = -1;
      if (loaded_frame != frame_) {  // at most one decode per frame keeps scrolling smooth
        loaded_frame = frame_;
        SDL_Texture *texture = load_file_texture(renderer_, covers_dir_ / entry.cover, false);
        if (texture == nullptr) cover_missing_[entry.cover] = true;
        cover_cache_[entry.cover] = texture;
        if (texture != nullptr) return texture;
      } else {
        return nullptr;  // decoded on a later frame (the caller draws a plain tile meanwhile)
      }
    }
  }
  return nullptr;
}

// ---------------------------------------------------------------- frame

namespace {

// Category label of one plan item for the confirmation dialog.
const char *plan_category(const PlanItem &item) {
  const std::string name = u8s(item.path.filename());
  if (name == "generated.c" || name == "generated" || name == "generated-z80") return "Generated C code";
  if (name == "obj") return "Object files";
  const std::string parent = u8s(item.path.parent_path().filename());
  if (parent == "zig-cache") return "Shared compiler cache";
  return item.directory && parse_dir_name(name).valid ? "Build folders (executable, logs, generated files)" : "Other build files";
}

} // namespace

void App::draw_topbar(float, float, float, float) {}

void App::draw() {
  // The focus labels describe the CURRENT frame only (an item sets them while it holds focus): a control without a label can then never leave a stale one.
  ui::focus_id.clear();
  focus_label_.clear();
  ui::menu_log.clear();
  ui::button_rects.clear();
  states_clipped_ = 0;
  offer_marks_ = 0;
  offer_pill_ = false;
  offer_counts_.clear();
  refresh_health();
  health_notice_text_.clear();
  health_pending_text_.clear();
  int ww = 0, wh = 0;
  SDL_GetWindowSize(window_, &ww, &wh);
  win_w_ = static_cast<float>(ww);
  win_h_ = static_cast<float>(wh);
  {
    const float display_scale = SDL_GetWindowDisplayScale(window_), density = SDL_GetWindowPixelDensity(window_);
    float s = (display_scale > 0.0F && density > 0.0F) ? std::clamp(display_scale / density, 1.0F, 4.0F) : 1.0F;
    if (SDL_getenv("SEGARECOMP_SHOT_SIZE")) s = 1.0F;
    if (const char *forced = SDL_getenv("SEGARECOMP_SHOT_SCALE")) s = std::clamp(static_cast<float>(std::atof(forced)), 0.5F, 4.0F);  // review aid: a HiDPI display scale
    ctx_.S = settings_.compact ? s * 0.88F : s;
  }
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(win_w_, win_h_));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, rgba(0, 0, 0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  draw_background(win_w_, win_h_);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  compact_shell_ = win_w_ < ctx_.u(900.0F);
  const float hero = hero_height(win_w_, win_h_);
  const float m = ctx_.u(sp::s3);
  {
    float wm_h = 0.0F, wm_w = 0.0F;
    if (SDL_Texture *wm = ctx_.asset("wordmark.png")) {
      float tw = 0, th = 0;
      SDL_GetTextureSize(wm, &tw, &th);
      wm_h = std::min(hero * 0.62F, ctx_.u(112.0F));
      wm_w = wm_h * tw / th;
      const float top_y = std::max(ctx_.u(6.0F), hero * 0.5F - wm_h * 0.62F);
      dl->AddImage(reinterpret_cast<ImTextureID>(wm), ImVec2(m + ctx_.u(4.0F), top_y), ImVec2(m + ctx_.u(4.0F) + wm_w, top_y + wm_h));
      const char *tag = "RECOMPILE   *   PRESERVE   *   PLAY";
      const float px = std::clamp(wm_h * 0.115F, ctx_.u(8.0F), ctx_.u(11.5F));
      const float tx = m + ctx_.u(4.0F) + wm_w * 0.07F;
      const float ty = top_y + wm_h * 0.93F;
      if (hero > ctx_.u(104.0F)) {
        float cx = tx;
        for (const char *c = tag; *c != '\0'; ++c) {  // letter-spaced Silkscreen like the concept board
          const char one[2] = {*c, '\0'};
          draw_text(dl, ctx_.display, px, rgba(3, 8, 22, 230), ImVec2(cx + ctx_.u(1.0F), ty + ctx_.u(1.0F)), one);
          draw_text(dl, ctx_.display, px, rgba(214, 228, 255), ImVec2(cx, ty), one);
          cx += text_width(ctx_.display, px, one) + px * 0.28F;
        }
      }
    }
  }
  const float top = hero;
  const ImVec2 pa(m, top), pb(win_w_ - m, win_h_ - m);
  panel(ctx_, dl, pa, pb);
  const float sw = compact_shell_ ? ctx_.u(72.0F) : ctx_.u(188.0F);
  draw_sidebar(pa.x, pa.y, sw, pb.y - pa.y);
  const float cx = pa.x + sw + ctx_.u(6.0F), cw = pb.x - cx - ctx_.u(4.0F), cy = pa.y + ctx_.u(4.0F), ch = pb.y - cy - ctx_.u(4.0F);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, rgba(0, 0, 0, 0));
  const float pad_x = ctx_.u(compact_shell_ ? sp::s3 + 2.0F : sp::s5 + 2.0F), pad_y = ctx_.u(compact_shell_ ? sp::s3 : sp::s4);  // content padding: narrow 12-16, normal 20-24
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
  ImGui::SetCursorScreenPos(ImVec2(cx, cy));
  ui::zone_capture = true;
  ui::zone_first = ui::ZoneEntry{};
  card_entry_ = ui::ZoneEntry{};
  // Settings has its own scrolling body (`##settings_body`) that fills this child; the page itself must not scroll too (a second scroll bar and a header that slid up by the
  // few pixels of overflow whenever the wheel reached the end of the body). Every other page scrolls as a whole.
  const ImGuiWindowFlags content_flags = ImGuiWindowFlags_NoBackground | (page_ == Page::settings ? (ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) : ImGuiWindowFlags_None);
  ImGui::BeginChild("##content", ImVec2(cw, ch), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, content_flags);
  if (SDL_getenv("SEGARECOMP_SHOT_SCROLL") && page_ != Page::settings) ImGui::SetScrollY(ImGui::GetScrollMaxY());  // review aid: lower part of a long page
  if (script_page_scroll_ >= 0.0F) { ImGui::SetScrollY(script_page_scroll_ > 1e8F ? ImGui::GetScrollMaxY() : script_page_scroll_); script_page_scroll_ = -1.0F; }
  const float inner_w = cw - 2.0F * pad_x - ctx_.u(8.0F);
  switch (page_) {
    case Page::library: draw_library(inner_w, ch); break;
    case Page::details: draw_details(inner_w, ch); break;
    case Page::import_page: draw_import(inner_w, ch); break;
    case Page::storage: draw_storage(inner_w, ch); break;
    case Page::settings: draw_settings(inner_w, ch); break;
    case Page::data_location: draw_data_location(inner_w, ch); break;
    case Page::catalog: draw_catalog(inner_w, ch); break;
  }
  ImGui::EndChild();
  ui::zone_capture = false;
  content_entry_ = card_entry_.id != 0 ? card_entry_ : ui::zone_first;
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  draw_gamepad_hints(win_w_, win_h_);
  ImGui::End();
  // A press that closes a sheet (Esc / East) is that sheet's: it must not also take the page back in the same frame.
  const bool sheet_was_open = modal_.kind != Modal::Kind::none || picker_.open;
  draw_modal(win_w_, win_h_);
  draw_file_picker(win_w_, win_h_);
  draw_toasts(win_w_, win_h_);
  if (!sheet_was_open && modal_.kind == Modal::Kind::none && !picker_.open && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
    if (page_ == Page::details) close_details();
    else if (page_ == Page::storage) go(storage_return_);
    else if (page_ == Page::data_location) data_move_back();
    else if (page_ == Page::catalog && !mod_open_.empty()) mod_open_.clear();
    else if (page_ == Page::catalog) close_catalog();
    else if (page_ != Page::library) go(Page::library);
  }
  nav_was_visible_ = ImGui::GetCurrentContext()->NavCursorVisible;
  if (!ImGui::GetIO().WantTextInput && modal_.kind == Modal::Kind::none && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) { if (page_ == Page::details) close_details(); go(Page::library); focus_search_ = true; }
}

// Toasts live in the hero band (the banner above the panel), right of the wordmark: no page control ever sits there, so a notification can never cover a primary
// action or a Cancel button (F7). Newest on top; an older one that no longer fits the band waits, hidden and not aging, until the newer ones expire.
void App::draw_toasts(float w, float h) {
  const Uint64 now = SDL_GetTicks();
  // A toast ages only once it has been on screen: one still waiting for room keeps its full time (nothing is dropped unseen).
  toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [&](const Toast &t) { return t.shown_at != 0 && now > t.shown_at + t.duration; }), toasts_.end());
  toast_shown_ = 0;
  toast_overlap_ = 0;
  if (toasts_.empty()) return;
  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const float band = hero_height(w, h) - ctx_.u(6.0F), right = w - ctx_.u(sp::s3 + 4.0F);
  const float px = ctx_.u(12.0F), line_h = px + ctx_.u(3.0F);
  float y = ctx_.u(6.0F);
  for (auto it = toasts_.rbegin(); it != toasts_.rend(); ++it) {
    auto lines = wrap(ctx_.regular, px, std::min(w * 0.60F, ctx_.u(440.0F)) - ctx_.u(50.0F), it->text);
    if (lines.size() > 2) { lines.resize(2); lines.back() = ellipsize(ctx_.regular, px, std::min(w * 0.60F, ctx_.u(440.0F)) - ctx_.u(50.0F), lines.back() + " ..."); }
    float tw = 0;
    for (const auto &l : lines) tw = std::max(tw, text_width(ctx_.regular, px, l.c_str()));
    const float bw = tw + ctx_.u(50.0F), bh = static_cast<float>(lines.size()) * line_h + ctx_.u(14.0F);
    if (y + bh > band && it != toasts_.rbegin()) break;   // the newest always shows; older ones wait
    const ImVec2 a(right - bw, y);
    ++toast_shown_;
    if (it->shown_at == 0) { it->shown_at = now; trace("toast_visible=" + it->text); }
    for (const ImRect &r : ui::button_rects) if (r.Min.x < a.x + bw && r.Max.x > a.x && r.Min.y < a.y + bh && r.Max.y > a.y) ++toast_overlap_;
    dl->AddRectFilled(a, ImVec2(a.x + bw, a.y + bh), col::panel_dark, ctx_.u(6.0F));
    dl->AddRect(a, ImVec2(a.x + bw, a.y + bh), it->error ? col::err : col::glow, ctx_.u(6.0F), 0, std::max(1.0F, ctx_.u(1.4F)));
    icon_image(dl, ctx_.icon(tone_icon(it->error ? col::err : col::info)), ImVec2(a.x + ctx_.u(12.0F), a.y + (bh - ctx_.u(16.0F)) * 0.5F), ctx_.u(16.0F), it->error ? col::err : col::info);
    float ly = a.y + ctx_.u(7.0F);
    for (const auto &l : lines) { draw_text(dl, ctx_.regular, px, col::text, ImVec2(a.x + ctx_.u(36.0F), ly), l.c_str()); ly += line_h; }
    y = a.y + bh + ctx_.u(4.0F);
  }
}

// ---------------------------------------------------------------- sidebar

void App::draw_sidebar(float x, float y, float w, float h) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const bool wide = !compact_shell_;
  const float pad = ctx_.u(sp::s2 + 2.0F);
  float cy = y + pad + ctx_.u(2.0F);
  // Three destinations (Library, Mods, Settings) plus one primary action: Add game opens the Import page. Game Details is contextual (a card, a row action or a
  // context menu opens it) and never a sidebar entry; Storage is reached from Settings, so while either is open Settings stays highlighted, and while
  // Details is open the area it was opened from stays highlighted. The Page enum is the route seam for any later destination.
  struct Nav { Page page; const char *label; const char *icon; bool primary; };
  constexpr int kNav = 4;
  const Nav items[kNav] = {{Page::library, "Library", "library", false}, {Page::catalog, "Mods", "mods", false}, {Page::settings, "Settings", "settings", false}, {Page::import_page, "Add game", "import", true}};
  const Page origin = page_ == Page::details ? (previous_page_ == Page::details ? Page::library : previous_page_) : page_;
  const Page highlighted = origin == Page::storage || origin == Page::data_location ? Page::settings : origin;
  ImGuiID nav_ids[kNav]{};
  ImRect nav_rects[kNav];
  int nav_target = -1;
  nav_items_.clear();
  for (int index = 0; index < kNav; ++index) {
    const auto &item = items[index];
    nav_items_ += (index == 0 ? "" : ",") + std::string(item.label);
    const bool active = highlighted == item.page;
    if (item.primary) cy += ctx_.u(sp::s3);  // the primary action stands apart from the two destinations
    ImGui::SetCursorScreenPos(ImVec2(x + pad, cy));
    const ImVec2 size(w - 2 * pad, ctx_.u(46.0F));  // contiguous hit boxes: Down/Up stay inside the sidebar instead of jumping to the content beside it
    ImGui::PushID(item.label);
    const bool pressed = ui::nav_button("##nav", size);
    const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    nav_ids[index] = ImGui::GetItemID();
    nav_rects[index] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    // The footer and content children are spatial neighbours, not navigation siblings.
    // Keep vertical navigation in this fixed menu independent of hero/window height.
    if (focused) {
      int step = 0;
      if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown)) step = 1;
      if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp)) step = -1;
      if (step > 0 && index == kNav - 1 && !messages_.empty()) messages_focus_ = true;   // the Messages button is the last stop of the sidebar
      if (step != 0) nav_target = std::clamp(index + step, 0, kNav - 1);
    }
    if (active && nav_reset_) ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());  // keyboard/gamepad focus starts on the current page's entry
    if (focused) focus_label_ = item.label;
    ImGui::PopID();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImVec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMin().y + ctx_.u(38.0F));
    const bool current = page_ == item.page;  // on Details the origin area is marked, but not as the open page
    const float r = ctx_.u(rad::control);
    // The filled blue belongs to the primary action alone; the open destination is a raised navy tile with a bright edge and an accent bar.
    ImU32 fill = current ? rgba(24, 60, 128) : (active ? rgba(20, 52, 112) : (hovered ? col::panel_hover : rgba(10, 24, 56)));
    ImU32 edge = current ? col::btn_top : (active ? rgba(64, 140, 230) : rgba(34, 70, 140));
    if (item.primary) { fill = current || hovered ? col::btn_hover : col::btn; edge = current ? col::focus : col::btn_top; }  // the one filled primary: always blue
    dl->AddRectFilled(a, b, fill, r);
    dl->AddRect(a, b, edge, r, 0, std::max(1.0F, ctx_.u(1.2F)));
    if (item.primary) dl->AddLine(ImVec2(a.x + ctx_.u(5.0F), a.y + ctx_.u(1.5F)), ImVec2(b.x - ctx_.u(5.0F), a.y + ctx_.u(1.5F)), rgba(170, 225, 255, 130), 1.0F);
    if (current && !item.primary) dl->AddRectFilled(ImVec2(a.x, a.y + ctx_.u(6.0F)), ImVec2(a.x + ctx_.u(3.0F), b.y - ctx_.u(6.0F)), col::btn_top, ctx_.u(1.5F));
    const float isz = ctx_.u(16.0F);
    const ImU32 label_col = current || item.primary ? col::btn_text : col::text;
    if (wide) {
      icon_image(dl, ctx_.icon(item.icon), ImVec2(a.x + ctx_.u(12.0F), (a.y + b.y) * 0.5F - isz * 0.5F), isz);
      draw_text(dl, ctx_.bold, ctx_.u(type::body), label_col, ImVec2(a.x + ctx_.u(40.0F), (a.y + b.y) * 0.5F - ctx_.u(type::body) * 0.55F), item.label);
    } else {  // compact: the icon over a short label, so no entry depends on a tooltip alone
      const float lpx = ctx_.u(10.5F);
      icon_image(dl, ctx_.icon(item.icon), ImVec2((a.x + b.x) * 0.5F - isz * 0.5F, a.y + ctx_.u(sp::s1)), isz);
      const std::string shown = ellipsize(ctx_.bold, lpx, b.x - a.x - ctx_.u(sp::s1), item.label);
      draw_text(dl, ctx_.bold, lpx, label_col, ImVec2((a.x + b.x) * 0.5F - text_width(ctx_.bold, lpx, shown.c_str()) * 0.5F, b.y - lpx - ctx_.u(sp::s1)), shown.c_str());
      if (hovered) tooltip(ctx_, item.label);
    }
    if (focused) focus_ring(ctx_, dl, a, b);
    if (const int news = item.page == Page::catalog && page_ != Page::catalog ? mod_news_count() : 0; news > 0) {   // new mods for the player's own games
      const std::string count = news > 9 ? "9+" : std::to_string(news);
      const float r2 = ctx_.u(8.5F), npx = ctx_.u(10.5F);
      const ImVec2 c(b.x - r2 - ctx_.u(wide ? 8.0F : 2.0F), wide ? (a.y + b.y) * 0.5F : a.y + r2 + ctx_.u(1.0F));
      dl->AddCircleFilled(c, r2, rgba(190, 160, 255));
      draw_text(dl, ctx_.bold, npx, rgba(20, 12, 44), ImVec2(c.x - text_width(ctx_.bold, npx, count.c_str()) * 0.5F, c.y - npx * 0.58F), count.c_str());
    }
    if (pressed) { if (item.page == Page::catalog) open_catalog({}); else go(item.page); }
    cy += ctx_.u(46.0F);
  }
  if (nav_target >= 0) {
    ImGui::NavMoveRequestCancel();
    ImGui::SetFocusID(nav_ids[nav_target], ImGui::GetCurrentWindow());
    ImGuiContext &g = *ImGui::GetCurrentContext();
    g.NavCursorVisible = true;
    g.NavHighlightItemUnderNav = true;
    ImRect relative = nav_rects[nav_target];
    relative.Translate(ImVec2(-ImGui::GetWindowPos().x, -ImGui::GetWindowPos().y));
    ImGui::GetCurrentWindow()->NavRectRel[ImGuiNavLayer_Main] = relative;
  }
  nav_reset_ = false;
  // ---- D-pad hops between the sidebar and the page (SEG-069-T004) ----
  {
    ImGuiContext &g = *ImGui::GetCurrentContext();
    const auto focus_item = [&](ImGuiID id, ImGuiWindow *window, ImRect screen_rect) {
      ImGui::NavMoveRequestCancel();
      ImGui::SetFocusID(id, window);
      g.NavCursorVisible = true;
      g.NavHighlightItemUnderNav = true;
      ImRect relative = screen_rect;
      relative.Translate(ImVec2(-window->Pos.x, -window->Pos.y));
      window->NavRectRel[ImGuiNavLayer_Main] = relative;
    };
    bool in_sidebar = false;
    int highlighted_index = 0;
    for (int i = 0; i < kNav; ++i) {
      if (g.NavId == nav_ids[i]) in_sidebar = true;
      if (items[i].page == highlighted) highlighted_index = i;
    }
    const bool on_messages = messages_entry_.id != 0 && g.NavId == messages_entry_.id;
    in_sidebar = in_sidebar || on_messages;
    messages_reachable_ = in_sidebar;
    const bool free_to_hop = modal_.kind == Modal::Kind::none && !picker_.open && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && g.NavId != 0 && nav_target < 0;
    const bool right = ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight);
    const bool left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft);
    const bool down = ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown);
    const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp);
    const bool back = ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    bool on_tab = false;
    int tab_index = 0;
    if (page_ == Page::settings)
      for (int i = 0; i < 4; ++i) if (settings_tab_entry_[i].id != 0 && g.NavId == settings_tab_entry_[i].id) { on_tab = true; tab_index = i; if (!settings_narrow_) break; }
    const bool in_settings_body = page_ == Page::settings && settings_body_window_ != nullptr && g.NavWindow == settings_body_window_;
    const bool on_storage = page_ == Page::storage && free_to_hop && !in_sidebar;
    if (on_storage && down && g.NavId == storage_header_.id && storage_first_row_.id != 0) {
      focus_item(storage_first_row_.id, storage_first_row_.window, storage_first_row_.rect);
    } else if (on_storage && up && g.NavId == storage_first_row_.id && storage_header_.id != 0) {
      focus_item(storage_header_.id, storage_header_.window, storage_header_.rect);
    } else if (on_storage && down && g.NavId == storage_last_row_.id && storage_after_.id != 0) {
      focus_item(storage_after_.id, storage_after_.window, storage_after_.rect);
    } else if (on_storage && up && g.NavId == storage_after_.id && storage_last_row_.id != 0) {
      focus_item(storage_last_row_.id, storage_last_row_.window, storage_last_row_.rect);
    } else if (free_to_hop && on_messages && up) {
      focus_item(nav_ids[kNav - 1], ImGui::GetCurrentWindow(), nav_rects[kNav - 1]);
      messages_focus_ = false;
    } else if (free_to_hop && in_sidebar && right && content_entry_.id != 0) {
      focus_item(content_entry_.id, content_entry_.window, content_entry_.rect);
      left_pending_ = false;
    } else if (free_to_hop && on_tab && !settings_narrow_ && ((down && tab_index < 3) || (up && tab_index > 0))) {
      // Down and Up go through the group list (Down leaves it only from the last one): ImGui would prefer a control of the body that happens to start a pixel nearer than the next group.
      const ui::ZoneEntry &next = settings_tab_entry_[tab_index + (down ? 1 : -1)];
      focus_item(next.id, next.window, next.rect);
      left_pending_ = false;
    } else if (free_to_hop && on_tab && (settings_narrow_ ? down : right) && settings_body_entry_.id != 0) {
      focus_item(settings_body_entry_.id, settings_body_entry_.window, settings_body_entry_.rect);
      left_pending_ = false;
    } else if (free_to_hop && in_settings_body) {
      const bool stuck_left = left_pending_ && g.NavId == left_pending_id_;
      const ui::ZoneEntry &tab = settings_tab_entry_[std::clamp(settings_tab_, 0, 3)];
      bool hopped = false;
      // Up from the body's first row (a row can hold several controls: Grid / List): the drop-down. ImGui alone would leave the page for the sidebar.
      const ImRect now = g.NavWindow != nullptr ? ImGui::WindowRectRelToAbs(g.NavWindow, g.NavWindow->NavRectRel[g.NavLayer]) : ImRect();
      const bool first_row = g.NavId == settings_body_entry_.id || (settings_body_entry_.id != 0 && g.NavWindow == settings_body_window_ && std::abs(now.Min.y - settings_body_entry_.rect.Min.y) < ctx_.u(6.0F));
      if (settings_narrow_ && up && first_row && tab.id != 0) { focus_item(tab.id, tab.window, tab.rect); hopped = true; }
      else if (stuck_left && tab.id != 0) { focus_item(tab.id, tab.window, tab.rect); hopped = true; }
      left_pending_ = !hopped && (settings_narrow_ ? up : left);
      left_pending_id_ = g.NavId;
    } else if (free_to_hop && !in_sidebar) {
      // Left in the page that moves nothing (the focus is unchanged one frame later) leaves it for the sidebar; East on the library page does the same.
      const bool stuck_left = left_pending_ && g.NavId == left_pending_id_;
      const bool hopped = stuck_left || (back && page_ == Page::library);
      if (hopped) focus_item(nav_ids[highlighted_index], ImGui::GetCurrentWindow(), nav_rects[highlighted_index]);
      left_pending_ = left && !hopped;
      left_pending_id_ = g.NavId;
    } else {
      left_pending_ = false;
    }
  }
  const float px = ctx_.u(12.0F);
  float by = y + h - pad;
  if (!wide) draw_messages(x + (w - ctx_.u(28.0F)) * 0.5F, by - ctx_.u(30.0F), ctx_.u(28.0F));
  if (wide) {
    std::error_code ec;
    const auto space = fs::space(fs::exists(cache_dir_, ec) ? cache_dir_ : cache_dir_.parent_path(), ec);
    by -= ctx_.u(34.0F);
    {
      // Build activity (running + queued) sits directly above the free-space bar; builds never lock the rest of the UI.
      const int running = build_running() ? 1 : 0, queued = static_cast<int>(build_queue_.size());
      // One short line per fact so nothing is truncated: what is running, then how many wait.
      std::vector<std::string> lines;
      if (running > 0) lines.push_back("Installing 1 game");
      if (queued > 0) lines.push_back(std::to_string(queued) + " waiting");
      const float bpx = ctx_.u(11.5F), lh = bpx + ctx_.u(4.0F);
      float ty = by - ctx_.u(10.0F) - lh * static_cast<float>(lines.size());
      for (const auto &line : lines) {
        const bool active = running + queued > 0;
        if (running > 0 && &line == &lines.front()) spinner(ctx_, dl, ImVec2(x + pad + ctx_.u(5.0F), ty + bpx * 0.55F), ctx_.u(5.0F), col::warn);
        draw_text(dl, ctx_.regular, bpx, active ? col::warn : col::dim, ImVec2(x + pad + (running > 0 && &line == &lines.front() ? ctx_.u(16.0F) : 0.0F), ty), ellipsize(ctx_.regular, bpx, w - 2 * pad - ctx_.u(16.0F), line).c_str());
        ty += lh;
      }
    }
    if (!ec && space.capacity > 0) {
      const bool low = space.available < (2ULL << 30U);
      const std::string free_text = format_bytes(space.available) + " free" + (low ? " - low" : "");
      draw_text(dl, ctx_.regular, px, low ? col::err : col::text2, ImVec2(x + pad, by), free_text.c_str());
      const double used = 1.0 - static_cast<double>(space.available) / static_cast<double>(space.capacity);
      progress_bar(ctx_, dl, ImVec2(x + pad, by + px + ctx_.u(6.0F)), ImVec2(x + pad + (w - 2 * pad - ctx_.u(34.0F)), by + px + ctx_.u(12.0F)), static_cast<float>(used), low ? col::err : col::btn_top);
    }
    draw_messages(x + w - pad - ctx_.u(28.0F), by - ctx_.u(36.0F), ctx_.u(28.0F));
    ImGui::SetCursorScreenPos(ImVec2(x + w - pad - ctx_.u(28.0F), by - ctx_.u(2.0F)));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // pointer shortcut; Settings > Storage has the same action for a controller
    if (icon_button(ctx_, "open_cache", ctx_.icon("folder"), ctx_.u(28.0F), false, true, "Open the cache folder")) SDL_OpenURL(("file://" + u8s(cache_dir_)).c_str());
    ImGui::PopItemFlag();
    if (ImGui::IsItemFocused()) focus_label_ = "Cache folder";
    char version[64];
    std::snprintf(version, sizeof version, "v%s", SEGARECOMP_LAUNCHER_VERSION);
    draw_text(dl, ctx_.regular, ctx_.u(10.5F), col::dim, ImVec2(x + pad, by + ctx_.u(32.0F)), version);
  }
}

// ---------------------------------------------------------------- library

void App::draw_drop_zone(float w, float h, bool compact_box) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float bw = w;
  // The box is as tall as its content needs (icon, headline, file types, the Browse and Sega CD buttons) and never shorter: a fixed height let the Sega CD button
  // spill over the dashed edge in a short window. With a review above it, or the Sega CD form below it, only the content height is used.
  const bool slim = !review_.empty() || win_h_ < ctx_.u(600.0F);
  const bool with_icon = !slim;
  const float isz = ctx_.u(compact_box ? 52.0F : 64.0F), hpx = ctx_.u(compact_box ? 18.0F : 21.0F), npx = ctx_.u(12.0F);
  const float content_h = (with_icon ? isz + ctx_.u(10.0F) : 0.0F) + hpx + ctx_.u(8.0F) + npx + ctx_.u(14.0F) + ctx_.u(36.0F);
  const float bh = compact_box ? std::max(content_h + ctx_.u(34.0F), ctx_.u(slim ? 0.0F : 300.0F)) : std::max(ctx_.u(260.0F), h - ctx_.u(110.0F));
  const ImVec2 a(origin.x, origin.y), b(a.x + bw, a.y + bh);
  const bool hover = ImGui::IsMouseHoveringRect(a, b, false);
  const bool active = dragging_;
  dl->AddRectFilled(a, b, active ? rgba(10, 34, 70) : (hover ? col::panel_hover : rgba(8, 18, 42)), ctx_.u(8.0F));
  dashed_rect(dl, ImVec2(a.x + ctx_.u(6.0F), a.y + ctx_.u(6.0F)), ImVec2(b.x - ctx_.u(6.0F), b.y - ctx_.u(6.0F)), active ? col::dash_hover : col::dash, std::max(1.0F, std::round(ctx_.u(2.0F))), ctx_.u(10.0F), ctx_.u(7.0F));
  const float cx = (a.x + b.x) * 0.5F;
  float cy = a.y + (bh - content_h) * 0.5F;
  if (SDL_Texture *drop = with_icon ? ctx_.asset("icon-drop.png") : nullptr) { icon_image(dl, drop, ImVec2(cx - isz * 0.5F, cy), isz, active ? rgba(150, 235, 255) : IM_COL32_WHITE); }
  if (with_icon) cy += isz + ctx_.u(10.0F);
  const char *headline = active ? "Let go to add these files" : (review_.empty() ? "Drop your games here" : "Drop more games here");
  draw_text(dl, ctx_.bold, hpx, col::text, ImVec2(cx - text_width(ctx_.bold, hpx, headline) * 0.5F, cy), headline);
  cy += hpx + ctx_.u(8.0F);
  const std::string types = "Genesis / Mega Drive, Master System, 32X, Sega CD, Saturn and Dreamcast. Mods (.segapatch) too.";
  draw_text(dl, ctx_.regular, npx, col::text2, ImVec2(cx - text_width(ctx_.regular, npx, types.c_str()) * 0.5F, cy), types.c_str());
  cy += npx + ctx_.u(14.0F);
  const bool folders = !use_builtin_picker();   // the built-in (controller) chooser picks files only
  const float bw1 = ctx_.u(160.0F), bw2 = ctx_.u(140.0F), bw3 = ctx_.u(150.0F), gap = ctx_.u(8.0F);
  ImGui::SetCursorScreenPos(ImVec2(cx - (bw1 + (folders ? bw2 + gap : 0.0F) + bw3 + gap) * 0.5F, cy));
  if (button(ctx_, "dz_browse", "Choose files...", ImVec2(bw1, ctx_.u(36.0F)), Style::primary, !import_job_.valid(), ctx_.icon("folder"))) browse_import();
  if (folders) {
    ImGui::SameLine(0.0F, gap);
    if (button(ctx_, "dz_folder", "Add folder...", ImVec2(bw2, ctx_.u(36.0F)), Style::secondary, !import_job_.valid())) browse_folder();
  }
  ImGui::SameLine(0.0F, gap);
  if (button(ctx_, "dz_works", "What works?", ImVec2(bw3, ctx_.u(36.0F)), Style::ghost)) show_working_games();
  ImGui::SetCursorScreenPos(ImVec2(origin.x, b.y + ctx_.u(8.0F)));
  ImGui::Dummy(ImVec2(w, ctx_.u(2.0F)));
}

namespace {

// One short line of recent activity for a card or row: what the user did last with this game.
std::string activity_line(const LibraryEntry &entry, long long now) {
  if (entry.last_played_at > 0) return "Played " + fmt_relative(entry.last_played_at, now) + (entry.play_seconds >= 60 ? ", " + play_time_text(entry.play_seconds) : std::string());
  if (entry.last_built_at > 0) return "Installed " + fmt_relative(entry.last_built_at, now);
  if (entry.added_at > 0) return "Added " + fmt_relative(entry.added_at, now);
  return "Never played";
}

} // namespace

// Shared by cards and rows: focus bookkeeping, the restored focus after Details closes, and the context menu request.
static void card_focus_bookkeeping(const std::string &id, std::string &return_focus_id, std::string &focus_request) {
  if (return_focus_id == id || focus_request == id) {
    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
    ImGuiContext &g = *ImGui::GetCurrentContext();
    g.NavCursorVisible = true;
    g.NavHighlightItemUnderNav = true;
    ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
    return_focus_id.clear();
    focus_request.clear();
  }
}

// The one main action of a game, drawn on its card or row. Pointer shortcut (not a D-pad stop, like the favorite star was): a controller reaches the same actions
// through the card's menu (North) and the details page.
void App::draw_main_action(const LibraryEntry &entry, const StatusInfo &info, ImVec2 pos, ImVec2 size) {
  const std::string label = main_action_label(entry, info);
  const bool play_action = label == "Play";
  const bool enabled = label != "Stopping..." && (!play_action || can_play(info));
  ImGui::SetCursorScreenPos(pos);
  ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
  const bool pressed = button(ctx_, "main", label.c_str(), size, play_action ? Style::primary : Style::secondary, enabled);
  ImGui::PopItemFlag();
  if (play_action) play_rects_[entry.id()] = ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y));
  if (pressed && !select_mode_) run_main_action(entry.id());
}

namespace {
// The press that activated the focused control came from the keyboard (Return / Space), not from the pointer or the controller.
bool keyboard_activated() { return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false); }
} // namespace

void App::draw_card(const LibraryEntry &entry, float x, float y, float w, float h) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const StatusInfo &info = status_of(entry.id());
  const bool selected = select_mode_ && selected_.count(entry.id()) != 0;
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::PushID(entry.id().c_str());
  ImGui::SetNextItemAllowOverlap();
  const bool pressed = ui::nav_button("##card", ImVec2(w, h));
  if (card_entry_.id == 0) card_entry_ = ui::ZoneEntry{ImGui::GetItemID(), ImGui::GetCurrentWindow(), ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())};
  card_focus_bookkeeping(entry.id(), return_focus_id_, focus_card_request_);
  const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
  if (ImGui::IsItemFocused()) focus_label_ = "card:" + entry.title();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { context_id_ = entry.id(); open_context_ = true; context_anchor_ = ImGui::GetMousePos(); }
  else if (ImGui::IsItemFocused() && (ImGui::IsKeyPressed(ImGuiKey_Menu, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) || std::exchange(menu_on_focus_, false))) { context_id_ = entry.id(); open_context_ = true; context_anchor_ = ImVec2(ImGui::GetItemRectMin().x + ctx_.u(24.0F), ImGui::GetItemRectMin().y + ctx_.u(24.0F)); }
  const ImVec2 a(x, y), b(x + w, y + h);
  // The card's own item loses hover to the Play / favorite buttons drawn over it, so their visibility follows the pointer being inside the
  // card's rectangle: keying it on the card item's hover made them flicker away under the pointer and the click fell through to Details.
  const bool pointer_over = ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
  card_rects_[entry.id()] = ImRect(a, b);
  card(ctx_, dl, a, b, selected || focused, hovered || pointer_over);
  const long long now = std::time(nullptr);
  if (win_h_ < ctx_.u(600.0F)) {
    // Short windows retain a real grid, but use compact horizontal cards so title,
    // platform and build status are visible without first scrolling past box art.
    const float pad = ctx_.u(8.0F), art_w = ctx_.u(52.0F);
    draw_cover(dl, entry, ImVec2(x + pad, y + pad), ImVec2(x + pad + art_w, y + h - pad), ctx_.u(3.0F));
    const float tx = x + art_w + pad * 2, available = w - art_w - pad * 3;
    // Rows top to bottom: name, platform, the ONE state at the full card width (it is the important text and is never shortened for the button), then a bottom row that carries the
    // action on the right and the secondary "last played / built" text on the left (the first thing to give way when the card is narrow).
    const float btn_w = ctx_.u(104.0F), btn_h = ctx_.u(26.0F), btn_y = y + h - ctx_.u(6.0F) - btn_h;
    draw_text(dl, ctx_.bold, ctx_.u(13.5F), col::text, ImVec2(tx, y + ctx_.u(6.0F)), ellipsize(ctx_.bold, ctx_.u(13.5F), available - (entry.favorite ? ctx_.u(18.0F) : 0.0F), entry.title()).c_str());
    if (entry.favorite) icon_image(dl, ctx_.icon("star"), ImVec2(b.x - pad - ctx_.u(14.0F), y + ctx_.u(6.0F)), ctx_.u(14.0F), col::warn);
    float platform_w = available;
    if (const std::size_t offers = catalog_offer_count(entry); offers != 0U && !select_mode_) {   // SEG-153-T059: the quiet official-mod mark, right of the platform
      const float tag_px = ctx_.u(10.0F), tag_w = offer_tag_width(offers, tag_px);
      if (available - tag_w > ctx_.u(60.0F)) { draw_offer_tag(dl, ImVec2(b.x - pad - tag_w, y + ctx_.u(22.0F)), offers, tag_px, false); platform_w = available - tag_w - ctx_.u(6.0F); }
    }
    draw_text(dl, ctx_.regular, ctx_.u(11.5F), col::info, ImVec2(tx, y + ctx_.u(24.0F)), ellipsize(ctx_.regular, ctx_.u(11.5F), platform_w, platform_region(entry)).c_str());
    const Badge short_badge = badge_for(entry, info);
    const float state_y = y + ctx_.u(40.0F);
    if (short_badge.spinner) spinner(ctx_, dl, ImVec2(tx + ctx_.u(5.0F), state_y + ctx_.u(7.0F)), ctx_.u(4.5F), short_badge.color);
    else tone_mark(ctx_, dl, ImVec2(tx + ctx_.u(5.0F), state_y + ctx_.u(7.0F)), ctx_.u(11.0F), short_badge.color);
    const std::string shown_state = ellipsize(ctx_.bold, ctx_.u(12.0F), available - ctx_.u(13.0F), short_badge.label);
    if (shown_state != short_badge.label) ++states_clipped_;   // test seam: an important status text was cut
    draw_text(dl, ctx_.bold, ctx_.u(12.0F), short_badge.color, ImVec2(tx + ctx_.u(13.0F), state_y), shown_state.c_str());
    if (!select_mode_) {
      draw_main_action(entry, info, ImVec2(b.x - pad - btn_w, btn_y), ImVec2(btn_w, btn_h));
      if (!info.rom_missing)   // "Game file missing" is already the state: the line would only repeat it
        draw_text(dl, ctx_.regular, ctx_.u(11.0F), col::dim, ImVec2(tx, btn_y + (btn_h - ctx_.u(11.0F)) * 0.5F), ellipsize(ctx_.regular, ctx_.u(11.0F), std::max(0.0F, available - btn_w - ctx_.u(8.0F)), activity_line(entry, now)).c_str());
    } else if (!info.rom_missing) {
      draw_text(dl, ctx_.regular, ctx_.u(11.0F), col::dim, ImVec2(tx, y + ctx_.u(62.0F)), ellipsize(ctx_.regular, ctx_.u(11.0F), available, activity_line(entry, now)).c_str());
    }
    if (focused) focus_ring(ctx_, dl, a, b);
    ImGui::PopID();
    if (pressed) {
      if (select_mode_) { if (selected) selected_.erase(entry.id()); else selected_.insert(entry.id()); }
      else { open_by_keyboard_ = keyboard_activated(); open_details(entry.id()); }
    }
    return;
  }
  const float pad = ctx_.u(8.0F);
  const float cw = w - 2 * pad, chh = cw / kCoverAspect;
  const ImVec2 ca(x + pad, y + pad), cb(x + pad + cw, y + pad + chh);
  draw_cover(dl, entry, ca, cb, ctx_.u(4.0F), info.runnable() ? IM_COL32_WHITE : rgba(196, 204, 228));
  if (const std::size_t offers = catalog_offer_count(entry); offers != 0U && !select_mode_ && offer_tag_width(offers, ctx_.u(10.5F)) <= cw - ctx_.u(12.0F))   // SEG-153-T059: the quiet official-mod mark on the cover corner (only when it fits)
    draw_offer_tag(dl, ImVec2(ca.x + ctx_.u(6.0F), cb.y - ctx_.u(6.0F) - ctx_.u(10.5F) - ctx_.u(7.0F)), offers, ctx_.u(10.5F), true);
  if (entry.favorite || pointer_over || focused) {
    const float fs_ = ctx_.u(24.0F);
    ImGui::SetCursorScreenPos(ImVec2(cb.x - fs_ - ctx_.u(5.0F), ca.y + ctx_.u(5.0F)));
    fav_rects_[entry.id()] = ImRect(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + fs_, ImGui::GetCursorScreenPos().y + fs_));
    // The pointer shortcuts drawn over a card (favorite, Play) are not navigation targets: a controller reaches them through the card's menu (North), so
    // D-pad Up/Down moves between cards and the toolbar instead of stopping on a button of the card itself.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (icon_button(ctx_, "fav", ctx_.icon("star"), fs_, entry.favorite, true, entry.favorite ? "Remove from favorites" : "Add to favorites")) {
      if (LibraryEntry *e = catalog_.find_id(entry.id())) { e->favorite = !e->favorite; save_catalog(); }
    }
    ImGui::PopItemFlag();
  }
  if (select_mode_) {
    bool on = selected;
    ImGui::SetCursorScreenPos(ImVec2(ca.x + ctx_.u(5.0F), ca.y + ctx_.u(5.0F)));
    if (checkbox(ctx_, "sel", "", &on)) { if (on) selected_.insert(entry.id()); else selected_.erase(entry.id()); }
  }
  // name, platform, ONE state (symbol + color + text), and the game's one main action
  const float tpx = ctx_.u(14.0F), spx = ctx_.u(11.5F);
  float ty = cb.y + ctx_.u(8.0F);
  const std::string shown_title = ellipsize(ctx_.bold, tpx, cw, entry.title());
  draw_text(dl, ctx_.bold, tpx, col::text, ImVec2(ca.x, ty), shown_title.c_str());
  if (shown_title != entry.title() && hovered) tooltip(ctx_, entry.title().c_str());
  ty += tpx + ctx_.u(5.0F);
  draw_text(dl, ctx_.regular, spx, col::info, ImVec2(ca.x, ty), ellipsize(ctx_.regular, spx, cw, platform_region(entry)).c_str());
  ty += spx + ctx_.u(7.0F);
  {
    const Badge badge = badge_for(entry, info);
    if (badge.spinner) spinner(ctx_, dl, ImVec2(ca.x + ctx_.u(6.0F), ty + ctx_.u(7.0F)), ctx_.u(4.5F), badge.color);
    else tone_mark(ctx_, dl, ImVec2(ca.x + ctx_.u(6.0F), ty + ctx_.u(7.0F)), ctx_.u(12.0F), badge.color);
    draw_text(dl, ctx_.bold, ctx_.u(12.0F), badge.color, ImVec2(ca.x + ctx_.u(17.0F), ty), ellipsize(ctx_.bold, ctx_.u(12.0F), cw - ctx_.u(17.0F), badge.label).c_str());
  }
  ty += ctx_.u(12.0F) + ctx_.u(7.0F);
  if (!select_mode_) draw_main_action(entry, info, ImVec2(ca.x, ty), ImVec2(cw, ctx_.u(26.0F)));
  ImGui::PopID();
  if (pressed) {
    if (select_mode_) { if (selected) selected_.erase(entry.id()); else selected_.insert(entry.id()); }
    else { open_by_keyboard_ = keyboard_activated(); open_details(entry.id()); }
  }
}

void App::draw_list_row(const LibraryEntry &entry, float w, float h) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const StatusInfo &info = status_of(entry.id());
  const ImVec2 a = ImGui::GetCursorScreenPos();
  const bool selected = select_mode_ && selected_.count(entry.id()) != 0;
  ImGui::PushID(entry.id().c_str());
  ImGui::SetNextItemAllowOverlap();
  const bool pressed = ui::nav_button("##row", ImVec2(w, h));
  if (card_entry_.id == 0) card_entry_ = ui::ZoneEntry{ImGui::GetItemID(), ImGui::GetCurrentWindow(), ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())};
  card_focus_bookkeeping(entry.id(), return_focus_id_, focus_card_request_);
  const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
  if (ImGui::IsItemFocused()) focus_label_ = "card:" + entry.title();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { context_id_ = entry.id(); open_context_ = true; context_anchor_ = ImGui::GetMousePos(); }
  else if (ImGui::IsItemFocused() && (ImGui::IsKeyPressed(ImGuiKey_Menu, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false) || std::exchange(menu_on_focus_, false))) { context_id_ = entry.id(); open_context_ = true; context_anchor_ = ImVec2(ImGui::GetItemRectMin().x + ctx_.u(24.0F), ImGui::GetItemRectMin().y + ctx_.u(24.0F)); }
  const ImVec2 b(a.x + w, a.y + h);
  card(ctx_, dl, a, b, selected || focused, hovered);
  const float pad = ctx_.u(7.0F), th = h - 2 * pad, tw = th * kCoverAspect;
  float x = a.x + pad;
  if (select_mode_) {
    bool on = selected;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + (h - ctx_.u(22.0F)) * 0.5F));
    if (checkbox(ctx_, "sel", "", &on)) { if (on) selected_.insert(entry.id()); else selected_.erase(entry.id()); }
    x += ctx_.u(30.0F);
  }
  draw_cover(dl, entry, ImVec2(x, a.y + pad), ImVec2(x + tw, a.y + pad + th), ctx_.u(3.0F));
  x += tw + pad * 1.6F;
  const float px = ctx_.u(14.0F), spx = ctx_.u(11.5F);
  const float row_main_w = w > ctx_.u(640.0F) ? 128.0F : 104.0F;
  const float actions_w = ctx_.u(select_mode_ ? 40.0F : 40.0F + row_main_w + 6.0F);
  const bool wide_row = w > ctx_.u(640.0F);
  // The state is the important text: it gets the width it needs (up to its column) and the title gives way, never the other way round.
  const Badge row_badge = badge_for(entry, info);
  const std::string &label = row_badge.label;
  const ImU32 sc = row_badge.color;
  const float state_need = ctx_.u(23.0F) + text_width(ctx_.bold, ctx_.u(12.5F), label.c_str());
  const float state_limit = b.x - actions_w - pad * 1.5F;   // right edge of the state text: before the action buttons
  const float title_room = state_limit - x - pad - std::min(state_need, ctx_.u(150.0F));
  const float title_w = std::clamp(title_room, ctx_.u(80.0F), std::max(ctx_.u(120.0F), w * (wide_row ? 0.32F : 0.38F)));
  draw_text(dl, ctx_.bold, px, col::text, ImVec2(x, a.y + h * 0.5F - px * 1.1F), ellipsize(ctx_.bold, px, title_w - (entry.favorite ? ctx_.u(20.0F) : 0.0F), entry.title()).c_str());
  if (entry.favorite) icon_image(dl, ctx_.icon("star"), ImVec2(x + std::min(title_w - ctx_.u(16.0F), text_width(ctx_.bold, px, entry.title().c_str()) + ctx_.u(6.0F)), a.y + h * 0.5F - px * 1.1F), ctx_.u(14.0F), col::warn);
  {
    const std::size_t offers = select_mode_ ? 0U : catalog_offer_count(entry);   // SEG-153-T059: the quiet official-mod mark after the platform
    const float tag_px = ctx_.u(10.0F), tag_w = offers == 0U ? 0.0F : offer_tag_width(offers, tag_px);
    const bool tag_fits = offers != 0U && title_w - tag_w > ctx_.u(70.0F);
    const std::string platform = ellipsize(ctx_.regular, spx, tag_fits ? title_w - tag_w - ctx_.u(8.0F) : title_w, platform_region(entry));
    draw_text(dl, ctx_.regular, spx, col::info, ImVec2(x, a.y + h * 0.5F + ctx_.u(3.0F)), platform.c_str());
    if (tag_fits) draw_offer_tag(dl, ImVec2(x + text_width(ctx_.regular, spx, platform.c_str()) + ctx_.u(8.0F), a.y + h * 0.5F + ctx_.u(1.0F)), offers, tag_px, false);
  }
  x += title_w + pad;
  if (row_badge.spinner) spinner(ctx_, dl, ImVec2(x + ctx_.u(5.0F), a.y + h * 0.5F), ctx_.u(5.0F), sc);
  else tone_mark(ctx_, dl, ImVec2(x + ctx_.u(6.0F), a.y + h * 0.5F), ctx_.u(12.0F), sc);
  const std::string shown_state = ellipsize(ctx_.bold, ctx_.u(12.5F), std::max(ctx_.u(40.0F), state_limit - x - ctx_.u(15.0F)), label);
  if (shown_state != label) ++states_clipped_;   // test seam: an important status text was cut
  draw_text(dl, ctx_.bold, ctx_.u(12.5F), sc, ImVec2(x + ctx_.u(15.0F), a.y + h * 0.5F - ctx_.u(12.5F) * 0.55F), shown_state.c_str());
  x += wide_row ? ctx_.u(150.0F) : std::min(state_need, ctx_.u(150.0F)) + pad;
  if (wide_row) {
    draw_text(dl, ctx_.regular, spx, col::text2, ImVec2(x, a.y + h * 0.5F - spx * 0.55F), activity_line(entry, std::time(nullptr)).c_str());
    x += ctx_.u(140.0F);
  }
  if (report_valid_ && x + ctx_.u(80.0F) < b.x - actions_w)
    if (const EntryUsage *u = report_.find(entry.id()); u != nullptr && u->total.total() > 0) draw_text(dl, ctx_.regular, spx, col::dim, ImVec2(x, a.y + h * 0.5F - spx * 0.55F), format_bytes(u->total.total()).c_str());
  const float ps2 = ctx_.u(30.0F);
  float bx = b.x - pad - ps2;
  if (!select_mode_) {
    ImGui::SetCursorScreenPos(ImVec2(bx, a.y + (h - ps2) * 0.5F));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // the row itself opens Details
    if (icon_button(ctx_, "details", ctx_.icon("info"), ps2, false, true, "Details")) open_details(entry.id());
    ImGui::PopItemFlag();
    bx -= ps2 + ctx_.u(6.0F);
  }
  if (!select_mode_) {
    const float mw = ctx_.u(row_main_w);
    draw_main_action(entry, info, ImVec2(bx - mw + ps2, a.y + (h - ctx_.u(30.0F)) * 0.5F), ImVec2(mw, ctx_.u(30.0F)));
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + ctx_.u(6.0F)));
  ImGui::Dummy(ImVec2(w, 1));
  if (pressed) {
    if (select_mode_) { if (selected) selected_.erase(entry.id()); else selected_.insert(entry.id()); }
    else { open_by_keyboard_ = keyboard_activated(); open_details(entry.id()); }
  }
}

// A new profile's first screen: what the product does, one large drop area, and a way past it. It never appears for a profile that has a library or has
// already answered the first-run question, and it stores nothing (skipping lasts for the session).
void App::draw_welcome(float w, float h) { draw_first_games(w, h, true); }
void App::draw_empty_library(float w, float h) { draw_first_games(w, h, false); }

// An empty library is one large place to drop games on. `welcome`: a new profile, which also reads what the product does in two lines.
void App::draw_first_games(float w, float h, bool welcome) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 a = ImGui::GetCursorScreenPos();
  float y = a.y;
  if (welcome) {
    draw_text(dl, ctx_.display, ctx_.u(16.0F), rgba(120, 205, 255), ImVec2(a.x, y), "WELCOME TO SEGARECOMP");
    y += ctx_.u(30.0F);
    for (const auto &l : wrap(ctx_.bold, ctx_.u(15.0F), w, "Turn your own Sega games into native games for this computer.")) { draw_text(dl, ctx_.bold, ctx_.u(15.0F), col::text, ImVec2(a.x, y), l.c_str()); y += ctx_.u(20.0F); }
    y += ctx_.u(10.0F);
  }
  const bool slim = h < ctx_.u(430.0F);
  const float left = std::max(ctx_.u(150.0F), a.y - ImGui::GetWindowPos().y + h - (y - ImGui::GetWindowPos().y) - ctx_.u(slim ? 60.0F : 96.0F));
  const float zone_h = std::min(left, ctx_.u(360.0F)), isz = ctx_.u(72.0F), hpx = ctx_.u(slim ? 18.0F : 23.0F), px = ctx_.u(13.0F), bh = ctx_.u(42.0F), bw = ctx_.u(180.0F), skip_w = ctx_.u(150.0F);
  const ImVec2 za(a.x, y), zb(a.x + w, y + zone_h);
  dl->AddRectFilled(za, zb, dragging_ ? rgba(10, 34, 70) : rgba(8, 18, 42, 240), ctx_.u(10.0F));
  dashed_rect(dl, ImVec2(za.x + ctx_.u(6.0F), za.y + ctx_.u(6.0F)), ImVec2(zb.x - ctx_.u(6.0F), zb.y - ctx_.u(6.0F)), dragging_ ? col::dash_hover : col::dash, std::max(1.0F, std::round(ctx_.u(2.0F))), ctx_.u(12.0F), ctx_.u(8.0F));
  const std::string kinds = "Genesis / Mega Drive, Master System, 32X, Sega CD, Saturn and Dreamcast. Your files are never changed or uploaded.";
  const auto kind_lines = wrap(ctx_.regular, px, w - ctx_.u(60.0F), kinds);
  const float text_h = hpx + ctx_.u(10.0F) + static_cast<float>(kind_lines.size()) * (px + ctx_.u(4.0F)) + ctx_.u(16.0F) + bh;
  const bool icon = zone_h > text_h + isz + ctx_.u(40.0F);
  const float mid = (za.x + zb.x) * 0.5F;
  float zy = za.y + (zone_h - text_h - (icon ? isz + ctx_.u(12.0F) : 0.0F)) * 0.5F;
  if (SDL_Texture *drop = icon ? ctx_.asset("icon-drop.png") : nullptr) { icon_image(dl, drop, ImVec2(mid - isz * 0.5F, zy), isz, dragging_ ? rgba(150, 235, 255) : IM_COL32_WHITE); zy += isz + ctx_.u(12.0F); }
  const char *headline = dragging_ ? "Let go to add these games" : "Drop your games here";
  draw_text(dl, ctx_.bold, hpx, col::text, ImVec2(mid - text_width(ctx_.bold, hpx, headline) * 0.5F, zy), headline);
  zy += hpx + ctx_.u(10.0F);
  for (const auto &l : kind_lines) { draw_text(dl, ctx_.regular, px, col::text2, ImVec2(mid - text_width(ctx_.regular, px, l.c_str()) * 0.5F, zy), l.c_str()); zy += px + ctx_.u(4.0F); }
  zy += ctx_.u(16.0F);
  ImGui::SetCursorScreenPos(ImVec2(mid - (welcome ? bw + ctx_.u(10.0F) + skip_w : bw) * 0.5F, zy));
  if (button(ctx_, welcome ? "welcome_add" : "empty_add", "Choose files", ImVec2(bw, bh), Style::primary, !import_job_.valid(), ctx_.icon("folder"))) browse_import();
  // F10: the first Tab a keyboard user presses on the welcome lands on its one action (it used to be the fourth stop, after the three sidebar entries). Only the keyboard is
  // affected: a controller keeps its D-pad route, and nothing here changes focus unless the navigation ring was hidden (nobody was navigating yet).
  if (welcome && ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !ImGui::GetIO().KeyShift && !nav_was_visible_ && !import_job_.valid()) {
    ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
    ImGui::SetNavCursorVisible(true);
  }
  if (welcome) {
    ImGui::SameLine(0.0F, ctx_.u(10.0F));
    if (button(ctx_, "welcome_skip", "Look around first", ImVec2(skip_w, bh), Style::secondary)) { welcome_dismissed_ = true; trace("welcome=skipped"); }
  }
  y = zb.y + ctx_.u(18.0F);
  // three words on what happens next, only where there is room
  if (w > ctx_.u(560.0F)) {
    const char *steps[] = {"Add a game", "Install it once", "Play, any time"};
    for (int i = 0; i < 3; ++i) {
      const float sx = a.x + w * static_cast<float>(i) / 3.0F + ctx_.u(14.0F);
      step_circle(ctx_, dl, ImVec2(sx + ctx_.u(11.0F), y + ctx_.u(11.0F)), ctx_.u(11.0F), i + 1);
      draw_text(dl, ctx_.bold, px, col::text, ImVec2(sx + ctx_.u(30.0F), y + ctx_.u(4.0F)), steps[i]);
    }
    y += ctx_.u(26.0F);
  }
  ImGui::SetCursorScreenPos(ImVec2(a.x, y));
  ImGui::Dummy(ImVec2(w, 1));
}

// The strip on top of the Library: go on with the game played last (or start the newest one), and the mods waiting for the player's games. Hidden while searching or filtering,
// in a small window and in a library of one game, where the grid already says it all.
void App::draw_continue(float w) {
  continue_game_.clear();
  if (select_mode_ || search_[0] != '\0' || platform_filter_ != 0 || status_filter_ != 0 || win_h_ < ctx_.u(700.0F) || w < ctx_.u(640.0F) || catalog_.entries().size() < 2) return;
  const LibraryEntry *game = nullptr;
  for (const auto &e : catalog_.entries()) if (e.last_played_at > 0 && status_of(e.id()).runnable() && (game == nullptr || e.last_played_at > game->last_played_at)) game = &e;
  const bool played = game != nullptr;
  if (!played) for (const auto &e : catalog_.entries()) if (!status_of(e.id()).rom_missing && (game == nullptr || e.added_at > game->added_at)) game = &e;
  if (game == nullptr) return;
  continue_game_ = game->title();
  std::size_t offers = 0;
  std::string offer_games;
  const LibraryEntry *offer_game = nullptr;
  for (const auto &e : catalog_.entries())
    if (const std::size_t n = catalog_offer_count(e); n != 0) { offers += n; if (offer_game == nullptr) offer_game = &e; offer_games += (offer_games.empty() ? "" : ", ") + e.title(); }
  const float h = ctx_.u(104.0F), gap = ctx_.u(12.0F), pad = ctx_.u(10.0F), gw = offers != 0 ? (w - gap) * 0.6F : w, bh = ctx_.u(32.0F);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 a(ImGui::GetCursorScreenPos().x + ctx_.u(1.0F), ImGui::GetCursorScreenPos().y), b(a.x + gw - ctx_.u(2.0F), a.y + h);
  card(ctx_, dl, a, b, false, false, rgba(12, 32, 78, 250));
  const float cover_w = (h - 2 * pad) * kCoverAspect, tx = a.x + pad + cover_w + ctx_.u(14.0F), tw = b.x - tx - pad;
  draw_cover(dl, *game, ImVec2(a.x + pad, a.y + pad), ImVec2(a.x + pad + cover_w, b.y - pad), ctx_.u(3.0F));
  const StatusInfo &info = status_of(game->id());
  draw_text(dl, ctx_.display, ctx_.u(11.0F), rgba(120, 205, 255), ImVec2(tx, a.y + pad + ctx_.u(1.0F)), played ? "CONTINUE PLAYING" : "NEWEST IN YOUR LIBRARY");
  draw_text(dl, ctx_.bold, ctx_.u(16.0F), col::text, ImVec2(tx, a.y + pad + ctx_.u(18.0F)), ellipsize(ctx_.bold, ctx_.u(16.0F), tw, game->title()).c_str());
  const std::string label = main_action_label(*game, info);
  const float bw = std::max(ctx_.u(120.0F), text_width(ctx_.bold, ctx_.u(13.0F), label.c_str()) + ctx_.u(48.0F));
  ImGui::SetCursorScreenPos(ImVec2(tx, b.y - pad - bh));
  const std::string id = game->id();
  if (button(ctx_, "continue_play", label.c_str(), ImVec2(bw, bh), Style::primary, label != "Stopping..." && (label != "Play" || can_play(info)), label == "Play" || label == "Install & play" ? ctx_.icon("play") : nullptr)) { run_main_action(id); return; }
  float used = bw + ctx_.u(12.0F);
  if (label == "Play" && can_resume(*game, info) && tw - used >= ctx_.u(110.0F)) {
    ImGui::SetCursorScreenPos(ImVec2(tx + used - ctx_.u(4.0F), b.y - pad - bh));
    if (button(ctx_, "continue_resume", "Resume", ImVec2(ctx_.u(100.0F), bh), Style::secondary)) { resume(id); return; }
    used += ctx_.u(108.0F);
  }
  draw_text(dl, ctx_.regular, ctx_.u(12.0F), col::text2, ImVec2(tx + used, b.y - pad - bh * 0.5F - ctx_.u(7.0F)),
            ellipsize(ctx_.regular, ctx_.u(12.0F), std::max(0.0F, tw - used), activity_line(*game, std::time(nullptr))).c_str());
  if (offers != 0) {
    const ImVec2 c(b.x + gap, a.y), d(a.x + w - ctx_.u(2.0F), b.y);
    card(ctx_, dl, c, d, false, false, rgba(36, 26, 70, 235));
    const float ox = c.x + ctx_.u(16.0F), ow = d.x - ox - ctx_.u(12.0F);
    draw_text(dl, ctx_.display, ctx_.u(11.0F), rgba(200, 176, 255), ImVec2(ox, a.y + pad + ctx_.u(1.0F)), "MODS FOR YOUR GAMES");
    const std::string count = std::to_string(offers) + (offers == 1 ? " mod: " : " mods: ") + offer_games;
    draw_text(dl, ctx_.bold, ctx_.u(14.0F), col::text, ImVec2(ox, a.y + pad + ctx_.u(20.0F)), ellipsize(ctx_.bold, ctx_.u(14.0F), ow, count).c_str());
    ImGui::SetCursorScreenPos(ImVec2(ox, d.y - pad - bh));
    if (button(ctx_, "continue_mods", "See mods", ImVec2(ctx_.u(120.0F), bh), Style::secondary, true, ctx_.icon("mods"))) { open_catalog({}); return; }
  }
  ImGui::SetCursorScreenPos(ImVec2(a.x - ctx_.u(1.0F), b.y + ctx_.u(12.0F)));
  ImGui::Dummy(ImVec2(w, 0.0F));
}

// The last messages of this session: a toast is gone after a few seconds, its text is not.
void App::draw_messages(float x, float y, float size) {
  if (messages_.empty()) return;
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  // Reached from the sidebar only: seen from the page it would catch every Down that has no card below it.
  ImGui::PushItemFlag(ImGuiItemFlags_NoNav, !messages_reachable_);
  if (icon_button(ctx_, "messages", ctx_.icon(messages_unread_ > 0 ? "warning" : "info"), size, false, true, "Messages")) { ImGui::OpenPopup("##messages"); messages_unread_ = 0; }
  ImGui::PopItemFlag();
  messages_entry_ = ui::ZoneEntry{ImGui::GetItemID(), ImGui::GetCurrentWindow(), ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())};
  if (messages_focus_) {
    messages_focus_ = false;
    ImGui::NavMoveRequestCancel();
    ImGui::SetFocusID(messages_entry_.id, messages_entry_.window);
    ImGui::SetNavCursorVisible(true);
  }
  if (ImGui::IsItemFocused()) focus_label_ = "Messages";
  if (!ImGui::IsPopupOpen("##messages")) return;
  const float w = std::min(win_w_ - ctx_.u(40.0F), ctx_.u(420.0F)), px = ctx_.u(12.0F);
  ImGui::SetNextWindowPos(ImVec2(x, y - ctx_.u(6.0F)), ImGuiCond_Always, ImVec2(0.0F, 1.0F));
  ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0.0F), ImVec2(w, win_h_ * 0.6F));
  if (begin_menu(ctx_, "##messages")) {
    const long long now = std::time(nullptr);
    for (const Message &m : messages_) {
      paragraph(ctx_, ctx_.regular, px, m.error ? col::warn : col::text, w - ctx_.u(30.0F), m.text);
      paragraph(ctx_, ctx_.regular, ctx_.u(10.5F), col::dim, w - ctx_.u(30.0F), fmt_relative(m.at, now));
      ImGui::Dummy(ImVec2(1.0F, ctx_.u(4.0F)));
    }
    end_menu();
  }
}

// One concise, non-blocking notice for a condition that stays true until it is fixed: it is drawn on the Library and on the Game page (never as a toast, never modal,
// no control of its own so the keyboard / pad order of the page is unchanged) and disappears by itself when refresh_health() finds the cause gone.
void App::draw_health_notice(float w) {
  struct Line { const char *title; std::string text; };
  std::vector<Line> lines;
  if (!layout_.problem.empty()) lines.push_back({"Installation incomplete", layout_.problem + " Games cannot be installed until it is repaired."});
  if (!library_unwritable_.empty() && !catalog_.read_only()) {
    std::string pending;   // what would be lost, so the notice is as concrete as the damage
    if (catalog_unsaved_) pending = unsaved_games_ > 0 ? std::to_string(unsaved_games_) + (unsaved_games_ == 1 ? " game is" : " games are") + " not saved yet. " : std::string("Recent changes are not saved yet. ");
    health_pending_text_ = pending.empty() ? std::string() : pending.substr(0, pending.size() - 1);
    lines.push_back({"Your library cannot be saved", "Segarecomp cannot save to its library folder (" + library_unwritable_ + "). " + pending + "Anything not saved would be lost when you close it. Fix the folder and it will be saved by itself, or choose another in Settings > Storage & Data."});
  }
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float px = ctx_.u(12.0F), title_px = ctx_.u(12.5F), pad = ctx_.u(9.0F);
  for (const Line &l : lines) {
    health_notice_text_ += (health_notice_text_.empty() ? "" : ",") + std::string(l.title);
    const auto wrapped = wrap(ctx_.regular, px, w - 2.0F * pad - ctx_.u(26.0F), l.text);
    const float h = pad * 2.0F + title_px + ctx_.u(4.0F) + static_cast<float>(wrapped.size()) * (px + ctx_.u(3.0F));
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    dl->AddRectFilled(a, b, rgba(54, 40, 8, 200), ctx_.u(6.0F));
    dl->AddRect(a, b, col::warn, ctx_.u(6.0F), 0, std::max(1.0F, ctx_.u(1.2F)));
    icon_image(dl, ctx_.icon("warning"), ImVec2(a.x + pad, a.y + pad - ctx_.u(1.0F)), ctx_.u(16.0F), col::warn);
    draw_text(dl, ctx_.bold, title_px, col::warn, ImVec2(a.x + pad + ctx_.u(24.0F), a.y + pad), l.title);
    float y = a.y + pad + title_px + ctx_.u(4.0F);
    for (const auto &t : wrapped) { draw_text(dl, ctx_.regular, px, col::text, ImVec2(a.x + pad + ctx_.u(24.0F), y), t.c_str()); y += px + ctx_.u(3.0F); }
    ImGui::Dummy(ImVec2(w, h + ctx_.u(8.0F)));
  }
}

void App::draw_library(float w, float h) {
  load_saved_catalog();   // SEG-153-T059: the saved official catalog feeds the offer marks; this never uses the network (only a Mods tab, the catalog page or an Add game review may, ADRs 0348 and 0352)
  const auto &all = catalog_.entries();
  const bool welcome = all.empty() && welcome_armed_ && !welcome_dismissed_;
  if (!welcome) page_header(ctx_, w, "LIBRARY", "");   // the welcome card carries its own title
  draw_health_notice(w);
  if (all.empty()) {
    draw_version_notice(w);
    if (!catalog_notice_.empty() || catalog_.read_only()) paragraph(ctx_, ctx_.regular, ctx_.u(12.0F), col::warn, w, catalog_.notice());
    if (welcome) draw_welcome(w, h); else draw_empty_library(w, h);
    return;
  }
  // SEG-069-T004: the search row, the filters and the game grid live in ONE scrolling child. ImGui's directional navigation is scored per window, and a
  // header in the parent window next to a flattened child made D-pad Down skip the grid (it preferred the sidebar). In one window every control and card is a
  // candidate of every move, so the toolbar and the grid are reachable with the D-pad alone.
  const float child_h = std::max(ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - ImGui::GetCursorScreenPos().y - ctx_.u(30.0F), ctx_.u(120.0F));
  const float content_left = ImGui::GetCursorScreenPos().x;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, rgba(0, 0, 0, 0));
  ImGui::BeginChild("##games", ImVec2(w + ctx_.u(10.0F), child_h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
  w = std::min(w, ImGui::GetWindowWidth() - ImGui::GetStyle().ScrollbarSize - ctx_.u(4.0F));   // the scroll bar never covers the controls at the right edge
  draw_version_notice(w);
  draw_continue(w);
  if (restore_library_scroll_) { ImGui::SetScrollY(library_scroll_); restore_library_scroll_ = false; }
  else library_scroll_ = ImGui::GetScrollY();
  const float bh = ctx_.u(34.0F);
  const bool narrow = w < ctx_.u(640.0F);
  const auto view_tools = [&] {
    if (icon_button(ctx_, "view_grid", ctx_.icon("library"), bh, settings_.view == "grid", true, "Grid view")) { settings_.view = "grid"; save_settings(); }
    ImGui::SameLine(0.0F, ctx_.u(4.0F));
    if (icon_button(ctx_, "view_list", ctx_.icon("file"), bh, settings_.view == "list", true, "List view")) { settings_.view = "list"; save_settings(); }
    ImGui::SameLine(0.0F, ctx_.u(8.0F));
    if (button(ctx_, "select_mode", select_mode_ ? "Done" : "Select", ImVec2(ctx_.u(80.0F), bh), select_mode_ ? Style::primary : Style::secondary)) { select_mode_ = !select_mode_; if (!select_mode_) selected_.clear(); }
  };
  const float tools = bh * 2 + ctx_.u(4.0F) + ctx_.u(8.0F) + ctx_.u(80.0F);
  {
    if (focus_search_) { ImGui::SetKeyboardFocusHere(); focus_search_ = false; }
    // a narrow window keeps the view switches on the search row, so the game list does not lose a whole toolbar row
    input_text(ctx_, "search", search_, sizeof search_, std::max(ctx_.u(140.0F), w - (narrow ? tools + ctx_.u(10.0F) : 0.0F)), ImGui::GetIO().ConfigMacOSXBehaviors ? "Search games...  (Cmd+F)" : "Search games...  (Ctrl+F)");
    if (narrow) { ImGui::SameLine(0.0F, ctx_.u(10.0F)); view_tools(); }
  }
  ImGui::Dummy(ImVec2(1, ctx_.u(4.0F)));
  {
    int platform = platform_filter_, status = status_filter_;
    static const char *sort_ids[] = {"last_played", "title", "last_built", "added", "size"};
    int sort = 0;
    for (int i = 0; i < 5; ++i) if (settings_.sort == sort_ids[i]) sort = i;
    const float dw = narrow ? std::max(ctx_.u(104.0F), (w - ctx_.u(16.0F)) / 3.0F) : ctx_.u(160.0F);
    if (dropdown(ctx_, "pf", {"All consoles", "Genesis", "Master System", "Sega CD", "Saturn", "32X", "Dreamcast"}, &platform, dw, narrow ? nullptr : ctx_.icon("controller"))) platform_filter_ = platform;
    ImGui::SameLine(0.0F, ctx_.u(8.0F));
    if (dropdown(ctx_, "sf", {"Any state", "Ready", "Not installed", "Failed", "Game file missing"}, &status, dw)) status_filter_ = status;
    ImGui::SameLine(0.0F, ctx_.u(8.0F));
    if (dropdown(ctx_, "so", {"Last played", "Title", "Last installed", "Date added", "Size"}, &sort, dw)) { settings_.sort = sort_ids[sort]; save_settings(); }
    if (!narrow) {
      ImGui::SameLine(0.0F, ctx_.u(8.0F));
      ImGui::SetCursorScreenPos(ImVec2(std::max(ImGui::GetCursorScreenPos().x, content_left + w - tools), ImGui::GetCursorScreenPos().y));
      view_tools();
    }
  }
  if (soft_limit_exceeded_) {
    ImGui::Dummy(ImVec2(1, ctx_.u(6.0F)));
    paragraph(ctx_, ctx_.regular, ctx_.u(12.0F), col::warn, w, "Installed games use more than your limit of " + std::to_string(settings_.cleanup.soft_limit_mb) + " MiB. Nothing is deleted automatically.");
    if (button(ctx_, "soft_review", "Review in Storage", ImVec2(ctx_.u(170.0F), ctx_.u(28.0F)), Style::secondary)) go(Page::storage);
  }
  if (select_mode_) {
    ImGui::Dummy(ImVec2(1, ctx_.u(6.0F)));
    const auto vis = visible_entries();
    if (button(ctx_, "sel_all", "Select all", ImVec2(ctx_.u(110.0F), ctx_.u(28.0F)), Style::secondary)) for (const auto *e : vis) selected_.insert(e->id());
    ImGui::SameLine(0.0F, ctx_.u(6.0F));
    if (button(ctx_, "sel_none", "Clear", ImVec2(ctx_.u(80.0F), ctx_.u(28.0F)), Style::secondary)) selected_.clear();
    ImGui::SameLine(0.0F, ctx_.u(6.0F));
    if (button(ctx_, "sel_storage", ("Manage storage (" + std::to_string(selected_.size()) + ")").c_str(), ImVec2(ctx_.u(200.0F), ctx_.u(28.0F)), Style::secondary, !selected_.empty(), ctx_.icon("storage"))) { storage_selected_ = selected_; go(Page::storage); }
    if (w > ctx_.u(640.0F)) ImGui::SameLine(0.0F, ctx_.u(6.0F));
    if (button(ctx_, "sel_remove", "Remove from library", ImVec2(ctx_.u(190.0F), ctx_.u(28.0F)), Style::danger, !selected_.empty(), ctx_.icon("trash"))) {
      modal_ = Modal{};
      modal_.kind = Modal::Kind::remove_entries;
      modal_.ids.assign(selected_.begin(), selected_.end());
      modal_.title = "Remove " + std::to_string(modal_.ids.size()) + " game(s) from the library?";
    }
  }
  ImGui::Dummy(ImVec2(1, ctx_.u(8.0F)));
  const auto visible = visible_entries();
  if (visible.empty()) {
    paragraph(ctx_, ctx_.regular, ctx_.u(13.0F), col::text2, w, "No game matches the search and filters.");
    ImGui::EndChild();
    ImGui::PopStyleColor();
    return;
  }
  if (settings_.view == "list") {
    const float row_h = ctx_.u(settings_.compact ? 48.0F : 60.0F);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(visible.size()), row_h + ctx_.u(6.0F));
    while (clipper.Step())
      for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) draw_list_row(*visible[static_cast<std::size_t>(i)], w, row_h);
  } else {
    const bool short_window = win_h_ < ctx_.u(600.0F);
    const float gap = ctx_.u(14.0F), card_w = ctx_.u(short_window ? 250.0F : (settings_.compact ? 140.0F : 178.0F));
    const float usable = w - ctx_.u(14.0F);
    const int columns = std::max(1, static_cast<int>((usable + gap) / (card_w + gap)));
    const float cw = card_w + (usable + gap - static_cast<float>(columns) * (card_w + gap)) / static_cast<float>(columns);
    const float card_h = short_window ? ctx_.u(88.0F) : (cw - ctx_.u(16.0F)) / kCoverAspect + ctx_.u(104.0F);
    const int rows = (static_cast<int>(visible.size()) + columns - 1) / columns;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGuiListClipper clipper;
    clipper.Begin(rows, card_h + gap);
    while (clipper.Step())
      for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r)
        for (int c = 0; c < columns; ++c) {
          const std::size_t index = static_cast<std::size_t>(r * columns + c);
          if (index >= visible.size()) break;
          draw_card(*visible[index], origin.x + static_cast<float>(c) * (cw + gap) + ctx_.u(3.0F), origin.y + static_cast<float>(r) * (card_h + gap) + ctx_.u(3.0F), cw, card_h);
        }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(rows) * (card_h + gap)));
    ImGui::Dummy(ImVec2(w, 1));
  }
  ImGui::EndChild();
  ImGui::PopStyleColor();
  if (open_context_) {
    ImGui::OpenPopup("##game_menu");
    open_context_ = false;
    // keep the menu inside the window (it is about 250 x 470 points)
    const ImVec2 at(std::min(context_anchor_.x, win_w_ - ctx_.u(270.0F)), std::clamp(context_anchor_.y, ctx_.u(8.0F), std::max(ctx_.u(8.0F), win_h_ - ctx_.u(480.0F))));
    ImGui::SetNextWindowPos(at, ImGuiCond_Always);
  }
  draw_game_menu("##game_menu", context_id_, true);
  {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    std::string text = std::to_string(visible.size()) + (visible.size() == 1 ? " game" : " games");
    if (report_valid_) text += "  -  " + format_bytes(report_.builds_total()) + " installed";
    draw_text(ImGui::GetWindowDrawList(), ctx_.regular, ctx_.u(12.0F), col::text2, ImVec2(p.x, p.y + ctx_.u(2.0F)), text.c_str());
  }
}

// ---------------------------------------------------------------- modal

// Called once per frame before a sheet is drawn: remembers the focused control when a sheet opens and puts focus back when the last sheet has closed.
void App::remember_focus_for_sheet(bool sheet_open) {
  ImGuiContext &g = *ImGui::GetCurrentContext();
  if (sheet_open && !modal_return_.armed) {
    // A sheet raised by an action that also changed the page (Add & prepare leaves the Add game review for the Library, then asks the first-run question) finds NavId still on a control of the
    // page that is gone: remembering it would strand keyboard navigation (Tab did nothing once the sheet closed). Such a sheet has nothing to return to; the new page's entry gets focus instead.
    const bool stale = frame_ <= page_changed_frame_ + 1;
    if (!stale && g.NavId != 0 && g.NavWindow != nullptr && g.NavWindow->ID != ImGui::GetID("##modal") && g.NavWindow->ID != ImGui::GetID("##picker")) {
      modal_return_ = FocusMemory{g.NavId, g.NavWindow, g.NavWindow->NavRectRel[ImGuiNavLayer_Main], true, page_};
    } else {
      modal_return_.armed = true;  // nothing to return to
      modal_return_stale_ = stale;
    }
  } else if (!sheet_open && modal_return_.armed) {
    // The page can change in the frame the sheet closes (the picked files were inspected at once and their review opened): the remembered control is gone and the new page has already placed focus.
    if (modal_return_.id != 0 && modal_return_.window != nullptr && modal_return_.page == page_) {
      ImGui::SetFocusID(modal_return_.id, modal_return_.window);
      modal_return_.window->NavRectRel[ImGuiNavLayer_Main] = modal_return_.rel;
      g.NavCursorVisible = true;
      g.NavHighlightItemUnderNav = true;
    }
    modal_return_ = FocusMemory{};
    if (std::exchange(modal_return_stale_, false)) nav_reset_ = true;   // ImGui itself returns to the page's last focused control, which is gone: start on the new page's entry
  }
}

void App::draw_modal(float w, float h) {
  remember_focus_for_sheet(modal_.kind != Modal::Kind::none || picker_.open);
  if (modal_.kind == Modal::Kind::none) { modal_focus_done_ = false; return; }
  if (picker_.open) return;   // the file picker is on top until it closes
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(w, h));
  ImGui::SetNextWindowFocus();
  ImGui::PushStyleColor(ImGuiCol_WindowBg, rgba(0, 0, 0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::Begin("##modal", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), col::scrim);
  if (modal_.kind == Modal::Kind::saturn_bios) { draw_saturn_bios_sheet(w, h); ImGui::End(); return; }
  if (modal_.kind == Modal::Kind::recovery) { draw_recovery_sheet(w, h); return; }
  const float pw = std::min(w - ctx_.u(40.0F), ctx_.u(620.0F)), inner = pw - ctx_.u(48.0F), px = ctx_.u(12.5F);
  const bool is_plan = modal_.kind == Modal::Kind::plan;
  std::vector<std::pair<std::string, std::uintmax_t>> cats;
  std::vector<std::string> body = modal_.lines, keeps, notes;
  if (modal_.kind == Modal::Kind::import_saves) body.clear();   // its lines are the notes below
  const LibraryEntry *sheet_game = modal_.ids.empty() ? nullptr : catalog_.find_id(modal_.ids.front());
  const std::string original_files = sheet_game != nullptr && sheet_game->platform_id == "sega-cd" ? (sheet_game->sega_cd.native() ? "Your original disc files (never modified)" : "Your original disc and BIOS files (never modified)") : "Your original ROM file (never modified)";
  std::string subtitle;
  if (is_plan) {
    for (const auto &item : modal_.plan.items) {
      const std::string c = plan_category(item);
      auto it = std::find_if(cats.begin(), cats.end(), [&](const auto &p) { return p.first == c; });
      if (it == cats.end()) cats.push_back({c, item.bytes}); else it->second += item.bytes;
    }
    subtitle = modal_.plan.entry_ids.empty() ? "This will permanently delete the selected files to free up disk space."
                                              : "This will permanently delete the selected files for " + std::to_string(modal_.plan.entry_ids.size()) + " game(s) to free up disk space.";
    keeps = modal_.plan.remains;
    if (modal_.plan.kind != PlanKind::remove_from_library) keeps.push_back("Saves, save states, input recordings, your ROMs and mod approvals (never a cleanup target)");   // SEG-150-T007
    notes = modal_.plan.notes;
    for (const auto &e : modal_.plan.excluded) notes.push_back("Excluded: " + e);
    notes.push_back("This cannot be undone. Original ROM files are never touched.");
  } else if (modal_.kind == Modal::Kind::remove_entries) {
    subtitle = "The selected games are removed from the library (titles, history, settings, last played).";
    keeps = {"Your ROM files (never deleted)", "ROM copies extracted from ZIP archives (kept in the library's roms folder)", "Cover images in the covers folder"};
    // SEG-109-T004: what is generated (removable) versus what is the player's own (kept) for a Sega CD game.
    const bool any_scd = std::any_of(modal_.ids.begin(), modal_.ids.end(), [&](const std::string &id) { const LibraryEntry *e = catalog_.find_id(id); return e != nullptr && e->platform_id == "sega-cd"; });
    if (any_scd) {
      keeps.push_back("A Sega CD game's BIOS and disc files (referenced, never copied or deleted)");
      keeps.push_back("Save data and input recordings of Sega CD games (kept in the library folder; adding the same disc with the same BIOS or firmware choice again finds them)");
      notes.push_back("Only generated build files can be deleted with a game; its saves and recordings are never deleted by Segarecomp.");
    }
  } else if (modal_.kind == Modal::Kind::clear_library) {
    subtitle = "Every game is removed from the library and the launcher forgets its history.";
    keeps = {"Build folders in the cache (use Storage to delete them)", "Your ROM files", "ROM copies extracted from ZIP archives", "Save data and input recordings of Sega CD games"};
  } else if (modal_.kind == Modal::Kind::restore_defaults) {
    subtitle = "Launcher preferences (view, sort, compact mode, cleanup policy, region order) return to their defaults.";
    keeps = {"The library and builds", "Viewer controls and video settings"};
  } else if (modal_.kind == Modal::Kind::install_patch) {
    subtitle = "It is turned on as soon as it is added. The original game stays, and you can go back to it at any time.";
    keeps = {"Your game file and the original game's saves"};
    if (modal_.carry.any()) keeps.push_back("Version " + modal_.carry.version + " of this mod and everything saved in it");
    notes = modal_.lines;
    if (modal_.show_details) notes.insert(notes.end(), modal_.details.begin(), modal_.details.end());
  } else if (modal_.kind == Modal::Kind::import_saves) {
    const LibraryEntry *from = catalog_.find_id(modal_.target);
    subtitle = "The in-game saves of the " + (from != nullptr ? scd_firmware_name(*from) : std::string("other")) + " version of this disc are copied to the " + (sheet_game != nullptr ? scd_firmware_name(*sheet_game) : std::string("this")) + " version.";
    keeps = {"The saves of the version they come from (they are only read)"};
    if (modal_.saves.step == scd::SaveImport::needs_replace) keeps.push_back("This game's current save data, as " + u8s(modal_.saves.keep_as.filename()));
    if (modal_.cartridge == scd::CartridgeImport::needs_replace) keeps.push_back("This game's current backup RAM cartridge, as a ram-cartridge.kept file");
    notes = modal_.lines;
  } else if (modal_.kind == Modal::Kind::remove_patch) {
    subtitle = "The mod is removed from this game. The original game stays as it is.";
    keeps = {original_files, "The installed original game and its settings", sheet_game != nullptr && sheet_game->platform_id == "sega-cd" ? "Your widescreen preferences, and every save, save state and recording (also this mod's own)" : "Your widescreen preferences, recordings and saves"};
  }
  const std::vector<std::string> wrapped_sub = modal_.kind == Modal::Kind::message ? std::vector<std::string>{} : wrap(ctx_.regular, px, inner - ctx_.u(54.0F), subtitle);
  std::vector<std::string> msg_lines;
  std::vector<std::pair<std::string, ImU32>> note_lines;   // wrapped note text and its color
  const bool install_sheet = modal_.kind == Modal::Kind::install_patch;   // SEG-150-T006: verification facts first, what stays untouched after them, the executable-code warning in the warning tone
  for (const auto &l : body) for (const auto &x : wrap(ctx_.regular, px, inner, l)) msg_lines.push_back(x);
  for (const auto &l : notes) {
    const ImU32 color = install_sheet ? (l.rfind("Executable code", 0) == 0 || l.rfind("Scripts:", 0) == 0 ? col::warn : col::text2) : col::dim;
    for (const auto &x : wrap(ctx_.regular, ctx_.u(install_sheet ? 12.0F : 11.5F), inner - ctx_.u(18.0F), l)) note_lines.push_back({x, color});
    if (install_sheet && !note_lines.empty()) note_lines.push_back({std::string(), color});   // an empty line separates the facts
  }
  const float carry_height = modal_.carry.states != 0 ? 52.0F : 34.0F;
  const float line_h = px + ctx_.u(5.0F);
  float ph = ctx_.u(30.0F) + ctx_.u(52.0F) + static_cast<float>(wrapped_sub.size()) * line_h + static_cast<float>(msg_lines.size()) * line_h;
  if (!cats.empty()) ph += static_cast<float>(cats.size()) * ctx_.u(26.0F) + ctx_.u(14.0F);
  if (!keeps.empty()) ph += ctx_.u(28.0F) + static_cast<float>(keeps.size()) * ctx_.u(21.0F);
  const float note_step = ctx_.u(install_sheet ? 12.0F : 11.5F) + ctx_.u(4.0F);
  ph += static_cast<float>(note_lines.size()) * note_step + ctx_.u(8.0F) + (install_sheet ? ctx_.u(26.0F) + (modal_.details.empty() ? 0.0F : ctx_.u(38.0F)) + (modal_.carry.any() ? ctx_.u(carry_height) : 0.0F) : 0.0F);
  if (modal_.kind == Modal::Kind::remove_entries || modal_.kind == Modal::Kind::remove_patch || (is_plan && modal_.plan.kind == PlanKind::failed_partial)) ph += ctx_.u(34.0F);
  if (is_plan) ph += ctx_.u(46.0F);
  ph += ctx_.u(70.0F);
  ph = std::min(ph, h - ctx_.u(24.0F));
  const ImVec2 a((w - pw) * 0.5F, std::max(ctx_.u(10.0F), (h - ph) * 0.5F)), b(a.x + pw, a.y + ph);
  dl->AddRectFilled(ImVec2(a.x - ctx_.u(2.0F), a.y - ctx_.u(2.0F)), ImVec2(b.x + ctx_.u(2.0F), b.y + ctx_.u(2.0F)), col::glow_soft, ctx_.u(10.0F));
  dl->AddRectFilled(a, b, rgba(9, 21, 48), ctx_.u(8.0F));
  dl->AddRect(a, b, col::glow, ctx_.u(8.0F), 0, std::max(1.0F, ctx_.u(1.5F)));
  const float lx = a.x + ctx_.u(24.0F);
  // Long scope/exclusion lists scroll inside the sheet; confirmation controls never leave the window.
  ImGui::SetCursorScreenPos(ImVec2(lx, a.y + ctx_.u(22.0F)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::BeginChild("##confirmation_scope", ImVec2(inner, ph - ctx_.u(100.0F)), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
  dl = ImGui::GetWindowDrawList();
  float y = ImGui::GetCursorScreenPos().y;
  if (modal_.kind != Modal::Kind::message) {
    const bool destructive = is_plan || modal_.kind == Modal::Kind::remove_entries || modal_.kind == Modal::Kind::clear_library || modal_.kind == Modal::Kind::remove_patch;
    const float isz = ctx_.u(40.0F);
    const bool code_warning = modal_.kind == Modal::Kind::install_patch && modal_.code_bearing;   // executable code: the warning symbol and tone, never the neutral info mark
    dl->AddRectFilled(ImVec2(lx, y), ImVec2(lx + isz, y + isz), destructive ? rgba(60, 20, 30) : (code_warning ? rgba(70, 50, 14) : rgba(14, 40, 92)), ctx_.u(6.0F));
    icon_image(dl, ctx_.icon(destructive ? "trash" : (code_warning ? "warning" : "info")), ImVec2(lx + ctx_.u(8.0F), y + ctx_.u(8.0F)), ctx_.u(24.0F), destructive ? col::err : (code_warning ? col::warn : col::info));
    draw_text(dl, ctx_.bold, ctx_.u(17.0F), col::text, ImVec2(lx + isz + ctx_.u(14.0F), y), ellipsize(ctx_.bold, ctx_.u(17.0F), inner - isz - ctx_.u(40.0F), modal_.title).c_str());
    float sy = y + ctx_.u(24.0F);
    for (const auto &l : wrapped_sub) { draw_text(dl, ctx_.regular, px, code_warning ? col::warn : col::text2, ImVec2(lx + isz + ctx_.u(14.0F), sy), l.c_str()); sy += line_h; }
    y = std::max(sy, y + isz) + ctx_.u(12.0F);
  } else {
    draw_text(dl, ctx_.bold, ctx_.u(16.0F), col::text, ImVec2(lx, y), ellipsize(ctx_.bold, ctx_.u(16.0F), inner, modal_.title).c_str());
    y += ctx_.u(30.0F);
    for (const auto &l : msg_lines) { draw_text(dl, ctx_.regular, px, col::text2, ImVec2(lx, y), l.c_str()); y += line_h; }
  }
  if (!cats.empty()) {
    for (const auto &c : cats) {
      const ImVec2 r0(lx, y), r1(lx + inner, y + ctx_.u(24.0F));
      dl->AddRectFilled(r0, r1, rgba(12, 28, 62), ctx_.u(4.0F));
      icon_image(dl, ctx_.icon("check"), ImVec2(r0.x + ctx_.u(8.0F), r0.y + ctx_.u(4.0F)), ctx_.u(16.0F), col::btn_top);
      draw_text(dl, ctx_.regular, px, col::text, ImVec2(r0.x + ctx_.u(32.0F), r0.y + ctx_.u(5.0F)), c.first.c_str());
      const std::string sz = format_bytes(c.second);
      draw_text(dl, ctx_.regular, px, col::text2, ImVec2(r1.x - ctx_.u(10.0F) - text_width(ctx_.regular, px, sz.c_str()), r0.y + ctx_.u(5.0F)), sz.c_str());
      y += ctx_.u(26.0F);
    }
    y += ctx_.u(14.0F);
  }
  const auto draw_notes = [&] {
    if (install_sheet) { draw_text(dl, ctx_.bold, px, col::text, ImVec2(lx, y), "Before you add it"); y += ctx_.u(26.0F); }
    for (const auto &l : note_lines) { draw_text(dl, ctx_.regular, ctx_.u(install_sheet ? 12.0F : 11.5F), l.second, ImVec2(lx, y), l.first.c_str()); y += l.first.empty() ? ctx_.u(5.0F) : note_step; }
  };
  const auto draw_keeps = [&] {
  if (!keeps.empty()) {
    draw_text(dl, ctx_.bold, px, col::text, ImVec2(lx, y), install_sheet ? "Never changed:" : "Not removed:");
    y += ctx_.u(26.0F);
    for (const auto &k : keeps) {
      icon_image(dl, ctx_.icon("check"), ImVec2(lx + ctx_.u(2.0F), y - ctx_.u(1.0F)), ctx_.u(15.0F), col::ok);
      draw_text(dl, ctx_.regular, ctx_.u(12.0F), col::text2, ImVec2(lx + ctx_.u(24.0F), y), k.c_str());
      y += ctx_.u(21.0F);
    }
  }
  };
  if (install_sheet) {
    if (modal_.carry.any()) {   // ADR 0414: the one choice on this sheet, so it comes first
      ImGui::SetCursorScreenPos(ImVec2(lx, y));
      checkbox(ctx_, "mod_carry", ("Copy " + save_carry_text(modal_.carry) + " from version " + modal_.carry.version).c_str(), &modal_.carry_on);
      y += ctx_.u(24.0F);
      if (modal_.carry.states != 0) draw_text(dl, ctx_.regular, ctx_.u(11.5F), col::dim, ImVec2(lx + ctx_.u(26.0F), y), "A save state that does not fit the new version stays usable in the old one.");
      y += ctx_.u(carry_height - 24.0F);
    }
    draw_notes();
    if (!modal_.details.empty()) {
      ImGui::SetCursorScreenPos(ImVec2(lx, y));
      if (button(ctx_, "mod_details", modal_.show_details ? "Hide technical details" : "Technical details", ImVec2(ctx_.u(190.0F), ctx_.u(28.0F)), Style::ghost)) modal_.show_details = !modal_.show_details;
      y += ctx_.u(38.0F);
    }
    draw_keeps();
  } else { draw_keeps(); draw_notes(); }
  y += ctx_.u(6.0F);
  if (modal_.kind == Modal::Kind::remove_entries) { ImGui::SetCursorScreenPos(ImVec2(lx, y)); checkbox(ctx_, "mod_cache", "Also delete their generated build folders", &modal_.delete_cache); y += ctx_.u(34.0F); }
  if (modal_.kind == Modal::Kind::remove_patch) { ImGui::SetCursorScreenPos(ImVec2(lx, y)); checkbox(ctx_, "mod_cache", "Also delete this mod's installed build (generated files only)", &modal_.delete_cache); y += ctx_.u(34.0F); }
  if (is_plan && modal_.plan.kind == PlanKind::failed_partial) { ImGui::SetCursorScreenPos(ImVec2(lx, y)); checkbox(ctx_, "mod_logs", "Keep build.log and status.json of failed builds", &modal_.keep_logs); y += ctx_.u(34.0F); }
  if (is_plan) {
    draw_text(dl, ctx_.bold, ctx_.u(13.0F), col::text2, ImVec2(lx, y + ctx_.u(10.0F)), "Total space to free:");
    const std::string total = format_bytes(modal_.plan.bytes);
    const float tpx = ctx_.u(26.0F);
    draw_text(dl, ctx_.bold, tpx, col::info, ImVec2(lx + inner - text_width(ctx_.bold, tpx, total.c_str()), y), total.c_str());
    y += ctx_.u(46.0F);
  }
  ImGui::SetCursorScreenPos(ImVec2(lx, y));
  ImGui::Dummy(ImVec2(inner, ctx_.u(8.0F)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
  const float bw = (inner - ctx_.u(12.0F)) * 0.5F, bh = ctx_.u(38.0F), by = b.y - ctx_.u(24.0F) - bh;
  bool confirm = false, cancel = false;
  if (modal_.kind != Modal::Kind::message) {
    const bool primary_confirm = modal_.kind == Modal::Kind::restore_defaults || modal_.kind == Modal::Kind::install_patch || modal_.kind == Modal::Kind::import_saves;
    const char *confirm_label = is_plan ? "Remove Files" : modal_.kind == Modal::Kind::import_saves ? (modal_.saves.step == scd::SaveImport::needs_replace || modal_.cartridge == scd::CartridgeImport::needs_replace ? "Keep and replace" : "Copy saves") : (modal_.kind == Modal::Kind::restore_defaults ? "Restore" : (modal_.kind == Modal::Kind::install_patch ? (modal_.code_bearing ? "Approve and add" : "Add mod") : "Remove"));
    ImGui::SetCursorScreenPos(ImVec2(lx, by));
    cancel = button(ctx_, "mod_cancel", "Cancel", ImVec2(bw, bh), Style::secondary);
    ImGui::SetCursorScreenPos(ImVec2(lx + bw + ctx_.u(12.0F), by));
    confirm = button(ctx_, "mod_ok", confirm_label, ImVec2(bw, bh), primary_confirm ? Style::primary : Style::danger, !is_plan || !modal_.plan.items.empty(), primary_confirm ? nullptr : ctx_.icon("trash"));
  } else {
    ImGui::SetCursorScreenPos(ImVec2(b.x - ctx_.u(24.0F) - ctx_.u(150.0F), by));
    const bool again = !modal_.retry_id.empty();
    cancel = button(ctx_, "mod_ok", again ? "Close" : "OK", ImVec2(ctx_.u(150.0F), bh), again ? Style::secondary : Style::primary);
    if (again) {
      ImGui::SetCursorScreenPos(ImVec2(b.x - ctx_.u(24.0F) - ctx_.u(312.0F), by));
      if (button(ctx_, "mod_retry", "Try again", ImVec2(ctx_.u(150.0F), bh), Style::primary, true, ctx_.icon("reset"))) {
        const std::string id = modal_.retry_id;
        modal_ = Modal{};
        ImGui::End();
        request_build(id);
        return;
      }
    }
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) cancel = true;  // Esc / East: back out
  ImGui::End();
  if (confirm) {
    const Modal m = modal_;
    modal_ = Modal{};
    if (m.kind == Modal::Kind::plan) {
      Plan plan = m.plan;
      if (plan.kind == PlanKind::failed_partial) plan = plan_failed_partial(report_, m.keep_logs, busy_);
      run_plan(plan);
    } else if (m.kind == Modal::Kind::remove_entries) {
      if (m.delete_cache) run_plan(plan_remove_from_library(report_, m.ids, true, busy_));
      else {
        for (const auto &id : m.ids) { catalog_.remove(id); selected_.erase(id); storage_selected_.erase(id); if (detail_id_ == id) page_ = Page::library; }
        save_catalog();
        request_status_refresh();
        request_scan();
        toast("Removed " + std::to_string(m.ids.size()) + " game(s) from the library.");
      }
    } else if (m.kind == Modal::Kind::clear_library) {
      const std::size_t n = catalog_.entries().size();
      catalog_.entries().clear();
      selected_.clear(); storage_selected_.clear();
      save_catalog();
      request_status_refresh();
      request_scan();
      page_ = Page::library;
      toast("Library cleared (" + std::to_string(n) + " entries). Builds and ROMs were not touched.");
    } else if (m.kind == Modal::Kind::install_patch) {
      patch_install_from_sheet(m);
    } else if (m.kind == Modal::Kind::import_saves) {
      scd_import_saves_confirmed(m);
    } else if (m.kind == Modal::Kind::remove_patch) {
      patch_remove_confirmed(m);
    } else if (m.kind == Modal::Kind::restore_defaults) {
      restore_launcher_defaults();
    }
  } else if (cancel) {
    if (modal_.kind == Modal::Kind::install_patch) trace(modal_.code_bearing ? "patch=declined_approval" : "patch=declined");   // nothing was installed or approved
    if (modal_.kind == Modal::Kind::import_saves) trace("scd=saves_declined");
    modal_ = Modal{};
  }
}

// The confirmed "Restore launcher defaults" (Settings). ADR 0348: the default has the official catalog ON (no opt-out stored), so a restore turns it back on.
void App::restore_launcher_defaults() {
  const bool legacy_marker = settings_.intermediates_choice_made;
  const bool catalog_was_off = !catalog_enabled();
  settings_ = default_launcher_settings();
  settings_.intermediates_choice_made = legacy_marker;  // a legacy record of an earlier release's question: preserved verbatim, never read
  save_settings();
  if (catalog_was_off) trace("catalog=enabled");
  toast("Launcher preferences restored.");
}

} // namespace launcher
