-- WarbandCamp/Core/Warband.lua
-- Warband Camp state: parse the server's CHAT_MSG_SYSTEM replies to `.camp`
-- commands (supports both Simplified Chinese and English server notices).

local addonName = "WarbandCamp"
local WBC = _G[addonName] or {}
_G[addonName] = WBC

local W = {
    probed  = false,   -- have we heard ANY .camp status yet this session
    enabled = nil,     -- false only after the literal not-enabled line
    hasCamp = nil,
    zone    = nil,
    privacy = nil,
    count   = nil,     -- props placed
    cap     = nil,     -- prop cap; nil = unlimited (MaxProps=0) or unknown
    gomoveDisabled = false,
}
WBC.Warband = W

-- UI refresh hooks (the tab registers one).
local callbacks = {}
function W.OnChange(fn) table.insert(callbacks, fn) end
local function notify()
    for _, fn in ipairs(callbacks) do pcall(fn) end
end

local function strip(msg)
    return (msg:gsub("|c%x%x%x%x%x%x%x%x", ""):gsub("|r", ""))
end

-- Silent probe (no history entry). Delay lets claim/leave settle server-side.
function W.Probe(delay)
    WBC.After(delay or 0, function() SendChatMessage(".camp", "SAY") end)
end

-- Parse one system line. Returns true if it was a Warband line.
function W.ParseSystem(msg)
    if type(msg) ~= "string" then return false end
    msg = strip(msg)

    if msg:find("GOMove.*disabled", 1) or msg:find("building tools are disabled", 1, true) then
        W.gomoveDisabled = true
        notify()
        return true
    end

    if msg:find("Warband Camps are not enabled", 1, true)
        or msg:find("本服暂未启用战团营地功能", 1, true) then
        W.probed, W.enabled = true, false
        notify(); return true
    end

    if msg:find("You have no Warband Camp yet", 1, true)
        or msg:find("You have no camp%.", 1)
        or msg:find("你还没有建立战团营地", 1, true)
        or msg:find("你还没有建立营地", 1, true) then
        W.probed, W.enabled, W.hasCamp = true, true, false
        W.zone, W.count, W.cap, W.privacy = nil, nil, nil, nil
        notify(); return true
    end

    -- Chinese camp status with privacy & cap
    local zCP, pCP, nCP, mCP = msg:match("你的战团营地位于 (.-)（权限：(.-)），已摆放 (%d+) / (%d+) 件物件")
    if zCP then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.privacy, W.count, W.cap = zCP, pCP, tonumber(nCP), tonumber(mCP)
        notify(); return true
    end

    -- Chinese camp status with privacy unlimited
    local zCPU, pCPU, nCPU = msg:match("你的战团营地位于 (.-)（权限：(.-)），已摆放 (%d+) 件物件")
    if zCPU then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.privacy, W.count, W.cap = zCPU, pCPU, tonumber(nCPU), nil
        notify(); return true
    end

    -- English camp status with privacy & cap
    local zoneP, privP, nP, mP = msg:match("Your Warband Camp is in (.-) %(Privacy: (.-)%), with (%d+) of (%d+) things set up")
    if zoneP then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.privacy, W.count, W.cap = zoneP, privP, tonumber(nP), tonumber(mP)
        notify(); return true
    end

    -- English camp status with privacy unlimited
    local zonePU, privPU, nPU = msg:match("Your Warband Camp is in (.-) %(Privacy: (.-)%), with (%d+) things set up")
    if zonePU then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.privacy, W.count, W.cap = zonePU, privPU, tonumber(nPU), nil
        notify(); return true
    end

    local zone, n, m = msg:match("Your Warband Camp is in (.-), with (%d+) of (%d+) things set up")
    if zone then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.count, W.cap = zone, tonumber(n), tonumber(m)
        notify(); return true
    end
    local zone2, n2 = msg:match("Your Warband Camp is in (.-), with (%d+) things set up")
    if zone2 then
        W.probed, W.enabled, W.hasCamp = true, true, true
        W.zone, W.count, W.cap = zone2, tonumber(n2), nil
        notify(); return true
    end

    -- Place / station success (zhCN & enUS)
    local cn, cm = msg:match("已[摆安][放置] .-（(%d+) / (%d+)）")
    if cn then
        W.enabled, W.hasCamp = true, true
        W.count, W.cap = tonumber(cn), tonumber(cm)
        notify(); return true
    end
    local cs = msg:match("已[摆安][放置] .-（当前共 (%d+) 件）")
    if cs then
        W.enabled, W.hasCamp = true, true
        W.count = tonumber(cs)
        notify(); return true
    end

    local pn, pm = msg:match("set up %((%d+) of (%d+)%)")
    if pn then
        W.enabled, W.hasCamp = true, true
        W.count, W.cap = tonumber(pn), tonumber(pm)
        notify(); return true
    end
    local ps = msg:match("set up %((%d+) so far%)")
    if ps then
        W.enabled, W.hasCamp = true, true
        W.count = tonumber(ps)
        notify(); return true
    end

    -- Cap reached (zhCN & enUS)
    local cfull = msg:match("你的营地已满（上限 (%d+) 件）")
    if cfull then
        W.enabled, W.hasCamp = true, true
        W.count = tonumber(cfull)
        if W.cap == nil then W.cap = tonumber(cfull) end
        notify(); return true
    end
    local full = msg:match("Your camp is full %((%d+) things%)")
    if full then
        W.enabled, W.hasCamp = true, true
        W.count = tonumber(full)
        if W.cap == nil then W.cap = tonumber(full) end
        notify(); return true
    end

    -- Packed away (undo / remove success)
    if msg:find("packed away", 1, true) or msg:find("已收起", 1, true) then
        if W.count and W.count > 0 then W.count = W.count - 1 end
        notify(); return true
    end

    -- Privacy update (zhCN & enUS)
    local newPrivCN = msg:match("营地访问权限已更新为：(.-)。")
    if not newPrivCN then newPrivCN = msg:match("营地访问权限已更新为：(.-)$") end
    if newPrivCN then
        W.privacy = WBC.Trim(newPrivCN)
        notify(); return true
    end
    local newPriv = msg:match("Camp privacy updated to: (.-)%(")
    if not newPriv then newPriv = msg:match("Camp privacy updated to: (.-)$") end
    if newPriv then
        W.privacy = WBC.Trim(newPriv)
        notify(); return true
    end

    -- Claim success (zhCN & enUS)
    if msg:find("This ground is yours", 1, true)
        or msg:find("这块土地归你了", 1, true) then
        W.enabled, W.hasCamp = true, true
        W.Probe(2)                      -- fetch zone + counts
        notify(); return true
    end

    -- Break / struck camp (zhCN & enUS)
    if msg:find("Your camp has been struck", 1, true)
        or msg:find("released its camp", 1, true)
        or msg:find("你已拔营解散", 1, true) then
        W.hasCamp = false
        W.zone, W.count, W.cap, W.privacy = nil, nil, nil, nil
        notify(); return true
    end

    return false
end

-- ─── Wiring ────────────────────────────────────────────────────────────────
local listener = CreateFrame("Frame")
listener:RegisterEvent("CHAT_MSG_SYSTEM")
listener:SetScript("OnEvent", function(_, _, msg) W.ParseSystem(msg) end)

-- One probe per session, shortly after login so the world is settled.
WBC.AddLogin(function() W.Probe(5) end)
