#ifndef INPUTSYSTEM_WINDOWSTOUCH_H
#define INPUTSYSTEM_WINDOWSTOUCH_H

#if defined( _WIN32 ) && !defined( _X360 )
// Included by both window procedures after their Windows SDK headers.
#define INPUTSYSTEM_TOUCH_WINDOW_PROPERTY L"OpenGMoS.TouchInput"
#define INPUTSYSTEM_RAW_MOUSE_BUTTONS_PROPERTY L"OpenGMoS.RawMouseButtons"

inline bool HasTouchMouseTag( ULONG_PTR extra )
{
	// Legacy promotion tag, including the finger bit that distinguishes a pen.
	return ( extra & 0xffffff80u ) == 0xff515780u;
}

inline bool IsPromotedTouchMouseMessage( HWND window )
{
	if ( !GetPropW( window, INPUTSYSTEM_TOUCH_WINDOW_PROPERTY ) )
		return false;
	if ( HasTouchMouseTag( static_cast<ULONG_PTR>( GetMessageExtraInfo() ) ) )
		return true;

	// The Windows 8+ source API can still identify a touchscreen when a
	// driver does not put the legacy promotion tag on its mouse message.
	using GetInputSourceFn = BOOL (WINAPI *)( INPUT_MESSAGE_SOURCE * );
	static const GetInputSourceFn getInputSource = reinterpret_cast<GetInputSourceFn>(
		GetProcAddress( GetModuleHandleW( L"user32.dll" ), "GetCurrentInputMessageSource" ) );
	INPUT_MESSAGE_SOURCE source;
	return getInputSource && getInputSource( &source ) && source.deviceType == IMDT_TOUCH;
}

inline bool WindowsUsesRawMouseButtons( HWND window )
{
	return GetPropW( window, INPUTSYSTEM_RAW_MOUSE_BUTTONS_PROPERTY ) != NULL;
}
#endif

#endif
