//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: GMod Legal links page in Options dialog
//
//=============================================================================//

#ifndef OPTIONSSUBGMODLEGAL_H
#define OPTIONSSUBGMODLEGAL_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui_controls/PropertyPage.h>

//-----------------------------------------------------------------------------
// Purpose: Legal details, part of OptionsDialog
//-----------------------------------------------------------------------------
class COptionsSubGModLegal : public vgui::PropertyPage
{
	DECLARE_CLASS_SIMPLE( COptionsSubGModLegal, vgui::PropertyPage );

public:
	COptionsSubGModLegal( vgui::Panel *parent );
	~COptionsSubGModLegal();

	virtual void OnCommand( const char *command );
};

#endif // OPTIONSSUBGMODLEGAL_H
