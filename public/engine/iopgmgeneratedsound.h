#ifndef IOPGMGENERATEDSOUND_H
#define IOPGMGENERATEDSOUND_H

#include "tier1/interface.h"
#include "tier0/basetypes.h"

#define OPGM_GENERATED_SOUND_VERSION "OPGMGeneratedSound001"

class IOPGMGeneratedSound : public IBaseInterface
{
public:
	virtual bool HasGeneratedSound( const char *pName ) = 0;

	// Copies the PCM samples into the audio source. A loop start of -1 disables looping.
	virtual bool RegisterGeneratedSound( const char *pName, int sampleRate, const int16 *pSamples,
		int sampleCount, int loopStart ) = 0;
};

#endif
