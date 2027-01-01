/* SEG-062 (ADR 0128): the main CPU's VDP ports are served by the existing Genesis VDP device. A zero-initialised GenesisRuntime is
 * held only as the device host; main accesses to the VDP window go through genesis_route_access unchanged. VDP DMA would read the
 * Genesis host's memory, not the Sega CD's, so any register-1 write that enables DMA (M1, bit 4) is the typed stop
 * vdp_dma_unsupported before it reaches the device.
 *
 * SEG-064-T003 (BIOS-image profile only; contract section 16): the same host also serves the main processor's other Genesis devices
 * - the I/O ports, the Z80 bus request / reset lines and the Z80 RAM window, the PSG - and its time follows the machine: before every
 * access the host's master clock is set to the machine time (one master clock = 500,000 ticks), so the VDP status and HV counter
 * are the Genesis runtime's projections of the executed schedule. The vertical-blank onset is a machine device event; the VDP's
 * vertical interrupt is the main processor's level-6 request (GPGX `vint_pending`: set at every onset, requested while register #1
 * IE0 is set, cleared by the acknowledge). Without an attached Z80 (SEG-114, ADR 0258: scd_z80.c) the Z80 never executes here: once it has been runnable, any main read of the Z80 area (its
 * RAM, YM2612) is the typed stop main_device_unsupported. What a running Z80 would do on the 68000 side through its bank window (work
 * RAM, VDP/PSG writes) is not modelled and cannot be detected here: a recorded deviation (contract sections 12 and 16). Setting the
 * H-interrupt enable is a typed stop at the write (the line counter is not modelled). */
#include "scd_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime.h"
#include "scd_native_abi.h"
#include "checkpoint_evidence.h"
#include "vdp_render.h"
#include "../../../libs/device/sega/genesis/include/segarecomp/device/sega/genesis/controller_io_contract.h"

#define SCD_MASTER_TICK_TICKS UINT64_C(500000) /* ticks per Genesis master clock: the main cycle (3,500,000 ticks) is 7 of them */
/* The frame of this machine (`m` in scope): 262 lines, or the 313 of the 50 Hz machine (SEG-154-T009, ADR 0371); its vertical blank - status bit 3, the unrestricted access window - is the lines from the
 * onset up to the frame's last one, 262 - 224 - 1 = 37 on NTSC, 88 or 72 (240-line display) at 50 Hz (GPGX system_frame_scd, vdp_dma_update: lines_per_frame - viewport.h - 1). */
#define SCD_FRAME_TICKS (scd_tv(m)->frame_ticks)
#define SCD_FRAME_LINES (scd_tv(m)->lines_per_frame)
#define SCD_VDP_BLANK_LINES (SCD_FRAME_LINES - scd_display_lines(m) - 1U)
#define SCD_ONSET_TICKS ((uint64_t)GENESIS_NTSC_VBLANK_ONSET_TICK * SCD_MASTER_TICK_TICKS) /* the synthetic profile's first onset */

#define SCD_LINE_TICKS ((uint64_t)GENESIS_NTSC_MASTER_TICKS_PER_LINE * SCD_MASTER_TICK_TICKS)
#define SCD_CAPTURE_MAX 8U

/* SEG-065-T003 (ADR 0147): one requested frame capture - the frame whose active display ends at vertical-blank onset `onset`. */
typedef struct ScdFrameCapture {
  uint64_t onset;          /* 1-based onset count (m->vdp_frames after the onset event) */
  uint32_t status;         /* 0 pending, 1 written, 2 unsupported VDP state, 3 render failed, 4 output failed, 5 incomplete lines */
  uint32_t lines;          /* active lines captured */
  /* Endpoint comparison only: the number of VRAM bytes that differ between the snapshot taken when line 0 begins and VRAM at the
   * vertical-blank onset. Zero means those two images are byte-identical; it is not a write trace (writes that restore the original
   * byte, or transient changes that do not survive to the onset, are not counted). The name is kept for report compatibility. */
  uint32_t vram_display_changes;
  uint16_t width, height;
  char sha256[65];         /* digest of the canonical frame file */
} ScdFrameCapture;

/* The device host and, for the BIOS-image profile, the BIOS image as the host's read-only region (a 68K->VDP DMA source). */
typedef struct ScdVdpHost {
  GenesisRuntime host; /* first member: m->vdp_host points at it */
  GenesisOwnedCartridgeRegion regions[2]; /* [0] the BIOS image; [1] 2M Word RAM as the main processor sees it (SEG-064-T004) */
  /* SEG-103-T002 (ADR 0239): the 1M Word RAM bank as the main processor sees it, staged for ONE synchronous transfer (at most one 128 KiB DMA
   * window): a read-only data copy of the guest-visible bank words in source order, with the VDP's window wrap. */
  GenesisOwnedCartridgeRegion stage_region;
  uint8_t stage[SCD_WORD_RAM_BYTES / 2U];
  /* SEG-065-T003: frame capture (a pure observer: line instants are extra device-event boundaries, no guest state changes) */
  const char *capture_dir;
  uint32_t capture_count;
  ScdFrameCapture captures[SCD_CAPTURE_MAX];
  int32_t capture_line;        /* next active line to sample in the frame being captured, or -1 */
  uint32_t capture_lines_done; /* active lines sampled for the frame being captured */
  uint64_t capture_line_tick;
  GenesisRasterFrameState raster;
  GenesisRasterLine raster_extra[GENESIS_RASTER_EXTRA_LINES]; /* SEG-154-T009: lines 224-239 of a 240-line frame */
  uint8_t vram_line0[GENESIS_VDP_VRAM_BYTES];
  GenesisFrameArtifact frame;
  uint8_t dma_armed;           /* SEG-065-T002: the access being routed performs a 68K->VDP DMA */
  /* SEG-071-T002 (ADR 0177): the reference's cycle-accurate VDP port timing (core/vdp_ctrl.c), BIOS-image profile: the data-port write
   * FIFO (per frame, in master clocks since the frame's origin, the onset) and the end of a VRAM fill (the DMA-busy status bit). */
  uint32_t fifo_cycles[4];
  uint32_t fifo_idx;
  uint64_t fill_end;           /* tick at which the last fill ends (0: none in flight) */
  /* SEG-078-T001 (ADR 0204): continuous completed-frame presentation. */
  uint8_t present;             /* every frame is sampled and rendered at its onset */
  uint8_t present_ready;       /* a completed frame awaits scd_vdp_present_take */
  uint64_t present_onset;      /* the onset number of the awaiting frame */
  uint64_t present_rendered, present_skipped, present_rejected;
  /* SEG-119 (ADR 0262): the viewer's optional presentation-only extension target (frame_extension.h). Host-side only: never serialized, hashed or
   * read by guest semantics. NULL = absent = exactly the unextended behaviour (no extension code runs). */
  GenesisFrameExtension *extension;
  /* SEG-148-T015 (ADR 0358): the active-display VRAM journal of a presented frame, kept ONLY while presenting to a target with a mod's compatibility table (a Vanilla presentation never opens it). The
   * Genesis structures and journal function are reused unchanged: `journal` is the device host's `live_raster` while open, so every VRAM byte the host writes (CPU data port, 68K->VDP DMA from any source,
   * fill) is appended by genesis_raster_journal_vram; this unit then re-attributes the bytes of each access to the scan line of their effect on the Sega CD timeline (the data-port FIFO slot, the DMA / fill
   * slot model) and drops the effects that land after the onset (vertical blank). Opened at line 0 (journal.frame.vram_start = the VRAM then), closed at the onset. The native frame never uses it
   * (it keeps rendering from the onset VRAM: unchanged); the extension producer and the exact-frame view do. Host-side only: never serialized or hashed; a restore drops it (that frame presents
   * without a journal). */
  GenesisRasterCapture journal;
  uint64_t journal_line0;      /* tick at which the journaled frame's line 0 began */
  uint64_t journal_onset;      /* the onset that ends it */
  uint8_t jw_words, jw_fill, jw_dma; /* the access being routed: data-port words (their effect times below), a fill, a 68K->VDP DMA */
  uint64_t jw_eff[2];          /* effect of each data-port word, master clocks since the frame origin */
  uint64_t jw_fill_start, jw_dma_start; /* ticks */
  /* SEG-148-T015: what the line-ordered journal cannot place. `dma_end` with `fill_end`: a DMA or fill still running when line 0 begins is already in the line-0 image. `journal_spread_line`: the last line
   * of a DMA / fill of the journaled frame (GENESIS_RASTER_MAX_LINES when it runs past the onset); an effect before it was appended after entries that happen later. Either declines that frame. */
  uint64_t dma_end;
  uint32_t journal_spread_line;
  uint64_t journal_declines;
  uint8_t journal_last_valid;  /* the frame presented last had a journal */
  uint32_t journal_last_bytes; /* its active-display VRAM byte writes */
} ScdVdpHost;

#define SCD_HINT_FRAME_LINES SCD_FRAME_LINES
#define SCD_HINT_ANCHOR (scd_tv(m)->first_onset_mclk * SCD_MASTER_TICK_TICKS)
#define SCD_HINT_BIAS ((uint64_t)GENESIS_NTSC_VBLANK_ONSET_LINE * SCD_LINE_TICKS + SCD_FRAME_TICKS * (SCD_HINT_ANCHOR / SCD_FRAME_TICKS + 1U) - SCD_HINT_ANCHOR)

static uint64_t scd_hint_line_of(const ScdMachine *m, uint64_t t) { return (t + SCD_HINT_BIAS) / SCD_LINE_TICKS; }
static uint64_t scd_hint_line_start(const ScdMachine *m, uint64_t line) { return line * SCD_LINE_TICKS - SCD_HINT_BIAS; }

int scd_vdp_init(ScdMachine *m) {
  ScdVdpHost *h = (ScdVdpHost *)calloc(1U, sizeof(ScdVdpHost));
  m->vdp_host = h;
  m->vdp_onset = m->bios != NULL ? scd_tv(m)->first_onset_mclk * SCD_MASTER_TICK_TICKS : SCD_ONSET_TICKS;
  if (h == NULL) return 1;
  if (m->native_profile != NULL) /* SEG-154-T009: the territory bits of the version register, from the firmware profile */
    h->host.region_profile = m->native_profile->region == SCD_NATIVE_REGION_JAPAN ? (uint8_t)SEGARECOMP_GENESIS_REGION_JAPAN_NTSC
                             : m->native_profile->region == SCD_NATIVE_REGION_EUROPE ? (uint8_t)SEGARECOMP_GENESIS_REGION_EUROPE_PAL : (uint8_t)SEGARECOMP_GENESIS_REGION_USA_NTSC;
  h->host.video.onset_phase = (m->vdp_onset / SCD_MASTER_TICK_TICKS) % GENESIS_NTSC_MASTER_TICKS_PER_FRAME; /* the blank the status bits, V counter and Z80 interrupt report */
  if (m->pal) { /* the host's status bits, V counter and Z80 interrupt follow this machine's schedule */
    h->host.video.lines_per_frame = SCD_FRAME_LINES;
    h->host.video.display_lines = scd_display_lines(m);
    h->host.video.onset_phase = scd_tv(m)->first_onset_mclk; /* less than a frame */
  }
  h->capture_line = -1; /* SEG-065-T003: no line sampling until a requested frame begins */
  m->hint_counter = 0xFFU; /* GPGX vdp_reset: h_counter = 0xFF, hint_pending = 0 */
  m->hint_next = scd_hint_line_of(m, 0U);
  m->hint_at = 0U;
  if (m->bios != NULL) {
    h->regions[0].begin = 0U;
    h->regions[0].end = m->bios_size;
    h->regions[0].data = m->bios;
    h->regions[0].length = m->bios_size;
    h->regions[1].begin = UINT32_C(0x00200000);
    h->regions[1].end = UINT32_C(0x00200000) + SCD_WORD_RAM_BYTES;
    h->regions[1].data = m->word_ram;
    h->regions[1].length = SCD_WORD_RAM_BYTES;
    h->host.owned_regions = h->regions;
    h->host.owned_region_count = 1U;
  }
  return 0;
}

int scd_vdp_host_access(ScdMachine *m, void **host, size_t *host_bytes, void **raster, size_t *raster_bytes, void **vram_line0, size_t *line0_bytes, ScdVdpHostFields *fields) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL) return -1;
  *host = &h->host;
  *host_bytes = sizeof h->host;
  *raster = &h->raster;
  *raster_bytes = sizeof h->raster;
  *vram_line0 = h->vram_line0;
  *line0_bytes = sizeof h->vram_line0;
  memset(fields, 0, sizeof *fields);
  memcpy(fields->fifo_cycles, h->fifo_cycles, sizeof fields->fifo_cycles);
  fields->fifo_idx = h->fifo_idx;
  fields->fill_end = h->fill_end;
  fields->capture_line = h->capture_line;
  fields->capture_lines_done = h->capture_lines_done;
  fields->capture_line_tick = h->capture_line_tick;
  fields->raster_extra = h->raster_extra;
  fields->dma_armed = h->dma_armed;
  fields->present = h->present;
  fields->present_ready = h->present_ready;
  fields->capture_count = h->capture_count;
  {
    uint32_t i;
    for (i = 0U; i < h->capture_count; ++i) fields->capture_taken += h->captures[i].status != 0U ? 1U : 0U;
  }
  return 0;
}

void scd_vdp_host_set_fields(ScdMachine *m, const ScdVdpHostFields *fields) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL) return;
  memcpy(h->fifo_cycles, fields->fifo_cycles, sizeof h->fifo_cycles);
  h->fifo_idx = fields->fifo_idx;
  h->fill_end = fields->fill_end;
  h->dma_end = m->now; /* SEG-148-T015: not saved; the processor is frozen during a transfer, so one armed before this state has ended by now */
  h->capture_line = fields->capture_line;
  h->capture_lines_done = fields->capture_lines_done;
  h->capture_line_tick = fields->capture_line_tick;
  h->dma_armed = fields->dma_armed;
  h->present_ready = 0U;   /* a completed frame awaiting presentation belongs to the abandoned future */
  h->journal.frame.has_vram_journal = 0U; /* SEG-148-T015: so does the journal of the frame in progress */
  h->journal.frame.vram_write_count = 0U;
  h->host.live_raster = NULL;
}

void scd_vdp_release(ScdMachine *m) {
  free(m->vdp_host);
  m->vdp_host = NULL;
}

/* The device host at the machine's current time (BIOS-image profile; the synthetic profile keeps the host's clock at 0 as before). */
static GenesisRuntime *scd_host(ScdMachine *m) {
  GenesisRuntime *host = (GenesisRuntime *)m->vdp_host;
  if (m->bios != NULL) host->scheduler.master_ticks = m->now / SCD_MASTER_TICK_TICKS;
  if (m->pal) host->video.display_lines = scd_display_lines(m);
  return host;
}

/* SEG-070-T002: a machine-input pad transition reaches the Genesis controller pin model through the host's pad masks. */
void scd_vdp_set_pad(ScdMachine *m, uint32_t port, uint16_t mask) {
  GenesisRuntime *host = (GenesisRuntime *)m->vdp_host;
  if (host == NULL) return;
  if (port == 1U) genesis_runtime_set_pad1(host, mask);
  else if (port == 2U) genesis_runtime_set_pad2(host, mask);
}

void scd_vdp_set_pad_type(ScdMachine *m, uint32_t port, int type) {
  if (m->vdp_host != NULL && port >= 1U) (void)genesis_runtime_set_pad_type((GenesisRuntime *)m->vdp_host, port - 1U, (GenesisPadType)type);
}

static int scd_vdp_enables_dma(uint32_t word) { return (word & 0xFF00U) == 0x8100U && (word & 0x10U) != 0U; }

static GenesisAccessWidth scd_genesis_width(uint32_t width) {
  return width == 1U ? GENESIS_ACCESS_BYTE : width == 2U ? GENESIS_ACCESS_WORD : GENESIS_ACCESS_LONG;
}

/* SEG-064-T003 (BIOS-image profile): the control-port word `second`, written while the VDP awaits the second word of a command, arms a
 * 68K->VDP DMA when its CD5 is set, DMA is enabled (register #1 bit 4) and register #23 selects the memory family (bit 7 clear) - the
 * host's own arming rule. The host then reads the source through its own memory map, so the source must first be made the Sega CD's:
 * the BIOS image is the host's read-only region and main work RAM is mirrored into the host's work RAM. 2M Word RAM owned by main is a second
 * read-only region (SEG-064-T004); the 1M bank assigned to main ($200000-$21FFFF) is staged for the one transfer (SEG-103-T002). Any other source (the
 * 1M cell image and mirrors, unowned 2M Word RAM and the PRG-RAM window, whose Sega CD DMA timing differs) is the typed stop vdp_dma_unsupported. Fill is the host's VRAM fill; copy
 * stays fail-closed in the host. */
/* SEG-065-T002 (ADR 0147): the end tick of a 68K->VDP DMA of `words` words starting at tick `start`, by GPGX's slot model
 * (core/vdp_ctrl.c vdp_dma_update with system.c system_frame_scd): per line 16 (H32) / 18 (H40) access slots in the active display
 * and 166 / 204 while blanked (vertical blank or display disabled); a word to VRAM takes two slots; to CRAM or VSRAM one, and a
 * blanked line then loses its refresh slots (161 / 198). The frame starts at the vertical-blank onset; the blank window lasts until
 * the start of the frame's last line (37 lines); in the active part a transfer runs to the end of the current line and resumes at
 * each line start. Integer arithmetic in master clocks, exactly as GPGX. */
static uint64_t scd_vdp_dma_end(const ScdMachine *m, const GenesisRuntime *host, uint64_t start, uint32_t words, int to_vram,
                                uint32_t *windows) {
  static const uint32_t timing[2][2] = {{16U, 18U}, {166U, 204U}};
  const uint32_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE, frame_lines = SCD_FRAME_LINES;
  const uint32_t blank_lines = SCD_VDP_BLANK_LINES; /* 37 */
  const uint16_t *r = host->devices.vdp.registers;
  const uint32_t h40 = r[12] & 1U, display = (r[1] & 0x40U) != 0U;
  const uint64_t frame_start = m->vdp_onset - SCD_FRAME_TICKS; /* the last onset: GPGX's frame origin */
  uint64_t cyc = (start - frame_start) / SCD_MASTER_TICK_TICKS, frames = 0U;
  uint32_t remaining = words;
  *windows = 0U;
  for (;;) {
    const uint32_t l = (uint32_t)(cyc / line);
    const int vblank = l < blank_lines;
    const int blanked = vblank || !display;
    uint32_t rate = timing[blanked][h40] >> (to_vram ? 1U : 0U);
    uint64_t window_end, cap;
    if (!to_vram && rate == 166U) rate = 161U;
    else if (!to_vram && rate == 204U) rate = 198U;
    window_end = vblank ? (uint64_t)blank_lines * line : (uint64_t)(l + 1U) * line;
    cap = ((window_end - cyc) * rate) / line;
    *windows += 1U;
    if (remaining < cap) {
      cyc += ((uint64_t)remaining * line) / rate;
      break;
    }
    remaining -= (uint32_t)cap;
    cyc = window_end;
    if (remaining == 0U) break;
    if (cyc >= (uint64_t)frame_lines * line) { /* on into the next frame's vertical blank */
      cyc -= (uint64_t)frame_lines * line;
      frames += 1U;
    }
  }
  return frame_start + (frames * frame_lines * line + cyc) * SCD_MASTER_TICK_TICKS;
}

static int scd_vdp_dma_prepare(ScdMachine *m, GenesisRuntime *host, uint16_t first, uint16_t second, uint32_t pc, uint32_t *word_ram_lag) {
  uint16_t *r = host->devices.vdp.registers;
  uint32_t length, source, end;
  *word_ram_lag = 0U;
  if (!((second >> 7) & 1U) || !(r[1] & 0x10U) || (r[23] & 0x80U)) return 0;
  length = (uint32_t)(r[19] & 0xFFU) | ((uint32_t)(r[20] & 0xFFU) << 8);
  if (length == 0U) length = 0x10000U;
  source = ((uint32_t)(r[23] & 0x7FU) << 17) | ((uint32_t)(r[22] & 0xFFU) << 9) | ((uint32_t)(r[21] & 0xFFU) << 1);
  end = source + 2U * length;
  host->owned_regions = ((ScdVdpHost *)host)->regions;
  host->owned_region_count = 1U;
  if (source >= UINT32_C(0x00FF0000) && end <= UINT32_C(0x01000000)) {
    memcpy(host->work_ram, m->work_ram, sizeof host->work_ram);
  } else if (source >= UINT32_C(0x00200000) && end <= UINT32_C(0x00200000) + SCD_WORD_RAM_BYTES && !(m->ga.mode & SCD_MODE_1M) &&
             (m->ga.mode & SCD_MODE_RET)) {
    /* SEG-064-T004: 2M Word RAM owned by main is plain memory for the bus (GPGX reads it through the ordinary word-RAM map); a graphics
     * operation or CDC transfer in flight is brought up to this instant first. */
    if (scd_cd_observe(m) != 0) return 1;
    host->owned_region_count = 2U;
    /* GPGX vdp_ctrl.c (a Sega CD source $200000-$3FFFFF, (reg23 & $70) == $10): the source data arrives one bus cycle late - the first
     * word the VDP writes is the stale word on the bus (GPGX writes nothing), the destination address advances by the auto-increment,
     * the source words follow, and the last source word is ignored: dma_length-- and addr += reg15. A one-word transfer has no
     * source word left and is not modelled. */
    if (length == 1U) return scd_fail(m, SCD_MAIN, SCD_STOP_VDP_DMA_UNSUPPORTED, pc, source);
    *word_ram_lag = 1U;
    length -= 1U;
    r[19] = (uint16_t)(length & 0xFFU);
    r[20] = (uint16_t)((length >> 8) & 0xFFU);
  } else if (source >= UINT32_C(0x00200000) && source < UINT32_C(0x00220000) && (m->ga.mode & SCD_MODE_1M)) {
    /* SEG-103-T002 (ADR 0238, 0239): the bank assigned to main in 1M mode - register #23 = $10, the $200000-$21FFFF window - is read through the
     * ordinary main view (scd_word_ram_access) with the same source delay as the 2M path (GPGX applies it to every $200000-$3FFFFF source) and
     * the VDP's 128 KiB source-window wrap (the counter increments only the low and middle address bytes: hardware documented, GPGX). The
     * host reads its source linearly, so the words are staged in source order. Every refusal precedes every mutation. The $220000-$23FFFF cell
     * image and the mirrors stay outside this branch (typed stop below). */
    ScdVdpHost *const h = (ScdVdpHost *)host;
    uint32_t i;
    if (length == 1U) return scd_fail(m, SCD_MAIN, SCD_STOP_VDP_DMA_UNSUPPORTED, pc, source); /* no source word left, as in 2M */
    if (scd_cd_observe(m) != 0) return 1;
    length -= 1U;
    for (i = 0U; i < length; ++i) {
      const uint32_t at = scd_word_ram_main_bank_physical(m, ((source - UINT32_C(0x00200000)) + 2U * i) & 0x1FFFEU);
      h->stage[2U * i] = m->word_ram[at];
      h->stage[2U * i + 1U] = m->word_ram[at + 1U];
    }
    h->stage_region.begin = source;
    h->stage_region.end = source + 2U * length;
    h->stage_region.data = h->stage;
    h->stage_region.length = 2U * length;
    host->owned_regions = &h->stage_region;
    host->owned_region_count = 1U;
    r[19] = (uint16_t)(length & 0xFFU);
    r[20] = (uint16_t)((length >> 8) & 0xFFU);
    *word_ram_lag = 1U;
  } else if (!(end <= m->bios_size)) {
    return scd_fail(m, SCD_MAIN, SCD_STOP_VDP_DMA_UNSUPPORTED, pc, source);
  }
  scd_log(m, 0x43U, source, length);
  { /* SEG-065-T002: the main processor waits for the transfer (destination code CD3-CD0: 0001 VRAM, 0011 CRAM, 0101 VSRAM) */
    const uint32_t code = (((uint32_t)first >> 14) & 3U) | (((uint32_t)second >> 2) & 0x3CU);
    uint32_t windows = 0U;
    /* GPGX's class: a code with CD2 or CD1 set (CRAM, VSRAM) transfers a word per slot, otherwise (VRAM) a word per two slots */
    const uint64_t end = scd_vdp_dma_end(m, host, m->now, length, (code & 0x06U) == 0U, &windows);
    ((ScdVdpHost *)m->vdp_host)->dma_end = end;
    m->main_dma_until = end;
    m->main_dma_multi = windows > 1U ? 1U : 0U;
    m->main_dma_bank_until = host->owned_regions == &((ScdVdpHost *)host)->stage_region ? end : 0U;
    ((ScdVdpHost *)m->vdp_host)->dma_armed = 1U;
    m->vdp_dma_count += 1U;
    if (m->main_dma_bank_until != 0U) m->vdp_dma_bank_count += 1U;
    m->vdp_dma_stall_ticks += end - m->now;
    scd_log(m, 0x48U, (uint32_t)((end - m->now) / SCD_MASTER_TICK_TICKS), code); /* SEG-065-T002: DMA duration */
    if (m->event_log != NULL) { /* SEG-103-T004: observer-only diagnostic (--event-log): source word address, transferred words, duration in master clocks */
      scd_event(m, "dma_src", ((uint32_t)(r[23] & 0x7FU) << 16) | ((uint32_t)(r[22] & 0xFFU) << 8) | (uint32_t)(r[21] & 0xFFU));
      scd_event(m, "dma_len", length);
      scd_event(m, "dma_dur", (uint32_t)((end - m->now) / SCD_MASTER_TICK_TICKS));
    }
  }
  return 0;
}

/* Classifies a control-port write (a word, or a long as two words high first): 1 when it contains a register-#0 write with IE1 set (now
 * admitted, SEG-106; kept as the classifier's second result), 2
 * when it contains a word of the form 101x xxxx outside a pending command - a register write for GPGX (vdp_68k_ctrl_w decodes
 * (w & $C000) == $8000, register (w >> 8) & $1F) but the first word of a command for the Genesis device host: the two disagree, so it is
 * not modelled - and 0 otherwise. A word written while the VDP awaits a command's second word is that second word; otherwise a word
 * 10xx xxxx is a register write and any other word is the first word of a two-word command. */
static int scd_vdp_sets_ie1(int awaiting, uint32_t width, uint32_t value) {
  const uint32_t words[2] = {width == 4U ? value >> 16 : value & 0xFFFFU, value & 0xFFFFU};
  uint32_t i;
  for (i = 0; i < (width == 4U ? 2U : 1U); ++i) {
    if (awaiting) {
      awaiting = 0;
      continue;
    }
    if ((words[i] & 0xC000U) == 0x8000U) {
      if ((words[i] & 0xE000U) == 0xA000U) return 2;
      if ((words[i] & 0xFF10U) == 0x8010U) return 1;
    } else {
      awaiting = 1;
    }
  }
  return 0;
}

/* SEG-065-T002: after a 68K->VDP DMA the length registers are 0 and the source registers #21-#22 have advanced by the length (16-bit,
 * register #23 unchanged) - GPGX vdp_dma_update "DMA source address registers are incremented during DMA". */
static void scd_vdp_dma_registers_done(GenesisRuntime *host) {
  uint16_t *r = host->devices.vdp.registers;
  uint32_t end;
  if (!((ScdVdpHost *)host)->dma_armed) return;
  if (host->owned_regions == &((ScdVdpHost *)host)->stage_region) { /* SEG-103-T002: the staged 1M bank copy served one transfer only */
    host->owned_regions = ((ScdVdpHost *)host)->regions;
    host->owned_region_count = 1U;
  }
  end = ((uint32_t)(r[21] & 0xFFU) | ((uint32_t)(r[22] & 0xFFU) << 8)) + ((uint32_t)(r[19] & 0xFFU) | ((uint32_t)(r[20] & 0xFFU) << 8));
  r[21] = (uint16_t)(end & 0xFFU);
  r[22] = (uint16_t)((end >> 8) & 0xFFU);
  r[19] = 0U;
  r[20] = 0U;
  ((ScdVdpHost *)host)->dma_armed = 0U;
}

/* ---- SEG-071-T002 (ADR 0177): VDP data-port FIFO and VRAM-fill timing of the BIOS-image profile --------------------------------------
 * GPGX core/vdp_ctrl.c vdp_68k_data_w_m5 / vdp_68k_ctrl_r / vdp_dma_update, integer master clocks counted from the frame origin (the
 * last vertical-blank onset, as in scd_vdp_dma_end). `mcycles_vdp` of GPGX is the start of the line in which the instruction begins. */
static const uint32_t scd_fifo_timing_h32[] = {230, 510, 810, 970, 1130, 1450, 1610, 1770, 2090, 2250, 2410, 2730, 2890, 3050, 3350, 3370,
                                               3420 + 230, 3420 + 510, 3420 + 810, 3420 + 970, 3420 + 1130, 3420 + 1450, 3420 + 1610,
                                               3420 + 1770, 3420 + 2090, 3420 + 2250, 3420 + 2410, 3420 + 2730};
static const uint32_t scd_fifo_timing_h40[] = {352, 820, 948, 1076, 1332, 1460, 1588, 1844, 1972, 2100, 2356, 2484, 2612, 2868, 2996, 3124,
                                               3364, 3380, 3420 + 352, 3420 + 820, 3420 + 948, 3420 + 1076, 3420 + 1332, 3420 + 1460,
                                               3420 + 1588, 3420 + 1844, 3420 + 1972, 3420 + 2100, 3420 + 2356, 3420 + 2484};

/* Master clocks since the frame origin at tick `t`. */
static uint64_t scd_frame_mclk(const ScdMachine *m, uint64_t t) { return (t + SCD_FRAME_TICKS - m->vdp_onset) / SCD_MASTER_TICK_TICKS; }

/* One data-port word write (GPGX vdp_68k_data_w_m5, restricted writes during the active display): the FIFO entry's read-out slot, and
 * the stall of the processor when all four entries are in use (added to the instruction's `main_extra_ticks`). */
static uint64_t scd_vdp_fifo_word_write(ScdMachine *m, ScdVdpHost *h, const GenesisRuntime *host) {
  const uint16_t *r = host->devices.vdp.registers;
  uint64_t cycles = scd_frame_mclk(m, m->now + m->main_extra_ticks);
  uint64_t line_base = (scd_frame_mclk(m, m->now) / 3420U) * 3420U; /* GPGX mcycles_vdp: the line of the instruction's start */
  const uint32_t *timing = (r[12] & 1U) ? scd_fifo_timing_h40 : scd_fifo_timing_h32;
  const uint32_t code = host->devices.vdp.data_port_transfer_code;
  const uint32_t byte_access = (code & 0x06U) ? 0U : 1U;
  uint32_t slot = 0U;
  if (cycles < SCD_VDP_BLANK_LINES * 3420U || !(r[1] & 0x40U)) return cycles; /* vertical blank or display disabled: unrestricted */
  if (cycles < h->fifo_cycles[(h->fifo_idx + 3U) & 3U]) {
    if (cycles < h->fifo_cycles[h->fifo_idx]) { /* all four entries in use: the processor waits for the oldest to be processed */
      const uint64_t resume = (((uint64_t)h->fifo_cycles[h->fifo_idx] + 6U) / 7U) * 7U;
      m->main_extra_ticks += (resume - cycles) * SCD_MASTER_TICK_TICKS;
    }
    cycles = h->fifo_cycles[(h->fifo_idx + 3U) & 3U];
  }
  /* The slots repeat every line; the tables hold one line and part of the next. An instruction (or a native firmware step) that writes for longer than that goes on from the line it has reached. */
  while (cycles - line_base >= 3420U) line_base += 3420U;
  cycles -= line_base;
  while (cycles >= timing[slot]) slot++;
  h->fifo_cycles[h->fifo_idx] = (uint32_t)(line_base + timing[slot + byte_access]);
  h->fifo_idx = (h->fifo_idx + 1U) & 3U;
  return line_base + timing[slot + byte_access]; /* SEG-148-T015: the slot at which the word reaches the VDP (the journal's effect time) */
}

/* GPGX vdp_dma_update for a DMA fill started at tick `start` with `length` bytes: the tick at which the transfer ends. */
static uint64_t scd_vdp_fill_end(const ScdMachine *m, const GenesisRuntime *host, uint64_t start, uint32_t length) {
  static const uint32_t timing[2][2] = {{16U, 18U}, {166U, 204U}};
  const uint32_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE, frame_lines = SCD_FRAME_LINES;
  const uint16_t *r = host->devices.vdp.registers;
  const uint32_t h40 = r[12] & 1U, display = (r[1] & 0x40U) != 0U;
  const uint64_t frame_start = m->vdp_onset - SCD_FRAME_TICKS;
  uint64_t cyc = scd_frame_mclk(m, start), frames = 0U;
  uint32_t remaining = length;
  {
    const uint32_t l0 = (uint32_t)(cyc / line);
    const uint32_t rate0 = timing[(l0 < SCD_VDP_BLANK_LINES) || !display][h40];
    cyc += 2U * (line / rate0); /* the initial data-port write */
  }
  for (;;) {
    const uint32_t l = (uint32_t)(cyc / line);
    const int vblank = l < SCD_VDP_BLANK_LINES;
    const uint32_t rate = timing[vblank || !display][h40];
    const uint64_t window_end = vblank ? (uint64_t)SCD_VDP_BLANK_LINES * line : (uint64_t)(l + 1U) * line;
    const uint64_t cap = ((window_end - cyc) * rate) / line;
    if (remaining < cap) {
      cyc += ((uint64_t)remaining * line) / rate;
      break;
    }
    remaining -= (uint32_t)cap;
    cyc = window_end;
    if (remaining == 0U) break;
    if (cyc >= (uint64_t)frame_lines * line) {
      cyc -= (uint64_t)frame_lines * line;
      frames += 1U;
    }
  }
  return frame_start + (frames * frame_lines * line + cyc) * SCD_MASTER_TICK_TICKS;
}

static int scd_vdp_access_core(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  GenesisRuntime *host = scd_host(m);
  GenesisRuntimeStop stop = {0};
  uint32_t routed = is_write ? *value : 0U;
  uint32_t fill_length = 0U;
  const uint16_t register1_before = host->devices.vdp.registers[1];
  scd_log(m, is_write ? 0x41U : 0x40U, address, routed);
  if (m->bios != NULL && is_write && (address & ~3U) == 0xC00000U) {
    /* SEG-071-T002 (ADR 0177): the FIFO entry (and possibly the stall) of each word, before the data is written; an armed VRAM fill
     * starts with this write. */
    ScdVdpHost *const h = (ScdVdpHost *)host;
    const int fill = host->devices.vdp.dma.phase == GENESIS_VDP_DMA_BUSY && host->devices.vdp.dma.kind == GENESIS_VDP_DMA_VRAM_FILL;
    uint32_t words = width == 4U ? 2U : 1U;
    while (words-- != 0U) {
      const uint64_t effect = scd_vdp_fifo_word_write(m, h, host);
      if (h->jw_words < 2U) h->jw_eff[h->jw_words++] = effect;
    }
    if (fill) {
      fill_length = (host->devices.vdp.registers[19] & 0xFFU) | ((host->devices.vdp.registers[20] & 0xFFU) << 8);
      if (fill_length == 0U) fill_length = 0x10000U;
      h->jw_fill = 1U;
      h->jw_fill_start = m->now + m->main_extra_ticks; /* scd_vdp_fill_end's start */
    }
  }
  if (m->bios != NULL) {
    if (is_write && (address & ~3U) == 0xC00004U && width != 1U) {
      const int awaiting = host->devices.vdp.control_port_awaiting_second_word != 0U;
      /* SEG-106 (ADR 0250): register #0 IE1 is admitted - the H-interrupt counter (scd_hint_*) is the level-4 source. */
      const int shape = scd_vdp_sets_ie1(awaiting, width, *value);
      if (shape == 2) return scd_fail_access(m, SCD_MAIN, SCD_STOP_VDP_ACCESS_UNSUPPORTED, pc, address, width, 1);
      uint32_t second = UINT32_MAX, first = host->devices.vdp.control_port_first_word;
      if (width == 2U && awaiting) second = *value & 0xFFFFU;
      else if (width == 4U && awaiting) second = *value >> 16;
      else if (width == 4U && ((*value >> 16) & 0xC000U) != 0x8000U) {
        first = *value >> 16;
        second = *value & 0xFFFFU;
      }
      if (second != UINT32_MAX) {
        uint32_t lag = 0U;
        if (scd_vdp_dma_prepare(m, host, (uint16_t)first, (uint16_t)second, pc, &lag) != 0) return 1;
        if (((ScdVdpHost *)host)->dma_armed) { /* SEG-148-T015: the journal spreads the transfer's words by the slot model from here */
          ((ScdVdpHost *)host)->jw_dma = 1U;
          ((ScdVdpHost *)host)->jw_dma_start = m->now;
        }
        if (lag != 0U) { /* the destination advances past the skipped first word (the command's address, rewritten) */
          const uint32_t addr = ((first & 0x3FFFU) | ((second & 3U) << 14)), moved = (addr + host->devices.vdp.registers[15]) & 0xFFFFU;
          const uint32_t nfirst = (first & 0xC000U) | (moved & 0x3FFFU), nsecond = (second & ~3U) | ((moved >> 14) & 3U);
          if (width == 4U && awaiting) *value = (nsecond << 16) | (*value & 0xFFFFU);
          else if (width == 4U) *value = (nfirst << 16) | nsecond;
          else *value = nsecond;
          if (width != 4U || awaiting) host->devices.vdp.control_port_first_word = (uint16_t)nfirst;
          routed = *value;
        }
      }
    }
  } else if (is_write && (address & ~3U) == 0xC00004U &&
             ((width == 2U && scd_vdp_enables_dma(*value)) ||
              (width == 4U && (scd_vdp_enables_dma(*value >> 16) || scd_vdp_enables_dma(*value & 0xFFFFU)))))
    return scd_fail(m, SCD_MAIN, SCD_STOP_VDP_DMA_UNSUPPORTED, pc, *value);
  if (((ScdVdpHost *)host)->dma_armed && width == 4U && host->devices.vdp.control_port_awaiting_second_word) {
    /* SEG-065-T002: the high word of a long write completed a command that started a 68K->VDP DMA; the processor is frozen, so the
     * low word reaches the VDP after the transfer and its register update (GPGX caches it: `cached_write`). */
    uint32_t high = *value >> 16, low = *value & 0xFFFFU;
    if (genesis_route_access(host, address, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, &high, &stop) != GENESIS_ACCESS_OK)
      return scd_fail_access(m, SCD_MAIN, SCD_STOP_VDP_ACCESS_UNSUPPORTED, pc, address, width, is_write);
    scd_vdp_dma_registers_done(host);
    if (genesis_route_access(host, address, GENESIS_ACCESS_WORD, GENESIS_ACCESS_WRITE, &low, &stop) != GENESIS_ACCESS_OK)
      return scd_fail_access(m, SCD_MAIN, SCD_STOP_VDP_ACCESS_UNSUPPORTED, pc, address, width, is_write);
    return 0;
  }
  if (genesis_route_access(host, address, scd_genesis_width(width), is_write ? GENESIS_ACCESS_WRITE : GENESIS_ACCESS_READ, &routed,
                           &stop) != GENESIS_ACCESS_OK)
    return scd_fail_access(m, SCD_MAIN, SCD_STOP_VDP_ACCESS_UNSUPPORTED, pc, address, width, is_write); /* SEG-064-T004: with its width and direction */
  /* SEG-071-T002 (ADR 0177): GPGX m68k_set_irq_delay - enabling the vertical interrupt (register #1 IE0) while one is pending, from a MOVE
   * that is not a MOVE.L, lets the next instruction execute before the interrupt is recognised ("IRQ latency"). */
  if (m->bios != NULL && is_write && width != 4U && (address & ~3U) == 0xC00004U && !(register1_before & 0x20U) &&
      (host->devices.vdp.registers[1] & 0x20U) && m->vint_pending)
    m->main_irq_delay = 1U;
  if (m->bios != NULL && fill_length != 0U && host->devices.vdp.dma.phase != GENESIS_VDP_DMA_BUSY)
    ((ScdVdpHost *)host)->fill_end = scd_vdp_fill_end(m, host, m->now + m->main_extra_ticks, fill_length);
  if (m->bios != NULL && !is_write && (address & ~3U) == 0xC00004U && width <= 2U) {
    /* SEG-071-T002 (ADR 0177): GPGX vdp_68k_ctrl_r: the DMA-busy bit until the fill's end, and the FIFO empty / full bits at the
     * instant of the read (the instruction's own cycles are counted: the read is taken as an 8-cycle instruction's). */
    ScdVdpHost *const h = (ScdVdpHost *)host;
    const uint64_t at = m->now + m->main_extra_ticks + UINT64_C(8) * SCD_MAIN_CYCLE_TICKS;
    const uint64_t cycles = scd_frame_mclk(m, at);
    uint32_t word = width == 2U ? routed : (address & 1U) ? routed : routed << 8;
    word &= ~0x0302U;
    if (h->fill_end != 0U && at < h->fill_end) word |= 0x0002U;
    if (cycles >= h->fifo_cycles[(h->fifo_idx + 3U) & 3U]) word |= 0x0200U;
    else if (cycles < h->fifo_cycles[h->fifo_idx]) word |= 0x0100U;
    routed = width == 2U ? word : (address & 1U) ? (word & 0xFFU) : (word >> 8);
  }
  if (!is_write) *value = routed;
  scd_vdp_dma_registers_done(host);
  if (m->bios != NULL && !is_write) scd_log(m, 0x42U, address, routed); /* the observed value is part of the device history */
  return 0;
}

/* ---- SEG-148-T015 (ADR 0358): the presentation's VRAM journal ------------------------------------------------------------------ */

#define SCD_JOURNAL_DROP 0xFFU /* an effect after the onset: vertical blank, not journaled */

/* The display line during which an effect at `mclk` master clocks after the frame origin (the previous onset) occurs, or SCD_JOURNAL_DROP when it is at or after the onset that ends the frame. */
static uint8_t scd_journal_line(const ScdMachine *m, const ScdVdpHost *h, uint64_t mclk) {
  const uint64_t tick = h->journal_onset - SCD_FRAME_TICKS + mclk * SCD_MASTER_TICK_TICKS;
  uint64_t line;
  if (tick >= h->journal_onset) return SCD_JOURNAL_DROP;
  line = tick > h->journal_line0 ? (tick - h->journal_line0) / SCD_LINE_TICKS : 0U;
  return line < GENESIS_RASTER_MAX_LINES ? (uint8_t)line : SCD_JOURNAL_DROP;
}

/* Attributes entries [e, end) of the journal, `per_unit` entries per transfer unit, to the lines in which the units complete under the slot model of scd_vdp_dma_end (`dma`: a VRAM word per two slots)
 * or scd_vdp_fill_end (a byte per slot), starting `cyc` master clocks after the frame origin. Every unit of a window completes inside that window's line. */
static void scd_journal_spread(const ScdMachine *m, ScdVdpHost *h, uint32_t e, uint32_t end, uint32_t per_unit, uint64_t cyc, int dma) {
  static const uint32_t timing[2][2] = {{16U, 18U}, {166U, 204U}};
  const uint32_t line = GENESIS_NTSC_MASTER_TICKS_PER_LINE, frame_lines = SCD_FRAME_LINES;
  const uint16_t *r = h->host.devices.vdp.registers;
  const uint32_t h40 = r[12] & 1U, display = (r[1] & 0x40U) != 0U;
  GenesisRasterVramWrite *w = h->journal.frame.vram_writes;
  while (e < end) {
    const uint32_t l = (uint32_t)(cyc / line);
    const int vblank = l < SCD_VDP_BLANK_LINES;
    const uint32_t rate = timing[vblank || !display][h40] >> (dma ? 1U : 0U);
    const uint64_t window_end = vblank ? (uint64_t)SCD_VDP_BLANK_LINES * line : (uint64_t)(l + 1U) * line;
    const uint64_t cap = ((window_end - cyc) * rate) / line * per_unit;
    const uint8_t at = cyc >= (uint64_t)frame_lines * line ? (uint8_t)SCD_JOURNAL_DROP : scd_journal_line(m, h, cyc);
    uint64_t k;
    for (k = 0U; k < cap && e < end; ++k) w[e++].line = at;
    cyc = window_end;
    if (cyc >= 2U * (uint64_t)frame_lines * line) break; /* far past the onset: everything left is dropped below */
  }
  while (e < end) w[e++].line = (uint8_t)SCD_JOURNAL_DROP;
}

/* After one routed access: the bytes it journaled (entries from `before`) get the line of their effect and effects after the onset are removed. The renderer applies the journal in order, so lines never
 * decrease. A word raised to the line of one queued before it (the data port's FIFO, a transfer behind it) is the hardware's order; an effect that falls before the end of a DMA or fill already in the
 * journal is not (the earlier entries happen later than it): no history is made up, the frame has no journal. */
static void scd_journal_attribute(ScdMachine *m, ScdVdpHost *h, uint32_t before) {
  GenesisRasterFrameState *f = &h->journal.frame;
  const uint32_t count = f->vram_write_count;
  const uint64_t issue = scd_frame_mclk(m, m->now);
  uint32_t e, kept = before, last = 0U;
  uint8_t floor_line = before != 0U ? f->vram_writes[before - 1U].line : 0U;
  if (!f->has_vram_journal || count <= before) return;
  if (h->jw_dma) {
    scd_journal_spread(m, h, before, count, 2U, scd_frame_mclk(m, h->jw_dma_start), 1);
  } else if (h->jw_fill) {
    const uint64_t start = scd_frame_mclk(m, h->jw_fill_start);
    const uint32_t l0 = (uint32_t)(start / GENESIS_NTSC_MASTER_TICKS_PER_LINE);
    static const uint32_t timing[2][2] = {{16U, 18U}, {166U, 204U}};
    const uint16_t *r = h->host.devices.vdp.registers;
    const uint32_t rate0 = timing[(l0 < SCD_VDP_BLANK_LINES) || !(r[1] & 0x40U)][r[12] & 1U];
    const uint8_t first = scd_journal_line(m, h, h->jw_words != 0U ? h->jw_eff[0] : issue);
    for (e = before; e < count && e < before + 2U; ++e) f->vram_writes[e].line = first; /* the data-port write that starts the fill */
    if (count > before + 2U) scd_journal_spread(m, h, before + 2U, count, 1U, start + 2U * (GENESIS_NTSC_MASTER_TICKS_PER_LINE / rate0), 0);
  } else {
    for (e = before; e < count; ++e) {
      const uint32_t word = (e - before) / 2U;
      f->vram_writes[e].line = scd_journal_line(m, h, word < h->jw_words ? h->jw_eff[word] : issue);
    }
  }
  for (e = before; e < count; ++e) {
    GenesisRasterVramWrite w = f->vram_writes[e];
    const uint32_t line = w.line == SCD_JOURNAL_DROP ? GENESIS_RASTER_MAX_LINES : w.line;
    if (line < h->journal_spread_line) {
      f->has_vram_journal = 0U;
      ++h->journal_declines;
      return;
    }
    if (line > last) last = line;
    if (w.line == SCD_JOURNAL_DROP) continue;
    if (w.line < floor_line) w.line = floor_line;
    floor_line = w.line;
    f->vram_writes[kept++] = w;
  }
  if (h->jw_dma || h->jw_fill) h->journal_spread_line = last;
  f->vram_write_count = (uint16_t)kept;
}

/* Every VDP access: routed unchanged; when the journal is open, the VRAM bytes it wrote are attributed to the line of their effect. The device host's raster counter (unused on the Sega CD and saved
 * with the device) is only lent to genesis_raster_journal_vram for the call and put back. */
static int scd_vdp_access_inner(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  uint64_t saved_line;
  uint32_t before;
  int rc;
  if (h->host.live_raster != &h->journal || !h->journal.frame.has_vram_journal) return scd_vdp_access_core(m, address, width, is_write, value, pc);
  before = h->journal.frame.vram_write_count;
  h->jw_words = h->jw_fill = h->jw_dma = 0U;
  saved_line = h->host.raster.last_line;
  h->host.raster.last_line = m->now > h->journal_line0 ? (m->now - h->journal_line0) / SCD_LINE_TICKS : 0U;
  if (h->host.raster.last_line >= GENESIS_RASTER_MAX_LINES) h->host.raster.last_line = GENESIS_RASTER_MAX_LINES - 1U; /* still before the onset: the bytes are re-attributed below */
  rc = scd_vdp_access_core(m, address, width, is_write, value, pc);
  h->host.raster.last_line = saved_line;
  scd_journal_attribute(m, h, before);
  return rc;
}

/* GPGX's open bus (core/mem68k.c m68k_read_bus_8/16): a read nothing answers returns the instruction-stream word at the processor's
 * prefetch position, its byte selected by A0. The generated instruction states that position (ScdCpu.prefetch) when its operand
 * reads all follow its extension words; otherwise it is 0 and the read is the typed stop open_bus_read, as are reads by the sub, in
 * the synthetic profile, or with a prefetch position that is not plain memory. */
static const uint8_t *scd_stream_byte(const ScdMachine *m, uint32_t address) {
  address &= UINT32_C(0x00FFFFFF);
  if (address < UINT32_C(0x00200000) && (address & UINT32_C(0x3FFFF)) < UINT32_C(0x20000)) {
    const uint32_t a = address & UINT32_C(0x3FFFF);
    return a < m->bios_size ? &m->bios[a] : NULL;
  }
  return scd_code_byte(m, SCD_MAIN, address);
}

const uint8_t *scd_main_stream_byte(const ScdMachine *m, uint32_t address) { return scd_stream_byte(m, address); }

static int scd_prefetch_word(const ScdMachine *m, uint32_t *word) {
  const uint32_t at = m->cpu[SCD_MAIN].prefetch;
  const uint8_t *hi, *lo;
  if (m->bios == NULL || at == 0U || (at & 1U) != 0U) return 0;
  hi = scd_stream_byte(m, at);
  lo = scd_stream_byte(m, at + 1U);
  if (hi == NULL || lo == NULL) return 0;
  /* The level-4 vector words of the BIOS ROM read $FFFF and the H-INT vector register (contract section 16). */
  if (at < UINT32_C(0x00200000) && ((at & UINT32_C(0x3FFFF)) == 0x70U || (at & UINT32_C(0x3FFFF)) == 0x72U)) {
    *word = (at & UINT32_C(0x3FFFF)) == 0x70U ? 0xFFFFU : m->hint_vector;
    return 1;
  }
  *word = ((uint32_t)*hi << 8) | *lo;
  return 1;
}

int scd_open_bus(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, uint32_t *value, uint32_t pc) {
  uint32_t word = 0U;
  if (cpu != SCD_MAIN || !scd_prefetch_word(m, &word)) return scd_fail_access(m, cpu, SCD_STOP_OPEN_BUS_READ, pc, address, width, 0);
  *value = width == 1U ? ((address & 1U) ? (word & 0xFFU) : (word >> 8)) : word;
  scd_log(m, 0x52U, address, *value);
  return 0;
}

/* ---- I/O, Z80 and PSG (BIOS-image profile) ---------------------------------------------------------------------------------- */

static void scd_note_z80(ScdMachine *m, const GenesisRuntime *host) {
  if (host->devices.z80_bus.reset_released && !host->devices.z80_bus.bus_requested) m->z80_ran = 1U;
}

int scd_main_device_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  GenesisRuntime *host = scd_host(m);
  GenesisRuntimeStop stop = {0};
  uint32_t routed = is_write ? *value : 0U;
  scd_log(m, is_write ? 0x45U : 0x44U, address, routed);
  if (address >= UINT32_C(0x00A00000) && address < UINT32_C(0x00A10000)) m->main_extra_ticks += SCD_MAIN_Z80_ACCESS_TICKS;
  /* SEG-114 (ADR 0258): with an attached Z80 whose every executed epoch is modelled the read is served (the Z80 is run to this instant first,
   * by the host route); otherwise the legacy rule - a read that would observe an unmodelled Z80 execution is the typed stop. */
  const ScdZ80Ops *const z80 = m->z80 != NULL ? scd_z80_registered_ops() : NULL;
  if (!is_write && address < UINT32_C(0x00A10000) && m->z80_ran && !(z80 != NULL && z80->readable(m)))
    return scd_fail_access(m, SCD_MAIN, SCD_STOP_MAIN_DEVICE_UNSUPPORTED, pc, address, width, 0); /* would observe the Z80 */
  /* Version register: a Mega-CD is attached, so bit 5 (DISK, "expansion unit") reads 0 (GTO1 I/O section; GPGX io_reset sets it only
   * when system_hw != SYSTEM_MCD). The region bits are the host's configured profile, as on the Genesis. */
  if (!is_write && address == UINT32_C(0x00A10001) && width == 1U) {
    *value = segarecomp_genesis_region_version_value(host->region_profile) & 0xDFU;
    scd_log(m, 0x46U, address, *value);
    return 0;
  }
  /* GPGX ctrl_io_read_word: a word read of an I/O register returns its byte on both lanes. */
  if (!is_write && width == 2U && address >= UINT32_C(0x00A10000) && address < UINT32_C(0x00A10020)) {
    uint32_t byte = 0U;
    if (scd_main_device_access(m, address + 1U, 1U, 0, &byte, pc) != 0) return 1;
    *value = (byte << 8) | byte;
    return 0;
  }
  /* Z80 BUSACK: the bit (D0 for a byte at $A11100, D8 for the word) reads 0 iff the bus is granted; GPGX returns the remaining bits
   * from the prefetch (open bus), so do we - with the same fail-closed rule as every open-bus read. */
  if (!is_write && (address & ~UINT32_C(1)) == UINT32_C(0x00A11100) && (width == 2U || address == UINT32_C(0x00A11100))) {
    uint32_t bus = 0U;
    const uint32_t bit = width == 2U ? 0x100U : 0x01U;
    if (scd_open_bus(m, SCD_MAIN, address, width, &bus, pc) != 0) return 1;
    *value = host->devices.z80_bus.bus_granted ? (bus & ~bit) : (bus | bit);
    scd_log(m, 0x46U, address, *value);
    return 0;
  }
  /* SEG-116 (ADR 0260): with the attached Z80 a 68000 write to the Z80 area ($A00000-$A0FFFF) while the Z80 runs and the 68000 has not requested its bus is discarded and counted, as GPGX and ARES do
   * (the area is open bus and a write is ignored without the grant). A write during /RESET or with a pending request, and the Genesis product, keep the typed stop (genesis-z80-audio-contract section 3); a read keeps the rule above. */
  if (is_write && z80 != NULL && address >= UINT32_C(0x00A00000) && address < UINT32_C(0x00A10000) &&
      host->devices.z80_bus.reset_released && !host->devices.z80_bus.bus_requested) {
    ++m->z80_area_ignored_writes;
    ++m->ignored_writes;
    return 0;
  }
  /* The controller ports' serial registers ($A1000E-$A1001F: TxData, RxData, SCtrl of the three ports). Games clear them when they start. No serial device is attached, so what is written can only
   * be seen by reading it back: a write is accepted and counted, and a read stays the typed stop rather than answer with a value nothing models. */
  if (is_write && address >= UINT32_C(0x00A1000E) && address + width <= UINT32_C(0x00A10020)) {
    ++m->ignored_writes;
    return 0;
  }
  if (genesis_route_access(host, address, scd_genesis_width(width), is_write ? GENESIS_ACCESS_WRITE : GENESIS_ACCESS_READ, &routed,
                           &stop) != GENESIS_ACCESS_OK) {
    uint32_t detail = 0U;
    if (z80 != NULL && z80->classify_stop(m, (uint32_t)stop.stop_class, (uint32_t)stop.diagnostic_category, &detail))
      return scd_fail_access(m, SCD_MAIN, SCD_STOP_Z80_UNSUPPORTED, pc, detail, width, is_write);
    return scd_fail_access(m, SCD_MAIN, SCD_STOP_MAIN_DEVICE_UNSUPPORTED, pc, address, width, is_write);
  }
  if (is_write) scd_note_z80(m, host);
  else {
    *value = routed;
    scd_log(m, 0x46U, address, routed);
    /* SEG-070-T002: observation of a controller data-port byte read (a word read arrives here as its odd-address byte) */
    if (m->input != NULL && width == 1U && (address == UINT32_C(0x00A10003) || address == UINT32_C(0x00A10005)))
      scd_input_note_read(m, address == UINT32_C(0x00A10003) ? 1U : 2U, routed & 0xFFU);
  }
  return 0;
}

/* ---- vertical blank and the main interrupt request ------------------------------------------------------------------------ */

/* ---- SEG-065-T003: frame capture at requested vertical-blank onsets ------------------------------------------------------------- */

int scd_vdp_capture_request(ScdMachine *m, uint64_t onset, const char *dir) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL || m->bios == NULL || onset < 2U || h->capture_count >= SCD_CAPTURE_MAX || dir == NULL) return -1;
  h->capture_dir = dir;
  h->captures[h->capture_count].onset = onset;
  h->capture_count += 1U;
  h->capture_line = -1;
  return 0;
}

static ScdFrameCapture *scd_capture_for(ScdVdpHost *h, uint64_t onset) {
  uint32_t i;
  for (i = 0; i < h->capture_count; ++i)
    if (h->captures[i].onset == onset) return &h->captures[i];
  return NULL;
}

static int scd_capture_write(const char *dir, const char *name, uint64_t onset, const void *data, size_t length) {
  char path[1024];
  FILE *f;
  int bad;
  snprintf(path, sizeof path, "%s/%s_%llu.bin", dir, name, (unsigned long long)onset);
  f = fopen(path, "wb");
  if (f == NULL) return 1;
  bad = fwrite(data, 1U, length, f) != length;
  return (fclose(f) != 0) || bad;
}

static int scd_vdp_dump_file(const char *dir, const char *name, const uint8_t *data, size_t length) {
  char path[4096];
  FILE *f;
  int bad;
  snprintf(path, sizeof path, "%s/%s", dir, name);
  f = fopen(path, "wb");
  if (f == NULL) return 1;
  bad = fwrite(data, 1U, length, f) != length;
  return (fclose(f) != 0) || bad;
}

int scd_vdp_dump(ScdMachine *m, const char *dir) {
  const GenesisVdpState *v = &((GenesisRuntime *)m->vdp_host)->devices.vdp;
  uint8_t regs[GENESIS_VDP_REGISTER_COUNT];
  size_t i;
  for (i = 0; i < sizeof regs; ++i) regs[i] = (uint8_t)v->registers[i];
  return scd_vdp_dump_file(dir, "vram.bin", v->vram, sizeof v->vram) || scd_vdp_dump_file(dir, "cram_be.bin", v->cram, sizeof v->cram) ||
         scd_vdp_dump_file(dir, "vsram.bin", v->vsram, sizeof v->vsram) || scd_vdp_dump_file(dir, "vdp_regs.bin", regs, sizeof regs);
}

/* The pre-registered canonical frame (ADR 0146 decision 5): u16 LE width, height, then per pixel (mode << 9) | 9-bit CRAM colour
 * (BBBGGGRRR), row-major. Mode is 1 (normal): capture refuses shadow/highlight and the palette-select mode beforehand. */
static size_t scd_canonical_frame(const GenesisFrameArtifact *f, uint8_t *out) {
  size_t n = 0U;
  unsigned x, y;
  out[n++] = (uint8_t)(f->width & 0xFFU);
  out[n++] = (uint8_t)(f->width >> 8);
  out[n++] = (uint8_t)(f->height & 0xFFU);
  out[n++] = (uint8_t)(f->height >> 8);
  for (y = 0; y < f->height; ++y) {
    const uint8_t slot = f->row_palette[y];
    const uint8_t *pal = slot == 0U ? f->palette_snapshot : f->extra_palettes[slot - 1U];
    for (x = 0; x < f->width; ++x) {
      const unsigned index = f->pixels[(size_t)y * f->width + x] & 0x3FU;
      const unsigned word = ((unsigned)pal[2U * index] << 8) | pal[2U * index + 1U];
      const unsigned c = (((word >> 9) & 7U) << 6) | (((word >> 5) & 7U) << 3) | ((word >> 1) & 7U);
      const unsigned v = (1U << 9) | c;
      out[n++] = (uint8_t)(v & 0xFFU);
      out[n++] = (uint8_t)(v >> 8);
    }
  }
  return n;
}

static void scd_canonical_sha256(const uint8_t *canonical, size_t n, char out[65]) {
  GenesisSha256 sha;
  uint8_t digest[32];
  uint32_t i;
  genesis_sha256_init(&sha);
  genesis_sha256_update(&sha, canonical, (uint32_t)n); /* n <= 4 + 2 * 320 * 448 */
  genesis_sha256_final(&sha, digest);
  for (i = 0; i < 32U; ++i) snprintf(out + 2U * i, 3U, "%02x", digest[i]);
}

void scd_frame_sha256(const GenesisFrameArtifact *frame, char out[65]) {
  static uint8_t canonical[4U + 2U * GENESIS_FRAME_MAX_WIDTH * GENESIS_FRAME_MAX_HEIGHT];
  scd_canonical_sha256(canonical, scd_canonical_frame(frame, canonical), out);
}

uint64_t scd_frame_ticks(const ScdMachine *m) { return SCD_FRAME_TICKS; }

static void scd_capture_line(ScdMachine *m) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  const GenesisVdpState *vdp = &h->host.devices.vdp;
  GenesisRasterLine *line = h->capture_line < (int32_t)GENESIS_RASTER_MAX_LINES ? &h->raster.lines[h->capture_line] : &h->raster_extra[h->capture_line - (int32_t)GENESIS_RASTER_MAX_LINES];
  memcpy(line->registers, vdp->registers, sizeof line->registers);
  memcpy(line->cram, vdp->cram, sizeof line->cram);
  memcpy(line->vsram, vdp->vsram, sizeof line->vsram);
  if (h->capture_line == 0) {
    memcpy(h->vram_line0, vdp->vram, sizeof h->vram_line0);
    /* SEG-148-T015: open the presentation's VRAM journal (only for a mod's compatibility target: a Vanilla presentation is unchanged) */
    h->journal.frame.has_vram_journal = 0U;
    h->host.live_raster = NULL;
    if (m->display_240) {
      if (h->present && h->extension != NULL && h->extension->compat != NULL) ++h->journal_declines; /* SEG-154-T009: the mod interfaces describe 224 lines */
    } else if (h->present && h->extension != NULL && h->extension->compat != NULL && (h->dma_end > h->capture_line_tick || h->fill_end > h->capture_line_tick)) {
      ++h->journal_declines; /* a transfer of the vertical blank is still running: its later bytes are already in this line-0 image */
    } else if (h->present && h->extension != NULL && h->extension->compat != NULL) {
      memcpy(h->journal.frame.vram_start, vdp->vram, sizeof h->journal.frame.vram_start);
      h->journal.frame.vram_write_count = 0U;
      h->journal.frame.has_vram_journal = 1U;
      h->journal_spread_line = 0U;
      h->journal_line0 = h->capture_line_tick;
      h->journal_onset = m->vdp_onset;
      h->host.live_raster = &h->journal;
    }
  }
  h->capture_line += 1;
  h->capture_lines_done += 1U;
  h->capture_line_tick += SCD_LINE_TICKS;
  if (h->capture_line >= (int32_t)scd_display_lines(m)) h->capture_line = -1;
}

/* The sampled frame in `h->frame` (0 on success). At 50 Hz the display height is the one latched at the onset before the frame (SEG-154-T009). */
static int scd_produce_frame(const ScdMachine *m, ScdVdpHost *h) {
  const uint8_t *vram = h->host.devices.vdp.vram;
  h->raster.has_vram_journal = 0U;
  if (m->pal) return genesis_vdp_produce_frame_raster_50hz(vram, &h->raster, h->raster_extra, scd_display_lines(m), &h->frame);
  return genesis_vdp_produce_frame_raster(vram, &h->raster, &h->frame);
}

static void scd_capture_frame(ScdMachine *m, ScdFrameCapture *c) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  const GenesisVdpState *vdp = &h->host.devices.vdp;
  static uint8_t canonical[4U + 2U * GENESIS_FRAME_MAX_WIDTH * GENESIS_FRAME_MAX_HEIGHT];
  uint32_t i;
  size_t n;
  c->lines = h->capture_lines_done;
  if (c->lines != scd_display_lines(m)) {
    c->status = 5U;
    return;
  }
  for (i = 0; i < GENESIS_VDP_VRAM_BYTES; ++i) c->vram_display_changes += h->vram_line0[i] != vdp->vram[i];
  for (i = 0; i < c->lines; ++i) {
    const uint16_t *r = (i < GENESIS_RASTER_MAX_LINES ? &h->raster.lines[i] : &h->raster_extra[i - GENESIS_RASTER_MAX_LINES])->registers;
    if ((r[12] & 0x08U) != 0U || (r[0] & 0x04U) == 0U) { /* shadow/highlight or the palette-select mode: not modelled */
      c->status = 2U;
      return;
    }
  }
  if (scd_produce_frame(m, h) != 0) {
    c->status = 3U;
    return;
  }
  c->width = h->frame.width;
  c->height = h->frame.height;
  n = scd_canonical_frame(&h->frame, canonical);
  scd_canonical_sha256(canonical, n, c->sha256);
  {
    uint8_t vdp_state[2U * GENESIS_VDP_REGISTER_COUNT + GENESIS_VDP_CRAM_BYTES + GENESIS_VDP_VSRAM_BYTES + GENESIS_VDP_VRAM_BYTES];
    size_t k = 0U;
    for (i = 0; i < GENESIS_VDP_REGISTER_COUNT; ++i) {
      vdp_state[k++] = (uint8_t)(vdp->registers[i] >> 8);
      vdp_state[k++] = (uint8_t)vdp->registers[i];
    }
    memcpy(vdp_state + k, vdp->cram, GENESIS_VDP_CRAM_BYTES);
    k += GENESIS_VDP_CRAM_BYTES;
    memcpy(vdp_state + k, vdp->vsram, GENESIS_VDP_VSRAM_BYTES);
    k += GENESIS_VDP_VSRAM_BYTES;
    memcpy(vdp_state + k, vdp->vram, GENESIS_VDP_VRAM_BYTES);
    k += GENESIS_VDP_VRAM_BYTES;
    if (scd_capture_write(h->capture_dir, "canon", c->onset, canonical, n) ||
        scd_capture_write(h->capture_dir, "vdp", c->onset, vdp_state, k) ||
        scd_capture_write(h->capture_dir, "work_ram", c->onset, m->work_ram, sizeof m->work_ram) ||
        scd_capture_write(h->capture_dir, "prg_ram", c->onset, m->prg_ram, sizeof m->prg_ram) ||
        scd_capture_write(h->capture_dir, "word_ram", c->onset, m->word_ram, sizeof m->word_ram) ||
        scd_capture_write(h->capture_dir, "cpus", c->onset, m->cpu, sizeof m->cpu)) {
      c->status = 4U;
      return;
    }
  }
  c->status = 1U;
}

int scd_vdp_present_enable(ScdMachine *m) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL || m->bios == NULL) return -1;
  h->present = 1U;
  h->capture_line = -1;
  return 0;
}

int scd_vdp_present_set_extension(ScdMachine *m, GenesisFrameExtension *extension) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL) return -1;
  h->extension = extension;
  return 0;
}

GenesisFrameExtension *scd_vdp_present_extension(const ScdMachine *m) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  return h != NULL ? h->extension : NULL;
}

const GenesisFrameArtifact *scd_vdp_present_take(ScdMachine *m, uint64_t *onset) {
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (h == NULL || !h->present_ready) return NULL;
  h->present_ready = 0U;
  if (onset != NULL) *onset = h->present_onset;
  return &h->frame;
}

void scd_vdp_present_counts(const ScdMachine *m, uint64_t *rendered, uint64_t *skipped, uint64_t *rejected) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  *rendered = h != NULL ? h->present_rendered : 0U;
  *skipped = h != NULL ? h->present_skipped : 0U;
  *rejected = h != NULL ? h->present_rejected : 0U;
}

/* The frame whose active display ended at the onset just processed: rendered from the sampled per-line state and the VRAM at the onset
 * (the capture path's rule). A frame whose first lines were not sampled (the power-on run-in) is skipped, never approximated. */
static void scd_present_frame(ScdMachine *m, ScdVdpHost *h) {
  const GenesisVdpState *vdp = &h->host.devices.vdp;
  /* SEG-148-T015: the frame's journal, when it was open for the whole active display of THIS frame and never overflowed */
  const int journaled = h->host.live_raster == &h->journal && h->journal.frame.has_vram_journal != 0U && h->journal_onset + SCD_FRAME_TICKS == m->vdp_onset;
  const GenesisRasterFrameState *ext_raster = &h->raster;
  h->journal.frame.has_vram_journal = 0U; /* closed: writes from the onset on belong to the vertical blank (they are in the next line-0 image) */
  h->host.live_raster = NULL;
  h->journal_last_valid = 0U;
  h->journal_last_bytes = 0U;
  if (h->capture_lines_done != scd_display_lines(m)) {
    h->present_skipped += 1U;
    return;
  }
  if (scd_produce_frame(m, h) != 0) {
    h->present_rejected += 1U;
    return;
  }
  h->present_rendered += 1U;
  h->present_ready = 1U;
  h->present_onset = m->vdp_frames;
  if (m->frame_rendered != NULL && !m->display_240) m->frame_rendered(m->frame_rendered_ctx, vdp->vram, &h->raster, &h->frame); /* ADR 0406 */
  if (journaled) { /* SEG-148-T015: the extension's input is the same sampled per-line state plus the journal (frame-start VRAM and the active-display writes) */
    memcpy(h->journal.frame.lines, h->raster.lines, sizeof h->journal.frame.lines);
    h->journal.frame.has_vram_journal = 1U;
    h->journal_last_valid = 1U;
    h->journal_last_bytes = h->journal.frame.vram_write_count;
    ext_raster = &h->journal.frame;
  }
  /* SEG-119: the presentation-only extension, produced right after the native frame composed successfully while the VRAM and the per-line state
   * are still the frame's (the same inputs the native render just used; nothing runs between). Without a journal (a Vanilla presentation, an overflow, the
   * first frame after a restore) the producer truthfully reports PARTIAL (NO_VRAM_JOURNAL): it samples the frame's final VRAM and never invents mid-frame
   * history. The result is stamped with this frame's identity (the onset number that scd_vdp_present_take returns), so a consumer can never pair it with another
   * frame. It reads the artifact and writes only the adapter's own surface and result. */
  if (h->extension != NULL) {
    GenesisExtensionResult result;
    /* SEG-148-T015 (the Genesis runtime's rule, runtime.c genesis_run_frame_extension): a compatibility provider may use the work-RAM copy only when it was taken for THIS presentation (the mod layer copies
     * the main work RAM after the onset's frame-end and stamps it with the onset number this frame carries). No provider, no copy: nothing changes. */
    h->extension->compat_ram_valid = (uint8_t)(h->extension->compat_ram != NULL && h->extension->compat_ram_stamp != 0U && h->extension->compat_ram_stamp == h->present_onset);
    genesis_frame_extension_run(h->extension, vdp->vram, ext_raster, &h->frame, &result);
    result.sequence = h->present_onset;
    h->extension->result = result;
    if (result.status == GENESIS_EXT_AVAILABLE || result.status == GENESIS_EXT_PARTIAL) {
      if (h->extension->produced != UINT64_MAX) ++h->extension->produced;
    } else if (result.status == GENESIS_EXT_UNAVAILABLE && h->extension->failed != UINT64_MAX) {
      ++h->extension->failed;
    }
  }
  h->journal.frame.has_vram_journal = 0U;
}

int scd_vdp_present_journal(const ScdMachine *m, uint32_t *bytes) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  if (bytes != NULL) *bytes = h != NULL ? h->journal_last_bytes : 0U;
  return h != NULL && h->journal_last_valid ? 1 : 0;
}

const uint8_t *scd_vdp_present_frame_start_vram(const ScdMachine *m) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  return h != NULL ? h->journal.frame.vram_start : NULL;
}

uint64_t scd_vdp_present_journal_declines(const ScdMachine *m) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  return h != NULL ? h->journal_declines : 0U;
}

uint64_t scd_vdp_present_journal_overflows(const ScdMachine *m) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  return h != NULL ? h->journal.vram_journal_overflows : 0U;
}

void scd_vdp_capture_report(const ScdMachine *m, FILE *out) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  static const char *const names[] = {"pending", "written", "vdp_state_unsupported", "render_failed", "output_failed", "lines_incomplete"};
  uint32_t i;
  if (h == NULL || h->capture_count == 0U) return;
  fprintf(out, ",\"frame_captures\":[");
  for (i = 0; i < h->capture_count; ++i) {
    const ScdFrameCapture *c = &h->captures[i];
    fprintf(out, "%s{\"onset\":%llu,\"status\":\"%s\",\"width\":%u,\"height\":%u,\"vram_display_changes\":%u,\"sha256\":%s%s%s}",
            i ? "," : "", (unsigned long long)c->onset, names[c->status < 6U ? c->status : 0U], c->width, c->height,
            c->vram_display_changes, c->status == 1U ? "\"" : "", c->status == 1U ? c->sha256 : "null", c->status == 1U ? "\"" : "");
  }
  fprintf(out, "]");
}

/* SEG-065-T003: 1 when the event due at `until` is a capture line sample (an observer instant, not a device event). */
int scd_vdp_capture_line_due(const ScdMachine *m, uint64_t until) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  return m->bios != NULL && h != NULL && h->capture_line >= 0 && h->capture_line_tick <= until && h->capture_line_tick < m->vdp_onset;
}

uint64_t scd_frame_ticks_since_origin(const ScdMachine *m, uint64_t t) { return t + SCD_FRAME_TICKS - m->vdp_onset; }

/* ---- SEG-106 (ADR 0250): the VDP horizontal-interrupt counter ------------------------------------------------------------- *
 * One 8-bit counter and one pending latch, stepped once per scan line in GPGX's order (system_frame_scd): an active line (0-223) reloads
 * the counter from register #10 and latches the request when it is 0, otherwise decrements it; the first vertical-blank line (224)
 * latches without a reload when it is 0; the last line (261) reloads. The latch is independent of register #0 IE1; IE1 only gates the
 * level-4 request. Lines are a pure function of the deterministic tick (a grid anchored at the first onset, whose lines are the
 * frame's lines 224...261, 0...223), the counter is brought up to date lazily - before every control-port write and acknowledgement,
 * and by one scheduled event (`hint_at`) while the request could rise - so no sampling partition changes the result. */
/* SEG-154-T009: lines are counted on the grid on which every onset is line 224, whatever the display's height; `from_onset` is a line's distance from the onset. The active lines are the last 224 (or 240)
 * of the frame, the reload line is the one before them. On NTSC these are the lines 0-223 and 261 above. */
static uint32_t scd_hint_from_onset(const ScdMachine *m, uint64_t line) {
  return (uint32_t)((line + SCD_HINT_FRAME_LINES - GENESIS_NTSC_VBLANK_ONSET_LINE) % SCD_HINT_FRAME_LINES);
}

/* One line: updates the counter and returns 1 when the line latches the request. */
static int scd_hint_step(const ScdMachine *m, uint8_t *counter, uint32_t from_onset, uint8_t reload) {
  if (from_onset > SCD_VDP_BLANK_LINES) {
    if (*counter == 0U) {
      *counter = reload;
      return 1;
    }
    *counter = (uint8_t)(*counter - 1U);
  } else if (from_onset == 0U) {
    return *counter == 0U;
  } else if (from_onset == SCD_VDP_BLANK_LINES) {
    *counter = reload;
  }
  return 0;
}

static void scd_hint_latch(ScdMachine *m, uint32_t frame_line) {
  if (!m->hint_pending) {
    m->hint_pending = 1U;
    m->hint_latched += 1U;
    scd_log(m, 0x92U, frame_line, ((GenesisRuntime *)m->vdp_host)->devices.vdp.registers[10]);
  }
}

/* Brings the counter up to date for every line that has started by tick `t`. */
static void scd_hint_sync(ScdMachine *m, uint64_t t) {
  const uint8_t reload = (uint8_t)(((GenesisRuntime *)m->vdp_host)->devices.vdp.registers[10] & 0xFFU);
  const uint64_t target = scd_hint_line_of(m, t);
  while (m->hint_next <= target) {
    const uint32_t from_onset = scd_hint_from_onset(m, m->hint_next);
    const uint32_t frame_line = (from_onset + scd_display_lines(m)) % SCD_HINT_FRAME_LINES; /* the display's own line number */
    /* A whole frame from its line 0 with the counter at the reload value is a fixed transition (it latches iff the reload value is at
     * most 224 and ends reloaded): long idle skips cost one step per frame, not per line. */
    if (frame_line == 0U && m->hint_counter == reload && target - m->hint_next + 1U >= SCD_HINT_FRAME_LINES) {
      const uint64_t frames = (target - m->hint_next + 1U) / SCD_HINT_FRAME_LINES;
      if (reload <= scd_display_lines(m)) scd_hint_latch(m, reload);
      m->hint_next += frames * SCD_HINT_FRAME_LINES;
      continue;
    }
    if (scd_hint_step(m, &m->hint_counter, from_onset, reload)) scd_hint_latch(m, frame_line);
    m->hint_next += 1U;
  }
}

/* The tick of the next line that would latch the request, while a request could still rise (IE1 set, none pending); else none. */
static void scd_hint_arm(ScdMachine *m) {
  const GenesisRuntime *host = (const GenesisRuntime *)m->vdp_host;
  const uint8_t reload = (uint8_t)(host->devices.vdp.registers[10] & 0xFFU);
  uint8_t counter = m->hint_counter;
  uint64_t line = m->hint_next;
  uint32_t i;
  m->hint_at = 0U;
  if (!(host->devices.vdp.registers[0] & 0x0010U) || m->hint_pending) return;
  for (i = 0; i < 2U * SCD_HINT_FRAME_LINES; ++i, ++line)
    if (scd_hint_step(m, &counter, scd_hint_from_onset(m, line), reload)) {
      m->hint_at = scd_hint_line_start(m, line);
      return;
    }
}

/* SEG-154-T009 (ADR 0371): at a vertical-blank onset of the 50 Hz machine the display height register #1 bit 3 asks for becomes the height of the frame that begins ("Changes should be applied on next
 * frame", GPGX core/vdp_ctrl.c reg_w case 1 and core/system.c system_frame_scd: the frame's length and its onset do not move). The line counter is first brought up to the frames before. A 60 Hz
 * display has no 240-line mode: there the bit stays without effect on the schedule, as before. */
static void scd_latch_display_height(ScdMachine *m) {
  const uint8_t wanted = (((const GenesisRuntime *)m->vdp_host)->devices.vdp.registers[1] & 0x000CU) == 0x000CU ? 1U : 0U;
  if (wanted == m->display_240) return;
  scd_hint_sync(m, m->vdp_onset - SCD_FRAME_TICKS);
  m->display_240 = wanted;
  ((GenesisRuntime *)m->vdp_host)->video.display_lines = scd_display_lines(m);
  scd_hint_arm(m);
}

/* The control-port write wrapper: the counter is current before a register can change, and re-armed when register #0 or #10 did. */
int scd_vdp_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  const GenesisRuntime *host = (const GenesisRuntime *)m->vdp_host;
  uint16_t r0, r1, r10;
  int rc;
  if (m->bios == NULL || !is_write || (address & ~3U) != 0xC00004U) return scd_vdp_access_inner(m, address, width, is_write, value, pc);
  scd_hint_sync(m, m->now);
  r0 = host->devices.vdp.registers[0];
  r1 = host->devices.vdp.registers[1];
  r10 = host->devices.vdp.registers[10];
  rc = scd_vdp_access_inner(m, address, width, is_write, value, pc);
  if (rc != 0) return rc;
  if (host->devices.vdp.registers[0] != r0 || host->devices.vdp.registers[10] != r10) {
    /* GPGX m68k_set_irq_delay (reg_w case 0): enabling IE1 while a request is latched, from a MOVE that is not a MOVE.L and while no
     * enabled vertical interrupt is pending, lets the next instruction execute before the interrupt is recognised. */
    if (!(r0 & 0x10U) && (host->devices.vdp.registers[0] & 0x10U) && m->hint_pending && width != 4U &&
        !((host->devices.vdp.registers[1] & 0x20U) && m->vint_pending) && r1 == host->devices.vdp.registers[1])
      m->main_irq_delay = 1U;
    scd_hint_arm(m);
  }
  return 0;
}

uint64_t scd_vdp_next_event(const ScdMachine *m) {
  const ScdVdpHost *h = (const ScdVdpHost *)m->vdp_host;
  uint64_t next = m->vdp_onset;
  if (m->bios == NULL) return UINT64_MAX;
  if (m->vint_at != 0U && m->vint_at < next) next = m->vint_at;
  if (h != NULL && h->capture_line >= 0 && h->capture_line_tick < next) next = h->capture_line_tick;
  if (m->hint_at != 0U && m->hint_at < next) next = m->hint_at; /* SEG-106: the line that latches the H-interrupt request (IE1 set) */
  return next;
}

void scd_vdp_event(ScdMachine *m) {
  GenesisRuntime *host = scd_host(m);
  ScdVdpHost *h = (ScdVdpHost *)m->vdp_host;
  if (m->hint_at != 0U && m->hint_at <= m->vdp_onset && (m->vint_at == 0U || m->hint_at <= m->vint_at) &&
      (h->capture_line < 0 || m->hint_at <= h->capture_line_tick)) {
    scd_hint_sync(m, m->hint_at); /* SEG-106: ties with the onset go to the line check, as GPGX checks the counter before the vertical interrupt */
    scd_hint_arm(m);
    return;
  }
  if (h->capture_line >= 0 && h->capture_line_tick < m->vdp_onset && (m->vint_at == 0U || h->capture_line_tick < m->vint_at)) {
    scd_capture_line(m); /* SEG-065-T003: an active line of a captured frame begins */
    return;
  }
  if (m->vint_at != 0U && m->vint_at < m->vdp_onset) {
    /* SEG-071-T002 (ADR 0177): the vertical interrupt is requested a fixed delay after the onset (GPGX VINT_Hxx_MCYCLE). */
    m->vint_at = 0U;
    m->vint_pending = 1U;
    host->devices.vdp.status_register = (uint16_t)(host->devices.vdp.status_register | 0x0080U); /* F: vertical interrupt occurred */
    scd_log(m, 0x91U, (uint32_t)m->vdp_frames, host->devices.vdp.registers[1]);
    return;
  }
  m->vdp_onset += SCD_FRAME_TICKS;
  m->vdp_frames += 1U;
  if (m->z80 != NULL && scd_z80_registered_ops()->audio_sync != NULL) scd_z80_registered_ops()->audio_sync(m, m->now); /* SEG-115: the sound devices follow guest time at least once per frame */
  scd_mix_advance(m, m->now); /* SEG-107: the audio timeline follows guest time (a no-op unless the mix is enabled) */
  m->vint_at = (m->vdp_onset - SCD_FRAME_TICKS) + ((host->devices.vdp.registers[12] & 1U) ? SCD_VINT_H40_MCLK : SCD_VINT_H32_MCLK) * SCD_MASTER_TICK_TICKS;
  memset(h->fifo_cycles, 0, sizeof h->fifo_cycles); /* GPGX system_frame_scd: the VDP FIFO is empty at the frame's start */
  scd_log(m, 0x90U, (uint32_t)m->vdp_frames, host->devices.vdp.registers[1]);
  if (h->capture_count != 0U || h->present) {
    ScdFrameCapture *done = h->capture_count != 0U ? scd_capture_for(h, m->vdp_frames) : NULL;
    if (done != NULL && done->status == 0U) scd_capture_frame(m, done); /* its active display has just ended */
    if (h->present) scd_present_frame(m, h);
  }
  if (m->pal) scd_latch_display_height(m); /* the frame just shown had the old height */
  if (h->capture_count != 0U || h->present) {
    if (h->present || scd_capture_for(h, m->vdp_frames + 1U) != NULL) { /* the next frame is a target: sample its lines */
      h->capture_line = 0;
      h->capture_lines_done = 0U;
      h->capture_line_tick = m->vdp_onset - scd_display_lines(m) * SCD_LINE_TICKS; /* line 0 of the frame whose onset is next */
    }
  }
}

uint32_t scd_main_request_level(const ScdMachine *m) {
  const GenesisRuntime *host = (const GenesisRuntime *)m->vdp_host;
  if (m->bios == NULL || host == NULL) return 0U;
  if (m->vint_pending && (host->devices.vdp.registers[1] & 0x20U)) return 6U;
  return (m->hint_pending && (host->devices.vdp.registers[0] & 0x10U)) ? 4U : 0U; /* SEG-106: level 6 has priority */
}

/* The highest level that could still wake a stopped main processor (for the STOP and idle rules). */
uint32_t scd_main_wake_level(const ScdMachine *m) {
  const GenesisRuntime *host = (const GenesisRuntime *)m->vdp_host;
  if (m->bios == NULL || host == NULL) return 0U;
  if (host->devices.vdp.registers[1] & 0x20U) return 6U;
  return (host->devices.vdp.registers[0] & 0x10U) ? 4U : 0U;
}

void scd_main_interrupt_acknowledge(ScdMachine *m, uint32_t level) {
  GenesisRuntime *host = (GenesisRuntime *)m->vdp_host;
  if (level == 6U) {
    m->vint_pending = 0U;
    host->devices.vdp.status_register = (uint16_t)(host->devices.vdp.status_register & ~0x0080U);
  } else if (level == 4U) {
    scd_hint_sync(m, m->now); /* a line between the latch and the acknowledgement merges into it (GPGX vdp_68k_irq_ack clears hint_pending) */
    m->hint_pending = 0U;
    scd_hint_arm(m);
  }
}
