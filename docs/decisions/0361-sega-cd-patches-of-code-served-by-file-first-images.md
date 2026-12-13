# ADR 0361: Sega CD patches of code served by file-first images

- Status: Accepted (SEG-148-T015). Amends ADR 0328 (decision 8 and the limit "`--file-first` images are bound at run time and are not evidence") and ADR
  0221/0224 (a file-first image may carry a binding restriction).

## 1. Question

A game that loads stage program files through its own loader into Word RAM is served by file-first images: the build compiles each file's instruction bodies
with no guest base, and the running program binds them to the bytes it finds. No disc extent proves where such a file runs, so `mod disc-build` refused
every patch of it (`not_disc_proven`), however small and in place.

## 2. What is and is not proven, and when

Three statements, never to be read as one another:

| | statement | who establishes it |
|---|---|---|
| (a) | the file compiled: bytes of a file of the disc were compiled into bodies | the build |
| (b) | that image is bound only on the declared processor, with byte 0 at the declared base | the running program (and a state restore) |
| (c) | the patched instruction executes in the intended context | **nothing in this route**: only a run that reaches it shows it |

(a) alone does not make a patch eligible in ADR 0328's sense of "runs at this address on the main CPU", and is not proof of it: it admits the build. (b) is what enforces the declaration. (c) is not
established: the patched bytes may be data that happens to decode, code the game never runs, or a copy of a file the game never loads. Every body verifies its bytes at the actual PC, so whatever
does run is the compiled form of the live bytes.

## 3. Decision

A declared patch is **admitted** through this route (to be restricted as in 5, not proven to run) only when all of these hold:

1. it is a `disc-extent-edit` with `iso_file`, `code_cpu` `main` and `load_address`, and `disc-build` was given `--file-first`;
2. no extent the build proved for the main CPU overlaps the patched range (a proof elsewhere contradicts the declaration), and, as before, none for the sub;
3. the base it implies (`load_address` minus the offset in the file) is even and the patched range lies in main executable RAM (Word RAM `$200000-$23FFFF`
   or work RAM `$FF0000-$FFFFFF`); one base per file;
4. the build of the original disc states a compiled image of exactly that file with the digest of its original bytes, and the build of the patched disc one
   with the digest of the patched bytes (`disc_sources.files`);
5. the patched program is built with the restriction `--file-first-bind`: that image may be bound **only by the main processor and only at that base**. Any
   other processor or base is the typed refusal `patch_binding` (a stop `entry_not_compiled`); the restriction is part of the program identity, and a saved state whose binding breaks it is not restored
   (`scd_dynamic_binding_permitted`, asked by both the search and the restore).

What runs is always guarded by the live bytes, as for every file-first body, so nothing unverified runs and nothing stale: a patched instruction the image has
no body for is `body_not_compiled`, bytes that differ are `instruction_differs`, both typed stops. A wrong `load_address` is found by the build of the patched
disc when a pass reaches the file (the pass then proves it elsewhere and the build is refused) and otherwise by the running program's typed stop.

The Vanilla program and its identity are unchanged: it is asked only to state the files (`--file-first-witness`, report only). Sub-CPU, Z80, layout-changing
and data-over-proven-code refusals are unchanged. Injected `guest-asm` blocks do not use this route (they name no file).

## 4. Limits

- One build takes at most 256 files by name (a game with one program per stage names over seventy); `disc-build` refuses more with `E_DISC_BUILD`.
- The evidence is statement (a) only: not that the patched bytes are code, or that the game loads the file, or that it uses this copy of it: if the game reads
  another file with the old bytes, it runs that file. A patch of data that decodes is admitted and changes nothing that runs.
- A patch whose flow has no body (for example one that introduces an illegal instruction) is admitted only when the bounded build never reaches the module; the running program then stops, typed
  (`body_not_compiled` or `instruction_differs`). A build that reaches it proves the bytes by a disc extent instead, and the two builds then disagree and the patch is refused.
- A file of which no compiled image holds the bytes (larger than 512 KiB or the `--file-first-max-bytes` limit, no structure, over budget) is not eligible by
  this route; only a disc extent can then prove the patch. A file larger than 512 KiB is not even asked about.
- The witness of rule 4 matches length and digest, not the position: a file with a byte-identical twin is eligible through the one image compiled for both
  (identical bytes compile identically). The binding restriction is placed by position, so if the PATCHED bytes equal an earlier file's, no image is compiled
  at the patched file's position and the patched build is refused. If they equal a later file's, the one image is compiled at the patched position and its restriction covers that twin's bytes too:
  a game that runs the twin elsewhere gets the typed stop, never another program.
- Both builds must prove a patch the same way: when a disc extent proves it in the original build, the patched build is not asked about the file, and it is
  refused if no extent proves the patched bytes there.
- The restriction covers the whole file: a game that also runs parts of it on the sub CPU or at a second base stops with the typed refusal.
- A data edit of a file-first file is still judged only against proven extents (ADR 0328's limit is unchanged).

## 5. Evidence

Project-authored disc with an ISO9660 volume (`tools/sega_cd_bios_loader_fixture.py`, case `main_file`): `tests/mod_disc_code_test.py` (patched behaviour at
run time, main binding at the declared base, a file no pass executed, refusals, unchanged Vanilla identity, data that compiles, a flow with no body, identical files, 256 named files),
`tests/sega_cd_dynamic_binding_test.c` (sub and wrong-base refusals, another module at the same address, the restore rule), `tests/mod_disc_eligibility_test.cpp` (static and dynamic evidence that
overrules the file image). No commercial disc, BIOS or derived byte.
