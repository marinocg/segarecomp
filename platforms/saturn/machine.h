#ifndef SEGARECOMP_SATURN_MACHINE_H
#define SEGARECOMP_SATURN_MACHINE_H

#include "chip.h"
#include "dsp.h"
#include "segarecomp/codegen/c11/runtime/sh2_runtime.h"

enum {
  SAT_BACKUP = 0x00180000,
  SAT_BACKUP_SIZE = 32768,
  SAT_DMA_SPANS = 256,
  SAT_ROM_SIZE = 524288,
  SAT_LOW = 0x00200000,
  SAT_HIGH = 0x06000000,
  SAT_SIZE = 0x100000,
  SAT_HIGH_WINDOW = 0x2000000,
  SAT_COMREG = 0x2010001f,
  SAT_SSHON = 2,
  SAT_SSHOFF = 3,
  SAT_TO_SLAVE = 0x21000000,
  SAT_TO_MASTER = 0x21800000,
  SAT_SCU = 0x05fe0000,
  SAT_ABUS = 0x02000000,
  SAT_EXPANSION = 0x02400000, // the Extended RAM Cartridge
  SAT_EXPANSION_SIZE = 0x00400000,
  SAT_DMA = 2,
  SAT_DMA_END = 0x4b,
  SAT_CAPTURE = 0x60,
  SAT_HZ = 28636400,
  SAT_LEAD = 256,   // cycles, about nine microseconds
  SAT_CLOSE = 2048, // cycles after a signal between the processors, in which it is only
  SAT_NEAR = 32,
  SAT_MASTER = 0,
  SAT_SLAVE = 1
};

typedef struct {
  uint32_t image, entry, stack_top, vbr;
  uint32_t request, reply, notify;
} sat_vector;

typedef struct sat_machine sat_machine;

// A position-independent code image (ADR 0385): source bytes whose admitted
// offsets were compiled without a guest base. The runtime binds it to the
// base where live Work RAM is an exact copy of it.
typedef struct {
  uint32_t image, size;
  const uint8_t *bytes;
} sat_dynamic;
enum {
  SAT_BINDINGS = 16,
  SAT_ANCHOR = 32,
  SAT_MIN_RUN = 64,
  SAT_MAX_OCCURRENCES = 64,
  SAT_CANDIDATES = 8
};
// Which dynamic image Work RAM at `pc` is an exact copy of: 1 and the image and
// its base, or 0. The `tried` ones are left out.
int sat_identify(const sat_dynamic *dynamic, unsigned count, const uint8_t *low,
                 const uint8_t *high, uint32_t pc, const uint32_t *tried_image,
                 const uint32_t *tried_base, unsigned tried, uint32_t *image, uint32_t *base);

// One predeclared external transaction on the next generated boundary.
// The caller supplies bus occupancy, never the SH-2 instruction cost.
typedef enum { SAT_FETCH, SAT_READ, SAT_WRITE } sat_access;
typedef struct {
  uint32_t image, pc, address, width, occupancy;
  sat_access kind;
  uint64_t requested;
} sat_request;
typedef struct {
  sat_machine *board;
  unsigned id;
  sat_vector boot;
  sh2_state cpu;
  sat_onchip io;
  int internal_irq;
  sat_request request;
  uint64_t fetch_wait, data_wait;
  struct sat_attempt *attempt; // valid only during the scheduled sh2_run call
  int held, capture, external_clock;
  uint64_t ready, captures, acknowledgements;
  uint64_t capture_due, wake_due;
  int waking, standby;
  int unknown_wait, unknown_visibility;
  // Explicit replay snapshot of the first high RAM line on this chip.
  uint8_t line[16];
  int line_valid, line_enabled;
  uint32_t fetched;     // inner loop only: the cache line of the last fetch, as PC / 16
  unsigned fetched_way; // and where it was found; the tag still decides
  // Static image to return to from a dynamic one, and the bound dynamic
  // images, most recently used first.
  uint32_t stage_image;
  struct {
    uint32_t image, base;
  } bound[SAT_BINDINGS];
  unsigned bindings;
} sat_chip;

// One successful CPU boundary. Tick values are in the synthetic board
// domain. The PC and image identify the interrupted or issued instruction.
typedef struct {
  uint64_t issue, ready, intrinsic;
  uint32_t image, pc, next_pc, grant_wait, extra_wait, bus_wait;
  sat_request grant; // occupancy == 0 for an unplanned boundary
  unsigned chip;
  sh2_stop result;
} sat_boundary;

typedef void (*sat_trace)(void *, uint64_t, unsigned, uint32_t, unsigned, int, uint32_t);

// Owns both bus contexts. Keep its address stable after initialization.
typedef struct {
  uint32_t d[8], a[8], usp, pc;
  uint16_t sr;
  unsigned started, stopped;
  uint64_t ready, fraction;
  sh2_stop (*step)(sat_machine *, unsigned *);
} sat_audio;

struct sat_machine {
  int va2_low_mirror, defer_slot_irq;
  int fast; // run quiet stretches in the inner loop (ADR 0391); 0 is the reference scheduler
  // Cycles an SH-2 may run ahead of the other processors while it touches only memory. The order is
  // one the machine could have had; 0 interleaves every instruction, as the reference does.
  uint32_t lead;
  uint64_t close;  // until this moment, SAT_NEAR at most
  int field_yield; // sat_run returns early, at the edge that starts a new field
  int wake;        // inner loop only: a write reached what a waiting CPU watches
  // Finds a CPU that waits in a loop: from `at` back to the same PC with the same
  // state, after reads only. `seen` holds every word it read or fetched. The loop
  // may count its turns: register `counter` then moves by `step` each turn.
  struct {
    sh2_state at;
    const uint8_t *seen[24];
    unsigned count, age, cool;
    unsigned busy, skip; // turns found to change something in a row; jumps back not looked at now
    int valid, parked;
    uint64_t wait, period, cost;
    unsigned counter;
    uint32_t step;
  } idle[2];
  sat_audio audio;
  struct sat_cd *cd;
  struct sat_video *video;
  struct sat_synth *synth; // optional listener that turns the sound registers into sound
  sat_chip chip[2];
  sat_dsp dsp;
  uint32_t ims, scu_requests;
  uint32_t rsel, abus_config[3], abus_ack;
  struct {
    uint32_t src, dst, bytes, add;
    int indirect;
    unsigned factor, update;
  } channel[3];
  // Optional resident image with guarded overlays. Zero disables routing.
  uint32_t resident, code_size, firmware_image;
  uint64_t ignored; // accesses to nothing, and the first one
  uint32_t ignored_address, ignored_pc;
  const char *unit;              // the part of the machine the last scheduler step ran
  const unsigned *stage_entries; // image count, then next PC indexed by current image
  const sat_dynamic *dynamic;    // optional position-independent images
  unsigned dynamic_count;
  uint8_t low[SAT_SIZE], high[SAT_SIZE];
  const uint8_t *rom; // Optional borrowed SAT_ROM_SIZE image, installed before execution.
  uint8_t backup[SAT_BACKUP_SIZE];
  void (*serial_tx)(void *, unsigned, uint8_t);
  uint8_t sound_ram[524288], sound_control[0x30], sound_dsp[0x780], sound_slots[32][32];
  uint32_t sound_keys;
  // Playback position of each keyed slot: 1/16384 samples up to `since`.
  struct {
    uint64_t since, phase;
  } sound_play[32];
  // The sample (44.1 kHz) at which each SCSP timer next reaches 0xff, and the
  // first tick at which one of them does.
  uint64_t sound_timer[3], sound_due, sound_sample;
  uint8_t cartridge[1024];
  uint8_t *expansion; // SAT_EXPANSION_SIZE bytes of the Extended RAM Cartridge, or NULL without one
  // Indirect SCU DMA tables have no hardware entry limit; this bounds the model.
  struct sat_transfer {
    uint32_t src, dst, remaining, stride, read_step;
    unsigned level, index, count, armed, stopped;
    struct sat_span {
      uint32_t src, dst, length;
    } spans[SAT_DMA_SPANS];
    uint64_t due, acknowledgements, irq_due;
    int finishing, pending, masked, from_cd;
  } dma, waiting[3];
  unsigned completed_dma;
  uint64_t completed_at[3];
  // Independent synthetic banks. Zero occupancy disables DMA contention.
  uint64_t busy_until[2];
  uint32_t dma_occupancy;
  int sound_held, sound_pending;
  int unknown_control_delay, unknown_wake_delay;
  // Scripted external ticks. Never include nominal CPU exception entry.
  uint32_t command_ticks, release_ticks, capture_ticks, scu_ticks, wake_ticks;
  uint32_t intback_ticks; // what INTBACK takes beyond another command
  uint64_t now, command_due, completed;
  unsigned command;
  struct {
    uint8_t in[7], asked[2], out[32], settings[4], time[7], sf, status, connected[2];
    uint8_t waiting; // a command written while INTBACK was at work, with bit 7 set
    uint16_t buttons[2];
    uint8_t peripheral[2][6][7], tap[2], packet[86], position, length, region, time_set;
    unsigned hz;
    uint8_t ddr[2], pdr[2], iosel, exle;
    uint64_t epoch, fraction;
    int pending, reset_disabled, reset_pressed;
  } smpc;
  sat_trace trace;
  void (*boundary)(void *, const sat_boundary *);
  void *observer;
};

// ID 02 digital or 16 analog. A null device disconnects one tap slot.
int sat_device(sat_machine *, unsigned port, unsigned slot, int tap, const uint8_t *device,
               unsigned length);
void sat_pad_interrupt(sat_machine *);
void sat_dma_illegal(sat_machine *);
sh2_stop sat_sound_request(sat_machine *);
void sat_system_reset(sat_machine *);
void sat_pad(sat_machine *, unsigned port, int connected, uint16_t pressed);
void sat_backup_format(sat_machine *);
sh2_stop sat_smpc(sat_machine *, unsigned, int, uint32_t *);
void sat_reset_button(sat_machine *, int pressed);
void sat_smpc_complete(sat_machine *);
sh2_stop sat_timer_pulse(sat_chip *);
// Asynchronous wire frame, start bit in bit 0, LSB first.
// One external synchronous clock pulse, least significant bit first.
sh2_stop sat_serial_clock(sat_chip *, unsigned input);
sh2_stop sat_receive_frame(sat_chip *, unsigned frame, unsigned bits);
sh2_stop sat_receive(sat_chip *, uint8_t byte, int framing_error);
sh2_stop sat_request_dma(sat_chip *, unsigned channel);
sh2_stop sat_init(sat_machine *, const sat_vector vectors[2], unsigned hz);
sh2_stop sat_plan(sat_chip *, sat_access, uint32_t address, unsigned width, uint32_t occupancy);
sh2_stop sat_fill(sat_chip *);
void sat_purge(sat_chip *);
void sat_slave(sat_machine *, int start);
sh2_stop sat_bus(void *, uint32_t, unsigned, int, uint32_t *);
sh2_stop sat_scu(sat_machine *, unsigned, unsigned, int, uint32_t *);
sh2_stop sat_dma_start(sat_machine *, uint32_t src, uint32_t dst, uint32_t length);
void sat_dma_reset(sat_machine *);
// One budget unit is one issued instruction, exception entry or device edge.
sh2_stop sat_run(sat_machine *, uint64_t budget);
// Dots the picture is wider on each side, for the comparisons a map names (ADR 0401). 0 is the
// console. The host changes it between two calls of sat_run only.
extern int32_t sh2_side;
#endif
