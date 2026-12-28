# ADR 0415 · Luau packages and Saturn mods in the official catalog

- Status: accepted
- Date: 2026-12-28
- Amends: ADR 0351 (an entry is trusted native source or data-only), 0404 (what format 4 reads)
- Builds on: ADR 0403 (Saturn mods)

## Context

A Saturn mod could be installed only from a file. The official catalog could not offer one: the launcher compared a Saturn game as a cartridge image, treated its BIOS as missing, refused the platform, and had no way to
say that a package holds scripts. Every official Saturn mod so far is a Luau script.

## Decision

1. **A third trust class, `trusted-luau-source`.** Only for a schema 3 entry, with `executable_code: true`, and `native_abi` absent or null. A script is code: the page and the approval sheet say so.
2. **From format 4 on.** A reader of format 4 leaves out an entry it cannot read, so an earlier release shows the rest of the list. Formats 1 to 3 refuse the whole document on an unknown value and must never carry one.
3. **The package must agree.** After the download, a package that is not a Luau package is refused for such an entry, and a Luau package for any other. Nothing else about the download changes.
4. **A Saturn game is matched by its disc identity,** the digest of its data track that the library already keeps. Another revision, or a cartridge with the same digest, never matches.
5. **The BIOS does not decide the match.** Preparing a Saturn game asks for its one BIOS image, and the approval sheet refuses a package made for another.
6. **Capabilities** are checked against the Saturn adapter table; there is no separate list of what its generated programs serve.

## Alternatives

- **List scripts as native source.** The page would then describe code that is not there, and the check of the package would have to be weakened.
- **A format 5.** Format 4 was made so that a new kind of entry does not need one.

## Consequences

- An official Saturn mod appears on the Mods page, on the game's Mods tab and as *Mod available*, and installs like the others.
- Earlier releases do not show it. Its file can still be installed by hand.
- The class is not tied to Saturn: a Luau package for another console can be listed the same way.
- The **Add game** review still offers mods for Genesis games only, and **Check a game file** reads cartridges only.

## Evidence

`launcher_catalog_test` (accepted in format 4, refused in 2 and 3, a fabricated ABI or class, matching, a package of another class) and `launcher_saturn_gui_mods_test` (offered for the right disc only, installed from the
catalog, approved).
