#!/usr/bin/env python3
"""ADR 0354: runtime writes to plain cartridge ROM, cartridge-device boundaries and the strict policy.

Project-authored, synthetic, router level (the real runtime.c and genesis_snapshot.c, no generated program):
  * declared cartridge owners keep their typed diagnostics for every access that OVERLAPS their extent, including a word/long that
    starts below $200000 (visible SRAM, hidden SRAM, unsupported layout, X24C01 EEPROM), atomically (whole runtime unchanged);
  * an access that only touches plain ROM is discarded and counted (default) or stops with rom_write_prohibited (strict);
  * RUNTIME_NOTES surfaces the counter (and prints nothing for an unremarkable run);
  * SEGARECOMP_GENESIS_ROM_WRITES=strict is read once per run independently of an explicit host region selection, only ever enables
    the policy, is kept across a state restored within the run, and the host setter is refused once the guest started.
usage: genesis_rom_write_policy_test.py <cc> <source-root>
"""
import os
import pathlib
import subprocess
import sys
import tempfile

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "genesis_snapshot.h"
#include "segarecomp/device/sega/genesis/controller_io_contract.h"

static GenesisCartridgeSramConfig sram_config(uint8_t kind, uint8_t layout_supported, uint8_t always_mapped) {
  GenesisCartridgeSramConfig c;
  memset(&c, 0, sizeof c);
  c.kind = kind; c.layout_supported = layout_supported; c.always_mapped = always_mapped; c.lane_odd = 1U;
  if (kind == SEGARECOMP_GENESIS_CARTRIDGE_KIND_EEPROM_X24C01) { c.start = c.end = UINT32_C(0x200001); c.storage_bytes = 128U; }
  else { c.start = UINT32_C(0x200001); c.end = UINT32_C(0x2003FF); c.storage_bytes = 512U; }
  return c;
}

static uint8_t storage[512];

/* One access on a fresh copy; returns the status and checks atomicity on failure. */
static GenesisAccessResultKind access(GenesisRuntime *rt, uint32_t address, GenesisAccessWidth width, GenesisAccessDirection direction,
                                      uint32_t value, GenesisRuntimeStop *stop) {
  GenesisRuntime before = *rt;
  uint8_t storage_before[sizeof storage];
  GenesisAccessResultKind status;
  memcpy(storage_before, storage, sizeof storage);
  status = genesis_route_access(rt, address, width, direction, &value, stop);
  if (status != GENESIS_ACCESS_OK)
    assert(memcmp(rt, &before, sizeof before) == 0 && memcmp(storage, storage_before, sizeof storage) == 0);
  return status;
}

static void expect_stop(GenesisRuntime *rt, uint32_t address, GenesisAccessWidth width, GenesisAccessDirection direction,
                        GenesisStopClass stop_class, GenesisDiagnosticCategory diagnostic) {
  GenesisRuntimeStop stop;
  memset(&stop, 0, sizeof stop);
  if (access(rt, address, width, direction, UINT32_C(0xA5A5A5A5), &stop) != GENESIS_ACCESS_FAIL || stop.stop_class != stop_class ||
      stop.diagnostic_category != diagnostic) {
    fprintf(stderr, "address %06X width %d dir %d: class %d diag %d\n", (unsigned)address, (int)width, (int)direction,
            (int)stop.stop_class, (int)stop.diagnostic_category);
    assert(0);
  }
}

static void expect_discard(GenesisRuntime *rt, uint32_t address, GenesisAccessWidth width) {
  GenesisRuntimeStop stop;
  const uint64_t count = rt->rom_writes_discarded;
  uint8_t storage_before[sizeof storage];
  memcpy(storage_before, storage, sizeof storage);
  assert(access(rt, address, width, GENESIS_ACCESS_WRITE, UINT32_C(0xA5A5A5A5), &stop) == GENESIS_ACCESS_OK);
  assert(rt->rom_writes_discarded == count + 1U && memcmp(storage, storage_before, sizeof storage) == 0);
}

static GenesisRuntime with(const GenesisCartridgeSramConfig *config, uint8_t control, uint8_t strict) {
  GenesisRuntime rt;
  memset(&rt, 0, sizeof rt);
  memset(storage, 0xFF, sizeof storage);
  rt.cartridge_sram = config; rt.cartridge_sram_storage = storage; rt.cartridge_sram_control = control; rt.rom_write_strict = strict;
  return rt;
}

static void router(void) {
  const GenesisStopClass DEV = GENESIS_STOP_UNSUPPORTED_DEVICE_ACCESS, MEM = GENESIS_STOP_UNSUPPORTED_MEMORY_REGION;
  const GenesisCartridgeSramConfig sram = sram_config(SEGARECOMP_GENESIS_CARTRIDGE_KIND_SRAM, 1U, 0U);
  const GenesisCartridgeSramConfig wide = sram_config(SEGARECOMP_GENESIS_CARTRIDGE_KIND_SRAM, 0U, 0U);
  const GenesisCartridgeSramConfig eeprom = sram_config(SEGARECOMP_GENESIS_CARTRIDGE_KIND_EEPROM_X24C01, 1U, 1U);
  GenesisRuntimeStop stop;
  GenesisRuntime rt;
  unsigned strict;

  for (strict = 0U; strict <= 1U; ++strict) {
    /* Visible SRAM: every access that overlaps the extent with an unsupported width or lane is the typed SRAM stop, also when it
       starts below $200000 (the regression: a LONG at $1FFFFE reaches $200001). The device diagnostic wins in both policies. */
    rt = with(&sram, (uint8_t)SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_MAP, (uint8_t)strict);
    expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_READ, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    expect_stop(&rt, UINT32_C(0x200000), GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    expect_stop(&rt, UINT32_C(0x2003FE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    expect_stop(&rt, UINT32_C(0x200002), GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    assert(rt.rom_writes_discarded == 0U);
    /* The supported BYTE on the lane reaches the SRAM. */
    assert(access(&rt, UINT32_C(0x200001), GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, UINT32_C(0x42), &stop) == GENESIS_ACCESS_OK &&
           storage[0] == 0x42U && rt.rom_writes_discarded == 0U);
    /* A word ending just below the window touches only ROM. */
    if (strict == 0U) expect_discard(&rt, UINT32_C(0x1FFFFC), GENESIS_ACCESS_WORD);
    else expect_stop(&rt, UINT32_C(0x1FFFFC), GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, MEM, GENESIS_DIAG_ROM_WRITE_PROHIBITED);

    /* Hidden SRAM over ROM: the extent is plain cartridge ROM for every width (the ADR 0098 visibility policy); its writes are the
       ordinary ROM writes and never reach the SRAM. */
    rt = with(&sram, 0U, (uint8_t)strict);
    if (strict == 0U) {
      expect_discard(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG);
      expect_discard(&rt, UINT32_C(0x200000), GENESIS_ACCESS_WORD);
      expect_discard(&rt, UINT32_C(0x200001), GENESIS_ACCESS_BYTE);
    } else {
      expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, MEM, GENESIS_DIAG_ROM_WRITE_PROHIBITED);
      expect_stop(&rt, UINT32_C(0x200001), GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, MEM, GENESIS_DIAG_ROM_WRITE_PROHIBITED);
    }

    /* A declared but unsupported layout fails closed on every overlapping access, visible or hidden. */
    rt = with(&wide, 0U, (uint8_t)strict);
    expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_LAYOUT);
    expect_stop(&rt, UINT32_C(0x200001), GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_LAYOUT);
    rt.cartridge_sram_control = (uint8_t)SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_MAP;
    expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_READ, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_LAYOUT);

    /* X24C01 EEPROM: only the BYTE location is the device; any wider access overlapping it is its typed stop. */
    rt = with(&eeprom, 0U, (uint8_t)strict);
    expect_stop(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    expect_stop(&rt, UINT32_C(0x200000), GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, DEV, GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS);
    assert(access(&rt, UINT32_C(0x200001), GENESIS_ACCESS_BYTE, GENESIS_ACCESS_WRITE, UINT32_C(0x03), &stop) == GENESIS_ACCESS_OK &&
           rt.rom_writes_discarded == 0U);
  }

  /* Without a declared owner: a long at the end of the window keeps the ROM-write stop (it straddles $400000); the rest is discarded. */
  rt = with(NULL, 0U, 0U); rt.cartridge_sram_storage = NULL;
  expect_discard(&rt, UINT32_C(0x1FFFFE), GENESIS_ACCESS_LONG);
  expect_stop(&rt, UINT32_C(0x3FFFFE), GENESIS_ACCESS_LONG, GENESIS_ACCESS_WRITE, MEM, GENESIS_DIAG_ROM_WRITE_PROHIBITED);
  expect_stop(&rt, UINT32_C(0x000001), GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, MEM, GENESIS_DIAG_ODD_EFFECTIVE_ADDRESS);
  assert(rt.rom_writes_discarded == 1U);

  /* RUNTIME_NOTES is the reporting path of the capture and viewer builds: it carries the counter, and stays silent when nothing is
     notable. */
  {
    char text[512];
    size_t n;
    FILE *f = tmpfile();
    assert(f != NULL);
    genesis_runtime_write_notes(&rt, 0U, 0U, f);
    rewind(f); n = fread(text, 1, sizeof text - 1U, f); text[n] = '\0'; fclose(f);
    assert(strncmp(text, "RUNTIME_NOTES {", 15) == 0 && strstr(text, "\"rom_writes_discarded\":1}") != NULL);
    rt = with(NULL, 0U, 0U);
    f = tmpfile();
    assert(f != NULL);
    genesis_runtime_write_notes(&rt, 0U, 0U, f);
    assert(ftell(f) == 0L);
    fclose(f);
  }
  puts("router: ok");
}

/* env_strict = 1 when the run has SEGARECOMP_GENESIS_ROM_WRITES=strict. */
static void config(int env_strict) {
  GenesisControlTransfer refusal;
  GenesisRuntime *rt = (GenesisRuntime *)calloc(1U, sizeof *rt);
  GenesisRuntime *other = (GenesisRuntime *)calloc(1U, sizeof *other);
  assert(rt != NULL && other != NULL);
  /* Explicit host region selection does not skip the policy. */
  assert(genesis_runtime_set_region(rt, (unsigned)SEGARECOMP_GENESIS_REGION_JAPAN_NTSC) == 0);
  assert(genesis_runtime_configure_run(rt, &refusal) == 0);
  assert(rt->rom_write_strict == (uint8_t)env_strict && rt->rom_write_policy_configured == 1U);
  /* Once per run: a later configure (every runner slice calls it) does not read the environment again. */
  rt->rom_write_strict = 0U;
  assert(genesis_runtime_configure_run(rt, &refusal) == 0 && rt->rom_write_strict == 0U);
  rt->rom_write_strict = (uint8_t)env_strict;
  /* The host setter: strict is kept; a host non-strict choice is overridden only by an explicit strict environment. */
  assert(genesis_runtime_set_rom_write_strict(other, 1U) == 0);
  assert(genesis_runtime_configure_run(other, &refusal) == 0 && other->rom_write_strict == 1U);
  memset(other, 0, sizeof *other);
  assert(genesis_runtime_set_rom_write_strict(other, 0U) == 0);
  assert(genesis_runtime_configure_run(other, &refusal) == 0 && other->rom_write_strict == (uint8_t)env_strict);
  /* The setter is refused once the guest has started. */
  other->scheduler.master_ticks = 1U;
  assert(genesis_runtime_set_rom_write_strict(other, (unsigned)!env_strict) == -1 && other->rom_write_strict == (uint8_t)env_strict);

  /* A state restored within the run keeps the live policy (it is a run configuration, never serialized) and is not re-read. */
  {
    GenesisSnapshotMachine machine;
    GenesisSnapshotIdentity identity;
    GenesisSnapshotBuffer buffer;
    GenesisSnapshotStatus status;
    memset(&machine, 0, sizeof machine); memset(&identity, 0, sizeof identity); memset(&buffer, 0, sizeof buffer);
    machine.runtime = rt;
    rt->rom_write_strict = 1U; rt->rom_writes_discarded = 7U; rt->d[0] = UINT32_C(0x11111111);
    status = genesis_snapshot_capture(&machine, &identity, NULL, &buffer);
    if (status != GENESIS_SNAPSHOT_OK) { fprintf(stderr, "capture status %d\n", (int)status); assert(0); }
    rt->d[0] = UINT32_C(0x22222222);
    status = genesis_snapshot_restore(&machine, &identity, buffer.data, buffer.size);
    if (status != GENESIS_SNAPSHOT_OK) { fprintf(stderr, "restore status %d\n", (int)status); assert(0); }
    assert(rt->d[0] == UINT32_C(0x11111111));
    assert(rt->rom_write_strict == 1U && rt->rom_write_policy_configured == 1U && rt->rom_writes_discarded == 7U);
    assert(genesis_runtime_configure_run(rt, &refusal) == 0 && rt->rom_write_strict == 1U);
    genesis_snapshot_buffer_free(&buffer);
  }
  free(rt); free(other);
  printf("config(%d): ok\n", env_strict);
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "router") == 0) router();
  else if (argc == 3 && strcmp(argv[1], "config") == 0) config(argv[2][0] == '1');
  else return 2;
  return 0;
}
'''


def main() -> int:
    compiler, root = sys.argv[1], pathlib.Path(sys.argv[2])
    runtime = root / "platforms/genesis/runtime"
    machine = root / "platforms/genesis/machine/include"
    device = root / "libs/device/sega/genesis/include"
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        (work / "harness.c").write_text(HARNESS)
        program = work / "rom_write_policy"
        built = subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "-I", str(runtime), "-I", str(machine), "-I", str(device),
                                str(work / "harness.c"), str(runtime / "runtime.c"), str(runtime / "genesis_snapshot.c"), "-o", str(program)],
                               text=True, capture_output=True)
        assert built.returncode == 0, built.stderr
        clean = {key: value for key, value in os.environ.items() if key != "SEGARECOMP_GENESIS_ROM_WRITES"}
        cases = [(["router"], {}), (["config", "0"], {}), (["config", "0"], {"SEGARECOMP_GENESIS_ROM_WRITES": "lenient"}),
                 (["config", "1"], {"SEGARECOMP_GENESIS_ROM_WRITES": "strict"}), (["config", "1"], {"SEGARECOMP_GENESIS_ROM_WRITES": "STRICT"})]
        for arguments, extra in cases:
            ran = subprocess.run([str(program), *arguments], text=True, capture_output=True, env={**clean, **extra})
            assert ran.returncode == 0, (arguments, extra, ran.stdout, ran.stderr)
    print("genesis_rom_write_policy_test: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
