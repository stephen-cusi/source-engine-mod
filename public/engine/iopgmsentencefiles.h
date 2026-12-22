#ifndef IOPGMSENTENCEFILES_H
#define IOPGMSENTENCEFILES_H

#include "tier1/interface.h"

#define OPGM_SENTENCE_FILES_VERSION "OPGMSentenceFiles001"

class IOPGMSentenceFiles : public IBaseInterface
{
public:
	virtual void LoadSentenceFile( const char *pName ) = 0;
};

#endif
