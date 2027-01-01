#ifndef SEGARECOMP_32X_MACHINE_H
#define SEGARECOMP_32X_MACHINE_H
// The Sega 32X (ADR 0421): a Genesis, two SH7604 and the adapter between them.
//
// The Genesis side is the shared Genesis runtime, unchanged: its master clock is the machine's
// clock and its interrupt, video and sound devices are used as they are. This module adds the
// adapter's registers, the two SH-2 with their on-chip devices, SDRAM, the frame buffers, the
// bitmap video and the PWM sound. Code comes only from the program the build generated: nothing
// is decoded at run time and an address without compiled code is a typed stop.
//
// Hardware facts: Sega, 32X Hardware Manual (X) and Hitachi, SH7604 Hardware Manual (H), both
// listed in docs/references/sh2.md.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "runtime.h"
#include "segarecomp/codegen/c11/runtime/sh2_runtime.h"
#include "vdp_render.h"

enum {
  S32X_MASTER = 0,
  S32X_SLAVE = 1,
  S32X_MAX_ROM = 4 << 20,
  S32X_SDRAM = 1 << 18,
  S32X_FRAME = 1 << 17, // bytes of one frame buffer
  S32X_WIDTH = 320,
  S32X_HEIGHT = 224,
  S32X_FIFO = 8,
  S32X_BINDINGS = 24,
  S32X_SLICE = 224, // master clocks the processors run one after the other: 96 SH-2 cycles
  S32X_AUDIO_RING = 8192,
  S32X_RATE = 44100
};

// Why a program ended. Everything but BUDGET is the guest's.
typedef enum {
  S32X_RUNNING,
  S32X_BUDGET,
  S32X_MAIN_MISSING, // no compiled code at the 68000's PC
  S32X_MAIN_ACCESS,  // the 68000 reached something the machine does not have
  S32X_MAIN_DEVICE,  // a typed stop of the Genesis runtime
  S32X_MAIN_FORM,    // an exception without a handler the machine can enter
  S32X_SUB_MISSING,  // no compiled code at an SH-2's PC
  S32X_SUB_ACCESS,
  S32X_SUB_FORM,
  S32X_BAD_PROGRAM
} s32x_end;
const char *s32x_end_name(s32x_end);

// A run of cartridge bytes that an SH-2 executes, in place or from a verbatim copy.
typedef struct {
  uint32_t id, size; // size: the end of the admitted code
  const uint16_t *words;
  const uint32_t *admitted; // one bit a word
  uint32_t rom;             // offset of word 0 in the cartridge, UINT32_MAX for a derived one
} s32x_code;

typedef struct s32x_machine s32x_machine;

// Cartridge bytes the 68000 executes at `address`: through a window, or from a copy in work RAM.
// A page function runs from the PC and returns when the PC leaves its page or it is time; an
// address it was not compiled for, or whose bytes in RAM are others, it leaves as it found it.
typedef void (*s32x_page)(s32x_machine *, GenesisRuntime *);
enum { S32X_PAGE = 10 }; // address bits of a page
typedef struct {
  uint32_t address, rom, size;
  const s32x_page *pages; // one for each page the space touches, by address; 0 for none
} s32x_space;

typedef struct {
  const char *sha256; // of the cartridge
  uint32_t rom_size;
  const s32x_code *code;
  unsigned code_count;
  const s32x_space *spaces;
  unsigned space_count;
  // Places in work RAM where the program keeps a jump and changes its destination.
  const uint32_t *jumps;
  unsigned jump_count;
} s32x_program;
extern const s32x_program s32x_compiled;

typedef struct {
  uint32_t image, base;
} s32x_binding;

typedef struct {
  uint32_t sar, dar, tcr, chcr;
  uint8_t vector, done_read;
} s32x_dma;

typedef struct {
  sh2_state cpu;
  s32x_machine *m;
  sh2_cache cache;
  sh2_span *span; // while a burst runs: the bus ends it by clearing `until`
  unsigned wait;
  uint64_t waited; // cpu.cycles + waited is this processor's time, in its own cycles
  int id, running;
  // Interrupts of the adapter.
  uint8_t mask; // V, H, CMD, PWM in bits 3-0
  uint8_t raised;
  // On-chip devices.
  uint16_t ipra, iprb, vcra, vcrb, vcrc, vcrd, vcrwdt, icr;
  uint8_t sci[6], sbycr;
  uint16_t frc, ocra, ocrb, capture;
  uint8_t tier, ftcsr, ftcsr_read, tcr, tocr, latch;
  uint64_t frt_at;
  uint8_t wtcsr, wtcnt, rstcsr, wdt_read;
  uint64_t wdt_at;
  uint32_t dvsr, dvdnth, dvdntl, dvcr, vcrdiv;
  s32x_dma dma[2];
  uint8_t dmaor, drcr[2];
  uint32_t bsc[8], ubc[16];
  s32x_binding bound[S32X_BINDINGS];
  unsigned bindings;
  uint64_t instructions_stopped_at;
} s32x_cpu;

struct s32x_machine {
  const s32x_program *program;
  const uint8_t *rom;
  uint32_t rom_size;
  GenesisRuntime *genesis;
  s32x_cpu cpu[2];
  uint8_t sdram[S32X_SDRAM];
  uint8_t frame[2][S32X_FRAME];
  uint16_t palette[256]; // with the priority bit
  uint16_t regs[32];     // the shared system registers, as the 68000 numbers them
  uint16_t vdp[8];
  uint8_t hen;     // H interrupts during the vertical blank
  uint8_t hcount, hleft;
  uint8_t select;     // the frame buffer shown
  uint64_t fill_until; // master clock: a fill is at work until then
  uint8_t select_next; // and the one asked for
  uint32_t hint_vector;
  // The FIFO of the 68000's DMA to an SH-2.
  uint16_t fifo[S32X_FIFO];
  unsigned fifo_at, fifo_count;
  // PWM
  uint16_t pwm[2][4];
  unsigned pwm_count[2];
  uint16_t pwm_level[2];
  unsigned pwm_timer;
  uint64_t pwm_next; // SH-2 cycle of the next sample
  // Time
  uint64_t now;  // master clocks every processor has reached
  uint64_t line; // scanlines entered
  // The 68000
  uint64_t until;
  uint64_t main_instructions, budget; // budget: 0 is none
  unsigned main_space;                // the last one that ran
  // The cartridge as the Genesis part sees it, and its battery-backed memory.
  GenesisOwnedCartridgeRegion region;
  GenesisCartridgeSramConfig save;
  uint8_t save_bytes[SEGARECOMP_GENESIS_CARTRIDGE_SRAM_MAX_STORAGE_BYTES];
  // End of the run
  s32x_end end;
  uint32_t end_pc, end_address, end_detail;
  uint32_t end_cpu;
  // Accesses with nothing behind them: kept for the report, without effect.
  uint64_t ignored;
  uint32_t ignored_first;
  // Picture: the 32X lines as shown, then what the two video parts make together.
  uint16_t layer[S32X_HEIGHT][S32X_WIDTH];
  uint8_t layer_on[S32X_HEIGHT], layer_invert[S32X_HEIGHT];
  GenesisFrameArtifact genesis_frame;
  GenesisVdpFrameAux genesis_aux;
  int genesis_frame_ok;
  GenesisRasterCapture capture;
  GenesisLiveFrameObserver observer;
  GenesisFrameArtifact latest;
  uint8_t picture[S32X_HEIGHT][S32X_WIDTH][3];
  uint64_t frames;
  void *frame_context;
  void (*on_frame)(void *, s32x_machine *);
  // Sound of the PWM part, one entry for each 44.1 kHz frame.
  int16_t audio[S32X_AUDIO_RING][2];
  uint64_t audio_write, audio_read;
  uint64_t audio_mark;
  int64_t audio_sum[2];
  double audio_dc[2];
  // Development only: names every admitted word a program runs.
  void *watch_context;
  void (*on_bind)(void *, s32x_machine *, int cpu, uint32_t pc, uint32_t image, uint32_t base);
};

// `rom` has to outlive the machine. Zero, or the machine cannot be made.
int s32x_init(s32x_machine *, GenesisRuntime *, const s32x_program *, const uint8_t *rom, uint32_t size);
// Runs until the next picture is ready or the program ends.
s32x_end s32x_run_frame(s32x_machine *);
// The mixed sound so far, at 44.1 kHz: how many frames were copied.
unsigned s32x_audio(s32x_machine *, int16_t *out, unsigned frames);
// SHA-256 over the state both sides can see: equal for equal runs.
void s32x_digest(const s32x_machine *, uint8_t out[32]);

// ---- what the generated 68000 program calls ----
int s32x_main_read(s32x_machine *, uint32_t address, unsigned width, uint32_t *value);
int s32x_main_write(s32x_machine *, uint32_t address, unsigned width, uint32_t value);
int s32x_main_return(s32x_machine *, int exception, uint32_t *pc);
int s32x_main_exception(s32x_machine *, unsigned vector, uint32_t pc, uint32_t cycles);
void s32x_main_stop(s32x_machine *, s32x_end, uint32_t pc);
int s32x_main_slow_retire(s32x_machine *, uint32_t cycles);
static inline const void *s32x_main_target(uint32_t pc) { return pc == UINT32_MAX ? 0 : ""; }
// Nonzero: the instruction after this one may run here.
static inline int s32x_main_retire(s32x_machine *m, GenesisRuntime *g, uint32_t cycles) {
  ++m->main_instructions;
  if (!genesis_runtime_retire_quiet(g, cycles) && !s32x_main_slow_retire(m, cycles))
    return 0;
  return g->scheduler.master_ticks < m->until;
}

// ---- between the parts of the machine ----
static inline uint64_t s32x_time(const s32x_cpu *c) { return c->cpu.cycles + c->waited; }
static inline uint64_t s32x_cycles(uint64_t master) { return master * 3u / 7u; }
static inline uint32_t s32x_be(const uint8_t *p, unsigned w) {
  return w == 1   ? p[0]
         : w == 2 ? (uint32_t)p[0] << 8 | p[1]
                  : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline void s32x_put(uint8_t *p, unsigned w, uint32_t v) {
  for (unsigned i = w; i--; v >>= 8)
    p[i] = (uint8_t)v;
}
void s32x_stop(s32x_machine *, s32x_end, unsigned cpu, uint32_t pc, uint32_t address, uint32_t detail);
// An access with nothing behind it.
void s32x_ignore(s32x_machine *, uint32_t address);

// cpu.c
void s32x_cpu_connect(s32x_cpu *, s32x_machine *); // its links to the machine, which a state does not hold
void s32x_cpu_reset(s32x_cpu *);
void s32x_cpu_start(s32x_cpu *, uint32_t pc, uint32_t sp, uint32_t vbr);
void s32x_cpu_run(s32x_cpu *, uint64_t until);
void s32x_cpu_yield(s32x_cpu *);
void s32x_fifo_drain(s32x_machine *);
void s32x_dreq(s32x_machine *, unsigned channel);
// The SH-2 bus without the processor's own cache. Zero: nothing there.
int s32x_bus(s32x_cpu *, uint32_t address, unsigned width, int write, uint32_t *value);

// chip.c: the devices at 0xfffffe00 and above.
int s32x_chip_access(s32x_cpu *, uint32_t address, unsigned width, int write, uint32_t *value);
unsigned s32x_chip_level(const s32x_cpu *, unsigned *vector);
// Brings the timers to `time`; the next moment one of them raises something.
uint64_t s32x_chip_timers(s32x_cpu *, uint64_t time);

// adapter.c: registers of both sides.
uint16_t s32x_main_register(s32x_machine *, uint32_t offset);
void s32x_main_register_write(s32x_machine *, uint32_t offset, unsigned width, uint32_t value);
uint16_t s32x_sub_register(s32x_cpu *, uint32_t offset);
void s32x_sub_register_write(s32x_cpu *, uint32_t offset, unsigned width, uint32_t value);
void s32x_raise(s32x_machine *, uint8_t which);
void s32x_vectors(s32x_machine *);

// video.c
uint16_t s32x_video_register(s32x_machine *, uint32_t offset, uint64_t master);
void s32x_video_write(s32x_machine *, uint32_t offset, unsigned width, uint32_t value, uint64_t master);
void s32x_frame_write(s32x_machine *, uint32_t offset, unsigned width, uint32_t value);
void s32x_video_line(s32x_machine *, unsigned line);
void s32x_video_blank(s32x_machine *);
void s32x_compose(s32x_machine *);

// pwm.c
uint16_t s32x_pwm_register(s32x_machine *, uint32_t offset);
void s32x_pwm_write(s32x_machine *, uint32_t offset, unsigned width, uint32_t value, uint64_t cycle);
void s32x_pwm_run(s32x_machine *, uint64_t cycle);

enum { S32X_V = 8, S32X_H = 4, S32X_CMD = 2, S32X_PWM = 1 };
#ifdef __cplusplus
}
#endif
#endif
