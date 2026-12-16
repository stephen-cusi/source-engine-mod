-- Run with lua_openscript / lua_openscript_cl opgm_weapon_bindings_test.lua.
-- The client optionally reads the active weapon. The server uses a temporary
-- unowned pistol and removes it even when a check fails.
local realm = SERVER and "server" or "client"
local pass, fail, skip = 0, 0, 0

local function check(name, fn)
    local ok, err = pcall(fn)
    if ok then
        pass = pass + 1
        print("[OPGM Weapon/" .. realm .. "] PASS " .. name)
    else
        fail = fail + 1
        print("[OPGM Weapon/" .. realm .. "] FAIL " .. name .. ": " .. tostring(err))
    end
end

local function skipped(name)
    skip = skip + 1
    print("[OPGM Weapon/" .. realm .. "] SKIP " .. name)
end

local meta = FindMetaTable("Weapon")
local shared = {
    "AllowsAutoSwitchFrom", "AllowsAutoSwitchTo", "CallOnClient", "Clip1", "Clip2",
    "DefaultReload", "GetActivity", "GetDeploySpeed", "GetHoldType", "GetMaxClip1", "GetMaxClip2",
    "GetNextPrimaryFire", "GetNextSecondaryFire", "GetPrimaryAmmoType", "GetPrintName",
    "GetSecondaryAmmoType", "GetSlot", "GetSlotPos", "GetWeaponViewModel", "GetWeaponWorldModel",
    "GetWeight", "HasAmmo", "IsScripted", "IsWeapon", "IsWeaponVisible", "LastShootTime",
    "SendWeaponAnim", "SetActivity", "SetClip1", "SetClip2", "SetDeploySpeed", "SetHoldType",
    "SetLastShootTime", "SetNextPrimaryFire", "SetNextSecondaryFire"
}

for _, name in ipairs(shared) do
    check(name .. " registered", function()
        assert(type(meta and meta[name]) == "function")
    end)
end

check("IsCarriedByLocalPlayer realm", function()
    assert((type(meta and meta.IsCarriedByLocalPlayer) == "function") == CLIENT)
end)

check("foreign userdata is rejected", function()
    local accepted = pcall(meta.Clip1, Vector(1, 0, 1))
    assert(not accepted)
end)

check("direct Weapon metatable predicate", function()
    local isWeapon = rawget(meta, "IsWeapon")
    local weaponToString = rawget(meta, "__tostring")
    assert(type(isWeapon) == "function")
    assert(isWeapon(NULL) == true and isWeapon(Vector()) == true)
    assert(type(weaponToString) == "function")
    assert(weaponToString(NULL) == "Weapon [NULL]")
end)

local fixture
if SERVER then
    fixture = ents.Create("weapon_pistol")
else
    local ply = LocalPlayer()
    fixture = IsValid(ply) and ply:GetActiveWeapon() or NULL
end

if IsValid(fixture) then
    check("weapon state", function()
        assert(meta.IsWeapon(fixture))
        assert(type(meta.IsScripted(fixture)) == "boolean")
        assert(type(meta.GetPrintName(fixture)) == "string")
        assert(type(meta.GetWeaponViewModel(fixture)) == "string")
        assert(type(meta.GetWeaponWorldModel(fixture)) == "string")
        assert(type(meta.GetDeploySpeed(fixture)) == "number")
        assert(meta.GetDeploySpeed(fixture) >= 0.1 - 1e-7)
    end)
    check("invalid activity is rejected", function()
        assert(not pcall(meta.SendWeaponAnim, fixture, -1))
    end)
    if SERVER then
        check("clips truncate fractional values", function()
            meta.SetClip1(fixture, 4.5)
            meta.SetClip2(fixture, 3.5)
            assert(meta.Clip1(fixture) == 4 and meta.Clip2(fixture) == 3)
        end)
        check("native deploy speed uses live cvar", function()
            local speed = GetConVar("sv_defaultdeployspeed")
            assert(speed)
            assert(math.abs(meta.GetDeploySpeed(fixture) - math.max(speed:GetFloat(), 0.1)) < 1e-6)
            meta.SetDeploySpeed(fixture, 2.5)
            assert(math.abs(meta.GetDeploySpeed(fixture) - math.max(speed:GetFloat(), 0.1)) < 1e-6)
        end)
        check("attack and last-shoot time round trip", function()
            meta.SetNextPrimaryFire(fixture, 12.5)
            meta.SetNextSecondaryFire(fixture, 13.5)
            meta.SetLastShootTime(fixture, 14.5)
            assert(meta.GetNextPrimaryFire(fixture) == 12.5)
            assert(meta.GetNextSecondaryFire(fixture) == 13.5)
            assert(meta.LastShootTime(fixture) == 14.5)
        end)
        fixture:Remove()
    end
else
    skipped("weapon state checks need an available weapon")
end

print(("[OPGM Weapon/%s] RESULT %d pass, %d fail, %d skip"):format(realm, pass, fail, skip))
