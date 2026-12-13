#ifndef ENGINESOUNDPARAMETERS_H
#define ENGINESOUNDPARAMETERS_H

#include "common.h"
#include "mathlib/mathlib.h"
#include "soundflags.h"
#include "tier0/dbg.h"

inline bool ValidateEmitSoundParameters( float &flVolume, soundlevel_t &iSoundLevel, int &iPitch )
{
	// Apply the last volume update even when a fading loop crosses zero.
	static const char *const mod = COM_GetModDirectory();
	static const bool clampSound = !Q_stricmp( mod, "garrysmod" ) ||
		!Q_strnicmp( mod, "hl2sb", 5 ) || !Q_stricmp( mod, "hl2box" );
	if ( clampSound )
	{
		// Preserve positive infinity as full volume and silence NaN.
		if ( !IsFinite( flVolume ) )
			flVolume = FloatBits( flVolume ) == 0x7F800000u ? 1.0f : 0.0f;
		flVolume = clamp( flVolume, 0.0f, 1.0f );
		iSoundLevel = (soundlevel_t)clamp( (int)iSoundLevel, MIN_SNDLVL_VALUE, MAX_SNDLVL_VALUE );
		iPitch = clamp( iPitch, 0, 255 );
	}
	else if ( flVolume < 0 || flVolume > 1 )
	{
		Warning( "EmitSound: volume out of bounds = %f\n", flVolume);
		return false;
	}
	else if ( ( iSoundLevel < soundlevel_t(MIN_SNDLVL_VALUE) ) || ( iSoundLevel > soundlevel_t(MAX_SNDLVL_VALUE) ) )
	{
		Warning( "EmitSound: soundlevel out of bounds = %d\n", iSoundLevel);
		return false;
	}
	else if ( iPitch < 0 || iPitch > 255 )
	{
		Warning( "EmitSound: pitch out of bounds = %i\n", iPitch);
		return false;
	}
	return true;
}

#endif
