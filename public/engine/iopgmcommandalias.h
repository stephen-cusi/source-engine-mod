#ifndef IOPGMCOMMANDALIAS_H
#define IOPGMCOMMANDALIAS_H
#ifdef _WIN32
#pragma once
#endif

#define OPGM_COMMAND_ALIAS_VERSION "OPGMCommandAlias001"

class IOPGMCommandAlias
{
public:
	// The result is owned by the console alias list.
	virtual const char *TranslateAlias( const char *name ) const = 0;
};

#endif
