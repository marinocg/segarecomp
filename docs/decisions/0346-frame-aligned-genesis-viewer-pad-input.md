# ADR 0346: The Genesis viewer's pad input reaches the guest at virtual-frame boundaries

- Status: Accepted.
- Task: SEG-153-T056 (G06-A). Named consumer: Beyond Oasis Enhanced (W05, `marinocg/segarecomp-patches`).
- Predecessors: SEG-011-T004 / SEG-055 (host pad masks on DATA1/DATA2), SEG-138-T001 (mod execution phases: the scheduler samples
  the pad once per frame when it opens the frame), ADR 0316 (session recording latches the pad per frame), SEG-068-T007 (frame-capture
  pad script, slice resolution).

## 1. Question

The viewer polled the host pad before every runner slice and wrote it into the runtime immediately (`genesis_runtime_set_pad1/2`).
A slice ends after a fixed number of dispatches, anywhere inside a guest frame, so the instruction at which a press became visible
depended on the slice size and on anything else that ends slices. Measured on a commercial image (aggregate only): with a frame-keyed
pad script the vanilla program diverged from itself when only `SEGARECOMP_VIEWER_SLICE` changed, and a no-op scheduled mod diverged
from vanilla (the scheduler latches the pad once per frame, vanilla saw it mid-frame), so an "options OFF equals vanilla" acceptance
could not hold. Runs without input were identical.

## 2. Decision

1. **Staging.** `genesis_runtime_stage_pad1/2` record the host's latest sample per port (`pad1_staged`, `pad2_staged`, sticky
   `pad_staged` bits). The viewer stages instead of setting.
2. **Commit at the onset.** At every virtual-frame onset, right after `virtual_frame_count` advances and before the live-frame
   publication and the next frame's opening phases (`after_snapshot`: mod `reset`/`frame-begin`/`input`, the session stamp), the
   latest staged sample of each staged port becomes `pad1`/`pad2`. The scheduler's interception contract is unchanged: its `input`
   phase consumes the committed sample and may override it for that frame as before.
3. **One poll per frame.** While any port is staged, the onset also sets `host_yield_request`, so the current slice ends right after
   the onset dispatch (a resumable slice end with no guest-visible effect) and the host polls at the start of every frame whatever its
   slice size. Without it a slice longer than a frame (or one ending just before an onset) could skip a frame's poll.
4. **Power-on.** Power-on is frame 0's boundary: a sample staged before any guest time has elapsed is committed at once, so input held
   at power-on is read from the first instruction (as before) and the frame-0 start hooks sample it.
5. **Immediate setters stay.** `genesis_runtime_set_pad1/2` keep their immediate semantics for every other caller (tests, the
   Sega CD bridge, the frame-capture pad script) and end staging for their port.
6. **Host input stays host input.** The staged fields, like `pad1`/`pad2`, are never serialized and are kept live across a state
   restore or rewind; the next onset commits the host's current sample, so no stale sample is introduced.

## 3. Disposition of the frame-capture pad script

`frame_capture.c` runs its own runner loop (not `genesis_viewer_run`) and applies keyed entries with the immediate setters at the first
slice boundary at or after the keyed frame. Its documented contract is slice resolution ("the same script + the same slice size
reproduces identical frame digests"; ADR 0300 fixes 16 dispatches for diff runs). It is unchanged: changing it would change every
existing capture digest without a demonstrated consumer. A capture that needs frame-exact input uses a session replay (ADR 0316).

## 4. Consequences

- Live input latency: a sample taken during frame F is read from frame F + 1 (at most one frame; a game that reads its pad in the
  VBlank handler, at the onset, sees it where it did before, since the commit precedes the VBlank interrupt).
- The viewer runs more, shorter slices (one extra slice end per frame); guest state is unaffected (slicing is not guest-visible).
- Regression: `genesis_viewer_tests` (per-instruction pad reads on both ports identical at slices 3 to 5000, with and without frame
  hooks and extra mid-frame slice ends; press/release and one-frame presses; frame 0; staging semantics), `genesis_mod_scheduler_tests`
  (a staging host gives Vanilla and a no-op provider bit-identical guests at three slice sizes, and the `input` phase sees the
  committed sample), `genesis_session_tests` (a staging-host recording replays byte-identically at four slice sizes). The viewer and
  mod-scheduler tests fail with the previous immediate application (and the viewer tests also without the onset yield or the
  power-on commit); the session test is a regression and determinism guard only, since the session adapter already latched the
  pad per frame (ADR 0316).
- A host yield requested at an onset whose dispatch ends in a terminal stop stays pending, so the next `genesis_runtime_run` returns
  at once with no dispatch; this is the existing behaviour of the session adapter's yield and harmless (the viewer exits on a
  terminal result).
