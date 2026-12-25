-- Holds the A button, counts the fields into the game's own memory, and paints every sprite red
-- with the hardware renderer. The count is the mod's state: it follows save states and rewind.
local RAM, WORD = "sh2.low_ram", 983040
local A = 0x400
local fields = 0

function input(frame)
    sega.input.set(1, A)
end

function post_input(frame)
    fields = fields + 1
    sega.mem.write(RAM, WORD, 4, 0x5a000000 + fields * 256 + sega.input.get(1) / 1024)
end

function frame_end(frame)
    if frame == 1 then
        sega.log(string.format("read %x", sega.mem.read(RAM, WORD, 4)))
    end
end

function render(frame)
    for i = 0, sega.drawing.count() - 1 do
        sega.drawing.image(i, "images/dot.rgba")
    end
end

function save()
    return fields
end

function load(value)
    fields = value
end
