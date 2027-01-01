#ifndef SEGARECOMP_RUNTIME_GENESIS_RUNTIME_H
#define SEGARECOMP_RUNTIME_GENESIS_RUNTIME_H

/* SEG-018-T006: Windows host support. This header is the first project include of
 * every generated/runtime translation unit, so it owns the CRT feature selection
 * before any CRT header is seen: the ISO C stdio functions and the POSIX names
 * the generated bridge uses (fdopen) are used deliberately, and the runtime keeps
 * whole-machine state in automatic storage, so reserve the 8 MiB main-thread stack
 * POSIX hosts provide (the Windows default is 1 MiB). */
#if defined(_WIN32)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#ifndef _CRT_NONSTDC_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS 1
#endif
#pragma comment(linker, "/STACK:8388608")
#endif

#include <stdint.h>
#include <stdio.h>

#include "../machine/include/segarecomp/machine/genesis/address_space_contract.h"
#include "checkpoint_evidence.h"
#include "frame_extension.h"
/* SEG-021-T020: the M68K-owned interrupt/STOP state record (SegarecompM68kInterruptState). */
#include "../../../libs/cpu/m68k/include/segarecomp/cpu/m68k/exception_core.h"
/* SEG-021-T022: the CPU-owned data-dependent cycle rules (MULU/MULS/DIVU/DIVS, exception entry) generated
   retirement expressions and the scheduler call. */
#include "../../../libs/cpu/m68k/include/segarecomp/cpu/m68k/timing_core.h"

/* checkpoint_evidence.h intentionally keeps its standalone schema literals.
 * These production-side checks keep those literals aligned with the shared
 * address-space aliases used when runtime.h supplies the same declarations. */
#if defined(__cplusplus)
static_assert(GENESIS_MAX_RAW_BYTES == SEGARECOMP_GENESIS_MAX_RAW_INSTRUCTION_BYTES,
              "checkpoint evidence raw-byte capacity must match the address-space contract");
static_assert(GENESIS_Z80_RAM_BYTES == SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BYTES,
              "checkpoint evidence Z80 RAM capacity must match the address-space contract");
#else
_Static_assert(GENESIS_MAX_RAW_BYTES == SEGARECOMP_GENESIS_MAX_RAW_INSTRUCTION_BYTES,
               "checkpoint evidence raw-byte capacity must match the address-space contract");
_Static_assert(GENESIS_Z80_RAM_BYTES == SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BYTES,
               "checkpoint evidence Z80 RAM capacity must match the address-space contract");
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Small local SHA-256 implementation shared across this runtime (see
 * runtime.c's own header comment above its definition). Exposed here so
 * other Genesis runtime translation units (e.g. vdp_render.c's checkpoint C5
 * frame-digest computation) can reuse this exact implementation instead of
 * duplicating a second SHA-256. `genesis_sha256_block` and the small
 * `genesis_sha_u8/u16/u32/u64` helpers remain private to runtime.c; only the
 * init/update/final entry points a generic caller needs are exposed.
 */
typedef struct GenesisSha256 {
  uint32_t h[8];
  uint64_t length;
  uint8_t block[64];
  uint32_t used;
} GenesisSha256;

void genesis_sha256_init(GenesisSha256 *state);
void genesis_sha256_update(GenesisSha256 *state, const uint8_t *data, uint32_t count);
void genesis_sha256_final(GenesisSha256 *state, uint8_t output[32]);

#ifdef __cplusplus
} /* extern "C" */
#endif

/*
 * SEG-007-T077: one generic, generated, build-time-embedded, read-only
 * cartridge-data region a runtime-computed (non-constant-foldable)
 * effective address may be served from through genesis_route_access,
 * instead of failing closed. See
 * docs/decisions/0006-generic-cartridge-data-region-ownership.md.
 * `data` always points at a compiled `static const uint8_t[]` array the
 * generated program embeds at build time; it is never a pointer into the
 * original ROM file, and the generated program never opens or reads that
 * file at runtime.
 */
typedef struct GenesisOwnedCartridgeRegion {
  uint32_t begin;      /* inclusive */
  uint32_t end;        /* exclusive */
  const uint8_t *data; /* end - begin bytes, big-endian source order */
  uint32_t length;     /* == end - begin; redundant but checked, matching GenesisMappingClaim's own style */
} GenesisOwnedCartridgeRegion;

/*
 * Standard header-declared cartridge SRAM (ADR 0098).  `config` is generated, build-time constant data derived from the ROM
 * header; `storage` is a generated, bounded `uint8_t[storage_bytes]` array that the runtime fills with
 * SEGARECOMP_GENESIS_CARTRIDGE_SRAM_FILL at install time.  `control` mirrors the mapper's $A130F1 register (bit 0 map, bit 1
 * write protect), zero at power on.  A zero `config` (the default) means the cartridge owns no SRAM and nothing here applies.
 * No file is ever read or written: persistence is a later, separate feature that can use `storage` as-is.
 */
typedef struct GenesisCartridgeSramConfig {
  uint32_t start;         /* inclusive, on the lane's parity */
  uint32_t end;           /* inclusive, on the lane's parity */
  uint32_t storage_bytes; /* (end - start) / 2 + 1 */
  uint8_t lane_odd;       /* 1 = odd addresses, 0 = even addresses */
  uint8_t layout_supported; /* 0 = declared but unsupported (16-bit or EEPROM-like form): every access to the extent fails closed */
  uint8_t always_mapped;  /* the ROM ends at or below `start`: nothing lies beneath the SRAM, so $A130F1 bit 0 is irrelevant */
  uint8_t kind;           /* SEGARECOMP_GENESIS_CARTRIDGE_KIND_SRAM (0, default) or ..._KIND_EEPROM_X24C01 (ADR 0136) */
} GenesisCartridgeSramConfig;

/* ADR 0136: the X24C01 protocol phases (SEG-131 moved the enumeration here so a restored phase can be bounded by GENESIS_EEPROM_PHASE_LAST). */
enum {
  GENESIS_EEPROM_PHASE_IDLE = 0,       /* no command (after STOP / power on) */
  GENESIS_EEPROM_PHASE_WAIT_STOP = 1,  /* read ended by master NACK: ignore everything until STOP */
  GENESIS_EEPROM_PHASE_ADDRESS = 2,    /* receiving the word address and the R/W bit */
  GENESIS_EEPROM_PHASE_WRITE = 3,
  GENESIS_EEPROM_PHASE_READ = 4,
  GENESIS_EEPROM_PHASE_LAST = GENESIS_EEPROM_PHASE_READ
};

/*
 * ADR 0136: serial EEPROM line/state-machine state (X24C01, mode 1: 7-bit word address + R/W bit). Zero-initialized by
 * genesis_cartridge_sram_install, which then sets both lines high (bus idle). In memory only; never persisted.
 */
typedef struct GenesisSerialEepromState {
  uint8_t sda;        /* last SDA level written by the CPU (open-drain line, idle high) */
  uint8_t scl;
  uint8_t old_sda;
  uint8_t old_scl;
  uint8_t phase;      /* GENESIS_EEPROM_PHASE_* */
  uint8_t cycles;     /* 0-9 bit position inside the current byte (9 = acknowledge) */
  uint8_t read;       /* latched R/W bit: 1 = read */
  uint8_t address;    /* word address (7 bits) */
  uint8_t buffer;     /* write data being assembled */
} GenesisSerialEepromState;

/*
 * SEG-007-T091: the documented VDP write-only register count. GTO1 p. 22
 * SS4 "VDP REGISTER": "VDP has write only register #0 through #23 and read
 * only status register total 25 register." -- i.e. 24 write-only registers
 * (#0-#23) plus the one separate read-only status register
 * (`GenesisVdpState.status_register` below, already implemented by
 * SEG-007-T081; never part of this array). This is a publicly documented
 * hardware fact, not a project policy choice.
 */
#ifndef SEGARECOMP_RUNTIME_GENESIS_CHECKPOINT_EVIDENCE_H
#define GENESIS_VDP_REGISTER_COUNT 24U
#define GENESIS_VDP_VRAM_BYTES 65536U

/*
 * SEG-007-T108: the documented CRAM (Color RAM) byte size. This realises the
 * exact named placeholder the persistent device-state contract (SEG-007-T042)
 * SS1.3 reserved as `GENESIS_VDP_CRAM_BYTES`, in the same way SEG-007-T103
 * realised `GENESIS_Z80_RAM_BYTES`. Public size fact: Sega, Genesis Technical
 * Overview v1.00 (1991), p. 2 ("64 x 9-bits of CRAM (Color RAM)") and p. 12
 * ("64 9-bit wide color registers"); each color register is accessed as one
 * 16-bit CONTROL/DATA-port word (GTO1 pp. 28-33 CRAM access examples), so the
 * VDP-owned byte storage is 64 * 2 = 128 bytes. Independently corroborated by
 * plutiedev.com "Tiles and palettes" (four palettes of sixteen colors = 64
 * BGR word entries). See
 * docs/references/genesis-vdp-data-port-cpu-write-contract.md.
 */
#define GENESIS_VDP_CRAM_BYTES 128U

/*
 * SEG-007-T108: the documented VSRAM (Vertical Scroll RAM) byte size, realising
 * the SEG-007-T042 SS1.3 named placeholder `GENESIS_VDP_VSRAM_BYTES`. Public
 * size fact: Sega, Genesis Technical Overview v1.00 (1991), p. 12 ("40 10bit
 * words inside the VDP chip"); each word is accessed as one 16-bit
 * CONTROL/DATA-port word, so the VDP-owned byte storage is 40 * 2 = 80 bytes.
 * Independently corroborated by copetti.org "Mega Drive / Genesis Architecture"
 * ("80 B VSRAM"). See
 * docs/references/genesis-vdp-data-port-cpu-write-contract.md.
 */
#define GENESIS_VDP_VSRAM_BYTES 80U

/*
 * SEG-007-T103: the documented 68000-visible Z80 program-RAM size. This
 * realises the exact named placeholder the persistent device-state contract
 * (SEG-007-T042) SS1.2 reserved as `GENESIS_Z80_RAM_BYTES`. Public size fact:
 * Sega, Genesis Technical Overview v1.00 (1991), 68K memory map p. 7 / overview
 * p. 2 ("8 KByte" sound RAM at $A00000); independently reported by Charles
 * MacDonald, Sega Genesis hardware notes v0.8, SS2 ("8k static RAM"). See
 * docs/architecture/genesis-z80-ram-window-compatibility-policy.md.
 */
/* SEG-007-T115: the byte count is now the single shared constant from the
 * translation-time/runtime address-space contract, byte-identical to the
 * former literal 8192; the translation-time device-routing gate and this
 * runtime therefore recognise the same window. */
#define GENESIS_Z80_RAM_BYTES SEGARECOMP_GENESIS_Z80_RAM_WINDOW_BYTES

typedef enum GenesisVdpDmaPhase {
  GENESIS_VDP_DMA_IDLE = 0,
  GENESIS_VDP_DMA_BUSY = 1,
} GenesisVdpDmaPhase;

/* The active DMA source family is explicit: a VRAM fill has no MC68000
   source address and its programmed count is measured in destination bytes.
   SEG-007-T169: despite its name (unchanged to avoid an unrelated rename
   across every existing call site), GENESIS_VDP_DMA_MEMORY_TO_VRAM now
   covers every documented memory-to-target write DMA this runtime arms
   (VRAM, CRAM, or VSRAM) -- the actual destination is `write_target_code`
   below, not implied by this enumerator name. Only GENESIS_VDP_DMA_VRAM_FILL
   remains VRAM-only, per its own bounded fill-engine scope. */
typedef enum GenesisVdpDmaKind {
  GENESIS_VDP_DMA_MEMORY_TO_VRAM = 0,
  GENESIS_VDP_DMA_VRAM_FILL = 1,
} GenesisVdpDmaKind;

typedef struct GenesisVdpDmaState {
  GenesisVdpDmaPhase phase;
  GenesisVdpDmaKind kind;
  /* MC68000 byte address reconstructed from VDP registers #21--#23 for
     the selected memory-to-VRAM DMA mode. */
  uint32_t source_address;
  /* Remaining 16-bit words. A programmed zero length is represented as
     65536, so this deliberately has more than 16 bits. */
  uint32_t remaining_length;
  /* Remaining destination bytes for the selected VRAM-fill mode. This is
     deliberately distinct from remaining_length, whose unit is source words
     in the memory-to-VRAM mode. */
  uint32_t fill_byte_count;
  /* Incremented once for each successful, access-caused word transfer. */
  uint32_t transfer_access_count;
  /* SEG-007-T169: the masked (CD5 removed) CD5-CD0 write-target code armed
     for a GENESIS_VDP_DMA_MEMORY_TO_VRAM transfer (0x01 VRAM, 0x03 CRAM, or
     0x05 VSRAM -- see genesis_vdp_write_target_buffer in runtime.c); the DMA
     progression engine consumes this to select its destination buffer.
     Meaningful only while phase == GENESIS_VDP_DMA_BUSY and
     kind == GENESIS_VDP_DMA_MEMORY_TO_VRAM. Zero-initialized (SS8); the
     VRAM-fill kind never reads this field (its own destination is always
     vram, hardcoded in genesis_vdp_data_port_fill_write). */
  uint8_t write_target_code;
} GenesisVdpDmaState;

/*
 * SEG-007-T081/SEG-007-T091: the persistent VDP register-file/control-port/
 * status model reserved by docs/architecture/genesis-persistent-device-
 * state-and-checkpoint-evidence-contract.md (SEG-007-T042) SS1.3.
 * SEG-007-T081 populated only `status_register`, the one field its own
 * bounded VDP control-port WORD-read selector needed. SEG-007-T091 adds
 * `registers[]`, `control_port_awaiting_second_word`,
 * `control_port_first_word`, `addressed_pointer`, and `auto_increment_value`
 * for its own bounded control-port command-word WRITE selectors (see the VDP
 * addendum to
 * docs/architecture/genesis-controller-io-startup-read-compatibility-policy.md).
    * SEG-007-T084 adds the bounded memory-to-VRAM engine; SEG-007-T098 adds
    * its distinct armed VRAM-fill DATA-port WORD source. CRAM/VSRAM and every
    * other CPU DATA-port access remain out of scope.
 */
typedef struct GenesisVdpState {
  uint16_t registers[GENESIS_VDP_REGISTER_COUNT]; /* Zero-initialized (SS8).
                                Written only by the SEG-007-T091 register-set
                                command-word WRITE selector below (RS4-RS0
                                register number, D7-D0 data byte, GTO1 p. 20
                                "WRITE1: REGISTER SET"). Never read by any
                                currently-implemented selector. */
  uint8_t control_port_awaiting_second_word; /* 1 iff a first control-port
                                word has been received and this state is
                                awaiting the second word of the documented
                                two-word address-set command (GTO1 p. 20
                                "WRITE2: ADDRESS SET"); 0 otherwise.
                                Zero-initialized (SS8). */
  uint16_t control_port_first_word; /* The verbatim first word of a pending
                                two-word address-set command, meaningful only
                                while control_port_awaiting_second_word == 1.
                                The first word's low half (A13-A0, CD1-CD0) is
                                additionally applied to addressed_pointer /
                                data_port_transfer_code immediately when it is
                                written (Mode-5 VDP two-halves command model);
                                a DATA-port access cancels a still-pending
                                sequence (shared write-pending flip-flop) and
                                clears this back to 0. Zero-initialized (SS8). */
  uint32_t addressed_pointer; /* The current 16-bit VRAM/CRAM/VSRAM address
                                (0x0000-0xFFFF) the completed non-DMA
                                two-word address-set command most recently
                                set (GTO1 p. 20/p. 27-33), stored widened to
                                uint32_t per T042 SS1.3's own field type. The
                                first control word already merges its A13-A0
                                bits here before the second word arrives
                                (Mode-5 two-halves command model); the bounded
                                CPU DATA-port WRITE path consumes and
                                auto-increments it. Zero-initialized (SS8). */
  uint16_t auto_increment_value; /* Mirrors the current value of REGISTER
                                #15 (INC7-INC0), the documented VRAM/CRAM/
                                VSRAM address auto-increment value (GTO1
                                p. 28 "VRAM address is increased by the value
                                of REGISTER #15"; p. 37 "REG. #15" diagram).
                                Set only as a named post-access side effect
                                of a register-set command-word WRITE to
                                register #15 -- see genesis_vdp_access below.
                                 Zero-initialized (SS8); consumed only by the
                                 bounded armed VRAM-fill DATA-port WORD write. */
  uint16_t status_register; /* Zero-initialized (SS8); never mutated by any
                                 currently-implemented write/DMA/interrupt
                                 path -- see genesis_vdp_access below. */
  uint8_t data_port_transfer_code; /* SEG-007-T108: the CD5-CD0 transfer code
                                (GTO1 p. 20/p. 27 access-mode table) recorded
                                by the most recently accepted non-DMA two-word
                                address-set command. Meaningful only while
                                data_port_transfer_code_valid == 1. Consumed
                                only by the bounded CPU DATA-port ($C00000)
                                WRITE path in genesis_vdp_access below (the one
                                reached shape: CRAM WRITE, code 0x03).
                                Zero-initialized (SS8). */
  uint8_t data_port_transfer_code_valid; /* SEG-007-T108: 1 iff a non-DMA
                                two-word address-set command has selected a
                                data_port_transfer_code since reset; 0
                                otherwise. Zero-initialized (SS8) -- so a CPU
                                DATA-port write with no code selected fails
                                closed. */
  uint8_t vram[GENESIS_VDP_VRAM_BYTES]; /* VDP-owned byte storage for the
                                 selected DMA target only. CPU DATA-port
                                 access remains SEG-007-T083's scope. */
  uint8_t cram[GENESIS_VDP_CRAM_BYTES]; /* SEG-007-T108: VDP-owned CRAM byte
                                 storage, big-endian halfword order. Written
                                 only by the bounded CPU DATA-port CRAM WRITE
                                 path in genesis_vdp_access below; the current
                                 VDP address wraps modulo GENESIS_VDP_CRAM_BYTES
                                 within it (a labeled project compatibility
                                 policy -- see the reference contract). CRAM
                                 DATA-port reads and CRAM DMA remain out of
                                 scope. Zero-initialized (SS8). */
  uint8_t vsram[GENESIS_VDP_VSRAM_BYTES]; /* SEG-007-T108: VDP-owned VSRAM byte
                                 storage, big-endian halfword order. Written
                                 only by the bounded CPU DATA-port VSRAM WRITE
                                 path in genesis_vdp_access below; the current
                                 VDP address wraps modulo GENESIS_VDP_VSRAM_BYTES
                                 within it (a labeled project compatibility
                                 policy). VSRAM DATA-port reads and VSRAM DMA
                                 remain out of scope. Zero-initialized (SS8). */
  GenesisVdpDmaState dma;
  uint16_t hv_latch;      /* ADR 0416: the HV counter held while register #0 bit 1 is set; meaningful only while hv_latch_valid == 1. */
  uint8_t hv_latch_valid;
} GenesisVdpState;

/*
 * SEG-007-T102/SEG-007-T103: the persistent 68k-side Z80 bus-arbitration latch
 * reserved by T042 contract SS1.1/SS1.2 as `GenesisDeviceState.z80_bus`.
 * SEG-007-T102 added the three arbitration-latch booleans the canonical Sonic
 * startup route exercises through the $A11100/$A11200 bus-arbitration control
 * registers -- see
 * docs/architecture/genesis-z80-bus-arbitration-compatibility-policy.md.
 * SEG-007-T103 adds the `z80_ram[GENESIS_Z80_RAM_BYTES]` field T042 SS1.2
 * reserved and T102 deliberately deferred: it is the flat 68000-visible Z80
 * program-RAM window ($A00000) backing storage, zero-initialised per T042 SS8.
 * See docs/architecture/genesis-z80-ram-window-compatibility-policy.md.
 *
 * DELIBERATE DEVIATION from T042 SS1.2's field list: the `busreq_status_read_count`
 * device-step counter is still NOT added -- it is unused because the
 * bus-arbitration compatibility policy grants the bus immediately (there is no
 * "after N reads" progression to count). Per this project's "add abstractions
 * only when a current target exercises them" rule (the project charter, Scope
 * Discipline), a later task adds it when it first needs it, following T042
 * SS1.1's extension discipline.
 */
typedef struct GenesisZ80BusState {
  uint8_t bus_requested;  /* 1 iff the 68000 has asserted BUSREQ ($A11100
                             D8 for a WORD access / D0 for a BYTE access = 1,
                             "BUSREQ REQUEST", GTO1 v1.00 p. 76) and not yet
                             cancelled it; 0 otherwise. Zero-initialized (T042
                             SS8): at power-on the 68000 already has the Z80
                             bus (GTO1 p. 76), so "not requested" is the
                             correct zero default. */
  uint8_t bus_granted;    /* 1 iff the Z80 bus is currently granted to the 68000: BUSREQ is asserted AND /RESET is released
                             (contract section 4; the grant is acknowledged only once the Z80 has run to the request time,
                             which the machine hooks guarantee before the latch changes). Replaces the SEG-007-T102
                             immediate-grant compatibility policy. */
  uint8_t reset_released; /* SEG-032-T005 (contract section 4): 1 iff the Z80 /RESET line is released ($A11200 D8/D0 = 1,
                             "RESET CANCEL", GTO1 p. 76); 0 while it is asserted. Zero-initialized == the power-on state: the
                             Z80 is held in /RESET until the 68000 releases it (GPGX zstate = 0, ares resLine = 0). */
  uint16_t bank;          /* SEG-032-T004: the 9-bit Z80 bank register (A23-A15 of the banked 68K view); a 68K or Z80 write
                             shifts bit 0 in at bit 8 (contract section 2); power-on 0. Zero-initialized. */
  uint8_t z80_ram[GENESIS_Z80_RAM_BYTES]; /* SEG-007-T103: the flat
                             68000-visible Z80 program-RAM window backing
                             storage (window base $A00000, GENESIS_Z80_RAM_BYTES
                             bytes). Zero-initialized per T042 SS8. Read/written
                             only by genesis_z80_ram_window_access as a flat
                             byte array -- no Z80 core, decode, or instruction
                             fetch. See
                             docs/architecture/genesis-z80-ram-window-compatibility-policy.md. */
} GenesisZ80BusState;

/*
 * SEG-032-T006 (ADR 0072): the SEG-007-T109 command-latch model below is retired. The PSG is the shared Sega device
 * (libs/device/sega/psg) attached through the audio hooks; the only PSG record left in the evidence-bearing device state is the
 * log of the 68000's port traffic (count and running digest), which is what first-divergence diagnosis can observe: the chip is
 * write-only from the 68000. The historical text follows for reference.
 *
 * SEG-007-T109: minimal persistent PSG (SN76489) command-latch state. This is
 * a new genuinely-stateful subsystem (sound generation) added to
 * `GenesisDeviceState` per T042 SS1.1's extension discipline -- it does NOT
 * force PSG state into the VDP struct even though the PSG port is co-located in
 * the recognised VDP address window ($C00000..$C0001F).
 *
 * This models ONLY the CPU-visible register-latch bookkeeping of the SN76489
 * write protocol. It is an explicitly labelled, replaceable PROJECT
 * COMPATIBILITY POLICY (see
 * docs/architecture/genesis-psg-sn76489-port-write-compatibility-policy.md),
 * NOT verified hardware behaviour. There is NO audio synthesis, NO
 * tone/noise oscillator, NO attenuation-ramp or frequency-divider emulation,
 * NO PSG ready/busy line, and NO Z80 view of the chip.
 *
 * Command-byte format (SN76489), triangulated across SMS Power
 * "Development/SN76489", plutiedev.com "psg", and Charles MacDonald's Sega
 * Genesis hardware notes:
 *   - LATCH byte  %1cctdddd : cc = channel 0..3, t = 1 volume / 0 tone-noise,
 *                             dddd = 4-bit data (low 4 bits of a tone period,
 *                             a 4-bit attenuation, or a 3-bit noise control).
 *   - DATA byte   %0-DDDDDD : DDDDDD updates the last-latched register -- upper
 *                             6 bits of a 10-bit tone period, or the low bits
 *                             of an attenuation / noise control.
 *   - Noise register (channel 3, t = 0): bit 2 = feedback mode
 *                             (0 periodic / 1 white), bits 1-0 = shift rate.
 * Zero-initialised per T042 SS8.
 */
typedef struct GenesisPsgState {
  uint32_t write_count;   /* SEG-032-T006: bytes the 68000 has written to the PSG port ($C00011 and its odd mirrors) */
  uint32_t write_digest;  /* FNV-1a (32-bit) over those bytes in order (basis 0 until the first write, then 2166136261) */
} GenesisPsgState;

/* Persistent interrupt/checkpoint timing state.  It is mutated only through
 * the routed VDP status-read policy or the dispatcher checkpoint hook. */
typedef struct GenesisInterruptState {
  uint8_t vblank_pending;
  uint32_t vblank_status_read_count;
  uint32_t vblank_transition_count;
  uint8_t checkpoint_entered;
  uint32_t vblank_transition_count_at_checkpoint_entry;
} GenesisInterruptState;

/*
 * SEG-007-T081/SEG-007-T102/SEG-007-T109: T042 SS1.1's `GenesisDeviceState`
 * composition. `z80_bus` (SEG-007-T102), `vdp` (SEG-007-T081+) and `psg`
 * (SEG-007-T109), controller I/O (SEG-007-T121), and interrupt/checkpoint
 * state (SEG-007-T131) are populated.  The latter remains storage-only here;
 * its routed VDP observation and dispatcher hook are owned by runtime.c.
 */
/*
 * SEG-007-T121: minimal persistent controller-I/O GPIO-register latch state.
 * This models ONLY the CPU-visible data/direction register latches of the
 * three general-purpose I/O ports (DATA1..DATA3 $A10003/5/7, CTRL1..CTRL3
 * $A10009/B/D -- GTO1 p. 72-75). It is an explicitly labelled, replaceable
 * PROJECT COMPATIBILITY POLICY (see the SEG-007-T121 section of
 * docs/architecture/genesis-controller-io-startup-read-compatibility-policy.md),
 * NOT verified Genesis hardware behaviour. The pads themselves are the host's
 * masks (GenesisRuntime::pad1/pad2) and, for a six-button pad, the count below
 * (ADR 0426); there is NO serial-shift register and NO TH interrupt. A write is a deterministic latched store;
 * no currently-implemented read selector consumes these fields (the read
 * selectors keep returning their own SEG-007-T020/T038/T079/T111 policy
 * constants), exactly like the VDP `registers[]` write-only precedent.
 * Zero-initialised per T042 SS8: at power-on both the data and direction
 * latches read as 0 (all pins input, no value driven).
 */
typedef struct GenesisControllerIoState {
  uint8_t data[3]; /* DATA1..DATA3 output-data latch (full 8 bits stored; the
                      CTRL direction bits govern which pins are physically
                      driven, which this project does not model). */
  uint8_t ctrl[3]; /* CTRL1..CTRL3 latch: bit 7 = TH-INT enable (interrupts
                      are not modelled), bits 6-0 = per-pin direction
                      (1 = output). CTRL3 ($A1000D) is also the T111/T038 read
                      selector address; a read there still returns the unchanged
                      read-selector constant, never this latch. */
  /* ADR 0426: the six-button pad's own sequence counter, one per controller port: how often TH fell from 1 to 0 (saturating at 4) and the master tick of the last
     fall. The count is void once GENESIS_SIX_BUTTON_TIMEOUT_TICKS have passed since then. Both stay 0 on a port with a three-button pad. */
  uint8_t th_falls[2];
  uint64_t th_fall_tick[2];
} GenesisControllerIoState;

typedef struct GenesisDeviceState {
  GenesisZ80BusState z80_bus;
  GenesisVdpState vdp;
  GenesisPsgState psg;
  GenesisControllerIoState controller_io;
  GenesisInterruptState interrupt;
} GenesisDeviceState;
#endif

/*
 * SEG-007-T252 / ADR-0040: the former SEG-007-T107 `GenesisLoopProgressNote`,
 * SEG-007-T211/ADR-0035 `GenesisLoopCompletionNote`, SEG-007-T155/ADR-0017
 * `GenesisDataProgressNote` types (and the `GenesisRuntime` fields that held
 * them), and the `GENESIS_WATCHDOG_MAX_PROGRESS_CREDIT` ceiling, have all been
 * removed along with the generated-runtime progress watchdog itself. See
 * docs/decisions/0040-runner-owned-dispatch-allowance-replaces-generated-
 * runtime-progress-watchdog.md.
 */

/* NTSC master-clock timing.  This is integer guest time, never host time. */
#define GENESIS_NTSC_MASTER_TICKS_PER_SECOND UINT64_C(53693175)
#define GENESIS_M68K_CYCLE_MASTER_TICKS UINT32_C(7)
#define GENESIS_M68K_FAST_TICKS_MIN UINT32_C(3)
#define GENESIS_NTSC_MASTER_TICKS_PER_LINE UINT32_C(3420)
#define GENESIS_NTSC_LINES_PER_FRAME UINT32_C(262)
#define GENESIS_NTSC_VBLANK_ONSET_LINE UINT32_C(224)
#define GENESIS_NTSC_MASTER_TICKS_PER_FRAME \
  ((uint64_t)GENESIS_NTSC_MASTER_TICKS_PER_LINE * (uint64_t)GENESIS_NTSC_LINES_PER_FRAME)
#define GENESIS_NTSC_VBLANK_ONSET_TICK \
  ((uint64_t)GENESIS_NTSC_MASTER_TICKS_PER_LINE * (uint64_t)GENESIS_NTSC_VBLANK_ONSET_LINE)

/*
 * SEG-007-T047 / ADR-0020 §2: production-runtime-only VBlank scheduler state.
 * Declared as a `GenesisRuntime`-level sibling of `devices` (see below). It
 * is NEVER a `GenesisDeviceState`/`GenesisInterruptState` member and is never
 * evidence-bearing (ADR-0020 §10): keeping it out of `GenesisDeviceState`
 * keeps the checkpoint-evidence bundle schema unchanged.
 */
/*
 * SEG-154-T009 (ADR 0371): the video schedule of a host machine that is not the Genesis product's own NTSC one (a Sega CD program). Configuration, never
 * evidence-bearing and never serialized here: the host machine sets it and keeps the changing part (`display_lines`) in its own state. All zero - every Genesis program -
 * is exactly the schedule of the GENESIS_NTSC_* constants above, with its frame at tick 0. An NTSC Sega CD program keeps those constants and sets only `onset_phase`,
 * because its machine takes the vertical blank at another point of the frame.
 */
typedef struct GenesisVideoTiming {
  uint32_t lines_per_frame; /* 0 = the NTSC schedule; 313 = 50 Hz: status bit 0, the PAL V counter and the 240-line display */
  uint32_t display_lines;   /* active lines of the frame in progress (224 or 240), chosen at its vertical-blank onset */
  uint64_t onset_phase;     /* the tick of every vertical-blank onset modulo the frame length */
} GenesisVideoTiming;

/* A host on the NTSC schedule whose vertical blank does not begin on line 224 of its master clock (the NTSC Sega CD: its frame's origin is the blank onset the console's reset leaves) sets `onset_phase`;
 * the guest time every NTSC schedule function reads is then shifted so that the onset falls on line 224. Zero - every Genesis program - shifts nothing. */
static inline uint64_t genesis_video_ntsc_shift(const GenesisVideoTiming *video) {
  return video->lines_per_frame != 0U || video->onset_phase == 0U
             ? 0U
             : (GENESIS_NTSC_VBLANK_ONSET_TICK + GENESIS_NTSC_MASTER_TICKS_PER_FRAME - video->onset_phase % GENESIS_NTSC_MASTER_TICKS_PER_FRAME) % GENESIS_NTSC_MASTER_TICKS_PER_FRAME;
}

typedef struct GenesisInterruptScheduler {
  uint64_t master_ticks; /* checked, monotonically increasing guest time */
} GenesisInterruptScheduler;

/*
 * SEG-055: runtime-private raster scheduler state (never evidence-bearing, like `scheduler`): the guest-time scanline
 * the schedule has reached, the VDP H-interrupt counter/latch, and the per-line capture of the mutable VDP state for
 * the live-frame observer. Lines are 3420 master ticks (GENESIS_NTSC_MASTER_TICKS_PER_LINE); line L of a frame begins
 * at tick frame_start + L * 3420 and the active display is lines 0-223. The H-interrupt counter follows the documented
 * behavior (reload from register #10 at the last line of the frame; during the active display each line either
 * decrements it or, when it is zero, reloads it and latches the H-interrupt; the transition into line 224 latches it
 * once more when the counter is zero) -- see docs/architecture/genesis-raster-and-display-modes.md.
 */
typedef struct GenesisRasterScheduler {
  uint8_t initialized;
  uint64_t last_line;     /* the last absolute scanline whose start the schedule has processed */
  uint64_t next_line_tick;/* master tick at which the next scanline begins (skips the per-retirement division) */
  uint8_t hint_counter;   /* the VDP H-interrupt line counter */
  uint8_t hint_pending;   /* a latched H-interrupt request, cleared when the level-4 interrupt is taken */
  /* Policy for an H-interrupt that fires while enabled but has no build-resolved handler: 0 (default) counts it as
     undelivered and continues -- exactly what every earlier build did with the interrupt, but now observable; 1 (strict)
     stops fail-closed with hint_handler_not_installed. Fixed before the first step like the region. */
  uint8_t hint_strict;
  uint64_t hint_undelivered;  /* enabled H-interrupts that could not be delivered (no handler) */
} GenesisRasterScheduler;

/* One bit per aligned work-RAM word records whether the six-byte exception
 * frame beginning there was constructed for IRQ6.  The basic MC68000 frame
 * itself carries only SR and PC, so this runtime-private provenance is needed
 * to keep the synthetic IRQ6 post-RTE grace out of synchronous exceptions.
 * Bit addressing retains origins independently for nested frames. */
#define GENESIS_EXCEPTION_FRAME_ORIGIN_BYTES (UINT32_C(65536) / UINT32_C(16))

/* SEG-007-T050: the one seam this translation unit uses to reach T049's
 * VDP composition owner (platforms/genesis/runtime/vdp_render.c,
 * genesis_vdp_produce_frame) WITHOUT this file (runtime.c) or this header
 * gaining a hard compile/link-time dependency on vdp_render.{h,c}. Mirrors
 * the existing GenesisDispatchFunction pattern above: a plain function
 * pointer typedef, no vdp_render.h include, no vdp_render.c symbol
 * referenced by name from within runtime.c's own object code. This keeps
 * every one of this project's many other direct `cc ... runtime.c ...`
 * test/tool invocations (CPU-semantics/generated-C harnesses that never
 * touch rendering) linkable exactly as before -- passing NULL for this
 * parameter (see genesis_extract_checkpoint_evidence below) skips frame
 * production entirely, with zero link-time cost. A caller that does want a
 * real frame passes `genesis_vdp_produce_frame` itself (its signature is
 * already identical) after `#include "vdp_render.h"` at its own call site. */
typedef int (*GenesisFrameProducerFunction)(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                            const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                                            const uint8_t cram[GENESIS_VDP_CRAM_BYTES],
                                            const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                            GenesisFrameArtifact *frame_out);

/* SEG-007-T255: optional, non-semantic, host-owned live-frame observer.
 * `producer` has the GenesisFrameProducerFunction shape (normally
 * genesis_vdp_produce_frame). `latest` is one caller-owned artifact that always
 * holds the newest completed frame; `sequence` counts publications (starts at
 * the caller's value, normally 0) and only advances on a successful publish.
 * Rule for multiple boundaries crossed by one retirement: the retirement
 * renders the (single) current VDP state once and publishes one frame (latest
 * frame wins; the sequence advances by exactly one). Absent (NULL) observer ==
 * exactly the unobserved headless behavior. Never serialized into
 * checkpoint/guest state; never read by guest semantics. */
/* SEG-055: the scanline-aware producer. When a host attaches a `GenesisRasterCapture` (GenesisRuntime::live_raster) the
 * runtime also captures, for every active field line, the register file / CRAM / VSRAM present when that line began, and at
 * the frame boundary renders from that per-scanline state plus the VRAM (normally genesis_vdp_produce_frame_raster) instead
 * of calling the observer's single-snapshot `producer`. Like the legacy producer it is a plain function pointer so
 * runtime.c gains no link-time dependency on vdp_render.c. */
typedef int (*GenesisRasterFrameProducerFunction)(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                                  const GenesisRasterFrameState *raster,
                                                  GenesisFrameArtifact *frame_out);

/* Host-owned capture buffer (~57 KiB; the host allocates it, the runtime only fills it). `captured[L]` records that line
 * L's start was observed during the current frame; unobserved lines (the first frame, an observer attached mid-frame)
 * inherit the previous line's state at publication. Non-semantic: detaching it (live_raster = NULL) leaves guest state
 * byte-identical to an unobserved run. `render_rejections` counts virtual frame boundaries whose render failed closed. */
typedef struct GenesisRasterCapture {
  GenesisRasterFrameProducerFunction producer;
  GenesisRasterFrameState frame;
  uint8_t captured[GENESIS_RASTER_MAX_LINES];
  uint64_t render_rejections;
  uint64_t vram_journal_overflows; /* frames whose VRAM journal overflowed and fell back to the frame-end image */
  /* SEG-118: optional presentation-only extended-surface target (frame_extension.h). NULL = absent = exactly today's behaviour. Never serialized. */
  GenesisFrameExtension *extension;
} GenesisRasterCapture;

typedef struct GenesisLiveFrameObserver {
  GenesisFrameProducerFunction producer;
  GenesisFrameArtifact *latest;
  uint64_t sequence;
} GenesisLiveFrameObserver;

/*
 * SEG-032-T002/T005 (ADR 0073, contract section 5): the generic Z80 image-epoch tracker, embedded in the runtime (`z80_epoch`).
 * An epoch is the transition to a Z80-runnable state after a reset/upload epoch: /RESET released and BUSREQ not asserted
 * while the Z80 is pristine (reset since its last instruction). The observer sees only generic hardware events -- the
 * 68000 writes to $A11100/$A11200 and to Z80 RAM -- never an address, a title or a cartridge byte, and it never changes
 * guest state. Absent (NULL) == the unobserved behavior. Power-on state per the contract: /RESET asserted, BUSREQ clear,
 * pristine, nothing written.
 *
 * `on_epoch` receives the 8 KiB RAM snapshot at the transition and the bitmap (bit i of byte i/8) of the RAM bytes the
 * 68000 wrote during the *hold window*: since power-on or the previous runnable transition (an epoch or a plain resume),
 * i.e. while the Z80 was not executing (activation signature S1*, ADR 0073). 68K writes made in earlier holds, before
 * the Z80 last ran, and every Z80-written byte are not in it.
 */
typedef struct GenesisZ80EpochEvent {
  uint32_t ordinal;               /* 1-based epoch ordinal in activation order */
  uint64_t master_ticks;          /* guest time of the transition */
  const uint8_t *ram;             /* GENESIS_Z80_RAM_BYTES */
  const uint8_t *written_bitmap;  /* GENESIS_Z80_RAM_BYTES / 8 bytes */
} GenesisZ80EpochEvent;

typedef struct GenesisZ80EpochObserver {
  void (*on_epoch)(void *context, const GenesisZ80EpochEvent *event);  /* optional probe seam (NULL = absent) */
  void *context;
  uint32_t epoch_count;                       /* epochs reported so far */
  uint8_t executed;                           /* the Z80 has begun executing since its last /RESET release (zero-init: pristine) */
  /* SEG-115 (ADR 0259): 1 = the hold window is cleared at an image epoch only, so 68000 writes made across several bus holds (and plain
   * resumes) since the previous epoch are all part of the next epoch's window (an upload made while the Z80 is still being resumed).
   * 0 (zero-init) = the Genesis rule: the window ends at every runnable transition. */
  uint8_t accumulate_until_epoch;
  /* Optional validation seam (NULL = absent; never part of any serialization): each byte the 68000 stores into the sound RAM window, with the stored value and the guest time. It lets a
   * reference check observe the commands a game really wrote, independently of the sound driver that reads them (docs/testing/genesis-native-gems-validation.md). */
  void (*on_ram_write)(void *context, uint32_t offset, uint8_t value, uint64_t master_ticks);
  void *ram_write_context;
  uint8_t written[GENESIS_Z80_RAM_BYTES / 8U];
} GenesisZ80EpochObserver;

/* Fixed pure-C11 persistent state ABI for generated Genesis startup blocks. */
/* SEG-020-T003 / ADR-0042 section 4: ONE fixed-capacity, allocation-free,
   overwrite-oldest, Genesis-local typed history. Event categories are exactly:
   DISPATCH (the pre-existing PC-about-to-dispatch record, always kept),
   and -- only when `detail_enabled` (set solely by generated code emitted with
   the generation-time `--provenance-diagnostics` option) -- RETIRED
   instruction, taken control TRANSFER and device-visible ACCESS. Events carry
   `boundary`, the ordinal of the instruction boundary at which they were
   observed (device accesses/transfer/retire of one instruction share it; an
   exception entry observed inside retirement carries the following ordinal).
   No values or payloads are ever recorded. */
#define GENESIS_EXECUTION_HISTORY_CAPACITY 256
#define GENESIS_RECENT_PC_HISTORY_CAPACITY 64
typedef enum GenesisHistoryEventKind {
  GENESIS_HISTORY_DISPATCH = 1,
  GENESIS_HISTORY_RETIRED = 2,
  GENESIS_HISTORY_TRANSFER = 3,
  GENESIS_HISTORY_ACCESS = 4
} GenesisHistoryEventKind;
typedef enum GenesisHistoryTransferKind {
  GENESIS_HISTORY_TRANSFER_NONE = 0,
  GENESIS_HISTORY_TRANSFER_DIRECT = 1,
  GENESIS_HISTORY_TRANSFER_COMPUTED = 2,
  GENESIS_HISTORY_TRANSFER_CALL = 3,
  GENESIS_HISTORY_TRANSFER_RETURN = 4,
  GENESIS_HISTORY_TRANSFER_EXCEPTION_ENTRY = 5
} GenesisHistoryTransferKind;
typedef enum GenesisHistoryRegion {
  GENESIS_HISTORY_REGION_CONTROLLER_IO = 1,
  GENESIS_HISTORY_REGION_PSG = 2,
  GENESIS_HISTORY_REGION_YM2612 = 3,
  GENESIS_HISTORY_REGION_VDP = 4,
  GENESIS_HISTORY_REGION_Z80_BUS = 5,
  GENESIS_HISTORY_REGION_Z80_RAM_WINDOW = 6
} GenesisHistoryRegion;
typedef struct GenesisExecutionHistoryEvent {
  uint64_t boundary;
  uint32_t pc;      /* DISPATCH/RETIRED: guest PC. Others: 0. */
  uint32_t next_pc; /* RETIRED: selected successor. TRANSFER: selected target. Others: 0. */
  uint8_t kind;     /* GenesisHistoryEventKind */
  uint8_t detail;   /* TRANSFER: GenesisHistoryTransferKind; ACCESS: GenesisHistoryRegion */
  uint8_t width;    /* ACCESS: 1/2/4 */
  uint8_t direction; /* ACCESS: GenesisAccessDirection value (0 read, 1 write) */
  uint8_t bus;      /* ACCESS: existing GenesisBusKind */
} GenesisExecutionHistoryEvent;
typedef struct GenesisExecutionHistory {
  GenesisExecutionHistoryEvent events[GENESIS_EXECUTION_HISTORY_CAPACITY];
  uint64_t total_recorded;  /* events ever appended (overflow included) */
  uint64_t retired_count;   /* current instruction-boundary ordinal */
  uint8_t detail_enabled;   /* 0 in every diagnostics-off binary */
} GenesisExecutionHistory;

/* SEG-020-T004: opt-in M68k state checkpoint. Genesis-local (no CPU-neutral
   representation). M68k-owned state = D0-D7, A0-A7, USP, SR (incl. flags), PC;
   RAM, bus and Genesis device state are NOT included. Per retired instruction
   boundary the digest also covers the instruction's externally visible
   architectural effects: every successful memory write (address/width/value)
   and every exception/trap entry (vector number, handler entry). Cycle/timing
   state is not part of the digest. When more than
   GENESIS_M68K_CHECKPOINT_EFFECT_CAPACITY effects occur in one boundary they
   cannot all be observed and the boundary is `unsupported for comparison`
   (never equal). Disabled (`enabled == 0`, the value in every diagnostics-off
   binary) it is never read or written. Digest = FNV-1a 64 over a fixed
   little-endian field serialization. */
#define GENESIS_M68K_CHECKPOINT_EFFECT_CAPACITY 8
/* SEG-021-T018: the MC68000 vector numbers the Genesis binding delivers
   (ADR 0043 §3). */
#define GENESIS_M68K_VECTOR_ZERO_DIVIDE UINT32_C(5)
#define GENESIS_M68K_VECTOR_PRIVILEGE_VIOLATION UINT32_C(8)
/* SEG-021-T019 / ADR 0043 §3: the software-exception vectors (4 illegal
   instruction, 6 CHK, 7 TRAPV, 10 line 1010, 11 line 1111, 32-47 TRAP #0-#15)
   index `software_exception_handler_entry` directly; the table covers vector
   numbers 0 .. GENESIS_M68K_SOFTWARE_EXCEPTION_VECTOR_LIMIT - 1. */
#define GENESIS_M68K_SOFTWARE_EXCEPTION_VECTOR_LIMIT 48U
#define GENESIS_M68K_VECTOR_LEVEL6_AUTOVECTOR UINT32_C(30)
/* SEG-055: the H-interrupt (VDP register #0 bit 4) is the level-4 autovector, vector 28. Its build-time-resolved handler
   entry lives in the software_exception_handler_* tables below (index 28), resolved by the same static discovery. */
#define GENESIS_M68K_VECTOR_LEVEL4_AUTOVECTOR UINT32_C(28)
typedef enum GenesisM68kEffectKind {
  GENESIS_M68K_EFFECT_WRITE = 1,
  GENESIS_M68K_EFFECT_TRAP = 2
} GenesisM68kEffectKind;
typedef struct GenesisM68kEffect {
  uint8_t kind;    /* GenesisM68kEffectKind */
  uint8_t width;   /* WRITE: 1/2/4; TRAP: 0 */
  uint32_t address; /* WRITE: guest address; TRAP: handler entry PC */
  uint32_t value;   /* WRITE: value written (masked to width); TRAP: vector number */
} GenesisM68kEffect;
typedef struct GenesisM68kCheckpoint {
  uint8_t enabled;
  uint8_t valid;                  /* a boundary has completed */
  uint8_t unsupported_for_comparison;
  uint8_t effect_count;
  GenesisM68kEffect effects[GENESIS_M68K_CHECKPOINT_EFFECT_CAPACITY];
  /* Last completed boundary (field-level detail on request). */
  uint64_t boundary;              /* ordinal of the last completed boundary */
  uint64_t digest;                /* compact digest of the fields below */
  uint32_t d[8];
  uint32_t a[8];
  uint32_t usp;
  uint16_t sr;
  uint32_t pc;
  uint8_t last_unsupported;
  uint8_t last_effect_count;
  GenesisM68kEffect last_effects[GENESIS_M68K_CHECKPOINT_EFFECT_CAPACITY];
} GenesisM68kCheckpoint;

typedef enum GenesisM68kCheckpointComparison {
  GENESIS_M68K_CHECKPOINT_EQUAL = 0,
  GENESIS_M68K_CHECKPOINT_DIFFERENT = 1,
  GENESIS_M68K_CHECKPOINT_UNSUPPORTED = 2  /* never equal */
} GenesisM68kCheckpointComparison;

/* SEG-020-T006: opt-in Genesis device checkpoint, finalized at the same
   instruction boundary as GenesisM68kCheckpoint. Device evolution is reduced
   to per-component FNV-1a 64 digests (VDP registers/port, VDP DMA, VRAM, CRAM,
   VSRAM, interrupt, PSG, Z80 bus flags, Z80 RAM, controller I/O) plus a bounded
   list of device *command/interrupt events* of that boundary: writes into a
   device region (region class, width, address, value), the VBLANK pending
   rising edge and IRQ6 admission. Fixed capacity; more than
   GENESIS_DEVICE_CHECKPOINT_EVENT_CAPACITY events in one boundary makes the
   boundary `unsupported for comparison` (never equal). No M68k state is owned
   here and nothing is persisted. Disabled (`enabled == 0`, every
   diagnostics-off binary) it is never read or written. Large-memory digests
   are recomputed only when a device write or DMA activity may have changed
   them (`mem_dirty`). */
#define GENESIS_DEVICE_CHECKPOINT_EVENT_CAPACITY 8
#define GENESIS_DEVICE_COMPONENT_COUNT 10
typedef enum GenesisDeviceEventKind {
  GENESIS_DEVICE_EVENT_WRITE = 1,        /* region, width, address, value */
  GENESIS_DEVICE_EVENT_VBLANK_RAISE = 2, /* value = rising-edge count in the boundary */
  GENESIS_DEVICE_EVENT_IRQ_ADMIT = 3     /* value = interrupt level (6) */
} GenesisDeviceEventKind;
typedef struct GenesisDeviceEvent {
  uint8_t kind;    /* GenesisDeviceEventKind */
  uint8_t region;  /* WRITE: GenesisHistoryRegion class; otherwise 0 */
  uint8_t width;   /* WRITE: 1/2/4 */
  uint32_t address;
  uint32_t value;
} GenesisDeviceEvent;
typedef struct GenesisDeviceCheckpoint {
  uint8_t enabled;
  uint8_t valid;
  uint8_t unsupported_for_comparison;
  uint8_t event_count;
  GenesisDeviceEvent events[GENESIS_DEVICE_CHECKPOINT_EVENT_CAPACITY];
  uint8_t mem_dirty;            /* internal: memory digests need recomputation */
  uint8_t prev_dma_busy;        /* internal */
  uint8_t prev_vblank_pending;  /* internal */
  uint32_t prev_vblank_transition_count; /* internal */
  uint64_t boundary;
  uint64_t digest;              /* over all components + last events */
  uint64_t component[GENESIS_DEVICE_COMPONENT_COUNT];
  uint8_t last_unsupported;
  uint8_t last_event_count;
  GenesisDeviceEvent last_events[GENESIS_DEVICE_CHECKPOINT_EVENT_CAPACITY];
} GenesisDeviceCheckpoint;

typedef enum GenesisDeviceCheckpointComparison {
  GENESIS_DEVICE_CHECKPOINT_EQUAL = 0,
  GENESIS_DEVICE_CHECKPOINT_EVENT_DIFFERENT = 1, /* device command/interrupt events differ */
  GENESIS_DEVICE_CHECKPOINT_STATE_DIFFERENT = 2, /* same events, device state differs */
  GENESIS_DEVICE_CHECKPOINT_UNSUPPORTED = 3      /* never equal */
} GenesisDeviceCheckpointComparison;

#define GENESIS_PAD_UP 0x01U
#define GENESIS_PAD_DOWN 0x02U
#define GENESIS_PAD_LEFT 0x04U
#define GENESIS_PAD_RIGHT 0x08U
#define GENESIS_PAD_B 0x10U
#define GENESIS_PAD_C 0x20U
#define GENESIS_PAD_A 0x40U
#define GENESIS_PAD_START 0x80U
/* ADR 0426: the extra buttons of the six-button pad, in the order the pad answers them on D0..D3. A three-button port ignores them. */
#define GENESIS_PAD_Z 0x100U
#define GENESIS_PAD_Y 0x200U
#define GENESIS_PAD_X 0x400U
#define GENESIS_PAD_MODE 0x800U
#define GENESIS_PAD_THREE_BUTTON_MASK 0x0FFU
#define GENESIS_PAD_EXTRA_MASK 0xF00U
#define GENESIS_PAD_ALL_MASK 0xFFFU

/* ADR 0426: which pad is plugged into a controller port. Zero-initialised runtimes keep the three-button pad. */
typedef enum GenesisPadType { GENESIS_PAD_THREE_BUTTON = 0, GENESIS_PAD_SIX_BUTTON = 1 } GenesisPadType;
/* A host's choice for a port: AUTO follows the game's own header (genesis_pad_type_from_support_field). */
typedef enum GenesisPadChoice { GENESIS_PAD_CHOICE_AUTO = 0, GENESIS_PAD_CHOICE_THREE = 1, GENESIS_PAD_CHOICE_SIX = 2 } GenesisPadChoice;
/* The pad's counter returns to zero this long after TH last fell: 26 scanlines of 3420 master ticks, 1.66 ms (docs/references/genesis-six-button-pad.md). */
#define GENESIS_SIX_BUTTON_TIMEOUT_TICKS UINT64_C(88920)

struct GenesisRuntime;
/*
 * SEG-138-T001 (ADR 0297): the optional, host-owned frame-phase seam of the mod scheduler (mod_scheduler.h). NULL in `GenesisRuntime::frame_hooks` (the value in every
 * ordinary program) means exactly today's behaviour. The runtime calls these only on a dispatch boundary: `start` at the head of genesis_runtime_run (the scheduler runs its
 * `reset` once and the opening frame phases), `frame_end` at a virtual frame boundary after the instruction retired and BEFORE the frame is rendered and published, and
 * `after_snapshot` after the frame was published (the scheduler runs `render` from copies and the next frame's opening phases). Callbacks take zero guest time; the runtime's
 * own state is touched by the hooks only through the work-RAM commit and the intercepted pad (`mod_pad_*`). Never serialized.
 */
typedef struct GenesisFrameHooks {
  void *ctx;
  void (*start)(void *ctx, struct GenesisRuntime *runtime);
  void (*frame_end)(void *ctx, struct GenesisRuntime *runtime);
  void (*after_snapshot)(void *ctx, struct GenesisRuntime *runtime);
} GenesisFrameHooks;

/*
 * SEG-138-T003/T004 (ADR 0298): static function hooks. A program built with hook sites carries a const site table (GenesisHookSiteInfo, generated, sorted by entry) and routes its dispatch
 * through `genesis_function_hook_step` (function_hooks.h) BEFORE the ordinary dispatch; a program without sites contains none of this. `GenesisRuntime::function_hooks` is the optional,
 * host-owned (mod scheduler) callback set and call-frame stack; NULL (every ordinary program, and a hooked program with no mod) means every hook is skipped and guest state is bit-identical.
 * The callbacks take zero guest time; a replacement is charged its declared constant. Never serialized.
 */
#define GENESIS_HOOK_MODE_BEFORE 1U
#define GENESIS_HOOK_MODE_AFTER 2U
#define GENESIS_HOOK_MODE_REPLACE 4U
#define GENESIS_HOOK_FRAMES_MAX 32U

typedef struct GenesisHookSiteInfo {
  uint32_t entry;          /* image address of the hooked function's first instruction */
  const char *id;          /* the declaration's id (printable ASCII token) */
  uint32_t mode;           /* GENESIS_HOOK_MODE_* (before|after, or replace alone) */
  uint32_t reads;          /* register-view bits the callback may read (function_hooks.h) */
  uint32_t writes;         /* register-view bits a replacement may write */
  uint32_t cost;           /* guest cycles charged when the function is replaced */
  uint32_t continuation_begin, continuation_count; /* slice of the generated continuation table: the return addresses of every static direct call */
} GenesisHookSiteInfo;

typedef struct GenesisHookFrame {
  const GenesisHookSiteInfo *site;
  uint32_t return_pc;
  uint32_t entry_sp; /* A7 at the first instruction of the function (it points at the return address) */
} GenesisHookFrame;

struct GenesisRuntime;
typedef struct GenesisFunctionHooks {
  void *ctx;
  /* mode before / replace at the entry boundary. Returns 1 only when the site is `replace` and the replacement committed (the original function must not run); otherwise 0. */
  int (*enter)(void *ctx, struct GenesisRuntime *runtime, const GenesisHookSiteInfo *site, uint32_t entry_sp);
  /* mode after: the function returned through its original return address and stack pointer. */
  void (*leave)(void *ctx, struct GenesisRuntime *runtime, const GenesisHookSiteInfo *site, uint32_t entry_sp);
  /* optional diagnostics: `kind` is 1 = frame abandoned (the function did not return through its original address/SP), 2 = call from an unproven caller (hook skipped), 3 = frame stack full (hook skipped). */
  void (*skipped)(void *ctx, struct GenesisRuntime *runtime, const GenesisHookSiteInfo *site, uint32_t kind);
  GenesisHookFrame frames[GENESIS_HOOK_FRAMES_MAX];
  uint32_t depth;
  uint64_t abandoned, unproven_callers, overflowed; /* deterministic counters */
} GenesisFunctionHooks;

typedef struct GenesisRuntime {
  uint32_t d[8];
  uint32_t a[8];
  /* SEG-021-T018 / ADR 0043 §6: `a[7]` is always the ACTIVE stack pointer
     (the one SR.S selects) and `usp` is the INACTIVE stack-pointer slot: the
     USP while S = 1 (supervisor) and the SSP while S = 0 (user). Every SR
     write that changes S (exception entry, RTE, MOVE to SR, ANDI/ORI/EORI to
     SR) swaps the two; MOVE USP (privileged) reads/writes this slot. The
     architectural USP is therefore `(sr & 0x2000) ? usp : a[7]`, which is what
     every checkpoint/report "usp" field records. The reset state (S = 1) is
     established by the generated `main`. */
  uint32_t usp;
  uint16_t sr;
  uint32_t pc;
  /* SEG-011-T004: host-supplied player-1 pad state (GENESIS_PAD_*
     bits; 0 == all released, the zero-initialised default). Host input, not
     guest-derived device state: deliberately excluded from every device
     checkpoint and first-divergence digest. */
  uint16_t pad1;
  uint16_t pad2; /* SEG-055: Player 2 (port 2) host input mask, independent of pad1 */
  /* SEG-138-T001: the pad state the GUEST reads while `mod_pad_active != 0` (set by the mod scheduler's `input` phase, one sample per frame); `pad1`/`pad2` stay the
     physical state and keep being what a recording stores. Zero (the default) = the guest reads pad1/pad2 exactly as before. */
  uint8_t mod_pad_active;
  uint16_t mod_pad1; /* the mod ABI covers the eight three-button bits; X, Y, Z and Mode always follow the physical pad (genesis_mod_pad_word) */
  uint16_t mod_pad2;
  /* SEG-153-T056: the host's latest pad sample, staged by genesis_runtime_stage_pad1/2 and committed to pad1/pad2 at every virtual-frame onset (and at once at power-on). The guest therefore sees host
     input change only at frame boundaries, at the same guest instant in every build and with every host slice size. While any port is staged, each onset also sets host_yield_request, so a staging host
     samples at least once per frame. Bit 0: pad1 is host-staged, bit 1: pad2 (sticky; a direct genesis_runtime_set_pad1/2 clears its bit). Host input like pad1/pad2: never serialized, kept live across a
     state restore or rewind (the next onset commits the host's current sample). */
  uint16_t pad1_staged;
  uint16_t pad2_staged;
  uint8_t pad_staged;
  /* ADR 0426: the pad plugged into each port (GenesisPadType) and whether a host chose it. Host configuration: never serialized and kept across a state restore. */
  uint8_t pad_type[2];
  uint8_t pad_type_configured;
  uint8_t pad_type_locked; /* a recorded or replayed session: the pads cannot be changed while it runs */
  /* SEG-055: the configured console region (SegarecompGenesisRegionProfile in controller_io_contract.h; 0 == USA NTSC,
     the historical default of every zero-initialized runtime). Guest-visible through the version register only; fixed
     for the whole run (set once before the first step, by the host or from SEGARECOMP_GENESIS_REGION by the runner).
     `region_configured` records that the choice has been made so it cannot change mid-run. */
  uint8_t region_profile;
  uint8_t region_configured;
  GenesisVideoTiming video; /* SEG-154-T009: all zero = the NTSC schedule */
  uint8_t work_ram[65536];
  /* SEG-007-T077: zero-valued (NULL/0) by every existing
     `GenesisRuntime runtime = {0};` construction, so a generated program
     that never proves an owned cartridge-data region is provably
     unaffected -- genesis_route_access's owned-region scan below is then
     always a zero-iteration loop, identical to today's unconditional
     fail-closed ROM-read behavior. */
  const GenesisOwnedCartridgeRegion *owned_regions;
  uint32_t owned_region_count;
  /* ADR 0268: a declared lock-on cartridge (`--mapper lock_on`) whose pass-through slot ($200000-$3FFFFF) holds no cartridge.
     A DATA read wholly inside the slot answers SEGARECOMP_GENESIS_EMPTY_SLOT_BYTE in every byte (project policy, not
     reconstructed open bus); writes and instruction fetches stay fail-closed. Zero (the default) changes nothing. */
  uint8_t cartridge_empty_upper_slot;
  /* ADR 0098: the cartridge's header-declared SRAM; NULL by default (no SRAM). See GenesisCartridgeSramConfig. */
  const GenesisCartridgeSramConfig *cartridge_sram;
  uint8_t *cartridge_sram_storage;
  uint8_t cartridge_sram_control;
  GenesisSerialEepromState cartridge_eeprom; /* ADR 0136: only meaningful when cartridge_sram->kind is the EEPROM kind */
  /* SEG-007-T081: zero-initialized identically to every other GenesisRuntime
     field (T042 SS8); see GenesisDeviceState above. */
  GenesisDeviceState devices;
  /* SEG-007-T252 / ADR-0040: the former SEG-007-T107 `loop_progress`,
     SEG-007-T211/ADR-0035 `loop_completion`, and SEG-007-T155/ADR-0017
     `data_progress` watchdog-note fields have been removed along with the
     generated-runtime progress watchdog itself. */
  /* SEG-007-T047 / ADR-0020 §2: zero-initialized by every existing
     `GenesisRuntime runtime = {0};` construction. Sibling of `devices`, never a
     member of it. */
  GenesisInterruptScheduler scheduler;
  /* ADR 0417: while guest time stays strictly below `quiet_until_ticks`, retiring an instruction can do nothing but advance the clock (see genesis_runtime_retire_quiet). A derived
     bound, recomputed by every full retirement and cleared by everything that could shorten it; 0 (the default) = unknown, take the full path. Never part of any serialization. */
  uint64_t quiet_until_ticks;
  uint32_t quiet_cycle_ticks;
  /* SEG-055: scanline schedule, H-interrupt state and per-line capture; and the count of virtual (guest-time) frame
     boundaries crossed, which is the sole authority a host may use to pace presentation: it advances exactly once per
     VBlank onset regardless of whether any frame could be rendered or published. */
  GenesisRasterScheduler raster;
  uint64_t virtual_frame_count;
  uint8_t exception_frame_irq6_origin[GENESIS_EXCEPTION_FRAME_ORIGIN_BYTES];
  /* SEG-007-T047 / ADR-0020 §6: the build-time-resolved MC68000 level-6
     interrupt autovector handler entry address (the long word at vector-table
     offset 0x78 in the mapped cartridge image). Resolved entirely at static
     discovery / emission time and written once by generated `main` before
     genesis_runtime_run; NEVER fetched or decoded at runtime.
     `irq6_handler_present == 0` (the zero default) means no generated program
     established an IRQ6 handler, and interrupt admission never fires. */
  uint32_t irq6_handler_entry;
  uint8_t irq6_handler_present;
  /* Compat repair: the IRQ6 vector slot points into work RAM (RAM jump-table convention) so no handler could be
     rooted statically. A recognized VBlank interrupt then stops fail-closed (GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_
     SCHEDULING_EVENT) instead of being dropped. Zero default: never set by a program with a ROM handler. */
  uint8_t irq6_vector_in_work_ram;
  /* SEG-007-T222 / ADR-0037: the build-time-resolved MC68000 vector-5
     (Zero Divide) handler entry address (the long word at vector-table
     offset 0x14), mirroring `irq6_handler_entry`'s own resolution/ownership
     rule exactly (resolved at static discovery / emission time, written once
     by generated `main`, NEVER fetched or decoded at runtime).
     `divide_by_zero_handler_present == 0` means no generated program
     established a divide-by-zero handler, and a DIVS.W/DIVU.W divisor==0
     fails closed via GENESIS_DIAG_UNSUPPORTED_DIVIDE_BY_ZERO_EXCEPTION. */
  uint32_t divide_by_zero_handler_entry;
  uint8_t divide_by_zero_handler_present;
  /* SEG-021-T018 / ADR 0043 §3/§7: the build-time-resolved MC68000 vector-8
     (privilege violation) handler entry (the long word at vector-table offset
     0x20), resolved, retained and written by generated `main` exactly like
     `divide_by_zero_handler_entry`; NEVER fetched or decoded at runtime.
     `privilege_violation_handler_present == 0` makes a user-mode privileged
     instruction fail closed via
     GENESIS_DIAG_UNSUPPORTED_PRIVILEGE_VIOLATION_EXCEPTION. */
  uint32_t privilege_violation_handler_entry;
  uint8_t privilege_violation_handler_present;
  /* SEG-021-T019 / ADR 0043 §3/§7: the build-time-resolved handler entries of
     the software-exception vectors, indexed by vector number and written by
     generated `main` exactly like `divide_by_zero_handler_entry`; NEVER fetched
     or decoded at runtime. Only vectors 4, 6, 7, 10, 11 and 32-47 are ever
     selected; `software_exception_handler_present[v] == 0` makes a raise of v
     fail closed via GENESIS_DIAG_UNSUPPORTED_SOFTWARE_EXCEPTION. */
  uint32_t software_exception_handler_entry[GENESIS_M68K_SOFTWARE_EXCEPTION_VECTOR_LIMIT];
  uint8_t software_exception_handler_present[GENESIS_M68K_SOFTWARE_EXCEPTION_VECTOR_LIMIT];
  /* SEG-021-T020 / ADR 0043 §7: the M68K-owned interrupt-recognition and STOP
     state of this CPU instance (sampled request level, latched level-7
     transition, stopped flag), zero-initialized with the rest of the record.
     The Genesis binding samples its request level (VBlank: level 6) into it at
     every instruction boundary; the core owns the acceptance rule. */
  SegarecompM68kInterruptState m68k_interrupt;
  /* SEG-007-T252 / ADR-0040 correction: a fixed-size, no-dynamic-allocation
     circular buffer of the latest GENESIS_RECENT_PC_HISTORY_CAPACITY (64)
     architectural PC values, for LOCAL DIAGNOSTIC USE ONLY. Convention
     (exactly one, documented here so it is never mixed with the alternative):
     `genesis_runtime_step` records `runtime->pc` -- the PC ABOUT TO DISPATCH
     -- at the very top of its own call, before `dispatch()` runs. This is
     diagnostic-only state, NOT guest semantics: it must never affect dispatch
     selection, guest state, VBlank/IRQ/device timing, generation, or become
     runtime-confirmed target authority, and recording it must never change
     behavior based on the recorded values (it is a pure side-channel append).
     It is EXCLUDED from every stable serialization -- genesis_sha_options,
     genesis_write_sanitized_report, genesis_write_full_report (which never
     emits it, under any result kind), and checkpoint-evidence bundling all
     ignore it entirely; it is never part of the wire ABI. The dedicated,
     separate `genesis_write_ephemeral_pc_history` writer emits it (as a bare
     JSON array, not part of any report object) ONLY when
     `result->kind == GENESIS_RUNNER_RESOURCE_LIMIT`, for the generated
     bridge's `--ephemeral-report-fd` argv path and
     `tools/genesis_startup_bridge.py`'s own private `ephemeral_frontier()`
     diagnostic assembly to read and then discard -- never asserted present by
     any schema validator, never printed to the sanitized stdout report, and
     never reachable via `--full-report-path`/`--full-report-fd`. */
  /* SEG-020-T003 / ADR-0042 section 4: the single bounded typed execution
     history (see GenesisExecutionHistory above). It subsumes the former
     independent recent-PC ring: the PC-about-to-dispatch convention is now the
     DISPATCH event kind and `genesis_write_ephemeral_pc_history` is a
     projection of this ring. Same exclusion rules as documented above. */
  GenesisExecutionHistory execution_history;
  /* SEG-020-T004: opt-in M68k state checkpoint (see GenesisM68kCheckpoint). */
  GenesisM68kCheckpoint m68k_checkpoint;
  /* SEG-020-T006: opt-in Genesis device checkpoint (see GenesisDeviceCheckpoint). */
  GenesisDeviceCheckpoint device_checkpoint;
  /* SEG-007-T255: host-owned optional observer (NULL = absent); non-semantic. */
  GenesisLiveFrameObserver *live_frame_observer;
  /* SEG-138-T001: optional host-owned frame-phase hooks of the mod scheduler (NULL = absent = exactly today's behaviour). Non-semantic when absent; never serialized. */
  const GenesisFrameHooks *frame_hooks;
  /* SEG-146-T006: host-owned request, set by a frame hook (the session recorder) to end the current genesis_runtime_run slice right after the dispatch that is executing, so a replay can stop
     on its exact end boundary however the host slices execution. Cleared by the runner when honoured. Zero (the default) changes nothing; never serialized. */
  uint8_t host_yield_request;
  /* SEG-138-T004: optional host-owned static function-hook callbacks and frame stack (NULL = absent). Never serialized. */
  GenesisFunctionHooks *function_hooks;
  /* SEG-055: optional host-owned scanline capture for the observer above (NULL == the observer's own `producer` renders
     the final snapshot). Non-semantic, never serialized. */
  GenesisRasterCapture *live_raster;
  /* SEG-026-T001: host-owned optional execution-PC coverage observer (NULL = absent, the value in every
     ordinary build); non-semantic. See GenesisExecutionCoverage. */
  struct GenesisExecutionCoverage *execution_coverage;
  /* SEG-032-T002/T005: the hold-window / epoch tracker (always tracking; `on_epoch` is the optional probe seam). */
  GenesisZ80EpochObserver z80_epoch;
  /* SEG-032-T005 (ADR 0072): the attached Z80 machine's hooks (NULL = no Z80 machine linked into this program: the bus
     latches still follow the hardware rules, but nothing executes). Production programs attach one through the machine hook
     seam (z80_machine.h); 68K-only unit tests do not. Never part of any serialization. */
  const struct GenesisZ80Hooks *z80_hooks;
  /* SEG-032-T006: the attached sound devices (NULL = none). Never part of any serialization. */
  const struct GenesisAudioHooks *audio_hooks;
  /* Last master time the Z80 was explicitly synchronized to, and the retirement-hook cadence in master ticks (0 = default 512).
     Results never depend on the cadence: every interaction with Z80-domain state synchronizes first (contract section 10). */
  uint64_t z80_synced_ticks;
  uint32_t z80_sync_quantum;
  /* ADR 0378: master ticks per M68K cycle for an optional faster processor: 0 = the hardware's 7, else GENESIS_M68K_FAST_TICKS_MIN..7 (any other value counts as 7). Host configuration, never serialized: a
     snapshot holds guest time only, and a whole number of ticks leaves no remainder to carry. The video, sound, Z80 and interrupt schedules do not change. */
  uint32_t m68k_cycle_ticks;
  /* ADR 0429: the same, asked for by a mod (0 = not). The faster of the two counts. Unlike the host's it is part of what a state holds: in the mod's own section (mod_scheduler.c). */
  uint32_t mod_cycle_ticks;
  /* SEG-153-T079 (ADR 0354): runtime data writes that landed in plain cartridge ROM and were discarded, as the hardware
     ignores them. Diagnostic only (reported in RUNTIME_NOTES); never part of any serialization and never read by guest
     semantics. */
  uint64_t rom_writes_discarded;
  /* SEG-153-T079 (ADR 0354): 1 = strict policy: such a write stops fail-closed with rom_write_prohibited (the pre-ADR-0354
     behaviour), for qualification and diagnosis. Chosen once before the first guest step (genesis_runtime_set_rom_write_strict
     or SEGARECOMP_GENESIS_ROM_WRITES=strict); a run configuration, never part of any serialization. */
  uint8_t rom_write_strict;
  /* 1 once genesis_runtime_configure_run has read SEGARECOMP_GENESIS_ROM_WRITES for this run (independent of the region);
     never serialized, so a state restored within the run keeps the live policy. */
  uint8_t rom_write_policy_configured;
} GenesisRuntime;

/* SEG-026-T001: optional, measurement-only, host-owned complete execution-PC coverage.
 *
 * Records every distinct guest MC68000 instruction-start PC that RETIRES during a run of arbitrary length,
 * in a caller-owned dense bitmap with one bit per even 24-bit bus address (1 MiB). Rule: the runtime tracks
 * the PC about to execute (`current_pc`) -- set at each dispatch (`genesis_runtime_step`) and, at every
 * retirement that continues, to the retirement's selected successor (after interrupt admission) -- and marks
 * `current_pc` when that instruction retires. Ordinary multi-instruction blocks therefore contribute every
 * interior instruction, immutable-ROM AOT entries and compiled RAM-copy aliases contribute their exact
 * execution PC (aliases stay distinct because their execution addresses are work-RAM addresses), and an
 * instruction that stops fail-closed before retiring is not counted. No opcode is decoded and no guest
 * state, dispatch selection, timing or device state is read back into execution: recording never changes
 * behavior. It is excluded from every report, digest and checkpoint.
 *
 * First-entry witness (optional, `witnesses != NULL`): for the first retirement of each new PC, records the
 * previously retired PC and how the new PC became current (dispatch, ordinary retirement successor, or a
 * successor redirected by interrupt admission). When interrupt admission replaces a retirement's successor S,
 * (S, retired PC) is pushed on a bounded pending-resumption stack; when S later becomes current again (the
 * handler returned to it) the witness names the instruction retired before the interrupt as predecessor, so an
 * interrupted first execution is attributed to its architectural predecessor, not to the handler's RTE. Exact PCs are commercial-derived local diagnostics: host
 * tools keep them in ignored private artifacts and persist only aggregates. */
#define GENESIS_EXECUTION_COVERAGE_BITMAP_BYTES (UINT32_C(1) << 20)
typedef enum GenesisExecutionCoverageCause {
  GENESIS_COVERAGE_CAUSE_INITIAL = 0,           /* no earlier retirement in this run */
  GENESIS_COVERAGE_CAUSE_RETIRE_SUCCESSOR = 1,  /* the previous retirement's own selected successor */
  GENESIS_COVERAGE_CAUSE_INTERRUPT_ENTRY = 2,   /* successor replaced by interrupt admission at that retirement */
  GENESIS_COVERAGE_CAUSE_DISPATCH = 3,          /* set by a dispatch that did not follow a retirement successor */
  /* the interrupted successor of an earlier interrupt redirect became current again (the handler resumed it);
     the witness's `previous_pc` is then the instruction retired just before the interrupt was admitted */
  GENESIS_COVERAGE_CAUSE_INTERRUPT_RESUMPTION = 4
} GenesisExecutionCoverageCause;
#define GENESIS_EXECUTION_COVERAGE_INTERRUPT_DEPTH 16U
typedef struct GenesisExecutionCoverageWitness {
  uint64_t retirement_ordinal; /* 0-based ordinal of the first retirement of `pc` */
  uint32_t previous_pc;        /* previously retired PC (undefined for CAUSE_INITIAL) */
  uint32_t pc;
  uint8_t cause;               /* GenesisExecutionCoverageCause */
} GenesisExecutionCoverageWitness;
typedef struct GenesisExecutionCoverage {
  uint8_t *bitmap;                            /* caller-owned, zeroed, GENESIS_EXECUTION_COVERAGE_BITMAP_BYTES */
  GenesisExecutionCoverageWitness *witnesses; /* caller-owned; may be NULL */
  uint64_t witness_capacity;
  uint64_t witness_count;
  uint64_t witness_overflow;                  /* first entries not recorded for lack of capacity */
  uint64_t distinct_count;                    /* distinct retired PCs */
  uint64_t retirement_count;                  /* retirements observed with a known current PC */
  uint64_t unknown_retirement_count;          /* retirements with no tracked current PC (not recorded) */
  uint64_t odd_pc_count;                      /* retirements at an odd PC (never marked) */
  uint64_t wide_pc_count;                     /* retirements whose PC has bits above the 24-bit bus */
  uint64_t interrupt_redirects;               /* retirement successors replaced by interrupt admission */
  uint64_t interrupt_resumptions;             /* redirects whose interrupted successor became current again */
  uint64_t interrupt_depth_overflow;          /* redirects dropped from the bounded pending-resumption stack */
  uint32_t current_pc;
  uint32_t current_predecessor;               /* witness predecessor for CAUSE_INTERRUPT_RESUMPTION */
  uint32_t last_retired_pc;
  uint32_t interrupted_successor[GENESIS_EXECUTION_COVERAGE_INTERRUPT_DEPTH];
  uint32_t interrupted_predecessor[GENESIS_EXECUTION_COVERAGE_INTERRUPT_DEPTH];
  uint8_t interrupt_depth;
  uint8_t has_current;
  uint8_t has_last_retired;
  uint8_t current_cause;
} GenesisExecutionCoverage;


typedef enum GenesisAccessWidth {
  GENESIS_ACCESS_BYTE = 1,
  GENESIS_ACCESS_WORD = 2,
  GENESIS_ACCESS_LONG = 4,
} GenesisAccessWidth;

typedef enum GenesisAccessDirection {
  GENESIS_ACCESS_READ = 0,
  GENESIS_ACCESS_WRITE = 1,
} GenesisAccessDirection;

typedef enum GenesisStopClass {
  GENESIS_STOP_UNSUPPORTED_CPU_FORM = 1,
  GENESIS_STOP_UNSUPPORTED_DEVICE_ACCESS = 2,
  GENESIS_STOP_UNSUPPORTED_MEMORY_REGION = 3,
  GENESIS_STOP_UNRESOLVED_INDIRECT_TARGET = 4,
  GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET = 5,
  GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT = 6,
  GENESIS_STOP_INTERNAL_DISPATCH_INCONSISTENCY = 7,
  GENESIS_STOP_INSTRUCTION_BUDGET_EXHAUSTED = 8,
  /* ADR 0013 Decision §6: a static-discovery-stage prefix boundary, distinct
   * from GENESIS_STOP_INSTRUCTION_BUDGET_EXHAUSTED (ADR 0007's unrelated
   * runtime watchdog class). */
  GENESIS_STOP_DISCOVERY_PREFIX_BOUNDARY = 9,
  GENESIS_STOP_C4_LOWERING_GAP = 10,
  /* SEG-021-T018 / ADR 0043: a CPU exception the generated-native backend
   * declines to deliver fail-closed at run time (privilege violation with no
   * build-resolved vector-8 handler or an unconstructible frame; trace,
   * which is deferred). No CPU state is changed before this stop. */
  GENESIS_STOP_UNSUPPORTED_CPU_EXCEPTION = 11,
  /* SEG-032-T005 (ADR 0072): a typed fail-closed outcome of the generated-native Z80 (never recovered by decoding). */
  GENESIS_STOP_UNSUPPORTED_Z80_EXECUTION = 12,
} GenesisStopClass;

typedef enum GenesisCpuVariant { GENESIS_CPU_MC68000 = 1 } GenesisCpuVariant;

typedef struct GenesisInstructionProvenance {
  GenesisCpuVariant cpu_variant;
  uint32_t source_address;
  uint64_t image_offset;
  uint8_t primary_bytes[2];
  uint32_t length;
} GenesisInstructionProvenance;

#ifndef SEGARECOMP_RUNTIME_GENESIS_CHECKPOINT_EVIDENCE_H
typedef enum GenesisBusKind {
  GENESIS_BUS_INSTRUCTION_READ = 1,
  GENESIS_BUS_DATA_READ = 2,
  GENESIS_BUS_DATA_WRITE = 3,
  GENESIS_BUS_STACK_READ = 4,
  GENESIS_BUS_STACK_WRITE = 5,
} GenesisBusKind;

typedef enum GenesisBusRegion {
  GENESIS_REGION_RAW_CARTRIDGE_ROM = 1,
  GENESIS_REGION_SYNTHETIC_WORK_RAM = 2,
} GenesisBusRegion;

/* SEG-007-T113 / ADR 0008: the generated-runtime provenance ABI's
 * raw-instruction-bytes capacity is the single shared constant from the
 * translation-time/runtime address-space contract. Static emitter constants,
 * this emitted header layout, and the runtime validator therefore agree
 * byte-for-byte; anything longer still fails closed before any state mutation. */
#define GENESIS_MAX_RAW_BYTES SEGARECOMP_GENESIS_MAX_RAW_INSTRUCTION_BYTES
typedef struct GenesisBusAccess {
  uint64_t ordinal;
  GenesisBusKind kind;
  uint32_t address;
  uint8_t raw_bytes[GENESIS_MAX_RAW_BYTES];
  uint8_t raw_byte_count;
  GenesisBusRegion region;
} GenesisBusAccess;
#endif

#ifndef GENESIS_MAX_NAME_LENGTH
#define GENESIS_MAX_NAME_LENGTH 64U
#endif
typedef struct GenesisMappingClaim {
  char name[GENESIS_MAX_NAME_LENGTH];
  uint8_t name_length;
  uint32_t target_begin;
  uint32_t target_end;
  uint64_t image_begin;
  uint64_t image_end;
} GenesisMappingClaim;

#define GENESIS_MAX_MAPPING_CLAIMS 4U
#define GENESIS_MAX_BUS_ACCESSES 4U

typedef enum GenesisDiagnosticCategory {
  GENESIS_DIAG_ODD_INSTRUCTION_ADDRESS = 1,
  GENESIS_DIAG_UNMAPPED_INSTRUCTION_ADDRESS = 2,
  GENESIS_DIAG_TRUNCATED_INSTRUCTION = 3,
  GENESIS_DIAG_ILLEGAL_INSTRUCTION = 4,
  GENESIS_DIAG_VALID_BUT_UNSUPPORTED_INSTRUCTION = 5,
  GENESIS_DIAG_UNSUPPORTED_INSTRUCTION_FORM = 6,
  GENESIS_DIAG_ODD_DIRECT_TARGET = 7,
  GENESIS_DIAG_CONFLICTING_ADDRESS_MAPPING = 8,
  GENESIS_DIAG_INVALID_ADDRESS_MAPPING = 9,
  GENESIS_DIAG_UNMAPPED_DIRECT_TARGET = 10,
  GENESIS_DIAG_MID_INSTRUCTION_DIRECT_TARGET = 11,
  GENESIS_DIAG_REACHED_UNRESOLVED_DIRECT_EDGE = 12,
  GENESIS_DIAG_INVALID_FRONTEND_IMAGE_SOURCE_ID = 13,
  GENESIS_DIAG_FRONTEND_IMAGE_BYTE_LENGTH_MISMATCH = 14,
  GENESIS_DIAG_INVALID_MAPPING_CLAIM = 15,
  GENESIS_DIAG_VECTOR_FIXTURE_ID_MISMATCH = 16,
  GENESIS_DIAG_VECTOR_IMAGE_SHA256_MISMATCH = 17,
  GENESIS_DIAG_VECTOR_CPU_VARIANT_MISMATCH = 18,
  GENESIS_DIAG_VECTOR_EXECUTION_ENTRY_SPACE_MISMATCH = 19,
  GENESIS_DIAG_EXECUTION_ENTRY_INSIDE_DISCOVERED_INSTRUCTION = 20,
  GENESIS_DIAG_EXECUTION_ENTRY_INSIDE_DISCOVERED_BLOCK = 21,
  GENESIS_DIAG_EXECUTION_ENTRY_NOT_DISCOVERED_BLOCK_START = 22,
  GENESIS_DIAG_VECTOR_BLOCK_INSTRUCTION_COUNT_MISMATCH = 23,
  GENESIS_DIAG_EFFECTIVE_ADDRESS_NOT_24BIT = 24,
  GENESIS_DIAG_ODD_EFFECTIVE_ADDRESS = 25,
  GENESIS_DIAG_ROM_WRITE_PROHIBITED = 26,
  GENESIS_DIAG_UNMAPPED_DATA_ACCESS = 27,
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_CONTROLLER_IO = 28,
  GENESIS_DIAG_INVALID_STACK_ALIGNMENT = 29,
  GENESIS_DIAG_INVALID_STACK_RANGE = 30,
  GENESIS_DIAG_RETURN_CONTEXT_MISSING = 31,
  GENESIS_DIAG_RETURN_TARGET_MISMATCH = 32,
  GENESIS_DIAG_STARTUP_GRAPH_MISMATCH = 33,
  GENESIS_DIAG_DISCOVERY_BUDGET_EXHAUSTED = 34,
  GENESIS_DIAG_INTERNAL_DISPATCH_INCONSISTENCY = 35,
  GENESIS_DIAG_INSTRUCTION_BUDGET_EXHAUSTED = 36,
  GENESIS_DIAG_KNOWN_BUT_UNEMITTED_TARGET = 37,
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_VDP = 38,
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_Z80_BUS = 39,
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_Z80_RAM = 40,
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_PSG = 41,
  GENESIS_DIAG_C4_LOWERING_GAP = 42,
  /* SEG-007-T047 / ADR-0020 §5 step 2 / §8: an eligible IRQ6 admission whose
     six-byte MC68000 exception frame cannot be constructed fail-closed
     (supervisor bit clear at admission, A7 underflow/wrap, or the frame extent
     is not entirely a writable, aligned work-RAM range). Paired with
     GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT. No CPU/device state
     is mutated and no partial frame is written before this stop. */
  GENESIS_DIAG_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT = 43,
  /* SEG-007-T171: the YM2612 FM-synthesis register window ($A04000-$A04003)
     for every access this project does not (yet) support -- only the
     runtime-confirmed PART-I status-port BYTE read is accepted (see
     genesis_ym2612_access); every other port/direction/width in the window
     fails closed with this category. */
  GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_YM2612 = 44,
  /* SEG-007-T174 / ADR-0024: Tier 2's own fail-closed diagnostic. Paired with
     the existing GENESIS_STOP_UNRESOLVED_INDIRECT_TARGET stop class (no new
     stop class): a computed indirect JMP/JSR target whose control EA was the
     recognized pc_index8 form but whose value-flow proof failed at
     generation time (so no Tier-1 M68kIndirectTargetEaSet exists) computed a
     runtime EA that is NOT a member of the generation-time
     EmittedCodeAddressSet. Distinct from
     GENESIS_DIAG_REACHED_UNRESOLVED_DIRECT_EDGE (Tier 1's own non-member
     diagnostic for the SAME stop class) so a sanitized report can always
     tell which tier's membership guard actually fired. */
  GENESIS_DIAG_TIER2_COMPUTED_TARGET_NOT_EMITTED = 45,
  /* SEG-007-T222 / ADR-0037: a DIVS.W/DIVU.W divide-by-zero whose synchronous
     vector-5 exception delivery cannot be constructed fail-closed -- either
     no build-resolved divide-by-zero handler is installed
     (`divide_by_zero_handler_present == 0`) or the six-byte exception frame
     cannot be constructed (supervisor bit clear, A7 underflow/wrap, or the
     frame extent is not entirely writable/aligned work RAM), mirroring
     GENESIS_DIAG_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT's own frame-
     construction failure shape for the unrelated IRQ6 path. Paired with
     GENESIS_STOP_UNSUPPORTED_CPU_FORM (a synchronous CPU-exception delivery
     failure, not a device/scheduling one). No CPU/device state is mutated
     and no partial frame is written before this stop. */
  GENESIS_DIAG_UNSUPPORTED_DIVIDE_BY_ZERO_EXCEPTION = 46,
  GENESIS_DIAG_UNACCOUNTED_INSTRUCTION_TIMING = 47,
  GENESIS_DIAG_VIRTUAL_TIME_OVERFLOW = 48,
  /* SEG-021-T018 / ADR 0043 §3/§5: a privileged instruction executed with
     SR.S = 0 whose vector-8 delivery cannot be constructed -- no build-resolved
     privilege-violation handler is installed
     (`privilege_violation_handler_present == 0`) or the six-byte frame cannot
     be placed on the SSP. Paired with GENESIS_STOP_UNSUPPORTED_CPU_EXCEPTION.
     Nothing of the privileged instruction has executed. */
  GENESIS_DIAG_UNSUPPORTED_PRIVILEGE_VIOLATION_EXCEPTION = 49,
  /* SEG-021-T018 / ADR 0043 §6: an SR write or an RTE that would leave SR.T = 1
     when the next instruction starts. Trace (vector 9) is deferred; this is the
     explicit deterministic stop, decided from runtime state before the SR
     write or RTE commits anything. Paired with
     GENESIS_STOP_UNSUPPORTED_CPU_EXCEPTION. */
  GENESIS_DIAG_UNSUPPORTED_TRACE_EXCEPTION = 50,
  /* SEG-021-T019 / ADR 0043 §3/§5: a software exception (TRAP #n, TRAPV,
     CHK, ILLEGAL, line 1010/1111 or another illegal operation word) whose
     delivery cannot be constructed -- no build-resolved handler is installed
     for its vector or the six-byte frame cannot be placed on the SSP. Paired
     with GENESIS_STOP_UNSUPPORTED_CPU_EXCEPTION; nothing is changed. */
  GENESIS_DIAG_UNSUPPORTED_SOFTWARE_EXCEPTION = 51,
  /* SEG-021-T020 / ADR 0043 §7: STOP halted the CPU and no interrupt the
     machine can still raise could ever be accepted (the loaded mask blocks
     every wired source, the source is disabled, or its handler is not
     installed), so the scheduler ends the run instead of advancing time
     forever. Paired with GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT;
     the STOP itself has completed (SR loaded, PC at the next instruction). */
  GENESIS_DIAG_STOPPED_WITHOUT_WAKE_SOURCE = 52,
  /* SEG-032-T004 (contract sections 2-3): fail-closed Z80-area outcomes. Paired with GENESIS_STOP_UNSUPPORTED_DEVICE_ACCESS. */
  GENESIS_DIAG_Z80_VIEW_UNMAPPED_ACCESS = 53,       /* a Z80 (or 68K) access to an unmapped / unsupported Z80-area address */
  GENESIS_DIAG_Z80_BANK_TARGET_UNSUPPORTED = 54,    /* a Z80 banked-window access whose 68K target is not ROM read / work-RAM write */
  GENESIS_DIAG_68K_Z80_AREA_WITHOUT_BUS = 55,       /* a 68K access to the Z80 area while it does not hold the Z80 bus */
  /* SEG-032-T005: paired with GENESIS_STOP_UNSUPPORTED_Z80_EXECUTION. */
  GENESIS_DIAG_Z80_UNKNOWN_IMAGE = 56,              /* the runnable transition's activation signature (or bound identity) is not in the compiled registry */
  GENESIS_DIAG_Z80_CODE_MISMATCH = 57,              /* a RAM-backed instruction's live bytes differ from the compiled ones */
  GENESIS_DIAG_Z80_NO_OWNER = 58,                   /* no generated owner for the executing address */
  GENESIS_DIAG_Z80_MUTABLE_CODE = 59,               /* execution reached memory that is not a bound RAM-backed image */
  GENESIS_DIAG_Z80_UNRESOLVED_FETCH_MAPPING = 60,   /* an instruction's bytes continue into an unresolved mapping */
  GENESIS_DIAG_Z80_UNSUPPORTED_ACKNOWLEDGE = 61,    /* an interrupt acknowledge byte the IM0 contract does not admit */
  /* Compat repair: a recognized VBlank interrupt could not be delivered because the build-time IRQ6 vector slot points
     into work RAM (a RAM jump stub), which this architecture does not execute. Paired with
     GENESIS_STOP_UNSUPPORTED_INTERRUPT_OR_SCHEDULING_EVENT. Nothing is mutated. */
  GENESIS_DIAG_IRQ6_VECTOR_IN_WORK_RAM = 62,
  /* ADR 0098: cartridge SRAM outcomes, paired with GENESIS_STOP_UNSUPPORTED_DEVICE_ACCESS. Nothing is mutated. */
  GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_LAYOUT = 63, /* an access to a header-declared extra-memory extent whose layout is not supported */
  GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_SRAM_ACCESS = 64, /* SRAM extent access (width/lane) or $A130F1 write the SRAM model does not admit */
  GENESIS_DIAG_UNSUPPORTED_REGION_TIMING = 65, /* SEG-055: an unknown / non-selectable console region name or profile (PAL is selectable; it runs on the 60 Hz schedule) */
  GENESIS_DIAG_HINT_HANDLER_NOT_INSTALLED = 66, /* SEG-055: an enabled H-interrupt fired but no handler was resolved at build time (unadmittable/RAM-resident vector slot) */
  GENESIS_DIAG_Z80_NATIVE_DRIVER_FAULT = 67,    /* ADR 0291: a verified native sound-driver replacement met an operation outside its verified subset; it is inert for the run (sound fault, not a stop) */
  GENESIS_DIAG_UNSUPPORTED_CARTRIDGE_BANK_REMAP = 68, /* SEG-153-T010 (ADR 0344): a cartridge bank register ($A130F3-$A130FF) write of a page other than its identity page */
} GenesisDiagnosticCategory;

typedef struct GenesisProvenance {
  uint8_t has_instruction_provenance;
  GenesisInstructionProvenance instruction;
  uint8_t has_access;
  uint32_t access_address;
  GenesisAccessWidth access_width;
  GenesisAccessDirection access_direction;
  uint8_t mapping_claim_count;
  GenesisMappingClaim mapping_claims[GENESIS_MAX_MAPPING_CLAIMS];
  uint8_t bus_access_count;
  GenesisBusAccess bus_accesses[GENESIS_MAX_BUS_ACCESSES];
} GenesisProvenance;

/*
 * Translation-time CPU frontier metadata. It is separate from a runtime stop
 * so stops contain only the failure and source provenance. Generated C may
 * select only these normalized literals; it never receives target bytes.
 */
typedef enum GenesisCpuDimensions {
  GENESIS_CPU_DIMENSIONS_NONE = 0,
  GENESIS_CPU_DIMENSIONS_NOP = 1,
  GENESIS_CPU_DIMENSIONS_STOP_IMMEDIATE_WORD = 2,
  GENESIS_CPU_DIMENSIONS_RESET = 3,
  GENESIS_CPU_DIMENSIONS_MOVE_AN_TO_USP = 4,
} GenesisCpuDimensions;
/*
 * SEG-007-T142 correction: one literal per distinct (ir_kind, M68kC4GapClass)
 * shape the shared build-time classifier (classify_m68k_c4_gap_shapes in
 * libs/codegen/c11/src/frontend.cpp) can currently produce -- derived from the
 * minimal necessary subset of ADR-0015 Decision 7's seven dimensions
 * (ir_kind + gap only; no dimension that never varies across the
 * represented shapes is carried). This is a finite, exhaustive, explicitly
 * enumerated whitelist: there is deliberately no generic catch-all literal.
 * A future unlowerable operation with no explicitly represented shape here
 * fails emission closed (the classifier/emitter reject translation) rather
 * than reporting ambiguous "other" evidence.
 */
typedef enum GenesisC4LoweringDimensions {
  GENESIS_C4_LOWERING_DIMENSIONS_NONE = 0,
  /* missing_dispatcher: ir_kind has no C4 lowering body at all. */
  GENESIS_C4_LOWERING_DIMENSIONS_BRANCH_NE_SHORT_MISSING_DISPATCHER = 1,
  GENESIS_C4_LOWERING_DIMENSIONS_BRANCH_ALWAYS_SHORT_MISSING_DISPATCHER = 2,
  GENESIS_C4_LOWERING_DIMENSIONS_COMPARE_MISSING_DISPATCHER = 3,
  GENESIS_C4_LOWERING_DIMENSIONS_COMPARE_IMMEDIATE_MISSING_DISPATCHER = 4,
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_IMMEDIATE_MISSING_DISPATCHER = 5,
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_QUICK_MISSING_DISPATCHER = 6,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_MISSING_DISPATCHER = 7,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_IMMEDIATE_MISSING_DISPATCHER = 8,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_AND_MISSING_DISPATCHER = 9,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_MISSING_DISPATCHER = 10,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_IMMEDIATE_MISSING_DISPATCHER = 11,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_MISSING_DISPATCHER = 12,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_IMMEDIATE_MISSING_DISPATCHER = 13,
  GENESIS_C4_LOWERING_DIMENSIONS_WRITE_SWAP_MISSING_DISPATCHER = 14,
  GENESIS_C4_LOWERING_DIMENSIONS_SIGN_EXTEND_WORD_MISSING_DISPATCHER = 15,
  GENESIS_C4_LOWERING_DIMENSIONS_SIGN_EXTEND_LONG_MISSING_DISPATCHER = 16,
  GENESIS_C4_LOWERING_DIMENSIONS_PUSH_EFFECTIVE_ADDRESS_MISSING_DISPATCHER = 17,
  GENESIS_C4_LOWERING_DIMENSIONS_LINK_FRAME_MISSING_DISPATCHER = 18,
  GENESIS_C4_LOWERING_DIMENSIONS_UNLINK_FRAME_MISSING_DISPATCHER = 19,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CHANGE_MISSING_DISPATCHER = 20,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CLEAR_MISSING_DISPATCHER = 21,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_SET_MISSING_DISPATCHER = 22,
  GENESIS_C4_LOWERING_DIMENSIONS_SHIFT_ROTATE_REGISTER_MISSING_DISPATCHER = 23,
  GENESIS_C4_LOWERING_DIMENSIONS_SHIFT_ROTATE_MEMORY_MISSING_DISPATCHER = 24,
  /*
   * There is deliberately no missing_routing literal: a statically
   * foldable-but-unroutable MOVEM source (M68kC4GapClass::missing_routing)
   * is advisory-only in the preflight inventory. The emitter still lowers
   * that source through the ordinary runtime genesis_route_access call, so
   * its eventual ROM-read failure is the existing runtime's own
   * GENESIS_STOP_INTERNAL_DISPATCH_INCONSISTENCY defensive stop, never an
   * emitted GENESIS_STOP_C4_LOWERING_GAP -- this shape never reaches
   * c4_lowering_dimension_literal.
   */
  /* requires_architecture_decision: a deferred auto-update address commit. */
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_AUTO_UPDATE = 26,
  GENESIS_C4_LOWERING_DIMENSIONS_CLR_AUTO_UPDATE = 27,
  GENESIS_C4_LOWERING_DIMENSIONS_MOVEA_AUTO_UPDATE = 28,
  GENESIS_C4_LOWERING_DIMENSIONS_ADDA_AUTO_UPDATE = 29,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBA_AUTO_UPDATE = 30,
  GENESIS_C4_LOWERING_DIMENSIONS_CMPA_AUTO_UPDATE = 31,
  GENESIS_C4_LOWERING_DIMENSIONS_CMP_AUTO_UPDATE = 45,
  GENESIS_C4_LOWERING_DIMENSIONS_CMPI_AUTO_UPDATE = 46,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_TEST_AUTO_UPDATE = 32,
  GENESIS_C4_LOWERING_DIMENSIONS_TST_AUTO_UPDATE = 33,
  GENESIS_C4_LOWERING_DIMENSIONS_ANDI_AUTO_UPDATE = 34,
  /* SEG-007-T167: the logical family (AND/OR/EOR + ORI/EORI) has no
   * deferred-address-commit contract; an auto-updating operand is declined. */
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_AND_AUTO_UPDATE = 50,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_AUTO_UPDATE = 51,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_IMMEDIATE_AUTO_UPDATE = 52,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_AUTO_UPDATE = 53,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_IMMEDIATE_AUTO_UPDATE = 54,
  /* SEG-007-T168: NOT (logical complement) shares the sibling logical
   * family's declined-auto-update shape -- no deferred-address-commit
   * contract for this family, matching AND/OR/EOR/ANDI/ORI/EORI. */
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_NOT_AUTO_UPDATE = 60,
  /* missing_fact: represented, statically foldable, but no retained fact. */
  GENESIS_C4_LOWERING_DIMENSIONS_MOVE_MISSING_FACT = 35,
  GENESIS_C4_LOWERING_DIMENSIONS_MOVEA_MISSING_FACT = 36,
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_MISSING_FACT = 37,
  GENESIS_C4_LOWERING_DIMENSIONS_ADDA_MISSING_FACT = 38,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBA_MISSING_FACT = 39,
  GENESIS_C4_LOWERING_DIMENSIONS_CMPA_MISSING_FACT = 40,
  GENESIS_C4_LOWERING_DIMENSIONS_CMP_MISSING_FACT = 47,
  GENESIS_C4_LOWERING_DIMENSIONS_CMPI_MISSING_FACT = 48,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_TEST_MISSING_FACT = 41,
  GENESIS_C4_LOWERING_DIMENSIONS_TST_MISSING_FACT = 42,
  GENESIS_C4_LOWERING_DIMENSIONS_CLR_MISSING_FACT = 43,
  GENESIS_C4_LOWERING_DIMENSIONS_ANDI_MISSING_FACT = 44,
  /* SEG-007-T153: ADDQ read-modify-write to a statically foldable absolute
   * destination with no retained resolver fact (mirrors ADD_MISSING_FACT). */
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_QUICK_MISSING_FACT = 49,
  /* SEG-007-T167: represented logical-family instruction with a statically
   * foldable memory operand and no retained resolver fact. */
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_AND_MISSING_FACT = 55,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_MISSING_FACT = 56,
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_OR_IMMEDIATE_MISSING_FACT = 57,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_MISSING_FACT = 58,
  GENESIS_C4_LOWERING_DIMENSIONS_EXCLUSIVE_OR_IMMEDIATE_MISSING_FACT = 59,
  /* SEG-007-T168: represented NOT with a statically foldable memory
   * destination and no retained resolver fact (mirrors CLR_MISSING_FACT,
   * except NOT is read-modify-write so it needs both destination_read and
   * destination_write, exactly like ADD's own destination fact shape). */
  GENESIS_C4_LOWERING_DIMENSIONS_LOGICAL_NOT_MISSING_FACT = 61,
  /* SEG-007-T170: the C4 subtract-family missing-dispatcher batch. SUB/SUBI
   * share ADD/ADDI's two-operand shape, but this family's shared lowering
   * body still uses the pre-add-family-fix naive auto-update technique
   * (like its already-represented SUBA/SUBQ siblings), so an auto-updating
   * operand is declined instead of deferred-committed. */
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_AUTO_UPDATE = 62,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_IMMEDIATE_AUTO_UPDATE = 63,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_MISSING_FACT = 64,
  GENESIS_C4_LOWERING_DIMENSIONS_SUBTRACT_IMMEDIATE_MISSING_FACT = 65,
  /* SEG-007-T209: BCHG/BCLR/BSET share BTST's declined-auto-update shape --
   * this family also carries no deferred-address-commit contract. */
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CHANGE_AUTO_UPDATE = 66,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CLEAR_AUTO_UPDATE = 67,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_SET_AUTO_UPDATE = 68,
  /* SEG-007-T209: represented BCHG/BCLR/BSET with a statically foldable
   * memory destination and no retained resolver fact (write-side-only,
   * mirrors SUBQ/SUBI/CLR_MISSING_FACT, not BIT_TEST_MISSING_FACT's
   * read-side one). */
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CHANGE_MISSING_FACT = 69,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_CLEAR_MISSING_FACT = 70,
  GENESIS_C4_LOWERING_DIMENSIONS_BIT_SET_MISSING_FACT = 71,
  /* SEG-007-T220: MULS.W <ea>,Dn shares CMP's exact read-only-source,
   * fixed-Dn-destination shape (the compare family carries no
   * deferred-address-commit contract either). */
  GENESIS_C4_LOWERING_DIMENSIONS_MULS_AUTO_UPDATE = 72,
  GENESIS_C4_LOWERING_DIMENSIONS_MULS_MISSING_FACT = 73,
  /* SEG-153-T004: dimensions the C11 emitter already names (frontend.cpp, lowering dimension selection) but this header never
   * declared, so a generated stop site naming one failed to compile (reproduced: MULU missing-fact). Appended after the existing values so
   * no existing enumerator identity changes. MULU shares MULS's shape; DIVS/DIVU share the multiply family's retained literals; the last two
   * are the represented ADD-immediate and memory shift/rotate missing-fact shapes. */
  GENESIS_C4_LOWERING_DIMENSIONS_MULU_AUTO_UPDATE = 74,
  GENESIS_C4_LOWERING_DIMENSIONS_MULU_MISSING_FACT = 75,
  GENESIS_C4_LOWERING_DIMENSIONS_DIVS_AUTO_UPDATE = 76,
  GENESIS_C4_LOWERING_DIMENSIONS_DIVS_MISSING_FACT = 77,
  GENESIS_C4_LOWERING_DIMENSIONS_DIVU_AUTO_UPDATE = 78,
  GENESIS_C4_LOWERING_DIMENSIONS_DIVU_MISSING_FACT = 79,
  GENESIS_C4_LOWERING_DIMENSIONS_ADD_IMMEDIATE_MISSING_FACT = 80,
  GENESIS_C4_LOWERING_DIMENSIONS_SHIFT_ROTATE_MEMORY_MISSING_FACT = 81,
} GenesisC4LoweringDimensions;
typedef struct GenesisRuntimeStop {
  GenesisStopClass stop_class;
  GenesisDiagnosticCategory diagnostic_category;
  /* ADR 0015: this is selected by the generated stop site, not program metadata. */
  GenesisC4LoweringDimensions c4_lowering_dimensions;
  GenesisProvenance provenance;
} GenesisRuntimeStop;

/*
 * SEG-032-T005 (ADR 0072): the seam between the Genesis runtime (bus latches, M68K scheduler) and an attached Z80 machine
 * (z80_machine.c). Plain C: runtime.c includes no Z80 header. A hook returns 0, or non-zero with `*stop` filled (a typed stop).
 */
typedef enum GenesisZ80Event {
  GENESIS_Z80_EVENT_BUSREQ_ASSERT = 1,
  GENESIS_Z80_EVENT_BUSREQ_RELEASE = 2,
  GENESIS_Z80_EVENT_RESET_ASSERT = 3,
  GENESIS_Z80_EVENT_RESET_RELEASE = 4
} GenesisZ80Event;

typedef struct GenesisZ80Hooks {
  void *context;
  /* Run the Z80 up to guest time `master_ticks` (a no-op while it is not runnable). Called after every M68K retirement
   * (at the cadence above) and before any 68K access to Z80-domain state. */
  int (*run_to)(void *context, GenesisRuntime *runtime, uint64_t master_ticks, GenesisRuntimeStop *stop);
  /* A BUSREQ/RESET edge at `master_ticks` has been applied to the latches. `transition`: the Z80 just became runnable;
   * `epoch`: that transition happened while the Z80 was pristine (a new image epoch, ADR 0073); `written`: the 68K-written
   * hold-window bitmap (valid for the duration of the call). */
  int (*bus_event)(void *context, GenesisRuntime *runtime, GenesisZ80Event event, uint64_t master_ticks, int transition, int epoch,
                   const uint8_t *written, GenesisRuntimeStop *stop);
} GenesisZ80Hooks;

/*
 * SEG-032-T006 (ADR 0072): the sound devices both CPUs reach, attached by the program (genesis_audio.c). Plain C. A program without an
 * attached sound device accepts every supported PSG/YM2612 access and discards it (absent hardware, not an emulation of it).
 */
typedef struct GenesisAudioHooks {
  void *context;
  /* One PSG data-port byte at guest time `master_ticks`, from either CPU. 1 = accepted. */
  int (*psg_write)(void *context, GenesisRuntime *runtime, uint8_t value, uint64_t master_ticks);
  /* SEG-032-T007: the YM2612, reached by both CPUs. `port` 0..3 (part I address / data, part II address / data); a read returns the
   * status byte whatever the port. 1 = accepted. */
  int (*ym_read)(void *context, GenesisRuntime *runtime, uint32_t port, uint64_t master_ticks, uint8_t *value);
  int (*ym_write)(void *context, GenesisRuntime *runtime, uint32_t port, uint8_t value, uint64_t master_ticks);
  void (*ym_reset)(void *context, GenesisRuntime *runtime, uint64_t master_ticks);
  /* SEG-032-T009: optional (NULL = none). Called by the Z80 machine each time it has been synchronized to `master_ticks`, so the devices
   * can run to a time no access can still precede. Never changes device state beyond running it forward in time. */
  void (*sync)(void *context, GenesisRuntime *runtime, uint64_t master_ticks);
} GenesisAudioHooks;
typedef struct GenesisReportMetadata {
  GenesisCpuDimensions cpu_dimensions;
} GenesisReportMetadata;

typedef enum GenesisControlTransferKind {
  GENESIS_CONTINUE_AT_PC = 0,
  GENESIS_STOP = 1,
  GENESIS_COMPLETE = 2,
  /* SEG-007-T252 / ADR-0040: produced ONLY by genesis_runtime_run, when its
   * caller-supplied finite dispatch allowance is exhausted while the guest is
   * still GENESIS_CONTINUE_AT_PC. Disjoint from GENESIS_STOP: this is a
   * runner (host invocation policy) resource limit, never a guest semantic
   * stop, and never GENESIS_STOP_INSTRUCTION_BUDGET_EXHAUSTED. genesis_runtime_step
   * never produces this kind. */
  GENESIS_RUNNER_RESOURCE_LIMIT = 3,
} GenesisControlTransferKind;

typedef struct GenesisControlTransfer {
  GenesisControlTransferKind kind;
  uint32_t next_pc;
  /* Structurally meaningless/zeroed when kind == GENESIS_RUNNER_RESOURCE_LIMIT
   * (stop_class 0 is not a valid GenesisStopClass) -- a caller must switch on
   * `kind` first and never infer a guest stop from `stop` alone. */
  GenesisRuntimeStop stop;
  /* SEG-007-T252 / ADR-0040: meaningful only when kind == GENESIS_RUNNER_RESOURCE_LIMIT:
   * the deterministic count of guest dispatch steps genesis_runtime_run
   * actually took before its allowance was exhausted. Derived only from the
   * runner's own finite loop counter, never from any guest state, so
   * identical allowances on an identical fixture always report an identical
   * count. Zero for every other kind. */
  uint32_t runner_dispatch_count;
} GenesisControlTransfer;

typedef enum GenesisAccessResultKind {
  GENESIS_ACCESS_OK = 0,
  GENESIS_ACCESS_FAIL = 1,
} GenesisAccessResultKind;

/*
 * The only generated-runtime memory boundary.  `value` is read only after an
 * OK read and is consumed only on an OK write.  On failure neither it nor the
 * runtime is modified.  Addresses are MC68000 program addresses, never host
 * pointers.
 *
 * SEG-007-T091's sole, explicit, narrowly-scoped exception: a LONG write to
 * the VDP CONTROL port ($C00004) that fails after its first (high-word)
 * sub-write already succeeded leaves that sub-write's own already-committed
 * `GenesisVdpState` mutation in place -- see the block comment above
 * genesis_vdp_access (tools/genesis_startup_bridge_runtime.c) and the VDP
 * addendum to
 * docs/architecture/genesis-controller-io-startup-read-compatibility-policy.md
 * for the full citation and justification. No other selector in this file
 * departs from this general contract.
 */
#ifdef __cplusplus
extern "C" {
#endif

/* SEG-026-T001: nonzero iff `pc` (masked to the 24-bit bus, even) was recorded by the coverage observer. */
int genesis_execution_coverage_contains(const GenesisExecutionCoverage *coverage, uint32_t pc);

GenesisAccessResultKind genesis_route_access(GenesisRuntime *runtime, uint32_t address,
                                              GenesisAccessWidth width,
                                              GenesisAccessDirection direction,
                                              uint32_t *value,
                                              GenesisRuntimeStop *stop_out);

/* SEG-020-T003: same boundary with the caller-owned existing bus kind (stack
 * accesses); `genesis_route_access` itself is a DATA_READ/DATA_WRITE access. A
 * kind whose direction disagrees with `direction` fails closed like any invalid access. */
GenesisAccessResultKind genesis_route_access_bus(GenesisRuntime *runtime, GenesisBusKind bus_kind, uint32_t address,
                                                 GenesisAccessWidth width, GenesisAccessDirection direction,
                                                 uint32_t *value, GenesisRuntimeStop *stop_out);

/* SEG-021-T036: the DATA read of a read-before-write whose value is architecturally discarded (memory CLR, memory
 * Scc, memory MOVE from SR only). Identical to `genesis_route_access` (same bus kind, same recording, same stop)
 * except that a WORD or even-BYTE read of the write-only Z80 RESET register ($A11200) returns 0 and mutates nothing
 * (open bus on hardware: MacDonald hardware notes v0.8 section 1 note 4; GTO1 p. 76). `direction` must be READ. */
GenesisAccessResultKind genesis_route_access_discarded_read(GenesisRuntime *runtime, uint32_t address,
                                                            GenesisAccessWidth width,
                                                            GenesisAccessDirection direction, uint32_t *value,
                                                            GenesisRuntimeStop *stop_out);

/* Defensive finite-dispatch failure.  It never mutates the runtime. */
GenesisControlTransfer genesis_internal_dispatch_inconsistency_stop(GenesisRuntime *runtime);

typedef GenesisControlTransfer (*GenesisDispatchFunction)(GenesisRuntime *runtime);

/* Retires exactly one already-completed generated MC68000 instruction.  It is
 * the sole Genesis timing/admission seam; dispatch itself has no cadence. */
GenesisControlTransfer genesis_runtime_retire_m68k_instruction(GenesisRuntime *runtime,
                                                                uint32_t m68k_cycles,
                                                                uint32_t next_pc);

/* ADR 0417: the two inline paths generated code takes before the runtime calls above. Each either does exactly what the call would have done and returns 1, or changes nothing and returns
 * 0, and the caller then makes the full call. They hold no policy: an access or a boundary that is anything but plain memory / plain passage of time is left to the full path. */

/* Ends the quiet time: the next retirement takes the full path. For every change, outside the full retirement itself, of what an instruction boundary depends on. */
static inline void genesis_runtime_unquiet(GenesisRuntime *runtime) { runtime->quiet_until_ticks = 0U; }

/* The instruction boundary when nothing can happen at it: no scanline, no Z80 synchronization, no request to sample or admit before `quiet_until_ticks`. `runtime->pc` is already the
 * next instruction (the generated call passes it as `next_pc`). */
static inline int genesis_runtime_retire_quiet(GenesisRuntime *runtime, uint32_t m68k_cycles) {
  const uint64_t after = runtime->scheduler.master_ticks + (uint64_t)m68k_cycles * runtime->quiet_cycle_ticks;
  if (after >= runtime->quiet_until_ticks || m68k_cycles == 0U) return 0;
  runtime->scheduler.master_ticks = after;
  return 1;
}

/* A read of the generated cartridge image (the first owned region): 1 = done, 0 = not plain cartridge data. */
int genesis_direct_rom_read(const GenesisRuntime *runtime, uint32_t address, uint32_t bytes, uint32_t *value);

/* A data or stack read (`bytes` = 1, 2 or 4) of work RAM, any of its images, or the cartridge image. Never misaligned, never across an end. */
static inline int genesis_direct_read(const GenesisRuntime *runtime, uint32_t address, uint32_t bytes, uint32_t *value) {
  if (bytes != 1U && (address & 1U) != 0U) return 0;
  if (address - UINT32_C(0x00E00000) < UINT32_C(0x00200000)) {
    const uint32_t offset = address & UINT32_C(0xFFFF);
    const uint8_t *source = &runtime->work_ram[offset];
    if (offset + bytes > UINT32_C(0x10000)) return 0;
    *value = bytes == 1U ? source[0]
             : bytes == 2U ? ((uint32_t)source[0] << 8U) | source[1]
                           : ((uint32_t)source[0] << 24U) | ((uint32_t)source[1] << 16U) | ((uint32_t)source[2] << 8U) | source[3];
    return 1;
  }
  return address < UINT32_C(0x00400000) ? genesis_direct_rom_read(runtime, address, bytes, value) : 0;
}

/* A data or stack write of work RAM or any of its images. A program that records its effects takes the full path. */
static inline int genesis_direct_write(GenesisRuntime *runtime, uint32_t address, uint32_t bytes, uint32_t value) {
  const uint32_t offset = address & UINT32_C(0xFFFF);
  uint8_t *target = &runtime->work_ram[offset];
  if (address - UINT32_C(0x00E00000) >= UINT32_C(0x00200000) || (bytes != 1U && (address & 1U) != 0U) || offset + bytes > UINT32_C(0x10000) || runtime->m68k_checkpoint.enabled)
    return 0;
  if (bytes == 1U) {
    target[0] = (uint8_t)value;
  } else if (bytes == 2U) {
    target[0] = (uint8_t)(value >> 8U);
    target[1] = (uint8_t)value;
  } else {
    target[0] = (uint8_t)(value >> 24U);
    target[1] = (uint8_t)(value >> 16U);
    target[2] = (uint8_t)(value >> 8U);
    target[3] = (uint8_t)value;
  }
  return 1;
}

/* A block's ordinary exit. `stop` and `runner_dispatch_count` have no meaning for this kind; the stop's scalar fields are zero (no stop), its 640-byte provenance is not written. */
static inline GenesisControlTransfer genesis_continue_at_pc(const GenesisRuntime *runtime) {
  GenesisControlTransfer transfer;
  transfer.kind = GENESIS_CONTINUE_AT_PC;
  transfer.next_pc = runtime->pc;
  transfer.stop.stop_class = (GenesisStopClass)0;
  transfer.stop.diagnostic_category = (GenesisDiagnosticCategory)0;
  transfer.stop.c4_lowering_dimensions = GENESIS_C4_LOWERING_DIMENSIONS_NONE;
  transfer.runner_dispatch_count = 0U;
  return transfer;
}

/* The retirement of the last instruction of a compiled entry. */
static inline GenesisControlTransfer genesis_runtime_retire_and_continue(GenesisRuntime *runtime, uint32_t m68k_cycles) {
  if (genesis_runtime_retire_quiet(runtime, m68k_cycles)) return genesis_continue_at_pc(runtime);
  return genesis_runtime_retire_m68k_instruction(runtime, m68k_cycles, runtime->pc);
}

/* Retires the completed instruction and returns the required, non-NULL
 * GENESIS_STOP `pending_stop` after timing, device, and checkpoint accounting.
 * Invalid pending-stop input fails before any runtime mutation. Because no
 * represented instruction may consume `next_pc`, asynchronous IRQ admission
 * is deferred and remains pending rather than constructing an exception frame
 * around that PC. */
GenesisControlTransfer genesis_runtime_retire_m68k_instruction_before_stop(
    GenesisRuntime *runtime, uint32_t m68k_cycles, uint32_t next_pc,
    const GenesisControlTransfer *pending_stop);

/*
 * SEG-007-T252 / ADR-0040: the former SEG-007-T107 `genesis_note_loop_backedge`,
 * SEG-007-T211/ADR-0035 `genesis_note_loop_completion`, and SEG-007-T155/
 * ADR-0017 `genesis_note_data_progress` watchdog-progress-note APIs have been
 * removed along with the generated-runtime progress watchdog they fed.
 * Termination/progress policy is now the runner's alone (see
 * genesis_runtime_run below).
 */

/*
 * SEG-007-T124 / ADR-0009 (docs/decisions/0009-computed-indirect-control-
 * flow-target-resolution.md): the one shared runtime membership guard for a
 * proven, finite computed/indirect control-flow target set. Generated code
 * evaluates a computed control EA from architectural registers, then calls
 * this to check the result against exactly the sorted candidate array C4
 * already validated for that source instruction -- it performs no lookup,
 * decode, or fetch of any target instruction or image byte, and it selects
 * no dispatch target itself; a nonzero result only tells the caller it may
 * proceed to set `runtime->pc` (and, for a call, push the continuation)
 * before the existing generated dispatcher takes over on the next drive
 * iteration. `targets` is never NULL when `count` is nonzero.
 */
int m68k_indirect_target_member(const uint32_t *targets, uint32_t count, uint32_t value);
/* SEG-007-T174 / ADR-0024: Tier 2's own shared-array membership test against
   the generation-time EmittedCodeAddressSet. The caller-supplied array is
   generated in strictly ascending sorted order (see
   libs/codegen/c11/src/frontend.cpp's `emitted_code_address_set` construction), so
   this performs a binary search rather than m68k_indirect_target_member's
   linear scan -- the shared set may be large (every emitted block entry in
   the whole generation), unlike a per-site Tier-1 candidate array, which
   stays small. Never reads or decodes the source image; it only ever
   compares one already-computed integer against a compiled-in address
   table. */
int m68k_emitted_code_address_member(const uint32_t *addresses, uint32_t count, uint32_t value);

/*
 * SEG-007-T252 / ADR-0040: the guest-owned runtime step/boundary contract.
 * Runs only a generated finite dispatcher for exactly one dispatch step; it
 * never fetches target bytes and carries no notion of "no progress". See the
 * definition in runtime.c for the exact ordering of the VDP DMA drain,
 * dispatch() call, checkpoint-class observation, and VBlank/IRQ6 scheduler
 * tick + admission it performs.
 */
GenesisControlTransfer genesis_runtime_step(GenesisRuntime *runtime, GenesisDispatchFunction dispatch);

/*
 * SEG-032-T004 (ADR 0072): the YM2612 / PSG port seam shared by both CPUs. `port` is the YM2612 address-decoded port 0..3
 * (part I address, part I data, part II address, part II data); `master_ticks` is the access time. Return 1 when the access is
 * supported, 0 for an unsupported shape (the caller raises the typed stop). The bodies forward to the attached sound devices
 * (`audio_hooks`, SEG-032-T006/T007); without a device a read returns 0 and a write is accepted and discarded (absent hardware).
 */
int genesis_ym2612_port_read(GenesisRuntime *runtime, uint32_t port, uint64_t master_ticks, uint8_t *value);
int genesis_ym2612_port_write(GenesisRuntime *runtime, uint32_t port, uint8_t value, uint64_t master_ticks);
int genesis_psg_port_write(GenesisRuntime *runtime, uint8_t value, uint64_t master_ticks);
/* The Z80 /RESET line resets the YM2612 on assertion and release (contract section 4). */
void genesis_ym2612_port_reset(GenesisRuntime *runtime, uint64_t master_ticks);

/*
 * SEG-007-T252 / ADR-0040: the runner-owned finite dispatch allowance --
 * this project's ONLY generated-execution repetition mechanism now that the
 * generated-runtime progress watchdog (formerly genesis_runtime_drive, ADR-
 * 0007/0016/0017/0018/0019/0035) has been retired. Calls genesis_runtime_step
 * up to `dispatch_allowance` times (an overflow-safe upper bound: never
 * wraps, even when `dispatch_allowance == UINT32_MAX`), returning immediately
 * on any genuine guest GENESIS_STOP/GENESIS_COMPLETE. If the allowance is
 * exhausted while the guest is still GENESIS_CONTINUE_AT_PC, this returns the
 * new, disjoint GENESIS_RUNNER_RESOURCE_LIMIT outcome -- a host resource
 * limit, never a guest semantic stop, and never
 * GENESIS_STOP_INSTRUCTION_BUDGET_EXHAUSTED. `dispatch_allowance == 0` is
 * rejected the same way the former `dispatch_budget == 0` case was. This
 * translation unit contains no wall-clock read or sleep of any kind:
 * headless/automated execution is full-speed by construction.
 */
GenesisControlTransfer genesis_runtime_run(GenesisRuntime *runtime, GenesisDispatchFunction dispatch,
                                           uint32_t dispatch_allowance);

/* ADR 0098: bind the generated SRAM config and its bounded storage and give the SRAM its deterministic power-on contents. */
void genesis_cartridge_sram_install(GenesisRuntime *runtime, const GenesisCartridgeSramConfig *config, uint8_t *storage);
/* SEG-011-T004: sets the host-supplied player-1 pad state (GENESIS_PAD_* mask, 1 == pressed). */
void genesis_runtime_set_pad1(GenesisRuntime *runtime, uint16_t mask);
/* SEG-055: Player 2 input (GENESIS_PAD_* mask); port 2 reads released when never set. */
void genesis_runtime_set_pad2(GenesisRuntime *runtime, uint16_t mask);
/* SEG-153-T056: stage a host pad sample; it becomes the guest-visible pad at the next virtual-frame onset (at once before the guest has run). A host that samples between runner slices (the viewer) uses these. */
void genesis_runtime_stage_pad1(GenesisRuntime *runtime, uint16_t mask);
void genesis_runtime_stage_pad2(GenesisRuntime *runtime, uint16_t mask);

/* ADR 0426: the word the guest reads while a mod drives a port: the mod's eight buttons plus the physical pad's X, Y, Z and Mode. */
static inline uint16_t genesis_mod_pad_word(uint32_t mod_buttons, uint16_t physical) {
  return (uint16_t)((mod_buttons & GENESIS_PAD_THREE_BUTTON_MASK) | (physical & GENESIS_PAD_EXTRA_MASK));
}
/* ADR 0426: plugs a pad into port 0 or 1. Allowed at any time, like a cable: a changed port starts with its counter at zero. Returns 0, or -1 for a bad
   port or type and while a session holds the pads. */
int genesis_runtime_set_pad_type(GenesisRuntime *runtime, unsigned port, GenesisPadType type);
/* The pad a game's own header asks for: six-button when the 16-byte device support field (image offset 0x190) contains '6', otherwise three-button (also for NULL). */
GenesisPadType genesis_pad_type_from_support_field(const uint8_t *field);
/* The same for the cartridge this runtime owns; three-button when the runtime does not hold the header's bytes. */
GenesisPadType genesis_runtime_game_pad_type(const GenesisRuntime *runtime);
/* Parses "auto", "3" or "6", or one of them per port ("6,3"). Returns 0, or -1 with `choice` untouched. */
int genesis_pad_choice_parse(const char *text, GenesisPadChoice choice[2]);

/* SEG-055: console region selection. `profile` is a SegarecompGenesisRegionProfile value (0 USA NTSC, 1 Japan NTSC,
 * 2 Europe PAL). Returns 0, or -1 (unchanged) for an unknown profile or once the guest has started executing. The PAL
 * profile is accepted and executes: it only changes the version-register value the guest reads (0xE0); the machine still runs
 * the 60 Hz NTSC schedule (50 Hz timing is not implemented), see segarecomp_genesis_region_runtime_hz / _hardware_hz. */
int genesis_runtime_set_region(GenesisRuntime *runtime, unsigned profile);
/* SEG-055: applies the run configuration the runner owns (the console region from SEGARECOMP_GENESIS_REGION and
   SEGARECOMP_GENESIS_HINT, neither read when the host already set the region; the pads from SEGARECOMP_GENESIS_PADS (ADR 0426), unless the host plugged them in; and, independently of the region,
   SEGARECOMP_GENESIS_ROM_WRITES=strict, ADR 0354) exactly once before the first guest step, and refuses a non-selectable (unknown) region. Returns 0, or 1 with
   `*refusal` set to the typed stop. Every program that steps the runtime without genesis_runtime_run (the build-time materialization
   pass) calls it so that it observes the same console the product will run. */
int genesis_runtime_configure_run(GenesisRuntime *runtime, GenesisControlTransfer *refusal);
/* SEG-055: H-interrupt policy for an enabled interrupt with no resolved handler: strict != 0 stops fail-closed, otherwise
 * (the default) the request is counted in raster.hint_undelivered and dropped. Same once-before-the-first-step rule as the
 * region; also selectable with SEGARECOMP_GENESIS_HINT=strict|skip. Returns 0, or -1 once the guest has started. */
int genesis_runtime_set_hint_strict(GenesisRuntime *runtime, unsigned strict);
/* SEG-153-T079 (ADR 0354): cartridge-ROM write policy: strict != 0 stops a runtime write to plain cartridge ROM fail-closed with
 * rom_write_prohibited; otherwise (the default, the hardware behaviour) it is discarded and counted in rom_writes_discarded. Same
 * once-before-the-first-step rule as the region; also selectable with SEGARECOMP_GENESIS_ROM_WRITES=strict. Returns 0, or -1 once
 * the guest has started. */
int genesis_runtime_set_rom_write_strict(GenesisRuntime *runtime, unsigned strict);
/* SEG-055: writes one `RUNTIME_NOTES {...}` line to `stream` when the run used a non-default console region, dropped
 * H-interrupts or rejected frames (nothing otherwise), so a host can surface what the run could not honor. The line states both
 * `runtime_hz` (what this machine executed, always 60) and `hardware_hz` (what that region's real console runs: 50 for Europe PAL),
 * so a PAL run is never read as 50 Hz-accurate. */
void genesis_runtime_write_notes(const GenesisRuntime *runtime, uint64_t frame_render_rejections,
                                 uint64_t vram_journal_overflows, FILE *stream);
/* Parses "usa"/"us"/"ntsc-u", "japan"/"jp"/"ntsc-j", "europe"/"eu"/"pal" (case-insensitive). 0 on success, -1 otherwise. */
int genesis_region_profile_from_name(const char *name, unsigned *profile_out);
/* The stable lowercase name of a profile ("usa", "japan", "europe"), or "invalid". */
const char *genesis_region_profile_name(unsigned profile);

/*
 * SEG-007-T047 / ADR-0020 §9: RTE restoration, consuming exactly the six-byte
 * basic MC68000 exception frame constructed by interrupt admission or a
 * supported synchronous exception. Reads the saved SR from address `SP` and
 * the saved PC from `SP+2` through genesis_route_access (both routed reads), validates BOTH reads
 * succeed, then commits `sr`, `pc`, and `a[7] += 6` together atomically. If
 * either routed read fails, returns 0 with `*stop_out` set and leaves `sr`,
 * `pc`, and `a[7]` completely unmodified. On success returns 1 and writes the
 * restored PC to `*restored_pc_out`. Only a returned IRQ6 frame arms the
 * project-only synthetic IRQ6 admission grace; synchronous exception returns
 * do not touch scheduler state. It performs no target-opcode fetch/decode and
 * selects no dispatch target itself.
 */
int genesis_exception_return(GenesisRuntime *runtime, uint32_t *restored_pc_out,
                             GenesisRuntimeStop *stop_out);

/*
 * SEG-007-T222 / ADR-0037: the synchronous, unmasked, never-scheduled
 * divide-by-zero (vector 5) CPU exception raise, called directly from
 * generated DIVS.W/DIVU.W lowering when the divisor is zero. Reuses ADR-0020
 * §7/§8's exception-frame construction (the same shared helper IRQ6 admission
 * uses) with `fault_pc` (the instruction immediately following the faulting
 * DIVS.W/DIVU.W) as the pushed return PC. NOT gated by the SR interrupt mask,
 * never admits an interrupt, and does not consume/arm any IRQ6 admission-grace or
 * watchdog progress-credit state. Fails closed (returns 0, `*stop_out` set)
 * if no build-resolved handler is installed
 * (`divide_by_zero_handler_present == 0`) or the frame cannot be constructed;
 * on success returns 1 and writes the resolved handler entry to
 * `*handler_pc_out`. Performs no target-opcode fetch/decode.
 */
/*
 * SEG-021-T022 (applies to the three synchronous raises below): `entry_cycles` is
 * the CPU-owned exception-processing time of the raising instruction (the
 * MC68000 exception-processing table, + the word EA cell for vectors 5 and 6),
 * a build-time fact supplied by the generated lowering. After the entry
 * commits it advances the deterministic scheduler exactly like a retirement
 * does (ADR 0041), without admitting an interrupt at that boundary (a pending
 * request is admitted at the next retirement boundary, as before). 0 fails
 * closed with GENESIS_DIAG_UNACCOUNTED_INSTRUCTION_TIMING before any change.
 */
int genesis_raise_divide_by_zero(GenesisRuntime *runtime, uint32_t fault_pc, uint32_t entry_cycles,
                                 uint32_t *handler_pc_out, GenesisRuntimeStop *stop_out);

/*
 * SEG-021-T018 / ADR 0043 §3/§5: privilege violation (vector 8), called from
 * the generated lowering of a privileged instruction (MOVE to SR, ANDI/ORI/EORI
 * to SR, MOVE USP, RTE) when SR.S = 0, before any part of that instruction
 * executes. `fault_pc` is the privileged instruction's own address (the
 * stacked PC). The frame goes on the SSP through the M68K-owned exception core
 * (the USP moves to the inactive slot). Fails closed (returns 0, `*stop_out`
 * set, nothing changed) if no build-resolved handler is installed or the frame
 * cannot be constructed; on success returns 1 and writes the handler entry to
 * `*handler_pc_out`. Performs no target-opcode fetch/decode.
 */
int genesis_raise_privilege_violation(GenesisRuntime *runtime, uint32_t fault_pc, uint32_t entry_cycles,
                                      uint32_t *handler_pc_out, GenesisRuntimeStop *stop_out);

/*
 * SEG-021-T019 / ADR 0043 §3/§5: a software exception, called from the
 * generated lowering of TRAP #n (vector 32 + n), TRAPV with V = 1 (7), CHK.W
 * out of bounds (6), ILLEGAL and every other architecturally illegal
 * operation word (4) and line 1010/1111 (10/11). `vector` and `stacked_pc`
 * are build-time facts of the lowered instruction (the next instruction for
 * TRAP/TRAPV/CHK, the instruction itself otherwise). The frame goes on the SSP
 * through the M68K-owned exception core. Fails closed (returns 0, `*stop_out`
 * set, nothing changed) for a vector outside that set, an uninstalled handler
 * or a frame that cannot be constructed; on success returns 1 and writes the
 * handler entry to `*handler_pc_out`. Performs no target-opcode fetch/decode.
 */
int genesis_raise_software_exception(GenesisRuntime *runtime, uint32_t vector, uint32_t stacked_pc,
                                     uint32_t entry_cycles, uint32_t *handler_pc_out, GenesisRuntimeStop *stop_out);

/*
 * SEG-021-T020 / ADR 0043 §7: called by the generated lowering of STOP #imm
 * after its privilege check, SR load and PC advance. Marks the CPU stopped;
 * the instruction then retires normally and the retirement boundary (the
 * machine scheduler, ADR 0041) keeps advancing virtual time until an
 * interrupt is accepted -- stacking the instruction after STOP -- or ends the
 * run with GENESIS_DIAG_STOPPED_WITHOUT_WAKE_SOURCE when no interrupt this
 * machine can raise could ever be accepted. Performs no target-opcode
 * fetch/decode.
 */
void genesis_m68k_enter_stopped_state(GenesisRuntime *runtime);

/*
 * SEG-021-T019 / ADR 0043 §5: RTR (unprivileged) through the M68K-owned
 * frame-return core: reads the CCR word at the active SP and the PC long at
 * SP+2, then commits CCR (X/N/Z/V/C only), PC and SP += 6 together. A failed
 * routed read commits nothing (returns 0, `*stop_out` set); on success
 * returns 1 and writes the restored PC to `*restored_pc_out`.
 */
int genesis_return_restore_condition_codes(GenesisRuntime *runtime, uint32_t *restored_pc_out,
                                           GenesisRuntimeStop *stop_out);

/* Returns 1 only after the contract's checkpoint observation condition holds.
 * It is a pure snapshot: caller-owned identity/transaction data is copied,
 * and the runtime is never modified. `frame_producer` may be NULL (frame
 * stays at its never-rendered `{0}` value, exactly as before SEG-007-T050);
 * when non-NULL it is called exactly once, after the stable-frame gate,
 * against the just-copied persistent VDP state -- see
 * GenesisFrameProducerFunction above and this function's own definition. A
 * renderer failure (`frame_producer` returning nonzero) does not fail this
 * whole extraction; every other evidence category remains valid. */
int genesis_extract_checkpoint_evidence(const GenesisRuntime *runtime,
                                        const GenesisCheckpointIdentity *identity,
                                        const GenesisTransactionEvidence *transaction,
                                        GenesisFrameProducerFunction frame_producer,
                                        GenesisCheckpointEvidenceBundle *bundle_out);

/* Emits only §18's committable fields; it never writes bundle digests or raw
 * CPU/device/RAM/transaction/frame/options values. */
int genesis_write_checkpoint_evidence_summary(const GenesisCheckpointEvidenceBundle *bundle,
                                              const GenesisCheckpointEvidenceSummary *summary);

/* SEG-007-T050 add-on: exposes the single "is this GenesisFrameArtifact a
 * genuinely produced frame, not the never-rendered `{0}` sentinel" predicate
 * (defined in runtime.c) so other translation units (e.g.
 * platforms/genesis/runtime/frame_export.c) can reuse it exactly rather than
 * duplicating a second, potentially divergent all-zero-digest check. Returns
 * nonzero if `frame->frame_digest` is not all-zero bytes, or if the artifact was produced digest-free (`digest_omitted`, SEG-127-T003). `frame` must be
 * non-NULL; this function performs no NULL check of its own (callers already
 * NULL-check the enclosing artifact/bundle before reaching this predicate). */
int genesis_frame_artifact_is_populated(const GenesisFrameArtifact *frame);

/* Canonical sanitized wire report used by generated bridge mains. */
int genesis_write_sanitized_report(const GenesisControlTransfer *result,
                                    const char *rom_sha256,
                                    const GenesisReportMetadata *metadata);
int genesis_write_full_report(FILE *output, const GenesisRuntime *runtime,
                               const GenesisControlTransfer *result, const char *rom_sha256,
                               const GenesisReportMetadata *metadata);

/* SEG-007-T252 / ADR-0040 correction: NOT part of the stable/required
 * full-report or sanitized-report schema, and NOT part of the wire ABI --
 * local-diagnostic-use only. The only permitted caller is the generated
 * bridge's dedicated `--ephemeral-report-fd` argv path (see
 * libs/codegen/c11/src/genesis.cpp); it must never be wired to any
 * `--full-report-path`/`--full-report-fd` consumer. See the field's own doc
 * comment on `GenesisRuntime.recent_pc_history` above for the diagnostic
 * convention this writer serializes.
 */
int genesis_write_ephemeral_pc_history(FILE *output, const GenesisRuntime *runtime,
                                       const GenesisControlTransfer *result);

/* SEG-020-T003: projects up to GENESIS_RECENT_PC_HISTORY_CAPACITY most recent
 * DISPATCH PCs from the single typed ring, oldest -> newest; returns the count. */
uint32_t genesis_recent_pc_history_project(const GenesisRuntime *runtime,
                                           uint32_t out[GENESIS_RECENT_PC_HISTORY_CAPACITY]);

/* SEG-020-T003: retire one instruction and, when detail history is enabled,
 * record RETIRED (`retired_pc` -> `next_pc`) plus a TRANSFER event when
 * `transfer_kind != NONE` and `next_pc != fallthrough_pc`. `retired_pc` and
 * `fallthrough_pc` are generation-time constants, never decoded at runtime. */
GenesisControlTransfer genesis_runtime_retire_m68k_instruction_at(GenesisRuntime *runtime, uint32_t retired_pc,
                                                                  uint32_t fallthrough_pc,
                                                                  GenesisHistoryTransferKind transfer_kind,
                                                                  uint32_t m68k_cycles, uint32_t next_pc);
GenesisControlTransfer genesis_runtime_retire_m68k_instruction_at_before_stop(
    GenesisRuntime *runtime, uint32_t retired_pc, uint32_t fallthrough_pc,
    GenesisHistoryTransferKind transfer_kind, uint32_t m68k_cycles, uint32_t next_pc,
    const GenesisControlTransfer *pending_stop);

/* SEG-020-T004: last completed boundary's compact digest; 0 when none. */
uint64_t genesis_m68k_checkpoint_digest(const GenesisRuntime *runtime);
/* Two boundaries are equal iff both are valid, neither is unsupported for
 * comparison, and digests plus all fields agree. */
GenesisM68kCheckpointComparison genesis_m68k_checkpoint_compare(const GenesisM68kCheckpoint *a,
                                                                const GenesisM68kCheckpoint *b);
/* Field-level detail of the last boundary as one JSON line (ephemeral, on request). */
int genesis_m68k_checkpoint_write_detail(FILE *output, const GenesisRuntime *runtime);

/* SEG-020-T006. Compare two device checkpoints. Events are compared before state so that a
 * device command difference is reported as such; `*component_out` (may be NULL) receives the
 * first differing component name ("events" or a component digest name). */
GenesisDeviceCheckpointComparison genesis_device_checkpoint_compare(const GenesisDeviceCheckpoint *a,
                                                                    const GenesisDeviceCheckpoint *b,
                                                                    const char **component_out);
const char *genesis_device_component_name(unsigned index);
/* Last boundary as one JSON line {"device_checkpoint":...} (ephemeral, on request). */
int genesis_device_checkpoint_write_detail(FILE *output, const GenesisRuntime *runtime);

#ifdef __cplusplus
}
#endif

#endif
