// ADR 0421: `segarecomp 32x build`. The map names the cartridge's code for the 68000, the two SH-2 and the sound processor; the build checks it against the
// cartridge, generates C for it and links that with the runtime. The title is never run by the build.
#include "s32x_command.hpp"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "program.hpp"
#include "program_build.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/machine/genesis/z80_images.hpp"
#include "segarecomp/s32x_map.hpp"

namespace fs = std::filesystem;
namespace z80 = segarecomp::machine::genesis::z80;
using namespace segarecomp_cli;

namespace {

constexpr const char *kIncludes[] = {"platforms/32x", "platforms/genesis/runtime", "libs/cpu/m68k/include", "libs/codegen/c11/include", "libs/device/sega/genesis/include", "libs/device/sega/psg/include", "libs/device/sega/ym2612/include", "libs/device/sega/ym2612/third_party/ymfm", "libs/core/include", "libs/media/include"};
constexpr const char *kRuntime[] = {
    "platforms/32x/adapter.c", "platforms/32x/chip.c", "platforms/32x/cpu.c", "platforms/32x/machine.c", "platforms/32x/pwm.c", "platforms/32x/sound.c", "platforms/32x/state.c", "platforms/32x/video.c", "platforms/32x/runner.cpp",
    "platforms/genesis/runtime/runtime.c", "platforms/genesis/runtime/vdp_render.c", "platforms/genesis/runtime/frame_export.c", "platforms/genesis/runtime/z80_machine.c",
    "platforms/genesis/runtime/genesis_audio.c", "platforms/genesis/runtime/genesis_mixer.c", "platforms/genesis/runtime/genesis_snapshot.c", "libs/device/sega/psg/src/sn76489.c",
    "libs/device/sega/ym2612/src/ym2612.cpp", "libs/device/sega/ym2612/third_party/ymfm/ymfm_opn.cpp",
    "libs/device/sega/ym2612/third_party/ymfm/ymfm_adpcm.cpp", "libs/device/sega/ym2612/third_party/ymfm/ymfm_ssg.cpp", "libs/media/src/sha256.cpp"};

constexpr const char *kHeaders[] = {"platforms/32x", "platforms/genesis/runtime", "libs/codegen/c11/include", "libs/cpu/m68k/include", "libs/device/sega", "libs/media/include", "libs/core/include"};
constexpr RuntimeSpec kSpec{"32x", "segarecomp.32x_build.objects.v1", kRuntime, kIncludes, kHeaders, "S32X_DISPLAY", {}};

segarecomp::s32x_map::ParseResult load_map(const fs::path &path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec || size > std::uintmax_t{16} << 20U) return {std::nullopt, "the map cannot be read or is too large"};
  return segarecomp::s32x_map::parse(read_text(path));
}

int map_info(const fs::path &path) {
  const auto parsed = load_map(path);
  if (!parsed.map) {
    std::cout << "{\"ok\":false,\"error\":\"" << json_escape(parsed.error) << "\"}" << std::endl;
    return 8;
  }
  std::cout << "{\"ok\":true,\"platform\":\"32x\",\"cartridge\":\"" << parsed.map->cartridge << "\"}" << std::endl;
  return 0;
}

class Builder final : public ProgramBuilder {
 public:
  explicit Builder(BuildOptions options) : ProgramBuilder(kSpec, std::move(options)) {}

 private:
  BuildResult analyze() override {
    std::error_code ec;
    const auto size = fs::file_size(o_.input, ec);
    if (ec || size > segarecomp::s32x_map::kMaxCartridgeBytes) return BuildFailure{"analyze", "the cartridge cannot be read or is too large"};
    rom_ = read_text(o_.input);
    auto parsed = load_map(o_.map);
    if (!parsed.map) return BuildFailure{"analyze", "the recompilation map was refused: " + parsed.error};
    map_ = std::move(*parsed.map);
    if (map_.cartridge != sha_of(rom_) || map_.size != rom_.size()) return BuildFailure{"analyze", "the recompilation map is for another cartridge"};
    return std::nullopt;
  }

  BuildResult generate(const fs::path &src) override {
    segarecomp::TranslationUnitSharder sharder(src, "s32x", {{"main", 48, 0}, {"sh2", 96, 0}});
    made_ = segarecomp::s32x::generate(sharder.stream(), map_, bytes_of(rom_), map_.cartridge);
    if (!made_.error.empty()) return BuildFailure{"generate", made_.error};
    if (const std::string error = sharder.finish(); !error.empty()) return BuildFailure{"generate", error};
    z80::Registry registry;
    for (const auto &image : map_.sound) {
      z80::Epoch epoch;
      for (const auto &part : image)
        for (std::uint32_t i = 0; i < part.length; ++i) {
          const std::uint32_t at = part.address + i;
          epoch.ram[at] = part.rom ? static_cast<std::uint8_t>(rom_[*part.rom + i]) : part.value;
          epoch.written[at / 8] = static_cast<std::uint8_t>(epoch.written[at / 8] | 1U << (at % 8));
        }
      if (std::uint32_t bound = 0; registry.add(epoch, bound) == z80::AddOutcome::bound_exceeded) return BuildFailure{"generate", "the map has too many sound programs"};
    }
    // Drivers write into their own code: where a byte differs from the image, the other instructions it can make are compiled too.
    const auto emitted = z80::emit_registry(registry, {.directory = src, .stem = "s32x_z80", .structural_alternatives = true, .codegen = {}});
    return emitted.ok() ? BuildResult{} : BuildFailure{"generate", "a sound program was not admitted: " + emitted.error};
  }

  std::string status_members() const override {
    return ",\"cartridge\":\"" + map_.cartridge + "\",\"main_instructions\":" + std::to_string(made_.main_instructions) + ",\"sub_words\":" + std::to_string(made_.sub_words) +
           ",\"sound_images\":" + std::to_string(map_.sound.size());
  }
  std::vector<std::string> unit_flags(const fs::path &name) const override {
    return name == "genesis_snapshot.c" ? std::vector<std::string>{"-DSEGARECOMP_GENESIS_SOUND"} : std::vector<std::string>{};
  }

  std::string rom_;
  segarecomp::s32x_map::Map map_;
  segarecomp::s32x::Generated made_;
};

int usage() {
  std::cerr << "usage:\n" << segarecomp_s32x_usage;
  return 2;
}

}  // namespace

int segarecomp_s32x_command(int argc, char **argv) {
  const std::string_view verb = argc >= 3 ? argv[2] : "";
  if (argc == 5 && verb == "map-info" && std::string_view(argv[3]) == "--map") return map_info(argv[4]);
  BuildOptions o;
  if (verb != "build" || !parse_build_options(argc, argv, 3, "--rom", o)) return usage();
  Builder builder(std::move(o));
  return run_build(builder);
}
