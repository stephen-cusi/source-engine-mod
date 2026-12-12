//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//
//===========================================================================//

#define limaterial_cpp

#include "cbase.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"	// HL2SB (2026-10-03): IMaterialVar for IMaterial:SetString
#include "luamanager.h"
#include "luasrclib.h"
#include "limaterial.h"
#include "lColor.h"
#include "mathlib/lvector.h"
#include "filesystem.h"
#include "tier1/KeyValues.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


/*
** access functions (stack -> C)
*/


LUA_API lua_IMaterial *lua_tomaterial (lua_State *L, int idx) {
  lua_IMaterial **ppMaterial = (lua_IMaterial **)lua_touserdata(L, idx);
  return *ppMaterial;
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushmaterial (lua_State *L, lua_IMaterial *pMaterial) {
  if (pMaterial == NULL)
    lua_pushnil(L);
  else {
    lua_IMaterial **ppMaterial = (lua_IMaterial **)lua_newuserdata(L, sizeof(pMaterial));
    *ppMaterial = pMaterial;
    luaL_getmetatable(L, "IMaterial");
    lua_setmetatable(L, -2);
  }
}


LUALIB_API lua_IMaterial *luaL_checkmaterial (lua_State *L, int narg) {
  lua_IMaterial **d = (lua_IMaterial **)luaL_checkudata(L, narg, "IMaterial");
  return *d;
}


static int IMaterial_AddRef (lua_State *L) {
  luaL_checkmaterial(L, 1)->AddRef();
  return 0;
}

static int IMaterial_AlphaModulate (lua_State *L) {
  luaL_checkmaterial(L, 1)->AlphaModulate(luaL_checknumber(L, 1));
  return 0;
}

static int IMaterial_ColorModulate (lua_State *L) {
  luaL_checkmaterial(L, 1)->ColorModulate(luaL_checknumber(L, 1), luaL_checknumber(L, 2), luaL_checknumber(L, 3));
  return 0;
}

static int IMaterial_DecrementReferenceCount (lua_State *L) {
  luaL_checkmaterial(L, 1)->DecrementReferenceCount();
  return 0;
}

static int IMaterial_DeleteIfUnreferenced (lua_State *L) {
  luaL_checkmaterial(L, 1)->DeleteIfUnreferenced();
  return 0;
}

static int IMaterial_GetAlphaModulation (lua_State *L) {
  lua_pushnumber(L, luaL_checkmaterial(L, 1)->GetAlphaModulation());
  return 1;
}

static int IMaterial_GetColorModulation (lua_State *L) {
  float r, g, b;
  luaL_checkmaterial(L, 1)->GetColorModulation(&r, &g, &b);
  lua_pushnumber(L, r);
  lua_pushnumber(L, g);
  lua_pushnumber(L, b);
  return 3;
}

static int IMaterial_GetEnumerationID (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetEnumerationID());
  return 1;
}

static int IMaterial_GetMappingHeight (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetMappingHeight());
  return 1;
}

static int IMaterial_GetMappingWidth (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetMappingWidth());
  return 1;
}

static int IMaterial_GetMaterialPage (lua_State *L) {
  lua_pushmaterial(L, luaL_checkmaterial(L, 1)->GetMaterialPage());
  return 1;
}

static int IMaterial_GetMaterialVarFlag (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->GetMaterialVarFlag((MaterialVarFlags_t)luaL_checkint(L, 1)));
  return 1;
}

static int IMaterial_GetMorphFormat (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetMorphFormat());
  return 1;
}

static int IMaterial_GetName (lua_State *L) {
  lua_pushstring(L, luaL_checkmaterial(L, 1)->GetName());
  return 1;
}

static int IMaterial_GetNumAnimationFrames (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetNumAnimationFrames());
  return 1;
}

static int IMaterial_GetNumPasses (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetNumPasses());
  return 1;
}

static int IMaterial_GetPropertyFlag (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->GetPropertyFlag((MaterialPropertyTypes_t)luaL_checkint(L, 1)));
  return 1;
}

static int IMaterial_GetReflectivity (lua_State *L) {
  luaL_checkmaterial(L, 1)->GetReflectivity(luaL_checkvector(L, 2));
  return 0;
}

static int IMaterial_GetShaderName (lua_State *L) {
  lua_pushstring(L, luaL_checkmaterial(L, 1)->GetShaderName());
  return 1;
}

static int IMaterial_GetTextureGroupName (lua_State *L) {
  lua_pushstring(L, luaL_checkmaterial(L, 1)->GetTextureGroupName());
  return 1;
}

static int IMaterial_GetTextureMemoryBytes (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->GetTextureMemoryBytes());
  return 1;
}

static int IMaterial_HasProxy (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->HasProxy());
  return 1;
}

static int IMaterial_IncrementReferenceCount (lua_State *L) {
  luaL_checkmaterial(L, 1)->IncrementReferenceCount();
  return 0;
}

static int IMaterial_InMaterialPage (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->InMaterialPage());
  return 1;
}

static int IMaterial_IsAlphaTested (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsAlphaTested());
  return 1;
}

static int IMaterial_IsErrorMaterial (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsErrorMaterial());
  return 1;
}

static int IMaterial_IsSpriteCard (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsSpriteCard());
  return 1;
}

static int IMaterial_IsTranslucent (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsTranslucent());
  return 1;
}

static int IMaterial_IsTwoSided (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsTwoSided());
  return 1;
}

static int IMaterial_IsVertexLit (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->IsVertexLit());
  return 1;
}

static int IMaterial_NeedsFullFrameBufferTexture (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsFullFrameBufferTexture(luaL_optboolean(L, 1, 1)));
  return 1;
}

static int IMaterial_NeedsLightmapBlendAlpha (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsLightmapBlendAlpha());
  return 1;
}

static int IMaterial_NeedsPowerOfTwoFrameBufferTexture (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsPowerOfTwoFrameBufferTexture(luaL_optboolean(L, 1, 1)));
  return 1;
}

static int IMaterial_NeedsSoftwareLighting (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsSoftwareLighting());
  return 1;
}

static int IMaterial_NeedsSoftwareSkinning (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsSoftwareSkinning());
  return 1;
}

static int IMaterial_NeedsTangentSpace (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsTangentSpace());
  return 1;
}

static int IMaterial_RecomputeStateSnapshots (lua_State *L) {
  luaL_checkmaterial(L, 1)->RecomputeStateSnapshots();
  return 0;
}

static int IMaterial_Refresh (lua_State *L) {
  luaL_checkmaterial(L, 1)->Refresh();
  return 0;
}

static int IMaterial_RefreshPreservingMaterialVars (lua_State *L) {
  luaL_checkmaterial(L, 1)->RefreshPreservingMaterialVars();
  return 0;
}

static int IMaterial_Release (lua_State *L) {
  luaL_checkmaterial(L, 1)->Release();
  return 0;
}

static int IMaterial_SetMaterialVarFlag (lua_State *L) {
  luaL_checkmaterial(L, 1)->SetMaterialVarFlag((MaterialVarFlags_t)luaL_checkint(L, 1), luaL_checkboolean(L, 2));
  return 0;
}

static int IMaterial_SetShader (lua_State *L) {
  luaL_checkmaterial(L, 1)->SetShader(luaL_checkstring(L, 1));
  return 0;
}

static int IMaterial_SetUseFixedFunctionBakedLighting (lua_State *L) {
  luaL_checkmaterial(L, 1)->SetUseFixedFunctionBakedLighting(luaL_checkboolean(L, 1));
  return 0;
}

static int IMaterial_ShaderParamCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkmaterial(L, 1)->ShaderParamCount());
  return 1;
}

static int IMaterial_UsesEnvCubemap (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->UsesEnvCubemap());
  return 1;
}

static int IMaterial_WasReloadedFromWhitelist (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->WasReloadedFromWhitelist());
  return 1;
}

static int IMaterial___tostring (lua_State *L) {
  lua_pushfstring(L, "IMaterial: %s", luaL_checkmaterial(L, 1)->GetName());
  return 1;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat (2026-10-11): IMaterial:Recompute() -- GMod's name for
// RecomputeStateSnapshots.  Callers change a $-var (the pp/blurscreen "$blur"
// in derma_utils and the NVG addon's DOF) and call this to refresh the
// material's shader snapshots; GMod's own derma_utils.lua:31 is the canonical
// call site.
//-----------------------------------------------------------------------------
static int IMaterial_Recompute (lua_State *L) {
  luaL_checkmaterial(L, 1)->RecomputeStateSnapshots();
  return 0;
}


//-----------------------------------------------------------------------------
// Purpose: HL2SB - IMaterial:GetColor( x, y )
//
// GMod samples an atlas pixel through the material, and lua/derma/
// derma_gwen.lua:125 does exactly that while BUILDING its nine-slice borders
// (GWEN.CreateTextureBorder -> GWEN.TextureColor):
//
//     local mat = SKIN.GwenTexture        -- Material( "gwenskin/GModDefault.png" )
//     return mat:GetColor( x, y )
//
// That runs at LOAD time of lua/skins/default.lua, so without this binding the
// whole skin file failed:
//
//     [Lua] FAILED lua/skins/default.lua:
//       lua/derma/derma_gwen.lua:125: attempt to call a nil value (method 'GetColor')
//
// and the failure is silent everywhere else: DefineSkin( "Default", ... ) at the
// end of the file never ran, DefaultSkin stayed the empty table derma.lua starts
// with, derma.SkinHook then returned early for EVERY type
// ("if ( !func ) then return end"), so no Derma panel painted anything at all --
// the GMod undo notice included.  The undo itself worked the whole time.
//
// s/t are normalised (0..1); GetLowResColorSample hands back floats in 0..1.
//-----------------------------------------------------------------------------
static int IMaterial_GetColor (lua_State *L) {
  IMaterial *pMaterial = luaL_checkmaterial(L, 1);
  float s = (float)luaL_checknumber(L, 2);
  float t = (float)luaL_checknumber(L, 3);

  float color[3] = { 0.0f, 0.0f, 0.0f };
  pMaterial->GetLowResColorSample(s, t, color);

  lua_pushcolor(L, Color((int)(color[0] * 255.0f), (int)(color[1] * 255.0f), (int)(color[2] * 255.0f), 255));
  return 1;
}



//-----------------------------------------------------------------------------
// HL2SB GMod compat (2026-10-03): IMaterial:SetString( var, value ). The
// reference halo module resets "$color"/"$alpha" on the pp/copy material through the
// string path before the screen-quad restore draw.
// string path before the screen-quad restore draw.  Undefined vars are a
// silent no-op here, same as IMaterialVar's own contract.
//-----------------------------------------------------------------------------
static int IMaterial_SetString (lua_State *L) {
  IMaterial *pMaterial = luaL_checkmaterial(L, 1);
  const char *pszVarName = luaL_checkstring(L, 2);
  bool bFound = false;
  IMaterialVar *pVar = pMaterial->FindVar( pszVarName, &bFound, false );
  if ( pVar != NULL && bFound )
    pVar->SetStringValue( luaL_checkstring(L, 3) );
  return 0;
}

static int IMaterial_GetString (lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  bool found = false;
  IMaterialVar *value = material->FindVar(luaL_checkstring(L, 2), &found, false);
  const char *text = found && value ? value->GetStringValue() : NULL;
  if (text && text[0] != '<') lua_pushstring(L, text);
  else lua_pushnil(L);
  return 1;
}

static int IMaterial_SetUndefined (lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  const char *name = luaL_checkstring(L, 2);
  bool found = false;
  IMaterialVar *value = material->FindVar(name, &found, false);
  if (found && value) value->SetUndefined();
  return 0;
}

static const luaL_Reg IMaterialmeta[] = {
  {"SetUndefined", IMaterial_SetUndefined},
  {"AddRef", IMaterial_AddRef},
  {"AlphaModulate", IMaterial_AlphaModulate},
  {"ColorModulate", IMaterial_ColorModulate},
  {"DecrementReferenceCount", IMaterial_DecrementReferenceCount},
  {"DeleteIfUnreferenced", IMaterial_DeleteIfUnreferenced},
  {"GetAlphaModulation", IMaterial_GetAlphaModulation},
  {"GetColorModulation", IMaterial_GetColorModulation},
  {"GetColor", IMaterial_GetColor},
  {"GetEnumerationID", IMaterial_GetEnumerationID},
  {"GetMappingHeight", IMaterial_GetMappingHeight},
  {"GetMappingWidth", IMaterial_GetMappingWidth},
  {"GetMaterialPage", IMaterial_GetMaterialPage},
  {"GetMaterialVarFlag", IMaterial_GetMaterialVarFlag},
  {"GetMorphFormat", IMaterial_GetMorphFormat},
  {"GetName", IMaterial_GetName},
  {"GetString", IMaterial_GetString},
  {"GetNumAnimationFrames", IMaterial_GetNumAnimationFrames},
  {"GetNumPasses", IMaterial_GetNumPasses},
  {"GetPropertyFlag", IMaterial_GetPropertyFlag},
  {"GetReflectivity", IMaterial_GetReflectivity},
  {"GetShaderName", IMaterial_GetShaderName},
  {"GetTextureGroupName", IMaterial_GetTextureGroupName},
  {"GetTextureMemoryBytes", IMaterial_GetTextureMemoryBytes},
  {"IncrementReferenceCount", IMaterial_IncrementReferenceCount},
  {"InMaterialPage", IMaterial_InMaterialPage},
  {"IsAlphaTested", IMaterial_IsAlphaTested},
  {"IsErrorMaterial", IMaterial_IsErrorMaterial},
  {"IsSpriteCard", IMaterial_IsSpriteCard},
  {"IsTranslucent", IMaterial_IsTranslucent},
  {"IsTwoSided", IMaterial_IsTwoSided},
  {"IsVertexLit", IMaterial_IsVertexLit},
  {"NeedsFullFrameBufferTexture", IMaterial_NeedsFullFrameBufferTexture},
  {"NeedsLightmapBlendAlpha", IMaterial_NeedsLightmapBlendAlpha},
  {"NeedsPowerOfTwoFrameBufferTexture", IMaterial_NeedsPowerOfTwoFrameBufferTexture},
  {"NeedsSoftwareLighting", IMaterial_NeedsSoftwareLighting},
  {"NeedsSoftwareSkinning", IMaterial_NeedsSoftwareSkinning},
  {"NeedsTangentSpace", IMaterial_NeedsTangentSpace},
  {"Recompute", IMaterial_Recompute},
  {"RecomputeStateSnapshots", IMaterial_RecomputeStateSnapshots},
  {"Refresh", IMaterial_Refresh},
  {"RefreshPreservingMaterialVars", IMaterial_RefreshPreservingMaterialVars},
  {"Release", IMaterial_Release},
  {"SetMaterialVarFlag", IMaterial_SetMaterialVarFlag},
  {"SetString", IMaterial_SetString},
  {"SetShader", IMaterial_SetShader},
  {"SetUseFixedFunctionBakedLighting", IMaterial_SetUseFixedFunctionBakedLighting},
  {"ShaderParamCount", IMaterial_ShaderParamCount},
  {"UsesEnvCubemap", IMaterial_UsesEnvCubemap},
  {"WasReloadedFromWhitelist", IMaterial_WasReloadedFromWhitelist},
  {"__tostring", IMaterial___tostring},
  {NULL, NULL}
};


#ifndef CLIENT_DLL
/*
** HL2SB GMod compat: Material( path ) on the SERVER.
**
** GMod defines Material() on both realms, and GMod entity scripts call it at
** FILE SCOPE -- weapon_nyangun's lua/entities/ent_nyan_bomb.lua opens with
**
**     local nyan_cat = Material( "nyan/cat.png" )
**     local nyan_cat_rev = Material( "nyan/cat_reversed.png" )
**
** above its `if ( CLIENT ) then ... return end` guard.  On this engine the
** client's Material() is the Lua proxy in
** lua/includes/extensions/gmod_surface.lua, which starts with
** `if ( not _CLIENT ) then return end` -- so the SERVER had no Material at all,
** the entity script threw on line 8, scripted_ents/entity.register never ran, and
** ents.Create( "ent_nyan_bomb" ) silently returned NULL.
**
** Shared addon scripts also read and modify shader parameters while building
** attachment tables. Keep those overrides on the Lua proxy, without loading
** textures or mutating materials in the rendering system from the server.
*/
// Keep the server proxy separate from actual renderer pointers. The stock
// type() and TypeID() inspect userdata MetaName/MetaID during save/restore.
static const char *const serverMaterialMeta = "ServerMaterial";

static void PushServerMaterialData(lua_State *L) {
  luaL_checkudata(L, 1, serverMaterialMeta);
  lua_getfenv(L, 1);
}

static int luasrc_Material_server_GetName (lua_State *L) {
  PushServerMaterialData(L);
  lua_getfield(L, -1, "__path");
  return 1;
}

static bool HL2SB_MaterialString(const char *path, const char *key, char *result, int size, int depth) {
  if (depth > 8 || !*path) return false;
  const char *extension = Q_GetFileExtension(Q_UnqualifiedFileName(path));
  if (extension && Q_stricmp(extension, "vmt")) return false;
  char filename[MAX_PATH];
  Q_snprintf(filename, sizeof(filename), "materials/%s", !Q_strnicmp(path, "materials/", 10) ? path + 10 : path);
  Q_DefaultExtension(filename, ".vmt", sizeof(filename));
  KeyValues *values = new KeyValues("Material");
  bool found = false;
  if (values->LoadFromFile(filesystem, filename, "GAME")) {
    KeyValues *value = values->FindKey(key, false);
    if (value) {
      Q_strncpy(result, value->GetString(), size);
      found = true;
    } else if (!Q_stricmp(values->GetName(), "patch")) {
      const char *include = values->GetString("include", "");
      if (include[0]) found = HL2SB_MaterialString(include, key, result, size, depth + 1);
      const char *sections[] = {"insert", "replace"};
      for (int i = 0; i < ARRAYSIZE(sections); ++i) {
        KeyValues *section = values->FindKey(sections[i], false);
        value = section ? section->FindKey(key, false) : NULL;
        if (value && (i == 1 || !found)) {
          Q_strncpy(result, value->GetString(), size);
          found = true;
        }
      }
    }
  }
  values->deleteThis();
  return found;
}

static int luasrc_Material_server_GetString (lua_State *L) {
  const char *key = luaL_checkstring(L, 2);
  PushServerMaterialData(L);
  lua_getfield(L, -1, "__params");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, key);
    if (lua_isstring(L, -1)) {
      lua_tostring(L, -1);
      return 1;
    }
    lua_pop(L, 1);
  }
  lua_pop(L, 1);

  PushServerMaterialData(L);
  lua_getfield(L, -1, "__path");
  const char *path = lua_tostring(L, -1);
  char result[4096];
  if (path && HL2SB_MaterialString(path, key, result, sizeof(result), 0)) lua_pushstring(L, result);
  else lua_pushnil(L);
  return 1;
}

static int HL2SB_ServerMaterialInt (lua_Number value) {
  return value > static_cast<lua_Number>(INT_MIN) - 1.0 &&
    value < static_cast<lua_Number>(INT_MAX) + 1.0 ? static_cast<int>(value) : INT_MIN;
}

static int luasrc_Material_server_GetInt (lua_State *L) {
  const char *key = luaL_checkstring(L, 2);
  luasrc_Material_server_GetString(L);
  int isNumber = 0;
  const lua_Number value = lua_tonumberx(L, -1, &isNumber);
  if (isNumber) {
    lua_pushinteger(L, HL2SB_ServerMaterialInt(value));
    return 1;
  }

  // The material system gives generated PNG materials a flags field even
  // without a VMT. Shared EFT reticle setup reads it before setting additive.
  if (!Q_stricmp(key, "$flags")) {
    lua_pushinteger(L, 0);
    return 1;
  }
  return 0;
}

static void HL2SB_PushServerMaterialParams (lua_State *L) {
  PushServerMaterialData(L);
  lua_getfield(L, -1, "__params");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, "__params");
  }
}

static int luasrc_Material_server_SetInt (lua_State *L) {
  const char *key = luaL_checkstring(L, 2);
  const int value = HL2SB_ServerMaterialInt(luaL_checknumber(L, 3));
  HL2SB_PushServerMaterialParams(L);
  lua_pushinteger(L, value);
  lua_setfield(L, -2, key);
  return 0;
}

static int luasrc_Material_server_SetVector (lua_State *L) {
  const char *key = luaL_checkstring(L, 2);
  const Vector &value = luaL_checkvector(L, 3);
  char text[128];
  Q_snprintf(text, sizeof(text), "[%g %g %g]", value.x, value.y, value.z);
  HL2SB_PushServerMaterialParams(L);
  lua_pushstring(L, text);
  lua_setfield(L, -2, key);
  return 0;
}

static int luasrc_Material_server_IsError (lua_State *L) {
  lua_pushboolean(L, false);
  return 1;
}

static bool HL2SB_ServerMaterialShader(const char *path, char *shader, int size, int depth)
{
  if (!path || depth > 8) return false;
  char filename[MAX_PATH];
  Q_snprintf(filename, sizeof(filename), "materials/%s", !Q_strnicmp(path, "materials/", 10) ? path + 10 : path);
  Q_DefaultExtension(filename, ".vmt", sizeof(filename));
  KeyValues *values = new KeyValues("Material");
  bool found = values->LoadFromFile(filesystem, filename, "GAME");
  if (found) {
    if (!Q_stricmp(values->GetName(), "patch"))
      found = HL2SB_ServerMaterialShader(values->GetString("include", ""), shader, size, depth + 1);
    else Q_strncpy(shader, values->GetName(), size);
  }
  values->deleteThis();
  return found;
}

static int luasrc_Material_server_GetShader(lua_State *L)
{
  PushServerMaterialData(L);
  lua_getfield(L, -1, "__path");
  char shader[128] = "";
  HL2SB_ServerMaterialShader(lua_tostring(L, -1), shader, sizeof(shader), 0);
  lua_pushstring(L, shader);
  return 1;
}

static int luasrc_Material_server_Zero (lua_State *L) {
  lua_pushnumber(L, 0);
  return 1;
}

static int luasrc_Material_server_White (lua_State *L) {
  lua_pushcolor(L, lua_Color(255, 255, 255, 255));
  return 1;
}

static int luasrc_Material_server_GetTexture (lua_State *L) {
  lua_newtable(L);
  lua_pushcfunction(L, luasrc_Material_server_GetName);
  lua_setfield(L, -2, "GetName");
  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "Width");
  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "Height");
  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "GetTextureID");
  return 1;
}

static int luasrc_Material_server (lua_State *L) {
  const char *pszPath = luaL_checkstring(L, 1);

  lua_IMaterial **proxy = static_cast<lua_IMaterial **>(lua_newuserdata(L, sizeof(lua_IMaterial *)));
  *proxy = NULL;
  luaL_getmetatable(L, serverMaterialMeta);
  lua_setmetatable(L, -2);
  lua_newtable(L);
  lua_pushstring(L, pszPath);
  lua_setfield(L, -2, "__path");
  lua_setfenv(L, -2);
  return 1;
}

static void RegisterServerMaterial(lua_State *L) {
  luaL_newmetatable(L, serverMaterialMeta);
  lua_pushliteral(L, "IMaterial");
  lua_setfield(L, -2, "MetaName");
  lua_pushinteger(L, 21);
  lua_setfield(L, -2, "MetaID");
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");

  lua_pushcfunction(L, luasrc_Material_server_GetName);
  lua_setfield(L, -2, "GetName");

  lua_pushcfunction(L, luasrc_Material_server_GetString);
  lua_setfield(L, -2, "GetString");
  lua_pushcfunction(L, luasrc_Material_server_GetInt);
  lua_setfield(L, -2, "GetInt");
  lua_pushcfunction(L, luasrc_Material_server_SetInt);
  lua_setfield(L, -2, "SetInt");
  lua_pushcfunction(L, luasrc_Material_server_SetVector);
  lua_setfield(L, -2, "SetVector");

  lua_pushcfunction(L, luasrc_Material_server_GetShader);
  lua_setfield(L, -2, "GetShader");

  lua_pushcfunction(L, luasrc_Material_server_IsError);
  lua_setfield(L, -2, "IsError");

  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "Width");

  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "Height");

  lua_pushcfunction(L, luasrc_Material_server_Zero);
  lua_setfield(L, -2, "GetTextureID");

  lua_pushcfunction(L, luasrc_Material_server_White);
  lua_setfield(L, -2, "GetColor");

  lua_pushcfunction(L, luasrc_Material_server_GetTexture);
  lua_setfield(L, -2, "GetTexture");

  lua_pop(L, 1);
}
#endif // !CLIENT_DLL


/*
** Open IMaterial object
*/
LUALIB_API int luaopen_IMaterial (lua_State *L) {
  luaL_newmetatable(L, LUA_MATERIALLIBNAME);
  luaL_register(L, NULL, IMaterialmeta);
  lua_pushvalue(L, -1);  /* push metatable */
  lua_setfield(L, -2, "__index");  /* metatable.__index = metatable */
  lua_pushstring(L, "material");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "material" */

#ifndef CLIENT_DLL
  /* HL2SB: the server half of GMod's Material() -- see the comment above. */
  RegisterServerMaterial(L);
  lua_pushcfunction(L, luasrc_Material_server);
  lua_setglobal(L, "Material");
#endif

  return 1;
}

