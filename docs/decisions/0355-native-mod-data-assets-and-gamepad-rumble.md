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

1. **Data assets are runtime resources, not source.** `SegaGenesisFeatures::asset(path, &data, &size)` returns the bytes of the package's OWN declared `asset` payload of
   class `data` whose payload path is `path`. The asset stays a declared, digest-verified member of the `.segapatch`; the build installs its verified bytes as a separate file of the
   built program, `<output>/mod-assets/m<i>/<payload path>` (`m0` for a single mod, `m<package index>` for a set member), and the generated C holds only a descriptor per asset
   (payload path, installed file relative to the program's folder, size, SHA-256). No asset byte is compiled, linked or translated into C. The installed program (the launcher's
   variant folder is the build output) stays self-contained and relocatable: files are resolved against the running executable's own folder, never the working directory, the
   source repository, the network or the harness.
2. **On demand, verified, cached, bounded.** Nothing is read at start or at provider init. The first request for a path loads that one file, checks its size and SHA-256 against
   the descriptor (so the files must be the approved package's), and keeps the bytes until the program ends: the returned pointer stays valid and unchanged, later requests do not
   touch the disk. A failure is remembered (never retried per frame) and reported once (`MOD_ASSET {"mod","path","status"}`). Statuses: `SEGA_MOD_E_ASSET_UNDECLARED` (11: not a
   declared payload path of THIS package; the path is a lookup key among the descriptors, never a file name, so traversal or another member's files cannot resolve),
   `SEGA_MOD_E_ASSET_MISSING` (12), `SEGA_MOD_E_ASSET_CORRUPT` (13: size or digest differs), `SEGA_MOD_E_BUDGET` (all loaded assets of a program together exceed 64 MiB),
   `SEGA_MOD_E_RANGE` (NULL arguments). None is a fault. Each set member has its own descriptors and folder, so members are isolated even when they declare the same path. Any
   phase including `init`; no capability. The entry is NULL when the package declares no data asset (and such a program carries no asset code path at run time). The scheduler
   does no file I/O: it matches the path and calls the adapter's loader. The trust model is unchanged: native provider code is executable and not sandboxed; the asset API only
   ensures that the host itself serves nothing but the package's own verified files.
3. **Identities.** The package identity covers the asset bytes (they are payloads), so an asset change is a new identity that needs its own approval. An asset-only change alters
   only the descriptor unit of the build: the generated game C and the provider objects are byte-identical (built into the same folder). The product has no cross-build object
   cache, so every build still compiles everything; nothing else is reused or weakened. Image and audio assets keep their own (future) routes and are still refused
   (`E_LIVE_PAYLOAD`), as are data assets of Luau packages and of other platforms.
4. **Rumble.** `output.rumble` (id 17, presentation output) grants `SegaGenesisFeatures::rumble(port, low, high, duration_ms)`: port 1 or 2, motor
   strengths 0..65535, a duration 0..2000 ms (0 stops). The request is staged like every other effect: the latest request per port of a callback wins,
   and it is committed only when the callback does not fault; an out-of-range argument is a range fault. The scheduler hands committed requests to the
   host adapter (`GenesisModConfig::rumble_sink`); nothing is fed back, nothing enters guest state, the write witness or a saved state.
5. **The player decides.** The played program forwards a request to the gamepad assigned to that player only while the viewer setting `input.rumble`
   (Controls page: "Rumble", on by default) is on; switching it off stops every pad at once. A rumble is also stopped when the pause menu opens, a gamepad
   connects or disconnects (the player-to-pad assignment may change), the session ends, and, by the scheduler for the ports the mod left running, on a
   game reset, a state load or rewind, a mod fault and detach. Requests last at most 2 s, so nothing outlives a lost stop for long. A pad that cannot
   rumble ignores the request. **Several mods, one port: last writer wins.** The members of a set share each controller port; the member that committed the
   latest non-zero request owns the port, a later request from any member replaces it (no mixing), and a stop (a zero request, including the scheduler's
   cancellation on reset, state load, rewind, fault or detach) is forwarded only from the current owner. So stopping one member's earlier rumble never cuts
   another member's newer one; ignored stops are counted (`rumble_output` in `MOD_SET_SUMMARY`). A headless program counts requests (`rumble_requests` in `MOD_SUMMARY` /
   `MOD_SET_SUMMARY`) and drives nothing. A mod may add its own switch (the Lion King package does, in its pause menu).
6. **Minor gate.** Both entries need `abi.minor = 7`. A source compiled for an older minor sees two placeholder pointers with the same layout; using the
   members there fails with `E_ABI_MINOR_UNDECLARED`, as for earlier minors. Capability admission does not depend on the declared minor (as for the
   minor 4 audio capabilities): a package of an older minor that declares `output.rumble` is admitted and runs, but only a minor 7 source can reach the
   entry. A widescreen package should declare `output.rumble` optional: a host without it then grants nothing and the entry stays NULL.
   Minor 7 is unreleased and shared with the Master System authored widescreen and `z80.rom` reads ([ADR 0356](0356-master-system-authored-widescreen.md),
   [ADR 0357](0357-master-system-provider-read-of-declared-rom-ranges.md)); each change is append-only to its own platform table (ADR 0356 decision 2).

## 3. Consequences

- Art and tables move out of compiled C: they are verified payloads with their own digest, outside the native source caps, installed as files and read only when a provider asks.
  The bytes a run sees are the approved package's exactly (verified on load), so replay, rewind and the headless capture see the same bytes; a provider must not keep asset-derived
  data in its saved state (a decoded cache is presentation state).
- Rumble is presentation only, like an overlay: two runs of the same inputs produce the same guest state with or without a pad, with rumble on or off.
  `tests/mod_native_asset_rumble_test.py` checks this on built programs.
- The Master System and Sega CD tables are unchanged (no asset or rumble entry); adding them later is another append.
