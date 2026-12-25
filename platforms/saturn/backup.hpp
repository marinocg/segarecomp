#pragma once
// Backup RAM files shared by the Saturn runners (SBR1/SBR2).
#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
extern "C" {
#include "machine.h"
}

namespace fs = std::filesystem;

// SBR2 extends the odd lanes with the four retained SMEM bytes. A bad image is never
// treated as a fresh battery. Stage in an exclusively created sibling.
inline std::string sat_backup_header(const sat_machine &m, bool settings) {
  if (!settings)
    return "SBR1" + segarecomp::sha256_hex(m.backup);
  std::vector<uint8_t> bytes(std::begin(m.backup), std::end(m.backup));
  bytes.insert(bytes.end(), std::begin(m.smpc.settings), std::end(m.smpc.settings));
  return "SBR2" + segarecomp::sha256_hex(bytes);
}

// `format_new`: a file that does not exist yet starts as formatted backup RAM
// (ADR 0384), so a title never asks the player to format it.
inline bool load_backup(const fs::path &path, sat_machine &m, bool format_new = false) {
  std::error_code ec;
  auto type = fs::symlink_status(path, ec).type();
  if (type == fs::file_type::not_found) {
    if (format_new)
      sat_backup_format(&m);
    return true;
  }
  if (ec || type != fs::file_type::regular)
    return false;
  std::ifstream in(path, std::ios::binary);
  std::string stored(68, ' ');
  if (!in.read(stored.data(), 68))
    return false;
  bool extended = stored.starts_with("SBR2");
  if (!extended && !stored.starts_with("SBR1"))
    return false;
  std::vector<uint8_t> bytes(SAT_BACKUP_SIZE + (extended ? 4u : 0u));
  if (!in.read(reinterpret_cast<char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size())) ||
      in.peek() != EOF || in.bad() || stored.substr(4) != segarecomp::sha256_hex(bytes))
    return false;
  std::copy_n(bytes.begin(), SAT_BACKUP_SIZE, m.backup);
  if (extended)
    std::copy_n(bytes.begin() + SAT_BACKUP_SIZE, 4, m.smpc.settings);
  return true;
}

inline bool save_backup(const fs::path &path, const sat_machine &m) {
  auto dir = path;
  dir += ".writing";
  std::error_code ec;
  if (!fs::create_directory(dir, ec))
    return false;
  auto tmp = dir / "lanes";
  std::ofstream out(tmp, std::ios::binary);
  bool extended = std::any_of(std::begin(m.smpc.settings), std::end(m.smpc.settings),
                              [](uint8_t b) { return b != 0; });
  out << sat_backup_header(m, extended);
  out.write(reinterpret_cast<const char *>(m.backup), SAT_BACKUP_SIZE);
  if (extended)
    out.write(reinterpret_cast<const char *>(m.smpc.settings), 4);
  out.close();
  if (out)
    fs::rename(tmp, path, ec);
  bool ok = out && !ec;
  if (!ok)
    fs::remove(tmp, ec);
  fs::remove(dir, ec);
  return ok;
}
