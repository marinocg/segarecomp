# ADR 0284: Luau trust policy

- Status: accepted (SEG-133-T005, combined delivery F01). Normative text: [luau-trust-policy.md](../architecture/luau-trust-policy.md).
- Related: ADR 0267 (native trust), 0281, 0282, 0283.

## Decision

1. Trust classes: BPS-only (data), Luau-only, native; a mixed package is native. Approval: no code approval, informed consent to the exact identity, native approval to the exact identity.
2. Source only is packaged; bytecode comes only from the pinned trusted compiler at build; no bytecode is accepted or loaded at runtime; JIT is not built.
3. One VM per mod; a named library whitelist; no `os`, `io`, `debug`, `require`, dynamic loaders or coroutines in v1; deterministic stateless `math.random`; the VM is rebuilt on restore and its state is one serialized value.
4. Concrete limits: 4 MiB memory, 100000 budget units per callback, 400000 per frame, 200 call depth, a wall-time watchdog as a host-hang backstop only (a watchdog fault marks the session non-deterministic and fails determinism tests, never counts as success); packages may request less, never more.
5. Bindings are capability-scoped, copy-in/copy-out, never alias memory and are read-only during render.
6. Safety is claimed only for what adversarial tests demonstrate; documentation says "restricted", never "safe".

## Consequences

SEG-137 implements the VM against these rules; SEG-144-T003 turns each rule into a named test. Rejected alternatives: trusting Luau's sandbox alone; accepting package bytecode; allowing coroutines and `os.clock` (determinism and budget complications).

## Amendment (2026-11-30, SEG-144 F26): the contract is trusted game mods, not hostile code

* **Decision (maintainer direction).** Luau is a restricted scripting environment for **trusted** game mods: consent per exact package, no filesystem, network, process or environment functions, capability-checked guest access, practical budgets and quotas, a best-effort watchdog. It is not a security boundary against hostile code; native mods stay unrestricted and approved. The three trust classes are unchanged; no new permission, approval or isolation mechanism is added. Determinism is promised only inside the tested contract (policy section 7).
* **Why.** Segarecomp is a static recompiler with mods, and already ships approved native code. Security and determinism review of F26 showed that closing every upstream engine defect, preempting library calls or making the collector deterministic would need broad changes to the pinned engine or new isolation architecture, at a cost in performance and simplicity out of proportion to a trusted-mod feature.
* **Release blockers** are limited to: demonstrated memory corruption, host crashes in ordinary supported use, guest access outside capabilities, reachable prohibited host facilities, and compiler defects producing wrong output or passing the restricted surface. Everything else upstream is recorded and followed up.
* **Consequences.** Earlier wording that implied more containment or determinism is superseded (policy sections 0, 4, 6, 7, 9.2); the install sheets say that the engine is not a security boundary; findings made under the old wording are kept and classified as fixed, accepted risk, unsupported guarantee or deferred.
* **Marker reporting (accepted limitation, P3).** Marking a `watchdog` or `memory` fault (including a quota-hit restore) in the VM and phase provider is implemented. Reporting is incomplete: some restore-refusal reports and `mod test` results omit the marker; those refused restores exit nonzero. The product enforces no replay certification. Where this ADR (or ADR 0282 / the decision list above) says a fault "marks the session", read it with this limit (trust policy section 4). Follow-up: SEG-144-T007.
