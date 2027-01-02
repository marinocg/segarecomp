# ADR 0435 · Saturn mods together, and edits of the disc

- Status: accepted
- Date: 2027-01-02
- Extends: [0403](0403-saturn-mods-and-the-drawing-list.md), [0328](0328-sega-cd-disc-extent-edits-and-main-m68k-patching.md), [0326](0326-ordered-mod-sets-verified-composition-and-relations.md)

## Context

A Saturn mod could only run beside the game (ADR 0403): a script or native code that reads and changes memory, the pads and the drawing list. A translation is of another kind. It replaces text, fonts and
pictures in the files of the disc, and the game shows them by itself. Players also want it together with a widescreen mod, and only one mod could be on.

## Decision

**Edits of the disc.** A Saturn package may hold `disc-extent-edit` payloads as Sega CD packages do (ADR 0328): a place in a file of the data track, the SHA-256 of the original bytes, and the new bytes, plain or
as a BPS delta. An edit keeps the length, so no file moves and the file system stays as it is. Whole tracks and payloads marked as code for a processor are refused. A package with edits only
needs no script and no capability.

**When they are applied.** `saturn build` verifies every edit against the original disc and writes it into the build's own copy of the data track. The user's image is only read. Everything after that reads the
edited copy, so edited machine code is compiled and edited data is what the program loads. The program knows the edited track by its digest and refuses another.

- A recompilation map names digests of the original disc. The build checks the map against the original first, then replaces each digest whose content an edit changed. The structure of the map stays: where code
  starts, where it is loaded. An edit that breaks it fails the build like a wrong map.
- Without a map the automatic one (ADR 0424) is made from the edited track.
- `status.json` keeps the digest of the original disc, which is the game's identity, and lists the packages in `mods`.

**Several packages.** `--mod-package` and `--mod-identity` may be repeated. Any number of members edit the disc; at most one runs (`E_SET_RUNTIME`). The general relations of ADR 0326 apply
(dependencies, incompatibilities, one version of a mod), and two members never write the same bytes (`E_SET_EDIT_OVERLAP`). Overlaps within one file are found from the manifests alone, so the launcher can refuse
them at once; the build finds all others on the disc.

**In the launcher.** Each installed Saturn mod is turned on and off by itself. What is on together is one variant of the game, with a program, options and saves of its own. Its identity is the SHA-256 of the
original disc and the identities of its members in the order they were added, so the same mods give the same variant again. Its trust class and approval are those of the member that runs. A mod that cannot join
takes the place of the others, and the tab says why. When the mods that are on change, the new variant starts with a copy of the saves of the one before, where it has none. The
library stores the members under a key of their own (`mod_set`); an older launcher ignores it and plays the original game.

## Alternatives

- *Merging packages into one file.* The result would be a package nobody published, and its members could not be updated or removed.
- *Applying edits while the disc is read.* Code is compiled ahead of time, so its edits must be known at build time anyway.
- *Several members that run.* The Saturn host links one provider. The order of callbacks and shared state would need the rules Genesis sets have; no pair of mods needs it yet.

## Consequences

- A combination needs its own build. The object cache keeps it short where only data differs.
- Two translations of one game cannot be on together, as their bytes overlap. That is refused, not merged.
