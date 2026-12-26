-- LivePanelDev: minimal CET console helper for the LivePanel example.
-- Commands (CET console):
--   GetMod("LivePanelDev").Spawn()                                  -- spawn Strategy 1 shipped template
--   GetMod("LivePanelDev").Spawn("base\\livepanel\\panels\\lp_a_169.ent") -- spawn Strategy 2 clone
--   GetMod("LivePanelDev").Info()
--   GetMod("LivePanelDev").On() / .Off()
-- Activation happens automatically ~1 s after Spawn (entities assemble asynchronously).

local LivePanelDev = {}
local pending = false
local pendingSince = 0

local function log(msg)
    print("[LivePanel] " .. tostring(msg))
end

local function player_pose()
    local p = Game.GetPlayer()
    if not p then return nil end
    local okp, pos = pcall(function() return p:GetWorldPosition() end)
    local okf, fwd = pcall(function() return p:GetWorldForward() end)
    local oko, ori = pcall(function() return p:GetWorldOrientation() end)
    if not okp or not pos then return nil end
    local fx, fy = 1.0, 0.0
    if okf and fwd then
        fx = tonumber(fwd.x) or 1.0
        fy = tonumber(fwd.y) or 0.0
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
    return { x = tonumber(pos.x) or 0.0, y = tonumber(pos.y) or 0.0, z = tonumber(pos.z) or 0.0,
        fx = fx / fl, fy = fy / fl, qi = qi, qj = qj, qk = qk, qr = qr }
end

-- Rotate 180 degrees around the vertical axis so the template's front faces the player.
local function front_facing_quat(qi, qj, qk, qr)
    return -qj, qi, qr, -qk
end

function LivePanelDev.Spawn(entityPath, dist)
    if LivePanel == nil then
        return "NO_REDSCRIPT_WRAPPER (LivePanel class missing)"
    end
    dist = tonumber(dist) or 4.0
    entityPath = entityPath or "base\\gameplay\\devices\\portals\\appearences\\portal_4x8m.ent"
    local pp = player_pose()
    if pp == nil then return "NO_PLAYER" end
    local x = pp.x + pp.fx * dist
    local y = pp.y + pp.fy * dist
    local z = pp.z + 1.58 - 1.6  -- eye height 1.58; template camera sits +1.6 above the entity root
    local qi, qj, qk, qr = front_facing_quat(pp.qi, pp.qj, pp.qk, pp.qr)
    local wt = LivePanel.MakeWorldTransform(x, y, z, qi, qj, qk, qr)
    local ok, entity = pcall(function()
        return exEntitySpawner.Spawn(entityPath, wt, CName.new("default"))
    end)
    if not ok then
        return "SPAWN_FAILED: " .. tostring(entity)
    end
    pending = true
    pendingSince = os.clock()
    local msg = string.format("SPAWNED %s at (%.2f, %.2f, %.2f)", tostring(entityPath), x, y, z)
    log(msg)
    return msg
end

function LivePanelDev.Info()
    if LivePanel == nil then return "NO_REDSCRIPT_WRAPPER" end
    return LivePanel.Info()
end

function LivePanelDev.On()
    if LivePanel == nil then return "NO_REDSCRIPT_WRAPPER" end
    local r = LivePanel.Activate(1)
    log(r)
    return r
end

function LivePanelDev.Off()
    if LivePanel == nil then return "NO_REDSCRIPT_WRAPPER" end
    local r = LivePanel.Activate(0)
    log(r)
    return r
end

registerForEvent("onInit", function()
    -- Forget cached native component pointers after a save/session load.
    pcall(function()
        if LivePanel ~= nil then LivePanel.Reset() end
    end)
    log("LivePanelDev loaded")
end)

registerForEvent("onUpdate", function(delta)
    if not pending then return end
    if os.clock() - pendingSince < 1.0 then return end
    pending = false
    local info = tostring(LivePanel.Info())
    log("INFO " .. info)
    if info:find("captured=1", 1, true) then
        local r = LivePanel.Activate(1)
        log(r)
    else
        log("NOT_CAPTURED: check the camera name in LivePanelCore.cpp matches your entity, and the asset/archive is loaded")
    end
end)

return LivePanelDev
