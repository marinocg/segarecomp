#ifndef SEGARECOMP_RUNTIME_SEGA_CD_SCD_NATIVE_ABI_H
#define SEGARECOMP_RUNTIME_SEGA_CD_SCD_NATIVE_ABI_H

/* SEG-154 (ADR 0366): the native Sega CD firmware's entry ABI, shared by the C runtime (scd_native.c) and the C++ emitter (bios_profile.cpp).
 * Valid C11 and C++; constants and pure functions only.
 *
 * The native firmware is host C11 operating on guest-visible state (the model of ADR 0291's native GEMS driver): no firmware instruction is
 * recompiled, interpreted or emulated. Guest code reaches it the way it reaches any firmware, through documented addresses: the main vector table
 * and boot-ROM library of a project-built ROM shape at main $000000, the main JMP-slot page at $FFFD00, the sub vectors at PRG RAM $000000 and the
 * documented sub jump table at $5F0A-$5FFF. Every such path ends at a NATIVE ENTRY: an even address whose live guest bytes are the entry's marker,
 *
 *     $4A $FC  <service id, big-endian word>        (ILLEGAL, then the service word; 4 bytes)
 *
 * The scheduler runs the native step of an entry only while the live bytes at the PC equal its marker; anything else at that address reaches the
 * generated dispatch exactly as before (a typed entry_not_compiled / code_bytes_mismatch stop). Entries are listed in a constant table of runs
 * sorted by (processor, address): a run is `count` entries at a 4-byte stride whose services are consecutive. Nothing here describes guest code:
 * no guest byte at an entry is ever decoded. */

#include <stdint.h>

#define SCD_NATIVE_ABI_VERSION 1U
/* The one version of the firmware. Every other statement of it is derived (the ROM shape's serial field, status, --describe, the identity) or checked against
 * it (abi/inventory.json, by tools/sega_cd_firmware_report.py check). */
#define SCD_NATIVE_VERSION_MAJOR 0
#define SCD_NATIVE_VERSION_MINOR 13
#define SCD_NATIVE_VERSION_PATCH 0
#define SCD_NATIVE_TEXT_(x) #x
#define SCD_NATIVE_TEXT(x) SCD_NATIVE_TEXT_(x)
#define SCD_NATIVE_IMPLEMENTATION_VERSION \
  SCD_NATIVE_TEXT(SCD_NATIVE_VERSION_MAJOR) "." SCD_NATIVE_TEXT(SCD_NATIVE_VERSION_MINOR) "." SCD_NATIVE_TEXT(SCD_NATIVE_VERSION_PATCH)

/* SEG-154-T009 (ADR 0371): the compatibility profiles, the one table of them (the C++ side, firmware_profiles.cpp, is built from it). A program names exactly one; what a profile says is data here,
 * never a branch on its name. The order is the rule for a disc that names several regions: the first entry whose region the disc has. A region's Model 1 comes before its Model 2, so Model 2 is only
 * ever chosen by name. */
enum { SCD_NATIVE_REGION_JAPAN = 0, SCD_NATIVE_REGION_USA = 1, SCD_NATIVE_REGION_EUROPE = 2 };
typedef struct ScdNativeProfile {
  const char *id;              /* also in the ROM shape, upper case, at $1A0 (at most 16 characters) */
  uint8_t region;              /* SCD_NATIVE_REGION_*: the territory bits of $A10001 */
  uint8_t model;               /* 1 or 2 */
  uint8_t pal;                 /* 1: the 50 Hz machine (313 lines, 53.203424 MHz); 0: NTSC */
  uint8_t vdp_register3;       /* the default window table register; the library's tables follow it */
  uint8_t clears_window_table; /* CLEAR_TABLES also clears the window table */
  uint8_t vint_raises_ifl2;    /* what main's level-6 slot does until a program installs its own */
  uint8_t sub_waits_in_stop;   /* the sub kernel loop's wait for level 2 sleeps in STOP (_WAITVSYNC spins in every profile). 0: it spins too, so main's bus request is always granted (a STOPped sub reads SBRQ 0, contract section 6): the Japanese security block asks for the bus right after the boot */
  uint8_t sub_flag_at_start; /* the sub's communication flag byte as the program finds it, from the SP's init on (ADR 0370 section 7) */
} ScdNativeProfile;
static const ScdNativeProfile scd_native_profiles[] = {
    {"us-model1", SCD_NATIVE_REGION_USA, 1U, 0U, 0x34U, 0U, 1U, 1U, 0x00U},
    {"us-model2", SCD_NATIVE_REGION_USA, 2U, 0U, 0x28U, 1U, 1U, 1U, 0x0FU},
    {"jp-model1", SCD_NATIVE_REGION_JAPAN, 1U, 0U, 0x28U, 1U, 0U, 0U, 0x00U},
    {"jp-model2", SCD_NATIVE_REGION_JAPAN, 2U, 0U, 0x28U, 1U, 0U, 0U, 0x00U},
    {"eu-model1", SCD_NATIVE_REGION_EUROPE, 1U, 1U, 0x34U, 0U, 1U, 1U, 0x00U},
    {"eu-model2", SCD_NATIVE_REGION_EUROPE, 2U, 1U, 0x28U, 1U, 1U, 1U, 0x00U},
};
#define SCD_NATIVE_PROFILE_COUNT (sizeof scd_native_profiles / sizeof scd_native_profiles[0])

/* The profile of that name, or NULL. */
static inline const ScdNativeProfile *scd_native_profile_named(const char *id) {
  uint32_t i, k;
  if (id == 0) return 0;
  for (i = 0U; i < (uint32_t)SCD_NATIVE_PROFILE_COUNT; ++i) {
    const char *have = scd_native_profiles[i].id;
    for (k = 0U; have[k] != '\0' && have[k] == id[k]; ++k) {}
    if (have[k] == id[k]) return &scd_native_profiles[i];
  }
  return 0;
}

/* The Z80 program the native main reset starts (DI; HALT): a constant, so the build compiles it into the first program (no discovery round). */
#define SCD_NATIVE_Z80_IDLE0 0xF3U
#define SCD_NATIVE_Z80_IDLE1 0x76U
#define SCD_NATIVE_MARKER_OPCODE 0x4AFCU
#define SCD_NATIVE_MARKER_BYTES 4U

/* Main ROM shape (m->bios of a native program; built by scd_native_rom_build, never a file). */
#define SCD_NATIVE_ROM_BYTES 0x1000U
#define SCD_NATIVE_MAIN_STACK_TOP 0xFFFD00U
#define SCD_NATIVE_MAIN_LIBRARY 0x000280U        /* boot-ROM library: 73 entries of 4 bytes, $280-$3A3 */
#define SCD_NATIVE_MAIN_LIBRARY_COUNT 73U
#define SCD_NATIVE_MAIN_SEGA_LOGO 0x000364U      /* startup presentation entry the disc's own security block calls: native, shows no Sega material, returns (ADR 0366 2.7) */
#define SCD_NATIVE_MAIN_LIBRARY_FRAME 12U        /* bytes of a multi-step library call's progress frame on the guest stack (ADR 0366 2.11) ... */
#define SCD_NATIVE_MAIN_LIBRARY_LONG_FRAME 32U   /* ... and of a decompressor's (ADR 0369) */
#define SCD_NATIVE_MAIN_FIXED 0x000400U          /* the main firmware's own entries */
#define SCD_NATIVE_MAIN_SLOT_PAGE 0xFFFD00U      /* documented main JMP-slot page: 30 slots of 6 bytes, $FFFD00-$FFFDB3 */
#define SCD_NATIVE_MAIN_SLOT_COUNT 30U
#define SCD_NATIVE_MAIN_LEVEL6_SLOT 0xFFFD06U
#define SCD_NATIVE_MAIN_LEVEL4_SLOT 0xFFFD0CU
#define SCD_NATIVE_MAIN_LEVEL2_SLOT 0xFFFD12U
#define SCD_NATIVE_MAIN_TRAP00_SLOT 0xFFFD18U
#define SCD_NATIVE_MAIN_CHKERR_SLOT 0xFFFD78U    /* CHK; then address error and illegal instruction, zero divide, TRAPV, line A, line F, privilege, trace (ADR 0370) */
#define SCD_NATIVE_MAIN_VINT_EX_SLOT 0xFFFDA8U
#define SCD_NATIVE_MAIN_BURAM_SLOT 0xFFFDAEU     /* _mburam: the backup RAM cartridge's service (ADR 0372) */
#define SCD_NATIVE_MAIN_VDP_CACHE 0xFFFDB4U      /* one word per VDP register 0-18 (the last $8rvv written) */
#define SCD_NATIVE_MAIN_VINT_COUNT 0xFFFE27U     /* frame counter byte VBLANK_HANDLER increments */
#define SCD_NATIVE_MAIN_PLANE_WIDTH 0xFFFE2EU     /* bytes of a nametable row, 128 from the start */
#define SCD_NATIVE_MAIN_IP_STACK UINT32_C(0xFFFFFCFC) /* A7 at the IP's entry, with a return address there */
#define SCD_NATIVE_MAIN_IP_BASE 0xFF0000U
#define SCD_NATIVE_PRG_WRITE_PROTECT 0x2AU       /* $A12002 as the originals leave it: sub writes below WP * $200 = $5400 of PRG RAM are ignored (ADR 0370 section 7); the same in every profile */

/* Sub PRG RAM page (written by the native main reset through the PRG-RAM window, like any firmware placing its sub program). */
#define SCD_NATIVE_SUB_STACK_TOP 0x5E80U
#define SCD_NATIVE_SUB_FIXED 0x000400U           /* the marker block: every sub native entry (below the documented ABI page) */
#define SCD_NATIVE_SUB_CDSTAT 0x5E80U
#define SCD_NATIVE_SUB_BOOTSTAT 0x5EA0U
#define SCD_NATIVE_SUB_INT2FLAG 0x5EA4U
#define SCD_NATIVE_SUB_USERMODE 0x5EA6U
#define SCD_NATIVE_SUB_SLOT_PAGE 0x5F0AU         /* documented sub jump table: 41 JMP abs.L slots, $5F0A-$5FFF */
#define SCD_NATIVE_SUB_SLOT_COUNT 41U
#define SCD_NATIVE_SUB_SETJMPTBL 0x5F0AU
#define SCD_NATIVE_SUB_WAITVSYNC 0x5F10U
#define SCD_NATIVE_SUB_BURAM 0x5F16U
#define SCD_NATIVE_SUB_CDBOOT 0x5F1CU
#define SCD_NATIVE_SUB_CDBIOS 0x5F22U
#define SCD_NATIVE_SUB_USERCALL0 0x5F28U
#define SCD_NATIVE_SUB_USERCALL1 0x5F2EU
#define SCD_NATIVE_SUB_USERCALL2 0x5F34U
#define SCD_NATIVE_SUB_USERCALL3 0x5F3AU
#define SCD_NATIVE_SUB_ADRERR 0x5F40U            /* _ADRERR.._NOCOD1, 9 slots */
#define SCD_NATIVE_SUB_LEVEL1 0x5F76U            /* _LEVEL1.._LEVEL7 */
#define SCD_NATIVE_SUB_TRAP00 0x5FA0U            /* _TRAP00.._TRAP15 */
#define SCD_NATIVE_SUB_SP_BASE 0x6000U

/* Services. Ids are consecutive within each run below (the run's stride is 4 bytes of address). */
enum {
  SCD_NSVC_NONE = 0,
  /* main fixed run, $400.. */
  SCD_NSVC_M_RESET = 0x0100,       /* power-on bootstrap (one state machine; the PC stays here until the IP is entered) */
  SCD_NSVC_M_VINT,                 /* default V-INT: IFL2 to the sub */
  SCD_NSVC_M_RTS,
  SCD_NSVC_M_RTE,
  SCD_NSVC_M_UNEXPECTED,           /* an exception without a documented slot: firmware fault (unexpected exception) */
  SCD_NSVC_M_SLOT_FAULT0,          /* .. +29: the default target of each main slot that has no default handler */
  SCD_NSVC_M_LIB_STEP = SCD_NSVC_M_SLOT_FAULT0 + 30, /* continuation of a multi-step boot-ROM library call: its next step (slice 3) */
  SCD_NSVC_M_VBLANK_COMM,          /* VBLANK_HANDLER: waiting for the sub's answer to the COMM exchange (ADR 0369) */
  SCD_NSVC_M_VBLANK_WORK,          /* ... its copies and the user's hook */
  SCD_NSVC_M_VBLANK_RET,           /* ... the pads, and the return */
  SCD_NSVC_M_ENTITY_RET,           /* PROCESS_ENTITIES: after an entity's routine (ADR 0370) */
  SCD_NSVC_M_ENTITY_MORE,          /* ... more empty entities */
  SCD_NSVC_M_BURAM,                /* _mburam (ADR 0372) */
  SCD_NSVC_M_BURAM_STEP,           /* ... continuation of a call: its next step */
  SCD_NSVC_M_FIXED_END,
  /* main library run, $280.. */
  SCD_NSVC_M_LIB0 = 0x0180,        /* .. +72 */
  SCD_NSVC_M_LIB_END = SCD_NSVC_M_LIB0 + 73,
  /* sub fixed run, $400.. */
  SCD_NSVC_S_RESET = 0x0200,       /* sub bootstrap: disc boot through the CDD/CDC devices, SP placement, usercall install, usercall 0 */
  SCD_NSVC_S_SETJMPTBL,
  SCD_NSVC_S_WAITVSYNC,
  SCD_NSVC_S_WAITVSYNC_WAIT,       /* continuation: the level-2 count changed? */
  SCD_NSVC_S_BURAM,
  SCD_NSVC_S_CDBOOT,
  SCD_NSVC_S_CDBIOS,
  SCD_NSVC_S_USERCALL_DEFAULT,     /* RTS */
  SCD_NSVC_S_USERCALL3_ABSENT,
  SCD_NSVC_S_LEVEL2,               /* the level-2 tick and the LEDs, JSR _USERCALL2 */
  SCD_NSVC_S_LEVEL2_RET,           /* continuation: RTE */
  SCD_NSVC_S_LEVEL4,
  SCD_NSVC_S_LEVEL5,
  SCD_NSVC_S_RTE,
  SCD_NSVC_S_KERNEL_INIT_RET,      /* continuation after _USERCALL0: IEN2, enter the kernel loop */
  SCD_NSVC_S_KERNEL_LOOP,          /* continuation after _USERCALL1 / wake from the level-2 wait */
  SCD_NSVC_S_UNEXPECTED,
  SCD_NSVC_S_EXC0,                 /* .. +8: default targets of _ADRERR.._NOCOD1 */
  SCD_NSVC_S_TRAP0 = SCD_NSVC_S_EXC0 + 9, /* .. +15: default targets of _TRAP00.._TRAP15 */
  SCD_NSVC_S_CDCTRN_COPY = SCD_NSVC_S_TRAP0 + 16, /* continuation of _CDBIOS CDCTRN: the next chunk of the host-data transfer (slice 2) */
  SCD_NSVC_S_BURAM_STEP,           /* continuation of a _BURAM call: its next step (slice 4) */
  SCD_NSVC_S_LEVEL6,               /* the subcode process (ADR 0368) */
  SCD_NSVC_S_FIXED_END
};

typedef struct ScdNativeRun {
  uint32_t first;     /* address of the first entry (first member: a non-NULL pointer to it is the lookup's "native entry" answer) */
  uint32_t cpu;       /* 0 main, 1 sub */
  uint32_t count;
  uint32_t service;   /* service of the first entry */
} ScdNativeRun;

/* Sorted by (cpu, first); runs never overlap. */
static const ScdNativeRun scd_native_runs[] = {
    {SCD_NATIVE_MAIN_LIBRARY, 0U, SCD_NATIVE_MAIN_LIBRARY_COUNT, SCD_NSVC_M_LIB0},
    {SCD_NATIVE_MAIN_FIXED, 0U, SCD_NSVC_M_FIXED_END - SCD_NSVC_M_RESET, SCD_NSVC_M_RESET},
    {SCD_NATIVE_SUB_FIXED, 1U, SCD_NSVC_S_FIXED_END - SCD_NSVC_S_RESET, SCD_NSVC_S_RESET},
};
#define SCD_NATIVE_RUN_COUNT (sizeof scd_native_runs / sizeof scd_native_runs[0])

/* The run holding a native entry at (cpu, address), or NULL; *service receives the entry's service. */
static inline const ScdNativeRun *scd_native_run_at(uint32_t cpu, uint32_t address, uint32_t *service) {
  uint32_t i;
  address &= 0x00FFFFFFU;
  for (i = 0U; i < (uint32_t)SCD_NATIVE_RUN_COUNT; ++i) {
    const ScdNativeRun *r = &scd_native_runs[i];
    if (r->cpu == cpu && address >= r->first && address < r->first + 4U * r->count && ((address - r->first) & 3U) == 0U) {
      if (service != 0) *service = r->service + (address - r->first) / 4U;
      return r;
    }
  }
  return 0;
}

/* The address of a service's entry (0 for an unknown service). */
static inline uint32_t scd_native_entry_of(uint32_t service) {
  uint32_t i;
  for (i = 0U; i < (uint32_t)SCD_NATIVE_RUN_COUNT; ++i) {
    const ScdNativeRun *r = &scd_native_runs[i];
    if (service >= r->service && service < r->service + r->count) return r->first + 4U * (service - r->service);
  }
  return 0U;
}

/* The default target service of main slot `index` ($FFFD00 + 6 * index). */
static inline uint32_t scd_native_main_slot_default(uint32_t index) {
  switch (index) {
  case 0U: return SCD_NSVC_M_RESET;      /* _reset */
  case 1U: return SCD_NSVC_M_VINT;       /* _mlevel6 */
  case 2U: return SCD_NSVC_M_RTE;        /* _mlevel4 */
  case 3U: return SCD_NSVC_M_RTE;        /* _mlevel2 */
  case 28U: return SCD_NSVC_M_RTS;       /* _vint_ex */
  case 29U: return SCD_NSVC_M_BURAM;     /* _mburam */
  default: return SCD_NSVC_M_SLOT_FAULT0 + index;
  }
}

/* The default target service of sub slot `index` ($5F0A + 6 * index). */
static inline uint32_t scd_native_sub_slot_default(uint32_t index) {
  static const uint16_t fixed[9] = {SCD_NSVC_S_SETJMPTBL, SCD_NSVC_S_WAITVSYNC, SCD_NSVC_S_BURAM, SCD_NSVC_S_CDBOOT, SCD_NSVC_S_CDBIOS,
                                    SCD_NSVC_S_USERCALL_DEFAULT, SCD_NSVC_S_USERCALL_DEFAULT, SCD_NSVC_S_USERCALL_DEFAULT, SCD_NSVC_S_USERCALL3_ABSENT};
  static const uint16_t levels[7] = {SCD_NSVC_S_RTE, SCD_NSVC_S_LEVEL2, SCD_NSVC_S_RTE, SCD_NSVC_S_LEVEL4, SCD_NSVC_S_LEVEL5, SCD_NSVC_S_LEVEL6, SCD_NSVC_S_RTE};
  if (index < 9U) return fixed[index];
  if (index < 18U) return SCD_NSVC_S_EXC0 + (index - 9U);
  if (index < 25U) return levels[index - 18U];
  if (index < 41U) return SCD_NSVC_S_TRAP0 + (index - 25U);
  return SCD_NSVC_NONE;
}

/* Documented selectors (inventory documentation agreed, single_source or disputed) of the service entries: a call with one of them that the
 * native firmware does not implement is the firmware fault `unimplemented entry`; any other selector is `unknown selector`. */
static inline int scd_native_selector_documented(uint32_t service, uint32_t selector) {
  if (service == SCD_NSVC_S_CDBIOS)
    return (selector >= 0x02U && selector <= 0x0AU) || (selector >= 0x10U && selector <= 0x19U) || (selector >= 0x1EU && selector <= 0x21U) ||
           (selector >= 0x80U && selector <= 0x87U) || (selector >= 0x89U && selector <= 0x96U);
  if (service == SCD_NSVC_S_CDBOOT) return selector <= 0x05U;
  if (service == SCD_NSVC_S_BURAM || service == SCD_NSVC_M_BURAM) return selector <= 0x08U;
  return 0;
}

/* Fixed guest-cycle cost of one native step (ADR 0366 section 5): a step's own work is charged as BASE + PER_ACCESS for each bus access it made
 * (an access-count model, not a BIOS cycle profile); a wait that found nothing to do retires WAIT cycles. */
#define SCD_NATIVE_STEP_BASE_CYCLES 20U
#define SCD_NATIVE_STEP_ACCESS_CYCLES 4U
#define SCD_NATIVE_STEP_WAIT_CYCLES 40U
#define SCD_NATIVE_COPY_CHUNK 0x200U             /* bytes one copy step moves */

/* Firmware fault classes (the report's firmware.fault.class). */
#define SCD_NATIVE_FAULT_UNIMPLEMENTED 1U
#define SCD_NATIVE_FAULT_UNKNOWN_SELECTOR 2U
#define SCD_NATIVE_FAULT_INVALID_REQUEST 3U
#define SCD_NATIVE_FAULT_UNEXPECTED_EXCEPTION 4U
#define SCD_NATIVE_FAULT_BOOT 5U

/* Boot results (firmware fault class 5 detail; the main/sub handshake value on success). */
#define SCD_NATIVE_BOOT_OK 0x0001U
#define SCD_NATIVE_BOOT_IP_COPIED 0x5A5AU /* COMCMD0: main has copied the IP out of 2M Word RAM */
#define SCD_NATIVE_BOOT_NO_DISC 0x8001U
#define SCD_NATIVE_BOOT_READ_TIMEOUT 0x8002U
#define SCD_NATIVE_BOOT_NOT_BOOTABLE 0x8003U
#define SCD_NATIVE_BOOT_BAD_HEADER 0x8004U
#define SCD_NATIVE_BOOT_SP_INVALID 0x8005U

#endif
