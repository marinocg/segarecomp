#ifndef SEGARECOMP_RUNTIME_SEGA_CD_SCD_MOD_STATE_H
#define SEGARECOMP_RUNTIME_SEGA_CD_SCD_MOD_STATE_H

/* SEG-148-T007 (ADR 0329): the seam through which a mod's own state joins the Sega CD snapshot container (`MODSTATE` section). The snapshot module never links a scheduler: the mod scheduler
 * (platforms/sega-cd/mod/scd_mod_scheduler.h) fills this table and points ScdMachine::mod_state at it. The section holds { identity, state schema, compatibility digest, body }; the body is produced and
 * understood only by the codec. Every entry runs at the save-state barrier (both processors stopped strictly before a vertical-blank onset, before that onset's mod callbacks). */
#include <stdint.h>

#include "scd_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCD_MOD_BLOB_MAX 65536U                     /* the mod's own state (phases section 6.2) */
#define SCD_MOD_BODY_MAX (SCD_MOD_BLOB_MAX + 1024U) /* the codec's whole body */

typedef struct ScdModState {
  void *context;
  uint8_t identity[32];  /* the mod's package identity: an exact match is required to restore */
  uint32_t state_schema; /* exact match required */
  uint8_t compat[32];    /* ABI major, granted capabilities, phases, ranges, provider version: exact match required */
  /* NULL, or why this session can never produce a state (a guest-affecting mod without `state.mod`): no state silently drops a mod's effect. */
  const char *(*unavailable)(void *context);
  /* Writes the body into out[0..cap); returns its length, or a value greater than `cap` on failure. Does not modify the mod. */
  uint32_t (*put)(void *context, uint8_t *out, uint32_t cap);
  /* Validates a body into private staged storage; nothing the mod or the machine owns is touched. NULL = invalid. */
  void *(*stage)(void *context, const uint8_t *body, uint32_t length);
  /* The only step that can still fail: hands the mod its blob, BEFORE any guest state is replaced. 0 on success. */
  int (*apply)(void *context, void *staged);
  /* Cannot fail: installs the scheduler state and the input interception over the already restored machine. Consumes `staged`. */
  void (*commit)(void *context, void *staged, ScdMachine *machine);
  void (*discard)(void *context, void *staged);
} ScdModState;

#ifdef __cplusplus
}
#endif
#endif
