// ADR 0404: what the launcher says by itself. Once a day it reads the number of the latest Segarecomp release and refreshes the official mod list; each has its own
// switch in Settings and off means no request. A newer version is a notice with a link: nothing is downloaded, installed or started. The mod list goes through
// app_catalog.cpp's ordinary refresh.

#include "app.hpp"

#include "app_helpers.hpp"

#include <algorithm>
#include <chrono>

using namespace ui;

namespace launcher {

using namespace uih;

bool App::automation_offline() const {
  return SDL_getenv("SEGARECOMP_CATALOG_FIXTURE") == nullptr && (!script_.empty() || autoplay_ || !shot_path_.empty());
}

void App::check_version_now() {
  if (version_job_.valid()) return;
  version_asked_ = true;
  version_note_ = "Checking...";
  news_.version_checked = 0;
  news_polled_ = 0;
}

void App::poll_news() {
  if (version_job_.valid() && version_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const std::string found = version_job_.get();
    news_.version_checked = now_seconds();
    if (!found.empty()) news_.latest = found;
    if (version_asked_) version_note_ = found.empty() ? "Could not check. Are you online?" : news::newer_known(news_, remote::running_product_version()) ? "" : "You have the newest version.";
    version_asked_ = false;
    (void)news::save(news_, news_file_);
    trace(found.empty() ? "news=version_unknown" : "news=version " + found);
  }
  const Uint64 now = SDL_GetTicks();
  if (news_polled_ != 0 && now - news_polled_ < 60000) return;
  // A script, screenshot or autoplay run looks only when it says so: the requests its test counts are its own.
  if (!version_asked_ && (automation_offline() || ((!script_.empty() || autoplay_ || !shot_path_.empty()) && SDL_getenv("SEGARECOMP_NEWS_CHECK") == nullptr))) return;
  news_polled_ = now;
  if (data_move_running() || restart_needed_for_move() || catalog_.read_only()) return;
  if ((version_asked_ || !settings_.update_check_disabled) && !version_job_.valid() && news::due(news_.version_checked, now_seconds()))
    version_job_ = std::async(std::launch::async, [dir = catalog_work_dir(), transport = catalog_transport(), progress = &version_progress_] { return news::fetch_latest(dir, transport, *progress); });
  if (catalog_enabled() && news::due(news_.mods_checked, now_seconds()) && catalog_block().empty() && !catalog_job_.valid() && !download_job_.valid() && download_handover_.empty()) {
    load_saved_catalog();
    catalog_auto_attempted_ = true;
    trace("catalog=daily_refresh");
    catalog_refresh();
    news_.mods_checked = now_seconds();   // also when it fails: the next look is tomorrow's, or the player's
    (void)news::save(news_, news_file_);
  }
}

void App::catalog_news(const std::vector<remote::Entry> &before) {
  if (!news_.mods_known) {   // the first list (or the first one since this exists): what was already offered is not news
    for (const auto &e : before.empty() ? online_.catalog.entries : before) news_.seen.insert(e.package_identity);
    news_.mods_known = true;
  }
  news_.mods_checked = now_seconds();
  (void)news::save(news_, news_file_);
  offer_counts_.clear();
  mod_news_at_ = 0;
  if (page_ == Page::catalog) return;   // the player is looking at it
  std::string game;
  int fresh = 0;
  for (const auto &entry : catalog_.entries())
    for (const remote::Entry *offer : catalog_offers(entry))
      if (is_new_mod(*offer) && std::none_of(before.begin(), before.end(), [&](const remote::Entry &e) { return e.package_identity == offer->package_identity; })) { ++fresh; game = entry.title(); }
  if (fresh == 1) toast("New mod for " + game + ". See Mods.");
  else if (fresh > 1) toast(std::to_string(fresh) + " new mods for your games. See Mods.");
  if (fresh > 0) trace("news=mods " + std::to_string(fresh));
}

void App::mark_mods_seen() {
  if (!online_.catalog.ok) return;
  std::size_t before = news_.seen.size();
  for (const auto &e : online_.catalog.entries) news_.seen.insert(e.package_identity);
  if (before == news_.seen.size() && news_.mods_known) return;
  news_.mods_known = true;
  mod_news_at_ = 0;
  (void)news::save(news_, news_file_);
}

int App::mod_news_count() const {
  const Uint64 now = SDL_GetTicks();
  if (mod_news_at_ != 0 && now - mod_news_at_ < 1000) return mod_news_;
  mod_news_at_ = std::max<Uint64>(now, 1);
  mod_news_ = 0;
  if (!catalog_enabled() || !online_.catalog.ok || !news_.mods_known) return 0;
  std::set<std::string> ids;
  for (const auto &entry : catalog_.entries())
    for (const remote::Entry *offer : catalog_offers(entry))
      if (is_new_mod(*offer)) ids.insert(offer->package_identity);
  mod_news_ = static_cast<int>(ids.size());
  return mod_news_;
}

void App::draw_version_notice(float w) {
  if (settings_.update_check_disabled || !news::version_notice(news_, remote::running_product_version())) return;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 a = ImGui::GetCursorScreenPos();
  const float h = ctx_.u(48.0F), bh = ctx_.u(30.0F), close = ctx_.u(30.0F), bw = ctx_.u(150.0F), px = ctx_.u(type::body);
  const ImVec2 b(a.x + w, a.y + h);
  dl->AddRectFilled(a, b, rgba(14, 44, 104, 235), ctx_.u(rad::panel));
  dl->AddRect(a, b, col::btn_top, ctx_.u(rad::panel), 0, std::max(1.0F, ctx_.u(1.2F)));
  const float text_x = a.x + ctx_.u(14.0F), text_w = b.x - bw - close - ctx_.u(32.0F) - text_x;
  const std::string text = "Segarecomp " + news_.latest + " is out" + (text_w > ctx_.u(300.0F) ? std::string(". You have ") + remote::running_product_version() + "." : std::string());
  draw_text(dl, ctx_.bold, px, col::text, ImVec2(text_x, a.y + (h - px) * 0.5F - px * 0.08F), ellipsize(ctx_.bold, px, text_w, text).c_str());
  ImGui::SetCursorScreenPos(ImVec2(b.x - bw - close - ctx_.u(18.0F), a.y + (h - bh) * 0.5F));
  if (button(ctx_, "version_get", "See what's new", ImVec2(bw, bh), Style::primary)) SDL_OpenURL(news::release_page(news_.latest).c_str());
  ImGui::SetCursorScreenPos(ImVec2(b.x - close - ctx_.u(8.0F), a.y + (h - close) * 0.5F));
  if (icon_button(ctx_, "version_close", ctx_.icon("close"), close, false, true, "Hide until the next version")) {
    news_.dismissed = news_.latest;
    (void)news::save(news_, news_file_);
    trace("news=version_dismissed");
  }
  ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + ctx_.u(10.0F)));
  ImGui::Dummy(ImVec2(w, 0.0F));
}

}  // namespace launcher
