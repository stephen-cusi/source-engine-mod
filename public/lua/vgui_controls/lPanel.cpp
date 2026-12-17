//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

#define lpanel_cpp

#include "cbase.h"
#include "icvar.h"
#include "iachievementmgr.h"
#include "steam/steam_api.h"
#include "bitmap/imageformat.h"
#include <vgui_controls/Panel.h>
#include "c_vguiscreen.h"
#include "clientmode_shared.h"
#include "ienginevgui.h"
#include <vgui/IVGui.h>
#include <vgui/IInput.h>
#include <vgui/ISurface.h>
#include <vgui/ISystem.h>
#include <vgui/IPanel.h>
#include <vgui/IPanelFocusExt.h>
#include <Color.h>
#include <vgui/Cursor.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/URLLabel.h>
#include <vgui_controls/TextImage.h>
#include <vgui_controls/TextEntry.h>
#include <vgui_controls/RichText.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/FocusNavGroup.h>
#include "panelmetaclassmgr.h"
#include <vgui_controls/PHandle.h>
#include "luamanager.h"
#include "hl2sb_lua_errors.h"
#include <vgui/IScheme.h>
#include "vgui_int.h"
#include "lPanel.h"
#include <scripted_controls/lPanel.h>
#include <scripted_controls/lLabel.h>
#include <scripted_controls/lTextEntry.h>
#include <scripted_controls/lButton.h>
#include <scripted_controls/lCheckButton.h>
#include <scripted_controls/lFrame.h>
#include <scripted_controls/lModelPanel.h>
#include <scripted_controls/lPropertyPage.h>
#include <scripted_controls/lPropertyDialog.h>
#include "lColor.h"
#include "vgui/LVGUI.h"
#include "vgui_controls/HTML.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "cdll_client_int.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/limaterial.h"
#include "vgui/ILocalize.h"
#include "tier3/tier3.h"
#include "filesystem.h"
#include "iviewrender.h"
#include "view_shared.h"
#include <climits>
#include <string>
#include <vector>
#include <utility>
#include "../../../game/client/lua/servo/servo_backend.h"
#include "../../../game/client/lua/servo/servo_ime_menu.h"
#include "html_backend_abi.h"
#include "hl2sb_menu_lifecycle.h"
#include "../../../game/shared/opgm_worldclick.h"

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
#define HL2SB_MAC_CEF 1
#else
#define HL2SB_MAC_CEF 0
#endif

#if defined(_WIN32)
#include <windows.h>
#undef GetClassName
#undef ShellExecute
#elif (defined(__linux__) && !defined(__ANDROID__)) || HL2SB_MAC_CEF
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__)) || HL2SB_MAC_CEF
#define HL2SB_DESKTOP_CEF 1
#else
#define HL2SB_DESKTOP_CEF 0
#endif

extern ConVar hl2sb_dev_msgs;

using namespace vgui;

extern FocusNavGroup *HL2SB_LuaPanelFocusGroup(Panel *panel);
extern void HL2SB_SetLuaLabelShadow( Label *label, int offset, Color color );

// Address notifications arrive during VGUI's panel traversal.  Keep a handle
// for each active callback so Lua cannot synchronously destroy that panel or
// one of its ancestors while the traversal still has them on its call stack.
static std::vector<PHandle> s_htmlAddressCallbacks;

/*
** access functions (stack -> C)
*/


LUA_API lua_Panel *lua_topanel (lua_State *L, int idx) {
  if (lua_type(L, idx) != LUA_TUSERDATA || lua_objlen(L, idx) != sizeof(PHandle))
    return NULL;

  static const char *const metatables[] = {
    "Panel", "Label", "TextEntry", "Button", "CheckButton", "Frame",
    "ModelPanel", "PropertyPage", "PropertyDialog"
  };
  if (!lua_getmetatable(L, idx))
    return NULL;

  for (const char *name : metatables) {
    luaL_getmetatable(L, name);
    const bool matches = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 1);
    if (matches) {
      lua_pop(L, 1);
      return static_cast<PHandle *>(lua_touserdata(L, idx))->Get();
    }
  }
  lua_pop(L, 1);
  return NULL;
}



/*
** push functions (C -> stack)
*/


LUA_API void lua_pushpanel (lua_State *L, Panel *pPanel) {
  if (LCheckButton *p = dynamic_cast<LCheckButton *>(pPanel)) { lua_pushcheckbutton(L, p); return; }
  if (LButton *p = dynamic_cast<LButton *>(pPanel)) { lua_pushbutton(L, p); return; }
  if (LLabel *p = dynamic_cast<LLabel *>(pPanel)) { lua_pushlabel(L, p); return; }
  if (LTextEntry *p = dynamic_cast<LTextEntry *>(pPanel)) { lua_pushtextentry(L, p); return; }
  if (LFrame *p = dynamic_cast<LFrame *>(pPanel)) { lua_pushframe(L, p); return; }
  if (LModelPanel *p = dynamic_cast<LModelPanel *>(pPanel)) { lua_pushmodelpanel(L, p); return; }
  if (LPropertyPage *p = dynamic_cast<LPropertyPage *>(pPanel)) { lua_pushpropertypage(L, p); return; }
  if (LPropertyDialog *p = dynamic_cast<LPropertyDialog *>(pPanel)) { lua_pushpropertydialog(L, p); return; }
  LPanel *plPanel = dynamic_cast<LPanel *>(pPanel);
  if (plPanel)
    ++plPanel->m_nRefCount;
  PHandle *phPanel = (PHandle *)lua_newuserdata(L, sizeof(PHandle));
  phPanel->Set(pPanel);
  luaL_getmetatable(L, "Panel");
  lua_setmetatable(L, -2);
}


LUA_API void lua_pushpanel (lua_State *L, VPANEL panel) {
  PHandle handle;
  handle.Set(ivgui()->PanelToHandle(panel));
  lua_pushpanel(L, handle.Get());
}


LUALIB_API lua_Panel *luaL_checkpanel (lua_State *L, int narg) {
  lua_Panel *d = lua_topanel(L, narg);
  if (d == NULL)  /* avoid extra test when d is not 0 */
    luaL_argerror(L, narg, "Panel expected, got INVALID_PANEL");
  return d;
}


LUALIB_API VPANEL luaL_checkvpanel (lua_State *L, int narg) {
  lua_Panel *d = lua_topanel(L, narg);
  if (d == NULL)  /* avoid extra test when d is not 0 */
    luaL_argerror(L, narg, "Panel expected, got INVALID_PANEL");
  PHandle hPanel;
  hPanel.Set(d);
  return ivgui()->HandleToPanel(hPanel.m_iPanelID);
}


LUALIB_API lua_Panel *luaL_optpanel (lua_State *L, int narg,
                                                   Panel *def) {
  return luaL_opt(L, luaL_checkpanel, narg, def);
}


static int Panel_AddKeyBinding (lua_State *L) {
  luaL_checkpanel(L, 1)->AddKeyBinding(luaL_checkstring(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int Panel_AddActionSignalTarget (lua_State *L) {
  luaL_checkpanel(L, 1)->AddActionSignalTarget(luaL_checkpanel(L, 2));
  return 0;
}

static int Panel_CanStartDragging (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->CanStartDragging(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5)));
  return 1;
}

static int Panel_ChainToAnimationMap (lua_State *L) {
  luaL_checkpanel(L, 1)->ChainToAnimationMap();
  return 0;
}

static int Panel_ChainToMap (lua_State *L) {
  luaL_checkpanel(L, 1)->ChainToMap();
  return 0;
}

static int Panel_DeletePanel (lua_State *L) {
  Panel *target = luaL_checkpanel(L, 1);
  for (size_t i = 0; i < s_htmlAddressCallbacks.size(); ++i) {
    for (Panel *active = s_htmlAddressCallbacks[i].Get(); active; active = active->GetParent()) {
      if (active == target) {
        target->MarkForDeletion();
        return 0;
      }
    }
  }
  target->DeletePanel();
  return 0;
}

static int Panel_DisableMouseInputForThisPanel (lua_State *L) {
  luaL_checkpanel(L, 1)->DisableMouseInputForThisPanel(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_DrawBox (lua_State *L) {
  luaL_checkpanel(L, 1)->DrawBox(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkcolor(L, 6), luaL_checknumber(L, 7), luaL_optboolean(L, 8, 0));
  return 0;
}

static int Panel_DrawBoxFade (lua_State *L) {
  luaL_checkpanel(L, 1)->DrawBoxFade(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkcolor(L, 6), luaL_checknumber(L, 7), luaL_checkint(L, 8), luaL_checkint(L, 9), luaL_checkboolean(L, 10), luaL_optboolean(L, 11, 0));
  return 0;
}

static int Panel_DrawHollowBox (lua_State *L) {
  luaL_checkpanel(L, 1)->DrawHollowBox(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkcolor(L, 6), luaL_checknumber(L, 7));
  return 0;
}

static int Panel_DrawTexturedBox (lua_State *L) {
  luaL_checkpanel(L, 1)->DrawTexturedBox(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkcolor(L, 6), luaL_checknumber(L, 7));
  return 0;
}

static int Panel_EditKeyBindings (lua_State *L) {
  luaL_checkpanel(L, 1)->EditKeyBindings();
  return 0;
}

static int Panel_FillRectSkippingPanel (lua_State *L) {
  luaL_checkpanel(L, 1)->FillRectSkippingPanel(luaL_checkcolor(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkpanel(L, 7));
  return 0;
}

static int Panel_FindChildByName (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->FindChildByName(luaL_checkstring(L, 2), luaL_optboolean(L, 3, 0)));
  return 1;
}

static int Panel_FindChildIndexByName (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->FindChildIndexByName(luaL_checkstring(L, 2)));
  return 1;
}

static int Panel_FindSiblingByName (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->FindSiblingByName(luaL_checkstring(L, 2)));
  return 1;
}

static int Panel_GetAlpha (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetAlpha());
  return 1;
}

static int Panel_GetBgColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetBgColor());
  return 1;
}

static int Panel_GetBounds (lua_State *L) {
  int x, y, wide, tall;
  luaL_checkpanel(L, 1)->GetBounds(x, y, wide, tall);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 4;
}

static int Panel_GetChild (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->GetChild(luaL_checkint(L, 2)));
  return 1;
}

static int Panel_GetChildCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetChildCount());
  return 1;
}

/*
** HL2SB: Panel:GetChildren() -- GMod's list-of-children accessor, which this
** fork never bound.  GMod's own lua/includes/extensions/client/panel.lua uses it
** in InvalidateChildren/Clear/MoveToAfter/MoveToBefore/GetClosestChild, and the
** ported Derma controls use it in their layout/animation code:
**
**   dcategorycollapse.lua:255  #self.Contents:GetChildren() > 0  (spawnmenu
**                              categories -- decides whether the open category
**                              sizes itself to its contents)
**   dcategorycollapse.lua:291  sums child heights while sliding open
**   diconlayout.lua / dtilelayout.lua / dmenu.lua / dtree_node.lua / ...
**
** Same push as Panel_GetChild/Panel_GetParent (a fresh wrapper per call; the
** engine has no per-panel userdata cache), which is enough for the way GMod uses
** the result: iterate, read sizes, SetZPos, Remove, InvalidateChildren.
*/
static int Panel_GetChildren (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  int nChildren = pPanel->GetChildCount();

  lua_createtable(L, nChildren, 0);
  for (int i = 0; i < nChildren; ++i) {
    Panel *pChild = pPanel->GetChild(i);
    if (pChild == NULL)
      continue;
    lua_pushpanel(L, pChild);
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

static int Panel_GetClassName (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  lua_pushstring(L, dynamic_cast<EditablePanel *>(panel) ? "EditablePanel" : panel->GetClassName());
  return 1;
}

static int Panel_GetClipRect (lua_State *L) {
  int x0, y0, x1, y1;
  luaL_checkpanel(L, 1)->GetClipRect(x0, y0, x1, y1);
  lua_pushinteger(L, x0);
  lua_pushinteger(L, y0);
  lua_pushinteger(L, x1);
  lua_pushinteger(L, y1);
  return 4;
}

static int Panel_GetCornerTextureSize (lua_State *L) {
  int w, h;
  luaL_checkpanel(L, 1)->GetCornerTextureSize(w, h);
  lua_pushinteger(L, w);
  lua_pushinteger(L, h);
  return 2;
}

static int Panel_GetDescription (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetDescription());
  return 1;
}

static int Panel_GetDragFrameColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetDragFrameColor());
  return 1;
}

static int Panel_GetDragPanel (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->GetDragPanel());
  return 1;
}

static int Panel_GetDragStartTolerance (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetDragStartTolerance());
  return 1;
}

static int Panel_GetDropFrameColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetDropFrameColor());
  return 1;
}

static int Panel_GetFgColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetFgColor());
  return 1;
}

static int Panel_GetInset (lua_State *L) {
  int left, top, right, bottom;
  luaL_checkpanel(L, 1)->GetInset(left, top, right, bottom);
  lua_pushinteger(L, left);
  lua_pushinteger(L, top);
  lua_pushinteger(L, right);
  lua_pushinteger(L, bottom);
  return 4;
}

static int Panel_GetKeyBindingsFile (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetKeyBindingsFile());
  return 1;
}

static int Panel_GetKeyBindingsFilePathID (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetKeyBindingsFilePathID());
  return 1;
}

static int Panel_GetKeyMappingCount (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetKeyMappingCount());
  return 1;
}

static int Panel_GetMinimumSize (lua_State *L) {
  int wide, tall;
  luaL_checkpanel(L, 1)->GetMinimumSize(wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int Panel_GetModuleName (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetModuleName());
  return 1;
}

static int Panel_GetName (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetName());
  return 1;
}

static int Panel_GetPaintBackgroundType (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetPaintBackgroundType());
  return 1;
}

static int Panel_GetPaintSize (lua_State *L) {
  int wide, tall;
  luaL_checkpanel(L, 1)->GetPaintSize(wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int Panel_GetPanelBaseClassName (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetPanelBaseClassName());
  return 1;
}

static int Panel_GetPanelClassName (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->GetPanelClassName());
  return 1;
}

static int Panel_GetParent (lua_State *L) {
  Panel *parent = luaL_checkpanel(L, 1)->GetParent();
  if (!parent) return 0;
  lua_pushpanel(L, parent);
  return 1;
}

static int Panel_GetPinCorner (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetPinCorner());
  return 1;
}

static int Panel_GetPinOffset (lua_State *L) {
  int dx, dy;
  luaL_checkpanel(L, 1)->GetPinOffset(dx, dy);
  lua_pushinteger(L, dx);
  lua_pushinteger(L, dy);
  return 2;
}

static int Panel_GetPos (lua_State *L) {
  int x, y;
  luaL_checkpanel(L, 1)->GetPos(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}


/*
** HL2SB: a reference table for panels that are not LPanel.
**
** Only LPanel carries m_nTableReference, so Panel_GetRefTable returned nil for every
** other control and Panel___index/__newindex had nothing to consult.  That is fatal
** for the ported LLabel and LTextEntry, which derive from vgui::Label /
** vgui::TextEntry rather than LPanel: vgui.Create does
**
**     local refTable = panel:GetRefTable()
**     if refTable then table.merge( refTable, control ) end
**
** so their control table was silently never merged -- no Init, no OnMousePressed, no
** ApplySchemeSettings.  A Derma DTextEntry therefore never called RequestFocus and
** could not be typed into.
**
** For those the table lives in the Lua registry, keyed by the panel pointer.  The
** entry is dropped when the panel is deleted by luaDroppedPanelRefTable below, which
** lPanel.cpp's own __gc path calls.
*/
static void luaPushPanelRefTable ( lua_State *L, Panel *pPanel, bool bCreate )
{
  lua_pushlightuserdata( L, pPanel );
  lua_rawget( L, LUA_REGISTRYINDEX );

  if ( lua_isnil( L, -1 ) && bCreate && pPanel != NULL )
  {
    lua_pop( L, 1 );

    lua_newtable( L );                       /* [tbl] */
    lua_pushlightuserdata( L, pPanel );
    lua_pushvalue( L, -2 );
    lua_rawset( L, LUA_REGISTRYINDEX );      /* registry[pPanel] = tbl ; [tbl] */
  }
}

static void luaDropPanelRefTable ( lua_State *L, Panel *pPanel )
{
  if ( pPanel == NULL )
    return;

  lua_pushlightuserdata( L, pPanel );
  lua_pushnil( L );
  lua_rawset( L, LUA_REGISTRYINDEX );
}

template<class T> static bool Panel_PushOwnedTable(lua_State *L, Panel *pPanel) {
  T *p = dynamic_cast<T *>(pPanel);
  if (!p) return false;
  if (p->m_lua_State != L) { lua_pushnil(L); return true; }
  if (!lua_isrefvalid(L, p->m_nTableReference)) {
    lua_newtable(L);
    p->m_nTableReference = luaL_ref(L, LUA_REGISTRYINDEX);
  }
  lua_getref(L, p->m_nTableReference);
  return true;
}

static void Panel_PushTable(lua_State *L, Panel *p) {
  // GetTable, script lookup and native callbacks must share one instance table.
  if (!Panel_PushOwnedTable<LPanel>(L, p) &&
      !Panel_PushOwnedTable<LLabel>(L, p) &&
      !Panel_PushOwnedTable<LTextEntry>(L, p) &&
      !Panel_PushOwnedTable<LButton>(L, p) &&
      !Panel_PushOwnedTable<LCheckButton>(L, p) &&
      !Panel_PushOwnedTable<LFrame>(L, p) &&
      !Panel_PushOwnedTable<LModelPanel>(L, p) &&
      !Panel_PushOwnedTable<LPropertyPage>(L, p) &&
      !Panel_PushOwnedTable<LPropertyDialog>(L, p))
    luaPushPanelRefTable(L, p, true);
}

static int Panel_GetRefTable (lua_State *L) {
  Panel_PushTable(L, luaL_checkpanel(L, 1));
  return 1;
}

void HL2SB_LuaPanelSetHovered(lua_State *state, Panel *panel, bool hovered)
{
  if (!state || (state != ::L && state != LGameUI)) return;
  lua_checkstack(state, 12);
  Panel_PushTable(state, panel);
  bool changed = false;
  if (lua_istable(state, -1)) {
    lua_getfield(state, -1, "Hovered");
    changed = (lua_toboolean(state, -1) != 0) != hovered;
    lua_pop(state, 1);
    lua_pushboolean(state, hovered);
    lua_setfield(state, -2, "Hovered");
  }
  lua_pop(state, 1);
  if (changed) {
    // GMod raises this global independently of the control's cursor methods.
    lua_getglobal(state, hovered ? "ChangeTooltip" : "EndTooltip");
    if (lua_isfunction(state, -1)) {
      lua_pushpanel(state, panel);
      luasrc_pcall(state, 1, 0, 0);
    } else lua_pop(state, 1);
  }
}

bool HL2SB_LuaPanelBeginPaint(lua_State *state, Panel *panel)
{
  IMatSystemSurface *s = dynamic_cast<IMatSystemSurface *>(surface());
  bool disabled = true;
  if (!s) return disabled;
  int left, top, right, bottom;
  s->GetClippingRect(left, top, right, bottom, disabled);
  if (state && (state == ::L || state == LGameUI)) {
    lua_checkstack(state, 8);
    Panel_PushTable(state, panel);
    if (lua_istable(state, -1)) {
      lua_getfield(state, -1, "__hl2sb_NoClipping");
      if (lua_toboolean(state, -1)) s->DisableClipping(true);
      lua_pop(state, 1);
    }
    lua_pop(state, 1);
  }
  return disabled;
}

void HL2SB_LuaPanelEndPaint(bool previous)
{
  if (IMatSystemSurface *s = dynamic_cast<IMatSystemSurface *>(surface())) s->DisableClipping(previous);
}

static int Panel_GetResizeOffset (lua_State *L) {
  int dx, dy;
  luaL_checkpanel(L, 1)->GetResizeOffset(dx, dy);
  lua_pushinteger(L, dx);
  lua_pushinteger(L, dy);
  return 2;
}

static int Panel_GetSize (lua_State *L) {
  int wide, tall;
  luaL_checkpanel(L, 1)->GetSize(wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int Panel_GetTabPosition (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetTabPosition());
  return 1;
}

static int Panel_GetTall (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetTall());
  return 1;
}

static int Panel_GetVPanel (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->GetVPanel());
  return 1;
}

static int Panel_GetVParent (lua_State *L) {
  lua_pushpanel(L, luaL_checkpanel(L, 1)->GetVParent());
  return 1;
}

static int Panel_GetWide (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetWide());
  return 1;
}

static int Panel_GetZPos (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetZPos());
  return 1;
}

static int Panel_HasFocus (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->HasFocus());
  return 1;
}

static int Panel_HasUserConfigSettings (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->HasUserConfigSettings());
  return 1;
}

static int Panel_InitPropertyConverters (lua_State *L) {
  luaL_checkpanel(L, 1)->InitPropertyConverters();
  return 0;
}

static ConVar vgui_visualizelayout( "vgui_visualizelayout", "0", FCVAR_NONE,
    "Highlight panels whose layout has been invalidated" );
extern "C" void VGUI_SetLayoutDebugCallback( void (*callback)( Panel * ) );

static void Panel_VisualizeLayout( Panel *pPanel ) {
  static bool bInCallback = false;
  if (!vgui_visualizelayout.GetBool() || bInCallback) return;

  const VPANEL menuRoot = enginevgui ? enginevgui->GetPanel(PANEL_GAMEUIDLL) : 0;
  const bool bMenu = menuRoot && (pPanel->GetVPanel() == menuRoot || pPanel->HasParent(menuRoot));
  lua_State *state = bMenu ? LGameUI : ::L;
  if (!state || !lua_checkstack(state, 32)) return;

  const int top = lua_gettop(state);
  lua_getglobal(state, "VisualizeLayout");
  if (lua_isfunction(state, -1)) {
    lua_pushpanel(state, pPanel);
    bInCallback = true;
    luasrc_pcall(state, 1, 0, 0);
    bInCallback = false;
  }
  lua_settop(state, top);
}

static int Panel_InvalidateLayout (lua_State *L) {
  luaL_checkpanel(L, 1)->InvalidateLayout(luaL_optboolean(L, 2, 0), luaL_optboolean(L, 3, 0));
  return 0;
}

static int Panel_IsAutoDeleteSet (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsAutoDeleteSet());
  return 1;
}

static int Panel_IsBeingDragged (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBeingDragged());
  return 1;
}

static int Panel_IsBlockingDragChaining (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBlockingDragChaining());
  return 1;
}

static int Panel_IsBottomAligned (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBottomAligned());
  return 1;
}

static int Panel_IsBuildGroupEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBuildGroupEnabled());
  return 1;
}

static int Panel_IsBuildModeActive (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBuildModeActive());
  return 1;
}

static int Panel_IsBuildModeDeletable (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBuildModeDeletable());
  return 1;
}

static int Panel_IsBuildModeEditable (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsBuildModeEditable());
  return 1;
}

static int Panel_IsChildOfModalSubTree (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsChildOfModalSubTree());
  return 1;
}

static int Panel_IsChildOfSurfaceModalPanel (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsChildOfSurfaceModalPanel());
  return 1;
}

static int Panel_IsCursorNone (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsCursorNone());
  return 1;
}

static int Panel_IsCursorOver (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsCursorOver());
  return 1;
}

static int Panel_IsDragEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsDragEnabled());
  return 1;
}

static int Panel_IsDropEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsDropEnabled());
  return 1;
}

static int Panel_IsEnabled (lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  lua_pushboolean(L, p ? p->IsEnabled() : true);
  return 1;
}

static int Panel_IsKeyBindingChainToParentAllowed (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsKeyBindingChainToParentAllowed());
  return 1;
}

static int Panel_IsKeyBoardInputEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsKeyBoardInputEnabled());
  return 1;
}

static int Panel_IsKeyOverridden (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsKeyOverridden((KeyCode)luaL_checkint(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int Panel_IsKeyRebound (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsKeyRebound((KeyCode)luaL_checkint(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int Panel_IsLayoutInvalid (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsLayoutInvalid());
  return 1;
}

static int Panel_IsMouseInputDisabledForThisPanel (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsMouseInputDisabledForThisPanel());
  return 1;
}

static int Panel_IsMouseInputEnabled (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsMouseInputEnabled());
  return 1;
}

static int Panel_IsOpaque (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsOpaque());
  return 1;
}

static int Panel_IsPopup (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsPopup());
  return 1;
}

static int Panel_SetPopupStayAtBack (lua_State *L) {
  vgui::Panel *panel = luaL_checkpanel(L, 1);
  static_cast<vgui::IPanelFocusExt *>(ipanel())->SetPopupFocusRaiseEnabled(panel->GetVPanel(), !lua_toboolean(L, 2));
  return 0;
}

static int Panel_IsProportional (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsProportional());
  return 1;
}

static int Panel_IsRightAligned (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsRightAligned());
  return 1;
}

static int Panel_IsStartDragWhenMouseExitsPanel (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsStartDragWhenMouseExitsPanel());
  return 1;
}

static int Panel_IsTriplePressAllowed (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsTriplePressAllowed());
  return 1;
}

static int Panel_IsValidKeyBindingsContext (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsValidKeyBindingsContext());
  return 1;
}

static int Panel_IsVisible (lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  lua_pushboolean(L, p ? p->IsVisible() : false);
  return 1;
}

extern "C" void VGUI_SetScreenshotPanelVisibleCallback( bool (*fn)(Panel *) );
static std::vector<PHandle> s_screenshotHiddenPanels;

static bool Panel_ShouldRenderInScreenshot( Panel *panel ) {
  if ( !engine->IsTakingScreenshot() ) return true;
  for ( size_t i = 0; i < s_screenshotHiddenPanels.size(); ++i )
    if ( s_screenshotHiddenPanels[i].Get() == panel ) return false;
  return true;
}

static int Panel_SetRenderInScreenshots( lua_State *L ) {
  Panel *panel = luaL_checkpanel( L, 1 );
  const bool render = lua_toboolean( L, 2 ) != 0;
  for ( size_t i = 0; i < s_screenshotHiddenPanels.size(); ) {
    Panel *stored = s_screenshotHiddenPanels[i].Get();
    if ( !stored || stored == panel ) s_screenshotHiddenPanels.erase( s_screenshotHiddenPanels.begin() + i );
    else ++i;
  }
  if ( !render ) {
    PHandle handle;
    handle.Set( panel );
    s_screenshotHiddenPanels.push_back( handle );
  }
  return 0;
}

static bool Panel_IsWorldClickerValue(lua_State *state, Panel *panel) {
  if (!state || !panel) return false;
  Panel_PushTable(state, panel);
  bool result = false;
  if (lua_istable(state, -1)) {
    lua_pushliteral(state, "m_bWorldClicker");
    lua_rawget(state, -2);
    result = lua_toboolean(state, -1) != 0;
    lua_pop(state, 1);
  }
  lua_pop(state, 1);
  return result;
}

bool HL2SB_IsScreenClickPanel(Panel *panel) {
  return panel && (panel == VGui_GetClientLuaRootPanel() ||
    panel->GetVPanel() == VGui_GetClientDLLRootPanel() ||
    Panel_IsWorldClickerValue(::L, panel));
}

static int Panel_IsWorldClicker (lua_State *L) {
  lua_pushboolean(L, Panel_IsWorldClickerValue(L, luaL_checkpanel(L, 1)));
  return 1;
}

static int Panel_SetWorldClicker (lua_State *L) {
  Panel_PushTable(L, luaL_checkpanel(L, 1));
  if (lua_istable(L, -1)) {
    lua_pushboolean(L, lua_toboolean(L, 2));
    lua_setfield(L, -2, "m_bWorldClicker");
  }
  lua_pop(L, 1);
  return 0;
}

// Use the player view for screen input, independently of offscreen rendering.
bool HL2SB_GetScreenClickDirection(Vector &direction, int x, int y, const CViewSetup *setup) {
  const CViewSetup *camera = setup ? setup : (view ? view->GetPlayerViewSetup() : NULL);
  if (!camera || camera->width <= 0 || camera->height <= 0 || camera->fov <= 0.0f) return false;
  Vector forward, right, up;
  AngleVectors(camera->angles, &forward, &right, &up);
  const float halfWidth = camera->width * 0.5f;
  const float halfHeight = camera->height * 0.5f;
  direction = forward * (halfWidth / tanf(DEG2RAD(camera->fov) * 0.5f)) +
    right * (x - camera->x - halfWidth) + up * (camera->y + halfHeight - y);
  return VectorNormalize(direction) > 0.0f;
}

// Use the actual input target, so a button or captured control blocks world aiming.
bool OPGM_WantsWorldClicking() {
  if (!::L || !input() || !surface() || !ipanel() || !surface()->IsCursorVisible()) return false;
  if (enginevgui && enginevgui->IsGameUIVisible()) return false;
  VPANEL target = input()->GetMouseCapture();
  if (!target) target = input()->GetMouseOver();
  Panel *panel = target ? ipanel()->GetPanel(target, GetControlsModuleName()) : NULL;
  return panel && panel->IsVisible() && Panel_IsWorldClickerValue(::L, panel);
}

bool HL2SB_GetWorldClickDirection(Vector &direction, const CViewSetup *setup) {
  if (!OPGM_WantsWorldClicking() || OPGM_IsLocalWorldClickingDisabled()) return false;
  int x, y;
  input()->GetCursorPos(x, y);
  return HL2SB_GetScreenClickDirection(direction, x, y, setup);
}

static int Panel_IsWithin (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsWithin(luaL_checkint(L, 2), luaL_checkint(L, 3)));
  return 1;
}

static int Panel_DrawFilledRect (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  surface()->DrawFilledRect(0, 0, panel->GetWide(), panel->GetTall());
  return 0;
}

static int Panel_DrawOutlinedRect (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  surface()->DrawOutlinedRect(0, 0, panel->GetWide(), panel->GetTall());
  return 0;
}

static int Panel_DrawTexturedRect (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  surface()->DrawTexturedRect(0, 0, panel->GetWide(), panel->GetTall());
  return 0;
}

static int Panel_IsWithinTraverse (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsWithinTraverse(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkboolean(L, 4)));
  return 1;
}

static int Panel_KB_AddBoundKey (lua_State *L) {
  luaL_checkpanel(L, 1)->KB_AddBoundKey(luaL_checkstring(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

static int Panel_KB_ChainToMap (lua_State *L) {
  luaL_checkpanel(L, 1)->KB_ChainToMap();
  return 0;
}

static int Panel_KeyCodeToString (lua_State *L) {
  lua_pushstring(L, luaL_checkpanel(L, 1)->KeyCodeToString((KeyCode)luaL_checkint(L, 2)));
  return 1;
}

static int Panel_LocalToScreen (lua_State *L) {
  // HL2SB: x/y were declared uninitialised and passed to the in/out method, so
  // the function always returned stack junk.  Take the input coordinates (they
  // default to 0, which yields the panel's own position).
  int x = (int)luaL_optnumber(L, 2, 0);
  int y = (int)luaL_optnumber(L, 3, 0);
  luaL_checkpanel(L, 1)->LocalToScreen(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int Panel_MakePopup (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  panel->MakePopup(true, false);
  panel->SetMouseInputEnabled(true);
  panel->SetKeyBoardInputEnabled(true);
  return 0;
}

static int Panel_MakeReadyForUse (lua_State *L) {
  luaL_checkpanel(L, 1)->MakeReadyForUse();
  return 0;
}

static int Panel_IsMarkedForDeletion (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->IsMarkedForDeletion());
  return 1;
}

static int Panel_MarkForDeletion (lua_State *L) {
  luaL_checkpanel(L, 1)->MarkForDeletion();
  return 0;
}

static int Panel_MoveToFront (lua_State *L) {
  luaL_checkpanel(L, 1)->MoveToFront();
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Panel:MoveToBack().
//
// GMod's Lua API has both MoveToFront and MoveToBack; this fork only ever bound
// MoveToFront (the entry just above).  vgui_controls::Panel has no MoveToBack()
// of its own -- but the interface underneath it does, and that is exactly what
// vgui2's own Frame.cpp:990 calls:
//
//     public/vgui/IPanel.h:65   virtual void MoveToBack(VPANEL vguiPanel) = 0;
//
// Needed by the GMod spawnmenu: gamemodes/sandbox/gamemode/spawnmenu/
// creationmenu/content/contenttypes/custom.lua:223 does `node:MoveToBack()` in
// the spawnlist right-click handler, and lua/includes/modules/menubar.lua:22
// does the same while re-parenting the menubar.
//-----------------------------------------------------------------------------
static int Panel_MoveToBack (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  if (pPanel != NULL) {
    if (pPanel->IsPopup())
      vgui::surface()->MovePopupToBack(pPanel->GetVPanel());
    else
      vgui::ipanel()->MoveToBack(pPanel->GetVPanel());
  }
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB GMod compat: Panel:FocusNext().
//
// lua/vgui/dtextentry.lua:78 calls it when Enter is pressed -- the GMod text
// entry hands the keyboard on to the next control.  The vgui2 primitive is
// Panel::RequestFocusNext() (public/vgui_controls/Panel.h:322), which is what
// vgui2's own panels call to do the same thing.
//-----------------------------------------------------------------------------
static int Panel_FocusNext (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  if (pPanel != NULL)
    pPanel->RequestFocusNext();
  return 0;
}

static int Panel_OnCommand (lua_State *L) {
  luaL_checkpanel(L, 1)->OnCommand(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_OnCursorEntered (lua_State *L) {
  luaL_checkpanel(L, 1)->OnCursorEntered();
  return 0;
}

static int Panel_OnCursorExited (lua_State *L) {
  luaL_checkpanel(L, 1)->OnCursorExited();
  return 0;
}

static int Panel_OnCursorMoved (lua_State *L) {
  luaL_checkpanel(L, 1)->OnCursorMoved(luaL_checkint(L, 2), luaL_checkint(L, 3));
  return 0;
}

static int Panel_OnDelete (lua_State *L) {
  luaL_checkpanel(L, 1)->OnDelete();
  return 0;
}

static int Panel_OnDraggablePanelPaint (lua_State *L) {
  luaL_checkpanel(L, 1)->OnDraggablePanelPaint();
  return 0;
}

static int Panel_OnKeyCodePressed (lua_State *L) {
  luaL_checkpanel(L, 1)->OnKeyCodePressed((KeyCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnKeyCodeTyped (lua_State *L) {
  luaL_checkpanel(L, 1)->OnKeyCodeTyped((KeyCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnKeyFocusTicked (lua_State *L) {
  luaL_checkpanel(L, 1)->OnKeyFocusTicked();
  return 0;
}

static int Panel_OnKillFocus (lua_State *L) {
  luaL_checkpanel(L, 1)->OnKillFocus();
  return 0;
}

static int Panel_OnMouseCaptureLost (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseCaptureLost();
  return 0;
}

static int Panel_OnMouseDoublePressed (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseDoublePressed((MouseCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnMouseFocusTicked (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseFocusTicked();
  return 0;
}

static int Panel_OnMousePressed (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMousePressed((MouseCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnMouseReleased (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseReleased((MouseCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnMouseTriplePressed (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseTriplePressed((MouseCode)luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnMouseWheeled (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMouseWheeled(luaL_checkint(L, 2));
  return 0;
}

static int Panel_OnMove (lua_State *L) {
  luaL_checkpanel(L, 1)->OnMove();
  return 0;
}

static int Panel_OnSetFocus (lua_State *L) {
  luaL_checkpanel(L, 1)->OnSetFocus();
  return 0;
}

static int Panel_OnSizeChanged (lua_State *L) {
  luaL_checkpanel(L, 1)->OnSizeChanged(luaL_checkint(L, 2), luaL_checkint(L, 3));
  return 0;
}

static int Panel_OnThink (lua_State *L) {
  luaL_checkpanel(L, 1)->OnThink();
  return 0;
}

static int Panel_OnTick (lua_State *L) {
  luaL_checkpanel(L, 1)->OnTick();
  return 0;
}

static int Panel_Paint (lua_State *L) {
  luaL_checkpanel(L, 1)->Paint();
  return 0;
}

static int Panel_PaintBackground (lua_State *L) {
  luaL_checkpanel(L, 1)->PaintBackground();
  return 0;
}

static int Panel_PaintBorder (lua_State *L) {
  luaL_checkpanel(L, 1)->PaintBorder();
  return 0;
}

static int Panel_PaintBuildOverlay (lua_State *L) {
  luaL_checkpanel(L, 1)->PaintBuildOverlay();
  return 0;
}

static int Panel_ParentLocalToScreen (lua_State *L) {
  // HL2SB: x/y were declared uninitialised and passed to the in/out method, so
  // the function always returned stack junk.  Take the input coordinates (they
  // default to 0, which yields the panel's own position).
  int x = (int)luaL_optnumber(L, 2, 0);
  int y = (int)luaL_optnumber(L, 3, 0);
  luaL_checkpanel(L, 1)->ParentLocalToScreen(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int Panel_PerformLayout (lua_State *L) {
  luaL_checkpanel(L, 1)->PerformLayout();
  return 0;
}

static int Panel_PostChildPaint (lua_State *L) {
  luaL_checkpanel(L, 1)->PostChildPaint();
  return 0;
}

static int Panel_ReloadKeyBindings (lua_State *L) {
  luaL_checkpanel(L, 1)->ReloadKeyBindings();
  return 0;
}

static int Panel_RemoveActionSignalTarget (lua_State *L) {
  luaL_checkpanel(L, 1)->RemoveActionSignalTarget(luaL_checkpanel(L, 2));
  return 0;
}

static int Panel_RemoveAllKeyBindings (lua_State *L) {
  luaL_checkpanel(L, 1)->RemoveAllKeyBindings();
  return 0;
}

static int Panel_Repaint (lua_State *L) {
  luaL_checkpanel(L, 1)->Repaint();
  return 0;
}

static int Panel_RequestFocus (lua_State *L) {
  luaL_checkpanel(L, 1)->RequestFocus(luaL_optint(L, 2, 0));
  return 0;
}

static int Panel_RevertKeyBindingsToDefault (lua_State *L) {
  luaL_checkpanel(L, 1)->RevertKeyBindingsToDefault();
  return 0;
}

static int Panel_ScreenToLocal (lua_State *L) {
  // HL2SB: x/y were declared uninitialised and passed to the in/out method, so
  // the function always returned stack junk.  Take the input coordinates (they
  // default to 0, which yields the panel's own position).
  int x = luaL_optint(L, 2, 0);
  int y = luaL_optint(L, 3, 0);
  luaL_checkpanel(L, 1)->ScreenToLocal(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int Panel_SetAllowKeyBindingChainToParent (lua_State *L) {
  luaL_checkpanel(L, 1)->SetAllowKeyBindingChainToParent(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetAlpha (lua_State *L) {
  luaL_checkpanel(L, 1)->SetAlpha((int)luaL_checknumber(L, 2));
  return 0;
}

static int Panel_SetAutoDelete (lua_State *L) {
  luaL_checkpanel(L, 1)->SetAutoDelete(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetAutoResize (lua_State *L) {
  luaL_checkpanel(L, 1)->SetAutoResize((Panel::PinCorner_e)luaL_checkint(L, 2), (Panel::AutoResize_e)luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), luaL_checkint(L, 7));
  return 0;
}

static int Panel_SetBgColor (lua_State *L) {
  luaL_checkpanel(L, 1)->SetBgColor(luaL_checkcolor(L, 2));
  return 0;
}

static int Panel_SetBlockDragChaining (lua_State *L) {
  luaL_checkpanel(L, 1)->SetBlockDragChaining(luaL_checkboolean(L, 2));
  return 0;
}

/* HL2SB: defined further down, next to the SetPos/SetSize bindings. */
static void Panel_SyncLuaGeometry (lua_State *L, Panel *pPanel);

static int Panel_SetBounds (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  pPanel->SetBounds(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5));
  /* HL2SB: SetPos/SetSize feed the panel's Lua geometry fields (x/y/w/h)
     through Panel_SyncLuaGeometry; SetBounds is SetPos+SetSize in one call
     and must feed the same fields.  HL2SB_MenuLayout's walk reads those
     fields back and re-applies whatever it reads, so a panel positioned
     only through SetBounds answered (0,0,0,0) there and was slammed to the
     frame origin (the collapsed main-menu dialogs, 2026-10-07). */
  Panel_SyncLuaGeometry( L, pPanel );
  return 0;
}

static int Panel_SetBuildModeDeletable (lua_State *L) {
  luaL_checkpanel(L, 1)->SetBuildModeDeletable(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetBuildModeEditable (lua_State *L) {
  luaL_checkpanel(L, 1)->SetBuildModeEditable(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetDragEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDragEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetDragSTartTolerance (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDragSTartTolerance(luaL_checkint(L, 2));
  return 0;
}

static int Panel_SetDropEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDropEnabled(luaL_checkboolean(L, 2), luaL_optnumber(L, 3, 0.0f));
  return 0;
}

static int Panel_SetEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetEnabled(lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_SetFgColor (lua_State *L) {
  luaL_checkpanel(L, 1)->SetFgColor(luaL_checkcolor(L, 2));
  return 0;
}

static int Panel_SetKeyBoardInputEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetKeyBoardInputEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetMinimumSize (lua_State *L) {
  luaL_checkpanel(L, 1)->SetMinimumSize(luaL_checkint(L, 2), luaL_checkint(L, 3));
  return 0;
}

static int Panel_SetMouseInputEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetMouseInputEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetVerticalScrollbarEnabled (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  const bool enabled = lua_toboolean(L, 2) != 0;
  if (RichText *richText = dynamic_cast<RichText *>(panel))
    richText->SetVerticalScrollbar(enabled);
  else if (TextEntry *textEntry = dynamic_cast<TextEntry *>(panel))
    textEntry->SetVerticalScrollbar(enabled);
  return 0;
}

static int Panel_AppendText (lua_State *L) {
  RichText *panel = dynamic_cast<RichText *>(luaL_checkpanel(L, 1));
  if (!panel) return 0;
  panel->InsertString(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_InsertColorChange (lua_State *L) {
  RichText *panel = dynamic_cast<RichText *>(luaL_checkpanel(L, 1));
  if (!panel) return 0;
  panel->InsertColorChange(Color(luaL_checkint(L, 2), luaL_checkint(L, 3),
      luaL_checkint(L, 4), luaL_checkint(L, 5)));
  return 0;
}

static int Panel_SetName (lua_State *L) {
  luaL_checkpanel(L, 1)->SetName(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_SetPaintBackgroundEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPaintBackgroundEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetPaintBackgroundType (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPaintBackgroundType(luaL_checkint(L, 2));
  return 0;
}

static int Panel_SetPaintBorderEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPaintBorderEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetPaintEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPaintEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetParent (lua_State *L) {
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  luaL_checkpanel(L, 1)->SetParent(luaL_optpanel(L, 2, root));
  return 0;
}

static int Panel_SetPinCorner (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPinCorner((Panel::PinCorner_e)luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
  return 0;
}

/*
** HL2SB: GMod panels read self.x / self.y / self.w / self.h straight off their
** Lua table -- lua/vgui/DFrame.lua:191-193 ("if ( self.y < 0 )"), :219 (starts a
** drag with "gui.MouseX() - self.x") and :150-151 (screen-lock clamping) all do
** -- because GMod's engine refreshes those fields whenever the panel moves.
**
** Without them a click on a frame threw
**
**   lua/vgui/DFrame.lua:219: attempt to perform arithmetic on a nil value (field 'x')
**
** and dragging never started.  Kept in sync from the geometry bindings; engine
** side moves (docking) are not covered, which only affects dragging a docked
** panel -- precisely the case where it does not matter.
*/
static void Panel_SyncLuaGeometry (lua_State *L, Panel *pPanel) {
  Panel_GetRefTable(L);
  if (lua_istable(L, -1)) {
    const char *fields[] = { "x", "y", "w", "h" };
    for (int i = 0; i < 4; ++i) { lua_pushnil(L); lua_setfield(L, -2, fields[i]); }
  }
  lua_pop(L, 1);
}

static int Panel_CheckPixel(lua_State *L, int arg, double value) {
  // VPanel stores positions as signed shorts. Keep fractional pixel input,
  // and reject coordinates that would wrap or fail Panel::SetPos's assertion.
  if (!(value > -static_cast<double>(SHRT_MAX) - 1.0 &&
        value < static_cast<double>(SHRT_MAX) + 1.0))
    return luaL_argerror(L, arg, "panel coordinate out of range");
  return static_cast<int>(value);
}

static int Panel_CheckPixel(lua_State *L, int arg) {
  return Panel_CheckPixel(L, arg, luaL_checknumber(L, arg));
}

static int Panel_ReadPosition (lua_State *L, int arg) {
  // GMod uses GetNumber, which converts nil to zero.
  const double value = lua_tonumber(L, arg);
  // A stock scrollbar can divide by zero before its canvas has a size.
  // Test the exponent bits so fast-math builds still recognize NaN and infinity.
  uint64 bits;
  static_assert(sizeof(bits) == sizeof(value), "Lua positions use binary64");
  V_memcpy(&bits, &value, sizeof(bits));
  const uint64 exponentMask = 0x7ff0000000000000ULL;
  if ((bits & exponentMask) == exponentMask)
    return 0;
  return Panel_CheckPixel(L, arg, value);
}

static int Panel_SetPos (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  const int x = Panel_ReadPosition(L, 2);
  const int y = Panel_ReadPosition(L, 3);
  pPanel->SetPos(x, y);
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

static int Panel_SetPostChildPaintEnabled (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPostChildPaintEnabled(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetProportional (lua_State *L) {
  luaL_checkpanel(L, 1)->SetProportional(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetScheme (lua_State *L) {
  luaL_checkpanel(L, 1)->SetScheme(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_SetSilentMode (lua_State *L) {
  luaL_checkpanel(L, 1)->SetSilentMode(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetSize (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);

  int wide = (int)lua_tonumber(L, 2);
  int tall = (int)lua_tonumber(L, 3);
  pPanel->SetSize(MIN(wide, 32767), MIN(tall, 32767));
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

// Manual painting keeps the normal traversal from drawing this subtree twice.
extern void HL2SB_PanelSetPaintedManually(Panel *panel, bool manual);
extern void HL2SB_PanelPaintManual(Panel *panel);

static int Panel_SetPaintedManually (lua_State *L) {
  HL2SB_PanelSetPaintedManually(luaL_checkpanel(L, 1), lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_PaintManual (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  IMatSystemSurface *s = dynamic_cast<IMatSystemSurface *>(surface());
  bool disabled = true;
  if (s) {
    int left, top, right, bottom;
    s->GetClippingRect(left, top, right, bottom, disabled);
    if (lua_toboolean(L, 2)) s->DisableClipping(true);
  }
  HL2SB_PanelPaintManual(panel);
  if (s) s->DisableClipping(disabled);
  return 0;
}

static int Panel_SetSkipChildDuringPainting (lua_State *L) {
  luaL_checkpanel(L, 1)->SetSkipChildDuringPainting(luaL_checkpanel(L, 2));
  return 0;
}

static int Panel_SetStartDragWhenMouseExitsPanel (lua_State *L) {
  luaL_checkpanel(L, 1)->SetStartDragWhenMouseExitsPanel(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetTabPosition (lua_State *L) {
  luaL_checkpanel(L, 1)->SetTabPosition(luaL_checkint(L, 2));
  return 0;
}

static int Panel_SetTall (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  pPanel->SetTall(luaL_checkint(L, 2));
  // HL2SB: GMod's Lua reads the plain x/y/w/h fields for cheap geometry checks
  // (DFrame's drag code, DListLayout ...), so a SetTall/SetWide that skips this
  // leaves them stale.  Same sync SetPos/SetSize already do.
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

static int Panel_SetTriplePressAllowed (lua_State *L) {
  luaL_checkpanel(L, 1)->SetTriplePressAllowed(luaL_checkboolean(L, 2));
  return 0;
}

static int Panel_SetVisible (lua_State *L) {
  luaL_checkpanel(L, 1)->SetVisible(lua_toboolean(L, 2) != 0);
  return 0;
}

/*
** HL2SB: GMod's Panel metatable carries SetConVar/ConVarChanged natively, and
** menu dialogs reach them on panels that have no Lua-level override (the
** crosshair editor's DComboBox path: SetConVar on the combo, ConVarChanged
** from its OnSelect).  The name is stored on the panel's instance table under
** the same field GMod's own Lua reads back (DCheckBoxLabel checks
** pnl.Button.m_strConVar).  The new value is applied straight to the ConVar
** object -- deliberately NOT through RunConsoleCommand, whose Lua binding
** blocks exactly these names (GMod keeps them in its binding blocklist while
** the native path keeps working).
*/
static int Panel_SetConVar (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  const char *pszName = luaL_checkstring(L, 2);
  Panel_PushTable(L, pPanel);
  if (lua_istable(L, -1)) {
    lua_pushstring(L, pszName);
    lua_setfield(L, -2, "m_strConVar");
  }
  lua_pop(L, 1);
  return 0;
}

static int Panel_ConVarChanged (lua_State *L) {
  if (!lua_isnoneornil(L, 2)) {
    // Numbers convert in place; booleans become "1"/"0" like ConVar SetValue does.
    if (lua_isboolean(L, 2)) {
      lua_pushfstring(L, "%d", lua_toboolean(L, 2) != 0);
      lua_replace(L, 2);
    }
    const char *pszValue = lua_tostring(L, 2);
    if (pszValue != NULL && cvar != NULL) {
      Panel *pPanel = luaL_checkpanel(L, 1);
      Panel_PushTable(L, pPanel);
      if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "m_strConVar");
        const char *pszName = lua_tostring(L, -1);
        if (pszName != NULL && pszName[0] != '\0') {
          ConVar *pCVar = cvar->FindVar(pszName);
          if (pCVar != NULL)
            pCVar->SetValue(pszValue);
        }
      }
    }
  }
  lua_settop(L, 0);
  return 0;
}

static int Panel_SetWide (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  pPanel->SetWide(luaL_checkint(L, 2));
  // HL2SB: keep x/y/w/h in step, see Panel_SetTall.
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

static int Panel_SetZPos (lua_State *L) {
  luaL_checkpanel(L, 1)->SetZPos(luaL_checkint(L, 2));
  return 0;
}

/*
** ===========================================================================
** HL2SB: the Panel methods GMod's own Derma controls call.
**
** lua/vgui/DFrame.lua (Garry's Mod's window class, shipped here byte for byte)
** failed on the very first line of its Init:
**
**     ConCommand 'hl2sb_playermodel_gmod' Failed:
**       lua/vgui/DFrame.lua:18: attempt to call a nil value (method 'SetFocusTopLevel')
**     lua/vgui/DFrame.lua:246: attempt to index a nil value (field 'btnClose')
**
** The second error is the cascade: Init threw before btnClose was created, so
** PerformLayout had nothing to position.  The rest of this block is the other
** half of what DFrame (and every Derma panel that has a title bar) touches.
** ===========================================================================
*/

// Keep tab navigation inside this editable window.
static int Panel_SetFocusTopLevel (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  bool bTopLevel = luaL_optboolean(L, 2, 1);

  if (FocusNavGroup *focus = HL2SB_LuaPanelFocusGroup(pPanel))
    focus->SetFocusTopLevel(bTopLevel);

  return 0;
}

// GMod's cursors are named ("arrow", "sizeall", "sizenwse", ...); the engine
// wants an HCursor. Unknown names select the default none cursor.
static HCursor Panel_CursorFromName (const char *pName) {
  if ( !pName ) return vgui::dc_none;
  if ( !V_stricmp(pName, "arrow") )     return vgui::dc_arrow;
  if ( !V_stricmp(pName, "hand") )      return vgui::dc_hand;
  if ( !V_stricmp(pName, "sizeall") )   return vgui::dc_sizeall;
  if ( !V_stricmp(pName, "sizenwse") )  return vgui::dc_sizenwse;
  if ( !V_stricmp(pName, "sizenesw") )  return vgui::dc_sizenesw;
  if ( !V_stricmp(pName, "sizewe") )    return vgui::dc_sizewe;
  if ( !V_stricmp(pName, "sizens") )    return vgui::dc_sizens;
  if ( !V_stricmp(pName, "beam") )      return vgui::dc_ibeam;
  if ( !V_stricmp(pName, "blank") )     return vgui::dc_blank;
  if ( !V_stricmp(pName, "hourglass") ) return vgui::dc_hourglass;
  if ( !V_stricmp(pName, "waitarrow") ) return vgui::dc_waitarrow;
  if ( !V_stricmp(pName, "crosshair") ) return vgui::dc_crosshair;
  if ( !V_stricmp(pName, "up") )        return vgui::dc_up;
  if ( !V_stricmp(pName, "no") )        return vgui::dc_no;
  return vgui::dc_none;
}

static int Panel_SetCursor (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);

  pPanel->SetCursor(Panel_CursorFromName(luaL_checkstring(L, 2)));

  return 0;
}

// Panel:MouseCapture( b ) -- what DFrame uses while dragging/resizing.
static int Panel_MouseCapture (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  bool bCapture = lua_toboolean(L, 2) != 0;

  if ( vgui::input() ) {
    vgui::input()->SetMouseCapture(bCapture ? pPanel->GetVPanel() : (VPANEL)0);
  }

  return 0;
}

static Panel *GetClientHudPanel() {
  ClientModeShared *mode = dynamic_cast<ClientModeShared *>(g_pClientMode);
  return mode ? mode->GetScriptedHudViewport() : NULL;
}

static DHANDLE<Panel> s_ParentToHUDPanel;

// Panel::DeletePanel() deletes immediately. Defer deletion from Lua callbacks.
static int Panel_Remove (lua_State *L) {
  // Removing a handle whose panel has already been destroyed is harmless.
  // The handle remains a Lua userdata even after its native panel has gone.
  luaL_checktype(L, 1, LUA_TUSERDATA);
  Panel *pPanel = lua_topanel(L, 1);
  // Both HUD containers are engine-owned.
  if (!pPanel || pPanel == GetClientHudPanel() || pPanel == s_ParentToHUDPanel.Get()) return 0;

  if ( pPanel && vgui::ivgui() ) {
    pPanel->MarkForDeletion();
  }

  return 0;
}

// GMod's global IsValid( object ) reads object.IsValid, so every metatable GMod
// code passes to it needs the method (see lua/includes/extensions/gmod_isvalid.lua
// for entities and players).  Reaching this method at all means the userdata
// resolved to a live panel.
static int Panel_IsValid (lua_State *L) {
  Panel *pPanel = lua_topanel(L, 1);
  lua_pushboolean(L, pPanel != NULL && pPanel->GetVPanel() != 0 && !pPanel->IsMarkedForDeletion());
  return 1;
}

static void Panel_CenterParentSize (Panel *pPanel, int &nWide, int &nTall) {
  nWide = nTall = 0;

  VPANEL hParent = pPanel ? pPanel->GetVParent() : 0;
  if ( hParent && vgui::ipanel() ) {
    vgui::ipanel()->GetSize(hParent, nWide, nTall);
  }

  // Top level panels have the popup (the whole screen) as their parent, so this
  // also covers "center on screen".
  if ( (nWide <= 0 || nTall <= 0) && vgui::surface() ) {
    vgui::surface()->GetScreenSize(nWide, nTall);
  }
}

static int Panel_CenterVertical (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  float flFraction = (float)luaL_optnumber(L, 2, 0.5);
  int nOffset = luaL_optint(L, 3, 0);

  int nWide = 0, nTall = 0;
  Panel_CenterParentSize(pPanel, nWide, nTall);

  int x = 0, y = 0;
  pPanel->GetPos(x, y);
  pPanel->SetPos(x, (int)(nTall * flFraction - pPanel->GetTall() * flFraction) + nOffset);
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

static int Panel_CenterHorizontal (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  float flFraction = (float)luaL_optnumber(L, 2, 0.5);
  int nOffset = luaL_optint(L, 3, 0);

  int nWide = 0, nTall = 0;
  Panel_CenterParentSize(pPanel, nWide, nTall);

  int x = 0, y = 0;
  pPanel->GetPos(x, y);
  pPanel->SetPos((int)(nWide * flFraction - pPanel->GetWide() * flFraction) + nOffset, y);
  Panel_SyncLuaGeometry(L, pPanel);
  return 0;
}

static int Panel_ShouldHandleInputMessage (lua_State *L) {
  lua_pushboolean(L, luaL_checkpanel(L, 1)->ShouldHandleInputMessage());
  return 1;
}

static int Panel_StringToKeyCode (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->StringToKeyCode(luaL_checkstring(L, 2)));
  return 1;
}

int HL2SB_LuaPanelGeometryIndex(lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  const char *field = lua_tostring(L, 2);
  if (!p || !field || field[1]) return 0;
  int x, y; p->GetPos(x, y);
  switch (*field) {
    case 'x': lua_pushinteger(L, x); return 1;
    case 'y': lua_pushinteger(L, y); return 1;
    case 'w': lua_pushinteger(L, p->GetWide()); return 1;
    case 'h': lua_pushinteger(L, p->GetTall()); return 1;
  }
  return 0;
}

bool HL2SB_LuaPanelGeometryWrite(lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  const char *field = lua_tostring(L, 2);
  if (!p || !field || !*field || field[1] || !strchr("xywh", *field)) return false;
  int value = luaL_checkint(L, 3), x, y; p->GetPos(x, y);
  if (*field == 'x') p->SetPos(value, y);
  if (*field == 'y') p->SetPos(x, value);
  if (*field == 'w') p->SetWide(value);
  if (*field == 'h') p->SetTall(value);
  return true;
}

static int Panel___index (lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  if (p) {
    if (HL2SB_LuaPanelGeometryIndex(L)) return 1;
    Panel_GetRefTable(L);
    if (lua_istable(L, -1)) {
      lua_pushvalue(L, 2); lua_rawget(L, -2);
      if (!lua_isnil(L, -1)) return 1;
      lua_pop(L, 1);
    }
    lua_pop(L, 1);
  }
  // GMod still resolves metatable methods on a deleted panel. The methods
  // themselves decide whether they need a live native panel.
  if (!lua_getmetatable(L, 1)) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushvalue(L, 2); lua_rawget(L, -2);
  if (!lua_isnil(L, -1)) return 1;
  lua_pop(L, 2);
  luaL_getmetatable(L, "Panel");
  lua_pushvalue(L, 2); lua_rawget(L, -2);
  return 1;
}

static int Panel___newindex (lua_State *L) {
  Panel *p = lua_topanel(L, 1);
  if (!p) return 0;
  const char *field = luaL_checkstring(L, 2);
  if (HL2SB_LuaPanelGeometryWrite(L)) return 0;
  Panel_GetRefTable(L);
  if (lua_istable(L, -1)) {
    lua_pushvalue(L, 3); lua_setfield(L, -2, field);
    if (!Q_strcmp(field, "OnChildAdded")) {
      lua_pushvalue(L, 3); lua_setfield(L, -2, "__hl2sb_PreparedOnChildAdded");
    }
  }
  lua_pop(L, 1);
  return 0;
}

// HL2SB: a dying Lua handle must NOT destroy the C++ panel.
//
// This used to `delete` the panel as soon as the last Lua handle was collected.  But
// a panel that lives in the vgui tree is OWNED BY ITS PARENT (Panel::~Panel deletes
// its autodelete children), and the Lua GC runs during allocation - i.e. it can run
// in the middle of Panel::PaintTraverse's children loop.  Deleting a live, parented
// panel there leaves the traversal reading freed entries, and the crash is a jump to
// NULL (or, when the memory was reused by a string, into that string) inside
// vgui::Panel::PaintTraverse -- exactly what every 2026-09-17 minidump shows.  It is
// also why the Lua spawnmenu kept finding "dead handles" in its panel pools.
//
// GMod never does this either: its Lua handle is a weak PHandle and vgui owns the
// lifetime.  So: a parented panel is handed to the parent (SetAutoDelete, same as
// GMod's vgui.Create) and kept alive; only a panel nothing owns any more - no parent
// and no other handle - is queued for deletion.
static int Panel___gc (lua_State *L) {
  LPanel *plPanel = dynamic_cast<LPanel *>(lua_topanel(L, 1));
  if (plPanel) {
    --plPanel->m_nRefCount;

    if (plPanel->GetVParent() != 0) {
      static int s_nParentedGc = 0;
      if (s_nParentedGc < 12) {
        ++s_nParentedGc;
        if ( hl2sb_dev_msgs.GetBool() )
        Msg("[HL2SB] panel gc: '%s' (%p) was still parented (handles left=%d) - kept alive\n",
          plPanel->GetName(), (void *)plPanel, plPanel->m_nRefCount);
      }

      plPanel->SetAutoDelete(true);
    }
    else if (plPanel->m_nRefCount <= 0) {
      plPanel->MarkForDeletion();
    }
  }
  return 0;
}

static int Panel___eq (lua_State *L) {
  lua_pushboolean(L, lua_topanel(L, 1) == lua_topanel(L, 2));
  return 1;
}

static int Panel___tostring (lua_State *L) {
  Panel *pPanel = lua_topanel(L, 1);
  if (pPanel == NULL)
    lua_pushstring(L, "INVALID_PANEL");
  else {
    const char *pName = pPanel->GetName();
    if (Q_strcmp(pName, "") == 0)
      pName = "(no name)";
    lua_pushfstring(L, "Panel: \"%s\"", pName);
  }
  return 1;
}


//=============================================================================
// HL2SB: GMod docking.
//
// GMod's Panel:Dock / DockPadding / DockMargin over the vgui2 implementation
// added in vgui2/vgui_controls/Panel.cpp.  The DOCK enum values are GMod's and
// are exposed WITHOUT the DOCK_ prefix (see the Lua side), so these just pass
// the number straight through.
//=============================================================================
static int Panel_Dock (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  const double dock = luaL_checknumber(L, 2);
  if (!(dock > Panel::DOCK_NONE - 1.0 && dock < Panel::DOCK_BOTTOM + 1.0))
    return luaL_argerror(L, 2, "invalid dock direction");
  panel->SetDock(static_cast<int>(dock));
  return 0;
}

static int Panel_GetDock (lua_State *L) {
  lua_pushinteger(L, luaL_checkpanel(L, 1)->GetDock());
  return 1;
}

static int Panel_DockPadding (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  const int left = Panel_CheckPixel(L, 2);
  const int top = Panel_CheckPixel(L, 3);
  const int right = Panel_CheckPixel(L, 4);
  const int bottom = Panel_CheckPixel(L, 5);
  panel->SetDockPadding(left, top, right, bottom);
  return 0;
}

static int Panel_GetDockPadding (lua_State *L) {
  int l = 0, t = 0, r = 0, b = 0;
  luaL_checkpanel(L, 1)->GetDockPadding(l, t, r, b);
  lua_pushinteger(L, l); lua_pushinteger(L, t); lua_pushinteger(L, r); lua_pushinteger(L, b);
  return 4;
}

static int Panel_DockMargin (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  const int left = Panel_CheckPixel(L, 2);
  const int top = Panel_CheckPixel(L, 3);
  const int right = Panel_CheckPixel(L, 4);
  const int bottom = Panel_CheckPixel(L, 5);
  panel->SetDockMargin(left, top, right, bottom);
  return 0;
}

static int Panel_GetDockMargin (lua_State *L) {
  int l = 0, t = 0, r = 0, b = 0;
  luaL_checkpanel(L, 1)->GetDockMargin(l, t, r, b);
  lua_pushinteger(L, l); lua_pushinteger(L, t); lua_pushinteger(L, r); lua_pushinteger(L, b);
  return 4;
}

//=============================================================================
// HL2SB: the layout half of GMod's Panel API, which GMod's own lua/vgui/*.lua
// controls call on every layout pass and which this fork never bound:
//
//   Panel:SizeToChildren( bWidth, bHeight )   dlistlayout.lua:24,
//       dsizetocontents.lua:17, dproperties.lua:166/167/217,
//       dcategorycollapse.lua:188/255/256, dscrollpanel.lua:71,
//       diconlayout.lua:122, DPanPanel.lua:141, propselect.lua:165
//   Panel:ChildrenSize() / Panel:GetChildrenSize()   dtilelayout.lua:169,
//       gmod_compatibility/sh_init.lua
//   Panel:InvalidateParentLayout()
//
// Without these the Derma control throws on the first line of its
// PerformLayout() and keeps whatever height it started with -- which is exactly
// the "Dock(TOP) is not sized to the correct height" report.
//
// SetDock / SetDockMargin / SetDockPadding are registered as well: they are the
// engine names GMod's lua/includes/modules/gmod_compatibility/sh_init.lua
// aliases to Dock / DockMargin / DockPadding, and that file is inert here today
// (GMOD_COMPATIBILITY = false) but would overwrite the working aliases with nil
// the day it gets switched on.
//=============================================================================
static int Panel_SizeToChildren (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  int wide = 0, tall = 0;
  for (int i = 0; i < panel->GetChildCount(); ++i) {
    Panel *child = panel->GetChild(i);
    if (!child || !child->IsVisible() || child->IsMarkedForDeletion()) continue;
    int x, y, childWide, childTall;
    child->GetBounds(x, y, childWide, childTall);
    wide = MAX(wide, x + childWide);
    tall = MAX(tall, y + childTall);
  }
  int left, top, right, bottom;
  panel->GetDockPadding(left, top, right, bottom);
  int oldWide, oldTall;
  panel->GetSize(oldWide, oldTall);
  if (lua_toboolean(L, 2)) panel->SetWide(wide + right);
  if (lua_toboolean(L, 3)) panel->SetTall(tall + bottom);
  // A scroll canvas measures its contents in its own layout pass. Its list
  // can grow after that pass (for example, when icons are added by timers).
  if (panel->GetWide() != oldWide || panel->GetTall() != oldTall)
    panel->InvalidateParentLayout(false);
  return 0;
}

static int Panel_SizeToContents (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  if (Label *label = dynamic_cast<Label *>(panel))
    label->SizeToContents();
  return 0;
}

static int Panel_GetChildrenSize (lua_State *L) {
  int w = 0, h = 0;
  luaL_checkpanel(L, 1)->GetChildrenSize(w, h);
  lua_pushinteger(L, w); lua_pushinteger(L, h);
  return 2;
}

static int Panel_InvalidateParentLayout (lua_State *L) {
  luaL_checkpanel(L, 1)->InvalidateParentLayout(luaL_optboolean(L, 2, 0), luaL_optboolean(L, 3, 0));
  return 0;
}

static int Panel_SetDock (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDock(luaL_checkint(L, 2));
  return 0;
}

static int Panel_SetDockMargin (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDockMargin(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5));
  return 0;
}

static int Panel_SetDockPadding (lua_State *L) {
  luaL_checkpanel(L, 1)->SetDockPadding(luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5));
  return 0;
}

//-----------------------------------------------------------------------------
// HL2SB (2026-09-27): GMod's Panel meta is ONE shared table for every control
// (reference client.dll, 162 methods), so Panel-level names below
// are what GMod answers on ANY panel.  The ones this engine lacked and derma
// actually calls:
//-----------------------------------------------------------------------------

// GMod Panel:CursorPos() -> x, y -- cursor position in this panel's local space.
// (dslider/dscrollbar/dividers all use it; the fork's Lua had to fall back to
// ScreenToLocal per control.)
static int Panel_CursorPos (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int x = 0, y = 0;
  if (!engine || engine->IsActiveApp()) vgui::input()->GetCursorPos( x, y );
  pPanel->ScreenToLocal( x, y );
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

// GMod Panel:IsModal() -- MakePopup( true ) panels hold the app-modal surface.
static int Panel_IsModal (lua_State *L) {
  bool bModal = ( vgui::input()->GetAppModalSurface() == luaL_checkpanel(L, 1)->GetVPanel() );
  lua_pushboolean(L, bModal ? 1 : 0);
  return 1;
}

extern void HL2SB_PanelSetDrawOnTop(vgui::Panel *panel, bool onTop);

static int Panel_SetDrawOnTop (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  HL2SB_PanelSetDrawOnTop(panel, lua_toboolean(L, 2) != 0);
  return 0;
}

// A plain panel preserves Lua-set child positions when the HUD is resized.
class CScriptedHudParent : public Panel {
public:
  explicit CScriptedHudParent(VPANEL parent) : Panel(NULL, "GModParentToHUDPanel") {
    SetParent(parent);
    SetKeyBoardInputEnabled(false);
    SetMouseInputEnabled(false);
    SetPaintBackgroundEnabled(false);
    OnThink();
  }

  void OnThink() override {
    int wide, tall;
    surface()->GetScreenSize(wide, tall);
    SetSize(wide, tall);
  }
};

static int Panel_ParentToHUD (lua_State *L) {
  Panel *pPanel = luaL_checkpanel(L, 1);
  if (!enginevgui || !g_pClientMode)
    return 0;

  Panel *pHudParent = s_ParentToHUDPanel.Get();
  if (!pHudParent) {
    const VPANEL root = enginevgui->GetPanel(PANEL_CLIENTDLL);
    if (!root)
      return 0;
    pHudParent = new CScriptedHudParent(root);
    s_ParentToHUDPanel = pHudParent;
  }
  if (pPanel != pHudParent && pPanel != GetClientHudPanel())
    pPanel->SetParent(pHudParent);
  return 0;
}

// HL2SB (2026-10-13): GMod Panel:Add( class [, name ] ) -- creates a panel of
// the named class parented to this one and returns it (reference behavior:
// the vgui factory create with self as parent).  Routed through the Lua
// vgui.Create so this fork's scripted-class merge chain still runs; answers
// nil in states that have no vgui module.
static int Panel_Add (lua_State *L) {
  luaL_checkpanel(L, 1);
  lua_getglobal(L, "vgui");
  if ( !lua_istable(L, -1) ) { lua_pop(L, 1); lua_pushnil(L); return 1; }
  lua_getfield(L, -1, "Create");
  lua_remove(L, -2);
  if ( !lua_isfunction(L, -1) ) { lua_pop(L, 1); lua_pushnil(L); return 1; }
  lua_pushvalue(L, 2);                          // class name (or table)
  lua_pushvalue(L, 1);                          // self as the parent
  if ( lua_isnoneornil(L, 3) )
    lua_pushnil(L);
  else
    lua_pushvalue(L, 3);                        // optional panel name
  lua_call(L, 3, 1);
  return 1;
}

// HL2SB (2026-10-13): GMod scripts call SetPaintBackground; the C face under
// it is SetPaintBackgroundEnabled (GMod's binary registers that name too --
// its Lua-side alias is what panel code calls).  Same receiver, same shape.
static int Panel_SetPaintBackground (lua_State *L) {
  luaL_checkpanel(L, 1)->SetPaintBackgroundEnabled( luaL_checkboolean(L, 2) != 0 );
  return 0;
}

// GMod Panel:HasChildren()
static int Panel_HasChildren (lua_State *L) {
  bool bHas = luaL_checkpanel(L, 1)->GetChildCount() > 0;
  lua_pushboolean(L, bHas ? 1 : 0);
  return 1;
}

static int Panel_SetExpensiveShadow (lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  Label *label = dynamic_cast<Label *>(panel);
  if (!label) return 0;
  int offset = (int)luaL_checknumber(L, 2);
  Color color(0, 0, 0, 180);
  if (lua_istable(L, 3)) {
    int values[] = {0, 0, 0, 255};
    const char *fields[] = {"r", "g", "b", "a"};
    for (int i = 0; i < 4; ++i) {
      lua_getfield(L, 3, fields[i]);
      if (lua_isnumber(L, -1)) values[i] = (int)lua_tonumber(L, -1);
      lua_pop(L, 1);
    }
    color = Color(values[0], values[1], values[2], values[3]);
  }
  HL2SB_SetLuaLabelShadow(label, offset, color);
  return 0;
}

static int Panel_SetFGColor (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  pPanel->SetFgColor( ::Color( (int)lua_tonumber(L, 2), (int)lua_tonumber(L, 3),
                              (int)lua_tonumber(L, 4), (int)lua_tonumber(L, 5) ) );
  return 0;
}

static int Panel_SetBGColor (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  pPanel->SetBgColor( ::Color( (int)lua_tonumber(L, 2), (int)lua_tonumber(L, 3),
                              (int)lua_tonumber(L, 4), (int)lua_tonumber(L, 5) ) );
  return 0;
}

// GMod's getters return a Color -- same answer as the engine spellings here.
static int Panel_GetFGColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetFgColor());
  return 1;
}

static int Panel_GetBGColor (lua_State *L) {
  lua_pushcolor(L, luaL_checkpanel(L, 1)->GetBgColor());
  return 1;
}


/*
** ===========================================================================
** HL2SB: the text family on the shared Panel metatable.
**
** GMod keeps ONE method table for every panel object, built from every panel
** class's bindings (a plain Panel answers Panel:SetText, Panel:GetContentSize,
** ... exactly like a Label does).  This fork gives each class its own
** metatable, so a Derma control - whose engine base is "Panel" - could not
** reach anything the text controls bind.
**
** These methods therefore live on "Panel" and dispatch to the concrete vgui
** control, doing nothing when the panel has no text of that kind.  That is
** what a script observes on GMod: the call always succeeds, and only panels
** that actually own text show an effect.
** ===========================================================================
*/
static int Panel_DrawTextEntryText (lua_State *L) {
  if (LTextEntry *p = dynamic_cast<LTextEntry *>(luaL_checkpanel(L, 1)))
    p->DrawNativeText(luaL_checkcolor(L, 2), luaL_checkcolor(L, 3), luaL_checkcolor(L, 4));
  return 0;
}

static int Panel_KillFocus(lua_State *L) {
  Panel *p = luaL_checkpanel(L, 1);
  if (FocusNavGroup *focus = HL2SB_LuaPanelFocusGroup(p))
    focus->SetCurrentFocus(0, 0);
  else
    p->OnKillFocus();
  return 0;
}

static int Panel_NoClipping(lua_State *L) {
  Panel_GetRefTable(L);
  if (lua_istable(L, -1)) {
    lua_pushboolean(L, lua_toboolean(L, 2)); lua_setfield(L, -2, "__hl2sb_NoClipping");
  }
  lua_pop(L, 1);
  return 0;
}

static int Panel_SetTextSelectionColors(lua_State *L) {
  if (TextEntry *p = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1))) {
    p->SetSelectionTextColor(luaL_checkcolor(L, 2));
    p->SetSelectionBgColor(luaL_checkcolor(L, 3));
  }
  return 0;
}

static int Panel_Prepare (lua_State *L) {
  Panel_GetRefTable(L);
  if (lua_istable(L, -1)) {
    // Class tables are merged directly. Publish the child callback only after
    // Init, so a scroll panel can create its own canvas without reparenting it.
    lua_pushstring(L, "OnChildAdded");
    lua_rawget(L, -2);
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      lua_pushnil(L);
    }
    lua_setfield(L, -2, "__hl2sb_PreparedOnChildAdded");
  }
  lua_pop(L, 1);
  return 0;
}

static int Panel_SetFontInternal (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  HFont hFont = luaL_checkfont(L, 2);
  if (Label *pLabel = dynamic_cast<Label *>(pPanel))
    pLabel->SetFont(hFont);
  else if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SetFont(hFont);
  else if (RichText *pRichText = dynamic_cast<RichText *>(pPanel))
    pRichText->SetFont(hFont);
  return 0;
}

static int Panel_SetText (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  const char *pszText = luaL_checkstring(L, 2);

  if (Label *pLabel = dynamic_cast<Label *>(pPanel)) {
    int top = lua_gettop(L);
    if (pszText[0] == '#') {
      lua_getglobal(L, "language");
      if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "GetPhrase");
        if (lua_isfunction(L, -1)) {
          lua_pushstring(L, pszText);
          if (lua_pcall(L, 1, 1, 0) == LUA_OK && lua_isstring(L, -1)) pszText = lua_tostring(L, -1);
        }
      }
    }
    // Unknown localization labels fall back to readable text without '#'.
    if (pszText[0] == '#' && (!g_pVGuiLocalize || !g_pVGuiLocalize->Find(pszText)))
      ++pszText;
    pLabel->SetText(pszText);
    lua_settop(L, top);
  }
  else if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SetText(pszText);
  else if (RichText *pRichText = dynamic_cast<RichText *>(pPanel))
    pRichText->SetText(pszText);
  return 0;
}

int HL2SB_LuaPanelSetText(lua_State *L) {
  return Panel_SetText(L);
}

static int Panel_GetText (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  char szText[1024];
  szText[0] = '\0';

  if (Label *pLabel = dynamic_cast<Label *>(pPanel))
    pLabel->GetText(szText, sizeof(szText));
  else if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->GetText(szText, sizeof(szText));

  lua_pushstring(L, szText);
  return 1;
}

static int Panel_GetContentSize (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int wide = 0, tall = 0;

  if (Label *pLabel = dynamic_cast<Label *>(pPanel))
    pLabel->GetContentSize(wide, tall);

  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

static int Panel_GetTextSize (lua_State *L) {
  Label *label = dynamic_cast<Label *>(luaL_checkpanel(L, 1));
  if (!label || !label->GetTextImage()) return 0;
  int wide = 0, tall = 0;
  label->GetTextImage()->GetContentSize(wide, tall);
  lua_pushinteger(L, wide);
  lua_pushinteger(L, tall);
  return 2;
}

int HL2SB_LuaLabelAlignment(int alignment, bool toNative) {
  if (toNative) {
    if (alignment < 1 || alignment > 9) return -1;
    return ((9 - alignment) / 3) * 3 + (alignment - 1) % 3;
  }
  if (alignment < 0 || alignment > 8) return 4;
  return (2 - alignment / 3) * 3 + alignment % 3 + 1;
}

int HL2SB_LuaCheckLabelAlignment(lua_State *L, int arg) {
  const double value = luaL_checknumber(L, arg);
  if (!(value >= 1.0 && value < 10.0))
    return -1;
  return HL2SB_LuaLabelAlignment(static_cast<int>(value), true);
}

static int Panel_SetContentAlignment (lua_State *L) {
  if (Label *label = dynamic_cast<Label *>(luaL_checkpanel(L, 1))) {
    const int alignment = HL2SB_LuaCheckLabelAlignment(L, 2);
    if (alignment >= 0)
      label->SetContentAlignment(static_cast<Label::Alignment>(alignment));
  }
  return 0;
}

static int Panel_SetTextInset (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int xInset = luaL_checkint(L, 2);
  int yInset = luaL_checkint(L, 3);

  if (Label *pLabel = dynamic_cast<Label *>(pPanel))
    pLabel->SetTextInset(xInset, yInset);
  return 0;
}

static int Panel_GetTextInset (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int xInset = 0, yInset = 0;

  if (Label *pLabel = dynamic_cast<Label *>(pPanel))
    pLabel->GetTextInset(&xInset, &yInset);

  lua_pushinteger(L, xInset);
  lua_pushinteger(L, yInset);
  return 2;
}


static int Panel_HasParent (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  // "self is a descendant of the argument" - the engine method of the same
  // name, and the direction GMod's own IsOurChild() relies on
  // (child:HasParent( self )).
  lua_pushboolean(L, pPanel->HasParent(luaL_checkvpanel(L, 2)));
  return 1;
}

static int Panel_IsOurChild(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  Panel *child = lua_topanel(L, 2);
  lua_pushboolean(L, child && child->HasParent(panel->GetVPanel()));
  return 1;
}

static int Panel_SelectAllText (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SelectAllText(true);
  return 0;
}

static int Panel_SetAllowNonAsciiCharacters (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  bool bAllow = luaL_checkboolean(L, 2) != 0;

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SetAllowNonAsciiCharacters(bAllow);
  return 0;
}

static int Panel_SetMultiline (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  bool bMultiline = luaL_checkboolean(L, 2) != 0;

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SetMultiline(bMultiline);
  return 0;
}

static int Panel_IsMultiline (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  bool bMultiline = false;

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    bMultiline = pEntry->IsMultiline();

  lua_pushboolean(L, bMultiline);
  return 1;
}


static int Panel_SetCaretPos (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int cursorPos = luaL_checkint(L, 2);

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    pEntry->SetCaretPos(cursorPos);
  return 0;
}

static int Panel_GetCaretPos (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int cursorPos = 0;

  if (TextEntry *pEntry = dynamic_cast<TextEntry *>(pPanel))
    cursorPos = pEntry->GetCaretPos();

  lua_pushinteger(L, cursorPos);
  return 1;
}

static int Panel_DoModal (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);

  // Derma_Message / Derma_Query / Derma_StringRequest all end with
  // Window:DoModal(), and the window is a scripted Frame.
  if (Frame *pFrame = dynamic_cast<Frame *>(pPanel))
    pFrame->DoModal();
  return 0;
}


static int Panel_HasHierarchicalFocus (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  bool bFocused = false;

  if (vgui::input() && vgui::ipanel()) {
    VPANEL hFocused = vgui::input()->GetFocus();
    const VPANEL hSelf = pPanel->GetVPanel();

    while (hFocused != 0) {
      if (hFocused == hSelf) { bFocused = true; break; }
      hFocused = vgui::ipanel()->GetParent(hFocused);
    }
  }

  lua_pushboolean(L, bFocused);
  return 1;
}

static int Panel_PaintAt (lua_State *L) {
  vgui::Panel *pPanel = luaL_checkpanel(L, 1);
  int x = luaL_checkint(L, 2);
  int y = luaL_checkint(L, 3);

  // Paint the panel as if it sat at ( x, y ), then put it back.  GMod paints
  // panels off-position for the context menu's preview swatches.
  int oldX = 0, oldY = 0;
  pPanel->GetPos(oldX, oldY);
  pPanel->SetPos(x, y);
  if (vgui::ipanel())
    vgui::ipanel()->PaintTraverse(pPanel->GetVPanel(), false, true);
  pPanel->SetPos(oldX, oldY);
  return 0;
}

static int Panel_FocusPrevious (lua_State *L) {
  luaL_checkpanel(L, 1)->RequestFocusPrev();
  return 0;
}


extern int luasrc_UTIL_JSONToTable(lua_State *L);
extern int luasrc_UTIL_TableToJSON(lua_State *L);

static std::string HL2SB_HTMLQuote(const char *text)
{
  std::string result = "\"";
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
    if (*p == '\\' || *p == '"') result += '\\';
    if (*p < 32 || *p == '<') {
      char escaped[8]; Q_snprintf(escaped, sizeof(escaped), "\\u%04x", *p);
      result += escaped;
    } else result += (char)*p;
  }
  return result + "\"";
}

#if !defined(_WIN32) && !defined(__ANDROID__)
static ConVar hl2sb_html_servo("hl2sb_html_servo", "0", FCVAR_ARCHIVE,
  "Use the experimental Servo HTML backend for new HTML panels.");
#endif
static HLSBServoRuntime *s_htmlServoRuntime = NULL;
static int s_htmlServoViews = 0;

#if HL2SB_DESKTOP_CEF
class CHL2SBLuaHTML;
static std::vector<CHL2SBLuaHTML *> s_htmlCefPanels;
static ConVar hl2sb_html_cef("hl2sb_html_cef", "1", FCVAR_ARCHIVE,
  "Use the CEF HTML backend for new HTML panels.");
static const HtmlBackendVTable *s_htmlCefAPI = NULL;
static HtmlBackend *s_htmlCefRuntime = NULL;
#if HL2SB_MAC_CEF
static constexpr size_t kHTMLCEFPathSize = PATH_MAX;
#else
static constexpr size_t kHTMLCEFPathSize = MAX_PATH;
#endif
#if defined(_WIN32)
static const char s_htmlCefBridgePath[] = "bin/chromium/html_cef.dll";
static HMODULE s_htmlCefModule = NULL;
static HMODULE s_htmlCefLibrary = NULL;
#elif HL2SB_MAC_CEF
static const char s_htmlCefBridgePath[] = "bin/chromium/libhtml_cef.dylib";
static void *s_htmlCefModule = NULL;
static bool s_htmlCefCreateAttempted = false;
#else
static const char s_htmlCefBridgePath[] = "bin/chromium/libhtml_cef.so";
static void *s_htmlCefModule = NULL;
#endif

static void HL2SB_ReleaseCEFModules()
{
  s_htmlCefAPI = NULL;
#if HL2SB_MAC_CEF
  // The browser may have installed Objective-C methods on NSApplication.
  if (s_htmlCefCreateAttempted) return;
#endif
  if (s_htmlCefModule) {
#if defined(_WIN32)
    FreeLibrary(s_htmlCefModule);
#else
    dlclose(s_htmlCefModule);
#endif
    s_htmlCefModule = NULL;
  }
#if defined(_WIN32)
  if (s_htmlCefLibrary) {
    FreeLibrary(s_htmlCefLibrary);
    s_htmlCefLibrary = NULL;
  }
#endif
}

static bool HL2SB_InitializeCEF()
{
  if (s_htmlCefRuntime) return true;
#if defined(_WIN32)
  const char helperPath[] = "bin/chromium/html_cef_helper.exe";
  const char runtimePath[] = "bin/chromium/libcef.dll";
#elif HL2SB_MAC_CEF
  // CEF initialization may only be attempted once per browser process.
  if (s_htmlCefCreateAttempted) return false;
  const char helperPath[] = "bin/chromium/HL2SB Chromium.app/Contents/Frameworks/"
    "HL2SB Chromium Helper.app/Contents/MacOS/HL2SB Chromium Helper";
#else
  const char helperPath[] = "bin/chromium/html_cef_helper";
  const char runtimePath[] = "bin/chromium/libcef.so";
#endif
  if (!filesystem->FileExists(helperPath, "BASE_PATH")) {
    Warning("CEF HTML: %s is missing.\n", helperPath);
    return false;
  }
#if defined(_WIN32)
  HMODULE loadedCEF = GetModuleHandleA("libcef.dll");
  if (loadedCEF) {
    char actual[MAX_PATH], expected[MAX_PATH], fullExpected[MAX_PATH];
    const DWORD actualLength = GetModuleFileNameA(loadedCEF, actual, sizeof(actual));
    if (!actualLength || actualLength >= sizeof(actual) ||
        !filesystem->RelativePathToFullPath(runtimePath, "BASE_PATH", expected, sizeof(expected))) {
      Warning("CEF HTML: cannot verify the loaded libcef.dll path.\n");
      return false;
    }
    const DWORD expectedLength = GetFullPathNameA(expected, sizeof(fullExpected), fullExpected, NULL);
    if (!expectedLength || expectedLength >= sizeof(fullExpected)) {
      Warning("CEF HTML: cannot verify the loaded libcef.dll path.\n");
      return false;
    }
    V_FixSlashes(actual, '/');
    V_FixSlashes(fullExpected, '/');
    if (Q_stricmp(actual, fullExpected)) {
      Warning("CEF HTML: another libcef.dll is already loaded from %s; expected %s.\n", actual, fullExpected);
      return false;
    }
  }
#endif
#if defined(__linux__)
  char runtime[MAX_PATH];
  struct stat expected;
  if (!filesystem->RelativePathToFullPath(runtimePath, "BASE_PATH", runtime, sizeof(runtime)) ||
      stat(runtime, &expected) != 0) {
    Warning("CEF HTML: %s is missing.\n", runtimePath);
    return false;
  }
#endif
  if (!s_htmlCefModule) {
    char library[kHTMLCEFPathSize];
    if (!filesystem->RelativePathToFullPath(s_htmlCefBridgePath, "BASE_PATH", library, sizeof(library)))
      return false;
#if defined(_WIN32)
    s_htmlCefModule = LoadLibraryExA(library, NULL,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!s_htmlCefModule) {
      Warning("CEF HTML: failed to load %s (Windows error %lu).\n", library, GetLastError());
      return false;
    }
    HtmlGetBackendFn getBackend = reinterpret_cast<HtmlGetBackendFn>(
      GetProcAddress(s_htmlCefModule, "hl2sb_html_get_backend"));
#else
    s_htmlCefModule = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!s_htmlCefModule) {
      Warning("CEF HTML: failed to load %s (%s).\n", library, dlerror());
      return false;
    }
#if defined(__linux__)
    // A libcef.so already loaded into this process can take precedence over
    // the bridge's $ORIGIN runpath.
    void *const cefApiHash = dlsym(s_htmlCefModule, "cef_api_hash");
    Dl_info loaded;
    struct stat actual;
    if (!cefApiHash || !dladdr(cefApiHash, &loaded) || !loaded.dli_fname ||
        stat(loaded.dli_fname, &actual) != 0 ||
        actual.st_dev != expected.st_dev || actual.st_ino != expected.st_ino) {
      Warning("CEF HTML: could not verify that the bridge loaded %s.\n", runtime);
      HL2SB_ReleaseCEFModules();
      return false;
    }
#endif
    HtmlGetBackendFn getBackend = reinterpret_cast<HtmlGetBackendFn>(
      dlsym(s_htmlCefModule, "hl2sb_html_get_backend"));
#endif
    s_htmlCefAPI = getBackend ? getBackend() : NULL;
    if (!s_htmlCefAPI || s_htmlCefAPI->abi_version != HL2SB_HTML_ABI_VERSION ||
        s_htmlCefAPI->struct_size < sizeof(HtmlBackendVTable) || !s_htmlCefAPI->create || !s_htmlCefAPI->destroy ||
        !s_htmlCefAPI->pump || !s_htmlCefAPI->view_create || !s_htmlCefAPI->view_destroy ||
        !s_htmlCefAPI->view_resize || !s_htmlCefAPI->navigate || !s_htmlCefAPI->back ||
        !s_htmlCefAPI->forward || !s_htmlCefAPI->reload || !s_htmlCefAPI->stop ||
        !s_htmlCefAPI->eval_js || !s_htmlCefAPI->register_js || !s_htmlCefAPI->reply ||
        !s_htmlCefAPI->asset_reply || !s_htmlCefAPI->poll || !s_htmlCefAPI->mouse ||
        !s_htmlCefAPI->key || !s_htmlCefAPI->ime || !s_htmlCefAPI->lock_frame ||
        !s_htmlCefAPI->unlock_frame) {
      Warning("CEF HTML: incompatible backend ABI.\n");
      HL2SB_ReleaseCEFModules();
      return false;
    }
  }
#if defined(_WIN32)
  if (!s_htmlCefLibrary) {
    char library[MAX_PATH];
    if (!filesystem->RelativePathToFullPath(runtimePath, "BASE_PATH", library, sizeof(library))) {
      Warning("CEF HTML: cannot resolve %s.\n", runtimePath);
      HL2SB_ReleaseCEFModules();
      return false;
    }
    s_htmlCefLibrary = LoadLibraryExA(library, NULL,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!s_htmlCefLibrary) {
      Warning("CEF HTML: failed to load %s (Windows error %lu).\n", library, GetLastError());
      HL2SB_ReleaseCEFModules();
      return false;
    }
  }
#endif
  char cache[kHTMLCEFPathSize], helper[kHTMLCEFPathSize];
  filesystem->CreateDirHierarchy(".cef", "MOD");
  if (!filesystem->RelativePathToFullPath(".cef", "MOD", cache, sizeof(cache))) {
    Warning("CEF HTML: cannot resolve the .cef profile directory.\n");
    HL2SB_ReleaseCEFModules();
    return false;
  }
  const char *helperArg = filesystem->RelativePathToFullPath(helperPath, "BASE_PATH", helper, sizeof(helper)) ? helper : NULL;
#if defined(__linux__) || HL2SB_MAC_CEF
  if (!helperArg || access(helperArg, X_OK) != 0) {
    Warning("CEF HTML: cannot execute %s.\n", helperPath);
    HL2SB_ReleaseCEFModules();
    return false;
  }
#endif
#if HL2SB_MAC_CEF
  s_htmlCefCreateAttempted = true;
#endif
  Msg( "Attempting to load Chromium...\n" );
  s_htmlCefRuntime = s_htmlCefAPI->create(cache, helperArg);
  if (!s_htmlCefRuntime) {
    Warning("CEF HTML: backend initialization failed.\n");
    HL2SB_ReleaseCEFModules();
  }
  return s_htmlCefRuntime != NULL;
}

static bool HL2SB_UseCEF()
{
#if defined(_WIN32)
  return hl2sb_html_cef.GetBool();
#else
  return hl2sb_html_cef.GetBool() && filesystem &&
    filesystem->FileExists(s_htmlCefBridgePath, "BASE_PATH");
#endif
}
#endif

#if !defined(_WIN32) && !defined(__ANDROID__)
static bool HL2SB_InitializeServo()
{
  if (s_htmlServoRuntime) return true;
  char path[MAX_PATH];
  if (!filesystem->RelativePathToFullPath("bin/libservo_capi.so", "MOD", path, sizeof(path)))
    return false;

  // Keep origin storage across menu restarts.
  filesystem->CreateDirHierarchy("servo_config", "MOD");
  char configDir[MAX_PATH];
  const char *config = filesystem->RelativePathToFullPath("servo_config", "MOD", configDir, sizeof(configDir))
    ? configDir : NULL;
  s_htmlServoRuntime = HLSBServoCreateRuntime(path, config);
  return s_htmlServoRuntime != NULL;
}
#endif

bool HL2SB_HasMainMenuBrowser()
{
#if defined(__ANDROID__)
  return false;
#else
#if HL2SB_DESKTOP_CEF
  if (HL2SB_UseCEF() && HL2SB_InitializeCEF())
    return true;
#endif
#if !defined(_WIN32)
  if (HL2SB_InitializeServo())
    return true;
#endif
  extern CSteamAPIContext *steamapicontext;
  return steamapicontext && steamapicontext->SteamHTMLSurface();
#endif
}

static bool HL2SB_SuppressSteamHTML(lua_State *state)
{
#if defined(__ANDROID__)
  (void)state;
  return true;
#elif defined(_WIN32)
  return state == LGameUI || HL2SB_UseCEF();
#elif HL2SB_DESKTOP_CEF
  return state == LGameUI || hl2sb_html_servo.GetBool() || HL2SB_UseCEF();
#else
  return state == LGameUI || hl2sb_html_servo.GetBool();
#endif
}

static std::string HL2SB_HTMLDataURL(const char *text)
{
  static const char hex[] = "0123456789ABCDEF";
  std::string result("data:text/html;charset=utf-8,");
  for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
    if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
        (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
      result += (char)*p;
    } else {
      result += '%'; result += hex[*p >> 4]; result += hex[*p & 15];
    }
  }
  return result;
}

static int HL2SB_AssetHex(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool HL2SB_AssetPath(const char *url, std::string &path)
{
  const char *prefix = "asset://garrysmod/";
  if (!url || Q_strnicmp(url, prefix, Q_strlen(prefix))) return false;
  path.clear();
  for (const char *p = url + Q_strlen(prefix); *p && *p != '?' && *p != '#'; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c == '%') {
      if (!p[1] || !p[2]) return false;
      const int high = HL2SB_AssetHex(p[1]), low = HL2SB_AssetHex(p[2]);
      if (high < 0 || low < 0) return false;
      c = static_cast<unsigned char>((high << 4) | low);
      p += 2;
    }
    if (c < 32 || c == 127 || c == '\\' || c == ':') return false;
    path += static_cast<char>(c);
  }
  if (path.empty() || path[0] == '/') return false;
  size_t start = 0;
  while (start < path.size()) {
    const size_t end = path.find('/', start);
    const size_t length = (end == std::string::npos ? path.size() : end) - start;
    if (!length || (length == 1 && path[start] == '.') ||
        (length == 2 && path[start] == '.' && path[start + 1] == '.')) return false;
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return path[path.size() - 1] != '/';
}

static const char *HL2SB_AssetMime(const std::string &path)
{
  const char *ext = strrchr(path.c_str(), '.');
  if (!ext) return "application/octet-stream";
  if (!Q_stricmp(ext, ".html") || !Q_stricmp(ext, ".htm")) return "text/html; charset=utf-8";
  if (!Q_stricmp(ext, ".css")) return "text/css; charset=utf-8";
  if (!Q_stricmp(ext, ".js")) return "text/javascript; charset=utf-8";
  if (!Q_stricmp(ext, ".json")) return "application/json; charset=utf-8";
  if (!Q_stricmp(ext, ".png")) return "image/png";
  if (!Q_stricmp(ext, ".jpg") || !Q_stricmp(ext, ".jpeg")) return "image/jpeg";
  if (!Q_stricmp(ext, ".gif")) return "image/gif";
  if (!Q_stricmp(ext, ".svg")) return "image/svg+xml";
  if (!Q_stricmp(ext, ".webp")) return "image/webp";
  if (!Q_stricmp(ext, ".woff")) return "font/woff";
  if (!Q_stricmp(ext, ".woff2")) return "font/woff2";
  if (!Q_stricmp(ext, ".ttf")) return "font/ttf";
  return "application/octet-stream";
}

// GMod's menu pages were written against Chromium's legacy flexbox syntax
// (display: -webkit-box and friends).  Servo implements modern flex, so
// rewrite the legacy declarations to their modern equivalents while the
// stylesheet streams past.  The mapping covers the whole dialect GMod's own
// CSS uses (34 declarations across 6 stylesheets: display, orient, direction,
// pack, align, flex); values pass through untouched, so this stays correct
// for addon pages written in the same style.  box-pack maps to
// justify-content and box-align to align-items with flex-start/flex-end for
// start/end, matching the CSS working group's own legacy-to-modern notes.
static char HL2SB_AsciiLower(char c)
{
  return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static size_t HL2SB_FindCaseInsensitive(const std::string &s, const char *needle, size_t from)
{
  const size_t needleLen = Q_strlen(needle);
  if (needleLen == 0 || s.size() < needleLen) return std::string::npos;
  for (size_t i = from; i + needleLen <= s.size(); ++i) {
    size_t j = 0;
    while (j < needleLen &&
           HL2SB_AsciiLower(s[i + j]) == HL2SB_AsciiLower(needle[j]))
      ++j;
    if (j == needleLen) return i;
  }
  return std::string::npos;
}

static void HL2SB_ReplaceAllCaseInsensitive(std::string &s, const char *from, const char *to)
{
  const size_t fromLen = Q_strlen(from);
  size_t pos = 0;
  while ((pos = HL2SB_FindCaseInsensitive(s, from, pos)) != std::string::npos) {
    s.replace(pos, fromLen, to);
    pos += Q_strlen(to);
  }
}

static std::string HL2SB_TranslateLegacyFlexCSS(const char *data, size_t length)
{
  std::string css(data, length);
  if (css.find("-webkit-box") == std::string::npos) return css;

  // direction first: "normal" is dropped entirely (it must not override the
  // flex-direction a box-orient mapping produced in the same rule); a
  // reverse + vertical pair has no occurrence in GMod's CSS and would need
  // column-reverse.
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-direction: reverse", "flex-direction: row-reverse");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-direction:reverse", "flex-direction: row-reverse");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-direction: normal", "");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-direction:normal", "");
  HL2SB_ReplaceAllCaseInsensitive(css, "display: -webkit-box", "display: flex");
  HL2SB_ReplaceAllCaseInsensitive(css, "display:-webkit-box", "display:flex");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-orient: vertical", "flex-direction: column");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-orient:vertical", "flex-direction: column");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-orient: horizontal", "flex-direction: row");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-orient:horizontal", "flex-direction: row");
  // box-flex: N passes through as flex: N (grow N, shrink 1, basis 0).
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-flex:", "flex:");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack: start", "justify-content: flex-start");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack:start", "justify-content: flex-start");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack: center", "justify-content: center");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack:center", "justify-content: center");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack: end", "justify-content: flex-end");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack:end", "justify-content: flex-end");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack: justify", "justify-content: space-between");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-pack:justify", "justify-content: space-between");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align: start", "align-items: flex-start");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align:start", "align-items: flex-start");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align: center", "align-items: center");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align:center", "align-items: center");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align: end", "align-items: flex-end");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align:end", "align-items: flex-end");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align: stretch", "align-items: stretch");
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-align: baseline", "align-items: baseline");
  // Not a layout property, but the prefixed name is the same Chromium
  // dialect and unprefixed box-shadow is the standard spelling.
  HL2SB_ReplaceAllCaseInsensitive(css, "-webkit-box-shadow:", "box-shadow:");
  return css;
}

static bool HL2SB_MapImagePath(const char *url, std::string &path)
{
  const char *prefix = "asset://mapimage/";
  if (!url || Q_strnicmp(url, prefix, Q_strlen(prefix))) return false;
  std::string name;
  for (const char *p = url + Q_strlen(prefix); *p && *p != '?' && *p != '#'; ++p) {
    unsigned char c = static_cast<unsigned char>(*p);
    if (c == '%') {
      if (!p[1] || !p[2]) return false;
      const int high = HL2SB_AssetHex(p[1]), low = HL2SB_AssetHex(p[2]);
      if (high < 0 || low < 0) return false;
      c = static_cast<unsigned char>((high << 4) | low);
      p += 2;
    }
    if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':') return false;
    name += static_cast<char>(c);
  }
  if (name.empty() || name == "." || name == ".." || name.size() > 200) return false;
  path = "maps/thumb/" + name + ".png";
  if (filesystem->FileExists(path.c_str(), "GAME")) return true;
  path = "maps/" + name + ".png";
  if (filesystem->FileExists(path.c_str(), "GAME")) return true;
  path = "maps/thumb/noicon.png";
  return filesystem->FileExists(path.c_str(), "GAME");
}

static const char *HL2SB_HTMLKey(KeyCode code)
{
  switch (code) {
    case KEY_ENTER: return "Enter";
    case KEY_PAD_ENTER: return "Enter";
    case KEY_BACKSPACE: return "Backspace";
    case KEY_DELETE: return "Delete";
    case KEY_TAB: return "Tab";
    case KEY_ESCAPE: return "Escape";
    case KEY_UP: return "ArrowUp";
    case KEY_DOWN: return "ArrowDown";
    case KEY_LEFT: return "ArrowLeft";
    case KEY_RIGHT: return "ArrowRight";
    case KEY_HOME: return "Home";
    case KEY_END: return "End";
    case KEY_PAGEUP: return "PageUp";
    case KEY_PAGEDOWN: return "PageDown";
    default: return NULL;
  }
}

static int HL2SB_HTMLMouseButton(MouseCode code)
{
  switch (code) {
    case MOUSE_LEFT: return 0;
    case MOUSE_MIDDLE: return 1;
    case MOUSE_RIGHT: return 2;
    case MOUSE_4: return 3;
    case MOUSE_5: return 4;
    default: return -1;
  }
}

#if HL2SB_DESKTOP_CEF
// Chromium uses Windows virtual key codes in this CEF field on every platform.
static int HL2SB_HTMLVirtualKey(KeyCode code)
{
  if (code >= KEY_A && code <= KEY_Z) return 'A' + code - KEY_A;
  if (code >= KEY_0 && code <= KEY_9) return '0' + code - KEY_0;
  if (code >= KEY_PAD_0 && code <= KEY_PAD_9) return 0x60 + code - KEY_PAD_0;
  if (code >= KEY_F1 && code <= KEY_F12) return 0x70 + code - KEY_F1;
  switch (code) {
    case KEY_ENTER: case KEY_PAD_ENTER: return 0x0d;
    case KEY_BACKSPACE: return 0x08; case KEY_DELETE: return 0x2e;
    case KEY_TAB: return 0x09; case KEY_ESCAPE: return 0x1b;
    case KEY_SPACE: return 0x20; case KEY_INSERT: return 0x2d;
    case KEY_UP: return 0x26; case KEY_DOWN: return 0x28;
    case KEY_LEFT: return 0x25; case KEY_RIGHT: return 0x27;
    case KEY_HOME: return 0x24; case KEY_END: return 0x23;
    case KEY_PAGEUP: return 0x21; case KEY_PAGEDOWN: return 0x22;
    case KEY_LSHIFT: return 0xa0; case KEY_RSHIFT: return 0xa1;
    case KEY_LCONTROL: return 0xa2; case KEY_RCONTROL: return 0xa3;
    case KEY_LALT: return 0xa4; case KEY_RALT: return 0xa5;
#if HL2SB_MAC_CEF
    case KEY_LWIN: return 0x5b; case KEY_RWIN: return 0x5c;
#endif
    case KEY_CAPSLOCK: return 0x14; case KEY_NUMLOCK: return 0x90;
    case KEY_SCROLLLOCK: return 0x91; case KEY_BREAK: return 0x13;
    case KEY_PAD_DIVIDE: return 0x6f; case KEY_PAD_MULTIPLY: return 0x6a;
    case KEY_PAD_MINUS: return 0x6d; case KEY_PAD_PLUS: return 0x6b;
    case KEY_PAD_DECIMAL: return 0x6e;
    case KEY_LBRACKET: return 0xdb; case KEY_RBRACKET: return 0xdd;
    case KEY_SEMICOLON: return 0xba; case KEY_APOSTROPHE: return 0xde;
    case KEY_BACKQUOTE: return 0xc0; case KEY_COMMA: return 0xbc;
    case KEY_PERIOD: return 0xbe; case KEY_SLASH: return 0xbf;
    case KEY_BACKSLASH: return 0xdc; case KEY_MINUS: return 0xbd;
    case KEY_EQUAL: return 0xbb;
    default: return 0;
  }
}

static int HL2SB_HTMLNativeKey(int key)
{
#if defined(_WIN32)
  return MapVirtualKeyA(key, MAPVK_VK_TO_VSC);
#else
  (void)key;
  return 0;
#endif
}

static uint32_t HL2SB_HTMLModifiers()
{
  if (!vgui::input()) return 0;
  uint32_t mods = 0;
  if (vgui::input()->IsKeyDown(KEY_LSHIFT) || vgui::input()->IsKeyDown(KEY_RSHIFT)) mods |= 1u << 1;
  if (vgui::input()->IsKeyDown(KEY_LCONTROL) || vgui::input()->IsKeyDown(KEY_RCONTROL)) mods |= 1u << 2;
  if (vgui::input()->IsKeyDown(KEY_LALT) || vgui::input()->IsKeyDown(KEY_RALT)) mods |= 1u << 3;
#if HL2SB_MAC_CEF
  if (vgui::input()->IsKeyDown(KEY_LWIN) || vgui::input()->IsKeyDown(KEY_RWIN)) mods |= HTML_MOD_COMMAND;
#endif
  if (vgui::input()->IsMouseDown(MOUSE_LEFT)) mods |= 1u << 4;
  if (vgui::input()->IsMouseDown(MOUSE_MIDDLE)) mods |= 1u << 5;
  if (vgui::input()->IsMouseDown(MOUSE_RIGHT)) mods |= 1u << 6;
  return mods;
}
#endif

class CHL2SBLuaHTML : public vgui::HTML
{
  DECLARE_CLASS_SIMPLE(CHL2SBLuaHTML, HTML);
public:
  lua_State *m_lua_State;
  int m_nTableReference;
  bool m_loading;
  std::vector<std::string> m_bridges;
  std::string m_tempFile;
  HLSBServoView *m_servo;
#if HL2SB_DESKTOP_CEF
  HtmlView *m_cef;
  bool m_cefDocumentReady = false;
  bool m_cefDoubleClick[3];
  std::vector<std::pair<std::string, std::string> > m_cefCallbacks;
#endif
  bool m_openLinksExternally = false;
  bool m_creditsMode = false;
  int m_servoTexture;
  uint64_t m_servoSequence;
  std::vector<unsigned char> m_servoPixels;
  std::string m_servoURL;
  int m_servoMouseX, m_servoMouseY;
  HLSBServoIMEMenu m_servoIME;
  bool m_servoComposing;
  std::wstring m_servoIMECommit;
  wchar_t m_servoHighSurrogate;

  CHL2SBLuaHTML(Panel *parent, const char *name, lua_State *state)
    : HTML(parent, name, true, false, HL2SB_SuppressSteamHTML(state)), m_lua_State(state), m_loading(true),
      m_servo(NULL),
#if HL2SB_DESKTOP_CEF
      m_cef(NULL), m_cefDoubleClick(),
#endif
      m_servoTexture(0), m_servoSequence(0), m_servoMouseX(0), m_servoMouseY(0),
      m_servoIME(this), m_servoComposing(false), m_servoHighSurrogate(0)
  {
    luaPushPanelRefTable(state, this, true);
    m_nTableReference = luaL_ref(state, LUA_REGISTRYINDEX);
    HL2SB_LuaPanelTrack(this, state);
#if HL2SB_DESKTOP_CEF
    if (HL2SB_UseCEF()) {
      if (HL2SB_InitializeCEF()) m_cef = s_htmlCefAPI->view_create(s_htmlCefRuntime, 1, 1);
      if (m_cef) {
        s_htmlCefPanels.push_back(this);
        SetMouseInputEnabled(true);
        SetKeyBoardInputEnabled(true);
        return;
      }
      Warning("CEF HTML backend unavailable; using the existing HTML backend.\n");
    }
#endif
#if defined(_WIN32)
    if (state == LGameUI || HL2SB_UseCEF()) {
      InitializeSteamBackend();
    }
#elif !defined(__ANDROID__)
    if (state == LGameUI || hl2sb_html_servo.GetBool()) {
      if (HL2SB_InitializeServo()) m_servo = HLSBServoCreateView(s_htmlServoRuntime, 1, 1);
      if (m_servo) { ++s_htmlServoViews; SetMouseInputEnabled(true); SetKeyBoardInputEnabled(true); }
      else {
        Warning("Servo HTML backend unavailable; using the existing HTML backend.\n");
        InitializeSteamBackend();
      }
    }
#if HL2SB_DESKTOP_CEF
    else if (HL2SB_UseCEF()) {
      InitializeSteamBackend();
    }
#endif
#endif
  }

  virtual ~CHL2SBLuaHTML()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      for (size_t i = 0; i < s_htmlCefPanels.size(); ++i) {
        if (s_htmlCefPanels[i] == this) { s_htmlCefPanels.erase(s_htmlCefPanels.begin() + i); break; }
      }
      s_htmlCefAPI->view_destroy(m_cef);
      m_cef = NULL;
    }
#endif
    if (m_servoTexture && surface()) surface()->DeleteTextureByID(m_servoTexture);
    if (m_servo) {
      HLSBServoDestroyView(m_servo);
      --s_htmlServoViews;
    }
    HL2SB_LuaPanelUntrack(this);
    if (Live()) luaDropPanelRefTable(m_lua_State, this);
    HL2SB_LuaPanelUnref(m_lua_State, m_nTableReference);
    if (!m_tempFile.empty()) filesystem->RemoveFile(m_tempFile.c_str(), "DEFAULT_WRITE_PATH");
  }

  bool Live() const { return m_lua_State && (m_lua_State == ::L || m_lua_State == LGameUI); }

  std::string BridgeScript() const
  {
    std::string script =
      "window.IN_ENGINE=true;window.__hl2sbHTMLCallbacks=window.__hl2sbHTMLCallbacks||{};"
      "window.__hl2sbHTMLNext=window.__hl2sbHTMLNext||0;"
      "window.__hl2sbHTMLReply=function(id,args){var cb=window.__hl2sbHTMLCallbacks[id];"
      "delete window.__hl2sbHTMLCallbacks[id];if(cb)cb.apply(null,args||[]);};"
      // GMod injects the same shim into every CEF page: its embedded
      // browser has no WebSocket, so pages feature-detect and degrade.
      // Servo does have one, but GMod web content is written against the
      // shim, so keep the reference behavior.
      "window.WebSocket=undefined;";
    for (size_t i = 0; i < m_bridges.size(); ++i) script += m_bridges[i];
    return script;
  }

  void AddObject(const char *name)
  {
    std::string key = HL2SB_HTMLQuote(name);
    std::string script = "window[" + key + "]=window[" + key + "]||{};";
    m_bridges.push_back(script);
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      if (!m_loading) s_htmlCefAPI->eval_js(m_cef, script.c_str());
      return;
    }
#endif
    if (m_servo && !HLSBServoSetDocumentScript(m_servo, BridgeScript().c_str()))
      Warning("Servo HTML failed to register the document script.\n");
    if (!m_loading) RunJavascript(script.c_str());
  }

  void AddCallback(const char *object, const char *function)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      const std::pair<std::string, std::string> callback(object, function);
      bool exists = false;
      for (size_t i = 0; i < m_cefCallbacks.size(); ++i)
        if (m_cefCallbacks[i] == callback) { exists = true; break; }
      if (!exists) m_cefCallbacks.push_back(callback);
      s_htmlCefAPI->register_js(m_cef, object, function);
      return;
    }
#endif
    if (m_servo) {
      const std::string obj = HL2SB_HTMLQuote(object);
      const std::string fn = HL2SB_HTMLQuote(function);
      // Registered functions call the host through the native
      // window.hl2sbBridge channel: the JSON payload rides the embedder
      // message queue in submission order, and the reply resolves the
      // page-side promise. The promise closure pairs the reply with its
      // callback - like CEF's frame-scoped callback tasks, a navigation
      // drops the pending reply and the closure never resumes.
      std::string script = "window[" + obj + "]=window[" + obj + "]||{};window[" + obj + "][" + fn + "]=function(){"
        "var a=Array.prototype.slice.call(arguments),cb=null;"
        "if(typeof a[a.length-1]==='function')cb=a.pop();"
        "if(!window.hl2sbBridge)return;"
        "window.hl2sbBridge(JSON.stringify([" + obj + "," + fn + ",a]))"
        ".then(function(t){if(!cb)return;var v;try{v=JSON.parse(t);}catch(e){return;}"
        "if(Object.prototype.toString.call(v)==='[object Array]')cb.apply(null,v);})"
        ".catch(function(){});};";
      m_bridges.push_back(script);
      if (!HLSBServoSetDocumentScript(m_servo, BridgeScript().c_str()))
        Warning("Servo HTML failed to register the document script.\n");
      if (!m_loading) RunJavascript(script.c_str());
      return;
    }
    std::string script = "window[" + HL2SB_HTMLQuote(object) + "][" + HL2SB_HTMLQuote(function) + "]=function(){"
      "var args=Array.prototype.slice.call(arguments),cb=null;"
      "if(typeof args[args.length-1]==='function')cb=args.pop();"
      "var id=++window.__hl2sbHTMLNext;if(cb)window.__hl2sbHTMLCallbacks[id]=cb;"
      "var f=document.createElement('iframe');f.style.display='none';"
      "f.src='https://hl2sb.invalid/?'+encodeURIComponent(JSON.stringify([" +
      HL2SB_HTMLQuote(object) + "," + HL2SB_HTMLQuote(function) + ",id,args]));"
      "document.documentElement.appendChild(f);setTimeout(function(){f.remove();},1000);};";
    m_bridges.push_back(script);
    if (!m_loading) RunJavascript(script.c_str());
  }

  virtual bool OnStartRequest(const char *url, const char *target, const char *post, bool redirect)
  {
    const char *prefix = "https://hl2sb.invalid/?";
    if (!Q_strnicmp(url, prefix, Q_strlen(prefix))) {
      std::string data;
      for (const char *p = url + Q_strlen(prefix); *p; ++p) {
        if (*p == '%' && p[1] && p[2]) {
          char hex[3] = {p[1], p[2], 0};
          data += (char)strtol(hex, NULL, 16); p += 2;
        } else data += *p;
      }
      if (Live()) {
        lua_State *state = m_lua_State;
        int top = lua_gettop(state);
        lua_checkstack(state, 32);
        lua_pushcfunction(state, luasrc_UTIL_JSONToTable);
        lua_pushlstring(state, data.data(), data.size());
        if (lua_pcall(state, 1, 1, 0) == LUA_OK && lua_istable(state, -1)) {
          int message = lua_gettop(state);
          lua_rawgeti(state, message, 3); int id = lua_tointeger(state, -1); lua_pop(state, 1);
          lua_getref(state, m_nTableReference); lua_getfield(state, -1, "OnCallback"); lua_remove(state, -2);
          if (lua_isfunction(state, -1)) {
            lua_pushpanel(state, this);
            lua_rawgeti(state, message, 1); lua_rawgeti(state, message, 2); lua_rawgeti(state, message, 4);
            int first = lua_gettop(state) - 4;
            if (lua_pcall(state, 4, LUA_MULTRET, 0) == LUA_OK) {
              lua_checkstack(state, 16);
              int count = lua_gettop(state) - first + 1;
              lua_newtable(state);
              for (int i = 0; i < count; ++i) { lua_pushvalue(state, first + i); lua_rawseti(state, -2, i + 1); }
              lua_pushcfunction(state, luasrc_UTIL_TableToJSON); lua_insert(state, -2);
              if (lua_pcall(state, 1, 1, 0) == LUA_OK && lua_isstring(state, -1)) {
                char call[64]; Q_snprintf(call, sizeof(call), "window.__hl2sbHTMLReply(%d,", id);
                std::string reply = std::string(call) + lua_tostring(state, -1) + ");";
                RunJavascript(reply.c_str());
              }
            } else luasrc_LuaWarnMsgF("HTML callback: %s\n", lua_tostring(state, -1));
          }
        }
        lua_settop(state, top);
      }
      return false;
    }
    return BaseClass::OnStartRequest(url, target, post, redirect);
  }

  virtual void OnFinishRequest(const char *url, const char *title, const CUtlMap<CUtlString, CUtlString> &headers)
  {
    m_loading = false;
    RunJavascript(BridgeScript().c_str());
    BEGIN_LUA_CALL_PANEL_METHOD("OnFinishLoadingDocument");
      lua_pushstring(m_lua_State, url);
    END_LUA_CALL_PANEL_METHOD(1, 0);
    BEGIN_LUA_CALL_PANEL_METHOD("OnDocumentReady");
      lua_pushstring(m_lua_State, url);
    END_LUA_CALL_PANEL_METHOD(1, 0);
  }

#if HL2SB_DESKTOP_CEF
  static const char *CreditsURL() { return "asset://credits/CREDITS.html"; }
  static const char *CreditsFile() { return "bin/chromium/CREDITS.html"; }
  static bool IsChromeCreditsURL(const char *url)
  {
    return url && (!Q_stricmp(url, "chrome://credits/") || !Q_stricmp(url, "chrome://credits") ||
                   !Q_stricmp(url, CreditsURL()));
  }
  static bool IsWebURL(const char *url)
  {
    return url && (!Q_strnicmp(url, "https://", 8) || !Q_strnicmp(url, "http://", 7));
  }
  static void ApplyCreditsStyleAndLinks(HtmlView *cef, bool isCredits, bool openLinksExternally)
  {
    if (!cef) return;
    if (isCredits) {
      s_htmlCefAPI->eval_js(cef,
        "const style=document.createElement('style');"
        "style.textContent=`html,body{background:#fff;color:#000;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;font-size:13px;margin:16px 20px}"
        "a{color:#0000ee;text-decoration:underline;cursor:pointer}"
        ".page-title{font-size:22px;font-weight:bold}"
        "#print-link{float:right;font-size:12px;margin-left:12px}"
        "[hidden]{display:none!important}"
        ".show-all{float:right;color:#0000ee;text-decoration:underline;cursor:pointer}"
        ".open-sourced{margin:12px 0 16px 0}"
        ".product{background:#eff3ff;border-radius:4px;padding:6px 10px;margin:5px 0;overflow:auto}"
        ".product .title{font-weight:bold}"
        ".product .homepage,.product .show{float:right;color:#0000ee;text-decoration:underline;cursor:pointer;margin-left:10px}"
        ".product .homepage:before{content:'- ';color:#000;text-decoration:none;display:inline-block;margin-right:4px}"
        ".show:after{content:'show license'}"
        ".show-all:after{content:'Show all licenses'}"
        ".show:has(:checked):after{content:'hide license'}"
        ".show-all:has(:checked):after{content:'Hide all licenses'}"
        ".license{display:none;clear:both;padding-top:6px}"
        ".show:has(:checked)+.license,body:has(.show-all :checked) .license{display:block}"
        "pre{white-space:pre-wrap;overflow-wrap:anywhere;background:#f8f9fa;padding:8px;border:1px solid #d0d7de;margin:4px 0 0 0;font-size:12px}`;"
        "document.head.appendChild(style);");
    }
    if (isCredits || openLinksExternally) {
      s_htmlCefAPI->eval_js(cef,
        "if(!window.__opgmExternalLinksWired){window.__opgmExternalLinksWired=true;"
        "document.addEventListener('click',e=>{const a=e.target.closest('a');"
        "if(e.isTrusted&&a&&/^https?:$/.test(a.protocol)){e.preventDefault();console.log('hl2sb-ext-link:'+a.href);}});}");
    }
  }

  virtual bool HandlePrivateCEFEvent(const HtmlEvent &) { return false; }

  virtual void UploadCEFFrame(const HtmlFrame &frame)
  {
    m_servoPixels.resize(static_cast<size_t>(frame.width) * frame.height * 4);
    for (uint32_t y = 0; y < frame.height; ++y) {
      const uint8_t *src = frame.pixels + static_cast<size_t>(y) * frame.stride;
      uint8_t *dst = &m_servoPixels[static_cast<size_t>(y) * frame.width * 4];
      for (uint32_t x = 0; x < frame.width; ++x) {
        dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3];
        src += 4; dst += 4;
      }
    }
    if (!m_servoTexture) m_servoTexture = surface()->CreateNewTextureID(true);
    surface()->DrawSetTextureRGBA(m_servoTexture, &m_servoPixels[0], frame.width, frame.height, 1, true);
  }
#endif

  virtual void OnThink()
  {
    BaseClass::OnThink();
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      int wide, tall; GetSize(wide, tall);
      if (wide > 0 && tall > 0) s_htmlCefAPI->view_resize(m_cef, wide, tall);
      s_htmlCefAPI->pump(s_htmlCefRuntime);
      HtmlEvent event;
      while (m_cef && s_htmlCefAPI->poll(m_cef, &event)) {
        if (HandlePrivateCEFEvent(event)) continue;
        const char *value = event.a ? event.a : "";
        if (event.type == HTML_EVENT_ASSET_REQUEST) {
          if (m_creditsMode && !Q_stricmp(value, CreditsURL())) {
            CUtlBuffer bytes;
            const bool found = filesystem->ReadFile(CreditsFile(), "BASE_PATH", bytes);
            s_htmlCefAPI->asset_reply(m_cef, event.id, found ? 200 : 404,
              found ? "text/html; charset=utf-8" : "text/plain",
              found ? static_cast<const uint8_t *>(bytes.Base()) : NULL,
              found ? bytes.TellPut() : 0);
            continue;
          }
          std::string path;
          CUtlBuffer contents;
          const bool found = (HL2SB_AssetPath(value, path) || HL2SB_MapImagePath(value, path)) &&
            filesystem->FileExists(path.c_str(), "GAME") &&
            filesystem->Size(path.c_str(), "GAME") <= 32u * 1024u * 1024u &&
            filesystem->ReadFile(path.c_str(), "GAME", contents);
          s_htmlCefAPI->asset_reply(m_cef, event.id, found ? 200 : 404,
            found ? HL2SB_AssetMime(path) : "text/plain",
            found ? static_cast<const uint8_t *>(contents.Base()) : NULL,
            found ? contents.TellPut() : 0);
        } else if (event.type == HTML_EVENT_JS_CALL) {
          const std::string reply = Live() ? ServoBridgeReply(value) : std::string("[]");
          s_htmlCefAPI->reply(m_cef, event.id, reply.c_str());
        } else if (event.type == HTML_EVENT_CONSOLE) {
          if ((m_creditsMode || m_openLinksExternally) && !Q_strncmp(value, "hl2sb-ext-link:", 15) &&
              IsWebURL(value + 15)) {
            vgui::system()->ShellExecute("open", value + 15);
            continue;
          }
          // RUNLUA is dispatched without source details so the original DHTML
          // ConsoleMessage handler can apply its SetAllowLua check.
          const bool runLua = !Q_strncmp(value, "RUNLUA:", 7);
          BEGIN_LUA_CALL_PANEL_METHOD("ConsoleMessage");
            lua_pushstring(m_lua_State, value);
            if (!runLua) {
              lua_pushstring(m_lua_State, event.b ? event.b : "");
              lua_pushinteger(m_lua_State, static_cast<int32_t>(event.id));
              const char *severity = event.code == 1 ? "debug" :
                                     event.code == 3 ? "warn" :
                                     event.code == 4 ? "error" : "log";
              lua_pushstring(m_lua_State, severity);
            }
          END_LUA_CALL_PANEL_METHOD(runLua ? 1 : 4, 0);
        } else if (event.type == HTML_EVENT_LOAD_START) {
          m_loading = true;
          m_cefDocumentReady = false;
          m_servoURL = value;
          BEGIN_LUA_CALL_PANEL_METHOD("OnBeginLoadingDocument");
            lua_pushstring(m_lua_State, value);
          END_LUA_CALL_PANEL_METHOD(1, 0);
        } else if (event.type == HTML_EVENT_DOCUMENT_READY) {
          m_cefDocumentReady = true;
          for (size_t i = 0; i < m_cefCallbacks.size(); ++i)
            s_htmlCefAPI->register_js(m_cef, m_cefCallbacks[i].first.c_str(), m_cefCallbacks[i].second.c_str());
          ApplyCreditsStyleAndLinks(m_cef, m_creditsMode && !Q_stricmp(value, CreditsURL()), m_openLinksExternally);
          BEGIN_LUA_CALL_PANEL_METHOD("OnDocumentReady");
            lua_pushstring(m_lua_State, value);
          END_LUA_CALL_PANEL_METHOD(1, 0);
        } else if (event.type == HTML_EVENT_LOAD_END) {
          m_loading = false;
          BEGIN_LUA_CALL_PANEL_METHOD("OnFinishLoadingDocument");
            lua_pushstring(m_lua_State, value);
          END_LUA_CALL_PANEL_METHOD(1, 0);
        } else if (event.type == HTML_EVENT_LOAD_ERROR) {
          m_loading = false;
          Warning("CEF HTML: failed to load %s (%d).\n", value, event.code);
        } else if (event.type == HTML_EVENT_TITLE) {
          OnSetHTMLTitle(value);
        } else if (event.type == HTML_EVENT_ADDRESS_CHANGED) {
          const vgui::HPanel panelHandle = vgui::ivgui()->PanelToHandle(GetVPanel());
          PHandle callbackPanel;
          callbackPanel.Set(this);
          s_htmlAddressCallbacks.push_back(callbackPanel);
          OnURLChanged(value, "", false);
          s_htmlAddressCallbacks.pop_back();
          // DeletePanel may synchronously destroy this panel inside the Lua hook.
          if (!vgui::ivgui()->HandleToPanel(panelHandle)) return;
          // A deferred deletion of this panel or an ancestor makes further
          // callbacks pointless while the queued VGUI deletion is pending.
          for (Panel *active = this; active; active = active->GetParent())
            if (active->IsMarkedForDeletion()) return;
        } else if (event.type == HTML_EVENT_NAV_REQUEST) {
          if (m_creditsMode) {
            const bool allowCredits = !Q_stricmp(value, CreditsURL());
            if (!allowCredits && m_openLinksExternally && IsWebURL(value))
              vgui::system()->ShellExecute("open", value);
            s_htmlCefAPI->reply(m_cef, event.id, allowCredits ? "true" : "false");
            continue;
          }
          std::string assetPath;
          const bool allowed = !Q_stricmp(value, "about:blank") ||
            !Q_strnicmp(value, "http://", 7) || !Q_strnicmp(value, "https://", 8) ||
            HL2SB_AssetPath(value, assetPath) || HL2SB_MapImagePath(value, assetPath);
          s_htmlCefAPI->reply(m_cef, event.id, allowed ? "true" : "false");
        }
      }
      HtmlFrame frame = {};
      if (s_htmlCefAPI->lock_frame(m_cef, &frame)) {
        if (frame.pixels && frame.width && frame.height && frame.sequence != m_servoSequence &&
            frame.width <= 16384 && frame.height <= 16384 && frame.stride >= frame.width * 4) {
          UploadCEFFrame(frame);
          m_servoSequence = frame.sequence;
          Repaint();
        }
        s_htmlCefAPI->unlock_frame(m_cef);
      }
    }
#endif
    if (m_servo) {
      int wide, tall; GetSize(wide, tall);
      if (wide > 0 && tall > 0) HLSBServoResize(m_servo, wide, tall);
      HLSBServoPump(s_htmlServoRuntime);
      uint64_t assetRequest = 0;
      char assetURL[8192];
      while (HLSBServoPopAssetEvent(m_servo, &assetRequest, assetURL, sizeof(assetURL))) {
        std::string path;
        CUtlBuffer contents;
        const bool found = (HL2SB_AssetPath(assetURL, path) || HL2SB_MapImagePath(assetURL, path)) &&
          filesystem->FileExists(path.c_str(), "GAME") &&
          filesystem->Size(path.c_str(), "GAME") <= 32u * 1024u * 1024u &&
          filesystem->ReadFile(path.c_str(), "GAME", contents);
        if (found) {
          const char *mime = HL2SB_AssetMime(path);
          if (!Q_stricmp(mime, "text/css; charset=utf-8")) {
            const std::string css = HL2SB_TranslateLegacyFlexCSS(
                static_cast<const char *>(contents.Base()), contents.TellPut());
            if (!HLSBServoAssetReply(m_servo, assetRequest, 200, mime,
                                     reinterpret_cast<const uint8_t *>(css.data()), css.size()))
              HLSBServoAssetReply(m_servo, assetRequest, 404, "text/plain", NULL, 0);
          } else if (!HLSBServoAssetReply(m_servo, assetRequest, 200, mime,
                                   static_cast<const uint8_t *>(contents.Base()), contents.TellPut()))
            HLSBServoAssetReply(m_servo, assetRequest, 404, "text/plain", NULL, 0);
        } else {
          HLSBServoAssetReply(m_servo, assetRequest, 404, "text/plain", NULL, 0);
        }
      }
      // JS-Lua bridge requests, issued through the native window.hl2sbBridge
      // channel: payloads arrive in submission order and each reply resolves
      // the page-side promise; a navigation drops the reply the same way a
      // frame-scoped callback dies with its frame.
      uint64_t hl2sbRequest = 0;
      char hl2sbPayload[65536];
      while (m_servo && HLSBServoPopHL2SBEvent(m_servo, &hl2sbRequest, hl2sbPayload, sizeof(hl2sbPayload))) {
        std::string reply = Live() ? ServoBridgeReply(hl2sbPayload) : std::string("[]");
        if (!HLSBServoHL2SBReply(m_servo, hl2sbRequest, reply.c_str()))
          HLSBServoHL2SBReply(m_servo, hl2sbRequest, "[]");
      }
      char consoleMsg[16384];
      while (m_servo && HLSBServoPopConsoleEvent(m_servo, consoleMsg, sizeof(consoleMsg))) {
        BEGIN_LUA_CALL_PANEL_METHOD("ConsoleMessage");
          lua_pushstring(m_lua_State, consoleMsg);
        END_LUA_CALL_PANEL_METHOD(1, 0);
      }
      int status;
      while (HLSBServoPopLoadEvent(m_servo, &status)) {
        if (status == 1) {
          BEGIN_LUA_CALL_PANEL_METHOD("OnDocumentReady");
            lua_pushstring(m_lua_State, m_servoURL.c_str());
          END_LUA_CALL_PANEL_METHOD(1, 0);
        } else if (status == 2) {
          m_loading = false;
          RunJavascript(BridgeScript().c_str());
          BEGIN_LUA_CALL_PANEL_METHOD("OnFinishLoadingDocument");
            lua_pushstring(m_lua_State, m_servoURL.c_str());
          END_LUA_CALL_PANEL_METHOD(1, 0);
        } else if (status == 3) m_loading = false;
      }
      uint32_t width = 0, height = 0; uint64_t sequence = 0;
      size_t bytes = HLSBServoCopyFrame(m_servo, NULL, 0, &width, &height, &sequence);
      if (bytes && sequence != m_servoSequence) {
        m_servoPixels.resize(bytes);
        if (HLSBServoCopyFrame(m_servo, &m_servoPixels[0], bytes, &width, &height, &sequence) == bytes) {
          if (!m_servoTexture) m_servoTexture = surface()->CreateNewTextureID(true);
          surface()->DrawSetTextureRGBA(m_servoTexture, &m_servoPixels[0], width, height, 1, true);
          m_servoSequence = sequence;
          Repaint();
        }
      }
    }
    BEGIN_LUA_CALL_PANEL_METHOD("Think");
    END_LUA_CALL_PANEL_METHOD(0, 0);
  }

  std::string ServoBridgeReply(const char *message)
  {
    if (!Live()) return "[]";
    lua_State *state = m_lua_State;
    const int top = lua_gettop(state);
    std::string result("[]");
    lua_checkstack(state, 32);
    lua_pushcfunction(state, luasrc_UTIL_JSONToTable);
    lua_pushstring(state, message);
    if (lua_pcall(state, 1, 1, 0) == LUA_OK && lua_istable(state, -1)) {
      const int args = lua_gettop(state);
      lua_getref(state, m_nTableReference);
      lua_getfield(state, -1, "OnCallback");
      lua_remove(state, -2);
      if (lua_isfunction(state, -1)) {
        lua_pushpanel(state, this);
        lua_rawgeti(state, args, 1);
        lua_rawgeti(state, args, 2);
        lua_rawgeti(state, args, 3);
        if (lua_pcall(state, 4, LUA_MULTRET, 0) == LUA_OK) {
          const int count = lua_gettop(state) - args;
          lua_newtable(state);
          for (int i = 0; i < count; ++i) { lua_pushvalue(state, args + i + 1); lua_rawseti(state, -2, i + 1); }
          if (count > 0) {
            lua_pushcfunction(state, luasrc_UTIL_TableToJSON);
            lua_insert(state, -2);
            if (lua_pcall(state, 1, 1, 0) == LUA_OK && lua_isstring(state, -1)) result = lua_tostring(state, -1);
          }
        } else {
          luasrc_LuaWarnMsgF("HTML callback: %s\n", lua_tostring(state, -1));
        }
      }
    }
    lua_settop(state, top);
    return result;
  }

  virtual void Paint()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      if (!m_servoTexture) return;
      int wide, tall; GetSize(wide, tall);
      surface()->DrawSetColor(255, 255, 255, 255);
      surface()->DrawSetTexture(m_servoTexture);
      surface()->DrawTexturedRect(0, 0, wide, tall);
      return;
    }
#endif
    if (!m_servo) { BaseClass::Paint(); return; }
    if (!m_servoTexture) return;
    int wide, tall; GetSize(wide, tall);
    surface()->DrawSetColor(255, 255, 255, 255);
    surface()->DrawSetTexture(m_servoTexture);
    surface()->DrawTexturedRect(0, 0, wide, tall);
  }

  virtual void RunJavascript(const char *script)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { s_htmlCefAPI->eval_js(m_cef, script); return; }
#endif
    if (!m_servo) { BaseClass::RunJavascript(script); return; }
    if (!HLSBServoEvalJS(m_servo, script)) Warning("Servo HTML JavaScript interface unavailable.\n");
  }

  virtual bool Refresh()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { s_htmlCefAPI->reload(m_cef); return true; }
#endif
    return m_servo ? HLSBServoReload(m_servo) : BaseClass::Refresh();
  }

  virtual bool StopLoading()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { s_htmlCefAPI->stop(m_cef); return true; }
#endif
    return BaseClass::StopLoading();
  }

  virtual void GoBack()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { s_htmlCefAPI->back(m_cef); return; }
#endif
    if (m_servo) HLSBServoBack(m_servo); else BaseClass::GoBack();
  }

  virtual void GoForward()
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { s_htmlCefAPI->forward(m_cef); return; }
#endif
    if (m_servo) HLSBServoForward(m_servo); else BaseClass::GoForward();
  }

  virtual void OnCursorMoved(int x, int y)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      m_servoMouseX = x; m_servoMouseY = y;
      s_htmlCefAPI->mouse(m_cef, 0, x, y, 0, HL2SB_HTMLModifiers(), 0, 0);
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnCursorMoved(x, y); return; }
    m_servoMouseX = x; m_servoMouseY = y;
    HLSBServoMouseMove(m_servo, (float)x, (float)y);
  }

#if HL2SB_DESKTOP_CEF
  void CefMousePressed(MouseCode code, bool doubleClick)
  {
    const int button = HL2SB_HTMLMouseButton(code);
    if (button >= 0 && button < ARRAYSIZE(m_cefDoubleClick)) {
      m_cefDoubleClick[button] = doubleClick;
      s_htmlCefAPI->mouse(m_cef, 1, m_servoMouseX, m_servoMouseY, button,
                          HL2SB_HTMLModifiers(), doubleClick ? 2 : 1, 0);
    }
    RequestFocus();
  }
#endif

  virtual void OnMousePressed(MouseCode code)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { CefMousePressed(code, false); return; }
#endif
    if (!m_servo) { BaseClass::OnMousePressed(code); return; }
    int button = HL2SB_HTMLMouseButton(code);
    if (button >= 0) HLSBServoMouseButton(m_servo, (float)m_servoMouseX, (float)m_servoMouseY, button, true);
    RequestFocus();
  }

  virtual void OnMouseDoublePressed(MouseCode code)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) { CefMousePressed(code, true); return; }
#endif
    if (!m_servo) { BaseClass::OnMouseDoublePressed(code); return; }
    OnMousePressed(code);
  }

  virtual void OnMouseReleased(MouseCode code)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      const int button = HL2SB_HTMLMouseButton(code);
      if (button >= 0 && button < ARRAYSIZE(m_cefDoubleClick)) {
        const int clickCount = m_cefDoubleClick[button] ? 2 : 1;
        m_cefDoubleClick[button] = false;
        s_htmlCefAPI->mouse(m_cef, 2, m_servoMouseX, m_servoMouseY, button,
                            HL2SB_HTMLModifiers(), clickCount, 0);
      }
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnMouseReleased(code); return; }
    int button = HL2SB_HTMLMouseButton(code);
    if (button >= 0) HLSBServoMouseButton(m_servo, (float)m_servoMouseX, (float)m_servoMouseY, button, false);
  }

  virtual void OnMouseWheeled(int delta)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      s_htmlCefAPI->mouse(m_cef, 3, m_servoMouseX, m_servoMouseY, 0, HL2SB_HTMLModifiers(), 0, delta * 120);
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnMouseWheeled(delta); return; }
    HLSBServoMouseWheel(m_servo, (float)m_servoMouseX, (float)m_servoMouseY, 0.0, -40.0 * delta);
  }

  virtual void OnKeyCodeTyped(KeyCode code)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      const int key = HL2SB_HTMLVirtualKey(code);
      if (key) s_htmlCefAPI->key(m_cef, 0, HL2SB_HTMLNativeKey(key), key, HL2SB_HTMLModifiers(), 0);
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnKeyCodeTyped(code); return; }
    const char *key = HL2SB_HTMLKey(code);
    if (key) HLSBServoKey(m_servo, key, true);
  }

  virtual void OnKeyCodeReleased(KeyCode code)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      const int key = HL2SB_HTMLVirtualKey(code);
      if (key) s_htmlCefAPI->key(m_cef, 1, HL2SB_HTMLNativeKey(key), key, HL2SB_HTMLModifiers(), 0);
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnKeyCodeReleased(code); return; }
    const char *key = HL2SB_HTMLKey(code);
    if (key) HLSBServoKey(m_servo, key, false);
  }

  virtual void OnKeyTyped(wchar_t unichar)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      if (m_servoComposing) { m_servoIMECommit += unichar; return; }
      if (unichar >= 32 && unichar != 127)
        s_htmlCefAPI->key(m_cef, 2, 0, unichar, HL2SB_HTMLModifiers(), unichar);
      return;
    }
#endif
    if (!m_servo) { BaseClass::OnKeyTyped(unichar); return; }
    if (unichar < 32 || unichar == 127) return;
    if (m_servoComposing) { m_servoIMECommit += unichar; return; }
    wchar_t input[3] = {0, 0, 0}; char text[8] = {0};
    if (sizeof(wchar_t) == 2 && unichar >= 0xD800 && unichar <= 0xDBFF) {
      m_servoHighSurrogate = unichar;
      return;
    }
    if (sizeof(wchar_t) == 2 && unichar >= 0xDC00 && unichar <= 0xDFFF) {
      if (!m_servoHighSurrogate) return;
      input[0] = m_servoHighSurrogate;
      input[1] = unichar;
    } else {
      input[0] = unichar;
    }
    m_servoHighSurrogate = 0;
    if (V_UnicodeToUTF8(input, text, sizeof(text))) HLSBServoText(m_servo, text);
  }

  MESSAGE_FUNC_WCHARPTR(ServoComposition, "DoCompositionString", string)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      if (string && *string) {
        if (!m_servoComposing) {
          m_servoComposing = true;
          m_servoIMECommit.clear();
          s_htmlCefAPI->ime(m_cef, 0, "");
        }
        char text[4096] = {0};
        if (V_UnicodeToUTF8(string, text, sizeof(text))) s_htmlCefAPI->ime(m_cef, 1, text);
      } else if (m_servoComposing) {
        char text[4096] = {0};
        V_UnicodeToUTF8(m_servoIMECommit.c_str(), text, sizeof(text));
        s_htmlCefAPI->ime(m_cef, 2, text);
        m_servoIMECommit.clear();
        m_servoComposing = false;
        m_servoIME.Hide();
      }
      return;
    }
#endif
    if (!m_servo) return;
    if (string && *string) {
      if (!m_servoComposing) {
        m_servoComposing = true;
        m_servoIMECommit.clear();
        HLSBServoComposition(m_servo, 0, "");
      }
      char text[4096] = {0};
      if (V_UnicodeToUTF8(string, text, sizeof(text))) HLSBServoComposition(m_servo, 1, text);
    } else if (m_servoComposing) {
      char text[4096] = {0};
      V_UnicodeToUTF8(m_servoIMECommit.c_str(), text, sizeof(text));
      HLSBServoComposition(m_servo, 1, text);
      HLSBServoComposition(m_servo, 2, text);
      m_servoIMECommit.clear();
      m_servoComposing = false;
      m_servoIME.Hide();
    }
  }

  MESSAGE_FUNC(ServoShowCandidates, "DoShowIMECandidates")
  { if (m_servo
#if HL2SB_DESKTOP_CEF
    || m_cef
#endif
    ) m_servoIME.Update(m_servoMouseX, m_servoMouseY + 20); }
  MESSAGE_FUNC(ServoUpdateCandidates, "DoUpdateIMECandidates")
  { if (m_servo
#if HL2SB_DESKTOP_CEF
    || m_cef
#endif
    ) m_servoIME.Update(m_servoMouseX, m_servoMouseY + 20); }
  MESSAGE_FUNC(ServoHideCandidates, "DoHideIMECandidates")
  { m_servoIME.Hide(); }

  virtual void OnURLChanged(const char *url, const char *post, bool redirect)
  {
    BEGIN_LUA_CALL_PANEL_METHOD("OnChangeAddressBar");
      lua_pushstring(m_lua_State, url);
    END_LUA_CALL_PANEL_METHOD(1, 0);
  }

  virtual void OnSetHTMLTitle(const char *title)
  {
    BEGIN_LUA_CALL_PANEL_METHOD("OnChangeTitle");
      lua_pushstring(m_lua_State, title);
    END_LUA_CALL_PANEL_METHOD(1, 0);
  }

  void LoadMarkup(const char *markup)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      m_loading = true;
      const std::string url = HL2SB_HTMLDataURL(markup);
      s_htmlCefAPI->navigate(m_cef, url.c_str());
      return;
    }
#endif
    if (m_servo) {
      m_servoURL = "about:blank";
      const std::string url = HL2SB_HTMLDataURL(markup);
      m_loading = HLSBServoSetDocumentScript(m_servo, BridgeScript().c_str()) &&
        HLSBServoNavigate(m_servo, url.c_str());
      if (!m_loading) Warning("Servo HTML failed to load markup.\n");
      else {
        BEGIN_LUA_CALL_PANEL_METHOD("OnBeginLoadingDocument");
          lua_pushstring(m_lua_State, m_servoURL.c_str());
        END_LUA_CALL_PANEL_METHOD(1, 0);
      }
      return;
    }
    m_loading = true;
    std::string document = "<script>" + BridgeScript() + "</script>" + markup;
    char temporary[MAX_PATH], full[MAX_PATH];
    Q_snprintf(temporary, sizeof(temporary), "data/html/hl2sb_%p.html", this);
    filesystem->CreateDirHierarchy("data/html", "DEFAULT_WRITE_PATH");
    CUtlBuffer data(document.data(), document.size(), CUtlBuffer::READ_ONLY);
    if (filesystem->WriteFile(temporary, "DEFAULT_WRITE_PATH", data) &&
        filesystem->RelativePathToFullPath(temporary, "DEFAULT_WRITE_PATH", full, sizeof(full))) {
      m_tempFile = temporary; V_FixSlashes(full, '/');
      BaseClass::OpenURL((std::string("file:///") + full).c_str(), NULL);
    }
  }

  bool HasLiveBackend() const
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef != NULL) return true;
#endif
    return m_servo != NULL;
  }

  void SetOpenLinksExternally(bool state) { m_openLinksExternally = state; }

  void LoadURL(const char *url)
  {
#if HL2SB_DESKTOP_CEF
    if (m_cef) {
      if (m_lua_State == LGameUI && IsChromeCreditsURL(url)) {
        m_creditsMode = true;
        m_loading = true;
        m_servoURL = CreditsURL();
        s_htmlCefAPI->navigate(m_cef, CreditsURL());
        return;
      }
      m_creditsMode = false;
      std::string assetPath;
      if (Q_stricmp(url, "about:blank") && Q_strnicmp(url, "http://", 7) &&
          Q_strnicmp(url, "https://", 8) && !HL2SB_AssetPath(url, assetPath) &&
          !HL2SB_MapImagePath(url, assetPath)) {
        Warning("CEF HTML: rejected URL %s.\n", url);
        return;
      }
      m_loading = true;
      m_servoURL = url;
      s_htmlCefAPI->navigate(m_cef, url);
      return;
    }
#endif
    if (m_servo) {
      std::string assetPath;
      if (Q_stricmp(url, "about:blank") && !HL2SB_AssetPath(url, assetPath)) {
        Warning("Servo HTML URL navigation is not available yet.\n");
        return;
      }
      m_servoURL = url;
      m_loading = HLSBServoSetDocumentScript(m_servo, BridgeScript().c_str()) &&
        HLSBServoNavigate(m_servo, url);
      if (!m_loading) Warning("Servo HTML failed to load URL.\n");
      else {
        BEGIN_LUA_CALL_PANEL_METHOD("OnBeginLoadingDocument");
          lua_pushstring(m_lua_State, m_servoURL.c_str());
        END_LUA_CALL_PANEL_METHOD(1, 0);
      }
      return;
    }
    m_loading = true;
    BEGIN_LUA_CALL_PANEL_METHOD("OnBeginLoadingDocument");
      lua_pushstring(m_lua_State, url);
    END_LUA_CALL_PANEL_METHOD(1, 0);
    std::string target = url;
    const char *asset = "asset://garrysmod/";
    if (!Q_strnicmp(url, asset, Q_strlen(asset))) {
      const char *relative = url + Q_strlen(asset);
      char full[MAX_PATH];
      if (filesystem->RelativePathToFullPath(relative, "GAME", full, sizeof(full))) {
        CUtlBuffer data;
        if (filesystem->ReadFile(relative, "GAME", data)) {
          char directory[MAX_PATH]; Q_strncpy(directory, full, sizeof(directory));
          V_StripFilename(directory); V_FixSlashes(directory, '/');
          std::string document = "<base href=\"file:///" + std::string(directory) + "/\"><script>" + BridgeScript() + "</script>";
          document.append((const char *)data.Base(), data.TellPut());
          char temporary[MAX_PATH]; Q_snprintf(temporary, sizeof(temporary), "data/html/hl2sb_%p.html", this);
          filesystem->CreateDirHierarchy("data/html", "DEFAULT_WRITE_PATH");
          CUtlBuffer output(document.data(), document.size(), CUtlBuffer::READ_ONLY);
          if (filesystem->WriteFile(temporary, "DEFAULT_WRITE_PATH", output) &&
              filesystem->RelativePathToFullPath(temporary, "DEFAULT_WRITE_PATH", full, sizeof(full))) {
            m_tempFile = temporary; V_FixSlashes(full, '/');
            target = std::string("file:///") + full;
          }
        }
      }
    }
    BaseClass::OpenURL(target.c_str(), NULL);
  }
};

#if HL2SB_DESKTOP_CEF
namespace
{
const char kProjectURL[] = "https://github.com/stephen-cusi/source-engine-mod";

class CLegalBrowser : public CHL2SBLuaHTML
{
public:
  CLegalBrowser(Panel *parent, bool project)
    : CHL2SBLuaHTML(parent, "LegalBrowser", LGameUI), m_project(project)
  {
    m_openLinksExternally = true;
    if (!project)
      m_creditsMode = true;
    if (m_cef)
      s_htmlCefAPI->navigate(m_cef, project ? kProjectURL : CreditsURL());
  }

  // Neither page participates in the menu's Lua/JavaScript bridge.
  bool HandlePrivateCEFEvent(const HtmlEvent &event) override
  {
    if (!m_project) {
      if (event.type == HTML_EVENT_JS_CALL) {
        s_htmlCefAPI->reply(m_cef, event.id, "[]");
        return true;
      }
      return false;
    }
    const char *value = event.a ? event.a : "";
    if (event.type == HTML_EVENT_ASSET_REQUEST) {
      s_htmlCefAPI->asset_reply(m_cef, event.id, 404, "text/plain", NULL, 0);
    } else if (event.type == HTML_EVENT_JS_CALL) {
      s_htmlCefAPI->reply(m_cef, event.id, "[]");
    } else if (event.type == HTML_EVENT_NAV_REQUEST) {
      s_htmlCefAPI->reply(m_cef, event.id, IsWebURL(value) ? "true" : "false");
    }
    return true;
  }

private:
  bool m_project;
};

class CLegalBrowserFrame : public vgui::Frame
{
  DECLARE_CLASS_SIMPLE(CLegalBrowserFrame, vgui::Frame);

public:
  CLegalBrowserFrame(Panel *parent, bool project)
    : Frame(parent, "LegalBrowserFrame", false)
  {
    SetDeleteSelfOnClose(true);
    SetSizeable(true);
    SetMaximizeButtonVisible(true);
    SetTitle(project ? "Open gmod project" : "Chromium Embedded Framework Credits", false);
    int wide, tall;
    surface()->GetScreenSize(wide, tall);
    if (project) {
      SetSize(wide * 3 / 4, tall * 3 / 4);
      MoveToCenterOfScreen();
    } else {
      SetBounds(16, 16, MIN(720, wide - 32), MIN(400, tall - 32));
    }
    m_browser = new CLegalBrowser(this, project);
  }

  MESSAGE_FUNC(OnMaximize, "Maximize")
  {
    if (!m_fullscreen) {
      GetBounds(m_restoreX, m_restoreY, m_restoreW, m_restoreH);
      int sw = 0, sh = 0;
      surface()->GetScreenSize(sw, sh);
      SetBounds(0, 0, sw, sh);
      m_fullscreen = true;
    } else {
      SetBounds(m_restoreX, m_restoreY, m_restoreW, m_restoreH);
      m_fullscreen = false;
    }
    InvalidateLayout();
  }

  void PerformLayout() override
  {
    Frame::PerformLayout();
    if (m_browser.Get()) {
      int x, y, wide, tall;
      GetClientArea(x, y, wide, tall);
      m_browser->SetBounds(x, y, wide, tall);
    }
  }

  bool HasBrowser() { return m_browser.Get() && m_browser->m_cef != NULL; }

private:
  DHANDLE<CLegalBrowser> m_browser;
  bool m_fullscreen = false;
  int m_restoreX = 0, m_restoreY = 0, m_restoreW = 0, m_restoreH = 0;
};

CON_COMMAND(hl2sb_legal_browser, "Open the Chromium credits or Open gmod project page")
{
  if (args.ArgC() != 2) return;
  const bool project = !Q_stricmp(args[1], "project");
  if (!project && Q_stricmp(args[1], "credits")) return;
  Panel *root = VGui_GetGameUIPanel();
  if (root && LGameUI && HL2SB_UseCEF() && HL2SB_InitializeCEF()) {
    CLegalBrowserFrame *frame = new CLegalBrowserFrame(root, project);
    if (frame->HasBrowser()) {
      frame->Activate();
      return;
    }
    frame->MarkForDeletion();
  }
  char path[MAX_PATH];
  if (project)
    vgui::system()->ShellExecute("open", kProjectURL);
  else if (filesystem->RelativePathToFullPath("bin/chromium/CREDITS.html", "BASE_PATH", path, sizeof(path), FILTER_CULLPACK))
    vgui::system()->ShellExecute("open", path);
}

// This view has no registered JavaScript functions or RunLua handler. Its
// stock page only receives data from the loading session.
class CHL2SBMapLoadingHTML : public CHL2SBLuaHTML
{
public:
  explicit CHL2SBMapLoadingHTML(lua_State *state)
    : CHL2SBLuaHTML(NULL, "HL2SBMapLoadingBrowser", state)
  {
    SetVisible(false);
    SetMouseInputEnabled(false);
    SetKeyBoardInputEnabled(false);
    FitScreen();
    if (m_cef) {
      int width, height;
      GetSize(width, height);
      s_htmlCefAPI->view_resize(m_cef, width, height);
      LoadURL("asset://garrysmod/html/loading.html");
    }
  }

  void Prepare()
  {
    // A hidden panel gets no normal Think traversal. Keep this bounded
    // in case the command is cancelled or the selected map was removed.
    m_prepareUntil = Plat_FloatTime() + 2.0;
    ivgui()->AddTickSignal(GetVPanel(), 0);
  }

  void OnTick() override
  {
    if (!m_prepareUntil) return;
    if (!Live() || Plat_FloatTime() >= m_prepareUntil) {
      CancelPrepare();
      return;
    }
    if (m_loading || !m_servoTexture)
      OnThink();
  }

  void CancelPrepare()
  {
    m_prepareUntil = 0.0;
    ivgui()->RemoveTickSignal(GetVPanel());
    MarkForDeletion();
  }

  void BeginDisplay()
  {
    m_start = Plat_FloatTime();
    if (m_prepareUntil) {
      m_prepareUntil = 0.0;
      ivgui()->RemoveTickSignal(GetVPanel());
    }
    MakePopup(false, false);
    SetVisible(false);
    SetMouseInputEnabled(false);
    SetKeyBoardInputEnabled(false);
    FitScreen();
    // Console and changelevel loads may have no menu pre-roll.
    if (!m_servoTexture)
      s_htmlCefAPI->pump(s_htmlCefRuntime);
  }

  void Update(const HL2SBMapLoadingDetails &details, const char *status)
  {
    const char *mapName = details.mapName && details.mapName[0] ? details.mapName : "";
    if (m_mapName != mapName && *mapName) {
      m_mapName = mapName;
      m_details = "if(window.GameDetails)GameDetails(";
      AppendString(m_details, details.serverName);
      m_details += ',';
      AppendString(m_details, details.serverURL);
      m_details += ',';
      AppendString(m_details, mapName);
      char players[32];
      Q_snprintf(players, sizeof(players), ",%d,", details.maxPlayers);
      m_details += players;
      AppendString(m_details, details.steamID);
      m_details += ',';
      AppendString(m_details, details.gameMode);
      char volume[24];
      Q_snprintf(volume, sizeof(volume), ",%.2f,", details.volume);
      m_details += volume;
      AppendString(m_details, details.language);
      m_details += ',';
      const char *mode = details.gameMode ? details.gameMode : "";
      AppendString(m_details, !Q_stricmp(mode, "sandbox") ? "Sandbox" : mode);
      m_details += ");";
    }
    if (status && m_status != status) {
      m_status = status;
      const bool downloading = !Q_strncmp(status, "Downloading ", 12);
      m_progress = downloading ? "if(window.DownloadingFile)DownloadingFile(" :
                                 "if(window.SetStatusChanged)SetStatusChanged(";
      AppendString(m_progress, downloading ? status + 12 : status);
      m_progress += ");";
    }
    if (m_filesTotal != details.filesTotal || m_filesNeeded != details.filesNeeded) {
      m_filesTotal = details.filesTotal;
      m_filesNeeded = details.filesNeeded;
      char files[160];
      m_downloads.clear();
      if (m_filesNeeded >= 0) {
        Q_snprintf(files, sizeof(files), "if(window.SetFilesNeeded)SetFilesNeeded(%d);", m_filesNeeded);
        m_downloads += files;
      }
      if (m_filesTotal >= 0) {
        Q_snprintf(files, sizeof(files), "if(window.SetFilesTotal)SetFilesTotal(%d);", m_filesTotal);
        m_downloads += files;
      }
    }
  }

  void OnThink() override
  {
    FitScreen();
    CHL2SBLuaHTML::OnThink();
    if (!m_loading) {
      Send(m_details);
      Send(m_downloads);
      Send(m_progress);
    }
  }

  void Paint() override
  {
    // The stock loading wrapper paints this solid background while DHTML
    // prepares its first frame and underneath a transparent document.
    int width, height;
    GetSize(width, height);
    surface()->DrawSetColor(30, 30, 30, 255);
    surface()->DrawFilledRect(0, 0, width, height);
    // As in menu/loading.lua, only dispatch JavaScript after loading.
    // A DOM-ready frame can already be drawn while images are pending.
    if ((m_cefDocumentReady || !m_loading) && m_servoTexture) {
      CHL2SBLuaHTML::Paint();
      if (!m_painted) {
        m_painted = true;
        if (hl2sb_dev_msgs.GetBool())
          Msg("[HL2SB] Loading page first paint %.1f ms after activation\n", (Plat_FloatTime() - m_start) * 1000.0);
      }
    }
  }

private:
  void UploadCEFFrame(const HtmlFrame &frame) override
  {
    // CEF and VGUI's native HTML path both use BGRA. Avoid converting
    // every fullscreen pixel in the UI thread before uploading.
    const unsigned char *pixels = frame.pixels;
    const size_t rowBytes = static_cast<size_t>(frame.width) * 4;
    if (frame.stride != rowBytes) {
      m_servoPixels.resize(rowBytes * frame.height);
      for (uint32_t y = 0; y < frame.height; ++y)
        Q_memcpy(&m_servoPixels[rowBytes * y], pixels + static_cast<size_t>(y) * frame.stride, rowBytes);
      pixels = &m_servoPixels[0];
    }
    if (!m_servoTexture || frame.width != m_cefTextureWidth || frame.height != m_cefTextureHeight) {
      if (m_servoTexture) surface()->DeleteTextureByID(m_servoTexture);
      m_servoTexture = surface()->CreateNewTextureID(true);
      m_cefTextureWidth = frame.width;
      m_cefTextureHeight = frame.height;
      m_servoSequence = 0;
    }
    // The dirty rectangle only describes the most recent paint. If
    // CEF produced multiple frames between pumps, upload the full one.
    const HtmlRect *rect = frame.dirty_count == 1 ? frame.dirty_rects : NULL;
    if (m_servoSequence && frame.sequence == m_servoSequence + 1 &&
        rect && rect->x >= 0 && rect->y >= 0 && rect->width > 0 && rect->height > 0 &&
        rect->x <= static_cast<int>(frame.width) - rect->width &&
        rect->y <= static_cast<int>(frame.height) - rect->height) {
      surface()->DrawUpdateRegionTextureRGBA(m_servoTexture, rect->x, rect->y, pixels,
          rect->width, rect->height, IMAGE_FORMAT_BGRA8888);
    } else {
      surface()->DrawSetTextureRGBAEx(m_servoTexture, pixels, frame.width, frame.height, IMAGE_FORMAT_BGRA8888);
    }
  }

  static void AppendString(std::string &script, const char *value)
  {
    static const char hex[] = "0123456789abcdef";
    script += '"';
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); p && *p; ++p) {
      if (*p < 32 || *p == '"' || *p == '\\') {
        script += "\\x";
        script += hex[*p >> 4];
        script += hex[*p & 15];
      } else {
        script += static_cast<char>(*p);
      }
    }
    script += '"';
  }

  void FitScreen()
  {
    int width, height;
    surface()->GetScreenSize(width, height);
    SetBounds(0, 0, width, height);
  }

  void Send(std::string &script)
  {
    if (!script.empty()) {
      RunJavascript(script.c_str());
      script.clear();
    }
  }

  std::string m_mapName, m_status, m_details, m_progress, m_downloads;
  uint32_t m_cefTextureWidth = 0, m_cefTextureHeight = 0;
  double m_prepareUntil = 0.0, m_start = 0.0;
  bool m_painted = false;
  int m_filesTotal = -1;
  int m_filesNeeded = -1;
};

DHANDLE<CHL2SBMapLoadingHTML> s_mapLoadingHTML;
DHANDLE<CHL2SBMapLoadingHTML> s_preparedLoadingHTML;

CHL2SBMapLoadingHTML *NewMapLoadingBrowser(lua_State *state)
{
  if (!state || !HL2SB_UseCEF() || !filesystem->FileExists("html/loading.html", "GAME") ||
      !HL2SB_InitializeCEF())
    return NULL;
  CHL2SBMapLoadingHTML *panel = new CHL2SBMapLoadingHTML(state);
  if (!panel->m_cef) {
    delete panel;
    return NULL;
  }
  return panel;
}
}
#endif

void HL2SB_PrewarmMapLoadingBrowser(lua_State *state)
{
#if HL2SB_DESKTOP_CEF
  if (s_mapLoadingHTML.Get() || s_preparedLoadingHTML.Get()) return;
  if (CHL2SBMapLoadingHTML *panel = NewMapLoadingBrowser(state)) {
    s_preparedLoadingHTML = panel;
    panel->Prepare();
  }
#endif
}

void HL2SB_CancelMapLoadingPrewarm()
{
#if HL2SB_DESKTOP_CEF
  CHL2SBMapLoadingHTML *panel = s_preparedLoadingHTML.Get();
  s_preparedLoadingHTML = NULL;
  if (panel && !panel->IsMarkedForDeletion()) panel->CancelPrepare();
#endif
}

vgui::VPANEL HL2SB_CreateMapLoadingBrowser(lua_State *state)
{
#if HL2SB_DESKTOP_CEF
  CHL2SBMapLoadingHTML *panel = s_preparedLoadingHTML.Get();
  if (panel && (panel->IsMarkedForDeletion() || panel->m_lua_State != state || !HL2SB_UseCEF())) {
    HL2SB_CancelMapLoadingPrewarm();
    panel = NULL;
  }
  s_preparedLoadingHTML = NULL;
  if (!panel) panel = NewMapLoadingBrowser(state);
  if (!panel) return 0;
  s_mapLoadingHTML = panel;
  panel->BeginDisplay();
  return panel->GetVPanel();
#else
  return 0;
#endif
}

void HL2SB_UpdateMapLoadingBrowser(const HL2SBMapLoadingDetails &details, const char *status)
{
#if HL2SB_DESKTOP_CEF
  if (s_mapLoadingHTML.Get())
    s_mapLoadingHTML->Update(details, status);
#endif
}

void HL2SB_DestroyMapLoadingBrowser()
{
#if HL2SB_DESKTOP_CEF
  CHL2SBMapLoadingHTML *panel = s_mapLoadingHTML.Get();
  s_mapLoadingHTML = NULL;
  if (panel) {
    panel->SetVisible(false);
    panel->SetParent(static_cast<Panel *>(NULL));
    panel->MarkForDeletion();
  }
#endif
}

void HL2SB_HTMLBackendShutdown()
{
#if HL2SB_DESKTOP_CEF
  while (!s_htmlCefPanels.empty()) {
    CHL2SBLuaHTML *panel = s_htmlCefPanels.back();
    s_htmlCefPanels.pop_back();
    if (panel->m_cef) {
      s_htmlCefAPI->view_destroy(panel->m_cef);
      panel->m_cef = NULL;
    }
  }
  if (s_htmlCefRuntime) {
    s_htmlCefAPI->destroy(s_htmlCefRuntime);
    s_htmlCefRuntime = NULL;
  }
  HL2SB_ReleaseCEFModules();
#endif
}

int HL2SB_LuaCreateHTML(lua_State *L)
{
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  CHL2SBLuaHTML *panel = new CHL2SBLuaHTML(luaL_optpanel(L, 1, root), luaL_optstring(L, 2, "HTML"), L);
  lua_pushpanel(L, panel);
  return 1;
}

int HL2SB_LuaCreateChromium(lua_State *L)
{
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  CHL2SBLuaHTML *panel = new CHL2SBLuaHTML(luaL_optpanel(L, 1, root), luaL_optstring(L, 2, "Chromium"), L);
  if (!panel->HasLiveBackend()) {
    panel->MarkForDeletion();
    lua_pushnil(L);
    return 1;
  }
  lua_pushpanel(L, panel);
  return 1;
}

static int Panel_HTMLSetOpenLinksExternally(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1)))
    p->SetOpenLinksExternally(lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_HTMLOpenURL(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1))) p->LoadURL(luaL_checkstring(L, 2));
  return 0;
}
static int Panel_HTMLJavascript(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->RunJavascript(luaL_checkstring(L, 2));
  return 0;
}
static int Panel_HTMLIsLoading(lua_State *L) {
  CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1));
  lua_pushboolean(L, p && p->m_loading); return 1;
}
static int Panel_HTMLNewObject(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1))) p->AddObject(luaL_checkstring(L, 2));
  return 0;
}
static int Panel_HTMLNewCallback(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1))) p->AddCallback(luaL_checkstring(L, 2), luaL_checkstring(L, 3));
  return 0;
}
static int Panel_HTMLSetHTML(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1))) p->LoadMarkup(luaL_checkstring(L, 2));
  return 0;
}
static int Panel_HTMLScrollbars(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->SetScrollbarsEnabled(lua_toboolean(L, 2));
  return 0;
}
static int Panel_HTMLStop(lua_State *L) {
  if (CHL2SBLuaHTML *p = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1))) { p->StopLoading(); p->m_loading = false; }
  return 0;
}
static int Panel_HTMLRefresh(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->Refresh();
  return 0;
}
static int Panel_HTMLBack(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->GoBack();
  return 0;
}
static int Panel_HTMLForward(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->GoForward();
  return 0;
}
static int OPGM_HTMLMaterialReferenceGC(lua_State *L) {
  IMaterial **ref = static_cast<IMaterial **>(luaL_testudata(L, 1, "OPGM_HTMLMaterialRef"));
  if (ref && *ref) {
    (*ref)->DecrementReferenceCount();
    *ref = NULL;
  }
  return 0;
}

static int Panel_HTMLGetMaterial(lua_State *L) {
  CHL2SBLuaHTML *html = dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1));
  if (!html || !html->m_servoTexture || !g_pMatSystemSurface)
    return 0;

  IMaterial *material = g_pMatSystemSurface->DrawGetTextureMaterial(html->m_servoTexture);
  if (!material)
    return 0;

  // A queued frame or panel removal may replace the procedural texture. Keep
  // the returned material alive for as long as its Lua wrapper is reachable.
  lua_pushmaterial(L, material);
  const int wrapper = lua_gettop(L);
  lua_getfield(L, LUA_REGISTRYINDEX, "OPGM_HTMLMaterialRefs");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    lua_newtable(L);
    lua_newtable(L);
    lua_pushliteral(L, "k");
    lua_setfield(L, -2, "__mode");
    lua_setmetatable(L, -2);
    lua_pushvalue(L, -1);
    lua_setfield(L, LUA_REGISTRYINDEX, "OPGM_HTMLMaterialRefs");
  }

  lua_pushvalue(L, wrapper);
  IMaterial **ref = static_cast<IMaterial **>(lua_newuserdata(L, sizeof(IMaterial *)));
  *ref = NULL;
  if (luaL_newmetatable(L, "OPGM_HTMLMaterialRef")) {
    lua_pushcfunction(L, OPGM_HTMLMaterialReferenceGC);
    lua_setfield(L, -2, "__gc");
  }
  lua_setmetatable(L, -2);
  material->IncrementReferenceCount();
  *ref = material;
  lua_rawset(L, -3);
  lua_pop(L, 1);
  return 1;
}

static int Panel_HTMLUpdate(lua_State *L) {
  if (HTML *p = dynamic_cast<HTML *>(luaL_checkpanel(L, 1))) p->Repaint();
  return 0;
}

extern void HL2SB_SetTextEntryLanguageVisible(vgui::TextEntry *entry, bool visible);

static int Panel_SetDrawLanguageID(lua_State *L) {
  vgui::Panel *panel = luaL_checkpanel(L, 1);
  if (vgui::TextEntry *entry = dynamic_cast<vgui::TextEntry *>(panel))
    HL2SB_SetTextEntryLanguageVisible(entry, lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_CopySelected(lua_State *L) {
  vgui::Panel *panel = luaL_checkpanel(L, 1);
  if (vgui::TextEntry *entry = dynamic_cast<vgui::TextEntry *>(panel)) entry->CopySelected();
  if (vgui::RichText *rich = dynamic_cast<vgui::RichText *>(panel)) rich->CopySelected();
  return 0;
}

static int Panel_SelectAll(lua_State *L) {
  vgui::Panel *panel = luaL_checkpanel(L, 1);
  if (vgui::TextEntry *entry = dynamic_cast<vgui::TextEntry *>(panel)) entry->SelectAllText(false);
  if (vgui::RichText *rich = dynamic_cast<vgui::RichText *>(panel)) rich->SelectAllText();
  return 0;
}


extern bool OPGM_LuaPushFontName(lua_State *L, HFont hFont);

int OPGM_LuaPanelGetFont(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  HFont font = INVALID_FONT;
  if (Label *label = dynamic_cast<Label *>(panel))
    font = label->GetFont();
  else if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    font = entry->OPGM_GetFont();
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    font = rich->OPGM_GetFont();

  if (font == INVALID_FONT)
    return 0;
  if (OPGM_LuaPushFontName(L, font))
    return 1;

  vgui::IScheme *pScheme = scheme()->GetIScheme(panel->GetScheme());
  lua_pushstring(L, pScheme ? pScheme->GetFontName(font) : NULL);
  return 1;
}

static int Panel_GetContentAlignment(lua_State *L) {
  Label *label = dynamic_cast<Label *>(luaL_checkpanel(L, 1));
  if (!label) return 0;
  lua_pushinteger(L, HL2SB_LuaLabelAlignment(label->GetContentAlignment(), false));
  return 1;
}

static int Panel_SetWrap(lua_State *L) {
  if (Label *label = dynamic_cast<Label *>(luaL_checkpanel(L, 1)))
    label->SetWrap(lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_SetURL(lua_State *L) {
  if (URLLabel *label = dynamic_cast<URLLabel *>(luaL_checkpanel(L, 1)))
    label->SetURL(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_InsertClickableTextStart(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->InsertClickableTextStart(luaL_checkstring(L, 2));
  return 0;
}

static int Panel_InsertClickableTextEnd(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->InsertClickableTextEnd();
  return 0;
}

static int Panel_InsertFade(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1))) {
    const float flSustain = static_cast<float>(luaL_checknumber(L, 2));
    const float flLength = static_cast<float>(luaL_checknumber(L, 3));
    rich->InsertFade(flSustain, flLength);
  }
  return 0;
}

static int Panel_ResetAllFades(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1))) {
    const bool bHold = lua_toboolean(L, 2) != 0;
    const bool bOnlyExpired = lua_toboolean(L, 3) != 0;
    const float flSustain = static_cast<float>(luaL_checknumber(L, 4));
    rich->ResetAllFades(bHold, bOnlyExpired, flSustain);
  }
  return 0;
}

static int Panel_AppendTextWithURLs(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1))) {
    const char *pszText = luaL_checkstring(L, 2);
    const Color link = lua_istable(L, 3) ? luaL_checkcolor(L, 3) : Color(255, 255, 255, 255);
    const Color normal = lua_istable(L, 4) ? luaL_checkcolor(L, 4) : Color(255, 255, 255, 255);
    rich->InsertPossibleURLString(pszText, link, normal);
  }
  return 0;
}

static int Panel_SetToFullHeight(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->SetToFullHeight();
  return 0;
}

static int Panel_GotoTextStart(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->GotoTextStart();
  return 0;
}

static int Panel_GotoTextEnd(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->GotoTextEnd();
  return 0;
}

static int Panel_GetNumLines(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  int lines = 0;
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    lines = entry->GetNumLines();
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    lines = rich->GetNumLines();
  lua_pushinteger(L, lines);
  return 1;
}

static int Panel_GetLineHeight(lua_State *L) {
  RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1));
  lua_pushinteger(L, rich ? rich->GetLineHeight() : -1);
  return 1;
}

static int OPGM_PanelCheckNumericInt(lua_State *L, int arg) {
  const double value = luaL_checknumber(L, arg);
  if (!(value > static_cast<double>(INT_MIN) - 1.0 &&
        value < static_cast<double>(INT_MAX) + 1.0))
    return INT_MIN;
  return static_cast<int>(value);
}

static int Panel_SetLineHeight(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->OPGM_SetLineHeight(static_cast<short>(OPGM_PanelCheckNumericInt(L, 2)));
  return 0;
}

static int Panel_SetUnderlineFont(lua_State *L) {
  if (RichText *rich = dynamic_cast<RichText *>(luaL_checkpanel(L, 1)))
    rich->SetUnderlineFont(luaL_checkfont(L, 2));
  return 0;
}

static int Panel_GetMaximumCharCount(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel)) {
    lua_pushinteger(L, entry->GetMaximumCharCount());
    return 1;
  }
  if (RichText *rich = dynamic_cast<RichText *>(panel)) {
    lua_pushinteger(L, rich->OPGM_GetMaximumCharCount());
    return 1;
  }
  return 0;
}

static int Panel_SetMaximumCharCount(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  const int count = OPGM_PanelCheckNumericInt(L, 2);
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    entry->SetMaximumCharCount(count);
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    rich->SetMaximumCharCount(count);
  return 0;
}

static int Panel_GetSelectedTextRange(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  int start = 0, end = 0;
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    entry->OPGM_GetSelectedRange(start, end);
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    rich->OPGM_GetSelectedRange(start, end);
  else
    return 0;
  lua_pushinteger(L, start);
  lua_pushinteger(L, end);
  return 2;
}

static int Panel_SelectNone(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    entry->SelectNone();
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    rich->SelectNoText();
  return 0;
}

static int Panel_CutSelected(lua_State *L) {
  Panel *panel = luaL_checkpanel(L, 1);
  if (TextEntry *entry = dynamic_cast<TextEntry *>(panel))
    entry->CutSelected();
  else if (RichText *rich = dynamic_cast<RichText *>(panel))
    rich->CutSelected();
  return 0;
}

static int Panel_Paste(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->Paste();
  return 0;
}

static int Panel_Undo(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->Undo();
  return 0;
}

static int Panel_SaveUndoState(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->SaveUndoState();
  return 0;
}

static int Panel_SetTextHidden(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->SetTextHidden(lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_SetDrawLanguageIDAtLeft(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->SetDrawLanguageIDAtLeft(lua_toboolean(L, 2) != 0);
  return 0;
}

static int Panel_SelectAllOnFocus(lua_State *L) {
  if (TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1)))
    entry->SelectAllOnFirstFocus(true);
  return 0;
}

static int Panel_GetScrollStartIndexes(lua_State *L) {
  TextEntry *entry = dynamic_cast<TextEntry *>(luaL_checkpanel(L, 1));
  if (!entry) return 0;
  int line, index;
  entry->OPGM_GetScrollStartIndexes(line, index);
  lua_pushinteger(L, line);
  lua_pushinteger(L, index);
  return 2;
}

static int Panel_AddText(lua_State *L) {
  return 0;
}

// The deprecated operations still report a Lua error, then return normally.
static int OPGM_ReportDeprecatedPanelMethod(lua_State *L, const char *message) {
  luaL_traceback(L, L, message, 1);
  const char *report = lua_tostring(L, -1);
  luasrc_LuaErrorMsg(report);
  HL2SB_DispatchLuaErrorHooks(L, message, report);
  lua_pop(L, 1);
  return 0;
}

static int Panel_LoadControlsFromFile(lua_State *L) {
  return OPGM_ReportDeprecatedPanelMethod(L, "Panel:LoadControlsFromFile is deprecated. Do not use it.");
}

static int Panel_LoadControlsFromString(lua_State *L) {
  return OPGM_ReportDeprecatedPanelMethod(L, "Panel:LoadControlsFromString is deprecated. Do not use it.");
}

static int Panel_HTMLGoToHistoryOffset(lua_State *L) {
  if (dynamic_cast<CHL2SBLuaHTML *>(luaL_checkpanel(L, 1)))
    Warning("TODO: HTMLPanel.GoToHistoryOffset is NYI.\n");
  return 0;
}


extern bool OPGM_UploadTGAToTexture(int texture, const char *path);

class OPGM_ImageControl : public LPanel
{
public:
  OPGM_ImageControl(Panel *parent, const char *name, lua_State *state)
    : LPanel(parent, name, state), m_nTexture(-1)
  {
    SetPaintBackgroundEnabled(false);
  }

  ~OPGM_ImageControl() override
  {
    ReleaseImage();
  }

protected:
  void ReleaseImage()
  {
    if (m_nTexture >= 0 && surface()) {
      surface()->DeleteTextureByID(m_nTexture);
      m_nTexture = -1;
    }
  }

  void Paint() override
  {
    if (m_nTexture >= 0 && surface()->IsTextureIDValid(m_nTexture)) {
      surface()->DrawSetColor(255, 255, 255, 255);
      surface()->DrawSetTexture(m_nTexture);
      surface()->DrawTexturedRect(0, 0, GetWide(), GetTall());
    }
    LPanel::Paint();
  }

  int m_nTexture;
};

class OPGM_TGAImage : public OPGM_ImageControl
{
public:
  OPGM_TGAImage(Panel *parent, const char *name, lua_State *state)
    : OPGM_ImageControl(parent, name, state) {}

  void Load(const char *path)
  {
    const int texture = surface()->CreateNewTextureID(true);
    if (texture < 0) return;
    if (!OPGM_UploadTGAToTexture(texture, path)) {
      surface()->DeleteTextureByID(texture);
      return;
    }
    ReleaseImage();
    m_nTexture = texture;
    Repaint();
  }
};

class OPGM_AchievementIcon : public OPGM_ImageControl
{
public:
  OPGM_AchievementIcon(Panel *parent, const char *name, lua_State *state)
    : OPGM_ImageControl(parent, name, state),
      m_IconFetched(this, &OPGM_AchievementIcon::OnIconFetched) {}

  void SetAchievement(const char *name)
  {
    if (m_Name == name) {
      if (!m_bLoaded) TryLoadIcon();
      return;
    }
    ReleaseImage();
    m_Name = name;
    m_bLoaded = false;
    TryLoadIcon();
    if (!m_bLoaded) {
      m_nTexture = surface()->CreateNewTextureID();
      if (m_nTexture >= 0)
        surface()->DrawSetTextureFile(m_nTexture, "vgui/spawnmenu/generating", true, false);
      Repaint();
    }
  }

private:
  void TryLoadIcon()
  {
    if (steamapicontext && steamapicontext->SteamUserStats())
      LoadIcon(steamapicontext->SteamUserStats()->GetAchievementIcon(m_Name.c_str()));
  }

  void LoadIcon(int icon)
  {
    if (icon <= 0 || !steamapicontext || !steamapicontext->SteamUtils())
      return;
    ISteamUtils *utils = steamapicontext->SteamUtils();
    uint32 wide = 0, tall = 0;
    if (!utils->GetImageSize(icon, &wide, &tall) || !wide || !tall ||
        wide > IMAGE_MAX_DIM || tall > IMAGE_MAX_DIM)
      return;

    CUtlVector<unsigned char> rgba;
    rgba.SetCount(wide * tall * 4);
    if (!utils->GetImageRGBA(icon, rgba.Base(), rgba.Count()))
      return;
    const int texture = surface()->CreateNewTextureID(true);
    if (texture < 0) return;
    surface()->DrawSetTextureRGBA(texture, rgba.Base(), wide, tall, true, true);
    ReleaseImage();
    m_nTexture = texture;
    m_bLoaded = true;
    Repaint();
  }

  void OnIconFetched(UserAchievementIconFetched_t *result)
  {
    if (!m_Name.empty() && m_Name == result->m_rgchAchievementName &&
        steamapicontext && steamapicontext->SteamUtils() &&
        result->m_nGameID.AppID() == steamapicontext->SteamUtils()->GetAppID())
      LoadIcon(result->m_nIconHandle);
  }

  std::string m_Name;
  bool m_bLoaded = false;
  CCallback<OPGM_AchievementIcon, UserAchievementIconFetched_t> m_IconFetched;
};

int OPGM_LuaCreateTGAImage(lua_State *L)
{
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  Panel *parent = luaL_optpanel(L, 1, root);
  const char *name = luaL_optstring(L, 2, "TGAImage");
  lua_pushpanel(L, new OPGM_TGAImage(parent, name, L));
  return 1;
}

int OPGM_LuaCreateAchievementIcon(lua_State *L)
{
  Panel *root = L == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  Panel *parent = luaL_optpanel(L, 1, root);
  const char *name = luaL_optstring(L, 2, "AchievementIcon");
  lua_pushpanel(L, new OPGM_AchievementIcon(parent, name, L));
  return 1;
}

static int Panel_LoadTGAImage(lua_State *L)
{
  OPGM_TGAImage *panel = dynamic_cast<OPGM_TGAImage *>(luaL_checkpanel(L, 1));
  if (!panel) return 0;

  size_t len;
  const char *path = luaL_checklstring(L, 2, &len);
  if (!len || len >= MAX_PATH || V_strlen(path) != len ||
      path[0] == '/' || path[0] == '\\' || V_IsAbsolutePath(path) || strchr(path, ':'))
    return 0;

  char relativePath[MAX_PATH];
  V_strncpy(relativePath, path, sizeof(relativePath));
  V_FixSlashes(relativePath, '/');
  if (!V_RemoveDotSlashes(relativePath, '/') ||
      !filesystem || !filesystem->FileExists(relativePath, "GAME"))
    return 0;

  if (len < 4 || V_stricmp(path + len - 4, ".tga"))
    return OPGM_ReportDeprecatedPanelMethod(L, "LoadTGAImage should be given a file path ending in .tga");

  // The second string is accepted for compatibility. The native loader uses GAME.
  luaL_optstring(L, 3, "GAME");
  panel->Load(relativePath);
  return 0;
}

static int Panel_SetAchievement(lua_State *L)
{
  OPGM_AchievementIcon *panel = dynamic_cast<OPGM_AchievementIcon *>(luaL_checkpanel(L, 1));
  if (!panel) return 0;
  IAchievementMgr *manager = engine->GetAchievementMgr();
  if (!manager) return 0;
  const int index = OPGM_PanelCheckNumericInt(L, 2);
  if (index >= 0 && index < manager->GetAchievementCount()) {
    if (IAchievement *achievement = manager->GetAchievementByIndex(index))
      panel->SetAchievement(achievement->GetName());
  }
  return 0;
}

extern int HL2SB_LuaAvatarSetPlayer(lua_State *L);
extern int HL2SB_LuaAvatarSetSteamID(lua_State *L);

static const luaL_Reg Panelmeta[] = {
  {"LoadTGAImage", Panel_LoadTGAImage},
  {"SetAchievement", Panel_SetAchievement},
  {"GetContentAlignment", Panel_GetContentAlignment},
  {"GetFont", OPGM_LuaPanelGetFont},
  {"GoToHistoryOffset", Panel_HTMLGoToHistoryOffset},
  {"SetWrap", Panel_SetWrap},
  {"SetURL", Panel_SetURL},
  {"InsertClickableTextStart", Panel_InsertClickableTextStart},
  {"InsertClickableTextEnd", Panel_InsertClickableTextEnd},
  {"InsertFade", Panel_InsertFade},
  {"ResetAllFades", Panel_ResetAllFades},
  {"AppendTextWithURLs", Panel_AppendTextWithURLs},
  {"SetToFullHeight", Panel_SetToFullHeight},
  {"GotoTextStart", Panel_GotoTextStart},
  {"GotoTextEnd", Panel_GotoTextEnd},
  {"GetNumLines", Panel_GetNumLines},
  {"GetLineHeight", Panel_GetLineHeight},
  {"SetLineHeight", Panel_SetLineHeight},
  {"SetUnderlineFont", Panel_SetUnderlineFont},
  {"GetMaximumCharCount", Panel_GetMaximumCharCount},
  {"SetMaximumCharCount", Panel_SetMaximumCharCount},
  {"GetSelectedTextRange", Panel_GetSelectedTextRange},
  {"SelectNone", Panel_SelectNone},
  {"CutSelected", Panel_CutSelected},
  {"Paste", Panel_Paste},
  {"Undo", Panel_Undo},
  {"SaveUndoState", Panel_SaveUndoState},
  {"SetTextHidden", Panel_SetTextHidden},
  {"SetDrawLanguageIDAtLeft", Panel_SetDrawLanguageIDAtLeft},
  {"SelectAllOnFocus", Panel_SelectAllOnFocus},
  {"GetScrollStartIndexes", Panel_GetScrollStartIndexes},
  {"AddText", Panel_AddText},
  {"LoadControlsFromFile", Panel_LoadControlsFromFile},
  {"LoadControlsFromString", Panel_LoadControlsFromString},
  {"Exec", Panel_HTMLJavascript},
  {"CopySelected", Panel_CopySelected},
  {"SelectAll", Panel_SelectAll},
  {"SetDrawLanguageID", Panel_SetDrawLanguageID},
  {"OpenURL", Panel_HTMLOpenURL},
  {"RunJavascript", Panel_HTMLJavascript},
  {"IsLoading", Panel_HTMLIsLoading},
  {"NewObject", Panel_HTMLNewObject},
  {"NewObjectCallback", Panel_HTMLNewCallback},
  {"SetHTML", Panel_HTMLSetHTML},
  {"SetScrollbarsEnabled", Panel_HTMLScrollbars},
  {"StopLoading", Panel_HTMLStop},
  {"Refresh", Panel_HTMLRefresh},
  {"GoBack", Panel_HTMLBack},
  {"GoForward", Panel_HTMLForward},
  // HL2SB: text family on the shared table (see the block above).
  {"GetContentSize", Panel_GetContentSize},
  {"GetTextSize", Panel_GetTextSize},
  {"DrawTextEntryText", Panel_DrawTextEntryText},
  {"KillFocus", Panel_KillFocus},
  {"NoClipping", Panel_NoClipping},
  {"SetTextSelectionColors", Panel_SetTextSelectionColors},
  {"GetText", Panel_GetText},
  {"GetTextInset", Panel_GetTextInset},
  {"GetValue", Panel_GetText},
  {"DoModal", Panel_DoModal},
  {"GetCaretPos", Panel_GetCaretPos},
  {"SetCaretPos", Panel_SetCaretPos},
  {"HasParent", Panel_HasParent},
  {"HasHierarchicalFocus", Panel_HasHierarchicalFocus},
  {"PaintAt", Panel_PaintAt},
  {"Prepare", Panel_Prepare},
  {"FocusPrevious", Panel_FocusPrevious},
  {"IsMultiline", Panel_IsMultiline},
  {"SelectAllText", Panel_SelectAllText},
  {"SetAllowNonAsciiCharacters", Panel_SetAllowNonAsciiCharacters},
  {"SetMultiline", Panel_SetMultiline},
  {"SetContentAlignment", Panel_SetContentAlignment},
  {"SetFontInternal", Panel_SetFontInternal},
  {"SetText", Panel_SetText},
  {"SetTextInset", Panel_SetTextInset},
  // HL2SB (2026-09-27): GMod's shared-panel-meta names this engine lacked --
  // aliases onto existing bindings plus the new implementations above.
  {"ChildCount", Panel_GetChildCount},
  {"CursorPos", Panel_CursorPos},
  {"Find", Panel_FindChildByName},
  {"GetBGColor", Panel_GetBGColor},
  {"GetFGColor", Panel_GetFGColor},
  {"HasChildren", Panel_HasChildren},
  {"IsKeyboardInputEnabled", Panel_IsKeyBoardInputEnabled},
  {"IsModal", Panel_IsModal},
  {"Add", Panel_Add},
  {"SetPaintBackground", Panel_SetPaintBackground},
  {"SetExpensiveShadow", Panel_SetExpensiveShadow},
  {"SetBGColor", Panel_SetBGColor},
  {"SetDrawOnTop", Panel_SetDrawOnTop},
  {"SetFGColor", Panel_SetFGColor},
  {"SetKeyboardInputEnabled", Panel_SetKeyBoardInputEnabled},
  {"Dock", Panel_Dock},
  {"SetDock", Panel_SetDock},
  {"GetDock", Panel_GetDock},
  {"DockPadding", Panel_DockPadding},
  {"SetDockPadding", Panel_SetDockPadding},
  {"GetDockPadding", Panel_GetDockPadding},
  {"DockMargin", Panel_DockMargin},
  {"SetDockMargin", Panel_SetDockMargin},
  {"GetDockMargin", Panel_GetDockMargin},
  {"SizeToChildren", Panel_SizeToChildren},
  {"SizeToContents", Panel_SizeToContents},
  {"GetChildrenSize", Panel_GetChildrenSize},
  {"ChildrenSize", Panel_GetChildrenSize},
  {"InvalidateParentLayout", Panel_InvalidateParentLayout},
  {"AddKeyBinding", Panel_AddKeyBinding},
  {"AddActionSignalTarget", Panel_AddActionSignalTarget},
  {"CanStartDragging", Panel_CanStartDragging},
  {"ChainToAnimationMap", Panel_ChainToAnimationMap},
  {"ChainToMap", Panel_ChainToMap},
  {"DeletePanel", Panel_DeletePanel},
  {"DisableMouseInputForThisPanel", Panel_DisableMouseInputForThisPanel},
  {"DrawBox", Panel_DrawBox},
  {"DrawBoxFade", Panel_DrawBoxFade},
  {"DrawHollowBox", Panel_DrawHollowBox},
  {"DrawTexturedBox", Panel_DrawTexturedBox},
  {"EditKeyBindings", Panel_EditKeyBindings},
  {"FillRectSkippingPanel", Panel_FillRectSkippingPanel},
  {"FindChildByName", Panel_FindChildByName},
  {"FindChildIndexByName", Panel_FindChildIndexByName},
  {"FindSiblingByName", Panel_FindSiblingByName},
  {"GetAlpha", Panel_GetAlpha},
  {"GetBgColor", Panel_GetBgColor},
  {"GetBounds", Panel_GetBounds},
  {"GetChild", Panel_GetChild},
  {"GetChildCount", Panel_GetChildCount},
  {"GetChildren", Panel_GetChildren},
  {"GetClassName", Panel_GetClassName},
  {"GetClipRect", Panel_GetClipRect},
  {"GetCornerTextureSize", Panel_GetCornerTextureSize},
  {"GetDescription", Panel_GetDescription},
  {"GetDragFrameColor", Panel_GetDragFrameColor},
  {"GetDragPanel", Panel_GetDragPanel},
  {"GetDragStartTolerance", Panel_GetDragStartTolerance},
  {"GetDropFrameColor", Panel_GetDropFrameColor},
  {"GetFgColor", Panel_GetFgColor},
  {"GetInset", Panel_GetInset},
  {"GetKeyBindingsFile", Panel_GetKeyBindingsFile},
  {"GetKeyBindingsFilePathID", Panel_GetKeyBindingsFilePathID},
  {"GetKeyMappingCount", Panel_GetKeyMappingCount},
  {"GetMinimumSize", Panel_GetMinimumSize},
  {"GetModuleName", Panel_GetModuleName},
  {"GetName", Panel_GetName},
  {"GetPaintBackgroundType", Panel_GetPaintBackgroundType},
  {"GetPaintSize", Panel_GetPaintSize},
  {"GetPanelBaseClassName", Panel_GetPanelBaseClassName},
  {"GetPanelClassName", Panel_GetPanelClassName},
  {"GetParent", Panel_GetParent},
  {"GetPinCorner", Panel_GetPinCorner},
  {"GetPinOffset", Panel_GetPinOffset},
  {"GetPos", Panel_GetPos},
  {"GetRefTable", Panel_GetRefTable},
  /* HL2SB: GMod spells this GetTable().  lua/includes/extensions/client/panel/
  ** scriptedpanels.lua:35 does
  **
  **     table.Merge( panel:GetTable(), metatable )
  **
  ** and every GMod panel file (dpanel.lua, dlabel.lua, ...) calls panel:GetTable()
  ** too, so with only the Experiment name registered the call resolved to nil:
  **
  **     Hook 'hl2sb_notification' (OnUndo) Failed:
  **       scriptedpanels.lua:35: attempt to call a nil value (method 'GetTable')
  **
  ** which kept the GMod undo notification from ever being built even after the
  ** undo itself worked.  Same function, both names. */
  {"GetTable", Panel_GetRefTable},
  {"GetResizeOffset", Panel_GetResizeOffset},
  {"GetSize", Panel_GetSize},
  {"GetTabPosition", Panel_GetTabPosition},
  {"GetTall", Panel_GetTall},
  {"GetVPanel", Panel_GetVPanel},
  {"GetVParent", Panel_GetVParent},
  {"GetWide", Panel_GetWide},
  {"GetZPos", Panel_GetZPos},
  {"HasFocus", Panel_HasFocus},
  {"HasUserConfigSettings", Panel_HasUserConfigSettings},
  {"InitPropertyConverters", Panel_InitPropertyConverters},
  {"InvalidateLayout", Panel_InvalidateLayout},
  {"IsAutoDeleteSet", Panel_IsAutoDeleteSet},
  {"IsBeingDragged", Panel_IsBeingDragged},
  {"IsBlockingDragChaining", Panel_IsBlockingDragChaining},
  {"IsBottomAligned", Panel_IsBottomAligned},
  {"IsBuildGroupEnabled", Panel_IsBuildGroupEnabled},
  {"IsBuildModeActive", Panel_IsBuildModeActive},
  {"IsBuildModeDeletable", Panel_IsBuildModeDeletable},
  {"IsBuildModeEditable", Panel_IsBuildModeEditable},
  {"IsChildOfModalSubTree", Panel_IsChildOfModalSubTree},
  {"IsChildOfSurfaceModalPanel", Panel_IsChildOfSurfaceModalPanel},
  {"IsCursorNone", Panel_IsCursorNone},
  {"IsCursorOver", Panel_IsCursorOver},
  {"IsDragEnabled", Panel_IsDragEnabled},
  {"IsDropEnabled", Panel_IsDropEnabled},
  {"IsEnabled", Panel_IsEnabled},
  {"IsKeyBindingChainToParentAllowed", Panel_IsKeyBindingChainToParentAllowed},
  {"IsKeyBoardInputEnabled", Panel_IsKeyBoardInputEnabled},
  {"IsKeyOverridden", Panel_IsKeyOverridden},
  {"IsKeyRebound", Panel_IsKeyRebound},
  {"IsLayoutInvalid", Panel_IsLayoutInvalid},
  {"IsMouseInputDisabledForThisPanel", Panel_IsMouseInputDisabledForThisPanel},
  {"IsMouseInputEnabled", Panel_IsMouseInputEnabled},
  {"IsOpaque", Panel_IsOpaque},
  {"IsPopup", Panel_IsPopup},
  {"SetPopupStayAtBack", Panel_SetPopupStayAtBack},
  {"IsProportional", Panel_IsProportional},
  {"IsRightAligned", Panel_IsRightAligned},
  {"IsStartDragWhenMouseExitsPanel", Panel_IsStartDragWhenMouseExitsPanel},
  {"IsTriplePressAllowed", Panel_IsTriplePressAllowed},
  {"IsValidKeyBindingsContext", Panel_IsValidKeyBindingsContext},
  {"IsVisible", Panel_IsVisible},
  {"SetRenderInScreenshots", Panel_SetRenderInScreenshots},
  {"IsWorldClicker", Panel_IsWorldClicker},
  {"SetWorldClicker", Panel_SetWorldClicker},
  {"DrawFilledRect", Panel_DrawFilledRect},
  {"DrawOutlinedRect", Panel_DrawOutlinedRect},
  {"DrawTexturedRect", Panel_DrawTexturedRect},
  // HL2SB: GMod spells this IsHovered - DButton and DPanel call self:IsHovered()
  // throughout derma - but this fork only ever bound IsCursorOver, so every such
  // call died on a nil method.  Same function, GMod's name.
  {"IsHovered", Panel_IsCursorOver},
  {"IsWithin", Panel_IsWithin},
  {"IsWithinTraverse", Panel_IsWithinTraverse},
  {"KB_AddBoundKey", Panel_KB_AddBoundKey},
  {"KB_ChainToMap", Panel_KB_ChainToMap},
  {"KeyCodeToString", Panel_KeyCodeToString},
  {"LocalToScreen", Panel_LocalToScreen},
  {"MakePopup", Panel_MakePopup},
  {"MakeReadyForUse", Panel_MakeReadyForUse},
  {"IsMarkedForDeletion", Panel_IsMarkedForDeletion},
  {"IsOurChild", Panel_IsOurChild},
  {"MarkForDeletion", Panel_MarkForDeletion},
  {"MoveToBack", Panel_MoveToBack},
  {"FocusNext", Panel_FocusNext},
  {"MoveToFront", Panel_MoveToFront},
  {"OnCommand", Panel_OnCommand},
  {"OnCursorEntered", Panel_OnCursorEntered},
  {"OnCursorExited", Panel_OnCursorExited},
  {"OnCursorMoved", Panel_OnCursorMoved},
  {"OnDelete", Panel_OnDelete},
  {"OnDraggablePanelPaint", Panel_OnDraggablePanelPaint},
  {"OnKeyCodePressed", Panel_OnKeyCodePressed},
  {"OnKeyCodeTyped", Panel_OnKeyCodeTyped},
  {"OnKeyFocusTicked", Panel_OnKeyFocusTicked},
  {"OnKillFocus", Panel_OnKillFocus},
  {"OnMouseCaptureLost", Panel_OnMouseCaptureLost},
  {"OnMouseDoublePressed", Panel_OnMouseDoublePressed},
  {"OnMouseFocusTicked", Panel_OnMouseFocusTicked},
  {"OnMousePressed", Panel_OnMousePressed},
  {"OnMouseReleased", Panel_OnMouseReleased},
  {"OnMouseTriplePressed", Panel_OnMouseTriplePressed},
  {"OnMouseWheeled", Panel_OnMouseWheeled},
  {"OnMove", Panel_OnMove},
  {"OnSetFocus", Panel_OnSetFocus},
  {"OnSizeChanged", Panel_OnSizeChanged},
  {"OnThink", Panel_OnThink},
  {"OnTick", Panel_OnTick},
  {"Paint", Panel_Paint},
  {"PaintBackground", Panel_PaintBackground},
  {"PaintBorder", Panel_PaintBorder},
  {"PaintBuildOverlay", Panel_PaintBuildOverlay},
  {"ParentLocalToScreen", Panel_ParentLocalToScreen},
  {"PerformLayout", Panel_PerformLayout},
  {"PostChildPaint", Panel_PostChildPaint},
  {"ReloadKeyBindings", Panel_ReloadKeyBindings},
  {"RemoveActionSignalTarget", Panel_RemoveActionSignalTarget},
  {"RemoveAllKeyBindings", Panel_RemoveAllKeyBindings},
  {"Repaint", Panel_Repaint},
  {"RequestFocus", Panel_RequestFocus},
  {"RevertKeyBindingsToDefault", Panel_RevertKeyBindingsToDefault},
  {"ScreenToLocal", Panel_ScreenToLocal},
  {"SetAllowKeyBindingChainToParent", Panel_SetAllowKeyBindingChainToParent},
  {"SetAlpha", Panel_SetAlpha},
  {"SetAutoDelete", Panel_SetAutoDelete},
  {"SetAutoResize", Panel_SetAutoResize},
  {"SetBgColor", Panel_SetBgColor},
  {"SetBlockDragChaining", Panel_SetBlockDragChaining},
  {"SetBounds", Panel_SetBounds},
  {"SetBuildModeDeletable", Panel_SetBuildModeDeletable},
  {"SetBuildModeEditable", Panel_SetBuildModeEditable},
  {"SetDragEnabled", Panel_SetDragEnabled},
  {"SetDragSTartTolerance", Panel_SetDragSTartTolerance},
  {"SetDropEnabled", Panel_SetDropEnabled},
  {"SetEnabled", Panel_SetEnabled},
  {"SetFgColor", Panel_SetFgColor},
  {"SetKeyBoardInputEnabled", Panel_SetKeyBoardInputEnabled},
  {"SetMinimumSize", Panel_SetMinimumSize},
  {"SetMouseInputEnabled", Panel_SetMouseInputEnabled},
  {"SetName", Panel_SetName},
  {"SetPaintBackgroundEnabled", Panel_SetPaintBackgroundEnabled},
  {"SetPaintBackgroundType", Panel_SetPaintBackgroundType},
  {"SetPaintBorderEnabled", Panel_SetPaintBorderEnabled},
  {"SetPaintEnabled", Panel_SetPaintEnabled},
  {"SetParent", Panel_SetParent},
  {"SetPinCorner", Panel_SetPinCorner},
  {"SetPos", Panel_SetPos},
  {"SetPostChildPaintEnabled", Panel_SetPostChildPaintEnabled},
  {"SetProportional", Panel_SetProportional},
  {"SetScheme", Panel_SetScheme},
  {"SetSilentMode", Panel_SetSilentMode},
  {"SetSize", Panel_SetSize},
  {"SetPaintedManually", Panel_SetPaintedManually},
  {"PaintManual", Panel_PaintManual},
  {"SetSkipChildDuringPainting", Panel_SetSkipChildDuringPainting},
  {"SetStartDragWhenMouseExitsPanel", Panel_SetStartDragWhenMouseExitsPanel},
  {"SetTabPosition", Panel_SetTabPosition},
  {"SetTall", Panel_SetTall},
  {"SetTriplePressAllowed", Panel_SetTriplePressAllowed},
  {"SetVisible", Panel_SetVisible},
  {"SetVerticalScrollbarEnabled", Panel_SetVerticalScrollbarEnabled},
  {"AppendText", Panel_AppendText},
  {"InsertColorChange", Panel_InsertColorChange},
  // HL2SB: GMod's Panel-level convar pair (see the comment at Panel_SetConVar).
  {"SetConVar", Panel_SetConVar},
  {"ConVarChanged", Panel_ConVarChanged},
  {"SetWide", Panel_SetWide},
  {"SetZPos", Panel_SetZPos},
  // HL2SB: GMod's names for the rest of what Derma controls call.
  {"SetFocusTopLevel", Panel_SetFocusTopLevel},
  {"SetCursor", Panel_SetCursor},
  {"MouseCapture", Panel_MouseCapture},
  {"Remove", Panel_Remove},
  {"IsValid", Panel_IsValid},
  // HL2SB: the same function under GMod's second spelling.
  {"Valid", Panel_IsValid},
  {"CenterVertical", Panel_CenterVertical},
  {"CenterHorizontal", Panel_CenterHorizontal},
  {"ShouldHandleInputMessage", Panel_ShouldHandleInputMessage},
  {"StringToKeyCode", Panel_StringToKeyCode},
  {"__index", Panel___index},
  {"__newindex", Panel___newindex},
  {"__gc", Panel___gc},
  {"__eq", Panel___eq},
  {"__tostring", Panel___tostring},
  {NULL, NULL}
};


static int luasrc_GetHUDPanel (lua_State *L) {
  if (Panel *pPanel = GetClientHudPanel())
    lua_pushpanel(L, pPanel);
  else
    lua_pushnil(L);
  return 1;
}

static int luasrc_VGui_GetGameUIPanel (lua_State *L) {
  lua_pushpanel(L, VGui_GetGameUIPanel());
  return 1;
}

static int luasrc_VGui_GetClientLuaRootPanel (lua_State *L) {
  lua_pushpanel(L, VGui_GetClientLuaRootPanel());
  return 1;
}


static const luaL_Reg Panel_funcs[] = {
  {"VGui_GetGameUIPanel", luasrc_VGui_GetGameUIPanel},
  {"VGui_GetClientLuaRootPanel", luasrc_VGui_GetClientLuaRootPanel},
  {NULL, NULL}
};


/*
** Open Panel object
*/
LUALIB_API int luaopen_Panel (lua_State *L) {
  VGUI_SetScreenshotPanelVisibleCallback( Panel_ShouldRenderInScreenshot );
  VGUI_SetLayoutDebugCallback( Panel_VisualizeLayout );
  luaL_newmetatable(L, "Panel");
  luaL_register(L, NULL, Panelmeta);
  static const luaL_Reg menuMethods[] = {
    {"SetOpenLinksExternally", Panel_HTMLSetOpenLinksExternally},
    {NULL, NULL},
  };
  static const luaL_Reg clientMethods[] = {
    {"GetHTMLMaterial", Panel_HTMLGetMaterial},
    {"ParentToHUD", Panel_ParentToHUD},
    {"SetPlayer", HL2SB_LuaAvatarSetPlayer},
    {"SetSteamID", HL2SB_LuaAvatarSetSteamID},
    {"UpdateHTMLTexture", Panel_HTMLUpdate},
    {NULL, NULL},
  };
  luaL_register(L, NULL, L == LGameUI ? menuMethods : clientMethods);
  lua_pushstring(L, "panel");
  lua_setfield(L, -2, "__type");  /* metatable.__type = "panel" */
  luaL_register(L, "_G", Panel_funcs);
  lua_pop(L, 1);
  if (L != LGameUI) {
    lua_pushcfunction(L, luasrc_GetHUDPanel);
    lua_setglobal(L, "GetHUDPanel");
  }
  // Andrew; Don't be mislead, INVALID_PANEL is not NULL internally, but we
  // need a name other than NULL, because NULL has already been assigned as an
  // entity.
  lua_pushpanel(L, (Panel *)0);
  lua_setglobal(L, "INVALID_PANEL");  /* set global INVALID_PANEL */
  return 1;
}

