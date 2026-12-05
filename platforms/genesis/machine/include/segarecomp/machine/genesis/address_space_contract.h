#ifndef SEGARECOMP_MACHINE_GENESIS_ADDRESS_SPACE_CONTRACT_H
#define SEGARECOMP_MACHINE_GENESIS_ADDRESS_SPACE_CONTRACT_H

#include <stdint.h>

/*
 * C/C++ machine-address policy shared by translation-time Genesis routing and
 * the strict-C11 generated runtime.  This owns the established work-RAM window
 * and the VDP register-window recognition boundary that translation-time
 * routing and the generated runtime must agree on; it is not a generic bus or
 * future-machine abstraction.
 */
#define SEGARECOMP_GENESIS_WORK_RAM_BEGIN UINT32_C(0x00FF0000)
#define SEGARECOMP_GENESIS_WORK_RAM_END UINT32_C(0x01000000)

static inline int segarecomp_genesis_work_ram_contains(uint32_t address,
                                                        uint32_t width) {
  const uint32_t size = SEGARECOMP_GENESIS_WORK_RAM_END -
                        SEGARECOMP_GENESIS_WORK_RAM_BEGIN;
  return width != UINT32_C(0) && width <= size &&
         address >= SEGARECOMP_GENESIS_WORK_RAM_BEGIN &&
         address <= SEGARECOMP_GENESIS_WORK_RAM_END - width;
}

/* VDP register window ($00C00000..$00C00020), the same 0x20-byte convention
 * already used for the controller-I/O window.  One source of truth shared by
 * the translation-time device-routing gate and the generated runtime's VDP
 * lane. */
#define SEGARECOMP_GENESIS_VDP_REGION_BEGIN UINT32_C(0x00C00000)
#define SEGARECOMP_GENESIS_VDP_REGION_END UINT32_C(0x00C00020)

static inline int segarecomp_genesis_vdp_region_contains(uint32_t address,
                                                          uint32_t width) {
  const uint32_t size = SEGARECOMP_GENESIS_VDP_REGION_END -
                        SEGARECOMP_GENESIS_VDP_REGION_BEGIN;
  return width != UINT32_C(0) && width <= size &&
         address >= SEGARECOMP_GENESIS_VDP_REGION_BEGIN &&
         address <= SEGARECOMP_GENESIS_VDP_REGION_END - width;
}

/* SEG-007-T115: the remaining reachable runtime-owned device windows whose
 * genesis_route_access lane already exists (see platforms/genesis/runtime/runtime.c)
 * but whose emission-stage static absolute-operand routing arm is added by
 * this task.  Each interval is one source of truth shared byte-for-byte by
 * the translation-time device-routing gate
 * (m68k_route_genesis_device_access) and the generated runtime's own
 * fail-closed recognition predicate, exactly like the VDP window above.  The
 * translation seam only defers the (address, width, direction) shape the
 * runtime owner already supports; it never models a device register. */

/* 68k-side Z80 bus-arbitration control registers: BUSREQ ($A11100) and RESET
 * ($A11200), covered as one tight interval (GTO1 v1.00 p. 76 SS4 "Z80
 * CONTROL").  Runtime owner: the SEG-007-T102 Z80 bus-arbitration policy owner. */
#define SEGARECOMP_GENESIS_Z80_ARBITRATION_REGION_BEGIN UINT32_C(0x00A11100)
#define SEGARECOMP_GENESIS_Z80_ARBITRATION_REGION_END UINT32_C(0x00A11300)
#define SEGARECOMP_GENESIS_Z80_ARBITRATION_BUSREQ_REGISTER UINT32_C(0x00A11100)
#define SEGARECOMP_GENESIS_Z80_ARBITRATION_RESET_REGISTER UINT32_C(0x00A11200)

static inline int segarecomp_genesis_z80_arbitration_region_contains(uint32_t address) {
  return address >= SEGARECOMP_GENESIS_Z80_ARBITRATION_REGION_BEGIN &&
         address < SEGARECOMP_GENESIS_Z80_ARBITRATION_REGION_END;
}

/* SEG-021-T036: the one lane whose ordinary read fails closed but whose architecturally DISCARDED read (the
 * read-before-write of memory CLR, memory Scc and memory MOVE from SR; never a value-consuming read) is admitted:
 * a WORD or even-BYTE read of exactly the write-only RESET register.  On hardware that read returns open-bus data
 * (Charles MacDonald, "Sega Genesis hardware notes" v0.8 section 1 note 4: the MSB of the next instruction fetch,
 * LSB zero; GTO1 v1.00 p. 76 documents the register as write-only) and has no side effect.  LONG, the odd byte and
 * every other in-region address stay fail-closed.  Shared by the translation-time gate and the generated runtime. */
static inline int segarecomp_genesis_discarded_read_admitted(uint32_t address, uint32_t width_bytes) {
  return address == SEGARECOMP_GENESIS_Z80_ARBITRATION_RESET_REGISTER && (width_bytes == 1U || width_bytes == 2U);
}

/* 68000 view of the Z80 area (SEG-032-T004, contract section 3; GTO1 v1.00 p. 77, GPGX `z80_read_byte`/`z80_write_byte`, ares
 * `cpu` bus): the 8 KiB sound RAM at $A00000 and its mirror at $A02000 ($A00000-$A03FFF, `address & $1FFF`), and the
 * write-only bank register at $A06000-$A060FF. The YM2612 ports ($A04000-$A04003) and the BUSREQ/RESET registers are separate
 * regions below. Runtime owner: genesis_z80_area_access, which realises the RAM byte count as GENESIS_Z80_RAM_BYTES. */
#define SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BEGIN UINT32_C(0x00A00000)
#define SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BYTES UINT32_C(8192)
#define SEGARECOMP_GENESIS_Z80_RAM_MIRROR_END UINT32_C(0x00A04000)
#define SEGARECOMP_GENESIS_Z80_BANK_REGISTER_BEGIN UINT32_C(0x00A06000)
#define SEGARECOMP_GENESIS_Z80_BANK_REGISTER_END UINT32_C(0x00A06100)

static inline int segarecomp_genesis_z80_ram_window_contains(uint32_t address) {
  return address >= SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BEGIN && address < SEGARECOMP_GENESIS_Z80_RAM_MIRROR_END;
}

static inline int segarecomp_genesis_z80_bank_register_contains(uint32_t address) {
  return address >= SEGARECOMP_GENESIS_Z80_BANK_REGISTER_BEGIN && address < SEGARECOMP_GENESIS_Z80_BANK_REGISTER_END;
}

/* Co-located PSG (SN76489) audio port: the odd byte $C00011 and its odd mirrors $C00013/$C00015/$C00017 (GTO1 v1.00 p. 10
 * "VDP AREA": "PSG 76489"; MacDonald and Genesis Plus GX/ares agree on the four odd addresses, SEG-032-T006, contract section 9).
 * Runtime owner: genesis_psg_access_68k, routed ahead of the VDP lane because the addresses are inside the VDP interval. */
#define SEGARECOMP_GENESIS_PSG_PORT_ADDRESS UINT32_C(0x00C00011)

static inline int segarecomp_genesis_psg_port_contains(uint32_t address) {
  return address == UINT32_C(0x00C00011) || address == UINT32_C(0x00C00013) || address == UINT32_C(0x00C00015) ||
         address == UINT32_C(0x00C00017);
}

/* Compat repair: idle-state hardware control registers that cartridges write once during boot with their power-on
 * value, and whose idle value this machine model already embodies:
 *   - the three serial-port control registers S-CTRL1/2/3 ($A10013, $A10019, $A1001F; GTO1 v1.00 pp. 72-75): writing
 *     zero leaves every serial port disabled, the power-on state (no serial device is modelled);
 *   - the Sega mapper's SRAM/ROM control register ($A130F1; plutiedev "Sega mapper"): bit 0 clear keeps the cartridge ROM
 *     mapped at $000000-$3FFFFF, which is the only mapping a cartridge WITHOUT supported header-declared SRAM models (a
 *     cartridge with supported SRAM owns this register instead; see the cartridge SRAM block above).
 * Only a BYTE write that keeps the idle state is admitted (S-CTRL: the value zero; $A130F1: bit 0 clear). Every other
 * value, width, direction and neighbouring address stays fail-closed.  Shared byte-for-byte by the translation-time
 * routing gate (which defers the shape) and the generated runtime (which inspects the value). */
#define SEGARECOMP_GENESIS_MAPPER_SRAM_CONTROL_REGISTER UINT32_C(0x00A130F1)

static inline int segarecomp_genesis_serial_control_register(uint32_t address) {
  return address == UINT32_C(0x00A10013) || address == UINT32_C(0x00A10019) || address == UINT32_C(0x00A1001F);
}

static inline int segarecomp_genesis_idle_control_write_admitted(uint32_t address, uint32_t width_bytes,
                                                                 uint32_t value) {
  if (width_bytes != 1U) return 0;
  if (segarecomp_genesis_serial_control_register(address)) return (value & UINT32_C(0xFF)) == 0U;
  if (address == SEGARECOMP_GENESIS_MAPPER_SRAM_CONTROL_REGISTER) return (value & UINT32_C(0x01)) == 0U;
  return 0;
}

static inline int segarecomp_genesis_idle_control_register(uint32_t address) {
  return segarecomp_genesis_serial_control_register(address) ||
         address == SEGARECOMP_GENESIS_MAPPER_SRAM_CONTROL_REGISTER;
}

/* SEG-153-T010 (ADR 0344): the Sega/SSF-style cartridge bank registers $A130F3, $A130F5, ..., $A130FF (odd bytes; Plutiedev
 * "SSF2 mapper"; Genesis Plus GX `mapper_ssf2_w`).  Register $A130F(1+2k), k = 1..7, selects which 512 KiB ROM page appears in the
 * 512 KiB window at $080000*k; page k at window k is the power-on (identity) mapping, so a BYTE write whose value is k leaves the
 * linear mapping this machine models unchanged and is accepted without state.  Any other value would remap a window to a
 * different page, which this machine does not model: a typed refusal.  $A130F1 stays the SRAM control register above. */
#define SEGARECOMP_GENESIS_MAPPER_BANK_REGISTER_FIRST UINT32_C(0x00A130F3)
#define SEGARECOMP_GENESIS_MAPPER_BANK_REGISTER_LAST UINT32_C(0x00A130FF)

static inline int segarecomp_genesis_mapper_bank_register(uint32_t address) {
  return address >= SEGARECOMP_GENESIS_MAPPER_BANK_REGISTER_FIRST && address <= SEGARECOMP_GENESIS_MAPPER_BANK_REGISTER_LAST &&
         (address & UINT32_C(1)) != 0U;
}

/* The window (page) a bank register controls: 1..7 for $A130F3..$A130FF; 0 when the address is not a bank register. */
static inline uint32_t segarecomp_genesis_mapper_bank_register_page(uint32_t address) {
  return segarecomp_genesis_mapper_bank_register(address) != 0 ? (address - UINT32_C(0x00A130F1)) / UINT32_C(2) : UINT32_C(0);
}

/* A BYTE write of the identity page number (the only mapping modelled). */
static inline int segarecomp_genesis_mapper_bank_write_identity(uint32_t address, uint32_t width_bytes, uint32_t value) {
  return width_bytes == UINT32_C(1) && segarecomp_genesis_mapper_bank_register(address) != 0 &&
         (value & UINT32_C(0xFF)) == segarecomp_genesis_mapper_bank_register_page(address);
}

/* Standard header-declared cartridge SRAM (ADR 0098).  A ROM whose header declares extra memory ("RA", type byte, $20, start,
 * end; plutiedev "ROM header reference") with a supported 8-bit byte-lane layout owns one bounded, in-memory SRAM extent
 * [start, end] (inclusive, both ends on the lane's parity) inside the $200000-$3FFFFF cartridge window.  The extent holds
 * one byte per lane address, so the dense storage index of an address is (address - start) / 2.  Whether the extent shows
 * the SRAM or the cartridge ROM beneath it is the Sega mapper's SRAM control register $A130F1 (bit 0 = map SRAM, bit 1 =
 * write protect; Genesis Plus GX `mapper_sega_w`); a ROM that ends at or below `start` has nothing underneath, so its SRAM
 * is always visible.  Only BYTE accesses on the lane's own addresses are admitted; every other access that touches the
 * extent is rejected.  Shared byte-for-byte by the translation-time routing gate and the generated runtime.  This is not a
 * mapper framework: no bank switching, lock-on or EEPROM exists here. */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_BEGIN UINT32_C(0x00200000)
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_END UINT32_C(0x00400000)
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_MAX_SPAN UINT32_C(0x00010000)    /* end - start must be below this */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_MAX_STORAGE_BYTES UINT32_C(0x8000) /* one byte per lane address of the maximum span */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_FILL UINT8_C(0xFF)               /* deterministic power-on contents (never random) */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_MAP UINT32_C(0x01)       /* $A130F1 bit 0: SRAM replaces the ROM in the extent */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_PROTECT UINT32_C(0x02)   /* $A130F1 bit 1: writes to the SRAM are ignored */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_DEFINED UINT32_C(0x03)

/* SEG-068-T006 / ADR 0136: header-declared serial EEPROM (type $E8, second byte $40, one odd byte location). The device class is
 * the Sega-board X24C01 profile: 128 x 8 bits, SDA on D0 (input and read-back), SCL on D1, 4-byte page; the location is
 * accessed with BYTE reads and writes only. The profile is a project compatibility assumption (the header does not carry the
 * wiring). */
#define SEGARECOMP_GENESIS_CARTRIDGE_KIND_SRAM UINT8_C(0)
#define SEGARECOMP_GENESIS_CARTRIDGE_KIND_EEPROM_X24C01 UINT8_C(1)
#define SEGARECOMP_GENESIS_CARTRIDGE_EEPROM_X24C01_BYTES UINT32_C(128)
#define SEGARECOMP_GENESIS_CARTRIDGE_EEPROM_X24C01_PAGE_MASK UINT32_C(0x03)
#define SEGARECOMP_GENESIS_CARTRIDGE_EEPROM_SDA_BIT UINT32_C(0x01) /* D0: SDA in and out */
#define SEGARECOMP_GENESIS_CARTRIDGE_EEPROM_SCL_BIT UINT32_C(0x02) /* D1: SCL in */

/* ADR 0268: the pass-through slot of a declared lock-on cartridge ($200000-$3FFFFF, the upper half of the cartridge window)
 * and the byte a DATA read of an EMPTY slot answers. On hardware nothing drives the data bus there (open bus, whose value
 * depends on the bus history); this project answers a fixed $FF per byte as a deterministic compatibility policy. The only
 * property a cartridge can rely on is the one the hardware guarantees: no cartridge header is visible in an empty slot. */
#define SEGARECOMP_GENESIS_LOCK_ON_SLOT_BEGIN UINT32_C(0x00200000)
#define SEGARECOMP_GENESIS_LOCK_ON_SLOT_END UINT32_C(0x00400000)
#define SEGARECOMP_GENESIS_EMPTY_SLOT_BYTE UINT32_C(0xFF)

#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE 0  /* does not touch the extent: not this device's access */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_BYTE 1     /* BYTE on a lane address of the extent */
#define SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED 2 /* touches the extent with an unsupported width or lane */

static inline int segarecomp_genesis_cartridge_sram_classify(uint32_t start, uint32_t end, uint32_t lane_odd,
                                                              uint32_t address, uint32_t width_bytes) {
  if (width_bytes == UINT32_C(0) || address > end || (uint64_t)address + width_bytes <= (uint64_t)start)
    return SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE;
  if (width_bytes != UINT32_C(1) || address < start || (address & UINT32_C(1)) != (lane_odd & UINT32_C(1)))
    return SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED;
  return SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_BYTE;
}

/* A $A130F1 write of a cartridge that owns SRAM: a BYTE whose only set bits are the two defined ones. */
static inline int segarecomp_genesis_cartridge_sram_control_write_admitted(uint32_t width_bytes, uint32_t value) {
  return width_bytes == UINT32_C(1) && (value & ~SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_DEFINED & UINT32_C(0xFF)) == 0U;
}

/* SEG-007-T171: YM2612 FM synthesis chip register window, $A04000-$A04003
 * (GTO1 v1.00 p. 10 "Z80 AREA" / plutiedev.com "ym2612": PART-I address/status
 * port $A04000, PART-I data port $A04001, PART-II address port $A04002,
 * PART-II data port $A04003). SEG-032-T007 (ADR 0074): all four ports accept
 * BYTE reads (every port returns the shared device status) and BYTE writes,
 * routed to the single YM2612 instance owned by genesis_audio; WORD and LONG
 * accesses still fail closed (genesis_ym2612_access_68k /
 * m68k_route_genesis_device_access). One source of truth shared byte-for-byte
 * by the translation-time device-routing gate and the generated runtime's own
 * fail-closed recognition predicate, exactly like the PSG port above. */
#define SEGARECOMP_GENESIS_YM2612_REGION_BEGIN UINT32_C(0x00A04000)
#define SEGARECOMP_GENESIS_YM2612_REGION_END UINT32_C(0x00A04004)
#define SEGARECOMP_GENESIS_YM2612_PART1_ADDRESS_PORT UINT32_C(0x00A04000)
#define SEGARECOMP_GENESIS_YM2612_PART1_DATA_PORT UINT32_C(0x00A04001)
#define SEGARECOMP_GENESIS_YM2612_PART2_ADDRESS_PORT UINT32_C(0x00A04002)
#define SEGARECOMP_GENESIS_YM2612_PART2_DATA_PORT UINT32_C(0x00A04003)

static inline int segarecomp_genesis_ym2612_region_contains(uint32_t address) {
  return address >= SEGARECOMP_GENESIS_YM2612_REGION_BEGIN &&
         address < SEGARECOMP_GENESIS_YM2612_REGION_END;
}

/* Route-provenance raw-instruction-bytes buffer capacity (SEG-007-T113 /
 * ADR 0008). The general-startup C4 decoder's longest accepted instruction is
 * 10 bytes: the MC68000 encoding of MOVE.L with two absolute-long operands
 * (or an immediate-long source plus an absolute-long destination) is one
 * operation word plus two source extension words plus two destination
 * extension words. No form the decoder accepts is longer -- indexed
 * (d8(An,Xn)) EAs are out of scope and always rejected. 12 rounds that true
 * maximum up to the next even byte count, giving one 16-bit word of headroom
 * while keeping the fixed provenance arrays small. This is the single source
 * of truth shared byte-for-byte by the translation-time emission constants
 * and the generated-runtime provenance ABI (GENESIS_MAX_RAW_BYTES); any
 * instruction longer than this still fails closed before any state mutation. */
#define SEGARECOMP_GENESIS_MAX_RAW_INSTRUCTION_BYTES UINT32_C(12)

#endif
