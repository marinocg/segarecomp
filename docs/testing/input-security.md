# Untrusted mod inputs: fuzzing and limits (SEG-144-T002)

A `.segapatch` package, a `mod.toml` project, a BPS patch, a mod-set definition and a save state are untrusted input. This page says what is fuzzed, which limits are tested, and what is not covered.

## Targets

`tests/fuzz/fuzz_targets.cpp` holds one table of targets. Each feeds one reader through its public entry point and aborts when a property the product relies on is broken.

| Target | Input | Checked property (besides no crash) |
|---|---|---|
| `archive` | a ZIP archive, under a strict policy | accepted entries have their declared size and stay inside the entry and expansion limits |
| `package` | a whole `.segapatch` (schema 3 and schema 1/2 readers) | every refusal has a class or message; an accepted schema 3 package re-packs to the same manifest and content digest |
| `manifest` | `manifest.json` with an example's payload files | as `package` |
| `project` | `mod.toml` over an in-memory project tree | only relative paths are read; a packed project reads back as the same manifest |
| `bps` | a BPS patch (also with its checksums repaired) | output stays inside the cap; a built patch applies back to its target |
| `rom-edits` | typed ROM edit sets and symbol lists | the image size never changes |
| `guest-asm` | M68K and Z80 injection source | every refusal has a class |
| `native-source` | C11 source (the include policy in front of the host compiler) | an accepted source has no plain include outside the SDK allowlist |
| `set-definition` | mod-set definitions, variant records, version ranges | accepted text is canonical and round-trips |
| `wav` | audio assets | sample views stay inside the input |
| `luau-source` | source into the pinned Luau compiler | a bounded diagnostic or bytecode |
| `luau-stored` | stored compiled scripts | only the compiler's own output loads |
| `luau-state` | the Luau state blob of a save state | an accepted state re-saves canonically; teardown is leak free |
| `headers` | cartridge and disc header readers | no crash |

## Two runners

* **`fuzz_smoke_test`** (CTest, tiers `fast` and `full`, every CI host): `segarecomp_fuzz <repo> smoke` runs each target's seeds and 300 seeded mutations. It is deterministic and short. It also fails when a target's seeds are all refused, so a format change cannot silently leave a target at its first rejection.
* **Coverage-guided** (CI job `hardening`, Linux, Clang, AddressSanitizer and UndefinedBehaviorSanitizer): libFuzzer, a bounded time per target. A crash or any sanitizer report fails the job, which uploads the inputs, the full logs and the reports.

```sh
CC=clang CXX=clang++ cmake -S . -B build/fuzz -G Ninja -DSEGARECOMP_FUZZ=ON -DSEGARECOMP_SANITIZE=ON -DBUILD_TESTING=ON
cmake --build build/fuzz --target segarecomp_libfuzzers
tests/fuzz/run_libfuzzer.sh build/fuzz /tmp/fuzz-work 60          # seconds per target
build/fuzz/tests/fuzz/segarecomp_fuzz "$PWD" replay <target> <crash-file>
```

**Corpus.** No corpus file is committed. Seeds are built by the program: the project's own fabricated SDK examples, packed in memory, and small hand-built inputs. No commercial image, disc, BIOS or derived data is ever used, locally or in CI.

## Limits and the tests that exercise them

| Limit | Test |
|---|---|
| archive 32 MiB (disc packages 513 MiB), entry size, 256 entries, DEFLATE ratio 256, payload counts and per-kind sizes, manifest size | `mod_package_test` |
| unsafe, traversing, upper-case, deep or duplicate paths; links, directory entries, trailing data | `mod_package_test`, `mod_project_test` |
| schema 1/2: bomb, oversized entry and manifest, BPS bounds | `segapatch_package_test` |
| total expansion, declared 4 GiB entry, stream larger than declared, entries sharing data; `mod.toml` size, key count, array length, integer range; legacy archive size and entry count; set definition size and members; BPS target size before allocation | `input_limits_test` |
| Luau source and bytecode sizes, state size and depth, VM limits | `luau_adversarial_test` |

## Sanitizer enforcement

The aim is that a sanitizer finding cannot leave a job green. Both sanitizer jobs (`luau-sanitizers`, GCC; `hardening`, Clang) have three independent stops:

1. **Nonrecovering build** (`SEGARECOMP_SANITIZE`): `-fno-sanitize-recover=undefined,float-cast-overflow`. `float-cast-overflow` is named because GCC does not include it in `undefined`: before this was added the GCC job **did not check float casts at all**.
2. **`halt_on_error=1`, exit status 99**, set by `tests/sanitizer_gate.sh`: ends a recovering build at its first finding too.
3. **Report files.** The gate sets `log_path` and fails when any report exists, whatever the command's status. This catches a finding in a child process whose failure a test expects or ignores. GCC's shared UBSan runtime ignores `log_path` beside ASan (it writes to stderr only), so GCC sanitizer builds link it statically (`-static-libubsan`). `run_libfuzzer.sh` runs every target under the gate and also searches each full log, including a successful one.

**Limits of the gate (shown by the independent validation).** A finding still passes when it happens in a child that was started with a cleared environment or with its own `ASAN_OPTIONS`/`UBSAN_OPTIONS` **and** whose failure the parent ignores, and so does a leak in a child that leaves through `_exit`. No current test or product path was found to start a child that way (`run_process` removes only `SEGARECOMP_*`), but not every test was audited. `run_libfuzzer.sh` names all 14 targets and fails if one is missing.

**Verification (intentional failures, local, GCC 13 and Clang 18; none is committed).** With a throwaway program: signed overflow, an out-of-range float cast, a heap overflow and a leak each failed the gate, both directly and from a forked child with discarded output and ignored status; a clean run passed; a recovering build stopped at its first finding. With one signed overflow temporarily put into the `headers` fuzz target, `run_libfuzzer.sh` exited 1, named the target, printed the file and line and kept the input, while the other 13 targets ran. These checks are not part of the passing suite: repeat them after a toolchain change.

## Sanitizer exception (float casts in the vendored VM): needs maintainer acceptance

`float-cast-overflow` is **off** for six vendored files: `VM/src/lapi.cpp`, `lbuflib.cpp`, `lmathlib.cpp`, `lstrlib.cpp`, `ltable.cpp`, `lvmexecute.cpp` (list: `third_party/luau/CMakeLists.txt`). Every other sanitizer check stays on in them, and this check stays on in the rest of the VM (including `lbuiltins.cpp`), the compiler, the parser, the bytecode builder and all project code. It replaces a first version that switched the check off for the whole vendored target while documenting only the table lookup.

**What is behind it.** Upstream converts script numbers to integers without a range check. Hostile-number probes with the exception removed reported these paths (`lbuiltins.cpp` had about forty more sites; it is no longer reachable, because the host disables the compiler's fastcalls):

| File | Paths reached |
|---|---|
| `ltable.cpp`, `lvmexecute.cpp` | table get/set with a large or non-finite number key (any script; also a save state's keys) |
| `lapi.cpp` (the `luai_num2int` / `luai_num2unsigned` macros of `lnumutils.h`) | integer arguments of most library functions |
| `lstrlib.cpp` | `string.format` (`%d %i %c %x %u %o %X`), `string.pack` |
| `lbuflib.cpp` | `buffer.readbits` / `writebits` offsets |
| `lmathlib.cpp` | `math.noise` |

The list is what the probes and a source search found; it is not proved complete. A site in any other file fails a sanitizer job that executes it.

**Limitations of keeping it.**

* Each of these is undefined behaviour in ISO C++, not only an implementation choice. A compiler may assume the value is in range. This has not been audited site by site.
* In practice x86-64 yields the integer "indefinite" value and AArch64 saturates, so **results of such calls can differ between CPU architectures**: a determinism limit for scripts that use out-of-range numbers.
* The sanitizer jobs cannot report a new float-cast defect in these six files, including one an update of Luau introduces.
* AddressSanitizer-only runs of hostile-number probes (22 scripts here; the independent validation's own probes) reported no memory error. That is evidence for those inputs, not a proof of memory safety.

Fixing it means range-checking the conversions across the six files, a broad fork of the pinned VM; it was not done. **Retaining the exception is the maintainer's decision and is not recorded as accepted.**

## Open sanitizer findings (undefined behaviour in the pinned Luau): not fixed, not suppressed, needs a maintainer decision

Probing with every other UBSan check, here and in the independent validation, found undefined behaviour that no earlier run had executed. **Nothing suppresses these.** A sanitizer job fails if it executes one; the jobs are green because no committed test does, so a green job is not evidence that they are gone. The list is not proved complete.

| File and line (Luau 0.746) | Kind | Script reach | What the value affects (source reading) |
|---|---|---|---|
| `VM/src/lbitlib.cpp` 73, 99, 107, 137 | negation of `INT_MIN` | `bit32.lshift/rshift/arshift/lrotate/rrotate`; `bit32.rshift(1, -2147483648)` is enough | integer result only |
| `VM/src/lbitlib.cpp` 78, 163, 174, 176 | shift count out of range | the same, and `bit32.extract/replace` | integer result only |
| `VM/src/lbitlib.cpp` 152 | `field + width` overflows, passing the range check | `bit32.extract/replace` with huge arguments | integer result only (then the invalid shift above) |
| `VM/src/lbuflib.cpp` 257, 278 | default size `length - offset` overflows | `buffer.copy/fill` with an offset near `INT_MIN` | a size that `isoutofbounds` checks independently (unsigned 64-bit) before the access |
| `VM/src/ltablib.cpp` 307 | `index - 1` overflows | `table.concat` with an index of `INT_MIN` | a wrapped value fails the array bound test; the checked lookup is used |
| `VM/src/ltablib.cpp` 645 | `++i` overflows | `table.find` from index 2147483646 (found by the independent validation) | the next lookup index |
| (closed) `Compiler/src/BuiltinFolding.cpp` 146, 468, 505 and possibly others | casts and shifts while folding constants | only at optimization level 2, which the compile step refuses to be switched to (all three source forms; a first version missed `@native` and this row was then wrong) | not reachable from a package through any form known; not independently re-checked after the last one |
| `Compiler/src/Compiler.cpp` 1479, 1480 | out-of-range float cast | **at compile time**, from source: a constant `bit32.extract` with a huge or non-finite constant | which instruction is emitted |
| `Compiler/src/Compiler.cpp` 1482, 1484 | `field + width` overflow and an invalid shift | the same | the emitted constant; the instruction is never run as a fastcall (see above) |

No memory access was found to depend on these values without a separate check. The compiler may still assume the overflow cannot happen, and optimized builds were not audited. Results can differ between hosts. **The compiler sites are reachable from package source text inside the trusted compile step (the bounded child), so the `luau-source` fuzz target can reach them and turn the `hardening` job red**; that would be this finding, not a new one. Options for the maintainer: patch these sites (a small change in more vendored files, with the same provenance rule), report them upstream and wait for a release, or accept them as a recorded risk.

## Findings

| Found by | Finding | Resolution |
|---|---|---|
| `project` | `mod.toml` accepted a `[[source]]` field of another kind (`cpu` on a ROM edit set); the canonical manifest dropped it, so `mod check` refused with only "the packed manifest differs" | refused by name (`E_FIELD_UNKNOWN`); regression cases in `mod_project_test` |
| `luau-state` | UndefinedBehaviorSanitizer: the vendored VM casts a number key such as `1e159` to `int` when it looks the key up | one instance of the float-cast exception above |
| probes after narrowing the exception, and the independent validation | undefined behaviour in `bit32`, `buffer`, `table` and the compiler | open, table above |
| second and third validations | source could switch on constant folding (header comments, then the `@native` attribute); collector timing comes from the wall clock; a quota fault could leave a phase provider that never ran | all three directive forms refused; collector **open** (a patch was reverted as a regression); provider creation fails (trust policy, section 9.2) |
| independent validation | the `vector` builtin still ran when the script wrote a global named like the method; near the memory quota a number error object (or state serialization) allocated outside any protected call and **ended the host process** (the second also on `main`) | fastcalls are disabled in the VM host; the host no longer converts error objects after the protected call, and serialization failures are caught; regressions in `luau_adversarial_test` (rules 3-disallowed, 4-memory) |
| `luau-stored` (the first 60 s run after the review corrections; shorter earlier runs had not reached it) | the stored compiled form accepted another encoding of the compiler's output (a script length written `0806`; reading the code showed reordered script entries too). The digest is over the parsed scripts, so no different bytecode could load. Present since the loader was written | `load_stored` accepts only the exact bytes the serializer writes; regression cases in `luau_adversarial_test` (rule 2.1) |

## Not covered

* The host C compiler and assembler that compile native mods. A native mod is trusted code (it needs explicit approval); fuzzing the include policy does not contain it.
* The generated game program's runtime, the SDL viewer, the launcher catalog JSON and save-state containers outside the Luau blob (the containers have their own refusal tests).
* CUE/BIN disc loading (file based; covered by its own tests) and Sega CD disc-edit resolution against a disc.
* Coverage-guided time is short. A clean run is not evidence that no defect exists.
