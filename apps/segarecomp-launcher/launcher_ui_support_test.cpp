// Covers, Libretro candidate naming and launcher settings: hostile and offline-safe. No window, no network.

#include "cover_download.hpp"
#include "covers.hpp"
#include "launcher_core.hpp"
#include "launcher_news.hpp"
#include "launcher_settings.hpp"
#include "library_catalog.hpp"
#include "library_view.hpp"
#include "pixel_assets.hpp"
#include "rom_zip.hpp"
#include "segarecomp/sha256.hpp"

#include <SDL3/SDL.h>

#include "zlib.h"  // the vendored deflate subset: the test builds real deflated archives

#if defined(_WIN32)
#include <crtdbg.h>
#include <stdlib.h>
#endif

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0;
// Progress on stderr (unbuffered): a hang or crash in CI then names the step it happened in.
void step(const std::string &what) { std::cerr << "step: " << what << std::endl; }
void expect(bool ok, const std::string &what) {
  if (!ok) { ++failures; std::cerr << "FAIL: " << what << "\n"; }
}
void spit(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
std::string slurp(const fs::path &p) { std::ifstream in(p, std::ios::binary); std::ostringstream o; o << in.rdbuf(); return o.str(); }

void put16(std::string &s, unsigned v) { s.push_back(static_cast<char>(v & 0xFFU)); s.push_back(static_cast<char>((v >> 8U) & 0xFFU)); }
void put32(std::string &s, std::size_t v) { put16(s, static_cast<unsigned>(v & 0xFFFFU)); put16(s, static_cast<unsigned>((v >> 16U) & 0xFFFFU)); }

// One archive member. `declared` overrides the uncompressed size written in the headers (0: the real size); `cut` drops bytes from the end of
// the stored body (a truncated stream); `crc_delta` corrupts the recorded CRC-32.
struct ZipFile { std::string name, data; bool deflate = false; unsigned flags = 0; unsigned method_override = 0xFFFF; long crc_delta = 0; std::size_t declared = 0; std::size_t cut = 0; };

std::string raw_deflate(const std::string &data) {
  z_stream z{};
  deflateInit2(&z, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
  std::string out(deflateBound(&z, static_cast<uLong>(data.size())) + 64, '\0');
  z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.data()));
  z.avail_in = static_cast<uInt>(data.size());
  z.next_out = reinterpret_cast<Bytef *>(out.data());
  z.avail_out = static_cast<uInt>(out.size());
  deflate(&z, Z_FINISH);
  out.resize(z.total_out);
  deflateEnd(&z);
  return out;
}

// A classic zip archive written byte by byte (local headers, central directory, end record).
std::string make_zip(const std::vector<ZipFile> &files) {
  std::string zip, cd;
  for (const auto &f : files) {
    std::string body = f.deflate ? raw_deflate(f.data) : f.data;
    body.resize(body.size() - std::min(f.cut, body.size()));
    const std::size_t usize = f.declared != 0 ? f.declared : f.data.size();
    const std::size_t crc = (static_cast<std::size_t>(crc32(0, reinterpret_cast<const Bytef *>(f.data.data()), static_cast<uInt>(f.data.size()))) + static_cast<std::size_t>(f.crc_delta)) & 0xFFFFFFFFU;
    const unsigned method = f.method_override != 0xFFFF ? f.method_override : (f.deflate ? 8U : 0U);
    const std::size_t offset = zip.size();
    std::string local;
    put32(local, 0x04034b50U); put16(local, 20); put16(local, f.flags); put16(local, method); put16(local, 0); put16(local, 0);
    put32(local, crc); put32(local, body.size()); put32(local, usize); put16(local, static_cast<unsigned>(f.name.size())); put16(local, 0);
    zip += local + f.name + body;
    put32(cd, 0x02014b50U); put16(cd, 20); put16(cd, 20); put16(cd, f.flags); put16(cd, method); put16(cd, 0); put16(cd, 0);
    put32(cd, crc); put32(cd, body.size()); put32(cd, usize); put16(cd, static_cast<unsigned>(f.name.size())); put16(cd, 0); put16(cd, 0);
    put16(cd, 0); put16(cd, 0); put32(cd, 0); put32(cd, offset);
    cd += f.name;
  }
  const std::size_t cd_offset = zip.size();
  zip += cd;
  put32(zip, 0x06054b50U); put16(zip, 0); put16(zip, 0); put16(zip, static_cast<unsigned>(files.size())); put16(zip, static_cast<unsigned>(files.size()));
  put32(zip, cd.size()); put32(zip, cd_offset); put16(zip, 0);
  return zip;
}

// A valid 1x1 PNG (too small for a cover).
const unsigned char tiny_png[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                  0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
                                  0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99, 0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
}

int run_tests() {
#if defined(_WIN32)
  // Debug CRT: report assertions and abort() on stderr and exit, instead of a modal dialog that blocks until the CTest timeout.
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  for (const int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
    _CrtSetReportMode(type, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    (void)type;  // the two calls are empty macros without the debug CRT
  }
#endif
  const fs::path dir = fs::temp_directory_path() / "segarecomp_ui_support_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const fs::path covers = dir / "library" / "covers";
  const std::string sha(64, 'a');
  const fs::path good = asset_path("icon-drop.png");  // a real PNG shipped with the launcher

  expect(fs::is_regular_file(good), "a shipped PNG asset exists");
  step("a valid image is validated and copied; the original is untou");
  {  // a valid image is validated and copied; the original is untouched
    const std::string before = slurp(good);
    const CoverImport r = import_cover(good, covers, sha);
    expect(r.ok && r.file_name == sha + ".png" && fs::is_regular_file(covers / r.file_name), "a valid PNG is stored under the game's digest");
    expect(slurp(good) == before && slurp(covers / r.file_name) == before, "the original is untouched and the copy is byte-exact");
    expect(existing_cover_for(covers, sha) == sha + ".png", "the stored cover is found again by digest (re-import re-associates it)");
    expect(!fs::exists(covers / (sha + ".png.tmp")), "no temporary file is left behind");
  }
  step("invalid images are refused with a plain reason and never sto");
  {  // invalid images are refused with a plain reason and never stored
    spit(dir / "not_image.png", "this is not an image");
    spit(dir / "truncated.png", slurp(good).substr(0, 60));
    spit(dir / "tiny.png", std::string(reinterpret_cast<const char *>(tiny_png), sizeof tiny_png));
    spit(dir / "fake_jpeg.jpg", std::string("\xFF\xD8\xFF\xE0", 4) + std::string(100, 'x'));
    spit(dir / "huge.png", std::string("\x89PNG\r\n\x1a\n", 8) + std::string(3U << 20U, 'x'));
    const std::string other(64, 'b');
    for (const char *name : {"not_image.png", "truncated.png", "tiny.png", "fake_jpeg.jpg", "huge.png", "missing.png"}) {
      const CoverImport r = import_cover(dir / name, covers, other);
      expect(!r.ok && !r.error.empty(), std::string("refused: ") + name);
    }
    expect(existing_cover_for(covers, other).empty(), "nothing is stored for a refused image");
    expect(!import_cover(good, covers, "../../escape").ok, "a hostile identity is refused");
  }
  step("cover removal only touches plain files with a bare name");
  {  // cover removal only touches plain files with a bare name
    spit(covers / "x.png", "x");
    spit(dir / "outside.txt", "keep");
    expect(!remove_cover_file(covers, "../../outside.txt") && fs::exists(dir / "outside.txt"), "traversal is refused");
    expect(!remove_cover_file(covers, "") && !remove_cover_file(covers, "..") && !remove_cover_file(covers, "sub/x.png"), "non-bare names are refused");
    std::error_code ec;
    fs::create_symlink(dir / "outside.txt", covers / "link.png", ec);
    if (!ec) expect(!remove_cover_file(covers, "link.png") && fs::exists(dir / "outside.txt"), "a symlink is never followed or deleted");
    expect(remove_cover_file(covers, "x.png") && !fs::exists(covers / "x.png"), "a plain cover file is removed");
  }
  step("Libretro naming");
  {  // Libretro naming: system trees and https URLs
    expect(libretro_system_dir("genesis") == "Sega - Mega Drive - Genesis" && libretro_system_dir("master-system") == "Sega - Master System - Mark III" && libretro_system_dir("sega-cd") == "Sega - Mega-CD - Sega CD" && libretro_system_dir("saturn") == "Sega - Saturn" && libretro_system_dir("dreamcast") == "Sega - Dreamcast" && libretro_system_dir("jupiter").empty(), "system trees");
    expect(libretro_candidate_url("genesis", "Fictional Game (USA)") == "https://thumbnails.libretro.com/Sega%20-%20Mega%20Drive%20-%20Genesis/Named_Boxarts/Fictional%20Game%20%28USA%29.png", "percent-encoded https URL");
    expect(libretro_candidate_url("jupiter", "x").empty() && libretro_candidate_url("genesis", "").empty(), "unusable inputs give no URL");
    expect(libretro_candidate_url("genesis", "a b").rfind("https://", 0) == 0, "only https is ever produced");
    expect(libretro_safe_name("A&B*C/D:E`F<G>H?I\\J|K") == "A_B_C_D_E_F_G_H_I_J_K", "Libretro's reserved characters become '_'");
  }
  step("Libretro candidates");
  {  // Libretro candidates: ROM file names first, Title Case for upper-case headers, multi-region tags in the user's order
    CoverQuery q{"genesis", {"FICTIONAL  RACER II", "Fictional Racer: Turbo"}, {"/roms/Fictional Racer II (USA, Europe) (Rev 1).md", "/lib/roms/" + std::string(64, 'a') + ".md"}, {"Europe", "USA"}};
    const auto names = libretro_cover_candidates(q);
    expect(!names.empty() && names[0] == "Fictional Racer II (USA, Europe) (Rev 1)", "a tagged No-Intro file name is tried first, exactly");
    expect(std::none_of(names.begin(), names.end(), [](const std::string &n) { return n.find("aaaaaaaa") != std::string::npos; }), "extracted copies (digest names) are never used as titles");
    expect(std::find(names.begin(), names.end(), "Fictional Racer II (USA, Europe)") != names.end(), "the tag-less file name gets region tags too");
    const auto at = [&](const std::string &n) { return std::find(names.begin(), names.end(), n) - names.begin(); };
    expect(at("Fictional Racer II (Europe)") < at("Fictional Racer II (USA)"), "preferred region order: Europe before USA");
    expect(at("Fictional Racer II (USA, Europe)") < at("Fictional Racer II (Japan)"), "multi-region tags are tried before other regions");
    expect(std::find(names.begin(), names.end(), "Fictional Racer_ Turbo (USA, Europe)") != names.end(), "titles are safe-named");
    expect(names.size() <= 24 && std::set<std::string>(names.begin(), names.end()).size() == names.size(), "bounded and unique");
    CoverQuery caps{"genesis", {"SPACE   PILOT"}, {}, {"USA"}};
    const auto cn = libretro_cover_candidates(caps);
    expect(!cn.empty() && cn[0] == "Space Pilot (USA, Europe)", "an upper-case header title becomes Title Case: " + (cn.empty() ? std::string() : cn[0]));
    expect(std::find(cn.begin(), cn.end(), "SPACE PILOT (USA)") != cn.end(), "the title as written is still tried");
    const auto minor = libretro_cover_candidates(CoverQuery{"genesis", {"THE STREETS OF THE CITY 2"}, {}, {"USA"}});
    expect(minor.size() >= 2 && minor[0] == "The Streets of the City 2 (USA, Europe)" && minor[1] == "The Streets Of The City 2 (USA, Europe)", "both No-Intro capitalisations of minor words are tried");
    expect(libretro_cover_candidates(CoverQuery{"genesis", {""}, {}, {"USA"}}).empty(), "no title, no candidate");
  }
  step("Libretro directory listing and name picking (offline");
  {  // Libretro directory listing and name picking (offline: a synthetic listing)
    const std::string html = "<html><body><a href=\"../\">../</a>\n<a href=\"Space%20Pilot%20%28Japan%29.png\">x</a>\n"
                             "<a href=\"Space%20Pilot%20%28USA%2C%20Europe%29%20%28Beta%29.png\">x</a>\n<a href=\"Space%20Pilot%20%28Europe%29.png\">x</a>\n"
                             "<a href=\"Lion%20Tale%2C%20The%20%28World%29.png\">x</a>\n<a href=\"Hero%20_%20Sidekick%20%28USA%29.png\">x</a>\n"
                             "<a href=\"Tom%20&amp;%20Co%20%28USA%29.png\">x</a>\n<a href=\"sub/Nested.png\">x</a>\n<a href=\"notes.txt\">x</a></body></html>";
    const auto listing = parse_libretro_listing(html);
    expect(listing.size() == 6 && listing[0] == "Space Pilot (Japan)" && listing[5] == "Tom & Co (USA)", "png entries of this folder, percent- and entity-decoded");
    expect(libretro_base_key("Lion Tale, The (World)") == libretro_base_key("THE LION TALE") && libretro_base_key("Hero _ Sidekick (USA)") == libretro_base_key("Hero and Sidekick"),
           "base keys ignore case, tags, trailing articles and '&'");
    expect(pick_libretro_name(CoverQuery{"genesis", {"SPACE PILOT"}, {}, {"Europe"}}, listing) == "Space Pilot (Europe)", "an exact candidate wins");
    expect(pick_libretro_name(CoverQuery{"genesis", {"SPACE-PILOT"}, {}, {"USA", "Europe", "Japan"}}, listing) == "Space Pilot (Europe)", "fuzzy match: a release before a beta, then region preference");
    expect(pick_libretro_name(CoverQuery{"genesis", {"SPACE-PILOT"}, {}, {"Japan", "USA"}}, listing) == "Space Pilot (Japan)", "the user's region order decides");
    expect(pick_libretro_name(CoverQuery{"genesis", {"THE LION TALE"}, {}, {"USA"}}, listing) == "Lion Tale, The (World)", "No-Intro article order is matched");
    expect(pick_libretro_name(CoverQuery{"genesis", {"Hero & Sidekick"}, {}, {"USA"}}, listing) == "Hero _ Sidekick (USA)", "'&' titles match their '_' thumbnails");
    expect(pick_libretro_name(CoverQuery{"genesis", {"Unknown Game"}, {}, {"USA"}}, listing).empty(), "no match is no guess");
  }
  step("the download sequence, with a fake transport");
  {  // the download sequence, with a fake transport: listing first, official host before the mirror, unreachable or emptied hosts skipped
    const fs::path work = dir / "cover-work";
    std::vector<std::string> calls;
    std::map<std::string, int> answers;
    const HttpGet fake = [&](const std::string &url, const fs::path &out) {
      calls.push_back(url);
      expect(url.rfind("https://", 0) == 0, "only https is requested: " + url);
      const auto it = answers.find(url);
      const int r = it == answers.end() ? 1 : it->second;
      if (r == 0) spit(out, url.back() == '/' ? "<a href=\"Space%20Pilot%20%28Europe%29.png\">" : "PNG");
      return r;
    };
    const std::string listing_url = "https://thumbnails.libretro.com/Sega%20-%20Mega%20Drive%20-%20Genesis/Named_Boxarts/";
    const std::string official = listing_url + "Space%20Pilot%20%28Europe%29.png";
    const std::string mirror = "https://raw.githubusercontent.com/libretro-thumbnails/Sega_-_Mega_Drive_-_Genesis/master/Named_Boxarts/Space%20Pilot%20%28Europe%29.png";
    const CoverQuery q{"genesis", {"SPACE PILOT"}, {}, {"Europe"}};
    answers = {{listing_url, 0}, {official, 0}};
    CoverFetch f = fetch_libretro_cover(q, work, fake);
    expect(f.ok && f.used_index && f.matched_name == "Space Pilot (Europe)" && f.source == "thumbnails.libretro.com" && slurp(f.image) == "PNG", "listing match downloaded from Libretro: " + f.error);
    expect(calls.size() == 2 && calls[0] == listing_url && calls[1] == official, "one listing request, one image request");
    expect(fs::exists(work / "libretro-genesis.txt") && !fs::exists(work / "listing.html"), "the listing is cached, the page is not kept");
    calls.clear();
    answers = {{official, 2}, {mirror, 0}};
    f = fetch_libretro_cover(q, work, fake);
    expect(f.ok && f.used_index && f.source.find("raw.githubusercontent.com") == 0, "cached listing reused; unreachable Libretro falls back to the mirror");
    expect(calls.size() == 2 && calls[0] == official && calls[1] == mirror, "no second listing request within a week");
    calls.clear();
    answers = {{official, 1}, {mirror, 0}};
    f = fetch_libretro_cover(q, work, fake);
    expect(f.ok && calls.size() == 2 && calls[1] == mirror, "a 404 from Libretro is not final either: the mirror is asked");
    calls.clear();
    answers = {{official, 1}, {mirror, 1}};
    f = fetch_libretro_cover(q, work, fake);
    expect(!f.ok && !f.unreachable && calls.size() == 2 && !fs::exists(work / "download.img") && f.error.find("No Libretro box art") == 0, "neither host has it: said as such, no file left: " + f.error);
    // Libretro's host serving an empty index and a 404 for every image (December 2026): one request there, then everything comes from the mirror
    const std::string github = "https://api.github.com/repos/libretro-thumbnails/Sega_-_Mega_Drive_-_Genesis/git/trees/master:Named_Boxarts";
    const std::string raw = "https://raw.githubusercontent.com/libretro-thumbnails/Sega_-_Mega_Drive_-_Genesis/master/Named_Boxarts/";
    {
      calls.clear();
      fs::remove(work / "libretro-genesis.txt");
      std::map<std::string, std::string> bodies = {{listing_url, "<html><h1>Index of /</h1></html>"},
          {github, "{\"tree\":[{\"path\":\"Lion Tale, The (World).png\",\"type\":\"blob\"},{\"path\":\"old\",\"type\":\"tree\"},{\"path\":\"Space Pilot (Europe).png\",\"type\":\"blob\"}]}"},
          {raw + "Lion%20Tale%2C%20The%20%28World%29.png", "Lion Tale, The (USA).png"}, {raw + "Lion%20Tale%2C%20The%20%28USA%29.png", "PNG"}};
      const HttpGet emptied = [&](const std::string &url, const fs::path &out) {
        calls.push_back(url);
        const auto it = bodies.find(url);
        if (it == bodies.end()) return 1;
        spit(out, it->second);
        return 0;
      };
      f = fetch_libretro_cover(CoverQuery{"genesis", {"THE LION TALE"}, {"liontale.md"}, {"USA"}}, work, emptied);
      expect(f.ok && f.used_index && f.matched_name == "Lion Tale, The (World)" && slurp(f.image) == "PNG", "the mirror's own listing finds the name, and a linked image is followed: " + f.error);
      expect(calls.size() == 4 && std::count_if(calls.begin(), calls.end(), [](const std::string &u) { return u.find("thumbnails.libretro.com") != std::string::npos; }) == 1, "one request to the emptied host, three to the mirror");
      calls.clear();
      expect(fetch_libretro_cover(CoverQuery{"genesis", {"SPACE PILOT"}, {}, {"Europe"}}, work, emptied).ok == false && calls.size() == 2, "the next game reuses the saved listing");
      calls.clear();
      fs::remove(work / "libretro-genesis.txt");
      bodies.erase(github);   // GitHub's request limit: no listing at all, so the likely names are tried on the mirror alone
      f = fetch_libretro_cover(CoverQuery{"genesis", {"THE LION TALE"}, {"liontale.md"}, {"USA"}}, work, emptied);
      expect(f.ok && !f.used_index && f.matched_name == "Lion Tale, The (World)", "an article written last is among the names tried: " + f.error);
      expect(calls.size() <= 26 && std::count_if(calls.begin(), calls.end(), [](const std::string &u) { return u.find("thumbnails.libretro.com") != std::string::npos; }) == 1, "no name is asked of the emptied host");
    }
    calls.clear();
    fs::remove(work / "libretro-genesis.txt");
    answers = {};  // no listing anywhere: candidate probing; every name 404
    f = fetch_libretro_cover(q, work, fake);
    expect(!f.ok && !f.used_index && calls.size() == 2 + libretro_cover_candidates(q).size() && f.error.find("No Libretro box art") == 0, "probing tries each candidate once");
    calls.clear();
    answers = {{listing_url, 2}, {github, 2}};
    for (const auto &name : libretro_cover_candidates(q)) answers[listing_url + percent_encode(name) + ".png"] = 2;
    answers[raw + percent_encode(libretro_cover_candidates(q)[2]) + ".png"] = 0;
    f = fetch_libretro_cover(q, work, fake);
    expect(f.ok && !f.used_index && f.matched_name == libretro_cover_candidates(q)[2] && calls.size() == 2 + 1 + 3, "Libretro unreachable: asked once, then the mirror probes in order");
    calls.clear();
    const HttpGet down = [&](const std::string &url, const fs::path &) { calls.push_back(url); return 2; };
    f = fetch_libretro_cover(q, work, down);
    expect(!f.ok && f.unreachable && calls.size() == 4 && f.error.find("could not be reached") != std::string::npos, "both hosts down: four requests, then a plain reason");
    expect(!fetch_libretro_cover(CoverQuery{"jupiter", {"X"}, {}, {}}, work, down).ok, "unknown platform refused");
    {  // SEG-109-T004: the same Libretro workflow serves a Sega CD game: its own thumbnail tree, matched by title / CUE file name, listing cached per platform
      std::vector<std::string> scd_calls;
      const std::string scd_listing = "https://thumbnails.libretro.com/Sega%20-%20Mega-CD%20-%20Sega%20CD/Named_Boxarts/";
      const HttpGet scd_fake = [&](const std::string &url, const fs::path &out) {
        scd_calls.push_back(url);
        if (url == scd_listing) { spit(out, "<a href=\"Sample%20Disc%20%28USA%29.png\">"); return 0; }
        if (url == scd_listing + "Sample%20Disc%20%28USA%29.png") { spit(out, "PNG"); return 0; }
        return 1;
      };
      const CoverFetch scd = fetch_libretro_cover(CoverQuery{"sega-cd", {"Sample Disc"}, {"Sample Disc (USA).cue"}, {"USA"}}, work, scd_fake);
      expect(scd.ok && scd.matched_name == "Sample Disc (USA)" && slurp(scd.image) == "PNG" && scd_calls.size() == 2 && fs::exists(work / "libretro-sega-cd.txt"), "a Sega CD cover is matched in its own Libretro tree: " + scd.error);
    }
    fs::remove_all(work);
  }
  step("launcher settings");
  {  // launcher settings: defaults, round trip, damaged file, clamps
    const fs::path file = dir / "library" / "launcher-settings.json";
    LauncherSettings d = load_launcher_settings(file);
    expect(d.view == "grid" && d.sort == "last_played" && d.cleanup.mode == "never" && d.adopt_cache_on_start, "defaults when the file is missing");
    d.view = "list"; d.sort = "size"; d.compact = true; d.cleanup.mode = "keep_last_n"; d.cleanup.keep_last_n = 7; d.preferred_regions = {"Japan"};
    expect(save_launcher_settings(d, file), "save");
    const LauncherSettings r = load_launcher_settings(file);
    expect(r.view == "list" && r.sort == "size" && r.compact && r.cleanup.mode == "keep_last_n" && r.cleanup.keep_last_n == 7 && r.preferred_regions.size() == 1 && r.preferred_regions[0] == "Japan", "round trip");
    spit(file, "{\"view\":\"carousel\",\"sort\":\"nonsense\",\"cleanup_mode\":\"delete-everything\",\"keep_last_n\":-5,\"soft_limit_mb\":1,\"preferred_regions\":[\"\",\"x\"]}");
    const LauncherSettings h = load_launcher_settings(file);
    expect(h.view == "grid" && h.sort == "last_played" && h.cleanup.mode == "never" && h.cleanup.keep_last_n == 1 && h.cleanup.soft_limit_mb == 256 && h.preferred_regions.size() == 1, "hostile values fall back to safe ones");
    spit(file, "not json at all");
    expect(load_launcher_settings(file).view == "grid", "a damaged file loads as defaults");
    // SEG-067: a recompile deletes the game's older builds by default; "keep old build artifacts" opts out and persists
    expect(!load_launcher_settings(dir / "library" / "missing.json").keep_old_artifacts, "keep_old_artifacts defaults to off (old artifacts are deleted)");
    LauncherSettings keep;
    keep.keep_old_artifacts = true;
    expect(save_launcher_settings(keep, file) && load_launcher_settings(file).keep_old_artifacts, "keep_old_artifacts round trips");
    spit(file, "{\"keep_old_artifacts\":\"yes\"}");
    expect(!load_launcher_settings(file).keep_old_artifacts, "a non-boolean keep_old_artifacts falls back to off");
    // SEG-153-T058 (ADR 0348): the official catalog is on unless the explicit opt-out is stored; the legacy SEG-143-T004 key never decides.
    expect(!load_launcher_settings(dir / "library" / "missing.json").online_catalog_disabled && !default_launcher_settings().online_catalog_disabled, "fresh profile: catalog on");
    spit(file, "{\"view\":\"grid\"}");
    expect(!load_launcher_settings(file).online_catalog_disabled, "legacy profile without any catalog key: on");
    spit(file, "{\"view\":\"grid\",\"online_catalog\":false}");
    expect(!load_launcher_settings(file).online_catalog_disabled, "legacy online_catalog false: on");
    spit(file, "{\"view\":\"grid\",\"online_catalog\":true}");
    expect(!load_launcher_settings(file).online_catalog_disabled, "legacy online_catalog true: on");
    spit(file, "{\"view\":\"grid\",\"online_catalog_disabled\":false}");
    expect(!load_launcher_settings(file).online_catalog_disabled, "explicit online_catalog_disabled false: on");
    spit(file, "{\"view\":\"grid\",\"online_catalog\":true,\"online_catalog_disabled\":true}");
    expect(load_launcher_settings(file).online_catalog_disabled, "explicit opt-out: off (whatever the legacy key says)");
    spit(file, "{\"online_catalog_disabled\":\"yes\"}");
    expect(!load_launcher_settings(file).online_catalog_disabled, "a non-boolean opt-out is ignored (on)");
    {
      LauncherSettings off = load_launcher_settings(file);
      off.online_catalog_disabled = true;
      expect(save_launcher_settings(off, file) && load_launcher_settings(file).online_catalog_disabled, "the opt-out round trips (disable, restart: off)");
      off.online_catalog_disabled = false;
      expect(save_launcher_settings(off, file) && !load_launcher_settings(file).online_catalog_disabled, "re-enabling round trips (restart: on)");
      spit(file, "{\"view\":\"list\",\"online_catalog\":true}");
      LauncherSettings legacy = load_launcher_settings(file);
      expect(save_launcher_settings(legacy, file), "save a legacy profile");
      const std::string text = slurp(file);
      expect(text.find("\"online_catalog\"") == std::string::npos && text.find("online_catalog_disabled") == std::string::npos && load_launcher_settings(file).view == "list",
             "the legacy key is retired on the next save; an enabled profile stores no catalog key; other settings are kept");
    }
    // ADR 0404: the version check is on unless switched off; only the opt-out is stored.
    expect(!load_launcher_settings(dir / "library" / "missing.json").update_check_disabled, "fresh profile: version check on");
    {
      LauncherSettings quiet = load_launcher_settings(file);
      quiet.update_check_disabled = true;
      expect(save_launcher_settings(quiet, file) && load_launcher_settings(file).update_check_disabled, "the version check opt-out round trips");
      quiet.update_check_disabled = false;
      expect(save_launcher_settings(quiet, file) && !load_launcher_settings(file).update_check_disabled && slurp(file).find("update_check_disabled") == std::string::npos, "switched on again: nothing is stored");
      const fs::path news_file = dir / "library" / "news.json";
      news::State s;
      s.version_checked = 100; s.mods_checked = 200; s.latest = "1.2.3"; s.dismissed = "1.2.2"; s.mods_known = true; s.seen = {std::string(64, 'a')};
      expect(news::save(s, news_file), "news are saved");
      const news::State back = news::load(news_file);
      expect(back.version_checked == 100 && back.mods_checked == 200 && back.latest == "1.2.3" && back.dismissed == "1.2.2" && back.mods_known && back.seen == s.seen, "news round trip");
      spit(news_file, "{\"latest\":\"1.2.3; rm\",\"dismissed\":7,\"seen\":[\"x\",3],\"mods_known\":\"yes\"}");
      const news::State hostile = news::load(news_file);
      expect(hostile.latest.empty() && hostile.dismissed.empty() && hostile.seen.empty() && !hostile.mods_known, "a damaged news file is a fresh state");
      expect(news::due(0, 1000000) && !news::due(1000000, 1000000 + news::kCheckInterval - 1) && news::due(1000000, 1000000 + news::kCheckInterval) && news::due(2000000, 1000000), "one check a day; a clock set back counts as due");
      expect(news::release_version_of("{\"tag_name\":\"v1.2.3\"}") == "1.2.3", "a published release");
      for (const char *no : {"", "[]", "{}", "{\"tag_name\":\"1.2.3\"}", "{\"tag_name\":\"v1.2\"}", "{\"tag_name\":\"v1.2.3-rc.1\"}", "{\"tag_name\":\"v1.2.3\",\"draft\":true}", "{\"tag_name\":\"v1.2.3\",\"prerelease\":true}", "{\"tag_name\":\"v1.2.3/../x\"}"})
        expect(news::release_version_of(no).empty(), "not a plain published release");
      expect(news::version_notice(s, "1.2.2") && !news::version_notice(s, "1.2.3") && !news::version_notice(s, "2.0.0") && !news::version_notice(s, "dev"), "only a comparable older version is told");
      s.dismissed = "1.2.3";
      expect(!news::version_notice(s, "1.2.2") && news::newer_known(s, "1.2.2"), "closed until the next release; Settings still says it");
      expect(news::release_page("1.2.3") == std::string(news::kReleasesPage) + "/tag/v1.2.3" && news::release_page("") == news::kReleasesPage, "no known release: the list of releases");
      fs::remove(news_file);
    }
    // SEG-069-T003: the first-run intermediates question. A missing file is a new profile (not answered); a file written before the marker existed counts as answered.
    expect(!load_launcher_settings(dir / "library" / "missing.json").intermediates_choice_made, "a missing settings file has not answered the first-run question");
    spit(file, "{\"view\":\"grid\",\"cleanup_mode\":\"keep_last_n\"}");
    expect(load_launcher_settings(file).intermediates_choice_made && load_launcher_settings(file).cleanup.mode == "keep_last_n", "a settings file without the marker counts as answered and keeps its mode");
    LauncherSettings answered;
    answered.cleanup.mode = "intermediates";
    answered.intermediates_choice_made = true;
    expect(save_launcher_settings(answered, file) && load_launcher_settings(file).intermediates_choice_made && load_launcher_settings(file).cleanup.mode == "intermediates", "the answer and its marker round trip");
    LauncherSettings unanswered;
    expect(save_launcher_settings(unanswered, file) && !load_launcher_settings(file).intermediates_choice_made, "an unanswered marker round trips as unanswered");
  }
  step("settings upgrade and effective paths");
  {  // SEG-150-T007: the Settings regroup changes no file format. A profile written by the previous release loads with exactly its values, nothing is reset or
     // silently re-decided (cleanup policy, answered first-run question, regions), and saving it back keeps the same keys: older releases can still read it.
    const fs::path file = dir / "library" / "legacy-settings.json";
    const std::string previous = "{\"schema\":1,\"view\":\"list\",\"sort\":\"title\",\"compact\":true,\"adopt_cache_on_start\":false,\"keep_old_artifacts\":true,"
                                 "\"intermediates_choice_made\":true,\"cleanup_mode\":\"soft_limit\",\"keep_last_n\":12,\"soft_limit_mb\":2048,\"preferred_regions\":[\"Japan\",\"USA\"]}";
    spit(file, previous);
    const LauncherSettings old = load_launcher_settings(file);
    expect(old.view == "list" && old.sort == "title" && old.compact && !old.adopt_cache_on_start && old.keep_old_artifacts && old.intermediates_choice_made, "a previous-format profile keeps every general value");
    expect(old.cleanup.mode == "soft_limit" && old.cleanup.keep_last_n == 12 && old.cleanup.soft_limit_mb == 2048, "its cleanup policy is not changed by the upgrade");
    expect(old.preferred_regions.size() == 2 && old.preferred_regions[0] == "Japan" && old.preferred_regions[1] == "USA", "its preferred regions keep their order");
    expect(!old.provider_opt_in, "the reserved provider opt-in stays off");
    expect(save_launcher_settings(old, file), "the upgraded profile saves");
    const LauncherSettings again = load_launcher_settings(file);
    expect(again.view == old.view && again.sort == old.sort && again.compact == old.compact && again.adopt_cache_on_start == old.adopt_cache_on_start && again.keep_old_artifacts == old.keep_old_artifacts &&
               again.cleanup.mode == old.cleanup.mode && again.cleanup.keep_last_n == old.cleanup.keep_last_n && again.cleanup.soft_limit_mb == old.cleanup.soft_limit_mb && again.preferred_regions == old.preferred_regions,
           "load, save and load again is the identity");
    for (const char *key : {"schema", "view", "sort", "compact", "adopt_cache_on_start", "keep_old_artifacts", "intermediates_choice_made", "cleanup_mode", "keep_last_n", "soft_limit_mb", "preferred_regions"})
      expect(slurp(file).find(std::string("\"") + key + "\"") != std::string::npos, std::string("the saved file still carries ") + key);
    // the oldest shape (before the first-run question and the adopt/keep switches): defaults only where a member is missing, never a policy change
    spit(file, "{\"view\":\"grid\",\"cleanup_mode\":\"intermediates\"}");
    const LauncherSettings oldest = load_launcher_settings(file);
    expect(oldest.cleanup.mode == "intermediates" && oldest.intermediates_choice_made && oldest.adopt_cache_on_start && !oldest.keep_old_artifacts && !oldest.compact, "the oldest profile keeps its cleanup mode and is not asked again");
    // the Settings dialog edits nothing that is not in this struct: a new setting would have to default so that an old file means the old behaviour
    const LauncherSettings defaults = default_launcher_settings();
    expect(defaults.cleanup.mode == "never" && !defaults.keep_old_artifacts && defaults.adopt_cache_on_start && !defaults.intermediates_choice_made, "defaults are the documented ones");

    // effective paths: which of the three locations an environment variable governs
    const auto set = [](const char *name, const std::string &value) { SDL_SetEnvironmentVariable(SDL_GetEnvironment(), name, value.c_str(), true); };
    const auto unset = [](const char *name) { SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), name); };
    for (const char *name : {"SEGARECOMP_CACHE_DIR", "SEGARECOMP_LIBRARY_DIR", "SEGARECOMP_HOME"}) unset(name);
    const EffectivePaths plain = effective_paths(locate_layout());
    expect(!plain.cache_overridden && !plain.library_overridden && !plain.home_overridden && plain.library == plain.cache / "library", "without variables every location is the default and the library sits in the cache folder");
    const fs::path cache_dir = dir / "env-cache", library_dir = dir / "env-library", home_dir = dir / "env-home";
    set("SEGARECOMP_CACHE_DIR", cache_dir.string());
    EffectivePaths with_cache = effective_paths(locate_layout());
    expect(with_cache.cache_overridden && !with_cache.library_overridden && with_cache.cache == cache_dir && with_cache.library == cache_dir / "library", "SEGARECOMP_CACHE_DIR governs the cache and, by default, the library inside it");
    set("SEGARECOMP_LIBRARY_DIR", library_dir.string());
    EffectivePaths with_library = effective_paths(locate_layout());
    expect(with_library.cache_overridden && with_library.library_overridden && with_library.library == library_dir && with_library.cache == cache_dir, "SEGARECOMP_LIBRARY_DIR governs the library separately");
    set("SEGARECOMP_HOME", home_dir.string());
    EffectivePaths with_home = effective_paths(locate_layout());
    expect(with_home.home_overridden && with_home.home == home_dir && with_home.library == library_dir, "SEGARECOMP_HOME governs the installation location");
    for (const char *name : {"SEGARECOMP_CACHE_DIR", "SEGARECOMP_LIBRARY_DIR", "SEGARECOMP_HOME"}) unset(name);
  }
  step("library view helpers");
  {  // box-art frame, region column, build queue (SEG-067)
    const float frame_w = 162.0F, frame_h = frame_w / kCoverAspect;
    expect(std::abs(kCoverAspect - 479.0F / 680.0F) < 1e-6F && frame_h > frame_w * 1.41F && frame_h < frame_w * 1.43F, "the cover frame has the 479x680 proportion");
    FitRect f = fit_inside(frame_w, frame_h, 479.0F, 680.0F);
    expect(f.x0 < 0.01F && f.y0 < 0.01F && std::abs(f.x1 - frame_w) < 0.01F && std::abs(f.y1 - frame_h) < 0.01F, "a standard 479x680 cover fills the frame");
    f = fit_inside(frame_w, frame_h, 600.0F, 600.0F);  // square: letterboxed top/bottom, whole width
    expect(std::abs(f.x0) < 0.01F && std::abs(f.x1 - frame_w) < 0.01F && f.y0 > 0.0F && std::abs((f.y1 - f.y0) - frame_w) < 0.01F && std::abs(f.y0 - (frame_h - f.y1)) < 0.01F, "a wide image is fitted whole, centred, not cropped");
    f = fit_inside(frame_w, frame_h, 200.0F, 1000.0F);  // very tall: pillarboxed, whole height
    expect(f.x0 > 0.0F && std::abs(f.y0) < 0.01F && std::abs(f.y1 - frame_h) < 0.01F && (f.x1 - f.x0) < frame_w, "a tall image is fitted whole, centred, not cropped");
    f = fit_inside(frame_w, frame_h, 100.0F, 142.0F);  // small: scaled up, aspect preserved
    expect(std::abs((f.x1 - f.x0) / (f.y1 - f.y0) - 100.0F / 142.0F) < 0.001F, "aspect is preserved when scaling");
    f = fit_inside(frame_w, frame_h, 0.0F, 0.0F);
    expect(f.x1 == frame_w && f.y1 == frame_h, "a degenerate texture size falls back to the frame");

    expect(std::string(region_label("genesis", "usa")) == "USA" && std::string(region_label("genesis", "japan")) == "Japan" && std::string(region_label("genesis", "europe")) == "Europe", "Genesis regions are named");
    expect(std::string(region_label("genesis", "")) == "Unknown" && std::string(region_label("genesis", "mars")) == "Unknown" && std::string(region_label("jupiter", "usa")) == "Unknown" && std::string(region_label("dreamcast", "")) == "Disc", "an unavailable region reads Unknown");
    expect(std::string(region_label("master-system", "usa")) == "Export", "Master System shows its export baseline");
    {  // T010: cutting text to fit never leaves a lone byte of a multi-byte sequence (it rendered as a replacement glyph)
      std::string t = "Ab\xC3\x86";   // "AbÆ"
      utf8_pop_back(t);
      expect(t == "Ab", "utf8_pop_back removes a whole two-byte code point");
      std::string e = "x\xE2\x80\x93";   // "x" + en dash (three bytes)
      utf8_pop_back(e);
      expect(e == "x", "utf8_pop_back removes a whole three-byte code point");
      utf8_pop_back(e);
      utf8_pop_back(e);
      expect(e.empty(), "utf8_pop_back on an empty string is a no-op");
      std::string lone = "ab\xC3";   // a truncated sequence is dropped entirely
      utf8_pop_back(lone);
      expect(lone == "ab", "utf8_pop_back drops a truncated lead byte");
    }

    BuildQueue q;
    expect(q.empty() && q.size() == 0, "the queue starts empty");
    expect(q.push("a") && q.push("b") && q.push("c") && !q.push("b") && q.size() == 3, "ids are queued once, in order");
    expect(q.contains("b") && !q.contains("z"), "membership");
    expect(q.remove("b") && !q.remove("b") && q.size() == 2, "a queued build can be removed");
    expect(q.pop_front() == "a" && q.pop_front() == "c" && q.empty(), "FIFO order is kept");
  }
  step("zipped ROMs");
  {  // zipped ROMs: one ROM inside, stored or deflated, decoded into a buffer of exactly its declared size, extracted by digest
    std::string rom(0x8000, '\0');
    for (std::size_t i = 0; i < rom.size(); ++i) rom[i] = static_cast<char>((i * 37U + 11U) & 0xFFU);
    rom.replace(0x7FF0, 8, "TMR SEGA");
    rom[0x7FFF] = 0x4C;  // header region/size byte (export, 32 KiB), as the launcher fixture's synthetic cartridges have
    const std::string digest = segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(rom.data()), rom.size()});
    const fs::path roms = dir / "library" / "roms";
    const fs::path target = roms / (digest + ".sms");
    const auto count_files = [&] { std::size_t n = 0; std::error_code ec; for (const auto &e : fs::directory_iterator(roms, ec)) { (void)e; ++n; } return n; };
    expect(is_zip_path("a/Game.ZIP") && !is_zip_path("a/game.sms") && !is_zip_path("zip"), "zip detection by extension, case-insensitive");

    // valid stored and deflated archives; the deflated one expands to exactly its declared size
    spit(dir / "stored.zip", make_zip({{"readme.txt", "fictional", false}, {"Fictional Cart.sms", rom, false}}));
    ZipRom r = extract_zip_rom(dir / "stored.zip", roms);
    expect(r.ok && r.extracted == target && slurp(r.extracted) == rom && r.inner_name == "Fictional Cart.sms", "a stored ROM is extracted by digest, byte-exact");
    expect(r.output_capacity == rom.size(), "the stored ROM buffer is exactly its declared size");
    fs::remove(target);
    spit(dir / "deflated.zip", make_zip({{"Folder/", "", false}, {"Folder/Fictional Cart.sms", rom, true}, {"__MACOSX/Folder/._Fictional Cart.sms", "x", false}}));
    const std::string deflated = slurp(dir / "deflated.zip");
    expect(deflated.size() < rom.size(), "the test archive really is compressed");
    const std::size_t stb_before = stb_requested_bytes_for_tests();
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(r.ok && slurp(r.extracted) == rom && r.output_capacity == rom.size(), "a deflated ROM expanding to exactly its declared size is inflated byte-exact");
    expect(stb_requested_bytes_for_tests() == stb_before, "the deflate decoder allocates nothing of its own (output goes to the bounded buffer)");
    expect(slurp(dir / "deflated.zip") == deflated, "the archive itself is never modified");

    const auto refused = [&](const std::string &name, const std::string &bytes, const std::string &needle) {
      step("zip refusal: " + name);
      spit(dir / name, bytes);
      const std::size_t files_before = count_files();
      const std::size_t stb_at = stb_requested_bytes_for_tests();
      const ZipRom z = extract_zip_rom(dir / name, roms);
      expect(!z.ok && z.error.find(needle) != std::string::npos, name + " is refused (" + needle + "): " + z.error);
      expect(stb_requested_bytes_for_tests() == stb_at, name + ": no decoder allocation");
      expect(count_files() == files_before, name + ": nothing is written to the roms folder");
      return z;
    };
    // a stream that expands beyond its declared size: decoding stops at the buffer end, nothing larger is ever allocated
    ZipFile over{"c.sms", rom, true};
    over.declared = rom.size() - 1;
    ZipRom z = refused("over.zip", make_zip({over}), "larger than its declared size");
    expect(z.output_capacity == rom.size() - 1, "the over-long stream got a buffer of its declared size only");
    // a "bomb": declares 1 KiB, deflates 8 MiB of zeros
    ZipFile bomb{"bomb.md", std::string(8U << 20U, '\0'), true};
    bomb.declared = 1024;
    const std::string bomb_zip = make_zip({bomb});
    expect(bomb_zip.size() < 64U * 1024U, "the bomb archive is small");
    z = refused("bomb.zip", bomb_zip, "larger than its declared size");
    expect(z.output_capacity == 1024, "the bomb is decoded into 1 KiB at most, never its real 8 MiB");
    // a stream that ends before its declared size, and a truncated compressed body
    ZipFile under{"c.sms", rom, true};
    under.declared = rom.size() + 4096;
    refused("under.zip", make_zip({under}), "");
    ZipFile cut{"c.sms", rom, true};
    cut.cut = 40;
    refused("cut.zip", make_zip({cut}), "");
    // declared output above the maximum: refused before any buffer exists
    ZipFile huge{"c.md", "tiny", false};
    huge.declared = static_cast<std::size_t>(kMaxZipRomBytes) + 1U;
    z = refused("huge.zip", make_zip({huge}), "implausible size");
    expect(z.output_capacity == 0, "an over-limit declaration allocates no output buffer");
    // archive-level refusals
    refused("none.zip", make_zip({{"notes.txt", "fictional", true}}), "contains no");
    refused("two.zip", make_zip({{"a.md", rom, false}, {"b.sms", rom, true}}), "contains 2 ROMs");
    ZipFile encrypted{"c.sms", rom, false};
    encrypted.flags = 1;
    refused("encrypted.zip", make_zip({encrypted}), "encrypted");
    ZipFile bzip{"c.sms", rom, false};
    bzip.method_override = 12;
    refused("bzip2.zip", make_zip({bzip}), "compression method");
    ZipFile bad_crc{"c.sms", rom, true};
    bad_crc.crc_delta = 1;
    refused("crc.zip", make_zip({bad_crc}), "CRC");
    const std::string whole = make_zip({{"c.sms", rom, true}});
    refused("truncated.zip", whole.substr(0, 40) + whole.substr(whole.size() - 22), "");
    refused("garbage.zip", std::string(300, 'z'), "not a zip");

    step("zip: an existing extracted copy is trusted only when ");
    // an existing extracted copy is trusted only when its own SHA-256 matches
    expect(fs::is_regular_file(target), "the deflated ROM is in place");
    const auto mtime = fs::last_write_time(target);
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(r.ok && r.extracted == target && slurp(target) == rom && fs::last_write_time(target) == mtime, "a correct existing copy is reused (idempotent re-import)");
    std::string damaged = rom;
    damaged[0x100] = static_cast<char>(damaged[0x100] ^ 0x5A);
    spit(target, damaged);
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(r.ok && slurp(target) == rom, "a same-size damaged copy is not trusted: it is replaced by the verified contents");
    spit(target, rom.substr(0, 1000));
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(r.ok && slurp(target) == rom, "a different-size copy is not trusted: it is replaced");
    step("zip: a failed write never exposes a partial ROM (nor ");
    // a failed write never exposes a partial ROM (nor a temporary file)
    {
      std::error_code ec;
      fs::remove(target, ec);
      expect(!ec && !fs::exists(target), "the test can remove the extracted ROM: " + ec.message());
    }
    set_zip_write_failure_for_tests(true);
    r = extract_zip_rom(dir / "deflated.zip", roms);
    set_zip_write_failure_for_tests(false);
    expect(!r.ok && !fs::exists(target) && !fs::exists(roms / (digest + ".partial")), "a failed extraction leaves neither a ROM nor a partial file");
    spit(target, damaged);
    set_zip_write_failure_for_tests(true);
    r = extract_zip_rom(dir / "deflated.zip", roms);
    set_zip_write_failure_for_tests(false);
    expect(!r.ok && slurp(target) == damaged && !fs::exists(roms / (digest + ".partial")), "a failed replacement leaves the old file untouched and nothing partial");
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(r.ok && slurp(target) == rom, "the next import repairs it");
#if !defined(_WIN32)
    step("zip: a link at the content-addressed name is refus");
    {  // a link at the content-addressed name is refused: never followed, never deleted, the file it points to is untouched
      fs::remove(target);
      spit(dir / "elsewhere.sms", "outside the roms folder");
      fs::create_symlink(dir / "elsewhere.sms", target);
      r = extract_zip_rom(dir / "deflated.zip", roms);
      expect(!r.ok && r.error.find("unexpected item") != std::string::npos, "a symlink in place of the extracted ROM is refused: " + r.error);
      expect(fs::is_symlink(target) && slurp(dir / "elsewhere.sms") == "outside the roms folder", "the link and its target are left untouched");
      fs::remove(target);
      // a roms folder that is itself a link is refused
      const fs::path linked_roms = dir / "linked-library" / "roms";
      fs::create_directories(linked_roms.parent_path());
      fs::create_directories(dir / "real-roms");
      fs::create_directory_symlink(dir / "real-roms", linked_roms);
      r = extract_zip_rom(dir / "deflated.zip", linked_roms);
      expect(!r.ok && fs::is_empty(dir / "real-roms"), "a roms folder that is a link is refused, nothing is written through it");
    }
#endif
    step("zip: a folder at the content-addressed name");
    fs::remove(target);            // the repaired ROM (the link block above, which also clears it, does not run on Windows)
    fs::create_directory(target);  // a folder in its place is refused too (and kept)
    r = extract_zip_rom(dir / "deflated.zip", roms);
    expect(!r.ok && fs::is_directory(target), "a folder in place of the extracted ROM is refused and left alone");
    fs::remove(target);

    step("zip: the same ROM imported plain and zipped is one");
    {  // the same ROM imported plain and zipped is one logical game (unchanged library de-duplication)
      spit(dir / "Fictional Cart.sms", rom);
      Catalog catalog(dir / "library" / "dedup.json");
      catalog.load();
      const Layout layout{};
      const auto plain = catalog.import_rom(inspect_rom_or_zip(dir / "Fictional Cart.sms", layout, roms), 1);
      const auto zipped = catalog.import_rom(inspect_rom_or_zip(dir / "stored.zip", layout, roms), 2);
      const auto again = catalog.import_rom(inspect_rom_or_zip(dir / "deflated.zip", layout, roms), 3);
      expect(plain.error.empty() && zipped.error.empty(), "plain and zipped copies are recognized: " + plain.error + " / " + zipped.error);
      expect(plain.added && zipped.entry != nullptr && !zipped.added && again.entry != nullptr && !again.added && catalog.entries().size() == 1,
             "plain, stored-zip and deflated-zip imports of one ROM are one library entry");
      expect(catalog.entries().size() == 1 && catalog.entries()[0].sha256 == digest, "its identity is the ROM's SHA-256");
    }
    expect(count_files() == 1, "one extracted file for one ROM, however often and however it was zipped");
  }
  fs::remove_all(dir);
  if (failures != 0) return 1;
  std::cout << "launcher_ui_support_test: ok\n";
  return 0;
}

int main() {
  try {
    return run_tests();
  } catch (const std::exception &e) {  // name the failure instead of terminating silently
    std::cerr << "FAIL: unexpected exception: " << e.what() << "\n";
    return 1;
  }
}
