//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//===========================================================================//

#ifndef GAMECONSOLEDIALOG_H
#define GAMECONSOLEDIALOG_H
#ifdef _WIN32
#pragma once
#endif

#include "vgui_controls/consoledialog.h"
#include <Color.h>
#include "utlvector.h"
#include "EngineInterface.h"
#include "vgui_controls/Frame.h"

namespace vgui
{
class Button;
class CheckButton;
class MenuButton;
class TextEntry;
}

//-----------------------------------------------------------------------------
// Purpose: Game/dev console dialog
//-----------------------------------------------------------------------------
class CGameConsoleDialog : public vgui::CConsoleDialog
{
	DECLARE_CLASS_SIMPLE( CGameConsoleDialog, vgui::CConsoleDialog );

public:
	CGameConsoleDialog();
	MESSAGE_FUNC( Activate, "Activate" );

private:
	MESSAGE_FUNC( OnClosedByHittingTilde, "ClosedByHittingTilde" );
	MESSAGE_FUNC_CHARPTR( OnCommandSubmitted, "CommandSubmitted", command );
	MESSAGE_FUNC_INT( OnConsoleTool, "ConsoleTool", tool );
	MESSAGE_FUNC_PTR( OnFilterTextChanged, "TextChanged", panel );
	MESSAGE_FUNC_INT( OnFilterChecked, "CheckButtonChecked", state );

	virtual void OnKeyCodeTyped( vgui::KeyCode code );
	virtual void OnCommand( const char *command );
	virtual void PerformLayout();

	vgui::Button *m_pClearOutput;
	vgui::MenuButton *m_pTools;
	vgui::CheckButton *m_pExclude;
	vgui::TextEntry *m_pExclusionText;
};


#endif // GAMECONSOLEDIALOG_H
