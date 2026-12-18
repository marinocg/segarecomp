// ADR 0372: the launcher's backup RAM cartridge files. See ram_cartridge.hpp.
#include "ram_cartridge.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace launcher::scd {
namespace {

constexpr std::size_t block = 64;

std::string path_text(const fs::path &path) { const std::u8string s = path.u8string(); return std::string(s.begin(), s.end()); }

enum class Read { ok, missing, unusable };
// A plain file (no link) of a supported size, or why not.
Read read_cartridge(const fs::path &path, std::vector<std::uint8_t> &bytes) {
  bytes.clear();
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(path, ec);
  if (status.type() == fs::file_type::not_found) return Read::missing;
  if (status.type() != fs::file_type::regular) return Read::unusable;
  const std::uintmax_t size = fs::file_size(path, ec);
  if (ec || !ram_cartridge_size_ok(size)) return Read::unusable;
  std::ifstream in(path, std::ios::binary);
  if (!in) return Read::unusable;
  bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad() && bytes.size() == size ? Read::ok : Read::unusable;
}

bool is_empty_cartridge(const std::vector<std::uint8_t> &bytes) { return bytes == formatted_ram_cartridge(bytes.size()); }

CartridgeImport decide_import(const fs::path &source, const fs::path &destination, std::vector<std::uint8_t> &from, std::vector<std::uint8_t> &to, Read &destination_read) {
  destination_read = Read::missing;
  const Read source_read = read_cartridge(source, from);
  if (source_read == Read::missing) return CartridgeImport::nothing_to_do;
  if (source_read == Read::unusable) return CartridgeImport::source_unreadable;
  if (is_empty_cartridge(from)) return CartridgeImport::nothing_to_do;   // nothing on it: the destination's cartridge is never traded for it
  destination_read = read_cartridge(destination, to);
  if (destination_read == Read::unusable) return CartridgeImport::destination_unreadable;
  if (destination_read == Read::ok && to == from) return CartridgeImport::nothing_to_do;
  return destination_read == Read::ok && !is_empty_cartridge(to) ? CartridgeImport::needs_replace : CartridgeImport::ready;
}

}  // namespace

bool ram_cartridge_size_ok(std::uintmax_t bytes) { return bytes >= 0x4000U && bytes <= 0x80000U && (bytes & (bytes - 1U)) == 0U; }

std::vector<std::uint8_t> formatted_ram_cartridge(std::size_t bytes) {
  const std::vector<std::uint8_t> internal = formatted_backup_ram();
  std::vector<std::uint8_t> image(bytes, 0);
  std::copy(internal.end() - static_cast<std::ptrdiff_t>(block), internal.end(), image.end() - static_cast<std::ptrdiff_t>(block));
  const std::size_t free_blocks = bytes / block - 3;
  for (std::size_t i = 0; i < 4; ++i) {
    image[bytes - block + 0x10 + 2 * i] = static_cast<std::uint8_t>(free_blocks >> 8U);
    image[bytes - block + 0x11 + 2 * i] = static_cast<std::uint8_t>(free_blocks & 0xFFU);
  }
  return image;
}

BackupStatus prepare_ram_cartridge(RunOptions &options, const fs::path &dir, bool enabled, bool persistent) {
  options.ram_cartridge.clear();
  options.ram_cartridge_out.clear();
  if (!enabled || !persistent) return BackupStatus::ok;
  const fs::path file = dir / ram_cartridge_file;
  std::error_code ec;
  const fs::file_status status = fs::status(file, ec);
  BackupStatus result = BackupStatus::ok;
  if (fs::exists(status)) {
    if (!fs::is_regular_file(status)) return BackupStatus::unreadable;
    const std::uintmax_t size = fs::file_size(file, ec);
    if (ec) return BackupStatus::unreadable;
    if (!ram_cartridge_size_ok(size)) return BackupStatus::wrong_size;
    if (std::ifstream in(file, std::ios::binary); !in) return BackupStatus::unreadable;
  } else {
    if (status.type() != fs::file_type::not_found) return BackupStatus::unreadable;
    if (!write_file_atomic(file, formatted_ram_cartridge())) return BackupStatus::not_writable;
    result = BackupStatus::created;
  }
  options.ram_cartridge = file;
  options.ram_cartridge_out = dir / "ram-cartridge.next";
  fs::remove(options.ram_cartridge_out, ec);   // a candidate left by an earlier crash is never mistaken for this run's
  return result;
}

BackupStatus recording_ram_cartridge_bytes(const fs::path &dir, std::size_t &bytes) {
  bytes = ram_cartridge_new_bytes;
  const fs::path file = dir / ram_cartridge_file;
  std::error_code ec;
  const fs::file_status status = fs::status(file, ec);
  if (status.type() == fs::file_type::not_found) return BackupStatus::ok;
  if (!fs::is_regular_file(status)) return BackupStatus::unreadable;
  const std::uintmax_t size = fs::file_size(file, ec);
  if (ec) return BackupStatus::unreadable;
  if (!ram_cartridge_size_ok(size)) return BackupStatus::wrong_size;
  bytes = static_cast<std::size_t>(size);
  return BackupStatus::ok;
}

ScriptCartridge script_ram_cartridge(const fs::path &script) {
  static const std::string prefix = "ram-cartridge ";
  std::ifstream in(script, std::ios::binary);
  std::string text(70000, '\0');   // the grammar allows 65,536 bytes
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
  ScriptCartridge out;
  bool header = false;
  for (std::size_t pos = 0; pos < text.size();) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line.front() == '#') continue;
    if (!header) { header = true; continue; }
    if (line.rfind(prefix, 0) != 0) break;   // the declaration stands before the first event or nowhere
    const std::string digits = line.substr(prefix.size());
    out.valid = !digits.empty() && digits.size() <= 7 && digits.front() != '0' && std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (out.valid) {
      const unsigned long bytes = std::stoul(digits);
      out.valid = ram_cartridge_size_ok(bytes);
      if (out.valid) out.bytes = bytes;
    }
    break;
  }
  return out;
}

BackupStatus prepare_session_ram_cartridge(RunOptions &options, const fs::path &dir, std::size_t bytes) {
  options.ram_cartridge.clear();
  options.ram_cartridge_out.clear();
  if (!ram_cartridge_size_ok(bytes)) return BackupStatus::wrong_size;
  const fs::path file = dir / "replay-ram-cartridge.bin";
  if (!write_file_atomic(file, formatted_ram_cartridge(bytes))) return BackupStatus::not_writable;
  options.ram_cartridge = file;
  return BackupStatus::ok;
}

std::string describe_ram_cartridge(BackupStatus status) {
  switch (status) {
    case BackupStatus::ok: case BackupStatus::created: return "";
    case BackupStatus::wrong_size: return "This game's backup RAM cartridge file has no size a cartridge can have (16, 32, 64, 128, 256 or 512 KiB), so it was left untouched and the game was not started. Move or delete ram-cartridge.bin in the game's folder to start a new cartridge, or turn the cartridge off.";
    case BackupStatus::unreadable: return "This game's backup RAM cartridge file cannot be read, so it was left untouched and the game was not started.";
    case BackupStatus::not_writable: return "The folder for this game's backup RAM cartridge cannot be written.";
  }
  return "";
}

SaveOutcome finish_ram_cartridge(const RunOptions &options, int exit_code) {
  if (options.ram_cartridge_out.empty()) return SaveOutcome::not_requested;
  std::error_code ec;
  if (exit_code != 0) {
    fs::remove(options.ram_cartridge_out, ec);
    return SaveOutcome::kept_run_failed;
  }
  std::vector<std::uint8_t> bytes;
  const Read read = read_cartridge(options.ram_cartridge_out, bytes);
  const std::uintmax_t size = fs::file_size(options.ram_cartridge, ec);
  if (read != Read::ok || ec || bytes.size() != size) {
    if (read != Read::missing) fs::remove(options.ram_cartridge_out, ec);
    return SaveOutcome::kept_commit_failed;
  }
  fs::copy_file(options.ram_cartridge, fs::path(options.ram_cartridge).concat(".prev"), fs::copy_options::overwrite_existing, ec);   // best effort, as for the internal backup RAM
  fs::rename(options.ram_cartridge_out, options.ram_cartridge, ec);
  if (ec) { fs::remove(options.ram_cartridge_out, ec); return SaveOutcome::kept_commit_failed; }
  return SaveOutcome::stored;
}

std::string ram_cartridge_run_problem(const RunOptions &options, int exit_code, SaveOutcome outcome) {
  if (options.ram_cartridge.empty()) return "";
  if (exit_code == 2) return "The prepared version of this game does not know the backup RAM cartridge. Prepare the game again, or turn the cartridge off (Advanced).";
  return outcome == SaveOutcome::kept_commit_failed ? "The backup RAM cartridge could not be stored; its previous contents were kept." : "";
}

void append_ram_cartridge_arguments(const RunOptions &options, std::vector<std::string> &args) {
  if (options.ram_cartridge.empty()) return;
  args.emplace_back("--ram-cartridge");
  args.push_back(path_text(options.ram_cartridge));
  if (options.ram_cartridge_out.empty()) return;
  args.emplace_back("--ram-cartridge-out");
  args.push_back(path_text(options.ram_cartridge_out));
}

CartridgeImport check_ram_cartridge_import(const fs::path &source_dir, const fs::path &destination_dir) {
  std::vector<std::uint8_t> from, to;
  Read destination_read = Read::missing;
  return decide_import(source_dir / ram_cartridge_file, destination_dir / ram_cartridge_file, from, to, destination_read);
}

const char *cartridge_import_code(CartridgeImport outcome) {
  switch (outcome) {
    case CartridgeImport::imported: return "imported";
    case CartridgeImport::ready: return "ready";
    case CartridgeImport::nothing_to_do: return "identical";
    case CartridgeImport::needs_replace: return "needs_replace";
    case CartridgeImport::source_unreadable: return "source_unreadable";
    case CartridgeImport::destination_unreadable: return "destination_unreadable";
    case CartridgeImport::keep_failed: return "keep_failed";
    case CartridgeImport::write_failed: return "write_failed";
  }
  return "unknown";
}

CartridgeImportResult import_ram_cartridge(const fs::path &source_dir, const fs::path &destination_dir, bool replace) {
  std::vector<std::uint8_t> from, to;
  const fs::path destination = destination_dir / ram_cartridge_file;
  Read destination_read = Read::missing;
  const CartridgeImport step = decide_import(source_dir / ram_cartridge_file, destination, from, to, destination_read);
  if (step != CartridgeImport::ready && step != CartridgeImport::needs_replace) return {step, {}};
  CartridgeImportResult result;
  std::error_code ec;
  if (step == CartridgeImport::needs_replace) {
    if (!replace) return {step, {}};
    for (unsigned n = 1; n <= 9999U && result.kept.empty(); ++n) {   // copy_options::none: a name that is taken is never overwritten
      const fs::path kept = destination_dir / ("ram-cartridge.kept-" + std::to_string(n) + ".bin");
      if (fs::symlink_status(kept, ec).type() != fs::file_type::not_found) continue;
      if (fs::copy_file(destination, kept, fs::copy_options::none, ec)) result.kept = kept;
      else if (ec != std::errc::file_exists) break;
    }
    std::vector<std::uint8_t> back;
    if (result.kept.empty() || read_cartridge(result.kept, back) != Read::ok || back != to) return {CartridgeImport::keep_failed, {}};
  }
  if (write_file_atomic(destination, from)) {
    std::vector<std::uint8_t> back;
    if (read_cartridge(destination, back) == Read::ok && back == from) { result.outcome = CartridgeImport::imported; return result; }
    if (destination_read == Read::missing) fs::remove(destination, ec);   // written, and it does not read back: the previous state returns
    else (void)write_file_atomic(destination, to);
  }
  result.outcome = CartridgeImport::write_failed;
  return result;
}

std::vector<fs::path> ram_cartridge_user_files(const fs::path &dir) {
  std::vector<fs::path> files;
  std::error_code ec;
  std::size_t visited = 0;
  for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && visited < 10000; it.increment(ec), ++visited) {
    const std::string name = path_text(it->path().filename());
    if (name == ram_cartridge_file || name == std::string(ram_cartridge_file) + ".prev" || name.rfind("ram-cartridge.kept-", 0) == 0) files.push_back(it->path());
  }
  std::sort(files.begin(), files.end());
  return files;
}

}  // namespace launcher::scd
