//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Collect touch contacts from SDL or the native Windows window.
//
//===========================================================================//

#include "inputsystem.h"
#include "tier0/icommandline.h"
#if defined( USE_SDL )
#include "SDL.h"
#include "SDL_touch.h"
#endif
#include "tier0/memdbgon.h"

#if defined( USE_SDL )
static int SDLCALL TouchSDLWatcher( void *userInfo, SDL_Event *event )
{
	CInputSystem *pInputSystem = static_cast<CInputSystem *>( userInfo );
	switch ( event->type )
	{
	case SDL_FINGERDOWN:
	case SDL_FINGERUP:
	case SDL_FINGERMOTION:
	{
		const SDL_TouchFingerEvent &finger = event->tfinger;
		if ( finger.touchId == SDL_MOUSE_TOUCHID )
			break;

		const int type = event->type == SDL_FINGERDOWN ? IE_FingerDown :
			event->type == SDL_FINGERUP ? IE_FingerUp : IE_FingerMotion;
		pInputSystem->FingerEvent( type, finger.touchId, finger.fingerId, finger.x, finger.y );
		break;
	}
	}
	return 1;
}
#endif

void CInputSystem::InitializeTouch()
{
	if ( m_bTouchInitialized || CommandLine()->FindParm( "-notouch" ) )
		return;

	memset( m_TouchContacts, 0, sizeof( m_TouchContacts ) );
	m_bTouchInitialized = true;
#if defined( USE_SDL )
	// Finger events already drive VGUI and gameplay. A second mouse event
	// would click through the menus or trigger the player's primary attack.
	SDL_SetHintWithPriority( SDL_HINT_TOUCH_MOUSE_EVENTS, "0", SDL_HINT_OVERRIDE );
	SDL_SetHintWithPriority( SDL_HINT_MOUSE_TOUCH_EVENTS, "0", SDL_HINT_OVERRIDE );
	SDL_AddEventWatch( TouchSDLWatcher, this );
#endif
}

void CInputSystem::ShutdownTouch()
{
	if ( !m_bTouchInitialized )
		return;

#if defined( USE_SDL )
	SDL_DelEventWatch( TouchSDLWatcher, this );
#endif
	m_bTouchInitialized = false;
	memset( m_TouchContacts, 0, sizeof( m_TouchContacts ) );
}

void CInputSystem::ResetTouchContacts()
{
	if ( !m_bTouchInitialized )
		return;

	memset( m_TouchContacts, 0, sizeof( m_TouchContacts ) );
	PostEvent( IE_FingerCancel, m_nLastSampleTick );
}

bool CInputSystem::GetTouchAccumulators( int fingerId, float &dx, float &dy )
{
	dx = dy = 0.0f;
	if ( fingerId < 0 || fingerId >= MAX_TOUCH_CONTACTS )
		return false;

	TouchContact_t &contact = m_TouchContacts[fingerId];
	dx = contact.m_flAccumX;
	dy = contact.m_flAccumY;
	contact.m_flAccumX = contact.m_flAccumY = 0.0f;
	return true;
}

void CInputSystem::FingerEvent( int eventType, int64 deviceId, int64 contactId, float x, float y )
{
	if ( !m_bTouchInitialized || !m_bEnabled || !m_hAttachedHWnd || !IsFinite( x ) || !IsFinite( y ) )
		return;

	int fingerId = -1;
	int freeSlot = -1;
	for ( int i = 0; i < MAX_TOUCH_CONTACTS; ++i )
	{
		const TouchContact_t &contact = m_TouchContacts[i];
		if ( contact.m_bActive && contact.m_nDeviceId == deviceId && contact.m_nContactId == contactId )
		{
			fingerId = i;
			break;
		}
		if ( !contact.m_bActive && freeSlot == -1 )
			freeSlot = i;
	}

	if ( eventType == IE_FingerDown )
	{
		if ( fingerId != -1 || freeSlot == -1 )
			return;
		fingerId = freeSlot;

		TouchContact_t &contact = m_TouchContacts[fingerId];
		contact.m_nDeviceId = deviceId;
		contact.m_nContactId = contactId;
		contact.m_flAccumX = contact.m_flAccumY = 0.0f;
		contact.m_bActive = true;
	}
	else if ( fingerId == -1 )
	{
		return;
	}

	TouchContact_t &contact = m_TouchContacts[fingerId];
	if ( eventType == IE_FingerMotion )
	{
		contact.m_flAccumX += x - contact.m_flX;
		contact.m_flAccumY += y - contact.m_flY;
	}
	else if ( eventType == IE_FingerUp )
	{
		contact.m_bActive = false;
	}
	contact.m_flX = x;
	contact.m_flY = y;

	int encodedX, encodedY;
	memcpy( &encodedX, &x, sizeof( x ) );
	memcpy( &encodedY, &y, sizeof( y ) );
	PostEvent( eventType, m_nLastSampleTick, fingerId, encodedX, encodedY );
}

#if defined( PLATFORM_WINDOWS_PC ) && !defined( USE_SDL )
void CInputSystem::HandleWindowsTouch( WPARAM wParam, LPARAM lParam )
{
	const HTOUCHINPUT input = reinterpret_cast<HTOUCHINPUT>( lParam );
	const UINT count = LOWORD( wParam );
	CUtlVector<TOUCHINPUT> contacts;
	contacts.SetCount( count );
	const bool read = count > 0 && GetTouchInputInfo( input, count, contacts.Base(), sizeof( TOUCHINPUT ) );
	CloseTouchInputHandle( input );
	if ( !read )
		return;

	RECT client;
	POINT origin = { 0, 0 };
	if ( !GetClientRect( m_hAttachedHWnd, &client ) ||
		!ClientToScreen( m_hAttachedHWnd, &origin ) || client.right <= 0 || client.bottom <= 0 )
		return;

	// WM_TOUCH positions are physical screen pixels. Windows can virtualize
	// the window bounds when running at a display scale other than 100%.
	POINT lastPixel = { origin.x + client.right - 1, origin.y + client.bottom - 1 };
	using LogicalToPhysicalPointFn = BOOL (WINAPI *)( HWND, LPPOINT );
	static const LogicalToPhysicalPointFn toPhysical = reinterpret_cast<LogicalToPhysicalPointFn>(
		GetProcAddress( GetModuleHandleW( L"user32.dll" ), "LogicalToPhysicalPointForPerMonitorDPI" ) );
	POINT physicalOrigin = origin;
	POINT physicalLastPixel = lastPixel;
	if ( toPhysical && toPhysical( m_hAttachedHWnd, &physicalOrigin ) &&
		toPhysical( m_hAttachedHWnd, &physicalLastPixel ) )
	{
		origin = physicalOrigin;
		lastPixel = physicalLastPixel;
	}
	const int width = lastPixel.x - origin.x + 1;
	const int height = lastPixel.y - origin.y + 1;
	if ( width <= 0 || height <= 0 )
		return;

	for ( int i = 0; i < contacts.Count(); ++i )
	{
		const TOUCHINPUT &contact = contacts[i];
		if ( contact.dwFlags & TOUCHEVENTF_PEN )
			continue;
		const int type = contact.dwFlags & TOUCHEVENTF_DOWN ? IE_FingerDown :
			contact.dwFlags & TOUCHEVENTF_UP ? IE_FingerUp : IE_FingerMotion;
		const float x = ( contact.x * 0.01f - origin.x ) / width;
		const float y = ( contact.y * 0.01f - origin.y ) / height;
		FingerEvent( type, reinterpret_cast<intp>( contact.hSource ), contact.dwID, x, y );
	}
}
#endif
