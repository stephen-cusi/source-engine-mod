//====== Copyright © 1996-2005, Valve Corporation, All rights reserved. =======
//
// Purpose: VGUI Lua library and native panel factories.
//
//=============================================================================
#define lvgui_controls_cpp

#include "cbase.h"
#include "lua.hpp"
#include "lControls.h"
#include "lPanel.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lua/steam_browser_profile.h"
#include "vgui_avatarimage.h"
#include "vgui_int.h"
#include "vgui/IInput.h"
#include "vgui/IPanel.h"
#include "vgui/IVGui.h"
#include "vgui/IScheme.h"
#include "vgui/ISurface.h"
#include "scripted_controls/lPanel.h"
#include "vgui_controls/Panel.h"
#include "vgui_controls/RichText.h"
#include "vgui_controls/URLLabel.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"


static const char *s_pOPGMVguiPanelRegistry = "opgm_vgui_created_panels";
static const char *const s_OPGMVguiFactories[] = {
  "Panel", "EditablePanel", "Button", "CheckButton", "Label", "TextEntry",
  "Frame", "PropertyDialog", "PropertyPage", "ModelPanel", "ModelImage",
  "AvatarImage", "RichText", "URLLabel", "TGAImage", "AchievementIcon",
  "HTML", "Chromium", "Awesomium"
};

static Panel *OPGM_VguiWorldPanel(lua_State *L)
{
  return L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
}

static void OPGM_PushCreatedPanels(lua_State *L)
{
  lua_getfield(L, LUA_REGISTRYINDEX, s_pOPGMVguiPanelRegistry);
}

static void OPGM_CollectCreatedPanels(lua_State *L, int result)
{
  OPGM_PushCreatedPanels(L);
  const int panels = lua_gettop(L);
  const VPANEL root = result ? surface()->GetEmbeddedPanel() : NULL;
  int count = 0;

  lua_pushnil(L);
  while (lua_next(L, panels))
  {
    lua_pop(L, 1);
    const HPanel handle = static_cast<uint32>(lua_tointeger(L, -1));
    const VPANEL vpanel = ivgui()->HandleToPanel(handle);
    Panel *panel = vpanel ? ipanel()->GetPanel(vpanel, GetControlsModuleName()) : NULL;
    if (!panel)
    {
      lua_pushvalue(L, -1);
      lua_pushnil(L);
      lua_rawset(L, panels);
    }
    else if (root && !panel->IsMarkedForDeletion() && ipanel()->HasParent(vpanel, root))
    {
      lua_pushpanel(L, panel);
      lua_rawseti(L, result, ++count);
    }
  }
  lua_pop(L, 1);
}

static int lua_vgui_Create(lua_State *L)
{
  const char *className = luaL_checkstring(L, 1);
  Panel *parent = luaL_optpanel(L, 2, NULL);
  const char *name = luaL_optstring(L, 3, className);
  const char *factoryName = !Q_stricmp(className, "Divider") ? "Panel" : NULL;
  for (const char *candidate : s_OPGMVguiFactories)
  {
    if (!Q_stricmp(className, candidate))
    {
      factoryName = candidate;
      break;
    }
  }
  if (!factoryName)
    return 0;

  lua_getfield(L, lua_upvalueindex(1), factoryName);
  if (!lua_iscfunction(L, -1))
    return 0;

  const int function = lua_gettop(L);
  lua_pushpanel(L, parent ? parent : OPGM_VguiWorldPanel(L));
  lua_pushstring(L, name);
  if (!Q_strcmp(factoryName, "Frame"))
    lua_pushboolean(L, true);
  else if (!Q_strcmp(factoryName, "Button") || !Q_strcmp(factoryName, "Label") || !Q_strcmp(factoryName, "CheckButton"))
    lua_pushliteral(L, "");

  lua_call(L, lua_gettop(L) - function, 1);
  Panel *panel = lua_topanel(L, -1);
  if (!panel)
    return 0;

  panel->SetAutoDelete(true);
  OPGM_PushCreatedPanels(L);
  lua_pushboolean(L, true);
  const HPanel handle = ivgui()->PanelToHandle(panel->GetVPanel());
  lua_rawseti(L, -2, static_cast<int>(handle));
  lua_pop(L, 1);

  // Discard retired handles periodically even if scripts never ask for the list.
  static unsigned int creations = 0;
  if (++creations % 128 == 0)
    OPGM_CollectCreatedPanels(L, 0);

  lua_pushboolean(L, true);
  lua_setfield(L, -2, "HL2SBTooltipWired");
  return 1;
}

static int lua_vgui_GetAll(lua_State *L)
{
  lua_newtable(L);
  OPGM_CollectCreatedPanels(L, lua_gettop(L));
  return 1;
}

static int lua_vgui_FocusedHasParent(lua_State *L)
{
  Panel *panel = luaL_checkpanel(L, 1);
  const VPANEL focused = vgui::input()->GetFocus();
  lua_pushboolean(L, focused && ipanel()->HasParent(focused, panel->GetVPanel()));
  return 1;
}

static int lua_vgui_CursorVisible(lua_State *L)
{
  lua_pushboolean(L, surface()->IsCursorVisible());
  return 1;
}

static int lua_vgui_GetKeyboardFocus(lua_State *L)
{
  const VPANEL focused = vgui::input()->GetFocus();
  Panel *panel = focused ? ipanel()->GetPanel(focused, GetControlsModuleName()) : NULL;
  if (!panel)
    return 0;
  lua_pushpanel(L, panel);
  return 1;
}

static int lua_vgui_GetWorldPanel(lua_State *L)
{
  lua_pushpanel(L, OPGM_VguiWorldPanel(L));
  return 1;
}

static int lua_vgui_IsHoveringWorld(lua_State *L)
{
  Panel *world = surface()->IsCursorVisible() ? OPGM_VguiWorldPanel(L) : NULL;
  lua_pushboolean(L, world && vgui::input()->GetMouseOver() == world->GetVPanel());
  return 1;
}

static int lua_vgui_GetHoveredPanel(lua_State *L)
{
  const VPANEL hovered = vgui::input()->GetMouseOver();
  Panel *panel = hovered ? ipanel()->GetPanel(hovered, GetControlsModuleName()) : NULL;
  if (!panel)
    return 0;
  lua_pushpanel(L, panel);
  return 1;
}
static int lua_vgui_CreateRichText (lua_State *L) {
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  Panel *parent = luaL_optpanel(L, 1, root);
  const char *name = luaL_optstring(L, 2, "RichText");
  lua_pushpanel(L, new vgui::RichText(parent, name));
  return 1;
}

static int lua_vgui_CreateURLLabel(lua_State *L)
{
  Panel *parent = luaL_optpanel(L, 1, OPGM_VguiWorldPanel(L));
  const char *name = luaL_optstring(L, 2, "URLLabel");
  lua_pushpanel(L, new vgui::URLLabel(parent, name, "", ""));
  return 1;
}

class LLuaAvatarImage : public vgui::LPanel {
public:
  LLuaAvatarImage(vgui::Panel *parent, const char *name, lua_State *L)
    : LPanel(parent, name, L), m_Size(k_EAvatarSize32x32), m_bLocalPlayer(false) {
    SetPaintBackgroundEnabled(false);
    m_Image.SetDrawFriend(false);
    m_Image.SetDefaultImage(vgui::scheme()->GetImage("avatar_default", true));
  }

  void SetSteamID(CSteamID steamID, EAvatarSize size, bool bLocalPlayer = false) {
    m_bLocalPlayer = bLocalPlayer;
    if (steamID == m_SteamID && size == m_Size)
      return;
    m_SteamID = steamID;
    m_Size = size;
    if (steamID.IsValid() && steamID.GetAccountID() != 0)
      m_Image.SetAvatarSteamID(steamID, size);
    else
      m_Image.ClearAvatarSteamID();
  }

  void Paint() override {
    if (!m_bLocalPlayer || !HL2SB_PaintLocalSteamBrowserAvatar(GetWide(), GetTall())) {
      m_Image.SetAvatarSize(GetWide(), GetTall());
      m_Image.Paint();
    }
    LPanel::Paint();
  }

private:
  CAvatarImage m_Image;
  CSteamID m_SteamID;
  EAvatarSize m_Size;
  bool m_bLocalPlayer;
};

static EAvatarSize LuaAvatarSize(lua_State *L) {
  const lua_Number size = lua_type(L, 3) == LUA_TNUMBER ? lua_tonumber(L, 3) : 32;
  if (size >= 65)
    return k_EAvatarSize184x184;
  return size >= 33 ? k_EAvatarSize64x64 : k_EAvatarSize32x32;
}

int HL2SB_LuaAvatarSetPlayer(lua_State *L) {
  LLuaAvatarImage *avatar = dynamic_cast<LLuaAvatarImage *>(luaL_checkpanel(L, 1));
  if (!avatar)
    return 0;

  CSteamID steamID;
  bool bLocalPlayer = false;
  CBaseHandle *handle = static_cast<CBaseHandle *>(luaL_testudata(L, 2, LUA_BASEPLAYERLIBNAME));
  if (!handle)
    handle = static_cast<CBaseHandle *>(luaL_testudata(L, 2, "CHL2MP_Player"));
  if (handle) {
    if (C_BasePlayer *player = dynamic_cast<C_BasePlayer *>(handle->Get())) {
      player->GetSteamID(&steamID);
      bLocalPlayer = player == C_BasePlayer::GetLocalPlayer();
    }
  }
  avatar->SetSteamID(steamID, LuaAvatarSize(L), bLocalPlayer);
  return 0;
}

int HL2SB_LuaAvatarSetSteamID(lua_State *L) {
  LLuaAvatarImage *avatar = dynamic_cast<LLuaAvatarImage *>(luaL_checkpanel(L, 1));
  if (avatar)
    avatar->SetSteamID(CSteamID(Q_atoui64(luaL_checkstring(L, 2))), LuaAvatarSize(L));
  return 0;
}

static int lua_vgui_CreateAvatarImage(lua_State *L) {
  vgui::Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  vgui::Panel *parent = luaL_optpanel(L, 1, root);
  lua_pushpanel(L, new LLuaAvatarImage(parent, luaL_optstring(L, 2, "AvatarImage"), L));
  return 1;
}

static const luaL_Reg vgui_funcs[] = {
  {"AvatarImage", lua_vgui_CreateAvatarImage},
  {"RichText", lua_vgui_CreateRichText},
  {"URLLabel", lua_vgui_CreateURLLabel},
  {"GetAll", lua_vgui_GetAll},
  {"FocusedHasParent", lua_vgui_FocusedHasParent},
  {"GetKeyboardFocus", lua_vgui_GetKeyboardFocus},
  {"GetWorldPanel", lua_vgui_GetWorldPanel},
  {"IsHoveringWorld", lua_vgui_IsHoveringWorld},
  {"GetHoveredPanel", lua_vgui_GetHoveredPanel},
  {"CursorVisible", lua_vgui_CursorVisible},
  {NULL, NULL}
};

extern int HL2SB_LuaCreateHTML(lua_State *L);
extern int HL2SB_LuaCreateChromium(lua_State *L);
extern int HL2SB_LuaCreateEditablePanel(lua_State *L);
extern int OPGM_LuaCreateTGAImage(lua_State *L);
extern int OPGM_LuaCreateAchievementIcon(lua_State *L);

/*
** Open vgui library
*/
LUALIB_API int luaopen_vgui (lua_State *L) {
  lua_newtable(L);
  lua_setfield(L, LUA_REGISTRYINDEX, s_pOPGMVguiPanelRegistry);

  luaopen_vgui_Button(L);
  luaopen_vgui_EditablePanel(L);
  luaopen_vgui_Panel(L);
  luaopen_vgui_CheckButton(L);
  luaopen_vgui_Frame(L);
  luaopen_vgui_PropertyDialog(L);
  luaopen_vgui_PropertyPage(L);
  luaopen_vgui_ModelPanel(L);

  luaL_register(L, "vgui", vgui_funcs);
  lua_pop(L, 1);

  // EditablePanel retains scripted callbacks and owns its keyboard subfocus.
  lua_getglobal(L, "vgui");
  if (lua_istable(L, -1)) {
    lua_pushcfunction(L, HL2SB_LuaCreateHTML);
    lua_setfield(L, -2, "HTML");
    lua_pushcfunction(L, HL2SB_LuaCreateChromium);
    lua_setfield(L, -2, "Chromium");
    lua_pushcfunction(L, HL2SB_LuaCreateChromium);
    lua_setfield(L, -2, "Awesomium");
    lua_pushcfunction(L, HL2SB_LuaCreateEditablePanel);
    lua_setfield(L, -2, "EditablePanel");
    lua_pushcfunction(L, OPGM_LuaCreateTGAImage);
    lua_setfield(L, -2, "TGAImage");
    lua_pushcfunction(L, OPGM_LuaCreateAchievementIcon);
    lua_setfield(L, -2, "AchievementIcon");

    lua_newtable(L);
    for (const char *name : s_OPGMVguiFactories)
    {
      lua_getfield(L, -2, name);
      lua_setfield(L, -2, name);
    }
    lua_pushcclosure(L, lua_vgui_Create, 1);
    lua_setfield(L, -2, "Create");
  }
  lua_pop(L, 1);

  return 0;
}

