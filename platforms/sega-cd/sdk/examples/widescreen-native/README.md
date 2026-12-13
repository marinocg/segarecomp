# Sega CD widescreen example, native C11 (experimental)

An ABI 2 minor 7 provider (`src/main.c`, ADR 0358) that authors widescreen presentation for the project-authored test disc `mod_widescreen` through the shared Genesis VDP presentation
adapter: a plane A scenery window around the picture, the view placed at the host's margin (`view_left`) with its HUD and virtual sprite bound to it (`view_bound`), an overlay HUD rectangle
and one authored virtual sprite. The HUD colour comes from one word of main Word RAM read through `frame.word_ram` (the frame-coherent copy taken at the vertical-blank onset); when that
Word RAM is not the main processor's at the frame's end (a graphics-ASIC / stamp scene) the provider declines the frame and it is presented natively.

Native presentation only; there is no Luau binding for it yet. `tests/mod_scd_widescreen_test.py` builds and runs it headlessly (`--mod-margin`). A native provider is trusted code, not a sandbox.
