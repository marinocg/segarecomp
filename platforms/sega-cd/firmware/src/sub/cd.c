/* SEG-154-T003/T004 (ADR 0365): the native sub kernel's CD layer. Independently authored from the inventory (selector contracts: queued DRIVE / CD-ROM
 * requests executed by the level-4 process, immediate CDB / CDC calls, carry results) and the machine contract (CDD sections 8, CDC section 7). It
 * drives the existing CDD and CDC devices through their registers only; there is no drive model here, only bookkeeping of what was asked.
 *
 * Time: every decision is taken in a level-4 (drive, 75 Hz) or level-5 (CDC) interrupt or in a guest call; nothing waits on a host clock. */
#include "fw_abi.h"
#include "fw_cd.h"
#include "fw_hw.h"
#include "fw_sub.h"

FwCd fw_cd;

#define IRQ_OFF(saved) __asm__ volatile("move.w %%sr,%0\n\tori.w #0x0700,%%sr" : "=d"(saved) : : "memory", "cc")
#define IRQ_RESTORE(saved) __asm__ volatile("move.w %0,%%sr" : : "d"(saved) : "memory", "cc")

static uint8_t bcd(uint32_t v) { return (uint8_t)(((v / 10U) << 4) | (v % 10U)); }
static uint32_t from_bcd(uint8_t v) { return (uint32_t)(v >> 4) * 10U + (v & 0x0FU); }
static uint32_t header_of(uint32_t lba) {
  const uint32_t msf = lba + 150U;
  return ((uint32_t)bcd(msf / 4500U) << 24) | ((uint32_t)bcd((msf / 75U) % 60U) << 16) | ((uint32_t)bcd(msf % 75U) << 8) | 0x01U;
}

static void cdd_send(uint8_t command, uint8_t tx3, const uint8_t *msf_digits) {
  uint8_t tx[10] = {0};
  unsigned i, s = 0;
  tx[0] = command;
  if (msf_digits != 0)
    for (i = 0; i < 6U; ++i) tx[2 + i] = msf_digits[i];
  if (tx3 != 0U) tx[3] = tx3;   /* a TOC request code (TX3) takes precedence over the digit field it shares */
  for (i = 0; i < 9U; ++i) s += tx[i];
  tx[9] = (uint8_t)(~s & 0x0FU);
  fw_cdd_command(tx);
  fw_cd.sent = command;
}

static void cdd_play_at(uint8_t command, uint32_t lba) {
  const uint32_t msf = lba + 150U;
  uint8_t d[6];
  d[0] = (uint8_t)(msf / 4500U / 10U);
  d[1] = (uint8_t)(msf / 4500U % 10U);
  d[2] = (uint8_t)((msf / 75U) % 60U / 10U);
  d[3] = (uint8_t)((msf / 75U) % 60U % 10U);
  d[4] = (uint8_t)(msf % 75U / 10U);
  d[5] = (uint8_t)(msf % 75U % 10U);
  cdd_send(command, 0, d);
}

static void cdc_decode(int on) {
  fw_cdc_write(CDC_IFCTRL, on ? 0x22U : 0x02U);   /* DOUTEN, and DECIEN while reading */
  fw_cdc_write(CDC_CTRL0, on ? 0x84U : 0x00U);    /* DECEN | WRRQ */
  fw_cdc_write(CDC_CTRL1, 0x00U);
  if (on) GA_S_IMASK |= 0x20U;                    /* IEN5 */
  else GA_S_IMASK &= (uint8_t)~0x20U;
}

static void ring_clear(void) {
  fw_cd.ring_head = 0;
  fw_cd.ring_count = 0;
  fw_cd.reading = 0;
}

/* Starts a data read at `lba` (the drive pre-seeks two blocks earlier, as documented; earlier blocks are not delivered). */
static void rom_start(uint32_t lba, uint32_t end) {
  ring_clear();
  fw_cd.rom_active = 1;
  fw_cd.rom_any = 0;
  fw_cd.rom_held = 0;
  fw_cd.rom_next = lba;
  fw_cd.rom_end = end;
  cdc_decode(1);
  cdd_play_at(3, lba >= 2U ? lba - 2U : 0U);
}

static void rom_stop(void) {
  fw_cd.rom_active = 0;
  fw_cd.rom_held = 0;
  cdc_decode(0);
}

/* ---- the level-4 drive process ------------------------------------------------------------------------------------------------------------ */

static int queue_push(uint16_t fn, uint32_t a, uint32_t b) {
  if (fw_cd.queue_count >= FW_CD_QUEUE) return 0;
  {
    FwCdRequest *r = &fw_cd.queue[(fw_cd.queue_head + fw_cd.queue_count) % FW_CD_QUEUE];
    r->fn = fn;
    r->a = a;
    r->b = b;
  }
  ++fw_cd.queue_count;
  return 1;
}

/* TOC acquisition: request 4 (first/last), 3 (lead-out), then 5 for every track; one request per drive tick, its answer read on the next. */
static void toc_step(void) {
  const uint8_t rs1 = GA_S_CDDSTAT(1);
  uint32_t t;
  switch (fw_cd.toc_phase) {
  case 1:
    cdd_send(2, 4, 0);
    fw_cd.toc_phase = 2;
    return;
  case 2:
    if (rs1 != 4U) { cdd_send(2, 4, 0); return; }
    fw_cd.first_track = (uint8_t)(GA_S_CDDSTAT(2) * 10U + GA_S_CDDSTAT(3));
    fw_cd.last_track = (uint8_t)(GA_S_CDDSTAT(4) * 10U + GA_S_CDDSTAT(5));
    if (fw_cd.first_track == 0U || fw_cd.last_track < fw_cd.first_track || fw_cd.last_track > FW_CD_MAX_TRACKS) {
      fw_cd.toc_valid = 0;
      fw_cd.toc_phase = 0;
      fw_cd.busy = 0;
      return;
    }
    cdd_send(2, 3, 0);
    fw_cd.toc_phase = 3;
    return;
  case 3:
    if (rs1 != 3U) { cdd_send(2, 3, 0); return; }
    t = (GA_S_CDDSTAT(2) * 10U + GA_S_CDDSTAT(3)) * 4500U + (GA_S_CDDSTAT(4) * 10U + GA_S_CDDSTAT(5)) * 75U + GA_S_CDDSTAT(6) * 10U + GA_S_CDDSTAT(7);
    fw_cd.leadout = t >= 150U ? t - 150U : 0U;
    fw_cd.toc_track = fw_cd.first_track;
    fw_cd.toc_phase = 4;
    /* fall through to ask for the first track */
    /* FALLTHROUGH */
  case 4: {
    uint8_t d[6] = {0, 0, 0, 0, 0, 0};
    d[2] = (uint8_t)(fw_cd.toc_track / 10U);   /* TX4/TX5 = the track number's digits */
    d[3] = (uint8_t)(fw_cd.toc_track % 10U);
    cdd_send(2, 5, d);
    fw_cd.toc_phase = 5;
    return;
  }
  case 5:
    if (rs1 != 5U) { fw_cd.toc_phase = 4; return; }
    t = (GA_S_CDDSTAT(2) * 10U + GA_S_CDDSTAT(3)) * 4500U + (GA_S_CDDSTAT(4) * 10U + GA_S_CDDSTAT(5)) * 75U + (GA_S_CDDSTAT(6) & 0x07U) * 10U + GA_S_CDDSTAT(7);
    fw_cd.track_start[fw_cd.toc_track] = t >= 150U ? t - 150U : 0U;
    fw_cd.track_data[fw_cd.toc_track] = (GA_S_CDDSTAT(6) & 0x08U) != 0U;
    if (fw_cd.toc_track >= fw_cd.last_track || (fw_cd.toc_end != 0xFFU && fw_cd.toc_track >= fw_cd.toc_end)) {
      fw_cd.toc_valid = 1;
      fw_cd.toc_phase = 0;
      if (fw_cd.last_fn == 0x0010U) {
        if (fw_cd.autoplay && (fw_cd.autoplay_track < fw_cd.first_track || fw_cd.autoplay_track > fw_cd.toc_track)) fw_cd.autoplay = 0;
        fw_cd.settle = FW_CD_DRVINIT_SETTLE;   /* busy until the pause ends */
      } else {
        fw_cd.busy = 0;
      }
      return;
    }
    ++fw_cd.toc_track;
    fw_cd.toc_phase = 4;
    toc_step();
    return;
  default:
    return;
  }
}

static uint32_t track_lba(uint16_t track, int *ok) {
  *ok = fw_cd.toc_valid && track >= fw_cd.first_track && track <= fw_cd.last_track;
  return *ok ? fw_cd.track_start[track] : 0U;
}

static void start_request(const FwCdRequest *r) {
  fw_cd.busy = 1;
  fw_cd.last_fn = r->fn;
  switch (r->fn) {
  case FW_CD_INTERNAL_TOC:
  case 0x0010: /* DRVINIT {startTNO (bit 7: auto-play), endTNO ($FF: all)} */
    rom_stop();
    fw_cd.toc_end = (uint8_t)r->b;
    fw_cd.autoplay = r->fn == 0x0010U && (r->a & 0x80U) != 0U;
    fw_cd.autoplay_track = (uint8_t)(r->a & 0x7FU);
    fw_cd.toc_phase = 1;
    toc_step();
    return;
  case 0x0002: /* MSCSTOP */
    rom_stop();
    cdd_send(1, 0, 0);
    fw_cd.busy = 0;
    return;
  case 0x0008: /* ROMPAUSEON */
    if (fw_cd.rom_active) fw_cd.rom_held = 1;
    cdd_send(6, 0, 0);
    fw_cdc_write(CDC_CTRL0, 0x00U);
    fw_cd.busy = 0;
    return;
  case 0x0009: /* ROMPAUSEOFF */
    if (fw_cd.rom_active) {
      fw_cd.rom_held = 0;
      fw_cdc_write(CDC_CTRL0, 0x84U);
      cdd_play_at(3, fw_cd.rom_next >= 2U ? fw_cd.rom_next - 2U : 0U);
    }
    fw_cd.busy = 0;
    return;
  case 0x0017: /* ROMREAD */
    rom_start(r->a, 0xFFFFFFFFUL);
    fw_cd.busy = 0;
    return;
  case 0x0020: /* ROMREADN */
    rom_start(r->a, r->a + r->b);
    fw_cd.busy = 0;
    return;
  case 0x0021: /* ROMREADE: the second long is the last sector (manual; megadev says a count - inventory: disputed) */
    rom_start(r->a, r->b + 1U);
    fw_cd.busy = 0;
    return;
  case 0x0018: /* ROMSEEK */
    rom_stop();
    cdd_play_at(4, r->a);
    fw_cd.busy = 0;
    return;
  default:
    fw_cd.busy = 0;
    return;
  }
}

void fw_cd_level4(void) {
  fw_cd.rs0 = GA_S_CDDSTAT(0);
  fw_cd.rs1 = GA_S_CDDSTAT(1);
  if (fw_cd.rs1 == 0U && fw_cd.sent == 0U) {   /* a status answer carrying the absolute time: keep it for CDBSTAT */
    fw_cd.abs_msf = ((uint32_t)(GA_S_CDDSTAT(2) * 16U + GA_S_CDDSTAT(3)) << 24) | ((uint32_t)(GA_S_CDDSTAT(4) * 16U + GA_S_CDDSTAT(5)) << 16) |
                    ((uint32_t)(GA_S_CDDSTAT(6) * 16U + GA_S_CDDSTAT(7)) << 8) | GA_S_CDDSTAT(8);
  }
  ++fw_cd.ticks;
  if (fw_cd.toc_phase != 0U) {
    toc_step();
    return;
  }
  if (fw_cd.rom_active && fw_cd.rom_held == 2U && fw_cd.ring_count == 0U) {   /* every held block was delivered: resume where the read stopped */
    fw_cd.rom_held = 0;
    fw_cdc_write(CDC_CTRL0, 0x84U);
    cdd_play_at(3, fw_cd.rom_next >= 2U ? fw_cd.rom_next - 2U : 0U);
    return;
  }
  if (fw_cd.settle != 0U) {   /* DRVINIT's documented pause after the TOC */
    if (--fw_cd.settle == 0U) {
      if (fw_cd.autoplay) cdd_play_at(3, fw_cd.track_start[fw_cd.autoplay_track]);
      fw_cd.busy = 0;
    }
    return;
  }
  if (fw_cd.queue_count != 0U) {
    const FwCdRequest r = fw_cd.queue[fw_cd.queue_head];
    fw_cd.queue_head = (uint8_t)((fw_cd.queue_head + 1U) % FW_CD_QUEUE);
    --fw_cd.queue_count;
    start_request(&r);
    return;
  }
  cdd_send(0, 0, 0);   /* nothing to do: ask for the status (keeps RS0-RS9 current) */
}

/* ---- the level-5 CDC process ---------------------------------------------------------------------------------------------------------------- */

void fw_cd_level5(void) {
  const uint8_t ifstat = fw_cdc_read(CDC_IFSTAT);
  if ((ifstat & 0x40U) == 0U) fw_cdc_write(CDC_DTACK, 0);   /* a transfer ended: release its interrupt */
  if ((ifstat & 0x20U) == 0U) {                              /* a block was decoded */
    const uint16_t pt = (uint16_t)(fw_cdc_read(CDC_PTL) | ((uint16_t)fw_cdc_read(CDC_PTH) << 8));
    const uint32_t header = ((uint32_t)fw_cdc_read(CDC_HEAD0) << 24) | ((uint32_t)fw_cdc_read(CDC_HEAD0 + 1) << 16) |
                            ((uint32_t)fw_cdc_read(CDC_HEAD0 + 2) << 8) | fw_cdc_read(CDC_HEAD0 + 3);
    (void)fw_cdc_read(CDC_STAT3);
    fw_cd.last_header = header;
    if (!fw_cd.rom_active || fw_cd.rom_held != 0U || fw_cd.ring_count >= FW_CD_RING) return;
    if (fw_cd.rom_any ? (header & 0xFFU) == 0U : header != header_of(fw_cd.rom_next)) return;
    if (fw_cd.rom_any) fw_cd.rom_next = (from_bcd((uint8_t)(header >> 24)) * 4500U + from_bcd((uint8_t)(header >> 16)) * 75U + from_bcd((uint8_t)(header >> 8))) - 150U;
    {
      const uint8_t slot = (uint8_t)((fw_cd.ring_head + fw_cd.ring_count) % FW_CD_RING);
      fw_cd.ring_pt[slot] = pt;
      fw_cd.ring_header[slot] = header;
      ++fw_cd.ring_count;
    }
    ++fw_cd.rom_next;
    if (fw_cd.rom_end != 0xFFFFFFFFUL && fw_cd.rom_next >= fw_cd.rom_end) {   /* ROMREADN / ROMREADE: pause and stop the CDC by themselves */
      fw_cd.rom_active = 0;
      cdd_send(6, 0, 0);
      fw_cdc_write(CDC_CTRL0, 0x00U);
    } else if (fw_cd.ring_count >= FW_CD_HOLD_AT) {   /* hold: pause the drive and stop writing so no undelivered block is overwritten */
      fw_cd.rom_held = 2;
      cdd_send(6, 0, 0);
      fw_cdc_write(CDC_CTRL0, 0x00U);
    }
  }
}

void fw_cd_init(void) {
  GA_S_CDDCTRL = 0x04;   /* HOCK */
  fw_cd.queue_head = fw_cd.queue_count = 0;
  ring_clear();
  fw_cd.volume = fw_cd.master_volume = 0x400U;
  (void)queue_push(FW_CD_INTERNAL_TOC, 1, 0xFF);
  GA_S_IMASK |= 0x10U;   /* IEN4: the drive process */
}

/* ---- _CDBIOS ------------------------------------------------------------------------------------------------------------------------------- */

static uint32_t rd32(uint32_t a) { return FW_REG32(a); }

static uint16_t fault(uint16_t cls, uint16_t selector, uint32_t detail) {
  fw_sub_fault(cls, SUB_CDBIOS, selector, detail);
  return 1;
}

static uint16_t queued(FwRegs *r, uint32_t a, uint32_t b) {
  uint16_t sr;
  int ok;
  IRQ_OFF(sr);
  ok = queue_push((uint16_t)r->d0, a, b);
  IRQ_RESTORE(sr);
  if (!ok) return fault(FW_FAULT_INVALID_REQUEST, (uint16_t)r->d0, FW_CD_QUEUE);
  return 0;
}

uint16_t fw_cdbios(FwRegs *r) {
  const uint16_t fn = (uint16_t)r->d0;
  uint16_t sr;
  switch (fn) {
  case 0x0002: case 0x0008: case 0x0009:            /* MSCSTOP, ROMPAUSEON, ROMPAUSEOFF */
    return queued(r, 0, 0);
  case 0x0010: {                                     /* DRVINIT: A0 -> {startTNO.b, endTNO.b} */
    const uint8_t start = FW_REG8(r->a0), end = FW_REG8(r->a0 + 1U);
    if ((start & 0x7FU) == 0U || (start & 0x7FU) > FW_CD_MAX_TRACKS || (end != 0xFFU && (end == 0U || end > FW_CD_MAX_TRACKS)))
      return fault(FW_FAULT_INVALID_REQUEST, fn, ((uint32_t)start << 8) | end);
    return queued(r, start, end);
  }
  case 0x0017: case 0x0018:                          /* ROMREAD, ROMSEEK: A0 -> sector.l */
    return queued(r, rd32(r->a0), 0);
  case 0x0020: case 0x0021:                          /* ROMREADN {sector, count}, ROMREADE {first, last} */
    if (fn == 0x0021 && rd32(r->a0 + 4U) < rd32(r->a0)) return fault(FW_FAULT_INVALID_REQUEST, fn, rd32(r->a0));
    if (fn == 0x0020 && (rd32(r->a0 + 4U) == 0U || rd32(r->a0) + rd32(r->a0 + 4U) < rd32(r->a0)))
      return fault(FW_FAULT_INVALID_REQUEST, fn, rd32(r->a0 + 4U));
    return queued(r, rd32(r->a0), rd32(r->a0 + 4U));
  case 0x0080:                                       /* CDBCHK: carry set while a request is queued or running */
    return (fw_cd.queue_count != 0U || fw_cd.busy != 0U) ? 1U : 0U;
  case 0x0081: {                                     /* CDBSTAT: rebuild the 32-byte table (inventory sub.area.cdstat_layout) and return it */
    volatile uint8_t *const s = (volatile uint8_t *)SUB_CDSTAT;
    uint8_t hi, lo;
    unsigned i;
    fw_cd.rs0 = GA_S_CDDSTAT(0);                     /* the drive's status now, not as of the last drive tick */
    switch (fw_cd.rs0) {
    case 0x01U: hi = 0x01; break;                    /* playing */
    case 0x02U: hi = 0x08; break;                    /* seeking */
    case 0x03U: hi = 0x03; break;                    /* scanning */
    case 0x04U: hi = 0x05; break;                    /* paused */
    case 0x05U: hi = 0x40; break;                    /* tray open */
    case 0x0BU: hi = 0x10; break;                    /* no disc */
    default: hi = 0x00; break;                       /* stopped (and the drive's TOC/standby states) */
    }
    if (fw_cd.toc_phase != 0U) hi = 0x20;            /* reading the TOC */
    if (!fw_cd.rom_active) lo = 0x00;                /* read complete */
    else if (fw_cd.rom_held != 0U) lo = 0x05;        /* read paused */
    else lo = fw_cd.rs0 == 0x02U ? 0x08U : 0x01U;    /* seek for read / reading */
    s[0] = hi;
    s[1] = lo;
    for (i = 4; i < 24U; ++i) s[i] = 0;              /* cdd_status[20]: fields this kernel does not track stay 0 */
    s[4] = fw_cd.rs0;
    s[5] = fw_cd.rs1;
    s[8] = (uint8_t)(fw_cd.abs_msf >> 24);
    s[9] = (uint8_t)(fw_cd.abs_msf >> 16);
    s[10] = (uint8_t)(fw_cd.abs_msf >> 8);
    s[11] = (uint8_t)fw_cd.abs_msf;
    if (fw_cd.toc_valid) {
      const uint32_t lead = fw_cd.leadout + 150U;
      s[16] = fw_cd.first_track;
      s[17] = fw_cd.last_track;
      s[20] = bcd(lead / 4500U);
      s[21] = bcd((lead / 75U) % 60U);
      s[22] = bcd(lead % 75U);
    }
    s[24] = (uint8_t)(fw_cd.master_volume >> 8);
    s[25] = (uint8_t)fw_cd.master_volume;
    s[26] = (uint8_t)((fw_cd.volume << 4) >> 8);
    s[27] = (uint8_t)(fw_cd.volume << 4);
    s[28] = (uint8_t)(fw_cd.last_header >> 24);
    s[29] = (uint8_t)(fw_cd.last_header >> 16);
    s[30] = (uint8_t)(fw_cd.last_header >> 8);
    s[31] = (uint8_t)fw_cd.last_header;
    r->a0 = SUB_CDSTAT;
    return 0;
  }
  case 0x0083: {                                     /* CDBTOCREAD: D1.W track -> D0.L BCD mm:ss:ff:tno, D1.B 0 audio / $FF data */
    int ok;
    const uint32_t lba = track_lba((uint16_t)r->d1, &ok);
    if (!ok) {
      r->d0 = 0;
      return 0;
    }
    {
      const uint32_t msf = lba + 150U;
      r->d0 = ((uint32_t)bcd(msf / 4500U) << 24) | ((uint32_t)bcd((msf / 75U) % 60U) << 16) | ((uint32_t)bcd(msf % 75U) << 8) | bcd((uint16_t)r->d1);
      r->d1 = (r->d1 & 0xFFFFFF00UL) | (fw_cd.track_data[(uint16_t)r->d1] ? 0xFFU : 0x00U);
    }
    return 0;
  }
  case 0x0087:                                       /* CDCSTART: decode from where the drive is */
    IRQ_OFF(sr);
    ring_clear();
    fw_cd.rom_active = 1;
    fw_cd.rom_any = 1;                               /* every data block, from wherever the drive is (the caller checks headers) */
    fw_cd.rom_held = 0;
    fw_cd.rom_end = 0xFFFFFFFFUL;
    cdc_decode(1);
    IRQ_RESTORE(sr);
    return 0;
  case 0x0089:                                       /* CDCSTOP */
    IRQ_OFF(sr);
    rom_stop();
    ring_clear();
    IRQ_RESTORE(sr);
    return 0;
  case 0x008A:                                       /* CDCSTAT: carry clear when a block is ready */
    return fw_cd.ring_count != 0U ? 0U : 1U;
  case 0x008B: {                                     /* CDCREAD: prepare the oldest block for the selected destination */
    uint16_t pt;
    if (fw_cd.ring_count == 0U) return 1;
    pt = fw_cd.ring_pt[fw_cd.ring_head];
    fw_cdc_write(CDC_DBCL, (uint8_t)((FW_CD_TRANSFER - 1U) & 0xFFU));
    fw_cdc_write(CDC_DBCH, (uint8_t)((FW_CD_TRANSFER - 1U) >> 8));
    fw_cdc_write(CDC_DACL, (uint8_t)((pt + 4U) & 0xFFU));
    fw_cdc_write(CDC_DACH, (uint8_t)(((pt + 4U) >> 8) & 0x3FU));
    fw_cdc_write(CDC_DTRG, 0);
    fw_cd.reading = 1;
    r->d0 = fw_cd.ring_header[fw_cd.ring_head];
    return 0;
  }
  case 0x008C: {                                     /* CDCTRN: sub reads the prepared block: A0 data, A1 header */
    uint32_t i;
    volatile uint16_t *dst;
    if (!fw_cd.reading || (GA_S_CDCMODE & 0x07U) != CDC_DEST_SUB) return 1;
    if ((r->a0 & 1U) != 0U || (r->a1 & 1U) != 0U) return fault(FW_FAULT_INVALID_REQUEST, fn, r->a0);
    dst = (volatile uint16_t *)r->a0;
    for (i = 0; i < FW_CD_TRANSFER / 2U; ++i) {
      if ((GA_S_CDCMODE & 0x40U) == 0U) return 1;    /* DSR fell: no data */
      dst[i] = GA_S_HOSTDATA;
    }
    {
      const uint32_t h = fw_cd.ring_header[fw_cd.ring_head];
      volatile uint16_t *hd = (volatile uint16_t *)r->a1;
      hd[0] = (uint16_t)(h >> 16);
      hd[1] = (uint16_t)h;
    }
    r->a0 += FW_CD_TRANSFER_ADVANCE;
    r->a1 += 4U;
    return 0;
  }
  case 0x008D:                                       /* CDCACK: the block is done */
    IRQ_OFF(sr);
    if (fw_cd.ring_count != 0U) {
      fw_cd.ring_head = (uint8_t)((fw_cd.ring_head + 1U) % FW_CD_RING);
      --fw_cd.ring_count;
    }
    fw_cd.reading = 0;
    IRQ_RESTORE(sr);
    return 0;
  case 0x0095:                                       /* LEDSET: D1.W mode (recorded; the LEDs are the Gate Array's LED byte) */
    GA_S_LED = (uint8_t)r->d1;
    FW_REG16(SUB_CDSTAT + 2U) = (uint16_t)r->d1;
    return 0;
  case 0x0085:                                       /* FDRSET: D1.W volume $0000-$0400 (bit 15: master) */
    if ((r->d1 & 0x7FFFU) > 0x400U) return fault(FW_FAULT_INVALID_REQUEST, fn, r->d1);
    if ((r->d1 & 0x8000U) != 0U) fw_cd.master_volume = (uint16_t)(r->d1 & 0x7FFFU);
    else fw_cd.volume = (uint16_t)r->d1;
    {
      const uint16_t v = fw_cd.volume < fw_cd.master_volume ? fw_cd.volume : fw_cd.master_volume;
      GA_S_FADER = (uint16_t)((v > 0x3FFU ? 0x3FFU : v) << 4);
    }
    return 0;
  case 0x0096:                                       /* CDCSETMODE: D1.W bit0 Mode 2, bit1 CD-DA, bit2 deliver error blocks, bit3 re-read */
    /* The kernel decodes Mode 1 only; the drive model delivers no erroneous block, so bits 2-3 change nothing observable and are recorded.
     * Mode 2 / CD-DA decoding is not implemented: a typed fault, never a silent Mode-1 read. */
    if ((r->d1 & 0xFFF3U) != 0U) return fault(FW_FAULT_INVALID_REQUEST, fn, r->d1 & 0xFFFFU);
    fw_cd.cdc_mode = (uint16_t)r->d1;
    return 0;
  default:
    return fault(FW_FAULT_UNKNOWN_SELECTOR, fn, 0);
  }
}
