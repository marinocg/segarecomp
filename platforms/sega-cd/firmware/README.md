# Segarecomp Sega CD firmware (SEG-154)

An independently authored replacement for the Sega CD / Mega-CD BIOS, executed generated-native through the existing BIOS-image profile
(ADR 0365). **Status: research only (SEG-154-T001).** No firmware behaviour is implemented yet; `--firmware native` does not exist yet.

- `abi/inventory.json`: the firmware ABI inventory (entry points, jump-table slots, selectors of `_CDBIOS`, `_CDBOOT`, `_BURAM`, work areas, boot
  header, backup RAM format), each item with its public sources and its documentation / implementation / validation status.
- `tools/sega_cd_firmware_report.py check|report`: validates the inventory and produces the capability report (JSON or Markdown). It refuses to count
  a service as implemented without a test, or as validated without evidence.

Provenance: public documentation and open-source headers only; no BIOS image, disassembly, decompressed firmware or trace is an input. See ADR 0365
section 4 for the process and its limits (not a formal clean-room certification).
