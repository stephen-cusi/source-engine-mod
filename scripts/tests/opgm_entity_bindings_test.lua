-- Load manually with lua_openscript or lua_openscript_cl in a test map.
local realm = SERVER and "server" or "client"
local meta = FindMetaTable("Entity")
local counts = {PASS = 0, FAIL = 0, SKIP = 0}
local function report(status, name, detail)
    counts[status] = counts[status] + 1
    print(("[OPGM Entity/%s] %s %s%s"):format(realm, status, name,
        detail and (": " .. tostring(detail)) or ""))
end

local function check(name, body)
    local ok, why = pcall(body)
    report(ok and "PASS" or "FAIL", name, not ok and why or nil)
end

local shared = {
    "GetLocalPos", "IsScripted", "SetAttachment", "GetLightingOriginEntity", "GetParentPhysNum",
    "SetParentPhysNum", "GetFriction", "SetElasticity", "PhysicsInitConvex", "PhysicsInitMultiConvex",
    "PhysicsInitStatic", "AlignAngles", "GetRotatedAABB", "IsPointInBounds",
    "ForcePlayerDrop", "GibBreakClient", "GibBreakServer", "GetCallbacks", "RemoveCallback",
    "GetBrushPlane", "GetBrushPlaneCount", "EmitStepSound", "GetNW2VarTable"
}
local animating = {
    "GetAnimCount", "GetBoneContents", "GetBoneSurfaceProp", "GetBoneController", "GetHitBoxGroupCount",
    "GetHitBoxHitGroup", "GetSequenceMovement", "GetSequenceVelocity", "IsValidLayer",
    "GetRagdollOwner", "GetModelContents", "SelectWeightedSequenceSeeded", "ViewModelIndex"
}
local server = {
    "DontDeleteOnRemove", "DropToFloor",
    "EnableConstraints", "ClearAllOutputs", "GetConstrainedEntities", "GetConstrainedPhysObjects",
    "IsLagCompensated", "SetLagCompensated", "SetRagdollBuildFunction", "SetRagdollPos",
    "SetRagdollAng", "RagdollSolve", "RagdollUpdatePhysics", "RagdollStopControlling", "PointAtEntity",
    "PrecacheGibs", "SetPreventTransmit", "PassesFilter", "GetMomentaryRotButtonPos"
}
local animatingServer = {
    "GetSequenceMoveYaw", "AddLayeredSequence",
    "FindGestureLayer", "FindGestureSequenceLayer", "RemoveLayer", "SetLayerAutokill"
}
local client = {
    "GetNetworkAngles", "SetNetworkAngles", "GetPredictable", "GetModelPhysBoneCount",
    "SetLegacyTransform", "InitializeAsClientEntity", "MarkShadowAsDirty", "UpdateShadow",
    "StopAndDestroyParticles", "StopParticleEmission", "StopParticlesWithNameAndAttachment"
}
local function registration(list, enabled, target)
    target = target or meta
    for _, name in ipairs(list) do
        check(name .. (enabled and " registered" or " excluded"), function()
            assert((type(target[name]) == "function") == enabled, type(target[name]))
        end)
    end
end

assert(meta, "Entity metatable unavailable")
registration(shared, true)
registration(server, SERVER)
registration(client, CLIENT)

local model = "models/props_junk/PopCan01a.mdl"
local fixture
if SERVER then
    fixture = ents.Create("prop_dynamic")
    if IsValid(fixture) then
        fixture:SetModel(model)
        fixture:SetSolid(SOLID_NONE)
        fixture:SetNoDraw(true)
        fixture:Spawn()
    end
else
    fixture = ClientsideModel(model, RENDERGROUP_OTHER)
    if IsValid(fixture) then fixture:SetNoDraw(true) end
end

if not IsValid(fixture) then
    report("SKIP", "behavior checks", "could not create the temporary prop")
else
    registration(animating, true, fixture)
    registration(animatingServer, SERVER, fixture)
    check("entity concat", function()
        local entityText = string.format("[Entity [%d][%s]]", fixture:EntIndex(), fixture:GetClass())
        local nullText = "[[NULL ENTITY]]"
        assert("left=" .. fixture == "left=" .. entityText)
        assert(fixture .. "=right" == entityText .. "=right")
        assert("left=" .. NULL == "left=" .. nullText)
        assert(NULL .. "=right" == nullText .. "=right")
        assert(fixture .. NULL == entityText .. nullText)
    end)
    check("basic entity state", function()
        assert(isvector(fixture:GetLocalPos()))
        assert(fixture:GetLocalPos() == fixture:GetPos())
        assert(fixture:IsScripted() == false)
        assert(type(fixture:GetFriction()) == "number")
    end)
    check("invalid convex data leaves physics unchanged", function()
        local before = IsValid(fixture:GetPhysicsObject())
        assert(not fixture:PhysicsInitConvex({Vector(0, 0, 0)}))
        assert(not fixture:PhysicsInitMultiConvex({{Vector(0, 0, 0)}}))
        assert(IsValid(fixture:GetPhysicsObject()) == before)
    end)
    if SERVER then
        check("lag compensation opt-in", function()
            local before = fixture:IsLagCompensated()
            assert(type(before) == "boolean")
            local ok, why = pcall(function()
                fixture:SetLagCompensated(not before)
                assert(fixture:IsLagCompensated() == not before)
            end)
            fixture:SetLagCompensated(before)
            assert(ok, why)
        end)
        check("nonconstraint returns no endpoints", function()
            assert(select("#", fixture:GetConstrainedEntities()) == 0)
            assert(select("#", fixture:GetConstrainedPhysObjects()) == 0)
        end)
        check("DropToFloor returns zero values", function()
            assert(select("#", fixture:DropToFloor(MASK_SOLID, nil, 0)) == 0)
        end)
    end
    if IsValid(fixture) then fixture:Remove() end
end

print(("[OPGM Entity/%s] RESULT %d pass, %d fail, %d skip"):format(realm,
    counts.PASS, counts.FAIL, counts.SKIP))
