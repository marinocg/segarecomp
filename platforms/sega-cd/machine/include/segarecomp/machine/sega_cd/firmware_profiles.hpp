#pragma once

// SEG-154 (ADR 0366 section 2.13): the native firmware's profiles, and the one rule that decides which of them - if any - a disc can use. The product CLI (build, emit, boot-contract) and
// the launcher both ask this rule; neither reads a region character itself.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "segarecomp/disc.hpp"

namespace segarecomp::machine::sega_cd {

enum class FirmwareRegion : std::uint8_t { japan, usa, europe };
[[nodiscard]] const char *firmware_region_name(FirmwareRegion region) noexcept;   // "japan" | "usa" | "europe"

struct FirmwareProfile {
  const char *id;              // "us-model1"
  FirmwareRegion region;
  const char *hardware_model;  // "model1" | "model2"; a Model 2 profile is only ever chosen by name
  const char *timing;          // "ntsc" | "pal"
  bool supported;              // the runtime implements it; an unsupported profile is listed so that a refusal can name it
};
[[nodiscard]] const std::vector<FirmwareProfile> &firmware_profiles();
[[nodiscard]] const FirmwareProfile *find_firmware_profile(std::string_view id) noexcept;

// What is known about a profile (runtime/scd_native_capability.h, the one statement of it). The areas are named: "boot_handoff", "main_library", "cd_services", "backup_ram", "ram_cartridge".
struct FirmwareCapability {
  const char *profile;
  bool implemented;                  // the runtime has the profile
  bool synthetic_validated;          // project-authored programs check it
  std::vector<const char *> reference_validated;  // areas compared with an original firmware of this region and model
  std::vector<const char *> not_comparable;       // areas the originals could not be made to exercise
  unsigned commercially_qualified_titles;
  const char *known_deviations;      // "" when none is recorded
};
// nullptr for a profile that does not exist.
[[nodiscard]] const FirmwareCapability *firmware_capability(std::string_view profile) noexcept;

// The regions a disc's header names. `recognized` is false for an empty field, for any character that is no region code, and for a one-digit code without a region bit: such a disc is
// never assumed to belong to a region.
struct DiscRegions {
  bool recognized{};
  bool japan{}, usa{}, europe{};
  [[nodiscard]] bool has(FirmwareRegion region) const noexcept { return region == FirmwareRegion::japan ? japan : region == FirmwareRegion::usa ? usa : europe; }
  [[nodiscard]] std::string text() const;   // "japan, usa" | "unrecognized"
};
// The printable characters of the boot header's region field ($1F0-$1F2): letters J, U, E in any combination, or one hexadecimal digit whose bits 0-3 are Japan, Japan (PAL), the Americas and
// Europe. `E` alone is the letter. Case is not significant.
[[nodiscard]] DiscRegions parse_disc_regions(std::string_view field);

enum class FirmwareEligibility : std::uint8_t {
  eligible,
  region_unrecognized,      // the disc does not say which region it is for
  region_unsupported,       // the disc names regions, none of which a supported profile serves
  profile_unknown,          // the requested profile does not exist
  profile_unsupported,      // it exists, the runtime does not implement it
  profile_region_mismatch,  // it is supported, and the disc is for other regions
};
[[nodiscard]] const char *firmware_eligibility_code(FirmwareEligibility eligibility) noexcept;

struct FirmwareSelection {
  FirmwareEligibility result{FirmwareEligibility::region_unrecognized};
  const FirmwareProfile *profile{};   // set when eligible
  DiscRegions regions;
  std::string message;                // one sentence for a person; empty when eligible
};
// `requested` empty: the supported profile for the disc's region (the first in table order when the disc names several). Otherwise exactly that profile, or a refusal.
[[nodiscard]] FirmwareSelection select_firmware_profile(std::string_view region_field, std::string_view requested = {});
// The same for the first user block of track 1 (2,048 bytes; a shorter one is an unrecognized region): the one place that reads the field out of the header.
[[nodiscard]] FirmwareSelection select_firmware_profile_of_block(std::span<const std::uint8_t> first_block, std::string_view requested = {});
// The same for a loaded disc: the region field of track 1's first block (read whether or not the disc is bootable; an unreadable block is an unrecognized region).
[[nodiscard]] FirmwareSelection select_firmware_profile(const DiscImage &disc, std::string_view requested = {});

// What a program states about the native firmware it was built with, and what this version of the product would build in.
struct NativeFirmwareStatement {
  std::string implementation_version, profile, identity;
  std::uint32_t abi_version{};
};
[[nodiscard]] NativeFirmwareStatement current_native_firmware(std::string_view profile);
[[nodiscard]] std::string native_firmware_identity_of(std::uint32_t abi_version, std::string_view implementation_version, std::string_view profile);

enum class NativeFirmwareStanding : std::uint8_t {
  current,       // the same firmware
  other_version, // a genuine statement of another implementation version of the same ABI: the program is whole and plays; a rebuild changes the firmware
  other_abi,     // another firmware ABI: not a program this product can vouch for; rebuild
  other_profile, // another compatibility profile than the game's
  invalid,       // not a statement this product writes: a malformed version, or an identity that is not the one of the stated version, ABI and profile
};
[[nodiscard]] const char *native_firmware_standing_code(NativeFirmwareStanding standing) noexcept;
[[nodiscard]] NativeFirmwareStanding judge_native_firmware(const NativeFirmwareStatement &stated, std::string_view profile);

}  // namespace segarecomp::machine::sega_cd
