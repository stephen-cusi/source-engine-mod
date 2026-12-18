//===== Copyright © 1996-2005, Valve Corporation, All rights reserved. ======//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

#define LIInput_cpp

#include <cbase.h>
#include "vgui/IInput.h"
#include "vgui_controls/Controls.h"
#include <luamanager.h>
#include "luasrclib.h"
#include "vgui_controls/lPanel.h"
#include "inputsystem/iinputsystem.h"
#include "tier2/tier2.h"
#include "c_basecombatweapon.h"
#include "lbasecombatweapon_shared.h"
#include "client_factorylist.h"
#include "engine/iopgmcommandalias.h"
#include <climits>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

static int OPGM_InputTranslateAlias( lua_State *L )
{
  const char *name = luaL_checkstring( L, 1 );
  static IOPGMCommandAlias *aliases = NULL;
  if ( !aliases )
  {
    factorylist_t factories;
    FactoryList_Retrieve( factories );
    if ( factories.appSystemFactory )
      aliases = static_cast<IOPGMCommandAlias *>( factories.appSystemFactory( OPGM_COMMAND_ALIAS_VERSION, NULL ) );
  }
  const char *value = aliases ? aliases->TranslateAlias( name ) : NULL;
  if ( !value )
    return 0;
  lua_pushstring( L, value );
  return 1;
}

static int input_CandidateListStartsAtOne (lua_State *L) {
  lua_pushboolean(L, input()->CandidateListStartsAtOne());
  return 1;
}

static int input_GetAppModalSurface (lua_State *L) {
  lua_pushpanel(L, input()->GetAppModalSurface());
  return 1;
}

static int input_GetCandidateListCount (lua_State *L) {
  lua_pushinteger(L, input()->GetCandidateListCount());
  return 1;
}

static int input_GetCandidateListPageSize (lua_State *L) {
  lua_pushinteger(L, input()->GetCandidateListPageSize());
  return 1;
}

static int input_GetCandidateListPageStart (lua_State *L) {
  lua_pushinteger(L, input()->GetCandidateListPageStart());
  return 1;
}

static int input_GetCandidateListSelectedItem (lua_State *L) {
  lua_pushinteger(L, input()->GetCandidateListSelectedItem());
  return 1;
}

static int input_GetCurrentIMEHandle (lua_State *L) {
  lua_pushinteger(L, input()->GetCurrentIMEHandle());
  return 1;
}

// HL2SB: GMod's input.GetCursorPos -- this was the ONE binding the GMod spawn
// menu cannot open without.
//
// The block below used to be commented out because it called
// input()->GetCursorPos__USE_VCR_MODE(), which this fork's IInput never
// declared (public/vgui/IInput.h only has GetCursorPos at :62).  The name was
// a GMod-ism; the plain one is what exists here.
//
// Why it is load-critical: GMod's lua/includes/util.lua:520 defines
//
//     function RememberCursorPosition()  local x, y = input.GetCursorPos() ...
//     function RestoreCursorPosition()   input.SetCursorPos( x, y ) ...
//
// and gamemodes/sandbox/gamemode/spawnmenu/spawnmenu.lua:90 calls
// RestoreCursorPosition() as the FIRST statement of PANEL:Open().  A nil
// input.GetCursorPos made RememberCursorPosition throw, so PANEL:Open() aborted
// before self:SetVisible( true ) / self:MakePopup() ever ran -- "+menu" would
// appear to do nothing at all.  (RememberCursorPosition is called from
// spawnmenu.lua:126 and contextmenu.lua:74 in the same way.)
static int input_GetCursorPos (lua_State *L) {
  int x = 0, y = 0;
  if (!engine || engine->IsActiveApp()) input()->GetCursorPos(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int input_GetCursorPosition (lua_State *L) {
  int x, y;
  input()->GetCursorPosition(x, y);
  lua_pushinteger(L, x);
  lua_pushinteger(L, y);
  return 2;
}

static int input_GetEnglishIMEHandle (lua_State *L) {
  lua_pushinteger(L, input()->GetEnglishIMEHandle());
  return 1;
}

static int input_PushPanelOrNil(lua_State *L, VPANEL panel) {
  if (!panel) return 0;
  lua_pushpanel(L, panel);
  if (!lua_topanel(L, -1)) {
    lua_pop(L, 1);
    return 0;
  }
  return 1;
}

static int input_GetFocus (lua_State *L) {
  return input_PushPanelOrNil(L, input()->GetFocus());
}

static int input_GetModalSubTree (lua_State *L) {
  lua_pushpanel(L, input()->GetModalSubTree());
  return 1;
}

static int input_GetMouseCapture (lua_State *L) {
  lua_pushpanel(L, input()->GetMouseCapture());
  return 1;
}

static int input_GetMouseOver (lua_State *L) {
  return input_PushPanelOrNil(L, input()->GetMouseOver());
}

static int input_GetShouldInvertCompositionString (lua_State *L) {
  lua_pushboolean(L, input()->GetShouldInvertCompositionString());
  return 1;
}

static int input_IsKeyDown (lua_State *L) {
  // HL2SB: GMod only accepts keyboard codes here (an out-of-range code pushes
  // false) -- the vgui key state array must not be indexed with garbage.
  const double value = luaL_checknumber(L, 1);
  if ( !(value > -1.0 && value < (double)KEY_COUNT) ) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, input()->IsKeyDown((KeyCode)(int)value));
  return 1;
}

static int input_IsShiftDown (lua_State *L) {
  lua_pushboolean(L, input()->IsKeyDown(KEY_LSHIFT) || input()->IsKeyDown(KEY_RSHIFT));
  return 1;
}

static int input_IsControlDown (lua_State *L) {
  lua_pushboolean(L, input()->IsKeyDown(KEY_LCONTROL) || input()->IsKeyDown(KEY_RCONTROL));
  return 1;
}

static int input_IsMouseDown (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  const bool valid = value > (double)MOUSE_FIRST - 1.0 && value < (double)MOUSE_LAST + 1.0;
  lua_pushboolean(L, valid && input()->IsMouseDown((MouseCode)(int)value));
  return 1;
}

static int input_IsButtonDown( lua_State *L )
{
  const double code = luaL_checknumber( L, 1 );
  lua_pushboolean( L, code > -1.0 && code < (double)BUTTON_CODE_LAST && g_pInputSystem &&
    g_pInputSystem->IsButtonDown( (ButtonCode_t)(int)code ) );
  return 1;
}

static int input_OnChangeIME (lua_State *L) {
  input()->OnChangeIME(luaL_checkboolean(L, 1));
  return 0;
}

static int input_OnChangeIMEByHandle (lua_State *L) {
  input()->OnChangeIMEByHandle(luaL_checkint(L, 1));
  return 0;
}

static int input_OnChangeIMEConversionModeByHandle (lua_State *L) {
  input()->OnChangeIMEConversionModeByHandle(luaL_checkint(L, 1));
  return 0;
}

static int input_OnChangeIMESentenceModeByHandle (lua_State *L) {
  input()->OnChangeIMESentenceModeByHandle(luaL_checkint(L, 1));
  return 0;
}

static int input_OnIMEChangeCandidates (lua_State *L) {
  input()->OnIMEChangeCandidates();
  return 0;
}

static int input_OnIMECloseCandidates (lua_State *L) {
  input()->OnIMECloseCandidates();
  return 0;
}

static int input_OnIMEComposition (lua_State *L) {
  input()->OnIMEComposition(luaL_checkint(L, 1));
  return 0;
}

static int input_OnIMEEndComposition (lua_State *L) {
  input()->OnIMEEndComposition();
  return 0;
}

static int input_OnIMERecomputeModes (lua_State *L) {
  input()->OnIMERecomputeModes();
  return 0;
}

static int input_OnIMEShowCandidates (lua_State *L) {
  input()->OnIMEShowCandidates();
  return 0;
}

static int input_OnIMEStartComposition (lua_State *L) {
  input()->OnIMEStartComposition();
  return 0;
}

static int input_OnInputLanguageChanged (lua_State *L) {
  input()->OnInputLanguageChanged();
  return 0;
}

static int input_OnKeyCodeUnhandled (lua_State *L) {
  input()->OnKeyCodeUnhandled(luaL_checkint(L, 1));
  return 0;
}

static int input_RegisterKeyCodeUnhandledListener (lua_State *L) {
  input()->RegisterKeyCodeUnhandledListener(luaL_checkvpanel(L, 1));
  return 0;
}

static int input_ReleaseAppModalSurface (lua_State *L) {
  input()->ReleaseAppModalSurface();
  return 0;
}

static int input_ReleaseModalSubTree (lua_State *L) {
  input()->ReleaseModalSubTree();
  return 0;
}

static int input_SetAppModalSurface (lua_State *L) {
  input()->SetAppModalSurface(luaL_checkvpanel(L, 1));
  return 0;
}

static int input_SetCandidateListPageStart (lua_State *L) {
  input()->SetCandidateListPageStart(luaL_checkint(L, 1));
  return 0;
}

static int input_SetCandidateWindowPos (lua_State *L) {
  input()->SetCandidateWindowPos(luaL_checkint(L, 1), luaL_checkint(L, 2));
  return 0;
}

static int input_SetCursorPos (lua_State *L) {
  // ARC9 adds frame-scaled gamepad movement to the current cursor position.
  int position[2];
  for ( int i = 0; i < 2; ++i ) {
    const double value = luaL_checknumber(L, i + 1);
    if ( !( value > static_cast<double>(INT_MIN) - 1.0 &&
            value < static_cast<double>(INT_MAX) + 1.0 ) )
      return luaL_argerror(L, i + 1, "cursor coordinate out of range");
    position[i] = static_cast<int>(value);
  }
  input()->SetCursorPos(position[0], position[1]);
  return 0;
}

static int input_SetModalSubTree (lua_State *L) {
  input()->SetModalSubTree(luaL_checkvpanel(L, 1), luaL_checkvpanel(L, 2), luaL_optboolean(L, 3, true));
  return 0;
}

static int input_SetModalSubTreeReceiveMessages (lua_State *L) {
  input()->SetModalSubTreeReceiveMessages(luaL_checkboolean(L, 1));
  return 0;
}

static int input_SetMouseCapture (lua_State *L) {
  input()->SetMouseCapture(luaL_checkvpanel(L, 1));
  return 0;
}

static int input_SetMouseCaptureEx (lua_State *L) {
  input()->SetMouseCaptureEx(luaL_checkvpanel(L, 1), (MouseCode)luaL_checkint(L, 2));
  return 0;
}

static int input_SetMouseFocus (lua_State *L) {
  input()->SetMouseFocus(luaL_checkvpanel(L, 1));
  return 0;
}

static int input_ShouldModalSubTreeReceiveMessages (lua_State *L) {
  lua_pushboolean(L, input()->ShouldModalSubTreeReceiveMessages());
  return 1;
}

static int input_UnregisterKeyCodeUnhandledListener (lua_State *L) {
  input()->UnregisterKeyCodeUnhandledListener(luaL_checkvpanel(L, 1));
  return 0;
}

static int input_WasKeyPressed (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > -1.0 && value < (double)KEY_COUNT && input()->WasKeyPressed((KeyCode)(int)value));
  return 1;
}

static int input_WasKeyReleased (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > -1.0 && value < (double)KEY_COUNT && input()->WasKeyReleased((KeyCode)(int)value));
  return 1;
}

static int input_WasKeyTyped (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > -1.0 && value < (double)KEY_COUNT && input()->WasKeyTyped((KeyCode)(int)value));
  return 1;
}

static int input_WasMouseDoublePressed (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > (double)MOUSE_FIRST - 1.0 && value < (double)MOUSE_LAST + 1.0 && input()->WasMouseDoublePressed((MouseCode)(int)value));
  return 1;
}

static int input_WasMousePressed (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > (double)MOUSE_FIRST - 1.0 && value < (double)MOUSE_LAST + 1.0 && input()->WasMousePressed((MouseCode)(int)value));
  return 1;
}

static int input_WasMouseReleased (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  lua_pushboolean(L, value > (double)MOUSE_FIRST - 1.0 && value < (double)MOUSE_LAST + 1.0 && input()->WasMouseReleased((MouseCode)(int)value));
  return 1;
}


// ---------------------------------------------------------------------------
// HL2SB: GMod's input key-trapping API.
//
// lua/vgui/dbinder.lua is its main user (StartKeyTrapping on click, then
// IsKeyTrapping + CheckKeyTrapping every frame until a key arrives), and
// gamemodes/base/gamemode/cl_spawnmenu.lua:15 calls input.IsKeyTrapping() too.
//
// GMod added these to its own copy of vgui's IInput; this fork's
// public/vgui/IInput.h has none of them, and the only definitions in the tree
// lived in modules/gmod_compatibility/sh_init.lua, which is inert behind
// GMOD_COMPATIBILITY = false.  The primitives do exist on the engine side:
// IVEngineClient::StartKeyTrapMode / CheckDoneKeyTrapping (public/cdll_int.h:278-279)
// and IInput::GetKeyCodeText (public/vgui/IInput.h:53).
//
// GMod's semantics, all kept:
//   input.StartKeyTrapping() - start trapping the keyboard
//   input.IsKeyTrapping()    - true until the trapped key has been read
//   input.CheckKeyTrapping() - the pressed key's code, nil while no key has been
//                              pressed; reading it ends the trap and the key is
//                              consumed (GMod's function does the same)
//   input.GetKeyName( code ) - the key's display name, nil for a code that is not
//                              a keyboard key
// ---------------------------------------------------------------------------
static bool s_bHL2SBKeyTrapping = false;

static int input_StartKeyTrapping (lua_State *L) {
  engine->StartKeyTrapMode();
  s_bHL2SBKeyTrapping = true;
  return 0;
}

static int input_IsKeyTrapping (lua_State *L) {
  lua_pushboolean(L, s_bHL2SBKeyTrapping);
  return 1;
}

static int input_CheckKeyTrapping (lua_State *L) {
  ButtonCode_t code = BUTTON_CODE_INVALID;
  if ( !engine->CheckDoneKeyTrapping(code) ) return 0;

  s_bHL2SBKeyTrapping = false;

  lua_pushinteger(L, (int)code);
  return 1;
}

static int input_GetKeyName (lua_State *L) {
  const double code = luaL_checknumber(L, 1);
  if (!(code >= BUTTON_CODE_NONE + 1.0 && code < (double)BUTTON_CODE_LAST) || !g_pInputSystem)
    return 0;

  const char *name = g_pInputSystem->ButtonCodeToString((ButtonCode_t)(int)code);
  if (!name || !name[0])
    return 0;

  lua_pushstring(L, name);
  return 1;
}

/*
** HL2SB: GMod's input.LookupBinding( binding, exact ).
**
** The engine primitive is right there - IVEngineClient::Key_LookupBinding strips a leading
** '+' ("+use" -> "E"), Key_LookupBindingExact keeps it (public/cdll_int.h:272 + :549) - and
** public/lua/lcdll_int.cpp:333 already exposes it as engine.Key_LookupBinding.  GMod spells
** it on the input library, which is why the call was a nil method here.
**
** cod_c4 reads the pick-up key with it while drawing its HUD prompt
** (addons/cod_c4/lua/entities/cod-c4/cl_init.lua:60):
**     local useKey = input.LookupBinding( "+reload" ) or "R"
** As a nil method the call raised instead of returning nil, so the HUD callback died on
** that line and the "Press R to Pick Up C4" text was never drawn.
*/
static int input_LookupBinding (lua_State *L) {
  const char *pszBinding = luaL_checkstring(L, 1);
  const char *pszKey;

  if ( lua_toboolean(L, 2) )
    pszKey = engine->Key_LookupBindingExact(pszBinding);
  else
    pszKey = engine->Key_LookupBinding(pszBinding);

  if ( pszKey == NULL ) return 0;
  lua_pushstring(L, pszKey);

  return 1;
}

static int input_LookupKeyBinding (lua_State *L) {
  const double value = luaL_checknumber(L, 1);
  if (!(value > -1.0 && value < (double)BUTTON_CODE_LAST)) return 0;
  const char *binding = engine->Key_BindingForKey((ButtonCode_t)(int)value);
  if (!binding) return 0;
  lua_pushstring(L, binding);
  return 1;
}


extern void HL2SB_SelectWeapon( C_BaseCombatWeapon *weapon );

static int input_SelectWeapon( lua_State *L ) {
  C_BaseCombatWeapon *weapon = lua_toweapon( L, 1 );
  if ( !weapon ) return luaL_error( L, "Weapon is NULL/Not a Weapon" );
  HL2SB_SelectWeapon( weapon );
  return 0;
}

static int input_GetAnalogValue( lua_State *L ) {
  const double value = luaL_checknumber( L, 1 );
  const int code = ( value > -2147483649.0 && value < 2147483648.0 )
    ? (int)value : (-2147483647 - 1);
  int localCode = code;
#if defined( LINUX )
  if ( code == 7 ) localCode = JOYSTICK_AXIS( 0, JOY_AXIS_R );
  if ( code == 8 ) localCode = JOYSTICK_AXIS( 0, JOY_AXIS_U );
#endif
  lua_pushnumber( L, localCode >= 0 && localCode <= 27 && localCode < ANALOG_CODE_LAST
    ? g_pInputSystem->GetAnalogValue( (AnalogCode_t)localCode ) : 0 );
  return 1;
}

static int input_GetKeyCode( lua_State *L ) {
  lua_pushnumber( L, g_pInputSystem->StringToButtonCode( luaL_checkstring( L, 1 ) ) );
  return 1;
}

static const luaL_Reg inputlib[] = {
  {"GetAnalogValue", input_GetAnalogValue},
  {"GetKeyCode", input_GetKeyCode},
  {"SelectWeapon", input_SelectWeapon},
  {"CandidateListStartsAtOne",   input_CandidateListStartsAtOne},
  {"CheckKeyTrapping",   input_CheckKeyTrapping},
  {"GetKeyName",   input_GetKeyName},
  {"LookupBinding",   input_LookupBinding},
  {"LookupKeyBinding", input_LookupKeyBinding},
  {"IsKeyTrapping",   input_IsKeyTrapping},
  {"StartKeyTrapping",   input_StartKeyTrapping},
  {"GetAppModalSurface",   input_GetAppModalSurface},
  {"GetCandidateListCount",   input_GetCandidateListCount},
  {"GetCandidateListPageSize",   input_GetCandidateListPageSize},
  {"GetCandidateListPageStart",   input_GetCandidateListPageStart},
  {"GetCandidateListSelectedItem",   input_GetCandidateListSelectedItem},
  {"GetCurrentIMEHandle",   input_GetCurrentIMEHandle},
//  {"GetCursorPos__USE_VCR_MODE",   input_GetCursorPos__USE_VCR_MODE},
  // HL2SB: GMod's spelling.  See the comment on input_GetCursorPos above.
  {"GetCursorPos",   input_GetCursorPos},
  {"GetCursorPosition",   input_GetCursorPosition},
  {"GetEnglishIMEHandle",   input_GetEnglishIMEHandle},
  {"GetFocus",   input_GetFocus},
  {"GetModalSubTree",   input_GetModalSubTree},
  {"GetMouseCapture",   input_GetMouseCapture},
  {"GetMouseOver",   input_GetMouseOver},
  {"GetShouldInvertCompositionString",   input_GetShouldInvertCompositionString},
  {"IsKeyDown",   input_IsKeyDown},
  {"IsShiftDown",   input_IsShiftDown},
  {"IsControlDown",   input_IsControlDown},
  {"IsMouseDown",   input_IsMouseDown},
  {"OnChangeIME",   input_OnChangeIME},
  {"OnChangeIMEByHandle",   input_OnChangeIMEByHandle},
  {"OnChangeIMEConversionModeByHandle",   input_OnChangeIMEConversionModeByHandle},
  {"OnChangeIMESentenceModeByHandle",   input_OnChangeIMESentenceModeByHandle},
  {"OnIMEChangeCandidates",   input_OnIMEChangeCandidates},
  {"OnIMECloseCandidates",   input_OnIMECloseCandidates},
  {"OnIMEComposition",   input_OnIMEComposition},
  {"OnIMEEndComposition",   input_OnIMEEndComposition},
  {"OnIMERecomputeModes",   input_OnIMERecomputeModes},
  {"OnIMEShowCandidates",   input_OnIMEShowCandidates},
  {"OnIMEStartComposition",   input_OnIMEStartComposition},
  {"OnInputLanguageChanged",   input_OnInputLanguageChanged},
  {"OnKeyCodeUnhandled",   input_OnKeyCodeUnhandled},
  {"RegisterKeyCodeUnhandledListener",   input_RegisterKeyCodeUnhandledListener},
  {"ReleaseAppModalSurface",   input_ReleaseAppModalSurface},
  {"ReleaseModalSubTree",   input_ReleaseModalSubTree},
  {"SetAppModalSurface",   input_SetAppModalSurface},
  {"SetCandidateListPageStart",   input_SetCandidateListPageStart},
  {"SetCandidateWindowPos",   input_SetCandidateWindowPos},
  {"SetCursorPos",   input_SetCursorPos},
  {"SetModalSubTree",   input_SetModalSubTree},
  {"SetModalSubTreeReceiveMessages",   input_SetModalSubTreeReceiveMessages},
  {"SetMouseCapture",   input_SetMouseCapture},
  {"SetMouseCaptureEx",   input_SetMouseCaptureEx},
  {"SetMouseFocus",   input_SetMouseFocus},
  {"ShouldModalSubTreeReceiveMessages",   input_ShouldModalSubTreeReceiveMessages},
  {"UnregisterKeyCodeUnhandledListener",   input_UnregisterKeyCodeUnhandledListener},
  {"WasKeyPressed",   input_WasKeyPressed},
  {"WasKeyReleased",   input_WasKeyReleased},
  {"WasKeyTyped",   input_WasKeyTyped},
  {"WasMouseDoublePressed",   input_WasMouseDoublePressed},
  {"WasMousePressed",   input_WasMousePressed},
  {"WasMouseReleased",   input_WasMouseReleased},
  {NULL, NULL}
};


/*
** Open input library
*/
LUALIB_API int luaopen_input (lua_State *L) {
  luaL_register(L, LUA_INPUTLIBNAME, inputlib);
  static const struct { const char *name; int value; } analogCodes[] = {
    {"ANALOG_MOUSE_X", 0}, {"ANALOG_MOUSE_Y", 1}, {"ANALOG_MOUSE_WHEEL", 3},
    {"ANALOG_JOY_X", 4}, {"ANALOG_JOY_Y", 5}, {"ANALOG_JOY_Z", 6},
    {"ANALOG_JOY_R", 7}, {"ANALOG_JOY_U", 8}, {"ANALOG_JOY_V", 9},
  };
  for ( unsigned int i = 0; i < sizeof( analogCodes ) / sizeof( analogCodes[0] ); ++i ) {
    lua_pushinteger( L, analogCodes[i].value );
    lua_setglobal( L, analogCodes[i].name );
  }
  lua_pushcfunction( L, input_IsButtonDown );
  lua_setfield( L, -2, "IsButtonDown" );
  if ( L != LGameUI )
  {
    lua_pushcfunction( L, OPGM_InputTranslateAlias );
    lua_setfield( L, -2, "TranslateAlias" );
  }
  return 1;
}
