#pragma once
// The program's side of its mod (ADR 0403): the images it brought, the drawing lists it may change
// and the moments its callbacks run at.
extern "C" {
#include "sat_mod.h"
}
#include "../drawing.hpp"
#include "segarecomp/sha256.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

extern "C" const char sat_mod_identity[];
extern "C" const char sat_mod_images_digest[]; // of the file beside the program, or ""

class Mods {
  std::vector<std::string> paths;
  std::vector<sat_mod_image> table;
  std::shared_ptr<Images> images = std::make_shared<Images>();
  std::shared_ptr<Drawing> original, changed;

  static void print(const char *line) { std::fprintf(stderr, "%s\n", line); }

  // "SIM1", their number, then for each: the length of its path, width, height; the paths; the
  // dots. Every number is 32 bits, little-endian. The build wrote it and named its digest.
  bool load(const std::filesystem::path &from) {
    if (!sat_mod_images_digest[0])
      return true;
    std::ifstream in(from, std::ios::binary);
    const std::vector<uint8_t> all{std::istreambuf_iterator<char>(in), {}};
    if (segarecomp::sha256_hex(all) != sat_mod_images_digest)
      return false;
    size_t at = 4;
    const auto word = [&] {
      const uint32_t v =
          all[at] | all[at + 1] << 8 | all[at + 2] << 16 | uint32_t{all[at + 3]} << 24;
      at += 4;
      return v;
    };
    const uint32_t count = word();
    std::vector<uint32_t> lengths;
    uint32_t dots = 0;
    for (uint32_t i = 0; i < count; ++i) {
      lengths.push_back(word());
      const uint32_t w = word(), h = word();
      table.push_back({nullptr, w, h, dots});
      dots += w * h;
    }
    for (uint32_t n : lengths)
      paths.emplace_back(reinterpret_cast<const char *>(all.data()) + at, n), at += n;
    for (uint32_t i = 0; i < count; ++i)
      table[i].path = paths[i].c_str();
    for (images->dots.reserve(dots); dots; --dots)
      images->dots.push_back(word());
    return true;
  }

public:
  // False: the program does not start without what it was built with.
  bool start(sat_machine &board, const std::filesystem::path &beside) {
    if (!load(std::filesystem::path(beside).replace_extension(".images"))) {
      print("MOD_REFUSED {\"class\":\"E_ASSET_CORRUPT\"}");
      return false;
    }
    sat_mod_images(table.data(), static_cast<uint32_t>(table.size()));
    if (const char *why = sat_mod_start(&board, print)) {
      std::fprintf(stderr, "MOD_REFUSED {\"class\":\"%s\"}\n", why);
      return false;
    }
    return true;
  }
  std::shared_ptr<const Images> own() const { return images; }

  // Field `field` begins; the machine has the pads of it. `shown` is the list of its picture, or
  // null; what comes back is that list as the mod wants it.
  std::shared_ptr<Drawing> boundary(uint64_t field, std::shared_ptr<Drawing> shown) {
    const bool list = shown && shown->whole && shown != original;
    std::shared_ptr<Drawing> copy;
    sat_mod_list to{};
    if (list) {
      copy = std::make_shared<Drawing>(*shown);
      to = {copy->sprites.data(), static_cast<uint32_t>(copy->sprites.size())};
    }
    sat_mod_ended(field ? field - 1 : 0, list ? &to : nullptr);
    sat_mod_begun(field);
    if (list)
      original = shown, changed = copy;
    return shown == original ? changed : shown;
  }
  // The machine is somewhere else in time.
  void jumped() { original = changed = nullptr; }
  void end() { sat_mod_summary(print); }
};
