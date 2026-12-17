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
#include "materialsystem/imaterialvar.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/itexture.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "limaterial.h"
#include "lColor.h"
#include "mathlib/lvector.h"
#include "mathlib/lvmatrix.h"
#include "filesystem.h"
#include "tier1/KeyValues.h"
#include "tier2/tier2.h"
#include "texture_group_names.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


/*
** access functions (stack -> C)
*/


LUA_API lua_IMaterial *lua_tomaterial (lua_State *L, int idx) {
  lua_IMaterial **ppMaterial = static_cast<lua_IMaterial **>(luaL_testudata(L, idx, LUA_MATERIALLIBNAME));
  return ppMaterial && lua_objlen(L, idx) == sizeof(*ppMaterial) ? *ppMaterial : NULL;
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushmaterial (lua_State *L, lua_IMaterial *pMaterial) {
  if (pMaterial == NULL)
    lua_pushnil(L);
  else {
    lua_IMaterial **ppMaterial = (lua_IMaterial **)lua_newuserdata(L, sizeof(pMaterial));
    *ppMaterial = NULL;
    luaL_getmetatable(L, LUA_MATERIALLIBNAME);
    lua_setmetatable(L, -2);
    pMaterial->IncrementReferenceCount();
    *ppMaterial = pMaterial;
  }
}


LUALIB_API lua_IMaterial *luaL_checkmaterial (lua_State *L, int narg) {
  lua_IMaterial *material = lua_tomaterial(L, narg);
  if (!material) luaL_argerror(L, narg, "valid IMaterial expected");
  return material;
}


static int IMaterial_AlphaModulate (lua_State *L) {
  luaL_checkmaterial(L, 1)->AlphaModulate(luaL_checknumber(L, 2));
  return 0;
}

static int IMaterial_ColorModulate (lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  const float red = luaL_checknumber(L, 2);
  const float green = luaL_checknumber(L, 3);
  const float blue = luaL_checknumber(L, 4);
  material->ColorModulate(red, green, blue);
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
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->GetMaterialVarFlag((MaterialVarFlags_t)luaL_checkint(L, 2)));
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
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->GetPropertyFlag((MaterialPropertyTypes_t)luaL_checkint(L, 2)));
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
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsFullFrameBufferTexture(luaL_optboolean(L, 2, true)));
  return 1;
}

static int IMaterial_NeedsLightmapBlendAlpha (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsLightmapBlendAlpha());
  return 1;
}

static int IMaterial_NeedsPowerOfTwoFrameBufferTexture (lua_State *L) {
  lua_pushboolean(L, luaL_checkmaterial(L, 1)->NeedsPowerOfTwoFrameBufferTexture(luaL_optboolean(L, 2, true)));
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

static int IMaterial_SetMaterialVarFlag (lua_State *L) {
  luaL_checkmaterial(L, 1)->SetMaterialVarFlag((MaterialVarFlags_t)luaL_checkint(L, 2), luaL_checkboolean(L, 3));
  return 0;
}

static int IMaterial_SetShader (lua_State *L) {
  // Kept as a callable compatibility stub by the public interface.
  (void)L;
  return 0;
}

static int IMaterial_SetUseFixedFunctionBakedLighting (lua_State *L) {
  luaL_checkmaterial(L, 1)->SetUseFixedFunctionBakedLighting(luaL_checkboolean(L, 2));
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
  IMaterial *material = lua_tomaterial(L, 1);
  lua_pushfstring(L, "Material [%s]", material ? material->GetName() : "NULL");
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


extern Color OPGM_GetTextureColor(ITexture *pTexture, int x, int y);
LUA_API void lua_pushitexture(lua_State *L, ITexture *texture);
LUALIB_API ITexture *luaL_checkitexture(lua_State *L, int narg);

static IMaterialVar *OPGM_MaterialVar(IMaterial *material, const char *name) {
  bool found = false;
  IMaterialVar *value = material->FindVar(name, &found, false);
  return found ? value : NULL;
}

static IMaterialVar *OPGM_MaterialArgVar(lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  return OPGM_MaterialVar(material, luaL_checkstring(L, 2));
}

static ITexture *OPGM_MaterialTexture(IMaterial *material, const char *name) {
  IMaterialVar *value = OPGM_MaterialVar(material, name);
  if (!value) return NULL;

  // Loading shader parameters alone does not initialize their texture handles.
  if (!value->IsTexture() && !material->IsPrecached()) {
    material->GetMappingWidth();
    value = OPGM_MaterialVar(material, name);
    if (!value) return NULL;
  }
  if (value->IsTexture()) return value->GetTextureValue();

#ifdef CLIENT_DLL
  // A queued texture write can precede the type update on the render thread.
  if (g_pMaterialSystem) {
    CMatRenderContextPtr context(g_pMaterialSystem);
    if (context->GetCallQueue())
      return value->GetTextureValue();
  }
#endif

  return NULL;
}

static int OPGM_MaterialInt(lua_Number value) {
  const lua_Number lower = static_cast<lua_Number>(INT_MIN) - 1.0;
  const lua_Number upper = static_cast<lua_Number>(INT_MAX) + 1.0;
  return value > lower && value < upper ? static_cast<int>(value) : INT_MIN;
}

static int IMaterial_GetInt(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  lua_pushinteger(L, value->GetIntValue());
  return 1;
}

static int IMaterial_SetInt(lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  IMaterialVar *param = OPGM_MaterialVar(material, luaL_checkstring(L, 2));
  if (!param) return 0;
  const int value = OPGM_MaterialInt(luaL_checknumber(L, 3));
  if (param->GetIntValue() != value) {
    param->SetIntValue(value);
    material->RecomputeStateSnapshots();
  }
  return 0;
}

static int IMaterial_GetFloat(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  lua_pushnumber(L, value->GetFloatValue());
  return 1;
}

static int IMaterial_SetFloat(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (value)
    value->SetFloatValue(luaL_checknumber(L, 3));
  return 0;
}

static int IMaterial_GetVector(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  Vector vector(0, 0, 0);
  value->GetVecValue(vector.Base(), 3);
  lua_pushvector(L, vector);
  return 1;
}

static int IMaterial_SetVector(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (value) {
    const Vector &vector = luaL_checkvector(L, 3);
    value->SetVecValue(vector.Base(), 3);
  }
  return 0;
}

static int IMaterial_GetTexture(lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  ITexture *texture = OPGM_MaterialTexture(material, luaL_checkstring(L, 2));
  if (IsErrorTexture(texture)) return 0;
  lua_pushitexture(L, texture);
  return 1;
}

static int IMaterial_SetTexture(lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  const char *name = luaL_checkstring(L, 2);
  IMaterialVar *param = OPGM_MaterialVar(material, name);
  if (!param) return 0;

  ITexture *texture;
  if (lua_type(L, 3) == LUA_TSTRING) {
    if (!g_pMaterialSystem) return 0;
    texture = g_pMaterialSystem->FindTexture(lua_tostring(L, 3), "");
  } else {
    texture = luaL_checkitexture(L, 3);
  }

  ITexture *current = OPGM_MaterialTexture(material, name);
  if (texture && texture != current) {
    // Material precaching can reinitialize its shader variables.
    param = OPGM_MaterialVar(material, name);
    if (param) {
      param->SetTextureValue(texture);
      material->RecomputeStateSnapshots();
    }
  }
  return 0;
}

static int IMaterial_Width(lua_State *L) {
  ITexture *texture = OPGM_MaterialTexture(luaL_checkmaterial(L, 1), "$basetexture");
  if (!texture) return 0;
  lua_pushinteger(L, texture->GetActualWidth());
  return 1;
}

static int IMaterial_Height(lua_State *L) {
  ITexture *texture = OPGM_MaterialTexture(luaL_checkmaterial(L, 1), "$basetexture");
  if (!texture) return 0;
  lua_pushinteger(L, texture->GetActualHeight());
  return 1;
}

static int OPGM_IMaterialColor(lua_State *L, bool separateComponents) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  ITexture *texture = OPGM_MaterialTexture(material, "$basetexture");
  if (!texture) return 0;

  const int x = OPGM_MaterialInt(luaL_checknumber(L, 2));
  const int y = OPGM_MaterialInt(luaL_checknumber(L, 3));
  const Color color = OPGM_GetTextureColor(texture, x, y);
  if (!separateComponents) {
    lua_pushcolor(L, color);
    return 1;
  }

  lua_pushinteger(L, color.r());
  lua_pushinteger(L, color.g());
  lua_pushinteger(L, color.b());
  lua_pushinteger(L, color.a());
  return 4;
}

static int IMaterial_GetColor(lua_State *L) {
  return OPGM_IMaterialColor(L, false);
}

static int IMaterial_GetColor4Part(lua_State *L) {
  return OPGM_IMaterialColor(L, true);
}

static int IMaterial_GetVectorLinear(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  Vector vector(0, 0, 0);
  value->GetLinearVecValue(vector.Base(), 3);
  lua_pushvector(L, vector);
  return 1;
}

static int IMaterial_GetVector4D(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  float vector[4] = {};
  value->GetVecValue(vector, 4);
  for (float component : vector)
    lua_pushnumber(L, component);
  return 4;
}

static int IMaterial_SetVector4D(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (value) {
    float vector[4];
    for (int i = 0; i < 4; ++i)
      vector[i] = luaL_checknumber(L, 3 + i);
    value->SetVecValue(vector, 4);
  }
  return 0;
}

static int IMaterial_GetMatrix(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (!value) return 0;
  lua_pushvmatrix(L, value->GetMatrixValue());
  return 1;
}

static int IMaterial_SetMatrix(lua_State *L) {
  IMaterialVar *value = OPGM_MaterialArgVar(L);
  if (value)
    value->SetMatrixValue(luaL_checkvmatrix(L, 3));
  return 0;
}

static int IMaterial_GetKeyValues(lua_State *L) {
  IMaterial *material = luaL_checkmaterial(L, 1);
  IMaterialVar **params = material->GetShaderParams();
  lua_newtable(L);
  if (!params) return 1;

  const int count = material->ShaderParamCount();
  for (int i = 0; i < count; ++i) {
    IMaterialVar *value = params[i];
    if (!value || !value->GetName()[0]) continue;
    switch (value->GetType()) {
      case MATERIAL_VAR_TYPE_FLOAT: lua_pushnumber(L, value->GetFloatValue()); break;
      case MATERIAL_VAR_TYPE_INT: lua_pushinteger(L, value->GetIntValue()); break;
      case MATERIAL_VAR_TYPE_STRING: lua_pushstring(L, value->GetStringValue()); break;
      case MATERIAL_VAR_TYPE_VECTOR: {
        Vector vector(0, 0, 0);
        value->GetVecValue(vector.Base(), 3);
        lua_pushvector(L, vector);
        break;
      }
      case MATERIAL_VAR_TYPE_TEXTURE: lua_pushitexture(L, value->GetTextureValue()); break;
      case MATERIAL_VAR_TYPE_MATRIX: lua_pushvmatrix(L, value->GetMatrixValue()); break;
      case MATERIAL_VAR_TYPE_UNDEFINED: continue;
      default: lua_pushstring(L, value->GetStringValue()); break;
    }
    lua_setfield(L, -2, value->GetName());
  }
  return 1;
}

static int IMaterial___gc(lua_State *L) {
  lua_IMaterial **slot = static_cast<lua_IMaterial **>(luaL_testudata(L, 1, LUA_MATERIALLIBNAME));
  if (slot && lua_objlen(L, 1) == sizeof(*slot) && *slot) {
    (*slot)->DecrementReferenceCount();
    *slot = NULL;
  }
  return 0;
}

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
  else return 0;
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
  {"__gc", IMaterial___gc},
  {"GetColor4Part", IMaterial_GetColor4Part},
  {"GetInt", IMaterial_GetInt},
  {"SetInt", IMaterial_SetInt},
  {"GetFloat", IMaterial_GetFloat},
  {"SetFloat", IMaterial_SetFloat},
  {"GetVector", IMaterial_GetVector},
  {"SetVector", IMaterial_SetVector},
  {"GetTexture", IMaterial_GetTexture},
  {"SetTexture", IMaterial_SetTexture},
  {"GetShader", IMaterial_GetShaderName},
  {"IsError", IMaterial_IsErrorMaterial},
  {"Width", IMaterial_Width},
  {"Height", IMaterial_Height},
  {"GetVectorLinear", IMaterial_GetVectorLinear},
  {"GetVector4D", IMaterial_GetVector4D},
  {"SetVector4D", IMaterial_SetVector4D},
  {"SetUndefined", IMaterial_SetUndefined},
  {"AlphaModulate", IMaterial_AlphaModulate},
  {"ColorModulate", IMaterial_ColorModulate},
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
// Image names and materials that cannot be loaded by the server's native backend
// keep the existing metadata proxy used by shared addon setup. Keep that proxy
// separate from live renderer pointers. GLua's TypeID still identifies it as IMaterial.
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

static int luasrc_Material_server_GetInt (lua_State *L) {
  const char *key = luaL_checkstring(L, 2);
  luasrc_Material_server_GetString(L);
  int isNumber = 0;
  const lua_Number value = lua_tonumberx(L, -1, &isNumber);
  if (isNumber) {
    lua_pushinteger(L, OPGM_MaterialInt(value));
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
  const int value = OPGM_MaterialInt(luaL_checknumber(L, 3));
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
  if (!pszPath[0]) return 0;

  const char *extension = Q_GetFileExtension(Q_UnqualifiedFileName(pszPath));
  if (g_pMaterialSystem && (!extension || !Q_stricmp(extension, "vmt"))) {
    const char *name = !Q_strnicmp(pszPath, "materials/", 10) ? pszPath + 10 : pszPath;
    IMaterial *material = g_pMaterialSystem->FindMaterial(name, TEXTURE_GROUP_OTHER, false);
    if (material && !material->IsErrorMaterial()) {
      lua_pushmaterial(L, material);
      return 1;
    }
  }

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
#ifdef CLIENT_DLL
  if (L != LGameUI)
#endif
  {
    static const luaL_Reg gameMethods[] = {
      {"GetMatrix", IMaterial_GetMatrix},
      {"SetMatrix", IMaterial_SetMatrix},
      {"GetKeyValues", IMaterial_GetKeyValues},
      {NULL, NULL}
    };
    luaL_register(L, NULL, gameMethods);
  }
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

