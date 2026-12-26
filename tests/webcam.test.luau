-- The script's half of the virtual webcam: event in, camera state out, red sign on the screen.
local T = require("vise_test")
local CELL = "MOBILE::_IS_CELL_CAM_ACTIVE_FOR_PED"

local function ipc_cam(): any
    local d = T.storage_read("browser")
    return d.ipc and d.ipc.cam
end

T.test("camera state only while a website uses the camera", function()
    T.reset()
    T.fake("PLAYER::PLAYER_PED_ID", "h", 1)
    T.fake(CELL, "b", true)
    T.wait(4000)
    T.assert_not_called(CELL)
    T.equal(ipc_cam(), false)
    vise.events.emit("browser_live", { cam = true, mic = false })
    T.wait(500)
    T.equal(ipc_cam(), true)
    T.fake(CELL, "b", false)
    T.wait(500)
    T.equal(ipc_cam(), false)
    T.fake(CELL, "b", true)
    vise.events.emit("browser_live", { cam = false, mic = false })
    T.wait(500)
    T.equal(ipc_cam(), false)
end)
