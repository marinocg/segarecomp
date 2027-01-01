#ifndef SEGARECOMP_DREAMCAST_MACHINE_H
#define SEGARECOMP_DREAMCAST_MACHINE_H
// The Dreamcast around generated SH-4 code: bus, interrupts, timers, DMA, controllers, the disc calls of the firmware, and the
// PowerVR2 with a software renderer. Time is approximate: a cycle is an instruction. No firmware image is used.
#include "segarecomp/codegen/c11/runtime/arm7_runtime.h"
#include "segarecomp/codegen/c11/runtime/sh4_runtime.h"
#ifdef __cplusplus
extern "C" {
#endif

#define DC_VRAM_BYTES 0x800000u
#define DC_SOUND_RAM_BYTES ARM7_RAM_BYTES
#define DC_SAMPLE_RATE 44100u
#define DC_AUDIO_FRAMES 4096u
#define DC_CLOCK 200000000u
#define DC_LINES 525u
#define DC_LINE_CYCLES 6355u  // 59.94 fields a second of 525 lines

// Causes in SB_ISTNRM.
enum {
  DC_RENDER_VIDEO = 0, DC_RENDER_ISP = 1, DC_RENDER_TSP = 2, DC_VBLANK_IN = 3, DC_VBLANK_OUT = 4, DC_HBLANK = 5, DC_YUV = 6,
  DC_LIST_OPAQUE = 7, DC_LIST_OPAQUE_MODIFIER = 8, DC_LIST_TRANSLUCENT = 9, DC_LIST_TRANSLUCENT_MODIFIER = 10, DC_PVR_DMA = 11,
  DC_MAPLE_DMA = 12, DC_GD_DMA = 14, DC_SOUND_DMA = 15, DC_CH2_DMA = 19, DC_LIST_PUNCH_THROUGH = 21, DC_CAUSES = 22
};
// Controller buttons, 1 is pressed.
enum { DC_B = 2, DC_A = 4, DC_START = 8, DC_UP = 16, DC_DOWN = 32, DC_LEFT = 64, DC_RIGHT = 128, DC_Y = 512, DC_X = 1024 };

typedef struct {
  // Reads 2048-byte blocks at a frame address (the logical block plus 150). Returns 0 if they are not there.
  int (*read)(void *context, uint32_t frame_address, uint32_t count, uint8_t *out);
  void *context;
  uint32_t toc[2][102];  // the two areas as the firmware's GETTOC2 gives them
} dc_disc;

typedef struct {
  uint32_t fields, renders, polygons, textures;
  uint64_t cycles, dispatches;
  double cpu_seconds, render_seconds;
} dc_counts;

extern sh4_cpu dc_cpu;
extern uint8_t dc_vram[DC_VRAM_BYTES];  // in the order textures see (the 64-bit path)
#define dc_sound_ram arm7_ram
extern int16_t dc_audio[DC_AUDIO_FRAMES][2];  // what was made since the reader last set the count to 0: left, right
extern unsigned dc_audio_count;
extern uint32_t dc_pvr[0x800];          // 0x5f8000 and up
extern dc_counts dc_statistics;
extern uint32_t *dc_profile;            // if set, SH4_RAM_BYTES / 2 counts of entered addresses
typedef struct { uint16_t buttons; uint8_t x, y, left, right, connected; } dc_pad;  // the stick, 128 is the middle, and how far the triggers are pulled
extern dc_pad dc_pads[4];

// Switches the machine on, again if it ran before. `driver`: the bytes arm7_image names, or null if it is empty. 0 if an image is not the one compiled.
int dc_start(const uint8_t *image, size_t size, const uint8_t *header, const uint8_t *driver, const dc_disc *disc);
typedef struct { sh4_stop why; int sound; uint32_t detail, pc, pr; uint32_t trail[16]; } dc_stop;  // sound: it was the ARM's code
dc_stop dc_run_field(void);             // to the start of the next vertical blank
extern void (*dc_between)(void);        // if set, called some times a field, for what the host has to do on time

// The displayed picture as 0xffRRGGBB. Returns 0 while the display is off.
int dc_picture(uint32_t *out, size_t capacity, unsigned *width, unsigned *height);

// Between the parts of the machine.
void dc_raise_later(unsigned cause, uint32_t cycles);
uint64_t dc_now(void);
double dc_seconds(void);
void dc_copy_in(uint32_t to, const void *from, uint32_t bytes);  // to memory or video memory, as a DMA
void dc_read_out(uint32_t from, void *to, uint32_t bytes);
static inline uint32_t dc_vram32(uint32_t a) { return (a & 0x3ffffcu) << 1 | (a >> 20 & 4u) | (a & 3u); }  // the 32-bit path's place in dc_vram
void dc_ta_reset(void);
void dc_ta_init(void);                  // TA_LIST_INIT
void dc_ta_write(const uint8_t *data, uint32_t bytes);
void dc_yuv_write(const uint8_t *data, uint32_t bytes);
void dc_yuv_reset(void);
void dc_render(void);                   // STARTRENDER
void dc_video_start(void);
void dc_video_needed(uint32_t at, uint32_t bytes);   // before this part of dc_vram is read: a picture there may not be drawn yet
void dc_video_touched(uint32_t at, uint32_t bytes);  // before this part of dc_vram is written
void dc_colours_touched(uint32_t entry);             // a palette entry changes
uint32_t dc_maple(uint32_t list);       // returns the words moved
void dc_call(unsigned vector);          // a call of the firmware
void dc_firmware_start(const dc_disc *disc);
int dc_sound_start(const uint8_t *driver);
void dc_sound_run(uint64_t until);      // to this sample of the console's life
uint32_t dc_sound_read(uint32_t offset, unsigned width);  // registers
void dc_sound_write(uint32_t offset, uint32_t value, unsigned width);
void dc_sound_touched(uint32_t offset, uint32_t bytes);  // sound memory was written, not by the ARM
int dc_sound_interrupt(void);           // its line to the SH-4
int dc_sound_stopped(uint32_t *pc);     // was the ARM running?
#ifdef __cplusplus
}
#endif
#endif
