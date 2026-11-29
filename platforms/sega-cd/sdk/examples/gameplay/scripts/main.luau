-- Sega CD gameplay example (SEG-148-T012). While C is held the game sees Right instead of C, and its speed byte is 3.
-- Together with the disc edit (step 1 -> 2) a boosted frame moves 3 * 2 = 6.
local C, RIGHT = 0x20, 0x08
local SPEED = 0xC104      -- main work RAM
local POSITION = 0xC102
local running = false     -- C is held in this frame
local wrote = false       -- the speed byte currently holds the boost
local boosted = 0         -- boosted frames so far (mod state)

function input(frame: number)
  local pad = sega.input.get(1)
  running = bit32.band(pad, C) ~= 0
  if running then
    sega.input.set(1, bit32.bor(bit32.band(pad, bit32.bnot(C)), RIGHT))
  end
end

function post_input(frame: number)
  if running then
    sega.mem.write("main.work_ram", SPEED, 1, 3)
    wrote = true
    boosted += 1
  elseif wrote then
    sega.mem.write("main.work_ram", SPEED, 1, 1)
    wrote = false
  end
end

function render(frame: number)
  if frame == 40 then
    sega.log(`frame {frame}: position {sega.frame.work_ram(POSITION, 2)}, boosted frames {boosted}`)
  end
end

function save()
  return { boosted = boosted, wrote = wrote }
end

function load(value)
  boosted = value.boosted
  wrote = value.wrote
end
