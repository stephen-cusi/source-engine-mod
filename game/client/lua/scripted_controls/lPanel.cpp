//========= Copyright © 1996-2005, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//


#include <cbase.h>
#include <vgui_int.h>
#include <luamanager.h>
#include <vgui_controls/lPanel.h>

#include <scripted_controls/lPanel.h>
#include <vgui/IPanel.h>
#include <vgui_controls/EditablePanel.h>
#include <vgui_controls/FocusNavGroup.h>

// memdbgon must be the last include file in a .cpp file!!!
#include <tier0/memdbgon.h>

using namespace vgui;

extern bool HL2SB_LuaPanelBeginPaint(lua_State *state, vgui::Panel *panel);
extern void HL2SB_LuaPanelEndPaint(bool previous);
extern void HL2SB_LuaPanelSetHovered(lua_State *state, vgui::Panel *panel, bool hovered);

#ifdef LUA_SDK
// HL2SB (2026-09-27): shared Think/OnThink probe lives in luamanager.h
// (HL2SB_LuaPanelHasMethod) -- LFrame and LModelPanel do not derive from
// LPanel and need the same fallback.  Kept as a local alias so the dispatch
// sites below read the same.
static bool HL2SB_PanelHasMethod( LPanel *pPanel, const char *pszName )
{
	return HL2SB_LuaPanelHasMethod( pPanel->m_lua_State, pPanel->m_nTableReference, pszName );
}
#endif

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
LPanel::LPanel(Panel *parent, const char *panelName, lua_State *L) : Panel(parent, panelName)
{
#if defined( LUA_SDK )
	m_lua_State = L;
	m_nTableReference = LUA_NOREF;
	m_nRefCount = 0;

	// HL2SB (2026-10-13): GMod finalizes a state's panels through the panel
	// metatable's __gc when the state is collected; this fork rebuilds the
	// state per level, so the lifecycle is an explicit registry that
	// luasrc_shutdown() sweeps (HL2SB_LuaPanelsDeleteForState below).
	HL2SB_LuaPanelTrack( this, L );
#endif // LUA_SDK

	// HL2SB: GMod calls the Lua field PaintOver after a panel and all of its
	// children have painted, and a good deal of GMod Lua depends on it:
	//
	//   lua/includes/extensions/client/panel/dragdrop.lua:472 SetDropTarget
	//       (the magenta drop indicator while dragging)
	//   lua/includes/extensions/client/panel/selections.lua:157 StartBoxSelection
	//       (the selection rectangle)
	//   lua/vgui/DColorCube.lua:193 / DColorPalette.lua:267 (this fork's own ports -
	//       both documented "GMod draws the frame here" and neither ever ran)
	//   DPanelSelect (highlighting the active entry), SpawnIcon (hover overlay),
	//       MatSelect, propselect ...
	//
	// vgui2 has the exact hook for that point in the frame: Panel::PaintTraverse()
	// calls PostChildPaint() once all children are done -- but only when the panel
	// has POST_CHILD_PAINT_ENABLED set (vgui2/vgui_controls/Panel.cpp:1291), and
	// SetPostChildPaintEnabled() does NOT propagate to children
	// (Panel.cpp:3786).  Only the root panel set it until now
	// (hl2/vgui_rootpanel_hl2.cpp:124), so the Lua dispatch in
	// LPanel::PostChildPaint below -- and therefore every PaintOver in the
	// codebase -- was dead code.
	SetPostChildPaintEnabled( true );
}

//-----------------------------------------------------------------------------
// Purpose: Destructor
//-----------------------------------------------------------------------------
LPanel::~LPanel()
{
#if defined( LUA_SDK )
	BEGIN_LUA_CALL_PANEL_METHOD("OnRemove");
	END_LUA_CALL_PANEL_METHOD(0, 0);
	HL2SB_LuaPanelUntrack( this );
	HL2SB_LuaPanelUnref( m_lua_State, m_nTableReference );
	/* HL2SB (2026-10-06): luaL_unref leaves a tombstone number in the freed
	** registry slot; reset the field so no later reader can hand that number
	** back to lua_getref (see lua_isrefvalid in lua_compat.cpp). */
	m_nTableReference = LUA_NOREF;
#endif // LUA_SDK
}

#if defined( LUA_SDK )
//-----------------------------------------------------------------------------
// HL2SB (2026-10-13): the scripted-panel registry backing
// HL2SB_LuaPanelsDeleteForState().  GMod deletes a state's panels with the
// state (panel userdata __gc); this fork closes the client state on every
// level load while panels parented to surviving vgui subtrees (HUD viewport
// children, popups) would otherwise keep living with a cached, freed
// lua_State.  luasrc_shutdown() sweeps the dying state's records through
// Panel::MarkForDeletion() BEFORE lua_close(): the actual C++ teardown is
// deferred to the next vgui frame (the loading screen keeps pumping), by
// which time the destructor's unref is live-state gated and no-ops.
//-----------------------------------------------------------------------------
struct HL2SB_LuaPanelRecord_t
{
	vgui::Panel	*pPanel;
	lua_State	*pState;
};

static CUtlVector<HL2SB_LuaPanelRecord_t> s_LuaPanels;

void HL2SB_LuaPanelTrack( vgui::Panel *pPanel, lua_State *pState )
{
	if ( pPanel == NULL || pState == NULL )
		return;

#ifdef DBGFLAG_ASSERT
	for ( int i = 0; i < s_LuaPanels.Count(); ++i )
	{
		AssertMsg( s_LuaPanels[i].pPanel != pPanel,
			"scripted panel tracked twice (%s)", pPanel->GetName() ? pPanel->GetName() : "?" );
	}
#endif

	int iRecord = s_LuaPanels.AddToTail();
	s_LuaPanels[iRecord].pPanel = pPanel;
	s_LuaPanels[iRecord].pState = pState;
	// The menu's crosshair command creates the owner before any child controls.
	extern void HL2SB_MenuTrackTransientPanel( vgui::Panel *panel, lua_State *state );
	HL2SB_MenuTrackTransientPanel( pPanel, pState );
}

void HL2SB_LuaPanelUntrack( vgui::Panel *pPanel )
{
	if ( pPanel == NULL )
		return;

	for ( int i = 0; i < s_LuaPanels.Count(); ++i )
	{
		if ( s_LuaPanels[i].pPanel == pPanel )
		{
			s_LuaPanels.FastRemove( i );
			return;
		}
	}
}

void HL2SB_LuaPanelsDeleteForState( lua_State *pState )
{
	if ( pState == NULL )
		return;

	// Only the topmost panel of each scripted subtree is marked: vgui
	// deletion cascades through children, and a child whose deferred Delete
	// message lands after its parent already destroyed it would otherwise be
	// double-queued.  Descendants are removed by that same cascade.
	CUtlVector<vgui::Panel *> dying;
	for ( int i = 0; i < s_LuaPanels.Count(); ++i )
	{
		if ( s_LuaPanels[i].pState == pState )
			dying.AddToTail( s_LuaPanels[i].pPanel );
	}

	for ( int i = 0; i < dying.Count(); ++i )
	{
		vgui::Panel *pPanel = dying[i];

		bool bParentAlsoDying = false;
		for ( int j = 0; j < dying.Count(); ++j )
		{
			if ( dying[j] == pPanel->GetParent() )
			{
				bParentAlsoDying = true;
				break;
			}
		}

		if ( !bParentAlsoDying )
			pPanel->MarkForDeletion();
	}

	// Records of the dying state stay listed until each destructor untracks
	// itself, which happens when the deferred deletion lands.
}
#endif // LUA_SDK

//-----------------------------------------------------------------------------
// Purpose: Screen size change notification handler
//-----------------------------------------------------------------------------
void LPanel::OnScreenSizeChanged(int nOldWide, int nOldTall)
{
	BaseClass::OnScreenSizeChanged(nOldWide, nOldTall);

#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnScreenSizeChanged" );
		lua_pushinteger( m_lua_State, nOldWide );
		lua_pushinteger( m_lua_State, nOldTall );
	END_LUA_CALL_PANEL_METHOD( 2, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::PaintBorder()
{
	BaseClass::PaintBorder();

#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "PaintBorder" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}


//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::PaintBackground()
{ 
	BaseClass::PaintBackground();

#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "PaintBackground" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::Paint()
{
#ifdef LUA_SDK
	bool previousClip = HL2SB_LuaPanelBeginPaint(m_lua_State, this);
	// HL2SB: GMod passes ( w, h ) to the scripted Paint; this pushed none, so
	// every Derma skin saw nil dimensions and died in derma_gwen's nine-slice
	// arithmetic on a nil 'w'.  Panels are the majority of Derma -- DPanel,
	// DLabel, DButton, DListView and the rest all derive from this.
	BEGIN_LUA_CALL_PANEL_METHOD( "Paint" );
		lua_pushinteger( m_lua_State, GetWide() );
		lua_pushinteger( m_lua_State, GetTall() );
	END_LUA_CALL_PANEL_METHOD( 2, 0 );
	HL2SB_LuaPanelEndPaint(previousClip);
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::PostChildPaint()
{
#ifdef LUA_SDK
	bool previousClip = HL2SB_LuaPanelBeginPaint(m_lua_State, this);
	// HL2SB: the Lua name is GMod's PaintOver, and it is handed ( w, h ) exactly
	// like Paint above (GMod: `function PANEL:PaintOver( w, h )`).  The engine
	// spelling of this hook -- PostChildPaint -- is dispatched nowhere in this
	// fork's Lua (checked: zero hits over lua/**), while PaintOver is what
	// dragdrop.lua, selections.lua, DColorCube and DColorPalette all set, so the
	// GMod name is the one that has to be called here.  The surrounding
	// PushMakeCurrent/PopMakeCurrent in Panel::PaintTraverse (Panel.cpp:1293)
	// already gives us the panel's own drawing origin, which is the space those
	// GMod implementations paint in.
	BEGIN_LUA_CALL_PANEL_METHOD( "PaintOver" );
		lua_pushinteger( m_lua_State, GetWide() );
		lua_pushinteger( m_lua_State, GetTall() );
	END_LUA_CALL_PANEL_METHOD( 2, 0 );
	HL2SB_LuaPanelEndPaint(previousClip);
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Draws a black rectangle around the panel.
//-----------------------------------------------------------------------------
void LPanel::PaintBuildOverlay()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "PaintBuildOverlay" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::PaintBuildOverlay();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::OnChildAdded(VPANEL child)
{
#ifdef LUA_SDK
	// HL2SB: the argument count here was 0 while one value (the child) is pushed
	// on top of the receiver.  BEGIN_LUA_CALL_PANEL_METHOD only counts the
	// receiver, so the pcall was handed nargs = 1 for a [func, self, child]
	// stack: it took SELF (a Panel) as the function and the child as its
	// argument, and died with
	//
	//     attempt to call a Panel value
	//     stack traceback:
	//         [C]: in function 'vgui.Label'      <- whichever C frame created the
	//         [C]: in function 'vgui.CreateX'       child; the C++ call tree under
	//         ...scriptedpanels.lua:50 ...          it is the current Lua frame
	//
	// The error is swallowed (luasrc_pcall only Warnings it), so the child was
	// still added and the only visible damage was that the Lua method never ran
	// at all.  For DDragBase/DListLayout -- the controls whose OnChildAdded does
	// `child:Dock( TOP )` -- that is exactly why a list layout's rows were never
	// docked and the layout kept its 64x24 default height.
	BEGIN_LUA_CALL_PANEL_METHOD( "__hl2sb_PreparedOnChildAdded" );
		lua_pushpanel( m_lua_State, child );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnChildAdded(child);
}

//-----------------------------------------------------------------------------
// Purpose: default message handler
//-----------------------------------------------------------------------------
void LPanel::OnSizeChanged(int newWide, int newTall)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnSizeChanged" );
		lua_pushinteger( m_lua_State, newWide );
		lua_pushinteger( m_lua_State, newTall );
	END_LUA_CALL_PANEL_METHOD( 2, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnSizeChanged(newWide, newTall);
}

//-----------------------------------------------------------------------------
// Purpose: Called every frame the panel is visible, designed to be overridden
//-----------------------------------------------------------------------------
void LPanel::OnThink()
{
#ifdef LUA_SDK
	// HL2SB: GMod's name for this callback is Think (see HL2SB_PanelHasMethod).
	if ( HL2SB_PanelHasMethod( this, "Think" ) )
	{
		BEGIN_LUA_CALL_PANEL_METHOD( "Think" );
		END_LUA_CALL_PANEL_METHOD( 0, 0 );
	}
	else
	{
		BEGIN_LUA_CALL_PANEL_METHOD( "OnThink" );
		END_LUA_CALL_PANEL_METHOD( 0, 0 );
	}

	// HL2SB: GMod pumps AnimationThink in the same pass.  The Lua side only
	// assigns panel.AnimationThink while an animation is running
	// (includes/extensions/client/panel/animation.lua:72-74), so for a panel
	// without animations the macro's isfunction check makes this a no-op.
	BEGIN_LUA_CALL_PANEL_METHOD( "AnimationThink" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

// input messages handlers (designed for override)
void LPanel::OnCursorMoved(int x, int y)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnCursorMoved" );
		lua_pushinteger( m_lua_State, x );
		lua_pushinteger( m_lua_State, y );
	END_LUA_CALL_PANEL_METHOD( 2, 0 );
#endif
}

void LPanel::OnCursorEntered()
{
#ifdef LUA_SDK
	HL2SB_LuaPanelSetHovered(m_lua_State, this, true);
	BEGIN_LUA_CALL_PANEL_METHOD( "OnCursorEntered" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

void LPanel::OnCursorExited()
{
#ifdef LUA_SDK
	HL2SB_LuaPanelSetHovered(m_lua_State, this, false);
	BEGIN_LUA_CALL_PANEL_METHOD( "OnCursorExited" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

void LPanel::OnMousePressed(MouseCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMousePressed" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

void LPanel::OnMouseDoublePressed(MouseCode code)
{
#ifdef LUA_SDK
	if (!HL2SB_PanelHasMethod(this, "OnMouseDoublePressed")) {
		OnMousePressed(code);
		return;
	}
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseDoublePressed" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

void LPanel::OnMouseTriplePressed(MouseCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseTriplePressed" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

void LPanel::OnMouseReleased(MouseCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseReleased" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

void LPanel::OnMouseWheeled(int delta)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseWheeled" );
		lua_pushinteger( m_lua_State, delta );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnMouseWheeled(delta);
}

// base implementation forwards Key messages to the Panel's parent - override to 'swallow' the input
void LPanel::OnKeyCodePressed(KeyCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnKeyCodePressed" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnKeyCodePressed(code);
}

void LPanel::OnKeyCodeTyped(KeyCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnKeyCodeTyped" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnKeyCodeTyped(code);
}

void LPanel::OnKeyCodeReleased(KeyCode code)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnKeyCodeReleased" );
		lua_pushinteger( m_lua_State, code );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnKeyCodeReleased(code);
}

void LPanel::OnKeyFocusTicked()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnKeyFocusTicked" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnKeyFocusTicked();
}

void LPanel::OnMouseFocusTicked()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseFocusTicked" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnMouseFocusTicked();
}

//-----------------------------------------------------------------------------
// Purpose: Called after a panel requests focus to fix up the whole chain
//-----------------------------------------------------------------------------
void LPanel::OnRequestFocus(VPANEL subFocus, VPANEL defaultPanel)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnRequestFocus" );
		lua_pushpanel( m_lua_State, subFocus );
		lua_pushpanel( m_lua_State, defaultPanel );
	END_LUA_CALL_PANEL_METHOD( 2, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnRequestFocus(subFocus, defaultPanel);
}

//-----------------------------------------------------------------------------
// Purpose: Called when a panel loses it's mouse capture
//-----------------------------------------------------------------------------
void LPanel::OnMouseCaptureLost()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMouseCaptureLost" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnMouseCaptureLost();
}

void LPanel::PerformLayout()
{
#ifdef LUA_SDK
	// GMod's Panel:PerformLayout( w, h ) -- lua/vgui/DFrame.lua:246 lands here and
	// computes "w - 31 - 4", so the dimensions have to be on the stack.
	BEGIN_LUA_CALL_PANEL_METHOD( "PerformLayout" );
		lua_pushinteger( m_lua_State, GetWide() );
		lua_pushinteger( m_lua_State, GetTall() );
	END_LUA_CALL_PANEL_METHOD( 2, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Called when a panel receives a command message from another panel
//-----------------------------------------------------------------------------
void LPanel::OnCommand(const char *command)
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnCommand" );
		lua_pushstring( m_lua_State, command );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif
	BaseClass::OnCommand( command );
}

//-----------------------------------------------------------------------------
// Purpose: panel gained focus message
//-----------------------------------------------------------------------------
void LPanel::OnSetFocus()
{
#ifdef LUA_SDK
	// HL2SB (2026-09-27): GMod dispatches OnGetFocus here (lua_shared.dll
	// callback roster, and wiki PANEL:OnGetFocus) -- the engine spelling
	// OnSetFocus is what this fork dispatched before, and no fork Lua defines
	// it, so the GMod name is the only one anything listens for.
	BEGIN_LUA_CALL_PANEL_METHOD( "OnGetFocus" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnSetFocus();
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnFocusChanged" );
		lua_pushboolean( m_lua_State, true );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: panel lost focus message
//-----------------------------------------------------------------------------
void LPanel::OnKillFocus()
{
#ifdef LUA_SDK
	// HL2SB: GMod's name (pairs with OnGetFocus above).
	BEGIN_LUA_CALL_PANEL_METHOD( "OnLoseFocus" );
	END_LUA_CALL_PANEL_METHOD( 0, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnKillFocus();
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnFocusChanged" );
		lua_pushboolean( m_lua_State, false );
	END_LUA_CALL_PANEL_METHOD( 1, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void LPanel::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);

#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "ApplySchemeSettings" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}


//-----------------------------------------------------------------------------
// Purpose: Loads panel details from the resource info
//-----------------------------------------------------------------------------
void LPanel::ApplySettings(KeyValues *inResourceData)
{
	BaseClass::ApplySettings( inResourceData );

#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "ApplySettings" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: called whenever the panel moves
//-----------------------------------------------------------------------------
void LPanel::OnMove()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnMove" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: empty function
//-----------------------------------------------------------------------------
void LPanel::OnTick()
{
#ifdef LUA_SDK
	BEGIN_LUA_CALL_PANEL_METHOD( "OnTick" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Handles a message
//			Dispatches the message to a set of message maps
//-----------------------------------------------------------------------------
void LPanel::OnMessage(const KeyValues *params, VPANEL ifromPanel)
{
#ifdef LUA_SDK
	if (params && !Q_stricmp(params->GetName(), "OPGMPanelChildRemoved"))
	{
		BEGIN_LUA_CALL_PANEL_METHOD( "OnChildRemoved" );
			lua_pushpanel( m_lua_State, ifromPanel );
		END_LUA_CALL_PANEL_METHOD( 1, 0 );
		return;
	}

	BEGIN_LUA_CALL_PANEL_METHOD( "OnMessage" );
		lua_pushpanel( m_lua_State, ifromPanel );
	END_LUA_CALL_PANEL_METHOD( 1, 1 );

	RETURN_LUA_PANEL_NONE();
#endif

	BaseClass::OnMessage( params, ifromPanel );
}

//-----------------------------------------------------------------------------
// Purpose: Called to delete the panel
//-----------------------------------------------------------------------------
void LPanel::OnDelete()
{
#ifdef LUA_SDK
	// HL2SB (2026-09-27): GMod dispatches OnDeletion when a panel is deleted
	// (lua_shared.dll callback roster; PANEL:OnDeletion on the wiki).  The
	// engine spelling OnDelete is dispatch-only here, no fork Lua defines it.
	BEGIN_LUA_CALL_PANEL_METHOD( "OnDeletion" );
	END_LUA_CALL_PANEL_METHOD( 0, 0 );
#endif

	BaseClass::OnDelete();
}

// Lua windows need a focus owner in addition to scripted painting and input.
class LEditablePanel : public LPanel
{
public:
  LEditablePanel(Panel *parent, const char *name, lua_State *state)
    : LPanel(parent, name, state), m_Focus(this) {}

  FocusNavGroup &FocusGroup() { return m_Focus; }

  virtual VPANEL GetCurrentKeyFocus()
  {
    Panel *focus = m_Focus.GetCurrentFocus();
    if (!focus || focus == this || focus->IsPopup() || !focus->HasParent(GetVPanel())) return 0;
    if (!focus->IsVisible() || !focus->IsEnabled() || !focus->IsKeyBoardInputEnabled()) return 0;
    VPANEL child = focus->GetCurrentKeyFocus();
    return child ? child : focus->GetVPanel();
  }

  virtual bool RequestFocusNext(VPANEL panel = NULL) { return m_Focus.RequestFocusNext(panel); }
  virtual bool RequestFocusPrev(VPANEL panel = NULL) { return m_Focus.RequestFocusPrev(panel); }

protected:
  virtual void OnRequestFocus(VPANEL subFocus, VPANEL defaultPanel)
  {
    if (subFocus && !ipanel()->IsPopup(subFocus))
      defaultPanel = m_Focus.SetCurrentFocus(subFocus, defaultPanel);
    LPanel::OnRequestFocus(GetVPanel(), defaultPanel);
  }

private:
  FocusNavGroup m_Focus;
};

FocusNavGroup *HL2SB_LuaPanelFocusGroup(Panel *panel)
{
  LEditablePanel *editable = dynamic_cast<LEditablePanel *>(panel);
  if (editable) return &editable->FocusGroup();
  EditablePanel *nativeEditable = dynamic_cast<EditablePanel *>(panel);
  return nativeEditable ? &nativeEditable->FocusGroup() : NULL;
}

int HL2SB_LuaCreateEditablePanel(lua_State *state)
{
  Panel *root = state == LGameUI ? VGui_GetGameUIPanel() : VGui_GetClientLuaRootPanel();
  Panel *panel = new LEditablePanel(luaL_optpanel(state, 1, root), luaL_optstring(state, 2, "EditablePanel"), state);
  lua_pushpanel(state, panel);
  return 1;
}

static int luasrc_Panel (lua_State *L) {
  Panel *pPanel = new LPanel(luaL_optpanel(L, 1, VGui_GetClientLuaRootPanel()), luaL_optstring(L, 2, NULL), L);
  lua_pushpanel(L, pPanel);
  return 1;
}


static const luaL_Reg Panel_funcs[] = {
  {"Panel", luasrc_Panel},
  {NULL, NULL}
};


/*
** Open Panel object
*/
LUALIB_API int luaopen_vgui_Panel(lua_State *L) {
  luaL_register(L, "vgui", Panel_funcs);
  lua_pop(L, 1);
  return 1;
}
