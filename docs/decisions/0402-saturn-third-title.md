# ADR 0402 · What a third Saturn title needed: the order of the blank, processors in step, haze, the way out

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0385 (binding), 0393 (reset), 0395 (the frame change and the lead), 0398 (decision 6), 0401 (`wide`)

## Context

Panzer Dragoon (Japan) is a 3D title that draws 20 pictures a second. It met errors of the machine that the first two titles had hidden. Nothing below is specific to it.

## Decision

1. **The blank ends for the program one line before the picture begins.** The interrupt comes at the start of the last line. The frame buffers
   change places when that line is over, so a program that asks for the change in its interrupt gets it at once. The clearing during the blank is
   decided when the first line of the blank is over. Our interrupt came a line later and the change did not wait: this title flickered and left trails.
2. **That was also why NiGHTS lost sprites.** Its interrupt stopped its own drawing before the end: in one demo scene 115 of 650 lists were cut short, now none is. We had
   said that the console leaves these parts out and that only the hardware renderer shows them. That was wrong: the error was ours.
3. **After a signal from one SH-2 to the other, neither runs more than 32 cycles ahead for 2,048 cycles** (`SAT_NEAR`, `SAT_CLOSE`), instead of 256. Sega's library empties its list
   of work, signals, and adds an entry 226 cycles later; a processor that looked too late saw an unchanged length, and both waited forever. ADR 0395 called every order inside the
   lead one the console could have had. It is not when the processors talk. The first title could stop this way by chance. It costs about 4 % of its time.
4. **A change of the clock takes a tenth of a second**, and the firmware sleeps in standby meanwhile. Standby initializes the free-running timer and the serial interface. Both
   were missing, and an old timer flag then interrupted the firmware forever: leaving a title for the console's own menu showed a black screen.
5. **Code copied from the middle of a source is bound** wherever it runs, also if the source's beginning would lie below the RAM. The firmware starts its menu that way. A map can
   now name the whole menu: the player, the memory manager and the clock, as further derivations of the firmware.
6. **An SH-2's own DMA reads the CD block's data port** and reads and writes the sound area. This title loads its sound data that way.
7. **A rotation's coefficients may choose the line colour, dot by dot** (KTCTL, VDP2 manual 6.4). The title fades its ground and sea into the horizon with it. All three
   renderers do it.
8. **`wide` also names multiplications.** This title compares an object's place with half the screen *times its distance*. A multiplication writes no general register, so
   the rule stays: the register is restored after the one instruction. A plain polygon over the whole width of the picture, a fade or a flash, covers the sides too.
9. **The count of fields goes on across a reset**, so that `--fields` and `--inputs` mean the time since the program was started.

The order of the blank, what standby initializes and the use of coefficients that turn no layer follow the Mednafen reference. None of it is hardware-qualified.

## Consequences

- 33 pictures, from every episode, menu, movie and text, equal the reference's, pixel for pixel. So do the frame buffers drawn from their 26 lists with something in them.
- The digest of the scheduler test changed with the interrupt's line; every step size still gives the same. A test with two processors stops without decision 3.
- Save states made before are refused.
