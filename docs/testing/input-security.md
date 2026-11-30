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
* **Coverage-guided** (CI job `hardening`, Linux, Clang, AddressSanitizer and UndefinedBehaviorSanitizer): libFuzzer, a bounded time per target. A crash fails the job and uploads the input.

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

## Findings

| Found by | Finding | Resolution |
|---|---|---|
| `project` | `mod.toml` accepted a `[[source]]` field of another kind (`cpu` on a ROM edit set); the canonical manifest dropped it, so `mod check` refused with only "the packed manifest differs" | refused by name (`E_FIELD_UNKNOWN`); regression cases in `mod_project_test` |
| `luau-state` | UndefinedBehaviorSanitizer: the vendored VM casts a number key such as `1e159` to `int` when it looks the key up. Any script can write such a key | not changed (vendored source stays byte-identical); the cast result is compared with the number before use. That one check is off for the vendored VM only in sanitizer builds. Residual risk: the construct is outside ISO C++ |

## Not covered

* The host C compiler and assembler that compile native mods. A native mod is trusted code (it needs explicit approval); fuzzing the include policy does not contain it.
* The generated game program's runtime, the SDL viewer, the launcher catalog JSON and save-state containers outside the Luau blob (the containers have their own refusal tests).
* CUE/BIN disc loading (file based; covered by its own tests) and Sega CD disc-edit resolution against a disc.
* Coverage-guided time is short. A clean run is not evidence that no defect exists.
