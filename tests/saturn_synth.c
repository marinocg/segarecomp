// The SCSP voices against values worked out by hand from the register rules (ADR 0384).
#include "synth.h"
#include <assert.h>
#include <string.h>

static sat_machine m;
static sat_synth s;

static void reg(unsigned slot, unsigned word, unsigned value) {
  m.sound_slots[slot][2 * word] = (uint8_t)(value >> 8);
  m.sound_slots[slot][2 * word + 1] = (uint8_t)value;
}

static void ram16(unsigned index, int value) {
  m.sound_ram[2 * index] = (uint8_t)((unsigned)value >> 8);
  m.sound_ram[2 * index + 1] = (uint8_t)value;
}

// Voice 0 at one sample a sample, instant attack, no decay, full send to both sides.
static void fresh(unsigned loop, unsigned start, unsigned end) {
  memset(&m, 0, sizeof m);
  sat_synth_init(&s);
  m.sound_control[1] = 15;
  reg(0, 0, 0x800 | loop << 5);
  reg(0, 2, start);
  reg(0, 3, end);
  reg(0, 4, 31);
  reg(0, 5, 0x3c00 | 31);
  reg(0, 11, 7u << 13);
}

static int next(unsigned side) {
  s.count = 0;
  sat_synth_run(&s, &m, s.sample + 1);
  assert(s.count == 1);
  return s.out[0][side];
}

// Full volume keeps 127/128 of a sample.
static int full(int x) { return x * 127 >> 7; }

enum { BACK = 100 };
static void order(unsigned loop, const int *expected, unsigned count) {
  fresh(loop, 2, 6);
  for (unsigned i = 0; i < 16; ++i)
    ram16(i, 1000 * (int)(i + 1));
  // Key rate scaling lifts attack rate 31 past the end of the table: instant.
  reg(0, 5, 1u << 10 | 31);
  sat_synth_keys(&s, 1);
  for (unsigned i = 0; i < count; ++i) {
    int got = next(0);
    // BACK + n: running backwards the voice is 1/64 past sample n, on its way from n + 1.
    int at = expected[i], x = at < 0 ? 0 : 1000 * (at % BACK + 1);
    if (at >= BACK)
      x = (x + 63 * (x + 1000)) >> 6;
    assert(got == full(x));
  }
}

int main(void) {
  // Every loop mode, by sample number: loop start 2, loop end 6.
  static const int once[] = {0, 1, 2, 3, 4, 5, -1, -1, -1};
  static const int forwards[] = {0, 1, 2, 3, 4, 5, 2, 3, 4, 5, 2};
  static const int backwards[] = {0, 1, 105, 104, 103, 102, 105, 104, 103, 102, 105};
  static const int both[] = {0, 1, 2, 3, 4, 5, 105, 104, 103, 102, 2, 3, 4, 5, 105};
  order(0, once, sizeof once / sizeof *once);
  order(1, forwards, sizeof forwards / sizeof *forwards);
  order(2, backwards, sizeof backwards / sizeof *backwards);
  order(3, both, sizeof both / sizeof *both);

  // Pitch: an octave up skips every other sample, an octave down puts one halfway between.
  fresh(0, 0, 60);
  for (unsigned i = 0; i < 64; ++i)
    ram16(i, 100 * (int)i);
  reg(0, 5, 1u << 10);
  reg(0, 8, 1u << 11);
  sat_synth_keys(&s, 1);
  for (int i = 0; i < 20; ++i)
    assert(next(0) == full(200 * i));
  fresh(0, 0, 60);
  for (unsigned i = 0; i < 64; ++i)
    ram16(i, 100 * (int)i);
  reg(0, 5, 2u << 10);
  reg(0, 8, 15u << 11);
  sat_synth_keys(&s, 1);
  for (int i = 0; i < 40; ++i)
    assert(next(0) == full(50 * i));

  // Eight-bit samples, 6 dB steps of total level, 3 dB steps of panning, master volume.
  fresh(1, 0, 4);
  reg(0, 5, 1u << 10);
  memset(m.sound_ram, 0x40, 16);
  reg(0, 0, 0x830);
  sat_synth_keys(&s, 1);
  assert(next(0) == full(0x4000) && next(1) == full(0x4000));
  reg(0, 6, 16); // 16 steps of 0.375 dB halve the sample
  assert(next(0) == full(0x4000) >> 1);
  reg(0, 6, 0);
  reg(0, 11, 7u << 13 | 2u << 8); // panning 2: one side halved
  int near = next(1), far = next(0);
  assert(near == full(0x4000) && far == full(0x4000) >> 1);
  reg(0, 11, 7u << 13 | 0x12u << 8); // the other side
  near = next(0), far = next(1);
  assert(near == full(0x4000) && far == full(0x4000) >> 1);
  reg(0, 11, 7u << 13 | 15u << 8); // hard over
  assert(next(0) == 0 && next(1) == full(0x4000));
  reg(0, 11, 6u << 13); // one send level down halves
  assert(next(0) == full(0x4000) >> 1);
  reg(0, 11, 7u << 13);
  m.sound_control[1] = 13;
  assert(next(0) == full(0x4000) >> 1);
  m.sound_control[1] = 0;
  assert(next(0) == 0);

  // The envelope bypass keeps a released voice at full volume.
  fresh(1, 0, 4);
  memset(m.sound_ram, 0x40, 16);
  reg(0, 0, 0x830);
  reg(0, 5, 0x8000 | 1u << 10 | 31);
  sat_synth_keys(&s, 1);
  assert(next(0) == full(0x4000));
  sat_synth_keys(&s, 0);
  for (unsigned i = 0; i < 2000; ++i)
    assert(next(0) == full(0x4000));

  // A short wave repeats within the lowest of the loop end's bits 7 to 10.
  fresh(1, 0, 256 + 128);
  for (unsigned i = 0; i < 512; ++i)
    ram16(i, 10 * (int)i);
  reg(0, 5, 1u << 10);
  reg(0, 8, 0x8000);
  sat_synth_keys(&s, 1);
  for (int i = 0; i < 384; ++i)
    assert(next(0) == full(10 * (i & 127)));

  // Half a megabyte is fitted; a sample that runs past it goes quiet.
  fresh(1, 0, 60);
  memset(m.sound_ram, 0x40, sizeof m.sound_ram);
  reg(0, 0, 0x837);
  reg(0, 1, 0xfffe);
  reg(0, 5, 1u << 10);
  sat_synth_keys(&s, 1);
  assert(next(0) == full(0x4000) && next(0) == full(0x4000) && next(0) == 0);

  // Release at rate 24 adds one step in two samples: 1024 steps of silence take 2048 samples,
  // and two rates less take twice as long. A voice is inaudible long before it is off.
  for (unsigned slower = 0; slower < 2; ++slower) {
    fresh(1, 0, 4);
    memset(m.sound_ram, 0x40, 16);
    reg(0, 5, 1u << 10);
    reg(0, 0, 0x830);
    sat_synth_keys(&s, 1);
    assert(next(0));
    reg(0, 5, 15u << 10 | (24 - 2 * slower));
    sat_synth_keys(&s, 0);
    unsigned samples = 0;
    int last = next(0);
    while (s.voice[0].level < 0x3ff) {
      int now = next(0);
      assert(now <= last);
      last = now;
      ++samples;
    }
    assert(samples >= (2040u << slower) && samples <= (2050u << slower) && !next(0));
  }

  // An attack rises, a decay stops at its level, and a silent chip is silent.
  fresh(1, 0, 4);
  memset(m.sound_ram, 0x40, 16);
  reg(0, 0, 0x830);
  reg(0, 4, 28u << 6 | 20); // decay 1 fast, decay 2 never
  reg(0, 5, 0x3c00 | 4u << 5);
  sat_synth_keys(&s, 1);
  int before = 0, peak = 0;
  do { // the key is taken at the next sample
    int now = next(0);
    assert(now >= before);
    before = now;
    peak = now > peak ? now : peak;
  } while (s.voice[0].stage == 0);
  assert(peak == full(0x4000));
  for (unsigned i = 0; i < 4000; ++i)
    next(0);
  assert(s.voice[0].level >> 5 == 4 && s.voice[0].stage == 2);
  fresh(1, 0, 4);
  memset(m.sound_ram, 0x7f, 16);
  for (unsigned i = 0; i < 100; ++i)
    assert(!next(0) && !next(1));

  // The effect processor. Voice 0 is sent to input 3 only; the program passes
  // it on once at full and once at half size through its delay memory, four samples late.
  fresh(1, 0, 4);
  memset(m.sound_ram, 0x40, 16);
  reg(0, 0, 0x830);
  reg(0, 5, 1u << 10);
  reg(0, 10, 3u << 3 | 7);
  reg(0, 11, 0);
  reg(1, 11, 7u << 5);        // effect output 1, both sides
  reg(2, 11, 7u << 5 | 0x0f); // effect output 2, right only
  m.sound_control[3] = 0x20;  // the delay memory is out of the voice's way
  const uint16_t program[][4] = {
      // SUM = INPUT(MIXS 3) * COEF 0
      {0, 0x8000 | 1u << 13 | 0x23u << 6, 0x0002, 0},
      // EFREG 1 = SUM; write it to delay address MADRS 0; read back MADRS 1
      {0, 0, 0x4000 | 0x1000 | 0x0100 | 2, 0},
      {0, 0, 2, 0},
      {0, 0, 0x2000 | 2, 1u << 2},
      {0, 0, 2, 0},
      {0, 32 | 4, 2, 0},
      // SUM = MEMS 4 * COEF 1, then EFREG 2 = SUM
      {0, 0x8000 | 1u << 13 | 4u << 6, 0x0002, 1u << 9},
      {0, 0, 0x1000 | 0x0200 | 2, 0},
  };
  for (unsigned i = 0; i < 8; ++i)
    for (unsigned w = 0; w < 4; ++w) {
      m.sound_dsp[0x100 + 8 * i + 2 * w] = (uint8_t)(program[i][w] >> 8);
      m.sound_dsp[0x101 + 8 * i + 2 * w] = (uint8_t)program[i][w];
    }
  m.sound_dsp[0] = 0x7f, m.sound_dsp[1] = 0xf8; // COEF 0 just below one
  m.sound_dsp[2] = 0x40;                        // COEF 1 one half
  m.sound_dsp[0x83] = 4;                        // MADRS 1: four samples back
  sat_synth_keys(&s, 1);
  int left[12], right[12];
  for (unsigned i = 0; i < 12; ++i) {
    s.count = 0;
    sat_synth_run(&s, &m, s.sample + 1);
    left[i] = s.out[0][0], right[i] = s.out[0][1] - s.out[0][0];
  }
  const int sent = full(0x4000);
  assert(!left[0] && left[1] > sent - 16 && left[1] <= sent && left[11] == left[1]);
  for (unsigned i = 0; i < 12; ++i)
    assert(i < 5 ? !right[i] : right[i] > sent / 2 - 32 && right[i] <= sent / 2);
  for (unsigned i = 16; i < sizeof m.sound_ram; ++i)
    assert(!m.sound_ram[i]); // the console's memory is not touched

  // CD audio enters at voices 16 (left) and 17 (right) with their effect levels, half a frame after it starts.
  fresh(1, 0, 4);
  uint8_t frame[2352];
  for (unsigned i = 0; i < 588; ++i) {
    frame[4 * i] = (uint8_t)i, frame[4 * i + 1] = (uint8_t)(i >> 8);
    frame[4 * i + 2] = (uint8_t)(0u - i), frame[4 * i + 3] = (uint8_t)((0u - i) >> 8);
  }
  reg(16, 11, 7u << 5 | 0x1f); // hard to one side each
  reg(17, 11, 7u << 5 | 0x0f);
  sat_synth_cd(&s, frame);
  s.count = 0;
  sat_synth_run(&s, &m, s.sample + 294 + 200);
  sat_synth_cd(&s, frame); // the next one arrives in time and follows without a gap
  sat_synth_run(&s, &m, s.sample + 388 + 588 + 5);
  for (unsigned i = 0; i < 294 + 2 * 588 + 5; ++i) {
    const int at = i < 294 || i >= 294 + 2 * 588 ? 0 : (int)(i - 294) % 588;
    assert(s.out[i][0] == at && s.out[i][1] == -at);
  }

  // What is not read is counted, never written past the buffer.
  sat_synth_init(&s);
  sat_synth_run(&s, &m, SAT_SYNTH_FRAMES + 10);
  assert(s.count == SAT_SYNTH_FRAMES && s.lost == 10 && s.sample == SAT_SYNTH_FRAMES + 10);
  return 0;
}
