#ifndef SEGARECOMP_SCD_NATIVE_CAPABILITY_H
#define SEGARECOMP_SCD_NATIVE_CAPABILITY_H

/* What is known about each native firmware profile: the one statement of it. The machine library (firmware_profiles.hpp) and the capability report read this table, and
 * abi/inventory.json repeats it and is checked against it. It is data about evidence, not behaviour: nothing in the runtime reads it.
 *
 * The levels, weakest first:
 *   implemented             the profile is a row of scd_native_profiles (every row here)
 *   synthetic-validated     project-authored programs check it (tests/sega_cd_native_region_test.py)
 *   reference-validated     compared black box with at least one original firmware of that region and model, PER AREA, every difference recorded (docs/testing/sega-cd-native-firmware-reference.md)
 *   not comparable          an area the originals could not be made to exercise: nothing about it is validated against them
 *   commercially qualified  the number of retail titles taken through their qualification with this profile
 * known_deviations says what differs from the originals in the validated areas. */

#include <stdint.h>

#define SCD_NATIVE_AREA_BOOT_HANDOFF 0x01U  /* the state at the IP's and the SP's first instruction */
#define SCD_NATIVE_AREA_MAIN_LIBRARY 0x02U  /* the main boot-ROM library and its vectors */
#define SCD_NATIVE_AREA_CD_SERVICES 0x04U   /* _CDBIOS, _CDBOOT */
#define SCD_NATIVE_AREA_BACKUP_RAM 0x08U    /* _BURAM on the internal backup RAM */
#define SCD_NATIVE_AREA_RAM_CARTRIDGE 0x10U /* _mburam and the external cartridge */

typedef struct ScdNativeProfileCapability {
  const char *profile;
  uint8_t synthetic_validated;
  uint8_t reference_areas;      /* SCD_NATIVE_AREA_* */
  uint8_t not_comparable_areas; /* SCD_NATIVE_AREA_*, disjoint from reference_areas */
  uint8_t commercial_titles;
  const char *known_deviations; /* "" when none is known */
} ScdNativeProfileCapability;

static const ScdNativeProfileCapability scd_native_capabilities[] = {
    {"us-model1", 1U, 0x1FU, 0x00U, 2U, "the COMSTAT0-3 residue of the original's start exchange is not imitated"},
    {"us-model2", 1U, 0x1FU, 0x00U, 0U, "US 2.00 alone differs in COMM_SYNC; US 2.11 differs in the drive record after stand-by and in where a paused once-only play ends"},
    {"jp-model1", 1U, 0x03U, 0x1CU, 0U, "a disc sub program that executes STOP can hang the Japanese security block: the native firmware starts it before the IP"},
    {"jp-model2", 1U, 0x03U, 0x1CU, 0U, "a disc sub program that executes STOP can hang the Japanese security block: the native firmware starts it before the IP"},
    {"eu-model1", 1U, 0x1FU, 0x00U, 0U, "the drive record after stand-by, a music position at a track boundary and where a paused once-only play ends differ; the COMSTAT0-3 residue of the original's start exchange is not imitated"},
    {"eu-model2", 1U, 0x1FU, 0x00U, 0U, "the drive record after stand-by, a music position at a track boundary and where a paused once-only play ends differ"},
};

#endif
