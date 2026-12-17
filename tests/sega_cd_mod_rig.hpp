// SEG-148-T005..T007 (ADR 0329): a synthetic Sega CD machine for the mod-layer tests. The REAL scheduler loop (scd_machine_run), devices, VDP onset and save-state codec run; only the main processor is
// synthetic (it counts in D2 and in work RAM, 400 cycles per step) and the sub stays in reset. No BIOS or disc content: the "BIOS" is eight bytes of reset vectors and zeros.
#pragma once
#include "scd_mod_scheduler.h"
#include "scd_snapshot.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace scd_rig {

inline int synthetic_main(ScdMachine *m) {
  m->cpu[SCD_MAIN].d[2] += 1U;
  m->work_ram[0x10] = static_cast<uint8_t>(m->work_ram[0x10] + 1U);
  return scd_retire(m, SCD_MAIN, 400U);
}

struct Machine {
  std::unique_ptr<ScdMachine> m = std::make_unique<ScdMachine>();
  std::vector<uint8_t> bios = std::vector<uint8_t>(0x20000U, 0U);
  ScdProgram program{};
  ScdAuthentic authentic{};
  ScdDisc disc{};
  std::string disc_identity = std::string(64U, 'd'), bios_sha = std::string(64U, 'b'), program_identity = std::string(64U, 'e');

  bool init() {
    bios[1] = 0xFF; bios[2] = 0xFE; bios[6] = 0x02;   // SSP $00FFFE00, PC $00000200
    program.processors[SCD_MAIN].dispatch = synthetic_main;
    program.processors[SCD_SUB].dispatch = synthetic_main;
    program.disc.identity = disc_identity.c_str();
    program.program_identity = program_identity.c_str();
    authentic.bios_sha256 = bios_sha.c_str();
    authentic.bios_size = static_cast<uint32_t>(bios.size());
    return scd_machine_init_bios(m.get(), &program, &authentic, &disc, bios.data(), static_cast<uint32_t>(bios.size()), UINT64_C(1) << 40) == 0;
  }
  // Runs to the barrier (strictly before an onset) at which `frames` frames have finished.
  bool run_to_barrier(uint64_t frames) {
    ScdRunResult r = scd_machine_run(m.get(), m->vdp_onset);
    while (r == SCD_RUN_DEADLINE && m->vdp_frames < frames) r = scd_machine_run(m.get(), m->vdp_onset + scd_frame_ticks(m.get()));
    return r == SCD_RUN_DEADLINE && m->vdp_frames == frames;
  }
  ~Machine() { scd_machine_release(m.get()); }
};

}  // namespace scd_rig
