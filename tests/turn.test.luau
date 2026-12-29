-- Held sideways: cursor, clicks and limits belong to the turned picture (1206x690), and to the upright one again afterwards.
local T = require("vise_test")

local function real(sec: number)
    local clock = vise.time.clock()
    while vise.time.clock() < clock + sec do T.wait(16) end
end
local function last(): string
    T.wait(100)
    local q = T.storage_read("browser").ipc.q
    return string.gsub(q[#q] or "", "^%d+ ", "")
end
local function tap(b: string, sec: number?) T.pad_hold(b); real(sec or 0.05); T.pad_release(b); real(0.05) end
local function turn(on: boolean) vise.events.emit("browser_turn", { on = on }); T.wait(100) end

T.test("sideways: input follows the turned picture", function()
    T.reset()
    T.fake("PLAYER::PLAYER_PED_ID", "h", 1)
    T.fake("MOBILE::_GET_MOBILE_PHONE_STATE_FOR_PED", "i32", 9)
    T.wait(6000)
    vise.events.emit("fake_tap", {})
    T.wait(1000)
    tap("A")
    T.equal(last(), "click 345 603")
    turn(true)
    tap("A")
    T.equal(last(), "click 603 373") -- the same place on the page
    tap("DPAD_RIGHT", 1.5); tap("A")
    T.equal(last(), "click 1205 373") -- right as the player sees it, to the end of the long side
    tap("DPAD_DOWN", 1.5); tap("A")
    T.equal(last(), "click 1205 689")
    turn(false)
    tap("A")
    T.equal(last(), "click 689 1204") -- still the lower right corner
    tap("DPAD_UP", 2.5); tap("A")
    T.equal(last(), "click 689 0") -- in the bar, at its right end
    turn(true)
    tap("A")
    T.equal(last(), "click 1205 0")
end)
