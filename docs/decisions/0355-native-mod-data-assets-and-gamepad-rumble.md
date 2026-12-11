# ADR 0355: Native mods read their own data assets, and may request gamepad rumble (ABI 2 minor 7)

- Status: Accepted (SEG-153-T085). Extends the native ABI 2 Genesis feature table (append-only, `SEGA_MOD_ABI_MINOR` 6 -> 7) and the capability catalogue
  (id 17, `output.rumble`). Amends the native scheduled-path payload rule of `native_scheduled_support` (ADR 0305): a declared `asset` payload of class
  `data` is now used by the program instead of being refused with `E_LIVE_PAYLOAD`.

## 1. Question

A native provider that draws authored art (side panels, panoramas) had to carry the pixels as C arrays in `native-c11` source files. Those files count
against the native source caps (256 KiB per file, 2 MiB in total), are compiled with every build, and make generated data look like source. Schema 3
already has an `asset` payload kind with an opaque `data` class (verified size and SHA-256, at most 128 assets of 8 MiB each), but no execution path
could read it, and the scheduled path refused a package that declared one.

Separately, a mod could make no use of the player's gamepad beyond input: there was no way to ask for rumble, although SDL3 (the viewer's only platform
layer) offers `SDL_RumbleGamepad` on every supported controller.

## 2. Decision

1. **Data assets.** `SegaGenesisFeatures::asset(path, &data, &size)` returns the bytes of the package's OWN declared `asset` payload of class `data` whose
   payload path is `path`. The bytes are exactly the verified payload (the build embeds them as a generated C table: `native_artifact.c` for a single
   mod, the member's rows of `mod_set_artifact.c` for a set), read-only and valid for the whole session. An unknown path or a NULL argument returns
   `SEGA_MOD_E_RANGE` and is not a fault. Any phase, including `init`; no capability (a package reads only its own data, which its identity already
   covers). The entry is NULL when the package declares no data asset. Image and audio assets keep their own (future) routes and are still refused.
2. **Rumble.** `output.rumble` (id 17, presentation output) grants `SegaGenesisFeatures::rumble(port, low, high, duration_ms)`: port 1 or 2, motor
   strengths 0..65535, a duration 0..2000 ms (0 stops). The request is staged like every other effect: the latest request per port of a callback wins,
   and it is committed only when the callback does not fault; an out-of-range argument is a range fault. The scheduler hands committed requests to the
   host adapter (`GenesisModConfig::rumble_sink`); nothing is fed back, nothing enters guest state, the write witness or a saved state.
3. **The player decides.** The played program forwards a request to the gamepad assigned to that player only while the viewer setting `input.rumble`
   (Controls page: "Rumble", on by default) is on; switching it off stops every pad at once, and opening the pause menu or ending the session stops
   them too. A pad that cannot rumble ignores the request. A headless program counts requests (`rumble_requests` in `MOD_SUMMARY` /
   `MOD_SET_SUMMARY`) and drives nothing. A mod may add its own switch (the Lion King package does, in its pause menu).
4. **Minor gate.** Both entries need `abi.minor = 7`. A source compiled for an older minor sees two placeholder pointers with the same layout; using the
   members there fails with `E_ABI_MINOR_UNDECLARED`, as for earlier minors.

## 3. Consequences

- Art and tables move out of compiled C: they are verified payloads with their own digest, outside the native source caps. The generated table makes
  the program self-contained (no file is read at run time), so replay, rewind and the headless capture see the same bytes.
- Rumble is presentation only, like an overlay: two runs of the same inputs produce the same guest state with or without a pad, with rumble on or off.
  `tests/mod_native_asset_rumble_test.py` checks this on built programs.
- The Master System and Sega CD tables are unchanged (no asset or rumble entry); adding them later is another append.
