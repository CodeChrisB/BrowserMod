-- "Stand still while browsing": walking is blocked only while the browser is open and the switch is on.
local T = require("vise_test")
local BLOCKED, WALK = "PAD::DISABLE_CONTROL_ACTION", vise.joaat("INPUT_MOVE_LR")

local function walk_blocked(control: number?): boolean
    T.reset()
    T.fake("PLAYER::PLAYER_PED_ID", "h", 1)
    T.fake("MOBILE::_GET_MOBILE_PHONE_STATE_FOR_PED", "i32", 9)
    T.wait(50)
    for _, c in T.calls(BLOCKED) do
        for _, a in (c.args or c) do if a == (control or WALK) then return true end end
    end
    return false
end

T.test("stand still while browsing", function()
    walk_blocked()
    T.wait(6000)
    vise.events.emit("browser_still", { on = true })
    T.wait(100)
    T.equal(walk_blocked(), false) -- closed
    vise.events.emit("fake_tap", {})
    T.wait(500)
    T.equal(walk_blocked(), true)
    vise.events.emit("browser_still", { on = false })
    T.wait(100)
    T.equal(walk_blocked(), false)
end)

T.test("don't look around: on by default", function()
    local look = vise.joaat("INPUT_LOOK_LR")
    T.equal(walk_blocked(look), true)
    vise.events.emit("browser_look", { on = false })
    T.wait(100)
    T.equal(walk_blocked(look), false)
    vise.events.emit("browser_look", { on = true })
    T.wait(100)
    T.equal(walk_blocked(look), true)
end)
