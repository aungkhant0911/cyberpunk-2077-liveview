-- LiveViewDev: standalone in-world live camera panel dev interface.
-- No Portal gameplay code. All control goes through LiveViewCore native functions.
--
-- Console quick start:
--   GetMod("LiveViewDev").Spawn()                  -- 16:9, 3.2 m wide, 4 m ahead
--   GetMod("LiveViewDev").Spawn(4.0, "2:1")        -- 2:1 panel, 3.2 m wide
--   GetMod("LiveViewDev").Status()
--   GetMod("LiveViewDev").PanelInfo(0)
--   GetMod("LiveViewDev").StopAll()

LiveViewDev = {} -- CET resolves bare globals in its console; _G does not exist in its Lua sandbox

local SLOT_COUNT = 4
local SLOT_CHARS = { "a", "b", "c", "d" }
local DEFAULT_WIDTH = 3.2
local DEFAULT_FOV = 90.0
local DEFAULT_DIST = 4.0
local EYE_HEIGHT_OFFSET = 1.58
-- Template anchor: virtual camera/RTT sit +1.6 m along entity local Z, mesh centre +2.0 m.
-- Spawn the entity root near ground so the virtual camera lands at player eye height.
local PANEL_ANCHOR_CAMERA_HEIGHT = 1.6
local ACTIVATE_DELAY = 0.85
local ACTIVATE_TIMEOUT = 8.0

local ASPECTS = {
    ["169"] = { key = "169", ratio = 16.0 / 9.0, label = "16:9", texW = 1920, texH = 1080 },
    ["21"]  = { key = "21",  ratio = 2.0,        label = "2:1",  texW = 2048, texH = 1024 },
    ["11"]  = { key = "11",  ratio = 1.0,        label = "1:1",  texW = 1024, texH = 1024 },
    ["43"]  = { key = "43",  ratio = 4.0 / 3.0,  label = "4:3",  texW = 1440, texH = 1080 },
    ["diag1"] = { key = "diag1", ratio = 2.0, label = "diag1 (unique camera, shipped UI/dtex)", texW = 2048, texH = 1024 },
    ["diag2"] = { key = "diag2", ratio = 2.0, label = "diag2 (unique camera, shipped dtex, custom UI)", texW = 2048, texH = 1024 },
}

local ASPECT_ALIASES = {
    ["16:9"] = "169", ["169"] = "169", ["16x9"] = "169", ["hd"] = "169",
    ["2:1"] = "21", ["21"] = "21", ["2x1"] = "21", ["wide2"] = "21",
    ["1:1"] = "11", ["11"] = "11", ["1x1"] = "11", ["square"] = "11",
    ["4:3"] = "43", ["43"] = "43", ["4x3"] = "43",
    ["diag1"] = "diag1", ["diag2"] = "diag2",
}

local state = {
    pending = {},
    follow = {},
    panels = {},
    screenCount = 0,
    screenFollow = {},
    spawnerFields = nil,
}

local function log_file(message)
    local ok, file = pcall(io.open, "liveview_dev.log", "a")
    if not ok or not file then return end
    file:write(os.date("%Y-%m-%d %H:%M:%S") .. " " .. tostring(message) .. "\n")
    file:close()
end

local function log_console(message)
    print("[LiveView] " .. tostring(message))
    log_file(message)
end

local function fmt(value, digits)
    return string.format("%." .. tostring(digits or 3) .. "f", tonumber(value) or 0.0)
end

local function resolve_slot(slot)
    if slot == nil then return 0 end
    if type(slot) == "string" then
        local s = slot:lower()
        for i, ch in ipairs(SLOT_CHARS) do
            if s == ch then return i - 1 end
        end
    end
    local n = tonumber(slot)
    if n ~= nil then
        n = math.floor(n)
        if n >= 0 and n < SLOT_COUNT then return n end
    end
    return nil
end

local function resolve_aspect(aspect)
    if aspect == nil then return ASPECTS["169"] end
    if type(aspect) == "table" then
        return (aspect.key ~= nil and ASPECTS[aspect.key] ~= nil) and ASPECTS[aspect.key] or nil
    end
    local key = ASPECT_ALIASES[tostring(aspect):lower()]
    if key == nil then key = tostring(aspect):lower() end
    return ASPECTS[key]
end

local function panel_paths(slotIdx, aspectKey)
    local slotChar = SLOT_CHARS[slotIdx + 1]
    return {
        ent = string.format("base\\liveview\\panels\\lv_%s_%s.ent", slotChar, aspectKey),
        camera = string.format("liveview_cam_%s_%s", slotChar, aspectKey),
    }
end

local function player_pose_for_spawn()
    local p = Game.GetPlayer()
    if not p then return nil end
    local okp, pos = pcall(function() return p:GetWorldPosition() end)
    local okf, fwd = pcall(function() return p:GetWorldForward() end)
    local oko, ori = pcall(function() return p:GetWorldOrientation() end)
    if not okp or not pos then return nil end

    local px = tonumber(pos.x) or 0.0
    local py = tonumber(pos.y) or 0.0
    local pz = tonumber(pos.z) or 0.0
    local fx, fy, fz = 1.0, 0.0, 0.0
    if okf and fwd then
        fx = tonumber(fwd.x) or 1.0
        fy = tonumber(fwd.y) or 0.0
        fz = tonumber(fwd.z) or 0.0
    end
    local fl = math.sqrt(fx * fx + fy * fy)
    if fl < 1e-4 then fx, fy, fl = 1.0, 0.0, 1.0 end

    local qi, qj, qk, qr = 0.0, 0.0, 0.0, 1.0
    if oko and ori then
        qi = tonumber(ori.i) or tonumber(ori.x) or 0.0
        qj = tonumber(ori.j) or tonumber(ori.y) or 0.0
        qk = tonumber(ori.k) or tonumber(ori.z) or 0.0
        qr = tonumber(ori.r) or tonumber(ori.w) or 1.0
    end
    return { x = px, y = py, z = pz, fx = fx / fl, fy = fy / fl, fz = fz, qi = qi, qj = qj, qk = qk, qr = qr }
end

-- Rotate the root 180 deg around world Z: the template's mesh front then faces the player
-- while its 180-rotated virtual camera looks forward into the scene.
local function front_facing_quat(qi, qj, qk, qr)
    return -qj, qi, qr, -qk
end

local function make_wt(x, y, z, qi, qj, qk, qr)
    if LiveView == nil or LiveView.MakeWorldTransform == nil then
        log_console("ERROR: LiveView redscript wrapper is not loaded (check r6\\scripts\\LiveView)")
        return nil
    end
    local ok, res = pcall(function()
        return LiveView.MakeWorldTransform(x, y, z, qi, qj, qk, qr)
    end)
    if not ok then
        log_console("ERROR MakeWorldTransform: " .. tostring(res))
        return nil
    end
    return res
end

local function call_liveview(name, ...)
    if LiveView == nil then
        return false, "NO_REDSCRIPT_WRAPPER"
    end
    local fn = LiveView[name]
    if type(fn) ~= "function" then
        return false, "NO_WRAPPER_" .. tostring(name)
    end
    local args = { ... }
    local ok, result = pcall(function() return fn(table.unpack(args)) end)
    return ok, result
end

local function try_despawn(entity)
    if entity == nil or exEntitySpawner == nil then return false end
    for _, name in ipairs({ "DespawnEntity", "Internal_DespawnEntity" }) do
        local fn = exEntitySpawner[name]
        if type(fn) == "function" then
            local ok, result = pcall(function() return fn(entity) end)
            if ok then return true end
        end
    end
    return false
end

local function remember_spawner_fields()
    if state.spawnerFields ~= nil or exEntitySpawner == nil then return end
    local fields = {}
    pcall(function()
        for k, v in pairs(exEntitySpawner) do
            fields[#fields + 1] = tostring(k) .. ":" .. type(v)
        end
    end)
    table.sort(fields)
    state.spawnerFields = table.concat(fields, ",")
    log_file("SPAWNER_FIELDS " .. state.spawnerFields)
end

local function spawn_internal(slotIdx, aspect, x, y, z, qi, qj, qk, qr, width, fov, projX, projY, areaMul, source, rawMode)
    if slotIdx == nil then
        log_console("ERROR: invalid slot (use 0..3 or a..d)")
        return "BAD_SLOT"
    end
    aspect = resolve_aspect(aspect)
    if aspect == nil then
        log_console("ERROR: unknown aspect (use 16:9, 2:1, 1:1, 4:3)")
        return "BAD_ASPECT"
    end
    width = tonumber(width) or DEFAULT_WIDTH
    fov = tonumber(fov) or DEFAULT_FOV
    local height = width / aspect.ratio
    local slotChar = SLOT_CHARS[slotIdx + 1]
    local paths = panel_paths(slotIdx, aspect.key)

    remember_spawner_fields()
    if exEntitySpawner == nil or type(exEntitySpawner.Spawn) ~= "function" then
        log_console("ERROR: exEntitySpawner.Spawn is unavailable")
        return "NO_SPAWNER"
    end

    -- Drop the previous native capture and best-effort despawn its entity.
    state.pending[slotIdx] = nil
    state.follow[slotIdx] = nil
    pcall(function() call_liveview("ClearSlot", slotIdx) end)
    local old = state.panels[slotIdx]
    if old and old.entity ~= nil then
        try_despawn(old.entity)
    end
    state.panels[slotIdx] = nil
    -- Queue width/height/fov overrides for the native capture (applied before auto-activation).
    pcall(function() call_liveview("QueueSpawnProps", slotIdx, width, height, fov) end)

    local wt = make_wt(x, y, z, qi, qj, qk, qr)
    if wt == nil then return "BAD_TRANSFORM" end

    local ok, entity = pcall(function()
        if CName ~= nil and CName.new ~= nil then
            return exEntitySpawner.Spawn(paths.ent, wt, CName.new("default"))
        end
        return exEntitySpawner.Spawn(paths.ent, wt)
    end)
    if not ok then
        local ok2, entity2 = pcall(function()
            return exEntitySpawner.Spawn(paths.ent, wt)
        end)
        ok, entity = ok2, entity2
    end
    if not ok then
        log_console("SPAWN_FAILED slot=" .. slotChar .. " path=" .. paths.ent .. " err=" .. tostring(entity))
        return "SPAWN_FAILED"
    end

    local now = os.clock()
    state.panels[slotIdx] = {
        entity = entity,
        aspect = aspect,
        width = width,
        height = height,
        fov = fov,
        pose = { x = x, y = y, z = z, qi = qi, qj = qj, qk = qk, qr = qr },
        active = false,
    }
    state.pending[slotIdx] = {
        aspect = aspect,
        width = width,
        height = height,
        fov = fov,
        projX = tonumber(projX),
        projY = tonumber(projY),
        areaMul = tonumber(areaMul),
        nextTry = now + ACTIVATE_DELAY,
        deadline = now + ACTIVATE_TIMEOUT,
        attempts = 0,
        path = paths.ent,
        raw = rawMode == true,
    }

    local line = string.format(
        "SPAWN slot=%s aspect=%s path=%s at=(%.3f,%.3f,%.3f) width=%.3f height=%.3f fov=%.1f source=%s result=%s",
        slotChar, aspect.label, paths.ent, x, y, z, width, height, fov, tostring(source or "?"), tostring(entity))
    log_console(line)
    return line
end

local function process_pending()
    local now = os.clock()
    for slotIdx = 0, SLOT_COUNT - 1 do
        local pd = state.pending[slotIdx]
        if pd ~= nil and now >= pd.nextTry then
            if now > pd.deadline then
                log_console(string.format("ACTIVATE_TIMEOUT slot=%s path=%s (native capture missing; verify archive and LiveViewCore log)",
                    SLOT_CHARS[slotIdx + 1], pd.path))
                state.pending[slotIdx] = nil
            else
                local okInfo, info = call_liveview("PanelInfo", slotIdx)
                local ready = okInfo and type(info) == "string" and not info:find("valid=0", 1, true)
                if ready then
                    pd.attempts = pd.attempts + 1
                    if not pd.raw then
                        call_liveview("SetSize", slotIdx, pd.width, pd.height)
                        call_liveview("SetFov", slotIdx, pd.fov)
                        if pd.projX ~= nil and pd.projY ~= nil then
                            call_liveview("SetProjection", slotIdx, pd.projX, pd.projY)
                        end
                        if pd.areaMul ~= nil then
                            call_liveview("SetAreaMultiplier", slotIdx, pd.areaMul)
                        end
                    end
                    local okAct, actResult = call_liveview("Activate", slotIdx, 1)
                    if okAct and type(actResult) == "string" and not actResult:find("NO_PANEL", 1, true) then
                        log_console("ACTIVATED slot=" .. SLOT_CHARS[slotIdx + 1] .. " " .. actResult)
                        local panel = state.panels[slotIdx]
                        if panel then panel.active = true end
                        state.pending[slotIdx] = nil
                    else
                        pd.nextTry = now + 0.5
                        if pd.attempts == 1 then
                            log_console("ACTIVATE_RETRY slot=" .. SLOT_CHARS[slotIdx + 1] .. " result=" .. tostring(actResult))
                        end
                    end
                else
                    pd.nextTry = now + 0.35
                end
            end
        end
    end
end

local function process_follow()
    for slotIdx = 0, SLOT_COUNT - 1 do
        local f = state.follow[slotIdx]
        if f ~= nil and state.pending[slotIdx] == nil then
            local pp = player_pose_for_spawn()
            if pp ~= nil then
                local x = pp.x + pp.fx * f.dist
                local y = pp.y + pp.fy * f.dist
                local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT + f.heightOffset
                local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
                call_liveview("SetPose", slotIdx, x, y, z, qi, qj, qk, qr)
            end
        end
    end
end

local function process_screen_follow()
    local sf = state.screenFollow
    if sf == nil then return end
    local pp = nil
    for idx, f in pairs(sf) do
        if pp == nil then pp = player_pose_for_spawn() end
        if pp ~= nil then
            local x = pp.x + pp.fx * f.dist
            local y = pp.y + pp.fy * f.dist
            local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT + f.heightOffset
            local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
            call_liveview("SetScreenPose", idx, x, y, z, qi, qj, qk, qr)
        end
    end
end

function LiveViewDev.Spawn(dist, aspect, width, fov, slot)
    slot = resolve_slot(slot)
    if slot == nil then
        log_console("ERROR: invalid slot")
        return "BAD_SLOT"
    end
    dist = tonumber(dist) or DEFAULT_DIST
    local resolved_aspect = resolve_aspect(aspect)
    if resolved_aspect == nil then
        log_console("ERROR: unknown aspect: " .. tostring(aspect) .. " (use 16:9, 2:1, 1:1, 4:3)")
        return "BAD_ASPECT"
    end
    aspect = resolved_aspect
    width = tonumber(width) or DEFAULT_WIDTH
    fov = tonumber(fov) or DEFAULT_FOV
    local pp = player_pose_for_spawn()
    if pp == nil then
        log_console("ERROR: player unavailable")
        return "NO_PLAYER"
    end
    local x = pp.x + pp.fx * dist
    local y = pp.y + pp.fy * dist
    local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT
    local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
    return spawn_internal(slot, aspect, x, y, z, qi, qj, qk, qr, width, fov, nil, nil, nil, "player")
end

local function spawn_at_player_raw(slotIdx, aspectKey, width, fov, source)
    local pp = player_pose_for_spawn()
    if pp == nil then return "NO_PLAYER" end
    local aspect = resolve_aspect(aspectKey)
    if aspect == nil then return "BAD_ASPECT" end
    width = tonumber(width) or DEFAULT_WIDTH
    fov = tonumber(fov) or DEFAULT_FOV
    local x = pp.x + pp.fx * DEFAULT_DIST
    local y = pp.y + pp.fy * DEFAULT_DIST
    local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT
    local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
    return spawn_internal(slotIdx, aspect, x, y, z, qi, qj, qk, qr, width, fov, nil, nil, nil, source, true)
end

-- Diagnostic baseline: spawn the game's shipped cut-portal template (asset only, no
-- Portal script). It is captured as slot 0 with aspect "ship"; no size/FOV edits are applied.
function LiveViewDev.SpawnShippedProbe(dist, rotate180)
    local slotIdx = 0
    local pp = player_pose_for_spawn()
    if pp == nil then return "NO_PLAYER" end
    dist = tonumber(dist) or DEFAULT_DIST
    if rotate180 == nil then rotate180 = true end
    local x = pp.x + pp.fx * dist
    local y = pp.y + pp.fy * dist
    local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT
    local qi, qj, qk, qr = pp.qi, pp.qj, pp.qk, pp.qr
    if rotate180 then qi, qj, qk, qr = front_facing_quat(qi, qj, qk, qr) end

    state.pending[slotIdx] = nil
    state.follow[slotIdx] = nil
    call_liveview("ClearSlot", slotIdx)
    local old = state.panels[slotIdx]
    if old and old.entity ~= nil then try_despawn(old.entity) end
    state.panels[slotIdx] = nil

    local wt = make_wt(x, y, z, qi, qj, qk, qr)
    if wt == nil then return "BAD_TRANSFORM" end
    local path = "base\\gameplay\\devices\\portals\\appearences\\portal_4x8m.ent"
    local ok, entity = pcall(function()
        if CName ~= nil and CName.new ~= nil then
            return exEntitySpawner.Spawn(path, wt, CName.new("default"))
        end
        return exEntitySpawner.Spawn(path, wt)
    end)
    if not ok then
        local ok2, entity2 = pcall(function() return exEntitySpawner.Spawn(path, wt) end)
        ok, entity = ok2, entity2
    end
    if not ok then
        log_console("SHIP_PROBE_SPAWN_FAILED err=" .. tostring(entity))
        return "SPAWN_FAILED"
    end
    local now = os.clock()
    state.panels[slotIdx] = {
        entity = entity,
        aspect = { key = "ship", ratio = 2.0, label = "shipped 4x8m", texW = 2048, texH = 1024 },
        width = 8.0,
        height = 4.0,
        fov = 100.0,
        pose = { x = x, y = y, z = z, qi = qi, qj = qj, qk = qk, qr = qr },
        active = false,
    }
    state.pending[slotIdx] = {
        raw = true,
        nextTry = now + ACTIVATE_DELAY,
        deadline = now + ACTIVATE_TIMEOUT,
        attempts = 0,
        path = path,
    }
    local line = string.format("SHIP_PROBE_SPAWN at=(%.3f,%.3f,%.3f) rotate180=%s result=%s",
        x, y, z, tostring(rotate180), tostring(entity))
    log_console(line)
    return line
end

-- Diagnostic 0: exact shipped template clone in our archive, original camera name/UI/dtex.
-- Captured into slot 0 (the plugin maps virtual_camera_portal to slot 0, aspect "ship").
function LiveViewDev.Diag0()
    local slotIdx = 0
    local pp = player_pose_for_spawn()
    if pp == nil then return "NO_PLAYER" end
    local x = pp.x + pp.fx * DEFAULT_DIST
    local y = pp.y + pp.fy * DEFAULT_DIST
    local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT
    local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
    state.pending[slotIdx] = nil
    state.follow[slotIdx] = nil
    call_liveview("ClearSlot", slotIdx)
    local old = state.panels[slotIdx]
    if old and old.entity ~= nil then try_despawn(old.entity) end
    state.panels[slotIdx] = nil
    local wt = make_wt(x, y, z, qi, qj, qk, qr)
    if wt == nil then return "BAD_TRANSFORM" end
    local path = "base\\liveview\\panels\\lv_d_diag0.ent"
    local ok, entity = pcall(function()
        if CName ~= nil and CName.new ~= nil then
            return exEntitySpawner.Spawn(path, wt, CName.new("default"))
        end
        return exEntitySpawner.Spawn(path, wt)
    end)
    if not ok then
        local ok2, entity2 = pcall(function() return exEntitySpawner.Spawn(path, wt) end)
        ok, entity = ok2, entity2
    end
    if not ok then
        log_console("DIAG0_SPAWN_FAILED err=" .. tostring(entity))
        return "SPAWN_FAILED"
    end
    local now = os.clock()
    state.panels[slotIdx] = {
        entity = entity,
        aspect = { key = "ship", ratio = 2.0, label = "diag0 shipped clone", texW = 2048, texH = 1024 },
        width = 8.0, height = 4.0, fov = 100.0,
        pose = { x = x, y = y, z = z, qi = qi, qj = qj, qk = qk, qr = qr },
        active = false,
    }
    state.pending[slotIdx] = { raw = true, nextTry = now + ACTIVATE_DELAY, deadline = now + ACTIVATE_TIMEOUT,
        attempts = 0, path = path }
    local line = string.format("DIAG0_SPAWN at=(%.3f,%.3f,%.3f) result=%s", x, y, z, tostring(entity))
    log_console(line)
    return line
end

-- Diagnostic 1: custom-archive cloned template + unique camera name, shipped widget/dtex,
-- no SetSize/SetFov/SetProjection calls before activation.
function LiveViewDev.Diag1()
    return spawn_at_player_raw(3, "diag1", 8.0, 100.0, "diag1")
end

-- Diagnostic 2: same as Diag1 but custom atlas/widget and shipped dtex.
function LiveViewDev.Diag2()
    return spawn_at_player_raw(3, "diag2", 8.0, 100.0, "diag2")
end

function LiveViewDev.SpawnAt(x, y, z, qi, qj, qk, qr, aspect, width, slot, fov)
    slot = resolve_slot(slot)
    return spawn_internal(slot, aspect, tonumber(x) or 0.0, tonumber(y) or 0.0, tonumber(z) or 0.0,
        tonumber(qi) or 0.0, tonumber(qj) or 0.0, tonumber(qk) or 0.0, tonumber(qr) or 1.0,
        tonumber(width) or DEFAULT_WIDTH, tonumber(fov) or DEFAULT_FOV, nil, nil, nil, "world")
end

-- Screen-only entities: mesh + WorldWidget + widget/atlas -> a slot's dtex. Their own virtual camera
-- and RTT are disabled in the asset (isEnabled=0): they have no recorder. Each reads the dtex of the
-- matching slot (a -> lv_stream_a_169.dtex, b -> lv_stream_b_169.dtex, c, d).
local SCREEN_PATHS = {
    [0] = "base\\liveview\\probe\\lv_screen_x.ent",
    [1] = "base\\liveview\\probe\\lv_screen_b.ent",
    [2] = "base\\liveview\\probe\\lv_screen_c.ent",
    [3] = "base\\liveview\\probe\\lv_screen_d.ent",
}

local function spawn_screen_path(path, dist, side)
    dist = tonumber(dist) or 5.5
    side = tonumber(side) or 0.0
    local pp = player_pose_for_spawn()
    if pp == nil then return "NO_PLAYER" end
    local rx, ry = pp.fy, -pp.fx
    local x = pp.x + pp.fx * dist + rx * side
    local y = pp.y + pp.fy * dist + ry * side
    local z = pp.z + EYE_HEIGHT_OFFSET - PANEL_ANCHOR_CAMERA_HEIGHT
    local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
    local wt = make_wt(x, y, z, qi, qj, qk, qr)
    if wt == nil then return "BAD_TRANSFORM" end
    local ok, entity = pcall(function()
        if CName ~= nil and CName.new ~= nil then
            return exEntitySpawner.Spawn(path, wt, CName.new("default"))
        end
        return exEntitySpawner.Spawn(path, wt)
    end)
    if not ok then
        log_console("SCREEN_SPAWN_FAILED path=" .. tostring(path) .. " err=" .. tostring(entity))
        return "SPAWN_FAILED"
    end
    local index = state.screenCount or 0
    state.screenCount = index + 1
    local line = string.format("SCREEN_SPAWNED index=%d path=%s at=(%.3f,%.3f,%.3f) dist=%.2f side=%.2f",
        index, path, x, y, z, dist, side)
    log_console(line)
    return line
end

-- Screen-only entity reading slot a's dtex (same as SpawnScreenFor(0, ...)).
function LiveViewDev.SpawnScreen(dist, side)
    return spawn_screen_path(SCREEN_PATHS[0], dist, side)
end

-- Screen-only entity reading the given slot's dtex (slot 0..3 or 'a'..'d').
function LiveViewDev.SpawnScreenFor(slot, dist, side)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    return spawn_screen_path(SCREEN_PATHS[slot], dist, side)
end

-- Hide/show a captured slot panel's own display only (mesh + WorldWidget). The virtual camera and
-- RTT keep running, so screen-only entities reading the slot's dtex keep showing the live feed.
-- Use this to make the recorder invisible (pinhole camera): Spawn() then Display(0, 0).
function LiveViewDev.Display(slot, enabled)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local on = 1
    if enabled == false or tonumber(enabled) == 0 then on = 0 end
    local ok, text = call_liveview("SetDisplay", slot, on)
    local line = "DISPLAY_CALL slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

-- Keep a screen-only entity floating `dist` metres in front of the player (attachment test).
function LiveViewDev.FollowScreen(index, enabled, dist, heightDelta)
    index = tonumber(index) or 0
    if enabled == false or tonumber(enabled) == 0 then
        state.screenFollow[index] = nil
        local line = "FOLLOW_SCREEN_OFF index=" .. tostring(index)
        log_console(line)
        return line
    end
    state.screenFollow[index] = {
        dist = tonumber(dist) or 4.0,
        heightOffset = tonumber(heightDelta) or 0.0,
    }
    local line = "FOLLOW_SCREEN_ON index=" .. tostring(index) .. string.format(" dist=%.2f heightDelta=%.2f",
        state.screenFollow[index].dist, state.screenFollow[index].heightOffset)
    log_console(line)
    return line
end

function LiveViewDev.ScreenInfo(index)
    index = tonumber(index) or 0
    local ok, text = call_liveview("ScreenInfo", index)
    local line = "SCREEN_INFO " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.Respawn(slot, aspect, width, fov)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local panel = state.panels[slot]
    aspect = resolve_aspect(aspect) or (panel and panel.aspect) or ASPECTS["169"]
    width = tonumber(width) or (panel and panel.width) or DEFAULT_WIDTH
    fov = tonumber(fov) or (panel and panel.fov) or DEFAULT_FOV
    if panel ~= nil and panel.pose ~= nil then
        local p = panel.pose
        return spawn_internal(slot, aspect, p.x, p.y, p.z, p.qi, p.qj, p.qk, p.qr, width, fov,
            nil, nil, nil, "respawn")
    end
    return LiveViewDev.Spawn(DEFAULT_DIST, aspect, width, fov, slot)
end

function LiveViewDev.Stop(slot)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    state.pending[slot] = nil
    state.follow[slot] = nil
    local panel = state.panels[slot]
    local ok, text = call_liveview("ClearSlot", slot)
    if panel and panel.entity ~= nil then
        try_despawn(panel.entity)
    end
    state.panels[slot] = nil
    local line = "STOP slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return line
end

function LiveViewDev.StopAll()
    local stopped = 0
    for slotIdx = 0, SLOT_COUNT - 1 do
        state.pending[slotIdx] = nil
        state.follow[slotIdx] = nil
        local panel = state.panels[slotIdx]
        if panel and panel.entity ~= nil then
            try_despawn(panel.entity)
            stopped = stopped + 1
        end
        state.panels[slotIdx] = nil
    end
    local ok, text = call_liveview("ClearAll")
    local line = "STOP_ALL local=" .. tostring(stopped) .. " native=" .. tostring(text)
    log_console(line)
    return line
end

function LiveViewDev.Activate(slot, enabled)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    if enabled == nil then enabled = 1 end
    local ok, text = call_liveview("Activate", slot, tonumber(enabled) or 1)
    local line = "ACTIVATE_CALL slot=" .. SLOT_CHARS[slot + 1] .. " ok=" .. tostring(ok) .. " " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.PanelInfo(slot)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local ok, text = call_liveview("PanelInfo", slot)
    if ok and type(text) == "string" and text:find("^slot= aspect= valid=0") then
        text = text:gsub("^slot= aspect=", "slot=" .. SLOT_CHARS[slot + 1] .. " aspect=-", 1)
    end
    local line = "PANEL_INFO slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.Status()
    local okp, ping = call_liveview("Ping")
    local oks, status = call_liveview("Status")
    if type(status) == "string" then
        local slotIdx = 0
        status = status:gsub("%| %[%] valid=", function()
            local label = "| [" .. SLOT_CHARS[slotIdx + 1] .. "] valid="
            slotIdx = slotIdx + 1
            return label
        end)
    end
    local line = "STATUS pingOk=" .. tostring(okp) .. " ping=" .. tostring(ping) .. " | statusOk=" .. tostring(oks) .. " " .. tostring(status)
    log_console(line)
    return line
end

function LiveViewDev.SetSize(slot, width, height)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    width = tonumber(width) or DEFAULT_WIDTH
    height = tonumber(height)
    if height == nil then
        local panel = state.panels[slot]
        height = width / ((panel and panel.aspect and panel.aspect.ratio) or (16.0 / 9.0))
    end
    local ok, text = call_liveview("SetSize", slot, width, height)
    local line = "SET_SIZE slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.SetFov(slot, fov)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local ok, text = call_liveview("SetFov", slot, tonumber(fov) or DEFAULT_FOV)
    local line = "SET_FOV slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.SetProjection(slot, x, y)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local ok, text = call_liveview("SetProjection", slot, tonumber(x) or 1.0, tonumber(y) or 1.0)
    local line = "SET_PROJECTION slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

function LiveViewDev.SetArea(slot, multiplier)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local ok, text = call_liveview("SetAreaMultiplier", slot, tonumber(multiplier) or 1.0)
    local line = "SET_AREA slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

-- A/B helper for the oblique-stretch investigation:
--   mode "aspect" (default): projectionPlaneSize = (1, height/width)
--   mode "square": projectionPlaneSize = (1, 1), matching the old portal template
--   mode "tv": projectionPlaneSize = (1, 0.45), matching shipped TV WorldWidgets
function LiveViewDev.ProjectionPreset(slot, mode)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local panel = state.panels[slot]
    local ratio = (panel and panel.aspect and panel.aspect.ratio) or (16.0 / 9.0)
    local name = tostring(mode or "aspect"):lower()
    local x, y = 1.0, 1.0 / ratio
    if name == "square" or name == "portal" then
        x, y = 1.0, 1.0
    elseif name == "tv" then
        x, y = 1.0, 0.45
    end
    local line = "PROJECTION_PRESET slot=" .. SLOT_CHARS[slot + 1] .. " mode=" .. name ..
        " target=(" .. fmt(x, 4) .. "," .. fmt(y, 4) .. ") " .. tostring(LiveViewDev.SetProjection(slot, x, y))
    return line
end

function LiveViewDev.SetPose(slot, x, y, z, qi, qj, qk, qr)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    local ok, text = call_liveview("SetPose", slot, tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0,
        tonumber(qi) or 0, tonumber(qj) or 0, tonumber(qk) or 0, tonumber(qr) or 1)
    local line = "SET_POSE slot=" .. SLOT_CHARS[slot + 1] .. " " .. tostring(text)
    log_console(line)
    return text
end

-- Optional dev mode: keep the panel floating `dist` metres in front of the player.
function LiveViewDev.Follow(slot, enabled, dist, heightDelta)
    slot = resolve_slot(slot)
    if slot == nil then return "BAD_SLOT" end
    if enabled == false or tonumber(enabled) == 0 then
        state.follow[slot] = nil
        local line = "FOLLOW_OFF slot=" .. SLOT_CHARS[slot + 1]
        log_console(line)
        return line
    end
    state.follow[slot] = {
        dist = tonumber(dist) or DEFAULT_DIST,
        heightOffset = tonumber(heightDelta) or 0.0,
    }
    local line = "FOLLOW_ON slot=" .. SLOT_CHARS[slot + 1] .. string.format(" dist=%.2f heightDelta=%.2f",
        state.follow[slot].dist, state.follow[slot].heightOffset)
    log_console(line)
    return line
end

function LiveViewDev.ProbeSpawner()
    remember_spawner_fields()
    local line = "PROBE_SPAWNER fields=" .. tostring(state.spawnerFields)
    log_console(line)
    return line
end

function LiveViewDev.Help()
    local lines = {
        "LiveViewDev commands (CET console):",
        "  GetMod(\"LiveViewDev\").Spawn(dist=4, aspect='16:9', width=3.2, fov=90, slot=0) -- spawn ahead, auto-activate at ~0.85s",
        "  GetMod(\"LiveViewDev\").SpawnAt(x,y,z, qi,qj,qk,qr, aspect, width, slot, fov) -- explicit world pose",
        "  GetMod(\"LiveViewDev\").Respawn(slot, aspect, width, fov) -- replace slot at same pose with another aspect/size",
        "  GetMod(\"LiveViewDev\").SpawnShippedProbe(dist=4, rotate180=true) -- baseline using shipped portal_4x8m.ent asset",
        "  GetMod(\"LiveViewDev\").Diag0() -- exact clone of shipped template in custom archive",
        "  GetMod(\"LiveViewDev\").Diag1() -- unique camera + shipped widget/dtex in custom archive",
        "  GetMod(\"LiveViewDev\").Diag2() -- unique camera + shipped dtex + custom atlas/widget",
        "  GetMod(\"LiveViewDev\").SpawnScreen(dist=5.5, side=0) -- separation probe: screen-only panel showing slot a dtex",
        "  GetMod(\"LiveViewDev\").SpawnScreenFor(slot, dist=5.5, side=0) -- screen-only panel reading the given slot dtex (a..d)",
        "  GetMod(\"LiveViewDev\").FollowScreen(index=0, on, dist=4, heightDelta=0) -- screen-only entity floats with the player",
        "  GetMod(\"LiveViewDev\").Display(slot, 0|1) -- hide/show a slot panel visually; RTT keeps recording (invisible recorder)",
        "  GetMod(\"LiveViewDev\").ScreenInfo(index=0) -- native info for a tracked screen-only entity",
        "  GetMod(\"LiveViewDev\").Follow(slot, on, dist=4, heightDelta=0) -- optional floating-in-front mode",
        "  GetMod(\"LiveViewDev\").Status(); LiveViewDev.PanelInfo(slot); LiveViewDev.Stop(slot); LiveViewDev.StopAll()",
        "  GetMod(\"LiveViewDev\").SetSize(slot, width[, height]); LiveViewDev.SetFov(slot, fov)",
        "  GetMod(\"LiveViewDev\").SetProjection(slot, x, y); LiveViewDev.ProjectionPreset(slot, 'aspect'|'square'|'tv')",
        "  GetMod(\"LiveViewDev\").SetArea(slot, multiplier); LiveViewDev.Activate(slot, 1|0)",
        "  Aspects: 16:9 (1920x1080), 2:1 (2048x1024), 1:1 (1024x1024), 4:3 (1440x1080). Slots: 0..3 or 'a'..'d'.",
        "  Always call these from the CET console through GetMod(\"LiveViewDev\").",
    }
    for _, line in ipairs(lines) do log_console(line) end
    return table.concat(lines, "\n")
end

-- Global console aliases.
function LiveViewSpawn(...) return LiveViewDev.Spawn(...) end
function LiveViewStopAll() return LiveViewDev.StopAll() end
function LiveViewStatus() return LiveViewDev.Status() end
function LiveViewInfo(slot) return LiveViewDev.PanelInfo(slot) end

-- Public-API forwarders: same names as the redscript class LiveView, so both calling styles work:
--   LiveView.SpawnPanel(...)                      (redscript class exposed by CET as a Lua global)
--   GetMod("LiveViewDev").SpawnPanel(...)         (this mod's table, same call)
local API_FORWARD = {
    "Version", "SlotCount", "ScreenCount",
    "SpawnPanel", "SpawnPanelAt", "ReplacePanel", "StopPanel", "StopAllPanels", "ActivatePanel",
    "SetPanelPose", "SetPanelSize", "SetPanelFov", "SetPanelProjection", "SetPanelProjectionPreset",
    "SetPanelArea", "SetPanelDisplayVisible",
    "SpawnScreen", "SetScreenPose", "GetScreenInfo",
    "AttachRecorderToPlayer", "AttachRecorderToTarget", "AttachRendererToPlayer", "AttachRendererToTarget",
    "DetachRecorder", "DetachRenderer", "DebugPlayerPose",
}
for _, name in ipairs(API_FORWARD) do
    LiveViewDev[name] = function(...)
        local fn = LiveView and LiveView[name]
        if fn == nil then
            return "NO_LIVEVIEW_API: class LiveView function " .. tostring(name) .. " not found (check LiveView.reds compiled)"
        end
        local ok, res = pcall(fn, ...)
        if not ok then
            return "API_ERROR: " .. tostring(res)
        end
        log_console(tostring(name) .. " -> " .. tostring(res))
        return res
    end
end

registerForEvent("onInit", function()
    state.pending = {}
    state.follow = {}
    state.panels = {}
    state.screenCount = 0
    state.screenFollow = {}
    pcall(function() call_liveview("ResetRuntime") end)
    log_console("LiveViewDev loaded. Type GetMod(\"LiveViewDev\").Help() in the CET console.")
end)

registerForEvent("onUpdate", function(delta)
    process_pending()
    process_follow()
    process_screen_follow()
end)

return LiveViewDev
