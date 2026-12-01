# Luau security and trust policy

Status: accepted contract (SEG-133-T005, ADR [0284](../decisions/0284-luau-trust-policy.md)). **Implemented in part**: the pinned build, the trusted compile step and the restricted VM lifecycle (SEG-137-T001..T003, ADR [0294](../decisions/0294-luau-vendoring-vm-and-trusted-compile.md)); the capability-gated `sega.*` read-only API, the static check, the state seam, the fixture session and the adversarial test corpus (SEG-137-T004..T007, ADR [0295](../decisions/0295-luau-host-api-static-check-and-fixture-session.md)). The minimal live seam (a Luau-only package linked into the played Genesis program, `render(frame)` and the HUD overlay only; SEG-137-T007, ADR [0296](../decisions/0296-luau-only-mod-executable-integration.md)) is implemented; guest-memory services, the shared phase scheduler and the `MODSTATE` container (implemented for Genesis, ADR 0299) are M05/M07; the adversarial suite and its results (SEG-144-T003) are section 9.2. Inputs: [schema 3](segapatch-schema-3.md), [ABI 2 capability catalogue](native-sdk-abi-2.md), [phases](mod-execution-phases.md).
Consumers: SEG-137-T001..T007, SEG-138-T005, SEG-144-T003 (adversarial testing), the launcher approval text (SEG-143, SEG-135).

## 0. The contract (revised 2026-11-30, SEG-144 F26, maintainer direction; ADR 0284 amendment)

Luau is a **restricted scripting environment for trusted game mods**. It is a convenience and a guard against mistakes. **It is not a security boundary against hostile code**, and neither is anything else a mod can carry.

* A mod with Luau needs the player's **consent** to the exact package. A mod with native code is unrestricted host code and needs **explicit approval**. Neither is advertised as safe for running hostile code.
* Scripts are given **no filesystem, network, process or environment functions**. Guest memory access is capability-scoped, range-checked and validated.
* Instruction budgets and memory quotas are **practical resource controls**. The watchdog is a **best-effort** safeguard, not a preemptive timeout.
* **Defects in the pinned upstream engine and deliberate resource exhaustion remain possible.**
* **Determinism is promised only inside the documented, tested contract** (section 7).

What blocks a release under this contract: demonstrated memory corruption; a host crash in ordinary supported use; guest memory access outside the granted capabilities; reachable prohibited host facilities; a compiler defect that produces wrong executable output or gets past the restricted library surface. Other upstream findings are recorded (section 9.2 and [input security](../testing/input-security.md)) and handled as bounded follow-ups. The earlier, stronger wording of this page is superseded where it differs from this section; the findings made against it are kept in section 9.2.

**Safety is determined by bindings, configuration and adversarial tests, not by language sandboxing alone.** Luau is a language designed for embedding with a restricted standard library; that reduces attack surface and does not by itself make a script safe.
Every statement below is a rule with a named test category (section 8); a rule without a passing test is not promised to users.

## 1. Trust classes

| Class | Payloads | What it can do | User approval |
|---|---|---|---|
| **BPS-only** (`data`) | `bps-image`, `rom-edit-set`, `guest-code`, `asset` | changes the guest image and assets through verified build tooling; no host code runs | no code approval; exact-identity and image-digest verification; still **untrusted input** to the compiler/runtime parsers |
| **Luau-only** | adds `luau-source` | runs trusted scripts in the restricted VM through granted capabilities; **not a security boundary** | **informed consent** to the exact package identity (the install sheet states that scripts will run, what capabilities they declared and that the engine is not a security boundary); this is *not* the native-code approval |
| **native** | any `native-c11` | arbitrary native code compiled into the program; **not sandboxed** | explicit **native-code approval** of the exact package identity (the existing `trust_native` model, ADR 0267) |
| **mixed** | native + Luau and/or data | same as native | **native** approval: a mixed package is classified native |

Approval never transfers between identities; a changed package needs new consent/approval. A faulted mod (phases section 6) is disabled for the session regardless of class.

## 2. Compiler ownership

1. Packages carry Luau **source** only. Bytecode is produced only by the pinned trusted compiler (version and build pinned by SEG-137-T001) **at build time**, in a bounded compile step.
2. A package never carries executable bytecode and the runtime never loads bytecode from a package. A `luau-source` payload whose bytes are not text (any byte below 0x20 other than TAB, LF, CR, or the byte 0x7F; this includes every bytecode header, whose first byte is a small version number) is `E_LUAU_BYTECODE`, rejected at `mod check` and at build. Bytes of 0x80 and above are accepted as UTF-8 text in comments and strings; the reader does not validate the encoding (corrected by SEG-144-T003 to the implemented and tested rule).
3. Luau native code generation (JIT) is disabled: it is not compiled into the product. There is no `load`, `loadstring`, `dofile` or `require` available to scripts, so no dynamic code can appear at runtime.
4. The compile step is resource-bounded: at most 5 seconds of host time and 256 MiB of memory per mod, source limits of [schema 3](segapatch-schema-3.md) section 4; exceeding either is a build failure `E_LUAU_COMPILE_LIMIT`.
5. Compile output is deterministic (fixed optimization level, debug level 0); its digest is part of the build identity.
6. The compile options are the host's. Source that would change them (the header comments `--!optimize` and `--!native`, and the `@native` attribute on any function) is refused (`E_LUAU_SYNTAX`); lint directives such as `--!strict` are allowed (SEG-144-T003).

## 3. VM policy

* **One VM per mod.** Each mod owns its VM, globals, standard library instance, memory allocator and budget. No cross-mod globals, no shared tables, no shared upvalues, no message passing in v1 (multi-mod channels, if ever, are a SEG-141 decision).
* **State.** Persistent mod state lives only in the one serializable value that the script's `save()` returns and `load(value)` accepts ([phases](mod-execution-phases.md) section 6.2). The VM itself is **not** serialized: on a state restore or rewind the VM is rebuilt from the compiled chunk, the `reset` callback is **not** run, and `load(value)` is called. State kept anywhere else is lost on restore;
  the `state-completeness` test category (section 8) detects divergence.
* **Library whitelist (allowed, by name).** Base: `assert`, `error`, `ipairs`, `next`, `pairs`, `pcall`, `rawequal`, `rawget`, `rawset`, `select`, `setmetatable`, `getmetatable` (user tables only; the string metatable is not reachable), `tonumber`, `tostring`, `type`, `typeof`, `unpack`.
  Libraries: `math` (all except `math.random` and `math.randomseed`, which are replaced by the deterministic generator below), `string` (all), `table` (all), `bit32` (all), `utf8` (all), `buffer` (all, under the memory quota). Host: the capability bindings of the [ABI 2 catalogue](native-sdk-abi-2.md) section 4, namespaced under `sega`.
* **Disallowed, with rationale.** `os` (wall-clock and process access breaks determinism and isolation), `io` (filesystem), `debug` (introspection and upvalue tampering), `require` (module loading from the host), `load`/`loadstring`/`dofile`/`loadfile` (runtime code and bytecode), `getfenv`/`setfenv` (environment tampering),
  `collectgarbage`/`gcinfo` (host-visible nondeterminism, memory games), `newproxy` (userdata creation), `print` (replaced by `sega.log`, bounded), `coroutine` (v1: yields interact with callback budgets and state serialization; reconsidered by a later ABI minor), `tick`/`time`/`wait`/`spawn`/`delay` (not provided; wall-clock and scheduling).
  The standard libraries are made read-only (Luau sandbox), so a script cannot alter them, and each mod runs in a sandboxed thread environment.
* **Determinism.** No wall-clock, no host RNG. `math.random` returns values from a stateless generator whose seed for a callback invocation is the first 8 bytes (little-endian) of `SHA-256(package identity || frame counter (u64 LE) || callback index (u32 LE))`, where callback index counts callbacks of that mod in the frame. The generator algorithm is fixed by SEG-137-T002 and covered by a golden-sequence test.
  `pairs` order over tables keyed by non-number/non-string values is **not promised**; state serialization orders keys canonically and a static analysis rule (SEG-137-T005) flags `pairs` over such tables.
* **Faults.** A script error, budget exhaustion, quota failure or capability violation is a fault (phases section 6.1). The host sets a fault flag that `pcall` cannot clear: after the callback returns the mod is disabled whether or not the script caught the error.

## 4. Resource limits (defaults and the request rule)

| Resource | Default (policy maximum) | Fault class |
|---|---|---|
| VM memory (all allocations, hard quota) | 4 MiB per mod (`luau_memory_bytes` <= 4194304) | `memory` |
| Instruction budget per callback, in budget units (one unit per Luau interrupt: a call of a script function or of a library function that is not a fastcall, a loop back-edge, a pattern-matching step; a fastcall costs none, as upstream) | 100000 per callback (`luau_budget_units` <= 100000) | `budget` |
| Instruction budget per mod per frame | 400000 units | `budget` |
| Wall-time watchdog per callback (host time; a safety backstop for a hung host, **not** part of the determinism guarantee: see below) | 4 ms; per frame total 8 ms. **Best effort, sampled, not preemptive:** the clock is read at every 256th safepoint of a callback, so a callback with fewer safepoints is never timed and a long library call is not interrupted and can delay or block the game (section 9.2) | `watchdog` |
| Call depth | 200 | `stack` |
| Source per file / per mod | 128 KiB / 1 MiB (schema 3) | build |
| Compiled bytecode per mod | 512 KiB | build |
| `sega.log` | 256 bytes per line, 16 lines per callback | `budget` |
| One bulk read result | at most 4096 bytes | `range` |
| Serialized state | <= 64 KiB per mod, depth <= 8 | `state` |

**Request rule.** A package may declare lower values through the manifest `limits` object (`luau_memory_bytes`, `luau_budget_units`); any value above the policy maximum is `E_LIMIT_EXCEEDS_POLICY`. The host never raises a limit because a package asks. Hosts may ship lower platform maximums; they never ship higher.
Budget units and depth decide faults reproducibly and are the only limits inside the determinism guarantee. **Memory is not:** the quota itself is exact, but the upstream collector paces itself by host time, so a script near the quota can fault in one run and not in another. A `memory` fault therefore **marks the VM non-deterministic**, like a watchdog fault (reporting: below; section 9.2).
**Watchdog rule.** A watchdog fault is host-timing dependent and therefore non-reproducible. It disables the mod like any fault, the diagnostic (`E_MOD_FAULT`, cause `watchdog`) is shown, and the VM is marked **non-deterministic**. A run that contains one is **not replay-verifiable** by contract, and every determinism test (`determinism`, replay-, restore- and rewind-equivalence) must treat a watchdog fault as a **failure**, never a pass. Budget units are sized so a conforming mod never reaches the watchdog.

**Marking and reporting (what is actually implemented).** Three different things:

* **Marking, in the VM and its phase provider (implemented, tested).** A `watchdog` or `memory` fault, and a restore or save that hits the quota (reported as a `state` fault), set `nondeterministic()`.
* **Reporting by the headless runtimes and the CLI (implemented, tested).** The run summaries of the Genesis, Master System and Sega CD mod programs carry the marker, and so do `mod session` and the `mod diff-run` observations. Since SEG-144-T007 the `MOD_REFUSED` lines of a refused restore carry it too (a Genesis startup restore; the Master System and Sega CD state operations that exit before their summary), and so does every scenario's `observed` object in `mod test` on all three platforms, the fresh-process checkpoint resume of Sega CD included (`mod_gameplay_example_test`, `mod_sms_lifecycle_test`, `mod_scd_gameplay_test` force a restore into the memory quota). **Still not carried:** the on-screen messages of the played viewer programs, the one-line `E_MOD_REFUSED` error of `mod diff-run`, and refusals made before a program runs. **So an absent marker there does not show that a failure was deterministic.** Even a present `false` only says no watchdog or memory fault was seen; it does not certify replay (see "Weak tables" in section 9.2).
* **Replay certification (not enforced).** The product has no replay-certification mechanism and nothing decides anything from the marker. "Not replay-verifiable" states what you may conclude from such a run; it is not a check the product performs.

## 5. Host-binding rules

1. **Capability-scoped.** A binding exists only if its capability is granted; otherwise it is absent (calls fault with cause `capability`).
2. **Copy-in/copy-out.** Values crossing the boundary are numbers (integers up to 2^53), strings (at most 4096 bytes per transfer) and, inside the state value, tables of those. No function, thread or userdata crosses.
3. **No pointers or aliasing.** No binding returns a pointer or userdata that aliases guest or runtime memory. Reads return copies; writes are staged by the host ([phases](mod-execution-phases.md) section 4).
4. **Read-only during render.** In the `render` phase every mutating binding (`sega.mem.write`, `sega.input.set`, `sega.audio.send`, hook registration) faults with cause `phase`; only overlay and presentation output bindings work.
5. **Validation.** Every argument is range- and type-checked (space named, offset in range, width legal, value finite, integral where required); NaN, infinity, fractional and negative values where unsigned are required are `range` faults.
6. **No ambient authority.** Scripts get no filesystem, network, process, clock, environment or logging beyond `sega.log`.

## 6. Approval semantics shown to users

| Class | Install sheet states |
|---|---|
| BPS-only | "modifies the game image; no code runs"; identity and source-image digest shown |
| Luau-only | "includes scripts that run while you play; they can change gameplay and draw overlays within the capabilities listed; they are given no file, network, process or environment functions, but the script engine is restricted, **not a security boundary: install only mods you trust**"; consent bound to the exact identity. The launcher's install sheet gives the same trust statement and lists required and optional capabilities, without the CLI's clause on changing gameplay and drawing overlays (it never says a script mod "carries no executable code") |
| native / mixed | "includes native code that can do anything on your computer; install only from a source you trust"; explicit approval of the exact identity |

## 7. What user-facing documentation promises and does not promise

**Provided and tested:** scripts are given no file, network, process, clock or environment functions; guest memory writes stay inside declared, granted ranges; memory and instruction limits are applied; a faulted mod is disabled and the game continues.

**Determinism, the supported contract:** for the same package, build, host and input from the same start, runs of a script that (a) keeps the state that matters in `save()`, (b) uses no weak tables and does not depend on the iteration order of keys that are not numbers or strings, and (c) hits neither the memory quota nor the watchdog, produce the same guest state. A run with a `memory` or `watchdog` fault is outside this contract: it is not replay-verifiable. The VM marks it; not every report carries the mark, and the product does not certify or reject replays (section 4, "Marking and reporting"). **Not supported:** equality across CPU architectures for arbitrary numeric scripts; equality for weak tables, address-ordered iteration or state outside `save()`, which the product does not detect.

**Not promised:** that a Luau-only package is "safe", virus-free or free of engine defects; that a script cannot stall or crash the game on purpose; that native or mixed packages are contained (they are not); that a script's behavior is correct. Documentation MUST use the words "restricted" and "limited", never "sandboxed" or "safe", for Luau.

## 8. Required adversarial test categories (M04-T006 and M11-T003 / SEG-144-T003)

| Category | Rules covered |
|---|---|
| `library-surface`: every disallowed name is absent; every allowed name present and read-only | section 3 whitelist/disallow, read-only libraries |
| `escape-metatable`: string metatable, library mutation, `getmetatable` tricks, `rawset` on protected tables | sandbox isolation |
| `memory-exhaustion`: `string.rep`, table growth, `buffer`, recursion; quota fault; process stays healthy | section 4 memory |
| `cpu-exhaustion`: infinite loops, nested loops, `pcall` around budget exhaustion; fault flag not clearable | section 3 faults, section 4 budget |
| `determinism`: `math.random` golden sequence, absence of time/wall-clock, identical digests on every host, `pairs` canonicalization in state | section 3 determinism |
| `binding-abuse`: ungranted binding, out-of-range/NaN/negative/huge arguments, writes in `render`, userdata smuggling, aliasing attempts | section 5 |
| `bytecode-injection`: bytecode as a payload, bytecode strings fed to absent loaders, non-text source | section 2 |
| `state-integrity`: oversized, cyclic, too-deep, function-bearing state; malformed `load(value)`; `state-completeness` (restore equivalence for the synthetic example) | section 3 state, phases section 6.2 |
| `mod-isolation`: two mods cannot observe each other; a faulted mod is disabled while the other continues | section 3 one VM per mod |
| `diagnostic-hygiene`: errors carry no host paths, pointers or addresses; diagnostics are bounded | section 5, stable classes |
| `compiler-input`: adversarial Luau source (deep nesting, huge literals) against the trusted compiler under its bounds | section 2 compile limits |
| `approval-semantics`: the install flow distinguishes BPS-only, Luau-only (consent) and native/mixed (native approval) | section 1, section 6 |

## 9. Implementation status (F06)

| Rule | Where | Test |
|---|---|---|
| pinned compiler, JIT absent, no network | `third_party/luau` (`PIN.txt`, `SHA256SUMS`) | `luau_build_test` |
| source only; bytecode from the trusted compiler; deterministic digest in the build identity | `luau::compile_mod`, variant component `luau_bytecode` | `luau_host_test`, `mod_luau_test` |
| no package or stored bytecode is loaded unless it matches the digest recorded at build | `luau::verify_compiled`, `Vm::load(CompiledMod)` | `luau_host_test`, `mod_luau_test` |
| whitelist, read-only libraries, string metatable unreachable, per-mod globals | `luau::Vm` | `luau_host_test` (`library-surface`, `mod-isolation`) |
| memory quota, budget units, frame budget, call depth, sticky faults, watchdog | `luau::Vm` | `luau_host_test` (`memory-exhaustion`, `cpu-exhaustion`) |
| deterministic `math.random` | `luau::Vm` | `luau_host_test`, `luau_host_golden_test` |
| leak-free teardown | `Vm::close()` | `luau_host_test` (also under ASan/UBSan in CI) |

The compile limits of section 2.4 are enforced by the bounded compile child (5 s kill, metered C++ allocator ending at 256 MiB; ADR 0294, tests in `mod_luau_test`). Known limits of this implementation: the meter counts C++ heap requests, not process RSS or stack; budget units count VM safepoints, not machine instructions, and C library functions that never reach a safepoint are bounded in memory only: the watchdog is sampled at safepoints and does not interrupt them (section 9.2). These are statements for SEG-144-T003 to attack, not safety claims.

## 9.1 Implementation status (F07)

| Rule | Where | Test |
|---|---|---|
| bindings exist only for declared, supported capabilities; an ungranted one is a sticky `capability` fault | `luau::Vm` with `HostConfig`, `sega_missing` | `luau_api_test` (`binding-abuse`) |
| argument validation (type, NaN, fraction, range, count) = `range`; wrong phase = `phase`; log/overlay rate = `budget`; staged output discarded on any fault | `luau_vm.cpp` bindings | `luau_api_test` |
| copy-in/copy-out only, read-only `sega`, no host handle, bounded and printable diagnostics | `luau_vm.cpp` | `luau_api_test` (`diagnostic-hygiene`) |
| API enumerated in one machine-readable list; declaration file generated from it | `luau::api_entries()`, `mod api` | `mod_luau_api_test` (committed copies cannot drift) |
| static check of declared capabilities and API use | `luau::analyze_mod` in `mod check/pack/build` | `luau_api_test`, `mod_luau_api_test` |
| state value: canonical, bounded, no function/cycle/NaN, strict restore | `Vm::save_state`/`load_state` | `luau_api_test` (`state-integrity`) |
| error taxonomy and per-mod disablement with a stable diagnostic | `luau::run_fixture_session` | `luau_api_test`, `mod_luau_api_test` |
| install sheet per trust class | `mod install` | `mod_luau_api_test` (`approval-semantics`) |
| a verified Luau-only package runs in the played program; the verified artifact is what the VM loads; a fault disables only the mod | `build --luau-package`, `luau_provider.cpp`, launcher executable cache | `mod_luau_executable_test`, `launcher_mod_variant_test` |

Not implemented: the `pairs` lint of section 3 (needs type inference; the Analysis module is not vendored), `sega.mem.*`, `sega.input.*`, `sega.hook`, `sega.state`, `sega.audio.*` (M05/SEG-141/SEG-145), feature detection of optional capabilities by a script.

## 9.2 Adversarial results (SEG-144-T003)

`tests/luau_adversarial_test.cpp` (CTest `luau_adversarial_test`, also under ASan/UBSan in the CI job `luau-sanitizers`) was written to break the rules above. It holds one table of the rules of sections 2 to 7, prints pass or fail per rule, and fails when a rule has neither a case nor a named owning test. Three rules are owned elsewhere: the compile child's 5 s and 256 MiB bounds (`mod_luau_test`), the install sheet (`mod_luau_api_test`) and the scheduler's phase gate for writes, input and audio (`luau_phase_scheduler_test`; the VM itself gates only the render-only and read bindings).

Defects it found, fixed with the suite as their regression test:

| Finding | Effect before the fix | Fix |
|---|---|---|
| `string.format("%*", v)` and string interpolation (`` `{v}` ``) printed `table: 0x<address>` for a table, function or buffer | a host heap address was readable by a script, so a run could depend on it (not deterministic) and a log or diagnostic could carry it | first fix: a `string.format` wrapper, **which was not sufficient** (next row) |
| (independent security review of the first fix, reproduced by this suite) the wrapper decided every argument before the first conversion, so a `__tostring` of an earlier argument could remove a later one's and the address came back, through direct calls, method calls, aliases, interpolation and `pcall`; a `__tostring` added that way was also ignored | the same leak | the wrapper is removed; the address fallback is removed from `luaL_tolstring` itself (local patch 1 to the pinned VM, `third_party/luau/PIN.txt`, ADR 0294 amendment), where the metamethod lookup and the conversion have no script code between them |
| `rawlen` and the `vector` library were removed from the globals but still ran: the compiler turned the calls into fastcalls that do not read the globals | names outside the whitelist were callable | they are added to the compiler's disabled builtins (so is `integer`), and the call is an ordinary "nil value" error (completed by the compiler patch below) |
| (independent validation of the next revision, P1) the disabled-builtin list was **not** a restriction: writing a global named like the method (`create = false`, even in code that never runs) re-enabled the `vector` builtins | the whitelist could be bypassed; the row above claiming the fix was wrong | first: no environment was marked "safe", which cost every fastcall (4x slower math-heavy callbacks, 5x budget units); **replaced** by local patch 2, which makes the compiler honor a disabled `library.method` whatever the script writes; fastcalls are back. The suite checks every builtin of the compiler's own table |
| (second and third validations, P1) source could override the host's compile level: the comments `--!optimize 2` / `--!native`, then (after those were refused) the `@native` function attribute; level 2 folded `vector.create(...)` into a constant | an absent library's value existed again, whatever the VM did | the compile step refuses all three, using the compiler's own two tests (compiler writes its options nowhere else) |
| (second validation, P2) a quota fault while the phase provider looked up callbacks left a provider that registered no phase | the mod silently never ran and no fault was reported | provider creation fails with the fault |
| (independent validation, P1; also present on `main`) near the memory quota, turning a **number** error object into a message after the protected call, or growing the stack while serializing a state, failed with nothing to catch it | an uncaught exception ended the whole host process instead of disabling the mod | the host reads only string error objects from the VM and catches serialization failures; `luau_adversarial_test` sweeps the quota across every host entry point |
| (`luau-stored` fuzz target) the stored compiled form also loaded when written differently (a leading zero in a number, script entries reordered); the bytecode and digest were the same | section 2.5's "only the compiler's own output" was not exact | the loader requires the serializer's exact bytes |
| This policy said bytes >= 0x7F in a source are refused | the reader accepts UTF-8 text (bytes >= 0x80), as tested since F02 | section 2.2 now states the implemented rule |
| (final validation against the revised contract, **blocker**; also present on `main`) in a mod with several scripts, a script kept reading **stale values** of globals another script changed, and ran stock builtins although another script had replaced them | wrong results from valid scripts | imports are cached only for a one-script mod; every global assigned by any script of the mod is declared mutable to the compiler (ADR 0294 amendment) |
| (same validation) a script `__index` could run while the program loaded, outside the instruction budget (mods with imports through script tables) | the budget did not apply to that path | no script code can run during a load: imports are either resolved against the frozen base globals only (one script) or not resolved |
| (same validation) a restore that hit the memory quota was not marked non-deterministic | the mark was missing on one path | a `state` fault caused by the quota marks the VM (which reports carry the mark: section 4) |
| (same validation) the launcher's script sheet listed required capabilities only | optional capabilities, which are also granted, were not shown | the sheet lists both |

### Classification under the revised contract

**Fixed** (the table above): the address leak and its mutation variant; removed builtins reachable through fastcalls or compile directives; the host abort near the quota; the silently dead phase provider; the non-exact stored form. Also: the compile-time `bit32.extract` fold no longer overflows or casts out of range (local patch 3), and the four findings of the final validation (last four rows).

**Accepted residual risks** (known, not fixed; accepted for this delivery by maintainer direction, which is not a claim that they are harmless):

* **A long library call is not preempted.** The watchdog is sampled at safepoints. The first independent validation made one callback of 12 slow `string.find` calls run about 32 s (unoptimized build) and return success, and the same call in a loop ran past 5 minutes. **A script can delay or block the game.** Pattern matching is budgeted; plain searches, `table.concat` and the like are not interrupted. No process or thread isolation is added.
* **Undefined behaviour in the pinned upstream VM** for out-of-range or extreme numbers: float-to-integer casts (a temporary sanitizer exception in six files, plus unsuppressed sites in `lbuiltins.cpp`) and integer overflow and shift sites. No memory access was found to depend on them (source reading and AddressSanitizer-only probes, not a proof). Inventory: [input security](../testing/input-security.md).
* **The engine has had no independent security audit.**

**Unsupported guarantees** (the product does not promise these; two were promised by earlier wording):

* **Same result near the memory quota.** The upstream collector paces itself by host time; identical runs can differ in whether a callback faults. The fault marks the VM non-deterministic (section 4 says where that is reported). A deterministic-collector patch was tried and reverted because it halved the usable quota; the collector is upstream's.
* **Weak tables** make collection observable (12 identical runs gave 12 results) and are **not detected**: such a run is not marked.
* **Iteration order over keys that are not numbers or strings**, **state outside `save()`** (lost on restore or rewind, which also changes collection timing) and **cross-architecture numerics** (host `math` library, NaN signs, out-of-range conversions) can change results and are not detected.

**Accepted reporting limitation (P3, nonblocking).** A targeted confirmation on `f8e2729` (separate AI validator) confirmed the shared-globals, replaced-builtin, load-time `__index` and consent-sheet fixes, and the VM-level restore mark (312 quota refusals, none unmarked). Its result was **NOT CONFIRMED** as a whole because the mark does not reach every report (section 4, "Marking and reporting"). The maintainer accepted that limitation.

**Delivered since** (SEG-144-T007): the non-deterministic marker on restore-refusal reports and in `mod test` results (section 4 lists what still lacks it). **Deferred:** range-checking or upstream fixes for the VM arithmetic and removing the sanitizer exception; considering an inexpensive callback-completion time check (not added now: it would disable honest short callbacks that a busy host merely delayed); Luau callback performance work beyond parity with `main`.

**Blocking defects known at this revision:** none.

**Independent validation (AI agents, not a human audit).** Three separate validation agents designed and ran their own attacks, each reading this suite only afterwards. **All three returned FAIL.** On `03f9d789`: the builtin bypass and the host abort (two P1), the watchdog claim, more undefined behaviour. On `1557bba` (those two reproducers fixed): compile directives and the clock-driven collector (two P1), the silently dead provider and the undisclosed budget change. On `0904c51`: the `@native` attribute, and a regression introduced by the collector patch (two P1), and a "closed" undefined-behaviour row that was reachable through that attribute. Across them no address-derived text was found through the conversion, no escaped exception or crash in about 976,000 VM lifecycles across quotas (second) and 459,000 quotas on the phase provider (third), no non-canonical stored form in about 100,000 mutations, and the vendoring provenance reproduced from the upstream archive. Each finding acted on was reproduced by the implementing agent and added to this suite by it; the suite remains written by the implementing agent. No pass was returned on any of these revisions; they were judged against the earlier, stronger wording. The final validation against the revised contract (section 0) is recorded in the delivery evidence.

**Bounded validation against the revised contract (AI agent, not a human audit), on `7d14dae`: FAIL**, with one blocker (stale values across the scripts of one mod) and three defects: the last four table rows. It found no removed or replaced name that ran stock behaviour (calls generated for every builtin name of the compiler), no difference between fastcalls and ordinary calls on its sampled inputs, no abort or AddressSanitizer report near the memory quota, and exact patch provenance. The four fixes were made afterwards. The suite has regressions for the blocker, the load path and the restore mark, and they fail without the fix (the restore one was written after its fix and checked by removing it); the launcher sheet change has no new test of its text. **No independent validation has returned an unconditional pass on any revision.** The targeted confirmation described under "Accepted reporting limitation" above came after these fixes. This is not an independent human security audit.

These results do not change the wording rule of section 7: Luau scripts are **restricted** and **limited**, never "safe" or "sandboxed".

## 10. Non-goals

Vendoring Luau (SEG-137-T001); claiming Luau-only packages are safe; sandboxing native code; network, filesystem or process APIs for scripts.
