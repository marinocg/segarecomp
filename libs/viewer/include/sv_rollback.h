#ifndef SEGARECOMP_VIEWER_SV_ROLLBACK_H
#define SEGARECOMP_VIEWER_SV_ROLLBACK_H

/*
 * Two-player online play with rollback (ADR 0420), for any console adapter and without a graphics library.
 *
 * Both computers run the whole game. Each sends only its own controller. A frame whose other controller has not arrived yet is run with a guess (the last one known); when the
 * real one differs, the machine is put back to the frame before it and run again to the present, in the time of one picture. So a player's own buttons act after a small, fixed
 * delay however far away the other one is.
 *
 *   machine  (SvNetplayMachine)  what the adapter can do: run one frame, save, load. It must be deterministic: the same state and the same controllers give the same state.
 *   link     (SvNetplayLink)     datagrams that may be lost, repeated or reordered, and a clock (sv_net.h; tests bring their own).
 *   session  (SvNetplay)         the protocol and the rollback. The adapter calls sv_netplay_poll often and sv_netplay_step once per picture.
 *
 * The host plays from the start and may be joined at any moment: the joining program receives the whole machine state and goes on from there. When the other player leaves, the
 * host's game goes on and can be joined again.
 *
 * Everything received is untrusted: lengths, frame numbers and counts are bounded before use, a state is only taken by the machine's own validating load, and a host sends
 * nothing large to an address that has not answered it.
 *
 * Frame numbers are the machine's own (`frame` of the state it is in). One frame = one run from a boundary to the next.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SV_NETPLAY_PROTOCOL 1U
#define SV_NETPLAY_PLAYERS 2
#define SV_NETPLAY_DELAY_DEFAULT 2U      /* frames between a button and its effect */
#define SV_NETPLAY_DELAY_MAX 8U
#define SV_NETPLAY_ROLLBACK_MAX 8U       /* frames run on a guess before the game waits */
#define SV_NETPLAY_STATE_MAX (4U * 1024U * 1024U)
#define SV_NETPLAY_PACKET_MAX 1200U      /* fits one datagram of every usual connection */
#define SV_NETPLAY_CHUNK 1024U
#define SV_NETPLAY_CHUNKS_MAX (SV_NETPLAY_STATE_MAX / SV_NETPLAY_CHUNK)
#define SV_NETPLAY_INPUTS 256U           /* the ring of controllers, a power of two */
#define SV_NETPLAY_UNACKED_MAX 60U       /* controllers sent again until they are acknowledged */
#define SV_NETPLAY_CHECK_INTERVAL 60U    /* frames between two comparisons of the machines */
#define SV_NETPLAY_CODE_MAX 32U
#define SV_NETPLAY_SILENCE_MS 1000U      /* no word for this long: say so */
#define SV_NETPLAY_TIMEOUT_MS 10000U     /* no word for this long: the other player is gone */

typedef struct SvNetplayLink {
  void *ctx;
  /* Sends one datagram to the peer (`to_sender`: to whoever sent the last one received instead). A failure is a lost datagram. */
  void (*send)(void *ctx, const uint8_t *data, size_t size, int to_sender);
  /* Takes one waiting datagram: its size, 0 = none. `*from_peer` says whether the peer sent it. */
  size_t (*receive)(void *ctx, uint8_t *data, size_t cap, int *from_peer);
  void (*keep_sender)(void *ctx, int keep);   /* 1: the sender of the last datagram becomes the peer; 0: there is no peer any more */
  uint64_t (*now_ms)(void *ctx);              /* monotonic */
  int (*random)(void *ctx, uint8_t *out, size_t size);   /* unpredictable bytes; 0 = ok */
} SvNetplayLink;

/* Why a frame is run. */
#define SV_NETPLAY_RUN_AGAIN 1U   /* it was run before with a wrong guess: nothing of it may be shown or heard twice */

typedef struct SvNetplayMachine {
  void *ctx;
  uint64_t (*frame)(void *ctx);
  /* Runs exactly one frame with these controllers (index 0 = player 1). 0 = ok; anything else ends the session (the game itself stopped). */
  int (*run)(void *ctx, const uint16_t pad[SV_NETPLAY_PLAYERS], unsigned flags);
  /* A copy of the whole state at a frame boundary, to be given back with `release`. Trusted: only `load` of this same program reads it. 0 = ok. */
  int (*save)(void *ctx, uint8_t **data, uint32_t *size);
  int (*load)(void *ctx, const uint8_t *data, uint32_t size);
  void (*release)(void *ctx, uint8_t *data);
  /* The same for the state that travels: `pack` makes it from a saved one (in place), `unpack` loads one that came from the network and must check everything. 0 = ok. */
  int (*pack)(void *ctx, uint8_t *data, uint32_t size);
  int (*unpack)(void *ctx, const uint8_t *data, uint32_t size);
  void (*digest)(void *ctx, const uint8_t *data, size_t size, uint8_t out[32]);   /* SHA-256 */
} SvNetplayMachine;

typedef enum SvNetplayPhase {
  SV_NETPLAY_LISTENING = 0,   /* host: nobody has joined; the adapter plays on alone */
  SV_NETPLAY_CONNECTING,      /* joiner: calling the host */
  SV_NETPLAY_SENDING,         /* host: the state is on its way; the game stands still */
  SV_NETPLAY_RECEIVING,       /* joiner: the same */
  SV_NETPLAY_RUNNING,         /* both play */
  SV_NETPLAY_ENDED            /* joiner: the session is over (`end`) */
} SvNetplayPhase;

typedef enum SvNetplayEnd {
  SV_NETPLAY_END_NONE = 0,
  SV_NETPLAY_END_LEFT,            /* the other player left */
  SV_NETPLAY_END_LOST,            /* the connection was lost */
  SV_NETPLAY_END_NO_ANSWER,       /* nobody answered at the address */
  SV_NETPLAY_END_OTHER_GAME,      /* refused: another game, version, mod or build */
  SV_NETPLAY_END_OTHER_PROTOCOL,  /* refused: another version of Segarecomp */
  SV_NETPLAY_END_CODE,            /* refused: wrong code */
  SV_NETPLAY_END_BUSY,            /* refused: somebody else plays already */
  SV_NETPLAY_END_APART,           /* the two machines are no longer the same */
  SV_NETPLAY_END_STATE,           /* a state could not be saved or loaded */
  SV_NETPLAY_END_STOPPED          /* the game itself stopped */
} SvNetplayEnd;
const char *sv_netplay_end_text(SvNetplayEnd end);

typedef enum SvNetplayStep {
  SV_NETPLAY_STEP_NEW = 0,    /* a new frame was run: show it */
  SV_NETPLAY_STEP_WAIT,       /* nothing to do yet: the other side is too far behind */
  SV_NETPLAY_STEP_OVER        /* the session ended during this call (`last_end`) */
} SvNetplayStep;

typedef struct SvNetplayConfig {
  int host;                              /* 1: player 1, waits to be joined; 0: player 2, joins */
  uint32_t delay;                        /* the host's counts */
  char code[SV_NETPLAY_CODE_MAX + 1U];   /* both must have the same ("" = none) */
  uint16_t pad_mask;                     /* the controller bits the machine knows */
  uint8_t identity[32];                  /* what must be the same on both computers: the game, its mods, everything that decides whether a state fits */
} SvNetplayConfig;

typedef struct SvNetplayStats {
  uint64_t frames;           /* new frames run online */
  uint64_t rollbacks;        /* times the machine was put back */
  uint64_t frames_again;     /* frames run again */
  uint32_t deepest;          /* most frames in one rollback */
  uint64_t waits;            /* steps that had to wait */
  uint64_t checks;           /* comparisons that agreed */
  uint32_t sessions;         /* times a session began */
} SvNetplayStats;

typedef struct SvNetplaySaved { uint64_t frame; uint8_t *data; uint32_t size; } SvNetplaySaved;
typedef struct SvNetplayCheck { uint64_t frame; uint8_t hash[8]; } SvNetplayCheck;
#define SV_NETPLAY_SAVED 16U
#define SV_NETPLAY_CHECKS 8U

typedef struct SvNetplay {
  SvNetplayConfig config;
  SvNetplayMachine machine;
  SvNetplayLink link;
  SvNetplayPhase phase;
  SvNetplayEnd last_end;             /* why the latest session (or the attempt to join) ended */
  SvNetplayStats stats;
  uint32_t local;                    /* index of the player at this computer */
  uint32_t delay;                    /* agreed */
  /* ---- the handshake ---- */
  uint8_t token[8], nonce[8];
  uint64_t phase_since, last_heard, last_sent, accept_after;
  int welcomed, needs_code;
  uint8_t *state;                    /* the state being sent or received */
  uint32_t state_size, chunks, chunk_first;
  uint32_t chunk_sent[SV_NETPLAY_CHUNKS_MAX];
  uint8_t chunk_have[SV_NETPLAY_CHUNKS_MAX];
  /* ---- the running session ---- */
  int heard_inputs;                  /* the other side's first controllers have arrived: it is running */
  uint64_t base, current;            /* the frame the session began at, and the newest one run */
  uint64_t local_have, remote_have, peer_have;   /* the newest frame with: our controller, theirs, ours as far as they told us */
  uint64_t first_wrong;              /* the oldest frame run on a wrong guess; 0 = none */
  uint64_t checked;                  /* the newest frame compared (a multiple of the interval) */
  uint16_t local_in[SV_NETPLAY_INPUTS], remote_in[SV_NETPLAY_INPUTS], guessed[SV_NETPLAY_INPUTS];
  SvNetplaySaved saved[SV_NETPLAY_SAVED];
  SvNetplayCheck own_check[SV_NETPLAY_CHECKS], peer_check[SV_NETPLAY_CHECKS];
  int paused, peer_paused;
  uint64_t peer_current, peer_clock_at;
  uint32_t peer_clock, rtt_ms;
  int32_t peer_lead_q4;              /* the other side's own estimate, sixteenths of a frame */
  int32_t lead_q10;                  /* 1024ths of a frame, smoothed: how much further this side really is */
} SvNetplay;

/* Starts to listen or to call. 0 = ok (-1: no random numbers or a bad configuration). */
int sv_netplay_open(SvNetplay *np, const SvNetplayConfig *config, const SvNetplayMachine *machine, const SvNetplayLink *link);
/* Says goodbye when somebody is there and gives everything back. The link and the machine stay the caller's. */
void sv_netplay_close(SvNetplay *np);
/* Reads what arrived and sends what is due. Often: at least every few milliseconds while waiting, once per picture otherwise. Loads the received state (joiner). Never runs a frame. */
void sv_netplay_poll(SvNetplay *np);
/* RUNNING only: corrects what was guessed wrong and runs one new frame with this computer's controller as it is now (it acts `delay` frames later). */
SvNetplayStep sv_netplay_step(SvNetplay *np, uint16_t pad);
/* The pause menu is open here (the other side is told; keep polling meanwhile). */
void sv_netplay_set_paused(SvNetplay *np, int paused);
/* Milliseconds since the other side was last heard. */
uint64_t sv_netplay_silence_ms(const SvNetplay *np);
/* The time to add to this picture so that the two computers stay together, in millionths of a frame (0 when this one is not ahead). */
uint32_t sv_netplay_hold_back(const SvNetplay *np);

#ifdef __cplusplus
}
#endif
#endif
