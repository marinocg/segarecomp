# ADR 0374 · SH7604 compilation over certified executable ranges

Proposed. Applies to the [shared SH-2 library](../architecture/sh2.md).
The [Saturn machine](../architecture/saturn.md) remains a separate consumer.

## Decision

Use bounded broad AOT within explicitly identified executable ranges. The
producer supplies ranges, currently from synthetic fixture layout. There is
no automatic discovery of Saturn code. The emitter validates a nonempty
SH-2 image set and complete aligned words, preserves image ID, PC and offset,
and emits native cases in 256-byte pages. A diagnostic case does not count
as an admitted entry. The runtime has no access to the build-time decoder.
A missing entry is evidence for improving producer coverage offline.

| Reuse class | Concrete boundary |
| --- | --- |
| Direct | ADR 0077 image validation and byte projection, core types, C11 translation unit sharder, host compiler policy and existing fast/full test shards |
| Adapter | Later use media disc tracks and ISO9660 through a Saturn loader, viewer surfaces through a frame producer and MC68000 through a sound bus per the M68K reuse boundary |
| Minimal addition | Append SH-2 to CpuVariant and its name printer. Keep the existing 32-bit mapping, identity and verification vocabulary |
| Platform-specific | Module selection, cache visibility, scheduling, interrupt wiring, media protocol and boot policy. Future CLI integration must supply these explicitly |
| Rejected | Z80 16-bit ownership and mutable operand rules, M68K discovery and Genesis ML admission, the retired analysis core (ADR 0096), Sega CD bus addresses, BIOS and epoch recipes |

Like the Z80 sibling, use CPU-specific effects and an independent C11 ABI.
One set per processor, with explicit active image and exact PC, follows
ADRs 0126–0132. The Sega CD module parser validates processor RAM ranges
and digests. Its scd_overlay.c invalidates live candidates on writes and
view changes. Keep those policies local. Saturn needs evidence about
instruction-visible bytes before adopting a similar activation scheme.
File-first inventory (ADR 0363) and patches to disc reads do not prove
code identity. Leave literal pools, jump tables and assets as data.
Never widen admission to an entire disc or a 32-bit address space.

## Reproduction and limits

Run after a dev build on Linux with GCC 14.2.0. The optional measurement
uses one fresh process per row, strict C11 at -O0, four possible page shards
plus a driver. Peak is the children's high-water RSS, not aggregate memory.
Sizes are bytes. Time covers compiling and linking the native probe.

```sh
python3 tools/sh2_measure.py build/dev/tests/sh2_fixture
python3 tests/sh2_native_test.py build/dev/tests/sh2_fixture cc
```

| Image | Range policy | Starts | Entries | C and header | TUs | Seconds | Peak KiB | Executable | Missing |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4096 | Reachable | 2 | 2 | 1175 | 2 | 0.114 | 12800 | 16128 | 1 |
| 4096 | Certified | 256 | 256 | 51658 | 3 | 0.164 | 19880 | 53064 | 0 |
| 4096 | Whole | 2048 | 2048 | 410786 | 5 | 0.869 | 31408 | 340416 | 0 |
| 32768 | Reachable | 2 | 2 | 1175 | 2 | 0.114 | 12800 | 16128 | 1 |
| 32768 | Certified | 2048 | 2048 | 410786 | 5 | 0.766 | 31324 | 340416 | 0 |
| 32768 | Whole | 16384 | 16384 | 3296314 | 5 | 14.191 | 130244 | 2622160 | 0 |

The known graph is an indirect jump and its mandatory slot. The register
input selects byte 32 at runtime. The first eighth is declared executable.
The remainder deliberately contains data indistinguishable from NOPs.
The policies select these known extents directly to isolate emission cost.
This measures neither discovery time nor real game distributions. Repeat
with diverse instructions and privately authorized module sizes before
choosing production bounds. Broaden the range only on executable evidence.

The second command prints the capability JSON after two independent native
builds and replays. Counts describe a 142-form catalog and a 29-form validated
slice. The ratchet requires named forms and replay of the pinned vectors.
Nominal cycle agreement is distinct from hardware timing. No exception
delivery, interrupt, cache, real boot or commercial compatibility is claimed.
