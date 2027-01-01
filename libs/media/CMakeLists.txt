add_library(segarecomp_media
  src/chd.cpp
  src/disc.cpp
  src/disc_map.cpp
  src/dreamcast_map.cpp
  src/iso9660.cpp
  src/cartridge_map.cpp
  src/s32x_map.cpp
  src/mod_adapter.cpp
  src/mod_audio.cpp
  src/mod_disc.cpp
  src/mod_edits.cpp
  src/mod_guest.cpp
  src/mod_hooks.cpp
  src/mod_geometry.cpp
  src/mod_memory.cpp
  src/mod_package.cpp
  src/mod_project.cpp
  src/mod_set.cpp
  src/mod_variant.cpp
  src/patch_archive.cpp
  src/patch_bps.cpp
  src/patch_package.cpp
  src/recomp_map.cpp
  src/rom.cpp
  src/saturn_disc.cpp
  src/sha256.cpp
)
add_library(segarecomp::media ALIAS segarecomp_media)
target_link_libraries(segarecomp_media PUBLIC segarecomp::base)
target_include_directories(segarecomp_media PUBLIC include)
segarecomp_enable_warnings(segarecomp_media)
