# ADR 0344: Genesis cartridge bank registers accept only the identity mapping

- Status: Accepted.
- Predecessors: ADR 0097 (idle control registers), ADR 0098 (cartridge SRAM; bank switching stated as a non-goal), ADR 0268 (lock-on).

## 1. Question

An original, DAT-matched 3 MiB image with header-declared 8 KiB odd-lane battery SRAM stops at frame 1 in Compatibility mode
(`unsupported_memory_region` / `unmapped_data_access`). The first access to the `$A130Fx` range is a BYTE write to `$A130F3` of
the value 1. Attribution: stage runtime device routing, owner the Genesis cartridge/mapper register set, mechanism class "register
write with no owner". No title is named by the product change.

## 2. Reference basis

Sega/SSF-style mapper (Plutiedev "SSF2 mapper"; Genesis Plus GX `mapper_ssf2_w`): `$A130F1` is the SRAM control register (owned by
ADR 0098); the odd bytes `$A130F3`-`$A130FF` select which 512 KiB ROM page appears in window `k` (`k` = 1..7, at `$080000 * k`).
At power on window `k` shows page `k`, so the value `k` is the identity mapping. Window 0 is fixed.

## 3. Decision

A BYTE write to a bank register whose value equals the register's own window number is accepted and holds no state: the machine's
linear cartridge mapping (up to 4 MiB) is exactly that mapping. Any other value of a BYTE write stops with
`unsupported_device_access` / `unsupported_cartridge_bank_remap` (new diagnostic 68), nothing mutated. Other widths, even addresses
and reads are unchanged (the existing unmapped-data stop), as is `$A130F1`. The predicate lives in `address_space_contract.h` and is
shared by the translation-time routing gate (which only defers the shape) and the generated runtime (which checks the value). There
is no per-title code, no state, no mapper plugin.

Invariant: image ingest rejects ROMs above the 4 MiB linear window before runtime, so accepting the identity page cannot hide an unmodelled bank; if that size limit is ever lifted, this decision must be revisited.

Real bank remapping (an image larger than the linear window, or a non-identity page) is **not** implemented here; it requires its own
decision with evidence of a title that selects a non-identity page.

## 4. Evidence

`genesis_cartridge_bank_register_generated_test` (synthetic ROMs through the production emit route, strict C11, deterministic): identity
writes to every bank register run on with SRAM and on a cartridge without SRAM; a non-identity value, a value with extra bits, and the
register-indirect form stop with the typed remap diagnostic; width/lane/read shapes keep the unchanged unmapped stop; the `$A130F1`
SRAM behaviour is unaffected. The test stops at `unmapped_data_access` before this change.
