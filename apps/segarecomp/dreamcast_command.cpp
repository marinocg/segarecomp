#include "dreamcast_command.hpp"

// ADR 0428: disc + recompilation map -> C of the title -> object cache -> link with the Dreamcast machine. The steps every console shares are in program_build.hpp.

#include <iostream>

#include "dreamcast/disc.hpp"
#include "program_build.hpp"
#include "segarecomp/codegen/c11/arm7.hpp"
#include "segarecomp/codegen/c11/sh4.hpp"
#include "segarecomp/dreamcast_map.hpp"

namespace fs = std::filesystem;
namespace dc = segarecomp::dreamcast;
namespace dc_map = segarecomp::dreamcast_map;
using namespace segarecomp_cli;

namespace {

constexpr const char *kRuntime[] = {
    "platforms/dreamcast/arm7.c",      "platforms/dreamcast/cpu.c",     "platforms/dreamcast/firmware.c", "platforms/dreamcast/machine.c", "platforms/dreamcast/sound.c",
    "platforms/dreamcast/synth.c",     "platforms/dreamcast/raster.c",  "platforms/dreamcast/video.c",   "platforms/dreamcast/runner.cpp", "libs/media/src/chd.cpp",        "libs/media/src/disc.cpp",
    "libs/media/src/iso9660.cpp",      "libs/media/src/patch_archive.cpp", "libs/media/src/patch_bps.cpp", "libs/media/src/sha256.cpp"};
constexpr const char *kIncludes[] = {"platforms/dreamcast", "libs/codegen/c11/include", "libs/media/include"};
constexpr const char *kHeaders[] = {"platforms/dreamcast", "libs/codegen/c11/include", "libs/media/include", "libs/media/src"};
// The program sets its own rounding, and its results must not depend on the compiler's taste.
constexpr const char *kFlags[] = {"-ffp-contract=off", "-frounding-math"};
constexpr RuntimeSpec kSpec{"dreamcast", "segarecomp.dreamcast_build.objects.v1", kRuntime, kIncludes, kHeaders, "DREAMCAST_DISPLAY", kFlags};

constexpr std::uint32_t kDriverHeader = 0x20;  // of the usual sound driver's file; the rest goes to the start of sound memory

struct Title {
  dc_map::Map map;
  std::vector<std::uint8_t> program, driver;
  segarecomp::sh4::Output made;
};

dc_map::ParseResult load_map(const fs::path &path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec) return {std::nullopt, "the map cannot be read"};
  if (size > (std::uintmax_t{16} << 20U)) return {std::nullopt, "the map is larger than 16 MiB"};
  return dc_map::parse(read_text(path));
}

bool same(const dc_map::File &file, const std::vector<std::uint8_t> &bytes) { return bytes.size() == file.size && segarecomp::sha256_hex(bytes) == file.sha256; }

// The disc and the map, checked against each other. Empty on success.
std::string load_title(const fs::path &disc_path, const fs::path &map_path, Title &title) {
  const dc::Disc disc(disc_path);
  if (!disc.error.empty()) return "the disc cannot be used: " + disc.error;
  auto boot = disc.boot();
  if (!boot.error.empty()) return "the disc cannot be used: " + boot.error;
  auto parsed = load_map(map_path);
  if (!parsed.map) return "the recompilation map was refused: " + parsed.error;
  title.map = std::move(*parsed.map);
  if (title.map.disc != boot.identity || title.map.program.path != boot.path || !same(title.map.program, boot.program)) return "the recompilation map is for another disc";
  title.program = std::move(boot.program);
  if (title.map.sound) {
    auto driver = disc.file(title.map.sound->file.path);
    if (!driver || !same(title.map.sound->file, *driver)) return "the disc's sound driver is not the one the recompilation map is for";
    title.driver = std::move(*driver);
  }
  return "";
}

std::string write_program(Title &title, const fs::path &folder) {
  const dc_map::Map &map = title.map;
  segarecomp::sh4::Image image{title.program, dc_map::kProgramAddress, map.program.sha256, {}};
  std::vector<std::uint32_t> roots{dc_map::kProgramAddress};
  for (const dc_map::Copy &c : map.copies) image.copies.push_back({c.address, dc_map::kProgramAddress + c.offset, c.length}), roots.push_back(c.address);
  roots.insert(roots.end(), map.roots.begin(), map.roots.end());
  title.made = segarecomp::sh4::emit(image, roots, true, static_cast<unsigned>(std::clamp<std::size_t>(title.program.size() / 0x10000, 1, 64)));
  if (title.made.instructions == 0) return "the map leads to no code";
  for (std::size_t k = 0; k < title.made.files.size(); ++k) std::ofstream(folder / ("program_" + std::to_string(k) + ".c"), std::ios::binary) << title.made.files[k];
  segarecomp::arm7::Image driver;
  if (map.sound) driver = {std::span<const std::uint8_t>(title.driver).subspan(map.sound->offset, map.sound->length), map.sound->address, map.sound->offset, map.sound->file.path, map.sound->file.sha256};
  std::ofstream sound(folder / "program_sound.c", std::ios::binary);
  sound << segarecomp::arm7::emit(driver);
  sound.close();
  return sound ? "" : "the generated C cannot be written";
}

class Builder final : public ProgramBuilder {
 public:
  explicit Builder(BuildOptions options) : ProgramBuilder(kSpec, std::move(options)) {}

 private:
  BuildResult analyze() override {
    const std::string error = load_title(o_.input, o_.map, title_);
    return error.empty() ? BuildResult{} : BuildFailure{"analyze", error};
  }
  BuildResult generate(const fs::path &folder) override {
    const std::string error = write_program(title_, folder);
    return error.empty() ? BuildResult{} : BuildFailure{"generate", error};
  }
  std::string status_members() const override {
    return ",\"disc\":\"" + title_.map.disc + "\",\"instructions\":" + std::to_string(title_.made.instructions) + ",\"functions\":" + std::to_string(title_.made.functions) +
           ",\"sound_driver\":" + (title_.map.sound ? "true" : "false");
  }
  Title title_;
};

int refuse(const std::string &error) {
  std::cerr << error << '\n';
  return 8;
}

int map_new(const fs::path &path) {
  const dc::Disc disc(path);
  if (!disc.error.empty()) return refuse("the disc cannot be used: " + disc.error);
  const auto boot = disc.boot();
  if (!boot.error.empty()) return refuse("the disc cannot be used: " + boot.error);
  dc_map::Map map;
  map.disc = boot.identity;
  map.tool = "segarecomp-dreamcast-map", map.tool_version = "1", map.evidence = "static-proven";
  map.program = {"program", boot.path, static_cast<std::uint32_t>(boot.program.size()), segarecomp::sha256_hex(boot.program)};
  for (const auto &[file, size] : disc.root_files()) {
    if (size <= kDriverHeader || size > segarecomp::arm7::kPageBytes * 2048 || map.sound) continue;
    const auto bytes = disc.file(file);
    if (!bytes || std::string_view(reinterpret_cast<const char *>(bytes->data()), 4) != "SDRV") continue;
    map.sound = dc_map::Sound{{"driver", file, size, segarecomp::sha256_hex(*bytes)}, kDriverHeader, (size - kDriverHeader) & ~3U, 0};
  }
  std::cout << dc_map::write(map);
  return 0;
}

int map_info(const fs::path &path) {
  const auto parsed = load_map(path);
  if (!parsed.map) {
    std::cout << "{\"ok\":false,\"error\":\"" << json_escape(parsed.error) << "\"}\n";
    return 8;
  }
  std::cout << "{\"ok\":true,\"platform\":\"dreamcast\",\"disc\":\"" << parsed.map->disc << "\"}\n";
  return 0;
}

}  // namespace

int segarecomp_dreamcast_command(int argc, char **argv) {
  const std::string_view verb = argc >= 3 ? argv[2] : "", first = argc >= 4 ? argv[3] : "";
  if (argc == 5 && verb == "map-new" && first == "--disc") return map_new(argv[4]);
  if (argc == 5 && verb == "map-info" && first == "--map") return map_info(argv[4]);
  if (argc == 9 && verb == "emit" && first == "--disc" && std::string_view(argv[5]) == "--map" && std::string_view(argv[7]) == "--output") {
    Title title;
    std::error_code ec;
    std::string error = load_title(argv[4], argv[6], title);
    fs::create_directories(argv[8], ec);
    if (error.empty()) error = write_program(title, argv[8]);
    return error.empty() ? 0 : refuse(error);
  }
  BuildOptions o;
  if (verb == "build" && parse_build_options(argc, argv, 3, "--disc", o)) {
    Builder builder(std::move(o));
    return run_build(builder);
  }
  std::cerr << "usage:\n" << segarecomp_dreamcast_usage;
  return 2;
}
