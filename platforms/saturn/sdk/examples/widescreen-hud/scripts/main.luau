-- Small upright sprites in the top rows belong to the status display of this imagined game.
local TOP, SMALL = 40, 32
local LEFT, RIGHT = 100, 220

function render(frame)
    local get = sega.drawing.get
    -- flags: bit 0 a textured sprite, bit 6 four free corners (the 3D scene)
    local index = sega.drawing.find(0, "flags", 1, 63)
    while index do
        if get(index, "bottom") < TOP and get(index, "bottom") - get(index, "top") < SMALL then
            if get(index, "right") < LEFT then
                sega.drawing.pin(index, "left")
            elseif get(index, "left") > RIGHT then
                sega.drawing.pin(index, "right")
            end
        end
        index = sega.drawing.find(index + 1, "flags", 1, 63)
    end
end
