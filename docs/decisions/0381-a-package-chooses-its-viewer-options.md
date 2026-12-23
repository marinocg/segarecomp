# ADR 0381: A package chooses the viewer options it starts with

Status: accepted

## Context

Dither blending, smooth motion, 3D and the faster processor (ADR 0377 to 0379) are off until the player finds them in the menu. The author of a patch knows which of them the game needs; most players will never look.

## Decision

- `presentation_defaults` of a schema 3 package (`[presentation]` in `mod.toml`) takes five more optional names, each with a closed set of values: `dither_blending`, `processor_speed`, `smooth_motion`, `stereo_3d`, `volume_3d`. Like `widescreen` and `side_style` they are part of the package identity. A package without them keeps its bytes.
- The launcher takes them from the verified package, stores them with the installed record and hands them over as `SEGARECOMP_PATCH_OPTIONS`. An older record is completed at the next launch.
- Order: the player's global settings, then the package, then what the player changed while playing this package. A stated option is saved in this package's profile and never written to the global file; an option that is not stated stays global.
- Anything unknown is refused when the package is made or installed. The viewer applies nothing from a damaged text.

## Consequences

- A package that states an option needs a CLI and launcher with this change.
- A program started without the launcher uses the player's settings, as with `widescreen`.
- The names exist twice, in `presentation_options()` (C++) and in the viewer's table (C). `launcher_mod_variant_test` checks that the viewer knows every one.
