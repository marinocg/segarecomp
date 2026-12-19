# Saturn

The [SH-2 foundation](../../docs/architecture/sh2.md) supports a bounded synthetic
native fixture. The [machine design](../../docs/architecture/saturn.md) starts
with a synthetic post-BIOS profile. The headless runtime runs authored guest programs.
BIOS boot and general game compatibility remain unqualified. The [compilation decision](../../docs/decisions/0375-sh2-image-admission.md)
records the measured scope of static compilation.

See [startup and devices](../../docs/architecture/saturn-startup-and-devices.md)
for the private firmware diagnostic, compiled DSP, controller guest and SDL3 replay.
