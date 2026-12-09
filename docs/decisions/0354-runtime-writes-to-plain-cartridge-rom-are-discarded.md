# ADR 0354: Runtime writes to plain cartridge ROM are discarded, as on the hardware

- Status: Accepted (SEG-153-T079). Amends the runtime half of the `rom_write_prohibited` rule (genesis-generalized-startup-runtime-bridge contract,
  diagnostic 26) and the "a write there is the ordinary ROM-write stop" sentences of ADR 0098 (hidden SRAM extent, cartridges without a supported SRAM
  descriptor). Build-time classification of constant absolute operands is unchanged.
- Operator decision: hardware behaviour is the reference ("if that's the behaviour of a real Genesis then that's ok").

## 1. Question

The generated runtime stopped every data write in the cartridge window ($000000-$3FFFFF) that no declared owner answered, with `unsupported_memory_region` /
`rom_write_prohibited`. The rule was fail-closed by design: a store into ROM was treated as evidence of a recompiler defect. ADR 0270 already recorded that
"a ROM write ... that stops the program may differ from hardware".

The Lion King (USA, Europe, Japan) stops at its level 1 -> level 2 transition this way. A palette-clear routine sets the VDP CRAM write address with an
absolute store and then writes 64 words through an address register it does not load itself. The scene-change handler that calls it runs from the main-loop
dispatcher, where that register is a pointer into cartridge ROM (it is used as a data pointer by the level loop). The original program therefore writes
into ROM, and the game continues on hardware because those writes do nothing.

## 2. Hardware fact

The cartridge window has no write path except the devices a cartridge adds (SRAM/EEPROM, mappers). A MC68000 bus write to plain ROM is ignored by the
cartridge. Directly citable public reference: Genesis Plus GX (`core/cart_hw/md_cart.c`, default cartridge mapping, banks $00-$3F, at commit `2499cd3`),
which routes every write to the cartridge ROM to `m68k_unused_8_w` / `m68k_unused_16_w` (`core/mem68k.c`), handlers that only log. The Sega CD product of
this repository already discards and counts writes to an ignored area under the same reasoning (ADR 0260).

## 3. Decision

1. A runtime (computed-address) data or stack write lying wholly in $000000-$3FFFFF that is not answered by an earlier owner (header-declared SRAM or EEPROM per ADR 0098/0136,
   whose own typed stops are unchanged) is **discarded**: no state changes, execution continues. A declared owner answers every access that
   overlaps its extent, including a word or long that starts below $200000 (the width-aware ADR 0098 classifier decides), so such an access
   keeps its typed device stop and is never discarded as a ROM write.
2. The earlier checks keep their order and their typed stops: a non-24-bit effective address, an odd word/long address, an unsupported SRAM layout or an
   invalid SRAM/EEPROM access still stop exactly as before. A long write that straddles the end of the window ($3FFFFE) keeps the fail-closed
   `rom_write_prohibited` stop. A failed access remains atomic. Exception frames are unaffected (their stack extent is validated against work RAM).
3. Each discard increments `GenesisRuntime.rom_writes_discarded`, reported as `rom_writes_discarded` in `RUNTIME_NOTES` (printed when it is non-zero). The
   counter is diagnostic only: guest semantics never read it and it is not part of any serialization (save states, rewind).
4. A runtime read of the cartridge window that reaches the router without an owner is unchanged (`internal_dispatch_inconsistency`); so is an instruction that
   reads its operand before writing it (for example CLR, which reads first on the MC68000) when that read has no owner. When the address lies in an
   owned (proven) cartridge-data region (ADR 0006), the read succeeds and the write is now discarded, which is what the hardware does.
5. **Strict policy (diagnosis and qualification).** `SEGARECOMP_GENESIS_ROM_WRITES=strict` (case-insensitive; or the host API
   `genesis_runtime_set_rom_write_strict`), chosen once before the first guest step like `SEGARECOMP_GENESIS_HINT=strict`, restores the
   pre-ADR-0354 behaviour: every such write stops fail-closed with `unsupported_memory_region` / `rom_write_prohibited` and its usual
   stop provenance (the instruction that made the write, in the private full report). Unset or any other value is the default hardware
   behaviour. The policy is a run configuration: it changes no emitted code and is never serialized. The variable is read once per run
   by `genesis_runtime_configure_run` under its own marker (`rom_write_policy_configured`, never serialized), independently of the region, so
   an explicit host region selection never disables it; `strict` only enables the policy (it overrides a host's earlier non-strict choice, and
   any other value leaves the host's choice or the default). A state restored within the run keeps the live policy. The variable is also
   inherited by the build-time materialization pass of `segarecomp build`, whose observation then stops at such a write: export it only for a
   diagnostic run, not around a build. Use it when a run reports a
   non-zero `rom_writes_discarded` and the cause must be found: an original-program write (as in The Lion King), a recompiler defect
   producing a wrong pointer, or undeclared cartridge hardware.
6. Build-time classification is unchanged: a constant absolute operand that stores into the image is still rejected statically (`rom_write_prohibited`,
   frontend/address-space resolution). Widening it is a separate decision if a title needs it.

## 4. Consequences

- Cartridge hardware the image does not declare (SRAM/EEPROM without a header declaration, J-Cart-style ports, an undeclared lock-on SRAM) is no longer
  stopped at its first write: the write vanishes, and the first stop, if any, is a later read reported as `internal_dispatch_inconsistency` (or nothing
  stops when the ROM covers that address). A non-zero `rom_writes_discarded` is the signal to look for undeclared cartridge hardware.
- The fail-closed signal for a wrong pointer into ROM becomes a counter. A recompiler defect that produced such a pointer would no longer stop the program by
  itself; `RUNTIME_NOTES.rom_writes_discarded` makes it visible in every report, and the strict policy (§3.5) turns it back into a
  stop with provenance on demand. A non-zero count alone is not a defect signal (original programs can write into ROM).
- Tests that used a ROM write as their failing write now use the unmapped $800000 window (`genesis_startup_runtime_c4_test` failure-ordering harnesses);
  `genesis_cartridge_sram_generated_test` and `genesis_lock_on_cartridge_test` assert the discard (neither SRAM nor ROM nor the empty lock-on slot changes).
- No per-title code, no discovery or emitter change.
