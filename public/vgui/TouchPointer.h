#ifndef VGUI_TOUCHPOINTER_H
#define VGUI_TOUCHPOINTER_H

#include "tier1/KeyValues.h"
#include "vgui/IInput.h"
#include "vgui/IVGui.h"

namespace vgui
{
inline void QueueTouchPointer( IVGui *vgui, int type, float x = 0.0f, float y = 0.0f )
{
	if ( !vgui )
		return;
	KeyValues *event = new KeyValues( "TouchPointer" );
	event->SetInt( "type", type );
	event->SetFloat( "x", x );
	event->SetFloat( "y", y );
	vgui->PostMessage( static_cast<VPANEL>( MESSAGE_CURSOR_POS ), event, 0 );
}
}

#endif
