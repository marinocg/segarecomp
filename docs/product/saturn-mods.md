# Saturn mods (experimental)

Luau scripts and native C11 providers for your own Saturn disc: read and change the game's memory, its controls and the sprites and polygons of the picture
([ADR 0403](../decisions/0403-saturn-mods-and-the-drawing-list.md)). The general rules of mod projects are in [Mod projects](mod-projects.md), of scripts in
[Luau scripting](luau-scripting.md). **Neither a script nor native code is behind a security boundary.** Install only mods you trust.

## Playing one

Add the game to the launcher as usual and open its **Mods** tab. Press **Install** on an official mod made for your disc (they are also on the **Mods** page), or choose a `.segapatch` file of your own. A mod is made for one exact disc and BIOS and is refused for another. It becomes a program of its own:
the original stays, and each has its own saves.

Several mods can be on at once: turn each one on or off on the **Mods** tab. Any number that only change files of the disc (a translation, for example) work together with one that runs while you play (widescreen, for
example), as long as no two of them change the same place. If a mod cannot join the ones that are on, it takes their place, and the tab says why. Segarecomp builds one program for each combination. A new
combination starts with a copy of the saves of what was on before.

A mod that changes the drawing needs the **hardware** renderer. Such a mod normally starts with it, and with the widescreen it was made for. Your own choice in **Video & Display** or with F2 wins; with
the software renderer the game shows its original picture and the mod's scripts run on.

## Making one

```sh
segarecomp mod init my-mod --platform saturn --id my-mod
segarecomp saturn identify --disc game.chd          # the disc_identity of [target]
segarecomp mod pack my-mod --out my-mod.segapatch   # prints the package_identity
segarecomp saturn build --disc game.chd --firmware bios.bin --map game.map.json --output work \
  --mod-package my-mod.segapatch --mod-identity <package_identity>
```

The `sha256s` of `[bios]` are the BIOS images it works with; the launcher requires the one of the game's recompilation map.

Repeat `--mod-package` and `--mod-identity` for several mods ([below](#files-of-the-disc)).

| Capability | What it allows |
|---|---|
| `memory.read.sh2.high_ram`, `memory.write.sh2.high_ram` | the 1 MiB at `0x06000000`, in declared `[[memory]]` ranges; offsets count from its start; big-endian |
| `memory.read.sh2.low_ram`, `memory.write.sh2.low_ram` | the 1 MiB at `0x00200000`, the same way |
| `input.read`, `input.intercept` | the pads of ports 1 and 2 (`SEGA_SATURN_BUTTON_*` of [the header](../../platforms/saturn/sdk/segarecomp_mod_saturn.h)) |
| `drawing.read` | the picture's sprites and polygons, in the order they are drawn |
| `drawing.edit` | hide, move, pin to an edge of the window, or draw an image instead |
| `disc.change` | which disc of the game is in the drive, and another one in its place |
| `state.mod` | a state of its own, kept in save states and rewind; native code that writes memory or intercepts the pads must declare it |
| `host.log` | lines on stderr |

### The drawing list

In `render`, `sega.drawing.count()` is the number of entries and `sega.drawing.get(i, field)` one number of an entry. `sega.drawing.find(from, field, low, high)` looks for the next one,
much faster than a loop. The count is 0 while the game shows the same list again; the edits of that list stay.

```lua
-- Digits of the score, known by where their textures lie in video memory, go to the right edge.
function render(frame)
    local i = sega.drawing.find(0, "source", 0x28180, 0x288ff)
    while i do
        sega.drawing.pin(i, "right")
        i = sega.drawing.find(i + 1, "source", 0x28180, 0x288ff)
    end
end
```

- `pin(i, "left" | "right")`: in widescreen the sprite keeps its distance to that edge. In 4:3 nothing moves.
- `image(i, "images/new.rgba")`: an image of the package over the sprite's corners, at any resolution. Declare it as an `asset` source with `asset_class = "image"`. Dots with an alpha below 128 are left
  out; the game's own transparency and shading apply to it.
- `hide(i)`, `move(i, dx, dy)`.

Many games load textures to other places in each stage, or change a sprite's address between pictures. Test a rule everywhere the display appears. To find one, log
`source`, `mode` and the corners of the entries near the place you see them.

### A game on several discs

A recompilation map can name all discs of a game; the program then holds all of them ([ADR 0433](../decisions/0433-a-saturn-game-on-several-discs.md)).
`sega.disc.number()` is the disc in the drive, `sega.disc.count()` how many there are. `sega.disc.change(n)` switches the console off, puts disc *n* in and switches it on
again. Backup RAM and the script's own variables stay, so a script can see that the game asks for the next disc, change it, and go on from the save:

```lua
function frame_end(frame)
    if asks_for_disc(2) then sega.disc.change(2) end
end
```

### Files of the disc

`disc-extent-edit` sources change bytes of files on the first disc ([ADR 0435](../decisions/0435-saturn-mods-together-and-disc-edits.md)). A package with nothing else needs no script and no capability:

```toml
[[source]]
kind = "disc-extent-edit"
path = "disc/text.bps"
target = 0                      # the data track
iso_file = "/GAME.BIN;1"
start = 0                       # a place in that file
length = 131212                 # the original bytes the edit replaces
original_sha256 = "<sha256 of these bytes>"
replacement = "bps"             # a BPS delta of them; without this line the file holds the new bytes
```

The new bytes are as many as the old ones, so no file moves. The build refuses the package unless the original bytes are exactly the ones named, and never changes your disc image: the edits go into the copy inside
the game's build folder. Changed machine code is compiled like the original. It must still start where the recompilation map says code starts.

Some rules for a set of Saturn mods, besides the general ones of [mod sets](mod-sets.md): at most one member runs (`luau-source` or `native-c11`, `E_SET_RUNTIME`), and no two edit the same bytes
(`E_SET_EDIT_OVERLAP`).

`[presentation]` states what the mod starts with: `widescreen = "enhanced_gameplay"` and `renderer = "hardware"`.

Examples: [`gameplay`](../../platforms/saturn/sdk/examples/gameplay/README.md) (memory, input, state, images) and its [native twin](../../platforms/saturn/sdk/examples/gameplay-native/README.md),
and [`widescreen-hud`](../../platforms/saturn/sdk/examples/widescreen-hud/README.md).

## Not available

Function hooks, whole tracks, two mods with scripts or native code at once, backgrounds, video registers and sound. `mod run`, `mod variant` and `mod set build` do not take a Saturn package; use `saturn build`.
