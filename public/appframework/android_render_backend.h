// Android chooses one renderer before the SDL video window is created.
#ifndef ANDROID_RENDER_BACKEND_H
#define ANDROID_RENDER_BACKEND_H

#if defined( ANDROID_DXVK )
#include <stdlib.h>
#include <string.h>

inline bool AndroidUsesDXVK()
{
	const char *backend = getenv( "SRCENG_RENDER_BACKEND" );
	return backend && strcmp( backend, "dxvk" ) == 0;
}
#endif

#endif
