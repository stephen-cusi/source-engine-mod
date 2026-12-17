#ifndef IOPGMACTORGENDER_H
#define IOPGMACTORGENDER_H

#include "SoundEmitterSystem/isoundemittersystembase.h"

#define OPGM_ACTOR_GENDER_VERSION "OPGMActorGender001"

class IOPGMActorGender : public IBaseInterface
{
public:
	virtual void SetActorGender( const char *pModel, gender_t gender ) = 0;
};

#endif
