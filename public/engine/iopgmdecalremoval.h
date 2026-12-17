#ifndef IOPGMDECALREMOVAL_H
#define IOPGMDECALREMOVAL_H

#include "tier1/interface.h"

class Vector;

#define OPGM_DECAL_REMOVAL_VERSION "OPGMDecalRemoval001"

class IOPGMDecalRemoval : public IBaseInterface
{
public:
	virtual int RemoveDecalsAt( const Vector &position, float distance, int limit, bool permanent ) = 0;
};

#endif
