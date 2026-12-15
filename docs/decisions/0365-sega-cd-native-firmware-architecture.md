# ADR 0365: Sega CD native firmware - a project-owned MC68000 firmware image run through the existing BIOS-image profile

- Status: Accepted (SEG-154-T001, milestone SEG-154 checkpoints B01/B02); **section 3.1 (execution mechanism), 3.2 (authoring and toolchain), 3.3 (identity) and 8-10 superseded by ADR 0366** (native C firmware: no firmware image, no MC68000 firmware code). Sections 3.4-3.6 and 4-7 stand as amended there. Related: ADR 0126-0130 (two processors, overlays, scheduling, disc resources, BIOS profiles),
  0142-0145 (BIOS-image profile, sub epoch, sub-side hardware, handoff), 0215 (public CD-service ABI subset), 0257 (static boot images), 0279 (save states),
  0291 / 0318 (native GEMS / Krisalis sound-driver replacements: the precedent for an independently authored replacement of console software).
- Privacy: no BIOS byte, address of a commercial routine, disassembly or trace appears here. The firmware ABI facts come from public documentation (inventory
  `platforms/sega-cd/firmware/abi/inventory.json`, every item with its sources).

## 1. Question

A Sega CD program today needs the user's proprietary BIOS: the BIOS-image profile (contract section 16) executes it generated-native on the main processor and
the sub kernel it copies into PRG RAM is materialized and compiled like any other image. How should Segarecomp replace that firmware with its own, distributable
implementation, without an interpreter, JIT, runtime decoding, a second scheduler or a hidden fallback, and without weakening executable provenance?

## 2. Facts that decide it

1. The BIOS-image profile is already generic over the firmware bytes: it maps *a* verified image at main `$000000`, takes every main exception vector from it,
   verifies the sub's PRG RAM at the runnable epoch against admitted images, and compiles everything by broad AOT. Project-authored fixture firmware images
   (`tools/sega_cd_bios_*_fixture.py`) already boot synthetic discs through `segarecomp sega-cd build --bios` (tests `sega_cd_native_build_test`,
   `sega_cd_services_loader_test`); one of them implements `_CDBIOS` services in project-authored 68K.
2. The firmware's contract with a game is a **CPU-visible ABI**: `JSR` into fixed jump-table slots with arguments in registers and memory, results in registers
   and the carry flag, writable vectors (`_LEVELn`, `_TRAPnn`, usercalls) the game may redirect, interrupt handlers entered through exception frames and left
   through `RTE`, services that must wait for device events in guest time and kernel code that calls the game (usercalls) and is itself interrupted.
3. Every device the firmware operates (Gate Array, CDD, CDC, Word RAM, timer, graphics ASIC, PCM, CD-DA, backup RAM, VDP, Z80, YM2612/PSG) already exists, driven
   by guest register accesses on one deterministic scheduler; save states already serialize all guest RAM and device state.

## 3. Decision

### 3.1 Execution mechanism: guest-side firmware, no new generic mechanism

The native firmware is a **project-owned MC68000 firmware image** (at most 128 KiB, main `$000000`) consisting of vectors, the main bootstrap, the main
service routines and the **sub kernel**, which the main bootstrap copies into sub PRG RAM before releasing the sub (the same placement a BIOS performs). It runs
through the **unchanged BIOS-image profile**:

- every firmware instruction is generated-native code compiled ahead of time from the image (broad AOT of an `immutable_input` image; the sub kernel is the
  verified epoch image), so stack frames, CCR results, `RTS`/`RTE`, interrupt acceptance, masking and nesting are the CPU-owned rules of ADR 0043 - the
  firmware reimplements no exception semantics;
- firmware waits are guest instructions polling or `STOP`ping on device state - genuine guest time on the existing scheduler, never a host loop, a host thread
  or a host clock; a "pending continuation" is ordinary guest state (a return address on the guest stack, a state word in the firmware work area);
- firmware work areas, jump tables and queues live in guest RAM and are therefore already in every snapshot, deterministic under every scheduler partition,
  and restored without replay;
- a game that rewrites a jump-table slot or vector redirects a guest `JMP`; the target runs only if it is a compiled entry of that processor's image set whose
  live bytes match (the ordinary authority checks; a slot table is admitted with guarded opcodes and live operands exactly as today's JMP-slot templates,
  contract section 16). No firmware entry is a native host function, so a modified vector can never reach native code.

**Rejected: native C11 entry points dispatched from generated code** (a firmware-entry table consulted by the dispatcher, the host function reading and
writing the guest register file). It would need a new generic seam in the M68K dispatch (an entry kind that is not compiled guest code), a host-side model of
suspension, interruption and callbacks into guest code, and a separate serialization of host continuation state - three new mechanisms whose only benefit is
authoring convenience. It stays available as a later, separately justified optimization for a measured hot service (none is known).

**Rejected: an extended synthetic post-BIOS profile** (the runtime places IP/SP and answers services in C). It has no CPU-visible firmware at all, so jump-table
redirection, interrupt handlers, usercalls and the security/boot entry would each need runtime special cases.

### 3.2 Authoring and toolchain

- Source: `platforms/sega-cd/firmware/src/`. ABI-exact glue (vectors, jump-table slots, interrupt entry/exit, register preservation and carry results,
  usercall dispatch) is hand-written GNU assembler for MC68000; service bodies (CD drive state machine, CDC reads, backup RAM filesystem, fader, boot loading)
  are freestanding C compiled for `-mcpu=68000` with no C library (the 32-bit multiply/divide helpers are project-written). Nothing is generated from, translated
  from or compared byte-wise with a proprietary firmware.
- The **image is committed** (`platforms/sega-cd/firmware/segarecomp-scd-firmware.bin` and `firmware.json`: version, ABI version, size, SHA-256, toolchain
  versions) so the product builds with no cross toolchain. A CTest rebuilds the image when the pinned toolchain is present and requires a byte-identical result,
  and otherwise reports *skipped* (never passed); public CI installs the toolchain for that test.
- The image is deterministic: no timestamps, fixed link map, fixed section order.

### 3.3 Firmware identity

Every program, cache key, status record, snapshot and launcher record that today names a BIOS SHA-256 carries a discriminated **firmware identity**:

| field | native | original |
| --- | --- | --- |
| `kind` | `native` | `original` |
| `implementation_version` | firmware release (`0.x` until the release gate) | - |
| `abi_version` | inventory ABI version the image implements | - |
| `compatibility_profile` | e.g. `us-model1` (region and model of the guest-visible fields it reproduces) | derived from the verified image when known |
| `hardware_model`, `region`, `timing` | explicit, independent fields (`timing` is `ntsc` while the machine runs an NTSC schedule; PAL is never claimed then) | as configured |
| artifact | size + SHA-256 of the project image | size + SHA-256 of the user's image |

The native image never claims to be a Sega BIOS: its identification fields name Segarecomp; guest-visible compatibility fields (where the inventory shows games
read them) are reproduced only with evidence and are listed per profile. A native program and an original program are different programs; their snapshots
never load into each other (the identity is part of the snapshot binding).

### 3.4 Selection and fallback

`--firmware native|original` (`original` requires `--bios`). Native mode needs no BIOS file anywhere and the generated program carries the project image
(distributable) instead of reading one. There is **no fallback**: a game that reaches an unimplemented service gets a typed firmware stop naming the CPU, entry and
selector (section 3.6); nothing switches to a proprietary BIOS or an emulator. The default stays `original` until the SEG-154 release gate (T013) promotes native.

### 3.5 Static knowledge and provenance

The native bootstrap's placement algorithm is ours and known, so its boot images (sub kernel epoch image, IP/SP placement per header form, jump-table slots) are
a *verified native profile* of the static boot contract (ADR 0257): admitted before the first emission, still byte-guarded per instruction. Static knowledge of the
firmware never implies trust in the disc: disc code keeps exactly today's admission rules (static boot images under their header-form contract, disc extents,
file-first bodies, byte guards). Sectors the firmware reads are delivered by the existing CDD/CDC devices (and DMA), so every delivered block stays attributable
through the existing disc-extent discovery.

### 3.6 Failures

Unimplemented or invalid requests never succeed silently. The firmware distinguishes (a) a documented error result (carry set / error code where the ABI defines
one) and (b) a firmware fault: it writes a fault record (CPU, entry, selector, a parameter class) to its work area and executes an `ILLEGAL` through a firmware-owned
vector that the runtime reports as the typed stop `firmware_unsupported` / `firmware_invalid_request` (the stop classes are defined with the mechanism in T002).

## 4. Provenance process (clean-room separation as actually practiced)

- Research (B01) uses public documentation and open-source headers only, in a separate agent context; it produces the inventory (facts + sources + status).
- Implementation consumes the inventory, the machine contract and project fixtures. It never receives proprietary firmware bytes, disassembly, decompressed sub
  firmware or traces of them.
- Validation (T008) runs project-authored probe programs under authorized original firmware in an independent emulator, locally, and publishes only sanitized
  classifications; expectations are pre-registered and never derived from the implementation under test.
- Limits stated honestly: research and implementation are separate contexts of one project, not separate organizations; this is a documented provenance
  process, **not** a formal clean-room certification.

## 5. Discovering undocumented interfaces

Commercial software may read firmware memory or call internal routines. Method (authorized local runs only, results reduced to classes): run the authentic
firmware build with coverage and access tracing (contract section 16 diagnostics) and classify every game-side read of the firmware ROM/work areas and every
control transfer from game code into firmware addresses that is not an inventoried entry. Each finding becomes an `undocumented` inventory item (address class,
CPU, access shape, the class of software it was observed in) and is implemented as a reusable contract or classified unsupported with a reason. The native
firmware's typed stop on an unknown entry turns the same discovery into a failing, attributable test.

## 6. Capability measurement

`tools/sega_cd_firmware_report.py` validates the inventory and generates the capability report (JSON / Markdown). It refuses `implemented` without a test,
validation without evidence, `reference` validation without reference evidence, and `unsupported` / `not_applicable` without a reason; ABI coverage and game
qualification are reported separately. CTest `sega_cd_firmware_report_test`.

## 7. Future: a standalone ROM

Because the firmware is a real MC68000 image driving documented registers, the architecture could later yield a ROM for other emulators or hardware. That is
**not** a goal: the image is validated only inside Segarecomp's machine model and no claim is made about other environments.

## 8. Implementation notes (SEG-154-T002)

- The mechanism needed **no new generic execution path**: the BIOS-image profile, the static boot contract (a `verified_native` profile keyed on the
  exact committed image) and the existing build fixed point boot a synthetic disc on both processors. The only runtime additions are Sega CD
  platform-local: the `firmware_fault` stop class (a native program's fault-halt addresses come from the image manifest), the embedded image, and the
  firmware identity in reports, `--describe` and `status.json`.
- Main <-> sub boot handshake is firmware-private (COMSTAT0 result, COMCMD0 acknowledgement); both registers are zero when the application starts.
- Bugs found by the first synthetic run and fixed before review: usercall offsets are relative to the jump-offset table's start (inventory), and the
  kernel must return Word RAM to main after loading.

## 9. Implementation notes (SEG-154-T003/T004)

- The kernel's CD layer is bookkeeping over the existing devices: queued DRIVE / CD-ROM requests start from the level-4 process (one per drive
  tick), decoded blocks are taken by the level-5 process, and nothing waits on a host clock. Bounded structures (request queue 4, block ring 6)
  fail with a typed fault instead of dropping a request.
- Where the public sources disagree the firmware follows one reading and the inventory records it as disputed (ROMREADE's second long);
  reference validation (T008) decides.
- First BIOS-free commercial boot attempts (two locally held US titles, sanitized): both discs boot through the native firmware, the IP and SP are
  placed and run, and both first stop at an unimplemented main boot-ROM library entry (controller detection). That library is T007's scope.

## 10. Main-side choices backed by runtime evidence (SEG-154-T007)

The interface sources leave the machine state at IP entry undocumented. Two choices follow from what discs observably require (the generated
run stops otherwise) and are firmware decisions, not copied behaviour:

- The IP is entered with the interrupt mask at 0 (`SR = $2000`): the firmware's V-INT raises the sub's level 2 every frame and startup code
  waits on sub responses without touching SR. A V-INT latched while the boot ran masked is taken at once.
- The Z80 is left out of reset with its bus released, running a two-byte idle program of the firmware's own (`DI; HALT`): a bus request is
  granted only to a Z80 out of reset, and startup code requests the bus before loading its sound driver.
- `$200-$27F` holds ILLEGAL words and the 73-entry library table is pinned at `$280` by the linker (a regression check covers both).

Library routines are written from interface contracts only (registers, work-RAM effects; the research role's contract file), with disputes
resolved toward the bios.def.h register contract and recorded per entry in the inventory.
