/* ADR 0427: the protocol and the rollback of online play. See sv_rollback.h. */
#include "sv_rollback.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- packets: a header of 16 bytes (magic, protocol, type, a running number in T_INPUT and zero elsewhere, token), then the body. Little-endian. ---- */
enum { HEADER = 16 };
enum { T_HELLO = 1, T_WELCOME, T_REFUSE, T_ACCEPT, T_STATE, T_STATE_ACK, T_READY, T_INPUT, T_BYE };
enum { REFUSE_GAME = 1, REFUSE_PROTOCOL, REFUSE_CODE, REFUSE_BUSY };
enum { INPUT_FIXED = 8 + 8 + 8 + 1 + 1 + 2 + 4 + 4 + 2 + 8 + 8 + 1, FLAG_PAUSED = 1 };
#define RESEND_MS 100U
#define WAIT_RESEND_MS 20U   /* longer than a frame: one that is played sends its own */
#define LOSS_UNKNOWN 255U
#define CHUNK_RESEND_MS 150U
#define CHUNK_WINDOW 64U
#define CHUNKS_PER_POLL 12U
#define RING(f) ((size_t)((f) & (SV_NETPLAY_INPUTS - 1U)))

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v); put16(p + 2, (uint16_t)(v >> 16)); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (uint16_t)(p[1] << 8)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) | (uint32_t)get16(p + 2) << 16; }
static uint64_t get64(const uint8_t *p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }

static uint64_t now(const SvNetplay *np) { return np->link.now_ms(np->link.ctx); }

static uint8_t *packet(uint8_t *out, uint8_t type, const uint8_t token[8]) {
  memcpy(out, "SGNP", 4U);
  out[4] = (uint8_t)SV_NETPLAY_PROTOCOL;
  out[5] = type;
  out[6] = out[7] = 0U;
  memcpy(out + 8, token, 8U);
  return out + HEADER;
}

static void send_packet(SvNetplay *np, const uint8_t *data, size_t size) {
  SvNetplaySecond *s = &np->recent[np->second];
  np->link.send(np->link.ctx, data, size, 0);
  np->last_sent = now(np);
  if (np->phase == SV_NETPLAY_RUNNING) { ++np->stats.sent; np->stats.sent_bytes += size; }
  ++s->sent; s->sent_bytes += (uint32_t)size;
}

/* ---- figures ---- */
static void next_second(SvNetplay *np, uint64_t t) {
  unsigned guard;
  if (np->second_at == 0U || t - np->second_at >= 1000U * SV_NETPLAY_SECONDS) {   /* the first, or a long silence: nothing older says anything */
    memset(np->recent, 0, sizeof np->recent);
    np->second = np->seconds = 0U;
    np->second_at = t;
    return;
  }
  for (guard = 0U; guard < SV_NETPLAY_SECONDS && t - np->second_at >= 1000U; ++guard) {
    np->second = (np->second + 1U) % SV_NETPLAY_SECONDS;
    if (np->seconds < SV_NETPLAY_SECONDS - 1U) ++np->seconds;
    memset(&np->recent[np->second], 0, sizeof np->recent[0]);
    np->second_at += 1000U;
  }
}
/* The finished seconds together, or the one that is being filled while there is no other. */
static uint32_t add_seconds(const SvNetplay *np, SvNetplaySecond *sum) {
  uint32_t i;
  memset(sum, 0, sizeof *sum);
  if (np->seconds == 0U) { *sum = np->recent[np->second]; return 1U; }
  for (i = 1U; i <= np->seconds; ++i) {
    const SvNetplaySecond *s = &np->recent[(np->second + SV_NETPLAY_SECONDS - i) % SV_NETPLAY_SECONDS];
    sum->frames += s->frames; sum->rollbacks += s->rollbacks; sum->frames_again += s->frames_again; sum->ahead_sum += s->ahead_sum; sum->wait_ms += s->wait_ms;
    sum->sent += s->sent; sum->sent_bytes += s->sent_bytes; sum->received += s->received; sum->received_bytes += s->received_bytes; sum->expected += s->expected; sum->arrived += s->arrived;
    if (s->deepest > sum->deepest) sum->deepest = s->deepest;
    if (s->ahead_max > sum->ahead_max) sum->ahead_max = s->ahead_max;
  }
  return np->seconds;
}
static uint32_t loss_of(const SvNetplaySecond *sum) {   /* thousandths; one that came a second late can make more arrive than were due */
  if (sum->expected < 20U) return SV_NETPLAY_UNKNOWN;
  return sum->arrived >= sum->expected ? 0U : (uint32_t)((uint64_t)(sum->expected - sum->arrived) * 1000U / sum->expected);
}
/* The running number of a datagram: what is missing before it, or that it is late or a copy. */
static void count_arrival(SvNetplay *np, uint16_t sequence) {
  SvNetplaySecond *s = &np->recent[np->second];
  const uint16_t step = (uint16_t)(sequence - np->peer_sequence);
  if (!np->have_sequence) { np->have_sequence = 1; np->peer_sequence = sequence; np->arrived = 1U; ++s->expected; ++s->arrived; return; }
  if (step == 0U) return;
  if (step < 0x8000U) {
    np->arrived = step >= 64U ? 1U : (np->arrived << step) | 1U;
    np->peer_sequence = sequence;
    np->stats.missing += step - 1U;
    s->expected += step;
    ++s->arrived;
  } else {
    const uint16_t back = (uint16_t)(np->peer_sequence - sequence);
    if (back < 64U && (np->arrived >> back & 1U) == 0U) {
      np->arrived |= UINT64_C(1) << back;
      if (np->stats.missing != 0U) --np->stats.missing;
      ++np->stats.late;
      ++s->arrived;
    }
  }
}
static void count_wait(SvNetplay *np, int waiting) {
  const uint64_t t = now(np);
  if (np->wait_at != 0U && !np->paused && !np->peer_paused) { np->stats.wait_ms += t - np->wait_at; np->recent[np->second].wait_ms += (uint32_t)(t - np->wait_at); }
  np->wait_at = waiting ? t : 0U;
}

uint64_t sv_netplay_checksum(const uint8_t *data, size_t size) {   /* four lanes of multiply and rotate over 64-bit words, then everything folded into one */
  static const uint64_t a = UINT64_C(0x9E3779B185EBCA87), b = UINT64_C(0xC2B2AE3D27D4EB4F);
  uint64_t lane[4] = {a + b, b, 0U, a}, h = (uint64_t)size * a;
  size_t i = 0U;
  unsigned k;
  for (; size - i >= 32U; i += 32U)
    for (k = 0U; k < 4U; ++k) { const uint64_t x = lane[k] + get64(data + i + 8U * k) * b; lane[k] = (x << 31 | x >> 33) * a; }
  for (k = 0U; k < 4U; ++k) { h = (h ^ lane[k]) * a; h ^= h >> 29; }
  for (; i < size; ++i) { h = (h ^ data[i]) * a; h ^= h >> 32; }
  h = (h ^ h >> 33) * b;
  return h ^ h >> 29;
}

static void refuse(SvNetplay *np, const uint8_t token[8], uint8_t reason) {
  uint8_t out[HEADER + 1];
  packet(out, T_REFUSE, token)[0] = reason;
  np->link.send(np->link.ctx, out, sizeof out, 1);
}

const char *sv_netplay_end_text(SvNetplayEnd end) {
  switch (end) {
    case SV_NETPLAY_END_NONE: return "";
    case SV_NETPLAY_END_LEFT: return "The other player left";
    case SV_NETPLAY_END_LOST: return "The connection to the other player was lost";
    case SV_NETPLAY_END_NO_ANSWER: return "Nobody answered at that address";
    case SV_NETPLAY_END_OTHER_GAME: return "The other player has another game, version or mod";
    case SV_NETPLAY_END_OTHER_PROTOCOL: return "The other player has another version of Segarecomp";
    case SV_NETPLAY_END_CODE: return "The code is not the host's";
    case SV_NETPLAY_END_BUSY: return "Somebody else is already playing there";
    case SV_NETPLAY_END_APART: return "The two games were no longer the same";
    case SV_NETPLAY_END_STATE: return "The state of the game could not be taken over";
    case SV_NETPLAY_END_STOPPED: return "The game stopped";
  }
  return "";
}

/* ---- saved states ---- */
static void drop_saved(SvNetplay *np) {
  unsigned i;
  for (i = 0U; i < SV_NETPLAY_SAVED; ++i) {
    if (np->saved[i].data != NULL) np->machine.release(np->machine.ctx, np->saved[i].data);
    np->saved[i].data = NULL;
  }
}
static int save_now(SvNetplay *np) {
  SvNetplaySaved *s = &np->saved[np->current % SV_NETPLAY_SAVED];
  if (s->data != NULL) np->machine.release(np->machine.ctx, s->data);
  s->data = NULL;
  s->frame = np->current;
  return np->machine.save(np->machine.ctx, &s->data, &s->size);
}
/* The state a frame leaves behind is needed to put the machine back to it, which only happens from a frame whose controllers were guessed: nothing older than the newest known ones. And the
 * frames both sides compare. On a line that is quicker than the delay hardly any state is saved. */
static int save_if_needed(SvNetplay *np) {
  SvNetplaySaved *s = &np->saved[np->current % SV_NETPLAY_SAVED];
  if (np->current >= np->remote_have || np->current % SV_NETPLAY_CHECK_INTERVAL == 0U) return save_now(np);
  s->frame = UINT64_MAX;   /* what stood there is from before this frame was corrected */
  ++np->stats.saves_spared;
  return 0;
}
static const SvNetplaySaved *saved_at(const SvNetplay *np, uint64_t frame) {
  const SvNetplaySaved *s = &np->saved[frame % SV_NETPLAY_SAVED];
  return s->data != NULL && s->frame == frame ? s : NULL;
}

static void drop_state(SvNetplay *np) {
  if (np->state != NULL) {
    if (np->config.host) np->machine.release(np->machine.ctx, np->state);
    else free(np->state);
  }
  np->state = NULL;
  np->state_size = np->chunks = np->chunk_first = 0U;
}

/* ---- phases ---- */
static void enter(SvNetplay *np, SvNetplayPhase phase) {
  np->phase = phase;
  np->phase_since = np->last_heard = now(np);
  np->last_sent = 0U;
}

static int new_token(SvNetplay *np) { return np->link.random(np->link.ctx, np->token, sizeof np->token); }

static void say_goodbye(SvNetplay *np) {
  uint8_t out[HEADER];
  int i;
  (void)packet(out, T_BYE, np->token);
  for (i = 0; i < 3; ++i) send_packet(np, out, sizeof out);   /* nobody acknowledges it; three rarely get lost together */
}

/* The session is over: the host waits for the next player, the joiner is done. */
static void end_session(SvNetplay *np, SvNetplayEnd end, int tell) {
  if (tell && np->phase != SV_NETPLAY_LISTENING && np->phase != SV_NETPLAY_CONNECTING && np->phase != SV_NETPLAY_ENDED) say_goodbye(np);
  drop_saved(np);
  drop_state(np);
  np->last_end = end;
  np->peer_paused = 0;
  if (np->config.host) {
    np->link.keep_sender(np->link.ctx, 0);
    if (new_token(np) != 0) { enter(np, SV_NETPLAY_ENDED); return; }
    enter(np, SV_NETPLAY_LISTENING);
  } else {
    enter(np, SV_NETPLAY_ENDED);
  }
}

static int begin_running(SvNetplay *np) {
  memset(np->local_in, 0, sizeof np->local_in);
  memset(np->remote_in, 0, sizeof np->remote_in);
  memset(np->guessed, 0, sizeof np->guessed);
  memset(np->own_check, 0, sizeof np->own_check);
  memset(np->peer_check, 0, sizeof np->peer_check);
  np->base = np->current = np->peer_current = np->machine.frame(np->machine.ctx);
  np->local_have = np->remote_have = np->peer_have = np->base + np->delay;   /* the first frames, before any button can act, are the same empty ones on both sides */
  np->first_wrong = 0U;
  np->checked = np->base;
  np->heard_inputs = 0;
  np->peer_clock = np->rtt_ms = 0U;
  np->peer_clock_at = 0U;
  np->peer_lead_q4 = np->lead_q10 = 0;
  np->peer_paused = 0;
  np->last_end = SV_NETPLAY_END_NONE;
  np->second_at = np->wait_at = np->depths_total = 0U;
  np->trip_ms = np->jitter_q4 = 0U;
  np->sequence = 0U;
  np->have_sequence = np->have_trip = 0;
  np->peer_loss = LOSS_UNKNOWN;
  next_second(np, now(np));
  drop_saved(np);
  if (save_now(np) != 0) { end_session(np, SV_NETPLAY_END_STATE, 1); return -1; }
  ++np->stats.sessions;
  enter(np, SV_NETPLAY_RUNNING);
  return 0;
}

int sv_netplay_open(SvNetplay *np, const SvNetplayConfig *config, const SvNetplayMachine *machine, const SvNetplayLink *link) {
  memset(np, 0, sizeof *np);
  np->config = *config;
  np->config.code[SV_NETPLAY_CODE_MAX] = '\0';
  np->machine = *machine;
  np->link = *link;
  np->local = config->host ? 0U : 1U;
  np->delay = config->delay > SV_NETPLAY_DELAY_MAX ? SV_NETPLAY_DELAY_MAX : config->delay;
  if (new_token(np) != 0 || np->link.random(np->link.ctx, np->nonce, sizeof np->nonce) != 0) { np->phase = SV_NETPLAY_ENDED; return -1; }
  enter(np, config->host ? SV_NETPLAY_LISTENING : SV_NETPLAY_CONNECTING);
  return 0;
}

void sv_netplay_close(SvNetplay *np) {
  if (np->link.send == NULL) return;
  if (np->phase == SV_NETPLAY_SENDING || np->phase == SV_NETPLAY_RECEIVING || np->phase == SV_NETPLAY_RUNNING) say_goodbye(np);
  drop_saved(np);
  drop_state(np);
  np->phase = SV_NETPLAY_ENDED;
}

/* The code never travels: only a digest that is good for this one conversation. */
static void prove(const SvNetplay *np, const uint8_t nonce[8], const uint8_t token[8], uint8_t out[32]) {
  uint8_t text[24 + 8 + 8 + SV_NETPLAY_CODE_MAX];
  const size_t n = strlen(np->config.code);
  memcpy(text, "segarecomp netplay code ", 24U);
  memcpy(text + 24, nonce, 8U);
  memcpy(text + 32, token, 8U);
  memcpy(text + 40, np->config.code, n);
  np->machine.digest(np->machine.ctx, text, 40U + n, out);
}

/* ---- sending ---- */
static void send_hello(SvNetplay *np) {
  uint8_t out[HEADER + 32];
  memcpy(packet(out, T_HELLO, np->nonce), np->config.identity, 32U);
  send_packet(np, out, sizeof out);
}
static void send_accept(SvNetplay *np) {
  uint8_t out[HEADER + 8 + 32 + 32], *b = packet(out, T_ACCEPT, np->token);
  memcpy(b, np->nonce, 8U);
  prove(np, np->nonce, np->token, b + 8);
  memcpy(b + 40, np->config.identity, 32U);
  send_packet(np, out, sizeof out);
}
static void send_ready(SvNetplay *np) {
  uint8_t out[HEADER + 8];
  put64(packet(out, T_READY, np->token), np->base);
  send_packet(np, out, sizeof out);
}
static void send_state_ack(SvNetplay *np) {
  uint8_t out[HEADER + 12], *b = packet(out, T_STATE_ACK, np->token);
  uint64_t mask = 0U;
  uint32_t i;
  for (i = 0U; i < 64U && np->chunk_first + i < np->chunks; ++i)
    if (np->chunk_have[np->chunk_first + i]) mask |= UINT64_C(1) << i;
  put32(b, np->chunk_first);
  put64(b + 4, mask);
  send_packet(np, out, sizeof out);
}
static void send_chunks(SvNetplay *np) {
  const uint32_t t = (uint32_t)now(np) | 1U;   /* 0 = never sent */
  uint32_t i, sent = 0U;
  for (i = np->chunk_first; i < np->chunks && i < np->chunk_first + CHUNK_WINDOW && sent < CHUNKS_PER_POLL; ++i) {
    uint8_t out[SV_NETPLAY_PACKET_MAX], *b;
    uint32_t n;
    if (np->chunk_have[i] || (np->chunk_sent[i] != 0U && t - np->chunk_sent[i] < CHUNK_RESEND_MS)) continue;
    b = packet(out, T_STATE, np->token);
    n = np->state_size - i * SV_NETPLAY_CHUNK;
    if (n > SV_NETPLAY_CHUNK) n = SV_NETPLAY_CHUNK;
    put32(b, i);
    put32(b + 4, np->state_size);
    put16(b + 8, (uint16_t)np->delay);
    memcpy(b + 10, np->state + (size_t)i * SV_NETPLAY_CHUNK, n);
    send_packet(np, out, HEADER + 10U + n);
    np->chunk_sent[i] = t;
    ++sent;
  }
}

/* How far this computer is ahead of the other, in sixteenths of a frame: what it runs now against what the other must be running now. */
static int32_t lead_now(const SvNetplay *np) {
  const uint64_t age = now(np) - np->last_heard;
  int64_t d = ((int64_t)np->current - (int64_t)np->peer_current) * 16;
  if (np->peer_paused) return 0;
  d -= (int64_t)((age < 1000U ? age : 1000U) + np->rtt_ms / 2U) * 16 * 60 / 1000;
  return d > 160 ? 160 : d < -160 ? -160 : (int32_t)d;
}

static void send_inputs(SvNetplay *np) {
  uint8_t out[HEADER + INPUT_FIXED + 2U * SV_NETPLAY_UNACKED_MAX], *b = packet(out, T_INPUT, np->token);
  const uint64_t t = now(np), first = np->peer_have + 1U;
  uint64_t held = np->peer_clock_at != 0U ? t - np->peer_clock_at : 0U;
  uint32_t count = np->local_have >= first ? (uint32_t)(np->local_have - first + 1U) : 0U, i;
  const SvNetplayCheck *check = &np->own_check[(np->checked / SV_NETPLAY_CHECK_INTERVAL) % SV_NETPLAY_CHECKS];
  if (count > SV_NETPLAY_UNACKED_MAX) count = SV_NETPLAY_UNACKED_MAX;
  if (held > 65535U) held = 65535U;
  put64(b, np->remote_have);
  put64(b + 8, np->current);
  put64(b + 16, first);
  b[24] = (uint8_t)count;
  b[25] = (uint8_t)(np->paused ? FLAG_PAUSED : 0);
  put16(b + 26, (uint16_t)(int16_t)lead_now(np));
  put32(b + 28, (uint32_t)t);
  put32(b + 32, np->peer_clock);
  put16(b + 36, (uint16_t)held);
  put64(b + 38, check->frame);
  memcpy(b + 46, check->hash, 8U);
  {
    SvNetplaySecond sum;
    uint32_t loss;
    (void)add_seconds(np, &sum);
    loss = loss_of(&sum);
    b[54] = (uint8_t)(loss == SV_NETPLAY_UNKNOWN ? LOSS_UNKNOWN : (loss + 9U) / 10U);
  }
  ++np->sequence;
  put16(out + 6, np->sequence);
  for (i = 0U; i < count; ++i) put16(b + INPUT_FIXED + 2U * i, np->local_in[RING(first + i)]);
  send_packet(np, out, HEADER + INPUT_FIXED + 2U * (size_t)count);
}

/* ---- receiving ---- */
static void host_receives(SvNetplay *np, uint8_t type, const uint8_t *token, const uint8_t *b, size_t n, int from_peer) {
  const int listening = np->phase == SV_NETPLAY_LISTENING;
  if (type == T_HELLO && n == 32U) {   /* answered statelessly: a caller that made its address up gets less back than it sent */
    uint8_t out[HEADER + 9], *w;
    if (!listening) { if (!from_peer) refuse(np, token, REFUSE_BUSY); return; }
    if (memcmp(b, np->config.identity, 32U) != 0) { refuse(np, token, REFUSE_GAME); return; }
    w = packet(out, T_WELCOME, token);
    memcpy(w, np->token, 8U);
    w[8] = (uint8_t)(np->config.code[0] != '\0');
    np->link.send(np->link.ctx, out, sizeof out, 1);
    return;
  }
  if (type == T_ACCEPT && n == 72U && listening && memcmp(token, np->token, 8U) == 0) {
    uint8_t expected[32], different = 0U;
    unsigned i;
    if (now(np) < np->accept_after) return;   /* a wrong code costs a moment: codes cannot be tried by the thousand */
    prove(np, b, np->token, expected);
    for (i = 0U; i < 32U; ++i) different = (uint8_t)(different | (expected[i] ^ b[8U + i]));
    if (different != 0U) { np->accept_after = now(np) + 500U; refuse(np, b, REFUSE_CODE); return; }
    if (memcmp(b + 40, np->config.identity, 32U) != 0) { refuse(np, b, REFUSE_GAME); return; }
    np->link.keep_sender(np->link.ctx, 1);
    if (np->machine.save(np->machine.ctx, &np->state, &np->state_size) != 0 || np->state_size == 0U || np->state_size > SV_NETPLAY_STATE_MAX ||
        np->machine.pack(np->machine.ctx, np->state, np->state_size) != 0) {
      enter(np, SV_NETPLAY_SENDING);
      end_session(np, SV_NETPLAY_END_STATE, 1);
      return;
    }
    np->chunks = (np->state_size + SV_NETPLAY_CHUNK - 1U) / SV_NETPLAY_CHUNK;
    np->chunk_first = 0U;
    memset(np->chunk_sent, 0, sizeof np->chunk_sent);
    memset(np->chunk_have, 0, sizeof np->chunk_have);
    np->stats.handover_bytes = np->state_size;
    enter(np, SV_NETPLAY_SENDING);
    return;
  }
  if (!from_peer || memcmp(token, np->token, 8U) != 0 || np->phase != SV_NETPLAY_SENDING) return;
  np->last_heard = now(np);
  if (type == T_STATE_ACK && n == 12U) {
    const uint32_t first = get32(b);
    const uint64_t mask = get64(b + 4);
    uint32_t i;
    if (first > np->chunks || first < np->chunk_first) return;
    np->chunk_first = first;
    for (i = 0U; i < 64U && first + i < np->chunks; ++i)
      if ((mask >> i & 1U) != 0U) np->chunk_have[first + i] = 1U;
  } else if (type == T_READY && n == 8U) {
    if (get64(b) != np->machine.frame(np->machine.ctx)) { end_session(np, SV_NETPLAY_END_STATE, 1); return; }
    drop_state(np);
    np->stats.handover_ms = (uint32_t)(now(np) - np->phase_since);
    (void)begin_running(np);
  }
}

static void receive_chunk(SvNetplay *np, const uint8_t *b, size_t n) {
  const uint32_t index = get32(b), total = get32(b + 4), delay = get16(b + 8), chunks = (total + SV_NETPLAY_CHUNK - 1U) / SV_NETPLAY_CHUNK;
  uint32_t expected;
  if (total == 0U || total > SV_NETPLAY_STATE_MAX || index >= chunks || delay > SV_NETPLAY_DELAY_MAX) return;
  expected = total - index * SV_NETPLAY_CHUNK;
  if (expected > SV_NETPLAY_CHUNK) expected = SV_NETPLAY_CHUNK;
  if (n - 10U != expected) return;
  if (np->phase == SV_NETPLAY_CONNECTING) {
    np->state = (uint8_t *)malloc(total);
    if (np->state == NULL) { end_session(np, SV_NETPLAY_END_STATE, 0); return; }
    np->state_size = total;
    np->chunks = chunks;
    np->chunk_first = 0U;
    np->delay = delay;
    memset(np->chunk_have, 0, sizeof np->chunk_have);
    np->stats.handover_bytes = total;
    enter(np, SV_NETPLAY_RECEIVING);
  }
  if (np->state == NULL || total != np->state_size || delay != np->delay) return;
  memcpy(np->state + (size_t)index * SV_NETPLAY_CHUNK, b + 10, expected);
  np->chunk_have[index] = 1U;
  while (np->chunk_first < np->chunks && np->chunk_have[np->chunk_first]) ++np->chunk_first;
  if (np->chunk_first < np->chunks) return;
  if (np->machine.unpack(np->machine.ctx, np->state, np->state_size) != 0) { end_session(np, SV_NETPLAY_END_STATE, 1); return; }
  drop_state(np);
  np->stats.handover_ms = (uint32_t)(now(np) - np->phase_since);
  if (begin_running(np) == 0) send_ready(np);
}

static void joiner_receives(SvNetplay *np, uint8_t type, const uint8_t *token, const uint8_t *b, size_t n) {
  if (np->phase == SV_NETPLAY_CONNECTING && memcmp(token, np->nonce, 8U) == 0) {
    if (type == T_WELCOME && n == 9U) {
      memcpy(np->token, b, 8U);
      np->needs_code = b[8] != 0U;
      np->last_heard = now(np);
      if (!np->welcomed) { np->welcomed = 1; send_accept(np); }
    } else if (type == T_REFUSE && n >= 1U) {
      end_session(np, b[0] == REFUSE_GAME ? SV_NETPLAY_END_OTHER_GAME : b[0] == REFUSE_CODE ? SV_NETPLAY_END_CODE : b[0] == REFUSE_BUSY ? SV_NETPLAY_END_BUSY : SV_NETPLAY_END_OTHER_PROTOCOL, 0);
    }
    return;
  }
  if (!np->welcomed || memcmp(token, np->token, 8U) != 0) return;
  if (type == T_STATE && n > 10U && n <= 10U + SV_NETPLAY_CHUNK) {
    np->last_heard = now(np);
    if (np->phase == SV_NETPLAY_CONNECTING || np->phase == SV_NETPLAY_RECEIVING) receive_chunk(np, b, n);
  }
}

static void apart(SvNetplay *np) { end_session(np, SV_NETPLAY_END_APART, 1); }

static void receive_inputs(SvNetplay *np, uint16_t sequence, const uint8_t *b, size_t n) {
  const uint64_t ack = get64(b), current = get64(b + 8), first = get64(b + 16);
  const uint32_t count = b[24], clock = get32(b + 28), echo = get32(b + 32), held = get16(b + 36);
  const uint64_t t = now(np), check = get64(b + 38);
  uint32_t i;
  if (n != INPUT_FIXED + 2U * (size_t)count || count > SV_NETPLAY_UNACKED_MAX) return;
  np->last_heard = t;
  np->heard_inputs = 1;
  count_arrival(np, sequence);
  if (ack > np->peer_have && ack <= np->local_have) np->peer_have = ack;
  for (i = 0U; i < count; ++i) {
    const uint64_t frame = first + i;
    const uint16_t pad = (uint16_t)(get16(b + INPUT_FIXED + 2U * i) & np->config.pad_mask);
    if (frame <= np->remote_have) continue;                  /* known already */
    if (frame != np->remote_have + 1U || frame > np->current + SV_NETPLAY_INPUTS / 2U) break;   /* a gap or far away: the next datagram brings it again */
    np->remote_in[RING(frame)] = pad;
    np->remote_have = frame;
    if (frame <= np->current && np->guessed[RING(frame)] != pad && np->first_wrong == 0U) np->first_wrong = frame;
  }
  if ((int32_t)(clock - np->peer_clock) >= 0 || np->peer_clock_at == 0U) {   /* the newest word of the other side; an overtaken datagram says nothing about its clock */
    np->peer_clock = clock;
    np->peer_clock_at = t;
    if (current >= np->peer_current && current < np->current + SV_NETPLAY_INPUTS) np->peer_current = current;
    np->peer_paused = (b[25] & FLAG_PAUSED) != 0;
    np->peer_lead_q4 = (int16_t)get16(b + 26);
    if (np->peer_lead_q4 > 160) np->peer_lead_q4 = 160;
    if (np->peer_lead_q4 < -160) np->peer_lead_q4 = -160;
    np->peer_loss = b[54] > 100U ? LOSS_UNKNOWN : b[54];
    if (echo != 0U) {
      const uint32_t trip = (uint32_t)t - echo;
      if (trip >= held && trip - held < 5000U) {
        const uint32_t ping = trip - held, moved = ping > np->trip_ms ? ping - np->trip_ms : np->trip_ms - ping;
        np->rtt_ms = !np->have_trip ? ping : (np->rtt_ms * 7U + ping) / 8U;
        if (np->have_trip) np->jitter_q4 += moved - (np->jitter_q4 + 8U) / 16U;   /* as in RFC 3550: a sixteenth of the way to each new difference */
        np->trip_ms = ping;
        np->have_trip = 1;
        ++np->stats.ping_count;
        np->stats.ping_sum_ms += ping;
        if (ping > np->stats.ping_max_ms) np->stats.ping_max_ms = ping;
      }
    }
  }
  if (check > np->base && check % SV_NETPLAY_CHECK_INTERVAL == 0U) {
    SvNetplayCheck *theirs = &np->peer_check[(check / SV_NETPLAY_CHECK_INTERVAL) % SV_NETPLAY_CHECKS];
    if (check > theirs->frame) {
      const SvNetplayCheck *own = &np->own_check[(check / SV_NETPLAY_CHECK_INTERVAL) % SV_NETPLAY_CHECKS];
      theirs->frame = check;
      memcpy(theirs->hash, b + 46, 8U);
      if (own->frame == check) {
        if (memcmp(own->hash, theirs->hash, 8U) != 0) { apart(np); return; }
        ++np->stats.checks;
      }
    }
  }
}

static void receive(SvNetplay *np, const uint8_t *data, size_t size, int from_peer) {
  const uint8_t *token = data + 8, *b = data + HEADER;
  const size_t n = size - HEADER;
  const uint8_t type = data[5];
  if (data[4] != SV_NETPLAY_PROTOCOL) {   /* the type and the token stand at the same place in every version */
    if (np->config.host && type == T_HELLO && np->phase == SV_NETPLAY_LISTENING) refuse(np, token, REFUSE_PROTOCOL);
    if (!np->config.host && type == T_REFUSE && np->phase == SV_NETPLAY_CONNECTING && from_peer && memcmp(token, np->nonce, 8U) == 0) end_session(np, SV_NETPLAY_END_OTHER_PROTOCOL, 0);
    return;
  }
  if (from_peer && memcmp(token, np->token, 8U) == 0) {
    if (type == T_BYE && n == 0U && (np->phase == SV_NETPLAY_RUNNING || np->phase == SV_NETPLAY_SENDING || np->phase == SV_NETPLAY_RECEIVING)) { end_session(np, SV_NETPLAY_END_LEFT, 0); return; }
    if (type == T_INPUT && n >= INPUT_FIXED && np->phase == SV_NETPLAY_RUNNING) { receive_inputs(np, get16(data + 6), b, n); return; }
    if (type == T_READY && np->phase == SV_NETPLAY_RUNNING) { np->last_heard = now(np); return; }
  }
  if (np->config.host) host_receives(np, type, token, b, n, from_peer);
  else if (from_peer) joiner_receives(np, type, token, b, n);
}

void sv_netplay_poll(SvNetplay *np) {
  uint8_t data[SV_NETPLAY_PACKET_MAX + 1U];
  int budget = 256, from_peer = 0, had_state;
  size_t size;
  uint64_t t;
  if (np->phase == SV_NETPLAY_ENDED) return;
  next_second(np, now(np));
  had_state = np->phase == SV_NETPLAY_RECEIVING;
  while (budget-- > 0 && np->phase != SV_NETPLAY_ENDED && (size = np->link.receive(np->link.ctx, data, sizeof data, &from_peer)) != 0U) {
    if (size < HEADER || size > SV_NETPLAY_PACKET_MAX || memcmp(data, "SGNP", 4U) != 0) continue;
    if (from_peer) {
      if (np->phase == SV_NETPLAY_RUNNING) { ++np->stats.received; np->stats.received_bytes += size; }
      ++np->recent[np->second].received; np->recent[np->second].received_bytes += (uint32_t)size;
    }
    receive(np, data, size, from_peer);
  }
  t = now(np);
  switch (np->phase) {
    case SV_NETPLAY_LISTENING: case SV_NETPLAY_ENDED: return;
    case SV_NETPLAY_CONNECTING:
      if (t - np->last_heard > SV_NETPLAY_TIMEOUT_MS) { end_session(np, SV_NETPLAY_END_NO_ANSWER, 0); return; }
      if (np->last_sent == 0U || t - np->last_sent >= RESEND_MS * 2U) {
        if (np->welcomed && t - np->last_heard > 2000U) np->welcomed = 0;   /* the host began anew */
        if (np->welcomed) send_accept(np); else send_hello(np);
      }
      return;
    case SV_NETPLAY_SENDING:
      if (t - np->last_heard > SV_NETPLAY_TIMEOUT_MS) { end_session(np, SV_NETPLAY_END_LOST, 1); return; }
      send_chunks(np);
      return;
    case SV_NETPLAY_RECEIVING:
      if (t - np->last_heard > SV_NETPLAY_TIMEOUT_MS) { end_session(np, SV_NETPLAY_END_LOST, 1); return; }
      if (had_state || np->last_sent == 0U) send_state_ack(np);
      return;
    case SV_NETPLAY_RUNNING:
      if (t - np->last_heard > SV_NETPLAY_TIMEOUT_MS) { end_session(np, SV_NETPLAY_END_LOST, 1); return; }
      if (np->local == 1U && !np->heard_inputs) { if (t - np->last_sent >= RESEND_MS) send_ready(np); return; }
      if (t - np->last_sent >= (np->paused || np->peer_paused ? RESEND_MS : WAIT_RESEND_MS)) send_inputs(np);   /* while nothing is run (a wait, a pause) */
      return;
  }
}

/* ---- running ---- */
static int run_frame(SvNetplay *np, uint64_t frame, unsigned flags) {
  uint16_t pad[SV_NETPLAY_PLAYERS];
  const uint16_t theirs = frame <= np->remote_have ? np->remote_in[RING(frame)] : np->remote_in[RING(np->remote_have)];
  np->guessed[RING(frame)] = theirs;
  pad[np->local] = np->local_in[RING(frame)];
  pad[1U - np->local] = theirs;
  if (np->machine.run(np->machine.ctx, pad, flags) != 0 || np->machine.frame(np->machine.ctx) != frame) return -1;
  np->current = frame;
  return 0;
}

/* Frames whose controllers are all known are final: at fixed distances the two machines are compared. */
static int compare(SvNetplay *np) {
  const uint64_t final = np->remote_have < np->current ? np->remote_have : np->current;
  uint64_t frame = (np->checked / SV_NETPLAY_CHECK_INTERVAL + 1U) * SV_NETPLAY_CHECK_INTERVAL;
  for (; frame <= final; frame += SV_NETPLAY_CHECK_INTERVAL) {
    const SvNetplaySaved *s = saved_at(np, frame);
    const size_t slot = (size_t)(frame / SV_NETPLAY_CHECK_INTERVAL) % SV_NETPLAY_CHECKS;
    uint8_t digest[8];
    np->checked = frame;
    if (s == NULL) continue;
    put64(digest, np->machine.checksum != NULL ? np->machine.checksum(np->machine.ctx, s->data, s->size) : sv_netplay_checksum(s->data, s->size));
    np->own_check[slot].frame = frame;
    memcpy(np->own_check[slot].hash, digest, 8U);
    if (np->peer_check[slot].frame == frame) {
      if (memcmp(np->peer_check[slot].hash, digest, 8U) != 0) return -1;
      ++np->stats.checks;
    }
  }
  return 0;
}

SvNetplayStep sv_netplay_step(SvNetplay *np, uint16_t pad) {
  uint64_t next;
  uint32_t again = 0U, ahead;
  SvNetplaySecond *second = &np->recent[np->second];
  if (np->phase != SV_NETPLAY_RUNNING) return SV_NETPLAY_STEP_OVER;
  if (np->first_wrong != 0U) {
    const uint64_t newest = np->current, from = np->first_wrong;
    const SvNetplaySaved *s = saved_at(np, from - 1U);
    const uint32_t depth = (uint32_t)(newest - from + 1U);
    uint64_t f;
    if (s == NULL || np->machine.load(np->machine.ctx, s->data, s->size) != 0) { end_session(np, SV_NETPLAY_END_STATE, 1); return SV_NETPLAY_STEP_OVER; }
    np->current = from - 1U;
    np->first_wrong = 0U;
    for (f = from; f <= newest; ++f) {
      if (run_frame(np, f, SV_NETPLAY_RUN_AGAIN) != 0) { end_session(np, SV_NETPLAY_END_STOPPED, 1); return SV_NETPLAY_STEP_OVER; }
      if (save_if_needed(np) != 0) { end_session(np, SV_NETPLAY_END_STATE, 1); return SV_NETPLAY_STEP_OVER; }
    }
    again = depth;
    ++np->stats.rollbacks;
    np->stats.frames_again += depth;
    ++np->stats.depth[depth <= SV_NETPLAY_ROLLBACK_MAX ? depth : SV_NETPLAY_ROLLBACK_MAX];
    ++second->rollbacks;
    second->frames_again += depth;
    if (depth > second->deepest) second->deepest = depth;
    if (depth > np->stats.deepest) np->stats.deepest = depth;
  }
  if (compare(np) != 0) { apart(np); return SV_NETPLAY_STEP_OVER; }
  next = np->current + 1U;
  if ((np->local == 1U && !np->heard_inputs) || next > np->remote_have + SV_NETPLAY_ROLLBACK_MAX || next + np->delay > np->peer_have + SV_NETPLAY_UNACKED_MAX) {
    ++np->stats.waits;
    count_wait(np, 1);
    if (again != 0U) np->pending_depth = again;   /* shown with the frame that follows */
    return SV_NETPLAY_STEP_WAIT;
  }
  np->local_have = next + np->delay;
  np->local_in[RING(np->local_have)] = (uint16_t)(pad & np->config.pad_mask);
  count_wait(np, 0);
  np->lead_q10 += ((lead_now(np) - np->peer_lead_q4) * 32 - np->lead_q10) / 32;   /* towards half the difference of the two views: what the delay of the line adds to both cancels out */
  send_inputs(np);   /* before the frame is run: the button leaves as much earlier as the frame takes */
  if (run_frame(np, next, 0U) != 0) { end_session(np, SV_NETPLAY_END_STOPPED, 1); return SV_NETPLAY_STEP_OVER; }
  if (save_if_needed(np) != 0) { end_session(np, SV_NETPLAY_END_STATE, 1); return SV_NETPLAY_STEP_OVER; }
  ++np->stats.frames;
  ahead = next > np->remote_have ? (uint32_t)(next - np->remote_have) : 0U;
  ++second->frames;
  second->ahead_sum += ahead;
  if (ahead > second->ahead_max) second->ahead_max = ahead;
  if (again == 0U) again = np->pending_depth;
  np->pending_depth = 0U;
  np->depths[np->depths_total++ % SV_NETPLAY_GRAPH] = (uint8_t)again;
  return SV_NETPLAY_STEP_NEW;
}

void sv_netplay_set_paused(SvNetplay *np, int paused) {
  if (np->paused == (paused != 0)) return;
  np->paused = paused != 0;
  if (np->phase == SV_NETPLAY_RUNNING && (np->local == 0U || np->heard_inputs)) send_inputs(np);
}

uint64_t sv_netplay_silence_ms(const SvNetplay *np) { return now(np) - np->last_heard; }

uint32_t sv_netplay_hold_back(const SvNetplay *np) {
  if (np->phase != SV_NETPLAY_RUNNING || np->lead_q10 <= 512) return 0U;   /* half a frame is noise */
  return np->lead_q10 >= 3072 ? 200000U : (uint32_t)np->lead_q10 * 16U;
}

void sv_netplay_info(const SvNetplay *np, SvNetplayInfo *out) {
  SvNetplaySecond sum;
  uint64_t silence;
  uint32_t seconds, i;
  memset(out, 0, sizeof *out);
  out->ping_ms = out->loss_in = out->loss_out = SV_NETPLAY_UNKNOWN;
  if (np->phase != SV_NETPLAY_RUNNING) return;
  seconds = add_seconds(np, &sum);
  silence = sv_netplay_silence_ms(np);
  out->running = 1;
  out->local = np->local;
  out->delay = np->delay;
  if (np->have_trip) out->ping_ms = np->rtt_ms;
  out->jitter_ms = (np->jitter_q4 + 8U) / 16U;
  out->loss_in = loss_of(&sum);
  if (np->peer_loss != LOSS_UNKNOWN) out->loss_out = np->peer_loss * 10U;
  out->silence_ms = silence > 999999U ? 999999U : (uint32_t)silence;
  out->ahead_q4 = sum.frames != 0U ? sum.ahead_sum * 16U / sum.frames : 0U;
  out->ahead_max = sum.ahead_max;
  out->rollbacks_q4 = sum.rollbacks * 16U / seconds;
  out->again_q4 = sum.frames_again * 16U / seconds;
  out->deepest = sum.deepest;
  out->wait_permille = sum.wait_ms / seconds > 1000U ? 1000U : sum.wait_ms / seconds;
  out->delay_needed = np->delay + (out->ahead_q4 + 15U) / 16U;
  if (out->delay_needed > SV_NETPLAY_DELAY_MAX) out->delay_needed = SV_NETPLAY_DELAY_MAX;
  out->sent = sum.sent / seconds; out->sent_bytes = sum.sent_bytes / seconds;
  out->received = sum.received / seconds; out->received_bytes = sum.received_bytes / seconds;
  out->lead_q4 = np->lead_q10 / 64;
  out->checks = np->stats.checks;
  out->depths = np->depths_total < SV_NETPLAY_GRAPH ? (uint32_t)np->depths_total : SV_NETPLAY_GRAPH;
  for (i = 0U; i < out->depths; ++i) out->depth[i] = np->depths[(np->depths_total - out->depths + i) % SV_NETPLAY_GRAPH];
  /* What the player notices: pictures that jump (many frames guessed) and a game that stands still. */
  if (silence >= SV_NETPLAY_SILENCE_MS) out->quality = SV_NETPLAY_QUALITY_POOR;
  else if (np->paused || np->peer_paused) out->quality = SV_NETPLAY_QUALITY_NONE;
  else if (sum.frames == 0U) out->quality = SV_NETPLAY_QUALITY_NONE;
  else if (out->ahead_q4 > 6U * 16U || out->wait_permille > 50U) out->quality = SV_NETPLAY_QUALITY_POOR;
  else if (out->ahead_q4 > 3U * 16U || out->wait_permille > 10U || (out->loss_in != SV_NETPLAY_UNKNOWN && out->loss_in >= 50U)) out->quality = SV_NETPLAY_QUALITY_FAIR;
  else out->quality = SV_NETPLAY_QUALITY_GOOD;
}

/* ---- rehearsal ---- */
void sv_netplay_rehearse_forget(SvNetplayRehearsal *r) {
  unsigned i;
  for (i = 0U; i < SV_NETPLAY_SAVED; ++i) {
    if (r->saved[i].data != NULL) r->machine.release(r->machine.ctx, r->saved[i].data);
    r->saved[i].data = NULL;
  }
}
static int rehearse_save(SvNetplayRehearsal *r, uint64_t frame) {
  SvNetplaySaved *s = &r->saved[frame % SV_NETPLAY_SAVED];
  if (s->data != NULL) r->machine.release(r->machine.ctx, s->data);
  s->data = NULL;
  s->frame = frame;
  return r->machine.save(r->machine.ctx, &s->data, &s->size);
}
int sv_netplay_rehearse(SvNetplayRehearsal *r, const uint16_t pad[SV_NETPLAY_PLAYERS]) {
  void *const m = r->machine.ctx;
  const uint64_t from = r->machine.frame(m), to = from + 1U;
  const uint32_t depth = r->depth > SV_NETPLAY_ROLLBACK_MAX ? SV_NETPLAY_ROLLBACK_MAX : r->depth;
  const SvNetplaySaved *start = &r->saved[from % SV_NETPLAY_SAVED];
  SvNetplaySaved first;
  uint64_t f;
  int rc = 0;
  if ((start->data == NULL || start->frame != from) && rehearse_save(r, from) != 0) return -1;
  memcpy(r->pad[to % SV_NETPLAY_SAVED], pad, sizeof r->pad[0]);
  if (r->machine.run(m, pad, 0U) != 0 || r->machine.frame(m) != to || rehearse_save(r, to) != 0) return -1;
  ++r->frames;
  if (depth == 0U || to < depth) return 0;
  start = &r->saved[(to - depth) % SV_NETPLAY_SAVED];
  if (start->data == NULL || start->frame != to - depth) return 0;   /* not that many frames yet */
  first = r->saved[to % SV_NETPLAY_SAVED];
  r->saved[to % SV_NETPLAY_SAVED].data = NULL;
  if (r->machine.load(m, start->data, start->size) != 0) rc = -1;
  for (f = to - depth + 1U; rc == 0 && f <= to; ++f) {
    if (r->machine.run(m, r->pad[f % SV_NETPLAY_SAVED], SV_NETPLAY_RUN_AGAIN) != 0 || r->machine.frame(m) != f || rehearse_save(r, f) != 0) rc = -1;
    else ++r->frames_again;
  }
  if (rc == 0) {
    const SvNetplaySaved *second = &r->saved[to % SV_NETPLAY_SAVED];
    if (first.size != second->size || memcmp(first.data, second->data, first.size) != 0) { if (r->different++ == 0U) r->first_different = to; }
  }
  r->machine.release(m, first.data);
  return rc;
}
