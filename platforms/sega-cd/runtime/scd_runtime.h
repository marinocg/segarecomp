#ifndef SEGARECOMP_RUNTIME_SEGA_CD_SCD_RUNTIME_H
#define SEGARECOMP_RUNTIME_SEGA_CD_SCD_RUNTIME_H

/* SEG-062 (ADR 0128): the Sega CD machine runtime ABI. Strict C11; links the Genesis runtime only for the VDP device, frame
 * export and the C SHA-256; never links C++.
 *
 * One ScdMachine holds two MC68000 processor instances (index 0 = main, 1 = sub) of the same generated semantics. Generated code
 * for processor k names only m->cpu[k] and passes the constant k to the bus; every function returns 0 to continue or 1 after
 * recording a typed stop in m->stop. Nothing here decodes guest instructions: computed control selects among the generated
 * program's compiled entries (ScdProgram tables), and RAM-resident code is checked by byte comparison only. */

/* Windows host support, as in the Genesis runtime.h: this header is the first project include of every Sega CD runtime and generated
 * translation unit, so it owns the CRT feature selection before any CRT header is seen. */
#if defined(_WIN32)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#ifndef _CRT_NONSTDC_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS 1
#endif
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "../../../libs/cpu/m68k/include/segarecomp/cpu/m68k/exception_core.h"
#include "../../../libs/cpu/m68k/include/segarecomp/cpu/m68k/timing_core.h"

#ifdef __cplusplus
extern "C" {
#endif

struct GenesisFrameArtifact; /* SEG-078-T001: presented frames (genesis runtime frame artifact) */

#define SCD_MAIN 0U
#define SCD_SUB 1U

/* SEG-078-T002 (ADR 0204): the version of the program's host-facing contract (command line, exit statuses, `--describe` and the report
 * fields a launcher reads). A launcher accepts exactly the versions it knows; an older program is stale, never guessed at. */
#define SCD_RUNTIME_ABI 1U

/* Integer clock domain (contract section 2): ticks per second = lcm(53693175, 12500000, 75). */
#define SCD_TICKS_PER_SECOND UINT64_C(26846587500000)
#define SCD_MAIN_CYCLE_TICKS UINT64_C(3500000)
#define SCD_SUB_CYCLE_TICKS UINT64_C(2147727)
#define SCD_CDD_TICK_TICKS UINT64_C(357954500000)
/* SEG-071-T002 (ADR 0177): the BIOS-image profile locks the sub clock to the video line as the independent reference does: 796 sub
 * cycles per 1,710,000,000-tick line (3,420 master clocks), and the 75 Hz drive tick examined only at line ends (an accumulator that
 * gains 9,552 per line and fires at 2,000,000). The synthetic profile keeps the exact 12.5 MHz clock and the exact 75 Hz grid. */
#define SCD_SUB_CYCLE_TICKS_LINE_LOCKED UINT64_C(2148241)
/* SEG-071-T002 (ADR 0177): the main bus's DRAM refresh delay (BIOS-image profile): when an instruction is about to execute at or after
 * the refresh deadline the main processor loses 2 cycles (14 master clocks) and the next deadline is 128 cycles (896 master clocks)
 * after that instant (the independent reference's "68K bus access refresh delay (Mega Drive / Genesis specific)"). */
#define SCD_MAIN_REFRESH_PERIOD_TICKS (UINT64_C(896) * UINT64_C(500000))
#define SCD_MAIN_REFRESH_DELAY_TICKS (UINT64_C(14) * UINT64_C(500000))
/* The Z80 bus access latency (the reference's z80_read_byte/z80_write_byte): each main access to the Z80 window $A00000-$A0FFFF takes
 * one more cycle (7 master clocks); a long access reaches the bus as two. */
#define SCD_MAIN_Z80_ACCESS_TICKS (UINT64_C(7) * UINT64_C(500000))
/* The BIOS-image profile's video phase (ADR 0177 decision 4): the main processor leaves reset 229 lines + 1,004 master clocks (784,184)
 * into the 262-line frame whose origin is the vertical-blank onset (the reference's measured-on-hardware hard-reset point, GPGX
 * core/genesis.c gen_reset), so (the reset point rounded down to a multiple of 7, 784,182) the first onset is 896,040 - 784,182 = 111,858 master clocks after power-on,
 * and the vertical interrupt is requested 788 (H40) / 770 (H32) master clocks after each onset (core/vdp_ctrl.c VINT_Hxx_MCYCLE). */
#define SCD_BIOS_FIRST_ONSET_MCLK UINT64_C(111858)
#define SCD_VINT_H40_MCLK UINT64_C(788)
#define SCD_VINT_H32_MCLK UINT64_C(770)
#define SCD_LINE_TICKS_MACHINE UINT64_C(1710000000)
#define SCD_CDD_ACC_PER_LINE INT64_C(9552)
#define SCD_CDD_ACC_PER_TICK INT64_C(2000000)
#define SCD_CDD_ACC_PER_SUB_CYCLE INT64_C(12)
#define SCD_TIMER_UNIT_SUB_CYCLES UINT64_C(384)
#define SCD_DMA_SUB_CYCLES_PER_BYTE UINT64_C(4)
#define SCD_STOPWATCH_UNIT_TICKS (SCD_TIMER_UNIT_SUB_CYCLES * SCD_SUB_CYCLE_TICKS) /* 384 sub cycles = 30.72 us per count */

/* SEG-154-T009 (ADR 0371): the two television standards of the machine. A tick is 1/500,000 of a Genesis master clock under both, so a main cycle, a scan line (3,420 master clocks) and every slot inside
 * a line have the same length in ticks; what differs is how many ticks a second has, how many lines a frame has, and how many ticks the clocks with their own crystals take. NTSC is the machine of every
 * earlier program, number for number. 50 Hz is chosen only by a European native firmware profile: master clock 53,203,424 Hz and 313 lines (Genesis Plus GX core/system.h MCLOCK_PAL, core/vdp_ctrl.c
 * lines_per_frame); the sub clock is locked to the line as on NTSC, at 3,214 clocks of its 50 MHz crystal per line = 803.5 sub cycles (core/cd_hw/scd.c scd_init, cycles_per_line), 12.49969 MHz; the
 * drive tick gains 3 per crystal clock (796 x 12 and 803.5 x 12) and stays at 75 Hz; the reset leaves the processor 253 lines + 1,004 master clocks after the last onset (core/genesis.c gen_reset,
 * measured on hardware), so the first onset is 1,070,460 - 866,264 = 204,196 master clocks after power-on. */
typedef struct ScdTelevision {
  uint64_t ticks_per_second;
  uint64_t frame_ticks;
  uint64_t first_onset_mclk;
  uint64_t sub_cycle_ticks;      /* of the line-locked sub clock (BIOS-image and native profiles) */
  int64_t cdd_acc_per_line;
  uint32_t lines_per_frame;
} ScdTelevision;
static const ScdTelevision scd_televisions[2] = {
    {SCD_TICKS_PER_SECOND, UINT64_C(262) * UINT64_C(1710000000), SCD_BIOS_FIRST_ONSET_MCLK, SCD_SUB_CYCLE_TICKS_LINE_LOCKED, SCD_CDD_ACC_PER_LINE, 262U},
    {UINT64_C(26601712000000), UINT64_C(313) * UINT64_C(1710000000), UINT64_C(204196), UINT64_C(2128189), INT64_C(9642), 313U},
};
#define SCD_MASTER_HZ_PAL UINT64_C(53203424)

#define SCD_PRG_RAM_BYTES 0x80000U
#define SCD_WORD_RAM_BYTES 0x40000U
#define SCD_WORK_RAM_BYTES 0x10000U
#define SCD_CDC_BUFFER_BYTES 0x4000U
#define SCD_BACKUP_RAM_BYTES 0x2000U   /* SEG-065-T002: 8 KiB internal backup RAM (sub $FE0000-$FEFFFF, odd bytes, mirrored) */
#define SCD_CDD_TOC_STATUS 0x09U   /* GPGX CD_TOC: drive stopped with a disc loaded */
#define SCD_CDD_PLAY 0x01U
#define SCD_CDD_SEEK 0x02U
#define SCD_CDD_SCAN 0x03U          /* ADR 0368: fast forward; SCD_CDD_SCAN_BACK is the same reported status running backwards */
#define SCD_CDD_SCAN_BACK 0x13U
#define SCD_CDD_OPEN 0x05U          /* ADR 0368: the tray is open */
#define SCD_CDD_SCAN_SECTORS 30     /* sectors one drive tick of a scan passes (the reference emulator's speed) */
#define SCD_CDD_END 0x0CU

typedef enum ScdStopClass {
  SCD_STOP_NONE = 0,
  SCD_STOP_UNMAPPED,
  SCD_STOP_BIOS_ABSENT,
  SCD_STOP_OPEN_BUS_READ,
  SCD_STOP_WORDRAM_CELL_IMAGE_UNSUPPORTED,
  SCD_STOP_WORDRAM_DOT_IMAGE_UNSUPPORTED,
  SCD_STOP_BACKUP_RAM_UNSUPPORTED,
  SCD_STOP_PCM_UNSUPPORTED,
  SCD_STOP_GATE_ARRAY_REGISTER_UNSUPPORTED,
  SCD_STOP_VDP_ACCESS_UNSUPPORTED,
  SCD_STOP_VDP_DMA_UNSUPPORTED,
  SCD_STOP_ADDRESS_ERROR,
  SCD_STOP_ENTRY_NOT_COMPILED,
  SCD_STOP_RETURN_TARGET_NOT_COMPILED,
  SCD_STOP_CODE_BYTES_MISMATCH,
  SCD_STOP_INSTRUCTION_UNSUPPORTED,
  SCD_STOP_EXCEPTION_VECTOR_NOT_COMPILED,
  SCD_STOP_EXCEPTION_STACK_INVALID,
  SCD_STOP_TRACE_UNSUPPORTED,
  SCD_STOP_INTERRUPT_SOURCE_UNSUPPORTED,
  SCD_STOP_CDC_DESTINATION_UNSUPPORTED,
  SCD_STOP_CDD_COMMAND_UNSUPPORTED,
  SCD_STOP_CD_READ_AUDIO_TRACK,
  SCD_STOP_CD_READ_FAILED,
  SCD_STOP_INTERNAL,
  /* SEG-063-T001 (ADR 0127, ADR 0132): overlay selection among a group's candidate images. */
  SCD_STOP_IMAGE_UNKNOWN,              /* the instruction at PC is no admitted candidate's: an unlisted module or other bytes */
  SCD_STOP_IMAGE_BYTES_MISMATCH,       /* a candidate's instruction is at PC but its image holds bytes no admitted image explains */
  SCD_STOP_IMAGE_PARTIALLY_OVERWRITTEN,/* the live extent is a mixture of admitted images: no one image is coherent */
  SCD_STOP_AMBIGUOUS_IMAGE,            /* more than one overlapping candidate is fully live */
  SCD_STOP_IMAGE_ENTRY_NOT_COMPILED,   /* the selected candidate has no compiled entry at PC */
  SCD_STOP_STALE_IMAGE_SELECTION,      /* the selected image was overwritten and execution re-entered it outside a declared root */
  /* SEG-064-T002 (ADR 0142): the BIOS-image profile. */
  SCD_STOP_MATERIALIZED_IMAGE_UNVERIFIED, /* at the sub runnable epoch, live PRG RAM equals no admitted materialized image */
  SCD_STOP_MATERIALIZATION_CAPTURED,   /* build pass only: an unknown epoch image or a RAM frontier was written for admission */
  /* SEG-064-T003: main-side Genesis devices of the BIOS-image profile. */
  SCD_STOP_MAIN_DEVICE_UNSUPPORTED,    /* a main access to the I/O, Z80 or sound area outside the modelled shapes, or one that would
                                          observe the unmodelled Z80 execution */
  /* SEG-064-T004: the BIOS-image profile's accepted boundary (a deliberate end, not a failure). */
  SCD_STOP_APPLICATION_HANDOFF,        /* the main processor is about to execute its first instruction at the documented IP entry */
  /* SEG-114 (ADR 0258): the main-side Z80 (a program built with Z80 images). `address` carries the typed Genesis diagnostic category. */
  SCD_STOP_Z80_UNSUPPORTED,            /* the Z80 met an image epoch no build pass saw, or another Z80 outcome the machine cannot continue (diagnostics 56-61) */
  SCD_STOP_FIRMWARE_FAULT,             /* SEG-154 (ADR 0366): the native firmware met an unimplemented entry or selector, an unknown selector, an
                                          unexpected exception or a failed boot; the report's `firmware.fault` names cpu, class, entry, selector, detail */
  SCD_STOP_CLASS_COUNT
} ScdStopClass;

const char *scd_stop_class_name(ScdStopClass stop_class);

typedef struct ScdStop {
  ScdStopClass stop_class;
  uint32_t cpu;         /* processor index, or 2 for a device-side stop */
  uint32_t pc;          /* instruction address (generated source) */
  uint32_t address;     /* accessed address or other detail */
  uint32_t width;       /* 1, 2, 4 or 0 */
  uint32_t is_write;
  uint64_t tick;
} ScdStop;

typedef enum ScdRunResult {
  SCD_RUN_IDLE = 0,       /* success: no processor can run and no source can wake one */
  SCD_RUN_STOPPED,        /* typed stop in m->stop */
  SCD_RUN_BUDGET,         /* --instruction-budget exhausted */
  SCD_RUN_DEADLINE        /* paused at the deadline; resumable */
} ScdRunResult;

typedef struct ScdCpu {
  uint32_t d[8];
  uint32_t a[8];
  uint32_t usp;           /* inactive stack pointer slot (ADR 0043 §6) */
  uint32_t pc;
  uint16_t sr;
  SegarecompM68kInterruptState irq;
  uint64_t next;          /* tick at which the next instruction starts */
  uint64_t cycle_ticks;   /* ticks per CPU cycle */
  uint64_t retired;
  uint64_t cycles;
  uint64_t trace;         /* FNV-1a over (pc, registers, sr) after every retirement: per-processor execution trace digest */
  uint32_t prefetch;      /* SEG-064-T003 (BIOS-image profile): instruction-stream address of the word the processor's prefetch holds
                             while the current instruction reads its operands (set by the generated instruction; 0 = not established) */
} ScdCpu;

/* Build-time disc table (ADR 0129): emitted as constant data by the generated program. */
typedef struct ScdDiscFile {
  const char *name;
  uint64_t size;
  const char *sha256;     /* lowercase hex */
} ScdDiscFile;

typedef struct ScdDiscTrack {
  uint32_t number;
  uint32_t type;          /* 0 = mode1_2048, 1 = mode1_2352, 2 = audio */
  uint32_t file_index;
  uint32_t sector_size;
  uint64_t file_offset;
  uint32_t first_lba;
  uint32_t sector_count;
} ScdDiscTrack;

typedef struct ScdDisc {
  const ScdDiscFile *files;
  uint32_t file_count;
  const ScdDiscTrack *tracks;
  uint32_t track_count;
  const char *identity;
  void *handles[8];       /* runtime-owned FILE * per file */
  void *overlay;          /* ADR 0363: runtime-owned disc overlay of a patched program (NULL: the files are read as they are) */
} ScdDisc;

typedef enum ScdDiscError {
  SCD_DISC_OK = 0,
  SCD_DISC_TABLE_INVALID,
  SCD_DISC_FILE_MISSING,
  SCD_DISC_SIZE_MISMATCH,
  SCD_DISC_IDENTITY_MISMATCH,
  SCD_DISC_LBA_OUT_OF_RANGE,
  SCD_DISC_LBA_AUDIO,
  SCD_DISC_RAW_SECTOR_INVALID,
  SCD_DISC_IO,
  SCD_DISC_CDDA_FORMAT,
  SCD_DISC_OVERLAY_INVALID,  /* ADR 0363: unreadable, malformed or altered overlay */
  SCD_DISC_OVERLAY_MISMATCH  /* ADR 0363: the overlaid disc is not the disc this program was built for */ /* SEG-104: the sector is not in a 2,352-byte audio track */
} ScdDiscError;

const char *scd_disc_error_name(ScdDiscError error);
ScdDiscError scd_disc_open(ScdDisc *disc, const char *directory);
/* ADR 0363: as scd_disc_open, reading every file of `directory` with the byte ranges of `overlay` (NULL: none) laid over it. Each file must
 * have the overlay's original digest as stored, and the table's digest with the ranges applied. The files are only read. */
ScdDiscError scd_disc_open_overlay(ScdDisc *disc, const char *directory, const char *overlay);
void scd_disc_close(ScdDisc *disc);
/* One Mode-1 user block by LBA (2048 bytes); raw sectors are checked for sync and header. */
ScdDiscError scd_disc_read_user_data(ScdDisc *disc, uint32_t lba, uint8_t out[2048]);
/* SEG-104 (ADR 0244): one CD-DA sector (2,352 bytes = 588 stereo frames) of an audio track by LBA, as canonical interleaved L0,R0,L1,R1,...
 * signed 16-bit samples (the file's little-endian pairs decoded explicitly, so the result is host-endianness independent). Refused with a
 * typed error for an LBA outside every track (SCD_DISC_LBA_OUT_OF_RANGE), a data track (SCD_DISC_CDDA_FORMAT: a Mode-1 sector is never
 * interpreted as audio), a track that is not 2,352-byte, a range beyond the verified file (SCD_DISC_IO) or a short read (SCD_DISC_IO). */
#define SCD_CDDA_SECTOR_BYTES 2352U
#define SCD_CDDA_SECTOR_FRAMES 588U
ScdDiscError scd_disc_read_cdda(ScdDisc *disc, uint32_t lba, int16_t out[1176]);
/* The track containing lba, or NULL. */
const ScdDiscTrack *scd_disc_track_of(const ScdDisc *disc, uint32_t lba);

struct ScdMachine;
typedef int (*ScdDispatchFunction)(struct ScdMachine *m);

/* The per-processor compiled program: a sorted list of compiled instruction addresses (the entry authority) and the dispatcher. */
typedef struct ScdProcessorProgram {
  const uint32_t *entries;
  uint32_t entry_count;
  ScdDispatchFunction dispatch;   /* dispatches m->cpu[k].pc */
  uint32_t entry_pc;              /* profile entry (main: IP entry; sub: SP entry) */
  uint32_t image_base;            /* execution base of the boot image */
  uint32_t image_disc_offset;     /* byte offset of the image inside the 32 KiB system area */
  uint32_t image_length;
} ScdProcessorProgram;

/* SEG-063-T001 (ADR 0127, ADR 0132): the finite build-time overlay registry. A candidate is one mapping of one image of the processor's
 * set; a group is a maximal run of overlapping candidates. The runtime compares live bytes with the candidate's granule digests
 * (comparison of known images only) and then calls the candidate's own dispatcher; it never decodes guest bytes. */
#define SCD_OVERLAY_GRANULE_SHIFT 6U
#define SCD_OVERLAY_MAX_GROUPS 16U
#define SCD_OVERLAY_MAX_CANDIDATES 16U
#define SCD_OVERLAY_MAX_GRANULES 8192U
#define SCD_OVERLAY_LOG 64U
#define SCD_IMAGE_NO_ENTRY 2  /* a candidate dispatcher's result for an address without a compiled entry */

typedef struct ScdOverlayCandidate {
  uint32_t image_id;               /* ImageId (1-based) in the processor's ExecutableImageSet */
  const char *name;                /* manifest module name, boot_ip or boot_sp */
  uint32_t start;                  /* execution range [start, start + length) */
  uint32_t length;
  const uint64_t *granule_digests; /* per 64-byte granule of the range: first 8 bytes (big-endian) of SHA-256 of its bytes */
  uint32_t granule_first;          /* start >> 6 */
  uint32_t granule_count;
  const uint32_t *entries;         /* sorted compiled instruction addresses of this candidate */
  uint32_t entry_count;
  const uint8_t *const *entry_bytes;   /* per entry: the instruction's verification bytes (NULL: a typed-stop entry) */
  const uint8_t *entry_lengths;
  const uint32_t *roots;           /* declared entry roots (sorted) */
  uint32_t root_count;
  ScdDispatchFunction dispatch;    /* this candidate's entries only; SCD_IMAGE_NO_ENTRY otherwise */
} ScdOverlayCandidate;

typedef struct ScdOverlayGroup {
  uint32_t cpu;
  uint32_t start;                  /* union of the candidates' ranges */
  uint32_t end;
  const ScdOverlayCandidate *candidates;  /* registry order */
  uint32_t candidate_count;
  uint32_t granule_first;
  uint32_t granule_count;
} ScdOverlayGroup;

typedef struct ScdOverlayProgram {
  const ScdOverlayGroup *groups;
  uint32_t group_count;
  const char *manifest_identity;   /* SHA-256 of the admitted module manifest */
} ScdOverlayProgram;

typedef struct ScdOverlayState {
  int32_t selected;                /* candidate index, or -1 */
  int32_t stale_from;              /* the candidate whose selection was invalidated by a write, until the next selection; or -1 */
  uint8_t all_dirty;               /* the whole range may have changed (a bank, window or Word RAM ownership change) */
  uint8_t any_dirty;
  uint32_t dirty_lo, dirty_hi;     /* bounds (granule indices relative to the group) of the set bits */
  uint8_t dirty[SCD_OVERLAY_MAX_GRANULES / 8U];
  uint64_t selections;
  uint64_t revalidations;
  uint64_t invalidations;
  uint64_t retired[SCD_OVERLAY_MAX_CANDIDATES];  /* instructions retired through each candidate's compiled entries */
} ScdOverlayState;

typedef struct ScdOverlayEvent {
  uint64_t tick;
  uint32_t cpu, group, candidate, pc, kind;  /* kind: 1 selected, 2 invalidated */
} ScdOverlayEvent;

/* SEG-064-T002 (ADR 0142): the BIOS-image profile's build-time facts. A materialized sub image is identified by the length and
 * SHA-256 of PRG RAM [0, length) at the sub runnable epoch (length: end of the last non-zero byte, rounded up to 256 bytes). */
typedef struct ScdMaterializedIdentity {
  uint32_t length;
  const char *sha256;             /* lowercase hex */
} ScdMaterializedIdentity;

struct ScdNativeProfile;
typedef struct ScdAuthentic {
  const char *bios_sha256;        /* the BIOS image the program was compiled from (lowercase hex) */
  uint32_t bios_size;
  const ScdMaterializedIdentity *sub_images;
  uint32_t sub_image_count;
  uint32_t ip_entry;              /* SEG-064-T004: the documented IP entry (main work RAM; contract section 9); 0 = no handoff boundary */
  /* SEG-154 (ADR 0366): 1 for a native-firmware program (bios_sha256 then holds the native firmware identity, not an image digest; the ROM
   * shape at main $000000 is built by the runtime, scd_native.c, and no BIOS file is read); 0 for a program compiled from an original BIOS. */
  uint32_t native;
  const char *firmware_version;   /* native: implementation version of the native firmware; otherwise NULL */
  const char *firmware_profile;   /* native: its compatibility profile; otherwise NULL */
} ScdAuthentic;

/* SEG-100 (ADR 0221): file-first dynamic images. A dynamic image is an immutable disc file (a track-1 extent) whose instruction bodies were
 * compiled before launch for source offsets, with no guest base. At run time the machine may *bind* one to the live bytes the original game
 * loaded (scd_dynamic.c): the binding chooses which precompiled body serves a guest PC. It never decodes, lowers or compiles anything, and
 * every body still compares its instruction's bytes with the live bytes before it runs. */
#define SCD_DYN_MAX_BINDINGS 16U
#define SCD_DYN_MAX_IMAGE_BYTES 0x80000U /* PRG RAM: the largest executable region of a processor */
#define SCD_DYN_GRANULE_SHIFT 6U
#define SCD_DYN_GRANULES (SCD_DYN_MAX_IMAGE_BYTES >> SCD_DYN_GRANULE_SHIFT)
#define SCD_DYN_ANCHOR_BYTES 32U
#define SCD_DYN_MIN_RUN 64U
#define SCD_DYN_MAX_GAP 4U    /* the longest patched gap identification steps over ... */
#define SCD_DYN_GAP_PROOF 16U /* ... when at least this many bytes match again after it */
#define SCD_DYN_MAX_CANDIDATES 64U
#define SCD_DYN_LOG 64U

typedef struct ScdDynamicImage {
  uint32_t id;                /* 1-based, unique in the program (a body is processor-neutral: the image serves whichever processor loads it) */
  uint32_t first_lba;         /* absolute LBA of the first sector of the file (data track 1) */
  uint32_t length;            /* bytes */
  const char *sha256;         /* lowercase hex of the bytes (verified against the disc when the program was built) */
  const uint32_t *body_map;   /* per even source offset: 1-based index into the processor's body table, 0 = no compiled body */
  uint32_t main_base;         /* SEG-148-T015 (ADR 0361): 0 = any processor, any base. Else the file carries a declared code patch: only the declared CPU may bind it, only with byte 0 at this address */
  uint32_t bound_sub;         /* ADR 0410: the declared CPU of `main_base` is the sub processor (0 = main) */
} ScdDynamicImage;

typedef struct ScdDynamicProgram {
  const ScdDynamicImage *images;
  uint32_t image_count;
  const ScdDispatchFunction *const *body_slices;  /* slices of the body table, shared by both processors (index / body_slice_size selects the slice) */
  uint32_t body_slice_size;
  uint32_t body_count;
  const uint8_t *body_lengths;    /* per body (index - 1): the byte length of its instruction, 0 when the encoding has no body */
  uint32_t candidate_bytes;       /* report: source bytes of all images */
  uint32_t compiled_offsets;      /* report: image source offsets that have a body */
  uint32_t unique_bodies;         /* report */
  const char *policy;             /* report: the build-time candidate policy */
} ScdDynamicProgram;

typedef struct ScdDynamicBinding {
  uint8_t active;
  uint32_t image;          /* index into ScdDynamicProgram::images */
  uint32_t base;           /* guest address of the image's byte 0 */
  uint32_t lo, hi;         /* the image's extent at that base, guest addresses [lo, hi): what the binding can serve */
  uint32_t run_lo, run_hi; /* the exact-copy run that identified the image (report) */
  uint32_t granule_first;  /* lo >> SCD_DYN_GRANULE_SHIFT */
  uint64_t order, retired;   /* order: recency of use; the most recently used binding that still explains an instruction wins; the least recently used is evicted */
  uint8_t stale;             /* an instruction in the extent was not the image's when last tried (the binding is skipped for it, kept for the rest) */
  uint8_t dirty[SCD_DYN_GRANULES / 8U + 2U];    /* bit set: the 64-byte granule is not known to equal the image (outside the run, or written since) */
  uint8_t mutated[SCD_DYN_GRANULES / 8U + 2U];  /* bit set: a whole-granule comparison found it different (data the loader or the module changed); cleared by a write */
} ScdDynamicBinding;

enum {
  SCD_DYN_REFUSE_NONE = 0,
  SCD_DYN_REFUSE_NOT_EXECUTABLE,   /* the PC is not RAM the processor can fetch from, or is odd */
  SCD_DYN_REFUSE_LEDGER_OVERFLOW,  /* the delivery evidence is incomplete */
  SCD_DYN_REFUSE_NO_DELIVERY,      /* no candidate image has a delivered sector */
  SCD_DYN_REFUSE_NO_SOURCE,        /* no delivered candidate explains the live bytes */
  SCD_DYN_REFUSE_TOO_SHORT,        /* the best explanation is shorter than SCD_DYN_MIN_RUN */
  SCD_DYN_REFUSE_AMBIGUOUS,        /* several candidates explain the live bytes equally */
  SCD_DYN_REFUSE_BODY_NOT_COMPILED,/* bound, but the image has no precompiled body at this source offset */
  SCD_DYN_REFUSE_DISC_UNREADABLE,
  SCD_DYN_REFUSE_INSTRUCTION_DIFFERS, /* bound, but the live bytes of the instruction at the PC are not the image's: the instruction is not the image's */
  SCD_DYN_REFUSE_PATCH_BINDING,    /* the only image that explains the bytes carries a main-CPU patch and this processor / base is not the declared one (ADR 0361) */
  SCD_DYN_REFUSE_COUNT
};

typedef struct ScdDynamicEvent {
  uint64_t tick;
  uint32_t cpu, kind, pc, image, base;  /* kind: 1 bound, 2 invalidated (an instruction no longer equals the image), 3 replaced, 4 refused (image = reason) */
} ScdDynamicEvent;

#define SCD_DYN_MAX_IMAGES 4096U
#define SCD_DYN_CACHE_SECTORS 4U

typedef struct ScdDynamicState {
  uint8_t enabled;         /* the program registered dynamic images (scd_dynamic_register); idle otherwise */
  uint32_t cpu;            /* the processor whose instruction the dispatched body executes (read by the body into its `scd_k`) */
  ScdDynamicBinding binding[2][SCD_DYN_MAX_BINDINGS];
  uint64_t order;
  uint64_t binds, invalidations, replacements, rechecks, recheck_failures, granule_compares, granule_upgrades, lookups, lookup_hits;
  uint64_t binds_by_cpu[2];
  uint64_t scan_bytes, scans, retired;
  uint64_t refused[SCD_DYN_REFUSE_COUNT];
  uint32_t last_refusal;
  uint32_t ambiguity_run, ambiguity_count, ambiguity_images[8];   /* the last tie: the length of the equal runs, how many candidates tied, and (up to eight of) their image ids */
  uint32_t events;
  ScdDynamicEvent log[SCD_DYN_LOG];
  uint8_t bound_ever[SCD_DYN_MAX_IMAGES / 8U];   /* images identified at least once */
  uint8_t exercised[SCD_DYN_MAX_IMAGES / 8U];    /* images through which at least one instruction retired */
  /* SEG-101 (ADR 0227): per-image accounting of what actually retired. Observer-only (written after the body returned, read only by the report): the number
   * of instructions that retired through the image's bodies and the number of distinct even source offsets among them. `seen` is allocated on an image's
   * first retired instruction and released by scd_dynamic_release. */
  uint64_t image_retired[SCD_DYN_MAX_IMAGES];
  uint32_t image_offsets[SCD_DYN_MAX_IMAGES];
  uint8_t *image_seen[SCD_DYN_MAX_IMAGES];
  uint32_t cache_lba[SCD_DYN_CACHE_SECTORS];     /* a small direct-mapped cache of image sectors for the instruction and granule comparisons */
  uint8_t cache_valid[SCD_DYN_CACHE_SECTORS];
  uint8_t cache[SCD_DYN_CACHE_SECTORS][2048];
} ScdDynamicState;

typedef struct ScdProgram {
  ScdProcessorProgram processors[2];
  ScdDisc disc;
  uint32_t main_initial_ssp;
  const char *program_identity;   /* build identity: disc identity + generator version */
} ScdProgram;

/* --- Gate Array / devices ------------------------------------------------------------------------------------------------ */

/* Memory-mode register low byte (sub view $FF8003 bits 4-0; the main view masks PM1/PM0 and adds BK1/BK0). */
#define SCD_MODE_RET 0x01U
#define SCD_MODE_DMNA 0x02U
#define SCD_MODE_1M 0x04U

typedef struct ScdGateArray {
  uint8_t ctl;              /* $A12001 readback: bit 1 SBRQ, bit 0 SRES (1 = sub released from reset) */
  uint8_t sub_halted;       /* the sub's /HALT input (SRES = 0 or SBRQ = 1) */
  uint8_t sub_wait;         /* the sub waits for DTACK (2M Word RAM it does not own); main DMNA = 1 releases it */
  uint8_t prg_window;       /* main $020000-$03FFFF mapped to PRG RAM (follows the SBRQ readback when the halt state changes) */
  uint8_t ifl2;             /* main -> sub level-2 request flag ($A12000 bit 0) */
  uint8_t ien2_mirror;      /* $A12000 bit 7: IEN2 as last written to $FF8033 (kept across a peripheral reset) */
  uint8_t led;              /* $FF8000 (also seen at $FF8006 and $A12006) */
  uint8_t write_protect;    /* WP, units of $200 bytes */
  uint8_t prg_bank;         /* BK1:BK0 */
  uint8_t mode;             /* PM1 PM0 MODE DMNA RET (SCD_MODE_*) */
  uint8_t dmna_int;         /* internal swap/return request latched by main DMNA writes */
  uint8_t main_flag;
  uint8_t sub_flag;
  uint16_t comcmd[8];
  uint16_t comstat[8];
  uint8_t interrupt_enable; /* $FF8033 as written */
  uint8_t reg32_hi;         /* $FF8032 (storage only) */
  uint8_t pending;          /* pending sub interrupt levels, bit n = level n */
  uint8_t timer_reload;     /* $FF8031 */
  uint64_t timer_next;      /* tick of the next timer expiry, 0 = stopped */
  uint8_t cdd_ctrl_hi;      /* $FF8036 (1 = no audio track playing) */
  uint8_t cdd_ctrl_lo;      /* $FF8037 (bit 2 HOCK) */
  uint8_t scratch[0x98];    /* $FF8068-$FF80FF: register storage without function */
  /* SEG-064-T004: the $FF800C stopwatch is a free-running 12-bit count of 384-sub-cycle units on a grid anchored at `origin` (power-on,
   * or the last peripheral reset); the register reads the count minus `base`, the count at the last write (which clears it). */
  uint64_t stopwatch_origin;
  uint32_t stopwatch_base;
  /* The font generator ($FF804C-$FF8057): two 4-bit colours and a 16-bit 1bpp source that reads back as sixteen 4bpp pixels. */
  uint8_t font_color;
  uint16_t font_bits;
} ScdGateArray;

#define SCD_DMA_NONE 0U
#define SCD_DMA_RUNNING 1U
#define SCD_DMA_HALTED 2U
#define SCD_DMA_TARGET_2M 1U
#define SCD_DMA_TARGET_BANK0 2U
#define SCD_DMA_TARGET_BANK1 3U
#define SCD_DMA_TARGET_PRG 4U /* SEG-155-T001: destination 5, the sub program RAM */

typedef struct ScdCdc {
  uint8_t address;          /* $FF8005 */
  uint8_t destination;      /* $FF8004 bits 0-2 */
  uint8_t edt, dsr;         /* $FF8004 bits 7, 6 */
  uint16_t dma_address;     /* $FF800A */
  uint8_t ifstat, ifctrl, ctrl0, ctrl1;
  uint8_t irq;              /* asserted CDC /INT sources (DTEI, DECI) */
  uint16_t dbc, dac, pt, wa;
  uint8_t head[2][4];       /* [0] block header, [1] sub-header (selected by CTRL1 SHDREN) */
  uint8_t stat0, stat2, stat3;
  uint64_t decoder_end;     /* end tick of the decoder active period */
  uint16_t host_word;       /* $FF8008/$A12008: the CDC host-data register (reset value $FFFF; SEG-064-T004) */
  uint8_t dma_state;        /* SCD_DMA_*: the writer of a started transfer (none while the destination is invalid) */
  uint8_t dma_target;       /* SCD_DMA_TARGET_*, latched when the writer is selected */
  uint64_t dma_base;        /* tick from which the next bytes are counted */
  uint32_t dma_total;       /* bytes requested by the last DTRG (report) */
  uint32_t dma_done;        /* bytes moved since the last DTRG (report) */
  uint8_t buffer[SCD_CDC_BUFFER_BYTES + 2352];
} ScdCdc;

typedef struct ScdCdd {
  uint8_t tx[10];           /* $FF8042-$FF804B as written */
  uint8_t rx[10];           /* $FF8038-$FF8041 */
  uint8_t status;           /* drive status */
  uint8_t pending;          /* status taken when a play/seek starts on the next tick */
  uint32_t latency;         /* ticks before the drive delivers */
  int32_t lba;              /* current position (may be negative inside the lead-in) */
  uint32_t index;           /* current track index (== track count: past the last track) */
  uint64_t anchor;          /* origin of the 75 Hz grid (power-on, or the last peripheral reset) */
  uint64_t grid_line0;      /* BIOS-image profile (ADR 0177): the video line containing the anchor */
  int64_t grid_acc0;        /* BIOS-image profile: the drive accumulator at the anchor (-12 x the sub cycles already run in that line) */
  uint64_t next_tick;       /* next grid point to process while the drive is active */
  uint64_t delivered;       /* data blocks read while playing */
  uint64_t tray_close_at;   /* machine input `--tray-close`: the tick at which the user closes an open tray (0 = never); not machine state */
} ScdCdd;

/* SEG-064-T004 / SEG-102 (ADR 0233): the RF5C164 PCM chip's CPU-visible state (scd_pcm.c): the register file, the 64 KiB wave RAM and,
 * since SEG-102, the running wave-address pointer of each channel and the sample clock that advances them. Since SEG-107 (ADR 0251) the same
 * clock optionally produces the chip's output into ScdMix; the state the sub processor can read back is unchanged. Reads other than the
 * channel pointers and the unverified RAM read path remain the typed stop pcm_unsupported. */
typedef struct ScdPcm {
  uint8_t env[8], pan[8], st[8];
  uint16_t fd[8], ls[8];
  uint8_t index;            /* CTRL: selected channel (0-7) */
  uint8_t bank;             /* CTRL: wave RAM bank (0-15, 4 KiB each) */
  uint8_t enabled;          /* CTRL bit 7 */
  uint8_t onoff;            /* ON/OFF register as written (a set bit turns the channel off) */
  uint8_t running;          /* channel run mask: bit n set = channel n ON (the complement of the last ON/OFF write; 0 after a reset) */
  uint32_t addr[8];         /* running wave address of each channel: 16.11 fixed point (bits 26-11 the wave RAM byte, 10-0 the fraction) */
  uint64_t origin;          /* tick of the last chip reset: sample events fall at origin + k x period (k = 0, 1, ...) */
  uint64_t samples;         /* sample events already applied (events strictly before the last synchronization instant) */
  uint64_t syncs, advanced, channel_steps, max_catchup; /* cost accounting (kept across a reset) */
  uint8_t ram[0x10000];
} ScdPcm;

/* SEG-064-T004: the graphics ASIC (scd_gfx.c): the host-visible registers, the parameters latched at the start, and the progress. */
typedef struct ScdGfx {
  uint8_t busy;
  uint8_t ctl;                 /* $FF8058 bits 2-0 */
  uint16_t map_base, cell_v, buffer_origin, offset, h_dots, trace_base; /* $5A, $5C, $5E, $60, $62, $66 as written */
  uint32_t trace_ptr, map_ptr, dot_mask, buffer_offset, buffer_start;
  uint8_t stamp_shift, map_shift;
  uint8_t lines_left;          /* the live $FF8064 low byte: written by the sub CPU (any time), counts down while running, 0 after completion (ADR 0249) */
  uint64_t base;               /* tick from which the next line's cost is counted */
  uint64_t line_ticks;
  uint64_t operations, lines_rendered;
  uint64_t vdot_reads;         /* byte reads of $FF8065 (an observation counter, no behavior) */
} ScdGfx;

/* SEG-078-T003 (ADR 0205): the delivery ledger - the disc blocks the CDC decoder has read into its buffer, as merged LBA ranges. A fact of the
 * device (what the machine itself read from the user's disc), the evidence a build pass offers when it asks where code in RAM came from. */
#define SCD_LEDGER_MAX 256U
typedef struct ScdLedgerRange {
  uint32_t first_lba, count;
} ScdLedgerRange;

/* SEG-104 (ADR 0244): the CD-DA output derived from the CD drive's own 75 Hz tick (scd_cdda.c). Each tick that plays an audio sector
 * (drive status PLAY, an audio track at/after its INDEX 01, no command pending) produces exactly that sector's 588 stereo frames, scaled by the
 * fader, and hands them to the optional host sink. The sink is a one-way output: nothing it does is visible to the machine, and with no sink and
 * `enabled` clear nothing is read from the disc at all. No clock, queue or host state enters the machine. */
typedef int (*ScdCddaSink)(void *context, const int16_t *frames, uint32_t count); /* interleaved L,R frames; 0 = accepted */

typedef struct ScdCdda {
  ScdCddaSink sink;         /* host output, or NULL */
  void *sink_context;
  uint8_t enabled;          /* produce samples (set by the host with a sink or an artifact); clear = the drive state alone, as before SEG-104 */
  uint8_t playing;          /* the last audio tick produced a sector */
  int32_t next_lba;         /* the LBA a contiguous continuation would play */
  uint32_t last_index;      /* track index of the last produced sector */
  uint16_t fader_register;  /* $FF8034 as written (12-bit volume in bits 15-4) */
  uint16_t fader_target;    /* 0-1024 (1024 = unity) */
  uint16_t fader_volume;    /* current volume; moves one step per produced sample frame toward the target */
  uint64_t sectors, frames;                     /* produced */
  uint64_t segments, interruptions, discontinuities, track_changes; /* playback runs started / ended / non-contiguous sectors / track boundaries crossed */
  uint64_t pregap_ticks;                        /* audio-track ticks before INDEX 01 (the drive reports "no audio playing": silent) */
  uint64_t suppressed_pending;                  /* play ticks silenced because a play/seek command was pending */
  uint64_t sink_refused;                        /* sectors the sink refused (the machine is unaffected) */
  uint64_t commands[16];                        /* CDD commands received, by code (plain counters) */
  uint64_t first_frame, last_frame;             /* vertical-blank onset counts at the first and the latest produced sector */
  FILE *log;                                    /* local diagnostic (--cdda-log): one line per run start / interruption / discontinuity; never read back */
} ScdCdda;

/* SEG-107 (ADR 0251): the one audio output timeline. 44.1 kHz frame n is at guest tick T_n = floor(n x SCD_TICKS_PER_SECOND / 44100). Each frame is the
 * saturating sum of the latest RF5C164 sample whose event time is <= T_n (zero-order hold) and the next CD-DA frame of the run in progress. The
 * machine advances the timeline only at guest events, so the stream is independent of scheduler slicing; the sink is one-way (nothing reaches the
 * machine). Inert unless a host enabled it: with `enabled` clear no sample is computed and nothing in the machine or its reports changes.
 *
 * CD-DA on the timeline: a run starts at the drive tick that first plays a sector and then advances one frame per output frame, like the DAC of a real
 * drive. The drive model's 75 Hz tick is a little slower than 588 frames per tick (a few hundred ppm), so the queue is refilled from the disc ahead of
 * the drive tick (the next contiguous sector of the same track, read with the same disc reader) whenever it runs dry while the drive still reports
 * the run; the drive's own later delivery of such a sector is recognised and not queued twice. The drive state the guest observes is not touched.
 * The CD-DA volume fader is applied here per output frame (one step per frame toward the register's target, as for the sector path). */
#define SCD_MIX_QUEUE_FRAMES 2048U
#define SCD_MIX_CHUNK_FRAMES 1024U
typedef struct ScdMix {
  ScdCddaSink sink;         /* host output of mixed frames (any count up to SCD_MIX_CHUNK_FRAMES), or NULL */
  void *sink_context;
  uint8_t enabled;
  uint64_t tick;            /* guest tick T_n of the next output frame n (= frames) */
  uint32_t rem;             /* exact remainder of n x SCD_TICKS_PER_SECOND / 44100 */
  uint64_t frames;          /* output frames produced so far */
  int16_t held[2];          /* the latest native PCM sample (L, R) */
  uint32_t q_head, q_count; /* unscaled CD-DA frames waiting for their output frame */
  uint8_t cd_active;        /* a run is in progress: the queue may be refilled from the disc */
  int32_t cd_next, cd_end;  /* the next LBA to queue; the end (exclusive) of the run's track */
  uint16_t fader_volume;    /* the mix's own CD-DA fader volume (0-1024) */
  int16_t queue[2U * SCD_MIX_QUEUE_FRAMES];
  uint32_t chunk_count;
  int16_t chunk[2U * SCD_MIX_CHUNK_FRAMES];
  uint64_t pcm_events;      /* native PCM samples produced (running chip) */
  uint64_t pcm_frames;      /* output frames whose PCM part was not silent */
  uint64_t cdda_frames;     /* CD-DA frames queued (delivered by the drive or read ahead) */
  uint64_t cdda_mixed, cdda_dropped, cdda_gaps; /* frames mixed / lost for lack of queue room / output frames with a run in progress but nothing queued */
  uint64_t fm_frames;       /* SEG-115: output frames that carried a YM2612/PSG frame */
  uint64_t cdda_readahead;  /* sectors queued from the disc ahead of the drive tick */
  uint64_t cdda_skipped;    /* drive deliveries of sectors already read ahead */
  uint64_t saturated;       /* native PCM sums and output sums that hit a clamp */
  uint64_t sink_refused;
  uint32_t peak;            /* largest absolute PCM-only sample value */
} ScdMix;

/* SEG-154 (ADR 0366): the native firmware's private control state (scd_native.c). Plain integers only, no pointers, so a snapshot section can
 * carry it whole; every game-observable firmware state lives in guest memory. All zero (active = 0) for any other program. */
/* SEG-154 slice 2 (ADR 0366 section 2.8): the sub kernel's CD layer - what the native _CDBIOS, level-4 drive process and level-5 CDC process
 * asked of the CDD/CDC devices (bookkeeping only: the devices are reached through their registers, never read directly). Plain integers. */
#define SCD_NATIVE_CD_QUEUE 2U         /* request slots: the one waiting (a newer request takes its place) and, at the start, the kernel's own TOC read */
#define SCD_NATIVE_CD_RING 6U          /* decoded blocks held for the caller */
#define SCD_NATIVE_CD_MAX_TRACKS 99U
#define SCD_NATIVE_SUBCODE_QUEUE 8U    /* Q codes held for SCDPQ (more are lost, counted and reported by SCDSTAT) */
typedef struct ScdNativeCdRequest {
  uint32_t fn, a, b;
} ScdNativeCdRequest;
typedef struct ScdNativeCd {
  ScdNativeCdRequest queue[SCD_NATIVE_CD_QUEUE];
  uint32_t queue_head, queue_count, busy, sent, last_fn, ticks, rs0, rs1, abs_msf, rel_msf;
  uint32_t song, report;                                                                  /* RS2-RS3 of the last track report as _CDSTAT has them; the report code asked for next */
  uint32_t state, expect, expect_since;                                                                 /* the settled drive state (_CDSTAT's first byte) and what the last request must lead to */
  uint32_t led_mode, led_manual, led_ticks, led_lit;                                      /* LEDSET's mode, or the one the drive state asks for; level-2 ticks into the blink; the LEDs on */
  uint32_t toc_phase, toc_valid, toc_track, first_track, last_track, toc_end, leadout;   /* TOC acquisition */
  uint32_t toc_read_last;                                                                 /* the last track whose start this acquisition read */
  uint32_t toc_written;                                                                   /* CDBTOCWRITE changed the table and no complete read of the disc's has replaced it: the starts need not ascend */
  uint32_t track_start[SCD_NATIVE_CD_MAX_TRACKS + 1U];
  uint8_t track_data[SCD_NATIVE_CD_MAX_TRACKS + 1U];
  uint32_t rom_active, rom_any, rom_held, reading, rom_next, rom_end;                     /* data read (rom_held: 1 ROMPAUSEON, 2 ring hold) */
  uint32_t ring_head, ring_count, ring_pt[SCD_NATIVE_CD_RING], ring_header[SCD_NATIVE_CD_RING], last_header;
  uint32_t cur_header;                                                                    /* header of the block CDCREAD took for transfer */
  uint32_t ring_gen;                                                                      /* bumped by every change of the prepared block / data stream */
  uint32_t hold_paused;                                                                   /* the drive's last command was the kernel's ring-hold pause */
  uint32_t volume, master_volume, cdc_mode, autoplay, resume_lba, resume_rest, resume_plain;
  /* resume_lba: the sector the last play, seek or read asked for (0 after DRVINIT); resume_rest: that request was a one-track one. Until the first pause, resume or scan request (resume_plain) MSCPAUSEOFF plays
   * from there instead of resuming the drive (observed, ADR 0370) */
  uint32_t sent_code;                                                                     /* TX3 of the last command (a report request's code) */
  uint32_t msc_active, msc_mode, msc_track, msc_armed, drive_track;             /* CD-DA: music position, one-track mode, drive's track */
  uint32_t fade_target, fade_rate;                                                        /* FDRCHG: the volume ramp the drive process steps */
  uint32_t scan_paused;                                                                   /* the running scan started from a pause (MSCSCANOFF pauses again) */
  uint32_t standby_after, pause_ticks, standby, standby_lba;                              /* CDBPAUSE: ticks of pause until stand-by (0: never); the position to come back to */
  uint32_t scd_mode, scd_head, scd_count, scd_have_last, scd_crc_errors, scd_lost;        /* subcode: SCDSTART's mode, the queue of Q codes, the error counts of SCDSTAT */
  uint8_t scd_q[SCD_NATIVE_SUBCODE_QUEUE][12];
  uint8_t scd_last[12];
  uint32_t cbt_phase, cbt_type, cbt_buffer, cbt_done;                                     /* _CDBOOT: the request CBTINT works on, the last disc type, the caller's buffer, bytes read */
} ScdNativeCd;

/* SEG-154 slice 4 (ADR 0366 section 2.10): the _BURAM service. One call runs as a sequence of continuation steps; this is its progress and the
 * per-call image of the backup RAM it loaded through the bus (`loaded` / `dirty` per 64-byte block). Valid only while `busy`: every call starts
 * with nothing loaded (the guest may have written the medium between calls). Plain integers. */
#define SCD_NATIVE_BRAM_BYTES 8192U
#define SCD_NATIVE_BRAM_BLOCKS 128U
typedef struct ScdNativeBramCall {
  uint32_t blocks;                            /* 64-byte blocks of the medium the call found; 0: no cartridge (_mburam only) */
  uint32_t initialized;                       /* BRMINIT has run (every other selector requires it) */
  uint32_t busy;                              /* the selector of the call in progress + 1, or 0 */
  uint32_t phase, index, carry;
  uint32_t sp, a0, a1, d1;                    /* A7 and the arguments at the call */
  uint32_t mode, size, start, found_start, found_size;
  uint32_t out_mask, out_d0, out_d1, out_a0;  /* registers the return sets (bit 0 D0.W, bit 1 D1.B, bit 2 D1.W, bit 3 A0.L) */
  uint8_t name[12];
} ScdNativeBramCall;
typedef struct ScdNativeBram {
  ScdNativeBramCall call;
  uint8_t loaded[SCD_NATIVE_BRAM_BLOCKS];
  uint8_t dirty[SCD_NATIVE_BRAM_BLOCKS];
  uint8_t media[SCD_NATIVE_BRAM_BYTES];
} ScdNativeBram;

typedef struct ScdNativeFirmware {
  uint32_t active;
  uint32_t main_phase, main_index, main_result;     /* the main bootstrap */
  uint32_t warm;                                    /* this bootstrap is a restart: RAM, video and sound hold what the program left */
  uint32_t sub_phase, sub_index;                    /* the sub bootstrap */
  uint32_t int2_count;                              /* level-2 processings since the kernel last called _USERCALL1 (16 bits) */
  uint32_t read_phase, read_lba, read_count, read_done, read_offset, read_last_pt;   /* the sub bootstrap's disc read (CDD/CDC registers) */
  uint64_t read_since;                              /* guest tick of the read's last progress (its timeout origin) */
  uint32_t sp_address, sp_size, sp_start, boot_blocks;
  uint32_t fault_cpu, fault_class, fault_entry, fault_selector, fault_detail;   /* the firmware fault of a firmware_fault stop */
  uint64_t steps[2];                                /* native steps retired per processor (report) */
  ScdNativeCd cd;                                   /* the sub kernel's CD layer (slice 2) */
  ScdNativeBram bram;                               /* the _BURAM service (slice 4) */
  ScdNativeBramCall mburam;                         /* the _mburam service (ADR 0372); the image of its call lies with the cartridge */
} ScdNativeFirmware;

/* ADR 0372 (scd_ram_cart.c): the external backup RAM cartridge, allocated only for a machine that has one. */
#define SCD_RAM_CART_MIN_BYTES 0x4000U
#define SCD_RAM_CART_MAX_BYTES 0x80000U
#define SCD_RAM_CART_MAX_BLOCKS (SCD_RAM_CART_MAX_BYTES / 64U)
typedef struct ScdRamCart {
  uint32_t size;                              /* a power of two, 16 KiB to 512 KiB */
  uint32_t id;                                /* the identification byte: size = 8 KiB << id */
  uint8_t protect;                            /* the last byte written to the write-protect register; bit 0: writes reach the memory */
  uint8_t bytes[SCD_RAM_CART_MAX_BYTES];
  uint64_t reads, writes;
  /* the native _mburam call in progress: the blocks it loaded or changed, as in ScdNativeBram */
  uint8_t loaded[SCD_RAM_CART_MAX_BLOCKS];
  uint8_t dirty[SCD_RAM_CART_MAX_BLOCKS];
  uint8_t image[SCD_RAM_CART_MAX_BYTES];
} ScdRamCart;

struct GenesisRasterFrameState; /* ADR 0406 */
struct GenesisFrameArtifact;
typedef struct ScdMachine {
  ScdCpu cpu[2];
  const ScdProgram *program;
  ScdGateArray ga;
  ScdCdc cdc;
  ScdCdd cdd;
  ScdDisc *disc;
  uint8_t prg_ram[SCD_PRG_RAM_BYTES];
  uint8_t subcode_buffer[128];           /* ADR 0368: the Gate Array's subcode buffer ($FF8100) */
  uint8_t word_ram[SCD_WORD_RAM_BYTES];   /* 2M layout; 1M banks are the word interleave of this array */
  uint8_t work_ram[SCD_WORK_RAM_BYTES];
  void *vdp_host;                         /* GenesisRuntime used only as the VDP device host (scd_vdp.c) */
  ScdStop stop;
  uint64_t now;                           /* tick of the instruction being executed */
  uint64_t instruction_budget;            /* remaining; 0 = exhausted */
  uint64_t device_log;                    /* FNV-1a over every device register access and device event */
  uint64_t prg_write_protect_drops;       /* sub writes ignored by the write protect */
  uint64_t ignored_writes;                /* writes with no effect (unused registers, unmapped Word RAM / PRG window, BIOS) */
  uint64_t sub_waits;                     /* sub instructions abandoned to wait for DTACK */
  uint8_t sub_wait_request;               /* set by a sub access that must wait for DTACK (the instruction is retried) */
  uint64_t sub_interrupts_taken[8];
  const ScdOverlayProgram *overlays;      /* NULL without disc-loaded modules (SEG-062 programs) */
  ScdOverlayState overlay[SCD_OVERLAY_MAX_GROUPS];
  ScdOverlayEvent overlay_log[SCD_OVERLAY_LOG];
  uint32_t overlay_events;                /* total events (the log keeps the first SCD_OVERLAY_LOG) */
  /* SEG-064-T002 (ADR 0142): BIOS-image profile state (all zero for the synthetic profile). */
  const ScdAuthentic *authentic;          /* the program's BIOS-image profile facts, or NULL */
  const uint8_t *bios;                    /* the verified BIOS image mapped at main $000000, or NULL */
  uint32_t bios_size;
  uint8_t sub_pristine;                   /* the sub has been reset and has not yet become runnable */
  uint8_t materialize;                    /* build pass: capture unknown epochs and RAM frontiers instead of stopping */
  uint32_t epochs;                        /* sub runnable epochs verified */
  int32_t epoch_image;                    /* index of the materialized image the last epoch matched, or -1 */
  uint64_t epoch_tick;                    /* tick of the last verified epoch */
  uint32_t capture_kind;                  /* 1 epoch snapshot, 2 RAM frontier (build pass) */
  uint32_t capture_length;                /* epoch snapshot length */
  uint8_t capture_bytes[8];               /* frontier live bytes */
  /* SEG-064-T003: main-side devices of the BIOS-image profile (scd_vdp.c). */
  uint32_t main_refresh_hold;             /* BIOS-image profile: the refresh delay was just charged; the instruction runs before an interrupt is taken */
  uint32_t main_irq_delay;                /* BIOS-image profile: instructions to execute before a main interrupt is recognised (VDP register #1 IE0 set while a vertical interrupt is pending) */
  uint64_t main_extra_ticks;              /* BIOS-image profile: bus wait added to the executing main instruction (Z80-window accesses), charged at its retire */
  uint32_t refresh_skip_cycles;           /* BIOS-image profile: the executing main instruction's refresh-skip cycles, set by its generated variant (ADR 0177) */
  uint64_t main_refresh_due;              /* BIOS-image profile: the instant from which the next main instruction loses the bus-refresh cycles */
  uint64_t vint_at;                       /* BIOS-image profile: tick at which the vertical interrupt of the last onset is requested (0: none due) */
  uint8_t pal;                            /* SEG-154-T009: index into scd_televisions: 0 NTSC (every program but a European native one), 1 = 50 Hz. Set at power-on, never changes */
  uint8_t display_240;                    /* the frame in progress has 240 active lines, not 224 (50 Hz with register #1 bit 3 set); latched at its onset */
  uint64_t vdp_onset;                     /* tick of the next VDP vertical-blank onset */
  uint8_t vint_pending;                   /* the VDP vertical interrupt is pending (requests level 6 while register #1 IE0 is set) */
  uint64_t z80_area_ignored_writes;       /* SEG-116 (ADR 0260): 68000 writes to the Z80 area while the 68000 did not hold the Z80 bus (discarded, as GPGX/ARES) */
  uint8_t z80_ran;                        /* the Z80 has been runnable (reset released, bus not requested): without an attached Z80 its RAM is not modelled */
  void *z80;                              /* SEG-114 (ADR 0258): the attached main-side Z80 (scd_z80.c), or NULL: the legacy rule above applies */
  uint8_t hint_counter;                   /* SEG-106 (ADR 0250): the H-interrupt line counter (reloaded from VDP register #10) */
  uint8_t hint_pending;                   /* the H-interrupt request is latched (requests level 4 while register #0 IE1 is set) */
  uint64_t hint_next;                     /* the next scan line (absolute index on the first-onset grid) the counter has not stepped */
  uint64_t hint_at;                       /* tick of the next line that latches the request while one could rise, else 0 */
  uint64_t hint_latched;                  /* requests latched (rising edges of hint_pending) */
  uint16_t hint_vector;                   /* $A12006: the low word of the main level-4 autovector (BIOS ROM $72) */
  uint64_t vdp_frames;                    /* vertical-blank onsets processed */
  uint64_t main_interrupts_taken[8];
  /* SEG-064-T004 */
  ScdPcm pcm;
  ScdGfx gfx;
  void *access_trace;                     /* SEG-064-T004 diagnostic (--access-trace): run-length-coded sub Gate Array accesses, or NULL */
  void *write_log;                        /* SEG-079 diagnostic (--ram-write-log): main BIOS reads and PRG/work RAM writes with the writer PC, or NULL */
  void *pcm_trace;                        /* SEG-102 diagnostic (--pcm-trace): one line per pointer read, or NULL */
  void *event_log;                        /* SEG-064-T004 diagnostic (--event-log): "<vblank count> <event>" lines, or NULL */
  uint8_t verify_only;                    /* SEG-064-T004: the generated variants verify their bytes and return (the handoff entry check) */
  void *coverage;                         /* SEG-064-T004 diagnostic (--coverage): executed instruction starts per processor, or NULL */
  /* SEG-065-T002 (ADR 0147): the internal backup RAM is a machine input. Absent (the default), every access is the typed stop
   * backup_ram_unsupported; present (--backup-ram), sub accesses read and write these bytes (contract section 4). */
  /* SEG-065-T002 (ADR 0147, BIOS-image profile): a 68K->VDP DMA freezes the main processor until the transfer ends (GPGX
   * vdp_dma_update: m68k.cycles = dma_endCycles); the instruction that armed it then completes from that tick. */
  uint64_t main_dma_until;                /* 0, or the tick at which the armed DMA ends */
  uint8_t main_dma_multi;                 /* the transfer spans more than one slot window (GPGX re-anchors at its end) */
  uint64_t main_dma_bank_until;           /* SEG-103: end tick of the last transfer read from the 1M bank (0: the last transfer was not); observer for RET/MODE changes during the wait */
  uint64_t vdp_dma_bank_count;            /* SEG-103: transfers read from the 1M bank */
  uint64_t wordram_mode_changes_in_dma;   /* SEG-103: sub-side RET/MODE changes that took effect while such a transfer waited (an unmodelled hazard, ADR 0238 question 11) */
  uint64_t vdp_dma_count, vdp_dma_stall_ticks;
  uint8_t backup_ram_present;
  uint8_t backup_ram[SCD_BACKUP_RAM_BYTES];
  uint64_t backup_ram_reads, backup_ram_writes;
  ScdRamCart *ram_cart;                   /* ADR 0372: the external backup RAM cartridge (--ram-cartridge), or NULL: the slot is open bus, as before */
  /* SEG-070-T002 (ADR 0149): the optional timed standard-pad machine input (--input-script), or NULL: then no pad event exists and
   * every behaviour and report is that of SEG-065. */
  struct ScdInput *input;
  ScdDynamicState dyn;                    /* SEG-100: runtime bindings of the program's dynamic images (idle without them) */
  ScdLedgerRange delivered[SCD_LEDGER_MAX];
  uint32_t delivered_count;
  uint8_t delivered_overflow;             /* more ranges than the ledger holds: the evidence is incomplete and is never used */
  ScdCdda cdda;                           /* SEG-104: CD-DA output (inert unless a host enabled it) */
  ScdMix mix;                             /* SEG-107: PCM synthesis and the mixed output timeline (inert unless a host enabled it) */
  struct ScdReloc *reloc;                 /* SEG-111 (ADR 0255): the build pass's bounded write-stream observer, or NULL (final programs never attach it) */
  /* SEG-148-T005 (ADR 0329): the mod layer's seams, all NULL in a program without a mod (the machine is then exactly what it was). */
  const struct ScdFrameHooks *frame_hooks; /* the mod phase scheduler's two dispatch boundaries */
  const uint8_t *pad_intercept;           /* two bytes: the eight three-button bits the guest reads on ports 1 and 2 instead of the physical pads', while a mod intercepts input */
  const struct ScdModState *mod_state;    /* SEG-148-T007: the codec of the save state's MODSTATE section (scd_mod_state.h) */
  /* SEG-148-T015: published by the mod layer of a program whose mod draws (platforms/sega-cd/mod/scd_mod_render.h): the compatibility table of the shared Genesis VDP presentation adapter and its
   * GENESIS_CAP_* grants, for the presentation target the viewer attaches. Host-side only: never serialized, hashed or read by guest semantics. NULL / 0 in every other program. */
  const struct GenesisNativeCompat *mod_present_compat;
  unsigned mod_present_caps;
  /* ADR 0406: a player's rumble sink, set by the SDL viewer (NULL headless: a request is counted and dropped). Host state, never saved, never read by the guest. */
  void (*mod_rumble)(void *ctx, uint32_t port, uint32_t low, uint32_t high, uint32_t duration_ms);
  void *mod_rumble_ctx;
  /* ADR 0406: the viewer's presentation effects (dither blending, ADR 0377) see every composed frame's per-line state, before any extension production. Host side only; NULL without a viewer. */
  void (*frame_rendered)(void *ctx, const uint8_t *vram, const struct GenesisRasterFrameState *raster, const struct GenesisFrameArtifact *native);
  void *frame_rendered_ctx;
  const struct ScdNativeProfile *native_profile; /* SEG-154-T009 (ADR 0371): what the program's firmware profile says; NULL for every program without the native firmware */
  ScdNativeFirmware native;               /* SEG-154 (ADR 0366): the native firmware's control state (inactive for every other program) */
} ScdMachine;

/* SEG-148-T005 (ADR 0329, docs/architecture/mod-execution-phases.md). Both run between instructions, take zero guest time and never advance the guest clock. */
typedef struct ScdFrameHooks {
  void *context;
  void (*start)(void *context, ScdMachine *m); /* at the top of every scheduler iteration; the scheduler acts once, before the first dispatch after reset (never after a state restore) */
  void (*onset)(void *context, ScdMachine *m); /* the vertical-blank onset at m->vdp_onset is the next device event: both processors are stopped strictly before it and none of its device events (the input sample included) has run. May be called more than once for one onset: the scheduler acts once */
} ScdFrameHooks;

/* The duration of one sub cycle in ticks for this machine's profile (ADR 0177). */
static inline const ScdTelevision *scd_tv(const ScdMachine *m) { return &scd_televisions[m->pal]; }
static inline uint32_t scd_display_lines(const ScdMachine *m) { return m->display_240 ? 240U : 224U; }
static inline uint64_t scd_sub_cycle_ticks(const ScdMachine *m) {
  return m->bios != NULL ? scd_tv(m)->sub_cycle_ticks : SCD_SUB_CYCLE_TICKS;
}

/* Physical memories whose bytes may hold executable images (for write invalidation). */
#define SCD_MEMORY_PRG 0U
#define SCD_MEMORY_WORD 1U  /* offset in the 2M layout */
#define SCD_MEMORY_WORK 2U

/* --- generated-code ABI ---------------------------------------------------------------------------------------------------- */

int scd_read(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, uint32_t *value, uint32_t pc);
int scd_write(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, uint32_t value, uint32_t pc);
/* Compare the live bytes at `address` with the compiled instruction's image bytes (byte_identity; comparison only). */
int scd_code_guard(ScdMachine *m, uint32_t cpu, uint32_t address, const uint8_t *expected, uint32_t length);
/* Retire one instruction of `cycles` CPU cycles. */
int scd_retire(ScdMachine *m, uint32_t cpu, uint32_t cycles);
/* Synchronous exception: frame on the SSP, handler from the processor's vector table (must be a compiled entry). */
int scd_raise(ScdMachine *m, uint32_t cpu, uint32_t vector, uint32_t stacked_pc, uint32_t entry_cycles, uint32_t pc);
int scd_rte(ScdMachine *m, uint32_t cpu, uint32_t *restored_pc, uint32_t pc);
int scd_rtr(ScdMachine *m, uint32_t cpu, uint32_t *restored_pc, uint32_t pc);
void scd_enter_stop(ScdMachine *m, uint32_t cpu);
int scd_fail(ScdMachine *m, uint32_t cpu, ScdStopClass stop_class, uint32_t pc, uint32_t detail);
int scd_fail_access(ScdMachine *m, uint32_t cpu, ScdStopClass stop_class, uint32_t pc, uint32_t address, uint32_t width, int is_write);
int scd_compiled(const ScdMachine *m, uint32_t cpu, uint32_t address);
/* SEG-064-T002 (ADR 0142): 1 when the live bytes at `address` equal `expected` (comparison only; never a stop). */
int scd_code_matches(ScdMachine *m, uint32_t cpu, uint32_t address, const uint8_t *expected, uint32_t length);
/* 1 when `address` of `cpu` reads Word RAM: a code fetch there is a Word RAM observation point (the CDC DMA and the graphics ASIC are brought up first). */
int scd_is_word_ram(uint32_t cpu, uint32_t address);
/* Side-effect-free view of executable RAM (work RAM, the PRG-RAM window, PRG RAM, owned Word RAM) for byte comparison, or NULL. */
const uint8_t *scd_code_byte(const ScdMachine *m, uint32_t cpu, uint32_t address);
/* The byte the main processor's instruction stream holds at `address` (BIOS image or RAM), or NULL where it is neither. */
const uint8_t *scd_main_stream_byte(const ScdMachine *m, uint32_t address);
/* Overlay selection for an address the per-PC dispatch does not own (scd_overlay.c). */
int scd_overlay_dispatch(ScdMachine *m, uint32_t cpu);
/* Write invalidation: `length` bytes at `offset` of `memory` changed; and: which memory a processor sees at an address changed. */
void scd_overlay_note_write(ScdMachine *m, uint32_t memory, uint32_t offset, uint32_t length);
void scd_overlay_note_view_change(ScdMachine *m);
/* The write hook as the runtime calls it: free for programs without modules (no overlay registry attached). */
#define SCD_OVERLAY_NOTE_WRITE(m, memory, offset, length) \
  do { \
    if ((m)->overlays != NULL) scd_overlay_note_write((m), (memory), (offset), (length)); \
    if ((m)->dyn.enabled) scd_dynamic_note_write((m), (memory), (offset), (length)); \
  } while (0)
void scd_overlay_attach(ScdMachine *m, const ScdOverlayProgram *overlays);
/* The address at which processor `cpu` sees byte `offset` of `memory`; *visible = 0 when it does not see it (scd_overlay.c). */
uint32_t scd_overlay_view_of(const ScdMachine *m, uint32_t cpu, uint32_t memory, uint32_t offset, int *visible);

/* SEG-100 (ADR 0221, scd_dynamic.c): the file-first dynamic images. Dispatch of a PC no static case and no overlay group owns; a computed-control
 * or exception-handler query; the write and view-change notifications that keep bindings honest; the end-of-run report. */
int scd_dynamic_dispatch(ScdMachine *m, uint32_t cpu, ScdStopClass refusal_stop);
uint32_t scd_dynamic_exec_cpu(void); /* the processor whose instruction a dynamic body is executing (the neutral computed-control authority's key) */
const uint32_t *scd_dynamic_lookup(uint32_t cpu, uint32_t pc);
int scd_dynamic_known(ScdMachine *m, uint32_t cpu, uint32_t pc);
void scd_dynamic_note_write(ScdMachine *m, uint32_t memory, uint32_t offset, uint32_t length);
void scd_dynamic_note_view_change(ScdMachine *m);
/* A program with dynamic images registers them before it starts (generated main); the field is not part of ScdProgram so that every other program is unchanged. */
void scd_dynamic_register(const ScdDynamicProgram *program);
/* SEG-132: the registered program (NULL when none): immutable build facts a snapshot binds into its identity. */
const ScdDynamicProgram *scd_dynamic_registered_program(const ScdMachine *m);
/* ADR 0361: may `cpu` hold a binding of `image` with byte 0 at `base`? An image that carries a declared main-CPU patch only for the main processor at its declared base. Both the search and the restore of a
 * saved binding ask this. */
int scd_dynamic_binding_permitted(const ScdDynamicImage *image, uint32_t cpu, uint32_t base);
void scd_dynamic_attach(ScdMachine *m);
void scd_dynamic_release(ScdMachine *m);
int scd_dynamic_write_coverage(const ScdMachine *m, const char *path);   /* ADR 0407 diagnostic */
void scd_dynamic_report(const ScdMachine *m, FILE *out);

/* --- machine ---------------------------------------------------------------------------------------------------------------- */

/* Establish the synthetic post-BIOS profile (contract section 9): IP and SP loaded from the disc's system area. */
int scd_machine_init(ScdMachine *m, const ScdProgram *program, ScdDisc *disc, uint64_t instruction_budget);
/* SEG-064-T002 (ADR 0142): the BIOS-image profile: `bios` (already verified against program->authentic) is mapped at main $000000,
 * the main processor resets from its vectors, the sub is held in reset; nothing is placed from the disc. */
int scd_machine_init_bios(ScdMachine *m, const ScdProgram *program, const ScdAuthentic *authentic, ScdDisc *disc, const uint8_t *bios,
                          uint32_t bios_size, uint64_t instruction_budget);
/* The sub's first runnable transition after a reset (ADR 0142 decision 3): verify live PRG RAM against the admitted images. */
int scd_sub_runnable_epoch(ScdMachine *m, uint32_t pc);
/* ADR 0368 (scd_subcode.c): the subcode channel of the sector under the head and the Gate Array's subcode buffer. */
uint16_t scd_subcode_crc(const uint8_t *data, uint32_t length);
int scd_subcode_q(const ScdDisc *disc, int32_t lba, uint32_t index, uint8_t q[12]);
void scd_subcode_sector(ScdMachine *m, int32_t lba, uint32_t index);
void scd_subcode_access(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t *value);

/* ADR 0366 section 2.12 (scd_native.c): the native firmware's snapshot state. The visitor sees every execution-affecting field in a fixed order (the snapshot
 * section's layout); `scd_native_state_valid` judges a restored state. */
typedef struct ScdNativeStateVisitor {
  void *context;
  void (*u32)(void *context, uint32_t *value);
  void (*u64)(void *context, uint64_t *value);
  void (*bytes)(void *context, uint8_t *data, uint32_t length);
} ScdNativeStateVisitor;
void scd_native_state_visit(ScdMachine *m, const ScdNativeStateVisitor *v);
int scd_native_state_valid(const ScdMachine *m);

/* SEG-154 (ADR 0366, scd_native.c): the native firmware. `scd_native_lookup` is the computed-control authority of the native entries (non-NULL:
 * (cpu, pc) is a native entry of the ABI table; the scheduler still requires its live marker before it runs the entry). The ROM shape is the
 * main $000000 image of a native program (SCD_NATIVE_ROM_BYTES bytes). `scd_native_entry_live` answers whether the live bytes at pc are a
 * native entry's marker (and its service); `scd_native_step` runs that entry's step (0 continue, 1 stop or sub DTACK wait, like a dispatch). */
const uint32_t *scd_native_lookup(uint32_t cpu, uint32_t pc);
uint32_t scd_native_rom_build(uint8_t *rom, const struct ScdNativeProfile *profile);
int scd_native_entry_live(const ScdMachine *m, uint32_t cpu, uint32_t pc, uint32_t *service);
int scd_native_step(ScdMachine *m, uint32_t cpu, uint32_t service);
int scd_native_sub_epoch(ScdMachine *m, uint32_t pc);
/* Length of the materialization snapshot of PRG RAM (end of the last non-zero byte, rounded up to 256). */
uint32_t scd_prg_snapshot_length(const ScdMachine *m);
ScdRunResult scd_machine_run(ScdMachine *m, uint64_t deadline);
/* ADR 0177 (BIOS-image profile main-processor bus timing; exposed for the synthetic fixtures): the refresh gate and the long-instruction
 * rule, the dynamic cycles of the instruction at the main pc that follow their own refresh bookkeeping, and the cycles of an autovector
 * interrupt exception of `cpu`. */
int scd_main_refresh_gate(ScdMachine *m, uint64_t ready);
void scd_main_refresh_note_instruction(ScdMachine *m, uint64_t ready, uint32_t cycles);
uint32_t scd_interrupt_entry_cycles(const ScdMachine *m, uint32_t cpu, uint32_t level);
uint64_t scd_machine_time(const ScdMachine *m);
void scd_machine_release(ScdMachine *m);

/* SEG-114 (ADR 0258): the optional main-side Z80. A program built with Z80 images (platforms/sega-cd/runtime/z80/scd_z80.c plus the generated
 * image units) registers these operations from its generated main, exactly like the dynamic-image registry; without a registration every
 * program keeps the legacy rule (once the Z80 has been runnable a main read of the Z80 area is the typed stop main_device_unsupported). */
/* SEG-132 (ADR 0279): the live pieces of the attached Z80 a snapshot stages and commits. Pointers refer to the live objects; `audio`/`audio_synced`/`audio_stopped` are NULL in a build
 * without the sound devices. `refuse` is non-zero (with a reason) when the attach is a build pass or has met a typed stop: such a machine is never snapshotted. */
typedef struct ScdZ80SnapshotView {
  void *machine;               /* GenesisZ80Machine * */
  void *audio;                 /* GenesisAudio * */
  uint64_t *audio_synced;      /* master ticks the sound devices were last synchronised to by the machine */
  uint8_t *audio_stopped;
  const char *refuse;
} ScdZ80SnapshotView;

typedef struct ScdZ80Ops {
  int (*attach)(ScdMachine *m);                           /* 0 = attached; called once, before the first instruction */
  void (*detach)(ScdMachine *m);
  int (*readable)(const ScdMachine *m);                   /* may the main processor read the Z80 area? (always: an isolated or quiesced Z80 is read as it stands) */
  int (*classify_stop)(const ScdMachine *m, uint32_t stop_class, uint32_t diagnostic, uint32_t *detail); /* a host route stop that is the Z80's */
  void (*finish)(ScdMachine *m);                          /* bring the Z80 to the machine time (report/digest) */
  int (*export_epochs)(ScdMachine *m, const char *dir);   /* build pass: write the unknown image epochs; 0 = ok */
  void (*report)(const ScdMachine *m, FILE *out);         /* the "z80" JSON object's members, after the opening brace */
  /* SEG-115 (ADR 0259): the shared YM2612 and PSG. Both are NULL for a program built without the sound devices (their accesses are then accepted and discarded, as in M18). */
  void (*audio_sync)(ScdMachine *m, uint64_t tick);       /* run the Z80 and the devices to guest time `tick` (never beyond a time a main access can still precede) */
  int (*audio_frame)(ScdMachine *m, uint64_t frame, int32_t out[2]); /* the FM/PSG part of mixed output frame `frame` (L, R); 0 = none yet */
  /* SEG-132 (ADR 0279): the attached Z80 machine and sound devices for the snapshot codec (scd_snapshot.c stages and commits them with the Genesis section codecs).
   * Returns 0 and the live GenesisZ80Machine / GenesisAudio (the latter NULL in a build without the sound devices: then the snapshot refuses the configuration); non-zero when no Z80
   * is attached, or when it is a build pass (`pass`/`unmodelled`/unknown epochs: never snapshotted). Optional (NULL = the program has no snapshot support for its Z80). */
  int (*snapshot_parts)(ScdMachine *m, struct ScdZ80SnapshotView *view);
} ScdZ80Ops;
void scd_z80_register(const ScdZ80Ops *ops);
const ScdZ80Ops *scd_z80_registered_ops(void);

/* SEG-065-T002: install the backup RAM machine input (exactly SCD_BACKUP_RAM_BYTES bytes); 0 on success, -1 on a wrong length. */
int scd_backup_ram_install(ScdMachine *m, const uint8_t *bytes, size_t length);
/* ADR 0372: insert a backup RAM cartridge holding `bytes`. 0 on success; -1 for a length that is no supported size, or when there already is one. */
int scd_ram_cart_supported(size_t length);
int scd_ram_cart_blank(const ScdMachine *m);   /* a cartridge is in the slot and holds exactly the freshly formatted image of its capacity */
int scd_ram_cart_install(ScdMachine *m, const uint8_t *bytes, size_t length);
void scd_ram_cart_release(ScdMachine *m);
/* One byte- or word-wide access of the main processor to $400000-$7FFFFF; the machine has a cartridge. */
void scd_ram_cart_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value);

/* --- SEG-070-T002 (ADR 0149): timed standard-pad machine input (scd_input.c) ------------------------------------------------- */

#define SCD_INPUT_MAX_EVENTS 4096U
#define SCD_INPUT_MAX_SCRIPT_BYTES 65536U
#define SCD_INPUT_MAX_LINE 256U
#define SCD_INPUT_LOG_MAX 65536U
typedef struct ScdInputEvent {
  uint64_t tick;  /* absolute machine tick since reset (500,000 ticks per master clock) */
  uint8_t port;   /* 1 or 2 */
  uint8_t press;  /* 1 press, 0 release */
  uint16_t mask;  /* GENESIS_PAD_* bits */
} ScdInputEvent;
typedef struct ScdInputRead {
  uint64_t tick;   /* machine time of the reading instruction */
  uint64_t onset;  /* vertical-blank onsets processed before it */
  uint8_t port;
  uint8_t value;
} ScdInputRead;
typedef struct ScdInput {
  ScdInputEvent *events;
  size_t count, next;
  uint16_t pad[2];                   /* the state applied so far, per port */
  ScdInputRead *log;                 /* data-port reads, in order (bounded; NULL when not logging) */
  size_t log_count, log_dropped;
  uint64_t reads[2];
  /* SEG-078-T001 (ADR 0204): live recording. A live input is an ordinary script whose events are appended at the machine's own
   * frame boundaries; `live_pad` is the state after the last appended event and `script_bytes` the size of its serialisation. */
  uint8_t live;
  uint8_t recording;                 /* the events are kept for a script; otherwise applied events are discarded (a long session has no limit) */
  size_t compacted;                  /* events discarded so far (the report counts them) */
  uint64_t live_last_tick;           /* the tick of the last appended event */
  uint16_t live_pad[2];
  size_t script_bytes;
  uint32_t ram_cart_bytes;           /* SEG-154: the script's `ram-cartridge` declaration (0: none) */
  uint8_t pad_type[2];               /* ADR 0421: the script's `pads` declaration (GenesisPadType; three-button when it declares none) */
  uint8_t pads_fixed;                /* a recording's pads are decided once, before its first event */
} ScdInput;
/* Parse and validate a script (`error` receives the refusal class and `line` its 1-based line); `events` has room for
 * SCD_INPUT_MAX_EVENTS. Returns 0 on success. Nothing is applied. */
int scd_input_parse(const char *text, size_t length, ScdInputEvent *events, size_t *count, const char **error, unsigned *line);
/* Install a script into the machine (0 on success, otherwise the refusal class in *error); `log` enables the read log. */
int scd_input_install(ScdMachine *m, const char *text, size_t length, int log, const char **error, unsigned *line);
uint64_t scd_input_next_event(const ScdMachine *m);
/* Apply every event due at or before `until`, in script order. */
void scd_input_advance(ScdMachine *m, uint64_t until);
void scd_input_note_read(ScdMachine *m, uint32_t port, uint32_t value);
void scd_input_report(const ScdMachine *m, FILE *out);
int scd_input_write_log(const ScdMachine *m, const char *path);
void scd_input_release(ScdMachine *m);
/* --- SEG-078-T001 (ADR 0204): live pad input and its recording --------------------------------------------------------------- */
typedef enum ScdLiveSample {
  SCD_LIVE_SAMPLE_OK = 0,
  SCD_LIVE_SAMPLE_CAPACITY,   /* the transition would exceed the script grammar's event or byte limit: nothing was appended */
  SCD_LIVE_SAMPLE_PASSED,     /* the tick is not strictly after every device event and instruction already executed */
  SCD_LIVE_SAMPLE_NO_INPUT    /* no live input is installed */
} ScdLiveSample;
/* Install an empty (header-only) script that accepts live samples; `log` enables the data-port read log. `record` keeps the events (and applies the
 * grammar's limits); without it an applied event is discarded at the next sample, so an unrecorded session is unbounded. 0 on success. */
int scd_input_live_begin(ScdMachine *m, int log, int record);
/* Record that the host's port-1 pad is `pad1` from machine tick `tick` on: the differing buttons become transitions appended to the
 * script (releases then presses, canonical button order) and are applied by the ordinary script machinery when the machine reaches
 * `tick`. The tick must be greater than the time of every instruction and device event already executed (m->now) and than the last
 * recorded tick (so one tick never touches a button twice). All or nothing: at the grammar's limits (4,096 events, 65,536 bytes) nothing is appended. */
/* SEG-154: a recording made with a (freshly formatted) backup RAM cartridge says so; before the first event. */
void scd_input_live_declare_cartridge(ScdMachine *m, uint32_t bytes);
ScdLiveSample scd_input_live_sample(ScdMachine *m, uint64_t tick, uint16_t pad1);
/* ADR 0421: the pads (GenesisPadType) a live host has plugged in. A recording takes the first call's and declares them; later calls change nothing there. */
void scd_input_live_pads(ScdMachine *m, const uint8_t type[2]);
/* The pad the disc's own header asks for (GenesisPadType; the device support field of its system area); three-button when it cannot be read. */
int scd_input_game_pad_type(const ScdMachine *m);
/* The recorded script as grammar text; returns its length, or 0 when `capacity` is too small or no live input is installed. The text
 * is re-parsed by the script validator before it is returned (a recorder defect is an error, never an invalid file). */
size_t scd_input_serialize(const ScdMachine *m, char *out, size_t capacity);
int scd_input_live_write(const ScdMachine *m, const char *path);
/* The device host's pad mask for a port (scd_vdp.c owns the Genesis runtime). */
void scd_vdp_set_pad(ScdMachine *m, uint32_t port, uint16_t mask);
void scd_vdp_set_pad_type(ScdMachine *m, uint32_t port, int type); /* ADR 0421: GenesisPadType */

/* Device internals shared between runtime translation units. */
void scd_log(ScdMachine *m, uint32_t kind, uint32_t address, uint32_t value);
int scd_ga_main_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
int scd_ga_sub_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
void scd_update_sub_interrupt(ScdMachine *m);
void scd_raise_sub_level(ScdMachine *m, uint32_t level);
void scd_devices_advance(ScdMachine *m, uint64_t until);
uint64_t scd_devices_next_event(const ScdMachine *m);
/* 1 when a device can still raise sub interrupt `level` without processor action (the STOP wake rule). */
int scd_devices_can_raise(const ScdMachine *m, uint32_t level);
int scd_vdp_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
int scd_vdp_init(ScdMachine *m);
/* Diagnostics (--dump-dir): vram.bin, cram_be.bin, vsram.bin as guest bytes and vdp_regs.bin, one byte per register. */
int scd_vdp_dump(ScdMachine *m, const char *dir);
/* SEG-064-T003 (BIOS-image profile): the main processor's Genesis devices besides the VDP ports, the vertical-blank event, the main
 * interrupt request level and its acknowledge, and the open-bus value. */
int scd_main_device_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
/* SEG-065-T003 (ADR 0147): capture the frame whose active display ends at vertical-blank onset number `onset` (>= 2, BIOS-image
 * profile, at most 8) into `dir`: the per-line VDP state is sampled at each active line's start and rendered by the existing renderer. */
/* ADR 0177: master clocks (7 per main cycle) and ticks since the origin of the frame containing tick `t` (the last onset). */
uint64_t scd_frame_ticks_since_origin(const ScdMachine *m, uint64_t t);
int scd_vdp_capture_request(ScdMachine *m, uint64_t onset, const char *dir);
/* SEG-078-T001 (ADR 0204): continuous completed-frame presentation. Every frame (not only chosen onsets) has its per-line state sampled
 * by the capture path's observer instants and is rendered once at its vertical-blank onset; the machine's behaviour and every report
 * field other than the presentation counters are unchanged. The first frame (the power-on run-in) never has its first lines and is
 * counted skipped. Only the BIOS-image profile; 0 on success. */
int scd_vdp_present_enable(ScdMachine *m);
/* The frame completed at the latest onset (valid until the machine next runs), or NULL when none is new since the last call. */
const struct GenesisFrameArtifact *scd_vdp_present_take(ScdMachine *m, uint64_t *onset);
/* SEG-119 (ADR 0262): attach (or, with NULL, detach) the viewer's presentation-only Level 2 extension target (frame_extension.h). While attached and
 * `request` is set, every successfully composed presentation frame is followed by one producer call on the frame's own VRAM and per-line state; the
 * result is stamped with that frame's number (the `onset` scd_vdp_present_take returns). Nothing here touches guest state; no target = no work.
 * -1 when the machine has no VDP host. */
struct GenesisFrameExtension;
int scd_vdp_present_set_extension(ScdMachine *m, struct GenesisFrameExtension *extension);
/* SEG-148-T015: the attached presentation-only target (NULL = none). */
struct GenesisFrameExtension *scd_vdp_present_extension(const ScdMachine *m);
/* SEG-148-T015 (ADR 0358): the active-display VRAM journal of the presented frames, kept only while presenting to a target carrying a mod's compatibility table (GenesisFrameExtension::compat): every VRAM
 * byte written between the frame's line 0 and its onset, attributed to the scan line of its effect on the Sega CD timeline. The native frame never uses it; the extension and the exact-frame view do.
 * `scd_vdp_present_journal`: 1 when the frame presented last had a journal (then *bytes = its active-display VRAM byte writes), 0 when it had none (not journaled, overflow, the first frame after a restore).
 * `scd_vdp_present_frame_start_vram`: the journal's frame-start VRAM (the `vram` a journaled frame hands to its provider). `scd_vdp_present_journal_overflows`: frames whose journal overflowed. */
int scd_vdp_present_journal(const ScdMachine *m, uint32_t *bytes);
const uint8_t *scd_vdp_present_frame_start_vram(const ScdMachine *m);
uint64_t scd_vdp_present_journal_overflows(const ScdMachine *m);
/* Frames whose journal was declined because an effect's line could not be represented (a transfer of the vertical blank still running at line 0; an effect before the end of an earlier DMA or fill). */
uint64_t scd_vdp_present_journal_declines(const ScdMachine *m);
void scd_vdp_present_counts(const ScdMachine *m, uint64_t *rendered, uint64_t *skipped, uint64_t *rejected);
/* SEG-132 (ADR 0279): the snapshot's view of the main-side Genesis device host (scd_vdp.c owns the type). `scd_vdp_host_access` hands out the live device host (a GenesisRuntime), the
 * frame-in-progress raster samples and the line-0 VRAM copy as raw memory (the snapshot codec stages copies and commits with memcpy: no pointer inside them is ever changed) and copies
 * out the execution-affecting scalar fields; `scd_vdp_host_set_fields` is the commit-time inverse (a completed frame awaiting presentation is dropped: it belongs to the abandoned future). */
typedef struct ScdVdpHostFields {
  uint32_t fifo_cycles[4];
  uint32_t fifo_idx;
  uint64_t fill_end;
  int32_t capture_line;
  uint32_t capture_lines_done;
  uint64_t capture_line_tick;
  void *raster_extra;          /* SEG-154-T009: the samples of lines 224-239 of a 50 Hz frame (GENESIS_RASTER_EXTRA_LINES GenesisRasterLine) */
  uint8_t dma_armed;
  uint8_t present;
  uint8_t present_ready;
  uint32_t capture_count;      /* diagnostic frame captures requested (a snapshot capture refuses a machine that has any) */
  uint32_t capture_taken;      /* of those, the captures no longer pending (a restore refuses a machine that has any: they would describe an abandoned timeline) */
} ScdVdpHostFields;
int scd_vdp_host_access(ScdMachine *m, void **host, size_t *host_bytes, void **raster, size_t *raster_bytes, void **vram_line0, size_t *line0_bytes, ScdVdpHostFields *fields);
void scd_vdp_host_set_fields(ScdMachine *m, const ScdVdpHostFields *fields);
/* The canonical frame digest (ADR 0146 decision 5), the same SHA-256 as a capture report's `sha256`. */
void scd_frame_sha256(const struct GenesisFrameArtifact *frame, char out[65]);
/* Ticks of one video frame of this machine (the distance between successive vertical-blank onsets). */
uint64_t scd_frame_ticks(const ScdMachine *m);
void scd_vdp_capture_report(const ScdMachine *m, FILE *out);
int scd_vdp_capture_line_due(const ScdMachine *m, uint64_t until);
uint64_t scd_vdp_next_event(const ScdMachine *m);
void scd_vdp_event(ScdMachine *m);
uint32_t scd_main_request_level(const ScdMachine *m);
uint32_t scd_main_wake_level(const ScdMachine *m);
void scd_main_interrupt_acknowledge(ScdMachine *m, uint32_t level);
int scd_open_bus(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, uint32_t *value, uint32_t pc);
void scd_vdp_release(ScdMachine *m);
/* SEG-064-T004: a word read of the CDC host-data register by the main (cpu_access 2) or sub (3) processor; *word is the value read. */
void scd_cdc_host_read(ScdMachine *m, uint32_t cpu_access, uint32_t *word);
/* Bring an in-flight CDC DMA up to the current instruction tick (every Word RAM / CDC observation point). */
int scd_cd_observe(ScdMachine *m);
void scd_ledger_note(ScdMachine *m, uint32_t lba);
int scd_cdc_sub_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
/* SEG-064-T004 diagnostics: executed-instruction-start coverage (scd_coverage.c). Enabled only by the program driver's --coverage flag. */
int scd_event_open(ScdMachine *m, const char *path);
void scd_event(ScdMachine *m, const char *kind, uint32_t detail);
void scd_event_close(ScdMachine *m);
int scd_trace_open(ScdMachine *m, const char *path);
/* SEG-111 (ADR 0255, scd_reloc.c): build-pass-only observer of bounded RAM write streams. Classes of a data read, in the reading processor's space. */
#define SCD_RELOC_CLASS_NONE 0U
#define SCD_RELOC_CLASS_WORK 1U
#define SCD_RELOC_CLASS_PRG 2U
#define SCD_RELOC_CLASS_WORD 3U
#define SCD_RELOC_CLASS_ROM 4U
#define SCD_RELOC_CLASS_DEVICE 5U
int scd_reloc_attach(ScdMachine *m);
void scd_reloc_release(ScdMachine *m);
void scd_reloc_note_read(ScdMachine *m, uint32_t cpu, uint32_t klass, uint32_t address, uint32_t width, uint32_t value);
void scd_reloc_note_write(ScdMachine *m, uint32_t cpu, uint32_t memory, uint32_t offset, uint32_t destination_address, uint32_t width,
                          uint32_t value, int dropped, uint32_t pc);
void scd_reloc_note_foreign(ScdMachine *m, uint32_t memory, uint32_t offset, uint32_t length);
void scd_reloc_report(const ScdMachine *m, FILE *out);
/* SEG-079 diagnostic (--ram-write-log, local only, outside the program identity): 16-byte little-endian records
 * {u8 kind, u8 width, u8 cpu, u8 0, u32 offset, u32 value, u32 pc}; kind 1 = PRG RAM write, 2 = work RAM write, 3 = main BIOS-window read. */
int scd_wlog_open(ScdMachine *m, const char *path);
void scd_wlog(ScdMachine *m, uint32_t kind, uint32_t cpu, uint32_t offset, uint32_t width, uint32_t value, uint32_t pc);
void scd_wlog_close(ScdMachine *m);
void scd_trace_ga(ScdMachine *m, uint32_t cpu, uint32_t offset, uint32_t width, int is_write, uint32_t value);
void scd_trace_close(ScdMachine *m);
int scd_coverage_enable(ScdMachine *m);
void scd_coverage_note(ScdMachine *m, uint32_t cpu, uint32_t pc);
int scd_coverage_write(const ScdMachine *m, const char *path);
void scd_coverage_release(ScdMachine *m);
/* SEG-064-T004: the graphics ASIC (scd_gfx.c). */
int scd_gfx_register_access(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
void scd_gfx_sync(ScdMachine *m, uint64_t now);
uint64_t scd_gfx_next_event(const ScdMachine *m);
int scd_gfx_can_raise(const ScdMachine *m);
void scd_gfx_reset(ScdMachine *m);
/* SEG-064-T004: the sub's PCM area ($FF0000-$FF7FFF; offset within it). */
void scd_pcm_reset(ScdMachine *m);
/* Apply every sample event strictly before `tick` (ADR 0233). Exposed for the focused device test; the machine calls it from each access. */
void scd_pcm_sync(ScdMachine *m, uint64_t tick);
/* SEG-107 (scd_pcm.c): bring the PCM chip and the output timeline up to guest `tick` (frames with T_n < tick are produced and handed to the sink). */
void scd_mix_advance(ScdMachine *m, uint64_t tick);
/* The drive delivered audio sector `lba` of `track_index` (unscaled frames) at m->now; `new_run` = it does not continue the run in progress. */
void scd_mix_cdda(ScdMachine *m, const int16_t *raw, int32_t lba, uint32_t track_index, int new_run);
/* The drive stopped reporting the run (SEG-104 interruption) at m->now. */
void scd_mix_cdda_end(ScdMachine *m);
int32_t scd_cdda_scale(int32_t sample, uint32_t volume);
int scd_pcm_trace_open(ScdMachine *m, const char *path);
void scd_pcm_trace_close(ScdMachine *m);
int scd_pcm_access(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
int scd_word_ram_access(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc);
/* Word RAM ownership changes driven by the Gate Array (scd_word_ram.c). */
int scd_word_ram_main_mode_write(ScdMachine *m, uint32_t value, uint32_t pc);
/* SEG-103-T002: in 1M mode, the 2M-layout byte offset of the main processor's bank at 128 KiB bank offset `offset` (the view of scd_word_ram_access). */
uint32_t scd_word_ram_main_bank_physical(const ScdMachine *m, uint32_t offset);
int scd_word_ram_sub_mode_write(ScdMachine *m, uint32_t value, uint32_t pc);
/* CDC DMA control shared with the Word RAM logic (scd_cd.c). */
void scd_cdc_dma_halt_2m(ScdMachine *m);
void scd_cdc_dma_resume_2m(ScdMachine *m);
/* Peripheral reset (sub writes RES0 = 0) and CDD activity bookkeeping. */
void scd_peripheral_reset(ScdMachine *m);
int scd_cdd_active(const ScdMachine *m);
void scd_cdd_refresh(ScdMachine *m, int was_active);
/* ADR 0177: (re)anchor the 75 Hz drive grid at tick `at` and the first drive-tick instant strictly after `t` (t >= the anchor). */
void scd_cdd_anchor(ScdMachine *m, uint64_t at);
uint64_t scd_cdd_grid_after(const ScdMachine *m, uint64_t t);
void scd_devices_power_on(ScdMachine *m);
/* SEG-104 (scd_cdda.c). Reset restores the fader and ends playback; the host's sink and `enabled` survive. */
void scd_cdda_reset(ScdMachine *m);
void scd_cdda_fader_write(ScdMachine *m, uint32_t offset, uint32_t width, uint32_t value);
/* Called by the drive tick: produce `lba` (an audio sector). Returns 1 on a typed stop (the sector could not be read). */
int scd_cdda_play(ScdMachine *m, int32_t lba, uint32_t track_index);
void scd_cdda_silent_tick(ScdMachine *m);
void scd_cdda_interrupt(ScdMachine *m);

/* Program driver: parses argv, opens the disc, runs, writes the report and the frame. */
int scd_program_main(const ScdProgram *program, int argc, char **argv);
int scd_program_main_overlays(const ScdProgram *program, const ScdOverlayProgram *overlays, int argc, char **argv);
/* SEG-064-T002 (ADR 0142): the BIOS-image profile's driver: additionally --bios <image> (required) and --materialize-dir <dir>. */
int scd_program_main_bios(const ScdProgram *program, const ScdAuthentic *authentic, int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif
