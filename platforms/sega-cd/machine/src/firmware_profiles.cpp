#include "segarecomp/machine/sega_cd/firmware_profiles.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "scd_native_abi.h"
#include "scd_native_capability.h"
#include "segarecomp/sha256.hpp"

namespace segarecomp::machine::sega_cd {

const char *firmware_region_name(FirmwareRegion region) noexcept { return region == FirmwareRegion::japan ? "japan" : region == FirmwareRegion::usa ? "usa" : "europe"; }

const std::vector<FirmwareProfile> &firmware_profiles() {
  // ADR 0371: the runtime's own table is the only one. Every entry of it is implemented; `supported` stays for a profile that would be listed before it is.
  static const std::vector<FirmwareProfile> profiles = [] {
    std::vector<FirmwareProfile> out;
    for (const ScdNativeProfile &p : scd_native_profiles)
      out.push_back({p.id, p.region == SCD_NATIVE_REGION_JAPAN ? FirmwareRegion::japan : p.region == SCD_NATIVE_REGION_USA ? FirmwareRegion::usa : FirmwareRegion::europe,
                     p.model == 1U ? "model1" : "model2", p.pal != 0U ? "pal" : "ntsc", true});
    return out;
  }();
  return profiles;
}

const FirmwareProfile *find_firmware_profile(std::string_view id) noexcept {
  const auto &all = firmware_profiles();
  const auto at = std::find_if(all.begin(), all.end(), [&](const FirmwareProfile &p) { return id == p.id; });
  return at == all.end() ? nullptr : &*at;
}

const FirmwareCapability *firmware_capability(std::string_view profile) noexcept {
  static const std::vector<FirmwareCapability> all = [] {
    static constexpr struct { std::uint8_t bit; const char *name; } areas[] = {{SCD_NATIVE_AREA_BOOT_HANDOFF, "boot_handoff"}, {SCD_NATIVE_AREA_MAIN_LIBRARY, "main_library"},
        {SCD_NATIVE_AREA_CD_SERVICES, "cd_services"}, {SCD_NATIVE_AREA_BACKUP_RAM, "backup_ram"}, {SCD_NATIVE_AREA_RAM_CARTRIDGE, "ram_cartridge"}};
    const auto names = [](std::uint8_t mask) {
      std::vector<const char *> out;
      for (const auto &a : areas)
        if ((mask & a.bit) != 0U) out.push_back(a.name);
      return out;
    };
    std::vector<FirmwareCapability> out;
    for (const ScdNativeProfileCapability &row : scd_native_capabilities)
      out.push_back({row.profile, find_firmware_profile(row.profile) != nullptr, row.synthetic_validated != 0U, names(row.reference_areas), names(row.not_comparable_areas),
                     row.commercial_titles, row.known_deviations});
    return out;
  }();
  const auto at = std::find_if(all.begin(), all.end(), [&](const FirmwareCapability &c) { return profile == c.profile; });
  return at == all.end() ? nullptr : &*at;
}

std::string DiscRegions::text() const {
  if (!recognized) return "unrecognized";
  std::string out;
  for (const auto region : {FirmwareRegion::japan, FirmwareRegion::usa, FirmwareRegion::europe})
    if (has(region)) out += (out.empty() ? "" : ", ") + std::string(firmware_region_name(region));
  return out;
}

DiscRegions parse_disc_regions(std::string_view field) {
  DiscRegions out;
  if (field.empty()) return out;
  bool letters = true;
  for (const char c : field) {
    if (c == 'J' || c == 'j') out.japan = true;
    else if (c == 'U' || c == 'u') out.usa = true;
    else if (c == 'E' || c == 'e') out.europe = true;
    else letters = false;
  }
  if (letters) {
    out.recognized = true;
    return out;
  }
  out = {};
  if (field.size() != 1U) return out;
  const char c = field[0];
  const unsigned digit = c >= '0' && c <= '9' ? static_cast<unsigned>(c - '0') : c >= 'A' && c <= 'F' ? static_cast<unsigned>(c - 'A') + 10U : c >= 'a' && c <= 'f' ? static_cast<unsigned>(c - 'a') + 10U : 0U;
  out.japan = (digit & 3U) != 0U;
  out.usa = (digit & 4U) != 0U;
  out.europe = (digit & 8U) != 0U;
  out.recognized = digit != 0U;
  return out;
}

const char *firmware_eligibility_code(FirmwareEligibility eligibility) noexcept {
  switch (eligibility) {
    case FirmwareEligibility::eligible: return "eligible";
    case FirmwareEligibility::region_unrecognized: return "firmware_region_unrecognized";
    case FirmwareEligibility::region_unsupported: return "firmware_region_unsupported";
    case FirmwareEligibility::profile_unknown: return "firmware_profile_unknown";
    case FirmwareEligibility::profile_unsupported: return "firmware_profile_unsupported";
    case FirmwareEligibility::profile_region_mismatch: return "firmware_profile_region_mismatch";
  }
  return "firmware_region_unrecognized";
}

namespace {

std::string supported_text() {
  std::string out;
  for (const auto &p : firmware_profiles())
    if (p.supported) out += (out.empty() ? "" : ", ") + std::string(p.id);
  return out;
}

}  // namespace

FirmwareSelection select_firmware_profile(std::string_view region_field, std::string_view requested) {
  FirmwareSelection out;
  out.regions = parse_disc_regions(region_field);
  const auto refuse = [&](FirmwareEligibility why, std::string message) {
    out.result = why;
    out.message = std::move(message);
    return out;
  };
  const FirmwareProfile *wanted = nullptr;
  if (!requested.empty()) {
    wanted = find_firmware_profile(requested);
    if (wanted == nullptr) return refuse(FirmwareEligibility::profile_unknown, "There is no firmware profile \"" + std::string(requested) + "\" (supported: " + supported_text() + ").");
    if (!wanted->supported) return refuse(FirmwareEligibility::profile_unsupported, "The native firmware does not support the profile " + std::string(wanted->id) + " yet (supported: " + supported_text() + ").");
  }
  if (!out.regions.recognized) return refuse(FirmwareEligibility::region_unrecognized, "The disc's header does not name a region, so no firmware profile can be chosen for it.");
  if (wanted != nullptr) {
    if (!out.regions.has(wanted->region)) return refuse(FirmwareEligibility::profile_region_mismatch, "The disc is for " + out.regions.text() + ", and the profile " + std::string(wanted->id) + " is not.");
  } else {
    for (const auto &p : firmware_profiles())
      if (p.supported && out.regions.has(p.region)) { wanted = &p; break; }
    if (wanted == nullptr) return refuse(FirmwareEligibility::region_unsupported, "The disc is for " + out.regions.text() + ", and the native firmware does not support that region yet (supported: " + supported_text() + ").");
  }
  out.result = FirmwareEligibility::eligible;
  out.profile = wanted;
  return out;
}

FirmwareSelection select_firmware_profile_of_block(std::span<const std::uint8_t> first_block, std::string_view requested) {
  std::string field;
  for (std::size_t i = 0x1F0U; i < 0x1F3U && first_block.size() >= kDiscUserBytes; ++i)
    if (first_block[i] != 0U && first_block[i] != 0x20U) field.push_back(static_cast<char>(first_block[i]));
  return select_firmware_profile(std::string_view(field), requested);
}

FirmwareSelection select_firmware_profile(const DiscImage &disc, std::string_view requested) {
  std::array<std::uint8_t, kDiscUserBytes> block{};
  const bool read = !disc.tracks().empty() && disc.read_user_data(disc.tracks().front().first_lba, block) == DiscError::none;
  return select_firmware_profile_of_block(read ? std::span<const std::uint8_t>(block) : std::span<const std::uint8_t>(), requested);
}

std::string native_firmware_identity_of(std::uint32_t abi_version, std::string_view implementation_version, std::string_view profile) {
  const std::string text = "segarecomp.sega_cd.native_firmware\nabi " + std::to_string(abi_version) + "\nimplementation " + std::string(implementation_version) + "\nprofile " + std::string(profile) + "\n";
  return sha256_hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
}

NativeFirmwareStatement current_native_firmware(std::string_view profile) {
  return {SCD_NATIVE_IMPLEMENTATION_VERSION, std::string(profile), native_firmware_identity_of(SCD_NATIVE_ABI_VERSION, SCD_NATIVE_IMPLEMENTATION_VERSION, profile), SCD_NATIVE_ABI_VERSION};
}

const char *native_firmware_standing_code(NativeFirmwareStanding standing) noexcept {
  switch (standing) {
    case NativeFirmwareStanding::current: return "current";
    case NativeFirmwareStanding::other_version: return "other_version";
    case NativeFirmwareStanding::other_abi: return "other_abi";
    case NativeFirmwareStanding::other_profile: return "other_profile";
    case NativeFirmwareStanding::invalid: return "invalid";
  }
  return "invalid";
}

NativeFirmwareStanding judge_native_firmware(const NativeFirmwareStatement &stated, std::string_view profile) {
  // "major.minor.patch", one to four digits each, no leading zero
  unsigned parts = 0;
  std::size_t digits = 0;
  bool well_formed = !stated.implementation_version.empty() && stated.implementation_version.size() <= 14U;
  for (std::size_t i = 0; i <= stated.implementation_version.size() && well_formed; ++i) {
    const char c = i < stated.implementation_version.size() ? stated.implementation_version[i] : '.';
    if (c == '.') {
      well_formed = digits >= 1U && digits <= 4U && !(digits > 1U && stated.implementation_version[i - digits] == '0');
      ++parts;
      digits = 0;
    } else {
      well_formed = c >= '0' && c <= '9';
      ++digits;
    }
  }
  if (!well_formed || parts != 3U || stated.abi_version == 0U || find_firmware_profile(stated.profile) == nullptr ||
      stated.identity != native_firmware_identity_of(stated.abi_version, stated.implementation_version, stated.profile))
    return NativeFirmwareStanding::invalid;
  if (stated.abi_version != SCD_NATIVE_ABI_VERSION) return NativeFirmwareStanding::other_abi;
  if (stated.profile != profile) return NativeFirmwareStanding::other_profile;
  return stated.implementation_version == SCD_NATIVE_IMPLEMENTATION_VERSION ? NativeFirmwareStanding::current : NativeFirmwareStanding::other_version;
}

}  // namespace segarecomp::machine::sega_cd
