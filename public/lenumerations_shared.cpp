#include "cbase.h"
#include "const.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "Multiplayer/multiplayer_animstate.h"	// HL2SB: header lives under game/shared/Multiplayer
#include "filesystem.h"
#include "ienginevgui.h"
#include "inputsystem/ButtonCode.h"
#include <activitylist.h>
#include "hl2_shareddefs.h"
#include "decals.h"
// HL2SB: the DOCK_TYPE enum below publishes vgui::Panel's DOCK values, so it
// cannot drift from the enum the dock pass switches on.
#include <vgui_controls/Panel.h>
// HL2SB: CULL_MODE comes from MaterialCullMode_t and the two stencil tables from
// ShaderStencilFunc_t / ShaderStencilOp_t -- all three live in the material
// system / shader API headers below, so the values cannot drift from the enums
// the render context switches on.  They are published into both realms on
// purpose: sh_enumerations.lua is a SHARED file and only reads
// CULL_MODE / STENCIL_* inside its `if ( CLIENT )` block, but keeping _E
// identical in both realms means an addon that reads them at load time does not
// silently get nil on a listen server.
#include <materialsystem/imaterialsystem.h>
#include <shaderapi/ishadershadow.h>
// HL2SB: FCAP_* -- the engine's real usability types (the flags
// CBasePlayer::Use / CBaseEntity::ObjectCaps() actually test), published below as
// _E.USABILITY_TYPE.
#include "baseentity_shared.h"
// HL2SB: IN_* for _E.INPUT.
#include "in_buttons.h"
#include "physics_shared.h"
#include "shake.h"
#include "soundflags.h"

void HL2SB_RegisterLegacyGlobalEnums( lua_State *L )
{
    static const struct { const char *name; unsigned int value; } nativeFlags[] = {
        { "MASK_ALL", (unsigned int)MASK_ALL },
        { "MASK_SOLID", (unsigned int)MASK_SOLID },
        { "MASK_PLAYERSOLID", (unsigned int)MASK_PLAYERSOLID },
        { "MASK_NPCSOLID", (unsigned int)MASK_NPCSOLID },
        { "MASK_WATER", (unsigned int)MASK_WATER },
        { "MASK_OPAQUE", (unsigned int)MASK_OPAQUE },
        { "MASK_OPAQUE_AND_NPCS", (unsigned int)MASK_OPAQUE_AND_NPCS },
        { "MASK_BLOCKLOS", (unsigned int)MASK_BLOCKLOS },
        { "MASK_BLOCKLOS_AND_NPCS", (unsigned int)MASK_BLOCKLOS_AND_NPCS },
        { "MASK_VISIBLE", (unsigned int)MASK_VISIBLE },
        { "MASK_VISIBLE_AND_NPCS", (unsigned int)MASK_VISIBLE_AND_NPCS },
        { "MASK_SHOT", (unsigned int)MASK_SHOT },
        { "MASK_SHOT_HULL", (unsigned int)MASK_SHOT_HULL },
        { "MASK_SHOT_PORTAL", (unsigned int)MASK_SHOT_PORTAL },
        { "MASK_SOLID_BRUSHONLY", (unsigned int)MASK_SOLID_BRUSHONLY },
        { "MASK_PLAYERSOLID_BRUSHONLY", (unsigned int)MASK_PLAYERSOLID_BRUSHONLY },
        { "MASK_NPCSOLID_BRUSHONLY", (unsigned int)MASK_NPCSOLID_BRUSHONLY },
        { "MASK_NPCWORLDSTATIC", (unsigned int)MASK_NPCWORLDSTATIC },
        { "MASK_SPLITAREAPORTAL", (unsigned int)MASK_SPLITAREAPORTAL },
        { "MASK_CURRENT", (unsigned int)MASK_CURRENT },
        { "MASK_DEADSOLID", (unsigned int)MASK_DEADSOLID },
        { "IN_ATTACK", (unsigned int)IN_ATTACK },
        { "IN_JUMP", (unsigned int)IN_JUMP },
        { "IN_DUCK", (unsigned int)IN_DUCK },
        { "IN_FORWARD", (unsigned int)IN_FORWARD },
        { "IN_BACK", (unsigned int)IN_BACK },
        { "IN_USE", (unsigned int)IN_USE },
        { "IN_CANCEL", (unsigned int)IN_CANCEL },
        { "IN_LEFT", (unsigned int)IN_LEFT },
        { "IN_RIGHT", (unsigned int)IN_RIGHT },
        { "IN_MOVELEFT", (unsigned int)IN_MOVELEFT },
        { "IN_MOVERIGHT", (unsigned int)IN_MOVERIGHT },
        { "IN_ATTACK2", (unsigned int)IN_ATTACK2 },
        { "IN_RUN", (unsigned int)IN_RUN },
        { "IN_RELOAD", (unsigned int)IN_RELOAD },
        { "IN_ALT1", (unsigned int)IN_ALT1 },
        { "IN_ALT2", (unsigned int)IN_ALT2 },
        { "IN_SCORE", (unsigned int)IN_SCORE },
        { "IN_SPEED", (unsigned int)IN_SPEED },
        { "IN_WALK", (unsigned int)IN_WALK },
        { "IN_ZOOM", (unsigned int)IN_ZOOM },
        { "IN_WEAPON1", (unsigned int)IN_WEAPON1 },
        { "IN_WEAPON2", (unsigned int)IN_WEAPON2 },
        { "IN_BULLRUSH", (unsigned int)IN_BULLRUSH },
        { "IN_GRENADE1", (unsigned int)IN_GRENADE1 },
        { "IN_GRENADE2", (unsigned int)IN_GRENADE2 },
        { "SURF_LIGHT", (unsigned int)SURF_LIGHT },
        { "SURF_SKY2D", (unsigned int)SURF_SKY2D },
        { "SURF_SKY", (unsigned int)SURF_SKY },
        { "SURF_WARP", (unsigned int)SURF_WARP },
        { "SURF_TRANS", (unsigned int)SURF_TRANS },
        { "SURF_NOPORTAL", (unsigned int)SURF_NOPORTAL },
        { "SURF_TRIGGER", (unsigned int)SURF_TRIGGER },
        { "SURF_NODRAW", (unsigned int)SURF_NODRAW },
        { "SURF_HINT", (unsigned int)SURF_HINT },
        { "SURF_SKIP", (unsigned int)SURF_SKIP },
        { "SURF_NOLIGHT", (unsigned int)SURF_NOLIGHT },
        { "SURF_BUMPLIGHT", (unsigned int)SURF_BUMPLIGHT },
        { "SURF_NOSHADOWS", (unsigned int)SURF_NOSHADOWS },
        { "SURF_NODECALS", (unsigned int)SURF_NODECALS },
        { "SURF_NOCHOP", (unsigned int)SURF_NOCHOP },
        { "SURF_HITBOX", (unsigned int)SURF_HITBOX },
        { "GESTURE_SLOT_ATTACK_AND_RELOAD", (unsigned int)GESTURE_SLOT_ATTACK_AND_RELOAD },
        { "GESTURE_SLOT_GRENADE", (unsigned int)GESTURE_SLOT_GRENADE },
        { "GESTURE_SLOT_JUMP", (unsigned int)GESTURE_SLOT_JUMP },
        { "GESTURE_SLOT_SWIM", (unsigned int)GESTURE_SLOT_SWIM },
        { "GESTURE_SLOT_FLINCH", (unsigned int)GESTURE_SLOT_FLINCH },
        { "GESTURE_SLOT_VCD", (unsigned int)GESTURE_SLOT_VCD },
        { "GESTURE_SLOT_CUSTOM", (unsigned int)GESTURE_SLOT_CUSTOM },
        { "OBS_MODE_NONE", (unsigned int)OBS_MODE_NONE },
        { "OBS_MODE_DEATHCAM", (unsigned int)OBS_MODE_DEATHCAM },
        { "OBS_MODE_FREEZECAM", (unsigned int)OBS_MODE_FREEZECAM },
        { "OBS_MODE_FIXED", (unsigned int)OBS_MODE_FIXED },
        { "OBS_MODE_IN_EYE", (unsigned int)OBS_MODE_IN_EYE },
        { "OBS_MODE_CHASE", (unsigned int)OBS_MODE_CHASE },
        { "OBS_MODE_ROAMING", (unsigned int)OBS_MODE_ROAMING },
        { "DMG_GENERIC", (unsigned int)DMG_GENERIC },
        { "DMG_CRUSH", (unsigned int)DMG_CRUSH },
        { "DMG_BULLET", (unsigned int)DMG_BULLET },
        { "DMG_SLASH", (unsigned int)DMG_SLASH },
        { "DMG_BURN", (unsigned int)DMG_BURN },
        { "DMG_VEHICLE", (unsigned int)DMG_VEHICLE },
        { "DMG_FALL", (unsigned int)DMG_FALL },
        { "DMG_BLAST", (unsigned int)DMG_BLAST },
        { "DMG_CLUB", (unsigned int)DMG_CLUB },
        { "DMG_SHOCK", (unsigned int)DMG_SHOCK },
        { "DMG_SONIC", (unsigned int)DMG_SONIC },
        { "DMG_ENERGYBEAM", (unsigned int)DMG_ENERGYBEAM },
        { "DMG_PREVENT_PHYSICS_FORCE", (unsigned int)DMG_PREVENT_PHYSICS_FORCE },
        { "DMG_NEVERGIB", (unsigned int)DMG_NEVERGIB },
        { "DMG_ALWAYSGIB", (unsigned int)DMG_ALWAYSGIB },
        { "DMG_DROWN", (unsigned int)DMG_DROWN },
        { "DMG_PARALYZE", (unsigned int)DMG_PARALYZE },
        { "DMG_NERVEGAS", (unsigned int)DMG_NERVEGAS },
        { "DMG_POISON", (unsigned int)DMG_POISON },
        { "DMG_RADIATION", (unsigned int)DMG_RADIATION },
        { "DMG_DROWNRECOVER", (unsigned int)DMG_DROWNRECOVER },
        { "DMG_ACID", (unsigned int)DMG_ACID },
        { "DMG_SLOWBURN", (unsigned int)DMG_SLOWBURN },
        { "DMG_REMOVENORAGDOLL", (unsigned int)DMG_REMOVENORAGDOLL },
        { "DMG_PHYSGUN", (unsigned int)DMG_PHYSGUN },
        { "DMG_PLASMA", (unsigned int)DMG_PLASMA },
        { "DMG_AIRBOAT", (unsigned int)DMG_AIRBOAT },
        { "DMG_DISSOLVE", (unsigned int)DMG_DISSOLVE },
        { "DMG_BLAST_SURFACE", (unsigned int)DMG_BLAST_SURFACE },
        { "DMG_DIRECT", (unsigned int)DMG_DIRECT },
        { "DMG_BUCKSHOT", (unsigned int)DMG_BUCKSHOT },
        { "DMG_SNIPER", (unsigned int)DMG_SNIPER },
        { "DMG_MISSILEDEFENSE", (unsigned int)(1u << 31) },
        { "IN_ATTACK3", (unsigned int)IN_ATTACK3 },
        { "GESTURE_SLOT_COUNT", (unsigned int)GESTURE_SLOT_COUNT },
        { "DMG_PREVENTPHYSICSFORCE", (unsigned int)DMG_PREVENT_PHYSICS_FORCE },
        { "DMG_BLASTSURFACE", (unsigned int)DMG_BLAST_SURFACE },
        { "DMG_LASTGENERICFLAG", (unsigned int)DMG_LASTGENERICFLAG },
    };
    for ( unsigned int i = 0; i < sizeof( nativeFlags ) / sizeof( nativeFlags[0] ); ++i )
    {
        lua_pushinteger( L, (lua_Integer)nativeFlags[i].value );
        lua_setglobal( L, nativeFlags[i].name );
    }
    lua_pushinteger( L, GESTURE_SLOT_INVALID );
    lua_setglobal( L, "GESTURE_SLOT_INVALID" );
    static const struct { const char *name; int value; } globals[] = {
        { "CONTINUOUS_USE", 0 }, { "ONOFF_USE", 1 },
        { "DIRECTIONAL_USE", 2 }, { "SIMPLE_USE", 3 },
        { "MOVECOLLIDE_DEFAULT", MOVECOLLIDE_DEFAULT },
        { "MOVECOLLIDE_FLY_BOUNCE", MOVECOLLIDE_FLY_BOUNCE },
        { "MOVECOLLIDE_FLY_CUSTOM", MOVECOLLIDE_FLY_CUSTOM },
        { "MOVECOLLIDE_FLY_SLIDE", MOVECOLLIDE_FLY_SLIDE },
        { "MOVECOLLIDE_COUNT", MOVECOLLIDE_COUNT },
        { "MOVETYPE_NONE", MOVETYPE_NONE }, { "MOVETYPE_ISOMETRIC", MOVETYPE_ISOMETRIC },
        { "MOVETYPE_WALK", MOVETYPE_WALK }, { "MOVETYPE_STEP", MOVETYPE_STEP },
        { "MOVETYPE_FLY", MOVETYPE_FLY }, { "MOVETYPE_FLYGRAVITY", MOVETYPE_FLYGRAVITY },
        { "MOVETYPE_FLY_GRAVITY", MOVETYPE_FLYGRAVITY },
        { "MOVETYPE_VPHYSICS", MOVETYPE_VPHYSICS }, { "MOVETYPE_PUSH", MOVETYPE_PUSH },
        { "MOVETYPE_NOCLIP", MOVETYPE_NOCLIP }, { "MOVETYPE_LADDER", MOVETYPE_LADDER },
        { "MOVETYPE_OBSERVER", MOVETYPE_OBSERVER }, { "MOVETYPE_CUSTOM", MOVETYPE_CUSTOM },
        { "MOVETYPE_LAST", MOVETYPE_LAST },
        { "SOLID_NONE", SOLID_NONE }, { "SOLID_BSP", SOLID_BSP },
        { "SOLID_BBOX", SOLID_BBOX }, { "SOLID_AABB", SOLID_BBOX },
        { "SOLID_OBB", SOLID_OBB }, { "SOLID_OBB_YAW", SOLID_OBB_YAW },
        { "SOLID_CUSTOM", SOLID_CUSTOM }, { "SOLID_VPHYSICS", SOLID_VPHYSICS },
        { "SOLID_LAST", SOLID_LAST },
        { "FSOLID_CUSTOMRAYTEST", FSOLID_CUSTOMRAYTEST },
        { "FSOLID_CUSTOMBOXTEST", FSOLID_CUSTOMBOXTEST },
        { "FSOLID_NOT_SOLID", FSOLID_NOT_SOLID }, { "FSOLID_TRIGGER", FSOLID_TRIGGER },
        { "FSOLID_NOT_STANDABLE", FSOLID_NOT_STANDABLE },
        { "FSOLID_VOLUME_CONTENTS", FSOLID_VOLUME_CONTENTS },
        { "FSOLID_FORCE_WORLD_ALIGNED", FSOLID_FORCE_WORLD_ALIGNED },
        { "FSOLID_USE_TRIGGER_BOUNDS", FSOLID_USE_TRIGGER_BOUNDS },
        { "FSOLID_ROOT_PARENT_ALIGNED", FSOLID_ROOT_PARENT_ALIGNED },
        { "FSOLID_TRIGGER_TOUCH_DEBRIS", FSOLID_TRIGGER_TOUCH_DEBRIS },
        { "FSOLID_MAX_BITS", FSOLID_MAX_BITS }, { "HITGROUP_GENERIC", HITGROUP_GENERIC },
        { "TEAM_CONNECTING", 0 }, { "TEAM_UNASSIGNED", 1001 }, { "TEAM_SPECTATOR", 1002 },
        { "BOX_FRONT", 0 }, { "BOX_BACK", 1 }, { "BOX_RIGHT", 2 },
        { "BOX_LEFT", 3 }, { "BOX_TOP", 4 }, { "BOX_BOTTOM", 5 },
        { "RENDERGROUP_STATIC_HUGE", 0 }, { "RENDERGROUP_OPAQUE_HUGE", 1 },
        { "RENDERGROUP_STATIC", 6 }, { "RENDERGROUP_OPAQUE", 7 },
        { "RENDERGROUP_TRANSLUCENT", 8 }, { "RENDERGROUP_BOTH", 9 },
        { "RENDERGROUP_VIEWMODEL", 10 }, { "RENDERGROUP_VIEWMODEL_TRANSLUCENT", 11 },
        { "RENDERGROUP_OPAQUE_BRUSH", 12 }, { "RENDERGROUP_OTHER", 13 },
        { "EF_BONEMERGE", EF_BONEMERGE }, { "EF_BRIGHTLIGHT", EF_BRIGHTLIGHT },
        { "EF_DIMLIGHT", EF_DIMLIGHT }, { "EF_NOINTERP", EF_NOINTERP },
        { "EF_NOSHADOW", EF_NOSHADOW }, { "EF_NODRAW", EF_NODRAW },
        { "EF_NORECEIVESHADOW", EF_NORECEIVESHADOW },
        { "EF_BONEMERGE_FASTCULL", EF_BONEMERGE_FASTCULL },
        { "EF_ITEM_BLINK", EF_ITEM_BLINK }, { "EF_PARENT_ANIMATES", EF_PARENT_ANIMATES },
        { "EF_FOLLOWBONE", EF_FOLLOWBONE },
        { "EF_NOFLASHLIGHT", 8192 },
        { "HUD_PRINTNOTIFY", HUD_PRINTNOTIFY }, { "HUD_PRINTCONSOLE", HUD_PRINTCONSOLE },
        { "HUD_PRINTTALK", HUD_PRINTTALK }, { "HUD_PRINTCENTER", HUD_PRINTCENTER },
        { "KEY_PAD_0", KEY_PAD_0 },
        { "KEY_PAD_1", KEY_PAD_1 },
        { "KEY_PAD_2", KEY_PAD_2 },
        { "KEY_PAD_3", KEY_PAD_3 },
        { "KEY_PAD_4", KEY_PAD_4 },
        { "KEY_PAD_5", KEY_PAD_5 },
        { "KEY_PAD_6", KEY_PAD_6 },
        { "KEY_PAD_7", KEY_PAD_7 },
        { "KEY_PAD_8", KEY_PAD_8 },
        { "KEY_PAD_9", KEY_PAD_9 },
        { "KEY_PAD_DIVIDE", KEY_PAD_DIVIDE },
        { "KEY_PAD_MULTIPLY", KEY_PAD_MULTIPLY },
        { "KEY_PAD_MINUS", KEY_PAD_MINUS },
        { "KEY_PAD_PLUS", KEY_PAD_PLUS },
        { "KEY_PAD_ENTER", KEY_PAD_ENTER },
        { "KEY_PAD_DECIMAL", KEY_PAD_DECIMAL },
        { "KEY_LBRACKET", KEY_LBRACKET },
        { "KEY_RBRACKET", KEY_RBRACKET },
        { "KEY_SEMICOLON", KEY_SEMICOLON },
        { "KEY_APOSTROPHE", KEY_APOSTROPHE },
        { "KEY_BACKQUOTE", KEY_BACKQUOTE },
        { "KEY_COMMA", KEY_COMMA },
        { "KEY_PERIOD", KEY_PERIOD },
        { "KEY_SLASH", KEY_SLASH },
        { "KEY_BACKSLASH", KEY_BACKSLASH },
        { "KEY_MINUS", KEY_MINUS },
        { "KEY_EQUAL", KEY_EQUAL },
        { "KEY_ENTER", KEY_ENTER },
        { "KEY_SPACE", KEY_SPACE },
        { "KEY_BACKSPACE", KEY_BACKSPACE },
        { "KEY_TAB", KEY_TAB },
        { "KEY_CAPSLOCK", KEY_CAPSLOCK },
        { "KEY_NUMLOCK", KEY_NUMLOCK },
        { "KEY_ESCAPE", KEY_ESCAPE },
        { "KEY_SCROLLLOCK", KEY_SCROLLLOCK },
        { "KEY_INSERT", KEY_INSERT },
        { "KEY_DELETE", KEY_DELETE },
        { "KEY_HOME", KEY_HOME },
        { "KEY_END", KEY_END },
        { "KEY_PAGEUP", KEY_PAGEUP },
        { "KEY_PAGEDOWN", KEY_PAGEDOWN },
        { "KEY_BREAK", KEY_BREAK },
        { "KEY_LSHIFT", KEY_LSHIFT },
        { "KEY_RSHIFT", KEY_RSHIFT },
        { "KEY_LALT", KEY_LALT },
        { "KEY_RALT", KEY_RALT },
        { "KEY_LCONTROL", KEY_LCONTROL },
        { "KEY_RCONTROL", KEY_RCONTROL },
        { "KEY_LWIN", KEY_LWIN },
        { "KEY_RWIN", KEY_RWIN },
        { "KEY_APP", KEY_APP },
        { "KEY_UP", KEY_UP },
        { "KEY_LEFT", KEY_LEFT },
        { "KEY_DOWN", KEY_DOWN },
        { "KEY_RIGHT", KEY_RIGHT },
        { "KEY_F1", KEY_F1 },
        { "KEY_F2", KEY_F2 },
        { "KEY_F3", KEY_F3 },
        { "KEY_F4", KEY_F4 },
        { "KEY_F5", KEY_F5 },
        { "KEY_F6", KEY_F6 },
        { "KEY_F7", KEY_F7 },
        { "KEY_F8", KEY_F8 },
        { "KEY_F9", KEY_F9 },
        { "KEY_F10", KEY_F10 },
        { "KEY_F11", KEY_F11 },
        { "KEY_F12", KEY_F12 },
        { "KEY_CAPSLOCKTOGGLE", KEY_CAPSLOCKTOGGLE },
        { "KEY_NUMLOCKTOGGLE", KEY_NUMLOCKTOGGLE },
        { "KEY_SCROLLLOCKTOGGLE", KEY_SCROLLLOCKTOGGLE },
        { "BUTTON_CODE_INVALID", BUTTON_CODE_INVALID },
        { "BUTTON_CODE_NONE", BUTTON_CODE_NONE },
        { "KEY_FIRST", KEY_FIRST },
        { "KEY_NONE", KEY_NONE },
        { "KEY_LAST", KEY_LAST },
        { "KEY_COUNT", KEY_COUNT },
        { "MOUSE_FIRST", MOUSE_FIRST },
        { "MOUSE_LEFT", MOUSE_LEFT },
        { "MOUSE_RIGHT", MOUSE_RIGHT },
        { "MOUSE_MIDDLE", MOUSE_MIDDLE },
        { "MOUSE_4", MOUSE_4 },
        { "MOUSE_5", MOUSE_5 },
        { "MOUSE_WHEEL_UP", MOUSE_WHEEL_UP },
        { "MOUSE_WHEEL_DOWN", MOUSE_WHEEL_DOWN },
        { "MOUSE_LAST", MOUSE_LAST },
        { "MOUSE_COUNT", MOUSE_COUNT },
        { "JOYSTICK_FIRST", JOYSTICK_FIRST },
        { "FL_ONGROUND", FL_ONGROUND },
        { "FL_DUCKING", FL_DUCKING },
        { "FL_ANIMDUCKING", FL_ANIMDUCKING },
        { "FL_WATERJUMP", FL_WATERJUMP },
        { "FL_ONTRAIN", FL_ONTRAIN },
        { "FL_INRAIN", FL_INRAIN },
        { "FL_FROZEN", FL_FROZEN },
        { "FL_ATCONTROLS", FL_ATCONTROLS },
        { "FL_CLIENT", FL_CLIENT },
        { "FL_FAKECLIENT", FL_FAKECLIENT },
        { "FL_INWATER", FL_INWATER },
        { "FL_FLY", FL_FLY },
        { "FL_SWIM", FL_SWIM },
        { "FL_CONVEYOR", FL_CONVEYOR },
        { "FL_NPC", FL_NPC },
        { "FL_GODMODE", FL_GODMODE },
        { "FL_NOTARGET", FL_NOTARGET },
        { "FL_AIMTARGET", FL_AIMTARGET },
        { "FL_PARTIALGROUND", FL_PARTIALGROUND },
        { "FL_STATICPROP", FL_STATICPROP },
        { "FL_GRAPHED", FL_GRAPHED },
        { "FL_GRENADE", FL_GRENADE },
        { "FL_STEPMOVEMENT", FL_STEPMOVEMENT },
        { "FL_DONTTOUCH", FL_DONTTOUCH },
        { "FL_BASEVELOCITY", FL_BASEVELOCITY },
        { "FL_WORLDBRUSH", FL_WORLDBRUSH },
        { "FL_OBJECT", FL_OBJECT },
        { "FL_KILLME", FL_KILLME },
        { "FL_ONFIRE", FL_ONFIRE },
        { "FL_DISSOLVING", FL_DISSOLVING },
        { "FL_TRANSRAGDOLL", FL_TRANSRAGDOLL },
        { "FL_UNBLOCKABLE_BY_PLAYER", FL_UNBLOCKABLE_BY_PLAYER },
        { "TYPE_INVALID", -1 }, { "TYPE_NONE", -1 },
        { "TYPE_NIL", 0 },
        { "TYPE_BOOL", 1 },
        { "TYPE_LIGHTUSERDATA", 2 },
        { "TYPE_NUMBER", 3 },
        { "TYPE_STRING", 4 },
        { "TYPE_TABLE", 5 },
        { "TYPE_FUNCTION", 6 },
        { "TYPE_USERDATA", 7 },
        { "TYPE_THREAD", 8 },
        { "TYPE_ENTITY", 9 },
        { "TYPE_VECTOR", 10 },
        { "TYPE_ANGLE", 11 },
        { "TYPE_PHYSOBJ", 12 },
        { "TYPE_SAVE", 13 },
        { "TYPE_RESTORE", 14 },
        { "TYPE_DAMAGEINFO", 15 },
        { "TYPE_EFFECTDATA", 16 },
        { "TYPE_MOVEDATA", 17 },
        { "TYPE_RECIPIENTFILTER", 18 },
        { "TYPE_USERCMD", 19 },
        { "TYPE_SCRIPTEDVEHICLE", 20 },
        { "TYPE_MATERIAL", 21 },
        { "TYPE_PANEL", 22 },
        { "TYPE_PARTICLE", 23 },
        { "TYPE_PARTICLEEMITTER", 24 },
        { "TYPE_TEXTURE", 25 },
        { "TYPE_USERMSG", 26 },
        { "TYPE_CONVAR", 27 },
        { "TYPE_IMESH", 28 },
        { "TYPE_MATRIX", 29 },
        { "TYPE_SOUND", 30 },
        { "TYPE_PIXELVISHANDLE", 31 },
        { "TYPE_DLIGHT", 32 },
        { "TYPE_VIDEO", 33 },
        { "TYPE_FILE", 34 },
        { "TYPE_LOCOMOTION", 35 },
        { "TYPE_PATH", 36 },
        { "TYPE_NAVAREA", 37 },
        { "TYPE_SOUNDHANDLE", 38 },
        { "TYPE_NAVLADDER", 39 },
        { "TYPE_PARTICLESYSTEM", 40 },
        { "TYPE_PROJECTEDTEXTURE", 41 },
        { "TYPE_PHYSCOLLIDE", 42 },
        { "TYPE_SURFACEINFO", 43 },
        { "TYPE_COUNT", 44 },
        { "RENDERMODE_NORMAL", kRenderNormal }, { "RENDERMODE_TRANSCOLOR", kRenderTransColor },
        { "RENDERMODE_TRANSTEXTURE", kRenderTransTexture }, { "RENDERMODE_GLOW", kRenderGlow },
        { "RENDERMODE_TRANSALPHA", kRenderTransAlpha }, { "RENDERMODE_TRANSADD", kRenderTransAdd },
        { "RENDERMODE_ENVIROMENTAL", kRenderEnvironmental },
        { "RENDERMODE_TRANSADDFRAMEBLEND", kRenderTransAddFrameBlend },
        { "RENDERMODE_TRANSALPHADD", kRenderTransAlphaAdd },
        { "RENDERMODE_WORLDGLOW", kRenderWorldGlow }, { "RENDERMODE_NONE", kRenderNone },
        { "CHAN_VOICE", 2 }, { "HITGROUP_HEAD", 1 }, { "HITGROUP_CHEST", 2 },
        { "HITGROUP_STOMACH", 3 }, { "HITGROUP_LEFTARM", 4 }, { "HITGROUP_RIGHTARM", 5 },
        { "HITGROUP_LEFTLEG", 6 }, { "HITGROUP_RIGHTLEG", 7 }, { "HITGROUP_GEAR", 10 },
        { "COLLISION_GROUP_NONE", COLLISION_GROUP_NONE },
        { "COLLISION_GROUP_DEBRIS", COLLISION_GROUP_DEBRIS },
        { "COLLISION_GROUP_DEBRIS_TRIGGER", COLLISION_GROUP_DEBRIS_TRIGGER },
        { "COLLISION_GROUP_INTERACTIVE_DEBRIS", COLLISION_GROUP_INTERACTIVE_DEBRIS },
        { "COLLISION_GROUP_INTERACTIVE", COLLISION_GROUP_INTERACTIVE },
        { "COLLISION_GROUP_PLAYER", COLLISION_GROUP_PLAYER },
        { "COLLISION_GROUP_BREAKABLE_GLASS", COLLISION_GROUP_BREAKABLE_GLASS },
        { "COLLISION_GROUP_VEHICLE", COLLISION_GROUP_VEHICLE },
        { "COLLISION_GROUP_PLAYER_MOVEMENT", COLLISION_GROUP_PLAYER_MOVEMENT },
        { "COLLISION_GROUP_NPC", COLLISION_GROUP_NPC },
        { "COLLISION_GROUP_IN_VEHICLE", COLLISION_GROUP_IN_VEHICLE },
        { "COLLISION_GROUP_WEAPON", COLLISION_GROUP_WEAPON },
        { "COLLISION_GROUP_VEHICLE_CLIP", COLLISION_GROUP_VEHICLE_CLIP },
        { "COLLISION_GROUP_PROJECTILE", COLLISION_GROUP_PROJECTILE },
        { "COLLISION_GROUP_DOOR_BLOCKER", COLLISION_GROUP_DOOR_BLOCKER },
        { "COLLISION_GROUP_PASSABLE_DOOR", COLLISION_GROUP_PASSABLE_DOOR },
        { "COLLISION_GROUP_DISSOLVING", COLLISION_GROUP_DISSOLVING },
        { "COLLISION_GROUP_PUSHAWAY", COLLISION_GROUP_PUSHAWAY },
        { "COLLISION_GROUP_NPC_ACTOR", COLLISION_GROUP_NPC_ACTOR },
        { "COLLISION_GROUP_NPC_SCRIPTED", COLLISION_GROUP_NPC_SCRIPTED },
        { "COLLISION_GROUP_WORLD", 20 }, { "LAST_SHARED_COLLISION_GROUP", 21 },
        { "COLLISION_GROUP_LAST", 21 }, { "COLLISION_GROUP_HL2_SPIT", HL2COLLISION_GROUP_SPIT },
        { "FVPHYSICS_PLAYER_HELD", FVPHYSICS_PLAYER_HELD },
        { "FVPHYSICS_NO_PLAYER_PICKUP", FVPHYSICS_NO_PLAYER_PICKUP },
        { "FVPHYSICS_WAS_THROWN", FVPHYSICS_WAS_THROWN },
        { "CONTENTS_TEAM3", 1024 }, { "CONTENTS_TEAM4", 512 },
        { "LAST_VISIBLE_CONTENTS", LAST_VISIBLE_CONTENTS }, { "ALL_VISIBLE_CONTENTS", ALL_VISIBLE_CONTENTS },
        { "PLAYER_IDLE", 0 }, { "PLAYER_WALK", 1 }, { "PLAYER_JUMP", 2 },
        { "PLAYER_SUPERJUMP", 3 }, { "PLAYER_DIE", 4 }, { "PLAYER_ATTACK1", 5 },
        { "PLAYER_IN_VEHICLE", 6 }, { "PLAYER_RELOAD", 7 },
        { "PLAYER_START_AIMING", 8 }, { "PLAYER_LEAVE_AIMING", 9 },
        { "CHAN_REPLACE", CHAN_REPLACE }, { "CHAN_AUTO", CHAN_AUTO },
        { "CHAN_WEAPON", CHAN_WEAPON }, { "CHAN_ITEM", CHAN_ITEM },
        { "CHAN_BODY", CHAN_BODY }, { "CHAN_STREAM", CHAN_STREAM },
        { "CHAN_STATIC", CHAN_STATIC }, { "CHAN_VOICE2", CHAN_VOICE2 },
        { "CHAN_VOICE_BASE", CHAN_VOICE_BASE }, { "CHAN_USER_BASE", CHAN_USER_BASE },
        { "EFL_KILLME", EFL_KILLME },
        { "EFL_DORMANT", EFL_DORMANT },
        { "EFL_NOCLIP_ACTIVE", EFL_NOCLIP_ACTIVE },
        { "EFL_SETTING_UP_BONES", EFL_SETTING_UP_BONES },
        { "EFL_KEEP_ON_RECREATE_ENTITIES", EFL_KEEP_ON_RECREATE_ENTITIES },
        { "EFL_HAS_PLAYER_CHILD", EFL_HAS_PLAYER_CHILD },
        { "EFL_DIRTY_SHADOWUPDATE", EFL_DIRTY_SHADOWUPDATE },
        { "EFL_NOTIFY", EFL_NOTIFY },
        { "EFL_FORCE_CHECK_TRANSMIT", EFL_FORCE_CHECK_TRANSMIT },
        { "EFL_BOT_FROZEN", EFL_BOT_FROZEN },
        { "EFL_SERVER_ONLY", EFL_SERVER_ONLY },
        { "EFL_NO_AUTO_EDICT_ATTACH", EFL_NO_AUTO_EDICT_ATTACH },
        { "EFL_DIRTY_ABSTRANSFORM", EFL_DIRTY_ABSTRANSFORM },
        { "EFL_DIRTY_ABSVELOCITY", EFL_DIRTY_ABSVELOCITY },
        { "EFL_DIRTY_ABSANGVELOCITY", EFL_DIRTY_ABSANGVELOCITY },
        { "EFL_DIRTY_SURROUNDING_COLLISION_BOUNDS", EFL_DIRTY_SURROUNDING_COLLISION_BOUNDS },
        { "EFL_DIRTY_SPATIAL_PARTITION", EFL_DIRTY_SPATIAL_PARTITION },
        { "EFL_IN_SKYBOX", EFL_IN_SKYBOX },
        { "EFL_USE_PARTITION_WHEN_NOT_SOLID", EFL_USE_PARTITION_WHEN_NOT_SOLID },
        { "EFL_TOUCHING_FLUID", EFL_TOUCHING_FLUID },
        { "EFL_IS_BEING_LIFTED_BY_BARNACLE", EFL_IS_BEING_LIFTED_BY_BARNACLE },
        { "EFL_NO_ROTORWASH_PUSH", EFL_NO_ROTORWASH_PUSH },
        { "EFL_NO_THINK_FUNCTION", EFL_NO_THINK_FUNCTION },
        { "EFL_NO_GAME_PHYSICS_SIMULATION", EFL_NO_GAME_PHYSICS_SIMULATION },
        { "EFL_CHECK_UNTOUCH", EFL_CHECK_UNTOUCH },
        { "EFL_DONTBLOCKLOS", EFL_DONTBLOCKLOS },
        { "EFL_DONTWALKON", EFL_DONTWALKON },
        { "EFL_NO_DISSOLVE", EFL_NO_DISSOLVE },
        { "EFL_NO_MEGAPHYSCANNON_RAGDOLL", EFL_NO_MEGAPHYSCANNON_RAGDOLL },
        { "EFL_NO_WATER_VELOCITY_CHANGE", EFL_NO_WATER_VELOCITY_CHANGE },
        { "EFL_NO_PHYSCANNON_INTERACTION", EFL_NO_PHYSCANNON_INTERACTION },
        { "EFL_NO_DAMAGE_FORCES", EFL_NO_DAMAGE_FORCES },
    };
    for ( unsigned int i = 0; i < sizeof( globals ) / sizeof( globals[0] ); ++i )
    {
        lua_pushinteger( L, globals[i].value );
        lua_setglobal( L, globals[i].name );
    }
    // Shared Lua can refer to these docking constants on either game realm.
    static const struct { const char *name; int value; } dockGlobals[] = {
        { "NODOCK", vgui::Panel::DOCK_NONE }, { "FILL", vgui::Panel::DOCK_FILL },
        { "LEFT", vgui::Panel::DOCK_LEFT }, { "RIGHT", vgui::Panel::DOCK_RIGHT },
        { "TOP", vgui::Panel::DOCK_TOP }, { "BOTTOM", vgui::Panel::DOCK_BOTTOM },
    };
    for ( unsigned int i = 0; i < sizeof( dockGlobals ) / sizeof( dockGlobals[0] ); ++i )
    {
        lua_pushinteger( L, dockGlobals[i].value );
        lua_setglobal( L, dockGlobals[i].name );
    }
    static const struct { const char *name; int value; } sensorBones[] = {
        { "HIP", 0 }, { "SPINE", 1 }, { "SHOULDER", 2 }, { "HEAD", 3 },
        { "SHOULDER_LEFT", 4 }, { "ELBOW_LEFT", 5 }, { "WRIST_LEFT", 6 }, { "HAND_LEFT", 7 },
        { "SHOULDER_RIGHT", 8 }, { "ELBOW_RIGHT", 9 }, { "WRIST_RIGHT", 10 }, { "HAND_RIGHT", 11 },
        { "HIP_LEFT", 12 }, { "KNEE_LEFT", 13 }, { "ANKLE_LEFT", 14 }, { "FOOT_LEFT", 15 },
        { "HIP_RIGHT", 16 }, { "KNEE_RIGHT", 17 }, { "ANKLE_RIGHT", 18 }, { "FOOT_RIGHT", 19 },
    };
    lua_newtable( L );
    for ( unsigned int i = 0; i < sizeof( sensorBones ) / sizeof( sensorBones[0] ); ++i )
    {
        lua_pushinteger( L, sensorBones[i].value );
        lua_setfield( L, -2, sensorBones[i].name );
    }
    lua_setglobal( L, "SENSORBONE" );
    static const struct { const char *name; int value; } textureFilters[] = {
        { "NONE", 0 }, { "POINT", 1 }, { "LINEAR", 2 }, { "ANISOTROPIC", 3 },
    };
    lua_newtable( L );
    for ( unsigned int i = 0; i < sizeof( textureFilters ) / sizeof( textureFilters[0] ); ++i )
    {
        lua_pushinteger( L, textureFilters[i].value );
        lua_setfield( L, -2, textureFilters[i].name );
    }
    lua_setglobal( L, "TEXFILTER" );
#ifndef CLIENT_DLL
    static const struct { const char *name; int value; } dispositions[] = {
        { "D_ER", 0 }, { "D_HT", 1 }, { "D_FR", 2 },
        { "D_LI", 3 }, { "D_NU", 4 },
        { "CT_DEFAULT", 0 }, { "CT_DOWNTRODDEN", 1 }, { "CT_REFUGEE", 2 },
        { "CT_REBEL", 3 }, { "CT_UNIQUE", 4 }
    };
    for ( unsigned int i = 0; i < sizeof( dispositions ) / sizeof( dispositions[0] ); ++i )
    {
        lua_pushinteger( L, dispositions[i].value );
        lua_setglobal( L, dispositions[i].name );
    }
#endif
}

// Quick and easy place to register some enums
LUALIB_API int luaopen_SharedEnumerations( lua_State *L )
{
    HL2SB_RegisterLegacyGlobalEnums( L );

    lua_pushinteger( L, SND_SHOULDPAUSE );
    lua_setglobal( L, "SND_SHOULDPAUSE" );

    lua_createtable( L, 0, 5 );
    lua_pushinteger( L, FFADE_IN );
    lua_setfield( L, -2, "IN" );
    lua_pushinteger( L, FFADE_OUT );
    lua_setfield( L, -2, "OUT" );
    lua_pushinteger( L, FFADE_MODULATE );
    lua_setfield( L, -2, "MODULATE" );
    lua_pushinteger( L, FFADE_STAYOUT );
    lua_setfield( L, -2, "STAYOUT" );
    lua_pushinteger( L, FFADE_PURGE );
    lua_setfield( L, -2, "PURGE" );
    lua_setglobal( L, "SCREENFADE" );

    // Keep the alternate render spellings exposed by previous game content.
    lua_getglobal( L, "RENDERGROUP_BOTH" );
    lua_setglobal( L, "RENDERGROUP_TWOPASS" );
    lua_pushinteger( L, kRenderEnvironmental );
    lua_setglobal( L, "RENDERMODE_ENVIRONMENTAL" );
    lua_pushinteger( L, kRenderTransAlphaAdd );
    lua_setglobal( L, "RENDERMODE_TRANSALPHAADD" );

    static const struct { const char *name; int value; } materialGlobals[] = {
        { "MAT_ANTLION", 65 }, { "MAT_BLOODYFLESH", 66 },
        { "MAT_CONCRETE", 67 }, { "MAT_DIRT", 68 },
        { "MAT_EGGSHELL", 69 }, { "MAT_FLESH", 70 },
        { "MAT_GRATE", 71 }, { "MAT_ALIENFLESH", 72 },
        { "MAT_CLIP", 73 }, { "MAT_SNOW", 74 },
        { "MAT_PLASTIC", 76 }, { "MAT_METAL", 77 }, { "MAT_SAND", 78 },
        { "MAT_FOLIAGE", 79 }, { "MAT_COMPUTER", 80 }, { "MAT_SLOSH", 83 },
        { "MAT_TILE", 84 }, { "MAT_GRASS", 85 }, { "MAT_VENT", 86 },
        { "MAT_WOOD", 87 }, { "MAT_DEFAULT", 88 }, { "MAT_GLASS", 89 },
        { "MAT_WARPSHIELD", 90 }
    };
    for ( unsigned int i = 0; i < sizeof( materialGlobals ) / sizeof( materialGlobals[0] ); ++i )
    {
        lua_pushinteger( L, materialGlobals[i].value );
        lua_setglobal( L, materialGlobals[i].name );
    }

    LUA_SET_ENUM_LIB_BEGIN( L, "SHAKE_COMMAND" );
    lua_pushenum( L, SHAKE_START, "START" );
    lua_pushenum( L, SHAKE_STOP, "STOP" );
    lua_pushenum( L, SHAKE_AMPLITUDE, "AMPLITUDE" );
    lua_pushenum( L, SHAKE_FREQUENCY, "FREQUENCY" );
    lua_pushenum( L, SHAKE_START_RUMBLEONLY, "START_RUMBLE_ONLY" );
    lua_pushenum( L, SHAKE_START_NORUMBLE, "START_NO_RUMBLE" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "SOUND_CHANNEL" );
    lua_pushenum( L, CHAN_REPLACE, "REPLACE" );
    lua_pushenum( L, CHAN_AUTO, "AUTO" );
    lua_pushenum( L, CHAN_WEAPON, "WEAPON" );
    lua_pushenum( L, CHAN_VOICE, "VOICE" );
    lua_pushenum( L, CHAN_ITEM, "ITEM" );
    lua_pushenum( L, CHAN_BODY, "BODY" );
    lua_pushenum( L, CHAN_STREAM, "STREAM" );
    lua_pushenum( L, CHAN_STATIC, "STATIC" );
    lua_pushenum( L, CHAN_VOICE2, "VOICE2" );
    lua_pushenum( L, CHAN_VOICE_BASE, "VOICE_BASE" );
    lua_pushenum( L, CHAN_USER_BASE, "USER_BASE" );
    LUA_SET_ENUM_LIB_END( L );

    //---------------------------------------------------------------------
    // HL2SB: GMod's RENDER_MODE table.
    //
    // This was `LUA_SET_ENUM_LIB_BEGIN( L, LUA_SHAREDENUMNAME )` before, and
    // LUA_SHAREDENUMNAME is "" -- so the members landed in _E[""] (an entry no
    // Lua file can name) and EVERY global sh_enumerations.lua:256-266 derives
    // from this table was nil: RENDERMODE_NORMAL, RENDERMODE_TRANSCOLOR,
    // RENDERMODE_GLOW, ...  It never threw, because the RENDERMODE_* block sits
    // outside sh_enumerations.lua's `if ( CLIENT )` and an assignment from a nil
    // field is not an error in Lua, so the loss was silent.
    //
    // Published under GMod's key with its GMod-facing member names (the file
    // names them at :257-266), values straight from kRender*, and nobare so the
    // engine does not also seize the generic NORMAL / GLOW / NONE globals that
    // belong to other enums.
    //---------------------------------------------------------------------
#define HL2SB_RENDER_MODE( value, name ) \
    lua_pushenum_nobare( L, value, name ); \
    lua_pushinteger( L, value ); \
    lua_setglobal( L, #value )
    LUA_SET_ENUM_LIB_BEGIN( L, "RENDER_MODE" );
    HL2SB_RENDER_MODE( kRenderNormal, "NORMAL" );
    HL2SB_RENDER_MODE( kRenderTransColor, "TRANSPARENT_COLOR" );
    HL2SB_RENDER_MODE( kRenderTransTexture, "TRANSPARENT_TEXTURE" );
    HL2SB_RENDER_MODE( kRenderGlow, "GLOW" );
    HL2SB_RENDER_MODE( kRenderTransAlpha, "TRANSPARENT_ALPHA" );
    HL2SB_RENDER_MODE( kRenderTransAdd, "TRANSPARENT_ADD" );
    lua_pushenum_nobare( L, kRenderEnvironmental, "ENVIRONMENTAL" );
    lua_pushenum_nobare( L, kRenderTransAddFrameBlend, "TRANSPARENT_ADD_FRAME_BLEND" );
    lua_pushenum_nobare( L, kRenderTransAlphaAdd, "TRANSPARENT_ALPHA_ADD" );
    HL2SB_RENDER_MODE( kRenderWorldGlow, "WORLD_GLOW" );
    lua_pushenum_nobare( L, kRenderNone, "NONE" );
    LUA_SET_ENUM_LIB_END( L );
#undef HL2SB_RENDER_MODE

    //---------------------------------------------------------------------
    // HL2SB: GMod's PLAYER_ANIMATION table.
    //
    // Same defect as RENDER_MODE above: this used to be published under the
    // empty LUA_SHAREDENUMNAME, so _E[""] got it and _E.PLAYER_ANIMATION did
    // not exist.  sh_enumerations.lua:138-142 hard-errors on a missing key
    // ("Missing enumeration table for key: ..."), and even with the ported
    // file's `_E.PLAYER_ANIMATION = _E.PLAYER_ANIMATION or {}` stub the globals
    // at :268-277 (PLAYER_IDLE, PLAYER_WALK, ... PLAYER_LEAVE_AIMING) came out
    // nil.  PLAYER_SUPERJUMP is the visible one: gmod_globals.lua:83 hardcodes
    // it as 3, and 3 is what PLAYER_ANIM / shareddefs.h gives SUPER_JUMP.
    //
    // nobare because IDLE / WALK / JUMP / DIE / RELOAD / ATTACK1 are generic
    // globals other enums and scripts own.
    //---------------------------------------------------------------------
    LUA_SET_ENUM_LIB_BEGIN( L, "PLAYER_ANIMATION" );
    lua_pushenum_nobare( L, PLAYER_IDLE, "IDLE" );
    lua_pushenum_nobare( L, PLAYER_WALK, "WALK" );
    lua_pushenum_nobare( L, PLAYER_JUMP, "JUMP" );
    lua_pushenum_nobare( L, PLAYER_SUPERJUMP, "SUPER_JUMP" );
    lua_pushenum_nobare( L, PLAYER_DIE, "DIE" );
    lua_pushenum_nobare( L, PLAYER_ATTACK1, "ATTACK1" );
    lua_pushenum_nobare( L, PLAYER_IN_VEHICLE, "IN_VEHICLE" );
    lua_pushenum_nobare( L, PLAYER_RELOAD, "RELOAD" );
    lua_pushenum_nobare( L, PLAYER_START_AIMING, "START_AIMING" );
    lua_pushenum_nobare( L, PLAYER_LEAVE_AIMING, "LEAVE_AIMING" );
    LUA_SET_ENUM_LIB_END( L );

#define HL2SB_RENDER_EFFECT( value, name ) \
    lua_pushenum( L, value, name ); \
    lua_pushinteger( L, value ); \
    lua_setglobal( L, #value )
    LUA_SET_ENUM_LIB_BEGIN( L, "RENDER_EFFECTS" );
    HL2SB_RENDER_EFFECT( kRenderFxNone, "NONE" );
    HL2SB_RENDER_EFFECT( kRenderFxPulseSlow, "PULSE_SLOW" );
    HL2SB_RENDER_EFFECT( kRenderFxPulseFast, "PULSE_FAST" );
    HL2SB_RENDER_EFFECT( kRenderFxPulseSlowWide, "PULSE_SLOW_WIDE" );
    HL2SB_RENDER_EFFECT( kRenderFxPulseFastWide, "PULSE_FAST_WIDE" );
    HL2SB_RENDER_EFFECT( kRenderFxFadeSlow, "FADE_SLOW" );
    HL2SB_RENDER_EFFECT( kRenderFxFadeFast, "FADE_FAST" );
    HL2SB_RENDER_EFFECT( kRenderFxSolidSlow, "SOLID_SLOW" );
    HL2SB_RENDER_EFFECT( kRenderFxSolidFast, "SOLID_FAST" );
    HL2SB_RENDER_EFFECT( kRenderFxStrobeSlow, "STROBE_SLOW" );
    HL2SB_RENDER_EFFECT( kRenderFxStrobeFast, "STROBE_FAST" );
    HL2SB_RENDER_EFFECT( kRenderFxStrobeFaster, "STROBE_FASTER" );
    HL2SB_RENDER_EFFECT( kRenderFxFlickerSlow, "FLICKER_SLOW" );
    HL2SB_RENDER_EFFECT( kRenderFxFlickerFast, "FLICKER_FAST" );
    HL2SB_RENDER_EFFECT( kRenderFxNoDissipation, "NO_DISSIPATION" );
    HL2SB_RENDER_EFFECT( kRenderFxDistort, "DISTORT" );
    HL2SB_RENDER_EFFECT( kRenderFxHologram, "HOLOGRAM" );
    HL2SB_RENDER_EFFECT( kRenderFxExplode, "EXPLODE" );
    HL2SB_RENDER_EFFECT( kRenderFxGlowShell, "GLOW_SHELL" );
    HL2SB_RENDER_EFFECT( kRenderFxClampMinScale, "CLAMP_MIN_SCALE" );
    HL2SB_RENDER_EFFECT( kRenderFxEnvRain, "ENVIRONMENT_RAIN" );
    HL2SB_RENDER_EFFECT( kRenderFxEnvSnow, "ENVIRONMENT_SNOW" );
    HL2SB_RENDER_EFFECT( kRenderFxSpotlight, "SPOTLIGHT" );
    HL2SB_RENDER_EFFECT( kRenderFxRagdoll, "RAGDOLL" );
    HL2SB_RENDER_EFFECT( kRenderFxPulseFastWider, "PULSE_FAST_WIDER" );
    lua_pushenum( L, kRenderFxMax, "MAX" );
    LUA_SET_ENUM_LIB_END( L );
#undef HL2SB_RENDER_EFFECT

    LUA_SET_ENUM_LIB_BEGIN( L, "COLLISION_GROUP" );
    lua_pushenum( L, COLLISION_GROUP_NONE, "NONE" );
    lua_pushenum( L, COLLISION_GROUP_DEBRIS, "DEBRIS" );
    lua_pushenum( L, COLLISION_GROUP_DEBRIS_TRIGGER, "DEBRIS_TRIGGER" );
    lua_pushenum( L, COLLISION_GROUP_INTERACTIVE_DEBRIS, "INTERACTIVE_DEBRIS" );
    lua_pushenum( L, COLLISION_GROUP_INTERACTIVE, "INTERACTIVE" );
    lua_pushenum( L, COLLISION_GROUP_PLAYER, "PLAYER" );
    lua_pushenum( L, COLLISION_GROUP_BREAKABLE_GLASS, "BREAKABLE_GLASS" );
    lua_pushenum( L, COLLISION_GROUP_VEHICLE, "VEHICLE" );
    lua_pushenum( L, COLLISION_GROUP_PLAYER_MOVEMENT, "PLAYER_MOVEMENT" );
    lua_pushenum( L, COLLISION_GROUP_NPC, "NPC" );
    lua_pushenum( L, COLLISION_GROUP_IN_VEHICLE, "IN_VEHICLE" );
    lua_pushenum( L, COLLISION_GROUP_WEAPON, "WEAPON" );
    lua_pushenum( L, COLLISION_GROUP_VEHICLE_CLIP, "VEHICLE_CLIP" );
    lua_pushenum( L, COLLISION_GROUP_PROJECTILE, "PROJECTILE" );
    lua_pushenum( L, COLLISION_GROUP_DOOR_BLOCKER, "DOOR_BLOCKER" );
    lua_pushenum( L, COLLISION_GROUP_PASSABLE_DOOR, "PASSABLE_DOOR" );
    lua_pushenum( L, COLLISION_GROUP_DISSOLVING, "DISSOLVING" );
    lua_pushenum( L, COLLISION_GROUP_PUSHAWAY, "PUSHAWAY" );
    lua_pushenum( L, COLLISION_GROUP_NPC_ACTOR, "NPC_ACTOR" );
    lua_pushenum( L, COLLISION_GROUP_NPC_SCRIPTED, "NPC_SCRIPTED" );
    // HL2SB: GMod publishes COLLISION_GROUP_WORLD as 20, a group BEYOND
    // LAST_SHARED_COLLISION_GROUP (== 20 here, so 20 is the first slot past the
    // shared range).  It used to be pushed as COLLISION_GROUP_DEBRIS (1), and
    // that made every entity a script put in this group -- SCP-096 does
    // self:SetCollisionGroup(COLLISION_GROUP_WORLD) -- behave like DEBRIS:
    // CBaseEntity::ShouldCollide() rejects anything whose collision group is
    // DEBRIS unless the caller's mask carries CONTENTS_DEBRIS, so a box-swept
    // crossbow bolt (MASK_SOLID | CONTENTS_HITBOX, no CONTENTS_DEBRIS) passed
    // straight THROUGH the nextbot instead of touching it.  Group 20 collides
    // with everything, which is what GMod's WORLD means.  The Lua shim in the
    // content repo (gmod_compat.lua) can no longer paper over this: its
    // "COLLISION_GROUP_WORLD or 20" never fires because the engine already set
    // the global to 1.
    lua_pushenum( L, 20 /* GMod COLLISION_GROUP_WORLD */, "WORLD" );
    lua_pushenum( L, LAST_SHARED_COLLISION_GROUP + 1, "LAST" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "PLAYER_ANIMATION" );
    lua_pushenum( L, PLAYER_IDLE, "IDLE" );
    lua_pushenum( L, PLAYER_WALK, "WALK" );
    lua_pushenum( L, PLAYER_JUMP, "JUMP" );
    lua_pushenum( L, PLAYER_SUPERJUMP, "SUPER_JUMP" );
    lua_pushenum( L, PLAYER_DIE, "DIE" );
    lua_pushenum( L, PLAYER_ATTACK1, "ATTACK1" );
    lua_pushenum( L, PLAYER_IN_VEHICLE, "IN_VEHICLE" );
    lua_pushenum( L, PLAYER_RELOAD, "RELOAD" );
    lua_pushenum( L, PLAYER_START_AIMING, "START_AIMING" );
    lua_pushenum( L, PLAYER_LEAVE_AIMING, "LEAVE_AIMING" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "SEARCH_PATH_ADD_TO" );
    lua_pushenum( L, PATH_ADD_TO_HEAD, "HEAD" );
    lua_pushenum( L, PATH_ADD_TO_TAIL, "TAIL" );
    LUA_SET_ENUM_LIB_END( L );

    // HL2SB: KEY_VALUES_PRELOAD_TYPE is not present in this engine's SDK
    // (Experiment carries it from its TF2 SDK merge), so the table is skipped.

    LUA_SET_ENUM_LIB_BEGIN( L, "FILE_WARNING_LEVEL" );
    lua_pushenum( L, FILESYSTEM_WARNING, "WARNING" );
    lua_pushenum( L, FILESYSTEM_WARNING_QUIET, "QUIET" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTUNCLOSED, "REPORT_UNCLOSED" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTUSAGE, "REPORT_USAGE" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTALLACCESSES, "REPORT_ALL_ACCESSES" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTALLACCESSES_READ, "REPORT_ALL_ACCESSES_READ" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTALLACCESSES_READWRITE, "REPORT_ALL_ACCESSES_READ_WRITE" );
    lua_pushenum( L, FILESYSTEM_WARNING_REPORTALLACCESSES_ASYNC, "REPORT_ALL_ACCESSES_ASYNC" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "VGUI_PANEL" );
    lua_pushenum( L, PANEL_ROOT, "ROOT" );
    lua_pushenum( L, PANEL_GAMEUIDLL, "GAMEUI_DLL" );
    lua_pushenum( L, PANEL_CLIENTDLL, "CLIENT_DLL" );
    lua_pushenum( L, PANEL_TOOLS, "TOOLS" );
    lua_pushenum( L, PANEL_INGAMESCREENS, "INGAME_SCREENS" );
    lua_pushenum( L, PANEL_GAMEDLL, "GAME_DLL" );
    lua_pushenum( L, PANEL_CLIENTDLL_TOOLS, "CLIENT_DLL_TOOLS" );
    LUA_SET_ENUM_LIB_END( L );

    //---------------------------------------------------------------------
    // HL2SB: GMod's DOCK enum -- the one GMod enum whose Lua names have no
    // prefix (NODOCK/FILL/LEFT/RIGHT/TOP/BOTTOM, values 0..5).
    //
    // This table HAS to come from the engine, because
    // lua/includes/modules/gmod_compatibility/sh_enumerations.lua only
    // *stubs* it:
    //
    //     _E.DOCK_TYPE = _E.DOCK_TYPE or {
    //         NONE = 0, FILL = 1, LEFT = 2, TOP = 3, RIGHT = 4, BOTTOM = 5,
    //     }
    //
    // TOP and RIGHT are SWAPPED in that stub, and the file then publishes the
    // globals straight out of it (sh_enumerations.lua:192-197).  So every
    // `panel:Dock( TOP )` in the ported Derma content passed 3, which the vgui2
    // dock pass reads as DOCK_RIGHT: the child was pinned to the right edge at
    // full height and consumed no vertical space at all, so the Dock( FILL )
    // sibling below it still covered the whole panel.
    //
    // Measured before this fix (client.dll of 95855e4e):
    //     p 400x300, a:Dock(TOP) a:SetTall(40), b:Dock(FILL),
    //     p:InvalidateLayout(true)
    //     -> A y=0 h=300 (x=336, w=64)   B y=0 h=300      wanted A y=0 h=40 | B y=40 h=260
    //     a DListLayout+DButton list -> 0/266 0/266 0/266, list h=266   wanted 90
    // (266 = the DFrame's own DockPadding: dframe.lua:65 is
    //  DockPadding( 5, 24 + 5, 5, 5 ), so 300 - 29 - 5.)
    //
    // Values are tied to vgui::Panel::HL2SBDockType_t (the enum
    // vgui2/vgui_controls/Panel.cpp switches on) instead of being written out
    // again, and they agree with lua/includes/extensions/gmod_isvalid.lua:100
    // (the in-tree authority, which warns when a global has the wrong value).
    //
    // The bare globals are deliberately NOT published here
    // (lua_pushenum_nobare): they are generic names other enums hand out, and
    // gmod_isvalid.lua plus sh_enumerations.lua already own that step -- which
    // is all this table has to make correct.
    //---------------------------------------------------------------------
    LUA_SET_ENUM_LIB_BEGIN( L, "DOCK_TYPE" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_NONE,   "NONE" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_FILL,   "FILL" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_LEFT,   "LEFT" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_RIGHT,  "RIGHT" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_TOP,    "TOP" );
    lua_pushenum_nobare( L, vgui::Panel::DOCK_BOTTOM, "BOTTOM" );
    LUA_SET_ENUM_LIB_END( L );

    //---------------------------------------------------------------------
    // GMod's FSASYNC -- the status codes file.AsyncRead hands to its callback.
    //
    // The values are public/filesystem.h's own FSASYNC_* enum, so there is no
    // second copy to drift.
    //
    // BARE GLOBALS ON PURPOSE (lua_pushenum, not the _nobare form above): GMod's
    // file.AsyncRead example compares `status == FSASYNC_OK`, i.e. against the
    // bare spelling.  Unlike DOCK_TYPE's NONE/LEFT/TOP, none of these names is
    // handed out by any other enum, so there is nothing to collide with.
    // `lib` is "FSASYNC", which is exactly how the macro builds the full name.
    //---------------------------------------------------------------------
    LUA_SET_ENUM_LIB_BEGIN( L, "FSASYNC" );
    lua_pushenum( L, FSASYNC_ERR_NOT_MINE,      "ERR_NOT_MINE" );
    lua_pushenum( L, FSASYNC_ERR_RETRY_LATER,   "ERR_RETRY_LATER" );
    lua_pushenum( L, FSASYNC_ERR_ALIGNMENT,     "ERR_ALIGNMENT" );
    lua_pushenum( L, FSASYNC_ERR_FAILURE,       "ERR_FAILURE" );
    lua_pushenum( L, FSASYNC_ERR_READING,       "ERR_READING" );
    lua_pushenum( L, FSASYNC_ERR_NOMEMORY,      "ERR_NOMEMORY" );
    lua_pushenum( L, FSASYNC_ERR_UNKNOWNID,     "ERR_UNKNOWNID" );
    lua_pushenum( L, FSASYNC_ERR_FILEOPEN,      "ERR_FILEOPEN" );
    lua_pushenum( L, FSASYNC_OK,                "OK" );
    lua_pushenum( L, FSASYNC_STATUS_PENDING,    "STATUS_PENDING" );
    lua_pushenum( L, FSASYNC_STATUS_INPROGRESS, "STATUS_INPROGRESS" );
    lua_pushenum( L, FSASYNC_STATUS_ABORTED,    "STATUS_ABORTED" );
    lua_pushenum( L, FSASYNC_STATUS_UNSERVICED, "STATUS_UNSERVICED" );
    LUA_SET_ENUM_LIB_END( L );

    //---------------------------------------------------------------------
    // HL2SB: the GMod enumeration TABLES that lua/includes/init.lua asked for
    // ("TODO(engine): publish _E.INPUT / _E.SURFACE / ... / _E.DOCK_TYPE for
    // real", init.lua:398) and that
    // lua/includes/modules/gmod_compatibility/sh_enumerations.lua reads with
    // straight `_E.<KEY>` indexing.
    //
    // sh_enumerations.lua gives each of these a `_E.<KEY> = _E.<KEY> or {}`
    // stub, so a missing table does not throw there -- it EVALUATES TO NIL and
    // the globals the file exists to publish are silently left unset.  That is
    // how DOCK_TYPE shipped TOP=3/RIGHT=4: the stub was consulted because the
    // engine had published nothing, and every Dock(TOP) took the DOCK_RIGHT
    // branch.  These four tables are the same class of bug, so the values are
    // tied to the C++ enum/#define instead of being restated in Lua.
    //
    // nobare on every member: these short names are all generic globals
    // (INPUT_ATTACK would be the only safe one) and sh_enumerations.lua -- not
    // the engine -- owns the step that turns a table into globals (its
    // enumsToMergeWithKey pass).  lua_pushenum_nobare still sets the table field
    // and <lib>_<shortname>, which is exactly the contract those two Lua passes
    // need.
    //---------------------------------------------------------------------

    // GMod's INPUT table.  sh_enumerations.lua:123 merges it as
    // INPUT = "IN", so the members become the IN_* globals every keybind test
    // uses (`if ( input.IsKeyDown( IN_ATTACK ) )`).  Values are the real
    // in_buttons.h bits; lin_buttons.cpp publishes the same enum under its
    // team-sandbox key _E.IN, which this deliberately shares -- both keys are
    // consumed, and sharing the constants is what keeps them in step.
    LUA_SET_ENUM_LIB_BEGIN( L, "INPUT" );
    lua_pushenum_nobare( L, IN_ATTACK,    "ATTACK" );
    lua_pushenum_nobare( L, IN_JUMP,      "JUMP" );
    lua_pushenum_nobare( L, IN_DUCK,      "DUCK" );
    lua_pushenum_nobare( L, IN_FORWARD,   "FORWARD" );
    lua_pushenum_nobare( L, IN_BACK,      "BACK" );
    lua_pushenum_nobare( L, IN_USE,       "USE" );
    lua_pushenum_nobare( L, IN_CANCEL,    "CANCEL" );
    lua_pushenum_nobare( L, IN_LEFT,      "LEFT" );
    lua_pushenum_nobare( L, IN_RIGHT,     "RIGHT" );
    lua_pushenum_nobare( L, IN_MOVELEFT,  "MOVELEFT" );
    lua_pushenum_nobare( L, IN_MOVERIGHT, "MOVERIGHT" );
    lua_pushenum_nobare( L, IN_ATTACK2,   "ATTACK2" );
    lua_pushenum_nobare( L, IN_RUN,       "RUN" );
    lua_pushenum_nobare( L, IN_RELOAD,    "RELOAD" );
    lua_pushenum_nobare( L, IN_ALT1,      "ALT1" );
    lua_pushenum_nobare( L, IN_ALT2,      "ALT2" );
    lua_pushenum_nobare( L, IN_SCORE,     "SCORE" );
    lua_pushenum_nobare( L, IN_SPEED,     "SPEED" );
    lua_pushenum_nobare( L, IN_WALK,      "WALK" );
    lua_pushenum_nobare( L, IN_ZOOM,      "ZOOM" );
    lua_pushenum_nobare( L, IN_WEAPON1,   "WEAPON1" );
    lua_pushenum_nobare( L, IN_WEAPON2,   "WEAPON2" );
    lua_pushenum_nobare( L, IN_BULLRUSH,  "BULLRUSH" );
    lua_pushenum_nobare( L, IN_GRENADE1,  "GRENADE1" );
    lua_pushenum_nobare( L, IN_GRENADE2,  "GRENADE2" );
    lua_pushenum_nobare( L, IN_ATTACK3,   "ATTACK3" );
    LUA_SET_ENUM_LIB_END( L );

    // GMod's USABILITY_TYPE table.  There is no C++ `USABILITY_*` enum in this
    // SDK: the engine spells the four usability kinds as the FCAP_* ObjectCaps
    // bits, and those are what CBasePlayer::Use / CBaseEntity::ObjectCaps
    // actually test.  sh_enumerations.lua:246-249 (SERVER only) publishes them
    // as CONTINUOUS_USE / ONOFF_USE / DIRECTIONAL_USE / SIMPLE_USE, which is
    // exactly the pair of names the engine uses at
    // game/shared/baseplayer_shared.cpp:1384-1401.  GMod's own enum order
    // (CONTINUOUS, ON_OFF, DIRECTIONAL, IMPULSE) is kept for the field names.
    // NOTE: these are BIT FLAGS, not 0..3 -- see the report accompanying this
    // change; a caller that compares them to a literal must use the bit.
    LUA_SET_ENUM_LIB_BEGIN( L, "USABILITY_TYPE" );
    lua_pushenum_nobare( L, FCAP_CONTINUOUS_USE,  "CONTINUOUS" );
    lua_pushenum_nobare( L, FCAP_ONOFF_USE,       "ON_OFF" );
    lua_pushenum_nobare( L, FCAP_DIRECTIONAL_USE, "DIRECTIONAL" );
    lua_pushenum_nobare( L, FCAP_IMPULSE_USE,     "IMPULSE" );
    LUA_SET_ENUM_LIB_END( L );

    // GMod's CULL_MODE.  sh_enumerations.lua:161-162 turns it into
    // MATERIAL_CULLMODE_CCW / _CW, which are also globals in sh_init.lua's
    // namespace; the members are the MaterialCullMode_t the render context
    // switches on (MaterialCullMode_t::MATERIAL_CULLMODE_CCW == 0).
    LUA_SET_ENUM_LIB_BEGIN( L, "CULL_MODE" );
    lua_pushenum_nobare( L, MATERIAL_CULLMODE_CCW, "COUNTER_CLOCKWISE" );
    lua_pushenum_nobare( L, MATERIAL_CULLMODE_CW,  "CLOCKWISE" );
    LUA_SET_ENUM_LIB_END( L );
    lua_pushinteger( L, MATERIAL_CULLMODE_CCW );
    lua_setglobal( L, "MATERIAL_CULLMODE_CCW" );
    lua_pushinteger( L, MATERIAL_CULLMODE_CW );
    lua_setglobal( L, "MATERIAL_CULLMODE_CW" );

    // GMod's STENCIL_COMPARISON_FUNCTION.  Values are the StencilComparisonFunction_t
    // members (STENCILCOMPARISONFUNCTION_NEVER == 1); the Lua stub said NEVER == 0,
    // which is wrong for this enum and would have shifted every function by one.
    // The names are the ones sh_enumerations.lua:199-215 reads (LESS_OR_EQUAL,
    // NOT_EQUAL, GREATER_OR_EQUAL).
    LUA_SET_ENUM_LIB_BEGIN( L, "STENCIL_COMPARISON_FUNCTION" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_NEVER,         "NEVER" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_LESS,          "LESS" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_EQUAL,         "EQUAL" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_LESSEQUAL,     "LESS_OR_EQUAL" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_GREATER,       "GREATER" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_NOTEQUAL,      "NOT_EQUAL" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_GREATEREQUAL,  "GREATER_OR_EQUAL" );
    lua_pushenum_nobare( L, STENCILCOMPARISONFUNCTION_ALWAYS,        "ALWAYS" );
    LUA_SET_ENUM_LIB_END( L );

    // GMod's STENCIL_OPERATION.  Values are the StencilOperation_t members that
    // shaderapi/ishadershadow.h defines for the render context (KEEP == 0,
    // ZERO == 1, SET_TO_REFERENCE == 2, INCREMENT_CLAMP == 3, ...), and the
    // member names are GMod's own (sh_enumerations.lua:220-233 reads KEEP, ZERO,
    // REPLACE, INCREMENT_CLAMP, DECREMENT_CLAMP, INVERT, INCREMENT_WRAP,
    // DECREMENT_WRAP).  The Lua stub had the D3D-style order (INCRSAT == 3,
    // DECRSAT == 4), which this enum does not use; REPLACE is
    // SHADER_STENCILOP_SET_TO_REFERENCE there but keeps GMod's name here.
    LUA_SET_ENUM_LIB_BEGIN( L, "STENCIL_OPERATION" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_KEEP,               "KEEP" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_ZERO,               "ZERO" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_SET_TO_REFERENCE,   "REPLACE" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_INCREMENT_CLAMP,    "INCREMENT_CLAMP" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_DECREMENT_CLAMP,    "DECREMENT_CLAMP" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_INVERT,             "INVERT" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_INCREMENT_WRAP,     "INCREMENT_WRAP" );
    lua_pushenum_nobare( L, SHADER_STENCILOP_DECREMENT_WRAP,     "DECREMENT_WRAP" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "BLOOD_COLOR" );
    lua_pushenum( L, DONT_BLEED, "DONT_BLEED" );
    lua_pushenum( L, BLOOD_COLOR_RED, "RED" );
    lua_pushenum( L, BLOOD_COLOR_YELLOW, "YELLOW" );
    lua_pushenum( L, BLOOD_COLOR_GREEN, "GREEN" );
    lua_pushenum( L, BLOOD_COLOR_MECH, "MECH" );
#if defined( HL2_EPISODIC )
    lua_pushenum( L, BLOOD_COLOR_ANTLION, "ANTLION" );
    lua_pushenum( L, BLOOD_COLOR_ZOMBIE, "ZOMBIE" );
    lua_pushenum( L, BLOOD_COLOR_ANTLION_WORKER, "ANTLION_WORKER" );
#else
    // GMod exposes the episodic blood colors in both Lua realms.
    lua_pushenum_nobare( L, 4, "ANTLION" );
    lua_pushenum_nobare( L, 5, "ZOMBIE" );
    lua_pushenum_nobare( L, 6, "ANTLION_WORKER" );
#endif
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "SOUND_LEVEL" );
    lua_pushenum( L, SNDLVL_NONE, "NONE" );
    lua_pushenum( L, SNDLVL_20dB, "Db20" );
    lua_pushenum( L, SNDLVL_20dB, "RUSTLING_LEAVES" );
    lua_pushenum( L, SNDLVL_25dB, "Db25" );
    lua_pushenum( L, SNDLVL_25dB, "WHISPERING" );
    lua_pushenum( L, SNDLVL_30dB, "Db30" );
    lua_pushenum( L, SNDLVL_30dB, "LIBRARY" );
    lua_pushenum( L, SNDLVL_35dB, "Db35" );
    lua_pushenum( L, SNDLVL_40dB, "Db40" );
    lua_pushenum( L, SNDLVL_45dB, "Db45" );
    lua_pushenum( L, SNDLVL_45dB, "REFRIGERATOR" );
    lua_pushenum( L, SNDLVL_50dB, "Db50" );
    lua_pushenum( L, SNDLVL_50dB, "AVERAGE_HOME" );
    lua_pushenum( L, SNDLVL_55dB, "Db55" );
    lua_pushenum( L, SNDLVL_55dB, "NORMAL_CONVERSATION" );
    lua_pushenum( L, SNDLVL_IDLE, "IDLE" );
    lua_pushenum( L, SNDLVL_60dB, "Db60" );
    lua_pushenum( L, SNDLVL_60dB, "NORMAL_CONVERSATION" );
    lua_pushenum( L, SNDLVL_65dB, "Db65" );
    lua_pushenum( L, SNDLVL_65dB, "WASHING_MACHINE" );
    lua_pushenum( L, SNDLVL_STATIC, "STATIC" );
    lua_pushenum( L, SNDLVL_70dB, "Db70" );
    lua_pushenum( L, SNDLVL_70dB, "CAR" );
    lua_pushenum( L, SNDLVL_NORM, "NORMAL" );
    lua_pushenum( L, SNDLVL_75dB, "Db75" );
    lua_pushenum( L, SNDLVL_75dB, "BUSY_TRAFFIC" );
    lua_pushenum( L, SNDLVL_80dB, "Db80" );
    lua_pushenum( L, SNDLVL_80dB, "MINI_BIKE" );
    lua_pushenum( L, SNDLVL_TALKING, "TALKING" );
    lua_pushenum( L, SNDLVL_85dB, "Db85" );
    lua_pushenum( L, SNDLVL_85dB, "AVERAGE_FACTORY" );
    lua_pushenum( L, SNDLVL_90dB, "Db90" );
    lua_pushenum( L, SNDLVL_90dB, "SCREAMING_CHILD" );
    lua_pushenum( L, SNDLVL_95dB, "Db95" );
    lua_pushenum( L, SNDLVL_100dB, "Db100" );
    lua_pushenum( L, SNDLVL_100dB, "SUBWAY_TRAIN" );
    lua_pushenum( L, SNDLVL_105dB, "Db105" );
    lua_pushenum( L, SNDLVL_105dB, "HELICOPTER" );
    lua_pushenum( L, SNDLVL_110dB, "Db110" );
    lua_pushenum( L, SNDLVL_110dB, "SNOWMOBILE" );
    lua_pushenum( L, SNDLVL_120dB, "Db120" );
    lua_pushenum( L, SNDLVL_120dB, "AUTO_HORN" );
    lua_pushenum( L, SNDLVL_130dB, "Db130" );
    lua_pushenum( L, SNDLVL_130dB, "AIR_RAID_SIREN" );
    lua_pushenum( L, SNDLVL_GUNFIRE, "GUNFIRE" );
    lua_pushenum( L, SNDLVL_140dB, "Db140" );
    lua_pushenum( L, SNDLVL_150dB, "Db150" );
    lua_pushenum( L, SNDLVL_180dB, "Db180" );
    lua_pushenum( L, SNDLVL_180dB, "ROCKET_LAUNCHING" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "USE_TYPE" );
    lua_pushenum( L, USE_OFF, "OFF" );
    lua_pushenum( L, USE_ON, "ON" );
    lua_pushenum( L, USE_SET, "SET" );
    lua_pushenum( L, USE_TOGGLE, "TOGGLE" );
    LUA_SET_ENUM_LIB_END( L );
    lua_pushinteger( L, USE_OFF );
    lua_setglobal( L, "USE_OFF" );
    lua_pushinteger( L, USE_ON );
    lua_setglobal( L, "USE_ON" );
    lua_pushinteger( L, USE_SET );
    lua_setglobal( L, "USE_SET" );
    lua_pushinteger( L, USE_TOGGLE );
    lua_setglobal( L, "USE_TOGGLE" );

    LUA_SET_ENUM_LIB_BEGIN( L, "DAMAGE_TYPE" );
    lua_pushenum( L, DMG_GENERIC, "GENERIC" );
    lua_pushenum( L, DMG_CRUSH, "CRUSH" );
    lua_pushenum( L, DMG_BULLET, "BULLET" );
    lua_pushenum( L, DMG_SLASH, "SLASH" );
    lua_pushenum( L, DMG_BURN, "BURN" );
    lua_pushenum( L, DMG_VEHICLE, "VEHICLE" );
    lua_pushenum( L, DMG_FALL, "FALL" );
    lua_pushenum( L, DMG_BLAST, "BLAST" );
    lua_pushenum( L, DMG_CLUB, "CLUB" );
    lua_pushenum( L, DMG_SHOCK, "SHOCK" );
    lua_pushenum( L, DMG_SONIC, "SONIC" );
    lua_pushenum( L, DMG_ENERGYBEAM, "ENERGY_BEAM" );
    lua_pushenum( L, DMG_PREVENT_PHYSICS_FORCE, "PREVENT_PHYSICS_FORCE" );
    lua_pushenum( L, DMG_NEVERGIB, "NEVER_GIB" );
    lua_pushenum( L, DMG_ALWAYSGIB, "ALWAYS_GIB" );
    lua_pushenum( L, DMG_DROWN, "DROWN" );
    lua_pushenum( L, DMG_PARALYZE, "PARALYZE" );
    lua_pushenum( L, DMG_NERVEGAS, "NERVE_GAS" );
    lua_pushenum( L, DMG_POISON, "POISON" );
    lua_pushenum( L, DMG_RADIATION, "RADIATION" );
    lua_pushenum( L, DMG_DROWNRECOVER, "DROWN_RECOVER" );
    lua_pushenum( L, DMG_ACID, "ACID" );
    lua_pushenum( L, DMG_SLOWBURN, "SLOW_BURN" );
    lua_pushenum( L, DMG_REMOVENORAGDOLL, "REMOVE_NO_RAGDOLL" );
    lua_pushenum( L, DMG_PHYSGUN, "PHYSGUN" );
    lua_pushenum( L, DMG_PLASMA, "PLASMA" );
    lua_pushenum( L, DMG_AIRBOAT, "AIRBOAT" );
    lua_pushenum( L, DMG_DISSOLVE, "DISSOLVE" );
    lua_pushenum( L, DMG_BLAST_SURFACE, "BLAST_SURFACE" );
    lua_pushenum( L, DMG_DIRECT, "DIRECT" );
    lua_pushenum( L, DMG_BUCKSHOT, "BUCKSHOT" );
    lua_pushenum( L, DMG_LASTGENERICFLAG, "LAST_GENERIC_FLAG" );
    // HL2 SPECIFIC (hl2_shareddefs.h)
    lua_pushenum( L, DMG_SNIPER, "SNIPER" );
    lua_pushenum( L, DMG_MISSILEDEFENSE, "MISSILE_DEFENSE" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "HIT_GROUP" );
    lua_pushenum( L, HITGROUP_GENERIC, "GENERIC" );
    lua_pushenum( L, HITGROUP_HEAD, "HEAD" );
    lua_pushenum( L, HITGROUP_CHEST, "CHEST" );
    lua_pushenum( L, HITGROUP_STOMACH, "STOMACH" );
    lua_pushenum( L, HITGROUP_LEFTARM, "LEFT_ARM" );
    lua_pushenum( L, HITGROUP_RIGHTARM, "RIGHT_ARM" );
    lua_pushenum( L, HITGROUP_LEFTLEG, "LEFT_LEG" );
    lua_pushenum( L, HITGROUP_RIGHTLEG, "RIGHT_LEG" );
    lua_pushenum( L, HITGROUP_GEAR, "GEAR" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "MATERIAL_TYPE" );
    lua_pushenum( L, CHAR_TEX_ANTLION, "ANTLION" );
    lua_pushenum( L, CHAR_TEX_BLOODYFLESH, "BLOODY_FLESH" );
    lua_pushenum( L, CHAR_TEX_CONCRETE, "CONCRETE" );
    lua_pushenum( L, CHAR_TEX_DIRT, "DIRT" );
    lua_pushenum( L, CHAR_TEX_EGGSHELL, "EGGSHELL" );
    lua_pushenum( L, CHAR_TEX_FLESH, "FLESH" );
    lua_pushenum( L, CHAR_TEX_GRATE, "GRATE" );
    lua_pushenum( L, CHAR_TEX_ALIENFLESH, "ALIEN_FLESH" );
    lua_pushenum( L, CHAR_TEX_CLIP, "CLIP" );
    // HL2SB: not present in this engine -> lua_pushenum( L, CHAR_TEX_SNOW, "SNOW" );
    lua_pushenum( L, CHAR_TEX_PLASTIC, "PLASTIC" );
    lua_pushenum( L, CHAR_TEX_METAL, "METAL" );
    lua_pushenum( L, CHAR_TEX_SAND, "SAND" );
    lua_pushenum( L, CHAR_TEX_FOLIAGE, "FOLIAGE" );
    lua_pushenum( L, CHAR_TEX_COMPUTER, "COMPUTER" );
    lua_pushenum( L, CHAR_TEX_SLOSH, "SLOSH" );
    lua_pushenum( L, CHAR_TEX_TILE, "TILE" );
    // HL2SB: not present in this engine -> lua_pushenum( L, CHAR_TEX_GRASS, "GRASS" );
    lua_pushenum( L, CHAR_TEX_VENT, "VENT" );
    lua_pushenum( L, CHAR_TEX_WOOD, "WOOD" );
    // HL2SB: not present in this engine -> lua_pushenum( L, CHAR_TEX_DEFAULT, "DEFAULT" );
    lua_pushenum( L, CHAR_TEX_GLASS, "GLASS" );
    lua_pushenum( L, CHAR_TEX_WARPSHIELD, "WARP_SHIELD" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "NETWORK_VARIABLE_TYPE" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_BOOLEAN, "BOOLEAN" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_INTEGER, "INTEGER" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_FLOAT, "FLOAT" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_VECTOR, "VECTOR" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_ANGLE, "ANGLE" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_STRING, "STRING" );
    // HL2SB: not present in this engine -> lua_pushenum( L, TYPE_ENTITY, "ENTITY" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "HUD_PRINT" );
    lua_pushenum( L, HUD_PRINTNOTIFY, "NOTIFY" );
    lua_pushenum( L, HUD_PRINTCONSOLE, "CONSOLE" );
    lua_pushenum( L, HUD_PRINTTALK, "TALK" );
    lua_pushenum( L, HUD_PRINTCENTER, "CENTER" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "PLAYER_ANIMATION_EVENT" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_PRIMARY, "ATTACK_PRIMARY" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_SECONDARY, "ATTACK_SECONDARY" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_GRENADE, "ATTACK_GRENADE" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD, "RELOAD" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD_LOOP, "RELOAD_LOOP" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD_END, "RELOAD_END" );
    lua_pushenum( L, PLAYERANIMEVENT_JUMP, "JUMP" );
    lua_pushenum( L, PLAYERANIMEVENT_SWIM, "SWIM" );
    lua_pushenum( L, PLAYERANIMEVENT_DIE, "DIE" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_CHEST, "FLINCH_CHEST" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_HEAD, "FLINCH_HEAD" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_LEFTARM, "FLINCH_LEFT_ARM" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_RIGHTARM, "FLINCH_RIGHT_ARM" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_LEFTLEG, "FLINCH_LEFT_LEG" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_RIGHTLEG, "FLINCH_RIGHT_LEG" );
    lua_pushenum( L, PLAYERANIMEVENT_DOUBLEJUMP, "DOUBLE_JUMP" );
    lua_pushenum( L, PLAYERANIMEVENT_CANCEL, "CANCEL" );
    lua_pushenum( L, PLAYERANIMEVENT_SPAWN, "SPAWN" );
    lua_pushenum( L, PLAYERANIMEVENT_SNAP_YAW, "SNAP_YAW" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM, "CUSTOM" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_GESTURE, "CUSTOM_GESTURE" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_SEQUENCE, "CUSTOM_SEQUENCE" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_GESTURE_SEQUENCE, "CUSTOM_GESTURE_SEQUENCE" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_PRE, "ATTACK_PRE" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_POST, "ATTACK_POST" );
    lua_pushenum( L, PLAYERANIMEVENT_GRENADE1_DRAW, "GRENADE1_DRAW" );
    lua_pushenum( L, PLAYERANIMEVENT_GRENADE2_DRAW, "GRENADE2_DRAW" );
    lua_pushenum( L, PLAYERANIMEVENT_GRENADE1_THROW, "GRENADE1_THROW" );
    lua_pushenum( L, PLAYERANIMEVENT_GRENADE2_THROW, "GRENADE2_THROW" );
    lua_pushenum( L, PLAYERANIMEVENT_VOICE_COMMAND_GESTURE, "VOICE_COMMAND_GESTURE" );
    lua_pushenum( L, PLAYERANIMEVENT_DOUBLEJUMP_CROUCH, "DOUBLE_JUMP_CROUCH" );
    lua_pushenum( L, PLAYERANIMEVENT_STUN_BEGIN, "STUN_BEGIN" );
    lua_pushenum( L, PLAYERANIMEVENT_STUN_MIDDLE, "STUN_MIDDLE" );
    lua_pushenum( L, PLAYERANIMEVENT_STUN_END, "STUN_END" );
    // HL2SB: not present in this engine -> lua_pushenum( L, PLAYERANIMEVENT_PASSTIME_THROW_BEGIN, "PASSTIME_THROW_BEGIN" );
    // HL2SB: not present in this engine -> lua_pushenum( L, PLAYERANIMEVENT_PASSTIME_THROW_MIDDLE, "PASSTIME_THROW_MIDDLE" );
    // HL2SB: not present in this engine -> lua_pushenum( L, PLAYERANIMEVENT_PASSTIME_THROW_END, "PASSTIME_THROW_END" );
    // HL2SB: not present in this engine -> lua_pushenum( L, PLAYERANIMEVENT_PASSTIME_THROW_CANCEL, "PASSTIME_THROW_CANCEL" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_PRIMARY_SUPER, "ATTACK_PRIMARY_SUPER" );
    lua_pushenum( L, PLAYERANIMEVENT_COUNT, "COUNT" );
    LUA_SET_ENUM_LIB_END( L );

    // HL2SB GMod compat: TEXT_ALIGN.
    //
    // GMod publishes TEXT_ALIGN_LEFT / CENTER / RIGHT / TOP / BOTTOM as plain
    // globals and scripts hand them straight to draw.SimpleText* and surface.*
    // (npc_verity's nav-generation overlay does: draw.SimpleTextOutlined( ...,
    // TEXT_ALIGN_CENTER, TEXT_ALIGN_TOP, ... )).  The values are GMod's, and
    // lua/includes/modules/draw.lua declares the same five inside its table.
    //
    // nobare on purpose: the short names would publish LEFT / RIGHT / TOP / BOTTOM
    // as globals, and those belong to GMod's DOCK enum - see the comment on
    // lua_pushenum_nobare in luamanager.h (that collision is what broke docking).
    LUA_SET_ENUM_LIB_BEGIN( L, "TEXT_ALIGN" );
    lua_pushenum_nobare( L, 0, "LEFT" );
    lua_pushenum_nobare( L, 1, "CENTER" );
    lua_pushenum_nobare( L, 2, "RIGHT" );
    lua_pushenum_nobare( L, 3, "TOP" );
    lua_pushenum_nobare( L, 4, "BOTTOM" );
    LUA_SET_ENUM_LIB_END( L );

    return 0;
}

/*
** Open ACT_* enum library
*/
LUALIB_API int luaopen_ACTIVITY( lua_State *L )
{
    // Experiment; In order to get all ACT_* enums available in time,
    // we moved this from CWorld and C_World to here.
    ActivityList_Init();

    // Andrew; There's a big issue with including the Activity enumeration
    // library, and that issue is that it's massive. While we clean up _G by
    // placing it in it's own library and increase lookup times across nearly
    // all of our resources, it may be best that we make it a standard practice
    // for developers to look up the enumerations that they need on an
    // as-needed basis, and store them as locals in their relative files, or
    // simply use the raw value of that enumeration in scripts, which is the
    // most performance efficient option.

    // Experiment; Thanks Andrew, but for GMod compatibility we have to ignore
    // the above advice and registers all enumerations.
    // Leaving Andrew's advice here for future reference.
    LUA_SET_ENUM_LIB_BEGIN( L, "ACTIVITY" );
    lua_pushenum( L, ACT_INVALID, "ACT_INVALID" );
    // HL2SB (2026-09-21): one-shot bisection instrumentation for the
    // "ACTIVITY FAILED: attempt to index a string value" failure.  The
    // REGISTER_SHARED_ACTIVITY macro (activitylist.h) indexes slot -3, so if
    // the two values BEGIN left (_E and the new enum table) are not what we
    // think, THIS line says so before the first registration runs.
    extern ConVar hl2sb_dev_msgs;
    if ( hl2sb_dev_msgs.GetBool() )
        Msg( "[HL2SB] ACT pre-reg: top=%d _E=%s T=%s\n",
            lua_gettop( L ), luaL_typename( L, -2 ), luaL_typename( L, -1 ) );
    ActivityList_RegisterSharedActivities();
    if ( hl2sb_dev_msgs.GetBool() )
        Msg( "[HL2SB] ACT post-reg: top=%d\n", lua_gettop( L ) );

    // HL2SB: the registry above is the curated HL2 shared-activity list (877
    // entries), and a handful of members of the ai_activity.h enum are NOT part
    // of it, so they reached Lua as nothing at all.  GMod exposes the whole
    // enum, and addons rely on it: SCP-096's nextbot calls
    // self:StartActivity( ACT_IDLETORUN ), which with the name nil raised
    // "attempt to call a method 'StartActivity' (a nil value)" from inside the
    // bot's behaviour coroutine and silently stopped its state machine.
    //
    // These are pushed with their real enum values and are deliberately NOT
    // registered in the shared list -- ActivityList_RegisterSharedActivity()
    // asserts that shared activities arrive in enum order, and these sit in the
    // middle of the enum while the registry stops earlier.  A value that no
    // model maps costs nothing: SelectWeightedSequence() finds no sequence and
    // CBaseAnimating:StartActivity() skips negative results.  The weapon and
    // HL2MP spellings (ACT_VM_*, ACT_MP_*) are already published by
    // lua/includes/extensions/gmod_globals.lua, so they are not repeated here.
    lua_pushenum( L, ACT_IDLETORUN, "ACT_IDLETORUN" );
    lua_pushenum( L, ACT_RUNTOIDLE, "ACT_RUNTOIDLE" );
    lua_pushenum( L, ACT_SPRINT, "ACT_SPRINT" );
    lua_pushenum( L, ACT_GET_DOWN_STAND, "ACT_GET_DOWN_STAND" );
    lua_pushenum( L, ACT_GET_UP_STAND, "ACT_GET_UP_STAND" );
    lua_pushenum( L, ACT_GET_DOWN_CROUCH, "ACT_GET_DOWN_CROUCH" );
    lua_pushenum( L, ACT_GET_UP_CROUCH, "ACT_GET_UP_CROUCH" );
    lua_pushenum( L, ACT_PRONE_FORWARD, "ACT_PRONE_FORWARD" );
    lua_pushenum( L, ACT_PRONE_IDLE, "ACT_PRONE_IDLE" );
    lua_pushenum( L, ACT_DEEPIDLE1, "ACT_DEEPIDLE1" );
    lua_pushenum( L, ACT_DEEPIDLE2, "ACT_DEEPIDLE2" );
    lua_pushenum( L, ACT_DEEPIDLE3, "ACT_DEEPIDLE3" );
    lua_pushenum( L, ACT_DEEPIDLE4, "ACT_DEEPIDLE4" );

    LUA_SET_ENUM_LIB_END( L );

    return 0;
}

/*
** Open ButtonCode_t enum library
*/
LUALIB_API int luaopen_BUTTON( lua_State *L )
{
    // Expose ButtonCode_t as enums
    LUA_SET_ENUM_LIB_BEGIN( L, "BUTTON" );

    lua_pushenum( L, BUTTON_CODE_INVALID, "BUTTON_CODE_INVALID" );
    lua_pushenum( L, BUTTON_CODE_NONE, "BUTTON_CODE_NONE" );
    lua_pushenum( L, KEY_FIRST, "KEY_FIRST" );
    lua_pushenum( L, KEY_NONE, "KEY_NONE" );

    lua_pushenum( L, KEY_0, "KEY_0" );
    lua_pushenum( L, KEY_1, "KEY_1" );
    lua_pushenum( L, KEY_2, "KEY_2" );
    lua_pushenum( L, KEY_3, "KEY_3" );
    lua_pushenum( L, KEY_4, "KEY_4" );
    lua_pushenum( L, KEY_5, "KEY_5" );
    lua_pushenum( L, KEY_6, "KEY_6" );
    lua_pushenum( L, KEY_7, "KEY_7" );
    lua_pushenum( L, KEY_8, "KEY_8" );
    lua_pushenum( L, KEY_9, "KEY_9" );

    lua_pushenum( L, KEY_A, "KEY_A" );
    lua_pushenum( L, KEY_B, "KEY_B" );
    lua_pushenum( L, KEY_C, "KEY_C" );
    lua_pushenum( L, KEY_D, "KEY_D" );
    lua_pushenum( L, KEY_E, "KEY_E" );
    lua_pushenum( L, KEY_F, "KEY_F" );
    lua_pushenum( L, KEY_G, "KEY_G" );
    lua_pushenum( L, KEY_H, "KEY_H" );
    lua_pushenum( L, KEY_I, "KEY_I" );
    lua_pushenum( L, KEY_J, "KEY_J" );
    lua_pushenum( L, KEY_K, "KEY_K" );
    lua_pushenum( L, KEY_L, "KEY_L" );
    lua_pushenum( L, KEY_M, "KEY_M" );
    lua_pushenum( L, KEY_N, "KEY_N" );
    lua_pushenum( L, KEY_O, "KEY_O" );
    lua_pushenum( L, KEY_P, "KEY_P" );
    lua_pushenum( L, KEY_Q, "KEY_Q" );
    lua_pushenum( L, KEY_R, "KEY_R" );
    lua_pushenum( L, KEY_S, "KEY_S" );
    lua_pushenum( L, KEY_T, "KEY_T" );
    lua_pushenum( L, KEY_U, "KEY_U" );
    lua_pushenum( L, KEY_V, "KEY_V" );
    lua_pushenum( L, KEY_W, "KEY_W" );
    lua_pushenum( L, KEY_X, "KEY_X" );
    lua_pushenum( L, KEY_Y, "KEY_Y" );
    lua_pushenum( L, KEY_Z, "KEY_Z" );

    lua_pushenum( L, KEY_PAD_0, "KEYPAD_0" );
    lua_pushenum( L, KEY_PAD_1, "KEYPAD_1" );
    lua_pushenum( L, KEY_PAD_2, "KEYPAD_2" );
    lua_pushenum( L, KEY_PAD_3, "KEYPAD_3" );
    lua_pushenum( L, KEY_PAD_4, "KEYPAD_4" );
    lua_pushenum( L, KEY_PAD_5, "KEYPAD_5" );
    lua_pushenum( L, KEY_PAD_6, "KEYPAD_6" );
    lua_pushenum( L, KEY_PAD_7, "KEYPAD_7" );
    lua_pushenum( L, KEY_PAD_8, "KEYPAD_8" );
    lua_pushenum( L, KEY_PAD_9, "KEYPAD_9" );

    lua_pushenum( L, KEY_PAD_DIVIDE, "KEYPAD_DIVIDE" );
    lua_pushenum( L, KEY_PAD_MULTIPLY, "KEYPAD_MULTIPLY" );
    lua_pushenum( L, KEY_PAD_MINUS, "KEYPAD_MINUS" );
    lua_pushenum( L, KEY_PAD_PLUS, "KEYPAD_PLUS" );
    lua_pushenum( L, KEY_PAD_ENTER, "KEYPAD_ENTER" );
    lua_pushenum( L, KEY_PAD_DECIMAL, "KEYPAD_DECIMAL" );

    lua_pushenum( L, KEY_LBRACKET, "KEY_BRACKET_LEFT" );
    lua_pushenum( L, KEY_RBRACKET, "KEY_BRACKET_RIGHT" );
    lua_pushenum( L, KEY_SEMICOLON, "KEY_SEMICOLON" );
    lua_pushenum( L, KEY_APOSTROPHE, "KEY_APOSTROPHE" );
    lua_pushenum( L, KEY_BACKQUOTE, "KEY_BACKQUOTE" );
    lua_pushenum( L, KEY_COMMA, "KEY_COMMA" );
    lua_pushenum( L, KEY_PERIOD, "KEY_PERIOD" );
    lua_pushenum( L, KEY_SLASH, "KEY_SLASH" );
    lua_pushenum( L, KEY_BACKSLASH, "KEY_BACKSLASH" );
    lua_pushenum( L, KEY_MINUS, "KEY_MINUS" );
    lua_pushenum( L, KEY_EQUAL, "KEY_EQUAL" );
    lua_pushenum( L, KEY_ENTER, "KEY_ENTER" );
    lua_pushenum( L, KEY_SPACE, "KEY_SPACE" );
    lua_pushenum( L, KEY_BACKSPACE, "KEY_BACKSPACE" );
    lua_pushenum( L, KEY_TAB, "KEY_TAB" );
    lua_pushenum( L, KEY_CAPSLOCK, "KEY_CAPSLOCK" );
    lua_pushenum( L, KEY_NUMLOCK, "KEY_NUM_LOCK" );
    lua_pushenum( L, KEY_ESCAPE, "KEY_ESCAPE" );
    lua_pushenum( L, KEY_SCROLLLOCK, "KEY_SCROLL_LOCK" );
    lua_pushenum( L, KEY_INSERT, "KEY_INSERT" );
    lua_pushenum( L, KEY_DELETE, "KEY_DELETE" );
    lua_pushenum( L, KEY_HOME, "KEY_HOME" );
    lua_pushenum( L, KEY_END, "KEY_END" );
    lua_pushenum( L, KEY_PAGEUP, "KEY_PAGE_UP" );
    lua_pushenum( L, KEY_PAGEDOWN, "KEY_PAGE_DOWN" );
    lua_pushenum( L, KEY_BREAK, "KEY_BREAK" );

    lua_pushenum( L, KEY_LSHIFT, "KEY_SHIFT_LEFT" );
    lua_pushenum( L, KEY_RSHIFT, "KEY_SHIFT_RIGHT" );
    lua_pushenum( L, KEY_LALT, "KEY_ALT_LEFT" );
    lua_pushenum( L, KEY_RALT, "KEY_ALT_RIGHT" );
    lua_pushenum( L, KEY_LCONTROL, "KEY_CONTROL_LEFT" );
    lua_pushenum( L, KEY_RCONTROL, "KEY_CONTROL_RIGHT" );
    lua_pushenum( L, KEY_LWIN, "KEY_WINDOWS_LEFT" );
    lua_pushenum( L, KEY_RWIN, "KEY_WINDOWS_RIGHT" );
    lua_pushenum( L, KEY_APP, "KEY_APP" );

    lua_pushenum( L, KEY_UP, "KEY_UP" );
    lua_pushenum( L, KEY_LEFT, "KEY_LEFT" );
    lua_pushenum( L, KEY_DOWN, "KEY_DOWN" );
    lua_pushenum( L, KEY_RIGHT, "KEY_RIGHT" );

    lua_pushenum( L, KEY_F1, "KEY_F1" );
    lua_pushenum( L, KEY_F2, "KEY_F2" );
    lua_pushenum( L, KEY_F3, "KEY_F3" );
    lua_pushenum( L, KEY_F4, "KEY_F4" );
    lua_pushenum( L, KEY_F5, "KEY_F5" );
    lua_pushenum( L, KEY_F6, "KEY_F6" );
    lua_pushenum( L, KEY_F7, "KEY_F7" );
    lua_pushenum( L, KEY_F8, "KEY_F8" );
    lua_pushenum( L, KEY_F9, "KEY_F9" );
    lua_pushenum( L, KEY_F10, "KEY_F10" );
    lua_pushenum( L, KEY_F11, "KEY_F11" );
    lua_pushenum( L, KEY_F12, "KEY_F12" );

    lua_pushenum( L, KEY_CAPSLOCKTOGGLE, "KEY_CAPS_LOCK_TOGGLE" );
    lua_pushenum( L, KEY_NUMLOCKTOGGLE, "KEY_NUM_LOCK_TOGGLE" );
    lua_pushenum( L, KEY_SCROLLLOCKTOGGLE, "KEY_SCROLL_LOCK_TOGGLE" );

    lua_pushenum( L, KEY_LAST, "KEY_LAST" );

    lua_pushenum( L, MOUSE_FIRST, "MOUSE_FIRST" );
    lua_pushenum( L, MOUSE_LEFT, "MOUSE_LEFT" );
    lua_pushenum( L, MOUSE_RIGHT, "MOUSE_RIGHT" );
    lua_pushenum( L, MOUSE_MIDDLE, "MOUSE_MIDDLE" );
    lua_pushenum( L, MOUSE_4, "MOUSE_4" );
    lua_pushenum( L, MOUSE_5, "MOUSE_5" );
    lua_pushenum( L, MOUSE_WHEEL_UP, "MOUSE_WHEEL_UP" );
    lua_pushenum( L, MOUSE_WHEEL_DOWN, "MOUSE_WHEEL_DOWN" );
    lua_pushenum( L, MOUSE_LAST, "MOUSE_LAST" );

    lua_pushenum( L, JOYSTICK_FIRST, "JOYSTICK_FIRST" );
    lua_pushenum( L, JOYSTICK_FIRST_BUTTON, "JOYSTICK_FIRST_BUTTON" );
    lua_pushenum( L, JOYSTICK_LAST_BUTTON, "JOYSTICK_LAST_BUTTON" );
    lua_pushenum( L, JOYSTICK_FIRST_POV_BUTTON, "JOYSTICK_FIRST_POV_BUTTON" );
    lua_pushenum( L, JOYSTICK_LAST_POV_BUTTON, "JOYSTICK_LAST_POV_BUTTON" );
    lua_pushenum( L, JOYSTICK_FIRST_AXIS_BUTTON, "JOYSTICK_FIRST_AXIS_BUTTON" );
    lua_pushenum( L, JOYSTICK_LAST_AXIS_BUTTON, "JOYSTICK_LAST_AXIS_BUTTON" );
    lua_pushenum( L, JOYSTICK_LAST, "JOYSTICK_LAST" );

#if !defined( _X360 )
    lua_pushenum( L, NOVINT_FIRST, "NOVINT_FIRST" );
    lua_pushenum( L, NOVINT_LOGO_0, "NOVINT_LOGO_0" );
    lua_pushenum( L, NOVINT_TRIANGLE_0, "NOVINT_TRIANGLE_0" );
    lua_pushenum( L, NOVINT_BOLT_0, "NOVINT_BOLT_0" );
    lua_pushenum( L, NOVINT_PLUS_0, "NOVINT_PLUS_0" );
    lua_pushenum( L, NOVINT_LOGO_1, "NOVINT_LOGO_1" );
    lua_pushenum( L, NOVINT_TRIANGLE_1, "NOVINT_TRIANGLE_1" );
    lua_pushenum( L, NOVINT_BOLT_1, "NOVINT_BOLT_1" );
    lua_pushenum( L, NOVINT_PLUS_1, "NOVINT_PLUS_1" );
    lua_pushenum( L, NOVINT_LAST, "NOVINT_LAST" );
#endif

    lua_pushenum( L, BUTTON_CODE_LAST, "BUTTON_CODE_LAST" );
    lua_pushenum( L, BUTTON_CODE_COUNT, "BUTTON_CODE_COUNT" );

    LUA_SET_ENUM_LIB_END( L );

    return 0;
}

/*
** Open engine flags FL_* and EFL_ enum library (see m_fFlags and m_iEFlags)
*/
LUALIB_API int luaopen_FL( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_ENGINEFLAGSENUMLIBNAME );
    lua_pushenum( L, FL_ONGROUND, "ON_GROUND" );
    lua_pushenum( L, FL_DUCKING, "DUCKING" );
    lua_pushenum( L, FL_ANIMDUCKING, "DUCKING_ANIMATION" );
    lua_pushenum( L, FL_WATERJUMP, "WATER_JUMP" );
    lua_pushenum( L, FL_ONTRAIN, "ON_TRAIN" );
    lua_pushenum( L, FL_INRAIN, "IN_RAIN" );
    lua_pushenum( L, FL_FROZEN, "FROZEN" );
    lua_pushenum( L, FL_ATCONTROLS, "AT_CONTROLS" );
    lua_pushenum( L, FL_CLIENT, "CLIENT" );
    lua_pushenum( L, FL_FAKECLIENT, "FAKE_CLIENT" );
    lua_pushenum( L, FL_INWATER, "IN_WATER" );
    lua_pushenum( L, FL_FLY, "FLY" );
    lua_pushenum( L, FL_SWIM, "SWIM" );
    lua_pushenum( L, FL_CONVEYOR, "CONVEYOR" );
    lua_pushenum( L, FL_NPC, "NPC" );
    lua_pushenum( L, FL_GODMODE, "GOD_MODE" );
    lua_pushenum( L, FL_NOTARGET, "NO_TARGET" );
    lua_pushenum( L, FL_AIMTARGET, "AIM_TARGET" );
    lua_pushenum( L, FL_PARTIALGROUND, "PARTIAL_GROUND" );
    lua_pushenum( L, FL_STATICPROP, "STATIC_PROP" );
    lua_pushenum( L, FL_GRAPHED, "GRAPHED" );
    lua_pushenum( L, FL_GRENADE, "GRENADE" );
    lua_pushenum( L, FL_STEPMOVEMENT, "STEP_MOVEMENT" );
    lua_pushenum( L, FL_DONTTOUCH, "DONT_TOUCH" );
    lua_pushenum( L, FL_BASEVELOCITY, "BASE_VELOCITY" );
    lua_pushenum( L, FL_WORLDBRUSH, "WORLD_BRUSH" );
    lua_pushenum( L, FL_OBJECT, "OBJECT" );
    lua_pushenum( L, FL_KILLME, "KILL_ME" );
    lua_pushenum( L, FL_ONFIRE, "ON_FIRE" );
    lua_pushenum( L, FL_DISSOLVING, "DISSOLVING" );
    lua_pushenum( L, FL_TRANSRAGDOLL, "TRANSFORMING_TO_RAGDOLL" );
    lua_pushenum( L, FL_UNBLOCKABLE_BY_PLAYER, "UNBLOCKABLE_BY_PLAYER" );
    LUA_SET_ENUM_LIB_END( L );

    LUA_SET_ENUM_LIB_BEGIN( L, "ENTITY_FLAG" );
    lua_pushenum( L, EFL_KILLME, "KILL_ME" );
    lua_pushenum( L, EFL_DORMANT, "DORMANT" );
    lua_pushenum( L, EFL_NOCLIP_ACTIVE, "NOCLIP_ACTIVE" );
    lua_pushenum( L, EFL_SETTING_UP_BONES, "SETTING_UP_BONES" );
    lua_pushenum( L, EFL_KEEP_ON_RECREATE_ENTITIES, "KEEP_ON_RECREATE_ENTITIES" );
    lua_pushenum( L, EFL_HAS_PLAYER_CHILD, "HAS_PLAYER_CHILD" );
    lua_pushenum( L, EFL_DIRTY_SHADOWUPDATE, "DIRTY_SHADOW_UPDATE" );
    lua_pushenum( L, EFL_NOTIFY, "NOTIFY" );
    lua_pushenum( L, EFL_FORCE_CHECK_TRANSMIT, "FORCE_CHECK_TRANSMIT" );
    lua_pushenum( L, EFL_BOT_FROZEN, "BOT_FROZEN" );
    lua_pushenum( L, EFL_SERVER_ONLY, "SERVER_ONLY" );
    lua_pushenum( L, EFL_NO_AUTO_EDICT_ATTACH, "NO_AUTO_EDICT_ATTACH" );
    lua_pushenum( L, EFL_DIRTY_ABSTRANSFORM, "DIRTY_ABSOLUTE_TRANSFORM" );
    lua_pushenum( L, EFL_DIRTY_ABSVELOCITY, "DIRTY_ABSOLUTE_VELOCITY" );
    lua_pushenum( L, EFL_DIRTY_ABSANGVELOCITY, "DIRTY_ABSOLUTE_ANGULAR_VELOCITY" );
    lua_pushenum( L, EFL_DIRTY_SURROUNDING_COLLISION_BOUNDS, "DIRTY_SURROUNDING_COLLISION_BOUNDS" );
    lua_pushenum( L, EFL_DIRTY_SPATIAL_PARTITION, "DIRTY_SPATIAL_PARTITION" );
    lua_pushenum( L, EFL_IN_SKYBOX, "IN_SKYBOX" );
    lua_pushenum( L, EFL_USE_PARTITION_WHEN_NOT_SOLID, "USE_PARTITION_WHEN_NOT_SOLID" );
    lua_pushenum( L, EFL_TOUCHING_FLUID, "TOUCHING_FLUID" );
    lua_pushenum( L, EFL_IS_BEING_LIFTED_BY_BARNACLE, "IS_BEING_LIFTED_BY_BARNACLE" );
    lua_pushenum( L, EFL_NO_ROTORWASH_PUSH, "NO_ROTORWASH_PUSH" );
    lua_pushenum( L, EFL_NO_THINK_FUNCTION, "NO_THINK_FUNCTION" );
    lua_pushenum( L, EFL_NO_GAME_PHYSICS_SIMULATION, "NO_GAME_PHYSICS_SIMULATION" );
    lua_pushenum( L, EFL_CHECK_UNTOUCH, "CHECK_UNTOUCH" );
    lua_pushenum( L, EFL_DONTBLOCKLOS, "DONT_BLOCK_LINE_OF_SIGHT" );
    lua_pushenum( L, EFL_DONTWALKON, "DONT_WALK_ON" );
    lua_pushenum( L, EFL_NO_DISSOLVE, "NO_DISSOLVE" );
    lua_pushenum( L, EFL_NO_MEGAPHYSCANNON_RAGDOLL, "NO_MEGA_PHYSCANNON_RAGDOLL" );
    lua_pushenum( L, EFL_NO_WATER_VELOCITY_CHANGE, "NO_WATER_VELOCITY_CHANGE" );
    lua_pushenum( L, EFL_NO_PHYSCANNON_INTERACTION, "NO_PHYSCANNON_INTERACTION" );
    lua_pushenum( L, EFL_NO_DAMAGE_FORCES, "NO_DAMAGE_FORCES" );
    LUA_SET_ENUM_LIB_END( L );

    return 0;
}

/*
** Open OBS_MODE_* enum library
*/
LUALIB_API int luaopen_OBS_MODE( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_OBSMODELIBNAME );
    lua_pushenum( L, OBS_MODE_NONE, "NONE" );
    lua_pushenum( L, OBS_MODE_DEATHCAM, "DEATHCAM" );
    lua_pushenum( L, OBS_MODE_FREEZECAM, "FREEZECAM" );
    lua_pushenum( L, OBS_MODE_FIXED, "FIXED" );
    lua_pushenum( L, OBS_MODE_IN_EYE, "IN_EYE" );
    lua_pushenum( L, OBS_MODE_CHASE, "CHASE" );
    // HL2SB: not present in this engine -> lua_pushenum( L, OBS_MODE_POI, "POI" );
    lua_pushenum( L, OBS_MODE_ROAMING, "ROAMING" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open GESTURE_SLOT enum library
*/
LUALIB_API int luaopen_GESTURE_SLOT( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_GESTURESLOTLIBNAME );
    lua_pushenum( L, GESTURE_SLOT_ATTACK_AND_RELOAD, "ATTACK_AND_RELOAD" );
    lua_pushenum( L, GESTURE_SLOT_GRENADE, "GRENADE" );
    lua_pushenum( L, GESTURE_SLOT_JUMP, "JUMP" );
    lua_pushenum( L, GESTURE_SLOT_SWIM, "SWIM" );
    lua_pushenum( L, GESTURE_SLOT_FLINCH, "FLINCH" );
    lua_pushenum( L, GESTURE_SLOT_VCD, "VCD" );
    lua_pushenum( L, GESTURE_SLOT_CUSTOM, "CUSTOM" );
    lua_pushenum( L, GESTURE_SLOT_COUNT, "COUNT" );
    lua_pushenum( L, GESTURE_SLOT_INVALID, "INVALID" );

    // HL2SB (2026-09-27): GMod publishes the PLAYERANIMEVENT_* values as flat
    // globals (multiplayer_animstate.h enum; same numbering as GMod's
    // client/server dlls, which carry them for the gesture system).
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_PRIMARY, "PLAYERANIMEVENT_ATTACK_PRIMARY" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_SECONDARY, "PLAYERANIMEVENT_ATTACK_SECONDARY" );
    lua_pushenum( L, PLAYERANIMEVENT_ATTACK_GRENADE, "PLAYERANIMEVENT_ATTACK_GRENADE" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD, "PLAYERANIMEVENT_RELOAD" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD_LOOP, "PLAYERANIMEVENT_RELOAD_LOOP" );
    lua_pushenum( L, PLAYERANIMEVENT_RELOAD_END, "PLAYERANIMEVENT_RELOAD_END" );
    lua_pushenum( L, PLAYERANIMEVENT_CANCEL_RELOAD, "PLAYERANIMEVENT_CANCEL_RELOAD" );
    lua_pushenum( L, PLAYERANIMEVENT_JUMP, "PLAYERANIMEVENT_JUMP" );
    lua_pushenum( L, PLAYERANIMEVENT_SWIM, "PLAYERANIMEVENT_SWIM" );
    lua_pushenum( L, PLAYERANIMEVENT_DIE, "PLAYERANIMEVENT_DIE" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_CHEST, "PLAYERANIMEVENT_FLINCH_CHEST" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_HEAD, "PLAYERANIMEVENT_FLINCH_HEAD" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_LEFTARM, "PLAYERANIMEVENT_FLINCH_LEFTARM" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_RIGHTARM, "PLAYERANIMEVENT_FLINCH_RIGHTARM" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_LEFTLEG, "PLAYERANIMEVENT_FLINCH_LEFTLEG" );
    lua_pushenum( L, PLAYERANIMEVENT_FLINCH_RIGHTLEG, "PLAYERANIMEVENT_FLINCH_RIGHTLEG" );
    lua_pushenum( L, PLAYERANIMEVENT_DOUBLEJUMP, "PLAYERANIMEVENT_DOUBLEJUMP" );
    lua_pushenum( L, PLAYERANIMEVENT_CANCEL, "PLAYERANIMEVENT_CANCEL" );
    lua_pushenum( L, PLAYERANIMEVENT_SPAWN, "PLAYERANIMEVENT_SPAWN" );
    lua_pushenum( L, PLAYERANIMEVENT_SNAP_YAW, "PLAYERANIMEVENT_SNAP_YAW" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM, "PLAYERANIMEVENT_CUSTOM" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_GESTURE, "PLAYERANIMEVENT_CUSTOM_GESTURE" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_SEQUENCE, "PLAYERANIMEVENT_CUSTOM_SEQUENCE" );
    lua_pushenum( L, PLAYERANIMEVENT_CUSTOM_GESTURE_SEQUENCE, "PLAYERANIMEVENT_CUSTOM_GESTURE_SEQUENCE" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open MOVETYPE_* enum library
*/
LUALIB_API int luaopen_MOVETYPE( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_MOVETYPELIBNAME );
    lua_pushenum( L, MOVETYPE_NONE, "NONE" );
    lua_pushenum( L, MOVETYPE_ISOMETRIC, "ISOMETRIC" );
    lua_pushenum( L, MOVETYPE_WALK, "WALK" );
    lua_pushenum( L, MOVETYPE_STEP, "STEP" );
    lua_pushenum( L, MOVETYPE_FLY, "FLY" );
    lua_pushenum( L, MOVETYPE_FLYGRAVITY, "FLY_GRAVITY" );
    lua_pushenum( L, MOVETYPE_VPHYSICS, "VPHYSICS" );
    lua_pushenum( L, MOVETYPE_PUSH, "PUSH" );
    lua_pushenum( L, MOVETYPE_NOCLIP, "NOCLIP" );
    lua_pushenum( L, MOVETYPE_LADDER, "LADDER" );
    lua_pushenum( L, MOVETYPE_OBSERVER, "OBSERVER" );
    lua_pushenum( L, MOVETYPE_CUSTOM, "CUSTOM" );
    lua_pushenum( L, MOVETYPE_LAST, "LAST" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open MOVECOLLIDE_* enum library
*/
LUALIB_API int luaopen_MOVECOLLIDE( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_MOVECOLLIDELIBNAME );
    lua_pushenum( L, MOVECOLLIDE_DEFAULT, "DEFAULT" );
    lua_pushenum( L, MOVECOLLIDE_FLY_BOUNCE, "FLY_BOUNCE" );
    lua_pushenum( L, MOVECOLLIDE_FLY_CUSTOM, "FLY_CUSTOM" );
    lua_pushenum( L, MOVECOLLIDE_FLY_SLIDE, "FLY_SLIDE" );
    lua_pushenum( L, MOVECOLLIDE_COUNT, "COUNT" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open SOLID_* enum library
*/
LUALIB_API int luaopen_SOLID( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_SOLIDLIBNAME );
    lua_pushenum( L, SOLID_NONE, "NONE" );
    lua_pushenum( L, SOLID_BSP, "BSP" );
    lua_pushenum( L, SOLID_BBOX, "AABB" );
    // HL2SB: GMod spells this constant SOLID_BBOX (npc_scp173's Initialize
    // passes SOLID_BBOX to Entity:SetSolid) -- the flat global from "AABB"
    // above is SOLID_AABB, so publish the GMod spelling too.
    lua_pushenum( L, SOLID_BBOX, "BBOX" );
    lua_pushenum( L, SOLID_OBB, "OBB" );
    lua_pushenum( L, SOLID_OBB_YAW, "OBB_YAW" );
    lua_pushenum( L, SOLID_CUSTOM, "CUSTOM" );
    lua_pushenum( L, SOLID_VPHYSICS, "VPHYSICS" );
    lua_pushenum( L, SOLID_LAST, "LAST" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open SOLIDFLAG_* enum library
*/
LUALIB_API int luaopen_SOLIDFLAG( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_SOLIDFLAGLIBNAME );
    lua_pushenum( L, FSOLID_CUSTOMRAYTEST, "CUSTOMRAYTEST" );
    lua_pushenum( L, FSOLID_CUSTOMBOXTEST, "CUSTOMBOXTEST" );
    lua_pushenum( L, FSOLID_NOT_SOLID, "NOT_SOLID" );
    lua_pushenum( L, FSOLID_TRIGGER, "TRIGGER" );
    lua_pushenum( L, FSOLID_NOT_STANDABLE, "NOT_STANDABLE" );
    lua_pushenum( L, FSOLID_VOLUME_CONTENTS, "VOLUME_CONTENTS" );
    lua_pushenum( L, FSOLID_FORCE_WORLD_ALIGNED, "FORCE_WORLD_ALIGNED" );
    lua_pushenum( L, FSOLID_USE_TRIGGER_BOUNDS, "USE_TRIGGER_BOUNDS" );
    lua_pushenum( L, FSOLID_ROOT_PARENT_ALIGNED, "ROOT_PARENT_ALIGNED" );
    lua_pushenum( L, FSOLID_TRIGGER_TOUCH_DEBRIS, "TRIGGER_TOUCH_DEBRIS" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open LIFE_* enum library
*/
LUALIB_API int luaopen_LIFE( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_LIFELIBNAME );
    lua_pushenum( L, LIFE_ALIVE, "ALIVE" );
    lua_pushenum( L, LIFE_DYING, "DYING" );
    lua_pushenum( L, LIFE_DEAD, "DEAD" );
    lua_pushenum( L, LIFE_RESPAWNABLE, "RESPAWNABLE" );
    lua_pushenum( L, LIFE_DISCARDBODY, "DISCARDBODY" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open EF_* enum library
*/
LUALIB_API int luaopen_EF( lua_State *L )
{
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_EFLIBNAME );
    lua_pushenum( L, EF_BONEMERGE, "BONE_MERGE" );
    lua_pushenum( L, EF_BRIGHTLIGHT, "BRIGHT_LIGHT" );
    lua_pushenum( L, EF_DIMLIGHT, "DIM_LIGHT" );
    lua_pushenum( L, EF_NOINTERP, "NO_INTERPOLATE" );
    lua_pushenum( L, EF_NOSHADOW, "NO_SHADOW" );
    lua_pushenum( L, EF_NODRAW, "NO_DRAW" );
    lua_pushenum( L, EF_NORECEIVESHADOW, "NO_RECEIVE_SHADOW" );
    lua_pushenum( L, EF_BONEMERGE_FASTCULL, "BONE_MERGE_FAST_CULL" );
    lua_pushenum( L, EF_ITEM_BLINK, "ITEM_BLINK" );
    lua_pushenum( L, EF_PARENT_ANIMATES, "PARENT_ANIMATES" );
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}

/*
** Open FL_EDICT_* enum library
*/
LUALIB_API int luaopen_FL_EDICT( lua_State *L )
{
    static const struct { const char *name; int value; } aliases[] = {
        { "FL_EDICT_CHANGED", FL_EDICT_CHANGED }, { "FL_EDICT_FREE", FL_EDICT_FREE },
        { "FL_EDICT_FULL", FL_EDICT_FULL }, { "FL_EDICT_FULL_CHECK", FL_EDICT_FULLCHECK },
        { "FL_EDICT_ALWAYS", FL_EDICT_ALWAYS }, { "FL_EDICT_DONTSEND", FL_EDICT_DONTSEND },
        { "FL_EDICT_PVSCHECK", FL_EDICT_PVSCHECK }, { "FL_EDICT_DONT_SEND", FL_EDICT_DONTSEND },
        { "FL_EDICT_PVS_CHECK", FL_EDICT_PVSCHECK },
        { "FL_EDICT_PENDING_DORMANT_CHECK", FL_EDICT_PENDING_DORMANT_CHECK },
        { "FL_EDICT_DIRTY_PVS_INFORMATION", FL_EDICT_DIRTY_PVS_INFORMATION },
    };
    for ( unsigned int i = 0; i < sizeof( aliases ) / sizeof( aliases[0] ); ++i )
    {
        lua_pushinteger( L, aliases[i].value );
        lua_setglobal( L, aliases[i].name );
    }
    LUA_SET_ENUM_LIB_BEGIN( L, LUA_FLEDICTLIBNAME );
    lua_pushenum( L, FL_EDICT_CHANGED, "CHANGED" );
    lua_pushenum( L, FL_EDICT_FREE, "FREE" );
    lua_pushenum( L, FL_EDICT_FULL, "FULL" );
    lua_pushenum( L, FL_EDICT_FULLCHECK, "FULL_CHECK" );
    lua_pushenum( L, FL_EDICT_ALWAYS, "ALWAYS" );
    // HL2SB: GMod spells these two WITHOUT the underscore
    // (sh_enumerations.lua:253-254 reads _E.EDICT_FLAG.DONTSEND and .PVSCHECK to
    // build TRANSMIT_NEVER / TRANSMIT_PVS).  This engine published only
    // DONT_SEND / PVS_CHECK, so both globals came out nil while the merge loop
    // happily produced FL_EDICT_DONT_SEND / FL_EDICT_PVS_CHECK.  The GMod spelling
    // is published with lua_pushenum_nobare because the bare DONTSEND / PVSCHECK
    // are generic names this file should not seize.
    lua_pushenum_nobare( L, FL_EDICT_DONTSEND, "DONTSEND" );
    lua_pushenum_nobare( L, FL_EDICT_PVSCHECK, "PVSCHECK" );
    // Legacy/engine spellings, kept so nothing that already reads them breaks.
    lua_pushenum_nobare( L, FL_EDICT_DONTSEND, "DONT_SEND" );
    lua_pushenum_nobare( L, FL_EDICT_PVSCHECK, "PVS_CHECK" );
    lua_pushenum( L, FL_EDICT_PENDING_DORMANT_CHECK, "PENDING_DORMANT_CHECK" );
    lua_pushenum( L, FL_EDICT_DIRTY_PVS_INFORMATION, "DIRTY_PVS_INFORMATION" );
    LUA_SET_ENUM_LIB_END( L );

    //---------------------------------------------------------------------
    // HL2SB: GMod's SF_* spawnflag globals -- the constants Entity:HasSpawnFlags
    // (a SHARED binding) takes.  The reference's client surface is only the
    // physics/weapon subset while its server carries the full NPC/citizen set;
    // the ifdef split below mirrors that per-realm surface. Client
    // values are the archived reference capture; the server-only NPC/citizen
    // values are the wiki/FGD constants (both spellings cross-check on every
    // name the archive covers).  nobare: the flat SF_<name> global is what
    // scripts read; the bare shortname must not leak (TEMPLATE, FOLLOW, GAG).
    //---------------------------------------------------------------------
    LUA_SET_ENUM_LIB_BEGIN( L, "SF" );
#ifdef CLIENT_DLL
    lua_pushenum_nobare( L, 8,        "PHYSPROP_MOTIONDISABLED" );
    lua_pushenum_nobare( L, 512,      "PHYSPROP_PREVENT_PICKUP" );
    lua_pushenum_nobare( L, 4194304,  "PHYSPROP_IS_GIB" );
    lua_pushenum_nobare( L, 32768,    "PHYSBOX_MOTIONDISABLED" );
    lua_pushenum_nobare( L, 1048576,  "PHYSBOX_ALWAYS_PICK_UP" );
    lua_pushenum_nobare( L, 2097152,  "PHYSBOX_NEVER_PICK_UP" );
    lua_pushenum_nobare( L, 4194304,  "PHYSBOX_NEVER_PUNT" );
    lua_pushenum_nobare( L, 1,        "WEAPON_START_CONSTRAINED" );
    lua_pushenum_nobare( L, 2,        "WEAPON_NO_PLAYER_PICKUP" );
    lua_pushenum_nobare( L, 4,        "WEAPON_NO_PHYSCANNON_PUNT" );
#else
    lua_pushenum_nobare( L, 8,        "PHYSPROP_MOTIONDISABLED" );
    lua_pushenum_nobare( L, 512,      "PHYSPROP_PREVENT_PICKUP" );
    lua_pushenum_nobare( L, 4194304,  "PHYSPROP_IS_GIB" );
    lua_pushenum_nobare( L, 32768,    "PHYSBOX_MOTIONDISABLED" );
    lua_pushenum_nobare( L, 1048576,  "PHYSBOX_ALWAYS_PICK_UP" );
    lua_pushenum_nobare( L, 2097152,  "PHYSBOX_NEVER_PICK_UP" );
    lua_pushenum_nobare( L, 4194304,  "PHYSBOX_NEVER_PUNT" );
    lua_pushenum_nobare( L, 1,        "WEAPON_START_CONSTRAINED" );
    lua_pushenum_nobare( L, 2,        "WEAPON_NO_PLAYER_PICKUP" );
    lua_pushenum_nobare( L, 4,        "WEAPON_NO_PHYSCANNON_PUNT" );
    lua_pushenum_nobare( L, 1,        "NPC_WAIT_TILL_SEEN" );
    lua_pushenum_nobare( L, 2,        "NPC_GAG" );
    lua_pushenum_nobare( L, 4,        "NPC_FALL_TO_GROUND" );
    lua_pushenum_nobare( L, 8,        "NPC_DROP_HEALTHKIT" );
    lua_pushenum_nobare( L, 16,       "NPC_START_EFFICIENT" );
    lua_pushenum_nobare( L, 128,      "NPC_WAIT_FOR_SCRIPT" );
    lua_pushenum_nobare( L, 256,      "NPC_LONG_RANGE" );
    lua_pushenum_nobare( L, 512,      "NPC_FADE_CORPSE" );
    lua_pushenum_nobare( L, 1024,     "NPC_ALWAYSTHINK" );
    lua_pushenum_nobare( L, 2048,     "NPC_TEMPLATE" );
    lua_pushenum_nobare( L, 4096,     "NPC_ALTCOLLISION" );
    lua_pushenum_nobare( L, 8192,     "NPC_NO_WEAPON_DROP" );
    lua_pushenum_nobare( L, 16384,    "NPC_NO_PLAYER_PUSHAWAY" );
    lua_pushenum_nobare( L, 65536,    "CITIZEN_FOLLOW" );
    lua_pushenum_nobare( L, 131072,   "CITIZEN_MEDIC" );
    lua_pushenum_nobare( L, 262144,   "CITIZEN_RANDOM_HEAD" );
    lua_pushenum_nobare( L, 524288,   "CITIZEN_AMMORESUPPLIER" );
    lua_pushenum_nobare( L, 1048576,  "CITIZEN_NOT_COMMANDABLE" );
    lua_pushenum_nobare( L, 2097152,  "CITIZEN_IGNORE_SEMAPHORE" );
    lua_pushenum_nobare( L, 4194304,  "CITIZEN_RANDOM_HEAD_MALE" );
    lua_pushenum_nobare( L, 8388608,  "CITIZEN_RANDOM_HEAD_FEMALE" );
    lua_pushenum_nobare( L, 16777216, "CITIZEN_USE_RENDER_BOUNDS" );
    lua_pushenum_nobare( L, 512,      "FLOOR_TURRET_CITIZEN" );
    lua_pushenum_nobare( L, 65536,    "ROLLERMINE_FRIENDLY" );
#endif
    LUA_SET_ENUM_LIB_END( L );
    return 0;
}
