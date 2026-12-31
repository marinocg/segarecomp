/* ADR 0420: online play without a console: two copies of a small machine on a bad line (delay, jitter, loss, repeats, wrong order), the handshake and its refusals, hostile datagrams, and the UDP endpoint over loopback. */
#include "sv_net.h"
#include "sv_players.h"
#include "sv_rollback.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

/* ---- the machine: a state that depends on every controller of every frame ---- */
typedef struct Toy { uint64_t frame, mix; uint16_t pad[2]; uint8_t ballast[3000]; uint64_t shown, again; int broken_from; int refuse_unpack; } Toy;
#define TOY_BYTES (8U + 8U + 4U + 3000U + 1U)
static uint64_t stir(uint64_t x) { x ^= x >> 31; x *= UINT64_C(0x9E3779B97F4A7C15); x ^= x >> 29; return x; }
static uint64_t toy_frame(void *c) { return ((Toy *)c)->frame; }
static int toy_run(void *c, const uint16_t pad[2], unsigned flags) {
  Toy *t = (Toy *)c;
  ++t->frame;
  t->mix = stir(t->mix + t->frame * 7U + ((uint64_t)pad[0] << 20) + ((uint64_t)pad[1] << 40));
  if (t->broken_from != 0 && t->frame >= (uint64_t)t->broken_from) t->mix ^= 1U;
  t->pad[0] = pad[0]; t->pad[1] = pad[1];
  t->ballast[t->mix % sizeof t->ballast] = (uint8_t)(t->mix >> 32);
  if ((flags & SV_NETPLAY_RUN_AGAIN) != 0U) ++t->again; else ++t->shown;
  return 0;
}
static int toy_save(void *c, uint8_t **data, uint32_t *size) {
  const Toy *t = (const Toy *)c;
  uint8_t *p = (uint8_t *)malloc(TOY_BYTES);
  if (p == NULL) return -1;
  memcpy(p, &t->frame, 8U); memcpy(p + 8, &t->mix, 8U); memcpy(p + 16, t->pad, 4U); memcpy(p + 20, t->ballast, 3000U); p[3020] = 0U;
  *data = p; *size = TOY_BYTES;
  return 0;
}
static int toy_load(void *c, const uint8_t *p, uint32_t size) {
  Toy *t = (Toy *)c;
  if (size != TOY_BYTES) return -1;
  memcpy(&t->frame, p, 8U); memcpy(&t->mix, p + 8, 8U); memcpy(t->pad, p + 16, 4U); memcpy(t->ballast, p + 20, 3000U);
  return 0;
}
static void toy_release(void *c, uint8_t *d) { (void)c; free(d); }
static int toy_pack(void *c, uint8_t *d, uint32_t size) { (void)c; d[size - 1U] = 0x5AU; return 0; }
static int toy_unpack(void *c, const uint8_t *d, uint32_t size) { return ((Toy *)c)->refuse_unpack || size != TOY_BYTES || d[size - 1U] != 0x5AU ? -1 : toy_load(c, d, size); }
static void toy_digest(void *c, const uint8_t *d, size_t n, uint8_t out[32]) {   /* not SHA-256: enough for a test */
  uint64_t h[4] = {1U, 2U, 3U, 4U};
  size_t i;
  (void)c;
  for (i = 0U; i < n; ++i) { h[i & 3U] = stir(h[i & 3U] + d[i] + 1U); h[(i + 1U) & 3U] ^= h[i & 3U]; }
  memcpy(out, h, 32U);
}
static SvNetplayMachine toy_machine(Toy *t) {
  SvNetplayMachine m;
  m.ctx = t; m.frame = toy_frame; m.run = toy_run; m.save = toy_save; m.load = toy_load; m.release = toy_release; m.pack = toy_pack; m.unpack = toy_unpack; m.digest = toy_digest;
  return m;
}

/* ---- the line ---- */
typedef struct Datagram { int used, from; uint64_t due; size_t size; uint8_t data[SV_NETPLAY_PACKET_MAX]; } Datagram;
typedef struct Line { Datagram d[4096]; uint64_t clock, seed; unsigned delay, jitter, loss, twice; int cut; } Line;
typedef struct End { Line *line; int id, peer, sender; } End;   /* id 0 host, 1 joiner, 2 a stranger */
static uint64_t rnd(Line *l) { l->seed += UINT64_C(0x9E3779B97F4A7C15); return stir(l->seed) >> 8; }
static void put(Line *l, int from, int to, const uint8_t *data, size_t size, uint64_t due) {
  size_t i;
  for (i = 0U; i < sizeof l->d / sizeof l->d[0]; ++i)
    if (!l->d[i].used) { l->d[i].used = 1 + to; l->d[i].from = from; l->d[i].due = due; l->d[i].size = size; memcpy(l->d[i].data, data, size); return; }
}
static void end_send(void *c, const uint8_t *data, size_t size, int to_sender) {
  End *e = (End *)c;
  Line *l = e->line;
  const int to = to_sender ? e->sender : e->peer;
  if (to < 0 || l->cut || size > SV_NETPLAY_PACKET_MAX) return;
  if (rnd(l) % 100U < l->loss) return;
  put(l, e->id, to, data, size, l->clock + l->delay + (l->jitter != 0U ? rnd(l) % l->jitter : 0U));
  if (rnd(l) % 100U < l->twice) put(l, e->id, to, data, size, l->clock + l->delay + 9U);
}
static size_t end_receive(void *c, uint8_t *data, size_t cap, int *from_peer) {
  End *e = (End *)c;
  size_t i, best = SIZE_MAX;
  for (i = 0U; i < sizeof e->line->d / sizeof e->line->d[0]; ++i) {
    const Datagram *d = &e->line->d[i];
    if (d->used == 1 + e->id && d->due <= e->line->clock && (best == SIZE_MAX || d->due < e->line->d[best].due)) best = i;
  }
  if (best == SIZE_MAX) return 0U;
  {
    Datagram *d = &e->line->d[best];
    const size_t n = d->size < cap ? d->size : cap;
    memcpy(data, d->data, n);
    d->used = 0;
    e->sender = d->from;
    *from_peer = d->from == e->peer;
    return n;
  }
}
static void end_keep(void *c, int keep) { End *e = (End *)c; e->peer = keep ? e->sender : -1; }
static uint64_t end_now(void *c) { return ((End *)c)->line->clock; }
static int end_random(void *c, uint8_t *out, size_t n) { size_t i; for (i = 0U; i < n; ++i) out[i] = (uint8_t)rnd(((End *)c)->line); return 0; }
static SvNetplayLink end_link(End *e) { SvNetplayLink k; k.ctx = e; k.send = end_send; k.receive = end_receive; k.keep_sender = end_keep; k.now_ms = end_now; k.random = end_random; return k; }

typedef struct Side { SvNetplay np; Toy toy; End end; uint64_t due_us; uint16_t pad; unsigned speed; } Side;
static Line g_line;
static Side g_host, g_join, g_third;

static void side_open(Side *s, int id, const char *code, uint8_t identity, unsigned delay) {
  SvNetplayConfig c;
  SvNetplayMachine m = toy_machine(&s->toy);
  SvNetplayLink k;
  memset(&c, 0, sizeof c);
  c.host = id == 0; c.delay = delay; c.pad_mask = 0xFFU; c.identity[0] = identity;
  snprintf(c.code, sizeof c.code, "%s", code);
  s->end.line = &g_line; s->end.id = id; s->end.peer = id == 0 ? -1 : 0; s->end.sender = -1;
  k = end_link(&s->end);
  s->due_us = 0U; s->speed = 16667U;
  CHECK(sv_netplay_open(&s->np, &c, &m, &k) == 0);
}
static void line_new(uint64_t seed, unsigned delay, unsigned jitter, unsigned loss, unsigned twice) {
  memset(&g_line, 0, sizeof g_line);
  g_line.seed = seed; g_line.clock = 1000U; g_line.delay = delay; g_line.jitter = jitter; g_line.loss = loss; g_line.twice = twice;
  memset(&g_host, 0, sizeof g_host); memset(&g_join, 0, sizeof g_join); memset(&g_third, 0, sizeof g_third);
}
/* one millisecond of one computer: what the adapter's loop does */
static void side_tick(Side *s) {
  const uint64_t us = g_line.clock * 1000U;
  sv_netplay_poll(&s->np);
  if (us < s->due_us) return;
  if (s->np.phase == SV_NETPLAY_LISTENING) {   /* alone */
    uint16_t pad[2];
    pad[0] = 3U; pad[1] = 0U;
    (void)toy_run(&s->toy, pad, 0U);
    s->due_us = us + s->speed;
  } else if (s->np.phase == SV_NETPLAY_RUNNING) {
    if (rnd(&g_line) % 9U == 0U) s->pad = (uint16_t)(rnd(&g_line) & 0xFFFFU);   /* the buttons change several times a second */
    if (sv_netplay_step(&s->np, s->pad) == SV_NETPLAY_STEP_NEW) s->due_us = (s->due_us + 100000U < us ? us : s->due_us) + s->speed + (uint64_t)s->speed * sv_netplay_hold_back(&s->np) / 1000000U;
  }
}
static void run_ms(unsigned ms) { while (ms-- > 0U) { ++g_line.clock; side_tick(&g_host); if (g_join.np.link.send != NULL) side_tick(&g_join); if (g_third.np.link.send != NULL) side_tick(&g_third); } }

static void close_all(void) { sv_netplay_close(&g_host.np); if (g_join.np.link.send != NULL) sv_netplay_close(&g_join.np); if (g_third.np.link.send != NULL) sv_netplay_close(&g_third.np); }

/* Lets both arrive at the same final frame: no more guesses, equal machines. */
static void settle_and_compare(void) {
  const uint64_t goal = (g_host.np.current > g_join.np.current ? g_host.np.current : g_join.np.current) + 1U;
  unsigned guard;
  for (guard = 0U; guard < 20000U; ++guard) {
    Side *sides[2] = {&g_host, &g_join};
    int i;
    ++g_line.clock;
    for (i = 0; i < 2; ++i) {
      sv_netplay_poll(&sides[i]->np);
      if (sides[i]->np.phase != SV_NETPLAY_RUNNING) return;
      if (sides[i]->np.current < goal) (void)sv_netplay_step(&sides[i]->np, 0U);
    }
    if (g_host.np.current == goal && g_join.np.current == goal && g_host.np.remote_have >= goal && g_join.np.remote_have >= goal) break;
  }
  /* what is still guessed wrong is corrected by the next step: both take exactly one more */
  while (g_host.np.current == goal || g_join.np.current == goal) {
    ++g_line.clock;
    sv_netplay_poll(&g_host.np); sv_netplay_poll(&g_join.np);
    if (g_host.np.current == goal) (void)sv_netplay_step(&g_host.np, 0U);
    if (g_join.np.current == goal) (void)sv_netplay_step(&g_join.np, 0U);
    if (++guard > 40000U) break;
  }
  {   /* frame `goal` was final on both before that step: the saved states are the same byte for byte */
    const SvNetplaySaved *a = &g_host.np.saved[goal % SV_NETPLAY_SAVED], *b = &g_join.np.saved[goal % SV_NETPLAY_SAVED];
    CHECK(a->frame == goal && b->frame == goal);
    CHECK(a->size == b->size && a->data != NULL && b->data != NULL && memcmp(a->data, b->data, a->size) == 0);
  }
}

static void play(uint64_t seed, unsigned delay, unsigned jitter, unsigned loss, unsigned twice, unsigned input_delay, unsigned ms) {
  line_new(seed, delay, jitter, loss, twice);
  side_open(&g_host, 0, "", 1U, input_delay);
  run_ms(700U);   /* the host plays alone first */
  CHECK(g_host.np.phase == SV_NETPLAY_LISTENING && g_host.toy.frame > 30U);
  side_open(&g_join, 1, "", 1U, 0U);
  g_join.toy.mix = 99U;   /* another past: the state replaces it */
  run_ms(4000U + ms);
  CHECK(g_host.np.phase == SV_NETPLAY_RUNNING && g_join.np.phase == SV_NETPLAY_RUNNING);
  CHECK(g_join.np.delay == input_delay);
  CHECK(g_host.np.stats.frames > ms / 17U * 8U / 10U);
  CHECK(g_host.np.stats.checks >= 1U && g_join.np.stats.checks >= 1U);
  if (delay > input_delay * 17U + 20U) CHECK(g_host.np.stats.rollbacks > 10U && g_join.np.stats.rollbacks > 10U);
  CHECK(g_host.np.stats.deepest <= SV_NETPLAY_ROLLBACK_MAX && g_join.np.stats.deepest <= SV_NETPLAY_ROLLBACK_MAX);
  {   /* neither runs away from the other */
    const uint64_t a = g_host.np.current, b = g_join.np.current;
    CHECK((a > b ? a - b : b - a) <= 4U + delay / 17U);
  }
  settle_and_compare();
  fprintf(stderr, "line %3u ms +%2u, %2u%% lost, delay %u: %llu frames, %llu rollbacks (deepest %u, %llu frames again), %llu waits, %llu checks, trip %u ms\n", delay, jitter, loss, input_delay,
          (unsigned long long)g_host.np.stats.frames, (unsigned long long)g_host.np.stats.rollbacks, (unsigned)g_host.np.stats.deepest, (unsigned long long)g_host.np.stats.frames_again,
          (unsigned long long)g_host.np.stats.waits, (unsigned long long)g_host.np.stats.checks, (unsigned)g_host.np.rtt_ms);
  close_all();
}

static void clocks_that_differ(void) {   /* one computer runs 1 % faster: it is held back, the other never has to wait for long */
  line_new(5U, 30U, 5U, 0U, 0U);
  side_open(&g_host, 0, "", 1U, 2U);
  side_open(&g_join, 1, "", 1U, 0U);
  run_ms(1000U);
  g_host.speed = 16500U;
  run_ms(20000U);
  CHECK(g_host.np.phase == SV_NETPLAY_RUNNING);
  CHECK(g_host.np.current <= g_join.np.current + 3U);
  CHECK(g_host.np.stats.waits < 40U);
  close_all();
}

static void refusals(void) {
  line_new(11U, 5U, 0U, 0U, 0U);
  side_open(&g_host, 0, "sesame", 1U, 2U);
  side_open(&g_join, 1, "sesame", 2U, 2U);
  run_ms(200U);
  CHECK(g_join.np.phase == SV_NETPLAY_ENDED && g_join.np.last_end == SV_NETPLAY_END_OTHER_GAME);
  sv_netplay_close(&g_join.np);
  side_open(&g_join, 1, "open", 1U, 2U);
  run_ms(200U);
  CHECK(g_join.np.phase == SV_NETPLAY_ENDED && g_join.np.last_end == SV_NETPLAY_END_CODE);
  sv_netplay_close(&g_join.np);
  run_ms(600U);
  side_open(&g_join, 1, "sesame", 1U, 2U);
  run_ms(600U);
  CHECK(g_join.np.phase == SV_NETPLAY_RUNNING && g_host.np.phase == SV_NETPLAY_RUNNING);
  side_open(&g_third, 2, "sesame", 1U, 2U);
  g_third.end.id = 2;
  run_ms(200U);
  CHECK(g_third.np.phase == SV_NETPLAY_ENDED && g_third.np.last_end == SV_NETPLAY_END_BUSY);
  CHECK(g_host.np.phase == SV_NETPLAY_RUNNING);
  {   /* leaving: the host goes on alone and can be joined again */
    const uint64_t at = g_host.toy.frame;
    sv_netplay_close(&g_join.np);
    run_ms(500U);
    CHECK(g_host.np.phase == SV_NETPLAY_LISTENING && g_host.np.last_end == SV_NETPLAY_END_LEFT && g_host.toy.frame > at + 10U);
    side_open(&g_join, 1, "sesame", 1U, 2U);
    run_ms(2000U);
    CHECK(g_join.np.phase == SV_NETPLAY_RUNNING && g_host.np.stats.sessions == 2U && g_join.toy.frame > at);
    settle_and_compare();
  }
  close_all();
  line_new(12U, 5U, 0U, 0U, 0U);   /* nobody there */
  side_open(&g_host, 0, "", 1U, 2U);
  side_open(&g_join, 1, "", 1U, 2U);
  g_line.cut = 1;
  run_ms(SV_NETPLAY_TIMEOUT_MS + 300U);
  CHECK(g_join.np.phase == SV_NETPLAY_ENDED && g_join.np.last_end == SV_NETPLAY_END_NO_ANSWER);
  close_all();
  line_new(13U, 5U, 0U, 0U, 0U);   /* a state the joiner's machine refuses */
  side_open(&g_host, 0, "", 1U, 2U);
  side_open(&g_join, 1, "", 1U, 2U);
  g_join.toy.refuse_unpack = 1;
  run_ms(500U);
  CHECK(g_join.np.last_end == SV_NETPLAY_END_STATE && g_host.np.phase == SV_NETPLAY_LISTENING);
  close_all();
}

static void a_cut_line(void) {
  line_new(21U, 10U, 0U, 0U, 0U);
  side_open(&g_host, 0, "", 1U, 2U);
  side_open(&g_join, 1, "", 1U, 2U);
  run_ms(1500U);
  g_line.cut = 1;
  run_ms(3000U);   /* a hole of three seconds: both stand still ... */
  CHECK(g_host.np.phase == SV_NETPLAY_RUNNING && g_host.np.current <= g_host.np.remote_have + SV_NETPLAY_ROLLBACK_MAX && sv_netplay_silence_ms(&g_host.np) > 2500U);
  g_line.cut = 0;
  run_ms(1500U);   /* ... and go on */
  CHECK(sv_netplay_silence_ms(&g_host.np) < 100U);
  settle_and_compare();
  sv_netplay_set_paused(&g_join.np, 1);
  {
    unsigned i;
    for (i = 0U; i < 15000U; ++i) { ++g_line.clock; side_tick(&g_host); sv_netplay_poll(&g_join.np); }   /* a pause menu may stay open longer than the timeout */
  }
  CHECK(g_host.np.phase == SV_NETPLAY_RUNNING && g_host.np.peer_paused);
  sv_netplay_set_paused(&g_join.np, 0);
  run_ms(500U);
  CHECK(!g_host.np.peer_paused);
  settle_and_compare();
  g_line.cut = 1;
  run_ms(SV_NETPLAY_TIMEOUT_MS + 500U);
  CHECK(g_host.np.phase == SV_NETPLAY_LISTENING && g_host.np.last_end == SV_NETPLAY_END_LOST);
  CHECK(g_join.np.phase == SV_NETPLAY_ENDED && g_join.np.last_end == SV_NETPLAY_END_LOST);
  close_all();
}

static void a_machine_that_differs(void) {
  line_new(31U, 10U, 0U, 0U, 0U);
  side_open(&g_host, 0, "", 1U, 2U);
  side_open(&g_join, 1, "", 1U, 2U);
  g_join.toy.broken_from = 100;
  run_ms(4000U);
  CHECK(g_host.np.last_end == SV_NETPLAY_END_APART || g_join.np.last_end == SV_NETPLAY_END_APART);
  CHECK(g_join.np.phase == SV_NETPLAY_ENDED && g_host.np.phase == SV_NETPLAY_LISTENING);
  close_all();
}

/* Datagrams nobody should send: random ones, and real ones with bytes changed, to both sides in every phase. Nothing may crash (the sanitizer builds watch), and a session that survives is still in step. */
static void hostile(void) {
  unsigned round;
  for (round = 0U; round < 60U; ++round) {
    unsigned ms;
    line_new(1000U + round, 5U, 3U, 0U, 0U);
    side_open(&g_host, 0, "", 1U, 2U);
    side_open(&g_join, 1, "", 1U, 2U);
    for (ms = 0U; ms < 500U; ++ms) {
      size_t i;
      for (i = 0U; i < sizeof g_line.d / sizeof g_line.d[0]; ++i)
        if (g_line.d[i].used && rnd(&g_line) % 40U == 0U) {
          Datagram copy = g_line.d[i];
          const unsigned changes = 1U + (unsigned)(rnd(&g_line) % 4U);
          unsigned k;
          for (k = 0U; k < changes && copy.size > 16U; ++k) copy.data[(rnd(&g_line) & 1U) ? 16U + rnd(&g_line) % (copy.size - 16U) : 4U + rnd(&g_line) % 3U] = (uint8_t)rnd(&g_line);
          if (rnd(&g_line) % 5U == 0U) copy.size = (size_t)(rnd(&g_line) % (copy.size + 1U));
          if (copy.size > 0U) put(&g_line, round % 2U == 0U ? copy.from : 2, copy.used - 1, copy.data, copy.size, g_line.clock + 1U);
        }
      run_ms(1U);
    }
    if (round % 2U != 0U) {   /* a stranger without the token changes nothing */
      CHECK(g_host.np.phase == SV_NETPLAY_RUNNING && g_join.np.phase == SV_NETPLAY_RUNNING);
      settle_and_compare();
    }
    close_all();
  }
}

static void addresses(void) {
  char name[64];
  uint16_t port = 0U;
  CHECK(sv_net_split_address("example.org", name, sizeof name, &port) == 0 && strcmp(name, "example.org") == 0 && port == SV_NET_DEFAULT_PORT);
  CHECK(sv_net_split_address("10.0.0.7:5000", name, sizeof name, &port) == 0 && strcmp(name, "10.0.0.7") == 0 && port == 5000U);
  CHECK(sv_net_split_address("[fe80::1]:77", name, sizeof name, &port) == 0 && strcmp(name, "fe80::1") == 0 && port == 77U);
  CHECK(sv_net_split_address("2001:db8::5", name, sizeof name, &port) == 0 && strcmp(name, "2001:db8::5") == 0 && port == SV_NET_DEFAULT_PORT);
  CHECK(sv_net_split_address("", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address(":5000", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("a:", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("a:0", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("a:70000", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("a:12x", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("[::1", name, sizeof name, &port) != 0);
  CHECK(sv_net_split_address("[::1]x", name, sizeof name, &port) != 0);
}

/* The same two machines over the real socket code (loopback). A computer that gives no socket at all skips it, loudly. */
static void over_udp(void) {
  char error[200] = "";
  SvNet *a = NULL, *b;
  uint16_t port;
  char address[32];
  SvNetplayConfig c;
  SvNetplayLink k;
  SvNetplayMachine m;
  uint64_t start;
  for (port = 42311U; port < 42331U && a == NULL; ++port) a = sv_net_host(port, error, sizeof error);
  if (a == NULL) { fprintf(stderr, "SKIPPED the loopback part: %s\n", error); return; }
  CHECK(sv_net_host(sv_net_port(a), error, sizeof error) == NULL && error[0] != '\0');   /* the port is taken: said, not shared */
  snprintf(address, sizeof address, "127.0.0.1:%u", (unsigned)sv_net_port(a));
  b = sv_net_join(address, error, sizeof error);
  CHECK(b != NULL);
  if (b == NULL) { sv_net_close(a); return; }
  line_new(41U, 0U, 0U, 0U, 0U);
  memset(&c, 0, sizeof c);
  c.delay = 1U; c.pad_mask = 0xFFU; c.host = 1;
  m = toy_machine(&g_host.toy); sv_net_link(a, &k);
  CHECK(sv_netplay_open(&g_host.np, &c, &m, &k) == 0);
  c.host = 0;
  m = toy_machine(&g_join.toy); sv_net_link(b, &k);
  CHECK(sv_netplay_open(&g_join.np, &c, &m, &k) == 0);
  CHECK(memcmp(g_host.np.token, g_join.np.token, 8U) != 0);
  start = k.now_ms(k.ctx);
  while (k.now_ms(k.ctx) - start < 20000U && g_host.np.stats.frames < 600U) {
    sv_netplay_poll(&g_host.np); sv_netplay_poll(&g_join.np);
    if (g_host.np.phase == SV_NETPLAY_RUNNING) (void)sv_netplay_step(&g_host.np, (uint16_t)rnd(&g_line));
    if (g_join.np.phase == SV_NETPLAY_RUNNING) (void)sv_netplay_step(&g_join.np, (uint16_t)rnd(&g_line));
  }
  CHECK(g_host.np.stats.frames >= 600U && g_host.np.stats.checks > 2U && g_join.np.stats.checks > 2U);
  sv_netplay_close(&g_join.np);
  start = k.now_ms(k.ctx);
  while (k.now_ms(k.ctx) - start < 2000U && g_host.np.phase == SV_NETPLAY_RUNNING) sv_netplay_poll(&g_host.np);
  CHECK(g_host.np.phase == SV_NETPLAY_LISTENING && g_host.np.last_end == SV_NETPLAY_END_LEFT);
  sv_netplay_close(&g_host.np);
  sv_net_close(a);
  sv_net_close(b);
}

/* Whose picture goes where. */
static void pictures(void) {
  static const SvPlayerPicture none = {0, 0}, drawn = {1, 0}, secret = {1, 1};
  SvPlayerPicture p[2];
  SvPlayersPlan r;
#define PLAN(a, b, local, choice, m, s, side) do { p[0] = a; p[1] = b; r = sv_players_plan(p, local, choice); CHECK(r.main == (m) && r.second == (s) && r.beside == (side)); } while (0)
  PLAN(none, none, -1, SV_OTHER_BESIDE, SV_PICTURE_GAME, SV_PICTURE_NONE, 0);   /* nothing drawn: the game as always */
  PLAN(none, drawn, -1, SV_OTHER_AUTO, SV_PICTURE_GAME, 1, 1);
  PLAN(none, drawn, 0, SV_OTHER_AUTO, SV_PICTURE_GAME, 1, 0);
  PLAN(none, drawn, 1, SV_OTHER_AUTO, 1, SV_PICTURE_GAME, 0);
  PLAN(none, drawn, 1, SV_OTHER_BESIDE, 1, SV_PICTURE_GAME, 1);
  PLAN(none, drawn, 1, SV_OTHER_OFF, 1, SV_PICTURE_NONE, 0);
  PLAN(none, drawn, -1, SV_OTHER_SMALL, SV_PICTURE_GAME, 1, 0);
  PLAN(drawn, drawn, 1, SV_OTHER_AUTO, 1, 0, 0);
  PLAN(secret, secret, 0, SV_OTHER_AUTO, 0, SV_PICTURE_NONE, 0);   /* a secret one only at its player's computer ... */
  PLAN(secret, secret, 1, SV_OTHER_BESIDE, 1, SV_PICTURE_NONE, 0);
  PLAN(secret, secret, -1, SV_OTHER_BESIDE, SV_PICTURE_GAME, SV_PICTURE_NONE, 0);   /* ... and never where both look */
  PLAN(secret, drawn, 1, SV_OTHER_AUTO, 1, SV_PICTURE_NONE, 0);
#undef PLAN
}

int main(void) {
  pictures();
  addresses();
  play(1U, 0U, 0U, 0U, 0U, 2U, 6000U);
  play(2U, 40U, 0U, 0U, 0U, 2U, 6000U);
  play(3U, 50U, 25U, 5U, 5U, 1U, 10000U);
  play(4U, 80U, 30U, 20U, 10U, 2U, 10000U);
  play(6U, 15U, 40U, 10U, 30U, 0U, 6000U);
  play(7U, 60U, 10U, 2U, 0U, 8U, 6000U);
  clocks_that_differ();
  refusals();
  a_cut_line();
  a_machine_that_differs();
  hostile();
  over_udp();
  if (failures != 0) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
  puts("sv_rollback_test: ok");
  return 0;
}
