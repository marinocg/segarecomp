#ifndef SEGARECOMP_SATURN_CHIP_H
#define SEGARECOMP_SATURN_CHIP_H
#include <stdint.h>

// State belongs to one processor, including its non-coherent cache.
typedef struct {
  uint32_t tags[4][64];
  uint8_t bytes[4096], lru[64], ccr;
} sat_cache;

typedef struct {
  uint32_t src, dst, count, control, vector;
  unsigned request, seen;
} sat_channel;

typedef struct {
  sat_cache cache;
  uint16_t icr, ipra, iprb, vcra, vcrb, vcrc, vcrd, vcrwdt;
  uint16_t frc, ocra, ocrb, capture;
  uint8_t tier, flags, seen, tcr, tocr, configured;
  uint64_t timer_due;
  sat_channel channel[2];
  uint32_t dmaor, dma_seen, last;
  uint64_t dma_due;
  uint32_t divisor, high, low, dvcr, div_vector;
  int overflow_result;
  uint8_t wtcsr, wtcnt, rstcsr, sbycr, wt_seen, drcr[2];
  uint64_t watchdog_due;
  uint8_t smr, brr, scr, tdr, ssr, rdr, serial_seen, shift, transmitting;
  uint8_t rx_byte, rx_error;
  uint8_t rx_bits, tx_bits;
  uint64_t serial_due, rx_due;
  uint32_t bara, bamra, bbr, brcr, barb, bamrb, bbrb, bdrb, bdmrb;
  int breakpoint;
  uint16_t bcr1, bcr2, mcr, sdram_mode, wcr, rtcsr, rtcnt, rtcor;
  uint64_t refresh_due;
  unsigned wait, waits_enabled;
} sat_onchip;
#endif
