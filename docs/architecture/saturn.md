# Sega Saturn machine outline

Status: design for future platform work. The [SH-2 slice](sh2.md) runs authored
programs without a console. No Saturn boot, frame, audio or game compatibility
has been demonstrated. Source keys refer to the [hardware ledger](../references/sh2.md).

## Native execution boundary

Emit one SH-2 executable image set per build. Give its programs distinct
image IDs even when their guest ranges overlap. Link its translation
units once. Each processor calls the same compiled `sh2_run` with its own
`sh2_state`, active image, deadline, timing history and bus context. An
image ID identifies code, never a CPU. Both processors may select the same
image. Keep each pending slot bound to its original image and PC.

The [two-instance test](../../tests/sh2_native.c) uses two programs at
0x8000 and two explicit shared words. It compares split and grouped calls
and checks a rejected image change. The call order is fixture input.
Saturn scheduling, reset wiring, memory visibility and arbitration remain
separate platform work. Linking two independent outputs would duplicate
the dispatcher and page symbols. This fixture requires no symbol prefix.

## First machine fixture

Choose a Japanese NTSC console profile in 352 mode, nominally 28.6364 MHz for
both SH-2s and the VDPs (**M**, table 1.1). This gives a documented common
clock for deterministic bring-up and a single region for the proposed Japanese
target. The region choice is a project constraint. 352 mode follows CKCHG352,
whereas power-on selects 320 mode. Start **synthetically after firmware** with
that mode already selected, slave and sound CPUs held in reset, deterministic
RTC input, caches disabled, and only project-authored code and data loaded.
Specify entry, vectors, stacks, memory contents and allowed devices in the
fixture. Never infer a real BIOS handoff from those initial values.

First prove independent register files and stack activity, a bounded shared
RAM exchange and a slave release. Verify both polling and interrupt-driven
communication in each direction using the input capture paths in **D** §§5–6.
A 16-bit write to `0x21000000` signals the slave and `0x21800000` the master.
Clock switching returns the slave to reset and requires a separate restart
(**D** §3). Reject clock changes until reset sequencing is tested.

## Ownership and ordering

The partition follows **O** §§2.1–2.3, **M** and **D**. The following assignments
are design decisions.

| Component | State, events and boundaries |
| --- | --- |
| Master and slave | Two independent instances of one SH-2 variant. Each owns architectural state, pending transfer, instruction progress and local time. Each gets its own view of admitted modules. |
| SH7604 integration | Each chip owns a separate cache, on-chip RAM, interrupt controller, FRT, division unit, DMAC, watchdog and remaining internal registers. The board wires external signals. |
| CPU bus | Decode boot ROM, high and low work RAM, aliases, backup RAM and cartridge expansion. Preserve access width, identity of requester, arbitration and visible contents. Keep persistence outside CPU state. |
| SCU | Own bus routing, interrupt status, masking and delivery, DMA transfers and DSP program/data. DMA completion and CPU-visible writes are distinct events. |
| SMPC | Own processor starts, resets, clock commands, controller transactions and guest RTC. Record time inputs for replay. |
| CD Block | Own command progress, sector buffering, transfer requests and interrupt sources. Serve external disc resources after identity validation. Do not execute arbitrary sector bytes. |
| VDP2 | Own video timing, VRAM and colour RAM, bitmap/tile layers, priorities, composition and deterministic frame extraction. |
| VDP1 | Own command traversal, clipping, sprite and textured polygon drawing, drawing completion, framebuffer access and swaps. |
| Sound | Reuse the MC68000 library only after checking the MC68EC000 bus and interrupt contract. The platform owns reset, sound RAM, SCSP registers, PCM, DSP, CD-DA and synchronization. |

Use deterministic guest time on one host thread. Advance to the next observable
boundary, comparing clock domains with integer ratios and carried remainders.
Synchronize on reset edges, register accesses, competing shared-memory operations,
DMA beats, input captures, video events and interrupt sampling. Publish a write
when the bus transaction completes. Recompute affected visibility before another
master uses the result. A host budget stop between a branch and its slot cannot
admit a guest interrupt there. Replaying a fixture with different host budgets
must produce the same ordered bus events, CPU states and stop reason.

Open questions include exact oscillator ratios, contention waits, simultaneous
request priority, cache invalidation timing, interrupt priority at faults and
clock-switch latency. Resolve each with the corresponding chip specification
and a distinguishing trace before admitting dependent workloads. Until then,
stop on unmodelled collisions. A fixed host quantum and the SH-2 library's
minimum instruction counts alone cannot determine board timing.

## Disc and execution authority

Reuse the bounded disc reader and single-extent ISO9660 lookup in `libs/media`
where the layout fits. Parse Saturn system-area metadata, IP.BIN, file load
addresses and CD Block transfers inside the platform. Keep disc identity,
processor role, load events, entry roots and the active mapping in that adapter.
Produce one [ExecutableImageSet](executable-image-contract.md) per processor
(ADR 0126). Include only proven executable ranges. A filename or a successful
directory walk grants no execution authority.

The Sega CD examples give concrete design precedents:

* `platforms/sega-cd/machine/src/modules.cpp` ties a module to disc identity,
  extent, digest, bases and roots. Make those checks Saturn-specific, without
  importing the Sega CD manifest, BIOS recipe or 68000 discovery model.
* `platforms/sega-cd/runtime/scd_overlay.c` tracks writes and view changes,
  revalidates the whole candidate and checks the exact instruction. Use the
  same principle for both CPUs, on-chip and SCU DMA, and loader writes. Select
  exactly one live mapping and compiled PC. A stale continuation, mixed image,
  ambiguous selection or unmatched replacement must stop. Re-entry after
  replacement requires a verified root. No runtime decoding or generation.
* ADR 0363 separates an external disc from declared changed byte ranges.
  Preserve that separation if mods are added. Measure Saturn executable
  discovery independently before adopting any file-first policy.

The two caches do not snoop one another (**D** §7). Shared physical RAM can
differ from what a particular instruction fetch sees. Guard the instruction
view of the selected CPU. Restrict initial fixtures to proven coherent views.
Cache-through aliases, cache-as-RAM and stale instruction lines require explicit
visibility tests before admission. A host buffer comparison alone is insufficient.

## Real boot decision and qualification

Run a comparison using redistributable probes and authorized private inputs
before choosing a real boot path.

| Candidate | Evidence needed to proceed |
| --- | --- |
| AOT of user-supplied BIOS | Bound reachable ROM and copied RAM code for each CPU, exception behavior, required peripherals, build cost and unsupported services. Verify handoff against the same firmware revision without distributing it. |
| Documented native services | Inventory the service ABI, observable side effects and callback ordering. Require independent tests for each used service, explicit stops for missing calls and a maintainable provenance record. |
| Verified post-BIOS profile | Compare both register files, vectors, memory, device state and subsequent service use against authentic handoff. Limit acceptance to the verified software and firmware envelope. |

Compare licensing constraints, coverage, cost of revisions and maintenance.
A firmware choice on another platform supplies no Saturn evidence. Keep BIOS,
SDK and disc material out of source, tests and published evidence.

Qualify licensed public homebrew headlessly and through SDL3 with input and
repeatable frames before commercial investigation. The proposed first target
is **Cotton 2 for Sega Saturn**, excluding ST-V. With authorized media, privately
inventory boot layout, file placement and module replacement, both CPU roles,
BIOS dependencies, SCU and CD Block transactions, VDP1/2 usage and sound startup.
Measure title screen, attract mode and controlled gameplay separately. Follow
[commercial evidence policy](../testing/commercial-games.md). Report only
bounded classifications and milestone results. Recommend a target change only
with evidence. No game-specific code belongs in shared behavior.
