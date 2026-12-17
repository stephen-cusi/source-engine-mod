#ifndef IOPGMSURFACELUASTATE_H
#define IOPGMSURFACELUASTATE_H

#include "Color.h"

#define OPGM_SURFACE_LUA_STATE_VERSION "OPGMSurfaceLuaState001"

class IOPGMSurfaceLuaState
{
public:
	virtual Color GetDrawColor() const = 0;
	virtual Color GetTextColor() const = 0;
	virtual void GetPaintTranslation( int &x, int &y ) const = 0;
	virtual void DrawLineFloat( float x0, float y0, float x1, float y1 ) = 0;
};

#endif
