-- Run after spawning in a disposable map, while standing still.
-- Server: lua_openscript opgm_player_bindings_test.lua
-- Client: lua_openscript_cl opgm_player_bindings_test.lua

local realm = SERVER and "server" or "client"
local passed, failed, skipped = 0, 0, 0

local function report(status, name, reason)
    local suffix = reason and (" (" .. reason .. ")") or ""
    print(("[OPGM Player/%s] %s %s%s"):format(realm, status, name, suffix))
end

local function check(name, run)
    local ok, err = pcall(run)
    if ok then
        passed = passed + 1
        report("PASS", name)
    else
        failed = failed + 1
        report("FAIL", name, tostring(err))
    end
end

local function skip(name, reason)
    skipped = skipped + 1
    report("SKIP", name, reason)
end

local function summary()
    report("RESULT", ("%d pass, %d fail, %d skip"):format(passed, failed, skipped))
end

local shared = {
    "GetCanWalk", "SetCanWalk", "StartWalking", "StopWalking", "IsWalking",
    "StartSprinting", "StopSprinting", "GetSuitPower", "GetViewPunchVelocity",
    "SetViewPunchVelocity", "GetEntityInUse", "UserID", "GetPlayerInfo",
    "PacketLoss", "MotionSensorPos", "IsWorldClicking", "IsWorldClickingDisabled"
}
local serverOnly = {
    "AllowImmediateDecalPainting", "Ban", "DetonateTripmines", "DisableWorldClicking", "DropNamedWeapon",
    "GetPreferredCarryAngles", "GetTimeoutSeconds", "IPAddress", "IsTimingOut",
    "Kick", "Lock", "OwnerSteamID64", "PickupWeapon", "Say", "SetActiveWeapon",
    "SetActivity", "SetDeaths", "SetFrags", "SetLastHitGroup", "SetSuitPower", "SprayDecal",
    "StopZooming", "TimeConnected", "TraceHullAttack", "UnLock"
}
local clientOnly = {"GetFriendStatus", "IsVoiceAudible", "GetFlashlightColor", "SetFlashlightColor"}
local meta = FindMetaTable("Player")

local function expectMethods(names, present)
    for _, name in ipairs(names) do
        check(name .. (present and " registered" or " excluded"), function()
            if present then
                assert(type(meta[name]) == "function", "missing from Player")
            else
                assert(meta[name] == nil, "unexpected binding in this realm")
            end
        end)
    end
end

expectMethods(shared, true)
expectMethods(serverOnly, SERVER)
expectMethods(clientOnly, CLIENT)
expectMethods({"RunConsoleCommand"}, SERVER and BRANCH == "dev")

local ply
if SERVER then
    -- Avoid auto-selecting an arbitrary player when running a listen server.
    local humans = player.GetHumans()
    if #humans == 1 then ply = humans[1] end
else
    ply = LocalPlayer()
end
if not IsValid(ply) then
    skip("runtime checks", "spawn first; server tests require exactly one human")
    summary()
    return
end

local function finite(value)
    return type(value) == "number" and value == value and math.abs(value) < math.huge
end

local function restoring(run, restore)
    local ok, err = pcall(run)
    local restored, restoreErr = pcall(restore)
    assert(restored, "restore failed: " .. tostring(restoreErr))
    if not ok then error(err, 0) end
end

local function assertNumberInRange(value, min, max)
    assert(finite(value) and value >= min and value <= max, "number outside expected range")
end

check("UserID agrees with GetPlayerInfo", function()
    local userID = ply:UserID()
    assert(finite(userID) and userID >= 0, "invalid user ID")
    local info = ply:GetPlayerInfo()
    assert(type(info) == "table", "expected player info")
    assert(info.userid == userID, "player info carries a different user ID")
    assert(type(info.name) == "string" and type(info.fakeplayer) == "boolean", "bad player info")
    assert(type(info.customfiles) == "table", "missing custom file table")
end)
check("GetEntityInUse return type", function()
    local ent = ply:GetEntityInUse()
    assert(ent == nil or isentity(ent), "expected Entity, NULL or nil")
end)
check("world-clicking getter types", function()
    assert(type(ply:IsWorldClicking()) == "boolean", "expected active state")
    assert(type(ply:IsWorldClickingDisabled()) == "boolean", "expected disabled flag")
end)
check("PacketLoss percentage", function()
    assertNumberInRange(ply:PacketLoss(), 0, 100)
end)
check("GetSuitPower percentage", function()
    assertNumberInRange(ply:GetSuitPower(), 0, 100)
end)
check("MotionSensorPos endpoints and invalid indices", function()
    assert(isvector(ply:MotionSensorPos(0)), "missing first bone Vector")
    assert(isvector(ply:MotionSensorPos(19)), "missing last bone Vector")
    assert(select("#", ply:MotionSensorPos(-1)) == 0, "negative index should return no values")
    assert(select("#", ply:MotionSensorPos(20)) == 0, "out-of-range index should return no values")
end)
check("GetCanWalk rejects NULL self", function()
    local ok = pcall(meta.GetCanWalk, NULL)
    assert(not ok, "invalid Player accepted")
end)
check("SetViewPunchVelocity round trip", function()
    local original = ply:GetViewPunchVelocity()
    assert(isangle(original), "expected Angle")
    restoring(function()
        ply:SetViewPunchVelocity(Angle(1, 2, 3))
        local actual = ply:GetViewPunchVelocity()
        assert(isangle(actual) and actual.p == 1 and actual.y == 2 and actual.r == 3, "velocity mismatch")
    end, function()
        ply:SetViewPunchVelocity(original)
    end)
end)
check("SetCanWalk boolean round trip", function()
    local original = ply:GetCanWalk()
    local walking, speed = ply:IsWalking(), ply:GetMaxSpeed()
    assert(type(original) == "boolean", "expected boolean")
    restoring(function()
        ply:SetCanWalk(not original)
        assert(ply:GetCanWalk() == not original, "setting did not stick")
    end, function()
        ply:SetCanWalk(original)
        if original and walking and not ply:IsWalking() then ply:StartWalking() end
        ply:SetMaxSpeed(speed)
    end)
end)
if ply:Alive() and not ply:InVehicle() and ply:OnGround() and not ply:IsSprinting() then
    check("StartWalking / StopWalking", function()
        local canWalk, walking, speed = ply:GetCanWalk(), ply:IsWalking(), ply:GetMaxSpeed()
        assert(type(walking) == "boolean", "expected walking state")
        restoring(function()
            ply:SetCanWalk(true)
            ply:StartWalking()
            assert(ply:IsWalking(), "StartWalking did not enter walking state")
            ply:StopWalking()
            assert(not ply:IsWalking(), "StopWalking did not leave walking state")
        end, function()
            ply:SetCanWalk(true)
            if walking then ply:StartWalking() else ply:StopWalking() end
            ply:SetCanWalk(canWalk)
            ply:SetMaxSpeed(speed)
        end)
    end)
else
    skip("StartWalking / StopWalking", "requires a live grounded player outside a vehicle")
end

if CLIENT then
    check("GetFriendStatus result", function()
        local valid = {
            blocked = true, friend = true, none = true, requested = true,
            requestrecipient = true, error_bot = true, error_noplayer = true,
            error_nofriendid = true, error_steamworks = true
        }
        assert(valid[ply:GetFriendStatus()], "unknown relationship result")
    end)
    check("IsVoiceAudible returns boolean", function()
        assert(type(ply:IsVoiceAudible()) == "boolean", "expected boolean")
    end)
    check("flashlight color RGBA round trip and nil reset", function()
        local function matches(color, r, g, b, a)
            return color and color.r == r and color.g == g and color.b == b and color.a == a
        end
        local original = ply:GetFlashlightColor()
        restoring(function()
            ply:SetFlashlightColor(Color(25, 110, 205, 170))
            assert(matches(ply:GetFlashlightColor(), 25, 110, 205, 170), "RGBA did not round trip")
            ply:SetFlashlightColor(nil)
            assert(matches(ply:GetFlashlightColor(), 255, 255, 255, 255), "nil did not reset to white")
        end, function()
            ply:SetFlashlightColor(original)
        end)
    end)
    check("GetBots contains only bots", function()
        for _, bot in ipairs(player.GetBots()) do
            assert(IsValid(bot) and bot:IsBot(), "invalid or human entry")
        end
    end)
else
    check("DisableWorldClicking round trip", function()
        local original = ply:IsWorldClickingDisabled()
        restoring(function()
            ply:DisableWorldClicking(not original)
            assert(ply:IsWorldClickingDisabled() == not original, "setting did not stick")
        end, function()
            ply:DisableWorldClicking(original)
        end)
    end)
    check("connection getters return expected types", function()
        assert(type(ply:IPAddress()) == "string", "expected address string")
        assert(type(ply:IsTimingOut()) == "boolean", "expected timeout state")
        assert(finite(ply:GetTimeoutSeconds()), "expected timeout interval")
        assert(finite(ply:TimeConnected()), "expected connected duration")
        local ownerID = ply:OwnerSteamID64()
        assert(type(ownerID) == "string" and ownerID:match("^%d+$"), "expected a decimal ID string")
    end)
    check("GiveAmmo zero returns no values", function()
        local before = ply:GetAmmoCount("Pistol")
        assert(select("#", ply:GiveAmmo(0, "Pistol", true)) == 0, "expected zero results")
        assert(ply:GetAmmoCount("Pistol") == before, "zero amount changed ammo")
    end)
    for _, pair in ipairs({{"Deaths", "SetDeaths"}, {"Frags", "SetFrags"}}) do
        check(pair[2] .. " round trip", function()
            local get, set = ply[pair[1]], ply[pair[2]]
            local original = get(ply)
            local target = original == 1 and 2 or 1
            restoring(function()
                set(ply, target)
                assert(get(ply) == target, "score value mismatch")
            end, function()
                set(ply, original)
            end)
        end)
    end
    check("SetSuitPower round trip", function()
        local original = ply:GetSuitPower()
        local target = original == 50 and 60 or 50
        restoring(function()
            ply:SetSuitPower(target)
            assert(math.abs(ply:GetSuitPower() - target) < 0.01, "charge mismatch")
        end, function()
            ply:SetSuitPower(original)
        end)
    end)
    check("SetLastHitGroup round trip", function()
        local original = ply:LastHitGroup()
        local target = original == HITGROUP_HEAD and HITGROUP_CHEST or HITGROUP_HEAD
        restoring(function()
            ply:SetLastHitGroup(target)
            assert(ply:LastHitGroup() == target, "hit group mismatch")
        end, function()
            ply:SetLastHitGroup(original)
        end)
    end)
    check("DropNamedWeapon ignores an unknown class", function()
        local original = ply:GetActiveWeapon()
        ply:DropNamedWeapon("weapon_opgm_player_probe_missing")
        assert(ply:GetActiveWeapon() == original, "active weapon changed")
    end)
    local active = ply:GetActiveWeapon()
    if IsValid(active) then
        check("PickupWeapon rejects an owned weapon entity", function()
            assert(ply:PickupWeapon(active) == false, "owned weapon should not be picked up")
            assert(ply:GetActiveWeapon() == active, "active weapon changed")
        end)
    else
        skip("PickupWeapon ownership check", "equip a weapon first")
    end
    local startPos = ply:EyePos()
    local endPos = startPos + ply:GetAimVector() * 8
    local mins, maxs = Vector(-1, -1, -1), Vector(1, 1, 1)
    local nearbyHit = util.TraceHull({
        start = startPos, endpos = endPos, mins = mins, maxs = maxs,
        mask = MASK_SHOT_HULL, filter = ply
    })
    if nearbyHit.Hit then
        skip("TraceHullAttack miss", "look away from nearby surfaces or entities")
    else
        check("TraceHullAttack miss", function()
            local hit = ply:TraceHullAttack(startPos, endPos, mins, maxs, 0, DMG_GENERIC, 0, false)
            assert(not IsValid(hit), "empty trace returned a valid entity")
        end)
    end
end

summary()
