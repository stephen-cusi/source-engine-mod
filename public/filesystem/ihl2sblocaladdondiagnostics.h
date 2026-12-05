#ifndef IHL2SBLOCALADDONDIAGNOSTICS_H
#define IHL2SBLOCALADDONDIAGNOSTICS_H

#define HL2SB_LOCAL_ADDON_DIAGNOSTICS_VERSION "HL2SBLocalAddonDiagnostics001"

enum HL2SBLocalFileProblemType
{
	HL2SB_ADDON_MISSING,
	HL2SB_ADDON_UNREADABLE,
	HL2SB_ADDON_INVALID,
	HL2SB_FILE_READONLY
};

struct HL2SBLocalFileProblem
{
	HL2SBLocalFileProblemType type;
	char path[1024];
};

typedef void (*HL2SBLocalAddonConflictCallback)( const char *addon, const char *previousAddon, const char *path, void *context );

class IHL2SBLocalAddonDiagnostics
{
public:
	virtual void ReadConflicts( const char *addonRoot, HL2SBLocalAddonConflictCallback callback, void *context ) = 0;
	virtual bool PopProblem( HL2SBLocalFileProblem &problem ) = 0;
};

#endif
