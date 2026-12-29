--!strict
-- Real Web Browser 0.9.7: a real web browser on the in-game phone. Needs plugins\browser.asi of the same version.
-- The plugin renders the address bar (690x120) and the page or menu below it (690x1086) into
-- scripts/browser/bar_<n>.jpg and frame_<n>.jpg (on-screen keyboard: kb_<n>.jpg). This script shows the newest of each on the
-- handset screen and sends input back through vise.storage key "ipc" (scripts/.data/browser.json),
-- which the plugin watches. Phone screen technique after Bundle Vice's vice_phone.luau (MIT).
--
-- Controls: cursor = left stick / D-pad / arrows (speeds up while held), click = A / Enter,
-- select text = hold A and move, scroll = right stick / PgUp PgDn, zoom = LB / RB,
-- back = B / Backspace (outside text fields), menu (tabs, bookmarks, history) = Y (tap) / Home,
-- on-screen keyboard = X (opens by itself when A is pressed on a text field; D-pad = key to key), reload = F5, close = hold B / End, put the phone away and keep the browser running = hold Y (pad or keyboard). Typing and Ctrl shortcuts are handled by the plugin; while you type, the
-- arrows move the text cursor (plugin event "browser_keys") until Up / Down leaves the field.
--
-- Sideways: the button in the address bar (plugin event "browser_turn"). The hand turns, and
-- a second phone prop is shown instead of the game's; see "held sideways". Cursor, clicks and scrolling stay as the player sees them.
--
-- Webcam for websites: the plugin sends the game picture. This script tells it when the phone's Camera app is open
-- and shows a red sign on the screen while a website uses the camera or a microphone.

local N = vise.native
local gameui = vise.gameui
local phone = gameui.phone

local RW, RH, BAR_H = 690, 1206, 120 -- the screen of the phone
local W, H = RW, RH -- the picture as the player sees it: 1206x690 while the phone is held sideways
local SPRITE = "GRAPHICS::_DRAW_SCRIPT_SPRITE_WITH_UV"
local SPRITE_SIG = "u64,u32,f32,f32,f32,f32,f32,i32,i32,i32,i32,f32,f32,f32,f32->"
local FRAME_COUNT = "0x030EFF3E882056A7" -- MISC::GET_FRAME_COUNT
local WARM, HAND_WAIT, HAND_GRACE, SETTLE = 3, 8, 1, 0.5
local SLOW, FAST, RAMP = 450, 1700, 0.7 -- cursor px/s: SLOW at first, FAST after RAMP seconds held
local SCROLL = 3000 -- px/s at full right stick (response is squared: gentle near the centre)
-- Game controls blocked while the app is open (Bundle Vice / Palmshift list).
local BLOCK = {
    0x911CB09E, 0x0DC15ADD, 0x6319DB71, 0x4403F97F, 0xB1DA5574, 0x05CA7C52, 0xAD7FCC5B, 0x1AF81D9E,
    0xA65EBAB4, 0x65F9EC5B, 0x82A9B758, 0xDEB34313, 0x43DBF61F, 0x37933367, 0xC7B5340A, 0x308588E6,
    0x22A3B800, 0x156F7119, 0xD596CFB0, 0x771D6E13, 0x7C0162C0, 0x4CF871D0,
}
-- Control hash = joaat("INPUT_<name>").
for _, name in { "LOOK_BEHIND", "VEH_LOOK_BEHIND",
    -- LB / RB zoom here: no handbrake, weapon wheel or cover meanwhile
    "JUMP", "RELOAD", -- X = on-screen keyboard
    "VEH_HANDBRAKE", "VEH_HANDBRAKE_ALT", "SELECT_WEAPON", "QUICK_SELECT_WEAPON", "OPEN_WHEEL_MENU", "COVER",
    -- mouse buttons and wheel
    "ATTACK", "ATTACK2", "AIM", "MELEE_ATTACK_LIGHT", "MELEE_ATTACK_HEAVY", "VEH_ATTACK", "VEH_ATTACK2", "VEH_AIM",
    "SELECT_NEXT_WEAPON", "SELECT_PREV_WEAPON", "VEH_SELECT_NEXT_WEAPON", "VEH_SELECT_PREV_WEAPON", "VEH_NEXT_RADIO", "VEH_PREV_RADIO" } do
    table.insert(BLOCK, vise.joaat("INPUT_" .. name))
end

-- Menu > Controls > "Stand still while browsing" (plugin event "browser_still"): no walking while the browser is open. Driving goes on.
local still = false
local WALK = {}
for _, name in { "MOVE_LR", "MOVE_UD", "MOVE_UP_ONLY", "MOVE_DOWN_ONLY", "MOVE_LEFT_ONLY", "MOVE_RIGHT_ONLY", "SPRINT", "DUCK" } do
    table.insert(WALK, vise.joaat("INPUT_" .. name))
end

-- Menu > Controls > "Don't look around" (plugin event "browser_look", on by default): mouse and right stick leave the camera alone.
local no_look = true
local LOOK = {}
for _, name in { "LOOK_LR", "LOOK_UD", "LOOK_LEFT_ONLY", "LOOK_RIGHT_ONLY", "LOOK_UP_ONLY", "LOOK_DOWN_ONLY", "VEH_LOOK_LR", "VEH_LOOK_UD" } do
    table.insert(LOOK, vise.joaat("INPUT_" .. name))
end
local cam: { at: number?, sum: number } = { at = nil, sum = 0 } -- how far the camera turned while the mouse moved; logged at closing

local tile: number? = nil
local next_try = 0
local open, block_until = false, 0
local lost_at: number? = nil -- since when the phone prop is missing from the hand
local rt: any = { id = nil, entity = nil, original = nil, attached = false, draws = 0 }
local leaving: { any } = {}
local game_count: number? = nil
local white: string? = nil
-- Two picture streams from the plugin; each keeps its last few loaded pictures (newest last).
local page = { kind = "frame", want = 1, pics = {} :: { any } }
local bar = { kind = "bar", want = 1, pics = {} :: { any } }
local kb = { kind = "kb", want = 1, pics = {} :: { any } } -- on-screen keyboard, over the lower end of the page
local KB_H = 420
local wide = false -- what the plugin draws now
local full = false -- a website is fullscreen: no address bar
local moved_at = 0 -- last use of the cursor: fullscreen hides it after a moment
local sideways = false -- what is on the phone now: follows `wide` in the middle of the turn
-- Plugin event; pan = px the page moves up so the text field stays visible, rows = widths of the keys. While it is open there is no
-- cursor: the chosen key is marked, and cx, cy are its middle.
local board = { open = false, pan = 0, cols = 10, rows = {} :: { { number } } }
local chosen = { row = 3, col = 1 }
local cursor_was = { x = W / 2, y = H / 2 }
local step_at = 0 -- D-pad on the keyboard: from key to key, repeats while held
local next_poll = 0
local cx, cy = W / 2, H / 2
local move_held = 0

local function key_box(row: number, col: number): (number, number, number) -- left, width, middle
    local unit, total, left = W / board.cols, 0, 0
    for i, w in board.rows[row] do
        if i < col then left += w end
        total += w
    end
    local x, w = (W - total * unit) / 2 + left * unit, board.rows[row][col] * unit
    return x, w, x + w / 2
end

local function choose(row: number, col: number)
    if #board.rows == 0 then return end
    row = math.clamp(row, 1, #board.rows)
    chosen = { row = row, col = math.clamp(col, 1, #board.rows[row]) }
    local _, _, mid = key_box(chosen.row, chosen.col)
    cx, cy = mid, H - KB_H + (row - 0.5) * KB_H / #board.rows
end

local function choose_row(row: number) -- the key right above or below
    if row < 1 or row > #board.rows then return end
    local best, dist = 1, math.huge
    for i in board.rows[row] do
        local _, _, mid = key_box(row, i)
        if math.abs(mid - cx) < dist - 0.5 then best, dist = i, math.abs(mid - cx) end
    end
    choose(row, best)
end

local function board_off()
    if board.open then cx, cy = cursor_was.x, cursor_was.y end
    board.open = false
end
local b_held = 0
local y_held, y_pad = 0, false -- math.huge = done, wait for the release
local put_away: any = nil -- { i, at0 }: presses the game's buttons that put the phone away
local a_down: any = nil -- while A is held: { x, y, dragging, next_drag, skip }
local scroll_acc = 0
-- Mouse (plugin event): what came in since the last tick. `aim` = where it points on the on-screen keyboard, which shows no cursor.
local MOUSE, NOTCH = 1.6, 160 -- picture px per mouse px (about as fast as on the desktop), scroll px per notch of the wheel
local mouse = { x = 0, y = 0, wheel = 0, at = -1 }
local aim: any = nil
local swipe_dir, swipe_at = 0, 0 -- right stick as a swipe (reels, Shorts): one per push, repeats while held
local text_arrows = 0 -- arrow keys the text field uses: 1 = left and right, 2 = up, 4 = down
local arrow_moves: { [string]: boolean } = {} -- held arrow keys: does it move the phone cursor? Decided when pressed

-- IPC state written to storage
local sid = tostring(math.floor(vise.time.clock() * 1000))
local seq = 0
local q: { string } = {}
local dirty = true

-- What websites use right now (plugin event, repeated every second while anything is on)
local live = { cam = false, mic = false, at = 0 }
local cell_cam = false
local cell_lens = ""

local reopen: () -> () = function() end -- set below
local function log(s: string) vise.log("browser: " .. s) end
local function native(name: string, sig: string, ...: any): any return N.call(name, sig, ...) end
local function valid(e: any): boolean return type(e) == "string" and N.handle_valid(e) end

local function send(cmd: string)
    seq += 1
    table.insert(q, seq .. " " .. cmd)
    while #q > 20 do table.remove(q, 1) end
    dirty = true
end

local function flush()
    if dirty then
        dirty = false
        vise.storage.set("ipc", { active = open, want = page.want, bwant = bar.want, kwant = kb.want, sid = sid, q = q, cam = cell_cam })
    end
end

-- The phone prop that can be turned: h = our prop, real = the game's (invisible meanwhile), k = 0 upright .. 1 sideways,
-- left = it is in the left hand: everything mirrored, the top ends on the right
local own: any = { h = nil, real = nil, at = nil, asked = 0, tries = 0, k = 0, screen = nil, age = 0, old = nil }

------------------------------------------------------------ pictures

local function sprite(key: string, name: string, x: number, y: number, w: number, h: number, c: number, a: number)
    local mx, my, turn = x + w / 2, y + h / 2, 0
    if sideways then -- the phone's top is on the left: right on the picture = down on the screen
        if own.left then mx, my = my, RH - mx else mx, my = RW - my, mx end
        -- radians, counted against the clock; the game turns first and stretches to the shape of the screen afterwards
        if key == white then w, h = h, w else turn = if own.left then math.pi / 2 else -math.pi / 2; w, h = w * RW / RH, h * RH / RW end
    end
    native(SPRITE, SPRITE_SIG, key, vise.joaat(name), mx / RW, my / RH, w / RW, h / RH, turn,
        c // 65536 % 256, c // 256 % 256, c % 256, a, 0, 0, 1, 1)
end

local function make_white()
    if white ~= nil then return end
    local b = buffer.create(64)
    buffer.fill(b, 0, 255)
    local ok, key = pcall(gameui.picture_rgba, "browser_white", 4, 4, b)
    white = if ok and type(key) == "string" then key else nil
end

local function release(s: any, keep: number)
    while #s.pics > keep do
        local ok, done = pcall(gameui.picture_release, s.pics[1].key)
        if ok and done == true then table.remove(s.pics, 1) else break end -- still in use: retry next tick
    end
end

-- The plugin writes <kind>_<want>.jpg; once it loads, ask for the next one.
local function poll(s: any)
    local name = "browser_" .. s.kind .. (s.want % 4)
    local ok, key = pcall(gameui.picture_load, "browser/" .. s.kind .. (if wide then "_w" else "_") .. (if full then "f" else "") .. s.want .. ".jpg", name)
    if ok and type(key) == "string" then
        table.insert(s.pics, { key = key, name = name, wide = wide, full = full })
        s.want += 1
        dirty = true
        release(s, 3)
    end
end

local function newest(s: any): any -- of the shape that is on the phone now
    for i = #s.pics, 1, -1 do if s.pics[i].wide == sideways then return s.pics[i] end end
    return nil
end

local function paint()
    local W, H = if sideways then RH else RW, if sideways then RW else RH
    if white ~= nil then sprite(white, "browser_white", 0, 0, W, H, 0x101317, 255) end
    local f = newest(page)
    local k = newest(kb)
    local pan = if board.open and k ~= nil then board.pan else 0
    local top = if f ~= nil and f.full then 0 else BAR_H -- the picture's own shape, so nothing jumps while a new one is on its way
    if f ~= nil then sprite(f.key, f.name, 0, top - pan, W, H - top, 0xFFFFFF, 255) end
    local b = newest(bar)
    if b ~= nil and top > 0 then sprite(b.key, b.name, 0, 0, W, BAR_H, 0xFFFFFF, 255) end -- after the page, which can reach under it
    if board.open and k ~= nil then sprite(k.key, k.name, 0, H - KB_H, W, KB_H, 0xFFFFFF, 255) end
    if board.open then
        if white ~= nil and k ~= nil and #board.rows > 0 then -- the chosen key: blue, white edge
            local x, w = key_box(chosen.row, chosen.col)
            local h = KB_H / #board.rows
            local y = H - KB_H + (chosen.row - 1) * h
            sprite(white, "browser_white", x + 2, y + 2, w - 4, h - 4, 0x4C8DFF, 130)
            for _, e in { { x, y, w, 4 }, { x, y + h - 4, w, 4 }, { x, y + 4, 4, h - 8 }, { x + w - 4, y + 4, 4, h - 8 } } do
                sprite(white, "browser_white", e[1], e[2], e[3], e[4], 0xFFFFFF, 255)
            end
        end
    elseif white ~= nil and sideways == wide and not (full and vise.time.clock() - moved_at > 2.5) then -- cursor: dark ring + white dot (blue while selecting)
        sprite(white, "browser_white", cx - 11, cy - 11, 22, 22, 0x000000, 200)
        sprite(white, "browser_white", cx - 7, cy - 7, 14, 14, if a_down ~= nil and a_down.dragging then 0x4C8DFF else 0xFFFFFF, 255)
    end
    local dark = 1.6 - math.abs(own.k - 0.5) * 5 -- the picture changes its shape in the middle of the turn
    if white ~= nil and dark > 0 then sprite(white, "browser_white", 0, 0, W, H, 0x101317, math.floor(255 * math.min(1, dark))) end
end

------------------------------------------------------------ phone screen

local function there(e: any): boolean return valid(e) and native("ENTITY::DOES_ENTITY_EXIST", "h->b", e) == true end

-- phone.is_open() can turn false for good when the phone is taken out right after it was put away (the old home screen reports its
-- end late), and taps were ignored. The game's own state is right then: 9 = in use. An app opened meanwhile goes by that one.
local misreported = false
local closed_at, odd_at = 0, 0
local function phone_out(): boolean
    if phone.is_open() then misreported = false; return true end
    if open and not misreported then return false end
    local ok, state = pcall(native, "MOBILE::_GET_MOBILE_PHONE_STATE_FOR_PED", "h->i32", native("PLAYER::PLAYER_PED_ID", "->h"))
    return ok and state ~= -1 and state ~= 5 -- away, being put away
end

local function handset(): string?
    local ped = native("PLAYER::PLAYER_PED_ID", "->h")
    if not valid(ped) then return nil end
    if own.h ~= nil then return if there(own.real) and native("ENTITY::IS_ENTITY_ATTACHED_TO_ENTITY", "h,h->b", own.real, ped) then own.real else nil end
    local model = native("MOBILE::_GET_MOBILE_PHONE_MODEL_FOR_PED", "h->u32", ped)
    if type(model) ~= "number" or model == 0 then return nil end
    for _, side in { "ENTITY::_GET_ENTITY_ATTACHED_TO_PED_RIGHT_HAND", "ENTITY::_GET_ENTITY_ATTACHED_TO_PED_LEFT_HAND" } do
        local e = native(side, "h->h", ped)
        if valid(e) and e ~= own.old and native("ENTITY::GET_ENTITY_MODEL", "h->u32", e) == model then return e end
    end
    return nil
end

local function put_screen(e: string, id: number)
    native("GRAPHICS::_UPDATE_RENDER_TARGET_ON_ENTITY", "h,i32,i32->i32", e, 0, id)
end

-- Give the phone its own screen back first, free ours a moment later (else the phone freezes).
local function give_back()
    if rt.id == nil then return end
    local safe = true
    if own.h ~= nil and rt.original ~= nil then pcall(put_screen, own.h, rt.original); own.screen = rt.original end
    if rt.attached and valid(rt.entity) then safe = pcall(put_screen, rt.entity, rt.original) end
    if safe then table.insert(leaving, { id = rt.id, at = vise.time.clock() + SETTLE }) end
    rt = { id = nil, entity = nil, original = nil, attached = false, draws = 0 }
end

local function free_screens()
    for i = #leaving, 1, -1 do
        if vise.time.clock() >= leaving[i].at then
            pcall(native, "GRAPHICS::_DEALLOCATE_RENDER_TARGET", "i32->", table.remove(leaving, i).id)
        end
    end
end

-- False once the phone has been out of the hand for too long (short gaps happen in animations).
local function render(): boolean
    local e = handset()
    if e == nil then
        local t = vise.time.clock()
        local since = lost_at or t
        lost_at = since
        return t - since < (if rt.attached then HAND_GRACE else HAND_WAIT)
    end
    lost_at = nil
    if rt.id ~= nil and rt.entity ~= e then give_back() end
    if rt.id == nil then
        local id = native("GRAPHICS::_ALLOCATE_RENDER_TARGET", "i32,i32,i32,b->i32", RW, RH, 28, false)
        if type(id) ~= "number" or id <= 0 then error("no render target") end
        rt.id, rt.entity = id, e
    end
    if rt.draws >= WARM and not rt.attached then -- first draws on a new target are lost
        local was = native("HUD::_GET_ENTITY_RENDER_TARGET_ID", "h,i32->i32", e, 0)
        if type(was) ~= "number" or was <= 0 or was == rt.id then error("phone screen not found") end
        rt.original, rt.attached = was, true
        put_screen(e :: string, rt.id)
    end
    local default = native("HUD::GET_DEFAULT_SCRIPT_RENDERTARGET_RENDER_ID", "->i32")
    native("HUD::SET_TEXT_RENDER_ID", "i32->", rt.id)
    local ok, why = pcall(paint)
    native("HUD::SET_TEXT_RENDER_ID", "i32->", default)
    if not ok then error(why, 0) end
    rt.draws += 1
    return true
end

------------------------------------------------------------ held sideways

-- The game keeps its phone prop upright in one place and bends the arm to reach it. So pinning that prop to the hand at an angle
-- turns the hand the other way. It goes transparent; a second prop of the same model shows the screen and turns with the hand.
-- The wrist swings out during the turn and rests at about 15 degrees (35 looks broken, more swings the elbow up); the phone
-- rolls the rest of the quarter turn in the grip.
local TURN_TIME, SPAWN_WAIT, SPAWN_TRIES = 0.75, 2, 3
local WRIST, SWING, TIP = 0.27, 0.3, 0.55 -- radians: the hand's own turn to the left; more of it on the way; how far it tips to the side on the way
local HAND_X, HAND_Z = -0.007, -0.01 -- metres the turned hand is moved to the right (+) and up (+)
local GRIP_X, GRIP_Z = -0.030, -0.018 -- where the sideways phone sits in the hand
local LIFT = -0.024 -- off the palm while it rolls, else the fingertips come through the screen

local function layout(on: boolean)
    if on == wide then return end
    wide = on
    local w, h, top = W, H, if full then 0 else BAR_H
    W, H, KB_H = if on then RH else RW, if on then RW else RH, if on then 300 else 420
    a_down = nil
    if cy < top then -- in the bar: on the same button (they keep their distance to the edge)
        if cx > w / 2 then cx += W - w end
    else -- the same place on the page
        cx, cy = cx * W / w, top + (cy - top) * (H - top) / (h - top)
    end
    own.tries = 0
end
vise.events.on("browser_turn", function(p: any) if type(p) == "table" then full = p.full == true; moved_at = vise.time.clock(); layout(p.on == true) end end)

local function which_hand(ped: string) -- asked before every pin, so it notices when the game changes hands
    if native("ENTITY::_GET_ENTITY_ATTACHED_TO_PED_LEFT_HAND", "h->h", ped) == own.real then own.left = true
    elseif native("ENTITY::_GET_ENTITY_ATTACHED_TO_PED_RIGHT_HAND", "h->h", ped) == own.real then own.left = false end
end

-- Numbers are for the right hand
local function pin(ped: string, e: string, x: number, y: number, z: number, turn: number, tip: number)
    if own.left then x, turn, tip = -x, -turn, -tip end
    native("ENTITY::ATTACH_ENTITY_TO_ENTITY", "h,h,i32,v3,v3,b,b,b,b,i32->", e, ped,
        native("PED::GET_PED_BONE_INDEX", "h,u32->i32", ped, vise.joaat(if own.left then "PH_L_Hand" else "PH_R_Hand")),
        x * math.cos(tip), y + x * math.sin(tip), z, 0, turn, tip, false, false, false, false, 2)
end

-- Like a real hand: a little the other way first, a fast turn, a little too far, back. The way back is the same.
local function own_pin(ped: string)
    local u = 2 * own.k
    local g = if u < 1 then u * u * (3.6 * u - 2.6) / 2 else 1 + (u - 2) * (u - 2) * (3.6 * (u - 2) + 2.6) / 2
    local swing = math.sin(math.pi * own.k) ^ 2
    local turn, x, z = WRIST * g + SWING * swing, -HAND_X * g, -HAND_Z * g
    local cos, sin = math.cos(turn), math.sin(turn)
    pin(ped, own.real, cos * x + sin * z, 0, cos * z - sin * x, turn, TIP * swing)
    pin(ped, own.h, GRIP_X * g, LIFT * math.min(1, 2 * math.sin(math.pi * own.k)), GRIP_Z * g, turn - math.pi / 2 * g, 0)
end

local function own_drop()
    if own.h == nil then return end
    if own.k > 0 and handset() ~= nil then pin(native("PLAYER::PLAYER_PED_ID", "->h"), own.real, 0, 0, 0, 0, 0) end
    if there(own.real) then native("ENTITY::SET_ENTITY_ALPHA", "h,i32,b->", own.real, 255, false) end
    if there(own.h) then
        native("ENTITY::SET_ENTITY_AS_MISSION_ENTITY", "h,b,b->", own.h, true, true) -- else DELETE_OBJECT does nothing
        native("OBJECT::DELETE_OBJECT", "buf->", buffer.fromstring(own.h))
    end
    own = { h = nil, real = nil, at = nil, asked = 0, tries = 0, k = 0, screen = nil, age = 0, old = own.h }
    sideways = false
end

local function own_spawn(ped: string, t: number)
    local real = rt.entity
    local model = native("ENTITY::GET_ENTITY_MODEL", "h->u64", real)
    if own.at ~= nil then
        for _, mission in { false, true } do
            local h = native("OBJECT::GET_CLOSEST_OBJECT_OF_TYPE", "v3,f32,u64,u64,b->h", own.at[1], own.at[2], own.at[3], 0.15, model, 0, mission)
            if there(h) and h ~= real and h ~= own.old then
                native("ENTITY::SET_ENTITY_COLLISION", "h,b,b,b->", h, false, false, false)
                local ok, tint = pcall(native, "OBJECT::GET_OBJECT_TINT_INDEX", "h->i32", real)
                if ok then pcall(native, "OBJECT::SET_OBJECT_TINT_INDEX", "h,i32->", h, tint) end
                own.h, own.real, own.k, own.age, own.at = h, real, 0, 0, nil
                which_hand(ped)
                log(`sideways: {if own.left then "left" else "right"} hand`)
                own_pin(ped)
                return
            end
        end
        if t - own.asked < SPAWN_WAIT then return end
        own.at = nil
    end
    if own.tries >= SPAWN_TRIES then -- upright again rather than a picture on its side
        log("no second phone prop: stays upright")
        own.tries = 0
        send("turn 0")
        layout(false)
        return
    end
    own.tries += 1
    own.at, own.asked = { native("ENTITY::GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS", "h,v3->v3", ped, 0, -0.6, 1.2) }, t -- behind the back
    native("VISE::_CREATE_OBJECT", "u64,v3,b->i32", model, own.at[1], own.at[2], own.at[3], false)
end

local function own_tick(dt: number, t: number)
    local goal = if open and wide then 1 else 0
    if own.h == nil then
        if goal == 1 and rt.attached and there(rt.entity) then own_spawn(native("PLAYER::PLAYER_PED_ID", "->h"), t) end
        return
    end
    local ped = native("PLAYER::PLAYER_PED_ID", "->h")
    if not there(own.h) or handset() == nil or not phone_out() then return own_drop() end
    if open and rt.attached and own.screen ~= rt.id then put_screen(own.h, rt.id); own.screen = rt.id end
    own.age += 1
    if own.age < 4 then return end -- both are at the same place until ours shows the picture
    native("ENTITY::SET_ENTITY_ALPHA", "h,i32,b->", own.real, 0, false)
    if own.k ~= goal then
        local d = dt / TURN_TIME
        own.k = if goal > own.k then math.min(1, own.k + d) else math.max(0, own.k - d)
    elseif goal == 0 then return own_drop() end
    sideways = own.k >= 0.5
    which_hand(ped)
    own_pin(ped)
end

------------------------------------------------------------ webcam for websites

vise.events.on("browser_live", function(p: any)
    if type(p) ~= "table" then return end
    if p.cam == true and not live.cam then dirty = true end -- a reloaded plugin has forgotten `cam`
    live = { cam = p.cam == true, mic = p.mic == true, at = vise.time.clock() }
end)

vise.events.on("browser_keys", function(p: any)
    if type(p) == "table" and type(p.arrows) == "number" then text_arrows = p.arrows end
end)

vise.events.on("browser_still", function(p: any) still = type(p) == "table" and p.on == true end)

vise.events.on("browser_look", function(p: any) no_look = not (type(p) == "table" and p.on == false) end)

vise.events.on("browser_mouse", function(p: any)
    if type(p) ~= "table" or type(p.x) ~= "number" or type(p.y) ~= "number" or type(p.wheel) ~= "number" then return end
    mouse.x += p.x
    mouse.y += p.y
    mouse.wheel += p.wheel
    mouse.at = vise.time.clock()
end)

vise.events.on("browser_kb", function(p: any)
    if type(p) ~= "table" or type(p.pan) ~= "number" or type(p.cols) ~= "number" or p.cols < 1 then return end
    local rows: { { number } } = {}
    for _, line in string.split(if type(p.rows) == "string" then p.rows else "", "|") do
        local row = {}
        for _, w in string.split(line, ",") do table.insert(row, tonumber(w) or 1) end
        table.insert(rows, row)
    end
    if p.open ~= true then return board_off() end
    local first = not board.open
    if first then cursor_was = { x = cx, y = cy } end
    board = { open = true, pan = p.pan, cols = p.cols, rows = rows }
    if first then choose(3, (#(rows[3] or {}) + 1) // 2) else choose(chosen.row, chosen.col) end
end)

-- The website gets the whole game picture ("GTA VI Gameplay"), also with the phone put away. While the phone's Camera app
-- is open it gets that app's picture. The player opens it: VISE cannot open stock apps.
-- Seen in the game 2026-12-27: phone state 13 = back camera, 14 = selfie camera, and phone.is_open() stays true in both.
-- MOBILE::_IS_CELL_CAM_ACTIVE_FOR_PED and the other CELL_CAM natives always say "no" for this app.
local trip: any = nil -- camera open and the browser comes back afterwards: { t, off (since when the camera is gone), back }

local function phone_camera(): string? -- "back", "selfie" or nil = the Camera app is not open
    local ped = native("PLAYER::PLAYER_PED_ID", "->h")
    if not valid(ped) then return nil end
    local ok, state = pcall(native, "MOBILE::_GET_MOBILE_PHONE_STATE_FOR_PED", "h->i32", ped)
    return if not ok then nil elseif state == 13 then "back" elseif state == 14 then "selfie" else nil
end

local function camera_trip(dt: number, on: boolean)
    local c = trip
    c.t += dt
    if on then c.off, c.back = nil, false; return end
    if not c.back then
        c.off = c.off or c.t
        if c.t - c.off > 0.4 then c.back, c.t = true, 0 end
    -- leaving the camera can put the phone away: then the browser returns when the phone is taken out again
    elseif phone.is_open() then trip = nil; if not open then reopen() end
    elseif c.t > 30 then trip = nil end
end

local function webcam(t: number)
    if t - live.at > 5 then live.cam, live.mic = false, false end -- plugin gone
    local lens = if live.cam then phone_camera() else nil
    local now = lens ~= nil
    if lens ~= nil and lens ~= cell_lens then cell_lens = lens; log("website sees the phone camera: " .. lens) end
    if now ~= cell_cam then cell_cam, dirty = now, true end
end

-- Red square at the top left: left of the Camera app's square picture, so it is not in the stream.
local function live_sign()
    if not (live.cam or live.mic) then return end
    make_white()
    if white == nil then return end
    native(SPRITE, SPRITE_SIG, white, vise.joaat("browser_white"), 0.02, 0.035, 0.0125, 0.0222, 0, 224, 43, 43, 255, 0, 0, 1, 1)
end

-- "LEAVE & KEEP BROWSER  HOLD [Y]" above the game's own button hints, with a bar that fills while Y is held
local HOLD_Y = 0.8
local HINT_W, HINT_H, HINT_RIGHT, HINT_Y = 273, 40, 1880, 881 -- on a 1920x1080 screen
local hint: string? = nil
local function leave_hint()
    if hint == nil then
        local ok, k = pcall(gameui.picture_load, "browser/leave.png", "browser_leave")
        hint = if ok and type(k) == "string" then k else nil
    end
    if hint == nil then return end
    native(SPRITE, SPRITE_SIG, hint, vise.joaat("browser_leave"), (HINT_RIGHT - HINT_W / 2) / 1920, HINT_Y / 1080,
        HINT_W / 1920, HINT_H / 1080, 0, 255, 255, 255, 255, 0, 0, 1, 1)
    make_white()
    if white == nil or y_held <= 0.1 or y_held == math.huge then return end
    local w = HINT_W * math.min(1, y_held / HOLD_Y)
    native(SPRITE, SPRITE_SIG, white, vise.joaat("browser_white"), (HINT_RIGHT - HINT_W + w / 2) / 1920,
        (HINT_Y + HINT_H / 2 + 2) / 1080, w / 1920, 4 / 1080, 0, 255, 255, 255, 255, 0, 0, 1, 1)
end

-- After "hold Y": VISE has no call for it, so press what the player would. The log tells which one worked.
local AWAY = { "INPUT_GAME_MENU_CANCEL", "INPUT_FRONTEND_CANCEL", "INPUT_PHONE" }
local function phone_away(t: number)
    local p = put_away
    if #leaving > 0 or t < block_until then return end
    if not phone.is_open() then
        log("phone put away with " .. (AWAY[p.i] or "nothing"))
        put_away = nil
    elseif p.i > 0 and t < p.at0 + 0.1 then
        for pad_no = 0, 2 do native("PAD::SET_CONTROL_VALUE_NEXT_FRAME", "i32,u32,f32->b", pad_no, vise.joaat(AWAY[p.i]), 1) end
    elseif p.i > 0 and t < p.at0 + 1 then
        return
    elseif p.i == #AWAY then
        log("phone stays open")
        put_away = nil
    else
        p.i, p.at0 = p.i + 1, t
    end
end

------------------------------------------------------------ open / close / input

local function hold_home(on: boolean)
    if tile ~= nil and type(phone.overlay_set) == "function" then
        if on then pcall(phone.overlay_set, tile, true, "Browser") else pcall(phone.overlay_set, tile, false) end
    end
end

local function close(why: string)
    if not open then return end
    open = false
    dirty = true
    hold_home(false)
    give_back()
    closed_at = vise.time.clock()
    block_until = closed_at + 0.3
    log("closed (" .. why .. ")")
    if cam.sum > 0 then log(string.format("the camera turned %.2f rad while the mouse moved, look blocked: %s", cam.sum, tostring(no_look))) end
    cam.at, cam.sum = nil, 0
end

-- Back on the hub: there is nothing further back
vise.events.on("browser_close", function() close("Back on the hub") end)

local function open_app()
    open, lost_at, dirty = true, nil, true
    text_arrows = 0
    board_off()
    b_held = math.huge -- the button that opened us does nothing
    mouse.x, mouse.y, mouse.wheel = 0, 0, 0
    y_held, put_away = math.huge, nil
    a_down = { x = 0, y = 0, dragging = false, next_drag = 0, skip = true }
    hold_home(true)
    log("opened")
end

reopen = open_app

local input = vise.input
local function key(k: string): boolean local ok, d = pcall(input.just_pressed, k) return ok and d == true end
local function kdown(k: string): boolean local ok, d = pcall(input.is_down, k) return ok and d == true end
local function pad(b: string): boolean local ok, d = pcall(input.pad_just_pressed, b) return ok and d == true end
local function pdown(b: string): boolean local ok, d = pcall(input.pad_is_down, b) return ok and d == true end
local function axis(a: string): number local ok, v = pcall(input.pad_axis, a) return if ok and type(v) == "number" then v else 0 end

local function arrow(k: string, bit: number): boolean
    if not kdown(k) then arrow_moves[k] = nil; return false end
    if arrow_moves[k] == nil then arrow_moves[k] = bit32.band(text_arrows, bit) == 0 end
    return arrow_moves[k]
end

-- Mouse on the on-screen keyboard: choose the key it points at
local function aim_key(dx: number, dy: number)
    if #board.rows == 0 then return end
    aim = aim or { x = cx, y = cy }
    aim.x = math.clamp(aim.x + dx, 0, W - 1)
    aim.y = math.clamp(aim.y + dy, H - KB_H, H - 1)
    local row = math.floor((aim.y - H + KB_H) / KB_H * #board.rows) + 1
    local col = #board.rows[row]
    while col > 1 and aim.x < (key_box(row, col)) do col -= 1 end
    choose(row, col)
end

local function read_input(dt: number)
    local mouse_x, mouse_y, wheel = mouse.x * MOUSE, mouse.y * MOUSE, mouse.wheel / 120
    mouse.x, mouse.y, mouse.wheel = 0, 0, 0
    if not board.open then aim = nil elseif mouse_x ~= 0 or mouse_y ~= 0 then aim_key(mouse_x, mouse_y) end
    local mx, my = axis("LX"), -axis("LY")
    local dx = (if pdown("DPAD_RIGHT") then 1 else 0) - (if pdown("DPAD_LEFT") then 1 else 0)
    local dy = (if pdown("DPAD_DOWN") then 1 else 0) - (if pdown("DPAD_UP") then 1 else 0)
    if board.open then -- D-pad or stick: from key to key
        if dx == 0 and dy == 0 and math.max(math.abs(mx), math.abs(my)) > 0.5 then
            if math.abs(mx) > math.abs(my) then dx = math.sign(mx) else dy = math.sign(my) end
        end
        mx, my = 0, 0
        local now = vise.time.clock()
        if dx == 0 and dy == 0 then step_at = 0
        elseif now >= step_at then
            aim = nil
            step_at = now + (if step_at == 0 then 0.35 else 0.09)
            if dy ~= 0 then choose_row(chosen.row + dy) else choose(chosen.row, chosen.col + dx) end
        end
    else
        mx += dx
        my += dy
    end
    if arrow("LEFT", 1) then mx -= 1 end
    if arrow("RIGHT", 1) then mx += 1 end
    if arrow("UP", 2) then my -= 1 end
    if arrow("DOWN", 4) then my += 1 end
    local mag = math.min(1, math.sqrt(mx * mx + my * my))
    move_held = if mag > 0.2 then move_held + dt else 0
    if mag > 0.2 or a_down ~= nil or kdown("RETURN") or mouse_x ~= 0 or mouse_y ~= 0 then moved_at = vise.time.clock() end
    local speed = SLOW + (FAST - SLOW) * math.min(1, move_held / RAMP)
    cx = math.clamp(cx + math.clamp(mx, -1, 1) * speed * dt, 0, W - 1)
    cy = math.clamp(cy + math.clamp(my, -1, 1) * speed * dt, 0, H - 1)

    if not board.open then
        cx = math.clamp(cx + mouse_x, 0, W - 1)
        cy = math.clamp(cy + mouse_y, 0, H - 1)
    end

    local ry = if vise.time.clock() - mouse.at < 0.2 then 0 else -axis("RY") -- the mouse may arrive as a right stick too
    scroll_acc -= wheel * NOTCH
    scroll_acc += ry * math.abs(ry) * SCROLL * dt
    if key("PAGEDOWN") then scroll_acc += H * 0.8 end
    if key("PAGEUP") then scroll_acc -= H * 0.8 end
    local dir = if ry > 0.5 then 1 elseif ry < -0.5 then -1 elseif math.abs(ry) < 0.3 then 0 else swipe_dir
    local now = vise.time.clock()
    if dir ~= 0 and (dir ~= swipe_dir or now >= swipe_at) then
        swipe_at = now + (if dir ~= swipe_dir then 0.8 else 0.5)
        send(`swipe {dir}`)
    end
    swipe_dir = dir
    if wheel ~= 0 and now >= swipe_at then swipe_at = now + 0.5; send(`swipe {-math.sign(wheel)}`) end
    if key("PAGEDOWN") then send("swipe 1") elseif key("PAGEUP") then send("swipe -1") end
    if math.abs(scroll_acc) >= 40 then send(`scroll {math.floor(scroll_acc)} {math.floor(cx)} {math.floor(cy)}`); scroll_acc = 0 end

    local px, py = math.floor(cx), math.floor(cy)
    -- A: tap = click, hold and move = select text
    local lmb = kdown("LMB")
    if pdown("A") or lmb then
        if a_down == nil and board.open and py >= H - KB_H then -- a key: types at once, repeats while held
            a_down = { x = px, y = py, dragging = false, next_drag = 0, skip = true, again = now + 0.45 }
            send(`key {px} {py}`)
        elseif a_down ~= nil and a_down.again ~= nil then
            if now >= a_down.again and board.open and py >= H - KB_H then
                a_down.again = now + 0.1
                send(`key {a_down.x} {a_down.y} 1`)
            end
        elseif a_down == nil then
            a_down = { x = px, y = py, dragging = false, next_drag = 0, skip = false, by = if lmb then " m" else "" } -- m: no on-screen keyboard
        elseif not a_down.skip and not a_down.dragging and math.abs(px - a_down.x) + math.abs(py - a_down.y) > 12 then
            a_down.dragging = true
            send(`down {a_down.x} {a_down.y}{a_down.by}`)
        end
        if a_down.dragging and vise.time.clock() >= a_down.next_drag then
            a_down.next_drag = vise.time.clock() + 0.06
            send(`drag {px} {py}{a_down.by}`)
        end
    elseif a_down ~= nil then
        if a_down.dragging then send(`up {px} {py}{a_down.by}`)
        elseif not a_down.skip then send(`click {a_down.x} {a_down.y}{a_down.by}`) end
        a_down = nil
    end
    if key("RETURN") then send(`enter {px} {py}`) end
    if pad("X") then send("kb") end
    if pad("RB") then send("zoom 1") end
    if pad("LB") then send("zoom -1") end
    if key("HOME") then send("home") end
    if key("F5") then send("reload") end
    if key("END") then return close("End") end
    -- Y: tap = menu (pad only, it is a letter on the keyboard), hold = leave
    local on_pad, on_key = pdown("Y"), kdown("Y")
    if on_pad or on_key then
        y_held += dt
        y_pad = on_pad
        if y_held >= HOLD_Y and y_held ~= math.huge then
            if on_key then send("untype") end -- a text field got one y
            put_away = { i = 0, at0 = 0 }
            return close("hold Y")
        end
    else
        if y_pad and y_held > 0 and y_held < 0.5 then send("home") end
        y_held, y_pad = 0, false
    end
    -- B: tap = back, hold = close
    if pdown("B") or kdown("RMB") then
        if b_held ~= math.huge then b_held += dt end
        if b_held > 0.7 and b_held ~= math.huge then return close("hold B") end
    else
        if b_held > 0 and b_held <= 0.7 then send("back") end
        b_held = 0
    end
end

local function tick(dt: number)
    local t = vise.time.clock()
    if N.available() then webcam(t) end
    if N.available() and (open or trip ~= nil or live.cam) then
        local on = phone_camera() ~= nil
        if on and trip == nil then trip = { t = 0, back = false } end
        if open and on then close("phone camera") end -- never block the game's buttons in the camera: nobody could leave it
        if trip ~= nil then
            local ok, why = pcall(camera_trip, dt, on)
            if not ok then trip = nil; log("camera: " .. tostring(why)) end
        end
    end
    flush()
    if tile == nil then
        if t >= next_try then
            next_try = t + 3
            local okp, icon = pcall(gameui.picture_load, "browser/icon.png", "browser_icon")
            local ok, id = pcall(phone.app_add, "browser", "Browser", if okp and type(icon) == "string" then icon else nil)
            if ok and type(id) == "number" then tile = id; log("tile on phone") end
        end
        return
    end
    if not N.available() then close("game unavailable"); own.h = nil; return end
    local ok, n = pcall(native, FRAME_COUNT, "->i32")
    local fresh = not (ok and n == game_count)
    if ok then game_count = n end
    if not open and t < block_until and t < closed_at + 3 and (pdown("B") or kdown("RMB")) then block_until = t + 0.3 end -- still held after "hold B": the game would put the phone away
    if open or t < block_until then
        for _, c in BLOCK do native("PAD::DISABLE_CONTROL_ACTION", "i32,u32,b->", 0, c, false) end
    end
    if no_look and (open or t < block_until) then
        for _, c in LOOK do native("PAD::DISABLE_CONTROL_ACTION", "i32,u32,b->", 0, c, false) end
    end
    if open and t - mouse.at < 0.2 then
        local okc, h = pcall(native, "CAMERA::GET_GAMEPLAY_CAM_RELATIVE_HEADING", "->f32")
        if okc and type(h) == "number" then
            if cam.at then local d = math.abs(h - cam.at); cam.sum += math.min(d, math.abs(2 * math.pi - d)) end
            cam.at = h
        end
    else
        cam.at = nil
    end
    if open and still then
        for _, c in WALK do native("PAD::DISABLE_CONTROL_ACTION", "i32,u32,b->", 0, c, false) end
    end
    if fresh then free_screens(); live_sign(); if open then leave_hint() end end
    if put_away ~= nil then phone_away(t) end
    if fresh then own_tick(math.min(dt, 0.1), t) end
    local taps = phone.app_poll(tile)
    if not open then
        if #leaving == 0 then release(page, 0); release(bar, 0); release(kb, 0) end
        if type(taps) == "number" and taps > 0 then
            if phone_out() then
                misreported = not phone.is_open()
                open_app()
                if misreported then log("the phone was reported as put away") end
            else
                log("tap ignored: the phone is away")
            end
        elseif t > odd_at and t > block_until and (pad("A") or key("ENTER")) and phone_out() then -- for "the tile does nothing"
            odd_at = t + 2
            local okh, home = pcall(function(): any return phone.screen_state().home_active end)
            log(`A without a tap on our tile: is_open {phone.is_open()}, home {okh and home}, {math.floor(t - closed_at)} s after closing`)
        end
        flush()
        return
    end
    if not phone_out() then close("phone put away"); flush(); return end
    read_input(math.min(dt, 0.1))
    if open and fresh then
        make_white()
        if t >= next_poll then next_poll = t + 0.01; poll(page); poll(bar); if board.open then poll(kb) end end
        if not render() then close("phone no longer in hand") end
    end
    flush()
end

local slow_logged = 0
vise.on_tick(function(dt: number)
    local t0 = vise.time.clock()
    local ok, why = pcall(tick, dt)
    local ms = (vise.time.clock() - t0) * 1000
    if ms > 20 and t0 - slow_logged > 5 then slow_logged = t0; log(string.format("slow tick %.0f ms", ms)) end
    if not ok then
        log("error: " .. tostring(why))
        pcall(close, "error")
        pcall(own_drop)
        pcall(flush)
    end
end)

vise.on_unload(function(why: string)
    if why ~= "shutdown" then
        pcall(close, "script unloaded")
        pcall(own_drop)
        pcall(flush)
        if tile ~= nil then pcall(phone.app_remove, tile) end
    end
end)
